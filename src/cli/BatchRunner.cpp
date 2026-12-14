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
#include "core/hpc/gdb/GdbMiParser.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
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

using gridlock::core::DeadlockAnalyzer;
using gridlock::core::DeadlockInfo;
using gridlock::core::ElfBinaryInspector;
using gridlock::core::MpiCollectiveAnalyzer;
using gridlock::core::MpiQueueAnalyzer;
using gridlock::core::ProcSmapsCollector;
using gridlock::core::analyzers::FloatingPointDiagnostics;
using gridlock::core::analyzers::FpValueKind;
using gridlock::core::execution::ActionExecutionHooks;
using gridlock::core::execution::ActionPipeline;
using gridlock::core::execution::BackendCapabilities;
using gridlock::core::execution::EventPointFilter;
using gridlock::core::execution::EventPointRegistry;
using gridlock::core::execution::EventPointSpec;
using gridlock::core::execution::EventPointType;
using gridlock::core::execution::SessionRuntimeContext;
using gridlock::core::execution::TimepointTracker;
using gridlock::core::execution::TriggerContext;
using gridlock::core::hpc::OmpConcurrencyAnalyzer;
using gridlock::core::hpc::OmpDeadlockFinding;
using gridlock::core::hpc::OmpdSnapshot;

bool hasElfMagic(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray hdr = f.read(4);
  return hdr.size() == 4 && hdr[0] == '\x7f' && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F';
}

bool targetUsesSanitizerRuntime(const QString& binaryPath) {
  if (!hasElfMagic(binaryPath)) return false;
  ElfBinaryInspector inspector;
  if (!inspector.loadFile(binaryPath)) return false;
  for (const auto& sym : inspector.symbols()) {
    if (sym.name.contains(QLatin1String("__asan_")) ||
        sym.name.contains(QLatin1String("__lsan_")) ||
        sym.name.contains(QLatin1String("__tsan_")) ||
        sym.name.contains(QLatin1String("__ubsan_"))) {
      return true;
    }
  }
  return false;
}

QString formatShellQuotedArgs(const QStringList& args) {
  QStringList quoted;
  quoted.reserve(args.size());
  for (const QString& tok : args) {
    if (tok.isEmpty() || tok.contains(QLatin1Char(' ')) ||
        tok.contains(QLatin1Char('\t')) || tok.contains(QLatin1Char('"'))) {
      QString esc = tok;
      esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
          .replace(QLatin1Char('"'), QStringLiteral("\\\""));
      quoted.append(QStringLiteral("\"%1\"").arg(esc));
    } else {
      quoted.append(tok);
    }
  }
  return quoted.join(QLatin1Char(' '));
}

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

void armEventPointOnCoordinator(gridlock::GdbRankCoordinator& coord, const EventPointSpec& spec) {
  if (!spec.enabled) return;
  const int rankFilter = spec.scope.toLegacyRankFilter();
  switch (spec.type) {
    case EventPointType::SourceBreakpoint:
    case EventPointType::Tracepoint:
      if (!spec.file.trimmed().isEmpty() && spec.line > 0) {
        coord.setBreakpoint(spec.file, spec.line, spec.condition, rankFilter);
      } else if (!spec.symbol.trimmed().isEmpty()) {
        coord.setSymbolicBreakpoint(spec.symbol, spec.condition, rankFilter, spec.pending);
      }
      break;
    case EventPointType::SymbolicBreakpoint:
      if (!spec.symbol.trimmed().isEmpty()) {
        coord.setSymbolicBreakpoint(spec.symbol, spec.condition, rankFilter, spec.pending);
      }
      break;
    case EventPointType::Watchpoint:
      if (!spec.watchExpression.trimmed().isEmpty()) {
        coord.setDataWatchpoint(spec.watchExpression, spec.watchAccess, rankFilter);
      }
      break;
    case EventPointType::Catchpoint: {
      CatchpointSpec cs;
      switch (spec.catchKind) {
        case core::execution::CatchpointEventKind::CppThrow:
          cs.kind = CatchpointSpec::Kind::CppThrow;
          break;
        case core::execution::CatchpointEventKind::CppRethrow:
          cs.kind = CatchpointSpec::Kind::CppRethrow;
          break;
        case core::execution::CatchpointEventKind::CppCatch:
          cs.kind = CatchpointSpec::Kind::CppCatch;
          break;
        case core::execution::CatchpointEventKind::Syscall:
          cs.kind = CatchpointSpec::Kind::Syscall;
          break;
        case core::execution::CatchpointEventKind::Fork:
          cs.kind = CatchpointSpec::Kind::Fork;
          break;
        case core::execution::CatchpointEventKind::Exec:
          cs.kind = CatchpointSpec::Kind::Exec;
          break;
        case core::execution::CatchpointEventKind::LoadLib:
          cs.kind = CatchpointSpec::Kind::LoadLib;
          break;
        case core::execution::CatchpointEventKind::UnloadLib:
          cs.kind = CatchpointSpec::Kind::UnloadLib;
          break;
      }
      cs.filter = spec.catchFilter;
      cs.enabled = true;
      coord.insertCatchpoint(cs);
      break;
    }
    case EventPointType::Timepoint:
      if (!spec.file.trimmed().isEmpty() && spec.line > 0) {
        coord.setBreakpoint(spec.file, spec.line, spec.condition, rankFilter);
      } else if (!spec.symbol.trimmed().isEmpty()) {
        coord.setSymbolicBreakpoint(spec.symbol, spec.condition, rankFilter, spec.pending);
      }
      if (!spec.endFile.trimmed().isEmpty() && spec.endLine > 0) {
        coord.setBreakpoint(spec.endFile, spec.endLine, QString(), rankFilter);
      } else if (!spec.endSymbol.trimmed().isEmpty()) {
        coord.setSymbolicBreakpoint(spec.endSymbol, QString(), rankFilter, true);
      }
      break;
    case EventPointType::MpiEvent:
      break;
  }
}

