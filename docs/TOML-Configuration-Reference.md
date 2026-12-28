# TOML Configuration Reference

GridLock stores its human-editable configuration in UTF-8 TOML files parsed with `toml++` and written atomically via `QSaveFile` (temporary file + rename) so crashes or quota exhaustion never leave truncated files on disk. Whenever a malformed workspace TOML file is encountered before an update, GridLock preserves a sibling `.bak` copy rather than silently overwriting it.

This guide documents **persisted TOML keys, types, and default values** implemented in GridLock's C++ configuration layer (`ConfigManager`, `LaunchConfigManager`, `SessionManager`, `EventPointRegistry`, `PluginManifest`, and `RemoteTargetConfig`). For visible UI controls, see [Preferences](Preferences); for task-based guides, see [Configuration and Customization](Configuration-and-Customization); for Lua startup scripts, see [Global `init.lua` Configuration](Init-Lua); for remote target presets, see the [Remote Target (`remote.toml`) Guide](Remote-TOML-Guide).

---

## 1. Configuration Hierarchy, File Locations & Precedence

### Global Configuration, State & Cache Directory Resolution

> [!IMPORTANT]
> **Released in `v0.18.1` vs. `master` (Next Release):**
> * **`v0.18.1` (released):** Global preferences were split across `config.toml`, `debugger.conf`, and `workstation.conf`, with QSS caches under `~/.config/gridlock/acss/`.
> * **`master` / Next Release (clean break):** `config.toml` adopts **`schema_version = 1`**, retiring `workstation.conf` (no automatic `v0 -> v1` migration is performed). Runtime state moves to `$XDG_STATE_HOME/gridlock/` (`state.toml`, `gdb_history`) and regenerable caches move to `$XDG_CACHE_HOME/gridlock/` (`plugin_cache.json`, pruned `acss/`, pruned `terminal_themes/`, `clangd_xdg/`). Security-critical and user-authored files (`trusted_workspaces`, `[plugins.trusted_workspace_binaries]`, `plugins.toml`, `snippets.toml`, `themes/`, `init.lua`, `lua/`, and workspace `.gridlock/settings.toml` / `.gridlock/workspace.toml`) are preserved unchanged.

GridLock resolves its user configuration directory in strict priority order (`ConfigManager::configDirectory()`):

1. `--config-dir <path>` CLI flag (highest priority; isolates config, `<path>/state`, and `<path>/cache` for sandboxes/CI)
2. `GRIDLOCK_CONFIG_DIR` environment variable
3. `GRIDLOCK_TEST_CONFIG_DIR` environment variable (used by headless test suites)
4. `$XDG_CONFIG_HOME/gridlock` (falling back to `~/.config/gridlock`)

Runtime state (`ConfigManager::stateDirectory()`) resolves to `$XDG_STATE_HOME/gridlock` (fallback `~/.local/state/gridlock`), and regenerable caches (`ConfigManager::cacheDirectory()`) resolve to `$XDG_CACHE_HOME/gridlock` (fallback `~/.cache/gridlock`). When any config-dir override (`--config-dir`, `GRIDLOCK_CONFIG_DIR`, or `GRIDLOCK_TEST_CONFIG_DIR`) is active, state and cache isolate automatically under `<config-dir>/state/` and `<config-dir>/cache/`.

### In-IDE Config Editing & Autoreload (`ConfigAutoReloader`)

On `master`, you can open configuration files directly in GridLock's built-in editor via **File -> Open Global Config (config.toml)**, **File -> Open Workspace Config**, the Command Palette, or the **Open Config File...** button in **Edit -> Preferences**. Saving changes triggers `ConfigAutoReloader` (debounced file-watcher with SHA-256 self-write loop suppression) to reload updated settings safely without restarting.

### Complete File Map

| Scope | File Path | Auto-Created / Updated | Purpose | Git Recommendation |
| :--- | :--- | :--- | :--- | :--- |
| **Global Config** | `<config-dir>/config.toml` | Created on first launch (`schema_version = 1` on `master`); updated by Preferences, Toolbar, Keybindings, Terminal, Tree-sitter, Plugins | Global toolchain paths (`gdb`, `clangd`, `lldb-dap`), editor/UI/terminal/`[treesitter]` preferences, custom keybindings, plugin disable & `trusted_workspaces` / `trusted_workspace_binaries` tables | Machine-local (dotfile repo only) |
| **Global State (XDG)** | `<state-dir>/state.toml` & `<state-dir>/gdb_history` | Auto-maintained on `master` (`$XDG_STATE_HOME/gridlock/` or `<config-dir>/state/`) | Ephemeral runtime state (`recent_sessions`, `window_state_base64`, layout state) and GDB console command history | Do not commit |
| **Global Cache (XDG)** | `<cache-dir>/plugin_cache.json`, `acss/`, `terminal_themes/`, `clangd_xdg/` | Auto-generated on `master` (`$XDG_CACHE_HOME/gridlock/` or `<config-dir>/cache/`) | Regenerable plugin metadata cache, pruned compiled QSS stylesheets, pruned terminal themes, and `clangd` XDG scratch dir | Safe to delete; never commit |
| **Global (INI)** | `<config-dir>/debugger.conf` | Updated alongside `config.toml` | Companion `QSettings` INI store for legacy Preferences debugger/Slurm/SSH/HPC fields (`v0.18.1` also used `workstation.conf`, retired on `master`) | Do not commit |
| **Global** | `<config-dir>/plugins.toml` | Created on **Open `plugins.toml`** or plugin install | User-global declarative plugin manifest (`[[plugins]]`) | Machine-local |
| **Global** | `<config-dir>/plugins-lock.toml` | Auto-generated on plugin sync/install | Pinned commit SHAs and binary SHA-256 digests (`[[plugins]]`) | Do not hand-edit |
| **Workspace** | `<workspace>/.gridlock/settings.toml` | Created on Project Settings, Launch Config, or Project Wizard save | Target binary, per-target CLI args, environment variables, MPI ranks/flags, build profile, and `[[launch_config]]` presets | Safe to commit for shared team launch profiles (omit machine-specific absolute paths) |
| **Workspace** | `<workspace>/.gridlock.toml` *(optional)* | User-created | Optional root-level workspace override (currently checked before `.gridlock/settings.toml` for `[editor] vim_mode`) | Commit to share repo-wide editor mode |
| **Workspace** | `<workspace>/.gridlock/workspace.toml` | Created on breakpoint, watch, EventPoint, source-map, or workspace theme/engine save | Per-target breakpoints, conditional/logpoint configs, serialized EventPoints, watch list, DWARF `[debugger.source_map]`, workspace theme & engine | Usually `.gitignore` (contains absolute paths and personal breakpoints) |
| **Workspace** | `<workspace>/.gridlock/sessions/<name>.toml` | Created via **File -> Session Snapshots -> Save Named Snapshot...** | Reproducible debugging snapshots (`--session <name>`) storing breakpoints, watches, pinned pointer-graph roots, target binary, rank count, and `[environment]` | Commit curated reproducer snapshots; ignore scratch snapshots |
| **Workspace** | `<workspace>/.gridlock/plugins.toml` | Created on workspace **Open `plugins.toml`** | Project-scoped declarative plugin list (each compiled binary still requires explicit SHA-256 trust in global `config.toml`) | Commit to recommend project plugins |
| **Preset** | `remote.toml` *(user-chosen path)* | Imported/exported via **Attach to Process -> Remote Target** | Versioned `remote.toml` preset (`version = 1`) for `gdbserver`, QEMU, OpenOCD, and tunneled cluster targets | Commit templates (see [Remote Target (`remote.toml`) Guide](Remote-TOML-Guide)) |
| **Preset** | `*.toml` *(EventPoint preset)* | Exported/imported via **Execution Control Center** | Shareable `schema_version = 1` EventPoint preset with breakpoints, watchpoints, catchpoints, timepoints, and action pipelines | Commit shared diagnostic presets |

