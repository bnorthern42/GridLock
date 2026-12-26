/**
 * @file TrustedProcessRunner.hpp
 * @brief Production `IProcessRunner` implementing workspace trust enforcement, POSIX process-group
 *        isolation (`setpgid` + `PR_SET_PDEATHSIG`), locale guards, bounded output caps, and safe teardown.
 */

#pragma once

#include "IProcessRunner.hpp"

#include <QProcess>
#include <QProcessEnvironment>

#include <functional>
#include <memory>

namespace gridlock::core::process {

/**
 * @class TrustedProcessRunner
 * @brief Concrete `IProcessRunner` backed by `QProcess`, `ConfigManager` workspace trust,
 *        and `GitCommandSafety` hardening.
 *
 * Non-QObject by design so it can be stack-allocated, embedded as a member, or accessed via
 * `sharedDefault()` without MOC overhead. Destroying a `TrustedProcessRunner` deterministically
 * cancels and reaps all in-flight async child process groups with zero dangling callbacks.
 */
class TrustedProcessRunner final : public IProcessRunner {
 public:
  using TrustCheckFn = std::function<bool(const QString& workspaceRoot)>;

  /// @brief Constructs a runner using `ConfigManager::instance().isWorkspaceTrusted` by default.
  explicit TrustedProcessRunner(TrustCheckFn trustOverride = {});
  ~TrustedProcessRunner() override;

  TrustedProcessRunner(const TrustedProcessRunner&) = delete;
  TrustedProcessRunner& operator=(const TrustedProcessRunner&) = delete;

  std::shared_ptr<ProcessHandle> runAsync(
      const ProcessRequest& request,
      std::function<void(ProcessResult)> onDone) override;

  [[nodiscard]] ProcessResult runBoundedSync(const ProcessRequest& request) override;

  [[nodiscard]] bool isWorkspaceTrusted(const QString& workspaceRoot) const override;

  /// @brief Returns the process-wide default `TrustedProcessRunner` instance.
  static TrustedProcessRunner& sharedDefault();

  /**
   * @brief Installs a POSIX post-fork modifier calling `setpgid(0, 0)` and (on Linux)
   *        `prctl(PR_SET_PDEATHSIG, SIGTERM)`. Safe to call on any `QProcess` before `start()`.
   */
  static void configureChildProcessGroup(QProcess* proc);

  /**
   * @brief Applies `ProcessLocalePolicy` to @p env without clobbering user `PATH` order.
   */
  static void applyLocalePolicy(QProcessEnvironment& env, ProcessLocalePolicy policy);

  /**
   * @brief Non-blocking process-group termination: sends `SIGTERM` to `-pgid`, waits @p graceMs
   *        asynchronously, escalates to `SIGKILL` on `-pgid` if still alive, and defers `deleteLater()`
   *        until `QProcess::finished` / `NotRunning`.
   */
  static void terminateProcessGroupAsync(QProcess* proc, qint64 pidOverride = 0, int graceMs = 250);

  /**
   * @brief Bounded synchronous process-group termination for destructors and worker-thread timeouts:
   *        sends `SIGTERM` to `-pgid`, waits up to @p graceMs, then escalates to `SIGKILL` on `-pgid`.
   */
  static void terminateProcessGroupSync(QProcess* proc,
                                        qint64 pidOverride = 0,
                                        int graceMs = 250,
                                        int killWaitMs = 500);

  /**
   * @brief Resolves @p program to an executable path while preserving user `PATH` order.
   *        Rejects NUL/control bytes and (when @p requireAbsoluteOrPathResolved is true) relative paths with `/`.
   */
  [[nodiscard]] static QString resolveProgramExecutable(const QString& program,
                                                        bool requireAbsoluteOrPathResolved = true);

 private:
  struct Impl;
  std::shared_ptr<Impl> m_impl;
};

}  // namespace gridlock::core::process
