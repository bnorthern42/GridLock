/**
 * @file plugin_ui_api.h
 * @brief GridLock Plugin ABI v2.0 declarative UI surfaces, themes, and 2D canvases.
 *
 * Pure C99 ABI header with zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_UI_API_H
#define GRIDLOCK_PLUGIN_UI_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Forward declaration of the root host vtable passed into UI callbacks.
struct gridlock_host_api_s;

/// @brief Opaque handle identifying a plugin-owned declarative dock or canvas panel.
typedef uint64_t gridlock_panel_id_t;
/// @brief Opaque handle identifying an anchored floating editor popup.
typedef uint64_t gridlock_popup_id_t;

/// @brief Sentinel value representing an invalid or closed panel handle.
#define GRIDLOCK_INVALID_PANEL_ID ((gridlock_panel_id_t)0u)
/// @brief Sentinel value representing an invalid or closed popup handle.
#define GRIDLOCK_INVALID_POPUP_ID ((gridlock_popup_id_t)0u)

/// @brief Signed 32-bit panel rendering kind (@ref GridLockPanelKindCode).
typedef int32_t GridLockPanelKind;
/// @brief Snake-case alias for @ref GridLockPanelKind.
typedef GridLockPanelKind gridlock_panel_kind_t;
/// @brief Declarative UI surface widget kinds supported by `create_panel`.
enum GridLockPanelKindCode {
  /// @brief Multi-column flat table populated via `update_panel_rows`.
  GRIDLOCK_PANEL_TABLE = 0,
  /// @brief Hierarchical tree table linked by `parent_row_id_utf8`.
  GRIDLOCK_PANEL_TREE = 1,
  /// @brief Monospace rich/plain text output panel.
  GRIDLOCK_PANEL_TEXT = 2,
  /// @brief Editor viewport attached to `custom_buffer_id`.
  GRIDLOCK_PANEL_CUSTOM_BUFFER = 3,
  /// @brief Hardware-friendly 2D vector, scalar-heatmap, and RGBA raster canvas.
  GRIDLOCK_PANEL_CANVAS = 4
};

/// @brief Signed 32-bit preferred dock placement (@ref GridLockPanelDockAreaCode).
typedef int32_t GridLockPanelDockArea;
/// @brief Workstation dock zones where plugin panels can be mounted.
enum GridLockPanelDockAreaCode {
  /// @brief Mounted as a tab inside the bottom console dock.
  GRIDLOCK_PANEL_DOCK_BOTTOM = 0,
  /// @brief Mounted in the right inspection dock area.
  GRIDLOCK_PANEL_DOCK_RIGHT = 1,
  /// @brief Opened as a floating top-level tool window.
  GRIDLOCK_PANEL_DOCK_POPUP = 2
};

/// @brief Signed 32-bit 2D vector draw primitive opcode (@ref gridlock_draw_op_code_e).
typedef int32_t gridlock_draw_op_t;
/// @brief Vector drawing primitives submitted to @ref GRIDLOCK_PANEL_CANVAS panels.
enum gridlock_draw_op_code_e {
  /// @brief Clears the canvas background using `rgba_fill`.
  GRIDLOCK_DRAW_CLEAR = 0,
  /// @brief Draws a line segment from `(x, y)` to `(w, h)` using `rgba_stroke`.
  GRIDLOCK_DRAW_LINE = 1,
  /// @brief Connects `point_count` vertices in `points` with `stroke_width`.
  GRIDLOCK_DRAW_POLYLINE = 2,
  /// @brief Draws a rectangle at `(x, y)` of size `(w, h)` with optional fill/stroke.
  GRIDLOCK_DRAW_RECT = 3,
  /// @brief Draws a circle centered at `(x, y)` with `radius`.
  GRIDLOCK_DRAW_CIRCLE = 4,
  /// @brief Draws UTF-8 `text_utf8` anchored at `(x, y)` with `font_pt` size.
  GRIDLOCK_DRAW_TEXT = 5
};

/// @brief Signed 32-bit scientific colormap selector (@ref gridlock_colormap_code_e).
typedef int32_t gridlock_colormap_t;
/// @brief Perceptually uniform and diverging colormaps for `canvas_blit_scalar_grid`.
enum gridlock_colormap_code_e {
  /// @brief Viridis perceptually uniform sequential palette.
  GRIDLOCK_CMAP_VIRIDIS = 0,
  /// @brief Plasma high-contrast sequential palette.
  GRIDLOCK_CMAP_PLASMA = 1,
  /// @brief Cool-warm diverging palette centered at `(vmin + vmax) / 2`.
  GRIDLOCK_CMAP_COOLWARM = 2,
  /// @brief Linear grayscale luminance ramp.
  GRIDLOCK_CMAP_GRAYSCALE = 3
};

/// @brief 2D floating-point vertex in canvas world coordinates.
typedef struct gridlock_point_f_s {
  /// @brief Horizontal coordinate in world/canvas units.
  float x;
  /// @brief Vertical coordinate in world/canvas units.
  float y;
} gridlock_point_f_t;

/// @brief Single 2D vector draw command submitted in batches via `canvas_submit_commands`.
///
/// Colors are packed `0xRRGGBBAA` (alpha `0` disables stroke or fill).
typedef struct gridlock_draw_cmd_s {
  /// @brief Caller-filled `sizeof(gridlock_draw_cmd_t)`.
  uint32_t struct_size;
  /// @brief Primitive opcode (@ref gridlock_draw_op_code_e).
  gridlock_draw_op_t op;
  /// @brief Anchor or start X coordinate.
  float x;
  /// @brief Anchor or start Y coordinate.
  float y;
  /// @brief Width (for rects) or end X coordinate (for lines).
  float w;
  /// @brief Height (for rects) or end Y coordinate (for lines).
  float h;
  /// @brief Circle radius for @ref GRIDLOCK_DRAW_CIRCLE.
  float radius;
  /// @brief Outline stroke thickness in logical pixels.
  float stroke_width;
  /// @brief Packed `0xRRGGBBAA` stroke color (`0` = no stroke).
  uint32_t rgba_stroke;
  /// @brief Packed `0xRRGGBBAA` fill or clear color (`0` = transparent).
  uint32_t rgba_fill;
  /// @brief Number of vertices in `points`.
  uint32_t point_count;
  /// @brief Font point size for @ref GRIDLOCK_DRAW_TEXT (`<= 0` uses host UI font size).
  float font_pt;
  /// @brief Optional vertex array for @ref GRIDLOCK_DRAW_POLYLINE.
  const gridlock_point_f_t* points;
  /// @brief Optional NUL-terminated UTF-8 label for @ref GRIDLOCK_DRAW_TEXT.
  const char* text_utf8;
} gridlock_draw_cmd_t;

/// @brief Mouse click callback invoked on the GUI thread for @ref GRIDLOCK_PANEL_CANVAS.
///
/// `grid_row` and `grid_col` are 0-based heatmap cell indices (`-1` if outside).
typedef void (GRIDLOCK_CALL *gridlock_canvas_click_cb)(
    void* user_data,
    gridlock_panel_id_t panel_id,
    float world_x,
    float world_y,
    int32_t grid_row,
    int32_t grid_col,
    int32_t button);

/// @brief Signed 32-bit severity for toasts and modal dialogs (@ref GridLockDialogSeverityCode).
typedef int32_t GridLockDialogSeverity;
/// @brief Semantic notification severity levels.
enum GridLockDialogSeverityCode {
  /// @brief Informational toast or dialog.
  GRIDLOCK_DIALOG_INFO = 0,
  /// @brief Warning toast or dialog.
  GRIDLOCK_DIALOG_WARNING = 1,
  /// @brief Error toast or dialog.
  GRIDLOCK_DIALOG_ERROR = 2,
  /// @brief Confirmation question prompt.
  GRIDLOCK_DIALOG_QUESTION = 3
};

/// @brief Signed 32-bit dialog button set (@ref GridLockDialogButtonsCode).
typedef int32_t GridLockDialogButtons;
/// @brief Standard button combinations for plugin modal dialogs.
enum GridLockDialogButtonsCode {
  /// @brief Single OK dismissal button.
  GRIDLOCK_BUTTONS_OK = 1,
  /// @brief OK and Cancel confirmation buttons.
  GRIDLOCK_BUTTONS_OK_CANCEL = 2,
  /// @brief Yes and No binary choice buttons.
  GRIDLOCK_BUTTONS_YES_NO = 3
};

/// @brief Signed 32-bit dialog outcome (@ref GridLockDialogResultCode).
typedef int32_t GridLockDialogResult;
/// @brief Return codes identifying which dialog button the user activated.
enum GridLockDialogResultCode {
  /// @brief User accepted with OK.
  GRIDLOCK_RESULT_OK = 1,
  /// @brief User cancelled or closed the dialog.
  GRIDLOCK_RESULT_CANCEL = 2,
  /// @brief User selected Yes.
  GRIDLOCK_RESULT_YES = 3,
  /// @brief User selected No.
  GRIDLOCK_RESULT_NO = 4
};

/// @brief Signed 32-bit UI surface identifier (@ref GridLockContextSurfaceCode).
typedef int32_t GridLockContextSurface;
/// @brief Workstation context-menu surfaces extensible by plugins.
enum GridLockContextSurfaceCode {
  /// @brief Variables inspection tree dock.
  GRIDLOCK_SURFACE_VARIABLES = 1,
  /// @brief Source code editor canvas.
  GRIDLOCK_SURFACE_CODE_EDITOR = 2,
  /// @brief Call stack frames dock.
  GRIDLOCK_SURFACE_CALL_STACK = 3,
  /// @brief Breakpoints and EventPoints dock.
  GRIDLOCK_SURFACE_BREAKPOINTS = 4,
  /// @brief MPI Server Rack rank list.
  GRIDLOCK_SURFACE_RANK_LIST = 5
};

/// @brief Signed 32-bit plugin report rendering format (@ref GridLockReportFormatCode).
typedef int32_t GridLockReportFormat;
/// @brief Content formats supported by the Plugin Report dock.
enum GridLockReportFormatCode {
  /// @brief GitHub-flavored Markdown rendered to themed HTML.
  GRIDLOCK_REPORT_MARKDOWN = 1,
  /// @brief Two-column key/value diagnostic summary table.
  GRIDLOCK_REPORT_KEY_VALUE_TABLE = 2,
  /// @brief Collapsible JSON tree inspector.
  GRIDLOCK_REPORT_JSON_TREE = 3
};

/// @brief Command invocation context passed to @ref GridLockCommandActionCallback.
typedef struct GridLockCommandSpec {
  /// @brief Byte size of @ref GridLockCommandSpec populated by the host.
  uint32_t struct_size;
  /// @brief Host ABI major version.
  uint32_t abi_major;
  /// @brief Host ABI minor version.
  uint32_t abi_minor;
  /// @brief Reserved bitmask (`0` in ABI v2.0).
  uint32_t reserved_flags;
  /// @brief 0-based currently focused MPI rank.
  int32_t active_rank;
  /// @brief Total ranks in the active debug session (`0` if idle).
  int32_t rank_count;
  /// @brief Invoked command identifier.
  const char* command_id_utf8;
  /// @brief Menu label displayed for the command.
  const char* menu_label_utf8;
  /// @brief Optional shortcut hint string.
  const char* shortcut_hint_utf8;
  /// @brief Optional argument string supplied by caller or keymap.
  const char* args_utf8;
} GridLockCommandSpec;

/// @brief Context payload passed to @ref GridLockContextActionFn when invoked from a UI surface.
typedef struct GridLockSurfaceContext {
  /// @brief Byte size of @ref GridLockSurfaceContext populated by the host.
  uint32_t struct_size;
  /// @brief Host ABI major version.
  uint32_t abi_major;
  /// @brief Host ABI minor version.
  uint32_t abi_minor;
  /// @brief Reserved bitmask (`0` in ABI v2.0).
  uint32_t reserved_flags;
  /// @brief Originating surface (@ref GridLockContextSurfaceCode).
  GridLockContextSurface surface;
  /// @brief 0-based MPI rank context.
  int32_t rank;
  /// @brief Active stack frame level (`-1` if not applicable).
  int32_t frame_level;
  /// @brief 1-based editor line (`-1` if not applicable).
  int32_t line;
  /// @brief 1-based editor column (`-1` if not applicable).
  int32_t column;
  /// @brief Breakpoint ID (`-1` if not applicable).
  int32_t bp_id;
  /// @brief Virtual memory address context (`0` if none).
  uint64_t address;
  /// @brief Symbol or variable name under cursor (may be `NULL`).
  const char* symbol_utf8;
  /// @brief Associated type signature (may be `NULL`).
  const char* type_utf8;
  /// @brief Source file path (may be `NULL`).
  const char* file_utf8;
  /// @brief Selected text or formatted value (may be `NULL`).
  const char* selected_text_utf8;
} GridLockSurfaceContext;

/// @brief Active workstation theme palette snapshot returned by `get_theme_info` and `on_theme_changed`.
///
/// All hex fields are NUL-terminated `#RRGGBB` strings satisfying GridLock's WCAG 2.1 AA
/// contrast guarantees.
typedef struct GridLockThemeInfo {
  /// @brief Caller-filled `sizeof(GridLockThemeInfo)`.
  uint32_t struct_size;
  /// @brief Host ABI major version populated on output.
  uint32_t abi_major;
  /// @brief Host ABI minor version populated on output.
  uint32_t abi_minor;
  /// @brief Reserved bitmask (`0` in ABI v2.0).
  uint32_t reserved_flags;
  /// @brief Non-zero when the active palette has dark polarity.
  int32_t is_dark;
  /// @brief Canonical theme identifier such as `"tokyo_night"` or `"one_light"`.
  char theme_id_utf8[64];
  /// @brief Primary canvas background color (`#RRGGBB`).
  char bg_primary_hex[16];
  /// @brief Secondary chrome/header surface color (`#RRGGBB`).
  char bg_secondary_hex[16];
  /// @brief Primary body text color (`#RRGGBB`).
  char fg_primary_hex[16];
  /// @brief Secondary/muted text color (`#RRGGBB`).
  char fg_muted_hex[16];
  /// @brief Primary interactive accent color (`#RRGGBB`).
  char accent_hex[16];
  /// @brief Text/row selection highlight color (`#RRGGBB`).
  char selection_hex[16];
  /// @brief Semantic warning foreground color (`#RRGGBB`).
  char warning_hex[16];
  /// @brief Semantic error foreground color (`#RRGGBB`).
  char error_hex[16];
} GridLockThemeInfo;

/// @brief Callback invoked on the GUI thread when a command action fires.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockCommandActionCallback)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const GridLockCommandSpec* cmd_spec);

/// @brief Callback invoked on the GUI thread when a user clicks a plugin status-bar segment.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockStatusItemCallback)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const char* item_id_utf8);

/// @brief Callback invoked on the GUI thread when a surface context-menu action fires.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockContextActionFn)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const GridLockSurfaceContext* surface_ctx);

/// @brief Completion callback for asynchronous text prompts initiated by `prompt_input`.
typedef void (GRIDLOCK_CALL *gridlock_prompt_reply_fn_t)(
    void* user_data,
    bool accepted,
    const char* value_utf8);

/// @brief Key-press callback invoked on the GUI thread when a @ref GRIDLOCK_PANEL_CANVAS has focus.
typedef void (GRIDLOCK_CALL *gridlock_canvas_key_cb)(
    void* user_data,
    gridlock_panel_id_t panel_id,
    const char* key_utf8,
    int32_t qt_key,
    uint32_t modifiers);

/// @brief Split-pane orientation accepted by @ref gridlock_ui_api_t::split_pane.
enum gridlock_split_orientation_e {
  /// @brief Stacked top/bottom horizontal split (`:sp`).
  GRIDLOCK_SPLIT_HORIZONTAL = 0,
  /// @brief Side-by-side left/right vertical split (`:vsp`).
  GRIDLOCK_SPLIT_VERTICAL = 1
};

/// @brief Creation descriptor passed to @ref gridlock_ui_api_t::create_panel.
///
/// Re-creating a panel with an existing `(plugin_id, panel_key_utf8)` updates its
/// title/columns in place and returns the same @ref gridlock_panel_id_t.
typedef struct gridlock_panel_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_panel_desc_t)`.
  uint32_t struct_size;
  /// @brief Optional Font Awesome 7 / QtAwesome glyph codepoint (`0` = default host icon).
  uint32_t fa_icon_code;
  /// @brief Stable per-plugin panel key used to deduplicate and restore layout state.
  const char* panel_key_utf8;
  /// @brief Dock or tab title displayed to the user (UTF-8, required).
  const char* title_utf8;
  /// @brief Panel surface kind (@ref GridLockPanelKindCode).
  GridLockPanelKind kind;
  /// @brief Preferred dock zone (@ref GridLockPanelDockAreaCode).
  GridLockPanelDockArea dock_area;
  /// @brief Optional array of `column_count` UTF-8 column headers (for table/tree panels).
  const char* const* column_headers_utf8;
  /// @brief Number of columns in `column_headers_utf8`.
  size_t column_count;
  /// @brief Buffer handle mounted when `kind == GRIDLOCK_PANEL_CUSTOM_BUFFER`.
  uint64_t custom_buffer_id;
} gridlock_panel_desc_t;

/// @brief Single row item submitted to table or tree panels via `update_panel_rows`.
typedef struct gridlock_panel_row_s {
  /// @brief Caller-filled `sizeof(gridlock_panel_row_t)`.
  uint32_t struct_size;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Unique row identifier within the panel.
  const char* row_id_utf8;
  /// @brief Optional parent row ID for @ref GRIDLOCK_PANEL_TREE hierarchy (`NULL` = top-level).
  const char* parent_row_id_utf8;
  /// @brief Array of `cell_count` UTF-8 column strings.
  const char* const* cells_utf8;
  /// @brief Number of elements in `cells_utf8`.
  size_t cell_count;
  /// @brief Optional semantic theme color token (`"info"`, `"warning"`, `"error"`, `"success"`).
  const char* color_token_utf8;
  /// @brief Optional hover tooltip string for the row.
  const char* tooltip_utf8;
} gridlock_panel_row_t;

/// @brief Floating popup descriptor passed to @ref gridlock_ui_api_t::open_popup.
typedef struct gridlock_popup_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_popup_desc_t)`.
  uint32_t struct_size;
  /// @brief 0-based anchor line inside `anchor_buffer_id`.
  uint32_t anchor_line;
  /// @brief Anchor buffer handle (@ref GRIDLOCK_INVALID_BUF_ID centers over main window).
  uint64_t anchor_buffer_id;
  /// @brief Optional popup header title (UTF-8).
  const char* title_utf8;
  /// @brief Popup body text or Markdown payload (UTF-8, required).
  const char* body_utf8;
  /// @brief 0-based anchor column inside `anchor_buffer_id`.
  uint32_t anchor_col;
  /// @brief Preferred popup width in logical pixels (clamped to screen bounds).
  uint32_t width_px;
  /// @brief Preferred popup height in logical pixels (clamped to screen bounds).
  uint32_t height_px;
  /// @brief Renders a themed frame border when true.
  bool border;
  /// @brief Allows keyboard focus and scrolling inside the popup when true.
  bool focusable;
  /// @brief Explicit tail alignment padding (`0`).
  uint8_t _pad[2];
} gridlock_popup_desc_t;

/// @brief Status-bar pill descriptor passed to @ref gridlock_ui_api_t::set_status_segment.
typedef struct gridlock_status_segment_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_status_segment_desc_t)`.
  uint32_t struct_size;
  /// @brief Ordering weight among plugin segments (lower renders further left).
  int32_t priority;
  /// @brief Unique per-plugin segment identifier.
  const char* segment_id_utf8;
  /// @brief Displayed status text (UTF-8, required).
  const char* text_utf8;
  /// @brief Optional hover tooltip text.
  const char* tooltip_utf8;
  /// @brief Optional semantic color token (`"accent"`, `"warning"`, `"error"`, `"success"`).
  const char* color_token_utf8;
  /// @brief Optional click callback invoked on the GUI thread.
  GridLockStatusItemCallback on_click;
  /// @brief Opaque plugin context passed to `on_click`.
  void* plugin_ctx;
  /// @brief Optional Font Awesome 7 / QtAwesome glyph codepoint (`0` = no icon).
  uint32_t fa_icon_code;
  /// @brief Explicit tail alignment padding (`0`).
  uint32_t _pad0;
} gridlock_status_segment_desc_t;

/// @brief Non-blocking input prompt configuration passed to @ref gridlock_ui_api_t::prompt_input.
typedef struct gridlock_prompt_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_prompt_desc_t)`.
  uint32_t struct_size;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Dialog title (UTF-8, required).
  const char* title_utf8;
  /// @brief Field prompt label shown above the text input (UTF-8).
  const char* label_utf8;
  /// @brief Initial pre-filled text value (may be `NULL`).
  const char* default_value_utf8;
  /// @brief Dimmed placeholder hint shown when empty (may be `NULL`).
  const char* placeholder_utf8;
} gridlock_prompt_desc_t;

/// @brief Key/value metadata pair attached to a profile run or span (ABI v2.1).
typedef struct gridlock_profile_kv_s {
  /// @brief UTF-8 attribute key (required).
  const char* key_utf8;
  /// @brief UTF-8 attribute value (may be `NULL`, treated as empty).
  const char* value_utf8;
} gridlock_profile_kv_t;

/// @brief Structured region or trace span pushed via @ref gridlock_ui_api_t::publish_profile_dataset (ABI v2.1).
typedef struct gridlock_profile_span_s {
  /// @brief Caller-filled `sizeof(gridlock_profile_span_t)`.
  uint32_t struct_size;
  /// @brief 0-based hierarchical callpath depth.
  int32_t depth;
  /// @brief 0-based MPI rank index, or `-1` for aggregated cross-rank spans.
  int32_t rank;
  /// @brief 1-based source line number (`0` if unavailable).
  int32_t line;
  /// @brief `"/"`-delimited region path (e.g. `"main/solve/MPI_Allreduce"`, required).
  const char* path_utf8;
  /// @brief Optional leaf display label (`NULL` derives leaf from `path_utf8`).
  const char* name_utf8;
  /// @brief Optional timeline swimlane label (e.g. `"Rank 0 / Thread 1"`).
  const char* lane_utf8;
  /// @brief Optional source file path for click-to-source navigation.
  const char* file_utf8;
  /// @brief Span start timestamp in microseconds (used when `has_timestamps != 0`).
  double start_us;
  /// @brief Span end timestamp in microseconds (used when `has_timestamps != 0`).
  double end_us;
  /// @brief Inclusive duration in milliseconds.
  double inclusive_ms;
  /// @brief Exclusive (self) duration in milliseconds.
  double exclusive_ms;
  /// @brief Invocation/sample count (`0` treated as `1`).
  uint64_t call_count;
  /// @brief Optional array of `attr_count` extra key/value attributes.
  const gridlock_profile_kv_t* attrs;
  /// @brief Number of elements in `attrs`.
  size_t attr_count;
} gridlock_profile_span_t;

/// @brief Structured profile run descriptor pushed into the host Flamegraph/Timeline/Compare sink (ABI v2.1).
typedef struct gridlock_profile_dataset_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_profile_dataset_desc_t)`.
  uint32_t struct_size;
  /// @brief Non-zero when spans carry valid `start_us`/`end_us` timestamps for Swimlane Timeline view.
  int32_t has_timestamps;
  /// @brief `0` replaces the primary run; non-zero appends as a comparison run.
  int32_t append_comparison;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Tool/provider identifier (e.g. `"caliper"`, `"darshan"`, `"tau"`, `"hpctoolkit"`, `"papi"`, required).
  const char* provider_id_utf8;
  /// @brief Human-readable run label displayed in the profiler UI.
  const char* label_utf8;
  /// @brief Optional backing artifact file path on disk.
  const char* source_path_utf8;
  /// @brief Optional metric unit string (`NULL` defaults to `"ms"`).
  const char* metric_unit_utf8;
  /// @brief Total run duration in milliseconds (`<= 0` auto-derived from spans).
  double total_duration_ms;
  /// @brief Array of `span_count` profile spans (required when `span_count > 0`).
  const gridlock_profile_span_t* spans;
  /// @brief Number of elements in `spans`.
  size_t span_count;
  /// @brief Optional array of `metadata_count` run-level key/value metadata pairs.
  const gridlock_profile_kv_t* metadata;
  /// @brief Number of elements in `metadata`.
  size_t metadata_count;
} gridlock_profile_dataset_desc_t;

/// @brief Profile artifact notification passed to @ref gridlock_ui_api_t::publish_profile_artifact (ABI v2.1).
typedef struct gridlock_profile_artifact_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_profile_artifact_desc_t)`.
  uint32_t struct_size;
  /// @brief Reserved flags bitmask (`0` in ABI v2.1).
  uint32_t flags;
  /// @brief Tool/provider identifier (e.g. `"caliper"`, `"darshan"`, `"stat"`, required).
  const char* provider_id_utf8;
  /// @brief Format tag (e.g. `"cali"`, `"darshan"`, `"dot"`, `"json"`, `"tau"`, required).
  const char* format_utf8;
  /// @brief Path to the generated profile artifact file (UTF-8, required).
  const char* artifact_path_utf8;
  /// @brief Optional human-readable artifact label.
  const char* label_utf8;
} gridlock_profile_artifact_desc_t;

/// @brief Host vtable for declarative plugin UI surfaces, notifications, themes, and canvases.
///
/// @par Threading & Lifetime
/// All functions must be called on the GUI thread. Panels, popups, and status segments
/// owned by a plugin are automatically destroyed when that plugin unloads.
typedef struct gridlock_ui_api_s {
  /// @brief Byte size of @ref gridlock_ui_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.0); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Creates or updates a declarative dock/canvas panel and returns `out_panel_id`.
  GridLockStatus (GRIDLOCK_CALL *create_panel)(void* host_ctx,
                                               const gridlock_panel_desc_t* desc,
                                               gridlock_panel_id_t* out_panel_id);
  /// @brief Closes and destroys a panel previously returned by `create_panel`.
  GridLockStatus (GRIDLOCK_CALL *close_panel)(void* host_ctx,
                                              gridlock_panel_id_t panel_id);
  /// @brief Replaces all rows in a table, tree, or text panel atomically.
  GridLockStatus (GRIDLOCK_CALL *update_panel_rows)(void* host_ctx,
                                                    gridlock_panel_id_t panel_id,
                                                    const gridlock_panel_row_t* rows,
                                                    size_t row_count);
  /// @brief Opens an anchored floating popup and returns its handle in `out_popup_id`.
  GridLockStatus (GRIDLOCK_CALL *open_popup)(void* host_ctx,
                                             const gridlock_popup_desc_t* desc,
                                             gridlock_popup_id_t* out_popup_id);
  /// @brief Dismisses an open floating popup by `popup_id`.
  GridLockStatus (GRIDLOCK_CALL *close_popup)(void* host_ctx,
                                              gridlock_popup_id_t popup_id);
  /// @brief Inserts or updates a clickable status-bar segment owned by the calling plugin.
  GridLockStatus (GRIDLOCK_CALL *set_status_segment)(void* host_ctx,
                                                     const gridlock_status_segment_desc_t* desc);
  /// @brief Removes a status-bar segment by `segment_id_utf8`.
  GridLockStatus (GRIDLOCK_CALL *remove_status_segment)(void* host_ctx,
                                                        const char* segment_id_utf8);
  /// @brief Displays a non-blocking text input dialog and delivers the outcome to `reply_cb`.
  GridLockStatus (GRIDLOCK_CALL *prompt_input)(void* host_ctx,
                                               const gridlock_prompt_desc_t* desc,
                                               gridlock_prompt_reply_fn_t reply_cb,
                                               void* user_data);
  /// @brief Shows a transient status-bar/toast notification for `duration_ms` milliseconds.
  GridLockStatus (GRIDLOCK_CALL *show_toast)(void* host_ctx,
                                             GridLockDialogSeverity severity,
                                             const char* title_utf8,
                                             const char* body_utf8,
                                             int32_t duration_ms);
  /// @brief Opens `file_utf8` in the editor and moves the caret to 1-based `(line, column)`.
  GridLockStatus (GRIDLOCK_CALL *navigate_to_location)(void* host_ctx,
                                                       const char* file_utf8,
                                                       int32_t line,
                                                       int32_t column);
  /// @brief Fills `out_theme` with the active theme ID, polarity, and semantic hex colors.
  GridLockStatus (GRIDLOCK_CALL *get_theme_info)(void* host_ctx,
                                                 GridLockThemeInfo* out_theme);
  /// @brief Broadcasts a structured JSON message on `channel_utf8` for host/plugin consumers.
  GridLockStatus (GRIDLOCK_CALL *emit_structured_event)(void* host_ctx,
                                                        const char* channel_utf8,
                                                        const char* json_payload_utf8);
  /// @brief Replaces the retained 2D vector draw command list of `panel_id` and repaints.
  GridLockStatus (GRIDLOCK_CALL *canvas_submit_commands)(void* host_ctx,
                                                         gridlock_panel_id_t panel_id,
                                                         const gridlock_draw_cmd_t* cmds,
                                                         uint32_t count);
  /// @brief Renders a row-major `rows x cols` float scalar field using `cmap` clamped to `[vmin, vmax]`.
  GridLockStatus (GRIDLOCK_CALL *canvas_blit_scalar_grid)(void* host_ctx,
                                                          gridlock_panel_id_t panel_id,
                                                          const float* data,
                                                          uint32_t rows,
                                                          uint32_t cols,
                                                          float vmin,
                                                          float vmax,
                                                          gridlock_colormap_t cmap);
  /// @brief Uploads a tightly packed `width * height * 4` RGBA8 raster image onto `panel_id`.
  GridLockStatus (GRIDLOCK_CALL *canvas_blit_rgba)(void* host_ctx,
                                                   gridlock_panel_id_t panel_id,
                                                   const uint8_t* rgba_bytes,
                                                   uint32_t width,
                                                   uint32_t height);
  /// @brief Installs or clears (`cb == NULL`) the mouse-click callback on a canvas panel.
  GridLockStatus (GRIDLOCK_CALL *canvas_set_click_handler)(void* host_ctx,
                                                           gridlock_panel_id_t panel_id,
                                                           gridlock_canvas_click_cb cb,
                                                           void* user_data);
  /// @brief Installs or clears (`cb == NULL`) the keyboard-input callback on a canvas panel.
  GridLockStatus (GRIDLOCK_CALL *canvas_set_key_handler)(void* host_ctx,
                                                         gridlock_panel_id_t panel_id,
                                                         gridlock_canvas_key_cb cb,
                                                         void* user_data);
  /// @brief Returns the currently focused editor split pane ID (`1` = primary, `2` = secondary, `0` if none).
  uint64_t (GRIDLOCK_CALL *get_active_pane_id)(void* host_ctx);
  /// @brief Splits the active editor pane with `orientation` (@ref gridlock_split_orientation_e) and optional `file_path_utf8`.
  uint64_t (GRIDLOCK_CALL *split_pane)(void* host_ctx,
                                       int32_t orientation,
                                       const char* file_path_utf8);
  /// @brief Moves keyboard focus to split pane `pane_id`.
  GridLockStatus (GRIDLOCK_CALL *focus_pane)(void* host_ctx,
                                             uint64_t pane_id);
  /// @brief Closes split pane `pane_id` (restoring single-pane layout if the secondary split closes).
  GridLockStatus (GRIDLOCK_CALL *close_pane)(void* host_ctx,
                                             uint64_t pane_id);
  /// @brief Pushes structured profile spans/metadata into the host Flamegraph/Timeline/Compare sink (ABI v2.1).
  GridLockStatus (GRIDLOCK_CALL *publish_profile_dataset)(
      void* host_ctx, const gridlock_profile_dataset_desc_t* desc);
  /// @brief Publishes a generated profile artifact file path to host consumers (ABI v2.1).
  GridLockStatus (GRIDLOCK_CALL *publish_profile_artifact)(
      void* host_ctx, const gridlock_profile_artifact_desc_t* desc);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[10];
} gridlock_ui_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_UI_API_H */
