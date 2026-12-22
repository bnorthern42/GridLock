# Public Headers (`include/`)

Public C99 ABI headers installed for GridLock plugins and external integrations.

## Subdirectories

- `gridlock/`: Frozen-ABI C99 plugin interface headers (`plugin_*.h`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `bazel build //...` (compile check; `plugin_abi_tests`, `plugin_abi_v2_tests`, and `struct_layouts_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_tests|plugin_abi_v2_tests|struct_layouts_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_tests plugin_abi_v2_tests struct_layouts_tests --print-errorlogs`
