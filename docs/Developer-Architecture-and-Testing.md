# Developer Architecture and Testing

GridLock is written in C++23 (`-Wall -Wextra -Wpedantic`) on Qt 6 Widgets with **Bazel** (`BUILD.bazel`) as the primary CI and developer test runner, **CMake** (`CMakeLists.txt`) as the first-class end-user build system, and **Meson** (`meson.build`, `>= 1.3.0`) supported for builds and packaging. Every `.h`, `.hpp`, `.c`, and `.cpp` file under `include/`, `src/`, `plugins/`, and `tests/` must remain strictly under **950 lines** (see `agent.md` and `AGENTS.md`). For GridLock's required C++23 language/library idioms and Qt 6 ownership, threading, and HiDPI layout invariants, see the companion [C++23 Concepts & Qt 6 Developer Reference](Cpp23-and-Qt6-Developer-Reference).

---

## 1. Repository Layout & CLI Entry Points

```text
GridLock/
├── BUILD.bazel                     # Canonical CI/dev build definition (use bazel query for live test targets)
├── CMakeLists.txt                  # First-class end-user CMake build definition (>= 3.25)
├── meson.build                     # Supported Meson build & packaging definition (use meson test --list)
├── meson_options.txt               # Build options (-Dtreesitter, -Dlua, -Dplugin_playground, -Dcapstone, -Dlibdw, etc.)
├── agent.md                        # Architectural invariants, build rules, and < 950-line ceiling
├── include/gridlock/               # Pure-C99 Plugin ABI v2.1 headers (plugin_api.h + sub-table headers)
├── plugins/
│   ├── gridlock_lua/               # Optional Tier-2 Lua / LuaJIT scripting host (libgridlock_lua.so, zero core linkage)
│   └── examples/                   # Reference v2.0 C99 (sparse_matrix_viz) & Lua (mpi_workflow_lua) plugins
├── examples/plugins/               # Standalone out-of-tree C++23 plugin examples (domain_mesh_probe)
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
    │   ├── managers/               # ConfigManager*, Session, Shortcut, Theme, Docset*, Spack (< 500 lines)
    │   ├── models/                 # VariableNode and lazy-expanding VariableTreeModel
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
    │   └── utils/                  # CliParser, SourcePathMapper, SearchEverywhereEngine, ElfBinaryInspector*, ClangdLspClient
    ├── services/
    │   └── editor/                 # TreeSitterService, AstOutline, StickyScopeResolver, InlineRankLensService
    └── ui/
        ├── mainwindow/             # Cohesive < 500-line units (Toolbar, ToolbarLayout, Perspectives, Execution, Plugins)
        ├── editor/                 # EditorViewport, EditorController, EditorGutter, TextLayoutCache (QTextLayout)
        ├── EditorTabManager.*      # Multi-tab, shared-BufferEngine split panes, and virtual/playground buffer coordinator
        ├── widgets/console/GdbConsoleWidget.* # 60 FPS coalesced GDB/MI console with readline history, Ctrl+R, Tab complete
        ├── dialogs/                # Organized into plotter/, graph/, calculator/, debugger/, project/, search/, preferences/, tutorial/
        ├── docks/                  # Variables, CallStack, BreakpointsDockWidget, TerminalDockWidget, PluginReportDockWidget
        ├── shaders/                # Precompiled SPIR-V GLSL 450 heatmap shaders
        ├── views/                  # editor/ (SourceCodeView* facade, InlineFindBar), disassembly/, memory/, mpi/
        └── widgets/                # mpi/, console/, explorer/, playground/ (PluginPlaygroundSidebarWidget)
```

### Command-Line Flag Reference (`src/core/utils/CliParser.cpp`)

