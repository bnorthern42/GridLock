# Editor Marks, Registers & Diagnostics Subsystem (`src/core/plugins/extras/`)

## 1. Purpose & C99 Sub-Table Mapping
Milestone 2 scaffolding directory for `gridlock_marks_regs_api_t` and `gridlock_diag_api_t` (`include/gridlock/plugin_editor_extras_api.h`): buffer-local/global Vim-style marks (`a`-`z`, `A`-`Z`), named yank/macro registers, and custom plugin diagnostic namespaces. In Milestone 1, `gridlock_host_api_t::marks_regs` and `gridlock_host_api_t::diag` are initialized to `NULL`.

## 2. Key Classes, Virtual Overrides & Containers
Planned Milestone 2 `MarksRegistersSubSystem` and `DiagnosticsSubSystem` classes implementing `IPluginSubsystem` (`onPluginLoaded`, `onPluginUnloading`, `clearAll`).

## 3. Thread-Affinity & Lifecycle Guarantees
Milestone 2 implementations will guard mark, register, and diagnostic tables with mutexes and purge plugin-published diagnostic namespaces during `onPluginUnloading()`.

## 4. Integration Boundary
Pure-C99 ABI types are declared in `include/gridlock/plugin_editor_extras_api.h`; runtime vtable wiring into `PluginHostBridge`, `SourceCodeView`, and `BuildDiagnosticsDockWidget` is scheduled for Milestone 2.