### Override Precedence Summary

```text
Workspace override (.gridlock.toml / .gridlock/settings.toml / .gridlock/workspace.toml)
    > Global QSettings INI (debugger.conf) [for legacy debugger/HPC UI-mirrored keys]
        > Global TOML (~/.config/gridlock/config.toml, schema_version = 1)
            > Built-in C++ defaults
```

> [!NOTE]
> For legacy debugger/HPC keys still mirrored in `debugger.conf`, saving through `Edit -> Preferences` writes both `config.toml` and `debugger.conf` so changes take effect immediately. On `master`, general workstation preferences live directly in `config.toml` (`schema_version = 1`) and runtime state lives in `state.toml` (`workstation.conf` was retired after `v0.18.1`).

### Suggested `.gitignore` Policy for `.gridlock/`

```gitignore
# Ignore personal workspace state, breakpoints, and local plugin builds
.gridlock/workspace.toml
.gridlock/workspace.toml.bak
.gridlock/plugins/

# Keep shared launch configs, plugin manifests, and curated session snapshots
!.gridlock/settings.toml
!.gridlock/plugins.toml
!.gridlock/sessions/
```

---

## 2. Global Configuration (`~/.config/gridlock/config.toml`)

Created automatically on first launch with top-level `schema_version = 1` (`ConfigManagerToml.cpp`). Reads up to `4 MiB` of valid UTF-8 TOML.

### `[global]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `clangd_path` | `string` | `"clangd"` | Executable name or absolute path for the C/C++ `clangd` LSP server. |
| `dap_adapter_path` | `string` | `"lldb-dap"` | Executable name or absolute path for the LLDB Debug Adapter Protocol server (`lldb-dap`). |
| `gdb_path` | `string` | `"gdb"` | Global GDB executable path (takes precedence over `[debugger] gdb_path`; overridden by per-project `customGdbPath`). |
| `mpi_launch_args` | `string` | `"--oversubscribe"` | Default extra CLI flags passed to `mpiexec` / `mpirun`. |

### `[debugger]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `default_ranks` | `integer` | `2` | Default MPI rank count (`>= 1`) when launching multi-rank sessions. |
| `gdb_path` | `string` | `"gdb"` | Fallback GDB executable path used when `[global] gdb_path` is empty. |
| `auto_focus_stopped_rank` | `boolean` | `true` | Automatically switch active UI rank focus to the next stopped rank when the focused rank is running, finalizing, or exited. |

### `[editor]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `vim_mode` | `boolean` | `false` | Enables opt-in Vim modal editing (`Normal`, `Insert`, `Visual`, `VisualLine`, `VisualBlock`, `:` Ex command bar). Mutually exclusive with `emacs_mode`. Can be overridden per workspace in `.gridlock.toml` or `.gridlock/settings.toml`. |
| `emacs_mode` | `boolean` | `false` | Enables opt-in Emacs keymap mode. Mutually exclusive with `vim_mode`. Precedence: workspace `.gridlock.toml` -> workspace `.gridlock/settings.toml` -> QSettings INI (`editor.emacs_mode`, then `editor/emacs_mode`) -> global `config.toml` `[editor] emacs_mode` -> `false`. |
| `inlay_hints` | `boolean` | `true` | Enables LSP inline type and parameter hints. Precedence: QSettings INI (`editor.inlay_hints`, then `editor/inlay_hints`) -> global `config.toml` `[editor] inlay_hints` -> `true`. |
| `what_key_delay_ms` | `integer` | `350` *(synced with `[which_key] popup_delay_ms`)* | Legacy/editor mirror for the **Which-Key** popup delay in milliseconds (`0..10000`, `Key-Chord Popup Delay` in **Preferences -> Keybindings -> Advanced Key Options**). Synced bidirectionally with `[which_key] popup_delay_ms`; when `[which_key] popup_delay_ms` is absent, GridLock migrates `[editor] which_key_delay_ms` / `[editor] what_key_delay_ms` automatically. |
| `inline_variable_values` | `boolean` | `true` | Displays inline ghost variable values at end-of-line when paused in the debugger. |
| `gutter_min_width_px` | `integer` | `28` | Minimum breakpoint/line-number gutter width in pixels (clamped to `20..64`). |
| `gutter_max_width_px` | `integer` | `72` | Maximum breakpoint/line-number gutter width in pixels (clamped to `gutter_min_width_px..160`). |
| `minimap_enabled` | `boolean` | `true` | Master toggle for the source code minimap preview. Setting `false` hides the minimap on all open editors and removes minimap toggle actions from the **View** menu and editor context menu. |
| `minimap_visible` | `boolean` | `true` | Controls whether the minimap strip is shown while `minimap_enabled = true`. |
| `minimap_scrollbar_mode` | `string` | `"both"` | Controls minimap and vertical scrollbar coexistence: `"both"` (show both side by side) or `"replace_scrollbar"` (hide vertical scrollbar while minimap is visible; restores scrollbar automatically whenever minimap is hidden or disabled). |

### `[editing]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `rainbow_brackets` | `boolean` | `true` | Enables nested Rainbow Brackets depth coloring in the source editor (wired live to `EditorViewport`). |
| `data_doc_highlighting` | `boolean` | `true` | Enables syntax highlighting for TOML, YAML, Markdown, Org (`.org`, `.org_archive`), and CSV/TSV files. |

### `[which_key]`