| Flag / Argument | Mode | Description |
| :--- | :---: | :--- |
| `[target] [-- <args...>]` *(or `--args <args...>`)* | Interactive / Headless | Opens an ELF binary, source file, or workspace directory and records `<args...>` as inferior program arguments. |
| `--ranks <N>` / `-np <N>` | Interactive / Headless | Parses `1..4096` interactively (clamped to `256` by the toolbar, analyzers, and PMPI SHM buffer); headless `--batch`/`--mcp-stdio` reject values outside `1..256` at parse time. |
| `--attach <pid>` | Interactive | Validates `<pid>` (`> 0`) and displays a startup status-bar message (does not attach automatically; use **File -> Attach to Process...**). |
| `--remote <host:port>` | Interactive | Validates `<host:port>` (`1..65535`) and displays a startup status-bar message (does not connect automatically; use **File -> Attach to Process...**). |
| `--core <file>` | Interactive | Validates readable `<file>` and displays a startup status-bar message (does not load the core dump automatically). |
| `--session <name>` | Interactive | Loads the named session snapshot `.gridlock/sessions/<name>.toml` on launch. |
| `--config-dir <path>` | Interactive / Headless | Overrides the configuration root (`--config-dir` > `GRIDLOCK_CONFIG_DIR` > `GRIDLOCK_TEST_CONFIG_DIR` > `~/.config/gridlock`), isolating `config.toml`, `plugins/`, and `init.lua`. |
| `--export-mi-trace <file>` | Interactive / Headless | Captures and writes a sanitized GDB/MI3 session transcript to `<file>` for reproducible bug reports. |
| `--headless` | Offscreen (`offscreen` QPA) | Runs GridLock without requiring an X11 or Wayland display server. |
| `--snapshot <file.png>` | Offscreen (`offscreen` QPA) | Renders the workspace window headlessly and exports a PNG screenshot to `<file.png>`. |
| `--verify-plugin <path>` | Headless (`QCoreApplication`) | Runs `PluginVerifier::verifyBinary(<path>)` with a mock 2-rank session (symbol hygiene, ABI `v2.x` major `2` + `struct_size`, command/visualizer validation, dry-run lifecycle, and leak check), exiting `0` on `[PASS]` or `1` on `[FAIL]`. **Loads native code in-process; verify trusted binaries only.** |
| `--test-mode` | Automated Runner | Executes `GridLockAutomationRunner` against the supplied positional target. |
| `--verbose` | Any | Enables verbose diagnostic logging on stderr and console streams. |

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
   * `TreeSitterService` (`-Dtreesitter=auto`) parses `PieceTable` chunks incrementally via `TSInput`, driving theme-aware syntax spans, instant document symbol extraction (`AstOutline` for `Ctrl+Shift+O` / `@`), `ancestorsAtByteOffset` structural selection, `StickyScopeResolver` pinned scope headers (`editor.sticky_scroll`), and automatic `2 MB` viewport-windowed highlighting on huge files.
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
   * Speaks JSON-RPC 2.0 (`Content-Length` framing) to `lldb-dap` (or `lldb-vscode`), mapping 0-based `rankId` to 1-based DAP `threadId`, supporting `launch`, `attach`, `setBreakpoints` (`condition`, `hitCondition`, `logMessage`), `dataBreakpointInfo` / `setDataBreakpoints`, `stackTrace`, `scopes`, `variables`, `evaluate`, `readMemory` (with `NativeMemoryReader` fast path for reads `> 1024` doubles), and `stepBack` / `reverseContinue`.

> [!WARNING]
> **Coordinator & Translation-Unit Invariants (`agent.md`):** Disassembly and register queries must never run until a `*stopped` record (with valid thread/frame context) has been parsed, and every `.h`/`.hpp`/`.c`/`.cpp` file under `src/`, `include/`, `plugins/`, and `tests/` must remain strictly under **950 lines**. Always register added/moved/removed source files in all three build systems (`BUILD.bazel`, `CMakeLists.txt`, and `meson.build`).

### Startup Performance, QSS Disk Cache & Knowledge Graph

* **Asynchronous Binary Launch & QSS Disk Cache (`ThemeManager`, `MainWindowExecution`)**: Compiled theme stylesheets from `Qt-Advanced-Stylesheets` are hashed and cached under `AppConfigLocation/acss`, and binary launch avoids synchronous disassembly/symbol stalls on the UI thread.
* **Deferred Bottom-Tab Initialization**: Hidden bottom-rail tabs (**`Package Manager`**, **`Terminal`**, and **`Reference Manual`**) initialize lazily on first activation or explicit lookup (`F1`), while all builds route into the unified **`Build`** tab (`BuildDiagnosticsDockWidget`).
* **AST Knowledge Graph (`graphify-out/`)**: Developers and coding agents query `graphify` (`graphify query ...`, `graphify path ...`, `graphify explain ...`) alongside local `README.md` guides to trace cross-module dependencies before modifying translation units.

> [!NOTE]
> `graphify-out/` is a local AST knowledge-graph cache ignored in `.gitignore`. Refresh it locally after adding, moving, or splitting source files via `graphify update . --force`.

### Modular C99 Plugin ABI v2.1 (`include/gridlock/plugin_api.h`)

