# Global `init.lua` Configuration Reference

GridLock supports an optional global **`init.lua`** configuration file modeled after Doom Emacs and Neovim setups. You can configure workstation settings, activate or import color themes, register extra snippet packs, enable or load plugins, bind custom keymap chords, and organize your setup across modular Lua files in one portable directory.

If you want to package and share a full configuration repository with teammates or across machines, see the [Custom Distributions Guide](Custom-Distributions). For visible UI controls, see [Preferences](Preferences); for task guides, see [Configuration and Customization](Configuration-and-Customization); for persisted TOML keys, see [TOML Configuration Reference](TOML-Configuration-Reference).

## Overview and File Location

On startup, GridLock checks for `<global_config_dir>/init.lua` before initializing the workstation theme and main window.

- If `init.lua` does **not** exist, startup performs a clean no-op and uses your standard `config.toml` and Preferences settings. GridLock never auto-creates `init.lua` on normal startup.
- To create a commented starter file on demand, run **Tools -> Open / Create init.lua...** (or open the Command Palette with `Ctrl+Shift+P` and run **`Open / Create init.lua...`**).

### How `<global_config_dir>` Is Resolved

GridLock resolves `<global_config_dir>` in the following priority order:

1. `--config-dir <path>` CLI flag (highest priority)
2. `GRIDLOCK_CONFIG_DIR` environment variable
3. `GRIDLOCK_TEST_CONFIG_DIR` environment variable (isolated test/capture runs)
4. Platform default configuration directory (`QStandardPaths::GenericConfigLocation` + `/gridlock`):
   - **Linux:** `~/.config/gridlock/init.lua` (respects `$XDG_CONFIG_HOME`)
   - **macOS:** `~/Library/Preferences/gridlock/init.lua`
   - **Windows:** `%LOCALAPPDATA%\gridlock\init.lua`

## Quick Start

Create `<global_config_dir>/init.lua` (or use **Tools -> Open / Create init.lua...**) with a minimal configuration:

```lua
-- ~/.config/gridlock/init.lua
gridlock.log("info", "Loading GridLock config from " .. gridlock.config_dir)

-- Activate a built-in theme
gridlock.theme("tokyo_night")

-- Configure editor and behavior preferences
gridlock.settings({
  editor = {
    vim_mode = true,
    relative_line_numbers = true,
    show_edge_column = true,
    edge_column = 100,
    show_edge_column_shadow = true,
    lsp_completion_min_chars = 3,
  },
  behavior = {
    confirm_quit = false,
  },
})

-- Register an extra snippet directory or .toml/.json file relative to gridlock.config_dir
gridlock.snippets("snippets")

-- Bind a leader chord to live-reload init.lua
gridlock.keymap("leader", "<leader> r c", "actionReloadInitLua")
```

## `gridlock.*` API Reference

All configuration primitives live on the read-only global `gridlock` table. Attempting to overwrite `gridlock.config_dir` or any `gridlock.*` function raises a Lua error (`gridlock.<field> is read-only`).

| Member | Signature / Type | Description |
| :--- | :--- | :--- |
| `gridlock.config_dir` | `string` (read-only) | Clean absolute path to the active `<global_config_dir>`. |
| `gridlock.set` | `gridlock.set(key, value) -> boolean` | Validates and applies a single setting key to `ConfigManager`. |
| `gridlock.settings` | `gridlock.settings(tbl) -> boolean` | Applies a flat or nested Lua table of settings (up to depth 6). |
| `gridlock.theme` | `gridlock.theme(name) -> boolean` | Sets and activates a built-in or imported theme by canonical ID. |
| `gridlock.import_theme` | `gridlock.import_theme(path) -> boolean` | Imports a Base16 YAML, Vim, or Emacs color scheme file into `<config_dir>/themes/`. |
| `gridlock.snippets` | `gridlock.snippets(dir_or_file) -> boolean` | Registers an extra `.toml`/`.json` snippet file or directory with `SnippetRegistry`. |
| `gridlock.plugin` | `gridlock.plugin(path_or_id [, opts]) -> boolean` | Enables/disables a plugin by ID or loads a local plugin binary path. |
| `gridlock.keymap` | `gridlock.keymap(mode, chord, command_id) -> boolean` | Binds a global shortcut or multi-stroke chord with conflict checks. |
| `gridlock.log` | `gridlock.log(level, msg)` or `gridlock.log(msg)` | Routes messages to `GridlockLog` (`init.lua` category) and the UI console. |