Controls GridLock's unified **Which-Key** sequence dispatcher and live popup overlay (**Edit -> Preferences -> Keybindings -> Which-Key -> Behavior & Defaults**):

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `enable_which_key` | `boolean` | `true` | Enables the live Which-Key popup overlay and multi-stroke sequence hints. |
| `popup_delay_ms` | `integer` | `300` | Delay in milliseconds (`0..10000`) before revealing the Which-Key popup after a leader or prefix stroke. Synced bidirectionally with `[editor] what_key_delay_ms`. |
| `sequence_timeout_ms` | `integer` | `2000` | Time in milliseconds (`100..60000`) before an unfinished key sequence cancels automatically (ignored when `allow_infinite_timeout = true`). |
| `allow_infinite_timeout` | `boolean` | `false` | Keeps an active key sequence open indefinitely until completed or cancelled with `Esc` / `Ctrl+G`. |
| `show_category_indicators` | `boolean` | `true` | Displays folder indicators and `+` prefixes on nested category entries in the popup. |
| `show_action_descriptions` | `boolean` | `true` | Shows one-line action descriptions beside action labels inside the popup. |
| `show_current_key_sequence` | `boolean` | `true` | Shows the active pressed keycap badge in the popup header. |
| `show_breadcrumbs` | `boolean` | `true` | Shows the semantic category breadcrumb trail (for example `Main Leader -> +Debug`) in the popup header. |
| `sort_alphabetically` | `boolean` | `true` | Sorts follow-up keys alphabetically inside the popup. |
| `case_sensitive_keybindings` | `boolean` | `true` | Distinguishes lowercase and uppercase letters (`g` vs `Shift+G`) during sequence matching. |
| `allow_modifier_only_leaders` | `boolean` | `true` | Allows modifier-only leaders (such as `Ctrl+Alt`) triggered on clean key release when no other key was pressed while held. |
| `allow_multiple_leaders` | `boolean` | `true` | Allows more than one top-level leader entry in the hierarchy. |
| `cancel_on_focus_loss` | `boolean` | `true` | Automatically cancels active sequences and dismisses the popup when the window loses focus. |
| `conflict_detection` | `boolean` | `true` | Checks new, edited, and dragged bindings against existing Which-Key and flat shortcut assignments. |
| `allow_context_specific_bindings` | `boolean` | `true` | Allows the same key sequence in non-overlapping contexts (such as `Editor Emacs`, `Editor Org`, `Editor Normal`, `Debugger`, `Disassembly`, or `Terminal`). |
| `invalid_key_policy` | `string` | `"cancel"` | Behavior when an unbound key is pressed mid-sequence: `"cancel"` (dismiss sequence) or `"ignore"` (stay at current prefix). |
| `ambiguous_prefix_policy` | `string` | `"convert_to_category"` | Default resolution when an executable action collides with a longer prefix: `"convert_to_category"`, `"execute_on_timeout"`, `"execute_on_enter"`, `"replace_existing"`, or `"cancel_registration"`. |

### `[treesitter]` & `[treesitter.languages.<id>]` *(master / Next Release)*

Controls GridLock's syntax engine policy and optional `<tree_sitter/api.h>` runtime (`ConfigManagerTreeSitter.cpp`, `TreeSitterService.cpp`). When compiled with `GRIDLOCK_HAS_TREESITTER=0` (default Bazel build), GridLock honestly reports `BuiltInLexer` (or `Plain`) and uses its built-in lexical highlighter unless `on_missing_grammar = "plain"`. When compiled with `GRIDLOCK_HAS_TREESITTER=1`, grammar `.so` libraries are resolved from `grammar_path` / `grammar_dirs` and refused automatically if they reside inside an untrusted workspace.

| Table & Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `[treesitter] enabled` | `boolean` | `true` | Master toggle for Tree-sitter parsing/AST features. |
| `[treesitter] highlight` | `boolean` | `true` | Master toggle for syntax highlighting. |
| `[treesitter] injections` | `boolean` | `true` | Enables embedded language injections where supported. |
| `[treesitter] folds` | `boolean` | `true` | Enables AST/preprocessor fold extraction. |
| `[treesitter] indents` | `boolean` | `true` | Enables AST-guided indentation where supported. |
| `[treesitter] max_file_size_kb` | `integer` | `2048` | File-size cap in KiB (`1..1048576`) above which Tree-sitter parsing/folds downgrade according to `on_missing_grammar`. |
| `[treesitter] on_missing_grammar` | `string` | `"fallback"` | Policy when a grammar is absent or file exceeds `max_file_size_kb`: `"fallback"` (`BuiltInLexer`) or `"plain"` (unhighlighted text). |
| `[treesitter] prefer_lsp_semantic` | `boolean` | `true` | When `true`, LSP semantic tokens override base syntax spans on overlapping ranges. |
| `[treesitter] grammar_dirs` | `array<string>` | `[]` | Extra directories searched for `libtree-sitter-<lang>.so` and `queries/<lang>/highlights.scm`. |
| `[treesitter.languages.<id>] enabled`, `highlight`, `injections`, `folds`, `indents` | `boolean` | *(inherits global)* | Per-language overrides for built-in IDs (`c`, `cpp`, `fortran`, `lua`, `assembly`, `markdown`, `odin`, `zig`, `rust`) or custom language IDs. |
| `[treesitter.languages.<id>] extensions` | `array<string>` | *(per-language default)* | File extension list mapped to `<id>` (for example `[".odin"]`, `[".zig", ".zon"]`, `[".rs"]`). |
| `[treesitter.languages.<id>] grammar_path`, `query_dir` | `string` | `""` | Explicit grammar shared-library path and `highlights.scm` query directory (refused when inside an untrusted workspace). |

### Global `[appearance]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `memory_map_color_scheme` | `string` | `"Distinct"` | Memory Profiler treemap palette: `"Distinct"`, `"Viridis"`, `"Plasma"`, `"Ocean"`, or `"HighContrast"` (Okabe-Ito colorblind-safe). |
| `reduced_motion` | `boolean` | `false` | Disables editor caret blink (`cursorFlashTime = 0`) and smooth animations across open `EditorViewport` instances. |

### `[theme.source]` & `[theme.assembly]`

Legacy/custom base color tokens seeded on first launch (`ConfigManagerToml.cpp`):

| Section & Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `[theme.source] background` | `string` | `"#1e1e1e"` | Source editor fallback background color hex. |
| `[theme.source] text` | `string` | `"#f0f0f0"` | Source editor fallback foreground text hex. |
| `[theme.source] active_line` | `string` | `"#505000"` | Source editor fallback active execution line hex. |
| `[theme.assembly] opcode` | `string` | `"#00ff7f"` | Assembly opcode fallback highlight hex. |
| `[theme.assembly] register` | `string` | `"#ff7f50"` | Assembly register fallback highlight hex. |
| `[theme.assembly] address` | `string` | `"#555555"` | Assembly address gutter fallback hex. |

