# GridLock Stability & Code Quality Audit (`v0.10.0` - `v0.15.0-stability-run`)

> [!NOTE]
> **Archived snapshot (`v0.15.0-stability-run`):** Retained as dated historical remediation evidence. Rules and build metrics inside this log reflect that historical branch rather than current policy; see [Developer Architecture and Testing](Developer-Architecture-and-Testing) and [Quickstart and Workflows](Quickstart-and-Workflows) for current guidance.

**Target Branch:** `v0.15.0-stability-run` (latest remediation commit: `0ebc342`)  
**Scope:** `374` production C/C++ files changed since `v0.10.0` (`366` in-scope C++ files / `124,633` LOC across `src/` and `plugins/`, excluding `external/`, `tests/`, and `8` frozen C99 ABI headers under `include/gridlock/plugin_*.h`).  
**Baseline Archives:** Prior `v0.10.0` baseline (`62 Completed | 1 Deferred`) is archived in [Stability-Audit-v0.10.0](audits/Stability-Audit-v0.10.0).

---

## Progress Overview

| Wave | Scope | Status | Progress |
| :--- | :--- | :--- | :---: |
| **Prior Baseline (`v0.10.0` - `v0.14.1`)** | Architecture partitioning, scoped enums, `const` accessors, UTC timestamps, WCAG 2.2 DPI polish | Completed | `26 / 26` |
| **Wave 1 (`v0.15.0-stability-run`, Batches 1 - 14 + `v0.14.2` Hotfixes)** | P0 memory/thread safety, P1 correctness/security, P2 performance/caps, P3 deterministic lint sweeps (`1,535` -> `0` actionable) | Completed | `100%` (`14 / 14` batches + `2` hotfixes) |
| **Wave 2 (Post-Remediation Deep Audit, `120` Deep + `6` Investigate)** | Second-order regressions, thread races, GDB/DAP lifetimes, MPIR ABI, Slurm/SSH security, plugin/UI/dialog polish | Completed | `120 / 120` deep, `6 / 6` investigate (`100%`) |
| **Wave 3 (CodeChecker CTU Static Analysis Pass)** | `clangsa` + `clang-tidy` (`sensitive`, `--ctu`) production High-severity null guards, widening casts, and float loop counter | Completed | `18 / 18` production High (`0` Critical) |
| **Release Gates (`v0.15.0`)** | Full headless suite, ASan/UBSan/TSan soak, `< 800`-line ceiling, DPI/contrast screenshots | Pending | `1 / 4` |

---

## Triage Policy & Intentional Desktop Carve-Outs

All remediation work on `v0.15.0-stability-run` enforces two explicit architectural boundaries:

1. **User Lua OS & Process Execution (Intentional Desktop Capability - Excluded):** GridLock is a local desktop workstation debugger, not a multi-tenant web service. Allowing trusted user Lua scripts to call `os.execute`, `io.popen`, or `package.loadlib` on the user's own machine is intentional. Remediation preserves user OS access while enforcing instruction-count watchdogs, clean error reporting, and SHA-256 trust gating for untrusted workspace plugins.
2. **Frozen C99 Plugin ABI v2.0 (`include/gridlock/plugin_*.h` - Excluded from C++ Lint):** Headers under `include/gridlock/plugin_*.h` define GridLock's frozen C99 binary plugin ABI and are exempt from C++-only lint rules (`ENM-2`, `API-5`, `VAR-3`).

---

<details>
<summary><strong>Wave 1: Core Stabilization, Performance & Mechanical Lint Sweeps (Completed - Batches 1 to 14 + v0.14.2 Hotfixes)</strong></summary>

### Wave 1.1 - Lua Plugin Host Lifetimes, Trampolines & Watchdogs (`9e20f6f`)

- [x] **`D-004`, `D-005` - Lua `add_breakpoint` hook tracking & generation-tagged async callback handles** (`plugins/gridlock_lua/LuaBindingsDbgHelpers.cpp`, `LuaVmRuntime.cpp`)
  - **Problem:** Lua breakpoint hooks were stored in a process-static pool without tracking their autocmd handle, and async host APIs passed raw `LuaCallbackSlot*` pointers that could dangle after `lua.reload_init` or teardown.
  - **Solution:** Moved `LuaBpHitContext` storage into `LuaVmRuntime`, tracked `hookId` via `trackAutocmd()` with unwind on failure, replaced raw callback pointers with generation-tagged opaque handles invalidated in `destroyVmState()`, and deferred `lua_close()` across re-entrant reloads.
- [x] **`D-012` - Buffer-local Lua keymap cleanup & failure unwind** (`plugins/gridlock_lua/LuaVmRuntime.cpp`, `LuaBindingsCore.cpp`)
  - **Problem:** Reloading Lua called `del_keymap(..., 0u)` instead of passing the buffer ID the keymap was bound to, leaking buffer-local keymaps and synthetic commands on `set_keymap` failure.
  - **Solution:** Stored `bufferId` on `TrackedKeymap`, passed `km.bufferId` during cleanup, and unwound synthetic commands/callbacks when `set_keymap` fails.
- [x] **`D-063` - Exception guards on `noexcept` Lua C-ABI trampolines** (`plugins/gridlock_lua/LuaVmRuntime.cpp`, `LuaBindingsCore.cpp`, `LuaBindingsCanvas.cpp`, `LuaBindingsDbgHelpers.cpp`, `LuaBindingsDbgUi.cpp`)
  - **Problem:** Eleven `noexcept` C-ABI trampolines invoked C++/Lua helpers that could throw `std::bad_alloc` or C++ exceptions, risking immediate `std::terminate()`.
  - **Solution:** Wrapped all eleven trampolines in `try { ... } catch (...)` with safe error or no-op returns.
- [x] **`D-126` - Nested `lua_sethook` instruction watchdog depth tracking** (`plugins/gridlock_lua/LuaVmRuntime.cpp`)
  - **Problem:** Nested synchronous `runProtectedCall()` frames cleared the outer instruction-count `lua_sethook` when the inner callback returned.
  - **Solution:** Added RAII `m_pcallDepth` tracking so `lua_sethook` is armed on `0 -> 1` entry and cleared only on `1 -> 0` exit.
- [x] **`D-102` - `ActionPipeline::ExecuteLua` watchdog & accurate failure status** (`src/core/execution_control/ActionPipeline.cpp`)
  - **Problem:** Fallback Lua actions ran without an instruction watchdog and recorded `EventActionKind::ExecuteLua` as executed even when Lua failed or was unavailable.
  - **Solution:** Added a `1,000,000`-instruction `lua_sethook` watchdog (preserving desktop OS libraries) and recorded `ExecuteLua` in `res.executedActions` only on success.

### Wave 1.2 - Debugger, Coordinator, Analyzer & VariableTree Lifetimes (`26e2116`)

- [x] **`D-006` - `MpiQueueAnalyzer` raw `m_elfInspector` dangling pointer** (`src/ui/mainwindow/MainWindowCohesion.cpp`, `MainWindowBuild.cpp`, `MainWindowLifecycle.cpp`, `MainWindowLaunch.cpp`, `MainWindowExecution.cpp`)
  - **Problem:** Replacing or destroying `MainWindow::m_elfInspector` left `MpiQueueAnalyzer` holding a dangling raw pointer during target reload or shutdown.
  - **Solution:** Routed all `m_elfInspector` updates through `MainWindow::setElfInspector()`, clearing `m_queueAnalyzer->setElfInspector(nullptr)` before destroying the previous inspector.
- [x] **`D-021` - `MpiQueueAnalyzer` borrowed shared-memory unlink guard** (`src/core/hpc/analysis/MpiQueueAnalyzer.hpp`, `MpiQueueAnalyzer.cpp`)
  - **Problem:** `clear()` and `~MpiQueueAnalyzer()` unlinked `/dev/shm` segments even when the SHM prefix was borrowed from `GdbRankCoordinator`.
  - **Solution:** Tracked `m_ownsShmPrefix` so shared-memory segments are unlinked only when owned by `beginSharedMemorySession()`.
- [x] **`D-007` - `GdbRankInspection` `QHash` reference invalidation across `writeCmd()`** (`src/core/hpc/gdb/GdbRankInspection.cpp`)
  - **Problem:** Holding `auto& q = m_varChildQueries[qId]` across `writeCmd()` could dangle if a synchronous crash signal cancelled in-flight queries.
  - **Solution:** Buffered parsed child entries locally and re-looked up `m_varChildQueries.find(qId)` around every `writeCmd()`.
- [x] **`D-008` - `VariableTreeModel` dangling descendant entries on `children.clear()`** (`src/core/models/VariableTreeModel.hpp`, `VariableTreeModel.cpp`)
  - **Problem:** Clearing a node's children during visualizer override/revert left deleted descendant `VariableNode*` pointers registered in lookup maps.
  - **Solution:** Added recursive `unregisterSubtreeDescendants(VariableNode*)` called before `node->children.clear()`.
- [x] **`D-011` - Plugin-owned breakpoint cleanup on plugin unload** (`src/core/plugins/debugger/DebuggerExtensionRegistry.hpp`, `DebuggerExtensionRegistry.cpp`)
  - **Problem:** Unloading a plugin left its breakpoints active in `EventPointRegistry`, `BreakpointManager`, and the debugger coordinator.
  - **Solution:** Extracted and removed matching `m_pluginBreakpoints` entries on unload and `clearAll()` via a shared GUI-thread teardown helper.
- [x] **`D-016` - Deferred deletion of active `QProcess`/`QSocketNotifier` senders in `GdbRankCoordinator::stopAll()`** (`src/core/hpc/gdb/GdbRankCoordinator.hpp`, `GdbRankCoordinator.cpp`)
  - **Problem:** `stopAll()` synchronously deleted `fifoNotifier`, `rp->process`, and `m_mpirunProcess` while executing inside their own signal handlers.
  - **Solution:** Disconnected and retired active senders via `deleteLater()` whenever `stopAll()` runs outside `~GdbRankCoordinator()`.
- [x] **`D-017` - `LocalSlurmBackend` signal disconnect on teardown** (`src/core/hpc/system/LocalSlurmBackend.hpp`, `LocalSlurmBackend.cpp`)
  - **Problem:** Child `QProcess` and SSH tunnel signals could fire into a partially destroyed `LocalSlurmBackend`.
  - **Solution:** Added `m_shuttingDown` + `QSignalBlocker` in `~LocalSlurmBackend()` and disconnected child processes before terminating and reaping them.
- [x] **`D-020` - `QPointer` coordinator guards in `MpiCollectiveAnalyzer` & `DeadlockAnalyzer`** (`src/core/hpc/analysis/MpiCollectiveAnalyzer.hpp`, `DeadlockAnalyzer.hpp`)
  - **Problem:** Both analyzers stored raw non-owning coordinator pointers that could dangle after coordinator destruction.
  - **Solution:** Replaced raw pointers with `QPointer<::IBackendCoordinator>` and guarded all dereferences.

### Wave 1.3 - Qt Tree Model Contracts, Modal Menus & Teardown Lifetimes (`ea7f3bf`)

- [x] **`D-001`, `D-003` - `VariableTreeModel` column invariants & row-wide `dataChanged`** (`src/core/models/VariableTreeModel.cpp`)
  - **Problem:** `rowCount()`, `hasChildren()`, `canFetchMore()`, and `fetchMore()` did not short-circuit on `parent.column() > 0`, and `setData()` emitted `dataChanged` only for column `1`.
  - **Solution:** Added `parent.isValid() && parent.column() > 0` guards and emitted `dataChanged` across columns `0..2`.
- [x] **`D-002` - `PluginPanelModel` recursive tree `dataChanged`** (`src/core/plugins/ui_surfaces/PluginPanelModel.cpp`)
  - **Problem:** Updating theme color resolvers refreshed only top-level rows in tree panels, leaving nested children with stale colors.
  - **Solution:** Recursively emitted `dataChanged(..., {Qt::ForegroundRole})` across all tree levels.
- [x] **`D-009`, `D-014`, `D-015` - Stale build process isolation, plugin toolbar rebuild & `SourceCodeView` signal disconnect** (`src/ui/docks/BuildDiagnosticsDockWidget.cpp`, `src/ui/mainwindow/MainWindowPlugins.cpp`, `src/ui/views/editor/SourceCodeViewOverlays.cpp`)
  - **Problem:** Cancelled build processes could settle replacement builds, plugin toolbar state omitted v2 submenus, and `SourceCodeView` leaked `KeymapTrieEngine` connections across bridge swaps.
  - **Solution:** Added `proc == m_process` guards in build slots, included `addedV2Submenus` in toolbar state, and tracked/disconnected plugin editor-mode connections on bridge swap.
- [x] **`D-010`, `D-018`, `D-019`, `D-023` - Modal `QMenu::exec()` & `CommandPaletteDialog` `QPointer` guards** (`PointerGraphNodeItem.cpp`, `BreakpointsDockWidget.cpp`, `CommandPaletteDialog.cpp`, `CallStackDockWidget.cpp`, `ExecutionControlDockMenus.cpp`, `VariablesDockWidget.cpp`, `TerminalSessionContainer.cpp`, `TerminalDockWidget.cpp`)
  - **Problem:** Nested event loops in `QMenu::exec()` and modeless palette closures risked dereferencing destroyed widgets, items, or dual-owned menus.
  - **Solution:** Added `QPointer`/value snapshots before `exec()`, guarded `CommandPaletteDialog` action/view/bridge captures with `QPointer`, and switched dock context menus to `QPointer<QMenu>` + `deleteLater()`.
- [x] **`D-024` - `D-029` - RAII guards, `clangd` stderr, `QSqlDatabase` & `~ArrayPlotDialog` teardown** (`BufferExtensionStore.cpp`, `ClangdLspClient.cpp`, `WorkspaceGitBranchProbe.cpp`, `PluginInstaller.{hpp,cpp}`, `DocsetManager.{hpp,cpp}`, `DocsetManagerIndex.cpp`, `ArrayPlotDialog.{hpp,cpp}`)
  - **Problem:** `m_applyingPluginBufId` lacked RAII reset, `clangd` stderr pipes could block, `WorkspaceGitBranchProbe` leaked on `errorOccurred`, `PluginInstaller` emitted during teardown, `DocsetManager` held a member `QSqlDatabase`, and `ArrayPlotDialog` destroyed data vectors before detaching `m_tensorModel`.
  - **Solution:** Added RAII scope guards, redirected `clangd` stderr to `QProcess::nullDevice()`, suppressed destructor signals, switched `DocsetManager` to named connections removed on `aboutToQuit`, and detached `m_tensorModel` in `~ArrayPlotDialog()`.

