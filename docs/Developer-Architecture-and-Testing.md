# Developer Architecture and Testing

GridLock (`v0.13.0`) is written in C++23 (`-Wall -Wextra -Wpedantic`) on Qt6 and Meson (`>= 1.3.0`), with modular translation units split under 500 lines (hard repository ceiling `< 800` lines) and per-subdirectory architectural `README.md` guides across `src/`, `tests/`, and `scripts/`.

---

## 1. Repository Layout & CLI Entry Points

```text
GridLock/
├── meson.build                     # Build definition: gridlock, optional gridlock_lua, tutorials, and 40 test suites
├── meson_options.txt               # Build options (-Dlua, -Dplugin_playground, -Dcapstone, -Dlibdw, etc.)
├── agent.md                        # Architectural invariants, Graphify workflow, and < 800-line style rules
├── include/gridlock/               # Pure-C99 Plugin ABI v2.0 headers (plugin_api.h + 7 modular sub-table headers)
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
├── tests/                          # 40 QtTest suites (ui/, dap/, hpc/, core/) + Python unittest suite (scripts/)
└── src/
    ├── main.cpp                    # CLI fast-path (--verify-plugin, --snapshot, --config-dir), Wayland/QPA setup
    ├── RankState.hpp               # Per-rank execution, frame, watch, and register telemetry model
    ├── automation/                 # GridLockAutomationRunner (--test-mode) and TestGenerator
    ├── core/
    │   ├── commands/               # IDebugCommand implementations (Launch, Continue, Step, Pause, etc.)
    │   ├── hpc/                    # Organized into gdb/, dap/, lsp/, memory/, analysis/, system/
    │   ├── managers/               # ConfigManager*, Session, Shortcut, Theme, Docset*, Spack (< 500 lines)
    │   ├── models/                 # VariableNode and lazy-expanding VariableTreeModel
    │   ├── plugins/                # PluginHostBridge + IPluginSubsystem modules:
    │   │   ├── loader/             #   PluginManager, PluginManifestParser, SHA-256 trust gate, RTLD_GLOBAL
    │   │   ├── core_api/           #   CoreApiSubSystem (alloc, logs, paths, trust, defer_fn)
    │   │   ├── buffers/            #   BufferExtensionStore, VirtualBufferModel, extmarks
    │   │   ├── keymaps/            #   KeymapTrieEngine, CommandRegistry (modal & chorded keymaps)
    │   │   ├── autocmds/           #   AutocmdDispatcher (priority, glob, vetoable hooks)
    │   │   ├── debugger/           #   DebuggerExtensionRegistry, TypeVisualizerBridge, async MI
    │   │   ├── ui_surfaces/        #   DeclarativeUiRegistry, PluginPanelModel, PluginCanvasWidget
    │   │   ├── extras/             #   MarksAndRegistersStore, PluginDiagnosticsStore
    │   │   └── playground/         #   PluginPlaygroundRunner (-Dplugin_playground=true isolated runner)
    │   └── utils/                  # CliParser, SearchEverywhereEngine, ElfBinaryInspector*, ClangdLspClient
    └── ui/
        ├── mainwindow/             # Cohesive < 500-line units (Toolbar, Perspectives, Execution, Plugins, PluginSurfaces)
        ├── EditorTabManager.*      # Multi-tab, split editor, and virtual/playground buffer coordinator
        ├── widgets/console/GdbConsoleWidget.* # 60 FPS coalesced GDB/MI console with readline history, Ctrl+R, Tab complete
        ├── dialogs/                # Organized into plotter/, graph/, calculator/, debugger/, project/, search/, preferences/, tutorial/
        ├── docks/                  # VariablesDockWidget, CallStackDockWidget, TerminalDockWidget, PluginReportDockWidget
        ├── shaders/                # Precompiled SPIR-V GLSL 450 heatmap shaders
        ├── views/                  # editor/ (SourceCodeView*, AsmSyntaxRules), disassembly/, memory/, mpi/
        └── widgets/                # mpi/, console/, explorer/, playground/ (PluginPlaygroundSidebarWidget)
```

### Command-Line Flag Reference (`src/core/utils/CliParser.hpp`)

