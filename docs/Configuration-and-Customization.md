# Configuration and Customization

This guide covers **task-based customization**. For visible UI controls, see [Preferences](Preferences). For persisted TOML keys and defaults, see [TOML Configuration Reference](TOML-Configuration-Reference). For scripted Lua startup, see [Global `init.lua` Configuration](Init-Lua).

GridLock is designed to adapt to your workstation: switch between 19 dark and light themes with live swatch previews, tailor the main toolbar to keep your most-used actions one click away, rebind any keyboard shortcut, and store per-workspace MPI arguments in `.gridlock/settings.toml` so project settings never bleed across repositories.

---

## Switch Themes and Adjust Fonts

**What you will do:** Pick a dark or light palette and tune UI and monospace code typography.

1. Open **Edit -> Preferences** (`Ctrl+,`) and stay on **`Appearance`**.
2. Choose any of the 19 built-in themes (`13` dark, `6` light) from **`Color Theme`**. Selecting a theme stages the choice and previews the 5 luminance-checked swatch chips (`Canvas`, `Header`, `Border`, `Accent`, `Text`) and dark/light checkbox locally; the full workstation chrome updates when you click **`Apply`** or **`OK`**.
3. Adjust **`UI Font Family` / `UI Font Size`** (`7..32 pt`, default `Inter` `11 pt`) and **`Code Font Family` / `Code Font Size`** (`7..48 pt`, default `11 pt`).
4. Optionally pick a **`Memory Map Color Scheme`** (`Distinct`, `Viridis`, `Plasma`, `Ocean`, or colorblind-safe `HighContrast`), **`File Tree Style`** (`Compact`, `Comfortable`, `Large`), and **`Search Everywhere Popup Size`** (`Small`, `Medium`, `Large`, `X-Large`).
5. Click **`Apply`** or **`OK`**.

> [!TIP]
> You can also switch themes without opening Preferences by pressing `Double Shift` -> typing `theme:` -> selecting any theme name. Compiled QSS stylesheets are cached in `~/.config/gridlock/acss/` so theme switching stays instant across launches.

### Custom Color Scheme Importer (Experimental)

> [!NOTE]
> **Experimental Feature:** GridLock's color scheme importer uses static text parsing only. It never executes Vimscript or Emacs Lisp, so dynamic color expressions, procedural macros, or conditional theme logic may not be captured. Missing workstation surfaces are auto-derived and checked against WCAG `>= 4.5` contrast rules, and any unmapped highlight groups or faces are reported in the import summary.

**Supported Formats:**

| Format | File Extensions | Extracted Tokens |
| :--- | :--- | :--- |
| **Base16 YAML** | `*.yaml`, `*.yml` | `scheme`, `author`, and `base00`..`base0F` mapped directly to canvas, header, border, accent, text, selection, error, and syntax tokens. |
| **Vim Colorschemes** | `*.vim` | Static `hi` / `highlight` rules with `guifg` / `guibg` for `Normal`, `Comment`, `Keyword`, `Statement`, `Type`, `String`, `Constant`, `Number`, `Function`, `Identifier`, `PreProc`, `LineNr`, `CursorLine`, `Visual`, `StatusLine`, `Pmenu`, `Search`, and `ErrorMsg`. |
| **Emacs Themes** | `*-theme.el` | Simple `(let ...)` / `(let* ...)` hex variable bindings substituted into `custom-theme-set-faces` for `default`, `font-lock-*-face`, `region`, `highlight`, `line-number`, and `mode-line`. |

**Global Storage & Usage:**

1. Open **Edit -> Preferences -> Appearance** and click **`Import Theme...`** next to **`Color Theme`**.
2. Pick a `.yaml`, `.yml`, `.vim`, or `*-theme.el` file. GridLock automatically detects dark vs. light polarity from the canvas luminance, derives any missing UI surfaces with WCAG `>= 4.5` contrast normalization, and saves the theme globally in `<global_config_dir>/themes/` (typically `~/.config/gridlock/themes/<slug>.toml`, never inside a project folder).
3. Select the imported theme (marked **`(Imported)`** in **`Color Theme`**) and click **`Apply`** or **`OK`** to activate it live across source editors, disassembly, and docks in every project.
4. To remove an imported theme, select it in **`Color Theme`** and click **`Remove`**. Built-in themes cannot be removed.

