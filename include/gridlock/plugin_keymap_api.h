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

// Modal keymap scopes accepted by `gridlock_keymap_api_t`.
enum gridlock_keymap_mode_e {
  // Active across all workstation surfaces regardless of editor mode.
  GRIDLOCK_KEYMAP_MODE_GLOBAL = 0,
  // Active in Vim Normal mode inside source buffers.
  GRIDLOCK_KEYMAP_MODE_NORMAL = 1,
  // Active in Insert mode (including non-Vim typing mode).
  GRIDLOCK_KEYMAP_MODE_INSERT = 2,
  // Active in Vim Visual, Visual-Line, and Visual-Block selection modes.
  GRIDLOCK_KEYMAP_MODE_VISUAL = 3,
  // Active while a debug session is running or paused.
  GRIDLOCK_KEYMAP_MODE_DEBUG = 4,
  // Sentinel count of valid keymap modes.
  GRIDLOCK_KEYMAP_MODE_COUNT = 5
};

// Callback signature executed on the GUI thread when a plugin command is invoked.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_command_fn_t)(
    void* plugin_ctx,
    const char* command_id_utf8,
    const char* args_utf8);

// Command registration descriptor passed to `gridlock_keymap_api_t::register_command`.
// Registered commands appear in the Command Palette and Tools -> Plugins menu
// and can be bound to chorded keymaps or invoked programmatically.
typedef struct gridlock_command_desc_s {
  // Caller-filled `sizeof(gridlock_command_desc_t)`.
  uint32_t struct_size;
  // Globally unique namespaced command ID such as `"myplugin.analyze"` (required).
  const char* command_id_utf8;
  // Human-readable title displayed in menus and the Command Palette (required).
  const char* title_utf8;
  // Optional one-line summary shown in Command Palette previews.
  const char* description_utf8;
  // Non-NULL handler invoked when the command executes.
  gridlock_command_fn_t callback;
  // Opaque plugin context pointer forwarded to `callback`.
  void* plugin_ctx;
} gridlock_command_desc_t;

// Chorded keymap binding descriptor passed to `gridlock_keymap_api_t::set_keymap`.
// `lhs_utf8` supports Vim notation (`<leader>`, `<C-x>`, `<M-f>`, `<CR>`) and
// multi-key sequences resolved via the host `KeymapTrieEngine`. Set `buffer_id`
// to `GRIDLOCK_INVALID_BUF_ID` (0) for a global binding or a specific buffer ID
// for a buffer-local override.
typedef struct gridlock_keymap_desc_s {
  // Caller-filled `sizeof(gridlock_keymap_desc_t)`.
  uint32_t struct_size;
  // Keymap mode scope (`gridlock_keymap_mode_e`).
  int32_t mode;
  // Left-hand key sequence in Vim notation (UTF-8, required).
  const char* lhs_utf8;
  // Target command ID previously registered with `register_command` (required).
  const char* command_id_utf8;
  // Optional static argument string forwarded to `command_id_utf8`.
  const char* args_utf8;
  // Optional human-readable description shown in keybinding help.
  const char* desc_utf8;
  // Target buffer handle for buffer-local mappings, or 0 for global scope.
  uint64_t buffer_id;
  // Suppresses status-bar command echo when true.
  bool silent;
  // Fires immediately on exact match without waiting for longer chord prefixes.
  bool nowait;
} gridlock_keymap_desc_t;

// Host vtable for commands, modal/chorded keymaps, leader key, and Vim mode state.
// Commands and keymaps owned by a plugin are automatically revoked on unload.
typedef struct gridlock_keymap_api_s {
  // Byte size of `gridlock_keymap_api_t` populated by the host.
  uint32_t struct_size;
  // Registers or replaces a plugin command described by `desc`.
  GridLockStatus (GRIDLOCK_CALL *register_command)(void* host_ctx,
                                                   const gridlock_command_desc_t* desc);
  // Unregisters a command previously registered by `command_id_utf8`.
  GridLockStatus (GRIDLOCK_CALL *unregister_command)(void* host_ctx,
                                                     const char* command_id_utf8);
  // Invokes any registered host or plugin command synchronously with `args_utf8`.
  GridLockStatus (GRIDLOCK_CALL *invoke_command)(void* host_ctx,
                                                 const char* command_id_utf8,
                                                 const char* args_utf8);
  // Inserts or overwrites a modal/chorded keymap entry in `KeymapTrieEngine`.
  GridLockStatus (GRIDLOCK_CALL *set_keymap)(void* host_ctx,
                                             const gridlock_keymap_desc_t* desc);
  // Deletes a keymap matching `(mode, lhs_utf8, buffer_id)`.
  GridLockStatus (GRIDLOCK_CALL *del_keymap)(void* host_ctx,
                                             int32_t mode,
                                             const char* lhs_utf8,
                                             uint64_t buffer_id);
  // Configures the `<leader>` prefix token expanded inside subsequent keymaps.
  GridLockStatus (GRIDLOCK_CALL *set_leader_key)(void* host_ctx,
                                                 const char* leader_utf8);
  // Reads the active editor mode (`gridlock_keymap_mode_e`) into `out_mode`.
  GridLockStatus (GRIDLOCK_CALL *get_editor_mode)(void* host_ctx,
                                                  int32_t* out_mode);
  // Transitions the active editor to `mode` (`gridlock_keymap_mode_e`).
  GridLockStatus (GRIDLOCK_CALL *set_editor_mode)(void* host_ctx,
                                                  int32_t mode);
  // Queries whether modal Vim editing is currently enabled in `out_enabled`.
  GridLockStatus (GRIDLOCK_CALL *get_vim_mode)(void* host_ctx,
                                               bool* out_enabled);
  // Enables or disables modal Vim editing across open editor views.
  GridLockStatus (GRIDLOCK_CALL *set_vim_mode)(void* host_ctx,
                                               bool enabled);
} gridlock_keymap_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_KEYMAP_API_H */
