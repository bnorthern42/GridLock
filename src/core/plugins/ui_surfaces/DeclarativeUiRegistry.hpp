/// @file DeclarativeUiRegistry.hpp
/// @brief Implements `gridlock_ui_api_t` (declarative panels, retained 2D canvases, anchored popups, status-bar segments, and non-blocking prompt dialogs) with automatic `IPluginSubsystem` unload cleanup.

#pragma once

#include "../IPluginSubsystem.hpp"
#include "PluginPanelModel.hpp"
#include "gridlock/plugin_api.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

#include <QHash>
#include <QImage>
#include <QMap>
#include <QObject>
#include <QPointF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::plugins {

/// @brief Host-owned copy of a single C99 `gridlock_profile_span_t` (ABI v2.1).
struct PluginProfileSpan {
  QString path;
  QString name;
  QString lane;
  QString filePath;
  int32_t depth = 0;
  int32_t rank = -1;
  int32_t line = 0;
  double startUs = 0.0;
  double endUs = 0.0;
  double inclusiveMs = 0.0;
  double exclusiveMs = 0.0;
  uint64_t callCount = 1u;
  QMap<QString, QString> attributes;
};

/// @brief Host-owned copy of a `gridlock_profile_dataset_desc_t` run pushed via `ui->publish_profile_dataset` (ABI v2.1).
struct PluginProfileDataset {
  uint32_t ownerPluginId = 0u;
  QString pluginId;
  QString providerId;
  QString label;
  QString sourcePath;
  QString metricUnit = QStringLiteral("ms");
  bool hasTimestamps = false;
  bool appendComparison = false;
  double totalDurationMs = 0.0;
  QVector<PluginProfileSpan> spans;
  QMap<QString, QString> metadata;
};

/// @brief Host-owned copy of a `gridlock_profile_artifact_desc_t` notification pushed via `ui->publish_profile_artifact` (ABI v2.1).
struct PluginProfileArtifact {
  uint32_t ownerPluginId = 0u;
  QString pluginId;
  QString providerId;
  QString format;
  QString artifactPath;
  QString label;
  uint32_t flags = 0u;
};

/// @brief Host-owned copy of a single C99 `gridlock_draw_cmd_t` retained for painting inside `PluginCanvasWidget`.
struct RetainedDrawCmd {
  /// @brief Drawing primitive operation (`Clear`, `Line`, `Rect`, `Circle`, `Polyline`, `Text`, etc.).
  gridlock_draw_op_t op = GRIDLOCK_DRAW_CLEAR;
  /// @brief World-space X origin.
  float x = 0.0f;
  /// @brief World-space Y origin.
  float y = 0.0f;
  /// @brief Width or secondary X endpoint.
  float w = 0.0f;
  /// @brief Height or secondary Y endpoint.
  float h = 0.0f;
  /// @brief Circle or corner radius in world units.
  float radius = 0.0f;
  /// @brief Stroke thickness in logical pixels.
  float strokeWidth = 1.5f;
  /// @brief Packed RGBA8888 stroke color (`0` disables stroke).
  uint32_t rgbaStroke = 0u;
  /// @brief Packed RGBA8888 fill color (`0` disables fill).
  uint32_t rgbaFill = 0u;
  /// @brief Polyline or polygon vertex list in world space.
  QVector<QPointF> points;
  /// @brief UTF-8 label text for `GRIDLOCK_DRAW_TEXT`.
  QString text;
  /// @brief Font size in points for `GRIDLOCK_DRAW_TEXT`.
  float fontPt = 9.0f;
};

