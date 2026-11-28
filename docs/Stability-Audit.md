# GridLock Stability & Dependency Audit

**Scope:** Technical stability and dependency audit of `src/`, `include/`, `meson.build`, `meson_options.txt`, and `tests/` on `master` (GridLock `v0.9.1`, reconciled through `d0c254e`).  
**Goal:** Track fragile external boundaries, build/packaging hazards on HPC clusters, file complexity hotspots, and test coverage gaps in a single living hardening checklist.  
**Reconciliation Status (through `f76cd47` + Phase 2 UI/UX & Architectural Cohesion Audits):** **Phase 1: 21 Completed (`[x]`) | 2 Remaining (`[ ]`)** across Sections 3 and 4; **Phase 2 UI/UX Addendum (Section 5, 2026-11-28): 25 Open Items (`[ ]`)** (`11 High`, `12 Medium`, `2 Low`); **Architectural Cohesion & Directory Audit (Section 6, 2026-11-28): 15 Open Items (`[ ]`)** across directory layout (`5`), mixed-responsibility translation units (`6`), and core/UI & Meson build modularity (`4`); **Totals across document: 21 Completed (`[x]`) | 42 Remaining (`[ ]`)**. `8` pre-existing C++ files remain above the `800`-line `agent.md` ceiling (down from `11` baseline files after `ClangdLspClient.cpp`, `ClangdLspNavigation.cpp`, and `tests/hpc/test_coordinator.cpp` were reduced below `800` lines). Companion documentation and onboarding updates also landed (`6a55e39`, `939d867`, `e1ae09a`, `cd3a60f`: streamlined `README.md` with Beta Status callout, `remote.toml` vs. Slurm clarification, `docs/Gallery.md`, and `docs/GDB-Reference.md`).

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

---

## 5. Phase 2 Deep UI/UX, Edge-Case & Scalability Audit Addendum (2026-11-28)

**Baseline Audited:** `master` at `a8c8734` (read-only audit across `src/`, `include/`, `tests/`, and `meson.build`).  
**Summary:** **25 Open Findings (`[ ]`)** across 5 subsystem categories (**11 High**, **12 Medium**, **2 Low**).

| Category | High | Medium | Low | Total Open (`[ ]`) |
| :--- | :---: | :---: | :---: | :---: |
| **5.1 Toolbar & Action Persistence** | 1 | 2 | 2 | **5** |
| **5.2 Docks, Tabs & Focus** | 2 | 4 | 0 | **6** |
| **5.3 Dialogs & GUI-Thread Blocking** | 4 | 2 | 0 | **6** |
| **5.4 High-Rank UI Performance & Theme Polish** | 2 | 3 | 0 | **5** |
| **5.5 Core Lifecycle & File Size Watchlist** | 2 | 1 | 0 | **3** |
| **Total** | **11** | **12** | **2** | **25** |

---

### 5.1 Toolbar & Action Persistence

- [ ] **[High] Prevent completely empty `MainToolbar` layouts and decoupled Binary navigation buttons in toolbar customization**:
  - **Locations:** `src/ui/dialogs/preferences/PreferencesDialog.cpp:421-428`, `src/core/managers/ConfigManagerToml.cpp:218-237`, `src/core/managers/ConfigManagerToml.cpp:273-275`, `src/ui/MainWindowToolbar.cpp:527-540`, `src/ui/MainWindowToolbar.cpp:574-578`.
  - **Symptom & Reproduction:** Open **Edit -> Preferences -> Appearance -> Toolbar**, add two `[ Spacer (24px) ]` or `[ Separator ]` entries, remove every real control item from `#toolbarLayoutList` (`count() > 1` stays true), and click **Apply** or **OK**. `#MainToolbar` renders completely blank with zero Run, Build, Step, Stop, or Perspective buttons and persists that broken state across restarts. In addition, removing only `Search Everywhere` silently teleports `navBackButton`, `navForwardButton`, and `cutterSeekBar` next to `Workspace Perspectives` or the far right edge because they have no standalone customization token.
  - **Root Cause:** `removeBtn`'s handler (`PreferencesDialog.cpp:423`) checks `m_toolbarLayoutList->count() > 1` without checking whether at least one real control token (`kKnownControls`) remains, and `normalizeToolbarTokens()` (`ConfigManagerToml.cpp:231-236`) accepts layouts composed solely of `"spacer"` / `"flex_spacer"` / `"separator"` as non-empty so `setToolbarLayout()` skips the `defaultToolbarLayout()` fallback. Meanwhile `m_navBackTbAct`, `m_navForwardTbAct`, and `m_seekBarTbAct` are hardcoded onto the `"search_everywhere"` branch (`MainWindowToolbar.cpp:527-532`).
  - **Remediation Plan:** Require at least one real control token (`kKnownControls`) in both `PreferencesDialog` (disabling `Remove` on the last remaining control item) and `normalizeToolbarTokens()` (returning `{}` so `setToolbarLayout()` falls back to `defaultToolbarLayout()` when only spacers/separators remain), and give Binary address navigation (`address_nav`) an explicit token or dedicated `AddressNavToolbar` placement.

- [ ] **[Medium] Restore toolbar row break in `Reset Toolbars` and remove vertical-docking `setFixedHeight` collapse**:
  - **Locations:** `src/ui/MainWindowToolbar.cpp:97-100`, `src/ui/MainWindowToolbar.cpp:416-419`, `src/ui/MainWindowToolbar.cpp:686-696`.
  - **Symptom & Reproduction:** (1) Click **View -> Toolbars -> Reset Toolbars**, then switch to **Binary** perspective (or pause in `DisassemblyView`): `MainToolbar` and `AddressNavToolbar` are squeezed side-by-side onto a single horizontal row instead of stacked rows, clipping buttons and crushing the virtual address ribbon. (2) Drag movable `MainToolbar` or `AddressNavToolbar` to the left or right window edge (`Qt::LeftToolBarArea` / `Qt::RightToolBarArea`): the vertical toolbar collapses into a `32 px` (or `22 px`) tall stub hiding almost all controls behind an overflow chevron.
  - **Root Cause:** `setupToolbar()` calls `addToolBarBreak(Qt::TopToolBarArea)` (`MainWindowToolbar.cpp:416`) before adding `AddressNavToolbar`, whereas `Reset Toolbars` (`lines 691-695`) re-adds all `QToolBar*` widgets to `Qt::TopToolBarArea` in a flat loop without `addToolBarBreak()`. Both toolbars set `setMovable(true)` alongside unconditional `setFixedHeight(32)` / `setFixedHeight(22)` (`lines 99, 419`) regardless of `orientation()`.
  - **Remediation Plan:** Re-insert `addToolBarBreak(Qt::TopToolBarArea)` before `AddressNavToolbar` inside the `Reset Toolbars` handler, restrict `AddressNavToolbar` to `Qt::TopToolBarArea | Qt::BottomToolBarArea` (`setAllowedAreas`), and update `MainToolbar`'s height constraint on `QToolBar::orientationChanged` (`setMaximumHeight(32)` only when `Qt::Horizontal`, `QWIDGETSIZE_MAX` when `Qt::Vertical`).

- [ ] **[Medium] Fix startup `restoreState()` / perspective clobbering and double `rebuildToolbarFromLayout()` pass**:
  - **Locations:** `src/ui/MainWindow.cpp:240-249`, `src/ui/MainWindow.cpp:277`, `src/ui/MainWindow.cpp:297`, `src/ui/MainWindowToolbar.cpp:413`, `src/ui/MainWindowToolbar.cpp:432-450`, `src/ui/MainWindowToolbar.cpp:717`, `src/ui/MainWindowCohesion.cpp:200-213`, `src/ui/MainWindowPerspectives.cpp:155-192`.
  - **Symptom & Reproduction:** Switch to `Debug` or `MPI` perspective, customize dock visibility and `MasterHorizontalSplitter` / `MainVerticalSplitter` ratios, exit GridLock, and relaunch. On startup, all restored dock visibilities and custom splitter sizes are immediately overwritten back to `Source` perspective pixel literals (`{1020, 0}` and `{600, 260}`), and `PluginReportDock` is missing when `restoreState()` runs.
  - **Root Cause:** `MainWindow::MainWindow()` calls `restoreState()` and `splitter->restoreState()` (`MainWindow.cpp:243-248`) before `initializePluginSubsystem()` creates `PluginReportDock` (`line 277`), and then unconditionally calls `setWorkspacePerspective("Source")` (`line 297`), clobbering restored dock and splitter layouts. Similarly, `setupToolbar()` runs `rebuildToolbarFromLayout()` (`MainWindowToolbar.cpp:413`) before `harmonizeBottomConsoleTabs()` creates `m_perspSourceBtn..m_perspMpiBtn` (`MainWindowCohesion.cpp:209-212`), requiring a second full toolbar teardown/rebuild at `MainWindowToolbar.cpp:717`.
  - **Remediation Plan:** Construct `PluginReportDock` (and perspective buttons) before calling `rebuildToolbarFromLayout()` and `restoreState()`, persist `MainWindow/Perspective_v9` in `closeEvent()`, and skip overwriting restored dock/splitter geometry with default `"Source"` sizes when `MainWindow/State_v9` exists.

- [ ] **[Low] Replace brittle `&View` mnemonic text match in `registerViewMenuToolbarAndDockActions()`**:
  - **Locations:** `src/ui/MainWindowToolbar.cpp:683`, `src/ui/MainWindow.cpp:500`.
  - **Symptom & Reproduction:** Under desktop environments, platform menu integrations, or translations that strip or relocate `&` mnemonics on `QMenuBar` actions, `viewMenu` lookup fails and **View -> Toolbars**, **Split Editor Right/Down**, **Redock All Floating Panels**, and all dock toggle items disappear from the `View` menu.
  - **Root Cause:** `MainWindowToolbar.cpp:683` checks `action->text() == "&View"` verbatim rather than storing a `m_viewMenu` pointer or matching `objectName()` / stripped title (`remove('&')`, as done for `Debug` in `MainWindow.cpp:307`).
  - **Remediation Plan:** Assign `viewMenu->setObjectName("menuView")` (or keep a `QMenu* m_viewMenu` member on `MainWindow`) in `setupMenu()` and reference it directly in `registerViewMenuToolbarAndDockActions()`.

