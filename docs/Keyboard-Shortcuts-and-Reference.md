# Keyboard Shortcuts and Quick Reference

Compact lookup reference for GridLock execution controls, Search Everywhere scopes, central view modes, native editor multi-cursor/AST shortcuts, floating diagnostic windows, breakpoint/tracepoint actions, Plugin Playground & modal keymaps, GDB console readline bindings, and disassembly/CFG navigation.

> [!TIP]
> Every global and editor binding listed below can be re-recorded interactively in **Edit -> Preferences -> Keybindings** (`KeySequenceRecorderWidget`), and toolbar button order/spacing can be customized in **Preferences -> Appearance -> Toolbar**.

---

## 1. Global Execution and Stepping Controls

| Shortcut / Control | Action | Backend Command | Scope |
| :--- | :--- | :--- | :--- |
| `Alt+R` / **`▶ Run`** | Launch parallel debug session (with pre-launch build & `+x` guard) | MPMD `mpirun` + GDB/MI3 or DAP `launch` | Global |
| `F5` / **`▶ Cont`** | Continue execution (`All Ranks` or focused `Rank k`) | `-exec-continue` / DAP `continue` | Global |
| `F6` / **`⏸ Pause`** | **Pause All Ranks** (`haltAll`) or focused rank | `-exec-interrupt` / `SIGINT` | Global / Toolbar |
| `F10` / **`Over`** | Step Over source line (or Switch Header/Source when idle) | `-exec-next` / DAP `next` | Global / Editor |
| `F11` / **`Into`** | Step Into function call | `-exec-step` / DAP `stepIn` | Global |
| `Shift+F11` / **`Out`** | Step Out of current function frame | `-exec-finish` / DAP `stepOut` | Global |
| **`Into ▾ -> Step Instruction`** | Step Into one machine instruction (`stepi`) | `-exec-step-instruction` | Toolbar / Disassembly |
| `Ctrl+Shift+F10` | Step Over one machine instruction (`nexti`) | `-exec-next-instruction` | Global (`Debug` menu) |
| `Ctrl+F10` | **Run to Cursor** (active editor line or disassembly address) | `-exec-until "<file>:<line>"` / `-exec-until *0x<addr>` | Global (`Debug` menu) |
| `Debug -> Set Next Statement / Jump...` or drag gutter `▶` PC arrow | Move execution PC with lexical scope hazard check | `-exec-jump "<file>:<line>"` / `-exec-jump *0x<addr>` | `Debug` menu / Gutter / Disassembly |
| `Debug -> Force Early Return...` or `CALL STACK` right-click | Return immediately from current frame (optional return expr) | `-exec-return [expr]` | `Debug` menu / `CALL STACK` |
| **`● REC`** / `Step Back` / `Rev Continue` | Toggle Process Record and step or continue backward | `record full`, `-exec-next --reverse`, `-exec-continue --reverse` | Toolbar |
| **`■ Stop`** / `Shift+F5` | Stop session or detach attached processes cleanly | `-target-detach` / terminate | Global (`MainWindow`) |

---

## 2. Search Everywhere, Navigation, and Perspectives