/// @brief Immutable snapshot of a declarative canvas panel's retained draw list, scalar heatmap grid, and RGBA backing image.
struct CanvasSurfaceSnapshot {
  /// @brief Ordered vector drawing primitives replayed on paint.
  QVector<RetainedDrawCmd> drawCommands;
  /// @brief Rasterized heatmap or RGBA8888 pixel buffer blitted beneath `drawCommands`.
  QImage backingImage;
  /// @brief Optional row-major scalar values retained for hover value readout.
  QVector<float> scalarGrid;
  /// @brief Number of rows in `scalarGrid`.
  uint32_t gridRows = 0u;
  /// @brief Number of columns in `scalarGrid`.
  uint32_t gridCols = 0u;
  /// @brief Lower colormap normalization bound for `scalarGrid`.
  float vmin = 0.0f;
  /// @brief Upper colormap normalization bound for `scalarGrid`.
  float vmax = 1.0f;
  /// @brief Colormap preset applied when rasterizing `scalarGrid`.
  gridlock_colormap_t colormap = GRIDLOCK_CMAP_VIRIDIS;
  /// @brief Monotonic snapshot counter incremented on every canvas submission.
  uint64_t revision = 0u;
};

/// @brief Metadata for a plugin-created declarative dock panel.
struct DeclarativePanelInfo {
  /// @brief Unique panel identifier assigned by `DeclarativeUiRegistry`.
  uint64_t panelId = GRIDLOCK_INVALID_PANEL_ID;
  /// @brief Numeric plugin ID that owns the panel.
  uint32_t ownerPluginId = 0u;
  /// @brief String plugin identifier.
  QString pluginIdStr;
  /// @brief Stable key allowing a plugin to update or reuse an existing panel.
  QString panelKey;
  /// @brief Human-readable dock title.
  QString title;
  /// @brief Panel presentation kind (`Table`, `Tree`, `Text`, `Canvas`, or `Buffer`).
  GridLockPanelKind kind = GRIDLOCK_PANEL_TABLE;
  /// @brief Preferred Qt dock area when first shown.
  GridLockPanelDockArea dockArea = GRIDLOCK_PANEL_DOCK_BOTTOM;
  /// @brief Associated `BufferExtensionStore` buffer ID for buffer-backed panels.
  uint64_t customBufferId = 0u;
  /// @brief Optional Font Awesome 7 / QtAwesome glyph codepoint (`0` = default host icon).
  uint32_t faIconCode = 0u;
};

/// @brief Geometry and content specification for a floating popup anchored to an editor buffer location.
struct DeclarativePopupSpec {
  /// @brief Unique popup identifier.
  uint64_t popupId = GRIDLOCK_INVALID_POPUP_ID;
  /// @brief Numeric plugin ID that opened the popup.
  uint32_t ownerPluginId = 0u;
  /// @brief String plugin identifier.
  QString pluginIdStr;
  /// @brief Optional popup header title.
  QString title;
  /// @brief Popup body text.
  QString body;
  /// @brief Buffer ID anchoring the popup position.
  uint64_t anchorBufferId = 0u;
  /// @brief 1-based anchor line number.
  uint32_t anchorLine = 1u;
  /// @brief 0-based anchor column.
  uint32_t anchorCol = 0u;
  /// @brief Preferred popup width in logical pixels.
  uint32_t widthPx = 280u;
  /// @brief Preferred popup height in logical pixels.
  uint32_t heightPx = 96u;
  /// @brief Whether to render a frame border around the popup.
  bool border = true;
  /// @brief Whether the popup accepts keyboard focus.
  bool focusable = false;
};

/// @brief Declarative status-bar segment owned by a plugin.
struct DeclarativeStatusSegment {
  /// @brief Numeric plugin ID that owns the segment.
  uint32_t ownerPluginId = 0u;
  /// @brief String plugin identifier.
  QString pluginIdStr;
  /// @brief Unique segment identifier.
  QString segmentId;
  /// @brief Displayed status text.
  QString text;
  /// @brief Hover tooltip text.
  QString tooltip;
  /// @brief Semantic `ThemePalette` color token.
  QString colorToken;
  /// @brief Display ordering priority.
  int32_t priority = 0;
  /// @brief Optional Font Awesome 7 / QtAwesome glyph codepoint (`0` = no icon).
  uint32_t faIconCode = 0u;
  /// @brief Optional click callback invoked when the segment is clicked.
  GridLockStatusItemCallback onClick = nullptr;
  /// @brief Opaque plugin-owned context pointer passed to `onClick`.
  void* pluginCtx = nullptr;
  /// @brief Owning plugin's host API vtable passed to `onClick`.
  const gridlock_host_api_t* hostApi = nullptr;
};

