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

struct gridlock_host_api_s;

typedef uint64_t gridlock_panel_id_t;
typedef uint64_t gridlock_popup_id_t;

#define GRIDLOCK_INVALID_PANEL_ID ((gridlock_panel_id_t)0u)
#define GRIDLOCK_INVALID_POPUP_ID ((gridlock_popup_id_t)0u)

typedef int32_t GridLockPanelKind;
typedef GridLockPanelKind gridlock_panel_kind_t;
enum GridLockPanelKindCode {
  GRIDLOCK_PANEL_TABLE = 0,
  GRIDLOCK_PANEL_TREE = 1,
  GRIDLOCK_PANEL_TEXT = 2,
  GRIDLOCK_PANEL_CUSTOM_BUFFER = 3,
  GRIDLOCK_PANEL_CANVAS = 4
};

typedef int32_t GridLockPanelDockArea;
enum GridLockPanelDockAreaCode {
  GRIDLOCK_PANEL_DOCK_BOTTOM = 0,
  GRIDLOCK_PANEL_DOCK_RIGHT = 1,
  GRIDLOCK_PANEL_DOCK_POPUP = 2
};

typedef int32_t gridlock_draw_op_t;
enum gridlock_draw_op_code_e {
  GRIDLOCK_DRAW_CLEAR = 0,
  GRIDLOCK_DRAW_LINE = 1,
  GRIDLOCK_DRAW_POLYLINE = 2,
  GRIDLOCK_DRAW_RECT = 3,
  GRIDLOCK_DRAW_CIRCLE = 4,
  GRIDLOCK_DRAW_TEXT = 5
};

typedef int32_t gridlock_colormap_t;
enum gridlock_colormap_code_e {
  GRIDLOCK_CMAP_VIRIDIS = 0,
  GRIDLOCK_CMAP_PLASMA = 1,
  GRIDLOCK_CMAP_COOLWARM = 2,
  GRIDLOCK_CMAP_GRAYSCALE = 3
};

typedef struct gridlock_point_f_s {
  float x;
  float y;
} gridlock_point_f_t;

typedef struct gridlock_draw_cmd_s {
  uint32_t struct_size;
  gridlock_draw_op_t op;
  float x;
  float y;
  float w;
  float h;
  float radius;
  float stroke_width;
  uint32_t rgba_stroke;
  uint32_t rgba_fill;
  const gridlock_point_f_t* points;
  uint32_t point_count;
  const char* text_utf8;
  float font_pt;
} gridlock_draw_cmd_t;

typedef void (GRIDLOCK_CALL *gridlock_canvas_click_cb)(
    void* user_data,
    gridlock_panel_id_t panel_id,
    float world_x,
    float world_y,
    int32_t grid_row,
    int32_t grid_col,
    int32_t button);

typedef int32_t GridLockDialogSeverity;
enum GridLockDialogSeverityCode {
  GRIDLOCK_DIALOG_INFO = 0,
  GRIDLOCK_DIALOG_WARNING = 1,
  GRIDLOCK_DIALOG_ERROR = 2,
  GRIDLOCK_DIALOG_QUESTION = 3
};

typedef int32_t GridLockDialogButtons;
enum GridLockDialogButtonsCode {
  GRIDLOCK_BUTTONS_OK = 1,
  GRIDLOCK_BUTTONS_OK_CANCEL = 2,
  GRIDLOCK_BUTTONS_YES_NO = 3
};

typedef int32_t GridLockDialogResult;
enum GridLockDialogResultCode {
  GRIDLOCK_RESULT_OK = 1,
  GRIDLOCK_RESULT_CANCEL = 2,
  GRIDLOCK_RESULT_YES = 3,
  GRIDLOCK_RESULT_NO = 4
};

typedef int32_t GridLockContextSurface;
enum GridLockContextSurfaceCode {
  GRIDLOCK_SURFACE_VARIABLES = 1,
  GRIDLOCK_SURFACE_CODE_EDITOR = 2,
  GRIDLOCK_SURFACE_CALL_STACK = 3,
  GRIDLOCK_SURFACE_BREAKPOINTS = 4,
  GRIDLOCK_SURFACE_RANK_LIST = 5
};

