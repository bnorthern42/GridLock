# Core Input Primitives (`src/core/input/`)

UI-independent key-chord trie matching data structures shared by keyboard dispatchers and Lua/plugin keymaps.

## Contents

- `KeyChordTrie.hpp`, `KeyChordTrie.cpp`: Compatibility facade delegating multi-stroke chord storage, defaults, and evaluation directly to `src/core/keybindings/KeyBindingTrie`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_vim_suite //:test_emacs_mode //:editor_vim_correctness_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_vim_suite|test_emacs_mode|editor_vim_correctness_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_vim_suite test_emacs_mode editor_vim_correctness_tests --print-errorlogs`
