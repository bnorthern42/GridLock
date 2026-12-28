# User Manual: UI and Debugging Reference

This manual documents every workspace perspective, central view mode, menu action, customizable toolbar control, native editor capability, execution control, breakpoint/tracepoint feature, signal/catchpoint manager, copy-on-write checkpoint tool, and inspection dock in GridLock. For a compact lookup table, see [Keyboard Shortcuts and Quick Reference](Keyboard-Shortcuts-and-Reference) and [View Modes and Central Workspace Layout](View-Modes-and-Layout).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/workspace_overview-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/workspace_overview-light.png">
  <img alt="GridLock Debug Perspective Overview" src="screenshots/workspace_overview-dark.png">
</picture>

---

## 1. Workspace Perspectives (`Alt+1..3`), Bottom Console Rail (`Alt+4..7`), and Search Everywhere

Switch perspectives non-destructively from the right side of the main toolbar (`SOURCE | DEBUG | BINARY`) or via keyboard shortcuts without force-redocking floating panels:

* **`SOURCE` (`Alt+1`)**: Full-width source editing layout maximizing `EditorTabManager` / `SourceCodeView` (`100%` width, collapsing `DisassemblyView` completely unless toggled via `Ctrl+Alt+D`).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/source_editor_workspace-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/source_editor_workspace-light.png">
  <img alt="GridLock Source Perspective with Split PieceTable Editor" src="screenshots/source_editor_workspace-dark.png">
</picture>
* **`DEBUG` (`Alt+2`)**: Side-by-side **Source + Assembly (`DisassemblyView`) split** synchronized to the focused rank's current PC (keeping `#decompilerPageContainer` collapsed unless `showDecompilerWithSource()` is enabled), paired with `Variables`, `CALL STACK`, `SERVER RACK`, `WATCH`, `REGISTERS`, and the active bottom console dock.
* **`BINARY` (`Alt+3`)**: Full-width binary reverse-engineering layout hiding `EditorTabManager` and exposing `AddressNavToolbar` + `DisassemblyView` in 50/50 **`SPLIT (CFG+DECOMP)`** mode (2D basic-block Control Flow Graph paired with the pseudo-C/C++ decompiler). Inside `DisassemblyView`, switch sub-modes anytime via **`SPLIT`** (`Ctrl+Alt+D`), **`CFG / ASM`** (`Ctrl+Shift+Alt+3`), or **`DECOMPILER`** (`Ctrl+Shift+Alt+4`).
* **MPI Docks (`Alt+5` & Dock Tabs)**: **Server Rack**, **Collective Alignment**, **Message Queues**, and **MPI Diagnostics** stay directly accessible from the right/bottom dock tabs (`Alt+5` for bottom **MPI Diagnostics**) and the `View` menu across all three perspectives.
* **Bottom Console Group Shortcuts (`Alt+4` .. `Alt+7`, `Ctrl+M`)**: Jump straight to a bottom rail group without changing your central workspace perspective: **`Build`** (`Build`, `Code Diagnostics`, `Find in Files`, `Program Output`), **`Alt+4`** (`Debug` tools: `GDB Console`, `Memory View`, `Evaluator`), **`Alt+5`** (`MPI` telemetry: Deadlock Analyzer, Network Log, OpenMP Inspector), **`Alt+6`** (`Terminal`), **`Alt+7`** (`Docs`: Reference Manual & Package Manager), and **`Ctrl+M`** to maximize/restore bottom console height. Clicking the status-bar error/warning counter pill immediately opens **`Code Diagnostics`** on the **`Build`** bottom rail.

For the complete state-sync matrix, splitter ratio persistence, and automatic sourceless frame transitions, see [View Modes and Central Workspace Layout](View-Modes-and-Layout).

### Multi-Scope Search Everywhere (`CommandPaletteDialog`)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/v088_search_everywhere-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/v088_search_everywhere-light.png">
  <img alt="Search Everywhere showing tabbed scopes, 2-line rows, S/M/L/XL size toggle, and 35-line numbered context preview" src="screenshots/v088_search_everywhere-dark.png">
</picture>

| Standalone Scoped Search (`All` / `Symbols`) | Regex & Case Filter Chips (`Aa` / `W` / `.*`) |
| :---: | :---: |
| <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/search_everywhere-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/search_everywhere-light.png"><img alt="Search Everywhere Standalone Scopes" src="screenshots/search_everywhere-dark.png"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="screenshots/search_everywhere_filters-dark.png"><source media="(prefers-color-scheme: light)" srcset="screenshots/search_everywhere_filters-light.png"><img alt="Search Everywhere Scope Filters" src="screenshots/search_everywhere_filters-dark.png"></picture> |

* **`Double Shift`** (or the toolbar magnifying-glass button): Opens **Search Everywhere** in **`All`** scope across workspace files (including C/C++, Fortran, CUDA/HIP, Assembly/NASM, Rust, Odin, Zig, Lua, Shell, `Makefile`, build/config/Slurm files, and plugin-registered languages), AST/LSP/ELF symbols, live source line grep matches, menu/shortcut actions, themes, and MPI ranks.
* **`Ctrl+P`** (`File -> Quick Open`): Opens Search Everywhere pre-filtered to **`Files`**.
* **`Ctrl+Shift+O`**: Opens Search Everywhere pre-filtered to **`Symbols` (`@`)**, populated instantaneously from `TreeSitterService` (`AstOutline`) for the active buffer (`namespace`, `class`, `struct`, `enum`, `function`, `method`) with zero `clangd` indexing wait.
* **`Ctrl+Shift+P`** (`View -> Command Palette...`): Opens Search Everywhere pre-filtered to **`Actions`** (`>`).
* **Dedicated Top Header & `S / M / L / XL` Popup Scale**: Switch scopes by clicking **`All | Files | Symbols | Text | Actions | Ranks`** or pressing `Tab` / `Shift+Tab` (or typing `>`, `@`, `/`, `#`). Click **`S` / `M` / `L` / `XL`** (or configure `Preferences -> Appearance -> Search Everywhere Popup Size`) to cycle between `Small` (`760x440`), `Medium` (`840x500`), `Large` (`940x560`, default), and `X-Large` (`1080x640`).
* **2-Line Workspace-Relative Rows & 35-Line Context Preview**: Press `Enter` to open in the active editor, `Ctrl+Enter` to open in a split pane, or `Esc` to dismiss.

---

## 2. Menu Bar Reference

### `File` Menu