typedef int32_t GridLockReportFormat;
enum GridLockReportFormatCode {
  GRIDLOCK_REPORT_MARKDOWN = 1,
  GRIDLOCK_REPORT_KEY_VALUE_TABLE = 2,
  GRIDLOCK_REPORT_JSON_TREE = 3
};

typedef struct GridLockCommandSpec {
  uint32_t struct_size;
  uint32_t abi_major;
  uint32_t abi_minor;
  uint32_t reserved_flags;
  int32_t active_rank;
  int32_t rank_count;
  const char* command_id_utf8;
  const char* menu_label_utf8;
  const char* shortcut_hint_utf8;
  const char* args_utf8;
} GridLockCommandSpec;

typedef struct GridLockSurfaceContext {
  uint32_t struct_size;
  uint32_t abi_major;
  uint32_t abi_minor;
  uint32_t reserved_flags;
  GridLockContextSurface surface;
  int32_t rank;
  int32_t frame_level;
  int32_t line;
  int32_t column;
  int32_t bp_id;
  uint64_t address;
  const char* symbol_utf8;
  const char* type_utf8;
  const char* file_utf8;
  const char* selected_text_utf8;
} GridLockSurfaceContext;

typedef struct GridLockThemeInfo {
  uint32_t struct_size;
  uint32_t abi_major;
  uint32_t abi_minor;
  uint32_t reserved_flags;
  int32_t is_dark;
  char theme_id_utf8[64];
  char bg_primary_hex[16];
  char bg_secondary_hex[16];
  char fg_primary_hex[16];
  char fg_muted_hex[16];
  char accent_hex[16];
  char selection_hex[16];
  char warning_hex[16];
  char error_hex[16];
} GridLockThemeInfo;

typedef GridLockStatus (GRIDLOCK_CALL *GridLockCommandActionCallback)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const GridLockCommandSpec* cmd_spec);

typedef GridLockStatus (GRIDLOCK_CALL *GridLockStatusItemCallback)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const char* item_id_utf8);

typedef GridLockStatus (GRIDLOCK_CALL *GridLockContextActionFn)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const GridLockSurfaceContext* surface_ctx);

typedef void (GRIDLOCK_CALL *gridlock_prompt_reply_fn_t)(
    void* user_data,
    bool accepted,
    const char* value_utf8);

typedef void (GRIDLOCK_CALL *gridlock_canvas_key_cb)(
    void* user_data,
    gridlock_panel_id_t panel_id,
    const char* key_utf8,
    int32_t qt_key,
    uint32_t modifiers);

typedef struct gridlock_panel_desc_s {
  uint32_t struct_size;
  const char* panel_key_utf8;
  const char* title_utf8;
  GridLockPanelKind kind;
  GridLockPanelDockArea dock_area;
  const char* const* column_headers_utf8;
  size_t column_count;
  uint64_t custom_buffer_id;
} gridlock_panel_desc_t;

typedef struct gridlock_panel_row_s {
  uint32_t struct_size;
  const char* row_id_utf8;
  const char* parent_row_id_utf8;
  const char* const* cells_utf8;
  size_t cell_count;
  const char* color_token_utf8;
  const char* tooltip_utf8;
} gridlock_panel_row_t;

typedef struct gridlock_popup_desc_s {
  uint32_t struct_size;
  const char* title_utf8;
  const char* body_utf8;
  uint64_t anchor_buffer_id;
  uint32_t anchor_line;
  uint32_t anchor_col;
  uint32_t width_px;
  uint32_t height_px;
  bool border;
  bool focusable;
} gridlock_popup_desc_t;

typedef struct gridlock_status_segment_desc_s {
  uint32_t struct_size;
  const char* segment_id_utf8;
  const char* text_utf8;
  const char* tooltip_utf8;
  const char* color_token_utf8;
  int32_t priority;
  GridLockStatusItemCallback on_click;
  void* plugin_ctx;
} gridlock_status_segment_desc_t;

