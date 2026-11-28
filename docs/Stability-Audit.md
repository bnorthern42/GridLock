# GridLock Stability & Dependency Audit

**Scope:** Technical stability and dependency audit of `src/`, `include/`, `meson.build`, `meson_options.txt`, and `tests/` on `master` (GridLock `v0.9.1`, reconciled through `d0c254e`).  
**Goal:** Track fragile external boundaries, build/packaging hazards on HPC clusters, file complexity hotspots, and test coverage gaps in a single living hardening checklist.  
**Reconciliation Status (through `d0c254e`):** **21 Completed (`[x]`)** | **2 Remaining (`[ ]`)** across Sections 3 and 4; `8` pre-existing C++ files remain above the `800`-line `agent.md` ceiling (down from `11` baseline files after `ClangdLspClient.cpp`, `ClangdLspNavigation.cpp`, and `tests/hpc/test_coordinator.cpp` were reduced below `800` lines). Companion documentation and onboarding updates also landed (`6a55e39`, `939d867`, `e1ae09a`, `cd3a60f`: streamlined `README.md` with Beta Status callout, `remote.toml` vs. Slurm clarification, `docs/Gallery.md`, and `docs/GDB-Reference.md`).

---

## 1. Executive Risk Summary

| Priority | Subsystem | Status | Core Finding | Primary Locations |
| :---: | :--- | :--- | :--- | :--- |
| **High** | **GDB/MI Parsing** | Resolved (`37dc8fe`) | Non-balanced regex `\{([^{}]+)\}` for `201^done,variables=[...]` and `[^}]*` inside `*stopped` `frame={...}` replaced with quote- and escape-aware balanced-delimiter scanning (`gridlock::mi::*`) | `src/core/hpc/gdb/GdbMiParser.hpp`, `src/core/hpc/gdb/GdbMiParser.cpp` |
| **High** | **MPI Launch & Env** | Resolved (`c7b8c03`, `6f3bf47`, `af9dd81`) | Unconditional `/usr/lib64/openmpi/lib` prepend fixed (`c7b8c03`), implementation-aware MPI launcher flags (`6f3bf47`), dead-PID `/tmp/gridlock_mi_*` FIFO sweep, multi-node hostfile/Slurm FIFO guard, and current-UID `/dev/shm/psm3_shm.*` cleanup + `FI_PROVIDER=tcp` guidance landed (`af9dd81`) | `src/core/hpc/gdb/MpiLauncherCommandBuilder.hpp`, `src/core/hpc/system/HpcIpcCleaner.hpp`, `src/core/hpc/gdb/GdbRankCoordinator.cpp`, `src/ui/dialogs/project/ProjectWizard.cpp` |
| **High** | **Build / Qt6 Deps** | Resolved (`6e94b58`, `504432c`) | Pruned unused `Qt6::Qml` / `Qt6::OpenGLWidgets`, moved `Qt6::Test` to test targets, gated `Qt6::Svg` (`-Dsvg=auto`, `6e94b58`) and `Qt6::Sql` (`-Dsql=auto`, `504432c`), fixed `Qt-Advanced-Stylesheets` include flag, and made `mpicc`/`mpicxx` tutorials optional | `meson.build`, `meson_options.txt`, `src/ui/dialogs/graph/PointerGraphDialog.cpp`, `src/core/managers/DocsetManager.cpp` |
| **High** | **LSP & DAP Framing** | Resolved (`8cb4033`, `330bded`, `d0c254e`) | Shared bounded `JsonRpcFramer` (`16 MiB` frame / `32 MiB` buffer caps, `Content-Length: 0` guard), `compile_commands.json` auto-discovery, opt-in `GRIDLOCK_DAP_TRACE` (`8cb4033`), full LSP client consolidation (`LspCoordinator` retired into `ClangdLspClient`, `330bded`), bounded `clangd` crash-restart exponential backoff & circuit breaker, pre-launch `lldb-dap` executable verification, and per-request DAP timeout expiration (`d0c254e`) landed | `src/core/utils/JsonRpcFramer.hpp`, `src/core/utils/ClangdLspClient.cpp`, `src/core/utils/ClangdLspNavigation.cpp`, `src/core/hpc/dap/DapCoordinator.cpp` |
| **Medium** | **Slurm & Teardown** | Partially Resolved (`c7b8c03`) | Non-blocking detached `scancel` landed in `DapCoordinator` and `LocalSlurmBackend::~LocalSlurmBackend()`; `.gridlock/slurm_staging/` pruning and ephemeral SSH `-L` local port probing remain open | `src/core/hpc/system/LocalSlurmBackend.cpp`, `src/core/hpc/dap/DapCoordinator.cpp` |
| **Medium** | **GDB/MI Boundary Leakage** | Resolved (`e7f485d`, `8db875a`) | Out-of-parser raw MI commands/scraping eliminated across `DeadlockAnalyzer`, `PluginHostBridge`, and `DebugCommands` (`e7f485d`), and `*stopped` frame filtering hardened so stripped, OpenMP, and Fortran/Odin/Zig stops pause in `DisassemblyView` (`8db875a`) | `src/core/hpc/gdb/GdbMiParser.hpp`, `src/core/hpc/gdb/GdbMiParser.cpp`, `src/ui/MainWindowExecution.cpp` |
| **Medium** | **Plugin C ABI Boundary** | Resolved (`0a878d3`) | Added `try/catch` exception firewalls across all plugin lifecycle calls, bounded `struct_size` + `reserved_flags == 0` validation, and automatic per-plugin `alloc_bytes` leak reclamation | `src/core/plugins/PluginManager.cpp`, `src/core/plugins/PluginHostBridge.hpp` |
| **Medium** | **Complexity Ceiling** | Partially Resolved (`8cb4033`, `330bded`, `8db875a`) | `ClangdLspClient.cpp` (`787` lines), `ClangdLspNavigation.cpp` (`686` lines), and `tests/hpc/test_coordinator.cpp` (`770` lines) reduced below the `800`-line ceiling; `8` pre-existing C++ files remain above the `800`-line `agent.md` ceiling | See Section 2 Watchlist |
| **Low** | **Docs vs. `--nx` Mismatch** | Resolved (`6a55e39`, `baf2a79`) | Misleading `.gdbinit` preservation claim removed from `README.md` (`6a55e39`) and opt-in **Preferences -> Debugger** checkbox (`loadUserGdbInit`, default `false`) added to control `--nx` via `GdbRankCoordinator::buildGdbBaseArgs` (`baf2a79`) | `src/core/hpc/gdb/GdbRankCoordinator.cpp`, `src/ui/dialogs/preferences/DebuggerSettingsPage.cpp`, `README.md` |

