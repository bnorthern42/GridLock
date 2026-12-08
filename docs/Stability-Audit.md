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
- **`ActionPipeline::ExecuteLua` failure status reporting** (`D-102`):
  - **Root Cause:** `ExecuteLua` in `ActionPipeline` ignores or misreports Lua execution failures.
  - **Fix:** Propagate `ExecuteLua` errors to `ActionPipeline` status/diagnostics.
- **Verification:** Added headless regression suite `tests/core/test_lua_vm_lifetimes.cpp` (`lua_vm_lifetimes_tests`) covering `add_breakpoint` reload/subscribe-failure tracking, stale & re-entrant async callback handles, buffer-local keymap cleanup/unwind, and nested `runProtectedCall()` watchdog preservation; `D-102` `ActionPipeline::ExecuteLua` status reporting remains pending.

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
- **Remove `std::reverse(deltas)` in `BufferEngine.cpp:552`** (`src/core/editor/BufferEngine.cpp:552`, `D-037`):
  - **Root Cause:** Multi-cursor edits are applied in reverse byte order, then `deltas` are reversed, scrambling incremental listener (Tree-sitter / LSP) edit offsets.
  - **Fix:** Emit or transform listener deltas in the exact sequential order they were applied (or adjust offsets consistently without reversing).
- **Virtual lines projection** (`src/ui/views/editor/SourceCodeViewGutter.cpp:571`, `D-049`):
  - **Root Cause:** `virt_lines` are painted using raw buffer line numbers rather than `buffer_line_to_visual_row()`, misaligning virtual text when folds/wraps are active.
  - **Fix:** Project `virt_lines` through `buffer_line_to_visual_row()`.
- **Split-pane `local_selections()` isolation** (`src/ui/views/editor/SourceCodeView.cpp:445`, `D-050`):
  - **Root Cause:** Split panes share/bleed selection state instead of isolating per-view `local_selections()`.
  - **Fix:** Keep selection/cursor state isolated per `SourceCodeView` pane unless explicitly synced.
- **Breadcrumb leading `/` & Vim/Find/Ex edge cases:**
  - `EditorBreadcrumbBar.cpp:125` (`D-059`): Strip or handle leading `/` cleanly so root/relative breadcrumb segments do not duplicate separators.
  - `VimInputHandler.cpp:418` (`D-065`): Fix `VisualBlock` operators (`d`, `c`, `y`, `>`, `<`) to operate on per-line column slices rather than contiguous byte ranges.
  - `InlineFindBar.cpp:426, 352` (`D-066`, `D-114`): Fix regex vs literal search escaping and UTF-8 byte-to-char offset mapping.
  - `SourceCodeViewExCommands.cpp:218` (`D-089`): Guard `:wq` on unnamed buffers (prompt/error instead of writing an empty path).
  - `BufferExtensionStoreOps.cpp:91` (`D-075`): Guard against `size_t` underflow when computing range lengths or offsets.
- **Verification:** Expand `editor_tests` / `vim_tests` for multi-cursor Tree-sitter deltas, folded `virt_lines`, split-pane selections, `VisualBlock` operators, UTF-8 `InlineFindBar`, and `:wq` on unnamed buffers.

### 4.2 HPC, Slurm, GDB/DAP, MPIR & OMPD
- **0-based vs 1-based rank offset & `FocusedRank` continue state** (`src/ui/mainwindow/MainWindowDebugger.cpp:570`, `D-038`, `D-128`):
  - **Root Cause:** Rank index conversion mixes 0-based internal IDs with 1-based UI spinbox/display values (`D-038`), and `FocusedRank` continue does not update rank run-state consistently (`D-128`).
  - **Fix:** Normalize rank ID conversion at the UI boundary and update `FocusedRank` state transitions on continue.
- **Strict weak ordering in comparators** (`DapCoordinatorRequests.cpp:143` `D-043`, `CommandPaletteDialog.cpp:571` `D-039`):
  - **Root Cause:** `std::sort` comparators can return `true` for equal keys or violate transitivity.
  - **Fix:** Enforce strict weak ordering (`<` with deterministic tie-breakers, `false` on equality).
- **`ompd_get_api_version` ABI signature** (`src/core/hpc/analysis/OmpdInspector.cpp:24`, `D-044`):
  - **Root Cause:** Function pointer signature mismatch with the standard OMPD `ompd_rc_t (*)(ompd_word_t*)` ABI.
  - **Fix:** Match the exact OMPD C ABI signature for `ompd_get_api_version`.
- **Copy-pasted `scancel` handler** (`src/core/hpc/system/LocalSlurmBackend.cpp:467`, `D-072`):
  - **Root Cause:** `scancel` handler reuses/conflicts with another Slurm command handler's logic/arguments.
  - **Fix:** Implement dedicated `scancel` argument construction and exit-status handling.
- **MPIR `"0x0"` substring filter, bucket overwrite, & `actual_*` fields** (`MpiQueueAnalyzer.cpp:173` `D-086`, `MpirMessageQueueAdapter.cpp:254` `I-002`):
  - **Root Cause:** `val.contains("0x0")` rejects valid non-null addresses containing `"0x0"` (e.g. `0x04a0...`) and queue ingestion overwrites buckets (`D-086`); `MpirMessageQueueAdapter` needs verification/population of `actual_source`, `actual_tag`, `actual_length` (`I-002`).
  - **Fix:** Check for exact null pointer representations (`"0x0"`, `"0x0000..."`) instead of substring `contains("0x0")`, merge/key queue buckets without overwrite, and populate `actual_*` fields from MPIR queue records.
