/// @file BatchLuaSession.hpp
/// @brief Internal RAII debug/build session backend powering `BatchLuaRunner` and `batch.*` Lua hooks.

#pragma once

#include "BatchReportExporter.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QMap>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>
#include <memory>

class QEventLoop;

namespace gridlock::cli {

/// @brief Outcome of `batch.build(opts)`.
struct BatchBuildResult {
  bool ok = false;
  int exitCode = -1;
  QString stdoutText;
  QString stderrText;
  QString errorMessage;
};

/// @brief Launch parameters passed to `batch.launch(opts)`.
struct BatchLaunchSpec {
  QString program;
  QStringList args;
  QString workingDir;
  QHash<QString, QString> envVars;
  int ranks = 1;
  int timeoutMs = 30000;
  bool trapFpe = false;
};

/// @brief Registered `batch.on_break(location, callback, opts)` rule.
struct BatchBreakpointRule {
  int id = 0;
  QString location;
  QString file;
  int line = 0;
  QString symbol;
  QString condition;
  QSet<int> rankFilter;
  bool once = false;
  bool enabled = true;
  int hitCount = 0;
  int luaCallbackRef = -1;
};

/// @brief Stop event queued from `GdbRankCoordinator::rankStopped` for safe outer-loop Lua dispatch.
struct BatchStopEvent {
  int rank = 0;
  int threadId = 1;
  QString reason;
  QString file;
  int line = 0;
  QString function;
  uint64_t pc = 0;
};

/// @brief Outcome of `batch.run()` / `batch.continue()`.
struct BatchRunStatus {
  bool ok = true;
  bool exited = false;
  bool timedOut = false;
  bool stoppedByScript = false;
  int targetExitCode = 0;
  QString stdoutText;
  QString stderrText;
  QString errorMessage;
};

/// @brief Post-callback control directive returned by a breakpoint handler.
enum class BatchStopAction {
  Continue,
  Step,
  Stop,
};

/// @brief Owns child build processes and `GdbRankCoordinator` with guaranteed RAII teardown.
class BatchLuaSession {
 public:
  static constexpr int kMaxSafeMemoryReadBytes = 65536;

  BatchLuaSession();
  ~BatchLuaSession();

  BatchLuaSession(const BatchLuaSession&) = delete;
  BatchLuaSession& operator=(const BatchLuaSession&) = delete;

  /// @brief Runs a project build subprocess and returns captured stdout/stderr/exit status.
  BatchBuildResult runBuild(const QString& dir,
                            const QString& command,
                            const QString& profile,
                            const QStringList& args,
                            const QHash<QString, QString>& envVars,
                            int timeoutMs);

  /// @brief Validates and stages target launch parameters (spawning deferred until `runOrContinue`).
  bool configureLaunch(const BatchLaunchSpec& spec, QString* errorOut);

  /// @brief Registers a breakpoint rule and arms it immediately if a coordinator is active.
  int addBreakpointRule(BatchBreakpointRule rule);

  /// @brief Runs or resumes execution, invoking `onStop` for every matching breakpoint stop.
  using StopDispatcher = std::function<BatchStopAction(const BatchStopEvent& ev,
                                                       const QVector<int>& matchingRuleIndices,
                                                       bool* outAbort)>;
  BatchRunStatus runOrContinue(bool resumeExisting, const StopDispatcher& onStop);

  /// @brief Terminates active debug and build processes immediately.
  void stopSession();

  /// @brief Signals cooperative cancellation from SIGTERM/SIGINT or watchdog.
  void requestCancel();

  [[nodiscard]] bool isCancelled() const noexcept { return m_cancelled; }
  [[nodiscard]] int rankCount() const noexcept { return m_launchSpec.ranks; }
  [[nodiscard]] const BatchReport& report() const noexcept { return m_report; }
  [[nodiscard]] QVector<BatchBreakpointRule>& breakpointRules() noexcept { return m_breakpoints; }

  // Synchronous-over-QEventLoop inspection helpers invoked from `ctx:*` inside callbacks.
  bool evalExpression(int rank, const QString& expr, QString* outValue, QString* outError);
  QJsonArray queryLocals(int rank);
  QVector<StackFrameEntry> queryBacktrace(int rank, int maxDepth);
  QJsonArray queryRegisters(int rank);
  bool readMemoryBytes(int rank, uint64_t address, int length, QByteArray* outBytes, QString* outError);

  /// @brief Exports `m_report` as `json`, `sarif`, `junit`, or `html`.
  bool exportReport(const QString& path, const QString& format, QString* errorOut) const;

 private:
  bool startCoordinator(QString* errorOut);
  void armBreakpointOnCoordinator(const BatchBreakpointRule& rule);
  void disarmBreakpointOnCoordinator(const BatchBreakpointRule& rule);
  [[nodiscard]] QVector<int> matchRulesForStop(const BatchStopEvent& ev) const;
  void populateReportMetadata();

  BatchLaunchSpec m_launchSpec;
  bool m_launchConfigured = false;
  bool m_sessionStarted = false;
  bool m_pausedByScript = false;
  bool m_cancelled = false;
  int m_nextBreakpointId = 1;

  std::unique_ptr<gridlock::GdbRankCoordinator> m_coordinator;
  QPointer<QProcess> m_activeBuildProcess;
  QPointer<QEventLoop> m_activeLoop;

  QVector<BatchBreakpointRule> m_breakpoints;
  QQueue<BatchStopEvent> m_pendingStops;
  QSet<int> m_exitedRanks;
  QSet<int> m_crashedRanks;
  QMap<int, int> m_rankExitCodes;
  QHash<int, QJsonArray> m_latestLocals;
  QHash<int, QVector<StackFrameEntry>> m_latestStacks;
  QHash<int, QJsonArray> m_latestRegisters;

  QString m_targetStdout;
  QString m_targetStderr;
  QString m_sessionError;
  BatchReport m_report;
};

}  // namespace gridlock::cli