---

## 2. File Size & Complexity Watchlist (`>= 650` Lines)

Live line-count inventory across `src/`, `include/`, and `tests/` (`agent.md` ceiling: strictly `< 800` lines).

### Files Exceeding the `800`-Line Ceiling (8 Remaining, 3 Resolved)

| Lines | File | Status / Recommended Decomposition |
| :---: | :--- | :--- |
| **921** | `src/ui/dialogs/graph/PointerGraphLayout.cpp` | Open: split Sugiyama rank/crossing-reduction pass from edge routing & SVG/QPainter geometry helpers |
| ~~907~~ **787** | `src/core/utils/ClangdLspClient.cpp` | **Resolved (`8cb4033`, `330bded`, `d0c254e`)**: extracted `JsonRpcFramer.hpp` and `ClangdLspScopeAnalyzer.hpp`, unified `LspCoordinator` lifecycle, and added crash-restart backoff while staying below `800` lines |
| **880** | `src/ui/views/SourceCodeView.hpp` | Open: move inline helper structs/slots into `SourceCodeView.cpp` or a dedicated `SourceCodeGutterTypes.hpp` |
| **865** | `tests/ui/test_ui_aux.cpp` | Open: split by domain (build/terminal vs. editor/theme tests) |
| **857** | `tests/ui/test_ui.cpp` | Open: split static ELF/disassembly tests into a dedicated UI test translation unit |
| ~~854~~ **686** | `src/core/utils/ClangdLspNavigation.cpp` | **Resolved (`330bded`)**: extracted stateless path, hover markdown, `WorkspaceEdit`, and lexical helpers into `ClangdLspTextHelpers.hpp` |
| **836** | `src/ui/views/DisassemblyAnalysis.cpp` | Open: separate CFG basic-block graph builder from instruction annotation/xref extraction |
| ~~833~~ **770** | `tests/hpc/test_coordinator.cpp` | **Resolved (`8db875a`)**: compacted verbose boilerplate below the `800`-line ceiling while adding stripped/OpenMP/Fortran/`solib-event` stop coverage |
| **813** | `src/core/models/VariableTreeModel.cpp` | Open: extract value formatting / type-badge helpers into a small `VariableFormatters.hpp` |
| **811** | `src/core/managers/ThemeManager.cpp` | Open: split built-in palette definitions (`ThemePalettes.cpp`) from QSS template rendering/caching |
| **807** | `src/ui/dialogs/project/ProjectSettingsDialog.cpp` | Open: extract per-tab form builders into dedicated helper functions/files |

