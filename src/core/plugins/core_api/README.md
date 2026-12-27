# Core Services Subsystem (`src/core/plugins/core_api/`)

## 1. Purpose & C99 Sub-Table Mapping
Implements `gridlock_core_api_t` (`host->core`): tracked heap allocation (`alloc_bytes`, `free_bytes`), ANSI/OSC-sanitized structured logging (`log_message`), workstation paths (`get_config_dir`, `get_data_dir`, `get_workspace_root`), workspace trust queries (`is_workspace_trusted`), and non-blocking GUI-thread timer callbacks (`defer_fn`).

## 2. Contents & Key Classes
- `CoreApiSubSystem.hpp`, `CoreApiSubSystem.cpp`:
  - `CoreApiSubSystem` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`):
    - `std::unordered_map<const PluginBindingContext*, std::unordered_set<void*>> m_ownedAllocs` for per-plugin heap tracking.
    - `std::unordered_map<uint64_t, uint32_t> m_activeTimersByToken` cancelling pending `defer_fn` timers on plugin unload.

## 3. Thread-Affinity & Lifecycle Guarantees
All `gridlock_core_api_t` trampolines are thread-safe (`m_allocMutex`, `m_timerMutex`, `noexcept` C++ exception firewall). `defer_fn` marshals execution onto the Qt GUI thread via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` + `QTimer::singleShot` and skips invocation if the owning plugin unloaded before expiration.

## 4. Integration Boundary
Owned by `PluginHostBridge`, queries `ConfigManager` and `WorkspaceSecurityGuard`, and forwards `logMessageReceived` signals to the workstation console.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_abi_tests //:plugin_abi_v2_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_tests|plugin_abi_v2_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_tests plugin_abi_v2_tests --print-errorlogs`
