# Memory & DWARF Layout Dialogs (`src/ui/dialogs/memory/`)

Memory and DWARF data-layout inspection dialogs.

## Contents

- `StructLayoutDialog.hpp`, `StructLayoutDialog.cpp`:
  - Interactive `pahole`-style DWARF struct layout, alignment padding hole, 64-byte cache-line boundary, and greedy packed reordering dialog backed by `DwarfStructLayoutAnalyzer`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:mem_reg_watch_hardening_tests //:ui_helpers_and_dialogs_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(mem_reg_watch_hardening_tests|ui_helpers_and_dialogs_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir mem_reg_watch_hardening_tests ui_helpers_and_dialogs_tests --print-errorlogs`
