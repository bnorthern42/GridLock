# Global Lua Configuration (`src/core/config/`)

Loader and declarative settings binding layer for `<config_dir>/init.lua` user customizations and distributions.

## Contents

- `InitLuaLoader.hpp`, `InitLuaLoader.cpp`: Discovers and runs `init.lua` in a sandboxed Lua VM with modular `require(...)` path resolution, watchdog limits, and safe-mode skipping (`--no-init-lua`).
- `InitLuaSettings.cpp`: Validates and applies `gridlock.set(...)` / `gridlock.settings(...)` keys into `ConfigManager` with warnings for invalid types or unknown keys.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:config_tests //:layout_profiles_tests --test_output=errors` (`launch_config_tests` and `build_profiles_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(config_tests|layout_profiles_tests|launch_config_tests|build_profiles_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir config_tests layout_profiles_tests launch_config_tests build_profiles_tests --print-errorlogs`