- **Command input sanitization & bitfield bounds** (`D-090`, `D-091`, `D-092`, `D-108`, `D-115`, `D-093`):
  - **Root Cause:** Unescaped/unsanitized expressions or paths passed to GDB MI, DWARF/objdump, `gnuplot`, or `man` subprocesses; unchecked bitfield shift/width bounds (`D-093`).
  - **Fix:** Quote/escape MI arguments, pass process arguments via `QProcess::start(program, QStringList)` without shell interpolation, validate symbol/page names, and clamp bitfield offsets/widths to `<= 64`.
- **Verification:** Unit tests in `tests/hpc/` covering MPIR non-null `0x0...` addresses, `actual_*` fields, strict-weak-ordering comparators, `scancel`, and MI/subprocess argument escaping.

### 4.3 Execution Control & Settings Consistency
- **Per-rank GDB checkpoint ID eviction** (`src/core/hpc/gdb/CheckpointManager.cpp:37`, `D-013`):
  - **Root Cause:** Checkpoint IDs collide or evict across ranks when tracked globally instead of per-rank.
  - **Fix:** Key checkpoint IDs by `(rankId, checkpointId)` and evict per-rank.
- **EventPoint serialization, `BP-001` collision, & catchpoints** (`EventPointSerializer.cpp:164, 182` `D-053`, `D-088`, `D-054`, `D-040`):
  - **Root Cause:** Missing schema validation & ID remapping on import (`D-053`, `D-088`), `BP-001` ID collision on reload (`D-054`), and incomplete `CatchpointSpec` mapping (`D-040`).
  - **Fix:** Validate JSON/YAML schema fields, remap imported IDs past `maxExistingId`, advance the ID counter past loaded `BP-xxx` IDs, and map all `CatchpointSpec` variants uniformly.
- **Rank-range overflow & `m_breakpointExtras` invalidation** (`D-084`, `D-123`):
  - **Root Cause:** Unbounded rank-range parsing (`a-b`) can overflow/OOM (`D-084`), and `m_breakpointExtras` retains stale entries after breakpoint removal (`D-123`).
  - **Fix:** Bound parsed rank ranges against `[0, maxRanks)` and prune `m_breakpointExtras` on breakpoint deletion/clear.
- **Unify `ConfigManager::debuggerSettingsPath()` across all `QSettings` readers/writers** (`D-073`, `D-076`, `D-083`, `D-106`):
  - **Root Cause:** Multiple call sites construct ad-hoc `QSettings` paths instead of `ConfigManager::debuggerSettingsPath()`, causing preference drift.
  - **Fix:** Route all debugger settings readers/writers through `ConfigManager::debuggerSettingsPath()`.
- **Verification:** Round-trip tests for `CheckpointManager`, `EventPointSerializer`, rank-range bounds, and `ConfigManager::debuggerSettingsPath()`.

---

## 5. Workstream P2 — Rendering Hot-Path Performance & Unbounded Memory Caps

- **Remove per-paint `refresh_sticky_headers()`** (`src/ui/editor/EditorViewport.cpp:538`, `D-117`):
  - **Root Cause:** `paint_sticky_headers()` calls `refresh_sticky_headers()` on every `paintEvent`, recomputing scopes on every frame.
  - **Fix:** Compute sticky headers only on scroll, buffer edit, or fold change; keep `paint_sticky_headers()` read-only.
- **Fix `RegisterViewSimdTree` double-rebuild erasing SIMD lane diffs** (`src/ui/views/memory/RegisterViewSimdTree.cpp:187`, `D-118`):
  - **Root Cause:** Tree is rebuilt twice in one update cycle, wiping out previous-value state used to highlight changed SIMD lanes.
  - **Fix:** Preserve previous lane values across a single rebuild pass.
- **Debounce/cache breadcrumb updates** (`src/ui/EditorTabManagerSplits.cpp:79`, `D-120`, `D-134`):
  - **Root Cause:** Rapid cursor/tab switches trigger redundant filesystem/symbol breadcrumb rebuilds.
  - **Fix:** Debounce breadcrumb updates (`~50 ms`) and cache unchanged file/symbol paths.
- **Hoist per-line allocations out of gutter paint loops** (`EditorGutter::paintEvent()` `D-131`, `SourceCodeViewGutter.cpp:578` `D-133`):
  - **Root Cause:** `QString` / `QFontMetrics` / `QBrush` allocations occur inside per-visible-line paint loops.
  - **Fix:** Reuse pre-allocated scratch buffers, cached pens/brushes, and precomputed `QFontMetrics` outside the loop.
- **Probe adjacent bytes before copying buffer** (`src/ui/views/editor/SourceCodeEditingHelpers.cpp:202`, `D-132`):
  - **Root Cause:** Copies full buffer/line text before checking adjacent delimiter/whitespace characters.
  - **Fix:** Probe adjacent bytes directly via buffer offset accessors before allocating/copying.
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
| **`I-002`** | `src/core/hpc/analysis/MpirMessageQueueAdapter.cpp:254` `actual_*` fields | Verify `actual_source`, `actual_tag`, `actual_length` extraction against MPICH/OpenMPI MPIR structs |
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
