/**
 * @file plugin_keymap_api.h
 * @brief GridLock Plugin ABI v2.0 modal/chorded keymaps, commands, and editor mode control.
 *
 * Pure C99 ABI header with zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_KEYMAP_API_H
#define GRIDLOCK_PLUGIN_KEYMAP_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Modal keymap scopes accepted by @ref gridlock_keymap_api_t.
enum gridlock_keymap_mode_e {
  /// @brief Active across all workstation surfaces regardless of editor mode.
  GRIDLOCK_KEYMAP_MODE_GLOBAL = 0,
  /// @brief Active in Vim Normal mode inside source buffers.
  GRIDLOCK_KEYMAP_MODE_NORMAL = 1,
  /// @brief Active in Insert mode (including non-Vim typing mode).
  GRIDLOCK_KEYMAP_MODE_INSERT = 2,
  /// @brief Active in Vim Visual, Visual-Line, and Visual-Block selection modes.
  GRIDLOCK_KEYMAP_MODE_VISUAL = 3,
  /// @brief Active while a debug session is running or paused.
  GRIDLOCK_KEYMAP_MODE_DEBUG = 4,
  /// @brief Sentinel count of valid keymap modes.
  GRIDLOCK_KEYMAP_MODE_COUNT = 5
};

/// @brief Callback signature executed on the GUI thread when a plugin command is invoked.
///
/// @param[in] plugin_ctx Opaque plugin context registered in @ref gridlock_command_desc_t.
/// @param[in] command_id_utf8 Registered command ID being executed.
/// @param[in] args_utf8 Optional argument string forwarded from keymap or caller.
/// @returns @ref GRIDLOCK_OK on success or a negative @ref GridLockStatusCode.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_command_fn_t)(
    void* plugin_ctx,
    const char* command_id_utf8,
    const char* args_utf8);

/// @brief Command registration descriptor passed to @ref gridlock_keymap_api_t::register_command.
///
/// Registered commands appear in the Command Palette and `Tools -> Plugins` menu and can
/// be bound to chorded keymaps or invoked programmatically.
typedef struct gridlock_command_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_command_desc_t)`.
  uint32_t struct_size;
  /// @brief Optional Font Awesome 7 / QtAwesome glyph codepoint (`0` = default host icon).
  uint32_t fa_icon_code;
  /// @brief Globally unique namespaced command ID such as `"myplugin.analyze"` (required).
  const char* command_id_utf8;
  /// @brief Human-readable title displayed in menus and the Command Palette (required).
  const char* title_utf8;
  /// @brief Optional one-line summary shown in Command Palette previews.
  const char* description_utf8;
  /// @brief Non-NULL handler invoked when the command executes.
  gridlock_command_fn_t callback;
  /// @brief Opaque plugin context pointer forwarded to `callback`.
  void* plugin_ctx;
} gridlock_command_desc_t;

/// @brief Chorded keymap binding descriptor passed to @ref gridlock_keymap_api_t::set_keymap.
///
/// @par Key Notation & Scope
/// `lhs_utf8` supports Vim notation (`<leader>`, `<C-x>`, `<M-f>`, `<CR>`) and multi-key
/// sequences resolved via the host `KeymapTrieEngine`. Set `buffer_id` to
/// @ref GRIDLOCK_INVALID_BUF_ID (`0`) for a global binding or a specific buffer ID for a
/// buffer-local override.
typedef struct gridlock_keymap_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_keymap_desc_t)`.
  uint32_t struct_size;
  /// @brief Keymap mode scope (@ref gridlock_keymap_mode_e).
  int32_t mode;
  /// @brief Left-hand key sequence in Vim notation (UTF-8, required).
  const char* lhs_utf8;
  /// @brief Target command ID previously registered with `register_command` (required).
  const char* command_id_utf8;
  /// @brief Optional static argument string forwarded to `command_id_utf8`.
  const char* args_utf8;
  /// @brief Optional human-readable description shown in keybinding help.
  const char* desc_utf8;
  /// @brief Target buffer handle for buffer-local mappings, or `0` for global scope.
  uint64_t buffer_id;
  /// @brief Suppresses status-bar command echo when true.
  bool silent;
  /// @brief Fires immediately on exact match without waiting for longer chord prefixes.
  bool nowait;
  /// @brief Explicit tail alignment padding (`0`).
  uint8_t _pad0[6];
} gridlock_keymap_desc_t;

/// @brief Host vtable for commands, modal/chorded keymaps, leader key, and Vim mode state.
///
/// Commands and keymaps owned by a plugin are automatically revoked on unload.
typedef struct gridlock_keymap_api_s {
  /// @brief Byte size of @ref gridlock_keymap_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.0); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Registers or replaces a plugin command described by `desc`.
  GridLockStatus (GRIDLOCK_CALL *register_command)(void* host_ctx,
                                                   const gridlock_command_desc_t* desc);
  /// @brief Unregisters a command previously registered by `command_id_utf8`.
  GridLockStatus (GRIDLOCK_CALL *unregister_command)(void* host_ctx,
                                                     const char* command_id_utf8);
  /// @brief Invokes any registered host or plugin command synchronously with `args_utf8`.
  GridLockStatus (GRIDLOCK_CALL *invoke_command)(void* host_ctx,
                                                 const char* command_id_utf8,
                                                 const char* args_utf8);
  /// @brief Inserts or overwrites a modal/chorded keymap entry in `KeymapTrieEngine`.
  GridLockStatus (GRIDLOCK_CALL *set_keymap)(void* host_ctx,
                                             const gridlock_keymap_desc_t* desc);
  /// @brief Deletes a keymap matching `(mode, lhs_utf8, buffer_id)`.
  GridLockStatus (GRIDLOCK_CALL *del_keymap)(void* host_ctx,
                                             int32_t mode,
                                             const char* lhs_utf8,
                                             uint64_t buffer_id);
  /// @brief Configures the `<leader>` prefix token expanded inside subsequent keymaps.
  GridLockStatus (GRIDLOCK_CALL *set_leader_key)(void* host_ctx,
                                                 const char* leader_utf8);
  /// @brief Reads the active editor mode (@ref gridlock_keymap_mode_e) into `out_mode`.
  GridLockStatus (GRIDLOCK_CALL *get_editor_mode)(void* host_ctx,
                                                  int32_t* out_mode);
  /// @brief Transitions the active editor to `mode` (@ref gridlock_keymap_mode_e).
  GridLockStatus (GRIDLOCK_CALL *set_editor_mode)(void* host_ctx,
                                                  int32_t mode);
  /// @brief Queries whether modal Vim editing is currently enabled in `out_enabled`.
  GridLockStatus (GRIDLOCK_CALL *get_vim_mode)(void* host_ctx,
                                               bool* out_enabled);
  /// @brief Enables or disables modal Vim editing across open editor views.
  GridLockStatus (GRIDLOCK_CALL *set_vim_mode)(void* host_ctx,
                                               bool enabled);
  /// @brief Registers a `WhichKeyPopup` group label (for example `"+Git"`) at `prefix_lhs_utf8`.
  GridLockStatus (GRIDLOCK_CALL *register_chord_group)(void* host_ctx,
                                                       int32_t mode,
                                                       const char* prefix_lhs_utf8,
                                                       const char* group_label_utf8);
  /// @brief Binds a multi-stroke chord `lhs_utf8` directly to expanding snippet `snippet_prefix_utf8`.
  GridLockStatus (GRIDLOCK_CALL *set_snippet_keymap)(void* host_ctx,
                                                     int32_t mode,
                                                     const char* lhs_utf8,
                                                     const char* snippet_prefix_utf8,
                                                     const char* desc_utf8);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[12];
} gridlock_keymap_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_KEYMAP_API_H */
