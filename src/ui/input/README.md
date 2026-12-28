# UI Input Dispatch (`src/ui/input/`)

Qt widget-layer arbitrary-depth key-sequence dispatcher connecting keyboard events to `KeyBindingManager` / `KeyBindingTrie` and `WhichKeyPopup`.

## Contents

- `KeySequenceDispatcher.hpp`, `KeySequenceDispatcher.cpp` (with `KeyChordDispatcher.hpp` compatibility alias): Unified arbitrary-depth key-sequence state machine powered by `KeyBindingManager` and `WhichKeyPopup`, supporting modifier-only leaders on clean release, Emacs `Ctrl+K`/`Ctrl+A`/`Ctrl+Y` exemptions, text-input/Vim Insert safety, `Esc`/`Backspace`/`Enter` navigation, fast-typist suppression, timeouts, and focus-loss cancellation.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_vim_suite //:test_emacs_mode //:test_which_key_dispatcher //:test_what_key_and_previews --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_vim_suite|test_emacs_mode|test_which_key_dispatcher|test_what_key_and_previews)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_vim_suite test_emacs_mode test_which_key_dispatcher test_what_key_and_previews --print-errorlogs`