### `gridlock.config_dir`

Read-only string containing the active `<global_config_dir>` path. Use it when you need to build explicit paths or log diagnostics:

```lua
gridlock.log("info", "Active config directory: " .. gridlock.config_dir)
```

Most path-taking helpers (`import_theme`, `snippets`, and `plugin`) automatically resolve relative paths against `gridlock.config_dir`.

### `gridlock.set(key, value)` and `gridlock.settings(tbl)`

`gridlock.set(key, value)` validates both the setting key (case-insensitive) and the Lua value type before writing to `ConfigManager`.

- **Unknown keys** log a warning (`Unknown init.lua setting key '...' (ignored).`) and return `false` without aborting execution or corrupting other settings.
- **Mismatched value types** (for example passing a string where an integer or boolean is expected) log a type warning and leave existing valid settings untouched.
- **Invalid enum strings or colors** log a warning and are ignored.

`gridlock.settings(tbl)` accepts both nested Lua tables and flat dotted keys (up to 6 levels deep):

```lua
gridlock.settings({
  theme = "catppuccin_mocha",
  editor = {
    edge_column = 100,
    show_edge_column_shadow = true,
    edge_column_shadow_color = "#18000000",
    lsp_completion_min_chars = 3,
  },
  ["logging.terminal_log_level"] = "warn",
})
```

#### Supported Setting Keys

