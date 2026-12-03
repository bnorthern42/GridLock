# Workstation UI Surfaces Subsystem (`src/core/plugins/ui_surfaces/`)

## 1. Purpose & C99 Sub-Table Mapping
Implements `gridlock_ui_api_t` (`host->ui`, defined in `include/gridlock/plugin_ui_api.h`): declarative `table`/`tree`/`text`/`custom_buffer` panels (`create_panel`, `close_panel`, `update_panel_rows`), anchored floating popups (`open_popup`, `close_popup`), status-bar segments (`set_status_segment`, `remove_status_segment`), non-blocking input prompts (`prompt_input`), toasts, editor navigation, theme palette queries, and structured events without requiring plugins to link Qt6 headers.

## 2. Key Classes, Virtual Overrides & Containers
- `PluginPanelModel` (`QAbstractItemModel`): Backs `table`, `tree`, and `text` panels via owned `PanelNode` trees with semantic color token resolution and tooltip support.
- `DeclarativeUiRegistry` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Stores `std::unordered_map<uint64_t, ManagedPanel>`, `std::unordered_map<uint64_t, DeclarativePopupSpec>`, `QHash<QString, DeclarativeStatusSegment>`, and `std::unordered_map<uint64_t, PendingPrompt>` guarded by `std::mutex`.

## 3. Thread-Affinity & Lifecycle Guarantees
All C99 callbacks are mutex-protected and `noexcept`; `update_panel_rows` marshals `QAbstractItemModel` resets onto the Qt GUI thread via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` when invoked off-thread. `onPluginUnloading()` cancels pending prompt callbacks and emits `panelClosed`, `popupClosed`, and `statusSegmentRemoved` so `MainWindow` destroys all mounted widgets immediately.

## 4. Integration Boundary
Owned by `PluginHostBridge` (`api.ui`) and rendered by `MainWindowPluginSurfaces.cpp` inside `#BottomConsoleTabs`, right-rail dock widgets, anchored editor overlays, and `QStatusBar`, routing all colors through `ThemeManager::activePalette()` with `pt` font sizes.