/// @brief Owns declarative plugin panel models, retained 2D canvas snapshots, floating popups, status-bar segments, and non-blocking async prompt callbacks.
/// @par Concurrency & Re-Entrancy
/// All tables are protected by `m_mutex` and snapshotted before emitting Qt signals or invoking C99
/// canvas/status/prompt callbacks so plugins may mutate UI state re-entrantly without deadlocking.
class DeclarativeUiRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Constructs the registry and initializes the C99 `gridlock_ui_api_t` vtable.
  /// @param parent Optional Qt parent object.
  explicit DeclarativeUiRegistry(QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~DeclarativeUiRegistry() override = default;

  /// @brief Returns the immutable C99 `gridlock_ui_api_t` vtable pointer.
  /// @returns Pointer to the `gridlock_ui_api_t` dispatch table.
  const gridlock_ui_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Destroys all panels, popups, status segments, and pending prompt callbacks owned by `numericPluginId`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Destroys every registered declarative UI object across all plugins.
  void clearAll() override;

  /// @brief Installs host split-pane hooks (used by `MainWindow` / `EditorTabManager`).
  void setSplitPaneHooks(std::function<uint64_t()> getActivePaneFn,
                         std::function<uint64_t(int32_t, const QString&)> splitPaneFn,
                         std::function<GridLockStatus(uint64_t)> focusPaneFn,
                         std::function<GridLockStatus(uint64_t)> closePaneFn);

  /// @brief Returns the `PluginPanelModel` backing `panelId`, or null if absent.
  /// @param panelId Declarative panel identifier.
  /// @returns Backing model pointer or null.
  PluginPanelModel* panelModel(uint64_t panelId) const;

  /// @brief Returns metadata for `panelId`, or `std::nullopt` if absent.
  /// @param panelId Declarative panel identifier.
  /// @returns Panel metadata if present.
  std::optional<DeclarativePanelInfo> panelInfo(uint64_t panelId) const;

  /// @brief Returns all active declarative panel IDs.
  /// @returns Vector of active panel identifiers.
  QVector<uint64_t> panelIds() const;

  /// @brief Returns the specification for `popupId`, or `std::nullopt` if closed.
  /// @param popupId Declarative popup identifier.
  /// @returns Popup geometry and content specification if open.
  std::optional<DeclarativePopupSpec> popupSpec(uint64_t popupId) const;

  /// @brief Returns all currently open floating popup IDs.
  /// @returns Vector of open popup identifiers.
  QVector<uint64_t> popupIds() const;

  /// @brief Returns the `DeclarativeStatusSegment` for `segmentId`, or `std::nullopt`.
  /// @param segmentId Status segment identifier.
  /// @returns Status segment descriptor if registered.
  std::optional<DeclarativeStatusSegment> statusSegment(const QString& segmentId) const;

  /// @brief Returns all active status segment IDs.
  /// @returns List of registered status segment identifiers.
  QStringList statusSegmentIds() const;

  /// @brief Invokes the click callback bound to `segmentId`.
  /// @param segmentId Status segment identifier.
  /// @returns `GRIDLOCK_OK` on success or `GRIDLOCK_ERR_NOT_FOUND` if absent.
  GridLockStatus invokeStatusSegmentClick(const QString& segmentId);

  /// @brief Delivers the user's modal prompt response to the pending `promptId` callback and removes the pending entry.
  /// @param promptId Pending prompt request identifier.
  /// @param accepted True if the user confirmed the prompt.
  /// @param value Entered text value.
  void completePrompt(uint64_t promptId, bool accepted, const QString& value);

  /// @brief Removes `panelId` from the registry and emits `panelDestroyed()`.
  /// @param panelId Declarative panel identifier.
  void destroyPanel(uint64_t panelId);

  /// @brief Returns a copy of the latest `CanvasSurfaceSnapshot` for `panelId`, or `std::nullopt` if absent.
  /// @param panelId Declarative canvas panel identifier.
  /// @returns Copy of the retained canvas snapshot if present.
  std::optional<CanvasSurfaceSnapshot> canvasSnapshot(uint64_t panelId) const;

  /// @brief Rasterizes a row-major `float` scalar grid into a `QImage::Format_RGBA8888` using a 256-entry colormap LUT.
  /// @param data Row-major scalar array.
  /// @param rows Number of rows.
  /// @param cols Number of columns.
  /// @param vmin Minimum scalar value bound.
  /// @param vmax Maximum scalar value bound.
  /// @param cmap Colormap preset (`Viridis`, `Plasma`, `Inferno`, `Gray`, `Coolwarm`).
  /// @returns Rasterized RGBA8888 image.
  static QImage scalarGridToImage(const float* data,
                                  uint32_t rows,
                                  uint32_t cols,
                                  float vmin,
                                  float vmax,
                                  gridlock_colormap_t cmap);

  /// @brief Dispatches a canvas click event in world and grid coordinates to the plugin's registered `gridlock_canvas_click_cb`, if any.
  /// @param panelId Canvas panel identifier.
  /// @param worldX World-space X coordinate.
  /// @param worldY World-space Y coordinate.
  /// @param gridRow Hit scalar-grid row (`-1` if outside).
  /// @param gridCol Hit scalar-grid column (`-1` if outside).
  /// @param button Mouse button bit/index.
  void invokeCanvasClick(uint64_t panelId,
                         float worldX,
                         float worldY,
                         int32_t gridRow,
                         int32_t gridCol,
                         int32_t button);

  /// @brief Returns true when `panelId` has a registered keyboard handler callback.
  /// @param panelId Canvas panel identifier.
  /// @returns True if a key handler is attached.
  bool hasCanvasKeyHandler(uint64_t panelId) const;

  /// @brief Dispatches a canvas key press event to the plugin's registered `gridlock_canvas_key_cb`, if any.
  /// @param panelId Canvas panel identifier.
  /// @param keyName Human-readable key name.
  /// @param qtKey Qt key enum value.
  /// @param modifiers Active modifier bitmask.
  void invokeCanvasKey(uint64_t panelId, const QString& keyName, int32_t qtKey, uint32_t modifiers);

  /// @brief Returns the most recently published structured profile dataset, if any.
  [[nodiscard]] std::optional<PluginProfileDataset> lastProfileDataset() const;
  /// @brief Returns all published profile artifact notifications (newest last).
  [[nodiscard]] QVector<PluginProfileArtifact> publishedProfileArtifacts() const;

 signals:
  /// @brief Emitted when a new declarative panel is created.
  void panelCreated(uint64_t panelId);
  /// @brief Emitted when a plugin pushes structured profile spans/metadata via `ui->publish_profile_dataset`.
  void profileDatasetPublished(const gridlock::core::plugins::PluginProfileDataset& dataset);
  /// @brief Emitted when a plugin publishes a generated profile artifact path via `ui->publish_profile_artifact`.
  void profileArtifactPublished(const gridlock::core::plugins::PluginProfileArtifact& artifact);
  /// @brief Emitted when a panel's tabular/tree/text rows are replaced.
  void panelUpdated(uint64_t panelId);
  /// @brief Emitted when a canvas panel receives new draw commands or pixel blits.
  void canvasUpdated(uint64_t panelId);
  /// @brief Emitted when a plugin closes a panel via `ui->close_panel`.
  void panelClosed(uint64_t panelId, const QString& panelKey);
  /// @brief Emitted when a panel is destroyed during close or plugin unload.
  void panelDestroyed(uint64_t panelId);
  /// @brief Emitted when a plugin opens a floating popup.
  void popupOpened(uint64_t popupId);
  /// @brief Emitted when a floating popup closes.
  void popupClosed(uint64_t popupId);
  /// @brief Emitted when a declarative status-bar segment is created or updated.
  void statusSegmentUpdated(const QString& segmentId);
  /// @brief Emitted when a declarative status-bar segment is removed.
  void statusSegmentRemoved(const QString& segmentId);
  /// @brief Emitted when a plugin initiates a non-blocking text prompt dialog.
  void promptRequested(uint64_t promptId,
                       const QString& title,
                       const QString& label,
                       const QString& defaultValue,
                       const QString& placeholder);

 private:
  struct ManagedPanel {
    DeclarativePanelInfo info;
    std::unique_ptr<PluginPanelModel> model;
    CanvasSurfaceSnapshot canvas;
    gridlock_canvas_click_cb canvasClickCb = nullptr;
    void* canvasClickUserData = nullptr;
    gridlock_canvas_key_cb canvasKeyCb = nullptr;
    void* canvasKeyUserData = nullptr;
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
  static GridLockStatus GRIDLOCK_CALL cbCanvasSubmitCommands(void* hostCtx,
                                                             gridlock_panel_id_t panelId,
                                                             const gridlock_draw_cmd_t* cmds,
                                                             uint32_t count) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbCanvasBlitScalarGrid(void* hostCtx,
                                                             gridlock_panel_id_t panelId,
                                                             const float* data,
                                                             uint32_t rows,
                                                             uint32_t cols,
                                                             float vmin,
                                                             float vmax,
                                                             gridlock_colormap_t cmap) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbCanvasBlitRgba(void* hostCtx,
                                                       gridlock_panel_id_t panelId,
                                                       const uint8_t* rgbaBytes,
                                                       uint32_t width,
                                                       uint32_t height) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbCanvasSetClickHandler(void* hostCtx,
                                                              gridlock_panel_id_t panelId,
                                                              gridlock_canvas_click_cb cb,
                                                              void* userData) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbCanvasSetKeyHandler(void* hostCtx,
                                                            gridlock_panel_id_t panelId,
                                                            gridlock_canvas_key_cb cb,
                                                            void* userData) noexcept;
  static uint64_t GRIDLOCK_CALL cbGetActivePaneId(void* hostCtx) noexcept;
  static uint64_t GRIDLOCK_CALL cbSplitPane(void* hostCtx,
                                            int32_t orientation,
                                            const char* filePathUtf8) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbFocusPane(void* hostCtx, uint64_t paneId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbClosePane(void* hostCtx, uint64_t paneId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbPublishProfileDataset(
      void* hostCtx, const gridlock_profile_dataset_desc_t* desc) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbPublishProfileArtifact(
      void* hostCtx, const gridlock_profile_artifact_desc_t* desc) noexcept;

  gridlock_ui_api_t m_vtable = {};
  mutable std::mutex m_mutex;
  uint64_t m_nextPanelId = 1u;
  uint64_t m_nextPopupId = 1u;
  uint64_t m_nextPromptId = 1u;
  uint64_t m_headlessActivePaneId = 1u;
  uint64_t m_nextHeadlessPaneId = 2u;
  QSet<uint64_t> m_headlessPaneIds{1u};
  std::function<uint64_t()> m_getActivePaneFn;
  std::function<uint64_t(int32_t, const QString&)> m_splitPaneFn;
  std::function<GridLockStatus(uint64_t)> m_focusPaneFn;
  std::function<GridLockStatus(uint64_t)> m_closePaneFn;
  std::unordered_map<uint64_t, ManagedPanel> m_panels;
  QHash<QString, uint64_t> m_panelKeyToId;
  std::unordered_map<uint64_t, DeclarativePopupSpec> m_popups;
  QHash<QString, DeclarativeStatusSegment> m_statusSegments;
  std::unordered_map<uint64_t, PendingPrompt> m_pendingPrompts;
  std::optional<PluginProfileDataset> m_lastProfileDataset;
  QVector<PluginProfileArtifact> m_publishedArtifacts;
};

}  // namespace gridlock::core::plugins
