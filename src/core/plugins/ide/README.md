# ABI v2.2 IDE Provider Subsystem (`src/core/plugins/ide/`)

Implements `gridlock_ide_api_t` (`host->ide`, defined in `include/gridlock/plugin_ide_api.h`), bridging pure-C99 native plugins into GridLock's 7 IDE extension registries with workspace-trust enforcement, built-in ID hijack protection, path-containment validation, and deterministic pre-`dlclose()` teardown.

## Contents

- `PluginIdeProviderRegistry.hpp`, `PluginIdeProviderRegistry.cpp`:
  - `PluginIdeProviderRegistry` (`QObject`, implements `IPluginSubsystem`): owns per-plugin registration handles, validates descriptors and trust boundaries, registers LSP server profiles, formatters, and file-tree icons (with static SVG sanitization), and tears down all 7 categories deterministically in `onPluginUnloading()` and `clearAll()`.
- `PluginIdeBuildAndRefactorAdapters.cpp`:
  - Host C++ adapters wrapping pure-C99 `gridlock_build_provider_desc_t` onto `IBuildSystemProvider` (with argv-only enforcement and `IProcessRunner` tool probing) and `gridlock_refactor_provider_desc_t` onto `ILanguageRefactorProvider` / `IRefactorAction` (with `ActionInputSpec`, `canonicalActionIntent`, and `RefactorValidator` / workspace-containment checks).
- `PluginIdeLangMetadataAndDiag.cpp`:
  - Registration, built-in ID collision rejection, and host-owned sink validation for ABI v2.2 Hook 6 (`register_language_metadata` -> `PluginLanguageMetadataStore`) and Hook 7 (`register_diagnostic_parser` -> `PluginDiagnosticParserStore`), rejecting traversal and control-byte diagnostic paths.

## Architecture

Arrows below show registration routing from `gridlock_ide_api_t` into GridLock's core and QtCore bridge registries.

```mermaid
flowchart LR
  C99["C99 Plugin (host->ide)"] --> Reg["PluginIdeProviderRegistry"]
  Reg --> Build["BuildSystemRegistry"]
  Reg --> Ref["RefactorRegistry"]
  Reg --> Lsp["PolyglotLspClient"]
  Reg --> Stores["PluginFormatterStore & PluginFileIconStore"]
  Reg --> LangStores["PluginLanguageMetadataStore & PluginDiagnosticParserStore"]
```

## Expected Behavior & Invariants

- Untrusted `PluginBindingContext` instances (`!workspaceTrusted` or `shuttingDown`) are denied with `GRIDLOCK_ERR_PERMISSION_DENIED` on every `register_*` hook.
- Built-in IDs (e.g. `meson`, `cmake`, `cpp`, `fortran`, `clangd`, `clang-format`, `gcc`, `rustc`) cannot be hijacked by plugins.
- On `onPluginUnloading()`, all 7 registries purge owned entries and invoke optional `destroy_user_data` callbacks strictly prior to `dlclose()`.

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_plugin_abi_v22_ide_hooks //:test_plugin_language_pack_c99 --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_plugin_abi_v22_ide_hooks|test_plugin_language_pack_c99)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_plugin_abi_v22_ide_hooks test_plugin_language_pack_c99 --print-errorlogs`
