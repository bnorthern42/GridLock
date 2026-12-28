# Developer Architecture and Testing

GridLock is written in C++23 (`-Wall -Wextra -Wpedantic`) on Qt 6 Widgets (maintaining **Qt 6.8.2** API compatibility; never use Qt 6.9+ APIs such as `setAccessibleIdentifier()`) with **Bazel** (`BUILD.bazel` + `bazel/*.bzl`) as the primary CI, release packaging (`.github/workflows/release.yml`), and developer test runner (**185** `cc_test` targets), **CMake** (`CMakeLists.txt`, **193** CTest targets) as the first-class end-user build system, and **Meson** (`meson.build`, `>= 1.3.0`, **189** test targets) supported for source builds. Every `.h`, `.hpp`, `.c`, and `.cpp` file under `include/`, `src/`, `plugins/`, and `tests/` must remain strictly under **950 lines** (see `agent.md` and `AGENTS.md`). For GridLock's required C++23 language/library idioms and Qt 6 ownership, threading, and HiDPI layout invariants, see the companion [C++23 Concepts & Qt 6 Developer Reference](Cpp23-and-Qt6-Developer-Reference).

---

## 1. Repository Layout & CLI Entry Points

```text
GridLock/
├── BUILD.bazel                     # Thin root Bazel entry point loading domain macros from bazel/*.bzl
├── bazel/                          # Modular Starlark rules: common.bzl, libs_core.bzl, libs_ui.bzl, apps_and_plugins.bzl, tests_core.bzl, tests_ui.bzl
├── CMakeLists.txt                  # First-class end-user CMake build definition (>= 3.25)
├── meson.build                     # Supported Meson build definition (use meson test --list)
├── meson_options.txt               # Build options (-Dtreesitter, -Dlua, -Dplugin_playground, -Dcapstone, -Dlibdw, etc.)
├── agent.md                        # Architectural invariants, build rules, and < 950-line ceiling
├── include/gridlock/               # Pre-1.0 pure-C99 Plugin ABI v2.2 headers (0x00020002u, 11 sub-tables) + header-only plugin_cpp_helpers.hpp
├── plugins/
│   ├── gridlock_lua/               # Optional Tier-2 Lua / LuaJIT scripting host (libgridlock_lua.so, zero core linkage)
│   └── examples/                   # Reference C99 (sparse_matrix_viz, lang_pack_template) & Lua (mpi_workflow_lua) plugins
├── examples/plugins/               # Standalone out-of-tree C++23 ABI v2.2 plugin example (domain_mesh_probe)
├── external/
│   ├── Qt-Advanced-Stylesheets/    # Submodule providing dynamic SVG/QSS theming (libqtadvancedcss)
│   └── tomlplusplus.wrap           # Meson wrap fallback for toml++ 3.4.0
├── resources/                      # Qt .qrc bundles (icons, Nerd Font glyphs, base stylesheets)
├── scripts/                        # init_plugin.lua, build_deb.sh, prepare_mkdocs_from_wiki.py, build_appimage.sh, capture_ui.sh
├── tutorial/                       # 14 bundled C, C++, and Fortran MPI/OpenMP tutorial targets
├── tests/                          # QtTest suites (editor/, ui/, dap/, hpc/, core/) + Python unittest suite (scripts/)
└── src/
    ├── main.cpp                    # CLI fast-path (--verify-plugin, --snapshot, --config-dir), Wayland/QPA setup
    ├── RankState.hpp               # Per-rank execution, frame, watch, and register telemetry model
    ├── automation/                 # GridLockAutomationRunner (--test-mode) and TestGenerator
    ├── core/
    │   ├── commands/               # IDebugCommand implementations (Launch, Continue, Step, Pause, etc.)
    │   ├── debugger/               # DebugStepModeController (automatic [ASM STEP] on sourceless frames)
    │   ├── editor/                 # PieceTable, MappedFileLoader (mmap), SelectionSet, EditHistory, AnchorStore, BufferEngine
    │   ├── execution_control/      # EventPointRegistry, TriggerEvaluator, ActionPipeline, HitHistoryStore, BackendCapabilities
    │   ├── hpc/                    # Organized into gdb/, dap/, lsp/, memory/, analysis/ (SysVAmd64AbiDecoder), system/
    │   ├── keybindings/            # KeyStroke, KeyBindingNode, KeyBindingTrie, KeyBindingManager, KeyBindingSerializer
    │   ├── managers/               # ConfigManager*, Session, Shortcut, Theme, Docset*, Spack (< 500 lines)
    │   ├── models/                 # VariableNode and lazy-expanding VariableTreeModel
    │   ├── org/                    # Built-in Org-mode parser (OrgDocumentParser) and static edit/link engine (OrgActions)
    │   ├── plugins/                # PluginHostBridge + IPluginSubsystem modules:
    │   │   ├── loader/             #   PluginManager, PluginManifestParser, SHA-256 trust gate, RTLD_GLOBAL
    │   │   ├── core_api/           #   CoreApiSubSystem (alloc, logs, paths, trust, defer_fn)
    │   │   ├── buffers/            #   BufferExtensionStore bound directly to BufferEngine + AnchorStore extmarks
    │   │   ├── keymaps/            #   KeymapTrieEngine, CommandRegistry (modal & chorded keymaps)
    │   │   ├── autocmds/           #   AutocmdDispatcher (priority, glob, vetoable hooks)
    │   │   ├── debugger/           #   DebuggerExtensionRegistry, TypeVisualizerBridge, eval_expr, set_breakpoint, async MI
    │   │   ├── ui_surfaces/        #   DeclarativeUiRegistry, PluginPanelModel, PluginCanvasWidget
    │   │   ├── extras/             #   MarksAndRegistersStore, PluginDiagnosticsStore
    │   │   └── playground/         #   PluginPlaygroundRunner (-Dplugin_playground=true isolated runner)
    │   ├── process/                # IProcessRunner / TrustedProcessRunner (setpgid, PR_SET_PDEATHSIG, trust/locale/timeout caps)
    │   ├── project/providers/      # IBuildSystemProvider + BuildSystemRegistry (14 built-in providers + plugin registration)
    │   ├── refactor/               # Shared AST/ScopeGraph/PatchSet core + C/C++/Fortran/Makefile/Rust/Zig/Odin/ASM providers
    │   ├── text/                   # AnsiColorParser (linear-time SGR parser & WCAG contrast solver)
    │   └── utils/                  # CliParser, SourcePathMapper, SearchEverywhereEngine, BufferRecoveryJournal, ElfBinaryInspector*
    ├── services/
    │   └── editor/                 # TreeSitterService, AstOutline, StickyScopeResolver, InlineRankLensService
    └── ui/
        ├── mainwindow/             # Cohesive < 500-line units (Toolbar, ToolbarLayout, Perspectives, Execution, Plugins)
        ├── editor/                 # EditorViewport, EditorController, EditorGutter, TextLayoutCache (QTextLayout)
        ├── input/                  # KeySequenceDispatcher (unified arbitrary-depth dispatcher; KeyChordDispatcher alias)
        ├── EditorTabManager.*      # Multi-tab, shared-BufferEngine split panes, and virtual/playground buffer coordinator
        ├── widgets/console/GdbConsoleWidget.* # 60 FPS coalesced GDB/MI console with readline history, Ctrl+R, Tab complete
        ├── dialogs/                # Organized into plotter/, graph/, calculator/, debugger/, project/, search/, preferences/, tutorial/
        ├── docks/                  # Variables, CallStack, BreakpointsDockWidget, TerminalDockWidget, 8-tab GitDockWidget, PluginReportDockWidget
        ├── views/                  # editor/ (SourceCodeView* facade, InlineFindBar), disassembly/ (CFG + Heuristic Pseudo-C), memory/, mpi/
        └── widgets/                # mpi/, console/, explorer/, playground/ (PluginPlaygroundSidebarWidget)
```