### Wave 1.4 - Thread Affinity, Seqlock SHM & Signal-Safe Pipe Teardown (`0c8d769`)

- [x] **`D-030` - `MpiQueueAnalyzer` seqlock acquire fence, retry skip & `strnlen` bounds** (`src/core/hpc/analysis/MpiQueueAnalyzer.cpp`)
  - **Problem:** Exhausted seqlock retries fell through and parsed torn shared-memory snapshots, and SHM string fields lacked `strnlen` bounds.
  - **Solution:** Skipped odd sequence reads, added `std::atomic_thread_fence(std::memory_order_acquire)`, discarded failed snapshots, and bounded all SHM strings with `::strnlen`.
- [x] **`D-031`, `D-033` - `DeclarativeUiRegistry` GUI-thread marshaling & `PluginPanelModel` lifetime** (`src/core/plugins/ui_surfaces/DeclarativeUiRegistry.cpp`, `DeclarativeUiCanvas.cpp`)
  - **Problem:** Off-thread plugin UI calls created/destroyed `PluginPanelModel` and queried theme info off the GUI thread, and freed panel models before views detached.
  - **Solution:** Split canvas helpers into `DeclarativeUiCanvas.cpp`, marshaled panel/theme operations onto `self->thread()`, and kept retired models alive until `panelClosed`/`panelDestroyed` finished.
- [x] **`D-032` - `MappedFileLoader` non-`QObject` POSIX `mmap` owner** (`src/services/editor/MappedFileLoader.cpp`)
  - **Problem:** Retaining `std::unique_ptr<QFile>` inside `PieceTable::MappedBuffer::owner` risked destroying a `QObject` on a background worker thread.
  - **Solution:** Replaced `QFileMapOwner` with a plain non-`QObject` RAII `PosixMapOwner` (`::open` + `::mmap` + `::munmap`).
- [x] **`D-034`, `D-035` - Cross-thread GUI marshaling in debugger, autocmd & keymap subsystems** (`DebuggerExtensionExecution.cpp`, `DebuggerExtensionRegistry.cpp`, `AutocmdDispatcher.cpp`, `KeymapTrieEngine.cpp`)
  - **Problem:** Off-thread plugin calls touched GUI-owned registries and mode state without marshaling.
  - **Solution:** Marshaled synchronous queries via `Qt::BlockingQueuedConnection` and async dispatches via `Qt::QueuedConnection` with `QPointer` and `shuttingDown` guards.
- [x] **`D-036` - Signal-safe self-pipe teardown in `main.cpp`** (`src/main.cpp`)
  - **Problem:** `SIGTERM`/`SIGINT` handlers could race with closing self-pipe descriptors during `aboutToQuit`.
  - **Solution:** Switched the write FD to `volatile sig_atomic_t`, restored `SIG_DFL` and disabled `sigNotifier` first, then closed saved local descriptors idempotently.

### Wave 1.5 - Editor Multi-Cursor Deltas, Virtual-Line Projection & Vim/Find Edge Cases (`c16004d`)

- [x] **`D-037`, `D-075` - Multi-cursor delta order & negative `endZeroBased` clamping** (`src/core/editor/BufferEngine.cpp`, `src/core/plugins/buffers/BufferExtensionStoreOps.cpp`)
  - **Problem:** Reversing multi-cursor `deltas` scrambled incremental layout/syntax offsets, and negative `endZeroBased` in `replaceEntryLinesUtf8()` could underflow `size_t`.
  - **Solution:** Kept `deltas` in exact reverse-offset execution order and clamped negative `endZeroBased` to `[s, n]` with `endByte >= startByte` checks.
- [x] **`D-049` - Virtual-line projection across gutter, overlays, sticky headers & cursor centering** (`SourceCodeViewGutter.cpp`, `SourceCodeViewOverlays.cpp`, `SourceCodeView.cpp`, `EditorViewport.cpp`)
  - **Problem:** Raw buffer line indices misaligned painting and mouse hit-testing whenever multi-line `virt_lines` were present.
  - **Solution:** Projected all 6 layout/hit-test sites through `buffer_line_to_visual_row()` and `visual_row_to_buffer_line()`.
- [x] **`D-050` - Split-pane `local_selections()` isolation** (`EditorController.cpp`, `SourceCodeView*.cpp`, `InlineFindBarSearch.cpp`)
  - **Problem:** Split panes sharing a `BufferEngine` read and wrote shared `m_engine.selections()` instead of per-pane `local_selections()`.
  - **Solution:** Added RAII `ScopedPaneSelectionSync` in `EditorController` and routed selection queries through `active_selections()`.
- [x] **`D-047`, `D-059`, `D-065`, `D-066`, `D-089`, `D-114`, `I-006`, `I-009` - Breadcrumb root, `noexcept`, recovery debounce, Vim & Find fixes** (`EditorBreadcrumbBar.cpp`, `EditorViewport.{hpp,cpp}`, `EditorTabManager*.cpp`, `VimInputHandler.{hpp,cpp}`, `SourceCodeViewExCommands.cpp`, `InlineFindBarSearch.cpp`)
  - **Problem:** External absolute paths lost leading `/` in breadcrumbs, `first_visible_line()` was `noexcept` despite allocating, recovery debounce did not re-arm, `VisualBlock` non-yank ops clobbered registers, `:wq` closed unnamed modified buffers, `:'<,'>s/...` lost visual marks, and `InlineFindBar` mishandled invalid UTF-8 and lookahead regexes.
  - **Solution:** Fixed leading `/` accumulation, removed invalid `noexcept`, re-armed 800 ms per-view recovery timers, fixed `VisualBlock` operators/registers, guarded `:wq`/`:x`, captured visual range marks, and implemented RFC 3629 UTF-8 decoding with full-context regex capture expansion.

### Wave 1.6 - GDB/DAP Rank Semantics, Slurm Process Guards, OMPD ABI & MPIR Queues (`07091ab`)

- [x] **`D-038`, `D-056`, `D-128` - 0-based `continueRank()`, `FocusedRank` state & instruction-step broadcast** (`MainWindowDebugger.cpp`, `IBackendCoordinator.hpp`, `GdbRankCommands.cpp`, `DapCoordinator.{hpp,Requests.cpp}`)
  - **Problem:** 0-based vs. 1-based rank offsets misrouted single-rank continues, `FocusedRank` continue marked all ranks running, and `stepInstruction(-1)`/`nextInstruction(-1)` stepped only one rank.
  - **Solution:** Added 0-based `continueRank(int)`, restricted `FocusedRank` running transitions to `m_focusedRank`, and broadcast instruction steps across all active ranks.
- [x] **`D-043`, `D-061`, `D-070`, `D-085`, `I-001` - Attach comparator, canonical `RankExecutionState`, catchpoint IDs, crashed-rank preservation & DAP `writeVariableValue()`** (`ProcessScanner.hpp`, `RankState.hpp`, `GdbRankCoordinator.cpp`, `GdbRankCommands.cpp`, `GdbRankSymbolicBreakpoints.cpp`, `DapCoordinator*.cpp`)
  - **Problem:** Attach sorting lacked strict weak ordering, `RankState` used ad-hoc strings, catchpoint IDs collided with GDB breakpoint IDs, `writeCmd()` could clobber crashed ranks, and DAP variable writes skipped `setVariable`.
  - **Solution:** Added strict-weak-ordering `compareProcessEntriesForAttach`, migrated to `RankExecutionState`, separated negative `-handleId` from positive GDB IDs, re-validated rank liveness across `writeCmd()`, and tracked Locals `variablesReference` for DAP `setVariable`.
- [x] **`D-044` - `ompd_get_api_version` ABI signature** (`src/core/hpc/openmp/OmpdInspector.cpp`)
  - **Problem:** Function pointer signature mismatched `ompd_rc_t (*)(ompd_word_t*)`.
  - **Solution:** Fixed `OmpdGetApiVersionFn` to `int (*)(int64_t*)` and validated `ver >= 0`.
- [x] **`D-072`, `D-110`, `D-111` - Slurm `squeue` fallback, script write verification & `scancel` double-emit** (`src/core/hpc/system/LocalSlurmBackend.cpp`)
  - **Problem:** `sbatch` ignored short `QFile::write()` counts, `squeue` reused a copy-pasted `scancel` error handler, and `scancel` could emit twice.
  - **Solution:** Verified full write counts + `flush()`, restored `runScontrolShowHostnames()` fallback on `squeue`, and added one-shot `handled` guards.
- [x] **`D-086`, `I-002` - MPIR `"0x0"` filter, independent queue buckets & `actual_*` unexpected message fields** (`MpiQueueAnalyzer.{hpp,cpp}`, `MpirMessageQueueAdapter.cpp`)
  - **Problem:** `val.contains("0x0")` falsely dropped valid hex addresses like `0x0400`, queue dumps clobbered unprobed buckets, and unexpected messages ignored `actual_*` fields.
  - **Solution:** Added exact `isNullOrErrorMpirEval()`, updated only probed buckets, preferred `actual_*` fields, invoked `process_has_queues`, and bounded `char[64]` reads with `strnlen`.

### Wave 1.7 - Command Sanitization, Numeric/Bitfield Bounds & File I/O Hardening (`d871b67`)

- [x] **`D-090`, `D-091`, `D-092`, `D-108`, `D-115` - Tool, GDB, Lua & gnuplot argument sanitization** (`ReferenceManualWidget.cpp`, `GdbRankCoordinator.cpp`, `DwarfStructLayoutAnalyzer.cpp`, `LuaBindingsDbgUi.cpp`, `ArrayPlotExport.cpp`)
  - **Problem:** Leading `-` flags, unescaped `rbreak` quotes, unvalidated DWARF type names, loose Lua register/address strings, and control characters in gnuplot scripts allowed option/command injection.
  - **Solution:** Added `--` separators, leading `-`/control-char rejection, `\`/`"` escaping, strict allowlists with `luaL_error()`, and control-character stripping.
- [x] **`D-051`, `D-093`, `D-096` - Numeric & bitfield bounds** (`ProgrammerCalculatorDialog.cpp`, `DwarfStructLayoutAnalyzer.cpp`, `ArrayPlotExport.cpp`)
  - **Problem:** Raw `double`-to-`int64_t` casts, unchecked bitfield offsets, and 32-bit element-count multiplications risked UB/overflow.
  - **Solution:** Added range-checked `doubleToMaskedUint64()`, `0 <= bitOffset < 64` + overflow-safe bounds checks, and 64-bit clamped element counts.
- [x] **`D-094`, `D-095`, `D-097`, `D-103`, `D-104`, `D-113`, `D-116` - File I/O, replace, session & SVG export hardening** (`WorkspaceReplaceEngine.cpp`, `MainWindowNavigation.cpp`, `MappedFileLoader.cpp`, `SafeFileLoader.cpp`, `MainWindowBuild.cpp`, `BufferRecoveryJournal.cpp`, `PointerGraphDialog.cpp`)
  - **Problem:** Stale files could be spliced during replace, `file:line` split on the first `:`, `MappedFileLoader` missed `file.error()`, `SafeFileLoader` missed exact-boundary truncation, tutorials compiled into shared `/tmp`, recovery journals lacked strict ID validation, and SVG export ignored `painter.end()`.
  - **Solution:** Verified preview spans before writing, parsed via `lastIndexOf(':')`, checked `file.error()`, added a 1-byte overflow probe, staged tutorials in `0700` per-user cache dirs, validated journal IDs/versions, and checked `painter.end()`.

### Wave 1.8 - Execution Control, Serializer Validation, Unified `QSettings` & Theme Catalog (`05d39b6`)

- [x] **`D-013`, `D-040`, `D-053`, `D-054`, `D-078`, `D-084`, `D-088`, `D-109`, `D-123`, `I-004` - Checkpoint correlation, EventPoint validation & `m_breakpointExtras` pruning** (`CheckpointManager.{hpp,cpp}`, `EventPointRegistry.cpp`, `EventPointSerializer.cpp`, `EventPointEditorDialog*.cpp`, `DebuggerExtensionExecution.cpp`, `GdbRankCommands.cpp`, `DapCoordinatorRequests.cpp`)
  - **Problem:** Checkpoints evicted guessed IDs, source/symbolic `BP-NNN` codes collided, malformed imports partially mutated registries without remapping merge IDs, `CppRethrow` was unmapped, rank ranges were unbounded, `m_coordinator` was raw, and `m_breakpointExtras` leaked stale entries.
  - **Solution:** Correlated real GDB checkpoint IDs via `checkpointsReady`, shared `BP-NNN` numbering, staged/validated imports with merge ID remapping, mapped `CppRethrow`, bounded rank ranges, guarded `m_coordinator` with `QPointer`, and pruned `m_breakpointExtras` on removal/clear.
- [x] **`D-039`, `D-055`, `D-073`, `D-076`, `D-079`, `D-080`, `D-081`, `D-082`, `D-083`, `D-087`, `D-106`, `I-005`, `I-008` - Unified `QSettings`, TOML/INI, Theme Catalog & Search/Launch reliability** (`ConfigManager*.cpp`, `SessionManager.cpp`, `ThemePalettes.cpp`, `CommandPaletteDialog.cpp`, `SearchEverywhereEngine.cpp`, `MainWindowLaunch.cpp`, `CheckpointDialog.cpp`, `PluginDiagnosticsStore.cpp`, `SourceCodeView.cpp`)
  - **Problem:** Settings wrote to inconsistent `QSettings` stores, `[terminal]` overwrote tables, `SessionManager` clobbered `[breakpoints]`, `ThemePalettes` polarity mismatched, `CommandPaletteDialog` comparator violated strict weak ordering, deep previews truncated early, failed non-debug launches stuck telemetry, unreadable `/proc` reported `SAFE`, and plugin diagnostics lacked rollback.
  - **Solution:** Unified `ConfigManager::debuggerSettingsPath()`, used `ensureChildTable`, isolated `session_breakpoints`, consolidated `ThemePalettes` descriptors, fixed strict weak ordering, applied preview caps from `startLine`, cleaned failed launches, returned `NotEvaluated` on unreadable `/proc`, and added pre-validation with anchor rollback.

### Wave 1.9 - `v0.14.2` Hotfixes Merged into `v0.15.0-stability-run` (`f3fb94b`, `85430b7`)

