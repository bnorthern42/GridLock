# Native C99 Plugin Subsystem (`src/core/plugins/`)

Runtime plugin discovery, manifest/lockfile management, SHA-256 verification, source installation, and frozen C99 ABI v1.x host bridge.

## Contents

- `PluginManager.hpp`, `PluginManager.cpp`:
  - Discovers `.so`/`.dylib`/`.dll` plugins under `~/.config/gridlock/plugins/` and `<workspace>/.gridlock/plugins/`.
  - Validates the frozen C99 ABI (`include/gridlock/plugin_api.h`), enforces global and workspace enablement, and dispatches lifecycle/stop callbacks.
- `PluginHostBridge.hpp`, `PluginHostBridge.cpp`, `PluginHostBridgeUi.cpp`, `PluginUiModels.hpp`:
  - Implements `GridLockHostApi` against `GdbRankCoordinator` and UI shell delegates: thread-safe marshaling, memory reads/writes, PCRE2-bounded scanning, menus, toasts, dialogs, status items, annotations, and report panels.
- `PluginManifest.hpp`, `PluginManifest.cpp`:
  - Parses and writes `plugins.toml` declarations and `plugins-lock.toml` SHA-256 / commit pins.
- `PluginInstaller.hpp`, `PluginInstaller.cpp`:
  - Normalizes repository specs, stages shell-free `QProcess` clones/builds (Meson, CMake, Make, single-file), and atomically installs shared libraries.
- `PluginVerifier.hpp`, `PluginVerifier.cpp`:
  - Verifies plugin binary SHA-256 digests and workspace trust approvals prior to `QLibrary::load()`.

## Verification

- Run `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_tests plugin_manager_tests plugin_host_bridge_tests plugin_manifest_tests plugin_installer_tests --print-errorlogs`.
