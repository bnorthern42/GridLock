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
- **Verification**:
  - Run `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_tests --print-errorlogs`.
