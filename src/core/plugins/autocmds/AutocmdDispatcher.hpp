/**
 * @file AutocmdDispatcher.hpp
 * @brief Ordered, glob-filtered, and vetoable `gridlock_autocmd_api_t` event dispatcher.
 */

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

/**
 * @class AutocmdDispatcher
 * @brief Maintains priority-sorted autocmd hooks across all 7 Milestone 1 event kinds.
 */
class AutocmdDispatcher : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  struct AutocmdHook {
    uint64_t hookId = 0u;
    uint32_t ownerPluginId = 0u;
    QString pluginIdStr;
    int32_t eventKind = 0;
    int32_t priority = 0;
    QString pattern;
    QRegularExpression compiledGlob;
    bool matchAll = true;
    QString group;
    bool once = false;
    gridlock_autocmd_fn_t callback = nullptr;
    void* pluginCtx = nullptr;
  };

  explicit AutocmdDispatcher(QObject* parent = nullptr);
  ~AutocmdDispatcher() override = default;

  const gridlock_autocmd_api_t* vtable() const noexcept { return &m_vtable; }

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  GridLockStatus subscribeHook(uint32_t ownerPluginId,
                               const QString& pluginIdStr,
                               const gridlock_autocmd_desc_t* desc,
                               uint64_t* outHookId);
  GridLockStatus unsubscribeHook(uint32_t ownerPluginId, uint64_t hookId);
  GridLockStatus clearGroup(uint32_t ownerPluginId, const QString& group);

  /**
   * @brief Dispatches buffer/cursor events (`BUF_READ_POST`, `BUF_WRITE_PRE`, `BUF_WRITE_POST`, `CURSOR_MOVED`).
   * @return `true` when `allowVeto` is set and a hook set `*event->veto = true` (cancelling the host operation).
   */
  bool dispatchBufferEvent(int32_t eventKind,
                           uint64_t bufferId,
                           const QString& fileOrUri,
                           uint32_t lineOneBased = 1u,
                           uint32_t colZeroBased = 0u,
                           bool allowVeto = false);

  /** @brief Dispatches `GRIDLOCK_AUTOCMD_MODE_CHANGED` on the GUI thread. */
  void dispatchModeChanged(uint64_t bufferId, const QString& fileOrUri, int32_t oldMode, int32_t newMode);

  /** @brief Dispatches `GRIDLOCK_AUTOCMD_BUILD_FINISHED` (marshaled onto the GUI thread when called asynchronously). */
  void dispatchBuildFinished(const QString& workspaceOrTarget, int32_t exitCode);

  /** @brief Dispatches `GRIDLOCK_AUTOCMD_THEME_CHANGED` on the GUI thread. */
  void dispatchThemeChanged(const QString& themeId, bool isDark);

  /** @brief Dispatches vetoable `GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE`; returns `true` if a hook set `*veto = true`. */
  bool dispatchDebugLaunchPre(const QString& targetPath, int32_t rankCount);

  /** @brief Dispatches `GRIDLOCK_AUTOCMD_DEBUG_SESSION_START` on the GUI thread. */
  void dispatchDebugSessionStart(const QString& targetPath, int32_t rankCount);

  /** @brief Dispatches `GRIDLOCK_AUTOCMD_RANK_STOPPED` (and `BREAKPOINT_HIT` when reason indicates a breakpoint). */
  void dispatchRankStopped(int32_t rankId,
                           const QString& file,
                           uint32_t lineOneBased,
                           const QString& reason);

  /** @brief Dispatches `GRIDLOCK_AUTOCMD_FINALIZE_DETECTED` when a rank enters `MPI_Finalize()`. */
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