| Shortcut / Prefix | Action | Scope |
| :--- | :--- | :--- |
| `Double Shift` | Open **Search Everywhere** (`All` scope with 35-line context preview) | Global (`MainWindow`) |
| `Ctrl+P` | Open **Search Everywhere** pre-focused on **`Files`** | Global (`File` menu) |
| `Ctrl+Shift+O` | Open **Go to Symbol in File** (`Symbols` `@` scope powered by `TreeSitterService` `AstOutline`) | Global (`Edit` menu / Editor) |
| `Ctrl+Shift+P` | Open **Search Everywhere** pre-focused on **`Actions`** (`>` prefix) | Global (`View` menu) |
| `Tab` / `Shift+Tab` *(in Search Everywhere)* | Cycle across `All, Files, Symbols, Text, Actions, Ranks` scope tabs | `CommandPaletteDialog` |
| `Enter` / `Ctrl+Enter` *(in Search Everywhere)* | Open selected file/symbol in active editor / split editor pane | `CommandPaletteDialog` |
| `>` / `@` / `/` / `#` *(in Search Everywhere)* | Prefix shortcuts for Actions (`>`), Symbols (`@`), Live Text Grep (`/`), and MPI Ranks (`#`) | `CommandPaletteDialog` |
| **`S` / `M` / `L` / `XL` Pill** *(in Search Everywhere)* | Cycle popup size preset (`Small`, `Medium`, `Large`, `X-Large`) | `CommandPaletteDialog` |
| `Alt+1` / `Alt+2` / `Alt+3` | Switch workspace perspective: **`SOURCE`** / **`DEBUG`** / **`BINARY`** | Global (`MainWindow`) |
| `Alt+4` / `Alt+5` / `Alt+6` / `Alt+7` | Focus Bottom Console group: **`Build / Debug Tools`** / **`MPI Telemetry`** / **`Terminal`** / **`Reference Manual & Packages`** | Global (`MainWindow`) |
| `Alt+O` | **Switch Header / Source** (`clangd` `switchSourceHeader` + workspace `include/` <-> `src/` heuristic fallback) | Global / Editor |
| `Ctrl+O` / `Ctrl+I` | Navigate backward / forward through cross-file **Cursor Jump-List History** | Editor (`CursorJumpHistory`) |
| `Ctrl+Alt+D` | Toggle side-by-side Source + Disassembly **`SPLIT`** view mode | Global (`View` menu) |
| `Ctrl+Shift+Alt+3` / `Ctrl+Shift+Alt+4` | Switch `DisassemblyView` sub-mode: **`CFG / ASM Only`** / **`Decompiler Only`** | Global (`View` menu) |
| `Ctrl+\` | **Split Editor Right** (`EditorSplitContainer`, independent scroll & cursors; also Vim `:vsp`, `:sp`, `:only`, `Ctrl+W`) | Global (`View` menu) |
| `Ctrl+M` | Maximize or restore bottom console dock height | Global (`MainWindow`) |
| `Ctrl+Shift+R` | Redock all floating dock panels back to home slots | Global (`View` menu) |
| `Ctrl+W, H` / `Ctrl+W, L` | Focus central source editor / Focus `Project / Files` dock | Global 2-key chords |
| `Ctrl+F` | Open inline Find bar in active `SourceCodeView` or `GdbConsoleWidget` | Editor / Console |
| `Ctrl+G` | Focus address/symbol seek input (`#cutterSeekBar`) | Global (`MainWindow`) |
| `Ctrl+Shift+F` | Open **Find in Files** inside the unified `#BottomConsoleTabs` panel | Global (`Edit` menu) |
| `Ctrl+Shift+H` | Open **Replace in Files** inside `#BottomConsoleTabs` (or hand off Search Everywhere `Text` query via `Ctrl+Shift+H` / `Alt+Enter`) | Global (`Edit` menu / Search Everywhere) |
| `Alt+Left` / `Alt+Right` | Navigate backward / forward in address history | Global (`MainWindow`) |
| `Ctrl+B` | Build active target (`Meson`, `CMake`, `Make`, or standalone `mpicxx`/`mpicc`) in the unified **`Build`** bottom tab | Global (`Tools` menu / Toolbar `Build`) |
| `Ctrl+,` | Open hierarchical `PreferencesDialog` (`Appearance -> Toolbar`, `Keybindings`, etc.) | Global (`Edit` menu) |
| `F1` | Look up symbol or x86_64 mnemonic under cursor in `Reference Manual` | Global / Disassembly |

---

## 3. Floating Analysis and Diagnostic Windows

