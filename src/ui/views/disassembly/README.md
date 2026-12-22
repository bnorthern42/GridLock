# Disassembly, CFG & Decompiler Views (`src/ui/views/disassembly/`)

ELF64 disassembly listing, 2D control-flow graph (`Space`), and pseudo-C decompiler pipeline.

## Contents

- `DisassemblyView.hpp`, `DisassemblyView.cpp`: `AsmSyntaxHighlighter`, `BranchFlowGutter`, `DisassemblyTextEdit`, toolbar construction, and Capstone register read/write hover tooltip / status metadata helpers (`instructionRegisterSummary`, `instructionTooltipText`).
- `DisassemblyViewActions.cpp`: Address/PC tracking, hover tooltip event handling, context menus, byte patching, comments, bookmarks, symbol renames, and theme updates.
- `DisassemblyCfgBuilder.hpp`, `DisassemblyCfgBuilder.cpp`: Stateless disassembly line normalization and basic-block/branch-arc/xref CFG partitioning (`buildDisassemblyCfg` for both structured `DecodedInstruction` streams and text listings).
- `DisassemblyAnalysis.cpp`: 2D `QGraphicsScene` CFG rendering, Manhattan edge routing, and minimap geometry (checked by `tests/ui/test_ui_cohesion.cpp`).
- `DisassemblyDecompiler.cpp`, `DisassemblyDecompilerPasses.cpp`: Instruction lifter, expression simplifier, and control-flow structuring passes.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_light_themes_and_importer //:pointer_graph_and_decompiler_tests --test_output=errors` (`test_disasm_breakpoint_gutter` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_light_themes_and_importer|pointer_graph_and_decompiler_tests|test_disasm_breakpoint_gutter)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_light_themes_and_importer pointer_graph_and_decompiler_tests test_disasm_breakpoint_gutter --print-errorlogs`
