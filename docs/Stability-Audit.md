# GridLock Stability & Code Quality Audit (`v0.10.0`–`v0.14.1` → `v0.15` Plan)

**Audit Window:** `v0.10.0..v0.14.1` (`HEAD` on `master`)  
**Scope:** `337` production C++ files across `src/`, `plugins/`, and `include/` (`115,422` lines; excluding `external/` and `tests/`).  
**Totals:** `1,535` deterministic lint findings (`20` rule IDs) + `165` deep-analysis findings (`A1`–`A6`) + `10` human-verification items (`I-001`–`I-010`).

---

## 1. Executive Summary & Audit History

### 1.1 Prior Audit Baseline (`v0.10.0` – `v0.14.1` Resolved Work)
- **Archived `v0.10.0` Baseline:** `62 Completed | 1 Deferred` items archived in [`docs/audits/Stability-Audit-v0.10.0.md`](audits/Stability-Audit-v0.10.0.md).
- **`v0.14.1` Hardening & Modernization (`26 Completed | 4 Open`):**
  - **Completed (`26`):** `src/ui/` & `src/automation/` domain partitioning (`8296b16`), scoped `enum class` state/theme/perspective vocabularies (`80f16af`), `const`-correct accessors (`497d02f`), UTC ISO-8601 timestamps (`687b2d3`), `QHash` hot-path caches (`c4d5623`), C++23 `std::clamp`/structured bindings (`3d373fb`), `API-5` getter alignment (`2c91936`), `13/14` `qt-ui-design` WCAG 2.2 & DPI fixes, `DEBUG` Source+Assembly split, floating plugin popup chrome, GDB/MI async token stripping, 2D canvas input/timer lifecycle, x86/ARMv8 assembly highlighting, and `63/63` headless Meson test suites.
  - **Carried Forward (`4` Open Release Gates):** HiDPI/contrast/custom-`QPainter` review (`docs/screenshots/`), extended ASan/UBSan + TSan soak (`scripts/stress_soak.sh`), caution-tier `< 800`-line file decomposition (`GdbConsoleWidget.cpp`, `PluginSettingsPage.cpp`, `PluginInstaller.cpp`, `MainWindowPlugins.cpp`, `PluginHostBridge.cpp`), and progressive disclosure overflow menus in `ArrayPlotDialog` / `PointerGraphDialog`.

### 1.2 `v0.15` Remediation Workstreams Overview

| Workstream | Focus | Key Findings | Target |
| :--- | :--- | :--- | :--- |
| **P0 — Critical Stability** | Memory safety, UAF, Lua VM/async lifetimes, Qt model invariants, thread affinity | `D-001`–`D-036`, `D-063`, `D-102` (status), `D-126` | Immediate `v0.15` blocker |
| **P1 — Correctness** | Editor/Vim engine, HPC/Slurm/GDB/DAP/MPIR/OMPD, breakpoints & settings consistency | `D-037`–`D-115` (excl. carve-outs), `D-123`, `D-128`, `I-002` | Core `v0.15` stabilization |
| **P2 — Performance & Caps** | Paint/layout hot paths, DWARF/OMPD caching, QSS cache, ring-buffer/regex bounds | `D-117`–`D-154`, `LCY-5` (`33`), `PAT-11` (`8`) | `v0.15` responsiveness & memory |
| **P3 — Hygiene & Audit** | Mechanical C++23/Qt6 lint sweeps & 10 human-verification items | `1,494` remaining lint items, `I-001`–`I-010` | Batchable `v0.15` sweeps |

---

## 2. Triage Policy & Intentional Desktop Carve-Outs

Future `v0.15` remediation work **must** respect the following architectural boundaries so fixes do not break intentional desktop capabilities or binary plugin compatibility:

1. **User Lua OS & Process Execution (`D-071`, `D-102` Sandboxing Aspects) — Intentional Desktop Capability (Won't Fix):**
   - GridLock is a local desktop developer workstation tool, not a multi-tenant web service. Allowing user Lua scripts to invoke OS/process commands (`os.execute`, `io.popen`, `package.loadlib`) on the user's own machine is intentional desktop behavior.
   - **Action:** Do **not** strip or sandbox user Lua OS/process libraries. Retain only genuine crash, lifecycle, and error-reporting fixes: nested `lua_sethook` watchdog depth tracking (`D-126`) and accurate `ExecuteLua` failure status reporting in `ActionPipeline` (`D-102`).
2. **Frozen C99 Plugin ABI v2.0 (`include/gridlock/plugin_*.h`) — Exempt from C++ Lint Churn:**
   - Headers under `include/gridlock/plugin_*.h` (including `include/gridlock/plugin_api.h`) define GridLock's frozen C99 plugin ABI v2.0.
   - **Action:** Exempt all `include/gridlock/plugin_*.h` headers from `ENM-2` (unscoped `enum` conversion) and `API-5` (getter-prefix removal) lint sweeps to preserve binary compatibility with compiled native plugins.

---

## 3. Workstream P0 — Memory Safety, Use-After-Free & Qt Model Invariants

### 3.1 Lua VM Reload & Async Callback Lifetimes
- **[Fixed in `v0.15.0-stability-run`]** **`gl.dbg.add_breakpoint` untracked autocmd hook & raw context pointer** (`plugins/gridlock_lua/LuaBindingsDbgHelpers.cpp`, `plugins/gridlock_lua/LuaVmRuntime.cpp`, `D-004` / `D-005`):
  - **Root Cause:** `l_dbg_add_breakpoint` pushed a `LuaBpHitContext` into a process-static `bpHitContextPool()` and subscribed to `GRIDLOCK_AUTOCMD_BREAKPOINT_HIT` with `nullptr` for the handle out-param, leaving the hook untracked across `LuaVmRuntime` reload/teardown and holding raw `LuaCallbackSlot*` / `LuaVmRuntime*` pointers across async host APIs.
  - **Resolution:** Moved `LuaBpHitContext` storage into `LuaVmRuntime::m_bpHitContexts`, captured and tracked `hookId` via `trackAutocmd()` (unwinding on subscribe failure), replaced raw `LuaCallbackSlot*` across all Lua callbacks (`gl.dbg.add_breakpoint`, `l_api_defer`, MI async/register/memory helpers, `l_ui_prompt_input`, commands, autocmds, visualizers, status segments, canvas handlers) with generation-tagged opaque handles invalidated in `destroyVmState()` after tracked autocmds are unsubscribed, and deferred `lua_close()` across re-entrant reloads inside active `runProtectedCall()` frames.
- **[Fixed in `v0.15.0-stability-run`]** **`TrackedKeymap` missing `bufferId` on cleanup** (`plugins/gridlock_lua/LuaVmRuntime.cpp`, `plugins/gridlock_lua/LuaBindingsCore.cpp`, `D-012`):
  - **Root Cause:** `cleanupTrackedUserResources()` called `del_keymap(..., 0u)` instead of passing the buffer ID the keymap was registered against, leaking buffer-local keymaps across Lua reloads, and did not unwind synthetic commands when `set_keymap` failed.
  - **Resolution:** Stored `bufferId` in `TrackedKeymap`, forwarded `km.bufferId` to `del_keymap()` during cleanup, and unwound synthetic command/callback registrations on `set_keymap` failure.
- **[Fixed in `v0.15.0-stability-run`]** **Uncaught C++ exceptions in `noexcept` Lua C-ABI trampolines** (`plugins/gridlock_lua/`, `D-063`):
  - **Root Cause:** All 11 `noexcept` C-ABI trampolines invoked Lua/host callbacks that could throw `std::bad_alloc` or C++ exceptions, risking `std::terminate()`.
  - **Resolution:** Wrapped all 11 `noexcept` C-ABI trampolines across `LuaVmRuntime.cpp`, `LuaBindingsCore.cpp`, `LuaBindingsCanvas.cpp`, `LuaBindingsDbgHelpers.cpp`, and `LuaBindingsDbgUi.cpp` in `try { ... } catch (...)` with safe error/no-op returns.
- **[Fixed in `v0.15.0-stability-run`]** **Nested `lua_sethook` watchdog depth tracking** (`plugins/gridlock_lua/LuaVmRuntime.cpp`, `D-126`):
  - **Root Cause:** Nested synchronous `runProtectedCall()` frames overwrote/cleared the instruction-count `lua_sethook` prematurely when the inner callback returned.
  - **Resolution:** Added `m_pcallDepth` and per-state RAII depth tracking in `LuaVmRuntime::runProtectedCall()` so `lua_sethook` is armed only on `0 -> 1` entry and cleared only on `1 -> 0` exit.
- **[Fixed in `v0.15.0-stability-run`]** **`ActionPipeline::ExecuteLua` watchdog & failure status reporting** (`src/core/execution_control/ActionPipeline.cpp`, `D-102`):
  - **Root Cause:** `ActionPipeline::executeLuaRuntime()` ran fallback Lua snippets without an instruction-count watchdog, and `case EventActionKind::ExecuteLua` appended `EventActionKind::ExecuteLua` to `res.executedActions` even when execution failed or Lua was unavailable.
  - **Resolution:** Added a `1,000,000`-instruction `lua_sethook` watchdog to `executeLuaRuntime()` (preserving standard OS libraries per the Desktop Carve-Out) and recorded `EventActionKind::ExecuteLua` in `res.executedActions` only when execution succeeds.
- **Verification:** Added headless regression coverage in `tests/core/test_lua_vm_lifetimes.cpp` (`lua_vm_lifetimes_tests`) and `tests/core/test_execution_control_core.cpp` (`execution_control_core_tests`) covering `add_breakpoint` reload/subscribe-failure tracking, stale & re-entrant async callback handles, buffer-local keymap cleanup/unwind, nested `runProtectedCall()` watchdog preservation, and `ActionPipeline::ExecuteLua` failure status & infinite-loop watchdog abort.

### 3.2 Debugger & Coordinator Dangling Pointers
- **[Fixed in `v0.15.0-stability-run`]** **`MpiQueueAnalyzer` raw `m_elfInspector` dangling pointer** (`src/ui/mainwindow/MainWindowCohesion.cpp`, `MainWindowBuild.cpp`, `MainWindowLifecycle.cpp`, `MainWindowLaunch.cpp`, `MainWindowExecution.cpp`, `D-006`):
  - **Root Cause:** `MpiQueueAnalyzer` cached a raw `const ElfBinaryInspector* m_elfInspector` that became dangling when `MainWindow` replaced or destroyed the inspector on target reload/reset.
  - **Resolution:** Routed all `m_elfInspector` replacements and resets through `MainWindow::setElfInspector()`, which clears `m_queueAnalyzer->setElfInspector(nullptr)` before destroying the previous inspector and updates it afterward (plus `teardownMpiQueueRoutes()` / `setElfInspector(nullptr)` in `~MainWindow()`).
- **[Fixed in `v0.15.0-stability-run`]** **`MpiQueueAnalyzer` borrowed SHM unlink on destruction** (`src/core/hpc/analysis/MpiQueueAnalyzer.hpp`, `MpiQueueAnalyzer.cpp`, `D-021`):
  - **Root Cause:** `clear()` and `~MpiQueueAnalyzer()` unconditionally called `cleanupSharedMemorySession(m_shmPrefix)` even when `m_shmPrefix` was borrowed from `GdbRankCoordinator` via `setSharedMemoryPrefix()`.
  - **Resolution:** Tracked `m_ownsShmPrefix` so `/dev/shm` segments are unlinked only when owned by `beginSharedMemorySession()`.
- **[Fixed in `v0.15.0-stability-run`]** **`GdbRankInspection` `QHash` reference invalidated across `writeCmd()`** (`src/core/hpc/gdb/GdbRankInspection.cpp`, `D-007`):
  - **Root Cause:** `auto& q = m_varChildQueries[qId];` held a reference into `QHash` across `writeCmd()`, which can synchronously trigger `onRankProcessCrashed()` → `cancelInFlightVarChildQueries()`.
  - **Resolution:** Buffered parsed child entries and sub-object list requests locally before mutating `m_varChildQueries` and re-looked up `m_varChildQueries.find(qId)` around every `writeCmd()`.
- **[Fixed in `v0.15.0-stability-run`]** **`VariableTreeModel` dangling descendant entries on `children.clear()`** (`src/core/models/VariableTreeModel.hpp`, `VariableTreeModel.cpp`, `D-008`):
  - **Root Cause:** `applyVisualizerToNode()` called `node->children.clear()` without recursively unregistering descendant `VariableNode*` pointers from `m_varobjToNode`, `m_pendingChildFetches`, and `m_evalTokenToVarobj`.
  - **Resolution:** Added `VariableTreeModel::unregisterSubtreeDescendants(VariableNode*)` invoked before `node->children.clear()` in both override and revert paths.
- **[Fixed in `v0.15.0-stability-run`]** **`DebuggerExtensionRegistry` leaked plugin-owned breakpoints on unload** (`src/core/plugins/debugger/DebuggerExtensionRegistry.hpp`, `DebuggerExtensionRegistry.cpp`, `D-011`):
  - **Root Cause:** `onPluginUnloading()` and `clearAll()` cleared `m_rankBadges` and `m_pendingMi` but left `m_pluginBreakpoints` registered in `EventPointRegistry`, `BreakpointManager`, and the active coordinator.
  - **Resolution:** Extracted matching `m_pluginBreakpoints` entries in `onPluginUnloading()` and `clearAll()` and shared a GUI-thread `removeBreakpointRecords()` teardown helper with `cbRemoveBreakpoint()`.
- **[Fixed in `v0.15.0-stability-run`]** **`GdbRankCoordinator` synchronous deletion of active `QProcess`/`QSocketNotifier` senders** (`src/core/hpc/gdb/GdbRankCoordinator.hpp`, `GdbRankCoordinator.cpp`, `D-016`):
  - **Root Cause:** `stopAll()` synchronously deleted `fifoNotifier`, `rp->process`, and `m_mpirunProcess` while inside `readyReadStandardOutput` / `QSocketNotifier::activated` handlers.
  - **Resolution:** Disconnected and retired active `QProcess` and `QSocketNotifier` senders via `deleteLater()` (reparented to `this` for zero-leak fallback) whenever `stopAll()` runs outside `~GdbRankCoordinator()`.
- **[Fixed in `v0.15.0-stability-run`]** **`LocalSlurmBackend` signal disconnect on teardown** (`src/core/hpc/system/LocalSlurmBackend.hpp`, `LocalSlurmBackend.cpp`, `D-017`):
  - **Root Cause:** Pending child `QProcess` and SSH tunnel signals could fire into a partially destroyed `LocalSlurmBackend`.
  - **Resolution:** Added `m_shuttingDown` + `QSignalBlocker` on `this` in `~LocalSlurmBackend()` and disconnected child `QProcess` and `m_sshTunnelProcess` signals before calling `terminate()` / `kill()` / `waitForFinished()`.
- **[Fixed in `v0.15.0-stability-run`]** **Raw non-owning coordinator pointers in `MpiCollectiveAnalyzer` and `DeadlockAnalyzer`** (`src/core/hpc/analysis/MpiCollectiveAnalyzer.hpp`, `DeadlockAnalyzer.hpp`, `D-020`):
  - **Root Cause:** `MpiCollectiveAnalyzer` and `DeadlockAnalyzer` stored raw `::IBackendCoordinator*` / `GdbRankCoordinator*` pointers without destruction guards.
  - **Resolution:** Replaced raw coordinator pointers with `QPointer<::IBackendCoordinator>` and guarded all call sites against destroyed coordinators.
- **Verification:** Added headless regression suite `tests/core/test_debugger_lifetimes.cpp` (`debugger_lifetimes_tests`) covering borrowed vs. owned SHM cleanup, `setElfInspector(nullptr)`, `VariableTreeModel` descendant unregistration, plugin unload breakpoint teardown, analyzer `QPointer` coordinator survival, and `LocalSlurmBackend` teardown signal suppression.

### 3.3 Qt Model & Modal Menu Lifetimes
- **[Fixed in `v0.15.0-stability-run`]** **`VariableTreeModel` `parent.column() > 0` invariant & row-wide `dataChanged`** (`src/core/models/VariableTreeModel.cpp`, `D-001`, `D-003`):
  - **Root Cause:** `rowCount()`, `hasChildren()`, `canFetchMore()`, and `fetchMore()` did not short-circuit on `parent.isValid() && parent.column() > 0` (`D-001`), and `setData()` emitted `dataChanged` only for column `1` instead of `0..2` (`D-003`).
  - **Resolution:** Added `parent.isValid() && parent.column() > 0` guards across all four methods and emitted `dataChanged(index.siblingAtColumn(0), index.siblingAtColumn(2), ...)` in `setData()`.
- **[Fixed in `v0.15.0-stability-run`]** **`PluginPanelModel` recursive tree `dataChanged`** (`src/core/plugins/ui_surfaces/PluginPanelModel.cpp`, `D-002`):
  - **Root Cause:** `setColorTokenResolver()` emitted `dataChanged` only for top-level rows, omitting nested tree descendants in `GRIDLOCK_PANEL_TREE` mode.
  - **Resolution:** Recursively emitted `dataChanged(..., {Qt::ForegroundRole})` for all tree levels.
- **[Fixed in `v0.15.0-stability-run`]** **`BuildDiagnosticsDockWidget` stale `QProcess` isolation, plugin toolbar rebuild & `SourceCodeView` signal disconnect** (`src/ui/docks/BuildDiagnosticsDockWidget.cpp`, `src/ui/mainwindow/MainWindowPlugins.cpp`, `src/ui/views/editor/SourceCodeViewOverlays.cpp`, `D-009`, `D-014`, `D-015`):
  - **Root Cause:** Cancelled build `QProcess` signals could settle replacement builds (`D-009`), `rebuildToolsPluginsMenu()` omitted `addedV2Submenus` from toolbar state (`D-014`), and `SourceCodeView::setPluginHostBridge()` leaked `KeymapTrieEngine` signal connections across bridge swaps (`D-015`).
  - **Resolution:** Disconnected/cleared/killed/`deleteLater()`'d outgoing `m_process` in `cancelBuild()` with `proc == m_process` guards in all slots; included `addedV2Submenus` in `hasPluginToolbarActions`; tracked and disconnected `m_pluginEditorModeConn` and `m_pluginVimModeConn` on bridge replacement/destruction.
- **[Fixed in `v0.15.0-stability-run`]** **`QMenu::exec()` modal lifetime guards & `CommandPaletteDialog` `QPointer` captures** (`PointerGraphNodeItem.cpp`, `BreakpointsDockWidget.cpp`, `CommandPaletteDialog.cpp`, `CallStackDockWidget.cpp`, `ExecutionControlDockMenus.cpp`, `VariablesDockWidget.cpp`, `TerminalSessionContainer.cpp`, `TerminalDockWidget.cpp`, `D-010`, `D-018`, `D-019`, `D-023`):
  - **Root Cause:** Nested event loops inside `QMenu::exec()` and modeless `CommandPaletteDialog` closures risked dereferencing destroyed items, widgets, actions, or dual-owned menus.
  - **Resolution:** Added `QPointer<PointerGraphNodeItem>` + value copies before `menu.exec()` (`D-010`), value-copied breakpoint fields before `menu.exec()` (`D-018`), guarded `QAction` / `SourceCodeView` / `MainWindow` / `PluginHostBridge` captures with `QPointer` in `CommandPaletteDialog` (`D-019`), and replaced dual-owned `unique_ptr`/manual `delete` across all 5 dock menu factories with `QPointer<QMenu>` + null checks + `deleteLater()` (`D-023`).
- **[Fixed in `v0.15.0-stability-run`]** **RAII guards, `QProcess` cleanup, `QSqlDatabase` & `~ArrayPlotDialog` teardown** (`BufferExtensionStore.cpp`, `ClangdLspClient.cpp`, `WorkspaceGitBranchProbe.cpp`, `PluginInstaller.{hpp,cpp}`, `DocsetManager.{hpp,cpp}`, `DocsetManagerIndex.cpp`, `ArrayPlotDialog.{hpp,cpp}`, `D-024`–`D-029`):
  - **Resolution:** Wrapped `m_applyingPluginBufId` in an RAII scope guard (`D-024`), redirected `clangd` stderr to `QProcess::nullDevice()` (`D-025`), connected detached `WorkspaceGitBranchProbe` `errorOccurred` to `deleteLater()` (`D-026`), suppressed `PluginInstaller::installFinished` emission during `~PluginInstaller()` (`D-027`), replaced member `QSqlDatabase m_db` in `DocsetManager` with a connection name closed and removed via `QSqlDatabase::removeDatabase()` on `aboutToQuit`/destruction (`D-028`), and defined `~ArrayPlotDialog()` to detach `m_tensorModel` before vector member destruction (`D-029`).
- **Verification:** Added headless Qt regression suite `tests/ui/test_ui_models_and_teardown.cpp` (`test_models_and_teardown`) covering `VariableTreeModel` column invariants and `0..2` `dataChanged`, `PluginPanelModel` recursive tree notifications, `BuildDiagnosticsDockWidget` cancel-then-restart isolation, and `ArrayPlotDialog` destruction with populated tensor data.

### 3.4 Thread Affinity & Synchronization
- **[Fixed in `v0.15.0-stability-run`]** **`MpiQueueAnalyzer` seqlock acquire fence, failed-retry skip, and `strnlen` bounds** (`src/core/hpc/analysis/MpiQueueAnalyzer.cpp`, `D-030`):
  - **Root Cause:** After 4 failed seqlock attempts (`seq1 != seq2 || (seq1 & 1u) != 0u`), the loop fell through and parsed torn `copy` data; string fields from SHM also lacked explicit `strnlen` bounds.
  - **Resolution:** Added `bool consistent = false;`, skipped odd `seq1` reads, inserted `std::atomic_thread_fence(std::memory_order_acquire)` between `std::memcpy` and `seq2`, skipped segments when `!consistent`, and bounded `func_utf8`, `module_utf8`, and `comm_utf8` with `::strnlen(..., sizeof(...))`.
- **[Fixed in `v0.15.0-stability-run`]** **`DeclarativeUiRegistry` GUI-thread marshaling & `PluginPanelModel` lifetime ordering** (`src/core/plugins/ui_surfaces/DeclarativeUiRegistry.cpp`, `DeclarativeUiCanvas.cpp`, `D-031`, `D-033`):
  - **Root Cause:** `PluginPanelModel` creation/destruction and `cbGetThemeInfo` queries could run off the GUI thread (violating Qt object affinity and risking dangling stack pointers in `themeInfoRequested`), and closing a panel freed `PluginPanelModel` before `panelClosed`/`panelDestroyed` detached views.
  - **Resolution:** Split canvas helpers into `DeclarativeUiCanvas.cpp` (`< 800` lines), marshaled `cbGetThemeInfo`, `cbCreatePanel`, `cbClosePanel`, `destroyPanel`, `onPluginUnloading`, and `clearAll` onto `self->thread()` via `Qt::BlockingQueuedConnection`, marshaled `cbUpdatePanelRows` via `Qt::QueuedConnection` with `QPointer` guard, and retained retired `std::unique_ptr<PluginPanelModel>` instances until after `panelClosed`/`panelDestroyed` complete.
- **[Fixed in `v0.15.0-stability-run`]** **`MappedFileLoader` non-`QObject` POSIX `mmap` owner** (`src/services/editor/MappedFileLoader.cpp`, `D-032`):
  - **Root Cause:** `QFileMapOwner` retained `std::unique_ptr<QFile>` (a `QObject`) inside `PieceTable::MappedBuffer::owner`, risking off-thread `QObject` destruction when background workers release the final snapshot.
  - **Resolution:** Replaced `QFileMapOwner` with a plain non-`QObject` RAII `PosixMapOwner` (`::open(..., O_RDONLY | O_CLOEXEC)` + `::fstat` + `::mmap` + immediate `::close(fd)`, `::munmap` in destructor), preserving `QByteArray` fallback for small or unmappable files.
- **[Fixed in `v0.15.0-stability-run`]** **Cross-thread GUI marshaling in `DebuggerExtensionExecution`, `DebuggerExtensionRegistry`, `AutocmdDispatcher`, & `KeymapTrieEngine`** (`DebuggerExtensionExecution.cpp`, `DebuggerExtensionRegistry.cpp`, `AutocmdDispatcher.cpp`, `KeymapTrieEngine.cpp`, `D-034`, `D-035`):
  - **Root Cause:** Off-thread plugin calls to `cbQueryEventPoints`, `cbAddEventPoint` (also missing `shuttingDown` guard), `cbQueryTimepoints`, `cbActiveRank`, `cbRankCount`, `cbRankState`, `cbQueryMpiCollectives`, `cbQueryMpiQueues`, `cbSetEditorMode`, `dispatchModeChanged`, and `dispatchThemeChanged` touched GUI-only registries/widgets without marshaling.
  - **Resolution:** Marshaled all synchronous query/mutation callbacks onto `self->thread()` via `Qt::BlockingQueuedConnection`, added `ctx->shuttingDown` guards to `cbAddEventPoint`/`cbSetEditorMode`, and marshaled `AutocmdDispatcher::dispatchModeChanged`/`dispatchThemeChanged` and `KeymapTrieEngine::setEditorMode` onto `thread()` via `Qt::QueuedConnection` with `QPointer` guards.
- **[Fixed in `v0.15.0-stability-run`]** **Signal-safe pipe teardown in `main.cpp`** (`src/main.cpp`, `D-036`):
  - **Root Cause:** `g_signalPipeFds` was closed in `aboutToQuit` while `SIGTERM`/`SIGINT` handlers and `QSocketNotifier` could still race with the closing descriptors.
  - **Resolution:** Switched the signal handler write descriptor to `volatile sig_atomic_t g_signalPipeWriteFd`, restored `SIG_DFL` for `SIGTERM`/`SIGINT` and disabled `sigNotifier` first, swapped the fds to `-1`, and closed the saved local descriptors idempotently in `aboutToQuit` and post-`exec()`.
- **Verification:** Added headless concurrency & marshaling regression suite `tests/core/test_concurrency_and_marshaling.cpp` (`concurrency_and_marshaling_tests`) verified clean under both Debug and Clang ASan/UBSan (`builddir-asan`).

---

## 4. Workstream P1 — Core Debugger, HPC & Editor Correctness

### 4.1 Editor & Vim Engine
- **[Fixed in `v0.15.0-stability-run`]** **Remove `std::reverse(deltas)` in `BufferEngine.cpp` & clamp `BufferExtensionStoreOps` negative `endZeroBased`** (`src/core/editor/BufferEngine.cpp`, `src/core/plugins/buffers/BufferExtensionStoreOps.cpp`, `D-037`, `D-075`):
  - **Root Cause:** Multi-cursor edits applied in reverse byte order reversed `deltas` before notifying listeners, scrambling `TextLayoutCache` / Tree-sitter offsets (`D-037`); `replaceEntryLinesUtf8()` clamped negative `endZeroBased` to `[0, n]` instead of `[s, n]`, allowing `endByte - startByte` to underflow `size_t` (`D-075`).
  - **Resolution:** Kept `deltas` in exact reverse-offset execution order and clamped negative `endZeroBased` to `[s, n]` with explicit `endByte >= startByte` length guards.
- **[Fixed in `v0.15.0-stability-run`]** **Virtual lines projection across all 6 layout/hit-test sites** (`SourceCodeViewGutter.cpp`, `SourceCodeViewOverlays.cpp`, `SourceCodeView.cpp`, `EditorViewport.cpp`, `D-049`):
  - **Root Cause:** Gutter painting/hit-testing, viewport overlays, `lineTopY()`, `centerCursor()`, and `handle_sticky_header_click()` used raw buffer line indices instead of projecting through `buffer_line_to_visual_row()` / `visual_row_to_buffer_line()`.
  - **Resolution:** Projected all 6 sites through `buffer_line_to_visual_row()` and inverted gutter hit-test Y through `visual_row_to_buffer_line()`.
- **[Fixed in `v0.15.0-stability-run`]** **Split-pane `local_selections()` isolation** (`EditorController.cpp`, `SourceCodeView*.cpp`, `InlineFindBarSearch.cpp`, `D-050`):
  - **Root Cause:** `EditorController::dispatch_key_press()`, `expandSelection()`, `shrinkSelection()`, and several `SourceCodeView` / `InlineFindBar` helpers accessed shared `m_engine.selections()` directly instead of per-pane `active_selections()` / `local_selections()`.
  - **Resolution:** Added RAII `ScopedPaneSelectionSync` across `EditorController` and routed all selection reads/writes in `SourceCodeView*.cpp` and `InlineFindBarSearch.cpp` through `active_selections()` / `local_selections()` / `setCursorByteOffset()`.
- **[Fixed in `v0.15.0-stability-run`]** **Breadcrumb leading `/`, `noexcept` paths, recovery snapshot debounce, & Vim/Find/Ex edge cases** (`D-047`, `D-059`, `D-065`, `D-066`, `D-089`, `D-114`, `I-006`, `I-009`):
  - `EditorBreadcrumbBar.cpp` (`D-059`): Initialized `accumDir` to `"/"` for external absolute paths starting with `'/'`.
  - `EditorViewport.{hpp,cpp}` & `VimInputHandler.cpp` (`D-047`): Removed `noexcept` from `first_visible_line()` / `last_visible_line()` and moved `m_strokeCoreKeys` in `commit_dot_stroke() noexcept`.
  - `EditorTabManager.{hpp,cpp}`, `EditorTabManagerSplits.cpp` (`I-009`): Connected `textChanged` to re-arm a per-view 800 ms debounce `QTimer` on every edit while modified and stop it on clean/save.
  - `VimInputHandler.cpp` (`D-065`): Restricted `VimRegisterBank` writes in `VisualBlock` to `Yank`/`Delete`/`Change` and applied `>`/`<`/`gU`/`gu`/`~` across every sorted block slice in reverse byte order inside one undo group.
  - `SourceCodeViewExCommands.cpp` & `VimInputHandler.{hpp,cpp}` (`D-089`, `I-006`): Refused `:wq`/`:x`/`:wq!` when modified and unnamed or read-only (`D-089`); captured 1-based visual start/end marks before leaving Visual mode so `:'<,'>s/...` operates strictly on the selected range (`I-006`).
  - `InlineFindBar.cpp` & `InlineFindBarSearch.cpp` (`D-066`, `D-114`): Split search/replace into `InlineFindBarSearch.cpp`, implemented RFC 3629 maximal-subpart UTF-8 decoding in lockstep with `u16ToByte`, and matched regexes against full document/enclosing-line context before expanding capture groups.
- **Verification:** Added headless regression suite `tests/ui/test_editor_vim_correctness.cpp` (`editor_vim_correctness_tests`) covering multi-cursor `TextLayoutCache` consistency, negative `endZeroBased` clamping, `virt_lines` gutter projection, split-pane selection isolation, external breadcrumb paths, `VisualBlock` operators + register preservation, `:wq` unnamed refusal, `:'<,'>s/...` visual range substitution, and `InlineFindBar` lookahead/malformed-UTF-8 replacement.

### 4.2 HPC, Slurm, GDB/DAP, MPIR & OMPD
- **[RESOLVED] 0-based vs 1-based rank offset, `FocusedRank` continue state & instruction-step broadcast** (`MainWindowDebugger.cpp`, `IBackendCoordinator.hpp`, `GdbRankCommands.cpp`, `DapCoordinator.{hpp,Requests.cpp}` — `D-038`, `D-056`, `D-128`):
  - Added 0-based `IBackendCoordinator::continueRank(int rankId)` (forwarding `rankId + 1` to `continueExecution`), restricted `FocusedRank` `"running"` transitions in `MainWindowDebugger` to `m_focusedRank`, and broadcast `stepInstruction(-1)` / `nextInstruction(-1)` across all active ranks in GDB and DAP.
- **[RESOLVED] Strict weak ordering in `attachToProcesses()`, canonical `RankExecutionState`, catchpoint ID collision, crashed-rank preservation & DAP `writeVariableValue()`** (`ProcessScanner.hpp`, `RankState.hpp`, `GdbRankCoordinator.cpp`, `GdbRankCommands.cpp`, `GdbRankSymbolicBreakpoints.cpp`, `DapCoordinator.{hpp,cpp,Requests.cpp}` — `D-043`, `D-061`, `D-070`, `D-085`, `I-001`):
  - Added shared lexicographic `(mpiRank < 0, mpiRank, pid)` comparator `compareProcessEntriesForAttach` (`D-043`); migrated `RankState::currentState` to canonical `RankExecutionState` with `Launching` (`D-061`); separated negative `-handleId` from positive GDB breakpoint IDs in catchpoint lookup/removal (`D-070`); re-validated `isRankValidForGen && !crashed && !isExited()` across `writeCmd()` in `bootstrapRankGdb` and `flushCachedBreakpoints` (`D-085`); and tracked per-rank Locals `variablesReference` in `DapCoordinator::writeVariableValue()` with REPL `expr` fallback only when `setVariable` fails (`I-001`).
  - **[RESOLVED]** `CommandPaletteDialog.cpp` comparator (`D-039`): unified static and dynamic entries under a strict-weak-ordering tuple comparator (`CommandPaletteDialog::compareScoredOrder`).
- **[RESOLVED] `ompd_get_api_version` ABI signature** (`src/core/hpc/openmp/OmpdInspector.cpp:24, 192-198` — `D-044`):
  - Fixed `OmpdGetApiVersionFn` to `int (*)(int64_t*)` matching `ompd_rc_t (*)(ompd_word_t*)` and validated `ver >= 0`.
- **[RESOLVED] Slurm `squeue` error handler, script write verification & `scancel` double-emit** (`src/core/hpc/system/LocalSlurmBackend.cpp:274, 467, 710` — `D-072`, `D-110`, `D-111`):
  - Verified full `QFile::write()` byte counts, `flush()`, and `NoError` before running `sbatch` (`D-110`), replaced the copy-pasted `scancel` error handler on `squeue` with a one-shot guarded fallback to `runScontrolShowHostnames(jobId, QString())` (`D-072`), and added a one-shot handled guard in `cancelSlurmJob()` (`D-111`).
- **[RESOLVED] MPIR `"0x0"` substring filter, independent queue bucket updates & `MpirMessageQueueAdapter` `actual_*` fields** (`MpiQueueAnalyzer.{hpp,cpp}`, `MpirMessageQueueAdapter.cpp` — `D-086`, `I-002`):
  - Replaced `val.contains("0x0")` with `MpiQueueAnalyzer::isNullOrErrorMpirEval()`, updated only probed queue buckets in `ingestMpirQueueDump()`, cleared `m_pendingMpirEvalTokens` on `clear()` / `setCoordinator()` (`D-086`), preferred `actual_global_rank`/`actual_tag`/`actual_length` for `mqs_unexpected_messages`, invoked `ep.process_has_queues` when non-null, and bounded `char[64]` UTF-8 reads with `strnlen(..., 64)` (`I-002`).
- **[RESOLVED] Command input sanitization, numeric/bitfield bounds & file I/O hardening** (`D-051`, `D-090`, `D-091`, `D-092`, `D-093`, `D-094`, `D-095`, `D-096`, `D-097`, `D-103`, `D-104`, `D-108`, `D-113`, `D-115`, `D-116`):
  - **Command Sanitization (`D-090`, `D-091`, `D-092`, `D-108`, `D-115`):** Rejected leading `'-'`/control chars and added `--` separator, `FailedToStart` handling, signal-blocked restarts, and destructor cleanup in `ReferenceManualWidget.cpp`; escaped `\`/`"` in replayed `rbreak` patterns in `GdbRankCoordinator.cpp`; allowlisted C/C++ type identifier chars, added `--` before binary path, and called `waitForFinished()` after `kill()` in `DwarfStructLayoutAnalyzer.cpp`; validated `regName` and `addrStr` strictly with `luaL_error()` in `LuaBindingsDbgUi.cpp`; stripped control characters (`< 0x20`, `0x7F`) in `ArrayPlotExport.cpp::buildGnuplotScript()`.
  - **Numeric & Bitfield Bounds (`D-051`, `D-093`, `D-096`):** Added range-checked `calc_engine::doubleToMaskedUint64()` for `ProgrammerCalculatorDialog::toggleNegateExpression()`; guarded `0 <= field.bitOffset < 64` and overflow-safe `baseOffset + byteOffset + byteSize` bounds in `DwarfStructLayoutAnalyzer::decodeFieldValue()`; computed overflow-checked 64-bit element counts clamped to `rawBytes.size() / byteSizeOf(type)` in `ArrayPlotExport::loadFromRawBytes()`.
  - **File I/O, Replace, Session & Export Hardening (`D-094`, `D-095`, `D-097`, `D-103`, `D-104`, `D-113`, `D-116`):** Verified expected preview span text before splicing in `WorkspaceReplaceEngine::apply()`; parsed `file:line` via `lastIndexOf(':')` with validation and checked `saveSession()` return in `MainWindowNavigation.cpp`; checked `file.error()` after fallback `readAll()` and skipped only `mmap` when `sz <= 0` in `MappedFileLoader.cpp`; probed 1 extra byte when `raw.size() == maxBytes` in `SafeFileLoader.cpp`; staged tutorial binaries into a per-user `0700` `QStandardPaths::CacheLocation` directory with checked filesystem ops in `MainWindowBuild.cpp`; validated `"version"` and alphanumeric `journalId` in `BufferRecoveryJournal.cpp`; and required `painter.end() == true` in `PointerGraphDialog::exportGraphToSvg()`.
- **Verification:** Added headless regression tests in `tests/hpc/test_gdb_hardening.cpp`, `tests/dap/test_dap_lifecycle.cpp`, `tests/core/test_mpi_queue_analyzer.cpp`, `tests/core/test_register_simd_and_mpir.cpp`, `tests/hpc/test_libdw_dwarf.cpp`, `tests/ui/test_ui_models_and_teardown.cpp`, `tests/core/test_workspace_replace.cpp`, and `tests/core/test_state_recovery.cpp`.

### 4.3 Execution Control, Settings Consistency, Theme Catalog & UI Reliability
- **[RESOLVED] Per-rank GDB checkpoint ID correlation & eviction** (`src/core/execution_control/CheckpointManager.{hpp,cpp}`, `D-013`):
  - Connected `IBackendCoordinator::checkpointsReady` in `setCoordinator()`, correlated actual backend GDB checkpoint IDs onto `EventCheckpointRecord::backendCheckpointId`, and invoked `deleteCheckpoint(rank, backendId)` using real backend IDs (with pending-eviction reconciliation when backend IDs arrive asynchronously).
- **[RESOLVED] EventPoint serialization validation, merge ID remapping, `BP-NNN` collision, catchpoints & editor lifetimes** (`EventPointRegistry.cpp`, `EventPointSerializer.cpp`, `EventPointEditorDialog.{hpp,cpp}`, `EventPointEditorDialogSync.cpp`, `DebuggerExtensionExecution.cpp`, `D-040`, `D-053`, `D-054`, `D-078`, `D-084`, `D-088`, `D-109`, `I-004`):
  - Shared `m_nextSeqByType[0]` across `SourceBreakpoint` and `SymbolicBreakpoint` so `BP-001`/`BP-002` never collide (`D-054`); staged and validated `schema_version`, type strings, enums, and counts before mutating `m_items` (`D-088`) and remapped `dependsOnId` and `EventAction::targetEventPointId` in merge mode (`D-053`); exhaustively mapped `spec.catchKind` (`CppRethrow` mapped, unsupported `Fork`/`Exec` warned and rejected) (`D-040`); bounded `expandRankTargets()` against `coordinator->processCount()` and `4096` with `int64_t` overflow guards (`D-084`); guarded `EventPointEditorDialog::m_coordinator` with `QPointer` (`D-109`) and reset disabled combo selections to the first enabled item (`I-004`); and returned `GRIDLOCK_ERR_INVALID_ARG` for unknown explicit `type_utf8` in `cbQueryEventPoints` (`D-078`).
- **[RESOLVED] `m_breakpointExtras` invalidation on removal/clear** (`GdbRankCommands.cpp`, `GdbRankCoordinator.hpp`, `DapCoordinatorRequests.cpp`, `D-123`):
  - Cleared `m_breakpointExtras` on `clearBreakpoints()` and erased keys on breakpoint removal and temporary-breakpoint auto-deletion across GDB and DAP coordinators.
- **[RESOLVED] Unified `ConfigManager::debuggerSettingsPath()`, TOML/INI & Session persistence** (`EditorTabManagerSplits.cpp`, `MainWindowDebugger.cpp`, `EditingBehaviorPages.cpp`, `PluginSettingsPage.cpp`, `MainWindowPlugins.cpp`, `MainWindowToolbarLayout.cpp`, `SourceCodeView.cpp`, `ConfigManagerToml.cpp`, `ConfigManagerWorkspace.cpp`, `SessionManager.cpp`, `D-073`, `D-076`, `D-079`, `D-083`, `D-106`, `I-005`, `I-008`):
  - Unified all debugger/editing/behavior/sticky-scroll `QSettings` readers/writers/syncs onto `ConfigManager::debuggerSettingsPath()` (`D-073`, `D-076`, `D-083`, `D-106`), propagated sticky-scroll toggles across all open views (`D-106`), used `ensureChildTable(..., "terminal")` in `saveTerminalSettings()` (`D-079`), persisted `logTemplate`/`is_logpoint`/`auto_continue` in no-workspace INI `saveBreakpointConfigs()` (`I-005`), and moved `SessionManager` rich breakpoints to `session_breakpoints` (with legacy array fallback) so `[breakpoints]` tables are preserved (`I-008`).
- **[RESOLVED] Theme catalog polarity, deep file preview, failed non-debug launch cleanup, `/proc` safety & plugin diagnostics rollback** (`ThemePalettes.cpp`, `SearchEverywhereEngine.cpp`, `MainWindowLaunch.cpp`, `CheckpointDialog.cpp`, `PluginDiagnosticsStore.cpp`, `D-055`, `D-080`, `D-081`, `D-082`, `D-087`):
  - Consolidated `ThemePalettes` IDs, polarity (`solarized_dark` dark, `paper_nord` light), display names, and swatches into one descriptor table (`D-055`); applied snippet line/byte caps starting at `startLine` in `SearchEverywhereEngine::loadFilePreviewSnippet()` (`D-080`); handled `errorOccurred`/`waitForStarted() == false` in `MainWindow::launchTargetWithoutDebugger()` to clean up `m_nonDebugRunProcess` and reset telemetry to `"IDLE"` (`D-081`); returned `SafetyLevel::NotEvaluated` when `/proc/<pid>/fd` or `/proc/<pid>/maps` is unreadable (`D-082`); and pre-validated all `items[i].struct_size` with anchor rollback in `PluginDiagnosticsStore::cbSetDiagnostics()` (`D-087`).
- **Verification:** Added headless regression coverage in `tests/core/test_execution_control_core.cpp`, `tests/core/test_config.cpp`, `tests/ui/test_execution_control_integration.cpp`, and `tests/ui/test_ui_viz_and_ux.cpp`.

---

## 5. Workstream P2 — Rendering Hot-Path Performance & Unbounded Memory Caps

- **[RESOLVED] Remove per-paint `refresh_sticky_headers()`** (`src/ui/editor/EditorViewport.{hpp,cpp}`, `D-117`):
  - Removed `refresh_sticky_headers()` from `paint_sticky_headers()`, cached sticky headers keyed on `(bufferRevision, firstVisibleLine, maxStickyLines)`, and refreshed on scroll, buffer edit, resize, font change, or buffer swap.
- **[RESOLVED] Preserve `RegisterViewSimdTree` per-lane SIMD step diffs across rebuilds & opmask toggles** (`src/ui/views/memory/RegisterView.{hpp,cpp}`, `RegisterViewSimdTree.cpp`, `D-118`):
  - Separated per-step raw vector byte baseline advancement (`m_previousVectorBytes` / `m_currentVectorBytes`) from UI-only `rebuildRegisterTree()` calls and merged `miChanged` before building the tree once so per-lane diffs survive `updateFromMiPayloads()`, AVX-512 opmask toggles, and format switches (`f32`/`f64`/`i32`/`i64`/`hex`).
- **[RESOLVED] Fix `LaunchConfigDialog` re-entrant selection corruption & duplicate IDs** (`src/ui/dialogs/project/LaunchConfigDialog.cpp`, `D-119`):
  - Guarded programmatic `m_configList->setCurrentRow()` calls with `QSignalBlocker` in `addNewConfiguration()`, `duplicateSelectedConfiguration()`, and `removeSelectedConfiguration()`, and generated collision-free configuration IDs.
- **[RESOLVED] Debounce/cache breadcrumb updates & lazy buffer text fetch** (`src/ui/EditorTabManager.{hpp,cpp}`, `EditorTabManagerSplits.cpp`, `EditorBreadcrumbBar.{hpp,cpp}`, `D-120`, `D-134`):
  - Moved `m_breadcrumbBar->reloadStyle()` out of `refreshBreadcrumbBar()` to `rehighlightAllTabs()`, short-circuited unchanged `(view, wsRoot, filePath, line, revision, largeFileMode)` refreshes and unchanged `setFocusedPaneInternal()` focus styles, passed a lazy buffer-text fetcher instead of copying `PieceTable` on every cursor move, and compared `largeFileMode ? QString() : bufferText` in `setContext()` so `largeFileMode` hits cache.
- **[RESOLVED] Hoist per-line allocations out of gutter paint loops & clear old buffer anchors** (`EditorGutter.cpp`, `SourceCodeViewGutter.cpp`, `SourceCodeViewExCommands.cpp`, `SourceCodeViewOverlays.cpp`, `D-130`, `D-131`, `D-133`):
  - Removed old buffer breakpoint/logpoint/rank anchors and cleared `m_logpointAnchors` on `EditorGutter::attach_to()` (`D-130`), hoisted `logpoint_lines()` before the visible-line loop (`D-131`), and precomputed per-line `EventPointRegistry` marker and `AnchorStore::by_category(GitDiff)` lookup tables once per `SourceCodeView::lineNumberAreaPaintEvent()` (`D-133`).
- **[RESOLVED] Probe adjacent bytes before copying buffer in `findMatchingBracket()`** (`src/ui/views/editor/SourceCodeEditingHelpers.cpp`, `D-132`):
  - Probed `piece_table().byte_at()` at `byteOffset` and `byteOffset - 1` before calling `engine.text()`, returning early when neither byte is a bracket delimiter.
- **[RESOLVED] Eliminate double-execution & stale dock state** (`InlineFindBarSearch.cpp`, `CommandPaletteDialog.cpp`, `MainWindowDockHeaders.cpp`, `MainWindowDebugger.cpp`, `XrefInspectorDialog.cpp`, `D-135`, `D-136`, `D-138`, `D-164`):
  - Verified unreachable `if (m_sourceView)` branch removed in `InlineFindBarSearch.cpp` (`D-135`), removed duplicate `itemDoubleClicked` connection in `CommandPaletteDialog.cpp` (`D-136`), updated `m_breakpointRankMeta` + persisted metadata on `lineBreakpointToggled` (even for closed files) and refreshed `BreakpointsDockWidget` on editor breakpoint changes (`D-138`), and guarded `m_filterEdit->setText()` with `QSignalBlocker` in `XrefInspectorDialog::setFilterText()` (`D-164`).
- **Cache `LibdwDwarfReader` & `OmpdInspector` target scan** (`MpiQueueAnalyzer.cpp:260` `D-154`, `MainWindowInspection.cpp:234` `D-151`):
  - **Root Cause:** `LibdwDwarfReader(modulePath)` is reconstructed on every callsite lookup (`D-154`), and `OmpdInspector` re-scans target libraries repeatedly (`D-151`).
  - **Fix:** Cache `LibdwDwarfReader` instances keyed by `(modulePath, mtime)` and cache OMPD target probe results per session/binary.
- **Fix `ThemeManager.cpp:134` QSS cache overwrite** (`src/core/managers/ThemeManager.cpp:134`, `D-127`):
  - **Root Cause:** QSS cache entry is overwritten or bypassed due to key/state mismatch.
  - **Fix:** Key the QSS cache by `(themeId, fontSize, reducedMotion)` and avoid redundant stylesheet regeneration.
- **Enforce ring-buffer/history caps (`LCY-5`, 33 sites) & hoist loop `QRegularExpression`s (`PAT-11`, 8 sites):**
  - **Fix:** Cap unbounded `QVector`/`std::vector`/`QStringList` logs, transcripts, and undo/history queues with fixed ring-buffer limits; hoist `QRegularExpression`s inside loops to `static const` objects.

---

## 6. Workstream P3 — Mechanical C++23 & Qt Hygiene Sweep + Investigation Targets

### 6.1 Deterministic Lint Summary (`1,535` Findings across `20` Rule IDs)

| Sweep Group | Rule IDs | Count | Scope & Notes |
| :--- | :--- | :---: | :--- |
| **Macro-safe `min`/`max`** | `HDR-3` | `663` | Parenthesize `(std::min)` / `(std::max)` where Windows/X11 macros could collide, or standardize helper |
| **Container & loop hygiene** | `PAT-7`, `PAT-8`, `PAT-9`, `PAT-12` | `218` | Reserve/emplace, avoid redundant copies, `const auto&` / `std::as_const` (`81`) |
| **Qt-to-STL / modern Qt6** | `DEP-7`, `DEP-5`, `DEP-10`, `DEP-13` | `216` | Replace deprecated Qt5/6 APIs (`QLinkedList`, `qSort`, `QRegExp`, legacy `connect`/`QString` helpers) |
| **Variable initialization** | `VAR-3` | `148` | Prefer direct/uniform initialization over copy-init where flagged |
| **Enum modernization** | `ENM-9`, `ENM-2` | `109` | Add explicit underlying types and scoped `enum class` (**exclude** `include/gridlock/plugin_*.h` ABI v2.0) |
| **Formatting & string args** | `ERR-6` | `63` | Audit `QString::arg()` argument count/placeholder mismatches |
| **Chrono & timeouts** | `TMO-1` | `41` | Use `std::chrono::milliseconds` literals instead of raw integer `ms` timeouts |
| **Unbounded caches / regex** | `LCY-5`, `PAT-11` | `41` | Covered in **Workstream P2** (`33` ring-buffer caps + `8` hoisted `QRegularExpression`s) |
| **Misc patterns & includes** | `PAT-2`, `MDL-5`, `INC-2` | `23` | Minor include ordering, model flags, and pattern cleanups |
| **Getter naming** | `API-5` | `13` | Drop redundant `get*` prefixes on internal C++ getters (**exclude** `include/gridlock/plugin_*.h` ABI v2.0) |

### 6.2 Human-Verification Investigation Targets (`I-001`–`I-010`)

| ID | Target & Question to Verify | Verification Step |
| :--- | :--- | :--- |
| **`I-001`** | `LuaVmRuntime` / `LuaBindings*` reload ordering with active timers & panels | Trace `unload` → `cleanupTrackedUserResources` → `lua_close` under ASan |
| **`I-002`** | **[RESOLVED]** `src/core/hpc/mpir/MpirMessageQueueAdapter.cpp:254` `actual_*` fields | Verified `actual_global_rank`, `actual_tag`, `actual_length`, `process_has_queues`, and `strnlen`-bounded `char[64]` reads in `test_register_simd_and_mpir.cpp` |
| **`I-003`** | `GdbRankCoordinator` shutdown race with active MI readers | Run `stress_soak --mode tsan` across rapid stop/kill cycles |
| **`I-004`** | `VariableTreeModel` lazy child expansion + visualizer override interaction | Inspect `fetchMore()` + `applyVisualizerToNode()` with `QAbstractItemModelTester` |
| **`I-005`** | `DeclarativeUiRegistry` thread safety during async plugin panel updates | Audit all callers of `DeclarativeUiRegistry` from Lua/native plugin worker threads |
| **`I-006`** | `BufferEngine` multi-cursor edit transactions + Tree-sitter incremental reparse | Verify `TSInputEdit` byte/point deltas against `BufferEngine::apply_edits` |
| **`I-007`** | `CheckpointManager` multi-rank GDB checkpoint ID collision | Test simultaneous checkpoints across `>= 4` ranks in `GdbRankCoordinator` |
| **`I-008`** | `ConfigManager::debuggerSettingsPath()` migration from legacy `QSettings` keys | Verify existing user preferences migrate cleanly without data loss |
| **`I-009`** | `MpiQueueAnalyzer` SHM seqlock & `LibdwDwarfReader` latency at 64+ ranks | Profile `ingestSharedMemorySession()` and callsite resolution under load |
| **`I-010`** | `EditorViewport` sticky-header cache invalidation on fold/wrap/font change | Verify cache invalidates on `fontChanged`, `foldChanged`, and `lineCountChanged` |

---

## 7. Release Verification Gates (`v0.15`)

- [ ] **Headless Test Suite:** `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs` (`100%` pass, `0` warnings).
- [ ] **Sanitizer Soak:** `./scripts/stress_soak.sh --mode all --ranks 8 --duration 3600` (`0` ASan/UBSan/TSan diagnostics, bounded `VmHWM`).
- [ ] **File-Size Ceiling:** All C/C++ files under `src/`, `include/`, `plugins/`, and `tests/` remain `< 800` lines (`agent.md`).
- [ ] **Visual & DPI Gate:** Regenerate `docs/screenshots/` via `./scripts/capture_ui.sh --docs` and verify `>= 4.5:1` contrast across all 8 themes.