### Command-Line Flag Reference (`src/core/utils/CliParser.cpp`)

See the [CLI and Automation Reference](CLI-and-Automation) for the complete authoritative flag table (including `--config-dir`, `--ranks`, `--verify-plugin` native-code trust warning, `--test-mode`, `--batch`, `--batch-script`, `--mcp-stdio`, and `--perf-hud`).

---

## 2. Core Subsystem Architecture

### System Layer Architecture

```mermaid
flowchart TD
    Entry(["main.cpp / CliParser"]) --> MW["MainWindow (Perspectives, View Modes & Docks)"]
    MW --> Editor["EditorTabManager & SourceCodeView"]
    Editor --> BufEngine["BufferEngine (PieceTable + SelectionSet + AnchorStore)"]
    BufEngine --> TS["TreeSitterService, AstOutline & StickyScopeResolver"]
    Editor --> Viewport["EditorViewport, EditorController & EditorGutter"]
    MW --> Docks["ServerRackView, Variables, CallStack, Breakpoints, MemView, Disassembly"]
    MW --> Dialogs["ArrayPlotDialog, PointerGraphDialog, CommandPalette, Preferences"]
    MW --> Coord["IBackendCoordinator"]
    MW --> LSP["ClangdLspClient"]
    MW --> Plugins["PluginManager & PluginHostBridge"]
    Coord --> GDB["GdbRankCoordinator (GDB/MI3 + POSIX FIFOs)"]
    Coord --> DAP["DapCoordinator (lldb-dap JSON-RPC)"]
    GDB --> MPI{{"mpirun / mpiexec / Local PID / gdbserver"}}
    GDB --> Deadlock["DeadlockAnalyzer"]
    Deadlock -.-> MpiUi["MpiDiagnosticsWidget"]
    MW --> Managers[("ConfigManager, ThemeManager, SessionManager, DocsetManager")]
```

### Native Editor Engine (`src/core/editor/`, `src/services/editor/`, `src/ui/editor/`)

GridLock's source and disassembly editor stack uses zero `QPlainTextEdit`, `QTextDocument`, or `QSyntaxHighlighter` instances:

1. **`PieceTable` + `MappedFileLoader` (`src/core/editor/`)**:
   * Immutable original buffer (backed by zero-copy `QFile::map` via `MappedFileLoader` for files `>= 2 MiB`) paired with an append-only UTF-8 add buffer and a persistent balanced AVL tree storing subtree byte lengths and `\n` counts (`O(log N)` line/byte-offset queries).
   * Single-pass `std::memchr` initial newline indexing and `O(P + K)` balanced `PieceTable::apply_batch` reconstruction for multi-thousand-cursor transactions (`64+ MiB` / `1,000,000+` line buffers open, index, and render in `~50 ms`).
