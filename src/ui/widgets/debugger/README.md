# Debugger Control Widgets (`src/ui/widgets/debugger/`)

Specialized editor widgets for configuring debugger event-point actions.

## Contents

- `ActionPipelineEditorWidget.hpp`, `ActionPipelineEditorWidget.cpp`: Configures ordered breakpoint/event-point actions, including parameterized Lua scripts and variable quick-pickers.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests --test_output=errors` (`test_execution_control_ui` and `ui_tests_part1`..`4` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_helpers_and_dialogs_tests|test_execution_control_ui)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_helpers_and_dialogs_tests test_execution_control_ui --print-errorlogs`