| Menu Action | Shortcut | Behavior |
| :--- | :--- | :--- |
| `New Project...` | `Ctrl+Shift+N` | Opens the 3-step **New Project** wizard (Project Type, Language & Runtime, Location & Create) with unified HPC/Parallel (MPI, OpenMP, Pthreads, Hybrid), C/C++, Fortran (FPM), Assembly, Rust, Odin, Zig, Import, custom templates, and Run Environment setup (Local Host, Docker, Podman, LXD/LXC, QEMU VM). |
| `Open Workspace...` | - | Opens a project directory, re-roots **Project / Files**, updates the embedded terminal CWD, and prompts **This Window / New Window** when another workspace is already open. |
| `Open Project (Build File)...` | - | Opens a project by selecting its main build file (`CMakeLists.txt`, `meson.build`, `MODULE.bazel`, `Makefile`, `build.ninja`, `fpm.toml`, `xmake.lua`, `Cargo.toml`, `ols.json`, `build.zig`, `spack.yaml`, `.gridlock/workspace.toml`, or plugin build markers), resolves the project root, and opens the build file. |
| `Open Source File...` | `Ctrl+O` | Opens any supported language, build/config, plugin-registered, or arbitrary plain-text file (`All Files (*)`) in the editor (large `.csv` files open in a fast table preview without launching `clangd`). |
| `Quick Open...` | `Ctrl+P` | Opens **Search Everywhere** in `Files` mode. |
| `Save Source File` / `Save All` | `Ctrl+S` / `Ctrl+Shift+S` | Saves the active modified buffer atomically or all dirty tabs (`●` indicator). Unsaved edits are also snapshotted to a private crash-recovery journal and restored automatically after an unexpected exit. |
| `Switch Header/Source` | `Alt+O` / `:A` | Toggles between matching `.cpp`/`.c` and `.hpp`/`.h`/`.hxx`/`.hh` files via `clangd` or workspace `include/` <-> `src/` heuristics (`:AV` / `:AS` open in splits). |
| `Save Session` / `Save Session As...` / `Load Session...` | - | Saves or restores watched variables, active breakpoints, and focused rank via `.gridlock/workspace.toml`. |
| `Session Snapshots` / `Recent Sessions` | - | Saves/switches rich named profiles in `.gridlock/sessions/<name>.toml` (capped to a clean depth-1 menu) and lists up to 10 recent workspace/session paths. |
| `Project & Config -> Project Settings...` | - | Configures `Target Binary`, per-target `Program Arguments`, `Working Directory`, `MPI Ranks (-np)`, `MPI Args`, and Programmer's Calculator defaults. |
| `Project & Config -> Trust Workspace...` / `Manage Workspace Trust...` | - | Explicitly grants or revokes workspace trust for the active folder directly from the menu bar. |
| `Project & Config -> Open Global Config` / `Open Workspace Config` | - | Opens `config.toml` or workspace config directly in the editor (creating a commented template if needed) with safe autoreload on save. |
| `Attach to Process...` | `Ctrl+Alt+P` | Opens **Attach to Process** (`Local Processes (/proc)` and `Remote Target (gdbserver / QEMU)`). |
| `Submit SLURM Job` | - | Opt-in (`Preferences -> HPC / Cluster`) batch submission and compute-node attachment workflow. |
| `Exit` | - | Cleanly stops/reaps any active debug session, clears recovery markers on clean exit, and closes GridLock (prompting on unsaved editor tabs). |

### `Edit` and `View` Menus

| Menu Action | Shortcut | Behavior |
| :--- | :--- | :--- |
| `Edit -> Undo` / `Redo` / `Cut` / `Copy` / `Paste` / `Select All` | `Ctrl+Z` / `Ctrl+Shift+Z` / `Ctrl+X` / `Ctrl+C` / `Ctrl+V` / `Ctrl+A` | Standard edit operations backed by `BufferEngine` (`PieceTable` + `EditHistory`). |
| `Edit -> Find in View...` / `Go to Line...` / `Toggle Comment` | `Ctrl+F` / `Ctrl+L` / `Ctrl+/` | Atomic `PieceTable` inline find/replace bar (`Select All Matches`, single-Undo `Replace All`), line jump, and `// ` comment toggle. |
| `Edit -> Go to Symbol in File...` | `Ctrl+Shift+O` | Instant Tree-sitter AST symbol outline (`@`) for the active buffer. |
| `Edit -> Expand / Shrink Selection` | `Alt+Up` / `Alt+Down` | Expands or shrinks the cursor selection along enclosing Tree-sitter AST nodes (`Identifier -> Call/BinaryExpr -> Statement -> CompoundBlock -> Function -> Class/Namespace`). |
| `Edit -> Add Next Occurrence` | `Ctrl+D` | Adds a secondary cursor selecting the next matching identifier/selection; type or edit across all cursors in one undoable batch. |
| `Edit -> Go to Definition` / `Code Actions` / `Format Document` | `F12` / `Alt+Enter` / `Ctrl+Shift+I` | Jumps to definition, opens LSP Quick Fixes & Refactorings (`LspCodeActionPopup`), or formats C/C++ (`clang-format`) and Fortran (`fprettify`) asynchronously. |
| `Edit -> Preferences` | `Ctrl+,` | Opens lazy-loaded `PreferencesDialog` (`Appearance -> Toolbar`, `Docks & Panels`, `Editing`, `Snippets`, `Behavior`, `Keybindings`, `Debugger`, `HPC / Cluster`, `HPC Integration`, `Terminal`, `Docsets`, `Plugins`). |
| `View -> Command Palette...` | `Ctrl+Shift+P` | Opens `CommandPaletteDialog` in `Actions` mode (`>`). |
| `View -> View Mode: Source Only` / `Toggle Disassembly Split` / `Assembly / CFG Only` / `Decompiler Only` | `Alt+1` / `Ctrl+Alt+D` / `Ctrl+Shift+Alt+3` / `Ctrl+Shift+Alt+4` | Deterministically switches central editor/disassembly/decompiler layout modes and keeps toolbar toggles synchronized. |
| `View -> Split Editor Right` / `Split Editor Down` / `Close Split` | `Ctrl+\` / `:vsp` / `:sp` | Opens side-by-side or stacked `EditorSplitContainer` panes (viewing independent files or sharing the same `BufferEngine`, folds, inlay hints, breakpoints, and synchronized Git Blame gutter) alongside `Ctrl+O` / `Ctrl+I` cross-file jump history. |
| `View -> Show / Hide Code Minimap` | Rebindable | Toggles the right-edge source code minimap preview (removed automatically when the master toggle in **Preferences -> Editing** is disabled). |
| `View -> Show / Hide Git Blame` | `Alt+B` | Dynamically toggles the left-edge Git Blame commit/author column across all open split panes (also accessible from right-click `Git -> Show/Hide Git Blame`). |
| `View -> Pin Sticky Scope Headers` | - | Toggles pinned enclosing `namespace` / `class` / `struct` / `function` / loop headers at the top of the editor. |
| `View -> Inline Rank Value Lenses` | - | Toggles end-of-line per-rank variable value annotations (`// r0: iter=14, r1..3: iter=15`) when paused. |
| `Window -> Redock All Floating Panels` | - | Docks floating dock panels back into their owning window's home slots (floating docks and popouts belonging to one window cannot accidentally redock into a different open GridLock window, and display their owning project name when multiple windows are open). |