- [ ] **[Low] Provide vector/font fallback when `Symbols Nerd Font` is absent in `PreferencesDialog` sidebar**:
  - **Locations:** `src/ui/dialogs/preferences/PreferencesDialog.cpp:145-156`, `src/ui/dialogs/preferences/PreferencesDialog.cpp:484-494`.
  - **Symptom & Reproduction:** Open **Edit -> Preferences** (including **Appearance -> Toolbar**) on a clean Linux or HPC X11 image where `Symbols Nerd Font` is not installed: all 11 sidebar category icons render as missing-glyph tofu rectangles (`□`).
  - **Root Cause:** `syncCategoryTreeChrome()` (`PreferencesDialog.cpp:488`) unconditionally draws Private Use Area codepoints (`\uf1fc`, `\uf0ad`, `\uf188`, etc.) using `QFont("Symbols Nerd Font", 11)` without checking `QFontDatabase::hasFamily("Symbols Nerd Font")` or `QFontMetrics::inFontUcs4(...)`.
  - **Remediation Plan:** Check `QFontDatabase::hasFamily(QStringLiteral("Symbols Nerd Font"))` before rasterizing PUA glyphs, falling back to crisp `QPainter` geometric strokes (matching `makeRailIcon` in `MainWindowCohesion.cpp:232-254`) or standard `QStyle` icons when unavailable.

---

### 5.2 Docks, Tabs & Focus

- [ ] **[High] Guard unsaved editor buffers across workspace switches, split re-orientation, and plugin self-restart**:
  - **Locations:** `src/ui/MainWindowBuild.cpp:328`, `src/ui/EditorTabManager.cpp:297-305`, `src/ui/EditorTabManager.cpp:429-453`, `src/ui/MainWindowPlugins.cpp:570-582`.
  - **Symptom & Reproduction:** Modify an open source tab or the secondary split editor (`View -> Split Editor Right`) without saving, then trigger **File -> Open Workspace...**, **File -> Recent Sessions**, **File -> New Project...**, **View -> Split Editor Down**, or **Restart GridLock Now** (`MainWindowPlugins.cpp:570`). All unsaved edits are silently destroyed with zero confirmation prompt. In addition, splitting a file whose companion `.hpp`/`.cpp` is open with unsaved edits loads stale disk contents into an isolated `QTextDocument`, so saving both panes clobbers edits on disk.
  - **Root Cause:** `confirmCloseAllModifiedTabs()` is only called in `MainWindow::closeEvent()` (`MainWindowLifecycle.cpp:325`). `switchWorkspaceDirectory()` calls `clearAllTabs()` (`EditorTabManager.cpp:297-305`), which forces `m_secondaryEditorView->document()->setModified(false)` and closes all tabs unchecked; `splitEditor()` (`lines 429-453`) overwrites `m_secondaryEditorView` without a dirty check and reads companion files from disk; and `restartBtn` (`MainWindowPlugins.cpp:581`) calls `QCoreApplication::quit()`, bypassing `closeEvent()`.
  - **Remediation Plan:** Gate `switchWorkspaceDirectory()` and `restartBtn` with `if (m_editorTabManager && !m_editorTabManager->confirmCloseAllModifiedTabs()) return ...;`, prompt via `promptUnsavedDecision()` before replacing a modified `m_secondaryEditorView` in `splitEditor()`, and seed split buffers from any already-open tab text rather than stale disk bytes.

- [ ] **[High] Auto-save or prompt on modified editor tabs before `Build Target` / `Run Target` compilation**:
  - **Locations:** `src/ui/MainWindowBuild.cpp:234-265`, `src/ui/MainWindowBuild.cpp:420-446`, `src/ui/MainWindowToolbar.cpp:305-310`.
  - **Symptom & Reproduction:** Edit an open C/C++ or Fortran source file (adding lines above a breakpoint) without pressing `Ctrl+S`, then click **Run Target** or press `Ctrl+B` (**Build Target**). Single-file builds skip compilation completely when an older binary exists (`binInfo.lastModified() >= srcInfo.lastModified()` on disk), and Meson/CMake builds compile stale disk sources, causing GDB breakpoints and execution PC markers to land on the wrong lines.
  - **Root Cause:** `EditorTabManager::saveAllModifiedTabs()` is only invoked by `File -> Save All` (`MainWindow.cpp:437`); neither `ensureTargetBinaryCompiled()`, `buildTargetWorkflow()`, nor `rebuildTargetWorkflow()` flushes modified editor tabs to disk prior to timestamp comparison or build invocation.
  - **Remediation Plan:** Flush `m_editorTabManager->saveAllModifiedTabs()` (or prompt according to a save-before-build preference) at the entry of `ensureTargetBinaryCompiled()`, `buildTargetWorkflow()`, and `rebuildTargetWorkflow()`.

- [ ] **[Medium] Wire mid-session tabs and split panes via `sourceViewCreated` and remove duplicate Call Stack context menu**:
  - **Locations:** `src/ui/MainWindowDebugger.cpp:169-196`, `src/ui/MainWindowDebugger.cpp:314-319`, `src/ui/EditorTabManager.cpp:93-106`, `src/ui/EditorTabManager.cpp:410-468`, `src/ui/docks/CallStackDockWidget.cpp:108-114`.
  - **Symptom & Reproduction:** (1) During an active debug pause, open a second source file via `ProjectExplorer` or `F12` Go-to-Definition and configure a **Logpoint** or **Ignore Count** in its gutter: the yellow diamond appears, but GDB never receives `configureBreakpointOptions`. Similarly, open **View -> Split Editor Right** and right-click the split pane to run **Run to Cursor** or **Insert Temporary Breakpoint** before focusing it: nothing happens. (2) Right-click any row in `CallStackDockWidget` and close the popup menu: a second popup menu (`Force Early Return...`) immediately appears.
  - **Root Cause:** `breakpointOptionsChanged` is connected only once at session start (`MainWindowDebugger.cpp:314-319`), while `bindSrcExec` (`lines 169-184`) hooks `currentChanged` instead of `EditorTabManager::sourceViewCreated` (missing `m_secondaryEditorView`). In `MainWindowDebugger.cpp:190`, `rebuildDynamicSourceLineMap()` attaches a second `customContextMenuRequested` lambda onto `CallStackDockWidget`'s table alongside `CallStackDockWidget.cpp:109`.
  - **Remediation Plan:** Centralize all per-`SourceCodeView` signal connections in a single `bindSourceCodeViewSignals(SourceCodeView*)` slot connected to `EditorTabManager::sourceViewCreated`, and move the `Force Early Return...` action into `CallStackDockWidget::createContextMenuForRow()` via a dedicated signal instead of attaching an external context-menu lambda.

- [ ] **[Medium] Fix dead `Alt+B` GDB shortcut, register 13 hardcoded `QShortcut`s in `ShortcutManager`, and stop Terminal key theft**:
  - **Locations:** `src/core/managers/ShortcutManager.cpp:125-135`, `src/core/managers/ShortcutManager.cpp:203-213`, `src/core/commands/DebugCommands.cpp:118-129`, `src/ui/MainWindowCohesion.cpp:135`, `src/ui/MainWindowCohesion.cpp:216-220`, `src/ui/MainWindowCohesion.cpp:270`, `src/ui/MainWindowToolbar.cpp:386-387`, `src/ui/MainWindowBinaryNav.cpp:200`, `src/ui/docks/TerminalDockWidget.cpp:283-290`, `src/ui/docks/TerminalDockWidget.cpp:427-437`.
  - **Symptom & Reproduction:** (1) Press `Alt+B` (`Toggle Line Breakpoint`) with GDB selected: nothing happens. (2) Open **Preferences -> Keybindings**: `F1`, `Alt+1..8`, `Ctrl+M`, `Alt+Left/Right`, and `Ctrl+Shift+F` are invisible to customization and conflict detection, triggering silent Qt `AmbiguousShortcut` failures if bound elsewhere. (3) Focus the embedded `Terminal` dock and press `Ctrl+L`, `Ctrl+P`, `Ctrl+B` (`tmux` prefix), `Ctrl+F`, or `Ctrl+M`: `MainWindow` steals the keystrokes (even triggering a build on `Ctrl+B`), and clicking **Clear Terminal** (`TerminalDockWidget.cpp:289`) sends `"\n"` instead of `"\x0c"`, executing any half-typed shell command.
  - **Root Cause:** `ShortcutManager.cpp:129` `dynamic_cast`s `m_coordinator` to `DapCoordinator*` (ignoring `GdbRankCoordinator` and the editor gutter); 13 `new QShortcut(..., this)` instances bypass `ShortcutManager`; `TerminalDockWidget::eventFilter()` only intercepts `QEvent::ShortcutOverride` for copy/paste; and `clearTerminal()` writes `"\n"` to the PTY.
  - **Remediation Plan:** Route `debug.toggle_breakpoint` to `view->toggleBreakpoint(view->getCurrentLineNumber())`, register all 13 `MainWindow` shortcuts through `ShortcutManager` (marking `existing.isMenuAction = true` on synced `QAction`s), accept `QEvent::ShortcutOverride` for standard terminal control chords (`Ctrl+A..Z` without `Shift`/`Alt`) when the terminal has focus, and send `"\x0c"` (`m_lastClearSentFormFeed = true`) in `clearTerminal()`.

- [ ] **[Medium] Synchronize execution PC highlights, breakpoints, inline variable ghosts, and theme reloads across all open tabs and split panes**:
  - **Locations:** `src/ui/MainWindowDebugger.cpp:438`, `src/ui/MainWindowDebugger.cpp:490`, `src/ui/MainWindowExecution.cpp:352`, `src/ui/MainWindowExecution.cpp:421`, `src/ui/EditorTabManager.cpp:236-253`, `src/ui/EditorTabManager.cpp:527-529`, `src/ui/MainWindowInspection.cpp:142-146`, `src/ui/MainWindowPerspectives.cpp:223-227`, `src/ui/MainWindowPerspectives.cpp:381`.
  - **Symptom & Reproduction:** Pause Rank 0 in `fileA.cpp` and Rank 1 in `fileB.cpp` (or open a split editor), then click **Continue** or **Stop Session**: inactive tabs and the unfocused split pane keep a stale green execution arrow and green line highlight while running or idle. Similarly, inline variable ghost values and gutter breakpoint toggles only update one split pane, and switching themes updates only the active `sourceCodeView()`.
  - **Root Cause:** Continue/stop/exit cleanup calls `highlightExecutionLine(-1)` only on `getSourceCodeView()`; `getSourceCodeViewForFile()` returns only the first matching view; `setInlineVariableValues()` targets only `currentSourceCodeView()`; and `propagateThemeToAllWidgets()` / `applyTypographySettings()` omit `rehighlightAllTabs()` (`m_secondaryEditorView`).
  - **Remediation Plan:** Add `EditorTabManager::clearAllExecutionLines()` and multi-view file lookup (`viewsForFile(path)`) so PC highlights, inline variable ghosts, breakpoint toggles, and `rehighlightAllTabs()` update all primary tabs and `m_secondaryEditorView` uniformly.

