# Virtual Buffers & Extmarks Subsystem (`src/core/plugins/buffers/`)

## 1. Purpose & C99 Sub-Table Mapping
Implements `gridlock_buf_api_t` (`host->buf`): virtual/scratch buffer tabs (`open_virtual` for `gridlock://...` URIs, `close_buffer`, `find_buffer`, `get_active_buffer`), 0-based `[start, end)` line slices (`get_line_count`, `get_lines`, `set_lines`), cursor/selection queries and mutations (`get_cursor`, `set_cursor`, `get_selection`, `set_selection`), and namespaced extmarks (`create_namespace`, `set_extmark`, `del_extmark`, `clear_namespace`).

## 2. Key Classes, Virtual Overrides & Containers
- `VirtualBufferModel`: Stores `QStringList lines` and `std::map<uint32_t, std::vector<ExtmarkRecord>> extmarksByLine` keyed by 1-based line number for $O(\log L + K)$ viewport queries.
- `BufferExtensionStore` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Owns `std::unordered_map<uint64_t, VirtualBufferModel>` and `QHash<QString, uint64_t>` URI/path indices.

## 3. Thread-Affinity & Lifecycle Guarantees
Guards buffer and extmark maps with `std::mutex` for thread-safe C99 reads/writes and emits Qt signals to update GUI widgets asynchronously when called off-thread. `onPluginUnloading()` closes every virtual buffer owned by the unloading plugin and strips its extmarks from all remaining file buffers.

## 4. Integration Boundary
Bridged to `EditorTabManager` (`EditorTabManagerPlugins.cpp`) and `SourceCodeView` (`highlightCurrentLine`, `lineNumberAreaPaintEvent`, and `paintEvent` using `ThemeManager::activePalette()`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `bazel build //...` (compile check; `plugin_abi_v2_tests` and `test_plugin_buf_engine_bridge` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_v2_tests|test_plugin_buf_engine_bridge)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_v2_tests test_plugin_buf_engine_bridge --print-errorlogs`
