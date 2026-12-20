/// @file BatchLuaRunner.hpp
/// @brief Headless Lua-scriptable batch runner (`--batch-script <script.lua>`).

#pragma once

#include "BatchReportExporter.hpp"

#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace gridlock::cli {

class BatchLuaSession;

/// @brief Execution options for `BatchLuaRunner::run()`.
struct BatchLuaOptions {
  QString scriptPath;
  QStringList scriptArgs;
  int defaultTimeoutMs = 30000;
  int watchdogTimeoutMs = 5000;
  int maxInstructionsPerTurn = 5'000'000;
  std::function<void(const QString&)> stdoutSink;
  std::function<void(const QString&)> stderrSink;
};

/// @brief Final outcome returned by `BatchLuaRunner::run()`.
struct BatchLuaResult {
  int exitCode = 0;
  bool ok = true;
  bool timedOut = false;
  bool exitedExplicitly = false;
  QString errorMessage;
  QString stdoutText;
  QString stderrText;
  BatchReport report;
};

/// @brief Executes a user-supplied Lua automation script in pure headless batch mode.
///
/// Exposes the `batch.*` API for project builds, GDB/MPI launching, breakpoint inspection
/// callbacks, stdout/stderr streaming, JSON/text file output, and structured report export,
/// with guaranteed RAII teardown of all spawned build and debugger processes.
class BatchLuaRunner : public QObject {
  Q_OBJECT

 public:
  explicit BatchLuaRunner(QObject* parent = nullptr);
  ~BatchLuaRunner() override;

  /// @brief Runs `options.scriptPath` synchronously and returns exit code and captured output.
  [[nodiscard]] BatchLuaResult run(const BatchLuaOptions& options);

  /// @brief Requests cooperative cancellation (for example from SIGTERM/SIGINT), stopping child processes.
  void requestCancel();

 private:
  BatchLuaSession* m_activeSession = nullptr;
  bool m_cancelRequested = false;
};

}  // namespace gridlock::cli