- [x] **`v0.14.2` - Resizable floating Execution Control Center, splitter layout, multi-run timepoints & log output** (`ExecutionControlDock*.cpp`, `EventPointSerializer.cpp`, `TimepointTracker.cpp`, `ActionPipelineEditorWidget.cpp`, `MainWindowDockHeaders.cpp`, `MainWindowLaunch.cpp`)
  - **Problem:** The floating Execution Control Center could not be resized, the Event Points table clipped multiple rows, timepoints disappeared across runs, and `Log message` actions did not commit live or auto-continue non-stopping hits.
  - **Solution:** Enabled full edge/corner resizing with persisted dimensions, wrapped the table and detail card in a non-collapsible `QSplitter`, persisted `TM-*` definitions in `.gridlock/workspace.toml` with automatic re-arming, and delivered live formatted log entries while auto-continuing non-stopping hits.
- [x] **`v0.14.2` - Watchpoint deletion gutter sync & dirty-tracked 5-minute periodic session auto-save** (`EventPointRegistry.cpp`, `SourceCodeView.cpp`, `MainWindow.cpp`, `MainWindowDockHeaders.cpp`, `MainWindowNavigation.cpp`, `MainWindowWorkspace.cpp`)
  - **Problem:** Deleting breakpoints/watchpoints from the Execution Control Center left stale gutter icons and coordinator entries when idle, and long sessions had no automatic dirty-only save.
  - **Solution:** Emitted `eventPointSpecRemoved(spec)` to clean gutters/managers/coordinators and repaint margins immediately, and added a 5-minute repeating auto-save timer gated on `m_sessionDirty`.

### Wave 1.10 - Paint-Loop Caching, SIMD Lane Diffs & Dialog/Dock Performance (`a347f3c`)

- [x] **`D-117`, `D-118`, `D-119`, `D-120`, `D-130` - `D-136`, `D-138`, `D-164` - Sticky headers, SIMD baselines, breadcrumbs, gutter paint loops & dock sync** (`EditorViewport.{hpp,cpp}`, `RegisterView.{hpp,cpp}`, `RegisterViewSimdTree.cpp`, `LaunchConfigDialog.cpp`, `EditorTabManager*.cpp`, `EditorBreadcrumbBar.{hpp,cpp}`, `EditorGutter.cpp`, `SourceCodeViewGutter.cpp`, `SourceCodeEditingHelpers.cpp`, `CommandPaletteDialog.cpp`, `MainWindowDockHeaders.cpp`, `XrefInspectorDialog.cpp`)
  - **Problem:** `paintEvent()` reparsed sticky headers, SIMD lane diffs vanished on tree rebuilds/opmask toggles, `LaunchConfigDialog` suffered re-entrant selection corruption, breadcrumbs copied `PieceTable` and reloaded QSS on every cursor move, gutter paint loops allocated per line, `CommandPaletteDialog` double-executed on double-click, and `XrefInspectorDialog` populated tables twice.
  - **Solution:** Moved sticky-header refresh out of `paintEvent()`, separated raw vector byte baselines from UI rebuilds, guarded programmatic list selections with `QSignalBlocker`, switched breadcrumbs to lazy text providers, hoisted gutter lookups, pre-probed bracket bytes, removed duplicate double-click connections, and synced closed-file breakpoint edits.

### Wave 1.11 - DWARF/OMPD/QSS Caches, State Invalidation, Container Caps & Loop Regexes (`4ea0d3d`)

- [x] **`D-121`, `D-122`, `D-124`, `D-125`, `D-127`, `D-129`, `D-137`, `D-139` - `D-163`, `D-165`, `I-003`, `I-007`, `I-010`, `LCY-5`, `PAT-11` - Caching, stale state fixes, verifier safety & bounds** (`MpiQueueAnalyzer.{hpp,cpp}`, `ElfBinaryInspector.{hpp,cpp}`, `MainWindowInspection.cpp`, `ThemeManager.cpp`, `TreeSitterService.cpp`, `ParallelStackTrie.cpp`, `DeadlockAnalyzer.cpp`, `ConfigManager*.cpp`, `FindInFilesDockWidget.cpp`, `CheckpointDialog.cpp`, `GdbRankCoordinator*.cpp`, `DapCoordinator*.cpp`, `ClangdLspClient.cpp`, `LaunchConfigManager.cpp`, `VariablesDockWidget.cpp`, `ExecutionControlDockPages.cpp`, `PointerGraphDialog.cpp`, `ArrayPlotExport.cpp`, `PluginHostBridge.{hpp,cpp}`, `BufferExtensionStore.cpp`, `PluginVerifier.cpp`, `MainWindowPluginSurfaces.cpp`)
  - **Problem:** Expensive DWARF/OMPD scans ran repeatedly without caching, stale disk QSS files were never overwritten, multiple coordinators/dialogs retained stale state across session resets, `PluginVerifier` used `offsetof` on a non-standard-layout struct, UI lambdas captured raw pointers, session/history containers grew without caps (`LCY-5`), and `QRegularExpression`s were compiled inside loops (`PAT-11`).
  - **Solution:** Added bounded DWARF/OMPD caches and atomic QSS overwrite, cleared stale state across all affected modules, replaced `offsetof` with a mutex-guarded binding registry, switched UI lambdas to `QPointer`, consolidated shared helpers (`LexicalMask.hpp`, `LuaBindingHelpers.hpp`, `byte_to_line_codepoint_col()`), capped unbounded containers, and hoisted loop regexes to `static const`.

### Wave 1.12 - Mechanical C++23 & Qt6 Lint Sweeps (`f10305c`, `8a78eee`, `d67d504`, `72367ca`)

- [x] **`HDR-3` (`663` -> `0`) & `VAR-3` (`148` -> `0`) - Macro-safe `min`/`max` & copy-initialization** (`src/`, `plugins/`)
  - **Problem:** Unparenthesized `std::min`/`std::max`/`std::numeric_limits::min`/`max` broke under `<windows.h>`/`X11` macros, and `172` direct brace initializations triggered `VAR-3`.
  - **Solution:** Wrapped all `std::min`/`std::max`/`numeric_limits` calls in parentheses and standardized flagged variables to copy-initialization.
- [x] **`PAT-7`/`8`/`9` (`137` -> `0`) & `DEP-5`/`7`/`10`/`13` (`216` -> `0`) - Container & Qt-to-STL modernization** (`src/`, `plugins/`)
  - **Problem:** Legacy `QMap`, `QList<QString>`, `QPair`/`qMakePair`, `qMin`/`qMax`/`qBound`, `.length()`, and `QChar` locals caused avoidable Qt container overhead and lint noise.
  - **Solution:** Migrated `QMap` to `std::map`/`QHash` (with explicit sorting where deterministic order is needed), `QList<QString>` to `QStringList`, `QPair` to `std::pair`, `qMin`/`qMax`/`qBound` to `(std::min)`/`(std::max)`/`std::clamp`, `.length()` to `.size()`, and `QChar` locals to `char16_t`/`QLatin1Char`.
- [x] **`ENM-9` (`97` -> `0`), C++ `ENM-2` (`0`), & `ERR-6` (`63` audited) - Scoped enum options & `QString::arg()` audit** (`src/`, `plugins/`)
  - **Problem:** Call sites passed opaque boolean literals (`true, false`), C++ unscoped enums lacked explicit underlying types, and `ElfBinaryInspector.cpp:348` had a `%10x%2%3` placeholder bug plus mixed chained `.arg()` calls vulnerable to `%N` re-expansion.
  - **Solution:** Replaced all `97` boolean traps with scoped `enum class` flags/modes, added `: int` to C++ unscoped enums (leaving frozen C99 ABI headers untouched), fixed `%10x%2%3`, converted mixed `.arg()` chains to simultaneous multi-argument `.arg(...)`, and added regression tests.
- [x] **`PAT-12`, `TMO-1` (`41` -> `0`), `API-5` (`13` -> `0`), `PAT-2` (`11` -> `0`), `MDL-5` (`9` -> `0`), `INC-2` (`9` -> `0`) - Final hygiene sweep** (`src/`, `plugins/`)
  - **Problem:** Raw integer timeout parameters risked unit confusion, internal `get*` getters violated Qt naming, default `std::optional` lacked `= std::nullopt`, read-only model cells lacked `ItemIsEditable` guards, `#include` blocks were misordered, and read-only range-for loops risked Qt COW detaches.
  - **Solution:** Migrated all `41` timeouts to `std::chrono::milliseconds`/`seconds` and `QDeadlineTimer`, renamed/removed `13` internal `get*` getters, initialized `std::optional` with `= std::nullopt`, guarded `Qt::ItemIsEditable`, reordered `#include` blocks, converted read-only `for (auto& ...)` loops to `const auto&`, and wrapped hot non-const Qt containers in `std::as_const(...)`.

</details>

---

<details open>
<summary><strong>Wave 2: Post-Remediation Deep Audit Remediation (120 / 120 Deep + 6 / 6 Investigate Completed - 100%)</strong></summary>

### Wave 2 - Batch 15: Critical Regressions, `std::clamp` Abort, Thread Races & Split-Pane Editor Core (`1cd7f85` - Completed)

- [x] **`D-035` - `SourceCodeView` non-member completion wipes text from column 1** (`src/ui/views/editor/SourceCodeViewInteraction.cpp:673`)
  - **Problem:** Adding `+ 1` unconditionally to `lastIndexOf("->")` and `lastIndexOf("::")` turned `-1` into `0`, causing every non-member completion past column 1 to overwrite the line from byte 1 (`"int x = pri"` -> `"iprintf"`).
  - **Solution:** Added `+ 1` only when `"->"` or `"::"` is found (`>= 0`) and scanned backwards over trailing identifier characters to determine the exact replacement range.
- [x] **`D-036` - `std::clamp` precondition violation (`lo > hi` abort) in `PointerGraphNodeItem`** (`src/ui/dialogs/graph/PointerGraphNodeItem.cpp:214`)
  - **Problem:** Expanded horizontal struct cards with 6 or more fields produced `lo >= 912.0 > hi = 900.0`, aborting immediately under `_GLIBCXX_ASSERTIONS`.
  - **Solution:** Expanded `maxHorizW = std::max<qreal>(kMaxExpandedCardWidth, minHorizW)` before calling `std::clamp` so `lo <= hi` always holds.
- [x] **`D-096` - `ScopedPaneSelectionSync` breaks `Alt+Down` AST shrink, disables typing coalescing & mutates on hover** (`src/ui/editor/EditorController.cpp:194`, `EditorViewport.cpp:664`, `BufferEngine.cpp:117`)
  - **Problem:** Every keystroke and mouse hover in a split pane called `BufferEngine::set_selections()`, wiping `m_astHistory` and sealing undo coalescing.
  - **Solution:** Added `BufferEngine::sync_pane_selections()` (preserving `m_astHistory` without sealing coalescing) and gated `MouseMove` sync on `m_dragging`.
- [x] **`D-001` - `VariableTreeModel` allows editing visualizer-synthesized & access-specifier nodes** (`src/core/models/VariableTreeModel.cpp:154`)
  - **Problem:** Synthetic plugin visualizer rows and GDB `public`/`private`/`protected` pseudo-nodes were marked `Qt::ItemIsEditable`, sending bogus writes to the debugger.
  - **Solution:** Added a shared `isReadOnlyVariableNode()` check in both `flags()` and `setData()` rejecting visualizer-overridden subtrees and access-specifier pseudo-nodes.
- [x] **`D-031` - Off-thread data race mutating live `SourceCodeView::m_engine` in `BufferExtensionStore`** (`src/core/plugins/buffers/BufferExtensionStore.cpp:488`, `BufferExtensionStore.hpp:285`)
  - **Problem:** Worker-thread plugin calls to `gridlock_buf_api_t` read and mutated unsynchronized `SourceCodeView::m_engine` directly off the GUI thread.
  - **Solution:** Added `runOnOwnerThreadIfBound()` marshaling C-ABI and anchor operations onto `self->thread()` via `Qt::BlockingQueuedConnection` with shutdown guards whenever `entry.boundEngine != nullptr`.
- [x] **`D-032` - Non-recursive `std::mutex` held across `emit dataFlushed()` in `TelemetryObfuscator`** (`src/core/hpc/system/TelemetryObfuscator.cpp:47`)
  - **Problem:** Holding `m_mutex` while emitting `dataFlushed()` caused an immediate self-deadlock if any direct slot called `pushData()`.
  - **Solution:** Drained framed packets into a local `QVector<QByteArray>` under `m_mutex`, released the lock, and emitted `dataFlushed()` outside the critical section.
- [x] **`D-033` - Data race on `FileIconProvider::m_cache` & off-GUI-thread `QPixmap` painting** (`src/ui/widgets/explorer/FileIconProvider.cpp:201`, `FileIconProvider.hpp:44`)
  - **Problem:** `QFileSystemModel`'s background `QFileInfoGatherer` thread called `icon()` concurrently with the GUI thread, mutating `m_cache` without a lock and creating `QPixmap`s off the GUI thread.
  - **Solution:** Pre-rendered all 20 semantic keys in both color modes on the GUI thread at construction, mutex-guarded `m_cache`, and avoided `QPixmap`/`QSettings` access off the GUI thread.
- [x] **`D-034` - Broken generation guard & swallowed regex timeout in `FindInFilesDockWidget`** (`src/ui/docks/FindInFilesDockWidget.cpp:122, 184`)
  - **Problem:** Updating `m_inFlightGen = gen` before early returns made the stale-completion guard always false, and `applyResultToTree()` ignored `result.cancelled` and `result.timedOut`.
  - **Solution:** Updated `m_inFlightGen` only when launching a validated search, cleared `m_lastPreview` while searching, discarded cancelled results, and surfaced timeouts with Replace disabled.
- [x] **`D-010`, `D-058` - `~EditorGutter()` anchor leak & split-pane active-line highlight** (`src/ui/editor/EditorGutter.cpp:52, 296`, `EditorGutter.hpp:111`)
  - **Problem:** Destroying a split-pane gutter leaked its anchors in the shared `BufferEngine`, and `paintEvent()` highlighted shared selections instead of the pane's local selections.
  - **Solution:** Extracted `clear_owned_anchors()` invoked from both `attach_to()` and `~EditorGutter()`, and read `m_viewport->active_selections()` in `paintEvent()`.
