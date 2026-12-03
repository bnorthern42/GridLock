/**
 * @file DeclarativeUiRegistry.hpp
 * @brief Implements `gridlock_ui_api_t` (declarative panels, anchored popups, status segments,
 *        and non-blocking prompt dialogs) with automatic `IPluginSubsystem` unload cleanup.
 */

#pragma once

#include "../IPluginSubsystem.hpp"
#include "PluginPanelModel.hpp"
#include "gridlock/plugin_api.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::plugins {

struct DeclarativePanelInfo {
  uint64_t panelId = GRIDLOCK_INVALID_PANEL_ID;
  uint32_t ownerPluginId = 0u;
  QString pluginIdStr;
  QString panelKey;
  QString title;
  GridLockPanelKind kind = GRIDLOCK_PANEL_TABLE;
  GridLockPanelDockArea dockArea = GRIDLOCK_PANEL_DOCK_BOTTOM;
  uint64_t customBufferId = 0u;
};

struct DeclarativePopupSpec {
  uint64_t popupId = GRIDLOCK_INVALID_POPUP_ID;
  uint32_t ownerPluginId = 0u;
  QString pluginIdStr;
  QString title;
  QString body;
  uint64_t anchorBufferId = 0u;
  uint32_t anchorLine = 1u;
  uint32_t anchorCol = 0u;
  uint32_t widthPx = 280u;
  uint32_t heightPx = 96u;
  bool border = true;
  bool focusable = false;
};

struct DeclarativeStatusSegment {
  uint32_t ownerPluginId = 0u;
  QString pluginIdStr;
  QString segmentId;
  QString text;
  QString tooltip;
  QString colorToken;
  int32_t priority = 0;
  GridLockStatusItemCallback onClick = nullptr;
  void* pluginCtx = nullptr;
  const gridlock_host_api_t* hostApi = nullptr;
};

/**
 * @class DeclarativeUiRegistry
 * @brief Owns declarative plugin panel models, floating popups, status-bar segments, and async prompts.
 */
class DeclarativeUiRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit DeclarativeUiRegistry(QObject* parent = nullptr);
  ~DeclarativeUiRegistry() override = default;

  const gridlock_ui_api_t* vtable() const noexcept { return &m_vtable; }

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  PluginPanelModel* panelModel(uint64_t panelId) const;
  std::optional<DeclarativePanelInfo> panelInfo(uint64_t panelId) const;
  QVector<uint64_t> panelIds() const;

  std::optional<DeclarativePopupSpec> popupSpec(uint64_t popupId) const;
  QVector<uint64_t> popupIds() const;

  std::optional<DeclarativeStatusSegment> statusSegment(const QString& segmentId) const;
  QStringList statusSegmentIds() const;
  GridLockStatus invokeStatusSegmentClick(const QString& segmentId);

  void completePrompt(uint64_t promptId, bool accepted, const QString& value);

 signals:
  void panelCreated(uint64_t panelId);
  void panelUpdated(uint64_t panelId);
  void panelClosed(uint64_t panelId, const QString& panelKey);
  void popupOpened(uint64_t popupId);
  void popupClosed(uint64_t popupId);
  void statusSegmentUpdated(const QString& segmentId);
  void statusSegmentRemoved(const QString& segmentId);
  void promptRequested(uint64_t promptId,
                       const QString& title,
                       const QString& label,
                       const QString& defaultValue,
                       const QString& placeholder);

 private:
  struct ManagedPanel {
    DeclarativePanelInfo info;
    std::unique_ptr<PluginPanelModel> model;
  };

  struct PendingPrompt {
    uint32_t ownerPluginId = 0u;
    gridlock_prompt_reply_fn_t callback = nullptr;
    void* userData = nullptr;
  };

  static GridLockStatus GRIDLOCK_CALL cbCreatePanel(void* hostCtx,
                                                    const gridlock_panel_desc_t* desc,
                                                    gridlock_panel_id_t* outPanelId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbClosePanel(void* hostCtx, gridlock_panel_id_t panelId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbUpdatePanelRows(void* hostCtx,
                                                        gridlock_panel_id_t panelId,
                                                        const gridlock_panel_row_t* rows,
                                                        size_t rowCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbOpenPopup(void* hostCtx,
                                                  const gridlock_popup_desc_t* desc,
                                                  gridlock_popup_id_t* outPopupId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbClosePopup(void* hostCtx, gridlock_popup_id_t popupId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetStatusSegment(void* hostCtx,
                                                         const gridlock_status_segment_desc_t* desc) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbRemoveStatusSegment(void* hostCtx,
                                                            const char* segmentIdUtf8) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbPromptInput(void* hostCtx,
                                                    const gridlock_prompt_desc_t* desc,
                                                    gridlock_prompt_reply_fn_t replyCb,
                                                    void* userData) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbShowToast(void* hostCtx,
                                                  GridLockDialogSeverity severity,
                                                  const char* titleUtf8,
                                                  const char* bodyUtf8,
                                                  int32_t durationMs) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbNavigateToLocation(void* hostCtx,
                                                           const char* fileUtf8,
                                                           int32_t line,
                                                           int32_t column) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetThemeInfo(void* hostCtx,
                                                     GridLockThemeInfo* outTheme) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbEmitStructuredEvent(void* hostCtx,
                                                            const char* channelUtf8,
                                                            const char* jsonPayloadUtf8) noexcept;

  gridlock_ui_api_t m_vtable{};
  mutable std::mutex m_mutex;
  uint64_t m_nextPanelId = 1u;
  uint64_t m_nextPopupId = 1u;
  uint64_t m_nextPromptId = 1u;
  std::unordered_map<uint64_t, ManagedPanel> m_panels;
  QHash<QString, uint64_t> m_panelKeyToId;
  std::unordered_map<uint64_t, DeclarativePopupSpec> m_popups;
  QHash<QString, DeclarativeStatusSegment> m_statusSegments;
  std::unordered_map<uint64_t, PendingPrompt> m_pendingPrompts;
};

}  // namespace gridlock::core::plugins
