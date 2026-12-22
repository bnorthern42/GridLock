# UI Input Dispatch (`src/ui/input/`)

Qt widget-layer multi-stroke key chord dispatcher connecting keyboard events to `KeyChordTrie`.

## Contents

- `KeyChordDispatcher.hpp`, `KeyChordDispatcher.cpp`: Intercepts key sequences, handles mode isolation and timeouts, and triggers WhatKey hints or mapped commands.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_emacs_mode //:test_what_key_and_previews --test_output=errors` (`test_vim_suite` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_vim_suite|test_emacs_mode|test_what_key_and_previews)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_vim_suite test_emacs_mode test_what_key_and_previews --print-errorlogs`