| Flag / Argument | Mode | Description |
| :--- | :---: | :--- |
| `[target] [-- <args...>]` | Interactive / Headless | Opens an ELF binary, source file, or workspace directory and records `<args...>` as inferior program arguments. |
| `--config-dir <path>` | Interactive / Headless | Overrides the configuration root (`--config-dir` > `GRIDLOCK_CONFIG_DIR` > `GRIDLOCK_TEST_CONFIG_DIR` > `~/.config/gridlock`), isolating `config.toml`, `plugins/`, and `init.lua`. |
| `--headless` | Offscreen (`offscreen` QPA) | Runs GridLock without requiring an X11 or Wayland display server. |
| `--snapshot <file.png>` | Offscreen (`offscreen` QPA) | Renders the workspace window headlessly and exports a PNG screenshot to `<file.png>`. |
| `--verify-plugin <path>` | Headless Sandbox (`QCoreApplication`) | Runs `PluginVerifier::verifyBinary(<path>)` in an isolated sandbox (symbol hygiene, ABI v2.0 `0x00020000u` headers, command/visualizer validation, dry-run lifecycle, and leak check), exiting `0` on `[PASS]` or `1` on `[FAIL]`. |
| `--tutorial-mode` | Interactive | Opens the interactive `TutorialDialog` launcher at startup. |
| `--test-mode` | Automated Runner | Executes `GridLockAutomationRunner` against the supplied positional target. |
| `--verbose` | Any | Enables verbose diagnostic logging on stderr and console streams. |

---

## 2. Core Subsystem Architecture

### System Layer Architecture

```mermaid
flowchart TD
    Entry(["main.cpp / CliParser"]) --> MW["MainWindow (Perspectives & Docks)"]
    MW --> Editor["EditorTabManager & SourceCodeView"]
    MW --> Docks["ServerRackView, Variables, CallStack, MemView, Disassembly"]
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

### Polymorphic Debugger Coordinators (`src/core/hpc/gdb/`, `src/core/hpc/dap/`)

```mermaid
classDiagram
    class IBackendCoordinator {
        <<interface>>
        +launchParallelMpi(binary, ranks, args)
        +continueRank(rankId)
        +stepOverRank(rankId)
        +pauseAll()
        +stopAll()
        +requestStackFrames(rankId)
        +evaluateExpression(rankId, expr)
        +rankStateUpdated(rankId, state)
        +stackFramesReceived(rankId, frames)
    }
    class GdbRankCoordinator {
        -m_ranks: QHash~int, RankContext~
        -m_fifoDir: QString
        +attachToProcesses(entries)
        +attachToRemoteTargets(targets)
        +sendMiCommand(rankId, cmd)
    }
    class DapCoordinator {
        -m_process: QProcess
        -m_nextSeq: int
        +sendRequest(command, args)
        +readMemory(rankId, addr, count)
    }
    class RankState {
        +int rankId
        +QString currentState
        +QString currentFunction
        +QString currentFile
        +int currentLine
        +QMap~int, QString~ registers
    }
    IBackendCoordinator <|.. GdbRankCoordinator
    IBackendCoordinator <|.. DapCoordinator
    IBackendCoordinator ..> RankState : emits
```

### Multi-Rank MPI Launch, Stop & Inspection Sequence

```mermaid
sequenceDiagram
    participant User
    participant MainWindow
    participant GdbRankCoordinator
    participant MpiProcess as "mpirun + gdb --interpreter=mi3"
    participant Inspectors as "ServerRackView / Source / Variables"

    User->>MainWindow: Click Run Target (-np N)
    MainWindow->>GdbRankCoordinator: launchParallelMpi(binary, N, args)
    GdbRankCoordinator->>MpiProcess: Spawn MPMD job wired to r0..rN-1 FIFOs
    MpiProcess-->>GdbRankCoordinator: *stopped (breakpoint-hit, frame, thread-id)
    GdbRankCoordinator-->>MainWindow: rankStateUpdated(rankId, RankState)
    MainWindow->>Inspectors: Update ServerRackView, SourceCodeView, DisassemblyView
    MainWindow->>GdbRankCoordinator: requestStackFrames(focusedRank) & -var-list-children
    GdbRankCoordinator-->>Inspectors: Populate CallStackDockWidget & VariablesDockWidget
