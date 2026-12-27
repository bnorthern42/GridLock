# Plugin Loader & Manifest Subsystem (`src/core/plugins/loader/`)

## 1. Purpose & C99 Sub-Table Mapping
Discovers shared-library plugins (`.so`, `.dylib`, `.dll`), enforces workspace SHA-256 trust prior to `dlopen`, resolves `GRIDLOCK_PLUGIN_INIT_SYMBOL` (`"gridlock_plugin_init"`), validates `gridlock_plugin_descriptor_t` (`0x00020000u` and `struct_size`), and orchestrates hot-reload/unload cleanup across `PluginHostBridge`.

## 2. Contents & Key Classes
- `PluginManager.hpp`, `PluginManager.cpp`, `PluginDiscovery.cpp`:
  - `PluginManager` (`QObject`): Owns `PluginHostBridge`, `std::vector<ActivePluginHandle>`, monotonic `numericPluginId` assignment, `QVector<LoadedPluginInfo>` (`PluginScope`), and a serialized `QQueue<PendingStopEvent>` FIFO for `on_rank_stopped`; `PluginDiscovery.cpp` implements directory scanning, manifest matching, and trust-origin discovery.
- `PluginManifestParser.hpp`, `PluginManifestParser.cpp`:
  - `PluginManifest` (`PluginManifestEntry`, `PluginLockEntry`, `PluginLockFileInspection`): Stateless multi-forge Git URL validator, `plugins.toml` parser, and user-global `plugins-lock.toml` SHA-256 provenance manager.

## 3. Thread-Affinity & Lifecycle Guarantees
Runs on the GUI thread with `ScopedCallbackDepth` re-entrancy guards so `unloadAll()` or `discoverAndLoad()` triggered mid-callback defers safely until callback depth reaches zero. Untrusted workspace `.so` files are hashed before `QLibrary::load()` so ELF `.init_array` constructors never execute without user approval.

## 4. Integration Boundary
Consumed by `MainWindowPlugins`, `PluginSettingsPage`, and `PluginInstaller`; delegates all C99 vtable construction and per-subsystem resource sweeping to `PluginHostBridge`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_abi_v2_tests //:plugin_manager_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_manager_tests|plugin_abi_v2_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_manager_tests plugin_abi_v2_tests --print-errorlogs`
