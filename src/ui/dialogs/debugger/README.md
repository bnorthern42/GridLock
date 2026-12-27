# Debugger Control & Completion Dialogs (`src/ui/dialogs/debugger/`)

Focused modal, modeless, and source-anchored dialogs for process attaching, Copy-on-Write checkpoints, conditional breakpoints, universal EventPoint authoring, floating LSP completion popups, signal/catchpoint matrices, and binary cross-references.

## Contents

- `AttachProcessDialog.hpp`, `AttachProcessDialog.cpp`:
  - Two-tab modal dialog scanning local `/proc` processes grouped under `MPI Job (N ranks)` (with `ptrace_scope` checks) and connecting to remote `gdbserver`/`qemu-user` stubs.
- `CheckpointDialog.hpp`, `CheckpointDialog.cpp`:
  - Manages GDB `checkpoint`/`restart` workflows (`SafetyLevel`, `CheckpointSafetyReport`), inspecting `/proc/[pid]/fd` and `/proc/[pid]/maps` to warn before forking active sockets, pipes, RDMA verbs, or GPU mappings.
- `ConditionalBreakpointDialog.hpp`, `ConditionalBreakpointDialog.cpp`, `ConditionalBreakpointDialogActions.cpp`:
  - Frameless gutter-anchored `Qt::Dialog` popover configuring breakpoint enablement, All-Ranks vs. Focused-Rank suspend scope, MPI condition presets, `F9` removal, and `clangd` completion (`ConditionalBreakpointDialogActions.cpp` owns state accessors, theme styling, anchor positioning, and key/event handling).
- `EventPointEditorDialog.hpp`, `EventPointEditorDialog.cpp`, `EventPointEditorDialogSync.cpp`:
  - Universal Create/Edit Event Point dialog supporting breakpoints, watchpoints, catchpoints, tracepoints/logpoints, MPI event points, paired timepoints, and multi-rank `IBackendCoordinator` installation (`EventPointEditorDialogSync.cpp`).
- `LspCompletionPopup.cpp`, `CompletionDocFormatter.hpp`, `CompletionDocFormatter.cpp`:
  - Floating LSP completion popup with an attached side documentation pane (`LspCompletionPopup.cpp`, header in `src/ui/dialogs/debugger/` / `SourceCodeView`) and pure HTML Doxygen/Markdown documentation formatter (`CompletionDocFormatter.{hpp,cpp}`).
- `SignalCatchpointDialog.hpp`, `SignalCatchpointDialog.cpp`:
  - Two-tab manager configuring POSIX/fabric `handle <SIG>` dispositions (`Stop`/`Print`/`Pass`) and C++ (`throw`/`catch`), syscall, and `dlopen`/`dlclose` catchpoints.
- `XrefInspectorDialog.hpp`, `XrefInspectorDialog.cpp`:
  - Displays incoming and outgoing code/data cross-references with filtering, structured tables, and live assembly context previews.

## Expected Behavior & Invariants

- **Checkpoint Pre-Flight Hazard Warning**:
  - `CheckpointDialog` evaluates rank FDs and memory mappings before issuing GDB `checkpoint` on unsafe shared or fabric processes.
- **Anchored Popover Accessibility & Clamping**:
  - `ConditionalBreakpointDialog` uses `Qt::Dialog | Qt::FramelessWindowHint` so AT-SPI2 exposes child controls cleanly while clamping screen coordinates inside available monitor geometry.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:test_lsp_completion_popup //:test_execution_control_ui //:test_dap_suite //:symbolic_breakpoints_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_helpers_and_dialogs_tests|lsp_completion_popup_tests|test_execution_control_ui|test_dap_suite|symbolic_breakpoints_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_helpers_and_dialogs_tests lsp_completion_popup_tests test_execution_control_ui test_dap_suite symbolic_breakpoints_tests --print-errorlogs`