### Global `[ui]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `preferred_monitor` | `string` | `""` | Optional monitor connector/name hint for initial window placement (empty = compositor default). |
| `open_unfocused` | `boolean` | `false` | Request opening without stealing window focus on supported window managers. |
| `show_menubar_window_controls` | `boolean` | `false` | Shows minimize/maximize/close window controls inside the menu bar (useful on frameless tiling compositors). |
| `search_popup_size` | `string` | `"large"` | Search Everywhere (`Ctrl+P` / `Double Shift`) dialog preset: `"small"`, `"medium"`, `"large"`, or `"xlarge"` (accepts aliases `"s"`, `"m"`, `"l"`, `"x-large"`, `"xl"`). |
| `toolbar_layout` | `array<string>` | *(20-item default below)* | Ordered list of `#MainToolbar` control tokens. Built-in tokens: `"target_selector"`, `"config_menu"`, `"rank_spin"`, `"build"`, `"run"`, `"continue"`, `"pause"`, `"stop"`, `"step_over"`, `"step_into"`, `"step_out"`, `"run_to_cursor"`, `"record"`, `"address_nav"`, `"search_everywhere"`, `"perspectives"`, `"open_workspace"`, plus layout tokens `"separator"`, `"spacer"`, `"flex_spacer"`, and plugin tokens (`"pluginCmd_..."`, `"pluginMenuAct_..."`, `"plugin:..."`). |

### `[toolbar]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `show_execution_button_labels` | `boolean` | `false` | When `false`, keeps the compact `Cont` + icon-only execution/stepping toolbar default. When `true`, expands `Cont` to `Continue` and displays action names beside icons on `Pause`, `Stop`, `Step Over`, `Step Into`, `Step Out`, and `Run to Cursor`. |
| `execution_button_size` | `string` | `"standard"` | Button size preset scoped to the Execution & Stepping toolbar cluster: `"compact"` (`14px` icons), `"standard"` (`18px` icons), or `"large"` (`22px` icons). |

### `[terminal]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `shell_path` | `string` | `$SHELL` or `"/bin/bash"` | Shell executable launched inside the embedded Terminal dock. |
| `font_family` | `string` | `"FiraCode Nerd Font"` | Monospace font family used by the embedded Terminal (`qtermwidget6` or fallback console). |
| `font_size` | `integer` | `12` | Terminal font point size (`>= 1`). |

### Global `[build]`, `[debug]`, & `[docs]`

| Section & Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `[build] colorize_raw_log` | `boolean` | `true` | Renders ANSI color sequences in the Build **Raw Log** using contrast-safe theme tokens (when `false`, strips ANSI sequences cleanly and renders monochrome text). |
| `[build] colorize_diagnostics_table` | `boolean` | `true` | Applies theme-aware severity tinting to rows in the Build diagnostics table. |
| `[debug] colorize_gdb_output` | `boolean` | `true` | Renders ANSI and semantic GDB output colors in the **GDB Console** using contrast-checked theme tokens. |
| `[docs] manual_provider` | `string` | `"man"` | Preferred command-manual source in **Reference Manual**: `"man"`, `"tldr_fallback_man"`, or `"tldr_only"`. |
| `[docs] tldr_executable` | `string` | `""` | Optional path to a custom `tldr` CLI binary (empty = auto-detect on `PATH`). |
| `[docs] tldr_cache_dir` | `string` | `""` | Optional local `tldr` pages cache folder (empty = auto-detect standard XDG/client caches). |

### Global `[workspace]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `show_hidden_files` | `boolean` | `false` | Controls whether dotfiles/hidden directories appear in **Project / Files**. |
| `open_project_mode` | `string` | `"ask"` | Behavior when opening a different project while a workspace is already open: `"ask"`, `"this_window"`, or `"new_window"`. |

### Runtime State (`$XDG_STATE_HOME/gridlock/state.toml`) & `[session]`

On `master`, mutable runtime state (`recent_sessions`, `window_state_base64`, and per-profile dock layouts) is persisted in `<state-dir>/state.toml` instead of cluttering `config.toml`:

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `recent_sessions` | `array<string>` | `[]` | Most-recently-used workspace directories and session `.toml` files (deduplicated, newest first, capped at 10 entries). |
| `[layout_profile_states]` | `table<string, string>` | `{}` | Maps each saved custom layout profile ID to its base64-encoded Qt dock/window state captured when saving or updating profiles in **Preferences -> Docks & Panels**. |

### `[keybindings]`

Map of `<action_id> = "<portable_shortcut>"` entries parsed via `QKeySequence::fromString(..., QKeySequence::PortableText)`. Empty string `""` unbinds the action.

### `[plugins]`, `[plugins.workspaces."<path>"]` & `[plugins.trusted_workspace_binaries]`

| Table & Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `[plugins] disabled_ids` | `array<string>` | `[]` | Plugin IDs disabled globally across all workspaces. |
| `[plugins] trusted_workspaces` | `array<string>` | `[]` | Canonical workspace root directories approved for workspace-local Lua scripts, `make` introspection, and Tree-sitter grammar loading. |
| `[plugins.workspaces."<canonical_ws_path>"] workspace_disabled_ids` | `array<string>` | `[]` | Plugin IDs disabled only inside the specified canonical workspace directory. |
| `[plugins.trusted_workspace_binaries] "<canonical_plugin_path>"` | `string` | *(none)* | Lowercase hex SHA-256 digest approving execution of a workspace-local plugin binary or Lua script (`.gridlock/init.lua` or `.gridlock/plugins/*`). Untrusted by default if absent or digest mismatches. |

### Complete Annotated `config.toml` Example