### `Debug`, `Tools`, and `Help` Menus

| Menu Action | Shortcut | Behavior |
| :--- | :--- | :--- |
| `Debug -> Run Target` / `Continue` / `Pause All Ranks` | `Alt+R` / `F5` / `F6` | Launches/compiles target, resumes execution, or halts all running MPI ranks (`haltAll`). |
| `Debug -> Step Over` / `Step Into` / `Step Out` | `F10` / `F11` / `Shift+F11` | Steps source lines (or automatically steps machine instructions when `[ASM STEP]` is active on a sourceless library frame). |
| `Debug -> Step Over Instruction (nexti)` | `Ctrl+Shift+F10` | Steps over a single machine instruction (`-exec-next-instruction`), treating `call` instructions atomically. |
| `Debug -> Run to Cursor` | `Ctrl+F10` | Runs the focused rank until the active editor line (`-exec-until "<file>:<line>"`) or focused disassembly address (`-exec-until *0x<addr>`). |
| `Debug -> Add Function Breakpoint...` | - | Installs a symbolic or pending shared-library function breakpoint (`-break-insert -f <symbol>`, e.g. `MPI_Allreduce`, `Hypre_BoomerAMGSetup`, `__cxa_throw`). |
| `Debug -> Break on Function Regex (rbreak)...` | - | Installs GDB regex function breakpoints (`rbreak <pattern>`) across matching symbols. |
| `Debug -> Set Next Statement / Jump...` / `Force Early Return...` | - | Relocates execution PC (`-exec-jump`, with lexical scope hazard check) or returns early from the active stack frame (`-exec-return [expr]`). |
| `Debug -> Process Checkpoints...` / `Signals & Catchpoints...` | `Ctrl+Alt+K` / `Ctrl+Alt+S` | Opens `CheckpointDialog` (CoW `checkpoint`/`restart` with `/proc` safety scanner) or `SignalCatchpointDialog` (`handle <SIG>` matrix + C++/syscall/`dlopen` catchpoints). |
| `Tools -> Build Target` / `Clean Target` / `Rebuild Target` | `Ctrl+B` / - / - | Auto-detects `Meson`, `CMake`, `Make`, or `mpicxx`/`mpicc`/`mpifort` and streams diagnostics into the unified **`Build`** bottom tab (see [Build Diagnostics and Find in Files](Build-and-Find-in-Files)). |
| `Tools -> Array & Field Plotter...` / `Pointer & Struct Graph Visualizer...` | `Ctrl+Alt+G` / - | Opens floating `ArrayPlotDialog` (1D multi-rank line graphs, 2D heatmaps, tensor tables, and **`Actions / Export`** for **CSV**, **PNG**, and **Gnuplot**-see [Memory, Reverse Engineering, and Profiling](Memory-Reverse-Engineering-and-Profiling)) or `PointerGraphDialog`. |
| `Tools -> Programmer's Calculator...` / `Struct Layout & Cache-Line Inspector...` | `Ctrl+Alt+C` / - | Opens floating `ProgrammerCalculatorDialog` or the DWARF byte-map & 64-byte cache-line analyzer (see [Struct Layout and Cache-Line Inspector](Struct-Layout-and-Cache-Line-Inspector)). |

---

## 3. Customizable Main Toolbar, Automatic `[ASM STEP]` Mode, and Non-Linear Execution

### Row 1: `Main Toolbar` (`< 1,040 px` Default, Customizable in `Preferences -> Appearance -> Toolbar`)

1. **Target Selector (`#toolbarTargetSelector`) & `Config` Popover**: Selects bundled or workspace ELF/source targets and configures `--args`, working directory, and `Stop at main()`.
2. **MPI Rank Count (`np:` / `#toolbarRankSpin`) & Execution Scope**: Configures world size (`1..256`, collapsing multi-rank chrome when `np == 1`) and dynamic rank sub-groups (`All Ranks`, `Rank k`, `Root`, `Workers`, `Stopped`, `Diverged`, `Custom Subset...`).
3. **`⚙ Build ▾` & Execution Controls**: `▶ Run` (`Alt+R`), `▶ Cont` (`F5`), `Over` (`F10`), `Into ▾` (`F11` + `Step Instruction`), `Out` (`Shift+F11`), `⏸ Pause` (`F6`), `■ Stop`, `● REC`, and the contextual **`[ASM STEP]`** indicator pill.
4. **Search Everywhere (`🔍`) & `SOURCE | DEBUG | BINARY | MPI`**: Right-aligned fuzzy search trigger and perspective buttons.

### Automatic Assembly & Sourceless Frame Stepping (`[ASM STEP]`)

When a rank pauses inside an `.s`/`.S`/`.asm` assembly file (x86 `x86_64`/`i386` or ARM `AArch64`/`ARM`) or an external library without local DWARF line info (such as `libmpi.so`, `libc.so.6`, `libhypre.so`, or `libblas.so`):
* GridLock automatically illuminates the **`[ASM STEP]`** toolbar badge, reveals the `DisassemblyView` split (`SplitSourceAsm` for `.s` sources or `AsmCfgOnly` for stripped frames), focuses **`Registers`** with the target architecture's register groups expanded, syncs **`Memory View`** to `$rsp`/`$esp`/`$sp` on initial stop (unless pinned or layout-locked), and routes **`F11` (`Step Into`)** to `-exec-step-instruction` (`stepi`) and **`F10` (`Step Over`)** to `-exec-next-instruction` (`nexti`) while keeping active `.s` line highlights synchronized.
* As soon as execution returns to a stack frame with valid C/C++/Fortran source debug info (or you select a caller frame with source in **`CALL STACK`**), `[ASM STEP]` clears and your previous central view mode (`SOURCE` vs `SPLIT`) is restored automatically.
* If DWARF paths point to a remote or container build root (e.g. `/scratch/spack-stage/...`), add a prefix rule under **`Edit -> Preferences -> Debugger -> Source Path Mappings`**; GridLock remaps paths in the editor and broadcasts `-gdb-set substitute-path "<from>" "<to>"` across all MPI ranks.

### Non-Linear Execution Controls

