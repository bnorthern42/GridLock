# Ordered & Vetoable Autocmd Dispatcher (`src/core/plugins/autocmds/`)

## 1. Purpose & C99 Sub-Table Mapping
Implements `gridlock_autocmd_api_t` (`host->autocmd`): priority-ordered, glob-filtered, and optionally one-shot event subscriptions (`subscribe`, `unsubscribe`, `clear_group`) across `BufReadPost`, `BufWritePre`, `BufWritePost`, `CursorMoved`, `ModeChanged`, `BuildFinished`, and `ThemeChanged`.

## 2. Key Classes, Virtual Overrides & Containers
- `AutocmdDispatcher` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Maintains `std::array<std::vector<AutocmdHook>, GRIDLOCK_AUTOCMD_EVENT_COUNT>` kept sorted in ascending `(priority, hookId)` order with precompiled `QRegularExpression::wildcardToRegularExpression` pattern matchers.

## 3. Thread-Affinity & Lifecycle Guarantees
Hook registration is mutex-protected; synchronous vetoable events (`BufWritePre`) execute in priority order on the GUI thread so higher-priority hooks setting `*event->veto = true` cancel `SourceCodeView::saveToFile()` before disk I/O while lower-priority hooks observe the veto flag. Asynchronous events (`BuildFinished`) marshal onto the GUI thread via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`.

## 4. Integration Boundary
Wired to `EditorTabManagerPlugins` (`BufReadPost`), `SourceCodeView` (`BufWritePre`, `BufWritePost`, `CursorMoved`), `KeymapTrieEngine` (`ModeChanged`), `MainWindowWorkspace` (`BuildFinished`), and `PluginManager::notifyThemeChanged` (`ThemeChanged`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_abi_v2_tests --test_output=errors` (`plugin_manager_tests` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_v2_tests|plugin_manager_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_v2_tests plugin_manager_tests --print-errorlogs`