```

`IBackendCoordinator` defines a backend-agnostic Qt signal/slot contract implemented by two coordinators:

1. **`GdbRankCoordinator` (`GdbRankCoordinator.cpp`, `GdbRankCommands.cpp`, `GdbRankInspection.cpp`, `GdbMiParser.cpp`)**:
   * **Local MPMD Launch**: Allocates `/tmp/gridlock_mi_<pid>_<seq>/r<i>.{in,out}` named pipes (`mkfifo`, `0600`, `O_RDWR | O_NONBLOCK`) and launches one `mpirun` job with `:`-separated `-np 1` GDB/MI3 clauses.
   * **Local Attach (`attachToProcesses`)**: Spawns one `gdb --interpreter=mi3` instance per selected `ProcessEntry` sorted by `mpiRank`, sends `-target-attach <pid>`, syncs cached breakpoints, and detaches cleanly via `-target-detach` on session stop.
   * **Remote Stubs (`attachToRemoteTargets`)**: Spawns `gdb` or `gdb-multiarch`, loads local DWARF info via `-file-exec-and-symbols`, and connects via `-target-select remote <endpoint>` or `-target-select extended-remote <endpoint>`.
   * **Execution Control, Silent Plugin Channels, Signals & Checkpoints**: Supports `nexti` (`-exec-next-instruction`), `Run to Cursor` (`-exec-until`), `Jump` (`-exec-jump`), `Force Early Return` (`-exec-return`), `haltAll` (`F6`), in-place `-gdb-set` variable/register writes, non-destructive `-break-enable`/`-break-disable`, temporary `-break-insert -t`, `rbreak`, `-break-commands`, `handle <SIG>` / `info handle` (token `210`), `complete` tab completion (token `211`), copy-on-write `checkpoint` / `info checkpoints` / `restart` / `delete checkpoint` (tokens `212` and `213`), dedicated silent plugin token sets (`m_pendingPluginEvals` and `m_pendingPluginMemReads`), client-side `{ident}` logpoints, hardware watchpoints (`-break-watch [-r|-a]`), and Process Record (`record full`).
2. **`DapCoordinator` (`DapCoordinator.cpp`, `DapCoordinatorRequests.cpp`)**:
   * Speaks JSON-RPC 2.0 (`Content-Length` framing) to `lldb-dap` (or `lldb-vscode`), mapping 0-based `rankId` to 1-based DAP `threadId`, supporting `launch`, `attach`, `setBreakpoints` (`condition`, `hitCondition`, `logMessage`), `dataBreakpointInfo` / `setDataBreakpoints`, `stackTrace`, `scopes`, `variables`, `evaluate`, `readMemory` (with `NativeMemoryReader` fast path for reads `> 1024` doubles), and `stepBack` / `reverseContinue`.

> [!WARNING]
> **Coordinator & Translation-Unit Invariants (`agent.md`)**: Disassembly and register queries must never run until a `*stopped` record (with valid thread/frame context) has been parsed, and every `.hpp`/`.cpp` file under `src/` and `tests/` must remain under `1,000` lines (targeting `< 500` lines per module).

### Floating Diagnostic & Navigation Dialogs (`src/ui/dialogs/`)

* **`CommandPaletteDialog` + `SearchEverywhereEngine` (`search/`)**: Multi-scope Search Everywhere (`Double Shift`, `Ctrl+P`, `Ctrl+Shift+P`) with 6 tabbed scopes, CamelCase/acronym fuzzy scoring, 2-line workspace-relative rows, 35-line numbered context preview (`250`-line / `32 KB` mega-file cap), and `Small`/`Medium`/`Large`/`X-Large` size presets.
* **`PointerGraphDialog` (`graph/`)**: Topological Sugiyama DAG canvas preserving manual drag positions, with multi-root pinning, `"old -> new"` mutation badges, `Shift+Click` per-node width expansion, full-value hover tooltips, double-click pointer expansion, corner minimap, `/x` `/d` `/b` format overrides, and `2x` PNG / SVG export.
* **`ArrayPlotDialog` (`plotter/`)**: Multi-rank 1D curve overlays, `start:end:stride` slicing, `Log10` scaling, `Complex64`/`Complex128` decoding, 2D colormapped heatmaps, validated `splot`/`pm3d` `gnuplot` export, and virtualized 2D/3D C/Fortran tensor tables.
* **`PreferencesDialog` (`preferences/`)**: Modular per-page preferences (`>= 1040 px` minimum width clamped to available screen geometry) coordinated via a hierarchical `QTreeWidget` (`Appearance -> Toolbar` layout customizer, `Keybindings` `KeySequenceRecorderWidget`, `Plugins` `PluginSettingsPage`, `SlurmBatchParser`, etc.).
* **`ProgrammerCalculatorDialog` (`calculator/`), `SignalCatchpointDialog` & `CheckpointDialog` (`debugger/`)**: Synchronized multi-base/IEEE-754 calculator, POSIX/HPC signal matrix + catchpoints, and `/proc`-guarded copy-on-write fork checkpoints.

### Startup Performance, QSS Disk Cache & Lazy-Loading Architecture

* **Asynchronous Binary Launch & QSS Disk Cache (`ThemeManager`, `MainWindowExecution`)**: Compiled theme stylesheets from `Qt-Advanced-Stylesheets` are hashed and cached under `AppConfigLocation/acss`, and binary launch avoids synchronous disassembly/symbol stalls on the UI thread.
* **Deferred Bottom-Tab Initialization**: Hidden bottom-rail tabs (**`Package Manager`**, **`Terminal`**, and **`Reference Manual`**) initialize lazily on first activation or explicit lookup (`F1`), while all builds route directly into the unified **`Build`** tab (`BuildDiagnosticsDockWidget`) and `SourceCodeView` routes multi-megabyte data files through a virtualized large-CSV viewer.
* **AST Knowledge Graph (`graphify-out/`)**: Developers and coding agents query `graphify` (`graphify query ...`) alongside local `README.md` guides to trace cross-module dependencies before modifying translation units.

> [!NOTE]
> `graphify-out/` is a local AST knowledge-graph cache ignored in `.gitignore`. Refresh it locally after adding, moving, or splitting files via `graphify extract . --code-only && graphify cluster-only . --no-viz`.

### Split `MainWindow` Architecture (`src/ui/MainWindow*.cpp`)

To keep every translation unit under 500 lines while maintaining fast incremental builds, `MainWindow` is partitioned into focused modules:
* `MainWindow.cpp` & `MainWindowLifecycle.cpp`: Construction, menu bar, preferences application, clean session/PTY reaping on exit, and preview fixtures.
* `MainWindowToolbar.cpp` & `MainWindowPerspectives.cpp`: `< 1,040 px` customizable `#MainToolbar` (`rebuildToolbarFromLayout`), `Launch Options` (`Config`) popover, `SOURCE | DEBUG | BINARY | MPI` perspectives, rank-count progressive disclosure, and `captureDocumentationScreenshots`.
* `MainWindowWorkspace.cpp` & `MainWindowDocks.cpp`: Central editor/disassembly splitters, right-side docks, bottom tool rail, lazy tab activation, floating dock redocking, and theme propagation.
* `MainWindowDebugger.cpp` & `MainWindowExecution.cpp`: `Debug` actions, non-linear execution (`nexti`, `Ctrl+F10`, PC jump, early return, `rbreak`), master `setFocusedRank()` sync hub, coordinator signal wiring, `/proc` and remote attach, and `+x`/build preflight checks.
* `MainWindowNavigation.cpp`, `MainWindowBinaryNav.cpp` & `MainWindowCohesion.cpp`: Session I/O, workspace PNG snapshots (`--snapshot`), `AddressSpaceNavBar` history, DWARF line/address sync, `F1` documentation lookup, and UI cohesion.
* `MainWindowPlugins.cpp`: Owns `PluginManager`, synchronizes `GdbRankCoordinator` lifecycle callbacks (`on_session_start`, `on_rank_stopped`, `on_session_end`), manages `#mainWindowPluginRestartBanner` (**Hot-Reload Now** / **Restart GridLock Now**), routes `PluginReportDockWidget` tabs and `emit_structured_event` payloads, and populates **Tools -> Plugins**.