| Category | Key | Type | Notes / Constraints |
| :--- | :--- | :--- | :--- |
| **Theme & Appearance** | `theme`, `appearance.theme` | `string` | Non-empty theme ID (also triggers live theme apply on reload) |
| | `appearance.reduced_motion` | `boolean` | Reduce UI animations |
| | `appearance.search_popup_size`, `ui.search_popup_size` | `string` | `"small"`, `"medium"`, `"large"`, or `"xlarge"` |
| | `appearance.show_menubar_window_controls`, `ui.show_menubar_window_controls` | `boolean` | Show window controls in menu bar |
| | `appearance.memory_map_color_scheme` | `string` | Memory Map treemap palette (e.g. `"Distinct"`, `"Viridis"`, `"Plasma"`) |
| **Editor** | `editor.vim_mode` | `boolean` | Enable Vim modal editing (mutually exclusive with Emacs mode) |
| | `editor.emacs_mode` | `boolean` | Enable Emacs editing mode (mutually exclusive with Vim mode) |
| | `editor.relative_line_numbers` | `boolean` | Hybrid relative line numbers |
| | `editor.inlay_hints` | `boolean` | LSP inline type/parameter hints |
| | `editor.semantic_highlighting` | `boolean` | LSP semantic highlighting and inactive `#ifdef` dimming |
| | `editor.format_on_save` | `boolean` | Run formatter automatically on save |
| | `editor.show_git_blame_gutter` | `boolean` | Show Git Blame gutter lane |
| | `editor.rainbow_brackets` | `boolean` | Nested bracket depth coloring |
| | `editor.data_doc_highlighting` | `boolean` | TOML, YAML, Markdown, Org, and CSV highlighting |
| | `editor.inline_variable_values` | `boolean` | Inline ghost variable values while paused |
| | `editor.leader_key` | `string` | Non-empty leader notation (default `"Space"`) |
| | `editor.what_key_delay_ms` | `integer` | Synced with `[which_key].popup_delay_ms` (`0..10000` ms) |
| | `editor.completion_preview_drawer` | `boolean` | Show side-by-side LSP completion preview drawer |
| | `editor.lsp_completion_min_chars` | `integer` | Clamped to `1..10` (default `3`) |
| | `editor.show_edge_column` | `boolean` | Show vertical edge column line |
| | `editor.edge_column` | `integer` | Clamped to `1..300` (default `80`) |
| | `editor.show_edge_column_shadow` | `boolean` | Shade region past edge column |
| | `editor.edge_column_shadow_color` | `string` | `#rrggbb`, `#aarrggbb`, or `""` for theme default |
| | `editor.hide_inlay_hints_in_zen_mode` | `boolean` | Hide inlay hints during Zen mode |
| | `editor.inlay_hint_block_end` | `boolean` | Enable clangd `InlayHints.BlockEnd` |
| | `editor.inlay_hint_default_arguments` | `boolean` | Enable clangd `InlayHints.DefaultArguments` |
| | `editor.inlay_hint_type_name_limit` | `integer` | Clamped to `4..128` |
| | `editor.gutter_min_width_px` | `integer` | Minimum editor marker gutter width |
| | `editor.gutter_max_width_px` | `integer` | Maximum editor marker gutter width |
| | `editor.user_gutter_width_px` | `integer` | Explicit gutter width (`0` resets to auto-fit) |
| **Debugger & Toolchain** | `debugger.engine` | `string` | `"gdb"`, `"lldb-dap"`, `"cuda-gdb"`, or `"rocgdb"` |
| | `debugger.gdb_path` | `string` | Global GDB executable path |
| | `debugger.dap_adapter_path` | `string` | Global `lldb-dap` adapter path |
| | `debugger.clangd_path` | `string` | Global `clangd` executable path |
| | `debugger.mpi_args` | `string` | Global MPI launcher extra arguments |
| | `debugger.auto_focus_stopped_rank`, `behavior.auto_focus_stopped_rank` | `boolean` | Auto-focus next stopped MPI rank |
| | `debugger.show_decompiler_with_source` | `boolean` | Keep pseudo-C decompiler visible alongside source |
| | `debugger.default_disassembly_mode` | `string` | `"cfg"`, `"linear"`, or `"split"` |
| **Behavior, UI & Workspace** | `behavior.confirm_quit` | `boolean` | Prompt before quitting GridLock |
| | `ui.open_unfocused` | `boolean` | Open window without stealing focus |
| | `ui.preferred_monitor` | `string` | Preferred display name or substring |
| | `ui.show_vcs_status_badge` | `boolean` | Show VCS branch badge in status bar |
| | `ui.vcs_executable_path` | `string` | Custom VCS executable path (`""` for PATH auto-detect) |
| | `ui.telemetry_display_format` | `string` | `"gb"`, `"percent"`, or `"both"` |
| | `workspace.show_hidden_files` | `boolean` | Show dotfiles in Project Explorer |
| | `toolbar.show_execution_button_labels` | `boolean` | Show text labels on execution toolbar buttons |
| | `toolbar.execution_button_size` | `string` | `"compact"`, `"standard"`, or `"large"` |
| **Logging, Docs & Terminal** | `logging.terminal_log_level` | `string` | `"off"`, `"warn"`, `"info"`, or `"trace"` |
| | `docs.docset_directory` | `string` | Offline Zeal/Dash docset root directory |
| | `terminal.shell_path` | `string` | Embedded terminal shell path |
| | `terminal.font_family` | `string` | Embedded terminal monospace font family |
| | `terminal.font_size` | `integer` | Clamped to `6..48` pt |
| | `terminal.color_scheme_override` | `string` | Optional terminal scheme override (`""` follows theme) |

### `gridlock.theme(name)` and `gridlock.import_theme(path)`

- `gridlock.theme(name)` persists `name` in `ConfigManager` and activates it (on startup before `ThemeManager::initialize()`, and immediately during live **Reload init.lua**). Passing an empty or non-string argument logs a warning and returns `false`.
- `gridlock.import_theme(path)` resolves `path` relative to `gridlock.config_dir` (unless already absolute) and imports a Base16 YAML (`*.yaml`/`*.yml`), Vim (`*.vim`), or Emacs (`*-theme.el`) scheme using GridLock's static `ThemeImporter`. Imported themes are persisted under `<config_dir>/themes/` with a canonical `imported_<slug>` identifier that you can pass to `gridlock.theme(...)`. If the file is missing or fails to parse, a warning is logged and `false` is returned.

