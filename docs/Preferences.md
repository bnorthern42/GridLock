# Preferences Reference (`Edit -> Preferences` / `Ctrl+,`)

GridLock organizes all global workstation, dock layout, editor, snippet, refactor, Git, debugger, MPI/HPC, terminal, docset, and plugin settings across **15 pages** inside the **Preferences** dialog (`Edit -> Preferences` or `Ctrl+,`), plus an **`Open Config File...`** button in the dialog footer for direct raw-TOML editing with debounced `ConfigAutoReloader` refresh on save. Every change previews live where supported, saves cleanly to `~/.config/gridlock/config.toml` (`schema_version = 1` on `master`, plus legacy debugger/HPC fields in `debugger.conf`; `v0.18.1` also used `workstation.conf`), and can be canceled without side effects.

This page covers **visible UI controls** inside **Edit -> Preferences**. For task-based customization guides, see [Configuration and Customization](Configuration-and-Customization). For persisted TOML keys and defaults, see [TOML Configuration Reference](TOML-Configuration-Reference). For scripted Lua startup, see [Global `init.lua` Configuration](Init-Lua).

**All 15 Preferences Pages (Sidebar Order):** `Appearance`, `Appearance -> Toolbar`, `Docks & Panels`, `Editing`, `Snippets`, `Refactor`, `Git`, `Behavior`, `Keybindings`, `Debugger`, `HPC / Cluster`, `HPC Integration`, `Terminal`, `Docsets` *(shown when Qt SQL docset indexing is compiled in)*, and `Plugins`.

---

## 1. Appearance

Configures the active color theme (`21` selectable catalog dark and light palettes, `14` dark and `7` light including High-Contrast Dark/Light, out of `28` total built-in theme descriptors, with staged Apply/OK committing, interactive **5-Swatch Color Pickers** for `Canvas`, `Header`, `Border`, `Accent`, and `Text` plus **Reset to Default**), Memory Map color palette (`Distinct`, `Viridis`, `Plasma`, `Ocean`, `HighContrast`), File Tree density (`Compact`, `Comfortable`, `Large`), colorful file icons, UI and code font families/sizes, **Reduce Motion**, **Search Everywhere Popup Size** (`Small`, `Medium`, `Large`, `X-Large`), and **Window Chrome** (menu-bar window controls). Theme selections and custom swatch overrides defer global restyling until **Apply** or **OK**, lazily retheming hidden docks and unvisited tabs on first show.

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

* **Docks & Panels:** Configures detachable pane layout profiles, default dock placements, and live profile previews.
* **Editing:** Controls `PieceTable` editor indentation (`Tab Width`, `Spaces` vs. `Tabs`), visible whitespace, word wrap, edge column guide, **Rainbow Brackets**, **LSP Inlay Hints** (with automatic hiding in ZEN mode), **LSP Semantic Highlighting & Inactive `#if 0` Dimming**, **Format on Save** (`clang-format` / `fprettify`), config/doc syntax highlighting (`TOML`, `YAML`, `Markdown`, `CSV`), inline variable value lenses when paused, **Sticky Scope Headers** (`editor.sticky_scroll`), **Relative Line Numbers** (`editor.relative_line_numbers`, hybrid Vim-style numbering keeping the current absolute line visible while displaying distance for surrounding lines), opt-in **Vim** and **Emacs** modal editing, **Mouse-Resizable Dynamic Gutter** width bounds (`Min` / `Max` px, plus drag-to-resize on the right gutter edge with double-click reset), and **`[treesitter]` Syntax Engine** settings (`enabled`, `highlight`, `injections`, `folds`, `indents`, `prefer_lsp_semantic`, `max_file_size_kb`, `on_missing_grammar`, and per-language override rows).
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

Configures session startup and window behavior: **Restore Breakpoints** (`Always`, `Ask`, `Never`), **Confirm Quit**, **Focus on Stop**, **Auto-Focus Stopped MPI Rank**, VCS status-bar badge & git executable path, **Terminal Log Level** (`Off`, `Warnings & Errors`, `Info`, `Trace` powered by `Kitpp`), and the status-bar memory/CPU telemetry format (`GB / Total GB + CPU %`, `Percentage (%) Only`, or `Both`).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_behavior-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_behavior-light.png">
  <img alt="Preferences Behavior tab showing breakpoint restore policy, quit confirmation, focus on stop, and status bar telemetry format" src="screenshots/prefs_behavior-dark.png">
</picture>

---

## 5. Keybindings

Filterable shortcut catalog covering every menu, editor, debugger, and navigation command, plus Vim `<leader>` key configuration and **What-Key Popup Delay** (`50..3000 ms`) for multi-stroke chord overlays (`WhatKeyPopup`). Click any shortcut cell to record a new key sequence with live conflict detection, click **Clear Shortcut** to unbind, or **Reset Defaults** to restore factory bindings. See [Keyboard Shortcuts and Reference](Keyboard-Shortcuts-and-Reference).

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

Configures the offline Dash/Zeal `.docset` folder, **Auto-Detect Zeal Docsets**, and workspace **Auto-Detect Needs** recommendations for instant `F1` documentation lookups. See [Reference Manual and Package Manager Search](Reference-Manual-and-Package-Search).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_docsets-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_docsets-light.png">
  <img alt="Preferences Docsets tab showing offline docset directory picker and Zeal/workspace auto-detection controls" src="screenshots/prefs_docsets-dark.png">
</picture>

---

## 11. Plugins

Manages native C99 ABI v2.1 (`0x00020001u`) `.so` plugins and Lua/LuaJIT host plugins, `plugins.toml` / `plugins-lock.toml` synchronization, multi-forge installation, workspace `SHA-256` trust approval, and live **Hot-Reload Now**. See [Using Plugins in GridLock](Plugins).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/prefs_plugins-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/prefs_plugins-light.png">
  <img alt="Preferences Plugins tab showing installed native plugins, manifest sync controls, and live hot-reload actions" src="screenshots/prefs_plugins-dark.png">
</picture>