QString eventActionKindLabel(core::execution::EventActionKind kind) {
  using core::execution::EventActionKind;
  switch (kind) {
    case EventActionKind::Suspend: return QStringLiteral("suspend");
    case EventActionKind::LogMessage: return QStringLiteral("log");
    case EventActionKind::CaptureStack: return QStringLiteral("capture_stack");
    case EventActionKind::CreateCheckpoint: return QStringLiteral("checkpoint");
    case EventActionKind::CaptureMemory: return QStringLiteral("capture_memory");
    case EventActionKind::ExecuteLua: return QStringLiteral("lua");
    case EventActionKind::RunDebuggerCommands: return QStringLiteral("debugger_commands");
    case EventActionKind::EnableEventPoint: return QStringLiteral("enable_event_point");
    case EventActionKind::DisableEventPoint: return QStringLiteral("disable_event_point");
    case EventActionKind::NotifyUser: return QStringLiteral("notify");
  }
  return QStringLiteral("unknown");
}

void finalizeCheckStatuses(BatchReport* report) {
  if (!report) return;
  for (const QString& chk : std::as_const(report->enabledChecks)) {
    report->checkStatuses.insert(chk, QStringLiteral("passed"));
  }
  if (!report->pipelinePath.isEmpty() || !report->pipelineEvents.isEmpty()) {
    report->checkStatuses.insert(QStringLiteral("pipeline"), QStringLiteral("passed"));
  }
  for (const auto& f : std::as_const(report->findings)) {
    if (!f.failure) continue;
    switch (f.category) {
      case BatchCheckKind::Deadlock:
        report->checkStatuses.insert(QStringLiteral("deadlock"), QStringLiteral("failed"));
        break;
      case BatchCheckKind::Mpi:
        report->checkStatuses.insert(QStringLiteral("mpi"), QStringLiteral("failed"));
        break;
      case BatchCheckKind::OpenMp:
        report->checkStatuses.insert(QStringLiteral("openmp"), QStringLiteral("failed"));
        break;
      case BatchCheckKind::FloatingPoint:
        report->checkStatuses.insert(QStringLiteral("fp"), QStringLiteral("failed"));
        break;
      case BatchCheckKind::Leaks:
        report->checkStatuses.insert(QStringLiteral("leaks"), QStringLiteral("failed"));
        break;
      case BatchCheckKind::Pipeline:
        report->checkStatuses.insert(QStringLiteral("pipeline"), QStringLiteral("failed"));
        break;
      case BatchCheckKind::TargetCrash:
      case BatchCheckKind::Timeout:
        break;
    }
  }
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

BatchReport BatchRunner::run(const BatchRunConfig& config) {
  BatchReport report;
  report.toolVersion = gridlock::core::Version::string();
  report.targetPath = config.targetPath.trimmed();
  report.targetArgs = config.programArgs;
  report.requestedRanks = config.ranks;
  report.timeoutSeconds = (config.timeoutSeconds > 0) ? std::clamp(config.timeoutSeconds, 1, 86400) : 30;
  report.pipelinePath = config.pipelinePath.trimmed();
  report.startedAtUtc = QDateTime::currentDateTimeUtc();

  bool checksOk = false;
  QString checkErr;
  report.enabledChecks = normalizeChecks(config.checks, &checksOk, &checkErr);
  if (!checksOk) {
    report.launchSucceeded = false;
    report.summaryStatus = QStringLiteral("error");
    report.findings.append(BatchFinding{
        QStringLiteral("GL-CFG-001"), QStringLiteral("InvalidBatchCheckConfiguration"),
        BatchCheckKind::TargetCrash, BatchSeverity::Critical, checkErr, {}, {}, 0, {}, -1, {}, true});
    report.exitCode = computeExitCode(report);
    finalizeCheckStatuses(&report);
    return report;
  }

  const QSet<QString> enabledSet(report.enabledChecks.cbegin(), report.enabledChecks.cend());

  if (config.ranks < 1 || config.ranks > gridlock::core::mpi::kMaxMpiRanks) {
    report.launchSucceeded = false;
    report.summaryStatus = QStringLiteral("error");
    report.findings.append(BatchFinding{
        QStringLiteral("GL-CFG-002"), QStringLiteral("InvalidRankCount"),
        BatchCheckKind::TargetCrash, BatchSeverity::Critical,
        QStringLiteral("Requested ranks %1 exceeds single-host limit (1..%2).")
            .arg(config.ranks).arg(gridlock::core::mpi::kMaxMpiRanks),
        {}, {}, 0, {}, -1, {}, true});
    report.exitCode = computeExitCode(report);
    finalizeCheckStatuses(&report);
    return report;
  }

  const QFileInfo targetInfo(report.targetPath);
  if (report.targetPath.isEmpty() || !targetInfo.exists() || !targetInfo.isFile() || !targetInfo.isReadable()) {
    report.launchSucceeded = false;
    report.summaryStatus = QStringLiteral("error");
    report.findings.append(BatchFinding{
        QStringLiteral("GL-CFG-003"), QStringLiteral("MissingOrUnreadableTarget"),
        BatchCheckKind::TargetCrash, BatchSeverity::Critical,
        QStringLiteral("Target binary does not exist or is not readable: %1").arg(report.targetPath),
        {}, {}, 0, {}, -1, {}, true});
    report.exitCode = computeExitCode(report);
    finalizeCheckStatuses(&report);
    return report;
  }
  const QString targetAbs = targetInfo.absoluteFilePath();
  report.targetPath = targetAbs;
  if (hasElfMagic(targetAbs) && !targetInfo.isExecutable()) {
    report.launchSucceeded = false;
    report.summaryStatus = QStringLiteral("error");
    report.findings.append(BatchFinding{
        QStringLiteral("GL-CFG-004"), QStringLiteral("TargetNotExecutable"),
        BatchCheckKind::TargetCrash, BatchSeverity::Critical,
        QStringLiteral("Target ELF binary lacks execute permissions: %1").arg(targetAbs),
        {}, {}, 0, {}, -1, {}, true});
    report.exitCode = computeExitCode(report);
    finalizeCheckStatuses(&report);
    return report;
  }

  EventPointRegistry pipelineRegistry;
  EventPointRegistry* prevTpRegistry = TimepointTracker::instance().registry();
  TimepointTracker::instance().setRegistry(&pipelineRegistry);
  TimepointTracker::instance().clearPendingRunStarts();
  auto cleanupTimepoints = qScopeGuard([prevTpRegistry]() {
    TimepointTracker::instance().resetAll();
    TimepointTracker::instance().setRegistry(prevTpRegistry);
  });
  if (!report.pipelinePath.isEmpty()) {
    QFile pipeFile(report.pipelinePath);
    if (!pipeFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
      report.launchSucceeded = false;
      report.summaryStatus = QStringLiteral("error");
      report.findings.append(BatchFinding{
          QStringLiteral("GL-PIPE-001"), QStringLiteral("PipelineLoadFailed"),
          BatchCheckKind::Pipeline, BatchSeverity::Critical,
          QStringLiteral("Failed to open EventPoint pipeline file: %1").arg(report.pipelinePath),
          pipeFile.errorString(), report.pipelinePath, 0, {}, -1, {}, true});
      report.exitCode = computeExitCode(report);
      finalizeCheckStatuses(&report);
      return report;
    }
    QString importErr;
    if (!pipelineRegistry.importFromToml(QString::fromUtf8(pipeFile.readAll()), true, &importErr)) {
      report.launchSucceeded = false;
      report.summaryStatus = QStringLiteral("error");
      report.findings.append(BatchFinding{
          QStringLiteral("GL-PIPE-002"), QStringLiteral("PipelineParseFailed"),
          BatchCheckKind::Pipeline, BatchSeverity::Critical,
          QStringLiteral("Invalid EventPoint pipeline TOML: %1").arg(importErr),
          {}, report.pipelinePath, 0, {}, -1, {}, true});
      report.exitCode = computeExitCode(report);
      finalizeCheckStatuses(&report);
      return report;
    }
  }

  gridlock::GdbRankCoordinator coordinator;
  QString envErr;
  if (!coordinator.validateLaunchEnvironment(config.ranks, &envErr)) {
    report.launchSucceeded = false;
    report.summaryStatus = QStringLiteral("error");
    report.findings.append(BatchFinding{
        QStringLiteral("GL-ENV-001"), QStringLiteral("InvalidLaunchEnvironment"),
        BatchCheckKind::TargetCrash, BatchSeverity::Critical,
        envErr.isEmpty() ? QStringLiteral("GDB/MPI launch environment preflight failed.") : envErr,
        {}, {}, 0, {}, -1, {}, true});
    report.exitCode = computeExitCode(report);
    finalizeCheckStatuses(&report);
    return report;
  }

  const bool hadPrevPmpiEnv = qEnvironmentVariableIsSet("GRIDLOCK_ENABLE_PMPI_SIDECAR");
  const QByteArray prevPmpiEnv = qgetenv("GRIDLOCK_ENABLE_PMPI_SIDECAR");
  const bool hadPrevMemtrackEnv = qEnvironmentVariableIsSet("GRIDLOCK_MEMTRACK_SO");
  const QByteArray prevMemtrackEnv = qgetenv("GRIDLOCK_MEMTRACK_SO");
  auto restoreEnvGuard = qScopeGuard([&]() {
    if (hadPrevPmpiEnv) qputenv("GRIDLOCK_ENABLE_PMPI_SIDECAR", prevPmpiEnv);
    else qunsetenv("GRIDLOCK_ENABLE_PMPI_SIDECAR");
    if (hadPrevMemtrackEnv) qputenv("GRIDLOCK_MEMTRACK_SO", prevMemtrackEnv);
    else qunsetenv("GRIDLOCK_MEMTRACK_SO");
  });

  if (enabledSet.contains(QStringLiteral("mpi")) && !MpiQueueAnalyzer::resolvePmpiLibraryPath().isEmpty()) {
    qputenv("GRIDLOCK_ENABLE_PMPI_SIDECAR", "1");
  }
  const bool hasSanitizerRuntime = targetUsesSanitizerRuntime(targetAbs);
  if (enabledSet.contains(QStringLiteral("leaks")) && !hasSanitizerRuntime) {
    (void)ProcSmapsCollector::syncPreloadTrackerEnvironment(true);
  } else {
    qunsetenv("GRIDLOCK_MEMTRACK_SO");
  }

  coordinator.clearBreakpoints();
  coordinator.setTargetExecutionContext(
      config.programArgs.isEmpty() ? QString() : formatShellQuotedArgs(config.programArgs),
      QDir::currentPath());
  for (const auto& ep : pipelineRegistry.allEventPoints()) {
    armEventPointOnCoordinator(coordinator, ep);
  }

  DeadlockAnalyzer deadlockAnalyzer(&coordinator);
  MpiCollectiveAnalyzer collectiveAnalyzer(&coordinator);
  MpiQueueAnalyzer queueAnalyzer(&coordinator);

  ActionPipeline pipeline(&pipelineRegistry);
  pipeline.setCoordinator(&coordinator);

  QHash<int, QVector<StackFrameEntry>> latestStacksByRank;
  QHash<uint64_t, BatchPipelineEventSummary> pipelineSummaryById;
  for (const auto& ep : pipelineRegistry.allEventPoints()) {
    BatchPipelineEventSummary s;
    s.displayCode = ep.displayCode;
    s.type = core::execution::eventPointTypeToString(ep.type);
    s.target = ep.target;
    pipelineSummaryById.insert(ep.id, s);
  }

  ActionExecutionHooks hooks;
  hooks.logMessage = [&](int rank, const QString& /*target*/, const QString& expandedLog) {
    report.stdoutText.append(QStringLiteral("[PIPELINE Rank %1] %2\n").arg(rank).arg(expandedLog));
  };
  hooks.captureStack = [&](int rank, int /*threadId*/) {
    QStringList out;
    const auto frames = latestStacksByRank.value(rank);
    for (const auto& fr : frames) {
      out.append(QStringLiteral("%1 (%2:%3)").arg(fr.function, fr.file).arg(fr.line));
    }
    return out;
  };
  hooks.runDebuggerCommands = [&](int rank, const QStringList& cmds) {
    for (const QString& cmd : cmds) coordinator.sendCommand(rank, cmd);
  };
  pipeline.setHooks(std::move(hooks));

  QElapsedTimer wallTimer;
  wallTimer.start();
  QEventLoop loop;
  m_cancelRequested = false;
  m_activeLoop = &loop;
  auto clearLoopGuard = qScopeGuard([this]() { m_activeLoop = nullptr; });
  bool finished = false;
  bool settleScheduled = false;
  QSet<int> exitedRanks;
  QMap<int, int> rankExitCodes;
  QSet<int> crashedRanks;

  auto scheduleSettleQuit = [&](int delayMs) {
    if (finished || settleScheduled) return;
    settleScheduled = true;
    QTimer::singleShot(delayMs, &loop, [&]() {
      if (!finished) {
        finished = true;
        loop.quit();
      }
    });
  };

  QObject::connect(&coordinator, &IBackendCoordinator::programOutputReceived, &loop,
                   [&](int /*rank*/, const QString& text, bool isErr) {
                     if (isErr) report.stderrText.append(text);
                     else report.stdoutText.append(text);
                     inspectOutputChunk(text, isErr, enabledSet, &report);
                   });
  QObject::connect(&coordinator, &IBackendCoordinator::targetOutputReceived, &loop,
                   [&](const QString& cat, const QString& text) {
                     const bool isErr = (cat == QLatin1String("stderr"));
                     if (isErr) report.stderrText.append(text);
                     else report.stdoutText.append(text);
                     inspectOutputChunk(text, isErr, enabledSet, &report);
                   });
  QObject::connect(&coordinator, &IBackendCoordinator::debuggerConsoleOutput, &loop,
                   [&](int /*rank*/, const QString& text, bool isErr) {
                     if (isErr) {
                       report.stderrText.append(text + QLatin1Char('\n'));
                       inspectOutputChunk(text, true, enabledSet, &report);
                     }
                   });
  QObject::connect(&coordinator, &IBackendCoordinator::sessionErrorOccurred, &loop,
                   [&](const QString& errMsg) {
                     report.launchSucceeded = false;
                     appendUniqueFinding(&report, BatchFinding{
                         QStringLiteral("GL-LAUNCH-001"), QStringLiteral("SessionError"),
                         BatchCheckKind::TargetCrash, BatchSeverity::Critical,
                         errMsg, {}, {}, 0, {}, -1, {}, true});
                     scheduleSettleQuit(50);
                   });
  QObject::connect(&coordinator, &gridlock::GdbRankCoordinator::rankProcessCrashed, &loop,
                   [&](int rankId, const QString& reason) {
                     crashedRanks.insert(rankId);
                     appendUniqueFinding(&report, BatchFinding{
                         QStringLiteral("GL-CRASH-001"), QStringLiteral("RankProcessCrashed"),
                         BatchCheckKind::TargetCrash, BatchSeverity::Critical,
                         QStringLiteral("Rank %1 terminated unexpectedly: %2").arg(rankId).arg(reason),
                         {}, {}, 0, {}, rankId, {rankId}, true});
                     scheduleSettleQuit(100);
                   });
  QObject::connect(&coordinator, &IBackendCoordinator::stackTraceUpdated, &loop,
                   [&](int rankId, const QVector<StackFrameEntry>& frames) {
                     latestStacksByRank[rankId] = frames;
                     if (enabledSet.contains(QStringLiteral("openmp"))) {
                       QHash<int, QVector<StackFrameEntry>> perThread;
                       perThread.insert(rankId + 1, frames);
                       const auto ompRep = OmpConcurrencyAnalyzer::analyze(OmpdSnapshot{}, {}, perThread);
                       for (const auto& dl : ompRep.deadlocks) {
                         appendUniqueFinding(&report, BatchFinding{
                             QStringLiteral("GL-OMP-001"), QStringLiteral("OpenMpDeadlockDetected"),
                             BatchCheckKind::OpenMp, BatchSeverity::Critical,
                             dl.title, dl.summary, dl.sourceFile, dl.sourceLine, {},
                             rankId, dl.involvedThreadIds, true});
                       }
                     }
                   });
  QObject::connect(&coordinator, &gridlock::GdbRankCoordinator::localsUpdated, &loop,
                   [&](int rankId, const QJsonArray& locals) {
                     if (!enabledSet.contains(QStringLiteral("fp"))) return;
                     for (const auto& v : locals) {
                       const QJsonObject obj = v.toObject();
                       const QString name = obj.value(QStringLiteral("name")).toString();
                       const QString type = obj.value(QStringLiteral("type")).toString();
                       const QString val = obj.value(QStringLiteral("value")).toString();
                       const auto diag = FloatingPointDiagnostics::analyzeVariableFpDiagnostic(name, type, val);
                       if (diag.has_value() &&
                           (diag->valueKind == FpValueKind::NaN ||
                            diag->valueKind == FpValueKind::PosInf ||
                            diag->valueKind == FpValueKind::NegInf ||
                            diag->valueKind == FpValueKind::Subnormal)) {
                         appendUniqueFinding(&report, BatchFinding{
                             QStringLiteral("GL-FP-002"), QStringLiteral("FloatingPointAnomaly"),
                             BatchCheckKind::FloatingPoint,
                             diag->valueKind == FpValueKind::Subnormal ? BatchSeverity::Warning : BatchSeverity::Error,
                             QStringLiteral("Rank %1 variable '%2' %3: %4")
                                 .arg(rankId).arg(name, diag->badge, diag->message),
                             {}, {}, diag->lineNumber, {}, rankId, {rankId},
                             diag->valueKind != FpValueKind::Subnormal});
                       }
                     }
                   });

  if (enabledSet.contains(QStringLiteral("deadlock"))) {
    QObject::connect(&deadlockAnalyzer, &DeadlockAnalyzer::waitCycleDetected, &loop,
                     [&](const QVector<int>& ranks, const QString& summary) {
                       appendUniqueFinding(&report, BatchFinding{
                           QStringLiteral("GL-DLK-001"), QStringLiteral("MpiWaitCycleDeadlock"),
                           BatchCheckKind::Deadlock, BatchSeverity::Critical,
                           QStringLiteral("MPI point-to-point wait cycle detected"),
                           summary, {}, 0, {}, ranks.isEmpty() ? -1 : ranks.first(), ranks, true});
                       scheduleSettleQuit(250);
                     });
    QObject::connect(&deadlockAnalyzer, &DeadlockAnalyzer::collectiveDivergenceDetected, &loop,
                     [&](const QString& summary) {
                       appendUniqueFinding(&report, BatchFinding{
                           QStringLiteral("GL-DLK-002"), QStringLiteral("MpiCollectiveDivergence"),
                           BatchCheckKind::Deadlock, BatchSeverity::Critical,
                           QStringLiteral("MPI collective divergence detected across ranks"),
                           summary, {}, 0, {}, -1, {}, true});
                       scheduleSettleQuit(250);
                     });
    QObject::connect(&deadlockAnalyzer, &DeadlockAnalyzer::openMpDeadlockDetected, &loop,
                     [&](const OmpDeadlockFinding& finding) {
                       if (enabledSet.contains(QStringLiteral("openmp")) ||
                           enabledSet.contains(QStringLiteral("deadlock"))) {
                         appendUniqueFinding(&report, BatchFinding{
                             QStringLiteral("GL-OMP-001"), QStringLiteral("OpenMpDeadlockDetected"),
                             BatchCheckKind::OpenMp, BatchSeverity::Critical,
                             finding.title, finding.summary, finding.sourceFile, finding.sourceLine,
                             {}, -1, finding.involvedThreadIds, true});
                       }
                       scheduleSettleQuit(250);
                     });
  }

  QObject::connect(&coordinator, &gridlock::GdbRankCoordinator::gdbOutputReceived, &loop,
                   [&](int rankId, const QString& line) {
                     if (line.startsWith(QLatin1String("=thread-group-exited")) ||
                         (line.startsWith(QLatin1String("*stopped")) && line.contains(QLatin1String("reason=\"exited")))) {
                       static const QRegularExpression exitCodeRe(QStringLiteral("exit-code=\"([^\"]+)\""));
                       if (const auto m = exitCodeRe.match(line); m.hasMatch()) {
                         bool ok = false;
                         const int code = m.captured(1).toInt(&ok, 0);
                         if (ok) rankExitCodes[rankId] = code;
                       } else if (!rankExitCodes.contains(rankId)) {
                         rankExitCodes[rankId] = 0;
                       }
                       if (line.contains(QLatin1String("reason=\"exited-signalled\""))) {
                         crashedRanks.insert(rankId);
                         appendUniqueFinding(&report, BatchFinding{
                             QStringLiteral("GL-CRASH-001"), QStringLiteral("RankSignalledExit"),
                             BatchCheckKind::TargetCrash, BatchSeverity::Critical,
                             QStringLiteral("Rank %1 terminated by fatal signal").arg(rankId),
                             line, {}, 0, {}, rankId, {rankId}, true});
                       }
                       return;
                     }
                     if (line.startsWith(QLatin1String("*stopped")) &&
                         line.contains(QLatin1String("reason=\"signal-received\""))) {
                       static const QRegularExpression sigRe(QStringLiteral("signal-name=\"([^\"]+)\""));
                       const auto sm = sigRe.match(line);
                       const QString sigName = sm.hasMatch() ? sm.captured(1) : QStringLiteral("UNKNOWN");
                       if (sigName == QLatin1String("SIGINT") || sigName == QLatin1String("SIGSTOP") ||
                           sigName == QLatin1String("SIGTRAP")) {
                         return;
                       }
                       crashedRanks.insert(rankId);
                       if (sigName == QLatin1String("SIGFPE") && enabledSet.contains(QStringLiteral("fp"))) {
                         const auto rep = FloatingPointDiagnostics::parseSigfpeStop(
                             rankId, line, std::nullopt, core::hpc::CpuArch::Unknown);
                         appendUniqueFinding(&report, BatchFinding{
                             QStringLiteral("GL-FP-001"), QStringLiteral("FloatingPointExceptionSigfpe"),
                             BatchCheckKind::FloatingPoint, BatchSeverity::Critical,
                             QStringLiteral("Rank %1 raised SIGFPE (%2)").arg(rankId).arg(rep.exceptionSummary),
                             line, rep.filePath, rep.lineNumber, rep.functionName,
                             rankId, {rankId}, true});
                       } else {
                         const auto stopEval = gridlock::mi::evaluateStoppedMiRecord(line, false, false);
                         appendUniqueFinding(&report, BatchFinding{
                             QStringLiteral("GL-CRASH-001"), QStringLiteral("FatalSignalReceived"),
                             BatchCheckKind::TargetCrash, BatchSeverity::Critical,
                             QStringLiteral("Rank %1 received fatal signal %2").arg(rankId).arg(sigName),
                             line, stopEval.resolvedFile, stopEval.line, stopEval.func,
                             rankId, {rankId}, true});
                       }
                       scheduleSettleQuit(150);
                     }
                   });

  QObject::connect(&coordinator, &IBackendCoordinator::rankStopped, &loop,
                   [&](int rankId, int threadId, const QString& stopReason,
                       const QString& file, int lineNum, const QString& func, uint64_t /*pc*/) {
                     if (!stopReason.contains(QLatin1String("breakpoint")) &&
                         !stopReason.contains(QLatin1String("watchpoint"))) {
                       return;
                     }
                     SessionRuntimeContext rtCtx;
                     rtCtx.backend = core::execution::DebuggerBackendKind::GdbMi3;
                     rtCtx.hasAttachedRankPid = true;
                     rtCtx.isRemoteTarget = false;
                     rtCtx.activeRankCount = config.ranks;
                     const QString baseFile = QFileInfo(file).fileName();
                     for (const auto& ep : pipelineRegistry.allEventPoints()) {
                       if (!ep.enabled) continue;
                       bool matches = false;
                       if ((ep.type == EventPointType::SourceBreakpoint ||
                            ep.type == EventPointType::Tracepoint ||
                            ep.type == EventPointType::Timepoint) &&
                           ep.line > 0 && ep.line == lineNum &&
                           (!ep.file.isEmpty() && (ep.file == file || QFileInfo(ep.file).fileName() == baseFile))) {
                         matches = true;
                       } else if ((ep.type == EventPointType::SymbolicBreakpoint ||
                                   ep.type == EventPointType::Tracepoint ||
                                   ep.type == EventPointType::Timepoint) &&
                                  !ep.symbol.trimmed().isEmpty() &&
                                  (func == ep.symbol || func.startsWith(ep.symbol + QLatin1Char('(')))) {
                         matches = true;
                       } else if (ep.type == EventPointType::Watchpoint &&
                                  stopReason.contains(QLatin1String("watchpoint"))) {
                         matches = true;
                       }
                       if (!matches) continue;
                       TriggerContext tCtx;
                       tCtx.rank = rankId;
                       tCtx.threadId = threadId > 0 ? threadId : 1;
                       tCtx.file = file;
                       tCtx.line = lineNum;
                       tCtx.function = func;
                       const auto res = pipeline.processHit(ep.id, tCtx, rtCtx);
                       if (res.fired) {
                         auto& sum = pipelineSummaryById[ep.id];
                         sum.hitCount = res.hitNumber;
                         if (!sum.triggeredRanks.contains(rankId)) sum.triggeredRanks.append(rankId);
                         for (const auto act : res.executedActions) {
                           const QString actName = eventActionKindLabel(act);
                           if (!sum.executedActions.contains(actName)) sum.executedActions.append(actName);
                         }
                         if (!res.historyRecord.formattedLog.isEmpty()) {
                           sum.logs.append(res.historyRecord.formattedLog);
                         }
                         for (uint64_t enabledId : res.enabledEventPointIds) {
                           if (const auto depSpec = pipelineRegistry.eventPoint(enabledId)) {
                             armEventPointOnCoordinator(coordinator, *depSpec);
                           }
                         }
                       }
                     }
                     if (!crashedRanks.contains(rankId) && !report.timedOut) {
                       QTimer::singleShot(80, &loop, [&, rankId]() {
                         if (!finished && !crashedRanks.contains(rankId) && !report.timedOut) {
                           coordinator.continueExecution(rankId + 1);
                         }
                       });
                     }
                   });

  QObject::connect(&coordinator, &gridlock::GdbRankCoordinator::rankStateChanged, &loop,
                   [&](int rankId, const RankState& st) {
                     if (st.isExited()) {
                       exitedRanks.insert(rankId);
                       if (exitedRanks.size() >= config.ranks) {
                         scheduleSettleQuit(100);
                       }
                     }
                   });

  QTimer pmpiPollTimer(&loop);
  if (enabledSet.contains(QStringLiteral("mpi"))) {
    pmpiPollTimer.setInterval(200);
    QObject::connect(&pmpiPollTimer, &QTimer::timeout, &loop, [&]() {
      const QString prefix = coordinator.activePmpiShmPrefix();
      if (!prefix.isEmpty()) {
        (void)queueAnalyzer.ingestSharedMemorySession(prefix, config.ranks);
      }
    });
    pmpiPollTimer.start();
  }

  QTimer timeoutTimer(&loop);
  timeoutTimer.setSingleShot(true);
  QObject::connect(&timeoutTimer, &QTimer::timeout, &loop, [&]() {
    if (finished) return;
    report.timedOut = true;
    coordinator.haltAll();
    const QString prefix = coordinator.activePmpiShmPrefix();
    if (!prefix.isEmpty() && enabledSet.contains(QStringLiteral("mpi"))) {
      (void)queueAnalyzer.ingestSharedMemorySession(prefix, config.ranks);
    }
    appendUniqueFinding(&report, BatchFinding{
        QStringLiteral("GL-TIMEOUT-001"), QStringLiteral("BatchExecutionTimeout"),
        BatchCheckKind::Timeout, BatchSeverity::Critical,
        QStringLiteral("Batch execution timed out after %1 second(s) across %2 rank(s)")
            .arg(report.timeoutSeconds).arg(config.ranks),
        {}, {}, 0, {}, -1, {}, true});
    scheduleSettleQuit(500);
  });
  timeoutTimer.start(std::chrono::seconds(report.timeoutSeconds));

  coordinator.launchParallelSession(targetAbs, config.ranks);
  if (!finished && !m_cancelRequested && report.launchSucceeded) {
    loop.exec();
  }
  timeoutTimer.stop();
  pmpiPollTimer.stop();

  const QString finalPrefix = coordinator.activePmpiShmPrefix();
  if (!finalPrefix.isEmpty() && enabledSet.contains(QStringLiteral("mpi"))) {
    (void)queueAnalyzer.ingestSharedMemorySession(finalPrefix, config.ranks);
  }

  // Harvest analyzer findings from MPI collective, queue, and RMA trackers.
  if (enabledSet.contains(QStringLiteral("mpi"))) {
    if (collectiveAnalyzer.hasCollectiveMismatch()) {
      appendUniqueFinding(&report, BatchFinding{
          QStringLiteral("GL-MPI-001"), QStringLiteral("MpiCollectiveAlignmentMismatch"),
          BatchCheckKind::Mpi, BatchSeverity::Error,
          QStringLiteral("MPI collective alignment mismatch detected across ranks"),
          {}, {}, 0, {}, -1, {}, true});
    }
    const auto qSnap = queueAnalyzer.snapshot();
    for (const auto& d : qSnap.diagnostics) {
      const bool isLeak = (d.kind == core::MpiQueueDiagnosticKind::OrphanedRequest ||
                           d.kind == core::MpiQueueDiagnosticKind::OverwrittenRequest);
      appendUniqueFinding(&report, BatchFinding{
          isLeak ? QStringLiteral("GL-MPI-003") : QStringLiteral("GL-MPI-002"),
          isLeak ? QStringLiteral("MpiRequestLeakOrOverwrite") : QStringLiteral("MpiQueueMismatch"),
          isLeak && enabledSet.contains(QStringLiteral("leaks")) ? BatchCheckKind::Leaks : BatchCheckKind::Mpi,
          BatchSeverity::Error,
          d.summary.isEmpty() ? d.status : d.summary,
          {}, d.callsiteFile, d.callsiteLine, {}, d.rank,
          d.peer >= 0 ? QVector<int>{d.rank, d.peer} : QVector<int>{d.rank}, true});
    }
    for (const auto& cf : qSnap.collectiveFindings) {
      if (!cf.isError) continue;
      appendUniqueFinding(&report, BatchFinding{
          QStringLiteral("GL-MPI-004"), QStringLiteral("MpiCollectiveSemanticViolation"),
          BatchCheckKind::Mpi, BatchSeverity::Error,
          cf.summary, cf.detail, {}, 0, {}, -1, cf.involvedRanks, true});
    }
    for (const auto& rma : qSnap.rmaReport.findings) {
      if (!rma.isError) continue;
      const bool isLeak = (rma.kind == core::mpi::MpiRmaAuditKind::LeakedWindowAtFinalize);
      appendUniqueFinding(&report, BatchFinding{
          isLeak ? QStringLiteral("GL-MPI-005") : QStringLiteral("GL-MPI-006"),
          isLeak ? QStringLiteral("MpiRmaWindowLeak") : QStringLiteral("MpiRmaViolation"),
          isLeak && enabledSet.contains(QStringLiteral("leaks")) ? BatchCheckKind::Leaks : BatchCheckKind::Mpi,
          BatchSeverity::Error, rma.summary, rma.targetLabel, {}, 0, {}, rma.primaryRank, rma.involvedRanks, true});
    }
  }

  for (auto it = rankExitCodes.constBegin(); it != rankExitCodes.constEnd(); ++it) {
    if (it.value() != 0) {
      appendUniqueFinding(&report, BatchFinding{
          QStringLiteral("GL-CRASH-002"), QStringLiteral("NonZeroExitCode"),
          BatchCheckKind::TargetCrash, BatchSeverity::Error,
          QStringLiteral("Rank %1 exited with non-zero exit code %2").arg(it.key()).arg(it.value()),
          {}, {}, 0, {}, it.key(), {it.key()}, true});
    }
  }

  if (!config.exportMiTracePath.trimmed().isEmpty()) {
    QString traceErr;
    if (!coordinator.exportSanitizedMiTraceToFile(config.exportMiTracePath.trimmed(), &traceErr)) {
      appendUniqueFinding(&report, BatchFinding{
          QStringLiteral("GL-TRACE-001"), QStringLiteral("MiTraceExportFailed"),
          BatchCheckKind::TargetCrash, BatchSeverity::Error,
          QStringLiteral("Failed to export MI trace to '%1': %2")
              .arg(config.exportMiTracePath.trimmed(), traceErr),
          {}, {}, 0, {}, -1, {}, true});
    }
  }

  coordinator.stopAll(true);

  const auto allEps = pipelineRegistry.allEventPoints();
  for (const auto& ep : allEps) {
    if (pipelineSummaryById.contains(ep.id)) {
      report.pipelineEvents.append(pipelineSummaryById.value(ep.id));
    }
  }

  bool anyNonZeroExit = false;
  for (const int code : std::as_const(rankExitCodes)) {
    if (code != 0) { anyNonZeroExit = true; break; }
  }
  report.targetExitedCleanly = report.launchSucceeded && !report.timedOut && !m_cancelRequested &&
                               crashedRanks.isEmpty() && !anyNonZeroExit &&
                               exitedRanks.size() >= config.ranks;
  report.durationMs = wallTimer.elapsed();
  report.exitCode = computeExitCode(report);
  report.summaryStatus = report.timedOut
                             ? QStringLiteral("timeout")
                             : (report.exitCode == 0 ? QStringLiteral("passed") : QStringLiteral("failed"));
  finalizeCheckStatuses(&report);
  return report;
}

void BatchRunner::requestCancel() {
  m_cancelRequested = true;
  if (auto* loop = qobject_cast<QEventLoop*>(m_activeLoop.data())) {
    loop->quit();
  }
}

}  // namespace gridlock::cli