---

## Customize the Main Toolbar

**What you will do:** Toggle action names and button sizing for the Execution & Stepping cluster, reorder controls, add spacers or separators, or restore the default toolbar layout.

1. Open **Edit -> Preferences** (`Ctrl+,`) and expand **`Appearance -> Toolbar`** (see the full visual [Preferences Reference](Preferences) for every Preferences tab).
2. Under **Execution & Stepping Toolbar**, optionally enable **`Show action names on Execution & Stepping buttons`** to display text labels beside stepping icons (`Continue`, `Step Over`, `Step Into`, `Step Out`, `Pause`, `Stop`, `Run to Cursor`), and choose a **`Compact`**, **`Standard`**, or **`Large`** button size (`14px` / `18px` / `22px` icons).
3. Use the dual-pane **`Available Actions`** and **`Current Toolbar`** lists to add or remove controls (including **`Binary Address Navigation`**). GridLock keeps at least one control on the toolbar so you cannot accidentally leave it empty.
4. Click **`Move Up`** / **`Move Down`** to reorder items, or insert **`Add Spacer (24px)`**, **`Add Flex Spring`**, or **`Add Separator`**.
5. Click **`Reset Default`** anytime to restore the standard workstation layout.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/v088_preferences_toolbar-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/v088_preferences_toolbar-light.png">
  <img alt="Preferences Appearance -> Toolbar layout and spacing editor" src="screenshots/v088_preferences_toolbar-dark.png">
</picture>

---

## Rebind Keyboard Shortcuts

1. Open **Edit -> Preferences -> Keybindings**.
2. Filter the table by action name or category.
3. Click any shortcut cell and press your new key combination to record it. GridLock flags conflicts immediately.
4. Click **`Clear Shortcut`** to unbind a row, or **`Reset Defaults`** to restore factory keybindings.

---

## Reference

### Preferences Categories (`Edit -> Preferences` / `Ctrl+,`)

1. **`Appearance` & `Appearance -> Toolbar`**: 19 built-in dark and light themes, memory map color scheme, file tree density, colorful file icons, UI/code fonts, Search Everywhere popup size, and dual-pane toolbar layout editor.
2. **`Editing`**: `Tab Width` (`1..16`, default `4`), `Indent With` (`Spaces` or `Tabs`), `Whitespace` (`Hidden` or `Visible`), `Enable Word Wrap`, `Show Edge Column Line`, `Edge Column` (`1..300`, default `80`), `Show Code Minimap`, `Enable Rainbow Brackets`, `Enable Syntax Highlighting for Config & Docs` (`TOML`, `YAML`, `Markdown`, `CSV`/`TSV`), `Show Inline Variable Values in Editor when Paused`, and `Pin Sticky Scope Headers at Top of Editor` (`editor.sticky_scroll`, enabled by default; also toggleable alongside `Inline Rank Value Lenses` in the **`View`** menu).
3. **`Behavior`**: `Restore Breakpoints` (`Always`, `Ask`, `Never`), `Confirm Quit`, `Focus on Stop`, and `Status Bar Resource Format` (`GB / Total GB + CPU %`, `Percentage (%) Only`, or `Both`).
4. **`Keybindings`**: Filterable shortcut table with click-to-record input, conflict detection, `Clear Shortcut`, and `Reset Defaults`.
5. **`Debugger`**:
   * `Debugger Engine`: `GNU GDB (gdb)`, `LLVM LLDB-DAP (lldb-dap)`, `NVIDIA CUDA-GDB (cuda-gdb)`, or `AMD ROCm GDB (rocgdb)`.
   * `Default Disassembly View`: `Control Flow Graph (Map)`, `Linear Assembly List`, or `Split CFG + Decompiler`.
   * Tool paths (`Clangd Path`, `DAP Adapter Path`, `GDB Path`) with `Browse...` pickers.
   * `Source Path Mappings` (`SourcePathMapper`): Ordered `<Build Prefix> -> <Local Prefix>` table applied when opening DWARF source files in the editor and synced across every MPI rank via GDB/MI `-gdb-set substitute-path "<from>" "<to>"`.
   * `MPI Launcher Family` (`Auto`, `OpenMPI`, `MPICH / Intel MPI`, `Custom`), `MPI Executable` (default `mpiexec`), `MPI Args` (default `--oversubscribe`), and `Default Rank Count` (`1..256`, default `2`).
   * `Load user .gdbinit / Python pretty-printers` (opt-in; disabled by default so `--nx` is enforced).
   * `Trap FPE (NaN/Overflow)` (installs `catch signal SIGFPE` across GDB ranks on launch; use only when diagnosing floating-point exceptions) and `Show Pseudo-C Decompiler when Source Editor is visible`.
