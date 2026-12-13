// Ordered, glob-filtered, and vetoable `gridlock_autocmd_api_t` event
// dispatcher.

#pragma once

#include "../IPluginSubsystem.hpp"
#include "gridlock/plugin_autocmd_api.h"

#include <array>
#include <cstdint>
#include <mutex>
#include <vector>

#include <QObject>
#include <QRegularExpression>
#include <QString>

namespace gridlock::core::plugins {

// Maintains priority-sorted, glob-filtered autocmd hooks across all
// `GRIDLOCK_AUTOCMD_EVENT_COUNT` editor, build, theme, and debugger events.
//
// Hook lists are snapshotted under `m_mutex` and invoked on the Qt GUI thread
// without holding the lock so callbacks may safely subscribe, unsubscribe, or
// clear groups re-entrantly. One-shot hooks (`once == true`) are removed prior
// to invocation, and vetoable events short-circuit when a hook sets
// `*event->veto = true`.
class AutocmdDispatcher : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  // Stored subscription entry for a single registered autocmd callback.
  struct AutocmdHook {
    // Monotonic hook identifier returned to the subscribing plugin.
    uint64_t hookId = 0u;
    // Numeric plugin ID that owns this subscription.
    uint32_t ownerPluginId = 0u;
    // String identifier of the owning plugin.
    QString pluginIdStr;
    // `GridLockAutocmdEvent` bucket index.
    int32_t eventKind = 0;
    // Dispatch priority; lower values run first.
    int32_t priority = 0;
    // Original glob pattern (`"*"` or empty matches all targets).
    QString pattern;
    // Precompiled regular expression converted from `pattern`.
    QRegularExpression compiledGlob;
    // True when `pattern` matches every path or target unconditionally.
    bool matchAll = true;
    // Optional group name enabling bulk removal via `clearGroup()`.
    QString group;
    // True when the hook automatically unsubscribes after its first firing.
    bool once = false;
    // C99 callback invoked when the event fires and `pattern` matches.
    gridlock_autocmd_fn_t callback = nullptr;
    // Opaque plugin-owned context pointer passed to `callback`.
    void* pluginCtx = nullptr;
  };

  // Constructs the dispatcher and initializes the C99 `gridlock_autocmd_api_t`
  // vtable.
  explicit AutocmdDispatcher(QObject* parent = nullptr);

  // Default virtual destructor.
  ~AutocmdDispatcher() override = default;

  // Returns the immutable C99 `gridlock_autocmd_api_t` vtable pointer.
  const gridlock_autocmd_api_t* vtable() const noexcept { return &m_vtable; }

  // Removes all hooks registered by `numericPluginId`.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  // Removes every hook across all event buckets.
  void clearAll() override;

  // Registers a new autocmd hook described by `desc`, writing its unique ID to
  // `outHookId` when non-null.
  GridLockStatus subscribeHook(uint32_t ownerPluginId,
                               const QString& pluginIdStr,
                               const gridlock_autocmd_desc_t* desc,
                               uint64_t* outHookId);

  // Removes `hookId` owned by `ownerPluginId`, returning
  // `GRIDLOCK_ERR_NOT_FOUND` if absent or owned by another plugin.
  GridLockStatus unsubscribeHook(uint32_t ownerPluginId, uint64_t hookId);

  // Removes all hooks in `group` owned by `ownerPluginId`.
  GridLockStatus clearGroup(uint32_t ownerPluginId, const QString& group);

  // Dispatches buffer and cursor events (`BUF_READ_POST`, `BUF_WRITE_PRE`,
  // `BUF_WRITE_POST`, `CURSOR_MOVED`) on the GUI thread.
  //
  // Returns true when `allowVeto` is enabled and a hook set
  // `*event->veto = true`, instructing the caller to cancel the operation.
  bool dispatchBufferEvent(int32_t eventKind,
                           uint64_t bufferId,
                           const QString& fileOrUri,
                           uint32_t lineOneBased = 1u,
                           uint32_t colZeroBased = 0u,
                           bool allowVeto = false);

  // Dispatches `GRIDLOCK_AUTOCMD_MODE_CHANGED` on the GUI thread.
  void dispatchModeChanged(uint64_t bufferId, const QString& fileOrUri, int32_t oldMode, int32_t newMode);

  // Dispatches `GRIDLOCK_AUTOCMD_BUILD_FINISHED`, marshaling onto the GUI
  // thread when called from a worker thread.
  void dispatchBuildFinished(const QString& workspaceOrTarget, int32_t exitCode);

  // Dispatches `GRIDLOCK_AUTOCMD_THEME_CHANGED` on the GUI thread.
  void dispatchThemeChanged(const QString& themeId, bool isDark);

  // Dispatches vetoable `GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE`; returns true if a
  // hook vetoed the debug launch.
  bool dispatchDebugLaunchPre(const QString& targetPath, int32_t rankCount);

  // Dispatches `GRIDLOCK_AUTOCMD_DEBUG_SESSION_START` on the GUI thread.
  void dispatchDebugSessionStart(const QString& targetPath, int32_t rankCount);

  // Dispatches `GRIDLOCK_AUTOCMD_RANK_STOPPED` (and `BREAKPOINT_HIT` when
  // `reason` indicates a breakpoint stop) on the GUI thread.
  void dispatchRankStopped(int32_t rankId,
                           const QString& file,
                           uint32_t lineOneBased,
                           const QString& reason);

  // Dispatches `GRIDLOCK_AUTOCMD_FINALIZE_DETECTED` when a rank enters
  // `MPI_Finalize()`.
  void dispatchFinalizeDetected(int32_t rankId,
                                const QString& file,
                                uint32_t lineOneBased,
                                const QString& primitive);

 private:
  static GridLockStatus GRIDLOCK_CALL cbSubscribe(void* hostCtx,
                                                  const gridlock_autocmd_desc_t* desc,
                                                  uint64_t* outHookId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUnsubscribe(void* hostCtx, uint64_t hookId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbClearGroup(void* hostCtx, const char* groupUtf8) noexcept;

  enum class ThemePolarity : uint8_t { Light = 0, Dark = 1 };
  enum class HookVetoPolicy : uint8_t { NonVetoable = 0, AllowVeto = 1 };

  bool executeHooksOnGuiThread(int32_t eventKind,
                               uint64_t bufferId,
                               const QString& fileOrUri,
                               uint32_t line,
                               uint32_t col,
                               int32_t oldMode,
                               int32_t newMode,
                               int32_t exitCode,
                               const QString& themeId,
                               ThemePolarity themePolarity,
                               HookVetoPolicy vetoPolicy,
                               int32_t rankId = -1,
                               int32_t rankCount = 0,
                               const QString& reason = QString());

  gridlock_autocmd_api_t m_vtable = {};
  mutable std::mutex m_mutex;
  uint64_t m_nextHookId = 1u;
  std::array<std::vector<AutocmdHook>, GRIDLOCK_AUTOCMD_EVENT_COUNT> m_hooks;
};

}  // namespace gridlock::core::plugins