### Modular C99 Plugin ABI v2.0 (`include/gridlock/plugin_api.h`)

GridLock exposes a zero-core-linkage pure-C99 binary interface (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`, entry symbol `gridlock_plugin_init`) across modular sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`) with first-class authoring support for **C99**, **C++23**, and the optional **Lua / LuaJIT** scripting host (`plugins/gridlock_lua/`). Documentation is organized into the canonical `docs/plugins/` hub plus host architecture guides:
* [Plugins (User Guide)](Plugins.md): Installing `.so` plugins and `init.lua` scripts, `--config-dir` sandboxing, multi-forge Git installation, `plugins.toml` + `plugins-lock.toml` sync, live **Hot-Reload Now**, workspace `SHA-256` trust approval, and `gridlock --verify-plugin <path>`.
* [Plugin Architecture, Lifecycle & Security](Plugin-Architecture-and-Lifecycle.md): `PluginHostBridge` + `IPluginSubsystem` architecture diagrams, `RTLD_GLOBAL` symbol visibility, pre-`dlopen` trust gating, `PluginVerifier`, and shell-free `PluginInstaller` internals.
* [Plugin API v2.0 Documentation Hub](plugins/README.md): Complete header-verified references for [C99 ABI v2.0](plugins/c99-api.md), [C++23 Plugin Guide](plugins/cpp23-api.md), and [Lua / LuaJIT `gl.*` API](plugins/lua-api.md).

