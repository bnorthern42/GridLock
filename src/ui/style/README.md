# Workstation Proxy Style (`src/ui/style/`)

Custom `QProxyStyle` rendering HiDPI vector widget primitives across all dark and light themes.

## Contents

- `WorkstationProxyStyle.hpp`, `WorkstationProxyStyle.cpp`:
  - Renders anti-aliased `15x15` `QPainterPath` checkboxes (`border-radius: 3.5px`, neutral unchecked border, hover highlight, `2px` `:focus` accent ring, checked checkmark, indeterminate dash, and `0.5` disabled contrast) and circular radio buttons (`6px` centered inner dot), independent of `Qt6::Svg`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_appearance_and_terminal_theme //:test_light_themes_and_importer //:test_theme_importer_and_prefs_rollback --test_output=errors` (`test_qtawesome_icons` and `test_theme_icon_search_path` are also registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_appearance_and_terminal_theme|test_light_themes_and_importer|test_qtawesome_icons|test_theme_icon_search_path)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_appearance_and_terminal_theme test_light_themes_and_importer test_qtawesome_icons test_theme_icon_search_path --print-errorlogs`