```lua
gridlock.import_theme("themes/my_hpc_dark.yaml")
gridlock.theme("imported_my_hpc_dark")
```

### `gridlock.snippets(dir_or_file)`

Registers an additional snippet file (`.toml` or `.json`) or directory of snippet packs with `SnippetRegistry`.

- Relative paths resolve against `gridlock.config_dir`.
- Non-existent paths log a warning and return `false`.
- Runtime-registered snippet paths are cleared before each `init.lua` reload so repeated reloads stay idempotent and never accumulate duplicate entries.

```lua
gridlock.snippets("snippets/mpi_helpers.toml")
gridlock.snippets("snippets/packs")
```

### `gridlock.plugin(path_or_id [, opts])`

Configures C99 or Lua plugins either by canonical plugin ID or by filesystem path.

- `opts` is an optional Lua table supporting `{ enabled = true | false }` (defaults to `true`).
- **By ID** (no path separator and no `.so`/`.dylib`/`.dll`/`.lua` suffix): updates global enablement via `ConfigManager::setPluginGloballyEnabled(id, enabled)`.
- **By path**: resolves relative paths first against `gridlock.config_dir`, then against `<global_config_dir>/plugins/`. If the file does not exist, GridLock logs a warning and continues without aborting startup. Enabled existing plugin paths are loaded into `PluginManager` once `MainWindow` initializes (and on live reload).

```lua
-- Toggle an installed plugin by ID
gridlock.plugin("com.example.heavy_profiler", { enabled = false })

-- Load a distribution-bundled plugin relative to gridlock.config_dir
gridlock.plugin("plugins/libhpc_helper.so", { enabled = true })
```

### `gridlock.keymap(mode, chord, command_id)`

Binds a shortcut or multi-stroke chord to a GridLock action or command ID.

- **Valid `mode` values:** `"global"`, `"normal"`, `"vim"`, `"leader"`, `"emacs"`, `"visual"`, `"insert"`, `"all"`. Unknown modes log a warning and return `false`.
- **Global shortcuts (`"global"` / `"all"`):** Applied through `ShortcutManager` (non-persistent override) if `command_id` matches a registered action ID, and checked against existing bindings with a conflict warning if another action already uses that key sequence.
- **Modal and multi-stroke chords (`"leader"`, `"normal"`, `"vim"`, `"emacs"`, or space-separated multi-stroke chords):** Loaded into the unified `KeySequenceDispatcher` / `KeyBindingTrie` (visible in `WhichKeyPopup`, with `KeyChordDispatcher` / `WhatKeyPopup` compatibility aliases) and dispatched to built-in commands, matching `MainWindow` `QAction` object names (such as `actionReloadInitLua`, `actionPreferences`, `actionCommandPalette`), or plugin commands.
- Reassigning the same `(mode, chord)` to a different `command_id` inside `init.lua` logs a conflict warning.

```lua
gridlock.keymap("leader", "<leader> r c", "actionReloadInitLua")
gridlock.keymap("global", "Ctrl+Alt+P", "actionPreferences")
```

### `gridlock.log(level, msg)` and `print(...)`

`gridlock.log(level, msg)` routes messages to `GridlockLog` under the `"init.lua"` category and appends them to the UI console.

- Supported levels: `"trace"` / `"debug"`, `"info"`, `"warn"` / `"warning"`, `"error"` / `"err"`.
- Passing a single argument (`gridlock.log("hello")`) defaults to `"info"`. Passing an unknown level logs a warning and defaults to `"info"`.
- Standard Lua `print(...)` is also redirected to `GridlockLog` at `"info"` level.

## Modular Configs with `require`

GridLock scopes Lua's `package.path` strictly to your configuration directory:

```text
<global_config_dir>/?.lua
<global_config_dir>/?/init.lua
<global_config_dir>/lua/?.lua
<global_config_dir>/lua/?/init.lua
```

`package.cpath` is cleared and native C module loaders are disabled so `require()` only loads pure-Lua modules from your configuration directory.

For example, split keybindings and plugins into `<global_config_dir>/lua/keybindings.lua` and `<global_config_dir>/lua/plugins.lua`:

```lua
-- ~/.config/gridlock/init.lua
require("keybindings")
require("plugins")
```

```lua
-- ~/.config/gridlock/lua/keybindings.lua
gridlock.keymap("leader", "<leader> r c", "actionReloadInitLua")
gridlock.keymap("leader", "<leader> p", "actionPreferences")
```

If a required module is missing, Lua raises a standard module-not-found error with a traceback naming the searched paths under `<global_config_dir>`.

## Sandbox, Safe Mode, Reloading, and Troubleshooting

### Sandboxed Execution and Watchdog

To keep startup safe and deterministic:

- Unsafe standard globals (`os`, `io`, `debug`, `dofile`, `loadfile`) are stripped from the `init.lua` environment.
- Every execution runs inside a protected call (`lua_pcall`) guarded by an instruction-count and wall-clock watchdog (`1500 ms` / `2,000,000` instructions by default; LuaJIT JIT compilation is disabled inside the `init.lua` VM so tight loops like `while true do end` abort deterministically).
- A syntax error, runtime error, or watchdog abort **never** crashes or blocks GridLock from starting. The full Lua error and stack traceback are written to `GridlockLog` (`init.lua` category), printed to the UI console (`[init.lua] Error: ...`), and summarized in the status bar.

### Two Separate `init.lua` Environments

GridLock has two distinct Lua consumers that can both read `<global_config_dir>/init.lua`:

1. **Core `InitLuaLoader` (built into `gridlock` when Lua is linked in CMake/Meson):** Exposes `gridlock.*` configuration helpers (`gridlock.theme`, `gridlock.settings`, `gridlock.snippets`, `gridlock.keymap`, `gridlock.plugin`) inside a restricted VM stripping `os`, `io`, `debug`, `dofile`, and `loadfile`.
2. **Optional Tier-2 plugin host (`libgridlock_lua.so`):** When installed under `<global_config_dir>/plugins/`, `LuaVmRuntime` independently executes `<global_config_dir>/init.lua` (plus `<global_config_dir>/plugins/<name>/init.lua` and workspace `.gridlock/init.lua` / `.gridlock/plugins/<name>/init.lua`) exposing `gl.*` APIs.

**Important:** Place `gl.*`-only plugin scripts inside `<global_config_dir>/plugins/<name>/init.lua` (using a trusted isolated `--config-dir` profile during testing) so the core `InitLuaLoader` does not attempt to run them.

### Safe Mode (`--no-init-lua`) and Recovery

`--no-init-lua` skips **only** the core `InitLuaLoader`. If `libgridlock_lua.so` is installed, it still runs `<global_config_dir>/init.lua` when the plugin host initializes.

```bash
# Skip the core InitLuaLoader:
gridlock --no-init-lua

# Test or recover cleanly in an isolated profile without loading personal plugins:
gridlock --config-dir /tmp/gridlock-test-config
```

To recover from a broken `<global_config_dir>/init.lua` when `libgridlock_lua.so` is installed, start with `--config-dir <empty-dir>` or rename `<global_config_dir>/init.lua` before launching GridLock.

### Live Reloading (`Reload init.lua`)

After editing `<global_config_dir>/init.lua` or any module under `lua/`, you do not need to restart GridLock:

1. Run **Tools -> Reload init.lua** (or open the Command Palette with `Ctrl+Shift+P` and select **`Reload init.lua`**).
2. GridLock clears previous runtime snippet paths, re-executes `init.lua` with live UI hooks, refreshes the active theme, reloads `SnippetRegistry`, rebuilds `KeySequenceDispatcher` bindings, and updates open editors.
3. Status feedback (`Reloaded <path>` or the first line of any error) appears in the status bar, with full warnings and tracebacks in the console.

### Builds Without Lua Support

Lua scripting is an optional build-time dependency (`GRIDLOCK_HAS_LUA`). On builds compiled with Lua disabled:

- If `init.lua` does not exist, startup is a clean no-op.
- If `init.lua` exists, GridLock logs a warning (`Lua runtime is disabled in this build; skipping init.lua.`) and continues normal startup without crashing.
