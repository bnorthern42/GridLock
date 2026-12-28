# Preferences Reference (`Edit -> Preferences` / `Ctrl+,`)

GridLock organizes all global workstation, dock layout, editor, snippet, refactor, Git, debugger, MPI/HPC, terminal, docset/manual, and plugin settings across **16 pages** inside the **Preferences** dialog (`Edit -> Preferences` or `Ctrl+,`), plus an **`Open Config File...`** button in the dialog footer for direct raw-TOML editing with automatic reload on save. Every change previews live where supported, saves cleanly to `~/.config/gridlock/config.toml` (`schema_version = 1`), and can be canceled without side effects.

This page covers **visible UI controls** inside **Edit -> Preferences**. For task-based customization guides, see [Configuration and Customization](Configuration-and-Customization). For persisted TOML keys and defaults, see [TOML Configuration Reference](TOML-Configuration-Reference). For scripted Lua startup, see [Global `init.lua` Configuration](Init-Lua).

**All 16 Preferences Pages (Sidebar Order):** `Appearance`, `Appearance -> Toolbar`, `Docks & Panels`, `Editing`, `Snippets`, `Refactor`, `Git`, `Behavior`, `Keybindings`, `Keybindings -> Which-Key`, `Debugger`, `HPC / Cluster`, `HPC Integration`, `Terminal`, `Docsets` *(shown when Qt SQL docset indexing is compiled in)*, and `Plugins`.

---

## 1. Appearance

Configures the active color theme (`21` selectable catalog dark and light palettes, `14` dark and `7` light including High-Contrast Dark/Light, out of `28` total built-in theme descriptors, with staged Apply/OK committing, interactive **5-Swatch Color Pickers** for `Canvas`, `Header`, `Border`, `Accent`, and `Text` plus **Reset to Default**), Memory Map color palette (`Distinct`, `Viridis`, `Plasma`, `Ocean`, `HighContrast`), File Tree density (`Compact`, `Comfortable`, `Large`), colorful file icons, UI and code font families/sizes, **Output Colorization** (**Colorize Build Raw Log** with ANSI escape support, **Colorize Build Diagnostics Table**, and **Colorize GDB Output** using contrast-checked theme tokens), **Reduce Motion**, **Search Everywhere Popup Size** (`Small`, `Medium`, `Large`, `X-Large`), and **Window Chrome** (menu-bar window controls). Theme selections and custom swatch overrides defer global restyling until **Apply** or **OK**, lazily retheming hidden docks and unvisited tabs on first show.

### Interactive Palette Swatch Color Picker

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/theme_customizer_color_picker-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/theme_customizer_color_picker-light.png">
  <img alt="Preferences Appearance tab with interactive QColorDialog customizing the active theme Accent swatch" src="screenshots/theme_customizer_color_picker-dark.png">
</picture>

### Appearance (Top - Theme, Swatches & Typography)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_appearance_top-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_appearance_top-light.png">
  <img alt="Preferences Appearance tab top view showing theme picker, swatches, memory map scheme, and font selectors" src="screenshots/prefs_appearance_top-dark.png">
</picture>

### Appearance (Bottom - Accessibility, Search Popup Size & Window Chrome)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_appearance_bottom-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_appearance_bottom-light.png">
  <img alt="Preferences Appearance tab scrolled bottom view showing Reduce Motion, Search Everywhere popup size, and menu-bar window controls" src="screenshots/prefs_appearance_bottom-dark.png">
</picture>

---

## 2. Appearance -> Toolbar

Customizes the **Execution & Stepping Toolbar** presentation and the full ordered layout of `#MainToolbar`:

* **Show action names on Execution & Stepping buttons**: Toggles inline text labels beside icons for `Continue`, `Step Over`, `Step Into`, `Step Out`, `Pause`, `Stop`, and `Run to Cursor` (off by default to keep the compact `Cont` + icon-only stepping cluster).
* **Execution & Stepping button size**: Scales icon size (`14px` / `18px` / `22px`), button height, and horizontal padding across `Compact`, `Standard` *(default)*, and `Large`.
* **Dual-Pane Layout Editor**: Move controls between **Available Actions** and **Current Toolbar**, insert `24px` spacers, flex springs, or subtle visual separators, restore hidden controls, or click **Reset Default**.

### Toolbar (Top - Execution & Stepping Options and Dual-Pane Editor)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_toolbar_top-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_toolbar_top-light.png">
  <img alt="Preferences Appearance -> Toolbar top view showing Execution and Stepping action-name toggle, button size selector, and dual-pane layout editor" src="screenshots/prefs_toolbar_top-dark.png">
</picture>