6. **`HPC / Cluster`**: `MPI Hosts File` (`--hostfile`), `MPI Env Vars` (multi-line `KEY=VALUE`), and `Strict Node Affinity` (`--map-by node`).
7. **`HPC Integration`**: `Remote SSH Connection` (`SSH Host`, `SSH User`, `SSH Key Path`), `SLURM Batch Configuration` (`Load & Auto-Detect .sbatch Script...`, `Sync Fields -> Script Preview`, 16 `#SBATCH` fields, editable `Script Template`), and `Spack Install Path` (default `/opt/spack`).
8. **`Terminal`**: `Shell Path` (defaults to `$SHELL` or `/bin/bash`), `Font Family` (default `FiraCode Nerd Font`), and `Font Size` (`6..72 pt`, default `12 pt`).
9. **`Docsets`**: Configures the offline `.docset` directory path, **Auto-Detect Zeal Docsets**, and **Auto-Detect Needs**. For full offline docset and live `man` page usage, see [Reference Manual and Package Manager Search](Reference-Manual-and-Package-Search).
10. **`Plugins`**: Manages installed native `.so` plugins, `plugins.toml` / `plugins-lock.toml` sync, multi-forge installation, workspace `SHA-256` trust approval, and live **Hot-Reload Now**. See [Using Plugins in GridLock](Plugins).

### Built-In Dark and Light Themes (`19` Curated Palettes)

| Theme ID | Display Name | Polarity | Canvas | Header | Border | Accent | Text |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `gridlock_slate` | **GridLock Slate** *(default)* | Dark | `#16181d` | `#21252b` | `#282c34` | `#528bff` | `#d7dae0` |
| `dark_teal` | **Obsidian Teal** | Dark | `#11161a` | `#172026` | `#22303a` | `#00d2b4` | `#d8e6eb` |
| `tokyo_night` | **Tokyo Night** | Dark | `#1a1b26` | `#24283b` | `#2f3549` | `#7aa2f7` | `#c0caf5` |
| `catppuccin_mocha` | **Catppuccin Mocha** | Dark | `#1e1e2e` | `#181825` | `#313244` | `#89b4fa` | `#cdd6f4` |
| `gruvbox_dark` | **Gruvbox Industrial** | Dark | `#1d2021` | `#282828` | `#3c3836` | `#fabd2f` | `#ebdbb2` |
| `nord_dark` | **Nord** | Dark | `#2e3440` | `#3b4252` | `#4c566a` | `#88c0d0` | `#eceff4` |
| `one_dark` | **One Dark** | Dark | `#282c34` | `#21252b` | `#3e4451` | `#61afef` | `#abb2bf` |
| `one_dark_pro` | **One Dark Pro** | Dark | `#282c34` | `#21252b` | `#3e4451` | `#61afef` | `#abb2bf` |
| `dracula_dark` | **Dracula** | Dark | `#282a36` | `#21222c` | `#44475a` | `#bd93f9` | `#f8f8f2` |
| `miasma` | **Miasma** | Dark | `#222222` | `#2a2a26` | `#4a4940` | `#b3c46b` | `#c2c2b0` |
| `bluloco_dark` | **Bluloco Dark** | Dark | `#21242b` | `#1d2026` | `#424854` | `#3691ff` | `#d0d7e2` |
| `adwaita_dark` | **Adwaita Dark** | Dark | `#1e1e1e` | `#202020` | `#424242` | `#3584e4` | `#dedede` |
| `tango_dark` | **Tango Dark** | Dark | `#2e3436` | `#252a2b` | `#555753` | `#729fcf` | `#eeeeec` |
| `daylight_light` | **Daylight Paper (Light)** | Light | `#ffffff` | `#eaeef2` | `#d0d7de` | `#0969da` | `#1f2328` |
| `solarized_light` | **Solarized Warm (Light)** | Light | `#fdf6e3` | `#eee8d5` | `#d3cbb7` | `#268bd2` | `#586e75` |
| `catppuccin_latte` | **Catppuccin Latte (Light)** | Light | `#eff1f5` | `#e6e9ef` | `#ccd0da` | `#1e66f5` | `#4c4f69` |
| `one_light` | **One Light (Light)** | Light | `#fafafa` | `#f0f0f1` | `#d3d4d8` | `#4078f2` | `#383a42` |
| `bluloco_light` | **Bluloco Light (Light)** | Light | `#f9f9f9` | `#f0f1f3` | `#cfd3dc` | `#1976d2` | `#383a42` |
| `adwaita_light` | **Adwaita Light (Light)** | Light | `#ffffff` | `#f6f5f4` | `#cdc7c2` | `#1c71d8` | `#2e3436` |

