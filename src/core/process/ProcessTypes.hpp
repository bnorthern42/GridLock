/**
 * @file ProcessTypes.hpp
 * @brief Value types, trust/locale policies, and request/result contracts for `IProcessRunner`.
 */

#pragma once

#include <QByteArray>
#include <QMap>
#include <QProcess>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>

namespace gridlock::core::process {

/// @brief Trust enforcement policy evaluated before spawning an external subprocess.
enum class ProcessTrustPolicy {
  /// @brief Read-only system diagnostic tool (e.g., `objdump`, `cali-query`, `squeue`) allowed without workspace trust.
  SystemToolReadOnly = 0,
  /// @brief Workspace-scoped tool or mutating command requiring `isWorkspaceTrusted(workspaceRoot)`.
  WorkspaceTrustedRequired = 1,
  /// @brief Read-only Git command hardened with safe `-c` overrides and non-interactive environment.
  HardenedUntrustedGitReadOnly = 2,
};

/// @brief Locale environment policy applied to the child process.
enum class ProcessLocalePolicy {
  /// @brief Inherit the ambient user locale unchanged.
  Inherit = 0,
  /// @brief Force English diagnostics and dot decimals (`LC_MESSAGES=C`, `LC_NUMERIC=C`) while preserving UTF-8 `LC_CTYPE`.
  MachineParseUtf8 = 1,
  /// @brief Force strict ASCII `LC_ALL=C` for pure ASCII parsers.
  MachineParseCLocale = 2,
};

/// @brief Structured argv-only subprocess invocation request (zero shell interpolation).
struct ProcessRequest {
  /// @brief Executable path or bare command name (never a shell command string).
  QString program;
  /// @brief Explicit argument vector passed directly to `execve`.
  QStringList args;
  /// @brief Optional working directory for the child process.
  QString workingDir;
  /// @brief Workspace root used when evaluating `WorkspaceTrustedRequired`.
  QString workspaceRoot;
  /// @brief Optional bytes written to child stdin immediately after start, followed by EOF.
  QByteArray stdinBytes;
  /// @brief Additional or overridden environment variables applied on top of the ambient environment.
  QMap<QString, QString> extraEnv;
  /// @brief Workspace trust / Git hardening policy.
  ProcessTrustPolicy trustPolicy = ProcessTrustPolicy::SystemToolReadOnly;
  /// @brief Locale policy for deterministic parsing.
  ProcessLocalePolicy localePolicy = ProcessLocalePolicy::MachineParseUtf8;
  /// @brief Mandatory positive timeout in milliseconds (defaults to 10s).
  int timeoutMs = 10000;
  /// @brief Maximum retained stdout bytes before draining and flagging `truncated = true` (default 16 MiB).
  qint64 maxStdoutBytes = 16LL * 1024LL * 1024LL;
  /// @brief Maximum retained stderr bytes before draining and flagging `truncated = true` (default 16 MiB).
  qint64 maxStderrBytes = 16LL * 1024LL * 1024LL;
  /// @brief Merge stderr into stdout channel when true (matches `QProcess::MergedChannels`).
  bool mergeStderrIntoStdout = false;
  /// @brief Reject relative paths containing `/` and require either an absolute path or `PATH` resolution.
  bool requireAbsoluteOrPathResolved = true;
};

/// @brief Terminal outcome of an `IProcessRunner` invocation.
struct ProcessResult {
  /// @brief True if the child process started successfully.
  bool started = false;
  /// @brief True if the process exceeded `ProcessRequest::timeoutMs` and was terminated.
  bool timedOut = false;
  /// @brief True if canceled via `ProcessHandle::cancel()` or runner shutdown.
  bool canceled = false;
  /// @brief True if stdout or stderr exceeded its configured byte cap and was truncated.
  bool truncated = false;
  /// @brief True if execution was refused before spawn by `WorkspaceTrustedRequired`.
  bool trustBlocked = false;
  /// @brief Process exit code (meaningful when `started && !timedOut && !canceled && exitStatus == NormalExit`).
  int exitCode = -1;
  /// @brief Qt exit status (`NormalExit` vs `CrashExit`).
  QProcess::ExitStatus exitStatus = QProcess::CrashExit;
  /// @brief Captured stdout bytes (bounded by `maxStdoutBytes`).
  QByteArray stdoutBytes;
  /// @brief Captured stderr bytes (bounded by `maxStderrBytes`).
  QByteArray stderrBytes;
  /// @brief Human-readable diagnostic error message on failure, timeout, or trust refusal.
  QString errorString;

  /// @brief Convenience predicate: started, not timed out/canceled/trust-blocked, normal exit code 0.
  [[nodiscard]] bool succeeded() const noexcept {
    return started && !timedOut && !canceled && !trustBlocked &&
           exitStatus == QProcess::NormalExit && exitCode == 0;
  }
};

/// @brief Cancelable handle returned by `IProcessRunner::runAsync()`.
class ProcessHandle {
 public:
  using CancelFn = std::function<void()>;

  ProcessHandle() = default;
  explicit ProcessHandle(CancelFn cancelFn) : m_cancelFn(std::move(cancelFn)) {}
  ~ProcessHandle() = default;

  /// @brief Requests asynchronous cancellation of the running process group (idempotent).
  void cancel() {
    if (m_canceled) return;
    m_canceled = true;
    if (m_cancelFn) {
      CancelFn fn = std::move(m_cancelFn);
      fn();
    }
  }

  /// @brief Returns true if `cancel()` has been invoked on this handle.
  [[nodiscard]] bool isCanceled() const noexcept { return m_canceled; }

 private:
  CancelFn m_cancelFn;
  bool m_canceled = false;
};

}  // namespace gridlock::core::process