| Shortcut | Window / Tool | Menu Path | Key Capabilities |
| :--- | :--- | :--- | :--- |
| `Ctrl+Alt+P` | **Attach to Process / Remote Target** (`AttachProcessDialog`) | `File -> Attach to Process...` | `/proc` MPI job grouping (`OMPI`/`PMI`/`SLURM`), `ptrace_scope` banner, `gdbserver`/`qemu-user` port ranges |
| `Ctrl+Alt+C` | **Programmer's Calculator** (`ProgrammerCalculatorDialog`) | `Tools -> Programmer's Calculator...` | Synchronized `HEX`/`DEC`/`OCT`/`BIN`, IEEE-754 `float`/`double`, `8/16/32/64-bit` width, `BSWAP`, 64-bit bit-toggle grid, radix keypad |
| `Ctrl+Alt+G` | **Array & Field Plotter** (`ArrayPlotDialog`) | `Tools -> Array & Field Plotter...` | Multi-rank 1D overlays, `start:end:stride` slicing, `Log10` scale, `Complex64/128`, 2D heatmaps, virtualized 2D/3D C/Fortran tensor tables, CSV/PNG/`gnuplot` |
| `Ctrl+Shift+B` | **Execution Control Center** (`ExecutionControlDock`) | `View -> Execution Control Center` | Unified Event Points table, `+ New Event Point` (`EventPointEditorDialog`), live filter, 5-tab property editor, Signal Disposition, Checkpoints, Hit History, and Presets |
| `Ctrl+Alt+S` | **Signals & Catchpoints** (`SignalCatchpointDialog`) | `Debug -> Signals & Catchpoints...` | Per-signal `Stop`/`Print`/`Pass` matrix (`handle <SIG>`), C++ `throw`/`rethrow`/`catch` regex, Linux syscalls (`mmap`, `openat`, `clone3`, `ioctl`), `dlopen`/`dlclose` |
| `Ctrl+Alt+K` | **Process Checkpoints** (`CheckpointDialog`) | `Debug -> Process Checkpoints...` | Copy-on-write GDB `checkpoint`/`restart`/`delete checkpoint` with `/proc/[pid]/fd` & `/proc/[pid]/maps` IPC/RDMA/GPU safety scan (`Ctrl+Shift+K` inside dialog creates snapshot) |
| Menu / Right-Click | **Pointer & Struct Graph Visualizer** (`PointerGraphDialog`) | `Tools -> Pointer & Struct Graph Visualizer...` | Sugiyama DAG layout, pinned roots, `"old -> new"` mutation diffs, `Shift+Click` card width toggle, full-value hover tooltips, double-click `Deref`, corner minimap, `2x` PNG/SVG export |
| Menu / Palette | **Struct Layout & Cache-Line Inspector** | `Tools -> Struct Layout & Cache-Line Inspector...` | DWARF field byte offsets, bitfields, `vptr` slots, alignment padding holes, 64-byte cache-line straddle warnings, greedy packed layout preview |

---

## 4. Source Editor, Breakpoint Lifecycle, and Watchpoints

| Shortcut / Gesture | Action | Notes |
| :--- | :--- | :--- |
| `Ctrl+S` / `Ctrl+Shift+S` | Save current file / Save all modified tabs (`●` indicator) | `EditorTabManager` |
| `Tab` / `Shift+Tab` | Indent / unindent selection or line by exact `tabWidth` spaces (default `4`) | `SourceCodeView` |
| `Ctrl+F` / `Ctrl+L` / `Ctrl+/` | Atomic `PieceTable` inline Find/Replace bar / Go to line / Toggle `// ` line comment | `SourceCodeView` |
| `Alt+Up` / `Alt+Down` | **Expand / Shrink Selection** along enclosing Tree-sitter AST nodes | `EditorController` / `Edit` menu |
| `Ctrl+D` / `Alt+Click` | **Add Next Occurrence** / Add arbitrary secondary cursor (`SelectionSet`) | `EditorController` / `Edit` menu |
| `Shift+Alt+Drag` / `Ctrl+Shift+Alt+Up/Down` | **Column / Rectangular Box Selection** across aligned UTF-8 columns (`O(P+K)` batch edits) | `EditorController` |
| `i`/`I`/`a`/`A`/`o`/`O`, `v`/`V`/`Ctrl+V`, `:` *(Vim mode)* | Vim modal editing, operators, macros, folds, and Ex commands (`F5`/`F10`/`F11`/`Shift+F11` pass through) | [Vim Modal Editing](Vim-Modal-Editing) |
| `<leader> ...`, `Ctrl+K ...` | Open **What-Key** chord popup (`+Debug`, `+MPI`, `+Code`, `+Snippets`, `+Window`, plus custom chords) | [Snippets](Snippets) |
| `Ctrl+Space` / `Ctrl+Q` / `F12` | Open completion popup, toggle preview drawer, or jump to definition | `clangd` / `fortls` / snippets (editor focus) |
| `Ctrl+Alt+H` | Open **Call Hierarchy** at cursor | `clangd` / `fortls` (requires source editor focus) |
| `Shift+Alt+H` | Open **Type Hierarchy** at cursor | `clangd` / `fortls` (requires source editor focus) |
| `Tab` / `Shift+Tab` *(in active snippet)* | Move forward / backward through snippet tab-stops (`Esc` exits) | [Snippets](Snippets) |
| `Alt+Enter` / Vim `ga` | Open **Code Actions & Quick Fixes** at cursor | `clangd` / `fortls` |
| `Ctrl+Shift+I` / `Ctrl+K Ctrl+F` | Format document / selection in one undo step | `clang-format` / `fprettify` |
| `Alt+B` / `Alt+G` / `]c` / `[c` | Toggle **Git Blame** gutter / open hunk diff & revert popover / jump next or previous hunk | Right-click **Git** menu |
| `Ctrl+MouseWheel` | Zoom editor font size (`6pt .. 72pt`) | Editor |
| Rebindable | Toggle code minimap visibility | **Edit -> Preferences -> Keybindings** |
| `Ctrl+LeftClick` or `DoubleClick` | Pin identifier to **Watch** grid | Editor |
| `F2` | Rename file/folder or refactor-rename symbol | File Explorer / Editor |
| `F9` / Left-Click Gutter | Toggle breakpoint at cursor or clicked line | Editor |
| Right-Click Gutter | Open **Conditional Breakpoint** popover | Editor |
| `Shift+Right-Click` Gutter | Open quick gutter menu (Disable/Enable, Temporary, Run to Cursor, Jump) | Editor |
| Uncheck **Enabled** (popover) | Disable breakpoint without losing its condition, rank filter, or ignore count | Gutter shows hollow ring |
| **Remove Breakpoint (F9)** | Delete breakpoint | **Conditional Breakpoint** popover |
| **Temporary (one-shot tbreak)** | Break once, then auto-remove on hit | Dashed ring with `T` badge |
| **Logpoint** (popover / **Add Logpoint...**) | Log `{expr}` across hitting ranks and auto-continue without stopping | Hollow diamond badge |
| **Debug -> Add Function Breakpoint...** | Break on a symbol or pending shared-library function | Also in **Breakpoints** dock |
| **Debug -> Break on Function Regex (rbreak)...** | Break on functions matching a regex pattern | Also via Search Everywhere `> rbreak` |
| **GDB Commands on Hit** (popover) | Run multi-line GDB commands when hit (clear box to remove) | **Conditional Breakpoint** popover |
| **Execution Control Center...** (popover) | Open **Execution Control Center** (`Ctrl+Shift+B`) focused on this breakpoint | Commits staged popover edits |

