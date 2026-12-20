# Editor Services (`src/services/editor/`)

Background and utility services supporting source editing, navigation, formatting, and syntax analysis.

## Contents

- `CodeFormatterService.hpp`, `CodeFormatterService.cpp`: Runs external formatters (`clang-format`, `fprettify`) asynchronously with timeout guards.
- `HeaderSourceSwitcher.hpp`, `HeaderSourceSwitcher.cpp`: Resolves companion header/source files across project layouts and LSP hints.
- `InlineRankLensService.hpp`, `InlineRankLensService.cpp`: Supplies inline per-rank annotation data for source lines.
- `MappedFileLoader.hpp`, `MappedFileLoader.cpp`: Memory-mapped file reader with safe empty/unreadable/missing path handling.
- `TreeSitterService.hpp`, `TreeSitterService.cpp`: Optional tree-sitter AST syntax/outline integration attached to `EditorViewport`.