- [x] **`D-011`, `D-012` - Per-view diagnostic anchors & shared-engine `unbindBufferEngine()` guard** (`src/ui/views/editor/SourceCodeViewOverlays.cpp:225, 441`, `SourceCodeView.cpp:234`)
  - **Problem:** `setDiagnostics()` cleared the entire shared `Diagnostic` category (breaking sibling split panes), and closing one split pane unbound the live engine out from under the surviving sibling.
  - **Solution:** Removed only this view's own `m_diagnosticAnchors` IDs (in `setDiagnostics()` and `~SourceCodeView()`) and called `unbindBufferEngine()` only when `m_sharedEngine.use_count() <= 1`.
- [x] **`D-037` - Vim `VisualBlock` `d`/`c` deletes newlines on shorter or blank lines** (`src/ui/editor/VimInputHandler.cpp:458, 473`)
  - **Problem:** Delegating `VisualBlock` `d`/`c` to `delete_forward()` deleted `\n` on zero-width carets clamped on blank/short lines, merging adjacent lines.
  - **Solution:** Iterated `ranges` in reverse byte order and erased only non-empty spans (`!r.is_caret()`) via `replace_range` inside one undo group.
- [x] **`D-038`, `D-039` - Split-pane sticky-header click & clipboard/`undo`/`redo`/`selectAll` sync** (`src/ui/editor/EditorController.cpp:372, 466-527`, `SourceCodeView.cpp:301-306`)
  - **Problem:** Sticky-header clicks were immediately overwritten by `ScopedPaneSelectionSync::finish(true)`, and direct `copy`/`cut`/`paste`/`undo`/`redo`/`selectAll` bypassed `local_selections()`.
  - **Solution:** Pushed sticky-header jumps into the synced engine, made `ScopedPaneSelectionSync` re-entrant via `is_suppressing_delta_shift()`, read `active_selections()` in `copy_to_clipboard()`, and synced `local_selections()` across `cut`/`paste`/`undo`/`redo`/`selectAll`.
- [x] **`D-040`, `D-049` - Multi-cursor `undo()` `AnchorStore` corruption & mid-UTF-8 `replace_range()`** (`src/core/editor/BufferEngine.cpp:294, 507, 540`)
  - **Problem:** Reverse-order anchor shifting saved pre-edit offsets instead of `post_offset` coordinates (double-shifting anchors on `undo()`), and `replace_range()` computed `raw_end` from left-clamped `start` instead of `clamped_offset`.
  - **Solution:** Shifted `m_anchors` in a forward pass (`0 .. count - 1`) using `se.post_offset` and computed `raw_end` from `clamped_offset + byte_len`.
- [x] **`D-059` - Allocating/throwing paths inside `noexcept` editor functions** (`AnchorStore.{hpp,cpp}`, `TreeSitterService.cpp:270`, `AstOutline.cpp:40`, `EditHistory.{hpp,cpp}`, `BufferEngine.hpp:137`)
  - **Problem:** Four `noexcept` functions executed heap-allocating or non-`noexcept` operations risking `std::terminate()`.
  - **Solution:** Removed `noexcept` from `AnchorStore::get()`, replaced extension lowercasing with zero-allocation `std::string_view` comparison, replaced `std::unordered_set` with a sorted `constexpr std::array` + `std::binary_search`, and marked `end_group()`/`end_undo_group()` `noexcept`.
- [x] **`D-102`, `D-114` - Split-pane dirty-state sync, shared-engine reuse & virtual-layout sticky refresh** (`src/ui/EditorTabManager.cpp:303, 580`, `EditorTabManagerSplits.cpp:409`, `EditorViewport.cpp:278`)
  - **Problem:** Saving one split tab left shared-engine siblings dirty, `openFile()` created a duplicate `BufferEngine` for secondary-only files, `splitEditor()` Discard wiped shared undo history, and `refresh_virtual_layout()` left stale sticky headers.
  - **Solution:** Synced clean state across shared-engine siblings on save, reused `sharedBufferEngine()` in `openFile()`, skipped overwrite prompts for already-shared splits, and called `refresh_sticky_headers()` in `refresh_virtual_layout()`.
- [x] **Headless/runtime bonus fix - `TerminalDockWidget::ensureShellStarted()` deleted working-directory guard** (`src/ui/docks/TerminalDockWidget.cpp:382`)
  - **Problem:** Starting `libqtermwidget6` when `m_currentWorkingDir` pointed to a deleted directory triggered a blocking modal `QMessageBox` inside `Konsole::Session::done()`.
  - **Solution:** Validated `QDir(m_currentWorkingDir).exists()` before `startShellProgram()`, falling back to `QDir::homePath()`.

---

### Wave 2 - Batch 16: GDB/DAP Coordinator Lifetimes, Symbolic Breakpoints, Watch Tokens & Watchpoints (Completed)

- [x] **`D-002` - Use-after-free of `m_processes[rankId]` in `GdbRankCoordinator::onRankProcessCrashed()`** (`src/core/hpc/gdb/GdbRankInspection.cpp:632`)
  - **Problem:** `onRankProcessCrashed()` held `auto& rp = m_processes[rankId]` across `failAllPendingCommandsForRank()` and synchronous crash signals that could re-enter `stopAll()` and clear `m_processes`.
  - **Solution:** Captured `m_sessionGeneration`, updated and snapshotted `RankState finalState` before `failAllPendingCommandsForRank()`, and re-checked `isRankValidForGen()` before every subsequent signal emission.
- [x] **`D-003` - Dangling `QHash` reference across `queueOrWriteCmd()` in `deleteCheckpoint()`** (`src/core/hpc/gdb/GdbRankCoordinator.hpp:195`)
  - **Problem:** `auto& list = m_rankCheckpoints[r]` was held across `queueOrWriteCmd()` before emitting `checkpointsReady(r, list)`.
  - **Solution:** Snapshotted `const QVector<ProcessCheckpoint> updated = list` before calling `queueOrWriteCmd()`, re-checked `isRankValidForGen()`, and emitted the snapshot.
- [x] **`D-004` - `QHash` iterator invalidation across `writeCmd()` in `unregisterWatchVariable()`** (`src/core/hpc/gdb/GdbRankCoordinator.hpp:268`)
  - **Problem:** Iterating live over `m_varNameMap` while calling `writeCmd()` could invalidate iterators on synchronous teardown or rehash.
  - **Solution:** Collected matching `(rankId, varobjName)` pairs into a local list while updating `m_varNameMap`/`m_varNameRevMap` and pending watch tokens first, then dispatched `-var-delete` commands in a second `isRankValidForGen()`-guarded loop.
- [x] **`D-005` - Unguarded `m_processes[r]` dereferences & live container iteration during GDB bootstrap/attach** (`src/core/hpc/gdb/GdbRankCoordinator.cpp:258, 303, 576, 659, 761`)
  - **Problem:** Post-`writeCmd()` accesses indexed `m_processes[r]` without `isRankValidForGen()`, and `bootstrapRankGdb()`/`attachToRemoteTargets()` iterated live member containers across `writeCmd()`.
  - **Solution:** Guarded post-`writeCmd()` and post-bootstrap `m_processes` accesses with `isRankValidForGen()` and iterated local snapshots of signal dispositions, pending breakpoints, regex breakpoints, and tracked catchpoints.
- [x] **`D-006` - `DapCoordinator` leaks Slurm job ID, data breakpoints & reverse-recording ranks across normal exit** (`src/core/hpc/dap/DapCoordinator.cpp:357, 738`)
  - **Problem:** Normal exit (`terminated`/`exited`/`handleProcessFinished`) transitioned to `Disconnected` without clearing session state, leaking prior Slurm job IDs and watchpoint `dataId`s into the next session.
  - **Solution:** Extracted `resetSessionState()` clearing `m_slurmJobId`, `m_activeDataBreakpoints`, `m_dataBpIdToExpr`, `m_reverseRecordingRanks`, and pending state, and invoked it from `stopSession()`, `terminated`/`exited`, `handleProcessFinished()`, `handleProcessError()`, and session launch.
- [x] **`D-046` - Symbolic breakpoints never keyed by symbol in `RankState::breakpoints`** (`src/core/hpc/gdb/GdbRankCoordinator.hpp:388`, `GdbRankSymbolicBreakpoints.cpp:43`)
  - **Problem:** `handleBreakpointMiRecord()` did not track symbolic names per rank or strip quotes from `pending=`/`original-location=`, causing symbolic removal, enable/disable, and deduplication to silently no-op.
  - **Solution:** Added per-rank `m_symbolicBreakpointIds` tracking with quote-stripped `pending=`/`original-location=` and `func=` matching, cleaned it up on `=breakpoint-deleted`/`clearBreakpoints()`/`stopAll()`, and wired it into `setSymbolicBreakpoint()`, `removeSymbolicBreakpoint()`, `setSymbolicBreakpointEnabled()`, and `flushCachedBreakpoints()`.
- [x] **`D-054` - Watch variable MI token parser drops `varIdx >= 100` & misbinds on removal** (`src/core/hpc/gdb/GdbRankCommands.cpp:228`, `GdbMiParser.cpp:409, 515`)
  - **Problem:** Tokens formatted as `"30" + varIdx` for `varIdx >= 100` failed `lineTok < 4000`, and erasing watches shifted vector indices while replies were in flight.
  - **Solution:** Added monotonic per-request token allocation (`300000+`) mapped in `QHash<int, QString> m_pendingWatchCreateTokenToName` (cleared on `unregisterWatchVariable()` and `stopAll()`), supporting all 512 watch variables without index drift.
- [x] **`D-062` - `DapCoordinator::selectStackFrame()` falls through to stale thread frames & skips scope refresh** (`src/core/hpc/dap/DapCoordinatorRequests.cpp:280`, `DapCoordinator.cpp:551`)
  - **Problem:** Switching threads requested `stackTrace` without returning early, immediately reading old-thread frames and leaving Locals/Registers bound to the previous thread.
  - **Solution:** Recorded `m_pendingFrameSelect[rank] = frameLevel` and returned early after requesting `stackTrace`, then selected the requested frame and called `requestScopes()` when the new thread's `stackTrace` response arrived.
- [x] **`D-063` - `DapCoordinator` `process` event creates a phantom rank on PID attach** (`src/core/hpc/dap/DapCoordinator.cpp:723`)
  - **Problem:** Handling `process` events appended an already-registered attached PID at `m_rankToPid[size()]`, creating a non-existent extra rank.
  - **Solution:** Skipped insertion whenever `systemProcessId` is already present in `m_rankToPid` and enforced `m_rankToPid.size() < max(1, m_processCount)`.
- [x] **`D-066` - `GdbRankCoordinator::clearBreakpoints()` sends bare `-break-delete` without clearing watchpoint/catchpoint state** (`src/core/hpc/gdb/GdbRankSymbolicBreakpoints.cpp:21`)
  - **Problem:** Bare `-break-delete` deleted GDB watchpoints and catchpoints too, leaving stale IDs in coordinator maps that could later delete recycled breakpoints.
  - **Solution:** Collected only tracked source, symbolic, and temporary breakpoint IDs (excluding watchpoint and catchpoint IDs) and sent explicit `-break-delete <ids...>` per rank.
- [x] **`D-087` - `DapCoordinator::sweepExpiredRequests()` emits phantom empty-command timeouts after teardown** (`src/core/hpc/dap/DapCoordinator.cpp:205`)
  - **Problem:** Continuing to iterate `expiredSeqs` after an earlier timeout triggered `stopSession()` called `take(seq)` on an empty hash and emitted bogus empty-command errors.
  - **Solution:** Guarded the sweep loop with `QPointer<DapCoordinator>`, exited early when `m_shuttingDown`, and checked `m_pendingRequests.contains(seq)` before taking or emitting timeouts.
- [x] **`D-100` - `GdbRankCoordinator::m_pendingWatchpoints` is never read, replayed, or cleared** (`src/core/hpc/gdb/GdbMiParser.cpp:419`, `GdbRankCoordinator.cpp:455`)
  - **Problem:** Pending watchpoints stored in `m_pendingWatchpoints` were never replayed on stop or cleared on `stopAll()`.
  - **Solution:** Replayed `m_pendingWatchpoints` per rank when stopped if not yet installed in `m_watchpointIds[rankId]`, and cleared `m_pendingWatchpoints` in `stopAll()`.

---

### Wave 2 - Batch 17: MPIR ABI, Slurm/SSH Security, DWARF/ELF Bounds & `/tmp` Hardening (Completed)

- [x] **`D-041` - Inverted MPIR `mqs_find_symbol` / `mqs_fetch_data` return codes** (`src/core/hpc/mpir/MpirMessageQueueAdapter.cpp:56`)
  - **Problem:** Host callbacks returned `1` on success and `0` on failure/null `addr`, inverting the real MPIR ABI (`MQS_OK == 0`, non-zero == error, `addr == NULL` existence probe) used by OpenMPI/MPICH DLLs.
  - **Solution:** Returned `MQS_OK` (`0`) on success and `MQS_FIRST_USER_CODE` on failure, allowed `addr == nullptr` in symbol probes, and updated mock unit tests to assert standard MPIR return semantics.
- [x] **`D-042` - Permuted `mqs_op_class` enum values in `mpi_interface.h`** (`src/core/hpc/mpir/mpi_interface.h:36`)
  - **Problem:** Enum values (`sends=0, receives=1, unexpected=2`) did not match the standard MPIR ABI (`receives=0, unexpected=1, sends=2`), scrambling all three MPI queue tabs against real vendor DLLs.
  - **Solution:** Reordered `mqs_op_class` to `mqs_pending_receives = 0`, `mqs_unexpected_messages = 1`, `mqs_pending_sends = 2` and added unit test assertions.
- [x] **`D-055` - `DwarfStructLayoutAnalyzer::decodeFieldValue()` misdecodes `bool` bitfields & `bitOffset` bounds** (`src/core/hpc/dwarf/DwarfStructLayoutAnalyzer.cpp:328`)
  - **Problem:** The `bool` branch ran before the `isBitfield` branch (reading the whole byte), and `bitOffset` was bounded by `64` instead of `field.byteSize * 8`.
  - **Solution:** Evaluated `isBitfield` before `bool`, bounded `0 <= field.bitOffset < field.byteSize * 8`, and returned `"true"`/`"false"` for `bool` bitfields from the extracted bit slice.
- [x] **`D-057` - `ElfBinaryInspector::disassembleSymbol() const` mutates non-`mutable` member via `const_cast`** (`src/core/binary/ElfBinaryInspector.cpp:93`)
  - **Problem:** Casting away `const` to mutate `m_sourceFileFilter` caused UB on `const` objects and violated `const` semantics.
  - **Solution:** Removed the `const_cast`, passed `sourceFilterOverride` directly into `disassembleRange()`, and keyed the disassembly cache on `m_cachedDisasmFilter`.