---

## 5. GDB Console Readline & Embedded Terminal Shortcuts

| Shortcut | Behavior |
| :--- | :--- |
| `Up` / `Down` | Navigate deduplicated persistent command history (`~/.config/gridlock/gdb_history`), restoring unsent draft text when returning to the bottom |
| `Ctrl+R` | Open inline `(reverse-i-search)` bar; type to filter history live, press `Ctrl+R` again to cycle older matches |
| `Tab` / `Right` / `Left` / `Enter` *(in reverse search)* | Accept the matched history entry into the command line (`Enter` accepts and executes) |
| `Esc` / `Ctrl+G` *(in reverse search)* | Cancel reverse search and restore the original input text |
| `Tab` *(in `GdbConsoleWidget`)* | Query GDB `complete <prefix>` (with local fallback across common commands) and open the completion popup |
| `Ctrl+Shift+C` / `Ctrl+Shift+V` *(in `Terminal`)* | Copy selected PTY text / Paste clipboard into `TerminalDockWidget` (smart `Ctrl+C` copies when text is selected and sends `SIGINT` otherwise) |

---

## 6. Disassembly and 2D CFG Controls (`DisassemblyView`)

| Shortcut / Gesture | Action | Mode |
| :--- | :--- | :--- |
| `Space` | Toggle between Linear Assembly and 2D Control Flow Graph (`CfgGraphView`) | `DisassemblyView` |
| `Ctrl+Alt+D` | Toggle pinned side-by-side Source + Assembly (`DisassemblyView`) split across all perspectives | Global (`View` menu) |
| `Ctrl+Alt+Shift+R` | Run / Reload active Lua or C99 tab in the **Plugin Playground** (`-Dplugin_playground=true`); `Ctrl+Shift+R` is reserved for Redock | `PLAYGROUND` / Editor |
| `<leader>...` / `Ctrl+K ...` | Modal & multi-stroke chorded keymaps registered via `gl.keymap.set`, `gl.keymap.register_group`, and `gl.keymap.bind_snippet` (automatically surfaced in `WhatKeyPopup`) | `KeyChordDispatcher` |
| `Space` + Left-Drag / Middle-Drag | Pan the 2D CFG canvas | 2D CFG |
| `Left` / `Right` / `Home` | Pan CFG horizontally (`±48px`) / Snap viewport back to active basic block | 2D CFG |
| `X` | Open `XrefInspectorDialog` (`XREFS TO` and `XREFS FROM`) for selected address | `DisassemblyView` |
| `Alt+P` | Patch instruction at active address (default `nop`) and update ELF64 image | `DisassemblyView` |
| Right-Click Instruction | `Run to Instruction Address`, `Jump / Set PC to Address`, `Open Address in Programmer's Calculator`, `Seek in Memory View`, `Inspect Cross-References (X)`, `Lookup in Reference Manual (F1)`, `Toggle Bookmark`, `Patch Instruction` | Linear / CFG |

