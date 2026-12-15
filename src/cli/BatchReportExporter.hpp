/// @file BatchReportExporter.hpp
/// @brief Structured report model and SARIF v2.1.0, JUnit XML, and JSON exporters for `gridlock --batch`.

#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVector>

#include <cstdint>
#include <optional>

namespace gridlock::cli {

/// @brief Supported machine-readable report output formats for headless batch verification.
enum class BatchReportFormat {
  Json,
  Sarif,
  Junit,
};

/// @brief Diagnostic severity classification emitted in batch verification reports.
enum class BatchSeverity {
  Info,
  Warning,
  Error,
  Critical,
};

/// @brief Verification subsystem category associated with a batch finding.
enum class BatchCheckKind {
  Pipeline,
  Deadlock,
  Mpi,
  OpenMp,
  FloatingPoint,
  Leaks,
  TargetCrash,
  Timeout,
};

/// @brief Single diagnostic, hang, mismatch, leak, or crash finding captured during `--batch`.
struct BatchFinding {
  /// @brief Stable rule identifier (for example, `"GL-DLK-001"` or `"GL-MPI-001"`).
  QString ruleId;
  /// @brief Short human/SARIF rule name (for example, `"MpiDeadlockOrWaitCycle"`).
  QString ruleName;
  /// @brief Concise one-line diagnostic summary.
  QString message;
  /// @brief Extended multi-line diagnostic context or backtrace snippet.
  QString detail;
  /// @brief Source file path associated with the finding, if available.
  QString file;
  /// @brief Enclosing function symbol name, if available.
  QString function;
  /// @brief Sorted list of zero-based MPI ranks participating in this finding.
  QVector<int> involvedRanks;
  /// @brief Subsystem check category.
  BatchCheckKind category = BatchCheckKind::Deadlock;
  /// @brief Finding severity level.
  BatchSeverity severity = BatchSeverity::Error;
  /// @brief 1-based source line number (`0` if unavailable).
  int line = 0;
  /// @brief Primary zero-based MPI rank index (`-1` for cross-rank or global findings).
  int rank = -1;
  /// @brief True when this finding causes `gridlock --batch` to return a non-zero exit code.
  bool failure = true;

  BatchFinding() = default;
  BatchFinding(QString rule,
               QString name,
               BatchCheckKind cat,
               BatchSeverity sev,
               QString msg,
               QString det = {},
               QString f = {},
               int ln = 0,
               QString fn = {},
               int rk = -1,
               QVector<int> ranks = {},
               bool isFailure = true)
      : ruleId(std::move(rule)),
        ruleName(std::move(name)),
        message(std::move(msg)),
        detail(std::move(det)),
        file(std::move(f)),
        function(std::move(fn)),
        involvedRanks(std::move(ranks)),
        category(cat),
        severity(sev),
        line(ln),
        rank(rk),
        failure(isFailure) {}
};

/// @brief Summary of one `EventPointRegistry` rule executed through `ActionPipeline` in `--batch`.
struct BatchPipelineEventSummary {
  QString displayCode;
  QString type;
  QString target;
  uint64_t hitCount = 0;
  QVector<int> triggeredRanks;
  QStringList executedActions;
  QStringList logs;
};

/// @brief Complete execution and diagnostic report emitted by `BatchRunner::run()`.
struct BatchReport {
  QString toolName = QStringLiteral("GridLock");
  QString toolVersion;
  QString targetPath;
  QStringList targetArgs;
  int requestedRanks = 1;
  int timeoutSeconds = 30;
  QStringList enabledChecks;
  QString pipelinePath;
  QDateTime startedAtUtc;
  qint64 durationMs = 0;
  bool launchSucceeded = true;
  bool timedOut = false;
  bool targetExitedCleanly = false;
  int exitCode = 0;
  QString summaryStatus = QStringLiteral("passed");
  QString stdoutText;
  QString stderrText;
  QVector<BatchFinding> findings;
  QVector<BatchPipelineEventSummary> pipelineEvents;
  QHash<QString, QString> checkStatuses;
};

/// @brief Stateless serializer converting `BatchReport` into SARIF v2.1.0, JUnit XML, or JSON.
class BatchReportExporter {
 public:
  /// @brief Parses `"sarif"`, `"junit"`, or `"json"` (case-insensitive).
  [[nodiscard]] static std::optional<BatchReportFormat> parseFormat(QStringView text) noexcept;

  /// @brief Returns canonical lowercase format label (`"json"`, `"sarif"`, or `"junit"`).
  [[nodiscard]] static QString formatName(BatchReportFormat format);

  /// @brief Returns canonical check-domain string for `kind`.
  [[nodiscard]] static QString checkKindKey(BatchCheckKind kind);

  /// @brief Returns canonical severity string (`"info"`, `"warning"`, `"error"`, `"critical"`).
  [[nodiscard]] static QString severityName(BatchSeverity severity);

  /// @brief Serializes `report` to indented UTF-8 JSON.
  [[nodiscard]] static QByteArray toJson(const BatchReport& report);

  /// @brief Serializes `report` to OASIS SARIF v2.1.0 UTF-8 JSON.
  [[nodiscard]] static QByteArray toSarif(const BatchReport& report);

  /// @brief Serializes `report` to JUnit XML UTF-8 bytes.
  [[nodiscard]] static QByteArray toJunitXml(const BatchReport& report);

  /// @brief Renders `report` using the requested `format`.
  [[nodiscard]] static QByteArray render(const BatchReport& report, BatchReportFormat format);

  /// @brief Writes rendered report bytes atomically to `outputPath`, or to `stdout` when empty/`"-"`.
  [[nodiscard]] static bool writeToFileOrStdout(const BatchReport& report,
                                                BatchReportFormat format,
                                                const QString& outputPath,
                                                QString* outError = nullptr);
};

}  // namespace gridlock::cli