- [x] **`D-060` - `noexcept` `SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame()` calls allocating `QString::trimmed()`** (`src/core/hpc/analysis/SysVAmd64AbiDecoder.cpp:160`)
  - **Problem:** Calling `QString::trimmed()` inside a `noexcept` function could throw `std::bad_alloc` and abort via `std::terminate()`.
  - **Solution:** Replaced `filePath.trimmed()` with zero-allocation `QStringView(filePath).trimmed()`.
- [x] **`D-069` - Unvalidated `SHT_NULL` section headers in `ElfBinaryParser` allow `uint64_t` wrap-around OOB reads/writes** (`src/core/binary/ElfBinaryParser.cpp:203, 353, 422`)
  - **Problem:** `SHT_NULL` entries skipped offset/size validation yet entered `m_sections`, allowing `UINT64_MAX` wrap-around in `extractStrings()`, `readVirtualMemory()`, and `writeVirtualMemory()`.
  - **Solution:** Skipped `SHT_NULL` headers in `parseSections()` and replaced additive offset/size checks with overflow-safe `__builtin_add_overflow` and subtraction bounds across `extractStrings()`, `readVirtualMemory()`, and `writeVirtualMemory()`.
- [x] **`D-073` - Unsigned 64-bit integer overflows in ELF64 parsers in `PluginVerifier` & `PluginManager`** (`src/core/plugins/PluginVerifier.cpp:65`, `PluginManager.cpp:359`)
  - **Problem:** Wrap-prone additions (`e_shoff + ...`, `sh_offset + sh_size`, `off + sizeof(Elf64_Sym)`) allowed OOB heap reads or infinite loops on crafted ELF64 binaries.
  - **Solution:** Replaced wrap-prone 64-bit additions with overflow-free subtraction bounds checks in both `PluginVerifier::inspectSymbolHygiene()` and `PluginManager::hasGnuUniqueSymbols()`.
- [x] **`D-074` - Shell command injection in generated Slurm `.sbatch` scripts** (`src/core/hpc/system/SlurmScriptBuilder.cpp:133, 187`)
  - **Problem:** `stagingDir`, `targetArgs`, and `#SBATCH` header fields (`jobName`, `partition`, `mpiLauncher`) were interpolated without full shell escaping or newline rejection.
  - **Solution:** Shell-escaped `stagingDir` and tokenized `targetArgs` via `escapeShellArg()` and sanitized `#SBATCH` header fields to strip newlines and shell metacharacters.
- [x] **`D-082` - SSH option injection (`targetLogin` without `--`), unsafe `m_sshTunnelProcess.reset()` & missing `handled` guard in `LocalSlurmBackend`** (`src/core/hpc/system/LocalSlurmBackend.cpp:394, 535, 655`)
  - **Problem:** Leading `-` in SSH/Slurm args allowed option injection (`-oProxyCommand=...`), timeout `reset()` destroyed a live `QProcess`, and `pollActiveJobState()`/`runScontrolShowHostnames()` lacked one-shot `handled` guards.
  - **Solution:** Added `LocalSlurmBackend::isSafeSshOrSlurmToken()` rejecting leading `-`/whitespace/control chars, inserted `--` before `targetLogin`, routed `waitForStarted` timeout cleanup through `stopSshTunnel()`, and added shared one-shot `handled` guards across `squeue` and `scontrol` signal pairs.
- [x] **`D-089` - Unverified world-writable `/tmp/gridlock_mem_<pid>.tsv` IPC & missing `addr2line` timeout kill** (`src/core/hpc/analysis/ProcSmapsCollector.cpp:236`, `GridlockMemtrackSource.hpp:103`)
  - **Problem:** Preload memory tracker wrote predictable `/tmp` files without `O_NOFOLLOW`/`O_EXCL`, reader skipped symlink/UID checks and `--`, and timed-out `addr2line` was not killed/reaped.
  - **Solution:** Moved memory TSV IPC to a private `0700` per-user runtime/cache directory with `O_CREAT|O_EXCL|O_NOFOLLOW` and `fstat` UID/regular-file verification, validated hex offsets with `--` before `addr2line`, and killed/reaped `a2l` on timeout.
- [x] **`D-093` - Unbounded `DW_AT_bit_size` overflow & virtual-base DWARF misparse in `LibdwDwarfReader`** (`src/core/hpc/dwarf/LibdwDwarfReader.cpp:99, 359`)
  - **Problem:** Malformed `DW_AT_bit_size > INT_MAX` wrapped to huge `size_t`, packed bitfields could exceed struct size, and multi-op virtual-base `DW_OP_deref` expressions were misparsed as static offsets.
  - **Solution:** Bounded `0 < bitSize <= min(unitBits, 64)` with overflow-safe arithmetic capped by aggregate `DW_AT_byte_size`, and restricted `readMemberLocation()` to constant-offset DWARF expressions only.
- [x] **`D-099` - `ElfBinaryInspector::loadFromData()` fails to invalidate cached `m_inlineDwarfReader`** (`src/core/binary/ElfBinaryParser.cpp:91`)
  - **Problem:** Loading binary B into an existing `ElfBinaryInspector` left `m_inlineDwarfReader` returning stale inline frames from binary A.
  - **Solution:** Called `m_inlineDwarfReader.reset()` and cleared `m_cachedDisasmFilter` at the start of `loadFromData()`.

---

### Wave 2 - Batch 18 (Completed): Plugin Host Security, Lifecycle, Lua `longjmp` & Installer Reliability (`12` Items)

- [x] **`D-007` - Use-after-free on `LoadedPluginInfo*` in `PluginManager::setPluginEnabled()`** (`src/core/plugins/loader/PluginManager.cpp:639`)
  - **Problem:** `ScopedCallbackDepth` exit could synchronously run deferred `discoverAndLoad()`/`unloadAll()`, reallocating `m_pluginInfos` before `info->enabled = false`.
  - **Solution:** Re-looked up `findInfoById(m_pluginInfos, trimmed)` after `ScopedCallbackDepth` exited and checked for `nullptr` before writing `enabled = false`.
- [x] **`D-008` - `luaL_error`/`luaL_check*`/`lua_call` invoked with live non-trivial C++ locals** (`plugins/gridlock_lua/LuaBindingsDbgUi.cpp:321`, `LuaVmRuntime.cpp:90`, `LuaBindingsCore.cpp:440`, `LuaBindingsDbgHelpers.cpp:169`)
  - **Problem:** Under C Lua (`setjmp`/`longjmp`), raising a Lua error skipped destructors of live `std::string`/`std::vector` locals (UB and leaks).
  - **Solution:** Validated Lua arguments before constructing C++ locals (or scoped C++ locals before returning `luaL_error(...)`), and switched `luaPrintBridge` to `lua_pcall`.
- [x] **`D-013` - Unguarded raw `PluginHostBridge*` & self-connected raw `BufferExtensionStore*` lambda** (`src/ui/EditorTabManagerPlugins.cpp:119`, `src/ui/views/mpi/ServerRackView.cpp:445`)
  - **Problem:** Neither class guarded `m_pluginBridge` with `QPointer`/`destroyed`, and `EditorTabManagerPlugins.cpp:139` captured raw `store` in a `this -> this` connection.
  - **Solution:** Converted `m_pluginBridge` to `QPointer<PluginHostBridge>` in `EditorTabManager` and `ServerRackView`, connected `&QObject::destroyed`, and passed `QPointer` / context objects to all bridge and buffer-store lambdas.
- [x] **`D-025` - `PluginReportDockWidget` cross-plugin `panelId` collision & `QHash` iterator invalidation** (`src/ui/docks/PluginReportDockWidget.cpp:102, 154`)
  - **Problem:** Keying `m_panelsById` solely by `panelId` allowed cross-plugin overwrites, `PanelEntry::page` was raw, and `removePanel()` held a `QHash::iterator` across `removeTab()`.
  - **Solution:** Keyed `m_panelsByKey` by composite `QPair<QString, QString>{pluginId, panelId}` with `QPointer<QWidget> page`, erased the entry before calling `removeTab()`, and added composite-key `removePanel(pluginId, panelId)` and `panelWidget(pluginId, panelId)` overloads.
- [x] **`D-047` - `BufferExtensionStore::replaceEntryLinesUtf8()` leaves a phantom empty trailing line on deletion** (`src/core/plugins/buffers/BufferExtensionStoreOps.cpp:120`)
  - **Problem:** Deleting trailing lines started at `line_range(s - 1).end_byte` (after `\n`) instead of `content_end_byte`, leaving a stray trailing newline.
  - **Solution:** Started the trailing-line deletion at `eng.line_range(static_cast<size_t>(s - 1)).content_end_byte` so deleting through EOF removes the preceding newline cleanly.
- [x] **`D-048` - Lua plugins in `plugins-lock.toml` always fail `isManifestEntryUpToDate()`** (`src/core/plugins/PluginInstallerLua.cpp:263`, `PluginManifestParser.cpp:654`)
  - **Problem:** `finalizeLuaPluginInstall()` wrote `<slug>/init.lua`, but `isManifestEntryUpToDate()` rejected any `binaryName` containing `/`, forcing re-clone on every sync.
  - **Solution:** Permitted a single validated relative `<slug>/init.lua` path inside `installDir` (rejecting symlinks and traversal outside `canonInstallDir`) in `PluginManifest::isManifestEntryUpToDate()`.
- [x] **`D-061` - Plugin cursor/selection requests ignore `EditorViewport::local_selections()` in split panes** (`src/ui/EditorTabManagerPlugins.cpp:176`)
  - **Problem:** `bufferCursorRequested` and `bufferSelectionRequested` never updated `local_selections()`, making plugin cursor/selection APIs invisible in split views.
  - **Solution:** Synchronized `sv->editorViewport()->local_selections()` and emitted `cursorPositionChanged()`/`selectionChanged()` in both handlers.
- [x] **`D-072` - Untrusted-workspace Lua sandbox bypass via `.gridlock/plugins/*/init.lua`** (`src/core/plugins/core_api/CoreApiSubSystem.cpp:237`)
  - **Problem:** When `.gridlock/init.lua` was absent, `cbIsWorkspaceTrusted()` defaulted to `*outTrusted = true`, bypassing GridLock's SHA-256 trust gate for `.gridlock/plugins/*/init.lua`.
  - **Solution:** Defaulted `*outTrusted = false` and required SHA-256 verification via `ConfigManager::isWorkspacePluginTrusted()` across `.gridlock/init.lua` and every `.gridlock/plugins/*/init.lua`.
- [x] **`D-078` - `PluginInstaller` returns `false` after a synchronous `file:///*.lua` install succeeds** (`src/core/plugins/PluginInstaller.cpp:138, 220, 249`)
  - **Problem:** Synchronous Lua installs reset `m_running = false` on success before `startInstallFromGit()`/`syncFromManifests()`/`startUpdatePlugins()` returned `m_running`.
  - **Solution:** Returned `m_running || !m_anySyncError` from all three entrypoints so synchronous installs report `true` on success.
- [x] **`D-088` - Integer overflow to negative `QTimer::singleShot` interval in `CoreApiSubSystem::cbDeferFn()`** (`src/core/plugins/core_api/CoreApiSubSystem.cpp:308`)
  - **Problem:** Casting `uint32_t delayMs > INT_MAX` to `int` passed a negative delay to Qt, leaking `m_activeTimersByToken` and retained Lua callback slots.
  - **Solution:** Rejected `delayMs > INT_MAX` with `GRIDLOCK_ERR_INVALID_ARG` before allocating or registering a timer token.
- [x] **`D-094` - Uncaught plugin C++ exceptions in `PluginVerifier::verifyBinary()`** (`src/core/plugins/PluginVerifier.cpp:196, 322, 374`)
  - **Problem:** Untrusted plugin entrypoints and allocating `noexcept` harness callbacks (`cbAlloc`/`cbFree`) ran without `try/catch (...)`, risking IDE termination.
  - **Solution:** Wrapped `cbAlloc`, `cbFree`, `rawInit`, `on_session_start`, `on_session_end`, and `shutdown` in `try/catch (...)` with deterministic `lib.unload()` cleanup.
- [x] **`D-113` - `rebindBufferAnchors()` resets marks & plugin diagnostics to stale positions and leaks old anchors** (`src/core/plugins/extras/MarksAndRegistersStore.cpp:135`, `PluginDiagnosticsStore.cpp:76`)
  - **Problem:** `bufferEngineRebound` fired after `boundEngine` was already swapped, leaking anchors on the outgoing engine and recreating them at stale creation coordinates.
  - **Solution:** Added `BufferExtensionStore::bufferEngineAboutToRebind(bufId)` emitted before swapping `boundEngine` so `MarksAndRegistersStore` and `PluginDiagnosticsStore` resolve live anchor coordinates and remove outgoing anchors cleanly before rebinding.

---

### Wave 2 - Batch 19 (Completed): Execution Control, Managers, LSP, Replace Engine & Process Entrypoint (`17` Items)

- [x] **`D-017` - `ExecutionControlDock` installs non-singleton raw pointers into `TimepointTracker::instance()`** (`src/ui/docks/ExecutionControlDock.cpp:517`)
  - **Problem:** Dependency-injected local registries/stores were permanently installed into the global `TimepointTracker` singleton without teardown, leaving dangling pointers after destruction.
  - **Solution:** Switched `TimepointTracker::m_registry` to `QPointer<EventPointRegistry>`, only wired `TimepointTracker::instance()` when using the global `EventPointRegistry::instance()`, and unbound local registries safely on destruction.
- [x] **`D-027` - Signal self-pipe teardown bypassed on six early returns in `main.cpp` & `errno` clobber** (`src/main.cpp:55, 253`)
  - **Problem:** Six early returns skipped `cleanupSignalPipe()`, leaking pipe FDs and leaving handlers armed; `handlePosixTerminationSignal()` did not save/restore `errno` around `::write()`.
  - **Solution:** Saved and restored `errno` inside `handlePosixTerminationSignal()` and wrapped `cleanupSignalPipe()` in a `QScopeGuard` immediately after `pipe2()` setup.
- [x] **`D-028` - `ClangdLspClient::ensureServerInitialized()` accumulates duplicate `aboutToQuit` connections** (`src/core/lsp/ClangdLspClient.cpp:312`)
  - **Problem:** Every restart or workspace switch attached another `QCoreApplication::aboutToQuit` lambda because `stopServerProcess()` never disconnected it.
  - **Solution:** Connected `QCoreApplication::aboutToQuit` once in `ClangdLspClient`'s constructor using `Qt::UniqueConnection` and removed the per-init duplicate connection.
