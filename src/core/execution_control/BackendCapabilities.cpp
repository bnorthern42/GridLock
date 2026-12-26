/**
 * @file BackendCapabilities.cpp
 * @brief Capability matrix and pre-execution validation for `GDB/MI3` vs. `LLDB`.
 */

#include "BackendCapabilities.hpp"

namespace gridlock::core::execution {

BackendCapabilityFlags BackendCapabilities::query(DebuggerBackendKind backend,
                                                  const SessionRuntimeContext& ctx) {
  BackendCapabilityFlags caps;
  if (backend == DebuggerBackendKind::GdbMi3) {
    caps.sourceBreakpoints = true;
    caps.symbolicPendingBreakpoints = true;
    caps.hardwareWatchpoints = true;
    caps.readWatchpoints = true;
    caps.cppExceptionCatchpoints = true;
    caps.syscallCatchpoints = true;
    caps.forkExecCatchpoints = true;
    caps.libraryCatchpoints = true;
    caps.nonStoppingTracepoints = true;
    caps.mpiEventPoints = true;
    // Copy-on-Write `checkpoint` requires local Linux GDB/MI3 attached to a live rank PID.
    caps.cowProcessCheckpoints = ctx.hasAttachedRankPid && !ctx.isRemoteTarget;
    caps.debuggerCommandLists = true;
    caps.luaActionExecution = ctx.hasLuaHost;
    caps.signalDispositionMatrix = true;
    caps.schedulerLocking = true;
    return caps;
  }

  // `LLDB` (`lldb-dap`): supports source breakpoints, symbolic/function breakpoints via
  // `setFunctionBreakpoints`, hardware data watchpoints (`write`/`read`/`readWrite`),
  // non-stopping logpoints (`logMessage`), and REPL debugger commands, while `DapCoordinator`
  // does NOT implement catchpoints (`throw`/`syscall`/`fork`/`exec`/`load`), multi-rank MPI
  // event points, CoW checkpoints, signal dispositions, or scheduler-locking.
  caps.sourceBreakpoints = true;
  caps.symbolicPendingBreakpoints = true;
  caps.hardwareWatchpoints = true;
  caps.readWatchpoints = true;
  caps.cppExceptionCatchpoints = false;
  caps.syscallCatchpoints = false;
  caps.forkExecCatchpoints = false;
  caps.libraryCatchpoints = false;
  caps.nonStoppingTracepoints = true;
  caps.mpiEventPoints = false;
  caps.cowProcessCheckpoints = false;
  caps.debuggerCommandLists = true;
  caps.luaActionExecution = ctx.hasLuaHost;
  caps.signalDispositionMatrix = false;
  caps.schedulerLocking = false;
  return caps;
}

CapabilityValidation BackendCapabilities::validateEventType(EventPointType type,
                                                            const EventPointSpec& spec,
                                                            const SessionRuntimeContext& ctx) {
  const BackendCapabilityFlags caps = query(ctx.backend, ctx);
  switch (type) {
    case EventPointType::SourceBreakpoint:
    case EventPointType::Timepoint:
      return {caps.sourceBreakpoints, {}, {}};
    case EventPointType::SymbolicBreakpoint:
      return caps.symbolicPendingBreakpoints
                 ? CapabilityValidation{true, {}, {}}
                 : CapabilityValidation{false, QStringLiteral("Symbolic pending breakpoints require GDB/MI3."), {}};
    case EventPointType::Watchpoint:
      if (spec.watchAccess != IBackendCoordinator::WatchpointAccessMode::Write &&
          !caps.readWatchpoints) {
        return {false, QStringLiteral("Read/ReadWrite watchpoints are unsupported on this backend."), {}};
      }
      return {caps.hardwareWatchpoints, {}, {}};
    case EventPointType::Catchpoint:
      switch (spec.catchKind) {
        case CatchpointEventKind::CppThrow:
        case CatchpointEventKind::CppRethrow:
        case CatchpointEventKind::CppCatch:
          return caps.cppExceptionCatchpoints
                     ? CapabilityValidation{true, {}, {}}
                     : CapabilityValidation{false, QStringLiteral("C++ exception catchpoints require GDB/MI3."), {}};
        case CatchpointEventKind::Syscall:
          return caps.syscallCatchpoints
                     ? CapabilityValidation{true, {}, {}}
                     : CapabilityValidation{false, QStringLiteral("Syscall catchpoints require GDB/MI3."), {}};
        case CatchpointEventKind::Fork:
        case CatchpointEventKind::Exec:
          return caps.forkExecCatchpoints
                     ? CapabilityValidation{true, {}, {}}
                     : CapabilityValidation{false, QStringLiteral("Fork/exec catchpoints require GDB/MI3."), {}};
        case CatchpointEventKind::LoadLib:
        case CatchpointEventKind::UnloadLib:
          return caps.libraryCatchpoints
                     ? CapabilityValidation{true, {}, {}}
                     : CapabilityValidation{false, QStringLiteral("Shared-library catchpoints require GDB/MI3."), {}};
      }
      return {true, {}, {}};
    case EventPointType::Tracepoint:
      return caps.nonStoppingTracepoints
                 ? CapabilityValidation{true, {}, {}}
                 : CapabilityValidation{false, QStringLiteral("Non-stopping tracepoints are unsupported on this backend."), {}};
    case EventPointType::MpiEvent:
      return caps.mpiEventPoints
                 ? CapabilityValidation{true, {}, {}}
                 : CapabilityValidation{false, QStringLiteral("MPI event points require a GDB/MI3 multi-rank session."), {}};
  }
  return {true, {}, {}};
}

CapabilityValidation BackendCapabilities::validateAction(const EventAction& action,
                                                         const SessionRuntimeContext& ctx) {
  const BackendCapabilityFlags caps = query(ctx.backend, ctx);
  switch (action.kind) {
    case EventActionKind::CreateCheckpoint:
      if (ctx.backend != DebuggerBackendKind::GdbMi3) {
        return {false,
                QStringLiteral("Copy-on-Write checkpoints are unsupported on LLDB; use GDB/MI3."),
                {QStringLiteral("CreateCheckpoint")}};
      }
      if (ctx.isRemoteTarget) {
        return {false,
                QStringLiteral("Copy-on-Write checkpoints are unavailable on remote gdbserver targets."),
                {QStringLiteral("CreateCheckpoint")}};
      }
      if (!ctx.hasAttachedRankPid) {
        return {false,
                QStringLiteral("Copy-on-Write checkpoints require an attached live rank PID."),
                {QStringLiteral("CreateCheckpoint")}};
      }
      return {caps.cowProcessCheckpoints, {}, {}};
    case EventActionKind::ExecuteLua:
      if (!caps.luaActionExecution) {
        return {false,
                QStringLiteral("Lua scripting host is disabled or not loaded."),
                {QStringLiteral("ExecuteLua")}};
      }
      return {true, {}, {}};
    case EventActionKind::RunDebuggerCommands:
      return {caps.debuggerCommandLists, {}, {}};
    default:
      return {true, {}, {}};
  }
}

CapabilityValidation BackendCapabilities::validateEventPoint(const EventPointSpec& spec,
                                                             const SessionRuntimeContext& ctx) {
  CapabilityValidation out = validateEventType(spec.type, spec, ctx);
  QStringList reasons;
  if (!out.supported && !out.reason.isEmpty()) reasons.append(out.reason);

  for (const auto& act : spec.actions) {
    const CapabilityValidation actVal = validateAction(act, ctx);
    if (!actVal.supported) {
      out.supported = false;
      out.unsupportedActions.append(actVal.unsupportedActions);
      if (!actVal.reason.isEmpty()) reasons.append(actVal.reason);
    }
  }
  out.reason = reasons.join(QStringLiteral(" "));
  return out;
}

}  // namespace gridlock::core::execution