* **Scaffolding, Compiling & Verifying Out-of-Tree Plugins**:
  Generate a complete C++23 or C99 plugin project (with `plugin.map` symbol hiding for live hot-reload) via [`scripts/init_plugin.lua`](../scripts/init_plugin.lua), compile, and run the sandboxed verifier:
  ```bash
  lua scripts/init_plugin.lua --yes --name "My Mesh Probe" --lang c++23 --build meson --dir /tmp/my_mesh_probe
  meson setup /tmp/my_mesh_probe/build /tmp/my_mesh_probe -Dgridlock_include_dir="$PWD/include"
  ninja -C /tmp/my_mesh_probe/build
  ./builddir/gridlock --verify-plugin /tmp/my_mesh_probe/build/libgridlock_my_mesh_probe.so
  ```

---

## 3. Running the 40 Meson Test Suites, Python Script Tests & Strict MkDocs Validation

Delete stale `.gcda` coverage counters (if coverage was previously enabled) and run all 40 Meson suites headlessly (unit test binaries automatically isolate `ConfigManager` into a temporary directory when `GRIDLOCK_TEST_CONFIG_DIR` is unset), followed by the Python `unittest` suite and strict MkDocs documentation check:

```bash
find builddir -name "*.gcda" -delete
QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs

# Python packaging & Wiki->MkDocs preprocessor test suite:
python3 -m unittest discover -s tests/scripts -v

# Strict MkDocs build verification (0 warnings):
TMPW=$(mktemp -d) && cp -a docs/. "$TMPW/" && cp README.md "$TMPW/Home.md" \
  && python3 scripts/prepare_mkdocs_from_wiki.py --wiki-dir "$TMPW" --repo-docs-dir docs --out-dir build_docs \
  && mkdocs build --strict && rm -rf "$TMPW" build_docs site
```

Every C++ test target in `meson.build` runs with `QT_QPA_PLATFORM=offscreen` (40 suites total when built with `-Dlua=auto -Dplugin_playground=true`):