- [x] **`D-029` - `WorkspaceGitBranchProbe` detaches `QProcess` without reaping on teardown & `errorOccurred` calls `deleteLater()` unconditionally** (`src/core/utils/WorkspaceGitBranchProbe.cpp:376, 392`)
  - **Problem:** Post-`app.exec()` destruction leaked detached `QProcess` instances and left children unreaped; non-terminal `errorOccurred` scheduled premature deletion.
  - **Solution:** Synchronously disconnected, killed, waited (`250 ms`), and deleted `m_dirtyProcess` when `QCoreApplication::closingDown()`, and guarded `deleteLater()` in `errorOccurred` on `proc->state() == QProcess::NotRunning`.
- [x] **`D-030` - `PosixMapOwner` violates Rule of Five & leaks `::mmap` if `std::make_shared` throws** (`src/services/editor/MappedFileLoader.cpp:29, 75`)
  - **Problem:** Implicit copy/move allowed double-`munmap`, and an allocation failure in `std::make_shared` after `::mmap` leaked the mapping.
  - **Solution:** Deleted copy/move constructors and assignment operators on `PosixMapOwner` and guarded the raw `::mmap` pointer with `QScopeGuard` across `std::make_shared` allocation.
- [x] **`D-056` - `TimepointTracker::pathsReferToSameSource()` matches distinct absolute paths by basename** (`src/core/execution_control/TimepointTracker.cpp:50`)
  - **Problem:** Two different files named `main.cpp` in separate directories falsely triggered each other's timepoints and auto-continue logic.
  - **Solution:** Restricted the basename fallback in `TimepointTracker::pathsReferToSameSource()` to when at least one path contains no directory separator.
- [x] **`D-075` - `EventPointRegistry` imports bypass removal signals, corrupt `BP-NNN` counters & emit before ID remapping** (`src/core/execution_control/EventPointSerializer.cpp:289, 338, 584`)
  - **Problem:** Direct `m_items` mutations skipped `eventPointSpecRemoved`, reset `m_nextSeqByType` to `1` despite imported codes, and emitted `eventPointAdded` before `remapImportedReferences()`.
  - **Solution:** Emitted `eventPointSpecRemoved`/`eventPointRemoved` for replaced items in JSON, TOML, and timepoint imports, advanced `m_nextSeqByType` past imported display-code numeric suffixes in `addEventPoint()`, and remapped staged merge-mode references before inserting and emitting signals.
- [x] **`D-076` - `ConfigManager::saveSourceSubstitutions()` silently wipes `.gridlock/workspace.toml` on parse error** (`src/core/managers/ConfigManager.cpp:173`)
  - **Problem:** Catching a parse error reset `tbl` to empty and overwrote `workspace.toml` without backup, destroying breakpoints, watches, and event points.
  - **Solution:** Routed `saveSourceSubstitutions()` through `detail::loadTomlForUpdate()` and `detail::writeTomlAtomically()` so malformed TOML is backed up to `.bak` and never overwritten.
- [x] **`D-077` - `main.cpp` discards `QProcess::waitForFinished()` return value when compiling `--test-mode` sources** (`src/main.cpp:383`)
  - **Problem:** `FailedToStart` or a 15s timeout left `exitCode() == 0`, bypassing the error check and launching debugging against a missing/stale binary.
  - **Solution:** Checked `!proc.waitForFinished(15000)`, killed and reaped the timed-out compiler process, and returned `1`.
- [x] **`D-083` - `ClangdLspClient::analyzeSourceDiagnostics()` & `requestHoverInfo()` skip `clangd` while `QProcess::Starting`** (`src/core/lsp/ClangdLspNavigation.cpp:361, 418`)
  - **Problem:** Cold-start calls checked `state() == Running` immediately after async `start()`, silently falling back to regex/plain-line stubs.
  - **Solution:** Waited within the `QDeadlineTimer` budget when `QProcess::Starting` and called `flushPendingOutbound()` before polling diagnostics or reading hover responses.
- [x] **`D-091` - `WorkspaceReplaceEngine::apply()` swallows read errors & overflows signed `int` in `expandReplacement()`/bounds** (`src/core/utils/WorkspaceReplaceEngine.cpp:198, 354, 363`)
  - **Problem:** Failed `inspectAndRead()` silently continued with `out.valid = true`, long `$9999999999` digit runs overflowed `int`, and `startOffset + length` could overflow signed `int`.
  - **Solution:** Returned `out.valid = false` with an error message on `inspectAndRead()` failures, capped capture-group digit accumulation at `match.lastCapturedIndex()`, and replaced `startOffset + length > text.size()` with overflow-safe subtraction checks.
- [x] **`D-107` - `ActionPipeline::processHit()` double-increments tracepoint `hitCount` & duplicates `HitHistoryStore` records** (`src/core/execution_control/ActionPipeline.cpp:208, 345`)
  - **Problem:** Calling `BreakpointManager::recordTraceTelemetry()` incremented `hitCount` a second time and appended a duplicate history record; `res.historyRecord` was also copied before `sequence` was assigned.
  - **Solution:** Added `syncExecutionControl = false` when `ActionPipeline::processHit()` logs trace telemetry via `BreakpointManager`, and assigned `res.historyRecord.sequence` from `m_history.append(...)`.
- [x] **`D-108` - `ThemeManager::applyThemeAndFonts()` ignores workspace themes & overwrites `.gridlock/workspace.toml`** (`src/core/managers/ThemeManager.cpp:299`)
  - **Problem:** Font-only reloads read `debugger.conf`'s stale theme and persisted it back to `workspace.toml`, reverting workspace-scoped themes.
  - **Solution:** Resolved the active theme from `ConfigManager::instance().themeName()` (falling back to `m_activeThemeId`) and called `applyTheme(resolvedTheme, /*persist=*/false)`.
- [x] **`D-112` - `ClangdLspClient::handleUnexpectedServerCrash()` emits before updating crash/circuit-breaker state** (`src/core/lsp/ClangdLspClient.cpp:102`)
  - **Problem:** Slots read stale pre-crash counters, and re-entrant `restart()`/`start()` calls were overwritten when control returned to lines `105-116`.
  - **Solution:** Committed all crash-window, circuit-breaker, and restart-timer updates before emitting `serverExitedUnexpectedly` and `serverStatusWarning`.
- [x] **`D-117` - `TimepointTracker::recordStartHit()`/`recordEndHit()` hold `m_states` reference across signal emissions** (`src/core/execution_control/TimepointTracker.cpp:99, 168`)
  - **Problem:** Re-entrant `resetStats()`/`resetAll()` inside signal slots invalidated `auto& st = m_states[eventPointId]`.
  - **Solution:** Scoped all `m_states` mutations ahead of `incrementHitCount()`, `HitHistoryStore::append()`, and signal emissions, buffering log entries and history records locally.
- [x] **`D-119` - `TreeSitterService::detach()` leaves stale `m_lastAppliedRevision` & unused `ParseJob::deltas`** (`src/services/editor/TreeSitterService.cpp:307, 393`)
  - **Problem:** Re-attaching a new buffer with matching initial revision falsely satisfied `last_applied_revision() == revision()` before parsing, and `ParseJob::deltas` accumulated unread.
  - **Solution:** Reset `m_lastAppliedRevision` to `UINT64_MAX` and cleared applied/sparse span caches in `detach()`, and removed the unused `ParseJob::deltas` field.
- [x] **`D-120` - `ConfigManager::saveHpcSettings()` iterates `m_slurmMenuVisibilityListeners` directly across callbacks** (`src/core/managers/ConfigManager.cpp:242`)
  - **Problem:** Live vector iteration across callbacks risked iterator invalidation on listener registration or re-entrancy.
  - **Solution:** Pruned null `QPointer` guards and iterated a local snapshot copy of `m_slurmMenuVisibilityListeners`.

---

### Wave 2 - Batch 20 (Completed): MainWindow, Docks, Menus, Build Cancellation & Breakpoint Sync (`15` Items)

- [x] **`D-014` - Stack-allocated parented `QMenu` passed to modal `exec()` in `BreakpointsDockWidget`** (`src/ui/docks/BreakpointsDockWidget.cpp:176`)
  - **Problem:** Destroying the dock during `menu.exec()` called `delete` on stack memory followed by stack unwinding double-destruction.
  - **Solution:** Switched `onContextMenu()` to a heap-allocated `QPointer<QMenu>` with `QPointer<BreakpointsDockWidget> self`, deleting via `deleteLater()` only if still alive after `exec()`.
- [x] **`D-015` - Stack-allocated parented `QMenu::exec()` in `MainWindow` tab-bar & dock-header menus** (`src/ui/mainwindow/MainWindowDockHeaders.cpp:325`, `MainWindowDocks.cpp:418`)
  - **Problem:** Stack-allocated parented `QMenu` objects captured raw `QDockWidget*` pointers across nested `exec()` loops.
  - **Solution:** Switched both tab-bar and dock-header context menus to heap-allocated `QPointer<QMenu>` with `QPointer` guards on `MainWindow`, `QTabBar`, and `QDockWidget` across `exec()` and deferred cleanup via `deleteLater()`.
- [x] **`D-016` - Unconditional `delete menu;` after `menu->exec()` on parented `QMenu*`** (`src/ui/views/disassembly/DisassemblyDecompiler.cpp:384`, `SourceCodeViewInteraction.cpp:241, 508`, `MemView.cpp:163`)
  - **Problem:** Destroying the owning view during `menu->exec()` freed the child menu, causing a double-free on `delete menu;`.
  - **Solution:** Guarded both `this` and `menu` with `QPointer` across `exec()` in all four menu call sites, returning early if destroyed and cleaning up via `deleteLater()`.
- [x] **`D-018` - `BuildDiagnosticsDockWidget::cancelBuild()` posts immediate `deleteLater()` after async `kill()`** (`src/ui/docks/BuildDiagnosticsDockWidget.cpp:388`)
  - **Problem:** Deleting a `QProcess` before `SIGCHLD` arrived blocked the GUI thread up to 30s and orphaned the child from `~BuildDiagnosticsDockWidget()`.
  - **Solution:** Connected `QProcess::finished`/`errorOccurred` to guarded `deleteLater()` on cancel, emitted `buildFinished(false, -1, QStringLiteral("Build cancelled"))`, and reaped all remaining child `QProcess*` instances in `~BuildDiagnosticsDockWidget()`.
- [x] **`D-019` - `MainWindow::ensureTargetBinaryCompiled()` stalls on cancel/close & callers lack survival guards** (`src/ui/mainwindow/MainWindowBuild.cpp:392`)
  - **Problem:** `cancelBuild()` never emitted `buildFinished`, stalling the nested `QEventLoop` for 15s (or forever on `closeEvent()`), and callers dereferenced `this` after `exec()` returned.
  - **Solution:** Tracked the active compile loop via `QPointer<QEventLoop> m_activeCompileLoop` quit in `closeEvent()`, connected `cancelBuild()`'s `buildFinished(false, ...)` to exit immediately, and guarded `ensureTargetBinaryCompiled()` and its launch/toolbar/execution callers with `QPointer<MainWindow>` + `m_isClosing`/`m_isShuttingDown` checks.
- [x] **`D-020` - `setCoordinator()` & `shutdownActiveSessionSync()` omit `m_executionControlDock` and `m_collectiveAnalyzer`** (`src/ui/mainwindow/MainWindowLifecycle.cpp:234`, `MainWindowCohesion.cpp:492`)
  - **Problem:** Engine switches (`gdb` <-> `lldb-dap`) left `m_executionControlDock` unbound, and teardown left `m_collectiveAnalyzer` connected.
  - **Solution:** Disconnected and rebound `m_executionControlDock` in `setCoordinator()` and disconnected/cleared both `m_executionControlDock` and `m_collectiveAnalyzer` (plus `PluginHostBridge::setCollectiveAnalyzer(nullptr)`) in `shutdownActiveSessionSync()`.
- [x] **`D-064` - `MainWindow::onRankStateChanged()` checks raw `state.isStopped()` instead of `effectiveState.isStopped()`** (`src/ui/mainwindow/MainWindowExecution.cpp:585`)
  - **Problem:** Ranks stopped inside sourceless `MPI_Finalize` forcibly switched `SourceOnly` to `AsmCfgOnly` despite being promoted to `Finalizing` with a user-source anchor.
  - **Solution:** Branched on `effectiveState.isStopped() || effectiveState.isFinalizing()`, skipped `handleStoppedFrameViewMode()` for `Finalizing` ranks, and routed them to their resolved `userAnchorFile`/`userAnchorLine`.
- [x] **`D-079` - Breakpoint persistence target-key mismatch, closed-file removal & missing dock refresh** (`src/ui/mainwindow/MainWindowDockHeaders.cpp:395`, `MainWindowWorkspace.cpp:132`)
  - **Problem:** Dock saves passed `activeTargetBinaryPath()` while loads/gutter saves passed `QString()`, closed-file removals skipped coordinator/meta/config cleanup, and gutter toggles did not refresh `BreakpointsDockWidget`.
  - **Solution:** Unified dock/gutter persistence onto the workspace-canonical default key (`QString()`), normalized closed-file removal across `m_persistentBreakpoints`/`m_breakpointRankMeta`/`EventPointRegistry`/`m_coordinator`/config, and called `refreshBreakpointsDock()` on gutter breakpoint toggles.
- [x] **`D-080` - `FindInFilesDockWidget::executeReplace()` drops `filesModified` on partial failure & mixes requests** (`src/ui/docks/FindInFilesDockWidget.cpp:300`)
  - **Problem:** Partial replace failures returned before emitting `filesModified(applied.modifiedFiles)`, leaving already-written open tabs out of sync with disk.
  - **Solution:** Emitted `filesModified(applied.modifiedFiles)` whenever `!applied.modifiedFiles.isEmpty()` even when `!applied.valid`, and cleared `m_lastPreview` with action-state refresh when starting a new search.
- [x] **`D-092` - Predictable `/tmp/<name>_demo` path & untracked compile `QProcess` in `onTutorialLaunchRequested()`** (`src/ui/mainwindow/MainWindowNavigation.cpp:523`)
  - **Problem:** Compiled and executed tutorial binaries in shared `/tmp` (CWE-377) and did not cancel the compile `QProcess` on window close.
  - **Solution:** Routed tutorial output paths through `ensureWritableTutorialBinaryPath()`, tracked the compiler process in `QPointer<QProcess> m_tutorialCompileProcess`, and killed/reaped it in `closeEvent()`.
