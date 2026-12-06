/**
 * @file BackendCapabilities.hpp
 * @brief Capability matrix and pre-execution validation for `GDB/MI3` vs. `LLDB` debugger backends.
 */

#pragma once

#include "EventPointTypes.hpp"

#include <QString>
#include <QStringList>

#include <cstdint>

namespace gridlock::core::execution {

/** @brief Active debugger engine family. */
enum class DebuggerBackendKind : uint8_t {
  GdbMi3 = 0,
  LldbDap = 1,
};

/** @brief Live session environment properties affecting action/event capability availability. */
struct SessionRuntimeContext {
  DebuggerBackendKind backend = DebuggerBackendKind::GdbMi3;
  bool hasAttachedRankPid = false;
  bool isRemoteTarget = false;
  bool hasLuaHost = true;
  int activeRankCount = 1;
};

/** @brief Feature flags advertised by a debugger backend under a given `SessionRuntimeContext`. */
struct BackendCapabilityFlags {
  bool sourceBreakpoints = true;
  bool symbolicPendingBreakpoints = true;
  bool hardwareWatchpoints = true;
  bool readWatchpoints = true;
  bool cppExceptionCatchpoints = true;
  bool syscallCatchpoints = true;
  bool forkExecCatchpoints = true;
  bool libraryCatchpoints = true;
  bool nonStoppingTracepoints = true;
  bool mpiEventPoints = true;
  bool cowProcessCheckpoints = false;
  bool debuggerCommandLists = true;
  bool luaActionExecution = true;
  bool signalDispositionMatrix = true;
};

/** @brief Validation outcome returned before installing an event point or running an action. */
struct CapabilityValidation {
  bool supported = true;
  QString reason;
  QStringList unsupportedActions;
};

/**
 * @class BackendCapabilities
 * @brief Queries supported event types and on-hit actions per backend (`GDB/MI3` vs. `LLDB`).
 */
class BackendCapabilities {
 public:
  [[nodiscard]] static BackendCapabilityFlags query(DebuggerBackendKind backend,
                                                    const SessionRuntimeContext& ctx = {});

  [[nodiscard]] static CapabilityValidation validateEventType(EventPointType type,
                                                              const EventPointSpec& spec,
                                                              const SessionRuntimeContext& ctx);

  [[nodiscard]] static CapabilityValidation validateAction(const EventAction& action,
                                                           const SessionRuntimeContext& ctx);

  [[nodiscard]] static CapabilityValidation validateEventPoint(const EventPointSpec& spec,
                                                               const SessionRuntimeContext& ctx);
};

}  // namespace gridlock::core::execution
