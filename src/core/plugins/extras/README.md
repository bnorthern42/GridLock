# Editor Marks, Registers & Diagnostics Subsystem (`src/core/plugins/extras/`)

## 1. Purpose & C99 Sub-Table Mapping
Implements `gridlock_marks_regs_api_t` and `gridlock_diag_api_t` (`include/gridlock/plugin_editor_extras_api.h`), providing Vim/Emacs-style cross-file marks (`a`-`z`, `A`-`Z`, `0`-`9`), named registers (`a`-`z`, `A`-`Z`, `0`-`9`, `"`, `+`, `*`, `_`, `/`, `-`), and namespaced custom plugin diagnostics (`set_diagnostics`, `clear_diagnostics`).

## 2. Contents & Key Classes
- `MarksAndRegistersStore.hpp`, `MarksAndRegistersStore.cpp`:
  - `MarksAndRegistersStore` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Stores `PluginMarkRecord` (tracked via `AnchorStore` so coordinates survive edits) and named register entries keyed by character with automatic buffer URI lookup via `BufferExtensionStore`.
- `PluginDiagnosticsStore.hpp`, `PluginDiagnosticsStore.cpp`:
  - `PluginDiagnosticsStore` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Stores sanitized `AnchorStore`-tracked `PluginDiagnosticRecord` / `PluginFileDiagnosticRecord` entries in buckets keyed by `(bufferId, nsId)`.

## 3. Thread-Affinity & Lifecycle Guarantees
Both stores guard internal containers with `std::mutex`, validate C99 `struct_size` fields and UTF-8 lengths defensively, and purge all plugin-owned marks, registers, and diagnostic namespaces automatically during `onPluginUnloading()` so disabling or unloading a plugin leaves zero dangling markers or diagnostics.

## 4. Integration Boundary
Wired into `PluginHostBridge` (`gridlock_host_api_t::marks_regs` and `gridlock_host_api_t::diag`), `SourceCodeView` (theme-aware `WaveUnderline` squiggles, hover tooltips, and gutter severity dots via `ThemeManager::activePalette()`), `EditorTabManagerPlugins` (live editor repaints on `diagnosticsChanged`), and `BuildDiagnosticsDockWidget` via `MainWindowPluginSurfaces` (non-LSP static-analysis rows synchronized on `allDiagnosticsChanged`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_abi_v2_tests //:plugin_manager_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_v2_tests|plugin_manager_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_v2_tests plugin_manager_tests --print-errorlogs`