- [x] **`D-097` - `ExecutionControlDock` Scope tab deadlock prevents switching `AllRanks` to rank/thread scope** (`src/ui/docks/ExecutionControlDockPages.cpp:524`)
  - **Problem:** Changing the scope combo committed immediately while the spec input was empty (snapping back to `AllRanks`), while typing into the spec input first committed while the combo was `AllRanks` (wiping the input).
  - **Solution:** Disabled `m_scopeSpecEdit` while `"All ranks"` is selected and skipped `commitDetailEditsToRegistry()` when switching away from `"All ranks"` with an empty spec, setting a context-appropriate placeholder and focusing the input instead.
- [x] **`D-109` - Session & snapshot restore suppresses `focusedRankChanged` & leaves stale gutter breakpoints** (`src/ui/mainwindow/MainWindowNavigation.cpp:411, 589, 625`)
  - **Problem:** Pre-assigning `m_focusedRank` suppressed `focusedRankChanged`, open tabs outside the restored session retained old breakpoints, `m_breakpointRankMeta` was not reset, and snapshots hardcoded `bp.enabled = true`.
  - **Solution:** Restored focused rank directly via `setFocusedRank()`, cleared and repopulated all open tabs and `m_breakpointRankMeta` + called `refreshBreakpointsDock()`, and serialized/restored full `BreakpointRankMeta` fields in named session snapshots.
- [x] **`D-110` - `ExecutionControlDock::resizeEvent()` writes `QSettings` INI synchronously on every resize tick** (`src/ui/docks/ExecutionControlDockMenus.cpp:53`)
  - **Problem:** Dragging the floating dock edge performed synchronous INI disk I/O on the GUI thread on every pixel of movement.
  - **Solution:** Debounced floating popup size persistence behind a 300 ms single-shot `QTimer` with a final flush in `hideEvent()` and `~ExecutionControlDock()`.
- [x] **`D-115` - `ExecutionControlDock` discards `signalDispositionsReady` payload & never updates `m_signalTable`** (`src/ui/docks/ExecutionControlDock.cpp:470`)
  - **Problem:** Live backend signal dispositions were ignored while every emission needlessly triggered `/proc/<pid>` checkpoint scans and unrelated table rebuilds.
  - **Solution:** Added `ExecutionControlDock::applySignalDispositions()` updating `m_signalTable` Stop/Print/Pass checkboxes directly under `QSignalBlocker`.
- [x] **`D-118` - `BuildDiagnosticsDockWidget` drops `m_pluginDiagnostics` from `diagnosticsUpdated` & desyncs badges** (`src/ui/docks/BuildDiagnosticsDockWidget.cpp:291, 325, 414, 433`)
  - **Problem:** Build output/clear paths emitted `m_allDiagnostics` or `{}` instead of `this->diagnostics()`, stripping plugin squiggles from editors while badge counts still included plugin diagnostics.
  - **Solution:** Emitted `diagnosticsUpdated(this->diagnostics())` across all build output, finish, status, and clear paths, and called `applyFilter()` in `clearDiagnostics()` to keep `m_table` aligned with `m_pluginDiagnostics`.

---

### Wave 2 - Batch 21 (Completed): Views, Widgets, Dialogs, Pointer Graph & Performance Polish (`32` Items)

- [x] **`D-009` - Use-after-free of `FileIconProvider` during `ProjectExplorerWidget` teardown & `reloadStyle()`** (`src/ui/widgets/explorer/ProjectExplorerWidget.cpp:257`, `ProjectExplorerActions.cpp:436`)
  - **Problem:** `m_iconProvider` was deleted while `m_fileSystemModel` and its background `QFileInfoGatherer` thread still held a non-owning pointer to it.
  - **Solution:** Detached and explicitly deleted `m_fileSystemModel` before destroying `m_iconProvider` in `~ProjectExplorerWidget()`, and reused the existing persistent `m_iconProvider` across `reloadStyle()` via `clearIconCache()`.
- [x] **`D-021` - Use-after-free & iterator invalidation in `PointerGraphDialog::expandAllPointersOneHop()`** (`src/ui/dialogs/graph/PointerGraphEvaluator.cpp:524`)
  - **Problem:** Iterated raw `PointerGraphNodeItem*` pointers and `node->fields()` references while `expandNodeField()` could prune/delete nodes or reallocate `m_fields`.
  - **Solution:** Snapshotted `QPointer<PointerGraphNodeItem>` handles and copied `node->fields()` by value before calling `expandNodeField()`.
- [x] **`D-022` - Synchronous self-deletion of `PointerGraphNodeItem` inside `mousePressEvent`/`contextMenuEvent`** (`src/ui/dialogs/graph/PointerGraphNodeItem.cpp:515, 616`)
  - **Problem:** Clicking the unpin `x` button or "Unpin Root" synchronously called `delete this` while `m_cb.onUnpinRoot` and the Qt event handler were still on the stack.
  - **Solution:** Deferred both `onUnpinRoot` invocations via `QTimer::singleShot(0, ...)` with a `QPointer<PointerGraphNodeItem>` guard so the event handler unwinds before deletion.
- [x] **`D-023` - Use-after-free of raw `QProcess*` across modal `QMessageBox` in `ArrayPlotDialog::openInGnuplot()`** (`src/ui/dialogs/plotter/ArrayPlotExport.cpp:480`)
  - **Problem:** `QProcess::finished` called `proc->deleteLater()` inside `errorOccurred`'s modal `QMessageBox` loop, freeing `proc` before `errorOccurred` resumed and called `proc->deleteLater()` again.
  - **Solution:** Captured `QPointer<QProcess> safeProc` in both `finished` and `errorOccurred` lambdas and guarded every `deleteLater()` call.
- [x] **`D-024` - `CommandPaletteDialog` stores raw `MainWindow*` in Theme, File-index & Text-search closures** (`src/ui/dialogs/search/CommandPaletteDialog.cpp:267, 554, 773`)
  - **Problem:** `m_boundMainWindow` and three closure paths captured raw `MainWindow*` without `QPointer`.
  - **Solution:** Converted `m_boundMainWindow` to `QPointer<MainWindow>` and captured `QPointer<MainWindow> safeMw` across Theme, File-index, and Text-search lambdas.
- [x] **`D-026` - Unhandled `FailedToStart` in `HpcConsoleWidget::ensurePackagesLoaded()` & uncancelled search on Clear** (`src/ui/widgets/console/HpcConsoleWidget.cpp:229, 370`)
  - **Problem:** `FailedToStart` never fired `finished`, leaving the loading placeholder stuck and `proc` uncleaned; Clear did not stop an in-flight `m_searchProcess`.
  - **Solution:** Connected `QProcess::errorOccurred` in `ensurePackagesLoaded()` to clear the placeholder and clean up `proc` on `FailedToStart`, and disconnected/terminated `m_searchProcess` on Clear.
- [x] **`D-043` - `RegisterView::normalizeRegValue()` & `setRegisterValue()` truncate GDB SIMD structs at first space** (`src/ui/views/memory/RegisterView.cpp:67, 319`)
  - **Problem:** Space truncation collapsed GDB SIMD structs (`{v4_int32 = ...}`) to identical prefixes, hiding SIMD diffs without MI `changed-registers` and breaking flat-table edits.
  - **Solution:** Detected SIMD register modifications from parsed raw vector bytes (`prevIt.value() != nextBytes`), preserved braced strings in `normalizeRegValue()`, and disabled `Qt::ItemIsEditable` on compound braced vector cells.
- [x] **`D-044` - `ProjectWizard` non-empty target directory opt-in checkbox can never become visible** (`src/ui/dialogs/project/ProjectWizard.cpp:405`)
  - **Problem:** `QDir::entryList(QDir::NoDotAndDotDot)` without `QDir::AllEntries` always returned empty in Qt 6, keeping `m_allowNonEmptyCheck` permanently hidden.
  - **Solution:** Passed `QDir::AllEntries | QDir::NoDotAndDotDot` to `entryList()`.
- [x] **`D-045` - `MpiEventKind` combo-box entries mapped to wrong enum values in `EventPointEditorDialog`** (`src/ui/dialogs/debugger/EventPointEditorDialog.cpp:321`)
  - **Problem:** Casting raw `currentIndex()` misclassified MPI event kinds and omitted `FinalizeReached`.
  - **Solution:** Populated `m_mpiKindCombo` with explicit `MpiEventKind` values in `itemData` (including `FinalizeReached`) and read `currentData().toInt()` in `buildSpec()`.
- [x] **`D-050` - `ConditionalBreakpointDialog::applyCompletionItem()` corrupts expressions containing an earlier `.`/`->`/`::`** (`src/ui/dialogs/debugger/ConditionalBreakpointDialog.cpp:435`)
  - **Problem:** Anchoring at the last member operator anywhere in the line overwrote everything after it (`data[i].x > 0 && ran` -> `data[i].rank`).
  - **Solution:** Walked backwards over trailing `[A-Za-z0-9_]` identifier characters to compute `replaceStart`, preserving earlier clauses across operators.
- [x] **`D-051` - `ProjectSettingsDialog` & `ProgrammerCalculatorDialog` bypass `ConfigManager::debuggerSettingsPath()`** (`src/ui/dialogs/project/ProjectSettingsDialog.cpp:272, 477`, `ProgrammerCalculatorDialog.cpp:59`)
  - **Problem:** Two-argument `QSettings("gridlock", "debugger")` ignored `--config-dir` and `GRIDLOCK_TEST_CONFIG_DIR` overrides.
  - **Solution:** Routed both dialogs through `QSettings(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat)` with `sync()`.
- [x] **`D-052` - `UiShowcaseDialog` Close button triggers both `accept()` and `reject()`** (`src/ui/dialogs/project/UiShowcaseDialog.cpp:102`)
  - **Problem:** Connecting both `rejected -> reject` and `clicked -> accept` emitted both signals on one Close click.
  - **Solution:** Removed the redundant `QDialogButtonBox::clicked -> QDialog::accept` connection.
- [x] **`D-053` - Premature offline fallback in `GdbConsoleWidget::triggerTabCompletion()` discards live GDB completions** (`src/ui/widgets/console/GdbConsoleWidget.cpp:605`)
  - **Problem:** Synchronous offline completion rewrote `m_commandEdit` before async GDB completions arrived, causing live replies to be dropped.
  - **Solution:** Deferred offline completion fallback behind a 120 ms single-shot `QTimer` cancelled when `onConsoleCompletionsReady()` arrives (falling back immediately only when no live listener is connected).
- [x] **`D-065` - Row-index mismatch between `MpiDiagnosticsWidget::onDeadlockDetected()` & `updateLiveRankRow()`** (`src/ui/widgets/mpi/MpiDiagnosticsWidget.cpp:664`)
  - **Problem:** `updateLiveRankRow()` indexed by `rankId` while `onDeadlockDetected()` appended at `rowCount()` without checking `rankId < 0`.
  - **Solution:** Guarded `info.rankId >= 0` in `onDeadlockDetected()` and enforced consistent `targetRow == info.rankId` table population matching `updateLiveRankRow()`.
- [x] **`D-067` - `ProjectExplorerWidget` `F2` rename shortcut uses window-wide `Qt::WindowShortcut`** (`src/ui/widgets/explorer/ProjectExplorerWidget.cpp:231`)
  - **Problem:** Pressing `F2` from any focused editor or console opened the file-rename dialog for the explorer tree.
  - **Solution:** Set `Qt::WidgetWithChildrenShortcut` on `renameShortcut`.
- [x] **`D-068` - `InlineFindBar::replaceCurrent()` strips line terminators in large-file (`>512 KB`) regex context** (`src/ui/widgets/explorer/InlineFindBarSearch.cpp:225`)
  - **Problem:** Using `content_end_byte` instead of `end_byte` broke CRLF and `(?=\n)` capture expansion in large files.
  - **Solution:** Used `eng.line_range(eLn).end_byte` for `ctxEnd` so line terminators are preserved in regex replacement context.
- [x] **`D-070` - `MemView::formatHexDumpHtml()` decodes shifted bytes when `m_typedOverlayBaseAddress < startAddress`** (`src/ui/views/memory/MemViewRender.cpp:207`)
  - **Problem:** Falling back to `relBase = 0` read shifted buffer bytes when the memory dump started past the struct base address.
  - **Solution:** Computed the relative field offset directly from `fStart - startAddress` when `startAddress > m_typedOverlayBaseAddress` and displayed `<out of range>` when `fStart < startAddress`.
- [x] **`D-071` - Out-of-bounds `RankRange`/`RankList` silently expands to `{-1}` (all ranks)** (`src/ui/dialogs/debugger/EventPointEditorDialogSync.cpp:41`)
  - **Problem:** An explicit rank range/list outside `[0, procCount - 1]` fell back to `{-1}`, installing breakpoints on every rank instead of none.
  - **Solution:** Returned an empty `QVector<int>{}` from `EventPointEditorDialog::expandRankTargets()` whenever an explicit rank filter matches zero active ranks, reserving `{-1}` strictly for `AllRanks`.
- [x] **`D-081` - `Fork`/`Exec` catchpoints enabled in dialog but silently dropped during coordinator sync** (`src/ui/dialogs/debugger/EventPointEditorDialogSync.cpp:257`)
  - **Problem:** `BackendCapabilities` enabled `forkExecCatchpoints` and registered them in `EventPointRegistry`, but `syncSpecToCoordinator()` dropped them with only a warning.
  - **Solution:** Added `CatchpointSpec::Kind::Fork` and `CatchpointSpec::Kind::Exec` across `IBackendCoordinator`, `GdbRankCommands` (`catch fork`/`catch exec`), `EventPointEditorDialogSync`, and `SignalCatchpointDialog`.
- [x] **`D-084` - Missing `rankId < 0` check in `DifferentialGrid::updateVariableDisplay()` corrupts row 0 or leaks items** (`src/ui/widgets/mpi/DifferentialGrid.cpp:378`)
  - **Problem:** `rankId == -1` overwrote the inline `"Add Watch ->"` row, and `rankId < -1` leaked `new QTableWidgetItem`.
  - **Solution:** Guarded both `updateVariableDisplay()` and `setVariableData()` with `if (rankId < 0) return;`.
