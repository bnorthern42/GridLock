/// @file BackendCapabilities.hpp
/// @brief Capability matrix and pre-execution validation differentiating `GDB/MI3` and `LLDB-DAP` debugger backends across local and remote sessions.

#pragma once

#include "EventPointTypes.hpp"

#include <QString>
#include <QStringList>

#include <cstdint>

namespace gridlock::core::execution {

/// @brief Active debugger engine family.
enum class DebuggerBackendKind : uint8_t {
  /// @brief GNU Debugger driven over MI3 (`GdbRankCoordinator`).
  GdbMi3 = 0,
  /// @brief LLDB driven over Debug Adapter Protocol (`DapCoordinator`).
  LldbDap = 1,
};

/// @brief Live session environment properties affecting capability availability.
struct SessionRuntimeContext {
  /// @brief Active debugger backend family.
  DebuggerBackendKind backend = DebuggerBackendKind::GdbMi3;
  /// @brief True when at least one rank has a live attached Linux PID (required for local `fork` CoW checkpoints).
  bool hasAttachedRankPid = false;
  /// @brief True for `gdbserver`/SSH remote sessions where local `fork` checkpoints and `/proc` probes are unavailable.
  bool isRemoteTarget = false;
  /// @brief True when `libgridlock_lua` is loaded and able to run `ExecuteLua` actions.
  bool hasLuaHost = true;
  /// @brief Number of active MPI ranks in the current session.
  int activeRankCount = 1;
};

/// @brief Feature flags advertised by a debugger backend under a given `SessionRuntimeContext`.
struct BackendCapabilityFlags {
  /// @brief File and line breakpoints supported.
  bool sourceBreakpoints = true;
  /// @brief Deferred/pending symbol breakpoints supported.
  bool symbolicPendingBreakpoints = true;
  /// @brief Write hardware watchpoints supported.
  bool hardwareWatchpoints = true;
  /// @brief Read and read-write hardware watchpoints supported.
  bool readWatchpoints = true;
  /// @brief C++ `throw`/`rethrow`/`catch` catchpoints supported.
  bool cppExceptionCatchpoints = true;
  /// @brief Linux syscall catchpoints supported (`GDB/MI3` only).
  bool syscallCatchpoints = true;
  /// @brief `fork`/`exec` catchpoints supported (`GDB/MI3` only).
  bool forkExecCatchpoints = true;
  /// @brief Shared-library `load`/`unload` catchpoints supported.
  bool libraryCatchpoints = true;
  /// @brief Non-stopping tracepoints/logpoints supported.
  bool nonStoppingTracepoints = true;
  /// @brief MPI semantic event points supported.
  bool mpiEventPoints = true;
  /// @brief Local Linux `fork` Copy-on-Write process checkpoints supported (`GDB/MI3` local attached PID only).
  bool cowProcessCheckpoints = false;
  /// @brief Arbitrary raw debugger command lists supported.
  bool debuggerCommandLists = true;
  /// @brief Embedded LuaJIT action execution supported.
  bool luaActionExecution = true;
  /// @brief Per-signal stop/pass/print disposition matrix supported (`GDB/MI3`).
  bool signalDispositionMatrix = true;
  /// @brief Thread scheduler-locking (`set scheduler-locking <off|on|step|replay>`) supported (`GDB/MI3`).
  bool schedulerLocking = true;
};

/// @brief Validation outcome returned before installing an event point or running an action.
struct CapabilityValidation {
  /// @brief True when the requested event type or action is supported.
  bool supported = true;
  /// @brief Human-readable explanation when `supported` is false.
  QString reason;
  /// @brief Descriptions of individual actions within an event point that are unsupported on the active backend.
  QStringList unsupportedActions;
};

/// @brief Queries supported event types and on-hit actions per backend (`GDB/MI3` vs. `LLDB-DAP`).
/// @par Capability Gating
/// Ensures UI dialogs and `ActionPipeline` surface accurate capability diagnostics instead of
/// silently dropping unsupported catchpoints or CoW checkpoints on remote or DAP targets.
class BackendCapabilities {
 public:
  /// @brief Computes the capability bitset for `backend` under `ctx`.
  /// @param backend Target debugger backend family.
  /// @param ctx Live session environment context.
  /// @returns Populated `BackendCapabilityFlags`.
  [[nodiscard]] static BackendCapabilityFlags query(DebuggerBackendKind backend,
                                                    const SessionRuntimeContext& ctx = {});

  /// @brief Validates whether `type` (and any sub-kind in `spec`) is supported under `ctx`.
  /// @param type Event point category to validate.
  /// @param spec Full event point specification (used for catchpoint/MPI sub-kinds).
  /// @param ctx Live session environment context.
  /// @returns Validation outcome with reason if unsupported.
  [[nodiscard]] static CapabilityValidation validateEventType(EventPointType type,
                                                              const EventPointSpec& spec,
                                                              const SessionRuntimeContext& ctx);

  /// @brief Validates whether a single `EventAction` can execute under `ctx`.
  /// @param action Action primitive to validate.
  /// @param ctx Live session environment context.
  /// @returns Validation outcome with reason if unsupported.
  [[nodiscard]] static CapabilityValidation validateAction(const EventAction& action,
                                                           const SessionRuntimeContext& ctx);

  /// @brief Validates both the event type and every action in `spec.actions` under `ctx`.
  /// @param spec Full event point specification.
  /// @param ctx Live session environment context.
  /// @returns Combined validation outcome.
  [[nodiscard]] static CapabilityValidation validateEventPoint(const EventPointSpec& spec,
                                                               const SessionRuntimeContext& ctx);
};

}  // namespace gridlock::core::execution
