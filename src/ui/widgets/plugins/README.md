# Plugin Sidebar Widgets (`src/ui/widgets/plugins/`)

UI widgets supporting optional plugin authoring and inspection tools.

## Contents

- `PluginPlaygroundSidebarWidget.hpp`, `PluginPlaygroundSidebarWidget.cpp`: Sidebar widget for the opt-in Plugin Playground tab (`GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_manager_tests //:plugin_playground_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_manager_tests|plugin_playground_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_manager_tests plugin_playground_tests --print-errorlogs`