```toml
schema_version = 1

[global]
clangd_path = "clangd"
dap_adapter_path = "lldb-dap"
gdb_path = "gdb"
mpi_launch_args = "--oversubscribe"

[debugger]
default_ranks = 4
gdb_path = "gdb"
auto_focus_stopped_rank = true

[editor]
vim_mode = false
inline_variable_values = true
gutter_min_width_px = 28
gutter_max_width_px = 72

[editing]
rainbow_brackets = true
data_doc_highlighting = true

[treesitter]
enabled = true
highlight = true
injections = true
folds = true
indents = true
max_file_size_kb = 2048
on_missing_grammar = "fallback"
prefer_lsp_semantic = true
grammar_dirs = []

[treesitter.languages.odin]
enabled = true
highlight = true
extensions = [".odin"]

[appearance]
memory_map_color_scheme = "Distinct"
reduced_motion = false

[theme.source]
background = "#1e1e1e"
text = "#f0f0f0"
active_line = "#505000"

[theme.assembly]
opcode = "#00ff7f"
register = "#ff7f50"
address = "#555555"

[ui]
preferred_monitor = ""
open_unfocused = false
show_menubar_window_controls = false
search_popup_size = "large"
toolbar_layout = [
  "target_selector", "config_menu", "rank_spin", "separator",
  "build", "run", "separator",
  "continue", "pause", "stop", "separator",
  "step_over", "step_into", "step_out", "run_to_cursor", "record",
  "flex_spacer", "address_nav", "search_everywhere", "perspectives"
]

[toolbar]
show_execution_button_labels = false
execution_button_size = "standard"

[terminal]
shell_path = "/bin/bash"
font_family = "FiraCode Nerd Font"
font_size = 12

[workspace]
show_hidden_files = false

[session]
recent_sessions = [
  "/home/dev/projects/wave_solver"
]

[keybindings]
"debug.continue" = "F5"
"debug.step_over" = "F10"
"debug.step_into" = "F11"
"view.search_everywhere" = "Ctrl+P"

[plugins]
disabled_ids = []

[plugins.workspaces."/home/dev/projects/wave_solver"]
workspace_disabled_ids = ["experimental-profiler"]

[plugins.trusted_workspace_binaries]
"/home/dev/projects/wave_solver/.gridlock/init.lua" = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
```

---

## 3. Project Settings & Launch Profiles (`<workspace>/.gridlock/settings.toml`)

Stores per-project build/launch settings (`ConfigManagerWorkspace.cpp`) and multiple named `[[launch_config]]` presets (`LaunchConfigManager.cpp`). Unknown top-level tables are preserved when saving.

### `[project]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `projectName` | `string` | `""` | Optional display name for the workspace project. |
| `targetBinary` | `string` | `""` | Path to the primary compiled executable (or tutorial source) for this workspace. |
| `programArguments` | `string` | `""` | CLI arguments passed to `targetBinary` (mirrored in `targetArguments`). |
| `targetArguments` | `string` | `""` | Preferred mirror of `programArguments` used by the launch UI. |
| `environmentVariables` | `string` | `""` | Newline-separated `KEY=VALUE` environment overrides passed to target processes. |
| `workingDirectory` | `string` | `""` | Working directory for the inferior process (empty = workspace root). |
| `customGdbPath` | `string` | `"gdb"` | Workspace-specific GDB executable override (for example `aarch64-linux-gnu-gdb` or `cuda-gdb`). |
| `mpiRanks` | `integer` | `debugger.default_ranks` (`2`) | Workspace MPI rank count override (`>= 1`). |
| `mpiArgs` | `string` | `global.mpi_launch_args` | Workspace-specific extra flags for `mpirun` / `mpiexec`. |
| `enablePmpiQueueSidecar` | `boolean` | `false` | When `true`, preloads `libgridlock_pmpi.so` via `LD_PRELOAD` for POSIX shared-memory MPI message-queue & `MPI_Request` inspection. |
| `build_profile` | `string` | `"Debug"` | Active build profile: `"Debug"`, `"Release"`, `"RelWithDebInfo"`, or `"Sanitizers"`. |
| `build_directory` | `string` | `""` | Custom build directory override (relative to workspace or absolute; empty = auto-detected). |
| `activeLaunchConfigId` | `string` | `"default"` | `id` of the currently selected `[[launch_config]]` entry. |

### `[project.target_args]`

Map of `"<canonical_target_binary_path>" = "<cli_arguments>"`. Strictly scopes CLI flags to each executable so arguments for one binary never leak onto another target in the same repository.

### `[[launch_config]]`

Array-of-tables managed by `LaunchConfigManager` (**Config -> Manage Launch Configurations...**). If absent, GridLock synthesizes a `"default"` entry from `[project]`.

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `id` | `string` | Sanitized from `name` | Stable lowercase identifier (`[a-z0-9_-]+`). |
| `name` | `string` | `"Default Target"` | Display label in the toolbar launch-config selector. |
| `targetBinary` | `string` | `""` | Executable path for this launch profile. |
| `programArgs` | `string` | `""` | Inferior CLI arguments for this profile. |
| `workingDirectory` | `string` | Workspace root | Working directory for this profile. |
| `mpiRanks` | `integer` | `1` | MPI rank count (`>= 1`). |
| `mpiArgs` | `string` | `""` | Extra MPI launcher arguments (`--bind-to core`, `--oversubscribe`, etc.). |
| `enablePmpiQueueSidecar` | `boolean` | `false` | Enables the `libgridlock_pmpi.so` queue/request sidecar for this profile. |
| `buildProfile` | `string` | `"Debug"` | Build profile associated with this launch configuration (`"Debug"`, `"Release"`, `"RelWithDebInfo"`, `"Sanitizers"`). |
| `env` *(subtable)* | `table<string, string>` | `{}` | Key-value environment variables injected into the inferior (`[launch_config.env]`). Legacy newline-delimited `environmentVariables` string is also accepted on read. |

### `[editor]` *(Optional Workspace Override)*

GridLock also checks `<workspace>/.gridlock.toml` first and `<workspace>/.gridlock/settings.toml` second for `[editor] vim_mode = true|false`, allowing repositories to standardize modal editing per project.

### Complete Annotated `.gridlock/settings.toml` Example

```toml
[project]
projectName = "WaveSolver3D"
targetBinary = "builddir/wave_solver"
programArguments = "--grid 128 --steps 50"
targetArguments = "--grid 128 --steps 50"
environmentVariables = "OMP_NUM_THREADS=2\nOMP_WAIT_POLICY=PASSIVE"
workingDirectory = ""
customGdbPath = "gdb"
mpiRanks = 4
mpiArgs = "--oversubscribe"
enablePmpiQueueSidecar = true
build_profile = "Debug"
build_directory = "builddir"
activeLaunchConfigId = "mpi_4_debug"

[project.target_args]
"/home/dev/projects/wave_solver/builddir/wave_solver" = "--grid 128 --steps 50"
"/home/dev/projects/wave_solver/builddir/unit_stencil" = "--verbose"

[editor]
vim_mode = false

[[launch_config]]
id = "mpi_4_debug"
name = "MPI 4-Rank Debug"
targetBinary = "builddir/wave_solver"
programArgs = "--grid 128 --steps 50"
workingDirectory = ""
mpiRanks = 4
mpiArgs = "--oversubscribe"
enablePmpiQueueSidecar = true
buildProfile = "Debug"
[launch_config.env]
OMP_NUM_THREADS = "2"
OMP_WAIT_POLICY = "PASSIVE"

[[launch_config]]
id = "single_rank_asan"
name = "Single-Rank ASan Check"
targetBinary = "builddir-asan/wave_solver"
programArgs = "--grid 32 --steps 5"
workingDirectory = ""
mpiRanks = 1
mpiArgs = ""
enablePmpiQueueSidecar = false
buildProfile = "Sanitizers"
[launch_config.env]
ASAN_OPTIONS = "detect_leaks=0"
```