- [ ] **[Medium] Clear stale `DifferentialGrid` rows, exited-session inspection views, and `VariablesDockWidget::m_lastRankStates` across session transitions**:
  - **Locations:** `src/ui/MainWindowCohesion.cpp:505-513`, `src/ui/widgets/DifferentialGrid.cpp:308-369`, `src/ui/MainWindowExecution.cpp:416-429`, `src/ui/docks/VariablesDockWidget.cpp:110-137`, `src/ui/docks/VariablesDockWidget.cpp:524-531`.
  - **Symptom & Reproduction:** (1) Run an 8-rank session with watch expressions, stop it, and start a 2-rank session: stale `Rank 2..7` rows remain in `DifferentialGrid` and outvote `Rank 0..1` in consensus computation, falsely flagging valid live ranks as `DIVERGENT`. (2) Let a session run to natural `EXITED (0)`: `VariablesDockWidget`, `RegisterView`, and `MemView` retain dead-process state. (3) Stop a session while Rank 0 is `"stopped"` and attach to a paused target: `VariablesDockWidget` skips `loadLocals(0)` and stays blank.
  - **Root Cause:** `clearAllInspectionDocks()` omits `m_differentialGrid`, `DifferentialGrid` never shrinks `rowCount()` when rank count decreases, the `allExited` handler in `MainWindowExecution.cpp:416` does not call `clearAllInspectionDocks()`, and `VariablesDockWidget::m_lastRankStates` retains `"stopped"` across sessions.
  - **Remediation Plan:** Add `DifferentialGrid::resetWatchValues(int rankCount)` (preserving watch columns while resizing/clearing rank rows), invoke `clearAllInspectionDocks()` on natural `allExited` as well as manual stop, and clear `m_lastRankStates` in `VariablesDockWidget::setCoordinator()` / `clear()`.

---

### 5.3 Dialogs & GUI-Thread Blocking

- [ ] **[High] Eliminate `dlg->exec()` + `Qt::WA_DeleteOnClose` use-after-free in `Tools -> Plugins -> Manage Plugins...`**:
  - **Locations:** `src/ui/MainWindowPlugins.cpp:776-784`.
  - **Symptom & Reproduction:** Open **Tools -> Plugins -> Manage Plugins...** and close the modal `PreferencesDialog` via the window manager close button (`X` / `Alt+F4`). Closing triggers `Qt::WA_DeleteOnClose` destruction while `dlg->exec()` is still unwinding on the call stack (heap use-after-free / crash).
  - **Root Cause:** `MainWindowPlugins.cpp:777-783` allocates `new PreferencesDialog(this)`, sets `Qt::WA_DeleteOnClose`, and then enters a nested modal loop via `dlg->exec()`.
  - **Remediation Plan:** Allocate `PreferencesDialog dlg(this);` on the stack without `Qt::WA_DeleteOnClose` (matching `MainWindow::openPreferences()`), or open non-modally via `dlg->open()`.

- [ ] **[High] Remove synchronous `git ls-remote`, compiler, and `mpirun --version` `QProcess::waitForFinished` freezes on the GUI thread**:
  - **Locations:** `src/ui/MainWindow.cpp:540-568`, `src/ui/MainWindowBuild.cpp:256-261`, `src/ui/MainWindowBuild.cpp:425`, `src/ui/MainWindowNavigation.cpp:342-344`, `src/core/hpc/gdb/MpiLauncherCommandBuilder.hpp:128-155`.
  - **Symptom & Reproduction:** (1) Click **Help -> About GridLock** on an air-gapped HPC login node dropping outbound traffic to `github.com`: the entire UI freezes for 3 seconds and logs `QProcess: Destroyed while process ("git") is still running`. (2) Press `Ctrl+B` (**Build Target**) or launch a tutorial on slow Lustre/NFS storage: the GUI freezes up to `15-30 s`, and `buildTargetWorkflow()` (`MainWindowBuild.cpp:425`) races `m_terminalDock->sendCommand(cmd)` against a concurrent synchronous `ensureTargetBinaryCompiled()` writing to the same output binary. (3) If `mpirun --version` times out (`1.5 s`) when opening `ProjectWizard`, `MpiLauncherCommandBuilder.hpp:155` permanently caches the `OpenMpi` fallback.
  - **Root Cause:** Synchronous `QProcess::waitForFinished(...)` calls run directly on the UI thread in `About GridLock`, `ensureTargetBinaryCompiled()`, `onTutorialLaunchRequested()`, and `detectFamilyForBinary()`.
  - **Remediation Plan:** Render `About GridLock` immediately from compiled `Version::getString()` without synchronous network `git ls-remote`; convert single-file compilation to an async `QProcess` state machine (removing the duplicate compile in `buildTargetWorkflow()` when delegating to `m_terminalDock`); and run `mpirun --version` detection asynchronously, caching `s_cache` only when `proc` exited normally before timeout.

- [ ] **[High] Debounce and move `ConditionalBreakpointDialog` LSP completion and `CommandPaletteDialog` / `ProjectSettingsDialog` workspace scans off the GUI thread**:
  - **Locations:** `src/ui/dialogs/debugger/ConditionalBreakpointDialog.cpp:371-384`, `src/core/utils/ClangdLspClient.cpp:471-500`, `src/core/utils/ClangdLspClient.cpp:599-664`, `src/ui/dialogs/search/CommandPaletteDialog.cpp:232`, `src/ui/dialogs/search/CommandPaletteDialog.cpp:491-501`, `src/ui/dialogs/search/CommandPaletteDialog.cpp:587-598`, `src/core/utils/SearchEverywhereEngine.cpp:349-419`, `src/ui/dialogs/project/ProjectSettingsDialog.cpp:105-156`, `src/ui/dialogs/project/ProjectSettingsDialog.cpp:304`.
  - **Symptom & Reproduction:** Typing a condition in `ConditionalBreakpointDialog` stalls up to `450 ms` per keystroke (`1,450 ms` during `clangd` startup). Typing a `/text` query in `CommandPaletteDialog` (`Double Shift`) on a 2,000-file NFS/Lustre repo synchronously opens and scans up to 2,000 files (`<= 1 MiB` each) per keystroke on the main thread, and opening `ProjectSettingsDialog` stalls while walking every subdirectory of `src/` and `build*`.
  - **Root Cause:** `ConditionalBreakpointDialog` calls synchronous `completeDetailedAtLine()` -> `readResponseForId()` (`waitForReadyRead`) on every `textEdited` signal instead of debounced async `requestDocumentCompletionAsync()`; `CommandPaletteDialog` and `ProjectSettingsDialog` execute recursive `QDirIterator` and file reads synchronously on the GUI thread without debounce or worker cancellation.
  - **Remediation Plan:** Debounce `ConditionalBreakpointDialog` (`100 ms`) and route through async `ClangdLspClient` completion (`$/cancelRequest` on superseded queries), and debounce (`120 ms`) + offload `SearchEverywhereEngine` / `discoverProjectBinaries` disk walks onto `QtConcurrent::run` + `QFutureWatcher` with atomic generation cancellation.

- [ ] **[High] Fix `PreferencesDialog`, `ConditionalBreakpointDialog`, and `AttachProcessDialog` mutating live/persisted state before `Apply`/`OK` (`Cancel` rollback failure) and `SignalCatchpointDialog` / `ArrayPlotDialog` validation bugs**:
  - **Locations:** `src/ui/dialogs/preferences/AppearanceSettingsPage.cpp:112-121`, `src/ui/dialogs/preferences/KeybindingsSettingsPage.cpp:95,123,170`, `src/ui/dialogs/preferences/ShortcutItemDelegate.cpp:192`, `src/ui/dialogs/preferences/TerminalDocsetsPages.cpp:70-86`, `src/ui/dialogs/debugger/ConditionalBreakpointDialog.cpp:308-310`, `src/ui/dialogs/debugger/AttachProcessDialog.cpp:305-335`, `src/ui/dialogs/debugger/SignalCatchpointDialog.cpp:385-408`, `src/core/hpc/gdb/GdbRankCommands.cpp:450-471`, `src/ui/dialogs/plotter/ArrayPlotDialog.cpp:550-566`.
  - **Symptom & Reproduction:** (1) Change Theme, Keybindings, or Docset directory in `PreferencesDialog` (or toggle `Enabled` in `ConditionalBreakpointDialog` / edit endpoints in `AttachProcessDialog`) and click **Cancel**: the changes remain live and/or persisted to disk. (2) In `SignalCatchpointDialog`, removing a catchpoint sends synthetic ID `1` (`-break-delete 1`), deleting user source breakpoint #1 instead of GDB's actual catchpoint number; unquoted regexes or empty syscall filters cause MI errors, command injection (`catch syscall %1`), or rank-wide `futex`/`poll` hangs. (3) In `ArrayPlotDialog`, plotting `512 x 512 x 512` `Complex128` overflows 32-bit `int totalBytes` to `-2147483648` (UB) or streams multi-GB hex payloads over GDB/MI.
  - **Root Cause:** Settings pages write directly to `ThemeManager`, `ShortcutManager(..., persist=true)`, `DocsetManager`, and `RemoteTargetDialogState` during widget interaction instead of staging until `apply()`/`accept()`; `GdbRankCommands::insertCatchpoint()` uses synthetic `m_nextCatchpointId` and unescaped strings; and `ArrayPlotDialog::refreshPlot()` multiplies dimensions in unchecked 32-bit `int` without a byte-budget cap.
  - **Remediation Plan:** Snapshot and revert previewed theme on `PreferencesDialog::reject()`, stage keybinding/docset/breakpoint/remote-attach edits in UI state until `Apply`/`OK`, validate regex/syscall inputs + quote MI catchpoint arguments + map real per-rank GDB `bkpt` numbers in `GdbMiParser`, and compute `ArrayPlotDialog` byte sizes in `qint64` with a bounded per-read cap (e.g., `32 MiB`) and guard `GdbRankCoordinator::readMemory()` against `length <= 0` or oversized lengths.