> [!WARNING]
> **Binary Patching (`Alt+P`)**: Patching instructions updates the loaded ELF64 image buffer and marks the site `; [PATCHED]`. Use right-click **`Revert All Patches`** to restore original bytes before calling `savePatchedBinary` if an instruction replacement changes branch offsets or byte lengths unintentionally.


---

## 7. CLI Launch & Attach Automation Flags

| Flag | Validation / Format | Effect |
| :--- | :--- | :--- |
| `--ranks <N>` / `-np <N>` | Integer `1..4096` (interactive) / `1..256` (headless) | Parsed up to `4096` interactively, then clamped to `256` (`kMaxMpiRanks`) by the toolbar, analyzers, and PMPI SHM buffer. `--batch` and `--mcp-stdio` reject values outside `1..256` at parse time. |
| `--attach <pid>` | Positive integer `> 0` | Validated and shown in a startup status-bar message only (does not attach automatically; use **File -> Attach to Process...**). |
| `--remote <host:port>` | Non-empty host + port `1..65535` (supports `[::1]:port`) | Validated and shown in a startup status-bar message only (does not connect automatically; use **File -> Attach to Process...**). |
| `--core <file>` | Readable regular file | Validated and shown in a startup status-bar message only (does not load the core dump automatically). |
| `--session <name>` | `[A-Za-z0-9][A-Za-z0-9._-]*` (no `/` or `..`) | Restores `.gridlock/sessions/<name>.toml` on startup. |
| `--config-dir <path>` | Writable directory path | Isolates `config.toml`, `plugins/`, and `init.lua` to `<path>` without touching `~/.config/gridlock`. |
| `--export-mi-trace <file>` | Writable file path | Exports a sanitized GDB/MI3 session transcript to `<file>`. |
| `--verify-plugin <path>` | Compiled `.so` plugin path | Loads and runs headless `PluginVerifier` symbol, ABI `v2.x` (`major == 2` + `struct_size`), and lifecycle checks with a mock 2-rank session (`0` on `[PASS]`). Verify trusted binaries only. |
| `--args <arg1 ...>` / `-- <arg1 ...>` | Trailing inferior arguments | Forwards all trailing tokens verbatim to the target executable without colliding with GridLock flags. |
