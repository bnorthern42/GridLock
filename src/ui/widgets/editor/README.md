# Editor Auxiliary Widgets (`src/ui/widgets/editor/`)

Compact input bar widgets supporting editor command modes.

## Contents

- `VimExCommandBar.hpp`, `VimExCommandBar.cpp`: Bottom command bar for Vim `:` Ex commands, status info, and error feedback.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_lsp_completion_popup //:test_refactor_editor_integration --test_output=errors` (`test_editor_ui_suite` and `lsp_code_actions_ui_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(lsp_completion_popup_tests|test_refactor_editor_integration|test_editor_ui_suite|lsp_code_actions_ui_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir lsp_completion_popup_tests test_refactor_editor_integration test_editor_ui_suite lsp_code_actions_ui_tests --print-errorlogs`