* **Instruction Step-Over (`nexti`, `Ctrl+Shift+F10`)** & **Run to Cursor (`Ctrl+F10`)**: Step over `call` instructions at assembly granularity or run directly to the cursor line/address.
* **Draggable Gutter PC Arrow & Set Next Statement / Jump (`-exec-jump`)**: Drag the active `▶` arrow in the gutter or invoke `Debug -> Set Next Statement / Jump...` (guarded by `checkJumpLexicalScopeHazard`).
* **Force Early Return (`-exec-return`)**: Right-click any frame in **`CALL STACK`** or invoke `Debug -> Force Early Return...`.

> [!CAUTION]
> `Set Next Statement / Jump` and `Force Early Return` mutate the focused rank's instruction pointer or unwind its stack frame without running skipped C++ destructors or MPI collectives.

---

## 4. Native Editor Engine (`BufferEngine`), Tree-Sitter AST Navigation, and Project Explorer

### `Project / Files` Dock (`ProjectExplorerWidget`)

* **`FILES`**: Workspace file tree with `F2` rename, language-aware inline file/folder creation, right-click **Register in Build File** (and optional post-creation prompt) to add C, C++, Fortran, CUDA/HIP, or Assembly files directly into `CMakeLists.txt` or `meson.build` without duplicates or overwriting unsaved build-file tabs, and per-project file/folder color highlighting. Collapsing or closing the left dock expands the central workspace cleanly across the full width.
* **`PLAYGROUND`** *(opt-in via `-Dplugin_playground=true`)*: Live Lua (`gl.*`) and C99 (`v2.0` ABI) scratchpad with `Run / Reload` (`Ctrl+Alt+Shift+R`), `Unload`, `Save File...` (`Ctrl+S`), execution logs, and floating `Qt::Tool` 2D canvases.

### `SourceCodeView`, `EditorViewport`, and `TreeSitterService`