GridLock exposes a pure-C99 binary interface (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020001u`, `MAJOR == 2`, `MINOR == 1`, entry symbol `gridlock_plugin_init`) across 9 sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`, `mcp`) with authoring support for **C99**, **C++23**, and the optional **Lua / LuaJIT** scripting host (`plugins/gridlock_lua/`):
* [Plugins (User Guide)](Plugins): Installing `.so` plugins and `init.lua` scripts, `--config-dir` isolation, multi-forge Git installation, `plugins.toml` + `plugins-lock.toml` sync, live **Hot-Reload Now**, workspace `SHA-256` trust approval, and `gridlock --verify-plugin <path>`.
* [Plugin Architecture, Lifecycle & Security](Plugin-Architecture-and-Lifecycle): `PluginHostBridge` + `IPluginSubsystem` architecture diagrams, direct `BufferEngine` + `AnchorStore` binding, `RTLD_GLOBAL` symbol visibility, pre-`dlopen` trust gating, `PluginVerifier`, and shell-free `PluginInstaller` internals.
* [Plugin API v2.1 Documentation Hub](Plugin-API-Hub): Complete header-verified references for [C99 ABI v2.1](Plugin-C99-ABI), [C++23 Plugin Guide](Plugin-CPP23-API), and [Lua / LuaJIT `gl.*` API](Lua-API).

```bash
lua scripts/init_plugin.lua --yes --name "My Mesh Probe" --lang c++23 --build meson --dir /tmp/my_mesh_probe
meson setup /tmp/my_mesh_probe/build /tmp/my_mesh_probe -Dgridlock_include_dir="$PWD/include"
ninja -C /tmp/my_mesh_probe/build
./builddir/gridlock --verify-plugin /tmp/my_mesh_probe/build/libgridlock_my_mesh_probe.so
```

---

## 3. Running Bazel (Primary), Meson, Python Script Tests & Wiki Verification

Use **Bazel** for primary CI and headless verification (`bazel build //...` and `bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`). Query configured targets dynamically instead of relying on fixed suite counts:

```bash
# Primary Bazel build & headless test runner:
bazel query 'kind(".*_test", //...)'
bazel build //...
QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors

# Optional Meson build (discover exact configured suites with --list):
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
| 29–33 | `coordinator_tests`, `lsp_tests`, `ui_tests`, `config_tests`, `docset_tests` | `GdbRankCoordinator` + `DeadlockAnalyzer`, `ClangdLspClient`, end-to-end offscreen workstation UI, `ConfigManager` / `SessionManager`, and `DocsetManager` SQLite3/`man` lookup |
| 34–37 | `dap_parser_tests`, `dap_variables_tests`, `dap_lifecycle_tests`, `dap_native_bridge_tests` | DAP framing, variables/tree lazy loading, lifecycle/SLURM/timeouts, and hybrid DAP native memory bridge |
| 38–39 | `stride_security_tests`, `sanitizer_tests` | `MemoryBoundsValidator` / stride security and `MiSanitizer` |
| 40–48 | `advanced_features_tests`, `memory_export_tests`, `mi_parser_tests`, `cliparser_tests`, `project_scaffolder_tests`, `code_folding_tests`, `workspace_replace_tests`, `launch_config_tests`, `build_profiles_tests` | `ElfBinaryInspector`, `MemoryProfiler`, `MemoryExporter`, GDB/MI3 parser, `CliParser`, `ProjectScaffolder`, `CodeFoldingEngine`, `WorkspaceReplaceEngine`, launch configs, and build profiles |
| 49–52 | `plugin_abi_tests`, `plugin_manager_tests`, `capstone_decoder_tests`, `libdw_dwarf_tests` | Modular ABI v2.0 (`0x00020000u`) layout gates, `PluginManager` / `PluginVerifier` / `PluginInstaller`, Capstone disassembly, and `libdw` DWARF5 struct layout / cache-line decoding |
| 53–60 | `finalize_wait_detection_tests`, `mpi_collective_analyzer_tests`, `mpi_queue_analyzer_tests`, `gdb_crash_resilience_tests`, `filesystem_resilience_tests`, `state_recovery_tests`, `workspace_security_tests`, `adversarial_parser_tests` | MPI finalize/wait, `[MPI WAIT]` collective progress-spin analysis, point-to-point message queue & `MPI_Request` leak/mismatch inspector (`libgridlock_pmpi.so` SHM + `MPIR`), GDB crash resilience, `SafeFileLoader`, `BufferRecoveryJournal`, Trojan Source / ANSI guards, and adversarial MI/DAP fuzzing |
| 61–63 | `lua_plugin_tests`, `test_lua_api_doc_coverage`, `plugin_playground_tests` | Optional `libgridlock_lua.so` host (`gl.*` bindings, `gl.editor.vim_mode`, `gl.marks` `virt_lines`, `gl.dbg.event_points`, `gl.dbg.add_event_point`, `gl.dbg.timepoints`, `eval`, `add_breakpoint`, `collectives`, `queues`, `defer_fn`, `send_mi_async`, 2D canvas, watchdog, sandbox), runtime `gl.*` introspection vs. `docs/Lua-API.md` coverage check, and opt-in `PLAYGROUND` sidebar |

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
