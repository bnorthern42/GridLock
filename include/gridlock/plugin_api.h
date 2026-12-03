/*
 * plugin_api.h - GridLock Native Plugin ABI v2.0 Root Vtable & Descriptor
 *
 * Modular pure-C99 host vtable (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`)
 * exposing composable sub-tables for core services, virtual buffers & extmarks,
 * modal/chorded keymaps & commands, ordered/vetoable autocmds, debugger/MPI,
 * workstation UI surfaces, and marks/registers/diagnostics.
 */

#ifndef GRIDLOCK_PLUGIN_API_H
#define GRIDLOCK_PLUGIN_API_H

#include "plugin_autocmd_api.h"
#include "plugin_buf_api.h"
#include "plugin_core_api.h"
#include "plugin_dbg_api.h"
#include "plugin_editor_extras_api.h"
#include "plugin_keymap_api.h"
#include "plugin_ui_api.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GRIDLOCK_PLUGIN_ABI_MAJOR 2u
#define GRIDLOCK_PLUGIN_ABI_MINOR 0u
#define GRIDLOCK_PLUGIN_API_VERSION \
  GRIDLOCK_MAKE_API_VERSION(GRIDLOCK_PLUGIN_ABI_MAJOR, GRIDLOCK_PLUGIN_ABI_MINOR)

#define GRIDLOCK_PLUGIN_INIT_SYMBOL "gridlock_plugin_init"

typedef struct gridlock_host_api_s gridlock_host_api_t;
typedef struct gridlock_plugin_descriptor_s gridlock_plugin_descriptor_t;

struct gridlock_host_api_s {
  uint32_t api_version;
  uint32_t struct_size;
  void* host_ctx;
  const gridlock_core_api_t* core;
  const gridlock_buf_api_t* buf;
  const gridlock_keymap_api_t* keymap;
  const gridlock_autocmd_api_t* autocmd;
  const gridlock_dbg_api_t* dbg;
  const gridlock_ui_api_t* ui;
  const gridlock_marks_regs_api_t* marks_regs;
  const gridlock_diag_api_t* diag;
  void* reserved[4];
};

typedef GridLockStatus (GRIDLOCK_CALL *GridLockSessionStartCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    int32_t rank_count);

typedef GridLockStatus (GRIDLOCK_CALL *GridLockRankStoppedCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    const GridLockStopInfo* stop_info);

typedef GridLockStatus (GRIDLOCK_CALL *GridLockSessionEndCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host);

typedef void (GRIDLOCK_CALL *GridLockPluginShutdownCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host);

typedef void (GRIDLOCK_CALL *GridLockThemeChangedCallback)(
    void* plugin_ctx,
    const GridLockThemeInfo* theme);

struct gridlock_plugin_descriptor_s {
  uint32_t api_version;
  uint32_t struct_size;
  uint32_t reserved_flags;
  const char* plugin_id_utf8;
  const char* plugin_name_utf8;
  const char* plugin_version_utf8;
  const char* description_utf8;
  void* plugin_ctx;
  GridLockPluginShutdownCallback shutdown;
  GridLockSessionStartCallback on_session_start;
  GridLockRankStoppedCallback on_rank_stopped;
  GridLockSessionEndCallback on_session_end;
  GridLockThemeChangedCallback on_theme_changed;
  void* reserved[4];
};

typedef gridlock_host_api_t GridLockHostApi;
typedef gridlock_plugin_descriptor_t GridLockPluginDescriptor;

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_plugin_init_fn_t)(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc);

GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc);

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_API_H */
