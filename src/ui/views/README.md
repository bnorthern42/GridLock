# Core Visualization & Editor Views (`src/ui/views/`)

Domain-partitioned primary views for source editing, disassembly/CFG/decompilation, memory/register inspection, and MPI cluster rank visualization.

## Subdirectories

- `editor/`:
  - `SourceCodeTypes.hpp`, `SourceCodeView.{hpp,cpp}`, `SourceCodeViewGutter.cpp`, `SourceCodeViewInteraction.cpp`, `EditorSyntaxHighlighter.{hpp,cpp}`, and `CsvTablePreviewWidget.{hpp,cpp}`.
- `disassembly/`:
  - `DisassemblyView.{hpp,cpp}`, `DisassemblyViewActions.cpp`, `DisassemblyAnalysis.cpp`, `DisassemblyCfgBuilder.{hpp,cpp}`, `DisassemblyDecompiler.cpp`, and `DisassemblyDecompilerPasses.cpp`.
- `memory/`:
  - `MemView.{hpp,cpp}`, `MemViewRender.cpp`, `MemoryProfilerWidget.{hpp,cpp}`, `MemoryProfilerChart.cpp`, and `RegisterView.{hpp,cpp}`.
- `mpi/`:
  - `ServerRackView.{hpp,cpp}`.

## Expected Behavior & Invariants

- **Strict Domain Grouping**:
  - Keep view sources inside their domain subdirectory (`editor/`, `disassembly/`, `memory/`, `mpi/`).
- **Translation Unit Line Budget**:
  - Keep every source and header file strictly `< 800` lines (`agent.md`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_refactor_editor_integration //:test_lsp_completion_popup //:test_lsp_inlay_hints --test_output=errors` (`test_view_modes`, `test_editor_ui_suite`, and `ui_tests_part1`..`4` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_refactor_editor_integration|test_view_modes|test_editor_ui_suite|ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_refactor_editor_integration test_view_modes test_editor_ui_suite ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 --print-errorlogs`
