# GridLock v0.17 Roadmap

GridLock **`v0.17`** focuses on internal memory-layout hardening, C99 Plugin ABI `v2.0` / PMPI SHM `v5` alignment optimization, unified vector iconography, and non-AI code-editing ergonomics for C, C++, and Fortran workflows.

> For released features through **`v0.16.0`**, see [CHANGELOG.md](../CHANGELOG.md) and [hpcdebug.com](https://hpcdebug.com).

---

## Completed in `v0.17`

- [x] **LP64 Memory Alignment, C99 Plugin ABI `v2.0` & PMPI SHM `v5` Optimization** - Replaced unaligned ELF pointer casts with bounds-checked `std::memcpy`, aligned the `LD_PRELOAD` bootstrap buffer to 16 bytes, bumped PMPI shared memory to `v5` (`gridlock_pmpi_comm_entry_t` `1160 B -> 1152 B` and 3-cache-line header isolation), isolated contended atomics/mutexes on 64-byte cache lines, zeroed implicit padding across C99 Plugin ABI `v2.0` structs (`gridlock_draw_cmd_t` `72 B -> 64 B` + explicit `_pad` fields), reordered 67 hot-path and core C++ structs/classes (`EventPointSpec` `552 B -> 512 B`, `HitHistoryRecord` `-32 KiB`), and added LP64 `static_assert` layout verification.
- [x] **Unified Vector Icon System via QtAwesome (Font Awesome 7)** - Integrated `Gamecreature/QtAwesome` (Font Awesome 7 glyph fonts) into `ThemeManager` (`ThemeManager::faIcon` / `iconForRole`) with a dynamic `QIconEngine` for crisp HiDPI vector icons across toolbars, menus, docks, file trees, and dialog controls with live dark/light theme and disabled-state tinting alongside custom HPC/MPI/NUMA SVG badges (`ThemeManager`, `MainWindowToolbarLayout`, `MainWindowDocksPanelsMenu`, `third_party/QtAwesome`).
- [x] **LSP Code Actions & Quick Fixes (`textDocument/codeAction`)** - Added `textDocument/codeAction` and `codeAction/resolve` support for `clangd` and `fortls`, transactional multi-file `WorkspaceEditApplier` with single-step Piece Table undo grouping and `AnchorStore` breakpoint preservation, token-anchored `LspDiagnosticHoverCard` actions, and `Alt+Enter` / Vim `ga` quick-fix popup menus (`WorkspaceEditApplier`, `LspCodeActionPopup`, `SourceCodeView`).
- [x] **Bottom Code Diagnostics Dock & Clean Debugging Gutter** - Dedicated the editor gutter exclusively to debugging and code structure (breakpoints, tracepoints, execution arrow, rank pills, line numbers, folds) while aggregating live `clangd` and `fortls` diagnostics into a bottom **Code Diagnostics** dock (`All`, `Errors`, `Warnings`, `Info/Hints` filters, instant search, click/Enter jump, inline `Fix`) and clickable status-bar counter pill (`CodeDiagnosticsPanel`, `MainWindow`).
- [x] **LSP Inlay Hints (Type & Parameter Annotations)** - Implemented `textDocument/inlayHint` with `workspace/inlayHint/refresh` and monotonic cancellation, rendering non-destructive rounded type and parameter pills in `EditorViewport` with accurate screen-to-buffer hit-testing, `Preferences -> Editing` / `View -> Show LSP Inlay Hints` toggles, and ZEN / debugger-lens overlap suppression (`LspInlayHintTypes`, `EditorViewportInlayHints`).
- [x] **LSP Signature Help & Overload Parameter Popup** - Active parameter overload popup triggered when typing `(` or `,` inside C/C++/Fortran function and template calls with active argument highlighting and anti-overlap positioning (`textDocument/signatureHelp`, `LspSignaturePopup`, `LspCompletionPopup`).
- [x] **LSP Call Hierarchy & Type Hierarchy Explorer** - Interactive lazy-loading tree view of incoming callers, outgoing callees, and C++ base/derived class inheritance hierarchies with recursive cycle detection (`textDocument/prepareCallHierarchy`, `prepareTypeHierarchy`, `HierarchyExplorerWidget`).
- [x] **LSP Semantic Token Modifiers & Inactive `#if 0` Dimming** - Dimming preprocessor-disabled `#ifdef` / `#if 0` blocks from `compile_commands.json` flags and styling deduced `auto`, virtual methods, and mutable reference parameters distinctly (`textDocument/semanticTokens`, `textDocument/inactiveRegions`, `EditorViewportSemanticTokens`).
- [x] **AST & Preprocessor Code Folding (with Vim Fold Motions)** - Collapsible gutter fold markers for functions, namespaces, loops, `#region` blocks, and multi-line comments integrated with Vim `za`, `zo`, `zc`, `zM`, and `zR` motions (`TreeSitterService`, `EditorViewport` gutter folds, `VimMotionEngine`).
- [x] **Deterministic Code Formatting (`clang-format` & `fprettify`)** - Format Document (`Ctrl+Shift+I`), Format Selection (`Ctrl+K Ctrl+F`), Vim `:Format` / `=`, and optional Format-on-Save honoring `.clang-format` and `fprettify` with minimal line-diff edits and `AnchorStore` breakpoint preservation (`CodeFormatterService`, `AnchorStore`).
- [x] **Header / Source Switching (`Alt+O` / `:A`)** - One-key toggle between `.h`/`.hpp` headers and `.cpp`/`.c` implementation files via `clangd` `switchSourceHeader` with workspace `include/` <-> `src/` mirror fallback and Vim `:A` / `:AV` / `:AS` commands (`HeaderSourceSwitcher`, `EditorTabManager`).

---

## Planned & In Progress (`v0.17`)

### Editor Ergonomics, Navigation & Source Control
- [ ] **Parameter-Placeholder Snippets & Live Templates** - Tab-stop snippet expansion (`forr`, `omp_par`, `mpi_init`, `struct`, Doxygen comments) with `Tab` and `Shift+Tab` placeholder jumping in Insert mode (`EditorViewport` snippet tab-stops, `LspCompletionPopup`).
- [ ] **Git Gutter Diff Indicators, Hunk Popovers & Inline Blame** - Background git diff worker rendering added/modified/deleted gutter bars, inline hunk preview/revert popovers, and subtle current-line commit/author blame annotations (`QtConcurrent` git diff/blame worker, `EditorViewport` gutter).
- [ ] **Split Editor Panes (`:vsp` / `:sp`) & Jump-List History (`Ctrl+O` / `Ctrl+I`)** - Side-by-side and stacked editor splits for viewing multiple files or inline buffer diffs alongside browser-style `Ctrl+O` / `Ctrl+I` cross-file cursor jump history (`EditorSplitContainer` `:vsp`/`:sp`, `CursorJumpHistory`).
