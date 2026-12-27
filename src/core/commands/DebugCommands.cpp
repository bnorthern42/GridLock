/**
 * @file DebugCommands.cpp
 * @brief Implementation of concrete debugger command classes.
 *
 * Bridges UI command invocations to `MainWindow` and `IBackendCoordinator`
 * while honoring user preferences such as automatic SIGFPE signal trapping across all MPI ranks.
 */

#include "DebugCommands.hpp"

#include <utility>

#include "../hpc/IBackendCoordinator.hpp"
#include "../managers/ConfigManager.hpp"

namespace gridlock::core::commands {

/**
 * @brief Constructs a LaunchCommand bound to @p launchFn, @p binaryPath, and @p ranks.
 */
LaunchCommand::LaunchCommand(LaunchCallback launchFn, const QString& binaryPath, int ranks)
    : m_launchFn(std::move(launchFn)), m_binaryPath(binaryPath), m_ranks(ranks) {}

/**
 * @brief Starts the parallel session and optionally configures `SIGFPE` trapping across all ranks.
 */
void LaunchCommand::execute() {
    if (!m_launchFn) {
        return;
    }
    // Spawn the parallel debugging session across the requested number of MPI ranks.
    IBackendCoordinator* coord = m_launchFn(m_binaryPath, m_ranks);

    // If floating-point exception trapping is enabled in settings, configure SIGFPE stop disposition polymorphically.
    const auto ds = gridlock::core::ConfigManager::instance().debuggerSettings();
    if (ds.trapFpe && coord) {
        coord->setSignalDisposition(QStringLiteral("SIGFPE"), SignalDispositionFlag::StopAndPrint);
    }
}

/**
 * @brief Constructs a ContinueCommand targeting @p threadId on @p coordinator.
 */
ContinueCommand::ContinueCommand(IBackendCoordinator* coordinator, int threadId)
    : m_coordinator(coordinator), m_threadId(threadId) {}

/**
 * @brief Resumes execution on `m_threadId` via `IBackendCoordinator::continueExecution()`.
 */
void ContinueCommand::execute() {
    // Forward execution resumption to the active backend coordinator for the target thread/rank.
    if (m_coordinator) {
        m_coordinator->continueExecution(m_threadId);
    }
}

}  // namespace gridlock::core::commands
