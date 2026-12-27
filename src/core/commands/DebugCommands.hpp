/// @file DebugCommands.hpp
/// @brief Concrete `IDebugCommand` implementations routing UI actions to `IBackendCoordinator`.

#pragma once

#include <functional>

#include <QString>

#include "IDebugCommand.hpp"

class IBackendCoordinator;

namespace gridlock::core::commands {

/// @brief Launches a parallel MPI debugging session across the configured rank count.
class LaunchCommand : public IDebugCommand {
public:
    /// @brief Host callback that starts the debugging session for `(binaryPath, ranks)` and returns the active coordinator.
    using LaunchCallback = std::function<IBackendCoordinator*(const QString& binaryPath, int ranks)>;

    /// @brief Constructs a launch command invoking `launchFn` for `binaryPath` across `ranks` parallel processes.
    /// @param launchFn Host callback starting the debug session.
    /// @param binaryPath Target executable path.
    /// @param ranks Number of parallel MPI ranks to launch.
    LaunchCommand(LaunchCallback launchFn, const QString& binaryPath, int ranks);

    /// @brief Starts the parallel session and enables optional `SIGFPE` trapping.
    void execute() override;

private:
    LaunchCallback m_launchFn;
    QString m_binaryPath;
    int m_ranks = 0;
};

/// @brief Resumes execution of a paused MPI rank or all ranks (`threadId == -1`).
class ContinueCommand : public IDebugCommand {
public:
    /// @brief Constructs a continue command targeting `threadId` (`-1` for all ranks) on `coordinator`.
    /// @param coordinator Active debugger backend coordinator.
    /// @param threadId Target rank or thread ID (`-1` resumes all).
    ContinueCommand(IBackendCoordinator* coordinator, int threadId);

    /// @brief Dispatches `continueExecution()` to `m_coordinator`.
    void execute() override;

private:
    IBackendCoordinator* m_coordinator = nullptr;
    int m_threadId = 0;
};

} // namespace gridlock::core::commands