### Toolbar (Bottom - Reset Default & Hidden Controls Picker)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_toolbar_bottom-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_toolbar_bottom-light.png">
  <img alt="Preferences Appearance -> Toolbar scrolled bottom view showing Reset Default and Hidden Controls selector" src="screenshots/prefs_toolbar_bottom-dark.png">
</picture>

---

## 3. Docks & Panels, Editing, Snippets, Refactor & Git

* **Docks & Panels:** Configures detachable pane layout profiles, default dock placements, and live profile previews. Creating, updating, or switching custom layout profiles saves dock and window geometry into `state.toml` (`[layout_profile_states]`) so layouts restore cleanly across sessions.
* **Editing:** Controls editor indentation (`Tab Width`, `Spaces` vs. `Tabs`), visible whitespace, word wrap, edge column guide, **Enable Code Minimap** (master toggle; disabling it hides the minimap everywhere and removes the minimap toggle from the **View** menu and editor right-click menu immediately) and **Minimap & Scrollbar** mode (**Show Both Minimap and Scrollbar** vs. **Minimap Replaces Scrollbar**, automatically restoring the vertical scrollbar whenever the minimap is hidden or disabled), **Rainbow Brackets**, **LSP Inlay Hints** (with automatic hiding in ZEN mode), **LSP Semantic Highlighting & Inactive `#if 0` Dimming**, **Format on Save** (trust-gated for `clang-format`, `fprettify`, `rustfmt`, `odinfmt`, `zig fmt`, or plugin formatters), config/doc syntax highlighting (`TOML`, `YAML`, `Markdown`, `Org`, `CSV`), inline variable value lenses when paused, **Sticky Scope Headers**, **Relative Line Numbers** (hybrid Vim-style numbering keeping the current absolute line visible while displaying distance for surrounding lines), opt-in **Vim** and **Emacs** modal editing, **Mouse-Resizable Dynamic Gutter** width bounds (`Min` / `Max` px, plus drag-to-resize on the right gutter edge with double-click reset), and **`[treesitter]` Syntax Engine** settings (`enabled`, `highlight`, `injections`, `folds`, `indents`, `prefer_lsp_semantic`, `max_file_size_kb`, `on_missing_grammar`, and per-language override rows).
* **Snippets:** Dedicated page managing global (`~/.config/gridlock/snippets.toml`), workspace (`.gridlock/snippets.toml`), and imported `snippets.d/snippets-<slug>.toml` templates across **Installed Snippets** and **Import Snippet Packs** (GitHub, GitLab, Codeberg, Gitea/Forgejo, custom Git, Gist, and Pastebin). See the full [Snippets & Multi-Forge Pack Importer Guide](Snippets).
* **Refactor:** Configures LSP completion preview drawer behavior and multi-language refactoring preferences.
* **Git:** Configures the Git executable path, VCS status-bar badge visibility, and local per-repo ignore patterns (`.git/info/exclude`), complementing the 8-tab Git dock (`Changes`, `Stashes`, `Graph`, `Reflog`, `Bisect`, `Branches`, `Worktrees`, `Notes`).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_editing-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_editing-light.png">
  <img alt="Preferences Editing tab showing indentation, rainbow brackets, inline variable values, sticky scroll, Vim mode, relative line numbers, and gutter width bounds" src="screenshots/prefs_editing-dark.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/editor-relative-gutter-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/editor-relative-gutter-light.png">
  <img alt="Source editor showing hybrid relative line numbers, breakpoints, active execution line, and widened mouse-resizable gutter" src="screenshots/editor-relative-gutter-dark.png">
</picture>

---

## 4. Behavior

Configures session startup and window behavior: **Open project in** (`Ask`, `This Window`, or `New Window`, synced with the **Do not ask again** checkbox on the project-switch prompt), **Restore Breakpoints** (`Always`, `Ask`, `Never`), **Confirm Quit**, **Focus on Stop**, **Auto-Focus Stopped MPI Rank**, VCS status-bar badge & git executable path, **Terminal Log Level** (`Off`, `Warnings & Errors`, `Info`, `Trace`), and the status-bar memory/CPU telemetry format (`GB / Total GB + CPU %`, `Percentage (%) Only`, or `Both`).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_behavior-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_behavior-light.png">
  <img alt="Preferences Behavior tab showing breakpoint restore policy, quit confirmation, focus on stop, and status bar telemetry format" src="screenshots/prefs_behavior-dark.png">
</picture>

---

## 5. Keybindings & Keybindings -> Which-Key

