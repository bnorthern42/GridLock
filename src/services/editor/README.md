# Editor Services (`src/services/editor/`)

Background and utility services supporting source editing, navigation, formatting, and syntax analysis.

## Contents

- `CodeFormatterService.hpp`, `CodeFormatterService.cpp`: Runs external formatters (`clang-format`, `fprettify`) asynchronously with timeout guards.
- `HeaderSourceSwitcher.hpp`, `HeaderSourceSwitcher.cpp`: Resolves companion header/source files across project layouts and LSP hints.
- `InlineRankLensService.hpp`, `InlineRankLensService.cpp`: Supplies inline per-rank annotation data for source lines.
- `MappedFileLoader.hpp`, `MappedFileLoader.cpp`: Memory-mapped file reader with safe empty/unreadable/missing path handling.
- `TreeSitterService.hpp`, `TreeSitterService.cpp`, `TreeSitterLexer.cpp`: Asynchronous syntax highlighting worker service attached to `EditorViewport` (`TreeSitterService.cpp`) and cluster-safe lexical highlighters for C/C++, Fortran, Lua, Assembly, and Markdown (`TreeSitterLexer.cpp`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `bazel build //...` (compile check; `test_editor_services_suite` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_editor_services_suite$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_editor_services_suite --print-errorlogs`
