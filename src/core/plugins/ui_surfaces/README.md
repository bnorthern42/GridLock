# Workstation UI Surfaces Subsystem (`src/core/plugins/ui_surfaces/`)

## 1. Purpose & C99 Sub-Table Mapping
Implements `gridlock_ui_api_t` (`host->ui`, defined in `include/gridlock/plugin_ui_api.h`): declarative `table`/`tree`/`text`/`custom_buffer`/`canvas` panels (`create_panel`, `close_panel`, `update_panel_rows`, `canvas_submit_commands`, `canvas_blit_scalar_grid`, `canvas_blit_rgba`, `canvas_set_click_handler`), floating popup overlays (`GRIDLOCK_PANEL_DOCK_POPUP` and `open_popup`/`close_popup`), status-bar segments (`set_status_segment`, `remove_status_segment`), non-blocking input prompts (`prompt_input`), toasts, editor navigation, theme palette queries, and structured events without requiring plugins to link Qt6 headers.

## 2. Contents & Key Classes
- `PluginPanelModel.hpp`, `PluginPanelModel.cpp`:
  - `PluginPanelModel` (`QAbstractItemModel`, `PluginPanelRowData`): Backs `table`, `tree`, and `text` panels via owned `PanelNode` trees with semantic color token resolution and tooltip support.
- `PluginCanvasWidget.hpp`, `PluginCanvasWidget.cpp`:
  - `PluginCanvasWidget` (`QWidget`, compiled in `gridlock_ui`): Pure Qt6 `QPainter` + `QImage` retained-mode 2D vector, heatmap, and RGBA pixel-blit widget with wheel zoom, middle/right-drag pan, double-click reset, live cursor/cell/value readout, theme-aware styling via `ThemeManager::activePalette()`, and left-click coordinate callback dispatch.
- `DeclarativeUiRegistry.hpp`, `DeclarativeUiRegistry.cpp`, `DeclarativeUiCanvas.cpp`:
  - `DeclarativeUiRegistry` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Stores managed panels, profile datasets (`PluginProfileSpan`, `PluginProfileDataset`), anchored popups, status segments, and non-blocking prompts guarded by `std::mutex`; `DeclarativeUiCanvas.cpp` implements 256-entry colormap LUTs (`VIRIDIS`/`PLASMA`/`COOLWARM`/`GRAYSCALE`), RGBA/scalar blitting, retained draw lists, and canvas input dispatch.

## 3. Thread-Affinity & Lifecycle Guarantees
All C99 callbacks are mutex-protected and `noexcept`; `update_panel_rows` marshals `QAbstractItemModel` resets onto the Qt GUI thread via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` when invoked off-thread. `onPluginUnloading()` cancels pending prompt callbacks, clears canvas click handlers and backing `QImage` buffers, and emits `panelClosed`, `popupClosed`, and `statusSegmentRemoved` so `MainWindow` destroys all mounted docked widgets and `Qt::Tool` floating dialogs immediately.

## 4. Integration Boundary
Owned by `PluginHostBridge` (`api.ui`) and rendered by `src/ui/mainwindow/MainWindowPluginSurfaces.cpp` inside `#BottomConsoleTabs`, right-rail dock widgets, non-modal `Qt::Tool` floating overlays (`GRIDLOCK_PANEL_DOCK_POPUP`), anchored editor popups, and `QStatusBar`, routing all colors through `ThemeManager::activePalette()` with `pt` font sizes.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_abi_v2_tests //:plugin_manager_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_v2_tests|plugin_manager_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_v2_tests plugin_manager_tests --print-errorlogs`