---

## 4. Workspace State (`<workspace>/.gridlock/workspace.toml`)

Persists active debugging state, breakpoints, watches, DWARF source-path remapping, and workspace-scoped visual/debugger overrides (`ConfigManagerWorkspace.cpp`, `ConfigManagerToml.cpp`, `SessionManager.cpp`).

### Workspace `[workspace]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `watchExpressions` | `array<string>` | `[]` | Persisted Differential Variable Grid / Watch expressions saved by `ConfigManager::saveProjectSettings()`. |
| `watched_variables` | `array<string>` | `[]` | Watched variable expressions saved by `SessionManager::saveSession()`. |
| `active_breakpoints` | `array<string>` | `[]` | Legacy compact `"<file>:<line>"` breakpoint strings saved alongside rich metadata. |
| `selected_ranks` | `array<integer>` | `[0]` | Focused/selected zero-based MPI rank IDs. |
| `pinned_graph_roots` | `array<string>` | `[]` | Pinned root expressions restored in `PointerGraphDialog`. |
| `working_directory` | `string` | *(omitted if empty)* | Session working directory override. |
| `target_binary` | `string` | *(omitted if empty)* | Session target executable path. |
| `rank_count` | `integer` | *(omitted if unset)* | Session MPI rank count (`1..4096`). |

### `[breakpoints."<target>"]`

Per-target map of canonical absolute (or workspace-relative) source file paths to arrays of 1-based line numbers. When the target key is empty or has no entry, GridLock falls back to `[breakpoints.""]`.

### `[[breakpoint_configs."<target>"]]`

Extended per-target breakpoint metadata array (falls back to `""` target key when empty):

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `file` | `string` | `""` | Source file path (empty for symbolic function breakpoints). |
| `line` | `integer` | `0` | 1-based line number (`0` for symbolic breakpoints). |
| `rank` | `integer` | `-1` | Target zero-based MPI rank (`-1` = all ranks). |
| `cond` | `string` | `""` | Boolean C/C++/Fortran condition expression. |
| `ignore` | `integer` | `0` | Number of hits to ignore before triggering (`>= 0`). |
| `log` | `string` | `""` | Formatted trace message template for logpoints (`{expr}` interpolation). |
| `enabled` | `boolean` | `true` | Active (`true`) or disabled (`false`). |
| `is_logpoint` | `boolean` | `!log.empty()` | Marks a non-stopping logpoint/tracepoint. |
| `auto_continue` | `boolean` | `is_logpoint` | Automatically resumes (`-exec-continue`) after logging. |
| `symbol` | `string` | `""` | Function or mangled symbol name for symbolic breakpoints. |
| `pending` | `boolean` | `true` | Enables GDB `-f` pending shared-library resolution for symbolic breakpoints. |

### `[event_points]`

Maps each `"<target_executable>"` (or `"default"`) to a UTF-8 JSON string containing the serialized `EventPointRegistry` schema (`schema_version = 1`), preserving breakpoints, watchpoints, catchpoints, tracepoints, MPI events, paired timepoints (`TM-*`), and action pipelines across restarts. For human-editable TOML event-point presets, see Section 6.

### Workspace `[appearance]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `theme_id` | `string` | `"gridlock_slate"` | Workspace theme identifier (`21` selectable catalog palettes: `14` dark, `7` light including `"high_contrast_dark"` and `"high_contrast_light"`, plus `7` hidden/alias built-ins for `28` total). Legacy `[theme] name` is also read as fallback. |

### `[debugger]` & `[debugger.source_map]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `engine` | `string` | `"gdb"` | Local debugger backend engine: `"gdb"`, `"lldb-dap"`, `"cuda-gdb"`, or `"rocgdb"`. |
| `show_decompiler_with_source` | `boolean` | `false` | Keeps the Pseudo-C (Heuristic) pane visible alongside `SourceCodeView` when DWARF source is present. |
| `default_disassembly_mode` | `string` | `"cfg"` | Default `DisassemblyView` mode: `"cfg"`, `"linear"`, or `"split"`. |
| `[debugger.source_map]` | `table<string, string>` | `{}` | Ordered `"<build_prefix>" = "<local_prefix>"` DWARF path-substitution rules applied when opening files in the editor and broadcast to every GDB rank via `-gdb-set substitute-path`. |

### Workspace `[ui]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `telemetry_display_format` | `string` | `"gb"` | Status-bar memory/CPU readout format: `"gb"`, `"percent"`, or `"both"`. |

### Workspace `[build.generic]` *(Opt-In Custom Script Runner, Trusted Workspaces Only)*

Allows teams using custom or unsupported build wrappers to run argv-only build commands without shell interpolation. Ignored automatically until the workspace is explicitly trusted:

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `program` | `string` | `""` | Executable path or program name invoked directly via argv (never via `/bin/sh -c`). |
| `working_dir` | `string` | `""` | Optional working directory relative to the workspace root. |
| `build_args` | `array<string>` | `[]` | Argument list passed for **Build Target** (`Ctrl+B`). |
| `configure_args` | `array<string>` | `[]` | Optional argument list passed for **Reconfigure Build Directory**. |
| `test_args` | `array<string>` | `[]` | Optional argument list passed for running tests. |
| `clean_args` | `array<string>` | `[]` | Optional argument list passed for **Clean Target**. |
| `output_dirs` | `array<string>` | `[]` | Optional workspace-relative directories scanned for built executables. |

### Complete Annotated `.gridlock/workspace.toml` Example

```toml
[appearance]
theme_id = "gridlock_slate"

[debugger]
engine = "gdb"
default_disassembly_mode = "cfg"
show_decompiler_with_source = false

[debugger.source_map]
"/scratch/spack-stage/wave_solver" = "/home/dev/projects/wave_solver"

[ui]
telemetry_display_format = "both"

[workspace]
watchExpressions = ["residual", "halo_buf[0]", "rank"]
watched_variables = ["residual", "halo_buf[0]", "rank"]
active_breakpoints = ["/home/dev/projects/wave_solver/src/solver.cpp:142"]
selected_ranks = [0]
pinned_graph_roots = ["mesh_root"]
target_binary = "/home/dev/projects/wave_solver/builddir/wave_solver"
rank_count = 4

[breakpoints."/home/dev/projects/wave_solver/builddir/wave_solver"]
"/home/dev/projects/wave_solver/src/solver.cpp" = [142, 188]

[[breakpoint_configs."/home/dev/projects/wave_solver/builddir/wave_solver"]]
file = "/home/dev/projects/wave_solver/src/solver.cpp"
line = 142
rank = 2
cond = "iter > 10"
ignore = 0
log = ""
enabled = true

[[breakpoint_configs."/home/dev/projects/wave_solver/builddir/wave_solver"]]
file = "/home/dev/projects/wave_solver/src/solver.cpp"
line = 188
rank = -1
cond = ""
ignore = 0
log = "iter={iter} residual={residual}"
enabled = true
is_logpoint = true
auto_continue = true
```

