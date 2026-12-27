# UI Utilities (`src/ui/utils/`)

Lightweight shared Qt Widgets helpers used across dialogs, docks, editor tabs, and `MainWindow`.

## Contents

- `FileDialogHelper.hpp`:
  - Workspace-scoped file/directory picker wrappers honoring native dialog settings and offscreen test safety, plus dynamic ELF section ribbon helpers.
- `DockPanelIcons.hpp`, `DockPanelIcons.cpp`:
  - Theme-aware monochrome `@2x` HiDPI vector icon factory for docks, bottom panels, parallel runtime views, and `View -> Docks & Panels`.
- `FileColorHighlightUi.hpp`, `FileColorHighlightUi.cpp`:
  - Shared UI helpers for optional file/folder color highlighting: tinted editor tabs, `Highlight Color` context submenu, and color-rule management dialog.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:test_file_color_highlight --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_helpers_and_dialogs_tests|test_file_color_highlight)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_helpers_and_dialogs_tests test_file_color_highlight --print-errorlogs`