* **Zero-Stall `PieceTable` & `64+ MiB` Large-File Mode**: Backed by an AVL UTF-8 byte-offset `PieceTable` and zero-copy `QFile::map` (`MappedFileLoader`) with `std::memchr` newline indexing. Files `> 2 MiB` (`objdump` disassembly dumps, solver convergence logs, ASCII mesh dumps) open and scroll at 60 FPS with viewport-windowed syntax highlighting and automatic `clangd` indexing suppression.
* **True Shared-`BufferEngine` Split Views (`Ctrl+\`)**: `View -> Split Editor Right` (`Ctrl+\`) or `Split Editor Down` binds multiple `EditorViewport` panes to the same `std::shared_ptr<BufferEngine>`. Edits, single-step Undo/Redo (`EditHistory`), breakpoints, diagnostics, and virtual-text lenses synchronize instantaneously across splits while each pane preserves its own scroll offset and `SelectionSet` cursors.
* **Multi-Cursor (`Ctrl+D`) & UTF-8 Column / Box Selection**:
  * Press **`Ctrl+D`** to select the word under the cursor and add subsequent occurrences, or **`Alt+Click`** to place arbitrary cursors.
  * Hold **`Shift+Alt+Drag`** with the mouse or press **`Ctrl+Shift+Alt+Up`** / **`Ctrl+Shift+Alt+Down`** to create a rectangular column selection across aligned array initializers, `#define` tables, or MPI rank logs (clamping cleanly at short lines and UTF-8 codepoint boundaries). Typing, pasting, or backspacing across thousands of cursors executes in a single `O(P + K)` `PieceTable::apply_batch` transaction (`1` Undo step).
* **Code Minimap Preview:** Shows a lightweight theme-aware overview strip on the right edge of each source editor with click/drag scrolling and a viewport indicator. Choose **Show Both Minimap and Scrollbar** or **Minimap Replaces Scrollbar** in **Preferences -> Editing** (if you hide or disable the minimap, the standard vertical scrollbar is restored automatically). Disabling the master toggle in Preferences hides the minimap on all open tabs and removes the minimap toggle from both the **View** menu and editor right-click menu.
* **Crash Recovery Journal:** Unsaved edits to real files are periodically saved into a private recovery journal and automatically reopened as modified tabs after an unexpected exit (without overwriting files on disk). Closing and discarding a tab or exiting cleanly removes its recovery snapshot permanently.
* **Expanded Language Highlighting, Refactoring & Live Snippets:**
  * Built-in highlighting covers C, C++, **CUDA/HIP** (`.cu`, `.cuh`, `.hip` with GPU qualifiers, thread/grid variables, and `<<<` / `>>>` launch delimiters independent of any installed GPU SDK), Fortran, x86/ARM/NASM Assembly, Rust, Odin, Zig, **Shell scripts** (`sh`, `bash`, `zsh`, `ksh`, `dash`, `fish`, `csh`, `tcsh` with shebang and dotfile detection), **Makefiles** (`Makefile`, `GNUmakefile`, `.mk`, `.mak`), **Org-mode** (`.org`, `.org_archive`), Lua, and config/data files.
* **Built-In Org-Mode Editing (`.org`, `.org_archive`, No Plugin Required)** (see [Org-Mode Guide](Org-Mode)):
  * **Highlighting, Outline & Folding:** Highlights headings, custom `#+TODO:` workflows, priority cookies (`[#A]`), `:tags:`, active/inactive timestamps, `:PROPERTIES:` / `:LOGBOOK:` drawers, inline markup, checkboxes, `[n/m]` / `[n%]` progress cookies, pipe tables, footnotes, links, and embedded `#+begin_src <lang>` code blocks using your active dark or light theme. Headings populate the nested **Outline** panel and fold cleanly alongside drawers and blocks.
  * **Interactive Actions (`Org` Right-Click Menu & Keybindings):** Right-click inside an Org file to open the **`Org`** submenu (hidden on non-Org files) with **Cycle TODO State**, **Toggle Checkbox** (updating parent checkboxes and `[n/m]` / `[n%]` cookies automatically), **Align Table** (UTF-8 column widths and `|---+---|` separators), **Open Link**, **Next Heading**, **Previous Heading**, and **Toggle Fold**. All multi-line edits revert in one single Undo step, and every action can be bound under the `Editor Org` context in **Preferences -> Keybindings** or **Keybindings -> Which-Key**.
  * **Safety & Performance Defaults:** Opening `.org` or `.org_archive` files never launches `clangd` analysis, and GridLock **never** automatically executes `#+begin_src` code blocks, `#+TBLFM:` table formulas, `shell:` links, or `elisp:` links (attempting to activate them shows a non-blocking security notice instead). Local `file:` links stay confined to your workspace and open only non-binary text files in an editor tab.
  * The **Refactor** menu (`Ctrl+Shift+R` or right-click) organizes actions into clean one-level category submenus across C/C++, Fortran, **Makefile / GNU Make**, Rust, Odin, Zig, Assembly, and plugin languages.
  * Active snippet tab-stops (`$1..$N`) adjust their spans dynamically as you insert, delete, or type multi-byte text before pressing `Tab`.
* **Live Disassembly Telemetry, Go to Address & Responsive SIMD Registers:** The status bar displays the live target or binary architecture and active paused frame or seek symbol (instead of static placeholders), **Go to Address / Symbol** (`Ctrl+G`) validates hex addresses, symbols, and ELF sections such as `.rodata` cleanly without losing your previous address, and the **SIMD Registers** view stays scrollable and readable on compact screens (`1280x720` and narrow panes).
  * Incremental `TreeSitterService` (`-Dtreesitter=auto`) highlights C/C++/CUDA, x86/x86-64 & ARMv8/AArch64 Assembly, Fortran, Lua, Python, CMake, Meson, TOML, JSON, and Markdown.
  * Press **`Ctrl+Shift+O`** to jump to any namespace, struct/class, or function via `AstOutline`, or **`Alt+Up`** / **`Alt+Down`** to expand/shrink selection along enclosing AST nodes.
  * **Sticky Scope Headers** (`editor.sticky_scroll`, enabled by default in `Preferences -> Editing` and `View -> Pin Sticky Scope Headers`) pin up to `4` enclosing namespace/class/function/loop lines at the top of `EditorViewport`; click any pinned header line to jump to its opening declaration.
* **Inline MPI Rank Value Lenses, Full LSP 3.17, Snippets, Which-Key & Multi-Pane Git Blame**:
  * When paused, `InlineRankLensService` (`View -> Inline Rank Value Lenses`) renders compact per-rank variable summaries (`// r0: norm=3.2e-9 | r1..3: norm=3.4e-9`) as end-of-line `AnchorStore` virtual text, collapsing identical rank values into range notation.
  * `ClangdLspClient` and `FortlsLspClient` provide inline diagnostic squiggles, a dedicated bottom **`Code Diagnostics`** dock with clickable **`Quick Fix`** row buttons and batch **`Fix All`**, `Alt+Enter` Code Actions (`LspCodeActionPopup`), non-destructive virtual **Inlay Hints**, active-parameter **Signature Help** (`LspSignaturePopup`), lazy-loaded **Call & Type Hierarchy** (`HierarchyExplorerWidget`), and `Ctrl+Space` autocomplete (`LspCompletionPopup`) with an attached side-by-side snippet and symbol documentation preview drawer. Full semantic-token requests are currently `clangd`-specific and disabled in large-file mode and plain data files (`fortls` and large buffers do not issue semantic-token requests).
  * Curated C/C++, Fortran, OpenMP, MPI, x86-64, and ARMv8-A `snippets.toml` templates expand with `$1..$N` tab-stops, hover previews, multi-stroke **Which-Key** sequences (`<leader> s`), and multi-forge pack import (see [Snippets Guide](Snippets)).
  * Background `GitGutterWorker` diff and blame lanes keep the breakpoint margin uncluttered while painting slim 3 px added/modified/deleted bars, hunk preview & atomic Piece Table revert popovers (`Alt+G`), and a toggleable left-edge **Git Blame** column (`Alt+B`) synchronized across all split panes.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/lsp_completion_preview_drawer-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/lsp_completion_preview_drawer-light.png">
  <img alt="LSP Completion Popup with attached side-by-side snippet and symbol preview drawer" src="screenshots/lsp_completion_preview_drawer-dark.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/git_blame_split_panes-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/git_blame_split_panes-light.png">
  <img alt="Multi-pane synchronized Git Blame gutter, right-click Git submenu, commit popover, and hunk revert card" src="screenshots/git_blame_split_panes-dark.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/code_diagnostics_bottom_dock-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/code_diagnostics_bottom_dock-light.png">
  <img alt="Bottom Build rail category hosting Code Diagnostics with clickable Quick Fix buttons and Fix All" src="screenshots/code_diagnostics_bottom_dock-dark.png">
</picture>

---

## 5. Breakpoints, Symbolic Pending Probes, Zero-Recompile Tracepoints, Signals, and Checkpoints

### Gutter Interactions, `BreakpointsDockWidget` & `ConditionalBreakpointDialog`

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/breakpoint_popover-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/breakpoint_popover-light.png">
  <img alt="Cursor-Anchored Conditional Breakpoint Popover at line 34 of deadlock_ring.cpp" src="screenshots/breakpoint_popover-dark.png">
</picture>

* **Line, Conditional, Rank-Scoped & Temporary Breakpoints**: Left-click the editor gutter (or press `F9`) to toggle a breakpoint; right-click to open **`ConditionalBreakpointDialog`** for non-destructive **`Enabled`** toggles (`-break-enable`/`-break-disable`), **`Temporary (one-shot tbreak)`** (`-break-insert -t`), **`Suspend: All | Rank / Thread`**, **`Condition:`**, **`Ignore:`**, **`GDB Commands on Hit`**, and **`Execution Control Center...`** (which commits quick edits and opens **`ExecutionControlDock`** pre-focused on that event point).
* **Unified Execution Control Center (`ExecutionControlDock`, `Ctrl+Shift+B`)**: Open via **`View -> Execution Control Center`**, Command Palette (`View: Execution Control Center`), or the gutter popover to inspect and filter **Breakpoints**, **Watchpoints**, **Catchpoints**, **Tracepoints**, **MPI Events**, and **Dependencies** with live category badge counts, a 4-column `Type | Target | Scope | Hits` table, a 5-tab detail card (`General`, `Conditions`, `Scope`, `Actions`, `Dependencies`) with action pills, and dedicated views for **Signal Disposition**, **Execution Scope**, **Checkpoints**, **Snapshots**, **Hit History**, **Groups & Presets**, and **Defaults**.
* **Universal Create Event Point Dialog (`EventPointEditorDialog`)**: Click **`+ New Event Point`** inside `ExecutionControlDock` (or run **`Debug: Create Event Point...`** in the Command Palette) to create source breakpoints, pending symbolic breakpoints, hardware data watchpoints (`Write`, `Read`, `Read/Write`), catchpoints (`C++ throw`, `C++ catch`, `syscall`, `fork`, `exec`), non-stopping tracepoints/logpoints, and MPI event points in one unified workflow with rank/thread trigger scopes, a 10-action on-hit checklist gated by `BackendCapabilities`, a live **Configuration preview** card, and one-click **Copy example configuration** TOML export.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/execution_control_center-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/execution_control_center-light.png">
  <img alt="Unified Execution Control Center" src="screenshots/execution_control_center-dark.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/create_event_point_dialog-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/create_event_point_dialog-light.png">
  <img alt="Universal Create Event Point Dialog" src="screenshots/create_event_point_dialog-dark.png">
</picture>

### Action Pipelines & Event-Point Hit Actions

Every event point in the **Execution Control Center** executes an ordered **Action Pipeline** whenever its trigger condition, rank scope, and hit-count policy match. You can configure actions and all of their parameters both during creation in the **Create Event Point** dialog and live at any time inside the dock's bottom **Actions** tab:

| Action | Parameters | Behavior on Hit |
| :--- | :--- | :--- |
| **Suspend execution** | *(none)* | Pauses target ranks/threads (omitting this keeps the event point non-stopping). |
| **Log message** | Log format template | Evaluates `{expr}` placeholders across hit ranks and appends output to the debug log. |
| **Capture stack** | *(none)* | Records unwound per-rank call stacks in **Hit History**. |
| **Create checkpoint** | Rolling retention limit | Captures a per-rank Copy-on-Write process checkpoint (requires an active PID safety evaluation). |
| **Capture memory** | Address expression & byte count | Snapshots a memory range on the hit rank(s) into **Snapshots**. |
| **Execute Lua script** | **Script File** (`.lua` path + `Browse...`) or **Inline Code** | Runs an external `.lua` file or inline snippet inside GridLock's LuaJIT runtime with access to `gl.dbg`, `gl.mpi`, and `gl.ui` (see [Lua API](Lua-API)). |
| **Run debugger commands** | GDB/MI or LLDB commands | Dispatches raw debugger commands on the hit rank(s). |
| **Enable / Disable event point** | Target Event Point ID | Chains dependent event points dynamically as execution progresses. |
| **Notify user** | Notification message | Raises an inline status notification when the event point triggers. |

#### Running External `.lua` Scripts on Event-Point Hits

When **Execute Lua script** is checked in either the **Create Event Point** dialog or the Execution Control Center's **Actions** tab, select **Script File** and choose a `.lua` file via **`Browse...`** (for example, a custom matrix or solver visualizer) or switch to **Inline Code** for short expressions. Combining **Execute Lua script** with **Suspend execution** unchecked turns any source line or library symbol into a zero-recompile visual probe that samples rank state and continues automatically.

#### Timepoints (Line-to-Line Per-Rank Timing & Skew Analysis)

Select **Timepoints** under `EVENT POINTS` in the **Execution Control Center** (`Ctrl+Shift+B`) or choose **Timepoint** in **Create Event Point** to measure elapsed wall-clock execution time between a paired **`Start location`** and **`End location`** (`file:line` or symbolic function name) per MPI rank:

* **Non-Stopping Default & `Log message` Output:** Timepoints leave **Suspend execution** unchecked by default so hitting `T0`/`T1` records per-rank monotonic timestamps (`TimepointTracker`) and auto-continues without halting execution. Enabling **Log message** in the **Actions** tab commits edits immediately and expands `{rank}`, `{file}`, `{line}`, `{id}`, `{point}` (`T0`/`T1`), and `{dt}` into **Hit History**, **Timing Metrics**, and **Program Output**.
* **Resizable Popup, Vertical Split & Multi-Run Persistence:** The floating **Execution Control Center** popup can be resized freely (with its dimensions persisted across open/close cycles) and separates the Event Points table from the lower detail card with a draggable vertical splitter. All `TM-*` timepoint definitions persist across stop/re-run cycles in `.gridlock/workspace.toml` (`[event_points]`) and re-arm automatically on every launch or attach.
* **Per-Rank Latency & Cross-Rank Skew:** Selecting a Timepoint reveals the **Timing Metrics** tab inside `ExecutionControlDock` with per-rank `Last (ms)`, `Min (ms)`, `Avg (ms)`, `Max (ms)`, `Samples`, cross-rank `Skew %` (`(max - min) / avg * 100`), unmatched re-entry warnings, and a **Reset Stats** button.
* **Inline `AnchorStore` Timing Lenses & Lua API:** With **Show inline timing lens at End target** enabled, GridLock attaches an end-of-line virtual-text extmark summarizing latency across ranks (e.g., `// time: avg 14.2 ms | r0: 12.1 ms .. r5: 19.8 ms`). Scripts can query live timepoint statistics via `gl.dbg.timepoints()` / `gl.mpi.timepoints()` (see [Lua API](Lua-API)).

* **Symbolic & Pending Shared-Library Breakpoints (`-break-insert -f`)**: Click **`Add Function Breakpoint`** in the **`Breakpoints`** dock (or choose **`Debug -> Add Function Breakpoint...`**) and enter any C/C++/Fortran/MPI symbol (e.g. `MPI_Allreduce`, `Hypre_BoomerAMGSetup`, `__cxa_throw`, `PetscError`). Symbols in not-yet-loaded `dlopen` libraries display a **`<PENDING>`** badge and resolve automatically to `0x...` + `file:line` when mapped.
* **Zero-Recompile Tracepoints / Non-Stopping Logpoints**: Enable **`Logpoint:`** in `ConditionalBreakpointDialog`, right-click inside `BreakpointsDockWidget` -> **`Add Logpoint...`**, or call `gl.dbg.add_breakpoint(target, { log_expr = "...", on_hit = ..., auto_continue = true })` from Lua. Logpoints render as a **hollow diamond** in `EditorGutter`, interpolate `{expr}` across every hitting MPI rank into **`Program Output`** (`[LOGPOINT Rank r] ...`) or Lua callbacks/2D canvases, and automatically issue `-exec-continue` without flashing stopped UI state.

### Signal Disposition Matrix (`Ctrl+Alt+S`), Execution Scope & Per-Rank CoW Checkpoints (`Ctrl+Alt+K`)

* **Embedded Execution Control Center Pages (`Ctrl+Shift+B`)**: Switch between **Signal Disposition** (interactive `Stop`/`Print`/`Pass` POSIX signal matrix bound to the active coordinator), **Execution Scope** (MPI lockstep vs. focused rank stepping and GDB `set scheduler-locking` mode `off`/`step`/`on`), **Checkpoints**, **Snapshots**, **Hit History**, and **Groups & Presets** without leaving `ExecutionControlDock`.
* **Signals & Catchpoints (`Ctrl+Alt+S`, GDB only)**: Configure `Stop`/`Print`/`Pass` per POSIX/HPC signal (`HPC Quiet Defaults` / `Trap Faults`) and install C++ `throw`/`rethrow`/`catch`, Linux syscall (`mmap`, `openat`, `futex`, `clone3`, ...), and `dlopen`/`dlclose` catchpoints. Signal-disposition and catchpoint operations require the **GDB** backend (`LLDB-DAP` equivalents are currently empty stubs).

### Debugger Backend Parity Matrix (`GDB/MI` vs `LLDB-DAP`)

| Capability | `GDB/MI` (`GdbRankCoordinator`) | `LLDB-DAP` (`DapCoordinator`) | Notes |
| :--- | :--- | :--- | :--- |
| Parallel launch & process attach | Supported | Supported | Both validate launch environment and attach single or multi-process targets. |
| Stepping (`continue`, `pause`, `stepOver`, `stepInto`, `stepInstruction`) | Supported | Supported | `DapCoordinator` maps stepping requests directly to DAP commands. |
| Source & address breakpoints | Supported | Supported | Both sync file breakpoints and support address breakpoints. |
| Hardware data watchpoints | Supported | Supported | DAP uses `dataBreakpointInfo` + `setDataBreakpoints` (`read`, `write`, `readWrite`). |
| Stack, threads, scopes, variables, eval, memory read | Supported | Supported | Both populate **Call Stack**, **Variables**, **Evaluator**, and **Memory View**. |
| Variable & register writes | Supported | Supported | DAP uses `setVariable` (fallback `expr <name> = <val>`) and `register write <reg> <val>`. |
| Signal dispositions (`Stop` / `Print` / `Pass`, `info handle`) | Supported | **Unavailable** (no-op stub) | `setSignalDisposition` and `requestSignalDispositions` are empty in `DapCoordinatorRequests.cpp`. |
| Catchpoints (`throw`, `rethrow`, `catch`, `syscall`, `dlopen`) | Supported (up to 256 tracked) | **Unavailable** (no-op stub) | `insertCatchpoint` and `removeCatchpoint` are empty in `DapCoordinatorRequests.cpp`. |
* **Per-Rank Process Checkpoints (`Ctrl+Alt+K` & `CheckpointPage`)**: Copy-on-Write (`fork`) snapshots operate **per individual rank process** (distinct from coordinated distributed MPI job snapshots). Before a live rank PID is attached, the safety banner reports a neutral **`Not Evaluated`** state (never `SAFE`); once attached, `/proc/[pid]/fd` and `/proc/[pid]/maps` are scanned for IPC/SHM/RDMA/GPU hazards. Event points configured with `Create checkpoint` automatically trigger per-rank snapshots through `CheckpointManager` with a configurable **rolling per-rank retention cap** so periodic iteration checkpoints never exhaust memory.
* **Hardware Data Watchpoints**: Right-click any variable in **`Variables`** -> **`Watch Memory Write`**, **`Watch Memory Read`**, or **`Watch Memory Read/Write`**, or create one via **`+ New Event Point`** (`EventPointEditorDialog`) or `gl.dbg.add_event_point(...)`.

---

## 6. Right-Side Inspection Docks, SysV ABI Register Decoding, Bottom Rail, and GDB Console

### Right-Side Docks

* **`Variables` (`VariablesDockWidget`)**: Sortable `Name | Value | Type` tree with `Scope:` rank selector, live `-gdb-set var` scalar editing, lazy struct/`std::vector` expansion, coral (`#f38ba8`) mutation highlights, automatic floating-point diagnostic badges (`[NaN]`, `[±Inf]`, `[SUBNORMAL]`, `[FP16-RANGE]`, `[BF16-TRUNC]`) and narrowing-cast tooltips, automatic unpacking of compiler-outlined OpenMP structs (`.omp_data_i`, `.omp_data_s`, `.omp_data_o`) into top-level rows tagged `[shared]` / `[private]` / `[firstprivate]` / `[threadprivate]`, plugin type visualizers (`gl.dbg.register_type_visualizer`), and right-click handoff to `WATCH`, `PointerGraphDialog`, `ArrayPlotDialog`, or `MemView`. On assembly frames or frames with zero DWARF locals, automatically appends a collapsible **`[Registers & ELF Symbols]`** group showing live architecture GPRs/flags, `.symtab`/`.dynsym` ELF data symbols with memory word previews, and top-of-stack words (`[rsp + 0x00]`..`[rsp + 0x38]`) with one-click **Jump in MemView**, **Track Across Ranks in Differential Grid**, and **Add Typed Watch...** actions.
* **`Registers` (`RegisterView`), Floating-Point Traps & SysV AMD64 ABI Argument Decoding**:
  * Pins `rip`, `rsp`, and `rbp` at the top, highlights mutated registers in bold red, and supports in-place `-gdb-set $reg=...` editing.
  * Provides hardware `SIGFPE` trap checkboxes (`FE_INVALID`, `FE_DIVBYZERO`, `FE_OVERFLOW`, `FE_UNDERFLOW`) dispatching GDB `feenableexcept`/`fedisableexcept` plus live x86-64 `MXCSR` (`FTZ`/`DAZ`) and ARMv8-A `FPCR` (`FZ`) subnormal flushing audits highlighting the faulting source line and SIMD vector lane on `SIGFPE`.
  * When stopped on a `call` instruction or function prologue on x86-64 Linux, `SysVAmd64AbiDecoder` displays decoded System V AMD64 calling-convention roles directly alongside registers (**`rdi` = `arg#1`**, **`rsi` = `arg#2`**, **`rdx` = `arg#3`**, **`rcx` = `arg#4`**, **`r8` = `arg#5`**, **`r9` = `arg#6`**, **`rax` = `ret`**, **`xmm0..xmm7` = `fp_arg#1..8`**), matched against DWARF parameter names/types when available.
  * Right-click any pointer-valued register (or click **`Cast Address as Type...`** in the ABI header) and enter a type such as `Particle` or `mfem::Vector` to open `(Type*)0x...` directly in **`Memory View`** and pin the typed expression in **`Variables`**.
* **Suckless ZEN Editing Mode (`Ctrl+Alt+Z`)**: Toggle via **`View -> ZEN Editing Mode`**, `Ctrl+Alt+Z`, or the Command Palette to snapshot and hide all surrounding docks, toolbars, menu bar, and status bar for full-viewport code editing, restoring the exact previous layout on exit (`Ctrl+Alt+Z`, or `Escape` when Vim mode is inactive / in Normal mode).
* **Headless CI Batch Mode & Localhost MCP Server**: Run non-interactive verification pipelines via `gridlock --batch` (emitting SARIF v2.1.0, JUnit XML, or JSON) or connect MCP agents over `gridlock --mcp-stdio` and the opt-in **`Tools -> Enable Localhost MCP Server (127.0.0.1 SSE)`** toggle (read-only by default; configurable in **`Preferences -> Debugger`**). See [CLI Batch Mode and MCP Server](CLI-and-Automation).
* **`WATCH` (`DifferentialGrid`)**: Cross-rank expression matrix (`Rank 0 .. Rank N-1`, up to `256` single-host ranks) highlighting minority-consensus outliers in light red, plus **OpenMP Team-Thread mode** (`R<rank> / T0..T<N-1>`) triggered via right-click **`Track Across OpenMP Team Threads`** in `Variables` to compare `private`/`firstprivate` values across team threads.
* **`Symbols` (`SymbolsDockWidget`)**: Tabified alongside **`Variables | Registers | Watch`** in the upper-right inspection group (`Variables` active by default). Houses live-filtered, sortable **`Symbols`** (ELF64 `STT_FUNC`/`STT_OBJECT` names, addresses, and sizes) and **`Strings`** (`.rodata`/`.dynstr` printable strings) tables with direct jump-to-address seeking.
* **`CALL STACK`**: OS/OpenMP **`Thread:`** selector with correlated hybrid `Rank -> Team -> OMP` context, **`Single` / `Merged Tree`** STAT-style prefix trie, **`Hide OMP`** runtime frame collapsing (`__kmpc_fork_call`, `GOMP_parallel`, `gomp_thread_start`, `GOMP_*`, `__kmp_*` in both Single and Merged Tree modes), and right-click **`Force Early Return...`**.
* **`Breakpoints` (`BreakpointsDockWidget`)** & **`Server Rack`**: Unified line/symbolic/logpoint table (supporting `OpenMP Thread (tid == K)` predicates in `ConditionalBreakpointDialog` and `OpenMP Parallel Enter/Exit`, `Barrier Stall`, and `Lock Contention` triggers in `EventPointEditorDialog`) and compact `RANK 0 .. N-1` blade grid capped at `256` single-host ranks (see [Server Rack View](Server-Rack-View)).

### Bottom Tool-Window Icon Rail & GDB Console Readline

| Rail Button | Shortcut | Hosted Bottom Tabs |
| :--- | :---: | :--- |
| **`Build`** *(Workspace)* | `Ctrl+B` / `Ctrl+Shift+F` | **`Build`** (compiler output + structured error table), **`Code Diagnostics`** (live `clangd` & `fortls` diagnostics with clickable **`Quick Fix`** row buttons and **`Fix All`**), **`Find in Files`** (`Ctrl+Shift+F` / `Ctrl+Shift+H`), and **`Program Output`** (see [Build, Code Diagnostics, and Find in Files](Build-and-Find-in-Files)). |
| **`Debug`** | `Alt+4` | **`GDB Console`** (`Up`/`Down` persistent `~/.config/gridlock/gdb_history`, `Ctrl+R` reverse-i-search, live `Tab` completion), **`Memory View`** (`HEX DUMP` with `(StructType*)0x...` overlays & `LIBRARY MEMORY MAP`), and **`Evaluator`**. |
| **`MPI`** | `Alt+5` | **`MPI Diagnostics`** (`Deadlock`, `Network Log`, `Collectives`, `Message Queues`, **`RMA & Requests`**, and the **`Replay: Off / Record / Enforce`** selector - see [MPI Diagnostics](MPI-Diagnostics-and-HPC-Analysis) and [MPI RMA & Deterministic Replay](MPI-RMA-and-Deterministic-Replay)). |
| **`Threading`** | - | **`OpenMP Inspector`** (`Teams & Barriers`, `Tasks & DAG`, `ICV Scopes`, and `CPU & NUMA` sub-tabs with nested OMPD/`libgomp` teams, barrier straggler jump, lock/critical deadlock banner, `MPI_Init_thread` correlation badges, `depend(in, out, inout)` task DAG, and single-host `/proc` CPU/NUMA pinning - see [OpenMP Inspector](OpenMP-OMPD-Inspector)). |
| **`Terminal`** | `Alt+6` | **`Terminal`** (`QTermWidget` `xterm-256color` PTY or Qt6 fallback console). |
| **`Docs`** | `Alt+7` | **`Reference Manual`** (`F1`, Zeal `.docset` + `man -Thtml`) and **`Package Manager`** (`spack`, `dnf`, `pacman`, `apt`, `zypper`, `rpm`). |

---

## 7. Git Workbench & `VCS` Menu Workflow

1. **Open the Git Dock:** Use the bottom-rail **Git** icon, **`VCS -> Open Git Dock`**, **`View -> Git Panel`**, or Command Palette **`Git: Open Panel`**. On `master`, the dock exposes **8** focused tabs: **`Changes`**, **`Stashes`**, **`Graph`**, **`Reflog`**, **`Bisect`**, **`Branches`**, **`Worktrees`**, and **`Notes`** (with a compact **`More...`** menu for `Patches & Email...` and `Plumbing...`).
2. **Stage Changes, Stash & Resolve Conflicts:** Open **`Changes`** to review diffs and stage or revert selected hunks (selection and diff scroll position persist across status refreshes). Use **`Stashes`** (or **`VCS -> Stash Changes...`** / **`Pop Stash`**) for temporary work, or **`VCS -> Resolve Merge Conflicts...`** to jump straight to the first conflicted file in the resolver (which prompts for confirmation before destructive overwrites).
3. **Inspect History, Recover & Sync:** Open **`Graph`**, **`Reflog`**, or **`Bisect`** (or Command Palette **`Git: Show Reflog`**) to inspect commits, recover detached or deleted refs from reflog, and run interactive bisect. Use **`VCS -> Fetch`**, **`Pull`**, and **`Push`** for async remote operations.
4. **Maintenance & Safe Cleanup:** **`VCS -> Clean Preview...`** runs a dry-run (`git clean -ndx`) before deleting untracked files. **`VCS -> Run Garbage Collection / Fsck`** asks for confirmation before running `git gc --auto` and `git fsck --no-progress`.
5. **Repository Detection & Private Ignores:** `GitRepoLocator::findWorkTreeRoot(...)` resolves active `.git` directories and worktree `gitdir:` files; **`VCS -> Init Repository...`** is disabled when already inside a Git repository. Manage private per-repo ignore patterns in **Edit -> Preferences -> Git** under **Local Ignore Patterns (`.git/info/exclude`)**, which writes to `<commonGitDir>/info/exclude` without modifying tracked `.gitignore` files.

---

## 8. Quick Shortcut Summary

See [Keyboard Shortcuts and Quick Reference](Keyboard-Shortcuts-and-Reference) for the complete categorized tables covering execution (`F5`, `F6`, `F10`, `F11`, `Shift+F11`, `Ctrl+F10`, `Ctrl+Shift+F10`), Search Everywhere & AST outline (`Double Shift`, `Ctrl+P`, `Ctrl+Shift+O`, `Ctrl+Shift+P`), native editor selection & splits (`Ctrl+D`, `Shift+Alt+Drag`, `Ctrl+Shift+Alt+Up/Down`, `Alt+Up/Down`, `Ctrl+\`), view modes & perspectives (`Alt+1..3`, `Alt+4..7`, `Ctrl+Alt+D`, `Ctrl+Shift+Alt+3/4`), and floating tools (`Ctrl+Alt+P/C/G/S/K`).
