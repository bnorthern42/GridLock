/*
 * plugin_keymap_api.h - GridLock Plugin ABI v2.0 Modal/Chorded Keymaps & Commands
 *
 * Pure C99 ABI header: zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_KEYMAP_API_H
#define GRIDLOCK_PLUGIN_KEYMAP_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

enum gridlock_keymap_mode_e {
  GRIDLOCK_KEYMAP_MODE_GLOBAL = 0,
  GRIDLOCK_KEYMAP_MODE_NORMAL = 1,
  GRIDLOCK_KEYMAP_MODE_INSERT = 2,
  GRIDLOCK_KEYMAP_MODE_VISUAL = 3,
  GRIDLOCK_KEYMAP_MODE_DEBUG = 4,
  GRIDLOCK_KEYMAP_MODE_COUNT = 5
};

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_command_fn_t)(
    void* plugin_ctx,
    const char* command_id_utf8,
    const char* args_utf8);

typedef struct gridlock_command_desc_s {
  uint32_t struct_size;
  const char* command_id_utf8;
  const char* title_utf8;
  const char* description_utf8;
  gridlock_command_fn_t callback;
  void* plugin_ctx;
} gridlock_command_desc_t;

typedef struct gridlock_keymap_desc_s {
  uint32_t struct_size;
  int32_t mode;
  const char* lhs_utf8;
  const char* command_id_utf8;
  const char* args_utf8;
  const char* desc_utf8;
  uint64_t buffer_id;
  bool silent;
  bool nowait;
} gridlock_keymap_desc_t;

typedef struct gridlock_keymap_api_s {
  uint32_t struct_size;
  GridLockStatus (GRIDLOCK_CALL *register_command)(void* host_ctx,
                                                   const gridlock_command_desc_t* desc);
  GridLockStatus (GRIDLOCK_CALL *unregister_command)(void* host_ctx,
                                                     const char* command_id_utf8);
  GridLockStatus (GRIDLOCK_CALL *invoke_command)(void* host_ctx,
                                                 const char* command_id_utf8,
                                                 const char* args_utf8);
  GridLockStatus (GRIDLOCK_CALL *set_keymap)(void* host_ctx,
                                             const gridlock_keymap_desc_t* desc);
  GridLockStatus (GRIDLOCK_CALL *del_keymap)(void* host_ctx,
                                             int32_t mode,
                                             const char* lhs_utf8,
                                             uint64_t buffer_id);
  GridLockStatus (GRIDLOCK_CALL *set_leader_key)(void* host_ctx,
                                                 const char* leader_utf8);
  GridLockStatus (GRIDLOCK_CALL *get_editor_mode)(void* host_ctx,
                                                  int32_t* out_mode);
  GridLockStatus (GRIDLOCK_CALL *set_editor_mode)(void* host_ctx,
                                                  int32_t mode);
  GridLockStatus (GRIDLOCK_CALL *get_vim_mode)(void* host_ctx,
                                               bool* out_enabled);
  GridLockStatus (GRIDLOCK_CALL *set_vim_mode)(void* host_ctx,
                                               bool enabled);
} gridlock_keymap_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_KEYMAP_API_H */
