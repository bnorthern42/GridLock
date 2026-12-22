# UI Utilities (`src/ui/utils/`)

Lightweight shared Qt Widgets helpers used across dialogs and `MainWindow`.

## Contents

- `FileDialogHelper.hpp`:
  - Platform-consistent file and directory picker wrappers honoring native dialog settings and offscreen test safety.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:test_file_color_highlight --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_helpers_and_dialogs_tests|test_file_color_highlight)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_helpers_and_dialogs_tests test_file_color_highlight --print-errorlogs`