### Theme Gallery Previews

| GridLock Slate (`gridlock_slate`) | Obsidian Teal (`dark_teal`) |
| :---: | :---: |
| ![GridLock Slate Dark Theme](screenshots/theme_gridlock_slate.png) | ![Obsidian Teal Dark Theme](screenshots/theme_obsidian_teal.png) |

| Tokyo Night (`tokyo_night`) | Catppuccin Mocha (`catppuccin_mocha`) |
| :---: | :---: |
| ![Tokyo Night Dark Theme](screenshots/theme_tokyo_night.png) | ![Catppuccin Mocha Dark Theme](screenshots/theme_catppuccin_mocha.png) |

| Gruvbox Industrial (`gruvbox_dark`) | One Dark (`one_dark`) |
| :---: | :---: |
| ![Gruvbox Industrial Dark Theme](screenshots/theme_gruvbox_dark.png) | ![One Dark Theme](screenshots/theme_one_dark.png) |

| Miasma (`miasma`) | Bluloco Dark (`bluloco_dark`) |
| :---: | :---: |
| ![Miasma Dark Theme](screenshots/theme_miasma.png) | ![Bluloco Dark Theme](screenshots/theme_bluloco_dark.png) |

| Adwaita Dark (`adwaita_dark`) | Tango Dark (`tango_dark`) |
| :---: | :---: |
| ![Adwaita Dark Theme](screenshots/theme_adwaita_dark.png) | ![Tango Dark Theme](screenshots/theme_tango_dark.png) |

| Daylight Paper (`daylight_light`) | Solarized Warm (`solarized_light`) |
| :---: | :---: |
| ![Daylight Paper Light Theme](screenshots/theme_daylight_light.png) | ![Solarized Warm Light Theme](screenshots/theme_solarized_light.png) |

| Catppuccin Latte (`catppuccin_latte`) | Bluloco Light (`bluloco_light`) |
| :---: | :---: |
| ![Catppuccin Latte Light Theme](screenshots/theme_catppuccin_latte.png) | ![Bluloco Light Theme](screenshots/theme_bluloco_light.png) |

| Adwaita Light (`adwaita_light`) | One Light (`one_light`) |
| :---: | :---: |
| ![Adwaita Light Theme](screenshots/theme_adwaita_light.png) | ![One Light Theme](screenshots/theme_one_light.png) |

| UI Controls & Form Styling (Dark) | UI Controls & Form Styling (Light) |
| :---: | :---: |
| ![UI Controls Dark Palette](screenshots/ui_controls_dark.png) | ![UI Controls Light Palette](screenshots/ui_controls_light.png) |

### Configuration Directory Precedence, Lua & Workspace Trust

GridLock resolves its active configuration directory (`config.toml`, `plugins/`, `init.lua`, `lua/`) in strict precedence order:

