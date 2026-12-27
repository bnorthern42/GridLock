# Core Debug Commands (`src/core/commands/`)

Command-pattern abstractions and concrete debug action implementations decoupling `MainWindow` triggers from `IBackendCoordinator` execution engines.

## Contents

- `IDebugCommand.hpp`:
  - Declares the abstract `IDebugCommand` interface exposing `execute()`, `canExecute()`, and `description()` for uniform dispatch and UI action gating.
- `DebugCommands.hpp`, `DebugCommands.cpp`:
  - `LaunchCommand`: Launches single-rank or multi-rank targets polymorphically via `IBackendCoordinator` and configures optional `SIGFPE` trapping.
  - `ContinueCommand`: Resumes execution across all ranks or the focused rank via `IBackendCoordinator::continueExecution()`.

## Expected Behavior & Invariants

- **Precondition Verification**:
  - Every command evaluates coordinator state through `canExecute()` before emitting execution traffic.
- **Execution Scope Parity**:
  - All-Ranks vs. Focused-Rank mode propagates cleanly from `MainWindowExecution` / `#MainToolbar` into `LaunchCommand` and `ContinueCommand`.
- **Headless Backend Independence**:
  - Commands depend only on `IBackendCoordinator` (zero `QtWidgets` coupling and zero concrete coordinator downcasts).
- **No Raw Owning Pointers**:
  - Collaborator coordinator pointers are strictly non-owning; command lifetimes are managed by callers or `std::unique_ptr`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:tier1_leaf_modules_tests //:test_backend_coordinator_polymorphism //:test_what_key_and_previews --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(tier1_leaf_modules_tests|test_backend_coordinator_polymorphism|test_what_key_and_previews)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir tier1_leaf_modules_tests test_backend_coordinator_polymorphism test_what_key_and_previews --print-errorlogs`
