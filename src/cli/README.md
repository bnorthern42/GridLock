# Headless Batch CLI (`src/cli/`)

Non-interactive CI/CD batch runner, Lua-scriptable debugging sessions, and structured report exporters.

## Contents

- `BatchRunner.hpp`, `BatchRunner.cpp`, `BatchRunnerExecution.cpp`: Orchestrates `--batch` target launch, breakpoint/event-point pipelines, diagnostics checks, and exit codes.
- `BatchLuaRunner.hpp`, `BatchLuaRunner.cpp`, `BatchLuaInternal.hpp`: Executes `--batch-script <script.lua>` workflows in a sandboxed Lua VM with watchdog guards.
- `BatchLuaSession.hpp`, `BatchLuaSession.cpp`: Manages headless debug session lifetime and breakpoint callback dispatch for Lua batch scripts.
- `BatchLuaContextBindings.cpp`: Exposes `ctx:eval`, `ctx:locals`, `ctx:backtrace`, `ctx:registers`, `ctx:read_mem`, `ctx:focus_rank`, and action helpers to Lua callbacks.
- `BatchReportExporter.hpp`, `BatchReportExporter.cpp`: Serializes batch diagnostic findings to SARIF, JUnit XML, and JSON reports.
