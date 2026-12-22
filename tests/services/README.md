# Editor Services Tests (`tests/services/`)

Offscreen tests for AST outlines, inline rank lens, sticky scope headers, tree-sitter, and large-file performance.

## Contents

- `test_editor_services_suite_main.cpp`: Shared test runner entry point for editor service tests.
- `test_ast_outline_and_selection.cpp`: Tests AST symbol outline extraction and selection helpers.
- `test_inline_rank_lens.cpp`: Tests inline per-rank annotation formatting and updates.
- `test_sticky_scope_headers.cpp`: Tests sticky scope header tracking and visibility.
- `test_treesitter_service.cpp`: Tests optional tree-sitter service integration.
- `test_large_file_performance.cpp`: Verifies responsive loading and layout on large files.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `bazel build //...` (compile check; `test_editor_services_suite` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_editor_services_suite$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_editor_services_suite --print-errorlogs`