---

## 5. Named Session Snapshots (`<workspace>/.gridlock/sessions/<name>.toml`)

Saved via **File -> Session Snapshots -> Save Named Snapshot...** and restored via **File -> Session Snapshots** or `gridlock --session <name>` (`SessionManager.cpp`). Snapshot names must match `^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$` (path separators and `..` are rejected).

A session file requires a `[workspace]` table (using the keys in Section 4) and optionally includes `[[session_breakpoints]]` and `[environment]`:

### `[[session_breakpoints]]`

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `file` | `string` | `""` | Source file path (required unless `address` is provided). |
| `line` | `integer` | `0` | 1-based line number. |
| `address` | `string` | `""` | Optional hex instruction address (`"0x401120"`). |
| `enabled` | `boolean` | `true` | Enabled state. |
| `condition` | `string` | `""` | Optional boolean stop condition. |
| `ignore_count` | `integer` | `0` | Number of hits to skip (`>= 0`). |
| `rank_filter` | `array<integer>` | `[]` | Non-negative MPI ranks where this breakpoint applies (empty = all ranks). |
| `log_message` | `string` | `""` | Optional logpoint format template. |

### `[environment]`

Key-value map of target environment variables (`VAR = "value"`) restored with the snapshot.

```toml
[workspace]
watched_variables = ["residual", "ghost_left[0]"]
active_breakpoints = ["/home/dev/projects/wave_solver/src/halo.cpp:64"]
selected_ranks = [3]
pinned_graph_roots = ["domain_grid"]
working_directory = "/home/dev/projects/wave_solver"
target_binary = "/home/dev/projects/wave_solver/builddir/wave_solver"
rank_count = 8

[[session_breakpoints]]
file = "/home/dev/projects/wave_solver/src/halo.cpp"
line = 64
enabled = true
condition = "step == 25"
ignore_count = 0
rank_filter = [3]

[environment]
OMP_NUM_THREADS = "2"
UCX_TLS = "sm,self"
```

---

## 6. EventPoint Preset TOML (`EventPointRegistry::exportToToml` / `importFromToml`)

Exported and imported from the **Execution Control Center** (`Ctrl+Shift+B`) to share breakpoints, watchpoints, catchpoints, tracepoints, MPI event points, paired latency timepoints (`TM-*`), and composable action pipelines (`src/core/execution_control/EventPointSerializer.cpp`).

### Top-Level Fields

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `schema_version` | `integer` | `1` | Must be `1` (validated on import). |
| `preset_name` | `string` | `""` | Human-readable preset title. |
| `event_points` | `array<table>` | *(required)* | Array of `[[event_points]]` records. |

### `[[event_points]]` Fields

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `id` | `integer` | `0` | Unique non-negative event-point ID (remapped cleanly on merge imports). |
| `display_code` | `string` | `""` | Display badge (`"BP-001"`, `"SB-001"`, `"WP-001"`, `"CP-001"`, `"TP-001"`, `"ME-001"`, `"TM-001"`). |
| `type` | `string` | `"source_breakpoint"` | One of `"source_breakpoint"`, `"symbolic_breakpoint"`, `"watchpoint"`, `"catchpoint"`, `"tracepoint"`, `"mpi_event"`, `"timepoint"`. |
| `group` | `string` | `""` | Optional organizational group label. |
| `target` | `string` | `""` | Human-readable target summary. |
| `file`, `line` | `string`, `integer` | `""`, `0` | Source file path and 1-based line (`source_breakpoint`, `tracepoint`, `timepoint` start). |
| `symbol`, `pending` | `string`, `boolean` | `""`, `true` | Function symbol and `-f` pending flag (`symbolic_breakpoint`). |
| `watch_expr`, `watch_access` | `string`, `integer` | `""`, `0` | Watched expression and mode: `0` = Write, `1` = Read, `2` = ReadWrite. |
| `catch_kind`, `catch_filter` | `integer`, `string` | `0`, `""` | Catchpoint kind (`0` = CppThrow, `1` = CppRethrow, `2` = CppCatch, `3` = Syscall, `4` = Fork, `5` = Exec, `6` = LoadLib, `7` = UnloadLib) and regex/syscall filter. |
| `mpi_kind`, `mpi_filter` | `integer`, `string` | `0`, `""` | MPI event kind (`0` = CollectiveCall, `1` = PointToPointCall, `2` = CollectiveMismatch, `3` = RequestLeak, `4` = RankDivergence, `5` = FinalizeReached) and symbol filter. |
| `end_target`, `end_file`, `end_line`, `end_symbol` | `string`, `string`, `integer`, `string` | `""`, `""`, `0`, `""` | End-probe coordinates for paired `timepoint` (`TM-*`) entries. |
| `start_scope_spec`, `end_scope_spec` | `string`, `string` | `"All Ranks"` | Compact scope specs (`"All Ranks"`, `"0-7"`, `"0,2,5"`, `"R0:T2"`) for paired `timepoint` start/end probes. |
| `show_inline_lens` | `boolean` | `true` | Displays inline latency lens on `timepoint` endpoints. |
| `enabled` | `boolean` | `true` | Active (`true`) or disabled (`false`). |
| `condition` | `string` | `""` | Boolean trigger predicate expression. |
| `scope_kind` | `integer` | `0` | `0` = AllRanks, `1` = RankRange, `2` = RankList, `3` = CurrentThread. |
| `range_start`, `range_end` | `integer`, `integer` | `0`, `0` | Inclusive rank interval when `scope_kind = 1`. |
| `ranks` | `array<integer>` | `[]` | Explicit non-negative rank list when `scope_kind = 2`. |
| `target_rank`, `target_thread` | `integer`, `integer` | `0`, `1` | Target rank and 1-based thread ID when `scope_kind = 3`. |
| `hit_policy`, `hit_threshold` | `integer`, `integer` | `0`, `1` | Hit policy (`0` = Always, `1` = EveryNthHit, `2` = AfterNthHit, `3` = Once) and threshold `N`. |
| `suspend_scope` | `integer` | `0` | `0` = AllRanks, `1` = TriggeringRank, `2` = CommunicatorRanks, `3` = CurrentThread. |
| `depends_on_id` | `integer` | `0` | Optional upstream event-point ID for chained activation (`0` = none). |
| `actions` | `array<table>` | `[]` | Ordered action pipeline steps (see below). |

