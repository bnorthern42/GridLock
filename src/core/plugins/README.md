# GridLock Extensible Plugin Subsystem (`src/core/plugins/`)

## 1. Purpose & C99 ABI v2.2 Sub-Table Mapping
Assembles the modular pure-C99 `gridlock_host_api_t` (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020002u`) host vtable and coordinates per-plugin registration, execution, and deterministic pre-`dlclose()` unload cleanup across all 13 `IPluginSubsystem` implementations.

## 2. Contents
- `IPluginSubsystem.hpp`: Polymorphic lifecycle contract (`onPluginLoaded`, `onPluginUnloading`, `clearAll`) implemented by every plugin host subsystem.
- `PluginHostBridge.hpp`, `PluginHostBridge.cpp`: Owns all active subsystems and constructs per-plugin `gridlock_host_api_t` vtables bound to `PluginBindingContext`.
- `PluginUiModels.hpp`: Heap-owned `PluginBindingContext` and host UI surface registration models (`RegisteredVariableAction`, `RegisteredCommandAction`, status/annotation/report/profile records).
- `PluginIdeBridgeStores.hpp`, `PluginIdeBridgeStores.cpp`: QtCore-only thread-safe bridge stores (`PluginFormatterStore`, `PluginFileIconStore`) avoiding circular dependencies between `gridlock_plugins` and `gridlock_ui`.
- `PluginLanguagePackStores.hpp`, `PluginLanguagePackStores.cpp`: QtCore-only thread-safe bridge stores (`PluginLanguageMetadataStore`, `PluginDiagnosticParserStore`) bridging ABI v2.2 language metadata and line-oriented diagnostic parsers into `CompilerDiagnosticParser`, `SearchEverywhereEngine`, `ProjectLanguageDetector`, and `ProjectExplorerFiltering`.
- `PluginInstaller.hpp`, `PluginInstaller.cpp`, `PluginInstallerLua.hpp`, `PluginInstallerLua.cpp`: Asynchronous shell-free multi-forge Git repository cloner, `plugins.toml` manifest sync, build-system detector, and compiler-free Lua plugin installer.
- `PluginVerifier.hpp`, `PluginVerifier.cpp`: Sandboxed post-build and CLI (`--verify-plugin`) C99 ABI v2.x conformance, descriptor, lifecycle, and leak verifier.
- Subdirectories:
  - [loader/](loader/README.md): `PluginManager`, `PluginDiscovery`, and `PluginManifestParser` (`gridlock_plugin_init` handshake and SHA-256 trust pinning).
  - [core_api/](core_api/README.md): `CoreApiSubSystem` (`host->core`).
  - [buffers/](buffers/README.md): `BufferExtensionStore` (`host->buf`).
  - [keymaps/](keymaps/README.md): `KeymapTrieEngine` + `CommandRegistry` (`host->keymap`).
  - [autocmds/](autocmds/README.md): `AutocmdDispatcher` (`host->autocmd`).
  - [debugger/](debugger/README.md): `DebuggerExtensionRegistry` + `TypeVisualizerBridge` (`host->dbg`).
  - [ui_surfaces/](ui_surfaces/README.md): `DeclarativeUiRegistry`, `PluginPanelModel`, and `PluginCanvasWidget` (`host->ui`).
  - [extras/](extras/README.md): `MarksAndRegistersStore` (`host->marks_regs`) and `PluginDiagnosticsStore` (`host->diag`).
  - `language/`: `LanguageProviderRegistry.{hpp,cpp}` (`host->lang`, ABI v2.2 semantic highlight, injection, fold, and outline providers).
  - [ide/](ide/README.md): `PluginIdeProviderRegistry` (`host->ide`, ABI v2.2 build, refactor, LSP profile, formatter, icon, language metadata, and diagnostic parser hooks).
  - [playground/](playground/README.md): Opt-in `PluginPlaygroundRunner` (`GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND`).

## 3. Architecture

Arrows below show plugin lifecycle and vtable routing from `PluginManager` through `PluginHostBridge` to its subsystems and QtCore bridge stores.

```mermaid
flowchart TD
  PM["PluginManager (loader/)"] --> Bridge["PluginHostBridge"]
  Bridge --> CoreSub["core_api / buffers / keymaps / autocmds"]
  Bridge --> DbgSub["debugger / ui_surfaces / extras / mcp"]
  Bridge --> LangSub["language (LanguageProviderRegistry)"]
  Bridge --> IdeSub["ide (PluginIdeProviderRegistry)"]
  IdeSub --> IdeStores["PluginIdeBridgeStores & PluginLanguagePackStores"]
  IdeSub --> CoreRegs["BuildSystemRegistry / RefactorRegistry / PolyglotLspClient"]
```

## 4. Thread-Affinity & Lifecycle Guarantees
`PluginHostBridge` lives on the Qt GUI thread while individual subsystems guard shared state with `std::mutex` / `std::shared_mutex` and marshal GUI/timer mutations via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`. Unloading or disabling any plugin invokes `IPluginSubsystem::onPluginUnloading(numericPluginId, pluginId)` in reverse registration order strictly before `dlclose()`, reclaiming tracked `alloc_bytes` blocks and purging all owned buffers, extmarks, keymaps, commands, timers, autocmds, UI surfaces, language providers, and IDE hooks.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:init_lua_loader_tests //:plugin_abi_tests //:plugin_abi_v2_tests //:plugin_manager_tests //:test_plugin_abi_v22_ide_hooks //:test_plugin_language_pack_c99 --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_tests|plugin_abi_v2_tests|plugin_manager_tests|init_lua_loader_tests|test_plugin_abi_v22_ide_hooks|test_plugin_language_pack_c99)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_tests plugin_abi_v2_tests plugin_manager_tests init_lua_loader_tests test_plugin_abi_v22_ide_hooks test_plugin_language_pack_c99 --print-errorlogs`