| Priority | Source | Typical Use |
| :---: | :--- | :--- |
| `1` | `--config-dir <path>` CLI flag | Disposable sandboxes, side-by-side plugin testing |
| `2` | `GRIDLOCK_CONFIG_DIR` environment variable | Shell sessions and CI jobs |
| `3` | `GRIDLOCK_TEST_CONFIG_DIR` environment variable | Automated headless test isolation |
| `4` | `~/.config/gridlock` (default) | Standard workstation configuration |

* **Lua Configuration (`init.lua` & Offline LuaRocks):** When `plugins/gridlock_lua/libgridlock_lua.so` is loaded (`-Dlua=auto`), GridLock evaluates `<config-dir>/init.lua` and prepends `<config-dir>/lua/?.lua` plus local offline LuaRocks trees (`~/.local/share/gridlock/luarocks/` or `<config-dir>/data/luarocks/`).
* **Workspace Trust (`trusted_workspaces`):** Workspace-local plugins (`<workspace>/.gridlock/plugins/`) require SHA-256 approval, and untrusted `<workspace>/.gridlock/init.lua` scripts execute in a restricted sandbox stripping `os.execute`, `os.remove`, `os.rename`, `io.popen`, and `package.loadlib`.

### Configuration Files & Build Auto-Detection

Global preferences are stored in `~/.config/gridlock/config.toml` and `~/.config/gridlock/debugger.conf`, while per-workspace settings live in `<workspace>/.gridlock.toml`, `<workspace>/.gridlock/settings.toml`, and `<workspace>/.gridlock/workspace.toml`:

```toml
[global]
clangd_path = "clangd"
dap_adapter_path = "lldb-dap"
gdb_path = "gdb"
mpi_launch_args = "--oversubscribe"

[editor]
inline_variable_values = true
vim_mode = false
sticky_scroll = true

[debugger]
default_ranks = 2
gdb_path = "gdb"

[ui]
preferred_monitor = ""
open_unfocused = false
search_popup_size = "large"
toolbar_layout = ["target", "launch_config", "ranks", "separator", "build", "run", "continue", "step_over", "step_into", "step_out", "pause", "stop", "record", "flex_spacer", "search", "perspectives"]

[appearance]
memory_map_color_scheme = "Distinct"

[editing]
rainbow_brackets = true
data_doc_highlighting = true
show_minimap = true

[terminal]
shell_path = "/bin/bash"
font_family = "FiraCode Nerd Font"
font_size = 12
```

* **Per-Workspace `.gridlock/settings.toml`** (`File -> Project Settings` / `File -> New Project...`): Stores `targetBinary`, per-target `programArguments`, `workingDirectory`, `customGdbPath`, `mpiRanks`, and `mpiArgs` so CLI arguments never leak onto unrelated executables.
* **Per-Workspace `.gridlock/workspace.toml`** (`File -> Save Session`): Persists watched variables, active breakpoints, selected ranks, and optional per-workspace theme/engine overrides.
* **Build Runner Auto-Detection (`Tools -> Build Target` / `Ctrl+B`):** Checks the active target directory and workspace root in order: (1) Meson (`meson.build`), (2) CMake (`CMakeLists.txt`), (3) GNU Make (`Makefile` / `GNUmakefile`), (4) single-file MPI/C/C++ compilation (`mpicxx -g -O0` / `mpicc -g -O0`, falling back to `g++` / `gcc`).

> [!NOTE]
> `.gridlock/` is listed in `.gitignore` so machine-local session state (`workspace.toml`, `settings.toml`, and local `.gridlock/plugins/*.so` binaries) is not accidentally committed. You can still selectively version-control `<workspace>/.gridlock/plugins.toml` to share plugin manifests with your team.
>
> For every TOML section, key, type, default value, and copy-pasteable template across `config.toml`, `.gridlock/settings.toml`, `.gridlock/workspace.toml`, session snapshots, EventPoint presets, `plugins.toml`, and `remote.toml`, see the [TOML Configuration Reference](TOML-Configuration-Reference) and [Remote Target (`remote.toml`) Guide](Remote-TOML-Guide).
