/*
 * plugin_ui_api.h - GridLock Plugin ABI v2.0 Declarative UI Surfaces Sub-Table (Milestone 2B)
 *
 * Pure C99 ABI header: zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_UI_API_H
#define GRIDLOCK_PLUGIN_UI_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

// Forward declaration of the root host vtable passed into UI callbacks.
struct gridlock_host_api_s;

// Opaque handle identifying a plugin-owned declarative dock or canvas panel.
typedef uint64_t gridlock_panel_id_t;
// Opaque handle identifying an anchored floating editor popup.
typedef uint64_t gridlock_popup_id_t;

// Sentinel value representing an invalid or closed panel handle.
#define GRIDLOCK_INVALID_PANEL_ID ((gridlock_panel_id_t)0u)
// Sentinel value representing an invalid or closed popup handle.
#define GRIDLOCK_INVALID_POPUP_ID ((gridlock_popup_id_t)0u)

// Signed 32-bit panel rendering kind (`GridLockPanelKindCode`).
typedef int32_t GridLockPanelKind;
// Snake-case alias for `GridLockPanelKind`.
typedef GridLockPanelKind gridlock_panel_kind_t;
// Declarative UI surface widget kinds supported by `create_panel`.
enum GridLockPanelKindCode {
  // Multi-column flat table populated via `update_panel_rows`.
  GRIDLOCK_PANEL_TABLE = 0,
  // Hierarchical tree table linked by `parent_row_id_utf8`.
  GRIDLOCK_PANEL_TREE = 1,
  // Monospace rich/plain text output panel.
  GRIDLOCK_PANEL_TEXT = 2,
  // Editor viewport attached to `custom_buffer_id`.
  GRIDLOCK_PANEL_CUSTOM_BUFFER = 3,
  // Hardware-friendly 2D vector, scalar-heatmap, and RGBA raster canvas.
  GRIDLOCK_PANEL_CANVAS = 4
};

// Signed 32-bit preferred dock placement (`GridLockPanelDockAreaCode`).
typedef int32_t GridLockPanelDockArea;
// Workstation dock zones where plugin panels can be mounted.
enum GridLockPanelDockAreaCode {
  // Mounted as a tab inside the bottom console dock.
  GRIDLOCK_PANEL_DOCK_BOTTOM = 0,
  // Mounted in the right inspection dock area.
  GRIDLOCK_PANEL_DOCK_RIGHT = 1,
  // Opened as a floating top-level tool window.
  GRIDLOCK_PANEL_DOCK_POPUP = 2
};

// Signed 32-bit 2D vector draw primitive opcode (`gridlock_draw_op_code_e`).
typedef int32_t gridlock_draw_op_t;
// Vector drawing primitives submitted to `GRIDLOCK_PANEL_CANVAS` panels.
enum gridlock_draw_op_code_e {
  // Clears the canvas background using `rgba_fill`.
  GRIDLOCK_DRAW_CLEAR = 0,
  // Draws a line segment from `(x, y)` to `(w, h)` using `rgba_stroke`.
  GRIDLOCK_DRAW_LINE = 1,
  // Connects `point_count` vertices in `points` with `stroke_width`.
  GRIDLOCK_DRAW_POLYLINE = 2,
  // Draws a rectangle at `(x, y)` of size `(w, h)` with optional fill/stroke.
  GRIDLOCK_DRAW_RECT = 3,
  // Draws a circle centered at `(x, y)` with `radius`.
  GRIDLOCK_DRAW_CIRCLE = 4,
  // Draws UTF-8 `text_utf8` anchored at `(x, y)` with `font_pt` size.
  GRIDLOCK_DRAW_TEXT = 5
};

// Signed 32-bit scientific colormap selector (`gridlock_colormap_code_e`).
typedef int32_t gridlock_colormap_t;
// Perceptually uniform and diverging colormaps for `canvas_blit_scalar_grid`.
enum gridlock_colormap_code_e {
  // Viridis perceptually uniform sequential palette.
  GRIDLOCK_CMAP_VIRIDIS = 0,
  // Plasma high-contrast sequential palette.
  GRIDLOCK_CMAP_PLASMA = 1,
  // Cool-warm diverging palette centered at `(vmin + vmax) / 2`.
  GRIDLOCK_CMAP_COOLWARM = 2,
  // Linear grayscale luminance ramp.
  GRIDLOCK_CMAP_GRAYSCALE = 3
};

// 2D floating-point vertex in canvas world coordinates.
typedef struct gridlock_point_f_s {
  // Horizontal coordinate in world/canvas units.
  float x;
  // Vertical coordinate in world/canvas units.
  float y;
} gridlock_point_f_t;

// Single 2D vector draw command submitted in batches via `canvas_submit_commands`.
// Colors are packed `0xRRGGBBAA` (alpha 0 disables stroke or fill).
typedef struct gridlock_draw_cmd_s {
  // Caller-filled `sizeof(gridlock_draw_cmd_t)`.
  uint32_t struct_size;
  // Primitive opcode (`gridlock_draw_op_code_e`).
  gridlock_draw_op_t op;
  // Anchor or start X coordinate.
  float x;
  // Anchor or start Y coordinate.
  float y;
  // Width (for rects) or end X coordinate (for lines).
  float w;
  // Height (for rects) or end Y coordinate (for lines).
  float h;
  // Circle radius for `GRIDLOCK_DRAW_CIRCLE`.
  float radius;
  // Outline stroke thickness in logical pixels.
  float stroke_width;
  // Packed `0xRRGGBBAA` stroke color (0 = no stroke).
  uint32_t rgba_stroke;
  // Packed `0xRRGGBBAA` fill or clear color (0 = transparent).
  uint32_t rgba_fill;
  // Optional vertex array for `GRIDLOCK_DRAW_POLYLINE`.
  const gridlock_point_f_t* points;
  // Number of vertices in `points`.
  uint32_t point_count;
  // Optional NUL-terminated UTF-8 label for `GRIDLOCK_DRAW_TEXT`.
  const char* text_utf8;
  // Font point size for `GRIDLOCK_DRAW_TEXT` (<= 0 uses host UI font size).
  float font_pt;
} gridlock_draw_cmd_t;

// Mouse click callback invoked on the GUI thread for `GRIDLOCK_PANEL_CANVAS`.
// `grid_row` and `grid_col` are 0-based heatmap cell indices (`-1` if outside).
typedef void (GRIDLOCK_CALL *gridlock_canvas_click_cb)(
    void* user_data,
    gridlock_panel_id_t panel_id,
    float world_x,
    float world_y,
    int32_t grid_row,
    int32_t grid_col,
    int32_t button);

// Signed 32-bit severity for toasts and modal dialogs (`GridLockDialogSeverityCode`).
typedef int32_t GridLockDialogSeverity;
// Semantic notification severity levels.
enum GridLockDialogSeverityCode {
  // Informational toast or dialog.
  GRIDLOCK_DIALOG_INFO = 0,
  // Warning toast or dialog.
  GRIDLOCK_DIALOG_WARNING = 1,
  // Error toast or dialog.
  GRIDLOCK_DIALOG_ERROR = 2,
  // Confirmation question prompt.
  GRIDLOCK_DIALOG_QUESTION = 3
};

// Signed 32-bit dialog button set (`GridLockDialogButtonsCode`).
typedef int32_t GridLockDialogButtons;
// Standard button combinations for plugin modal dialogs.
enum GridLockDialogButtonsCode {
  // Single OK dismissal button.
  GRIDLOCK_BUTTONS_OK = 1,
  // OK and Cancel confirmation buttons.
  GRIDLOCK_BUTTONS_OK_CANCEL = 2,
  // Yes and No binary choice buttons.
  GRIDLOCK_BUTTONS_YES_NO = 3
};

// Signed 32-bit dialog outcome (`GridLockDialogResultCode`).
typedef int32_t GridLockDialogResult;
// Return codes identifying which dialog button the user activated.
enum GridLockDialogResultCode {
  // User accepted with OK.
  GRIDLOCK_RESULT_OK = 1,
  // User cancelled or closed the dialog.
  GRIDLOCK_RESULT_CANCEL = 2,
  // User selected Yes.
  GRIDLOCK_RESULT_YES = 3,
  // User selected No.
  GRIDLOCK_RESULT_NO = 4
};

// Signed 32-bit UI surface identifier (`GridLockContextSurfaceCode`).
typedef int32_t GridLockContextSurface;
// Workstation context-menu surfaces extensible by plugins.
enum GridLockContextSurfaceCode {
  // Variables inspection tree dock.
  GRIDLOCK_SURFACE_VARIABLES = 1,
  // Source code editor canvas.
  GRIDLOCK_SURFACE_CODE_EDITOR = 2,
  // Call stack frames dock.
  GRIDLOCK_SURFACE_CALL_STACK = 3,
  // Breakpoints and EventPoints dock.
  GRIDLOCK_SURFACE_BREAKPOINTS = 4,
  // MPI Server Rack rank list.
  GRIDLOCK_SURFACE_RANK_LIST = 5
};

// Signed 32-bit plugin report rendering format (`GridLockReportFormatCode`).
typedef int32_t GridLockReportFormat;
// Content formats supported by the Plugin Report dock.
enum GridLockReportFormatCode {
  // GitHub-flavored Markdown rendered to themed HTML.
  GRIDLOCK_REPORT_MARKDOWN = 1,
  // Two-column key/value diagnostic summary table.
  GRIDLOCK_REPORT_KEY_VALUE_TABLE = 2,
  // Collapsible JSON tree inspector.
  GRIDLOCK_REPORT_JSON_TREE = 3
};

// Command invocation context passed to `GridLockCommandActionCallback`.
typedef struct GridLockCommandSpec {
  // Byte size of `GridLockCommandSpec` populated by the host.
  uint32_t struct_size;
  // Host ABI major version.
  uint32_t abi_major;
  // Host ABI minor version.
  uint32_t abi_minor;
  // Reserved bitmask (0 in ABI v2.0).
  uint32_t reserved_flags;
  // 0-based currently focused MPI rank.
  int32_t active_rank;
  // Total ranks in the active debug session (0 if idle).
  int32_t rank_count;
  // Invoked command identifier.
  const char* command_id_utf8;
  // Menu label displayed for the command.
  const char* menu_label_utf8;
  // Optional shortcut hint string.
  const char* shortcut_hint_utf8;
  // Optional argument string supplied by caller or keymap.
  const char* args_utf8;
} GridLockCommandSpec;

// Context payload passed to `GridLockContextActionFn` when invoked from a UI surface.
typedef struct GridLockSurfaceContext {
  // Byte size of `GridLockSurfaceContext` populated by the host.
  uint32_t struct_size;
  // Host ABI major version.
  uint32_t abi_major;
  // Host ABI minor version.
  uint32_t abi_minor;
  // Reserved bitmask (0 in ABI v2.0).
  uint32_t reserved_flags;
  // Originating surface (`GridLockContextSurfaceCode`).
  GridLockContextSurface surface;
  // 0-based MPI rank context.
  int32_t rank;
  // Active stack frame level (`-1` if not applicable).
  int32_t frame_level;
  // 1-based editor line (`-1` if not applicable).
  int32_t line;
  // 1-based editor column (`-1` if not applicable).
  int32_t column;
  // Breakpoint ID (`-1` if not applicable).
  int32_t bp_id;
  // Virtual memory address context (0 if none).
  uint64_t address;
  // Symbol or variable name under cursor (may be NULL).
  const char* symbol_utf8;
  // Associated type signature (may be NULL).
  const char* type_utf8;
  // Source file path (may be NULL).
  const char* file_utf8;
  // Selected text or formatted value (may be NULL).
  const char* selected_text_utf8;
} GridLockSurfaceContext;

// Active workstation theme palette snapshot returned by `get_theme_info` and
// delivered to `on_theme_changed`. All hex fields are NUL-terminated `#RRGGBB`
// strings satisfying GridLock's WCAG 2.1 AA contrast guarantees.
typedef struct GridLockThemeInfo {
  // Caller-filled `sizeof(GridLockThemeInfo)`.
  uint32_t struct_size;
  // Host ABI major version populated on output.
  uint32_t abi_major;
  // Host ABI minor version populated on output.
  uint32_t abi_minor;
  // Reserved bitmask (0 in ABI v2.0).
  uint32_t reserved_flags;
  // Non-zero when the active palette has dark polarity.
  int32_t is_dark;
  // Canonical theme identifier such as `"tokyo_night"` or `"one_light"`.
  char theme_id_utf8[64];
  // Primary canvas background color (`#RRGGBB`).
  char bg_primary_hex[16];
  // Secondary chrome/header surface color (`#RRGGBB`).
  char bg_secondary_hex[16];
  // Primary body text color (`#RRGGBB`).
  char fg_primary_hex[16];
  // Secondary/muted text color (`#RRGGBB`).
  char fg_muted_hex[16];
  // Primary interactive accent color (`#RRGGBB`).
  char accent_hex[16];
  // Text/row selection highlight color (`#RRGGBB`).
  char selection_hex[16];
  // Semantic warning foreground color (`#RRGGBB`).
  char warning_hex[16];
  // Semantic error foreground color (`#RRGGBB`).
  char error_hex[16];
} GridLockThemeInfo;

// Callback invoked on the GUI thread when a command action fires.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockCommandActionCallback)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const GridLockCommandSpec* cmd_spec);

// Callback invoked on the GUI thread when a user clicks a plugin status-bar segment.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockStatusItemCallback)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const char* item_id_utf8);

// Callback invoked on the GUI thread when a surface context-menu action fires.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockContextActionFn)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const GridLockSurfaceContext* surface_ctx);

// Completion callback for asynchronous text prompts initiated by `prompt_input`.
typedef void (GRIDLOCK_CALL *gridlock_prompt_reply_fn_t)(
    void* user_data,
    bool accepted,
    const char* value_utf8);

// Key-press callback invoked on the GUI thread when a `GRIDLOCK_PANEL_CANVAS` has focus.
typedef void (GRIDLOCK_CALL *gridlock_canvas_key_cb)(
    void* user_data,
    gridlock_panel_id_t panel_id,
    const char* key_utf8,
    int32_t qt_key,
    uint32_t modifiers);

// Creation descriptor passed to `gridlock_ui_api_t::create_panel`.
// Re-creating a panel with an existing `(plugin_id, panel_key_utf8)` updates
// its title/columns in place and returns the same `gridlock_panel_id_t`.
typedef struct gridlock_panel_desc_s {
  // Caller-filled `sizeof(gridlock_panel_desc_t)`.
  uint32_t struct_size;
  // Stable per-plugin panel key used to deduplicate and restore layout state.
  const char* panel_key_utf8;
  // Dock or tab title displayed to the user (UTF-8, required).
  const char* title_utf8;
  // Panel surface kind (`GridLockPanelKindCode`).
  GridLockPanelKind kind;
  // Preferred dock zone (`GridLockPanelDockAreaCode`).
  GridLockPanelDockArea dock_area;
  // Optional array of `column_count` UTF-8 column headers (for table/tree panels).
  const char* const* column_headers_utf8;
  // Number of columns in `column_headers_utf8`.
  size_t column_count;
  // Buffer handle mounted when `kind == GRIDLOCK_PANEL_CUSTOM_BUFFER`.
  uint64_t custom_buffer_id;
} gridlock_panel_desc_t;

// Single row item submitted to table or tree panels via `update_panel_rows`.
typedef struct gridlock_panel_row_s {
  // Caller-filled `sizeof(gridlock_panel_row_t)`.
  uint32_t struct_size;
  // Unique row identifier within the panel.
  const char* row_id_utf8;
  // Optional parent row ID for `GRIDLOCK_PANEL_TREE` hierarchy (NULL = top-level).
  const char* parent_row_id_utf8;
  // Array of `cell_count` UTF-8 column strings.
  const char* const* cells_utf8;
  // Number of elements in `cells_utf8`.
  size_t cell_count;
  // Optional semantic theme color token (`"info"`, `"warning"`, `"error"`, `"success"`).
  const char* color_token_utf8;
  // Optional hover tooltip string for the row.
  const char* tooltip_utf8;
} gridlock_panel_row_t;

// Floating popup descriptor passed to `gridlock_ui_api_t::open_popup`.
typedef struct gridlock_popup_desc_s {
  // Caller-filled `sizeof(gridlock_popup_desc_t)`.
  uint32_t struct_size;
  // Optional popup header title (UTF-8).
  const char* title_utf8;
  // Popup body text or Markdown payload (UTF-8, required).
  const char* body_utf8;
  // Anchor buffer handle (`GRIDLOCK_INVALID_BUF_ID` centers over main window).
  uint64_t anchor_buffer_id;
  // 0-based anchor line inside `anchor_buffer_id`.
  uint32_t anchor_line;
  // 0-based anchor column inside `anchor_buffer_id`.
  uint32_t anchor_col;
  // Preferred popup width in logical pixels (clamped to screen bounds).
  uint32_t width_px;
  // Preferred popup height in logical pixels (clamped to screen bounds).
  uint32_t height_px;
  // Renders a themed frame border when true.
  bool border;
  // Allows keyboard focus and scrolling inside the popup when true.
  bool focusable;
} gridlock_popup_desc_t;

// Status-bar pill descriptor passed to `gridlock_ui_api_t::set_status_segment`.
typedef struct gridlock_status_segment_desc_s {
  // Caller-filled `sizeof(gridlock_status_segment_desc_t)`.
  uint32_t struct_size;
  // Unique per-plugin segment identifier.
  const char* segment_id_utf8;
  // Displayed status text (UTF-8, required).
  const char* text_utf8;
  // Optional hover tooltip text.
  const char* tooltip_utf8;
  // Optional semantic color token (`"accent"`, `"warning"`, `"error"`, `"success"`).
  const char* color_token_utf8;
  // Ordering weight among plugin segments (lower renders further left).
  int32_t priority;
  // Optional click callback invoked on the GUI thread.
  GridLockStatusItemCallback on_click;
  // Opaque plugin context passed to `on_click`.
  void* plugin_ctx;
} gridlock_status_segment_desc_t;

// Non-blocking input prompt configuration passed to `gridlock_ui_api_t::prompt_input`.
typedef struct gridlock_prompt_desc_s {
  // Caller-filled `sizeof(gridlock_prompt_desc_t)`.
  uint32_t struct_size;
  // Dialog title (UTF-8, required).
  const char* title_utf8;
  // Field prompt label shown above the text input (UTF-8).
  const char* label_utf8;
  // Initial pre-filled text value (may be NULL).
  const char* default_value_utf8;
  // Dimmed placeholder hint shown when empty (may be NULL).
  const char* placeholder_utf8;
} gridlock_prompt_desc_t;

// Host vtable for declarative plugin UI surfaces, notifications, themes, and canvases.
// All functions must be called on the GUI thread; panels, popups, and status
// segments owned by a plugin are automatically destroyed when that plugin unloads.
typedef struct gridlock_ui_api_s {
  // Byte size of `gridlock_ui_api_t` populated by the host.
  uint32_t struct_size;
  // Creates or updates a declarative dock/canvas panel and returns `out_panel_id`.
  GridLockStatus (GRIDLOCK_CALL *create_panel)(void* host_ctx,
                                               const gridlock_panel_desc_t* desc,
                                               gridlock_panel_id_t* out_panel_id);
  // Closes and destroys a panel previously returned by `create_panel`.
  GridLockStatus (GRIDLOCK_CALL *close_panel)(void* host_ctx,
                                              gridlock_panel_id_t panel_id);
  // Replaces all rows in a table, tree, or text panel atomically.
  GridLockStatus (GRIDLOCK_CALL *update_panel_rows)(void* host_ctx,
                                                    gridlock_panel_id_t panel_id,
                                                    const gridlock_panel_row_t* rows,
                                                    size_t row_count);
  // Opens an anchored floating popup and returns its handle in `out_popup_id`.
  GridLockStatus (GRIDLOCK_CALL *open_popup)(void* host_ctx,
                                             const gridlock_popup_desc_t* desc,
                                             gridlock_popup_id_t* out_popup_id);
  // Dismisses an open floating popup by `popup_id`.
  GridLockStatus (GRIDLOCK_CALL *close_popup)(void* host_ctx,
                                              gridlock_popup_id_t popup_id);
  // Inserts or updates a clickable status-bar segment owned by the calling plugin.
  GridLockStatus (GRIDLOCK_CALL *set_status_segment)(void* host_ctx,
                                                     const gridlock_status_segment_desc_t* desc);
  // Removes a status-bar segment by `segment_id_utf8`.
  GridLockStatus (GRIDLOCK_CALL *remove_status_segment)(void* host_ctx,
                                                        const char* segment_id_utf8);
  // Displays a non-blocking text input dialog and delivers the outcome to `reply_cb`.
  GridLockStatus (GRIDLOCK_CALL *prompt_input)(void* host_ctx,
                                               const gridlock_prompt_desc_t* desc,
                                               gridlock_prompt_reply_fn_t reply_cb,
                                               void* user_data);
  // Shows a transient status-bar/toast notification for `duration_ms` milliseconds.
  GridLockStatus (GRIDLOCK_CALL *show_toast)(void* host_ctx,
                                             GridLockDialogSeverity severity,
                                             const char* title_utf8,
                                             const char* body_utf8,
                                             int32_t duration_ms);
  // Opens `file_utf8` in the editor and moves the caret to 1-based `(line, column)`.
  GridLockStatus (GRIDLOCK_CALL *navigate_to_location)(void* host_ctx,
                                                       const char* file_utf8,
                                                       int32_t line,
                                                       int32_t column);
  // Fills `out_theme` with the active theme ID, polarity, and semantic hex colors.
  GridLockStatus (GRIDLOCK_CALL *get_theme_info)(void* host_ctx,
                                                 GridLockThemeInfo* out_theme);
  // Broadcasts a structured JSON message on `channel_utf8` for host/plugin consumers.
  GridLockStatus (GRIDLOCK_CALL *emit_structured_event)(void* host_ctx,
                                                        const char* channel_utf8,
                                                        const char* json_payload_utf8);
  // Replaces the retained 2D vector draw command list of `panel_id` and repaints.
  GridLockStatus (GRIDLOCK_CALL *canvas_submit_commands)(void* host_ctx,
                                                         gridlock_panel_id_t panel_id,
                                                         const gridlock_draw_cmd_t* cmds,
                                                         uint32_t count);
  // Renders a row-major `rows x cols` float scalar field using `cmap` clamped to `[vmin, vmax]`.
  GridLockStatus (GRIDLOCK_CALL *canvas_blit_scalar_grid)(void* host_ctx,
                                                          gridlock_panel_id_t panel_id,
                                                          const float* data,
                                                          uint32_t rows,
                                                          uint32_t cols,
                                                          float vmin,
                                                          float vmax,
                                                          gridlock_colormap_t cmap);
  // Uploads a tightly packed `width * height * 4` RGBA8 raster image onto `panel_id`.
  GridLockStatus (GRIDLOCK_CALL *canvas_blit_rgba)(void* host_ctx,
                                                   gridlock_panel_id_t panel_id,
                                                   const uint8_t* rgba_bytes,
                                                   uint32_t width,
                                                   uint32_t height);
  // Installs or clears (`cb == NULL`) the mouse-click callback on a canvas panel.
  GridLockStatus (GRIDLOCK_CALL *canvas_set_click_handler)(void* host_ctx,
                                                           gridlock_panel_id_t panel_id,
                                                           gridlock_canvas_click_cb cb,
                                                           void* user_data);
  // Installs or clears (`cb == NULL`) the keyboard-input callback on a canvas panel.
  GridLockStatus (GRIDLOCK_CALL *canvas_set_key_handler)(void* host_ctx,
                                                         gridlock_panel_id_t panel_id,
                                                         gridlock_canvas_key_cb cb,
                                                         void* user_data);
} gridlock_ui_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_UI_API_H */
