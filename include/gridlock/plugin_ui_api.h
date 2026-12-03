/*
 * plugin_ui_api.h - GridLock Plugin ABI v2.0 UI Surfaces Sub-Table (Milestone 2)
 *
 * Pure C99 ABI header: struct declarations exposed in v2.0; `host->ui` is NULL in Milestone 1.
 */

#ifndef GRIDLOCK_PLUGIN_UI_API_H
#define GRIDLOCK_PLUGIN_UI_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

struct gridlock_host_api_s;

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

typedef struct gridlock_ui_api_s {
  uint32_t struct_size;
  GridLockStatus (GRIDLOCK_CALL *show_message_box)(void* host_ctx,
                                                   GridLockDialogSeverity severity,
                                                   GridLockDialogButtons buttons,
                                                   const char* title_utf8,
                                                   const char* body_utf8,
                                                   int32_t* out_result);
  GridLockStatus (GRIDLOCK_CALL *prompt_input)(void* host_ctx,
                                               const char* title_utf8,
                                               const char* label_utf8,
                                               const char* default_utf8,
                                               char* out_utf8,
                                               size_t cap,
                                               size_t* out_len);
  GridLockStatus (GRIDLOCK_CALL *show_toast)(void* host_ctx,
                                             GridLockDialogSeverity severity,
                                             const char* title_utf8,
                                             const char* body_utf8,
                                             int32_t duration_ms);
  GridLockStatus (GRIDLOCK_CALL *register_menu_action)(void* host_ctx,
                                                       const char* action_id,
                                                       const char* menu_path_utf8,
                                                       const char* shortcut_hint,
                                                       GridLockCommandActionCallback cb,
                                                       void* plugin_ctx);
  GridLockStatus (GRIDLOCK_CALL *set_status_item)(void* host_ctx,
                                                  const char* item_id,
                                                  const char* text_utf8,
                                                  const char* tooltip_utf8,
                                                  const char* color_token_utf8,
                                                  GridLockStatusItemCallback cb,
                                                  void* plugin_ctx);
  GridLockStatus (GRIDLOCK_CALL *remove_status_item)(void* host_ctx,
                                                     const char* item_id);
  GridLockStatus (GRIDLOCK_CALL *register_context_action)(void* host_ctx,
                                                          GridLockContextSurface surface,
                                                          const char* action_id,
                                                          const char* menu_label,
                                                          const char* filter_regex,
                                                          GridLockContextActionFn cb,
                                                          void* plugin_ctx);
  GridLockStatus (GRIDLOCK_CALL *navigate_to_location)(void* host_ctx,
                                                       const char* file_utf8,
                                                       int32_t line,
                                                       int32_t column);
  GridLockStatus (GRIDLOCK_CALL *get_theme_info)(void* host_ctx,
                                                 GridLockThemeInfo* out_theme);
  GridLockStatus (GRIDLOCK_CALL *publish_report_view)(void* host_ctx,
                                                      const char* panel_id,
                                                      const char* title_utf8,
                                                      GridLockReportFormat format,
                                                      const char* content_utf8);
  GridLockStatus (GRIDLOCK_CALL *close_report_view)(void* host_ctx,
                                                    const char* panel_id);
  GridLockStatus (GRIDLOCK_CALL *emit_structured_event)(void* host_ctx,
                                                        const char* channel_utf8,
                                                        const char* json_payload_utf8);
} gridlock_ui_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_UI_API_H */
