/// @file AutocmdDispatcher.hpp
/// @brief Ordered, glob-filtered, and vetoable `gridlock_autocmd_api_t` event dispatcher.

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

/// @brief Maintains priority-sorted, glob-filtered autocmd hooks across all `GRIDLOCK_AUTOCMD_EVENT_COUNT` events.
/// @par Re-Entrancy & Veto Semantics
/// Hook lists are snapshotted under `m_mutex` and invoked on the Qt GUI thread without holding the
/// lock so callbacks may safely subscribe, unsubscribe, or clear groups re-entrantly. One-shot hooks
/// (`once == true`) are removed prior to invocation, and vetoable events short-circuit when a hook
/// sets `*event->veto = true`.
class AutocmdDispatcher : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Stored subscription entry for a single registered autocmd callback.
  struct AutocmdHook {
    /// @brief Monotonic hook identifier returned to the subscribing plugin.
    uint64_t hookId = 0u;
    /// @brief Numeric plugin ID that owns this subscription.
    uint32_t ownerPluginId = 0u;
    /// @brief String identifier of the owning plugin.
    QString pluginIdStr;
    /// @brief `GridLockAutocmdEvent` bucket index.
    int32_t eventKind = 0;
    /// @brief Dispatch priority; lower values run first.
    int32_t priority = 0;
    /// @brief Original glob pattern (`"*"` or empty matches all targets).
    QString pattern;
    /// @brief Precompiled regular expression converted from `pattern`.
    QRegularExpression compiledGlob;
    /// @brief True when `pattern` matches every path or target unconditionally.
    bool matchAll = true;
    /// @brief Optional group name enabling bulk removal via `clearGroup()`.
    QString group;
    /// @brief True when the hook automatically unsubscribes after its first firing.
    bool once = false;
    /// @brief C99 callback invoked when the event fires and `pattern` matches.
    gridlock_autocmd_fn_t callback = nullptr;
    /// @brief Opaque plugin-owned context pointer passed to `callback`.
    void* pluginCtx = nullptr;
  };

  /// @brief Constructs the dispatcher and initializes the C99 `gridlock_autocmd_api_t` vtable.
  /// @param parent Optional Qt parent object.
  explicit AutocmdDispatcher(QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~AutocmdDispatcher() override = default;

  /// @brief Returns the immutable C99 `gridlock_autocmd_api_t` vtable pointer.
  /// @returns Pointer to the `gridlock_autocmd_api_t` dispatch table.
  const gridlock_autocmd_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Removes all hooks registered by `numericPluginId`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Removes every hook across all event buckets.
  void clearAll() override;

  /// @brief Registers a new autocmd hook described by `desc`, writing its unique ID to `outHookId`.
  /// @param ownerPluginId Numeric plugin ID of the subscriber.
  /// @param pluginIdStr Canonical string ID of the subscriber.
  /// @param desc C99 autocmd subscription descriptor.
  /// @param outHookId Optional output receiving the assigned hook identifier.
  /// @returns `GRIDLOCK_OK` on success, or an error status if `desc` is invalid.
  GridLockStatus subscribeHook(uint32_t ownerPluginId,
                               const QString& pluginIdStr,
                               const gridlock_autocmd_desc_t* desc,
                               uint64_t* outHookId);

  /// @brief Removes `hookId` owned by `ownerPluginId`.
  /// @param ownerPluginId Numeric plugin ID of the owning subscriber.
  /// @param hookId Hook identifier returned by `subscribeHook()`.
  /// @returns `GRIDLOCK_OK` on removal, or `GRIDLOCK_ERR_NOT_FOUND` if absent or owned by another plugin.
  GridLockStatus unsubscribeHook(uint32_t ownerPluginId, uint64_t hookId);

  /// @brief Removes all hooks in `group` owned by `ownerPluginId`.
  /// @param ownerPluginId Numeric plugin ID of the owning subscriber.
  /// @param group Group name assigned at subscription time.
  /// @returns `GRIDLOCK_OK` after clearing matching hooks.
  GridLockStatus clearGroup(uint32_t ownerPluginId, const QString& group);

  /// @brief Dispatches buffer and cursor events (`BUF_READ_POST`, `BUF_WRITE_PRE`, `BUF_WRITE_POST`, `CURSOR_MOVED`) on the GUI thread.
  /// @param eventKind `GridLockAutocmdEvent` bucket index.
  /// @param bufferId Host buffer identifier.
  /// @param fileOrUri Associated file path or URI.
  /// @param lineOneBased 1-based cursor line number.
  /// @param colZeroBased 0-based cursor column offset.
  /// @param allowVeto True if hooks may veto and cancel the operation.
  /// @returns True when `allowVeto` is enabled and a hook set `*event->veto = true`.
  bool dispatchBufferEvent(int32_t eventKind,
                           uint64_t bufferId,
                           const QString& fileOrUri,
                           uint32_t lineOneBased = 1u,
                           uint32_t colZeroBased = 0u,
                           bool allowVeto = false);

  /// @brief Dispatches `GRIDLOCK_AUTOCMD_MODE_CHANGED` on the GUI thread.
  /// @param bufferId Host buffer identifier.
  /// @param fileOrUri Associated file path or URI.
  /// @param oldMode Previous editor mode enum value.
  /// @param newMode New editor mode enum value.
  void dispatchModeChanged(uint64_t bufferId, const QString& fileOrUri, int32_t oldMode, int32_t newMode);

  /// @brief Dispatches `GRIDLOCK_AUTOCMD_BUILD_FINISHED`, marshaling onto the GUI thread when called from a worker thread.
  /// @param workspaceOrTarget Workspace path or build target identifier.
  /// @param exitCode Build process exit status.
  void dispatchBuildFinished(const QString& workspaceOrTarget, int32_t exitCode);

  /// @brief Dispatches `GRIDLOCK_AUTOCMD_THEME_CHANGED` on the GUI thread.
  /// @param themeId Active theme identifier.
  /// @param isDark True when the active theme uses dark polarity.
  void dispatchThemeChanged(const QString& themeId, bool isDark);

  /// @brief Dispatches vetoable `GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE`.
  /// @param targetPath Executable or launch target path.
  /// @param rankCount Configured MPI rank count.
  /// @returns True if a hook vetoed the debug launch.
  bool dispatchDebugLaunchPre(const QString& targetPath, int32_t rankCount);

  /// @brief Dispatches `GRIDLOCK_AUTOCMD_DEBUG_SESSION_START` on the GUI thread.
  /// @param targetPath Executable or launch target path.
  /// @param rankCount Active MPI rank count.
  void dispatchDebugSessionStart(const QString& targetPath, int32_t rankCount);

  /// @brief Dispatches `GRIDLOCK_AUTOCMD_RANK_STOPPED` (and `BREAKPOINT_HIT` when `reason` indicates a breakpoint stop) on the GUI thread.
  /// @param rankId Stopped MPI rank index.
  /// @param file Source file path at stop location.
  /// @param lineOneBased 1-based source line number.
  /// @param reason Stop reason string from the debugger backend.
  void dispatchRankStopped(int32_t rankId,
                           const QString& file,
                           uint32_t lineOneBased,
                           const QString& reason);

  /// @brief Dispatches `GRIDLOCK_AUTOCMD_FINALIZE_DETECTED` when a rank enters `MPI_Finalize()`.
  /// @param rankId MPI rank entering finalization.
  /// @param file Source file path at stop location.
  /// @param lineOneBased 1-based source line number.
  /// @param primitive Finalization primitive name.
  void dispatchFinalizeDetected(int32_t rankId,
                                const QString& file,
                                uint32_t lineOneBased,
                                const QString& primitive);

  /// @brief Dispatches `GRIDLOCK_EVENT_PANE_FOCUS_CHANGED` when keyboard focus switches split panes.
  void dispatchPaneFocusChanged(uint64_t paneId,
                                uint64_t bufferId = 0u,
                                const QString& fileOrUri = QString());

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
                               const QString& reason = QString(),
                               uint64_t paneId = 0u);

  gridlock_autocmd_api_t m_vtable = {};
  mutable std::mutex m_mutex;
  uint64_t m_nextHookId = 1u;
  std::array<std::vector<AutocmdHook>, GRIDLOCK_AUTOCMD_EVENT_COUNT> m_hooks;
};

}  // namespace gridlock::core::plugins