| # | Suite Name | Scope Tested |
| :--- | :--- | :--- |
| 1 | `coordinator_tests` | `GdbRankCoordinator` (including CPU-side mock `rocgdb` MI3 parsing and opt-in live GPU test), `ProcessScanner`, `DeadlockAnalyzer` |
| 2 | `lsp_tests` | `ClangdLspClient` completion, diagnostics, hover, definition, references, rename |
| 3 | `ui_tests` | End-to-end offscreen UI tests across `MainWindow`, perspectives, Search Everywhere, Array Plotter, Pointer Graph, Preferences, Breakpoints, CoW Checkpoints, and Plugin Surfaces |
| 4 | `config_tests` | `ConfigManager` (`--config-dir` / `GRIDLOCK_CONFIG_DIR`, `programArgs`, toolbar layouts, plugin trust) and `SessionManager` |
| 5 | `docset_tests` | `DocsetManager` SQLite3 Zeal `.docset` indexing and `man` lookup |
| 6–13 | `dap_*_tests` (8 suites) | DAP framing, commands, breakpoints/watchpoints, stacktrace, variables, evaluate, lifecycle/SLURM, and memory decoding |
| 14–16 | `hpc_memory_tests`, `stride_security_tests`, `dap_native_bridge_tests` | `NativeMemoryReader` (`process_vm_readv`), `MemoryDiffer`, `MemoryBoundsValidator` guards, and hybrid DAP fast path |
| 17–18 | `sanitizer_tests`, `obfuscator_tests` | `MiSanitizer` injection guards and `TelemetryObfuscator` MTU padding / chaff timing |
| 19–22 | `advanced_features_tests`, `memory_export_tests`, `mi_parser_tests`, `cliparser_tests` | `ElfBinaryInspector`, `MemoryProfiler`, `MemoryExporter`, GDB/MI3 parser, and `CliParser` (`--config-dir`, `--verify-plugin`) |
| 23–27 | `project_scaffolder_tests`, `code_folding_tests`, `workspace_replace_tests`, `launch_config_tests`, `build_profiles_tests` | `ProjectScaffolder`, `CodeFoldingEngine`, `WorkspaceReplaceEngine`, launch config, and build profile escaping |
| 28–29 | `plugin_abi_tests`, `plugin_manager_tests` | Modular ABI v2.0 (`0x00020000u`) `sizeof`/`offsetof` layout gates, `PluginManager`, SHA-256 trust, `PluginInstaller`, `PluginVerifier`, and `IPluginSubsystem` lifecycle |
| 30–31 | `capstone_decoder_tests`, `libdw_dwarf_tests` | Capstone native x86-64/AArch64 disassembly and `libdw` DWARF5 struct layout / cache-line decoding |
| 32–37 | `finalize_wait_detection_tests`, `gdb_crash_resilience_tests`, `filesystem_resilience_tests`, `state_recovery_tests`, `workspace_security_tests`, `adversarial_parser_tests` | MPI finalize/wait analysis, GDB crash recovery, `SafeFileLoader`, `BufferRecoveryJournal`, Trojan Source / ANSI guards, and adversarial MI/DAP fuzzing |
| 38 | `syntax_highlighting_tests` | Theme-aware C/C++, Fortran, Lua, and x86/x86-64 + ARMv8/AArch64 assembly syntax highlighting (`AsmSyntaxRules`) |
| 39 | `lua_plugin_tests` | Optional `libgridlock_lua.so` host: `gl.*` bindings, `defer_fn`, `send_mi_async`, `canvas_on_click`/`canvas_on_key`, watchdog, and untrusted workspace sandbox |
| 40 | `plugin_playground_tests` | Opt-in `PLAYGROUND` sidebar, C99/Lua template loading, isolated reload/unload, log auto-clear, `Ctrl+S` export, and floating popup close-button geometry |

### Developer Scripts (`scripts/README.md`), GPU Opt-In Suites, Coverage & Wiki Sync

For complete usage of every script under `scripts/` (including `init_plugin.lua`, `build_appimage.sh`, `capture_ui.sh`, `run_coverage.sh`, `sync_wiki.sh`, and `e2e_cli_suite.mjs`), see [`scripts/README.md`](../scripts/README.md):

* **Run a Single `QtTest` Slot in `gridlock_ui_tests`**:
  ```bash
  ninja -C builddir gridlock_ui_tests
  QT_QPA_PLATFORM=offscreen ./builddir/gridlock_ui_tests testWorkstationUiCohesionAndIntegratedDocViewer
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
* **Dry-Run GitHub Wiki Synchronization (`scripts/sync_wiki.sh`)**:
  ```bash
  bash scripts/sync_wiki.sh /tmp/gridlock-wiki-preview
  ```

> [!IMPORTANT]
> `scripts/e2e_cli_suite.mjs` is strictly a manual local developer tool and must never be registered in `meson.build` (`meson test`) or invoked inside `.github/workflows/release.yml`.