- [x] **`D-085` - Path validation bypass in `ProjectExplorerWidget::createNewFolder()` & symlink breakage in `createNewFile()`** (`src/ui/widgets/explorer/ProjectExplorerActions.cpp:510`)
  - **Problem:** `createNewFolder()` accepted absolute paths, while `createNewFile()` rejected valid files inside symlinked workspaces.
  - **Solution:** Rejected absolute paths and `".."` path segments in both `createNewFile()` and `createNewFolder()`, built paths from `QDir(canonBase)`, and verified canonicalized parent/target containment inside `canonBase`.
- [x] **`D-086` - Signed integer overflow UB in `parseArraySliceExpression()` for inclusive `..` ranges** (`src/ui/dialogs/plotter/ArrayPlotCanvas.cpp:75`)
  - **Problem:** Unchecked `toInt()` and 32-bit `(end - start) / stride + 1` overflowed on `0..2147483647`.
  - **Solution:** Validated slice integers with `toInt(&ok)` and computed `spec.count` in `qint64` clamped to `INT_MAX`.
- [x] **`D-090` - CLI option injection in `HpcConsoleWidget` package manager search commands** (`src/ui/widgets/console/HpcConsoleWidget.cpp:77, 305`)
  - **Problem:** Queries beginning with `-` were passed directly as CLI flags to `dnf`/`pacman`/`apt-cache`/`zypper`/`spack`.
  - **Solution:** Rejected leading `-` and control characters via `isSafePackageSearchQuery()` and inserted `"--"` before the search query across all supported package manager commands.
- [x] **`D-095` - `PluginSettingsPage::triggerRestartNow()` quits even if `QProcess::startDetached()` fails** (`src/ui/dialogs/preferences/PluginSettingsPage.cpp:793`)
  - **Problem:** Unconditionally closed the dialog and exited GridLock without checking if relaunch succeeded.
  - **Solution:** Verified `!appPath.isEmpty() && QProcess::startDetached(appPath, args)` before closing and quitting, displaying an error banner when relaunch fails.
- [x] **`D-098` - `EditorViewport::refresh_sticky_headers()` re-materializes and double-scans entire file per scrolled line** (`src/ui/editor/EditorViewport.cpp:509`)
  - **Problem:** Keying cache on `first_visible_line()` re-ran full-file `StickyScopeResolver::extract_scopes()` on every vertical scroll line.
  - **Solution:** Cached extracted `std::vector<StickyScopeRange>` keyed on `m_buffer->revision()` and added `StickyScopeResolver::resolve_from_scopes()` to filter cached ranges on scroll.
- [x] **`D-101` - `SourceCodeView::setBreakpointOptions()` overwrites `suspendScope = "None"` back to `"All"`/`"Rank"`** (`src/ui/views/editor/SourceCodeViewGutter.cpp:378`, `SourceCodeViewInteraction.cpp:303`)
  - **Problem:** Saving a logpoint or non-suspending breakpoint immediately clobbered `suspendScope`, unchecking `temporary` was ignored, and `setTemporaryBreakpoint()` re-enabled disabled breakpoints.
  - **Solution:** Preserved existing `suspendScope` (defaulting logpoints to `"None"`) and `enabled` state in `setBreakpointOptions()` and `setTemporaryBreakpoint()`, and added `setBreakpointTemporary()` so unchecking `temporary` propagates cleanly.
- [x] **`D-103` - Missing re-entrancy guard in `InlineFindBar::replaceAll()` causes `O(M*N)` full-document re-scans** (`src/ui/widgets/explorer/InlineFindBarSearch.cpp:293`)
  - **Problem:** Each `replace_range()` emitted `textChanged()`, triggering a full-document copy and re-scan on every single replacement.
  - **Solution:** Wrapped `replaceCurrent()` and `replaceAll()` edits in a `QScopedValueRollback<bool>` guard (`m_replacingInProgress`) so `recomputeMatches()` runs once after the batch.
- [x] **`D-104` - Stale catchpoints retained in `SignalCatchpointDialog` across coordinator switches** (`src/ui/dialogs/debugger/SignalCatchpointDialog.cpp:267`)
  - **Problem:** Switching to `nullptr`, `DapCoordinator`, or an empty `GdbRankCoordinator` left old catchpoints and `gdbId`s displayed.
  - **Solution:** Unconditionally cleared `m_catchpoints` via `onCatchpointsUpdated({})` on every coordinator switch (including `nullptr` after `QPointer` auto-nulling).
- [x] **`D-105` - Changing Z-slice in `ArrayPlotDialog` fails to repaint the 2D Heatmap canvas** (`src/ui/dialogs/plotter/ArrayPlotDialog.cpp:293, 523`)
  - **Problem:** `m_zSliceSpin`, `m_depthSpin`, and `setZSlice()` updated `m_tensorModel` without calling `m_canvas->update()`.
  - **Solution:** Added `if (m_canvas) m_canvas->update();` to `m_depthSpin`, `m_zSliceSpin`, and `setZSlice()`.
- [x] **`D-106` - `PluginSettingsPage::triggerHotReloadNow()` immediately clobbers its active-callback warning banner** (`src/ui/dialogs/preferences/PluginSettingsPage.cpp:554`)
  - **Problem:** Calling `setRestartBannerVisible(true)` and `refreshTable()` overwrote the `rc < 0` active-callback warning with the generic Hot-Reload prompt.
  - **Solution:** Stored custom warning text in `m_customRestartWarning` preserved across `setRestartBannerVisible(true)` and `refreshTable()` until dismissed or reloaded.
- [x] **`D-111` - Stale checkpoints retained in `CheckpointDialog` after coordinator destruction or non-GDB rank switches** (`src/ui/dialogs/debugger/CheckpointDialog.cpp:318`)
  - **Problem:** Auto-nulled `QPointer m_coordinator` short-circuited `setCoordinator(nullptr)`, and `setFocusedRank()` skipped clearing for non-GDB/null coordinators.
  - **Solution:** Cleared `m_checkpoints` and rebuilt the checkpoint table unconditionally when `coordinator == nullptr` or when switching ranks without a `GdbRankCoordinator`.
- [x] **`D-116` - Non-deterministic `QHash` tie-breaking in `DifferentialGrid` consensus calculation** (`src/ui/widgets/mpi/DifferentialGrid.cpp:448`)
  - **Problem:** Scanning `QHash<QString, int> valueCounts` with no tie-breaker disagreed with `updateColumnHighlights()` on equal-count splits.
  - **Solution:** Applied a deterministic tie-breaker preferring `rank0Str` (and lexicographically smaller value otherwise) consistently across both `updateVariableDisplay()` and `updateColumnHighlights()`.

---

### Wave 2 - Human-Verification Investigation Targets (`I-001` - `I-006`)

- [x] **`I-001` - Dual `changes` + `documentChanges` in `ClangdLspClient::renameSymbol()`** (`src/core/lsp/ClangdLspNavigation.cpp:671`)
  - **Problem:** Appending edits from both keys duplicated replacements when an LSP server emitted both in one `WorkspaceEdit`.
  - **Solution:** Extracted `ClangdLspClient::applyWorkspaceEditJson()` preferring `documentChanges` over `changes` per LSP 3.17 and added a dual-key regression test.
- [x] **`I-002` - Hash-randomized ordering in `MpiCollectiveAnalyzer::rankStates()` & `OmpdInspector`** (`src/core/hpc/analysis/MpiCollectiveAnalyzer.cpp:460`, `OmpdInspector.cpp:490`)
  - **Problem:** Both iterated `QHash` without sorting despite documented rank-ID ordering.
  - **Solution:** Sorted `MpiCollectiveAnalyzer::rankStates()` by ascending `rank` and `OmpdInspector::buildFallbackSnapshot()` teams by ascending `teamId` before assigning `regionId`.
- [x] **`I-003` - `CheckpointManager` ascending-ID correlation with manual checkpoints** (`src/core/execution_control/CheckpointManager.cpp:58`)
  - **Problem:** Mixing manual `CheckpointDialog` checkpoints with `ActionPipeline` checkpoints on the same rank could evict a manual checkpoint.
  - **Solution:** Matched backend `ProcessCheckpoint` entries by note tag against unassigned event-triggered records and pending eviction notes first, restricting positional fallback to unnamed checkpoints so manual user checkpoints are never stolen or evicted.
- [x] **`I-004` - Stale optional fields in `HpcIntegrationSettingsPage::parseDirectivesIntoFields()`** (`src/ui/dialogs/preferences/SlurmBatchParser.cpp:151`)
  - **Problem:** Loading a second `.sbatch` script that omitted GPU/account/QOS/module directives left prior form values populated.
  - **Solution:** Reset optional GPU, account, constraint, modules, QOS, and mail-user controls to defaults before parsing a newly loaded `.sbatch` script.
- [x] **`I-005` - Monotonic `QTabBar::minimumWidth` ratchet in `TerminalSessionContainer::syncTabBarGeometry()`** (`src/ui/docks/TerminalSessionContainer.cpp:438`)
  - **Problem:** Raising `minimumWidth` on widen blocked horizontal shrinking of the dock or main window afterward.
  - **Solution:** Set `bar->setMinimumWidth(0)` and bounded `bar->setMaximumWidth(targetW)` in `syncTabBarGeometry()` so the terminal tab bar never prevents horizontal shrinking.
- [x] **`I-006` - Raw `EventPointRegistry*` member in `EventPointEditorDialog`** (`src/ui/dialogs/debugger/EventPointEditorDialog.hpp:137`)
  - **Problem:** `m_registry` was a raw `QObject*` while `m_coordinator` used `QPointer`, risking UAF for non-modal callers passing transient registries.
  - **Solution:** Converted `EventPointEditorDialog::m_registry` to `QPointer<EventPointRegistry>`.

</details>

---

<details open>
<summary><strong>Wave 3: CodeChecker CTU Static Analysis Remediation (18 / 18 Production High Findings Completed - 0 Critical)</strong></summary>

### CodeChecker (`clangsa` + `clang-tidy`, `sensitive`, `--ctu`) Production High-Severity Findings (Completed)

- [x] **Null viewport pointer guards in `SourceCodeView` cursor and scroll helpers** (`src/ui/views/editor/SourceCodeView.cpp:420-452`)
  - **Problem:** `cursorRect()` and `centerCursor()` checked `m_editorViewport` on one line and immediately dereferenced `m_editorViewport` (and `viewport()`/`verticalScrollBar()`) unconditionally on the next lines; `lineCursorRect()` and `ensureCursorVisible()` also dereferenced `m_editorViewport` without a null check.
  - **Solution:** Returned early with safe fallback values (`QRect{}` / no-op) whenever `m_editorViewport`, `viewport()`, or `verticalScrollBar()` is null.
- [x] **Null `sidebar` guard in Plugin Playground reload and file-load callbacks** (`src/ui/mainwindow/MainWindowPluginSurfaces.cpp:656-676`)
  - **Problem:** The reload callback tested `if (sidebar && ...)` first and then called `sidebar->appendLog(...)` without a null check when no Playground tab was open (and similarly in `loadExternalFileRequested`).
  - **Solution:** Guarded both `sidebar->appendLog(...)` calls with `if (sidebar)`.
- [x] **Null `m_themeCombo` guard in `AppearanceSettingsPage::selectedTheme()` and `isDarkMode()`** (`src/ui/dialogs/preferences/AppearanceSettingsPage.cpp:215-224`)
  - **Problem:** `revertThemePreview()` guarded `m_themeCombo` before calling `isDarkMode()` -> `selectedTheme()`, which dereferenced `m_themeCombo->currentData()` unconditionally.
  - **Solution:** Guarded `m_themeCombo` in both `selectedTheme()` (falling back to `m_initialThemeId` / `"gridlock_slate"`) and `isDarkMode()` (falling back to `m_darkModeCheck ? m_darkModeCheck->isChecked() : true`).
- [x] **Null `QPointer<MainWindow>` guard in `MainWindowToolbar` Run action** (`src/ui/mainwindow/MainWindowToolbar.cpp:338-349`)
  - **Problem:** Constructing `QPointer<MainWindow> self(this)` and accessing member fields before checking `self` triggered a `clangsa` null-dereference path and risked member access if the window closed during nested build loops.
  - **Solution:** Checked `if (!self || self->m_isShuttingDown || self->m_isClosing) return;` immediately after constructing `self` and accessed all members through `self` before and after `ensureTargetBinaryCompiled()`.
- [x] **Pre-arithmetic operand widening across `ElfBinaryInspector`, `MemView`, `EventPointEditorDialogSync`, and `SourceCodeEditingHelpers`** (`src/core/binary/ElfBinaryInspector.cpp:400-447`, `src/ui/views/memory/MemView.cpp:427-429`, `src/ui/dialogs/debugger/EventPointEditorDialogSync.cpp:50-53`, `src/ui/views/editor/SourceCodeEditingHelpers.cpp:245`)
  - **Problem:** Twelve index/size calculations cast the result of narrower arithmetic (`i + 1`, `offset + i`, `hi - lo + 1`) to `qsizetype` or `size_t` after the operation rather than widening operands beforehand.
  - **Solution:** Used `qsizetype` loop indices directly in `ElfBinaryInspector` and `MemView::patchBytes()`, cast `hi` and `lo` to `qsizetype` before subtracting in `EventPointEditorDialog::expandRankTargets()`, and cast `i` to `size_t` before adding `1u` in `SourceCodeEditingHelpers`.
- [x] **Integer step counter in `drawWaveLine()`** (`src/ui/views/editor/SourceCodeViewOverlays.cpp:50-64`)
  - **Problem:** Iterating a floating-point `qreal x` loop induction variable with repeated `+= 2.5` additions risked accumulated rounding drift across long squiggles.
  - **Solution:** Computed the integer step count via `std::floor((x1 - x0) / kWaveStep)` and derived each `x` coordinate from `x0 + static_cast<qreal>(step) * kWaveStep`.

</details>

---

## Release Verification Gates (`v0.15.0`)

- [x] **File-Size Ceiling:** All `374` production C/C++ files under `src/`, `include/`, and `plugins/` remain strictly `< 800` lines (`0` violations; max `798` lines).
- [ ] **Headless Test Suite:** `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs` (`100%` pass, `0` compiler warnings after final Wave 2 batch).
- [ ] **Sanitizer Soak:** `./scripts/stress_soak.sh --mode all --ranks 8 --duration 3600` (`0` ASan/UBSan/TSan diagnostics, bounded `VmHWM`).
- [ ] **Visual & DPI Gate:** Regenerate `docs/screenshots/` via `./scripts/capture_ui.sh --docs` and verify `>= 4.5:1` contrast across all 8 themes.