typedef struct gridlock_prompt_desc_s {
  uint32_t struct_size;
  const char* title_utf8;
  const char* label_utf8;
  const char* default_value_utf8;
  const char* placeholder_utf8;
} gridlock_prompt_desc_t;

typedef struct gridlock_ui_api_s {
  uint32_t struct_size;
  GridLockStatus (GRIDLOCK_CALL *create_panel)(void* host_ctx,
                                               const gridlock_panel_desc_t* desc,
                                               gridlock_panel_id_t* out_panel_id);
  GridLockStatus (GRIDLOCK_CALL *close_panel)(void* host_ctx,
                                              gridlock_panel_id_t panel_id);
  GridLockStatus (GRIDLOCK_CALL *update_panel_rows)(void* host_ctx,
                                                    gridlock_panel_id_t panel_id,
                                                    const gridlock_panel_row_t* rows,
                                                    size_t row_count);
  GridLockStatus (GRIDLOCK_CALL *open_popup)(void* host_ctx,
                                             const gridlock_popup_desc_t* desc,
                                             gridlock_popup_id_t* out_popup_id);
  GridLockStatus (GRIDLOCK_CALL *close_popup)(void* host_ctx,
                                              gridlock_popup_id_t popup_id);
  GridLockStatus (GRIDLOCK_CALL *set_status_segment)(void* host_ctx,
                                                     const gridlock_status_segment_desc_t* desc);
  GridLockStatus (GRIDLOCK_CALL *remove_status_segment)(void* host_ctx,
                                                        const char* segment_id_utf8);
  GridLockStatus (GRIDLOCK_CALL *prompt_input)(void* host_ctx,
                                               const gridlock_prompt_desc_t* desc,
                                               gridlock_prompt_reply_fn_t reply_cb,
                                               void* user_data);
  GridLockStatus (GRIDLOCK_CALL *show_toast)(void* host_ctx,
                                             GridLockDialogSeverity severity,
                                             const char* title_utf8,
                                             const char* body_utf8,
                                             int32_t duration_ms);
  GridLockStatus (GRIDLOCK_CALL *navigate_to_location)(void* host_ctx,
                                                       const char* file_utf8,
                                                       int32_t line,
                                                       int32_t column);
  GridLockStatus (GRIDLOCK_CALL *get_theme_info)(void* host_ctx,
                                                 GridLockThemeInfo* out_theme);
  GridLockStatus (GRIDLOCK_CALL *emit_structured_event)(void* host_ctx,
                                                        const char* channel_utf8,
                                                        const char* json_payload_utf8);
  GridLockStatus (GRIDLOCK_CALL *canvas_submit_commands)(void* host_ctx,
                                                         gridlock_panel_id_t panel_id,
                                                         const gridlock_draw_cmd_t* cmds,
                                                         uint32_t count);
  GridLockStatus (GRIDLOCK_CALL *canvas_blit_scalar_grid)(void* host_ctx,
                                                          gridlock_panel_id_t panel_id,
                                                          const float* data,
                                                          uint32_t rows,
                                                          uint32_t cols,
                                                          float vmin,
                                                          float vmax,
                                                          gridlock_colormap_t cmap);
  GridLockStatus (GRIDLOCK_CALL *canvas_blit_rgba)(void* host_ctx,
                                                   gridlock_panel_id_t panel_id,
                                                   const uint8_t* rgba_bytes,
                                                   uint32_t width,
                                                   uint32_t height);
  GridLockStatus (GRIDLOCK_CALL *canvas_set_click_handler)(void* host_ctx,
                                                           gridlock_panel_id_t panel_id,
                                                           gridlock_canvas_click_cb cb,
                                                           void* user_data);
  GridLockStatus (GRIDLOCK_CALL *canvas_set_key_handler)(void* host_ctx,
                                                         gridlock_panel_id_t panel_id,
                                                         gridlock_canvas_key_cb cb,
                                                         void* user_data);
} gridlock_ui_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_UI_API_H */
