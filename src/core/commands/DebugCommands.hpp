/// @file DebugCommands.hpp
/// @brief Concrete `IDebugCommand` implementations routing UI actions to `IBackendCoordinator`, `GdbRankCoordinator`, or `DapCoordinator`.

#pragma once

#include <functional>

#include <QString>

#include "IDebugCommand.hpp"

class IBackendCoordinator;
class DapCoordinator;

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

/// @brief Steps execution by one source line (`stepInto == true` enters function calls; `false` steps over).
class StepCommand : public IDebugCommand {
public:
    /// @brief Constructs a step command targeting `threadId` on `coordinator`.
    /// @param coordinator Active debugger backend coordinator.
    /// @param threadId Target rank or thread ID.
    /// @param stepInto True to step into calls, false to step over.
    StepCommand(IBackendCoordinator* coordinator, int threadId, bool stepInto = false);

    /// @brief Dispatches `stepInto()` or `stepOver()` to `m_coordinator`.
    void execute() override;

private:
    IBackendCoordinator* m_coordinator = nullptr;
    int m_threadId = 0;
    bool m_stepInto = false;
};

/// @brief Interrupts and pauses execution of a running MPI rank or all ranks.
class PauseCommand : public IDebugCommand {
public:
    /// @brief Constructs a pause command targeting `threadId` on `coordinator`.
    /// @param coordinator Active debugger backend coordinator.
    /// @param threadId Target rank or thread ID (`-1` pauses all).
    PauseCommand(IBackendCoordinator* coordinator, int threadId);

    /// @brief Dispatches `pauseExecution()` to `m_coordinator`.
    void execute() override;

private:
    IBackendCoordinator* m_coordinator = nullptr;
    int m_threadId = 0;
};

/// @brief Terminates the active debugging session through a host teardown callback.
class TerminateCommand : public IDebugCommand {
public:
    /// @brief Callback invoked to tear down the active debugging session.
    using TerminateCallback = std::function<void()>;

    /// @brief Constructs a terminate command bound to `terminateFn`.
    /// @param terminateFn Host teardown callback.
    explicit TerminateCommand(TerminateCallback terminateFn);

    /// @brief Invokes `m_terminateFn`.
    void execute() override;

private:
    TerminateCallback m_terminateFn;
};

/// @brief Toggles a source-line breakpoint through the LLDB-DAP coordinator.
class ToggleBreakpointCommand : public IDebugCommand {
public:
    /// @brief Constructs a breakpoint toggle command for `file` at 1-based `line` on `coordinator`.
    /// @param coordinator Active LLDB-DAP coordinator.
    /// @param file Source file path.
    /// @param line 1-based line number.
    ToggleBreakpointCommand(DapCoordinator* coordinator, const QString& file, int line);

    /// @brief Invokes `toggleBreakpoint()` on `m_coordinator`.
    void execute() override;

private:
    DapCoordinator* m_coordinator = nullptr;
    QString m_file;
    int m_line = 0;
};

} // namespace gridlock::core::commands