GridLock pairs a fast flat shortcut table (**Keybindings**) with a nested hierarchical key-sequence editor (**Keybindings -> Which-Key**). Both pages share the same underlying key-chord popup delay setting and save atomically when you click **Apply** or **OK** (clicking **Cancel** discards all staged edits).

### Keybindings (Flat Shortcut Table)

Categorized, searchable shortcut tree (with assigned shortcuts listed first in each category) covering every menu, editor, Org-mode, debugger, Git, refactor, navigation, and plugin command:

* **Search & Filter:** Filter by action name or shortcut text, or narrow with the **Show** dropdown (`All`, `Assigned`, `Modified`, `Conflicts`, `Unassigned`).
* **Press Key to Find...:** Click **Press Key to Find...** and press any key combination (or multi-key chord) to see every action currently bound to it, along with diagnostic key info and one-click **Jump to Action**, **Rebind**, or **Clear** buttons.
* **Rebind & Reset:** Double-click a row (or press **Enter**) to record a new shortcut with live conflict detection (**Replace Conflicting**, **Keep Both**, or **Save**). Right-click any row or use the contextual toolbar to **Clear**, **Reset**, **Reset Category**, or **Reset All...** (with confirmation). Action buttons stay disabled whenever no compatible row is selected.
* **Advanced Key Options:** Expand the collapsed **Advanced Key Options** drawer at the bottom to configure the **Vim `<leader>` Key** and **Key-Chord Popup Delay** (`0..10000 ms`; stays synced with **Which-Key -> Behavior & Defaults -> Popup delay**). See [Keyboard Shortcuts and Reference](Keyboard-Shortcuts-and-Reference).

### Keybindings -> Which-Key (Hierarchical Sequences & Live Popup)

Expand **Keybindings** in the Preferences sidebar and select **Which-Key** to manage leader keys, nested categories, arbitrary-depth key sequences, and popup behavior across two tabs:

* **Hierarchy Tab:**
  * Build and organize leader keys, nested categories, and executable actions (built-in commands, snippets, and installed plugin commands) to any depth (no 4-key limit).
  * **Create & Record Controls:** **Add Leader** (supports standard keys like `Space` as well as modifier-only leaders such as `Ctrl+Alt` that trigger on clean key release), **Add Category**, **Add Action**, and **Record Key Sequence** (automatically creates shared intermediate prefix categories when sequences share prefixes).
  * **Manage Controls:** **Edit**, **Remove**, **Duplicate**, **Reset to Defaults**, **Expand All**, **Collapse All**, **Import...**, and **Export...** (JSON backup/sharing; unknown plugin action IDs import safely as disabled items with warnings), plus drag-and-drop reorganization inside the tree.
  * **Conflict Handling:** Warns live on exact duplicates, overlapping prefix collisions, existing flat shortcuts, or disabled leader options. When an action collides with a longer sequence, choose how to resolve it: convert the existing action into a category and reassign, execute on timeout, execute with `Enter`, replace the existing binding, or cancel registration.
  * **Emacs Mode Protection:** Standard Emacs editing chords (`Ctrl+K`, `Ctrl+A`, and `Ctrl+Y`) continue working inside Emacs mode unless you intentionally add an explicit **`Editor Emacs`** binding override.
* **Behavior & Defaults Tab (15 Settings & Policies):**
  * **Timing & Activation:** **Enable Which-Key popup and sequence dispatcher** *(default: on)*, **Popup delay** *(default: `300 ms`, synced with Key-Chord Popup Delay)*, **Sequence timeout** *(default: `2000 ms`)*, and **Allow infinite timeout** *(default: off)*.
  * **Popup Display:** **Show category indicators (`+` prefix)** *(on)*, **Show action descriptions** *(on)*, **Show current key sequence** *(on)*, **Show breadcrumbs** *(on)*, and **Sort items alphabetically** *(on)*.
  * **Input, Leaders & Conflict Handling:** **Case-sensitive keybindings** *(on)*, **Allow modifier-only leaders** *(on)*, **Allow multiple leader keys** *(on)*, **Cancel active sequence on focus loss** *(on)*, **Enable keyboard conflict detection** *(on)*, **Allow context-specific bindings** *(on)*, **Invalid key policy** (`Cancel sequence` *(default)* or `Ignore key`), and **Ambiguous prefix policy** (defaults to `Convert existing action into category & reassign`).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_keybindings-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_keybindings-light.png">
  <img alt="Preferences Keybindings tab showing searchable action shortcut table and conflict-checked keybinding recorder" src="screenshots/prefs_keybindings-dark.png">
</picture>

---

## 6. Debugger

