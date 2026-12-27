# DAP Protocol & Coordinator Tests (`tests/dap/`)

Consolidated headless QTest suite (`test_dap_suite`) exercising `DapCoordinator` and Debug Adapter Protocol wire framing, session lifecycle, variable inspection, and Linux native memory bridge routing.

## Contents

- `test_dap_suite_main.cpp`: Shared `QCoreApplication` entry point executing `run_dap_parser`, `run_dap_variables`, `run_dap_lifecycle`, and `run_dap_native_bridge` inside the single `test_dap_suite` test binary.
- `test_dap_parser.hpp`, `test_dap_parser.cpp`: Verifies `Content-Length` wire framing, split TCP/pipe chunks, and coalesced multi-packet JSON message boundaries.
- `test_dap_lifecycle.hpp`, `test_dap_lifecycle.cpp`: Verifies `SessionState` transitions across `initialize`, `launch`/`attach`, `configurationDone`, output stream events, disconnect, and teardown.
- `test_dap_variables.hpp`, `test_dap_variables.cpp`: Verifies `scopes`, `variables`, `variablesReference` child expansion, and `VariableTreeModel` hierarchy updates.
- `test_dap_native_bridge.hpp`, `test_dap_native_bridge.cpp`: Verifies debuggee PID capture from DAP `process` events and fast native memory read routing via `NativeMemoryReader` (`process_vm_readv`).

## Expected Behavior & Invariants

- **Hermetic Offline Execution**: All test cases in `test_dap_suite` execute deterministically under `QT_QPA_PLATFORM=offscreen` via mock byte streams without spawning external `lldb-dap` or GDB servers.
- **Companion EventPoint & Backend Coverage**: Additional DAP `rankStopped`, `osTid`, symbolic breakpoint, watchpoint deferral, and checkpoint regressions live in `tests/core/test_dap_eventpoints_and_checkpoints.cpp`.

## Maintainer & Agent Notes

- Run `test_dap_suite` and `tests/core/test_dap_eventpoints_and_checkpoints.cpp` after editing `src/core/hpc/dap/` or `src/core/hpc/IBackendCoordinator.hpp`.
- Keep each test file focused and strictly under `< 950` lines.
- Update this `README.md` whenever adding, splitting, or removing DAP test units.

## Verification

Run the consolidated DAP test suite using any supported build system:

- **Bazel:** `bazel test //:test_dap_suite --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_dap_suite$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_dap_suite --print-errorlogs`