### `actions` Entry Fields

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `kind` | `integer` | `0` | `0` = Suspend, `1` = LogMessage, `2` = CaptureStack, `3` = CreateCheckpoint, `4` = CaptureMemory, `5` = ExecuteLua, `6` = RunDebuggerCommands, `7` = EnableEventPoint, `8` = DisableEventPoint, `9` = NotifyUser. |
| `payload` | `string` | `""` | Log template, memory address/expression, checkpoint note, notification text, or inline Lua snippet. |
| `commands` | `array<string>` | `[]` | Raw debugger commands for `kind = 6` (`RunDebuggerCommands`). |
| `target_id` | `integer` | `0` | Target event-point ID for `kind = 7` / `8` (`EnableEventPoint` / `DisableEventPoint`). |
| `capture_bytes` | `integer` | `256` | Byte count to capture for `kind = 4` (`CaptureMemory`). |
| `suspend_scope` | `integer` | `0` | Halt scope for `kind = 0` (`Suspend`). |
| `lua_mode` | `integer` | `0` | For `kind = 5` (`ExecuteLua`): `0` = ScriptFile, `1` = InlineSnippet. |
| `lua_script_path` | `string` | `""` | Path to `.lua` file when `kind = 5` and `lua_mode = 0`. |
| `lua_args` | `array<table\|string>` | `[]` | Variable/expression bindings for `ExecuteLua`. Export emits `{ name = "...", expression = "..." }` inline tables; import also accepts shorthand strings parsed via `LuaArgSpec::parseArgList` (empty `expression` entries are skipped). |

#### Complete `ExecuteLua` `lua_args` Action Example

```toml
[[event_points]]
id = 3
display_code = "TP-003"
type = "tracepoint"
group = "Diagnostics"
target = "src/halo.cpp:64"
file = "/home/dev/projects/wave_solver/src/halo.cpp"
line = 64
enabled = true
actions = [
  { kind = 5, lua_mode = 1, payload = "local step = ...; if args.residual > 1e-4 then print(ctx.rank, step, args.residual, args.u0) end", lua_script_path = "", lua_args = [
    { name = "residual", expression = "err" },
    { name = "u0", expression = "u[0]" },
    { name = "", expression = "iter" }
  ] }
]
```

### Annotated EventPoint Preset Example

```toml
schema_version = 1
preset_name = "Halo Drift & Latency Probe"

[[event_points]]
id = 1
display_code = "TP-001"
type = "tracepoint"
group = "Diagnostics"
target = "src/halo.cpp:64"
file = "/home/dev/projects/wave_solver/src/halo.cpp"
line = 64
enabled = true
condition = "iter % 10 == 0"
scope_kind = 1
range_start = 0
range_end = 3
hit_policy = 0
hit_threshold = 1
suspend_scope = 0
depends_on_id = 0
actions = [
  { kind = 1, payload = "rank={rank} iter={iter} norm={l2_norm}", commands = [], target_id = 0, capture_bytes = 256, suspend_scope = 0 }
]

[[event_points]]
id = 2
display_code = "TM-001"
type = "timepoint"
group = "Timepoints"
target = "All • halo.cpp:60 -> :92"
file = "/home/dev/projects/wave_solver/src/halo.cpp"
line = 60
end_file = "/home/dev/projects/wave_solver/src/halo.cpp"
end_line = 92
start_scope_spec = "All Ranks"
end_scope_spec = "All Ranks"
show_inline_lens = true
enabled = true
actions = []
```

---

## 7. Plugin Manifest (`plugins.toml`) & Lockfile (`plugins-lock.toml`)

Managed via **Edit -> Preferences -> Plugins** (`src/core/plugins/loader/PluginManifestParser.cpp`).

### `plugins.toml` (`~/.config/gridlock/plugins.toml` or `<workspace>/.gridlock/plugins.toml`)

Each `[[plugins]]` table declares one Git or raw Lua plugin:

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `repo` | `string` | *(required)* | Repository specifier: GitHub (`"owner/repo"` or `"github:owner/repo"`), GitLab (`"gitlab:group/repo"`), Codeberg (`"codeberg:user/repo"`), full `"https://..."` (including raw `.lua` files), `"git@host:path.git"`, or `"file:///abs/path"`. |
| `ref` | `string` | `""` | Optional branch name, tag, or 7–40 hex commit SHA. |
| `build` | `string` | `"auto"` | Build system: `"auto"`, `"meson"`, `"cmake"`, `"make"`, `"single"`, or `"lua"`. |
| `enabled` | `boolean` | `true` | Whether the plugin is active during manifest sync. |

```toml
# GridLock Declarative Plugin Manifest (plugins.toml)

[[plugins]]
repo = "github:bnorthern42/gridlock-mesh-probe"
ref = "main"
build = "auto"
enabled = true

[[plugins]]
repo = "gitlab:hpc-tools/mesh-overlay-lua"
ref = "v1.2.0"
build = "lua"
enabled = true
```

### `plugins-lock.toml` (`~/.config/gridlock/plugins-lock.toml`, auto-generated)

Auto-maintained by `PluginManifest::upsertLockEntry()`; do not hand-edit. Each `[[plugins]]` record pins exact provenance and integrity:

| Key | Type | Description |
| :--- | :--- | :--- |
| `repo` | `string` | Normalized canonical repository URL. |
| `scope` | `string` | `"global"` or `"workspace"`. |
| `ref` | `string` | Requested branch/tag/SHA (omitted when empty). |
| `commit_sha` | `string` | Resolved 40-character lowercase Git commit SHA. |
| `binary_name` | `string` | Installed plugin filename (for example `"libsparse_matrix_viz.so"` or `"<slug>/init.lua"`). |
| `binary_sha256` | `string` | Lowercase hex SHA-256 digest of the installed binary/script verified before skipping rebuilds. |

---

## 8. Related Guides

* [Remote Target (`remote.toml`) Guide](Remote-TOML-Guide) - Full `remote.toml` schema, annotated templates, and tutorials for SSH + `gdbserver`, Slurm clusters, Bastion `ProxyJump`/`ControlMaster`, and QEMU/OpenOCD/Spike.
* [Configuration and Customization](Configuration-and-Customization) - Preferences UI walkthrough, themes, toolbar customization, and keybindings.
* [Using Plugins in GridLock](Plugins) - Plugin installation, workspace SHA-256 trust approval, and hot-reload workflows.
* [Quickstart and Workflows](Quickstart-and-Workflows) - CLI flags (`--config-dir`, `--session`, `--remote`), local attach, and project scaffolding.
