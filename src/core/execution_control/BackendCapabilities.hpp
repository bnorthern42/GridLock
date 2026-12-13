// Capability matrix and pre-execution validation differentiating `GDB/MI3` and
// `LLDB-DAP` debugger backends across local and remote sessions.

#pragma once

#include "EventPointTypes.hpp"

#include <QString>
#include <QStringList>

#include <cstdint>

namespace gridlock::core::execution {

// Active debugger engine family.
enum class DebuggerBackendKind : uint8_t {
  // GNU Debugger driven over MI3 (`GdbRankCoordinator`).
  GdbMi3 = 0,
  // LLDB driven over Debug Adapter Protocol (`DapCoordinator`).
  LldbDap = 1,
};

// Live session environment properties affecting capability availability.
struct SessionRuntimeContext {
  // Active debugger backend family.
  DebuggerBackendKind backend = DebuggerBackendKind::GdbMi3;
  // True when at least one rank has a live attached Linux PID (required for
  // local `fork` CoW checkpoints).
  bool hasAttachedRankPid = false;
  // True for `gdbserver`/SSH remote sessions where local `fork` checkpoints
  // and `/proc` probes are unavailable.
  bool isRemoteTarget = false;
  // True when `libgridlock_lua` is loaded and able to run `ExecuteLua` actions.
  bool hasLuaHost = true;
  // Number of active MPI ranks in the current session.
  int activeRankCount = 1;
};

// Feature flags advertised by a debugger backend under a given
// `SessionRuntimeContext`.
struct BackendCapabilityFlags {
  // File and line breakpoints supported.
  bool sourceBreakpoints = true;
  // Deferred/pending symbol breakpoints supported.
  bool symbolicPendingBreakpoints = true;
  // Write hardware watchpoints supported.
  bool hardwareWatchpoints = true;
  // Read and read-write hardware watchpoints supported.
  bool readWatchpoints = true;
  // C++ `throw`/`rethrow`/`catch` catchpoints supported.
  bool cppExceptionCatchpoints = true;
  // Linux syscall catchpoints supported (`GDB/MI3` only).
  bool syscallCatchpoints = true;
  // `fork`/`exec` catchpoints supported (`GDB/MI3` only).
  bool forkExecCatchpoints = true;
  // Shared-library `load`/`unload` catchpoints supported.
  bool libraryCatchpoints = true;
  // Non-stopping tracepoints/logpoints supported.
  bool nonStoppingTracepoints = true;
  // MPI semantic event points supported.
  bool mpiEventPoints = true;
  // Local Linux `fork` Copy-on-Write process checkpoints supported (`GDB/MI3`
  // local attached PID only).
  bool cowProcessCheckpoints = false;
  // Arbitrary raw debugger command lists supported.
  bool debuggerCommandLists = true;
  // Embedded LuaJIT action execution supported.
  bool luaActionExecution = true;
  // Per-signal stop/pass/print disposition matrix supported (`GDB/MI3`).
  bool signalDispositionMatrix = true;
};

// Validation outcome returned before installing an event point or running an
// action.
struct CapabilityValidation {
  // True when the requested event type or action is supported.
  bool supported = true;
  // Human-readable explanation when `supported` is false.
  QString reason;
  // Descriptions of individual actions within an event point that are
  // unsupported on the active backend.
  QStringList unsupportedActions;
};

// Queries supported event types and on-hit actions per backend (`GDB/MI3` vs.
// `LLDB-DAP`) so UI dialogs and `ActionPipeline` surface accurate capability
// gating instead of silently dropping unsupported catchpoints or checkpoints.
class BackendCapabilities {
 public:
  // Computes the capability bitset for `backend` under `ctx`.
  [[nodiscard]] static BackendCapabilityFlags query(DebuggerBackendKind backend,
                                                    const SessionRuntimeContext& ctx = {});

  // Validates whether `type` (and any sub-kind in `spec`) is supported under
  // `ctx`.
  [[nodiscard]] static CapabilityValidation validateEventType(EventPointType type,
                                                              const EventPointSpec& spec,
                                                              const SessionRuntimeContext& ctx);

  // Validates whether a single `EventAction` can execute under `ctx`.
  [[nodiscard]] static CapabilityValidation validateAction(const EventAction& action,
                                                           const SessionRuntimeContext& ctx);

  // Validates both the event type and every action in `spec.actions` under
  // `ctx`.
  [[nodiscard]] static CapabilityValidation validateEventPoint(const EventPointSpec& spec,
                                                               const SessionRuntimeContext& ctx);
};

}  // namespace gridlock::core::execution
