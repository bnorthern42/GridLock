# Core Visualization & Editor Views (`src/ui/views/`)

Domain-partitioned primary views for source editing, LSP diagnostics aggregation, disassembly/CFG/decompilation, memory/register inspection, MPI cluster rank visualization, and OS thread/lock monitoring.

## Contents

- `CodeDiagnosticsPanel.hpp`, `CodeDiagnosticsPanel.cpp`:
  - Bottom dock widget (`CodeDiagnosticsPanel`) aggregating live `clangd`, `fortls`, and polyglot LSP diagnostics across open files with severity filters and click-to-jump navigation.
- [editor/](editor/README.md):
  - `SourceCodeView` and its split interaction/gutter/LSP/Git/plugin-language modules, `EditorRefactorController`, `AstOutlineWidget`, `EditorBreadcrumbBar`, hover/completion/code-action popups, and `CsvTablePreviewWidget`.
- [disassembly/](disassembly/README.md):
  - `DisassemblyView`, `DisassemblyAnalysis`, `DisassemblyCfgBuilder`, `DisassemblyDecompiler`, and `DisassemblyDecompilerPasses`.
- [memory/](memory/README.md):
  - `MemView`, `MemoryRankDiffCoordinator`, `MemoryProfilerWidget`, and `RegisterView` (including grouped SIMD vector lanes).
- [mpi/](mpi/README.md):
  - `ServerRackView` and `MpiCartesianGridWidget`.
- `threads/`:
  - `threads/OsThreadsView.hpp`, `threads/OsThreadsView.cpp`: Qt6 Widgets panel displaying 1:1 OS thread lifecycles, lock contention, and deadlock alerts backed by `OsThreadTracker` and `DeadlockDetector`.

## Expected Behavior & Invariants

- **Strict Domain Grouping**:
  - Keep view sources inside their domain subdirectory (`editor/`, `disassembly/`, `memory/`, `mpi/`, `threads/`).
- **Translation Unit Line Budget**:
  - Keep every source and header file strictly `< 950` lines.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_refactor_editor_integration //:test_lsp_completion_popup //:test_lsp_inlay_hints //:test_editor_ui_suite //:test_view_modes --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_refactor_editor_integration|test_view_modes|test_editor_ui_suite)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_refactor_editor_integration test_view_modes test_editor_ui_suite --print-errorlogs`