### Files Approaching the Ceiling (`650` to `799` Lines: Current Watchlist)

| Lines | File | Category |
| :---: | :--- | :--- |
| 798 | `src/ui/dialogs/plotter/ArrayPlotCanvas.cpp` | Caution (2 lines below ceiling) |
| 796 | `src/ui/dialogs/debugger/ConditionalBreakpointDialog.cpp` | Caution |
| 795 | `tests/core/test_plugin_manager.cpp` | Caution |
| 793 | `tests/ui/test_ui_cohesion.cpp` | Caution |
| 792 | `tests/ui/test_ui_debugger.cpp` | Caution |
| 790 | `tests/core/test_plugin_abi.cpp` | Caution |
| 790 | `src/ui/dialogs/preferences/PluginSettingsPage.cpp` | Caution |
| 787 | `src/ui/MainWindowPlugins.cpp` | Caution |
| 787 | `src/core/utils/ClangdLspClient.cpp` | Caution |
| 784 | `tests/ui/test_ui_viz_and_ux.cpp` | Caution |
| 784 | `src/core/plugins/PluginHostBridge.cpp` | Caution |
| 783 | `src/ui/dialogs/debugger/AttachProcessDialog.cpp` | Caution |
| 782 | `tests/ui/test_ui_capture.cpp` | Caution |
| 781 | `src/core/plugins/PluginInstaller.cpp` | Caution |
| 780 | `src/core/plugins/PluginManager.cpp` | Caution |
| 770 | `tests/hpc/test_coordinator.cpp` | Watch |
| 765 | `src/core/hpc/system/LocalSlurmBackend.cpp` | Watch |
| 760 | `tests/ui/test_ui_plugins.cpp` | Watch |
| 759 | `src/ui/dialogs/graph/PointerGraphDialog.cpp` | Watch |
| 729 | `src/ui/GdbConsoleWidget.cpp` | Watch |
| 720 | `src/ui/MainWindowToolbar.cpp` | Watch |
| 696 | `include/gridlock/plugin_api.h` | Frozen ABI Header (do not split) |
| 686 | `src/core/utils/ClangdLspNavigation.cpp` | Watch |
| 681 | `tests/core/test_config.cpp` | Watch |
| 676 | `src/ui/MainWindowBuild.cpp` | Watch |
| 674 | `tests/hpc/test_lsp.cpp` | Watch |
| 672 | `src/ui/widgets/ReferenceManualWidget.cpp` | Watch |
| 654 | `src/core/plugins/PluginManifest.cpp` | Watch |
| 652 | `src/ui/MainWindowDocks.cpp` | Watch |