2. **`SelectionSet`, `EditHistory` & Unified `AnchorStore` (`src/core/editor/`)**:
   * `SelectionSet` maintains sorted, non-overlapping UTF-8 `[anchor, head]` byte selections with `Ctrl+D` next-occurrence expansion, UTF-8 column/box selection (`setBoxSelection`), and an AST byte-range stack for `Alt+Up` / `Alt+Down` structural selection.
   * `AnchorStore` tracks byte-anchored ranges across 5 categories-`Breakpoint`, `RankPC`, `Diagnostic`, `GitDiff`, and `Extmark` (EOL virtual text)-shifting anchors deterministically across edits and undo/redo (`Left` vs `Right` gravity).
   * `BufferEngine` wraps `PieceTable`, `EditHistory`, and `AnchorStore` inside `std::shared_ptr<BufferEngine>` so split editor panes (`Ctrl+\`) share one underlying buffer, undo stack, and breakpoint/extmark set while keeping independent `EditorViewport` scroll offsets and `SelectionSet` cursors.
3. **`TreeSitterService`, `AstOutline`, `StickyScopeResolver` & `InlineRankLensService` (`src/services/editor/`)**:
   * `TreeSitterService` runs asynchronously off `PieceTable::Snapshot` revisions, driving theme-aware syntax spans, instant document symbol extraction (`AstOutline` for `Ctrl+Shift+O` / `@`), `ancestorsAtByteOffset` structural selection, `StickyScopeResolver` pinned scope headers (`editor.sticky_scroll`), and automatic `2 MB` viewport-windowed highlighting on huge files. When compiled with `GRIDLOCK_HAS_TREESITTER=1` (`-Dtreesitter=auto`), it optionally loads trusted user/system grammar `.so` libraries via `<tree_sitter/api.h>` + `QLibrary` (refusing `.so` paths inside untrusted workspaces); when compiled with `GRIDLOCK_HAS_TREESITTER=0` (default Bazel build) or when a grammar is absent, it honestly reports `BuiltInLexer` (or `Plain` when `on_missing_grammar = "plain"`) using the built-in `TreeSitterLexer`.
   * `InlineRankLensService` samples referenced identifiers on active/visible source lines across stopped MPI ranks and attaches compact `// r0: iter=14 | r1..3: iter=15` EOL virtual text via `AnchorStore` extmarks.
4. **`EditorViewport`, `EditorController`, `EditorGutter` & `TextLayoutCache` (`src/ui/editor/`)**:
   * Direct `QAbstractScrollArea` viewport painting visible lines only via LRU-cached `QTextLayout` (`TextLayoutCache`), rendering sticky scope headers, multi-rank PC badges (`[R0, R2..R7]`), hollow-diamond logpoints, wavy diagnostic underlines, box/multi-cursor carets, and EOL virtual-text lenses.

### Polymorphic Debugger Coordinators (`src/core/hpc/gdb/`, `src/core/hpc/dap/`)

`IBackendCoordinator` defines a backend-agnostic Qt signal/slot contract implemented by two coordinators:

1. **`GdbRankCoordinator` (`GdbRankCoordinator.cpp`, `GdbRankCommands.cpp`, `GdbRankInspection.cpp`, `GdbMiParser.cpp`)**:
   * **Local MPMD Launch**: Allocates `/tmp/gridlock_mi_<pid>_<seq>/r<i>.{in,out}` named pipes (`mkfifo`, `0600`, `O_RDWR | O_NONBLOCK`), applies `SourcePathMapper` `-gdb-set substitute-path` rules across all ranks, and launches one `mpirun` job with `:`-separated `-np 1` GDB/MI3 clauses.
   * **Local & Remote Attach (`attachToProcesses`, `attachToRemoteTargets`)**: Attaches per-rank `gdb --interpreter=mi3` instances via `-target-attach <pid>` or `-target-select [extended-]remote <endpoint>` with `-file-exec-and-symbols`.
   * **Symbolic Breakpoints, Zero-Recompile Tracepoints & Auto-Assembly Stepping**:
     * Symbolic and pending shared-library breakpoints (`-break-insert -f <symbol>`, resolving `<PENDING>` -> `0x...` on `=breakpoint-modified` after `dlopen`).
     * Non-stopping tracepoints/logpoints (`BreakpointManager` + `gl.dbg.add_breakpoint`) evaluating `{expr}` / `log_expr` across ranks, invoking Lua/plugin `on_hit` callbacks, and resuming automatically (`-exec-continue`) without UI stop flicker.
     * `DebugStepModeController` detects sourceless stop frames (missing file/line or unmapped build path), lights the `[ASM STEP]` toolbar badge, opens the disassembly split (`m_preAutoAsmViewMode`), routes `F11`/`F10` to `-exec-step-instruction` / `-exec-next-instruction`, and restores the user's source layout when stepping back into a frame with debug symbols.
     * `SysVAmd64AbiDecoder` annotates `rdi`, `rsi`, `rdx`, `rcx`, `r8`, `r9`, `rax`, and `xmm0..xmm7` in `RegisterView` at `call` sites and function prologues, paired with one-click `Cast Address as Type...` (`(Type*)0x...`) handoff to `MemView` and `Variables`.
2. **`DapCoordinator` (`DapCoordinator.cpp`, `DapCoordinatorRequests.cpp`)**:
   * Speaks JSON-RPC 2.0 (`Content-Length` framing) to `lldb-dap` (or `lldb-vscode`), mapping 0-based `rankId` to 1-based DAP `threadId`, supporting `launch` (including newline-delimited `KEY=VALUE` environment blocks), `attach`, `setBreakpoints` (`condition`, `hitCondition`, `logMessage`), `dataBreakpointInfo` / `setDataBreakpoints`, `stackTrace`, `scopes`, `variables`, `evaluate`, `readMemory` (with `NativeMemoryReader` fast path for reads `> 1024` doubles), and `stepBack` / `reverseContinue`. `BackendCapabilities` accurately gates LLDB-DAP to supported capabilities (without advertising unsupported signal disposition, catchpoint, or symbolic-breakpoint no-ops).

> [!WARNING]
> **Coordinator & Translation-Unit Invariants (`agent.md`):** Disassembly and register queries must never run until a `*stopped` record (with valid thread/frame context) has been parsed, and every `.h`/`.hpp`/`.c`/`.cpp` file under `src/`, `include/`, `plugins/`, and `tests/` must remain strictly under **950 lines**. Always register added/moved/removed source files in all three build systems (`bazel/*.bzl`, `CMakeLists.txt`, and `meson.build`).

### Startup Performance, QSS Disk Cache & Knowledge Graph

* **Asynchronous Binary Launch & QSS Disk Cache (`ThemeManager`, `MainWindowExecution`)**: Compiled theme stylesheets from `Qt-Advanced-Stylesheets` are hashed, pruned, and cached under `$XDG_CACHE_HOME/gridlock/acss` (or `<config-dir>/cache/acss` under `--config-dir`), and binary launch avoids synchronous disassembly/symbol stalls on the UI thread.
* **Deferred Bottom-Tab Initialization**: Hidden bottom-rail tabs (**`Package Manager`**, **`Terminal`**, and **`Reference Manual`**) initialize lazily on first activation or explicit lookup (`F1`), while all builds route into the unified **`Build`** tab (`BuildDiagnosticsDockWidget`).
* **AST Knowledge Graph (`graphify-out/`)**: Developers and coding agents query `graphify` (`graphify query ...`, `graphify path ...`, `graphify explain ...`) alongside local `README.md` guides to trace cross-module dependencies before modifying translation units.

> [!NOTE]
> `graphify-out/` is a local AST knowledge-graph cache ignored in `.gitignore`. Refresh it locally after adding, moving, or splitting source files via `graphify update . --force`.

### Core Architectural Seams Added Since `v0.18.1`

1. **`IProcessRunner` / `TrustedProcessRunner` (`src/core/process/`):** Unified, mockable subprocess layer enforcing workspace trust policies, process-group isolation (`setpgid` + `PR_SET_PDEATHSIG`), safe teardown (`SIGTERM` -> grace -> `SIGKILL`), machine-parseable UTF-8 locale guards, timeouts, and bounded stdout/stderr caps. Used by Git runners (paired with `GitCommandSafety` hardened args), build/tool probes, formatters (including C99 ABI v2.2 host-exec formatters), Slurm queries, `objdump`, `cali-query`, `man`/`tldr`, and async Container/LXD/Remote target probes. Interactive PTY terminals (`TerminalDockWidget`) and long-lived debugger sessions stay outside the one-shot helper API.
2. **`IBuildSystemProvider` & `BuildSystemRegistry` (`src/core/project/providers/`):** Declarative registry replacing legacy build-tool enum switches. Ships **14 built-in providers**: `meson`, `bazel`, `cmake`, `autotools`, `make`, `single_file_mpi`, split per-language `cargo` / `odin` / `zig`, plus the top 5 core additions (`ninja`, `fpm`, `spack`, `xmake`) and opt-in trust-gated argv-only `generic_script` (`[build.generic]` in `.gridlock/workspace.toml`). Additional build systems (such as FoBiS, Waf, Qbs, Premake, GN, Buck2, PlatformIO, build2, Boost.Build, FASTBuild, OpenFOAM `wmake`, and FCM) are intentionally deferred to community C99 plugins via `host->ide->register_build_provider`.
3. **Polymorphic `IBackendCoordinator` & `IExecutionTargetProvider`:** UI docks, analyzers, MCP tools, and plugins interact strictly through `IBackendCoordinator` (zero concrete `GdbRankCoordinator*` / `DapCoordinator*` downcasts or dynamic `QObject` property backchannels outside `src/core/hpc/gdb/`), with a reusable `FakeBackendCoordinator` for zero-GDB unit tests. `IExecutionTargetProvider` powers Local, Docker/Podman, LXD/LXC, and Remote SSH/`gdbserver` execution targets.
4. **Multi-Window Ownership, Recovery, Colorization & LSP Gating:**
   * **`DockOwnershipGuard` (`src/ui/mainwindow/DockOwnershipGuard.{hpp,cpp}`):** Stamps immutable owner window IDs on docks and `DetachablePaneHost` popouts, rejects cross-window adoption via queued callbacks (preserving splitter-hosted docks), tags floating titles with `[project]` when `>= 2` windows are open, and persists layout state before teardown.
   * **`BufferRecoveryJournal` (`src/core/utils/BufferRecoveryJournal.{hpp,cpp}`):** Writes atomic `0600` workspace-scoped JSON recovery snapshots (excluding virtual/plugin buffers), restores `pendingSnapshots()` on startup after unclean exits, and clears snapshots on tab discard and clean shutdown (`markCleanShutdown()`).
   * **`AnsiColorParser` (`src/core/text/AnsiColorParser.{hpp,cpp}`) & `GdbOutputColorizer`:** Linear-time SGR parsing and WCAG contrast-enforced rendering for Build Raw Log, Build Diagnostics Table, and GDB Console.
   * **`ClangdLspClient` Gating (`src/core/lsp/ClangdLspWorkspaceSync.cpp`):** Skips workspace-open auto-launch when no C/C++ files or `compile_commands.json` exist, and routes `.cu`/`.cuh`/`.hip` to `clangd` only when a usable CUDA or ROCm/HIP SDK (or matching `compile_commands.json` / `.clangd` flags) is detected.
5. **Security & Trust Invariants:** Zero `/bin/sh -c` command interpolation, zero `::geteuid() == 0` or `OMPI_ALLOW_RUN_AS_ROOT*` / `PRTE_ALLOW_RUN_AS_ROOT*` auto-injection in `src/`, hardened Git flags (`GitCommandSafety`) in untrusted folders, `0700` private FIFO directories with symlink protection, GDB `-iex "set auto-load local-gdbinit off"` while preserving system `libstdc++` xmethods, global `plugins-lock.toml` SHA-256 verification, and explicit workspace trust gating for builds, probes, LSPs, formatters, `Ctrl+F5` workspace env vars, and plugin sync.
6. **Unified Hierarchical Keybindings & Which-Key Stack (`src/core/keybindings/`, `src/ui/input/`, `src/ui/widgets/`, `src/ui/dialogs/preferences/`):**
   * Single source of truth unifying legacy chord helpers (`KeyChordTrie` -> `KeyBindingTrie`, `KeyChordDispatcher` -> `KeySequenceDispatcher`, `WhatKeyPopup` -> `WhichKeyPopup`, keeping thin compatibility headers and zero duplicate dispatchers or popups).
   * `KeyStroke` and `KeySequence` (`std::vector<KeyStroke>`) eliminate Qt's 4-key `QKeySequence` limit; `KeyBindingNode` derives `fullSequence()` and `breadcrumbPath()` dynamically from parent pointers so drag-and-drop reparenting never leaves stale paths, while `KeyBindingTrie` synthesizes shared intermediate categories (`autoGenerated`) and prevents cycles.
   * **Modifier-Only Leader Release Machine & Emacs Protection:** `KeySequenceDispatcher` arms modifier-only leaders (`m_modCandidate`) on press and triggers them on full release only if `!m_modCandidateTainted` (any intervening non-modifier key taints the candidate so `Ctrl+Alt+*` shortcuts are never stolen). Inside Emacs mode, `shouldDeferToEmacsHandler` / `hasExplicitEmacsBindingAtRoot` defers `Ctrl+K`, `Ctrl+A`, and `Ctrl+Y` to `EmacsInputHandler` unless an explicit `Editor Emacs` binding exists.
   * **Preferences Staging, Delay Sync, Conflict Engine & Import Bounds:** `KeyBindingPreferencesPage` (`Keybindings -> Which-Key`, `Hierarchy` + `Behavior & Defaults` tabs) clones `KeyBindingTrie` for Cancel-safe staging, pauses live dispatch during recording via `KeySequenceDispatcher::ScopedPause` + `ShortcutManager::ScopedCaptureSuspend`, ingests live C99/Lua plugin commands from `CommandRegistry`, syncs `[editor].what_key_delay_ms` <-> `[which_key].popup_delay_ms` bidirectionally with `KeybindingsSettingsPage`'s `whatKeyDelaySpin`, enforces 5 conflict classes (`Valid`, `Duplicate`, `AmbiguousPrefix`, `ExistingShortcutConflict`, preference gates) and 5 `AmbiguousPrefixPolicy` strategies, and bounds JSON import/export (`kMaxImportBytes = 4 MiB`, `kMaxImportDepth = 128`, cycle/duplicate-ID checks, preserving unknown plugin action IDs as disabled with warnings).
7. **Built-In Core Org-Mode Stack (`src/core/org/`, `src/services/editor/`, `src/ui/views/editor/SourceCodeViewOrgActions.cpp`):**
   * Org-mode support (`.org`, `.org_archive`) lives directly in core rather than an external `gridlock-org` plugin: `OrgDocumentParser.{hpp,cpp}` parses headings, priorities, tags, document-local `#+TODO:` / `#+SEQ_TODO:` / `#+TYP_TODO:` workflows, drawers, and blocks; `TreeSitterOrgLexer.cpp` runs linear-time theme-aware lexing with `#+begin_src <lang>` delegation into `LexerLanguageRegistry` (normalizing `shell-script`/`sh-script`, `gnu-make`/`gmake`, `f90`/`f95`/`f03`/`f08`/`f77`, `python3`/`py3`, `gas`/`s`/`x86asm`/`aarch64`, guarding against Org self-recursion, and falling back to plain text on unknown languages); `OrgAstOutlineProvider.cpp` supplies nested heading outline and heading/drawer/block folding.
   * **Gating, Commands & Atomic Undo:** Highlighting honors `TreeSitterService::is_data_doc_language(EditorLanguage::Org)`; `.org` / `.org_archive` never trigger `ClangdLspClient` launch or `didOpen`. `SourceCodeViewOrgActions.cpp` mounts `editorContextOrgMenu` (7 `orgAction*` items) strictly when `isOrgBuffer()` is true, applies `OrgActions` patches bottom-to-top inside `BufferEngine::ScopedUndoGroup` via `line_range()` (`start_byte..content_end_byte`, zero `PieceTable.cpp` edits, UTF-8 display-width alignment via `utf8DisplayWidth`), and registers 8 unbound-by-default commands (`org.cycle_todo`, `org.cycle_todo_backward`, `org.toggle_checkbox`, `org.align_table`, `org.open_link`, `org.next_heading`, `org.prev_heading`, `org.toggle_fold`) under category `Org` and context `Editor Org` across `ShortcutManager`, `KeyBindingManager`, `KeyBindingTrie`, `AddKeyBindingDialog`, and `KeySequenceDispatcher`.
   * **No-Execution Security Invariants:** `#+begin_src` blocks, `#+TBLFM:` formulas, `shell:`, `elisp:`, `javascript:`, `data:`, `vbscript:`, `file://`, workspace-escaping `file:` paths, and binary/executable targets are strictly refused without execution (emitting `kOrgExecutionBlockedNotice`).

### Modular C99 Plugin ABI v2.2 (`include/gridlock/plugin_api.h`, Pre-1.0)

GridLock exposes a pure-C99 binary interface (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020002u`, `MAJOR == 2`, `MINOR == 2`, entry symbol `gridlock_plugin_init`, pre-1.0 hooks may still evolve before `1.0`) across **11 sub-tables** (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`, `mcp`, `lang`, `ide`) with authoring support for **C99**, **C++23**, and the optional **Lua / LuaJIT** scripting host (`plugins/gridlock_lua/`), plus a complete pure-C99 language-pack starter template under `plugins/examples/lang_pack_template/`:
* [Plugins (User Guide)](Plugins): Installing `.so` plugins and `init.lua` scripts, `--config-dir` isolation, multi-forge Git installation, `plugins.toml` + `plugins-lock.toml` sync and SHA-256 verification, live **Hot-Reload Now**, workspace `SHA-256` trust approval, and `gridlock --verify-plugin <path>`.
* [Plugin Architecture, Lifecycle & Security](Plugin-Architecture-and-Lifecycle): `PluginHostBridge` + `IPluginSubsystem` architecture diagrams, direct `BufferEngine` + `AnchorStore` binding, `RTLD_GLOBAL` symbol visibility, pre-`dlopen` trust gating, `PluginVerifier`, and shell-free `PluginInstaller` internals.
* [Plugin API v2.2 Documentation Hub](Plugin-API-Hub): Complete header-verified references for [C99 ABI v2.2](Plugin-C99-ABI), [C++23 Plugin Guide](Plugin-CPP23-API), and [Lua / LuaJIT `gl.*` API](Lua-API).

```bash
lua scripts/init_plugin.lua --yes --name "My Mesh Probe" --lang c++23 --build meson --dir /tmp/my_mesh_probe
meson setup /tmp/my_mesh_probe/build /tmp/my_mesh_probe -Dgridlock_include_dir="$PWD/include"
ninja -C /tmp/my_mesh_probe/build
./builddir/gridlock --verify-plugin /tmp/my_mesh_probe/build/libgridlock_my_mesh_probe.so
```

---

## 3. Running Bazel (Primary), CMake, Meson, Python Script Tests & Wiki Verification

Use **Bazel** for primary CI, official release builds (`.github/workflows/release.yml`), and headless verification (**185** `cc_test` targets; `.bazelrc` `--config=ci` forwards `QT_QPA_PLATFORM=offscreen` and `OMPI_ALLOW_RUN_AS_ROOT*`, and CI containers install `qt6-svg-plugins`, `fonts-dejavu-core`, and `--cap-add=SYS_PTRACE`). Default `bazel/common.bzl` `HOST_COPTS` enable `GRIDLOCK_HAS_QT_SVG=1` and `GRIDLOCK_HAS_QT_SQL=1`, and leave optional native libraries off by default (`HAVE_QTERMWIDGET6=0`, `GRIDLOCK_HAS_CAPSTONE=0`, `GRIDLOCK_HAS_LIBDW=0`, `GRIDLOCK_HAS_TREESITTER=0`, `GRIDLOCK_HAS_LUA=0`). **CMake** registers **193** CTest targets and **Meson** registers **189** test targets, adding the CMake/Meson-only suites (`ui_tests_part1`..`4`, `mpi_queue_analyzer_tests`, `debugger_lifetimes_tests`, `gdb_crash_resilience_tests`, `libdw_dwarf_tests`, and `test_fortran_toolchain`), which run sequentially in `.github/workflows/ci.yml` (`cmake-build-check`):

```bash
# Primary Bazel build & headless test runner (185 cc_test targets):
bazel query 'kind("cc_test", //...)'
bazel build //...
QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors

# First-class CMake build & headless CTest runner (193 test targets):
QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake --output-on-failure

# Supported Meson build (189 test targets; discover exact configured suites with --list):
meson test -C builddir --list
QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs

# Python packaging & Wiki->MkDocs preprocessor test suite:
python3 -m unittest discover -s tests/scripts -v

# Dry-run GitHub Wiki synchronization (use a fresh private directory!):
bash scripts/sync_wiki.sh /tmp/gridlock-wiki-preview && rm -rf /tmp/gridlock-wiki-preview
```

> [!WARNING]
> `scripts/sync_wiki.sh <dest>` deletes top-level `*.md` files inside `<dest>` before regenerating pages (`rm -f "${WIKI_DIR}"/*.md`). Always point it at a fresh, dedicated preview directory.

Major test categories discovered by `bazel query` / `meson test --list` include:

| # | Suite Name(s) | Scope Tested |
| :--- | :--- | :--- |
| 1 | `test_editor_core` | `PieceTable` (UTF-8 byte offsets, AVL invariants, `apply_batch`), `SelectionSet`, `EditHistory`, `AnchorStore` (5 categories + gravity), and `BufferEngine` |
| 2–8 | `test_editor_viewport`, `test_anchor_virt_lines`, `test_editor_controller`, `test_editor_gutter`, `test_vim_motions`, `test_vim_operators_textobjects`, `test_vim_repeat_macros_ex` | `EditorViewport`, multi-line `virt_lines` (`AnchorStore`, visual row projection, unnumbered gutter rows, C99 ABI v2.0 & Lua `gl.marks`), `EditorController`, `EditorGutter`, `VimMotionEngine`, `VimOperatorExecutor`, `VimRegisterBank`, `VimTextObjectResolver`, and `VimExCommandBar` |
| 9–14 | `test_treesitter_service`, `test_split_syntax_highlighting`, `test_ast_outline_and_selection`, `test_sticky_scope_headers`, `test_inline_rank_lens`, `test_large_file_performance` | Incremental `TreeSitterService` parsing, per-buffer syntax highlight isolation across split panes/unsupported files/font & tab-width updates, `Ctrl+Shift+O` `AstOutline` + `Alt+Up`/`Alt+Down` AST selection, `StickyScopeResolver` pinned headers, `InlineRankLensService`, and `64+ MiB` / `1.07M`-line zero-copy `mmap` open & paint (`< 250 ms`) |
| 15–18 | `test_source_code_view_cutover`, `test_plugin_buf_engine_bridge`, `test_box_selection_and_batch_edits`, `test_view_modes` | Zero-`QPlainTextEdit` `SourceCodeView` facade + atomic `InlineFindBar`, direct `gl.buf`/`gl.marks` -> `BufferEngine` bridge, UTF-8 box selection + `2,100`-cursor batch edits, and `SOURCE / SPLIT / CFG / DECOMPILER / BINARY` view-mode transitions |
| 19–28 | `test_execution_control_core`, `test_execution_control_dock`, `test_event_point_dialog`, `test_event_point_actions_ui`, `test_timepoints`, `test_execution_control_integration`, `symbolic_breakpoints_tests`, `source_path_mapper_tests`, `debug_step_mode_tests`, `sysv_abi_tests` | Unified `EventPointRegistry`, `TriggerEvaluator`, `ActionPipeline` (`.lua` script files + inline snippets), `TimepointTracker` (paired `Start -> End` per-rank latency & skew + `AnchorStore` timing lenses), `CheckpointManager` (event-triggered rolling per-rank CoW retention), `HitHistoryStore`, `BackendCapabilities`, `ExecutionControlDock` (`Ctrl+Shift+B`), `EventPointEditorDialog`, shared `ActionPipelineEditorWidget`, `Not Evaluated` pre-attach checkpoint safety, symbolic/pending breakpoints, `SourcePathMapper`, `[ASM STEP]`, and `SysVAmd64AbiDecoder` |
| 29–33 | `coordinator_tests`, `lsp_tests`, `ui_tests_part1`..`4`, `config_tests`, `docset_tests` | `GdbRankCoordinator` + `DeadlockAnalyzer`, `ClangdLspClient`, end-to-end offscreen workstation UI, `ConfigManager` / `SessionManager`, and `DocsetManager` SQLite3/`man` lookup |
| 34–37 | `dap_parser_tests`, `dap_variables_tests`, `dap_lifecycle_tests`, `dap_native_bridge_tests` | DAP framing, variables/tree lazy loading, lifecycle/SLURM/timeouts, and hybrid DAP native memory bridge |
| 38–39 | `test_hpc_core_suite` | `MemoryBoundsValidator` / stride security, `MiSanitizer`, `NativeMemoryReader`, `MemoryExporter`, and `TelemetryObfuscator` |
| 40–48 | `advanced_features_tests`, `mi_parser_tests`, `cliparser_tests`, `project_scaffolder_tests`, `code_folding_tests` (`gridlock_code_folding_tests` in Meson), `workspace_replace_tests`, `launch_config_tests`, `build_profiles_tests` | `ElfBinaryInspector`, `MemoryProfiler`, GDB/MI3 parser, `CliParser`, `ProjectScaffolder`, `CodeFoldingEngine`, `WorkspaceReplaceEngine`, launch configs, and build profiles |
| 49-52 | `plugin_abi_tests`, `plugin_abi_v2_tests`, `plugin_manager_tests`, `capstone_decoder_tests`, `libdw_dwarf_tests` | Modular ABI v2.2 (`0x00020002u`) layout gates (`lang` + `ide` sub-tables) + `plugin_cpp_helpers.hpp`, `PluginManager` / `PluginVerifier` / `PluginInstaller`, Capstone disassembly, and `libdw` DWARF5 struct layout / cache-line decoding |
| 53-60 | `finalize_wait_detection_tests`, `mpi_collective_analyzer_tests`, `mpi_queue_analyzer_tests`, `gdb_crash_resilience_tests`, `filesystem_resilience_tests`, `state_recovery_tests`, `workspace_security_tests`, `adversarial_parser_tests` | MPI finalize/wait, `[MPI WAIT]` collective progress-spin analysis, point-to-point message queue & `MPI_Request` leak/mismatch inspector (`libgridlock_pmpi.so` SHM + `MPIR`), GDB crash resilience, `SafeFileLoader`, `BufferRecoveryJournal`, Trojan Source / ANSI guards, and adversarial MI/DAP fuzzing |
| 61-62 | `lua_plugin_tests`, `plugin_playground_tests` | Optional `libgridlock_lua.so` host (`gl.*` bindings, `gl.editor.vim_mode`, `gl.marks` `virt_lines`, `gl.dbg.event_points`, `gl.dbg.add_event_point`, `gl.dbg.timepoints`, `eval`, `add_breakpoint`, `collectives`, `queues`, `defer_fn`, `send_mi_async`, 2D canvas, watchdog, sandbox) and opt-in `PLAYGROUND` sidebar |
| 63-67 | `test_keybinding_trie_manager`, `test_which_key_dispatcher`, `test_which_key_preferences_page`, `test_org_mode_core`, `test_org_mode_actions` | Arbitrary-depth `KeyBindingTrie`/`KeyBindingManager`/conflict/JSON bounds, `KeySequenceDispatcher` modifier-only leaders & Emacs exemptions, `Keybindings -> Which-Key` tree editor + delay sync, Org parser/lexer/`#+begin_src` injection/outline/folding/`clangd` exclusion, and Org TODO/checkbox/progress-cookie/UTF-8 table/safe-link/atomic-undo/context-menu suites |

### Developer Scripts (`scripts/README.md`), GPU Opt-In Suites & Coverage

For complete usage of every script under `scripts/`, see [`scripts/README.md`](../scripts/README.md):

* **Run a Single `QtTest` Slot in `gridlock_ui_tests`:**
  ```bash
  ninja -C builddir gridlock_ui_tests
  QT_QPA_PLATFORM=offscreen ./builddir/gridlock_ui_tests testEndToEndStepDebuggingWorkflowAndToolbarState
  ```
* **Manual Developer CLI & Tutorial End-to-End Suite (`scripts/e2e_cli_suite.mjs`)**:
  ```bash
  ./scripts/e2e_cli_suite.mjs
  ```
* **Manual Opt-In External Polyglot Toolchain Checks (`GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1`)**:
  CI runs all pure C++ lexer/parser/AST/mock-LSP tests with `--test_tag_filters=-external_toolchain` and `GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS` unset. Opt into live `rustc`/`cargo`/`odin`/`zig` subprocess checks locally (see [Secondary Language Toolchains](Build-and-Find-in-Files#secondary-language-toolchains-rust-odin-zig)):
  ```bash
  LC_ALL=C.UTF-8 QT_QPA_PLATFORM=offscreen bazel test --test_output=errors \
    --test_env=GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 \
    //:test_rust_refactor_engine //:test_zig_refactor_engine \
    //:test_odin_refactor_engine //:polyglot_builds_tests
  ```
* **Manual Opt-In ROCm / `rocgdb` Live GPU Kernel Probe (`GRIDLOCK_ENABLE_GPU_TESTS=1`)**:
  ```bash
  ninja -C builddir gridlock_tests
  GRIDLOCK_ENABLE_GPU_TESTS=1 QT_QPA_PLATFORM=offscreen ./builddir/gridlock_tests testLiveRocgdbHipKernelOnGpuIfAvailable
  ```
* **Generate HTML Line/Branch Coverage (`scripts/run_coverage.sh`)**:
  ```bash
  bash scripts/run_coverage.sh
  ```
* **Regenerate Documentation Screenshots (`scripts/capture_ui.sh`)**:
  ```bash
  bash scripts/capture_ui.sh --docs
  ```

> [!IMPORTANT]
> `scripts/e2e_cli_suite.mjs` is strictly a manual local developer tool and must never be registered in `meson.build` (`meson test`) or invoked inside `.github/workflows/release.yml`.
