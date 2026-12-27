# Debugger & MPI Inspection Subsystem (`src/core/plugins/debugger/`)

## 1. Purpose & C99 Sub-Table Mapping
Implements `gridlock_dbg_api_t` (`host->dbg`, defined in `include/gridlock/plugin_dbg_api.h`): rank telemetry (`active_rank`, `rank_count`, `rank_state`), GUI-marshaled asynchronous GDB/MI dispatch (`send_mi_async`), custom regex variable type visualizers (`register_type_visualizer`, `unregister_type_visualizer`), and custom per-rank badge overrides (`set_rank_badge`, `clear_rank_badge`).

## 2. Contents & Key Classes
- `DebuggerExtensionRegistry.hpp`, `DebuggerExtensionRegistry.cpp`:
  - `DebuggerExtensionRegistry` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Implements `gridlock_dbg_api_t` rank telemetry, async MI dispatch, expression evaluation, memory I/O, type queries, and `RankBadgeOverride` state guarded by `std::mutex`, emitting `rankBadgesChanged()`.
- `DebuggerExtensionExecution.cpp`:
  - Execution Control Center ABI callbacks (`query_event_points`, `add_event_point`, timepoint/checkpoint queries, and breakpoint/execution control dispatch) for `DebuggerExtensionRegistry`.
- `TypeVisualizerBridge.hpp`, `TypeVisualizerBridge.cpp`:
  - `TypeVisualizerBridge` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Stores priority-sorted `std::vector<RegisteredTypeVisualizer>` entries with compiled `QRegularExpression` matchers and produces `EvaluatedTypeVisualization` / `VisualizerChildRow` trees, emitting `visualizersChanged()`.

## 3. Thread-Affinity & Lifecycle Guarantees
All C99 trampolines are thread-safe and exception-guarded (`noexcept`). `send_mi_async` marshals MI command execution and reply callbacks onto the Qt GUI thread via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` with bounded timeouts. `onPluginUnloading()` cancels pending MI requests and automatically purges every rank badge and type visualizer owned by the unloading plugin.

## 4. Integration Boundary
Owned by `PluginHostBridge` (`api.dbg`) and wired into `VariablesDockWidget` / `VariableTreeModel` (custom summary and expandable child rows), `ServerRackView` (theme-aware rank badge overrides), and `MainWindowDebugger` / `MainWindowLifecycle` / `PluginManager` (`DebugLaunchPre`, `DebugSessionStart`, `RankStopped`, `BreakpointHit`, and `FinalizeDetected` autocmds).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_abi_v2_tests //:plugin_manager_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_v2_tests|plugin_manager_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_v2_tests plugin_manager_tests --print-errorlogs`