---

## 3. Subsystem Hardening Checklists

### 3.1 GDB/MI Protocol & Pretty-Printer Fragility

- [x] **Replace flat regexes with a real balanced-brace & quote-aware GDB/MI3 tuple scanner (`GdbMiParser.hpp` / `GdbMiParser.cpp`)** (Completed in `37dc8fe`):
  - Replaced `varTupleRe("\\{([^{}]+)\\}")` (`201^done,variables=[...]` / `locals=[...]`), `frame=\{[^}]*...` (`*stopped`), `changelist` `\{([^}]+)\}`, watchpoint `[^}]*`, and hover `100^done` unescaped-quote regexes with quote- and escape-aware linear-time balanced-delimiter scanning in `src/core/hpc/gdb/GdbMiParser.hpp` (`gridlock::mi::*`).
- [x] **Eliminate out-of-parser MI traffic** (Completed in `e7f485d`):
  - Routed `src/core/hpc/analysis/DeadlockAnalyzer.cpp` exclusively through `GdbRankCoordinator::requestStackAndThreads` / `IBackendCoordinator::stackTraceUpdated`, removing untokenized `-stack-list-frames 0 3` emission and raw `gdbOutputReceived` scraping.
  - Routed `src/core/plugins/PluginHostBridge.cpp` DWARF type lookup through `GdbRankCoordinator::requestPluginTypeQuery` / `pluginTypeReady` parsed in `GdbMiParser.cpp` with automatic `-var-delete` cleanup.
  - Moved `src/core/commands/DebugCommands.cpp` `SIGFPE` trapping onto polymorphic `IBackendCoordinator::setSignalDisposition("SIGFPE", true, true, false)`.
- [x] **Harden frame-stop filtering for non-C++ / DWARF5 targets** (Completed in `8db875a`):
  - Replaced the narrow missing-file auto-continue allowlist in `src/core/hpc/gdb/GdbMiParser.cpp` with `gridlock::mi::evaluateStoppedMiRecord` / `shouldAutoContinueStop` (`src/core/hpc/gdb/GdbMiParser.hpp`) so `breakpoint-hit`, watchpoint, signal, exception, stepping, function-finished, location-reached, and exit stops always pause regardless of missing/`"??"` `fullname`, OpenMP (`_omp_fn.`, `._omp_fn`, `GOMP_`, `__kmpc_`), Fortran (`MAIN__`, `_gfortran_`), and Odin/Zig (`main.main`, `__zig_`, `runtime.`) frames are never auto-continued, only unmapped `solib-event` trampolines auto-continue, and `MainWindow::focusDisassemblyFallbackForStop` opens and focuses `DisassemblyView` at `addr`.
- [x] **Make `.gdbinit` / pretty-printer loading opt-in via Preferences** (Completed in `6a55e39`, `baf2a79`):
  - Removed misleading automatic `.gdbinit` claim from `README.md` (`6a55e39`), added persisted `DebuggerSettings::loadUserGdbInit` (default `false` in `QSettings`) and **Load user .gdbinit / Python pretty-printers** checkbox in **Preferences -> Debugger** (`DebuggerSettingsPage`), and routed all GDB launch/attach argument lists in `GdbRankCoordinator.cpp` through `GdbRankCoordinator::buildGdbBaseArgs(bool loadUserGdbInit)` so `--nx` is preserved by default and omitted only on explicit user opt-in (`baf2a79`).

### 3.2 MPI Launchers, Slurm, & Cluster Environment

- [x] **Remove unconditional OpenMPI `LD_LIBRARY_PATH` injection** (Completed in `c7b8c03`):
  - Replaced the unconditional `/usr/lib64/openmpi/lib:/usr/lib/openmpi/lib:` prepend in `src/core/hpc/gdb/GdbRankCoordinator.cpp` with `GdbRankCoordinator::resolveMpiLdLibraryPath(...)`: user MPI stacks (`MPI_ROOT`, `I_MPI_ROOT`, `MPICH_DIR`, `OPENMPI_DIR`, `CRAY_MPICH_DIR`, existing `LD_LIBRARY_PATH` entries containing `mpi`/`spack`, or non-system `mpirun`/`mpiexec` paths) are preserved untouched, and existing system OpenMPI directories are appended (never prepended) only when system OpenMPI is active.
