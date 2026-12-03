# Debugger & MPI Inspection Subsystem (`src/core/plugins/debugger/`)

## 1. Purpose & C99 Sub-Table Mapping
Milestone 2 scaffolding directory for `gridlock_dbg_api_t` (`include/gridlock/plugin_dbg_api.h`): multi-rank expression evaluation, target memory reads/writes, breakpoints, DWARF type/contiguous-range inspection, and typed variable actions. In Milestone 1, `gridlock_host_api_t::dbg` is initialized to `NULL`.

## 2. Key Classes, Virtual Overrides & Containers
Planned Milestone 2 `DebuggerPluginSubSystem` implementing `IPluginSubsystem` (`onPluginLoaded`, `onPluginUnloading`, `clearAll`) with per-plugin breakpoint and variable-action containers.

## 3. Thread-Affinity & Lifecycle Guarantees
Milestone 2 callbacks will marshal synchronous GDB/MI and DAP requests onto the `GdbRankCoordinator` thread with bounded timeouts and purge plugin-owned breakpoints on `onPluginUnloading()`.

## 4. Integration Boundary
Pure-C99 ABI types are declared in `include/gridlock/plugin_dbg_api.h`; runtime vtable wiring into `PluginHostBridge` and `GdbRankCoordinator` is scheduled for Milestone 2.
