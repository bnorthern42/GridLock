/**
 * @file IProcessRunner.hpp
 * @brief Pure-virtual, mockable subprocess execution seam shared across GridLock core, services, UI, and plugins.
 */

#pragma once

#include "ProcessTypes.hpp"

#include <QString>

#include <functional>
#include <memory>

namespace gridlock::core::process {

/**
 * @class IProcessRunner
 * @brief Abstract interface for trust-checked, bounded, process-group-isolated external tool execution.
 *
 * Interactive PTY terminals (`TerminalDockWidget`) and long-lived debugger sessions
 * (`GdbRankCoordinator`, `DapCoordinator`) are intentionally outside this one-shot/streaming
 * request interface; they reuse only the static process-group and teardown utilities on
 * `TrustedProcessRunner`.
 */
class IProcessRunner {
 public:
  virtual ~IProcessRunner() = default;

  /**
   * @brief Launches @p request asynchronously and invokes @p onDone exactly once on completion,
   *        timeout, cancellation, start failure, or trust refusal.
   * @return Cancelable `ProcessHandle` whose `cancel()` tears down the child process group safely.
   */
  virtual std::shared_ptr<ProcessHandle> runAsync(
      const ProcessRequest& request,
      std::function<void(ProcessResult)> onDone) = 0;

  /**
   * @brief Executes @p request synchronously with strict timeout and byte-cap bounds.
   *
   * Strictly intended for CLI entry points, worker threads (`QtConcurrent`), and unit tests.
   * GUI-thread hot paths must use `runAsync()`.
   */
  [[nodiscard]] virtual ProcessResult runBoundedSync(const ProcessRequest& request) = 0;

  /**
   * @brief Returns true if @p workspaceRoot is trusted for workspace-scoped subprocess execution.
   */
  [[nodiscard]] virtual bool isWorkspaceTrusted(const QString& workspaceRoot) const = 0;
};

}  // namespace gridlock::core::process