- [x] **Make MPI launcher flags implementation-aware (`OpenMPI` vs. `MPICH` / `Intel MPI` / `Custom`)** (Completed in `6f3bf47`):
  - Added `MpiLauncherCommandBuilder` (`src/core/hpc/gdb/MpiLauncherCommandBuilder.hpp`) with cached `mpirun --version` classification (`OpenMPI` / `OpenRTE` / `PRRTE` vs. `HYDRA` / `MPICH` / `Intel(R) MPI`), persisted `DebuggerSettings::mpiLauncherFamily` (`auto`, `openmpi`, `mpich`, `custom`), and UI controls + live command preview in `ProjectWizard` and **Preferences -> Debugger**, translating `-np`/`--hostfile`/`--map-by node`/`--tag-output`/`--oversubscribe` vs. `-n`/`-f`/`-ppn 1`/`-l` (omitting `--oversubscribe`) and supporting a raw-flags `Custom` escape hatch.
- [x] **Relocate or gate MPMD FIFO temp directories and add crash cleanup** (Completed in `af9dd81`):
  - Added `HpcIpcCleaner` (`src/core/hpc/system/HpcIpcCleaner.hpp`) and wired dead-PID `/tmp/gridlock_mi_<pid>_*` sweeping (`kill(pid, 0)` / `ESRCH`) into `GdbRankCoordinator` startup and pre-launch, gated multi-node hostfile (`--hostfile` / `-f` with remote hosts) and multi-node Slurm (`SLURM_NNODES > 1`) launches with an actionable warning steering users to `gdbserver --multi` / `LocalSlurmBackend`, added current-UID `/dev/shm/psm3_shm.*` reclamation via **Tools -> Clean Stale HPC Shared Memory (`/dev/shm/psm3_shm.*`)...**, and documented PSM3 / `FI_PROVIDER=tcp` cleanup in `docs/MPI-Diagnostics-and-HPC-Analysis.md`.
- [x] **Make `DapCoordinator` and `LocalSlurmBackend` destructor Slurm cancellation non-blocking** (Completed in `c7b8c03`):
  - Replaced blocking `QProcess::execute("scancel", ...)` in `src/core/hpc/dap/DapCoordinator.cpp` with `DapCoordinator::cancelSlurmJobDetached(...)` (`QProcess::startDetached`), and updated `LocalSlurmBackend::~LocalSlurmBackend()` in `src/core/hpc/system/LocalSlurmBackend.cpp` to dispatch detached `scancel` when `m_activeJobId > 0` on destructor teardown.
- [ ] **Remaining `LocalSlurmBackend` staging cleanup & SSH port probing**:
  - Prune staged files in `.gridlock/slurm_staging/` once a job terminates, and probe free ephemeral local ports (`QTcpServer` bind-to-0) for SSH `-L 127.0.0.1:<local>:<remote>` forwards (`src/core/hpc/system/LocalSlurmBackend.cpp`) instead of assuming `effBasePort + r` is locally free on shared login nodes.

### 3.3 LSP / DAP & External Tool Integration

- [x] **Consolidate duplicate LSP clients (`LspCoordinator` + `ClangdLspClient`)** (Completed in `330bded`):
  - Retired `src/core/hpc/lsp/LspCoordinator.{hpp,cpp}` and removed dead `m_lspCoordinator` wiring from `MainWindow` and `meson.build`, consolidating all `clangd` process management, `JsonRpcFramer` framing, `compile_commands.json` discovery/override, `didOpen`/`didChange`/`didClose` (wired into `EditorTabManager`), async hover, diagnostics, completion, navigation, missing-binary pre-check, bounded `m_completedResponses` eviction (`128` max), and crash-recovery state reset into `ClangdLspClient` (`src/core/utils/ClangdLspClient.{hpp,cpp}`, `ClangdLspNavigation.cpp`, `ClangdLspTextHelpers.hpp`).
