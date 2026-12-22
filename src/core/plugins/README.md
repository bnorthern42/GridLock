# GridLock Extensible Plugin Subsystem (`src/core/plugins/`)

## 1. Purpose & C99 Sub-Table Mapping
Assembles the modular pure-C99 `gridlock_host_api_t` (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`) host vtable and coordinates per-plugin registration, execution, and unload cleanup across subdirectories:
- `loader/`: `PluginManager` and `PluginManifestParser` (`gridlock_plugin_init` handshake and SHA-256 trust gates).
- `core_api/`: `CoreApiSubSystem` -> `host->core` (`gridlock_core_api_t`).
- `buffers/`: `BufferExtensionStore` + `VirtualBufferModel` -> `host->buf` (`gridlock_buf_api_t`).
- `keymaps/`: `KeymapTrieEngine` + `CommandRegistry` -> `host->keymap` (`gridlock_keymap_api_t`).
- `autocmds/`: `AutocmdDispatcher` -> `host->autocmd` (`gridlock_autocmd_api_t`).
- `debugger/`, `ui_surfaces/`, `extras/`: Milestone 2 scaffolding (`host->dbg`, `host->ui`, `host->marks_regs`, `host->diag` are `NULL` in Milestone 1).

## 2. Key Classes, Virtual Overrides & Containers
- `IPluginSubsystem`: Polymorphic lifecycle contract (`onPluginLoaded`, `onPluginUnloading`, `clearAll`).
- `PluginHostBridge`: Owns all active subsystems in `std::vector<IPluginSubsystem*>` and builds per-plugin `gridlock_host_api_t` tables bound to `PluginBindingContext`.
- `PluginInstaller` & `PluginVerifier`: Out-of-tree Git/manifest builder and sandboxed C99 binary conformance verifier.

## 3. Thread-Affinity & Lifecycle Guarantees
`PluginHostBridge` lives on the Qt GUI thread while individual subsystems guard shared lookup state with `std::mutex` and marshal UI/timer mutations via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`. Unloading or disabling any plugin invokes `IPluginSubsystem::onPluginUnloading(numericPluginId, pluginId)` in reverse registration order, reclaiming leaked `alloc_bytes` blocks and purging all owned buffers, extmarks, keymaps, commands, timers, and autocmds.

## 4. Integration Boundary
`MainWindow` owns `PluginManager`, binds `PluginHostBridge` to `EditorTabManager`, `SourceCodeView`, `CommandPaletteDialog`, and debugger docks, and leaves `include/gridlock/*.h` strictly pure C99.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:init_lua_loader_tests --test_output=errors` (`plugin_abi_tests`, `plugin_abi_v2_tests`, and `plugin_manager_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_tests|plugin_abi_v2_tests|plugin_manager_tests|init_lua_loader_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_tests plugin_abi_v2_tests plugin_manager_tests init_lua_loader_tests --print-errorlogs`
