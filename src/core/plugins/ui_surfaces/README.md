# Workstation UI Surfaces Subsystem (`src/core/plugins/ui_surfaces/`)

## 1. Purpose & C99 Sub-Table Mapping
Milestone 2 scaffolding directory for `gridlock_ui_api_t` (`include/gridlock/plugin_ui_api.h`): modal dialogs, input prompts, toasts, nested menu actions, status-bar items, context-menu surfaces, theme palette queries, and report panels. In Milestone 1, `gridlock_host_api_t::ui` is initialized to `NULL`.

## 2. Key Classes, Virtual Overrides & Containers
Planned Milestone 2 `UiSurfacesSubSystem` implementing `IPluginSubsystem` (`onPluginLoaded`, `onPluginUnloading`, `clearAll`) backed by the UI registration models in `src/core/plugins/PluginUiModels.hpp`.

## 3. Thread-Affinity & Lifecycle Guarantees
Milestone 2 UI surface callbacks will marshal widget creation and modal prompts onto the Qt GUI thread and automatically remove menus, status items, and report panels on `onPluginUnloading()`.

## 4. Integration Boundary
Pure-C99 ABI types are declared in `include/gridlock/plugin_ui_api.h`; runtime vtable wiring into `PluginHostBridge`, `MainWindowPlugins`, and `PluginReportDockWidget` is scheduled for Milestone 2.
