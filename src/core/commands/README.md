# Core Debug Commands (`src/core/commands/`)

Command-pattern abstractions and concrete debug action implementations decoupling `MainWindow` triggers from `IBackendCoordinator` execution engines.

## Contents

- `IDebugCommand.hpp`:
  - Declares the abstract `IDebugCommand` interface (`26` lines).
  - Exposes `execute()`, `canExecute()`, and `description()` for uniform dispatch and UI action gating.
- `DebugCommands.hpp` / `DebugCommands.cpp`:
  - `LaunchCommand`: Launches single-rank or multi-rank targets polymorphically via `IBackendCoordinator` and configures optional `SIGFPE` trapping.
  - `ContinueCommand`: Resumes execution across all ranks or the focused rank via `IBackendCoordinator::continueExecution()`.

## Expected Behavior & Invariants

- **Precondition Verification**:
  - Every command evaluates coordinator state through `canExecute()` before emitting execution traffic.
- **MI Synchronization Safety**:
  - `ContinueCommand` and `StepCommand` must never fire execution or stepping requests unless target ranks hold a valid paused thread and frame context.
- **Execution Scope Parity**:
  - All-Ranks vs. Focused-Rank mode propagates cleanly from `MainWindowExecution` / `#MainToolbar` into `LaunchCommand`, `ContinueCommand`, and `StepCommand`.
- **Headless Backend Independence**:
  - Commands depend only on `IBackendCoordinator`, `GdbRankCoordinator`, and `DapCoordinator` (zero `QtWidgets` coupling), allowing direct unit verification in `tests/dap/test_dap_commands.cpp`.
- **No Raw Owning Pointers**:
  - Collaborator coordinator pointers are strictly non-owning; command lifetimes are managed by callers or `std::unique_ptr`.

## Maintainer & Agent Notes

- Implement new replayable, batchable, or undoable debugger mutations (e.g., breakpoint toggles, binary patching, or register writes) as `IDebugCommand` subclasses in this directory rather than embedding state inside `MainWindow*.cpp`.
- Keep command classes strictly as lightweight action orchestrators; protocol serialization belongs inside `src/core/hpc/gdb/` or `src/core/hpc/dap/`.
- Use forward declarations in `DebugCommands.hpp` to prevent circular header dependencies with `src/ui/` views.
- Update `meson.build` (`src_files`, `ui_test_src`, and `dap_commands_test_src`) whenever adding new `.cpp` files here.
- Maintain strict adherence to the `< 950` line file ceiling, `#pragma once`, `override` annotations, and Google C++ conventions documented in `agent.md`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:tier1_leaf_modules_tests //:test_what_key_and_previews --test_output=errors` (`ui_tests_part1`..`4` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(tier1_leaf_modules_tests|test_what_key_and_previews)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir tier1_leaf_modules_tests test_what_key_and_previews --print-errorlogs`