- [x] **Enforce framing safety, `compile_commands.json` discovery, & DAP trace gating** (Completed in `8cb4033`):
  - **Fixed `Content-Length: 0` deadlock & added strict upper bounds** across `ClangdLspClient` and `DapCoordinator` via shared `JsonRpcFramer` (`16 MiB` max frame payload, `32 MiB` max rolling receive buffer, `16 KiB` header cap, case-insensitive `Content-Length:` parsing, and clean stream recovery on malformed/oversized headers).
  - **Replaced hardcoded `--compile-commands-dir=build`** with `setCompileCommandsDir(...)` and automatic `compile_commands.json` discovery across explicit override, `builddir/`, `build/`, `build_meson/`, `build_cmake/`, and project root (omitting `--compile-commands-dir` when absent).
  - **Gated verbose DAP protocol logging**: `[DAP Sniffer]` TX/RX JSON dumps in `src/core/hpc/dap/DapCoordinator.cpp` are now disabled by default and enabled only when `GRIDLOCK_DAP_TRACE=1` (or `gridlock.dap` debug logging) is active.
- [x] **Remaining LSP/DAP resilience follow-ups** (Completed in `d0c254e`):
  - Added bounded exponential crash-restart backoff (`500 ms -> 1 s -> 2 s -> 4 s`), `30 s` healthy-uptime counter reset, and a 3-crash-in-60-second circuit breaker with `serverStatusWarning` and explicit `start()` / `restart()` recovery in `ClangdLspClient`.
  - Added `DapCoordinator::resolveAdapterExecutable` pre-launch executable verification across `startAdapter`, `validateLaunchEnvironment`, `launchParallelSession`, and `attachToProcess` so missing or non-executable `lldb-dap` binaries fail immediately with an actionable message.
  - Added per-request DAP timeout tracking and periodic sweep expiration (`15,000 ms` default, configurable via `setRequestTimeoutMs`) in `DapCoordinator` emitting `requestTimedOut` / `errorOccurred` (plus caller/session failure callbacks) and purging expired entries from pending request maps.

### 3.4 C ABI Plugin Surface (`include/gridlock/plugin_api.h` & `src/core/plugins/`)

- [x] **Guard all host-to-plugin ABI calls with `try/catch` boundaries** (Completed in `0a878d3`):
  - Wrapped `gridlock_plugin_init_v1`, `on_session_start`, `on_rank_stopped`, `on_session_end`, `on_theme_changed`, and `shutdown` invocations in `src/core/plugins/PluginManager.cpp` with `try { ... } catch (const std::exception& e) ... catch (...)` boundaries so exceptions from third-party C++ plugins never propagate across `extern "C"` frames.
- [x] **Tighten `GridLockPluginDescriptor` validation** (Completed in `0a878d3`):
  - `src/core/plugins/PluginManager.cpp` enforces `sizeof(GridLockPluginDescriptor) <= desc.struct_size <= kMaxSupportedPluginDescriptorSize` (`+256` bytes) and `desc.reserved_flags == 0`, rejecting malformed descriptors cleanly and unloading the shared library.
- [x] **Guarantee per-plugin `alloc_bytes` reclamation on failed init and unload** (Completed in `0a878d3`):
  - Tracked active host-allocated pointers per `PluginBindingContext` inside `PluginHostBridge` (`src/core/plugins/PluginHostBridge.hpp`) and wired `PluginHostBridge::reclaimPluginAllocations(...)` into both `teardownUncommitted` (failed/throwing init) and `shutdownAndUnloadHandle` (unload/hot-reload).
