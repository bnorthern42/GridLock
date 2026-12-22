# Headless Batch CLI (`src/cli/`)

Non-interactive CI/CD batch runner, Lua-scriptable debugging sessions, and structured report exporters.

## Contents

- `BatchRunner.hpp`, `BatchRunner.cpp`, `BatchRunnerExecution.cpp`: Orchestrates `--batch` target launch, breakpoint/event-point pipelines, diagnostics checks, and exit codes.
- `BatchLuaRunner.hpp`, `BatchLuaRunner.cpp`, `BatchLuaInternal.hpp`: Executes `--batch-script <script.lua>` workflows in a sandboxed Lua VM with watchdog guards.
- `BatchLuaSession.hpp`, `BatchLuaSession.cpp`, `BatchLuaInspection.cpp`: Manages headless build/debug session lifetime and breakpoint callback dispatch (`BatchLuaSession.cpp`), plus stop-time eval/locals/backtrace/register/memory queries and report export (`BatchLuaInspection.cpp`).
- `BatchLuaContextBindings.cpp`: Exposes `ctx:eval`, `ctx:locals`, `ctx:backtrace`, `ctx:registers`, `ctx:read_mem`, `ctx:focus_rank`, and action helpers to Lua callbacks.
- `BatchReportExporter.hpp`, `BatchReportExporter.cpp`: Serializes batch diagnostic findings to SARIF, JUnit XML, and JSON reports.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:batch_lua_runner_tests --test_output=errors` (`cliparser_tests` and `batch_mode_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(cliparser_tests|batch_mode_tests|batch_lua_runner_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir cliparser_tests batch_mode_tests batch_lua_runner_tests --print-errorlogs`
