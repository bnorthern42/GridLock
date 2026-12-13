// Implements `gridlock_ui_api_t` (declarative panels, retained 2D canvases,
// anchored popups, status-bar segments, and non-blocking prompt dialogs) with
// automatic `IPluginSubsystem` unload cleanup.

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
#include <QImage>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::plugins {

// Host-owned copy of a single C99 `gridlock_draw_cmd_t` retained for painting
// inside `PluginCanvasWidget`.
struct RetainedDrawCmd {
  // Drawing primitive operation (`Clear`, `Line`, `Rect`, `Circle`, `Polyline`,
  // `Text`, etc.).
  gridlock_draw_op_t op = GRIDLOCK_DRAW_CLEAR;
  // World-space X origin.
  float x = 0.0f;
  // World-space Y origin.
  float y = 0.0f;
  // Width or secondary X endpoint.
  float w = 0.0f;
  // Height or secondary Y endpoint.
  float h = 0.0f;
  // Circle or corner radius in world units.
  float radius = 0.0f;
  // Stroke thickness in logical pixels.
  float strokeWidth = 1.5f;
  // Packed RGBA8888 stroke color (`0` disables stroke).
  uint32_t rgbaStroke = 0u;
  // Packed RGBA8888 fill color (`0` disables fill).
  uint32_t rgbaFill = 0u;
  // Polyline or polygon vertex list in world space.
  QVector<QPointF> points;
  // UTF-8 label text for `GRIDLOCK_DRAW_TEXT`.
  QString text;
  // Font size in points for `GRIDLOCK_DRAW_TEXT`.
  float fontPt = 9.0f;
};

// Immutable snapshot of a declarative canvas panel's retained draw list,
// scalar heatmap grid, and RGBA backing image.
struct CanvasSurfaceSnapshot {
  // Ordered vector drawing primitives replayed on paint.
  QVector<RetainedDrawCmd> drawCommands;
  // Rasterized heatmap or RGBA8888 pixel buffer blitted beneath `drawCommands`.
  QImage backingImage;
  // Optional row-major scalar values retained for hover value readout.
  QVector<float> scalarGrid;
  // Number of rows in `scalarGrid`.
  uint32_t gridRows = 0u;
  // Number of columns in `scalarGrid`.
  uint32_t gridCols = 0u;
  // Lower colormap normalization bound for `scalarGrid`.
  float vmin = 0.0f;
  // Upper colormap normalization bound for `scalarGrid`.
  float vmax = 1.0f;
  // Colormap preset applied when rasterizing `scalarGrid`.
  gridlock_colormap_t colormap = GRIDLOCK_CMAP_VIRIDIS;
  // Monotonic snapshot counter incremented on every canvas submission.
  uint64_t revision = 0u;
};

// Metadata for a plugin-created declarative dock panel.
struct DeclarativePanelInfo {
  // Unique panel identifier assigned by `DeclarativeUiRegistry`.
  uint64_t panelId = GRIDLOCK_INVALID_PANEL_ID;
  // Numeric plugin ID that owns the panel.
  uint32_t ownerPluginId = 0u;
  // String plugin identifier.
  QString pluginIdStr;
  // Stable key allowing a plugin to update or reuse an existing panel.
  QString panelKey;
  // Human-readable dock title.
  QString title;
  // Panel presentation kind (`Table`, `Tree`, `Text`, `Canvas`, or `Buffer`).
  GridLockPanelKind kind = GRIDLOCK_PANEL_TABLE;
  // Preferred Qt dock area when first shown.
  GridLockPanelDockArea dockArea = GRIDLOCK_PANEL_DOCK_BOTTOM;
  // Associated `BufferExtensionStore` buffer ID for buffer-backed panels.
  uint64_t customBufferId = 0u;
};

// Geometry and content specification for a floating popup anchored to an editor
// buffer location.
struct DeclarativePopupSpec {
  // Unique popup identifier.
  uint64_t popupId = GRIDLOCK_INVALID_POPUP_ID;
  // Numeric plugin ID that opened the popup.
  uint32_t ownerPluginId = 0u;
  // String plugin identifier.
  QString pluginIdStr;
  // Optional popup header title.
  QString title;
  // Popup body text.
  QString body;
  // Buffer ID anchoring the popup position.
  uint64_t anchorBufferId = 0u;
  // 1-based anchor line number.
  uint32_t anchorLine = 1u;
  // 0-based anchor column.
  uint32_t anchorCol = 0u;
  // Preferred popup width in logical pixels.
  uint32_t widthPx = 280u;
  // Preferred popup height in logical pixels.
  uint32_t heightPx = 96u;
  // Whether to render a frame border around the popup.
  bool border = true;
  // Whether the popup accepts keyboard focus.
  bool focusable = false;
};

// Declarative status-bar segment owned by a plugin.
struct DeclarativeStatusSegment {
  // Numeric plugin ID that owns the segment.
  uint32_t ownerPluginId = 0u;
  // String plugin identifier.
  QString pluginIdStr;
  // Unique segment identifier.
  QString segmentId;
  // Displayed status text.
  QString text;
  // Hover tooltip text.
  QString tooltip;
  // Semantic `ThemePalette` color token.
  QString colorToken;
  // Display ordering priority.
  int32_t priority = 0;
  // Optional click callback invoked when the segment is clicked.
  GridLockStatusItemCallback onClick = nullptr;
  // Opaque plugin-owned context pointer passed to `onClick`.
  void* pluginCtx = nullptr;
  // Owning plugin's host API vtable passed to `onClick`.
  const gridlock_host_api_t* hostApi = nullptr;
};