- [x] **Preserve existing ABI strengths & add sanitized GDB/MI trace export** (Completed in `0a878d3`):
  - Preserved the 16-byte versioned header layout locks (`tests/core/test_plugin_abi.cpp`), pre-`dlopen` workspace SHA-256 trust gating, `ScopedCallbackDepth` re-entrancy deferral, and Linux `STB_GNU_UNIQUE` hot-reload banner, and added `GdbMiTranscriptRecorder` (`src/core/hpc/gdb/GdbMiTranscriptRecorder.hpp`), **Tools -> Export Sanitized GDB/MI Trace...**, and `--export-mi-trace <file>` for deterministic cluster bug reproduction.

### 3.5 `meson.build`, Qt6 Modules & HPC Cluster Packaging

- [x] **Remove unused Qt6 modules (`Qml`, `OpenGLWidgets`), split `Qt6::Test`, and gate `Qt6::Svg`** (Completed in `6e94b58`):
  - Removed unused `Qml` and `OpenGLWidgets` modules from `meson.build`, moved `Test` strictly into `qt6_test_dep` for test targets, and gated `Qt6::Svg` behind `-Dsvg=auto|enabled|disabled` (`GRIDLOCK_HAS_QT_SVG`) with a clean PNG-only fallback in `src/ui/dialogs/graph/PointerGraphDialog.cpp`.
- [x] **Fix the `Qt-Advanced-Stylesheets` Meson sandbox violation** (Completed in `6e94b58`):
  - Replaced direct `include_directories('external/Qt-Advanced-Stylesheets/src')` in `meson.build` with an explicit `-isystem` compiler flag so Meson configures with zero sandbox warnings.
- [x] **Make C/C++ tutorial build targets optional when MPI compilers are absent** (Completed in `6e94b58`):
  - Guarded `mpi_mm_bin` (`mpicc`) and `catchpoint_exceptions_bin` (`mpicxx`) with `find_program(..., required: false)` alongside `stencil_omp_bin`, so `ninja -C builddir` succeeds without MPI wrappers in `PATH`.
- [x] **Make `Qt6::Sql` (`QSQLITE`) an optional Meson feature (`-Dsql=auto`)** (Completed in `504432c`):
  - Added `option('sql', type: 'feature', value: 'auto')` in `meson_options.txt`, removed `Sql` from unconditional `qt6_core_dep` in `meson.build`, gated `DocsetManager` SQLite indexing and `tests/core/test_docset.cpp` behind `GRIDLOCK_HAS_QT_SQL` (preserving built-in MPI/ABI/x86_64/man-page manuals and surfacing an informative disabled-state notice in Preferences -> Docsets), and verified a minimal headless cluster build (`-Dsql=disabled -Dsvg=disabled -Dqtermwidget=disabled`) builds and passes all 24 test suites.

---

## 4. Test Coverage Gaps & Recommended PR Gates

### Coverage Status in `tests/` (24 Current Suites)

