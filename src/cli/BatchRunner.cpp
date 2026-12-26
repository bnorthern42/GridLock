/**
 * @file BatchRunner.cpp
 * @brief Non-interactive headless `--batch` verification engine.
 */

#include "BatchRunner.hpp"

#include "core/Version.hpp"
#include "core/analyzers/FloatingPointDiagnostics.hpp"
#include "core/binary/ElfBinaryInspector.hpp"
#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/execution_control/TimepointTracker.hpp"
#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "core/hpc/analysis/ProcSmapsCollector.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "core/hpc/gdb/GdbMiParser.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/hpc/gdb/MiSanitizer.hpp"
#include "core/hpc/openmp/OmpConcurrencyAnalyzer.hpp"
#include "core/mpi/MpiLimits.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <utility>

namespace gridlock::cli {

namespace {
bool hasDuplicateFinding(const BatchReport& report, const QString& ruleId, const QString& msg) {
  for (const auto& f : report.findings) {
    if (f.ruleId == ruleId && f.message == msg) return true;
  }
  return false;
}

void appendUniqueFinding(BatchReport* report, BatchFinding finding) {
  if (!report) return;
  if (hasDuplicateFinding(*report, finding.ruleId, finding.message)) return;
  report->findings.append(std::move(finding));
}


}  // namespace

BatchRunner::BatchRunner(QObject* parent) : QObject(parent) {}

QStringList BatchRunner::allSupportedChecks() {
  return {QStringLiteral("deadlock"), QStringLiteral("mpi"),
          QStringLiteral("openmp"), QStringLiteral("fp"), QStringLiteral("leaks")};
}

QStringList BatchRunner::normalizeChecks(const QStringList& rawChecks,
                                         bool* ok,
                                         QString* outError) {
  if (rawChecks.isEmpty()) {
    if (ok) *ok = true;
    return allSupportedChecks();
  }
  const QStringList supported = allSupportedChecks();
  QStringList out;
  for (const QString& item : rawChecks) {
    for (const QString& part : item.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
      const QString tok = part.trimmed().toLower();
      if (tok == QLatin1String("all")) {
        for (const QString& s : supported) {
          if (!out.contains(s)) out.append(s);
        }
        continue;
      }
      if (!supported.contains(tok)) {
        if (ok) *ok = false;
        if (outError) {
          *outError = QStringLiteral("Unsupported batch check '%1' (expected deadlock,mpi,openmp,fp,leaks).")
                          .arg(tok);
        }
        return {};
      }
      if (!out.contains(tok)) out.append(tok);
    }
  }
  if (out.isEmpty()) {
    if (ok) *ok = false;
    if (outError) *outError = QStringLiteral("No valid batch checks specified.");
    return {};
  }
  if (ok) *ok = true;
  return out;
}

BatchRunConfig BatchRunner::configFromCliOptions(const core::utils::CliOptions& opts) {
  BatchRunConfig cfg;
  cfg.targetPath = opts.targetPath;
  cfg.programArgs = opts.programArgs;
  cfg.ranks = (opts.ranks > 0) ? opts.ranks : 1;
  cfg.timeoutSeconds = (opts.timeoutSeconds > 0) ? opts.timeoutSeconds : 30;
  cfg.pipelinePath = opts.pipelinePath;
  cfg.checks = opts.checks.isEmpty() ? allSupportedChecks() : opts.checks;
  cfg.format = BatchReportExporter::parseFormat(opts.reportFormat).value_or(BatchReportFormat::Json);
  cfg.outputPath = opts.outputPath;
  cfg.exportMiTracePath = opts.exportMiTracePath;
  return cfg;
}

void BatchRunner::inspectOutputChunk(const QString& text,
                                     bool /*isStdErr*/,
                                     const QSet<QString>& enabledChecks,
                                     BatchReport* report) {
  if (!report || text.isEmpty()) return;
  const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  for (const QString& rawLine : lines) {
    const QString line = rawLine.trimmed();
    if (line.isEmpty()) continue;

    if (enabledChecks.contains(QStringLiteral("leaks"))) {
      if (line.contains(QLatin1String("ERROR: LeakSanitizer:")) ||
          line.contains(QLatin1String("detected memory leaks")) ||
          line.contains(QLatin1String("Direct leak of")) ||
          line.contains(QLatin1String("Indirect leak of"))) {
        BatchFinding f;
        f.ruleId = QStringLiteral("GL-MEM-001");
        f.ruleName = QStringLiteral("MemoryLeakDetected");
        f.category = BatchCheckKind::Leaks;
        f.severity = BatchSeverity::Error;
        f.message = QStringLiteral("LeakSanitizer reported unfreed heap memory");
        f.detail = line;
        f.failure = true;
        appendUniqueFinding(report, std::move(f));
      } else if (line.contains(QLatin1String("ERROR: AddressSanitizer:")) ||
                 line.contains(QLatin1String("ERROR: ThreadSanitizer:")) ||
                 line.contains(QLatin1String("runtime error:"))) {
        BatchFinding f;
        f.ruleId = QStringLiteral("GL-MEM-002");
        f.ruleName = QStringLiteral("SanitizerErrorDetected");
        f.category = BatchCheckKind::Leaks;
        f.severity = BatchSeverity::Critical;
        f.message = QStringLiteral("Runtime sanitizer detected memory or undefined-behavior error");
        f.detail = line;
        f.failure = true;
        appendUniqueFinding(report, std::move(f));
      }
    }
  }
}

int BatchRunner::computeExitCode(const BatchReport& report) {
  if (!report.launchSucceeded) return 1;
  if (report.timedOut) return 2;
  for (const auto& f : report.findings) {
    if (f.failure) return 1;
  }
  if (!report.targetExitedCleanly) return 1;
  return 0;
}

int BatchRunner::dispatchSanitizedActionCommands(IBackendCoordinator* coordinator,
                                                 int rank,
                                                 const QStringList& commands,
                                                 QStringList* outRejected) {
  if (!coordinator) return 0;
  int dispatched = 0;
  for (const QString& raw : commands) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) continue;
    const std::string utf8 = trimmed.toStdString();
    const auto san = core::MiSanitizer::sanitize(utf8);
    if (!core::MiSanitizer::isSafeUserInput(utf8) || san.dropped || san.sanitizedPayload.empty()) {
      if (outRejected) outRejected->append(trimmed);
      continue;
    }
    coordinator->sendDebuggerCommand(rank, QString::fromStdString(san.sanitizedPayload));
    ++dispatched;
  }
  return dispatched;
}


void BatchRunner::requestCancel() {
  m_cancelRequested = true;
  if (auto* loop = qobject_cast<QEventLoop*>(m_activeLoop.data())) {
    loop->quit();
  }
}

}  // namespace gridlock::cli