Configures the local debugger engine (`GNU GDB`, `LLVM LLDB-DAP`, `NVIDIA CUDA-GDB`, `AMD ROCm GDB`), default disassembly view (`Control Flow Graph`, `Linear Assembly List`, `Split CFG + Pseudo-C (Heuristic)`), executable paths (`clangd`, `lldb-dap`, `gdb`), MPI launcher family and extra flags, default rank count (`1..256`), floating-point exception trapping (`SIGFPE`), opt-in `.gdbinit` / Python pretty-printers, Pseudo-C (Heuristic) pane co-display (`Show Pseudo-C (Heuristic) pane when Source Editor is visible`), localhost MCP Server (`127.0.0.1` SSE), and DWARF **Source Path Mappings** (`-gdb-set substitute-path`).

### Debugger (Top - Engine, Tool Paths & MPI Launcher Settings)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_debugger_top-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_debugger_top-light.png">
  <img alt="Preferences Debugger tab top view showing engine selector, disassembly mode, tool paths, and MPI launcher configuration" src="screenshots/prefs_debugger_top-dark.png">
</picture>

### Debugger (Bottom - Safety Toggles & Source Path Mappings)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_debugger_bottom-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_debugger_bottom-light.png">
  <img alt="Preferences Debugger tab scrolled bottom view showing FPE trapping, gdbinit toggle, decompiler option, and DWARF Source Path Mappings table" src="screenshots/prefs_debugger_bottom-dark.png">
</picture>

---

## 7. HPC / Cluster

Specifies the default **MPI Hosts File** (`--hostfile`), multi-line **MPI Environment Variables** (`KEY=VALUE`), and **Strict Node Affinity** (`--map-by node`), with a quick link to **HPC Integration** for SSH, Slurm, and Spack setup.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_hpc_cluster-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_hpc_cluster-light.png">
  <img alt="Preferences HPC / Cluster tab showing MPI hosts file, environment variables, and strict node affinity options" src="screenshots/prefs_hpc_cluster-dark.png">
</picture>

---

## 8. HPC Integration

Configures remote cluster connectivity (**SSH Host**, **User**, **Key Path**), the 16-directive **SLURM Batch Configuration** form (`Load & Auto-Detect .sbatch Script...` and `Sync Fields -> Script Preview`), editable Slurm job template, and **Spack Install Path** (`/opt/spack`).

### HPC Integration (Top - Remote SSH & SLURM Directives)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_hpc_integration_top-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_hpc_integration_top-light.png">
  <img alt="Preferences HPC Integration tab top view showing SSH connection fields and auto-detected SLURM batch directives" src="screenshots/prefs_hpc_integration_top-dark.png">
</picture>

### HPC Integration (Bottom - Script Preview & Spack Path)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_hpc_integration_bottom-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_hpc_integration_bottom-light.png">
  <img alt="Preferences HPC Integration tab scrolled bottom view showing synchronized SLURM script preview and Spack install path" src="screenshots/prefs_hpc_integration_bottom-dark.png">
</picture>

---

## 9. Terminal

Sets the shell executable (`$SHELL` / `/bin/bash`), monospace font family, and font size (`6..72 pt`) for GridLock's embedded multi-tab PTY terminal.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_terminal-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_terminal-light.png">
  <img alt="Preferences Terminal tab showing shell executable path, font family, and font size settings" src="screenshots/prefs_terminal-dark.png">
</picture>

---

## 10. Docsets

Configures offline Dash/Zeal `.docset` lookup (**Auto-Detect Zeal Docsets** and workspace **Auto-Detect Needs**) alongside **Command Manuals (`man` / `tldr`)** preferences: choose **`man`**, **`tldr` (fallback to `man`)**, or **`tldr` only**, and optionally override the `tldr` executable or local `tldr` pages cache folder. See [Reference Manual and Package Manager Search](Reference-Manual-and-Package-Search).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_docsets-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_docsets-light.png">
  <img alt="Preferences Docsets tab showing offline docset directory picker and Zeal/workspace auto-detection controls" src="screenshots/prefs_docsets-dark.png">
</picture>

---

## 11. Plugins

Manages native C99 ABI v2.2 (`0x00020002u`) `.so` plugins and Lua/LuaJIT host plugins, `plugins.toml` / `plugins-lock.toml` synchronization (with SHA-256 checksum verification for global plugins), multi-forge installation, workspace `SHA-256` trust approval (new or recompiled binaries require explicit approval), and live **Hot-Reload Now**. See [Using Plugins in GridLock](Plugins).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_plugins-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_plugins-light.png">
  <img alt="Preferences Plugins tab showing installed native plugins, manifest sync controls, and live hot-reload actions" src="screenshots/prefs_plugins-dark.png">
</picture>
