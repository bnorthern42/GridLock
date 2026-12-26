/// @file BatchRunner.hpp
/// @brief Headless non-interactive `--batch` execution orchestrator for `EventPoint` pipelines,
///        deadlock/collective/OpenMP/FP/leak analyzers, and SARIF/JUnit/JSON reporting.

#pragma once

#include "BatchReportExporter.hpp"
#include "core/utils/CliParser.hpp"

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>

class IBackendCoordinator;

namespace gridlock::cli {

/// @brief Configuration parameters driving a single headless `BatchRunner::run()` invocation.
struct BatchRunConfig {
  QString targetPath;
  QStringList programArgs;
  int ranks = 1;
  int timeoutSeconds = 30;
  QString pipelinePath;
  QStringList checks;
  BatchReportFormat format = BatchReportFormat::Json;
  QString outputPath;
  QString exportMiTracePath;
};

/// @brief Non-interactive headless verification runner executed by `gridlock --batch`.
///
/// Runs without constructing `MainWindow` or desktop widgets, executing the target binary
/// under `GdbRankCoordinator` with `EventPointRegistry`/`ActionPipeline` rules and enabled
/// diagnostic analyzers (`deadlock`, `mpi`, `openmp`, `fp`, `leaks`).
class BatchRunner : public QObject {
  Q_OBJECT

 public:
  explicit BatchRunner(QObject* parent = nullptr);
  ~BatchRunner() override = default;

  /// @brief Builds a `BatchRunConfig` from validated `CliOptions`.
  [[nodiscard]] static BatchRunConfig configFromCliOptions(const core::utils::CliOptions& opts);

  /// @brief Returns all supported check domain names (`deadlock`, `mpi`, `openmp`, `fp`, `leaks`).
  [[nodiscard]] static QStringList allSupportedChecks();

  /// @brief Validates and normalizes `--checks` tokens (`all` expands to all 5 supported checks).
  [[nodiscard]] static QStringList normalizeChecks(const QStringList& rawChecks,
                                                   bool* ok = nullptr,
                                                   QString* outError = nullptr);

  /// @brief Scans target stdout/stderr chunk for sanitizer/LSan/UBSan/SIGFPE diagnostics into `report`.
  static void inspectOutputChunk(const QString& text,
                                 bool isStdErr,
                                 const QSet<QString>& enabledChecks,
                                 BatchReport* report);

  /// @brief Computes final batch exit code (`0` = pass, non-zero = failure/hang/deadlock/crash).
  [[nodiscard]] static int computeExitCode(const BatchReport& report);

  /// @brief Sanitizes pipeline debugger commands via `MiSanitizer` and dispatches safe commands through `IBackendCoordinator::sendDebuggerCommand`.
  /// @returns Number of commands accepted and dispatched; rejected commands are appended to `outRejected` if non-null.
  static int dispatchSanitizedActionCommands(IBackendCoordinator* coordinator,
                                             int rank,
                                             const QStringList& commands,
                                             QStringList* outRejected = nullptr);

  /// @brief Executes the headless batch run synchronously on a local `QEventLoop` and returns the report.
  [[nodiscard]] BatchReport run(const BatchRunConfig& config);

  /// @brief Requests cancellation of an in-flight `run()` loop (e.g. on SIGTERM/SIGINT) so child MPI/GDB processes shut down cleanly.
  void requestCancel();

 private:
  QPointer<QObject> m_activeLoop;
  bool m_cancelRequested = false;
};

}  // namespace gridlock::cli
