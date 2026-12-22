# Core Input Primitives (`src/core/input/`)

UI-independent key-chord trie matching data structures shared by keyboard dispatchers and Lua/plugin keymaps.

## Contents

- `KeyChordTrie.hpp`, `KeyChordTrie.cpp`: Prefix trie for registering, resolving, and detecting conflicts in multi-stroke key sequences.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `bazel build //...` (compile check; `test_vim_suite`, `test_emacs_mode`, and `editor_vim_correctness_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_vim_suite|test_emacs_mode|editor_vim_correctness_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_vim_suite test_emacs_mode editor_vim_correctness_tests --print-errorlogs`