// Owns declarative plugin panel models, retained 2D canvas snapshots, floating
// popups, status-bar segments, and non-blocking async prompt callbacks.
//
// All tables are protected by `m_mutex` and snapshotted before emitting Qt
// signals or invoking C99 canvas/status/prompt callbacks so plugins may
// mutate UI state re-entrantly without deadlocking.
class DeclarativeUiRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  // Constructs the registry and initializes the C99 `gridlock_ui_api_t` vtable.
  explicit DeclarativeUiRegistry(QObject* parent = nullptr);

  // Default virtual destructor.
  ~DeclarativeUiRegistry() override = default;

  // Returns the immutable C99 `gridlock_ui_api_t` vtable pointer.
  const gridlock_ui_api_t* vtable() const noexcept { return &m_vtable; }

  // Destroys all panels, popups, status segments, and pending prompt callbacks
  // owned by `numericPluginId`.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  // Destroys every registered declarative UI object across all plugins.
  void clearAll() override;

  // Returns the `PluginPanelModel` backing `panelId`, or null if absent.
  PluginPanelModel* panelModel(uint64_t panelId) const;

  // Returns metadata for `panelId`, or `std::nullopt` if absent.
  std::optional<DeclarativePanelInfo> panelInfo(uint64_t panelId) const;

  // Returns all active declarative panel IDs.
  QVector<uint64_t> panelIds() const;

  // Returns the specification for `popupId`, or `std::nullopt` if closed.
  std::optional<DeclarativePopupSpec> popupSpec(uint64_t popupId) const;

  // Returns all currently open floating popup IDs.
  QVector<uint64_t> popupIds() const;

  // Returns the `DeclarativeStatusSegment` for `segmentId`, or `std::nullopt`.
  std::optional<DeclarativeStatusSegment> statusSegment(const QString& segmentId) const;

  // Returns all active status segment IDs.
  QStringList statusSegmentIds() const;

  // Invokes the click callback bound to `segmentId`.
  GridLockStatus invokeStatusSegmentClick(const QString& segmentId);

  // Delivers the user's modal prompt response to the pending `promptId`
  // callback and removes the pending entry.
  void completePrompt(uint64_t promptId, bool accepted, const QString& value);

  // Removes `panelId` from the registry and emits `panelDestroyed()`.
  void destroyPanel(uint64_t panelId);

  // Returns a copy of the latest `CanvasSurfaceSnapshot` for `panelId`, or
  // `std::nullopt` if absent.
  std::optional<CanvasSurfaceSnapshot> canvasSnapshot(uint64_t panelId) const;

  // Rasterizes a row-major `float` scalar grid into a `QImage::Format_RGBA8888`
  // using a 256-entry colormap LUT (`Viridis`, `Plasma`, `Inferno`, `Gray`,
  // `Coolwarm`).
  static QImage scalarGridToImage(const float* data,
                                  uint32_t rows,
                                  uint32_t cols,
                                  float vmin,
                                  float vmax,
                                  gridlock_colormap_t cmap);

  // Dispatches a canvas click event in world and grid coordinates to the
  // plugin's registered `gridlock_canvas_click_cb`, if any.
  void invokeCanvasClick(uint64_t panelId,
                         float worldX,
                         float worldY,
                         int32_t gridRow,
                         int32_t gridCol,
                         int32_t button);

  // Returns true when `panelId` has a registered keyboard handler callback.
  bool hasCanvasKeyHandler(uint64_t panelId) const;

  // Dispatches a canvas key press event to the plugin's registered
  // `gridlock_canvas_key_cb`, if any.
  void invokeCanvasKey(uint64_t panelId, const QString& keyName, int32_t qtKey, uint32_t modifiers);

 signals:
  // Emitted when a new declarative panel is created.
  void panelCreated(uint64_t panelId);
  // Emitted when a panel's tabular/tree/text rows are replaced.
  void panelUpdated(uint64_t panelId);
  // Emitted when a canvas panel receives new draw commands or pixel blits.
  void canvasUpdated(uint64_t panelId);
  // Emitted when a plugin closes a panel via `ui->close_panel`.
  void panelClosed(uint64_t panelId, const QString& panelKey);
  // Emitted when a panel is destroyed during close or plugin unload.
  void panelDestroyed(uint64_t panelId);
  // Emitted when a plugin opens a floating popup.
  void popupOpened(uint64_t popupId);
  // Emitted when a floating popup closes.
  void popupClosed(uint64_t popupId);
  // Emitted when a declarative status-bar segment is created or updated.
  void statusSegmentUpdated(const QString& segmentId);
  // Emitted when a declarative status-bar segment is removed.
  void statusSegmentRemoved(const QString& segmentId);
  // Emitted when a plugin initiates a non-blocking text prompt dialog.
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

  gridlock_ui_api_t m_vtable = {};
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
