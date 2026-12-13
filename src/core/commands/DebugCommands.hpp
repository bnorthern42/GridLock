// Concrete `IDebugCommand` implementations routing UI actions to
// `IBackendCoordinator`, `GdbRankCoordinator`, or `DapCoordinator`.

#pragma once

#include <functional>

#include <QString>

#include "IDebugCommand.hpp"

class IBackendCoordinator;
class DapCoordinator;

namespace gridlock::core::commands {

// Launches a parallel MPI debugging session across the configured rank count.
class LaunchCommand : public IDebugCommand {
public:
    // Host callback that starts the debugging session for `(binaryPath, ranks)`
    // and returns the active coordinator.
    using LaunchCallback = std::function<IBackendCoordinator*(const QString& binaryPath, int ranks)>;

    // Constructs a launch command invoking `launchFn` for `binaryPath` across
    // `ranks` parallel processes.
    LaunchCommand(LaunchCallback launchFn, const QString& binaryPath, int ranks);

    // Starts the parallel session and enables optional `SIGFPE` trapping.
    void execute() override;

private:
    LaunchCallback m_launchFn;
    QString m_binaryPath;
    int m_ranks = 0;
};

// Resumes execution of a paused MPI rank or all ranks (`threadId == -1`).
class ContinueCommand : public IDebugCommand {
public:
    // Constructs a continue command targeting `threadId` (`-1` for all ranks)
    // on `coordinator`.
    ContinueCommand(IBackendCoordinator* coordinator, int threadId);

    // Dispatches `continueExecution()` to `m_coordinator`.
    void execute() override;

private:
    IBackendCoordinator* m_coordinator = nullptr;
    int m_threadId = 0;
};

// Steps execution by one source line (`stepInto == true` enters function calls;
// `false` steps over).
class StepCommand : public IDebugCommand {
public:
    // Constructs a step command targeting `threadId` on `coordinator`.
    StepCommand(IBackendCoordinator* coordinator, int threadId, bool stepInto = false);

    // Dispatches `stepInto()` or `stepOver()` to `m_coordinator`.
    void execute() override;

private:
    IBackendCoordinator* m_coordinator = nullptr;
    int m_threadId = 0;
    bool m_stepInto = false;
};

// Interrupts and pauses execution of a running MPI rank or all ranks.
class PauseCommand : public IDebugCommand {
public:
    // Constructs a pause command targeting `threadId` on `coordinator`.
    PauseCommand(IBackendCoordinator* coordinator, int threadId);

    // Dispatches `pauseExecution()` to `m_coordinator`.
    void execute() override;

private:
    IBackendCoordinator* m_coordinator = nullptr;
    int m_threadId = 0;
};

// Terminates the active debugging session through a host teardown callback.
class TerminateCommand : public IDebugCommand {
public:
    // Callback invoked to tear down the active debugging session.
    using TerminateCallback = std::function<void()>;

    // Constructs a terminate command bound to `terminateFn`.
    explicit TerminateCommand(TerminateCallback terminateFn);

    // Invokes `m_terminateFn`.
    void execute() override;

private:
    TerminateCallback m_terminateFn;
};

// Toggles a source-line breakpoint through the LLDB-DAP coordinator.
class ToggleBreakpointCommand : public IDebugCommand {
public:
    // Constructs a breakpoint toggle command for `file` at 1-based `line` on
    // `coordinator`.
    ToggleBreakpointCommand(DapCoordinator* coordinator, const QString& file, int line);

    // Invokes `toggleBreakpoint()` on `m_coordinator`.
    void execute() override;

private:
    DapCoordinator* m_coordinator = nullptr;
    QString m_file;
    int m_line = 0;
};

} // namespace gridlock::core::commands