- [ ] **[Medium] Validate `ProjectWizard`, `ProjectSettingsDialog`, `HpcSettingsPage`, and `SpackManager` inputs and surface LSP/shell restart notices**:
  - **Locations:** `src/ui/dialogs/project/ProjectWizard.cpp:47-62,69-119,146`, `src/ui/MainWindow.cpp:389-412`, `src/ui/dialogs/project/ProjectSettingsDialog.cpp:226,385-458`, `src/ui/dialogs/debugger/AttachProcessDialog.cpp:515`, `src/ui/dialogs/preferences/HpcSettingsPages.cpp:139,446-448`, `src/ui/dialogs/preferences/PreferencesDialog.cpp:279,301`, `src/core/managers/SpackManager.cpp:110-125,185-190`, `src/core/hpc/system/LocalSlurmBackend.cpp:281-308`.
  - **Symptom & Reproduction:** `ProjectWizard` allows finishing with an empty Workspace Directory (overwriting the previous workspace's settings and clobbering custom `mpiExecutable` with `"mpirun"`), discards `m_projectNameEdit`, and permits `1024` ranks while `ProjectSettingsDialog` silently clamps to `256`. Setting `Base GDBServer Port = 65000` overflows `65535` on `> 535` ranks; changing `Clangd Path` never restarts `ClangdLspClient`; `Attach to Selected` stays enabled with zero selected processes; and `LocalSlurmBackend::fetchPackages()` leaves `SpackManager`'s `Fetching...` button permanently disabled if `spack` fails to start (`FailedToStart`).
  - **Root Cause:** Missing `QWizardPage::validatePage()`, mismatched spinbox bounds (`1024` vs `256`), missing `basePort + ranks <= 65535` check, missing `ClangdLspClient::instance().restart()` hook on `clangdPath` change, and missing `QProcess::errorOccurred` handling in `LocalSlurmBackend::fetchPackages()`.
  - **Remediation Plan:** Add `validatePage()` to `ProjectWizard` (preserving configured `mpiExecutable` and unifying rank bounds at `1..1024`), disable `m_attachBtn` when selection is empty, validate `baseGdbserverPort + ranks <= 65535`, trigger `ClangdLspClient::instance().restart()` when `clangdPath` changes (plus a PTY restart notice when `shellPath` changes), and connect `QProcess::errorOccurred` + batch `setPlainText` in `SpackManager`.

- [ ] **[Medium] Replace fixed `24px`/`26px` control heights and clamp dialogs/popups to `QScreen::availableGeometry()` for fractional-DPI & `1366x768` displays**:
  - **Locations:** `src/ui/dialogs/preferences/PreferencesDialog.cpp:102-109,219,350`, `src/ui/dialogs/preferences/PreferencesDialogChrome.cpp:45,52`, `src/ui/dialogs/project/ProjectWizard.cpp:41-43,126-208`, `src/ui/dialogs/plotter/ArrayPlotDialog.cpp:31,110-139`, `src/ui/dialogs/graph/PointerGraphDialog.cpp:238`, `src/ui/dialogs/debugger/ConditionalBreakpointDialog.cpp:157-161`.
  - **Symptom & Reproduction:** Setting **UI Font Size** to `18-24 pt` (offered up to `32 pt`) or using `125%-150%` display scaling vertically clips text inside `24-26 px` fixed-height inputs/buttons, clips bottom rows of `ProjectWizard` Page 2, overflows `PointerGraphDialog` (`1160x740`) and `ArrayPlotDialog`'s 17-widget toolbar on `1366x768` screens, crushes `PluginSettingsPage` columns with `HorizontalScrollBarPolicy = ScrollBarAlwaysOff`, and renders `LspCompletionPopup` off-screen near the bottom edge.
  - **Root Cause:** Hardcoded `setFixedHeight(24/26)` and QSS `max-height` rules override `QFontMetrics` size hints, `ProjectWizard` Page 2 lacks a `QScrollArea`, and dialog/popup initial geometries are not clamped against `QScreen::availableGeometry()`.
  - **Remediation Plan:** Replace `setFixedHeight` / QSS `max-height` with font-metric-aware `setMinimumHeight(std::max(24, fontMetrics().height() + 8))`, wrap `ProjectWizard` Page 2 in a `QScrollArea`, enable `Qt::ScrollBarAsNeeded` horizontally in `PreferencesDialog`, wrap `ArrayPlotDialog`'s controls into two rows, and clamp `PointerGraphDialog`, `ArrayPlotDialog`, and `LspCompletionPopup` (flipping above cursor when near screen bottom) to `availableGeometry()`.

---

### 5.4 High-Rank UI Performance & Theme Polish

- [ ] **[High] Eliminate `O(R^4)` deadlock broadcast/refilter storm and unbounded log growth in `DeadlockAnalyzer`, `MpiDiagnosticsWidget`, and `MpiNetworkLogWidget`**:
  - **Locations:** `src/core/hpc/analysis/DeadlockAnalyzer.cpp:258-273`, `src/ui/widgets/MpiDiagnosticsWidget.cpp:474-481`, `src/ui/widgets/MpiNetworkLogWidget.cpp:114-118`, `src/ui/widgets/MpiNetworkLogWidget.cpp:263-297`, `src/ui/widgets/MpiNetworkLogWidget.cpp:305-341`.
  - **Symptom & Reproduction:** Pause or deadlock a `128-256` rank MPI session (`F6` or `deadlock_ring` at `-np 256`): the GUI freezes on the main thread for tens of seconds and inserts `32,896` duplicate `DEADLOCK` rows into `MpiNetworkLogWidget` for a single collective stop, while memory grows without bound over long stdout/MPI sessions.
  - **Root Cause:** As each rank `0..R-1` reports its stack trace, `DeadlockAnalyzer::evaluateClusterStalls()` re-emits `deadlockDetected` for every already-blocked rank (`R*(R+1)/2 = 32,896` emissions at `R = 256`); `MpiDiagnosticsWidget::onDeadlockDetected()` inserts a row on every emission without deduplication; and `MpiNetworkLogWidget::insertStructuredRow()` has no row cap, duplicates every line into a hidden unbounded `QPlainTextEdit`, and re-runs `applyTrafficFilter()` across all `M` rows plus `scrollToBottom()` on every single insert (`O(M^2) = O(R^4)` ~ `5.4e8` row checks).
  - **Remediation Plan:** Coalesce `evaluateClusterStalls()` with a `25-50 ms` single-shot timer and per-rank state deduplication, deduplicate active stall rows in `MpiDiagnosticsWidget`, evaluate filter visibility in `O(1)` only for the newly inserted row in `MpiNetworkLogWidget`, coalesce `scrollToBottom()`, and enforce a `4,096`-row ring buffer on `m_logTable` (removing or bounding the hidden `m_textEdit`).

- [ ] **[High] Batch `O((R * W)^2)` `DifferentialGrid` consensus recomputations and `O(R^2)` `ServerRackView` -> `DisassemblyView` CFG scene rebuilds**:
  - **Locations:** `src/ui/widgets/DifferentialGrid.cpp:220-224`, `src/ui/widgets/DifferentialGrid.cpp:323-370`, `src/ui/views/ServerRackView.cpp:339-342`, `src/ui/views/ServerRackView.cpp:424-433`, `src/ui/MainWindowWorkspace.cpp:236-238`, `src/ui/views/DisassemblyAnalysis.cpp:446-451`, `src/ui/views/DisassemblyAnalysis.cpp:576-773`.
  - **Symptom & Reproduction:** Stopping or stepping `128-256` ranks with `6-8` watch expressions in `DifferentialGrid` and `DisassemblyView` in CFG mode stalls the UI for multiple seconds on every step.
  - **Root Cause:** `DifferentialGrid::setVariableData()` calls `updateHighlights()` on every `(rank, watch)` update, re-scanning all `R * W` cells (`> 4.1M` cell visits and `> 12.5M` `QTableWidget` item signals at `256 x 8`). Simultaneously, `ServerRackView::updateRankState()` calls `doItemsLayout()` and `ranksUpdated(rankPcAddresses())` per rank, triggering `DisassemblyView::rebuildCfgScene()` (`m_cfgScene->clear()` + per-line regex compilation + full `QGraphicsItem` reconstruction) `256` times per collective stop.
  - **Remediation Plan:** Coalesce `DifferentialGrid::updateHighlights()`, `ServerRackView::ranksUpdated`, and `DisassemblyView::rebuildCfgScene()` behind `16 ms` single-shot timers (skipping CFG rebuilds while `DisassemblyView` is hidden or `m_rankAddresses` is unchanged, caching parsed rank PCs, only calling `doItemsLayout()` when visibility/count changes, and hoisting the instruction regexes in `DisassemblyAnalysis.cpp:721-723` to `static const`).

- [ ] **[Medium] Replace hardcoded dark-slate `setStyleSheet` overrides that cause unreadable light-theme contrast (`1.39:1`)**:
  - **Locations:** `src/ui/widgets/MpiNetworkLogWidget.cpp:43-44,276-290`, `src/ui/widgets/MpiDiagnosticsWidget.cpp:50-57,81-83,145-147,204-206,289-291`, `src/ui/GdbConsoleWidget.cpp:88-90,131-166`, `src/ui/MainWindowCohesion.cpp:95-97,112-114`, `src/ui/widgets/ExpressionEvaluatorWidget.cpp:42-44,83-92`, `src/ui/widgets/ReferenceManualWidget.cpp:77-99`, `src/ui/MainWindowToolbar.cpp:190-194`, `src/ui/views/MemoryProfilerWidget.hpp:135`.
  - **Symptom & Reproduction:** Switch to `Daylight Paper`, `Solarized Warm`, `Catppuccin Latte`, or `One Light`: `MpiNetworkLogWidget` renders `#d7dae0` light-gray text on a `#ffffff` white table (`1.39:1` contrast, unreadable), while `GdbConsoleWidget`, `ExpressionEvaluatorWidget`, `ReferenceManualWidget`, `MpiDiagnosticsWidget`, and the toolbar `Config` popover remain stuck with hardcoded `#16181d` / `#21252b` / `#1e222a` dark slabs.
  - **Root Cause:** Widget-local `setStyleSheet(...)` calls with hardcoded dark hex literals override global `ThemeManager` QSS, none of those bottom-console widgets implements `Q_INVOKABLE void reloadStyle()`, and `MemoryProfilerWidget::reloadStyle()` is missing `Q_INVOKABLE`.
  - **Remediation Plan:** Remove redundant hardcoded dark widget stylesheets already covered by `ThemeManager`, resolve dynamic cell/popover colors from `ThemeManager::paletteForTheme(tm.activeThemeId())`, and add `Q_INVOKABLE void reloadStyle()` across the console/manual widgets and `MemoryProfilerWidget`.

- [ ] **[Medium] Cap unbounded `GdbConsoleWidget::m_logs` retention and debounce full-history filter rebuilds**:
  - **Locations:** `src/ui/GdbConsoleWidget.hpp:218`, `src/ui/GdbConsoleWidget.cpp:274-338`, `src/ui/GdbConsoleWidget.cpp:690-727`.
  - **Symptom & Reproduction:** Over a long multi-rank GDB session (even with `Raw MI` unchecked), `GdbConsoleWidget` retains every raw MI line across all ranks (including multi-MB `-data-read-memory-bytes` hex dumps) in `QList<LogEntry> m_logs`, consuming hundreds of MB and freezing the UI on every keystroke in `#gdbConsoleFilterEdit`.
  - **Root Cause:** `m_consoleEdit->setMaximumBlockCount(5000)` bounds only the rendered document, while `m_logs` has zero entry-count or byte cap and `applyFilter()` scans all of `m_logs` synchronously per keystroke.
  - **Remediation Plan:** Bound `m_logs` as a ring buffer (e.g., `20,000` entries / `16 MiB`, truncating internal MI lines `> 8 KiB`), debounce `m_filterEdit` (`120 ms`), and cap `applyFilter()` output to the newest `5,000` matching lines.

- [ ] **[Medium] Offload 256-rank `/proc/<pid>/smaps` + `addr2line` profiling off the GUI thread, cap `ArrayPlotCanvas` rank legends, and fix 2D Fortran/Z-slice hover indexing**:
  - **Locations:** `src/ui/views/MemoryProfilerChart.cpp:261-277`, `src/ui/views/MemoryProfilerWidget.cpp:344-405,434-442`, `src/ui/dialogs/plotter/ArrayPlotCanvas.cpp:612-655,696`, `src/core/models/VariableTreeModel.cpp:171-189,604,645,711,763`.
  - **Symptom & Reproduction:** (1) Selecting **All Ranks Overview** in `MemoryProfilerWidget` at `64-256` ranks blocks the GUI thread for `2-15+ s` reading `/proc/<pid>/smaps` and spawning synchronous `addr2line` processes. (2) Enabling `Overlay Ranks` in `ArrayPlotCanvas` at `256` ranks draws an unclipped `4,104 px` legend repeating 6 colors, and hovering a 2D Fortran column-major or `Z > 0` slice reads the wrong linear index (`r * cols + c`). (3) Expanding nested structs in `VariableTreeModel` truncates nested `{...}` child values, keys `m_previousValues` by leaf name (`x` / `[0]` false-positive red highlights across sibling structs), and emits unpaired `layoutChanged()`.
  - **Root Cause:** Synchronous GUI-thread `collectEntriesForPid()` loop; unclipped `paintRankLegend()` and hardcoded row-major `Z = 0` formula at `ArrayPlotCanvas.cpp:696`; and flat child regexes + leaf-name `m_previousValues` keys + bare `layoutChanged()` in `VariableTreeModel.cpp`.
  - **Remediation Plan:** Move `MemoryProfilerWidget::refreshAllRanks()` onto `QtConcurrent::run` with batched `addr2line`, cap `ArrayPlotCanvas::paintRankLegend()` to `8-10` rows (`+N more`) and route hover indexing through `TensorSliceTableModel::computeLinearIndex(...)`, and update `VariableTreeModel` to use `gridlock::mi` balanced tuple parsing, full expression-path keys for `m_previousValues`, and targeted `dataChanged()` instead of bare `layoutChanged()`.

---

### 5.5 Core Lifecycle & File Size Watchlist

- [ ] **[High] Fix destructive `.gridlock/workspace.toml` truncation clobber, non-atomic TOML saves, and `NativeFormat` vs. `IniFormat` `QSettings` split-brain**:
  - **Locations:** `src/ui/MainWindowWorkspace.cpp:451-470`, `src/core/managers/SessionManager.cpp:54-74`, `src/core/managers/ConfigManagerToml.cpp:70-84`, `src/core/managers/ConfigManagerWorkspace.cpp:88-138,189-205,279-314`, `src/ui/dialogs/preferences/PreferencesDialog.cpp:252,268`, `src/ui/MainWindowLifecycle.cpp:331,357`, `src/core/managers/ThemeManager.cpp:663,798`.
  - **Symptom & Reproduction:** (1) Trigger **File -> Save Session** (or auto-save before build / plugin restart): `SessionManager::saveSession()` opens `.gridlock/workspace.toml` with `std::ios_base::trunc` right after `cfg.saveProjectSettings()`, wiping `[breakpoints]`, `[appearance]`, `[debugger]`, `[ui]`, and `watchExpressions`. Quota exhaustion (`ENOSPC`/`EDQUOT`) truncates TOML configs to `0` bytes while returning `true`. (2) Uncheck **Confirm before quitting** in **Preferences -> Behavior** (`PreferencesDialog.cpp:268`) and close GridLock: the quit confirmation dialog still appears every time because `PreferencesDialog` writes `NativeFormat` `QSettings("gridlock", "debugger")` while `MainWindow::closeEvent()` (`MainWindowLifecycle.cpp:331`) reads `IniFormat` `QSettings(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat)` (same split-brain affects `getBreakpointConfigs()` vs `saveBreakpointConfigs()` and `ThemeManager`).
  - **Root Cause:** `SessionManager::saveSession()` overwrites `.gridlock/workspace.toml` instead of merging into existing TOML tables (or writing `.gridlock/session.toml`); TOML writers use raw `std::ofstream(..., trunc)` without `QSaveFile` or stream error checks; and `QSettings` callers mix `NativeFormat` `(kOrg, kApp)` with `IniFormat` `debuggerSettingsPath()`.
  - **Remediation Plan:** Merge session keys non-destructively into existing `.gridlock/workspace.toml` tables, route all TOML writes through an atomic `QSaveFile` helper (`open` -> `write` -> `commit()`, preserving `.bak` on parse errors), and standardize `PreferencesDialog`, `ConfigManagerWorkspace`, `ThemeManager`, and `MainWindow` on a single `ConfigManager::openDebuggerSettings()` helper.

- [ ] **[High] Guard `DapCoordinator` worker-thread `this` capture, `MemView` nested `QEventLoop::exec()` teardown, and 256-rank plugin stop serialization**:
  - **Locations:** `src/core/hpc/dap/DapCoordinator.cpp:516-518`, `src/backend/GridLockAutomationRunner.cpp:81-92`, `src/ui/MainWindowInspection.cpp:277-291,308-320`, `src/core/plugins/PluginManager.cpp:185-201,701-734`, `src/core/plugins/PluginHostBridge.cpp:78-106`.
  - **Symptom & Reproduction:** (1) Trigger a DAP heatmap read and immediately stop the session / switch debugger engines or close `MainWindow`: the detached `QtConcurrent::run` task dereferences freed `DapCoordinator*` (`emit heatmapDataReady(...)`). (2) Close `MainWindow` or switch ranks while `MemView`'s remote GDB fallback is inside `loop.exec()` (`1.2-1.5 s`): user input re-enters `MainWindow`, rank changes drop via `m_syncingFocusedRank`, and closing `MainWindow` writes to freed `this->m_suppressMemViewBroadcast`. (3) With an active C ABI `on_rank_stopped` plugin, pausing `256` ranks serializes up to `256` nested `CoordinatorReplyWaiter` loops on the GUI thread.
  - **Root Cause:** Raw `this` capture inside `QtConcurrent::run` (`DapCoordinator.cpp:516`), 3-arg contextless `connect()` lambdas in `GridLockAutomationRunner.cpp:81,87` with raw `MainWindow*`, unguarded `QEventLoop::exec()` in `MainWindowInspection.cpp:286,315`, and synchronous per-rank `m_pendingStops` draining in `PluginManager`.
  - **Remediation Plan:** Capture `QPointer<DapCoordinator>` and marshal `heatmapDataReady` via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`, add receiver contexts + `QPointer<MainWindow>` in `GridLockAutomationRunner`, replace synchronous `MemView` `QEventLoop::exec()` callbacks with async `memoryRead` routing (or guard with `QPointer<MainWindow>` + `ExcludeUserInputEvents` + `destroyed`/`sessionErrorOccurred` quit hooks), and batch/time-slice `PluginManager::m_pendingStops` drainage across high-rank stops.

- [ ] **[Medium] Split the remaining 8 C++ files (`6` in `src/`, `2` in `tests/`) exceeding the `800`-line `agent.md` ceiling**:
  - **Locations (verified via `wc -l` on `master` at `a8c8734`):**
    1. `src/ui/dialogs/graph/PointerGraphLayout.cpp` (`921` lines)
    2. `src/ui/views/SourceCodeView.hpp` (`880` lines)
    3. `tests/ui/test_ui_aux.cpp` (`865` lines)
    4. `tests/ui/test_ui.cpp` (`857` lines)
    5. `src/ui/views/DisassemblyAnalysis.cpp` (`836` lines)
    6. `src/core/models/VariableTreeModel.cpp` (`813` lines)
    7. `src/core/managers/ThemeManager.cpp` (`811` lines)
    8. `src/ui/dialogs/project/ProjectSettingsDialog.cpp` (`807` lines)
  - **Symptom & Reproduction:** Six production C++ files in `src/` and two UI test files in `tests/` exceed the repository's `< 800`-line limit (`agent.md` / `CONTRIBUTING.md`), while `ArrayPlotCanvas.cpp` (`798` lines) and `ConditionalBreakpointDialog.cpp` (`796` lines) sit within 4 lines of the ceiling so any bug fix in Section 5.3/5.4 will push them over `800` lines unless decomposed first.
  - **Root Cause:** Incremental feature growth prior to the `< 800`-line PR gate (`0e7658b`).
  - **Remediation Plan:** Decompose each file along cohesive responsibility seams (Sugiyama layout vs. edge geometry in `PointerGraphLayout.cpp`; gutter/annotation types out of `SourceCodeView.hpp`; CFG graph builder vs. xref analysis in `DisassemblyAnalysis.cpp`; value/type formatters out of `VariableTreeModel.cpp`; built-in theme palettes into `ThemePalettes.cpp` out of `ThemeManager.cpp`; per-tab builders in `ProjectSettingsDialog.cpp`; and domain splits for `test_ui_aux.cpp` and `test_ui.cpp`), plus pre-split `ArrayPlotCanvas.cpp` and `ConditionalBreakpointDialog.cpp` when applying Section 5.3/5.4 fixes.

---

## 6. Architectural Cohesion & Directory Structure Audit (2026-11-28)

**Baseline Audited:** `master` at `f76cd47` (read-only structural audit across `src/`, `include/`, `tests/`, and `meson.build`; Section 6 follows Section 5's Phase 2 UI/UX addendum to preserve sequential numbering).  
**Audit Principles:** Evaluates cohesion by **axis of change**, **dependency direction (`ui -> core`)**, **header compile coupling**, and **subdirectory discoverability** rather than arbitrary line-count thresholds or micro-function fragmentation.  
**Summary:** **15 Actionable Structural Improvements (`[ ]`)** across Sections 6.1-6.3, plus **Section 6.4** documenting cohesive medium/large translation units that should explicitly remain intact.

| Dimension | Open Items (`[ ]`) | Architectural Focus |
| :--- | :---: | :--- |
| **6.1 Subdirectory Organization & Grouping Opportunities** | **5** | Flat catch-all folders (`src/ui/`, `src/ui/views/`, `src/ui/widgets/`, `src/core/utils/`), `#include "*.cpp"` splicing, misplaced/dead widgets, and missing module `README.md` indexes |
| **6.2 Mixed-Responsibility Files Worth Separating** | **6** | Translation units mixing UI layout + OS/subprocess I/O + embedded C sources + TOML/Slurm parsing + graph layout math (including a 4-dialog ODR macro workaround) |
| **6.3 Core/UI Dependency Hygiene & Meson Library Modularization** | **4** | Inverted `core -> ui` includes, 73-site `<toml++/toml.h>` header leakage, fat UI headers, and up to `17x` per-file recompilation across 24 Meson test executables |
| **6.4 Cohesive Files Explicitly Left Intact** | **0** *(Guardrail)* | Medium/large single-responsibility files (`plugin_api.h`, `GdbMiParser`, `ClangdLsp*`, `Plugin*`, `ArrayPlotCanvas`) protected from over-fragmentation |
| **Total** | **15** | |

---

### 6.1 Subdirectory Organization & Grouping Opportunities

- [ ] **Group `MainWindow` workstation-shell partials and relocate `GdbConsoleWidget` out of the flat `src/ui/` root (`21` files)**:
  - **Citations:** `src/ui/MainWindow.hpp:1-521`, `src/ui/MainWindowInternal.hpp:1-58`, `src/ui/MainWindow.cpp:1-645` (plus `13` `src/ui/MainWindow*.cpp` partials listed at `meson.build:93-102`), `src/ui/GdbConsoleWidget.hpp:1-225`, `src/ui/GdbConsoleWidget.cpp:1-729`, `src/ui/EditorTabManager.hpp:1-162`.
  - **Rationale:** `src/ui/` acts as a 21-file top-level catch-all mixing 16 `MainWindow*` shell implementation partials with `EditorTabManager` and `GdbConsoleWidget`, whereas every sibling bottom-console tab (`ExpressionEvaluatorWidget`, `MpiDiagnosticsWidget`, `MpiNetworkLogWidget`, `ReferenceManualWidget`, `HpcConsoleWidget`) lives under `src/ui/widgets/`.
  - **Target Layout:** Group `MainWindow.hpp`, `MainWindowInternal.hpp`, and all `MainWindow*.cpp` partials into `src/ui/mainwindow/` (leaving `src/ui/` as a clean top-level namespace root), and move `GdbConsoleWidget.{hpp,cpp}` alongside its bottom-console peers under `src/ui/widgets/console/`.

- [ ] **Partition dense `src/ui/views/` (`24` files) and `src/ui/widgets/` (`23` files) by feature domain and fold single-purpose sibling directories (`src/ui/tutorial/`, `src/backend/`)**:
  - **Citations:** `meson.build:91,102-123`, `src/ui/views/DisassemblyView.hpp:1-265`, `src/ui/views/SourceCodeView.hpp:1-880`, `src/ui/views/MemView.hpp:1-245`, `src/ui/tutorial/TutorialDialog.hpp:1-68`, `src/backend/GridLockAutomationRunner.cpp:12-20`, `src/backend/TestGenerator.hpp:1-26`.
  - **Rationale:** `src/ui/views/` flattens three independent multi-file subsystems into one 24-file directory: Disassembly + CFG + Decompiler (`6` files: `DisassemblyView*`, `DisassemblyAnalysis.cpp`, `DisassemblyDecompiler*`), Source Editor (`8` files: `SourceCodeView*`, `EditorSyntaxHighlighter*`, `CsvTablePreviewWidget*`), and Memory/Hardware Inspection (`9` files: `MemView*`, `MemoryProfiler*`, `RegisterView*`, `ServerRackView*`). Likewise, `src/ui/widgets/` (`23` files) mixes MPI rank telemetry (`DifferentialGrid`, `MpiDiagnosticsWidget`, `MpiNetworkLogWidget`) with IDE explorer/chrome (`ProjectExplorer*`, `FileIconProvider`, `InlineFindBar`); `TutorialDialog.{hpp,cpp}` sits in a 2-file `src/ui/tutorial/` directory outside `src/ui/dialogs/`; and `src/backend/` (`GridLockAutomationRunner`, `TestGenerator`) is misnamed because it drives `ui::MainWindow` (`#include "../ui/MainWindow.hpp"`) for headless UI automation rather than implementing a debugger backend.
  - **Target Layout:** Organize `src/ui/views/{editor,disassembly,memory}/` (with `ServerRackView` in `src/ui/views/mpi/` or `memory/`), split `src/ui/widgets/{mpi,console,explorer}/`, move `TutorialDialog.{hpp,cpp}` to `src/ui/dialogs/tutorial/`, and rename `src/backend/` to `src/automation/`.

- [ ] **Move stateful `clangd` LSP client and ELF64/DWARF binary inspection out of generic `src/core/utils/` (`14` files)**:
  - **Citations:** `src/core/utils/ClangdLspClient.hpp:1-245`, `src/core/utils/ClangdLspClient.cpp:1-787`, `src/core/utils/ClangdLspNavigation.cpp:1-686`, `src/core/utils/ClangdLspScopeAnalyzer.hpp:1-190`, `src/core/utils/ClangdLspTextHelpers.hpp:1-245`, `src/core/utils/JsonRpcFramer.hpp:1-145`, `src/core/utils/ElfBinaryInspector.hpp:1-195`, `src/core/utils/ElfBinaryParser.cpp:1-460`.
  - **Rationale:** Following the retirement of `src/core/hpc/lsp/LspCoordinator` (`330bded`), `src/core/utils/` now houses an entire stateful `QProcess` + JSON-RPC language-server client (`5` `ClangdLsp*` files + `JsonRpcFramer.hpp`) and a 3-file ELF64/section/symbol binary analyzer (`ElfBinaryInspector.{hpp,cpp}`, `ElfBinaryParser.cpp`) alongside stateless helpers (`CliParser`, `SearchEverywhereEngine`).
  - **Target Layout:** Move `ClangdLsp*` into `src/core/lsp/`, move `ElfBinaryInspector.{hpp,cpp}` and `ElfBinaryParser.cpp` into `src/core/binary/`, and keep `JsonRpcFramer.hpp`, `CliParser.{hpp,cpp}`, and `SearchEverywhereEngine.{hpp,cpp}` in `src/core/utils/`.

- [ ] **Eliminate `#include "*.cpp"` translation-unit splicing, relocate `SpackManager` out of `src/core/managers/`, and delete dead `HoverWidget`**:
  - **Citations:** `src/ui/MainWindowWorkspace.cpp:483` (`#include "widgets/HpcConsoleWidget.cpp"`), `src/ui/widgets/HpcConsoleWidget.hpp:52`, `src/core/managers/SpackManager.hpp:15-26` (`namespace gridlock::ui`, `class SpackManager : public QWidget`), `src/ui/widgets/HoverWidget.hpp:1-66`, `src/ui/widgets/HoverWidget.cpp:1-155`, `tests/ui/test_ui_aux.cpp:16` (`#include "../../src/core/utils/CliParser.cpp"`), `tests/core/test_stride_security.cpp:17` (`#include "../../src/core/utils/ElfBinaryInspector.cpp"`), `meson.build:91-146`.
  - **Rationale:** `MainWindowWorkspace.cpp:483` `#include`s `widgets/HpcConsoleWidget.cpp` verbatim at the bottom of a `MainWindow` partial while `HpcConsoleFormatting.cpp` is compiled as a separate unit in `meson.build`, hiding `HpcConsoleWidget.cpp` from build graphs and static analysis; two test files similarly `#include` `.cpp` implementation files directly; `SpackManager` is a `QtWidgets` console widget (`QPlainTextEdit`, `QPushButton`, `QLineEdit`) placed inside `src/core/managers/`; and `HoverWidget.{hpp,cpp}` has zero references anywhere in `src/`, `tests/`, or `meson.build`.
  - **Target Layout:** Compile `HpcConsoleWidget.cpp` directly in `meson.build` (removing `#include "widgets/HpcConsoleWidget.cpp"` and replacing test `.cpp` `#include`s with library linkage), move `SpackManager.{hpp,cpp}` into `src/ui/widgets/console/` beside `HpcConsoleWidget`, and remove dead `src/ui/widgets/HoverWidget.{hpp,cpp}`.

- [ ] **Add missing module `README.md` indexes and reconcile stale file inventories**:
  - **Citations:** `src/ui/widgets/README.md:16-42`, `src/core/managers/README.md:24-26`, `src/core/hpc/analysis/README.md:38`, plus unindexed directories `src/core/plugins/` (`12` files), `src/backend/` (`4` files), `src/ui/shaders/` (`4` files), `src/ui/tutorial/` (`2` files), and `src/ui/utils/` (`1` file).
  - **Rationale:** While 28 subdirectories across `src/` and `tests/` maintain concise architectural `README.md` guides, `src/core/plugins/` (12 files implementing the C99 plugin host, SHA-256 trust store, TOML lockfile, and Git installer) lacks a `README.md` altogether, and `src/ui/widgets/README.md` still documents dead `HoverWidget` and the `MainWindowWorkspace.cpp` `#include "widgets/HpcConsoleWidget.cpp"` workaround.
  - **Target Layout:** Add concise `README.md` architecture indexes to `src/core/plugins/`, `src/ui/shaders/`, `src/ui/utils/`, and `src/automation/` (formerly `src/backend/`), and refresh `src/ui/widgets/README.md` and `src/core/managers/README.md` when retiring `HoverWidget` and moving `SpackManager`.

---

### 6.2 Mixed-Responsibility Files Worth Separating (By Axis of Change)

- [ ] **Separate four unrelated dialogs in `ProjectSettingsDialog.{hpp,cpp}` and retire the `#define AttachProcessDialog` ODR macro workaround**:
  - **Citations:** `src/ui/dialogs/project/ProjectSettingsDialog.hpp:28-140`, `src/ui/dialogs/project/ProjectSettingsDialog.cpp:79-459` (`ProjectSettingsDialog` + recursive workspace ELF binary scanner), `src/ui/dialogs/project/ProjectSettingsDialog.cpp:460-688` (legacy `gridlock::ui::AttachProcessDialog` with duplicate `/proc` parser), `src/ui/dialogs/project/ProjectSettingsDialog.cpp:690-754` (`NewProjectDialog`), `src/ui/dialogs/project/ProjectSettingsDialog.cpp:756-806` (`AboutDialog`), and `src/ui/dialogs/debugger/AttachProcessDialog.hpp:31,173` (`inline namespace proc_attach` + `#define AttachProcessDialog proc_attach::AttachProcessDialog`).
  - **Rationale:** `ProjectSettingsDialog.cpp` (`807` lines) bundles four independent modal dialogs into one file, including a superseded `gridlock::ui::AttachProcessDialog` implementation that duplicates `ProcessScanner`'s `/proc` parsing. Because that legacy class remained linked into the binary, the real two-tab `AttachProcessDialog` in `src/ui/dialogs/debugger/AttachProcessDialog.hpp:173` had to define `#define AttachProcessDialog proc_attach::AttachProcessDialog` at file scope to avoid C++ One-Definition-Rule linker collisions.
  - **Target Layout:** Remove the superseded `AttachProcessDialog` (and unused `NewProjectDialog`/`AboutDialog`, or extract active dialogs into dedicated `AboutDialog.{hpp,cpp}`) from `ProjectSettingsDialog.{hpp,cpp}`, delete the `#define AttachProcessDialog` preprocessor macro in `src/ui/dialogs/debugger/AttachProcessDialog.hpp:173`, and move workspace ELF binary discovery into `src/core/binary/`.

- [ ] **Decouple `MemoryProfilerWidget.cpp` along its three distinct axes (C99 `LD_PRELOAD` interposer, `/proc/<pid>/smaps` + `addr2line` collector, and Qt treemap/table UI)**:
  - **Citations:** `src/ui/views/MemoryProfilerWidget.cpp:41-203` (`preloadTrackerCSource()` raw C source string hooking `malloc`/`calloc`/`realloc`/`free` via `_Unwind_Backtrace` and `dlsym(RTLD_NEXT, ...)`), `src/ui/views/MemoryProfilerWidget.cpp:208-280` (Qt widget/table/splitter layout), `src/ui/views/MemoryProfilerWidget.cpp:283-305` (`syncPreloadTrackerEnvironment()` invoking `gcc -shared -fPIC`), `src/ui/views/MemoryProfilerWidget.cpp:344-474` (`collectEntriesForPid()` parsing `/proc/<pid>/smaps`, `/proc/<pid>/maps`, `/tmp/gridlock_mem_<pid>.tsv`, `abi::__cxa_demangle`, and `addr2line`).
  - **Rationale:** Embedding 160 lines of C allocator-interposition code as a raw C++ string literal inside a Qt UI `.cpp` file prevents compiler warnings/sanitizers from checking the interposer at build time, forces runtime `gcc` invocation from UI code, and blocks headless unit testing of `/proc/<pid>/smaps` + TSV aggregation without `QtWidgets`.
  - **Target Layout:** Extract the C interposer into a real standalone source file `src/core/hpc/memory/gridlock_memtrack.c` (compiled by Meson as an optional helper `shared_library('gridlock_memtrack', ...)` with runtime fallback only when uninstalled), move `/proc/<pid>/smaps` + TSV parsing and batched `addr2line` symbolication into `src/core/hpc/memory/ProcSmapsCollector.{hpp,cpp}`, and keep `MemoryProfilerWidget.cpp` focused solely on Qt controls and `MemoryTreemapCanvas` coordination.

- [ ] **Split `remote.toml` schema serialization and `RemoteTargetSpec` out of Linux `/proc` `ProcessScanner.{hpp,cpp}`**:
  - **Citations:** `src/core/hpc/system/ProcessScanner.hpp:24-117`, `src/core/hpc/system/ProcessScanner.cpp:30-248` (`/proc/<pid>` MPI rank discovery and `kernel.yama.ptrace_scope` inspection), `src/core/hpc/system/ProcessScanner.cpp:250-308` (`expandRemoteEndpoints`), `src/core/hpc/system/ProcessScanner.cpp:310-495` (`parseRemoteTomlFile` / `exportRemoteTomlFile` pulling `<toml++/toml.hpp>`), `src/core/hpc/system/LocalSlurmBackend.hpp:9`, `src/ui/MainWindow.hpp:14`.
  - **Rationale:** `ProcessScanner` mixes local Linux procfs enumeration with `remote.toml` file I/O and `RemoteTargetDialogState` (UI form state for `AttachProcessDialog` Tab 2). Consequently, `LocalSlurmBackend.hpp` and `MainWindow.hpp` must include `ProcessScanner.hpp` just to reference `RemoteTargetSpec`.
  - **Target Layout:** Extract `RemoteTargetSpec`, endpoint range expansion, and `remote.toml` parsing/export into `src/core/hpc/system/RemoteTargetPreset.{hpp,cpp}` (moving dialog-specific persistence state to `AttachProcessDialog` / `ConfigManager`), leaving `ProcessScanner.{hpp,cpp}` dedicated strictly to `/proc` and `ptrace_scope` discovery.

- [ ] **Separate stateless `#SBATCH` / wrapper-script / endpoint synthesis and Spack querying from `LocalSlurmBackend.{hpp,cpp}`**:
  - **Citations:** `src/core/hpc/system/LocalSlurmBackend.cpp:23-90,138-279` (`escapeShellArg`, `#SBATCH` rank inference, `gdbserver --multi` wrapper and batch script synthesis, `buildComputeRankEndpoints`), `src/core/hpc/system/LocalSlurmBackend.cpp:281-308` (`fetchPackages()` Spack CLI subprocess), `src/core/hpc/system/LocalSlurmBackend.cpp:310-765` (`sbatch`/`squeue`/`scontrol`/`scancel` `QTimer`+`QProcess` state machine and `ssh -N -L` tunnel management).
  - **Rationale:** Pure Slurm `#SBATCH` parsing, staging script generation, and `scontrol` hostlist-to-port mapping change with Slurm/MPI CLI flags and can be exhaustively unit-tested as pure functions, whereas the asynchronous `QProcess` + `ssh` tunnel supervisor changes with process lifecycle/port-probing rules, and `spack find` package discovery is unrelated to Slurm batch scheduling.
  - **Target Layout:** Extract pure `#SBATCH`, wrapper script, and endpoint builders into `src/core/hpc/system/SlurmJobScriptBuilder.{hpp,cpp}`, and move Spack CLI querying out of `HpcBackend` / `LocalSlurmBackend` into a dedicated package-query helper used by `HpcConsoleWidget`.

- [ ] **Separate pure graph layout / CFG basic-block algorithms from `QGraphicsItem` / `QGraphicsScene` rendering in `PointerGraphLayout.cpp` and `DisassemblyAnalysis.cpp`**:
  - **Citations:** `src/ui/dialogs/graph/PointerGraphLayout.cpp:40-165` (C/C++ pointer type/scalar formatters), `src/ui/dialogs/graph/PointerGraphLayout.cpp:171-744` (`PointerGraphNodeItem` `QPainter` card painting, slot hit-testing, and `QMenu` context menus), `src/ui/dialogs/graph/PointerGraphLayout.cpp:746-920` (`computeLayeredDagLayout`, `computeIncrementalNodePosition`, `analyzeCyclesAndAliases`, `findUnreachableNonRootNodes`); and `src/ui/views/DisassemblyAnalysis.cpp:106-444` (disassembly line normalization, branch target extraction, and CFG basic-block builder) vs. `src/ui/views/DisassemblyAnalysis.cpp:446-836` (`QGraphicsScene` item population, minimap, and viewport alignment).
  - **Rationale:** Both files exceed the `800`-line ceiling (`921` and `836` lines) specifically because pure graph/CFG layout algorithms live in the same translation unit as interactive `QPainter`/`QGraphicsScene`/`QMenu` widget code.
  - **Target Layout:** Move `PointerGraphNodeItem` (`lines 171-744`) into `src/ui/dialogs/graph/PointerGraphNodeItem.{hpp,cpp}` while keeping pure Sugiyama DAG layout and cycle/alias analysis in `PointerGraphLayout.{hpp,cpp}`; similarly extract pure disassembly parsing and basic-block graph construction into `DisassemblyCfgBuilder.{hpp,cpp}` separate from `DisassemblyView`'s `QGraphicsScene` view layer.

- [ ] **Extract inline `ToolbarSettingsPage` from `PreferencesDialog.cpp`, static theme palettes from `ThemeManager.cpp`, and raw MI scraping from `VariableTreeModel.cpp`**:
  - **Citations:** `src/ui/dialogs/preferences/PreferencesDialog.cpp:313-434` (`createToolbarSettingsPage` embedded inline inside the dialog shell coordinator while all other 10 sidebar categories live in dedicated `*SettingsPage` classes); `src/core/managers/ThemeManager.cpp:66-570` (`~500` lines of static palette tables and QSS overlay templates mixed with runtime `QApplication` cache/theme switching at `lines 572-811`); and `src/core/models/VariableTreeModel.cpp:40-43,575-800` (direct `dynamic_cast<GdbRankCoordinator*>` + raw `gdbOutputReceived` MI string parsing inside a `QAbstractItemModel` alongside `DapCoordinator` JSON slots at `lines 321-470`).
  - **Rationale:** Keeping one settings page inline inside `PreferencesDialog.cpp` breaks symmetry with the other 10 `*SettingsPage` units; mixing static palette catalogs with QSS application pushes `ThemeManager.cpp` past `800` lines (`811`); and parsing raw GDB/MI strings directly inside `VariableTreeModel.cpp` (`813` lines) bypasses `GdbMiParser` and couples a core Qt data model to concrete GDB/DAP coordinator classes.
  - **Target Layout:** Extract `src/ui/dialogs/preferences/ToolbarSettingsPage.{hpp,cpp}`, split built-in theme palettes/overlays into `src/core/managers/ThemePalettes.{hpp,cpp}`, and route GDB `-var-*` replies through `GdbMiParser` + `IBackendCoordinator` signals (plus `VariableFormatters.hpp`) so `VariableTreeModel` depends solely on `IBackendCoordinator`.

---

### 6.3 Core/UI Dependency Hygiene & Meson Library Modularization

- [ ] **Eliminate inverted `src/core/ -> src/ui/` and `QtWidgets` dependencies (`DebugCommands`, `ShortcutManager`, `SpackManager`, `ThemeManager`, `VariableTreeModel`)**:
  - **Citations:** `src/core/commands/DebugCommands.cpp:12-13` (`#include "../../ui/MainWindow.hpp"`, `"../../ui/views/SourceCodeView.hpp"`), `tests/hpc/test_coordinator.cpp:754-759` (dummy `MainWindow::startDebuggingSession` symbol required to link headless HPC coordinator tests), `meson.build:440-463` (`gridlock_dap_commands_tests` forced to compile and MOC `SourceCodeView`, `EditorSyntaxHighlighter`, `InlineFindBar`, `ConditionalBreakpointDialog`, and `ClangdLspClient`), `src/core/managers/ShortcutManager.cpp:18-21` (`#include`s `EditorTabManager.hpp`, `MainWindow.hpp`, `SourceCodeView.hpp`, `ProjectExplorerWidget.hpp`), `src/core/managers/SpackManager.hpp:15-18`, `src/core/managers/ThemeManager.cpp:22,31`, `src/core/models/VariableTreeModel.cpp:14-15`.
  - **Rationale:** Upward `#include`s from `src/core/` into `MainWindow` (flagged in the codebase dependency graph as God Node #1 with `640` edges) and `SourceCodeView` violate strict `ui -> core` layering, pull `QtWidgets` into `core`, and force headless `core`/`dap`/`hpc` unit tests either to compile heavy editor widgets or to define fake `MainWindow` linker stubs.
  - **Target Layout:** Replace concrete `MainWindow*` / `SourceCodeView*` pointers in `DebugCommands` and `ShortcutManager` with narrow abstract interfaces or action callbacks in `src/core/commands/` (`IDebugActionContext`, implemented by `MainWindow` in `src/ui/`), move `SpackManager` to `src/ui/widgets/console/`, split `QApplication`/`QWidget` QSS application out of `core::ThemeManager` into a UI `ThemeApplicator`, and keep `VariableTreeModel` free of concrete `GdbRankCoordinator`/`DapCoordinator` casts.

- [ ] **Hide `<toml++/toml.h>` behind a `ConfigManager` `Pimpl` to remove header-only template parsing across `73` translation units**:
  - **Citations:** `src/core/managers/ConfigManager.hpp:28` (`#include <toml++/toml.h>`), `src/core/managers/ConfigManager.hpp:269` (`toml::table m_config;` member by value), included across `73` files in `src/` and `tests/`.
  - **Rationale:** `ConfigManager.hpp` has the widest `#include` fan-in in the repository (`73` sites), yet its public interface uses exclusively standard C++/Qt value types (`ProjectSettings`, `QString`, `QStringList`, `int`, `bool`) and exposes zero `toml::*` symbols. Storing `toml::table m_config` by value forces all `73` translation units to parse the entire header-only `toml++` template library on every incremental build.
  - **Target Layout:** Hold `std::unique_ptr<ConfigStorage>` (`Pimpl` defined in `src/core/managers/ConfigManagerInternal.hpp`) on `ConfigManager` and restrict `#include <toml++/toml.h>` to `ConfigManager{,Toml,Workspace}.cpp`.

- [ ] **Slim high-fan-in UI headers (`SourceCodeView.hpp` at `880` lines / `30` include sites and `MainWindow.hpp` at `521` lines / `34` include sites)**:
  - **Citations:** `src/ui/views/SourceCodeView.hpp:11-30` (`20` Qt/STL includes plus `ClangdLspClient.hpp` and `EditorSyntaxHighlighter.hpp`), `src/ui/views/SourceCodeView.hpp:155-163,702-878` (`LineNumberArea` widget definition plus `175` lines of inline gutter/breakpoint method bodies), and `src/ui/MainWindow.hpp:12-34` (`ProcessScanner.hpp`, `ElfBinaryInspector.hpp`, `<QComboBox>`, `<QLineEdit>`, `<QPushButton>`, `<QSpinBox>`, `<QToolButton>`).
  - **Rationale:** Modifying LSP types, syntax highlighter internals, or inline gutter handlers in `SourceCodeView.hpp` triggers rebuilds across `30` translation units (and exceeds the `800`-line file ceiling), while `MainWindow.hpp` propagates concrete widget and `/proc` scanner headers across all `16` `MainWindow*` partials and `18` external UI/test callers.
  - **Target Layout:** Extract lightweight editor value structs (`BreakpointVisualInfo`, `GitLineState`, `PluginLineAnnotation`) into `SourceCodeTypes.hpp`, forward-declare `EditorSyntaxHighlighter` and `LineNumberArea`, move lines `702-878` out-of-line into `SourceCodeViewGutter.cpp`, and replace concrete widget/`ProcessScanner`/`ElfBinaryInspector` includes in `MainWindow.hpp` with forward declarations.

- [ ] **Consolidate `meson.build` into layered `static_library` targets (`libgridlock_core`, `libgridlock_hpc`, `libgridlock_plugins`, `libgridlock_ui`) instead of recompiling `.cpp` lists up to `17x` across tests**:
  - **Citations:** `meson.build:61-196` (`gridlock` executable source/MOC lists), `meson.build:375-952` (`24` test executables repeating `src/**/*.cpp` arrays and invoking `qt6.compile_moc(...)` per test target).
  - **Rationale:** Because `meson.build` currently defines zero internal `static_library` targets for GridLock's own sources, a full build compiles `ConfigManager{,Toml,Workspace}.cpp` **17 times**, `NativeMemoryReader.cpp` **15 times**, `DapCoordinator{,Requests}.cpp` (+ MOC) **13 times**, `GdbRankCoordinator` + `GdbMiParser` + `GdbRankCommands` + `GdbRankInspection` **7 times**, and all ~60 UI `.cpp` files + 56 MOC headers **twice** (`gridlock` and `gridlock_ui_tests`), inflating clean and incremental `meson test` compile times and encouraging brittle per-test linker stubs (`tests/hpc/test_coordinator.cpp:754-759`).
  - **Target Layout:** Define four DAG-layered internal `static_library` targets (`gridlock_core_lib` -> `gridlock_hpc_lib` -> `gridlock_plugins_lib` -> `gridlock_ui_lib`) running `qt6.compile_moc` once per layer, and link `gridlock` plus each of the `24` test executables against only the lowest layer(s) required.

---

### 6.4 Cohesive Files Explicitly Left Intact

To prevent counterproductive micro-fragmentation, the following medium and large files were audited and confirmed to hold a **single cohesive responsibility** along one axis of change. They should **not** be split into tiny wrapper files:

| File | Lines | Cohesion Rationale (Keep Intact) |
| :--- | :---: | :--- |
| `include/gridlock/plugin_api.h` | `696` | Frozen v1.0 C99 plugin ABI contract (`extern "C"` structs, versioned headers, and Doxygen specification); keeping a single self-contained header is essential for external C/C++/Fortran/Rust plugin authors and ABI layout locks (`test_plugin_abi.cpp`). |
| `src/core/hpc/gdb/GdbMiParser.hpp` & `GdbMiParser.cpp` | `393` / `598` | Single-responsibility GDB/MI3 balanced-delimiter lexer (`gridlock::mi::*`) and tokenized result/async record state machine; keeping token dispatch and tuple extraction together preserves protocol locality. |
| `src/core/hpc/gdb/GdbRankCoordinator.cpp` & `src/core/hpc/dap/DapCoordinator.cpp` | `646` / `619` | Command emission and variable/memory inspection were already split into `GdbRankCommands.cpp`, `GdbRankInspection.cpp`, and `DapCoordinatorRequests.cpp`; the remaining code in each coordinator is a single cohesive process/session state machine. |
| `src/core/utils/ClangdLspClient.cpp` & `ClangdLspNavigation.cpp` | `787` / `686` | Framing (`JsonRpcFramer.hpp`), lexical scope analysis (`ClangdLspScopeAnalyzer.hpp`), and stateless URI/markdown/`WorkspaceEdit` helpers (`ClangdLspTextHelpers.hpp`) are already extracted; relocating these files to `src/core/lsp/` is recommended (Section 6.1), but further splitting the JSON-RPC session or navigation handlers would scatter request-correlation state. |
| `src/core/plugins/PluginManager.cpp`, `PluginHostBridge.cpp`, & `PluginInstaller.cpp` | `780` / `784` / `781` | Each owns one well-bounded concern: shared-library `dlopen` + SHA-256 trust + serialized callback lifecycle (`PluginManager.cpp`), C ABI host trampoline + per-plugin allocation reclamation (`PluginHostBridge.cpp`, with UI hooks already separated in `PluginHostBridgeUi.cpp`), and Git/lockfile build & install (`PluginInstaller.cpp`). |
| `src/ui/dialogs/plotter/ArrayPlotCanvas.cpp` & `src/ui/views/DisassemblyDecompilerPasses.cpp` | `798` / `311` | `ArrayPlotCanvas.cpp` is a cohesive custom `QPainter` 1D waveform / 2D heatmap canvas (warranting only a small shared linear-index helper with `TensorSliceTableModel` when applying Section 5.4's Z-slice fix), and `DisassemblyDecompilerPasses.cpp` is a self-contained pipeline of AST control-flow structuring passes. |