| Area | Current Verified Coverage | Remaining Regression Gaps |
| :--- | :--- | :--- |
| **GDB/MI Parser** | `test_mi_parser.cpp`, `test_coordinator.cpp`, `test_advanced_features.cpp`, and `test_ui_cohesion.cpp` cover MI3 records, ROCm lanes, Fortran helpers, GDB 14+ nested `{...}` pretty-printers, multi-arg `*stopped` frames, truncated MI inputs (`37dc8fe`), `GdbMiTranscriptRecorder` ring-buffer/redaction (`0a878d3`), coordinator-routed deadlock/plugin/SIGFPE MI flows (`e7f485d`), and stripped/OpenMP/Fortran/Odin/Zig frame-stop pauses with `DisassemblyView` fallback and `solib-event` auto-continue (`8db875a`) | Real golden captures from GDB 12/14/16, `ifx`, and `rocgdb` |
| **MPI & Slurm Launchers** | `test_config.cpp`, `test_mi_parser.cpp`, `test_dap_lifecycle.cpp`, `test_ui_cohesion.cpp`, `test_ui_capture.cpp`, and `test_ui_plugins.cpp` cover offline `sbatch`/`squeue`/`scontrol`/`scancel` shims, `resolveMpiLdLibraryPath` preservation, detached `DapCoordinator` `scancel`, `LocalSlurmBackend` destructor `scancel` (`c7b8c03`), `MpiLauncherCommandBuilder` OpenMPI / PRRTE / MPICH Hydra / Intel MPI / Custom classification and flag translation (`6f3bf47`), and dead-PID FIFO sweep + multi-node guard + current-UID PSM3 SHM cleanup (`af9dd81`) | SSH `-L` local port collision fallback & `.gridlock/slurm_staging/` pruning |
| **LSP & DAP Transport** | `test_lsp.cpp`, `test_dap_parser.cpp`, and `test_dap_lifecycle.cpp` cover `Content-Length: 0` recovery, split/back-to-back frames, oversized frame & rolling-buffer caps, `compile_commands.json` precedence, `GRIDLOCK_DAP_TRACE` gating (`8cb4033`), unified `ClangdLspClient` single-process lifecycle (`330bded`), crash-restart exponential backoff & circuit-breaker recovery, pre-launch `lldb-dap` executable verification, and DAP per-request timeout expiration (`d0c254e`) | None for core transport & lifecycle resilience |
| **C ABI Plugins** | `test_plugin_abi.cpp`, `test_plugin_manager.cpp`, and `test_ui_plugins.cpp` cover ABI layout locks, SHA-256 trust, verifier leaks, oversized `struct_size`, nonzero `reserved_flags`, throwing `init`/lifecycle/shutdown callbacks, and leaked `alloc_bytes` auto-reclamation (`0a878d3`) | None for core ABI v1.0 boundary safety |
| **Build Matrix** | Default local build verified with full Qt6 + `qtermwidget6` + `mpif90`, plus pruned `Qml`/`OpenGLWidgets`/`Test` (`6e94b58`) and minimal headless build (`-Dsql=disabled -Dsvg=disabled -Dqtermwidget=disabled`, `504432c`) passing all 24 suites | CI matrix job testing minimal HPC configuration (`-Dsql=disabled -Dsvg=disabled -Dqtermwidget=disabled`, no `mpicc`/`mpicxx`/`mpif90`) |

### Recommended Diagnostic & PR Gate Improvements

- [x] **Sanitized MI Session Trace Export** (Completed in `0a878d3`): Implemented `GdbMiTranscriptRecorder` (`4,096` lines / `2 MiB` ring buffer), deterministic path/user/host/env redaction, **Tools -> Export Sanitized GDB/MI Trace...**, and `--export-mi-trace <file>` so cluster users can attach reproducible bug reports across GDB 12/14/16+, OpenMPI, MPICH, and Slurm versions.
- [x] **Contributor & PR Gate Policy (`CONTRIBUTING.md`, `.github/pull_request_template.md`, `.github/ISSUE_TEMPLATE/bug_report.yml`)** (Completed in `0e7658b`): Documented the reproducer-first sanitized GDB/MI trace policy for unreproducible cluster/hardware bugs, mandatory failing-before / passing-after regression tests (`QT_QPA_PLATFORM=offscreen meson test`), `< 800`-line C++ file ceiling, and frozen `include/gridlock/plugin_api.h` compatibility rules.
- [ ] **Golden GDB/MI Fixture Test Suite (`tests/hpc/fixtures/`) & Minimal-HPC CI Matrix**:
  - Store real captured GDB/MI3 transcripts from GDB 12/14/16, `gfortran`, `ifx`, `rocgdb`, and `libstdc++`/`libc++` pretty-printers and replay them deterministically on every PR.
  - Enforce automated GitHub Actions checks for `< 800`-line file growth and minimal-dependency headless HPC builds (`-Dsql=disabled -Dsvg=disabled -Dqtermwidget=disabled`).
