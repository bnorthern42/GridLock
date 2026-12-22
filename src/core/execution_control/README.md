# Execution Control Core (`src/core/execution_control/`)

Event-point registry, trigger evaluation, action pipelines, timepoint tracking, and checkpoint management.

## Contents

- `EventPointTypes.hpp`: Core enums and structs for breakpoints, watchpoints, logpoints, timepoints, and action definitions.
- `EventPointRegistry.hpp`, `EventPointRegistry.cpp`: Central in-memory registry for registered event points and hit counters.
- `EventPointSerializer.hpp`, `EventPointSerializer.cpp`: TOML/JSON persistence for workspace event points and presets.
- `TriggerEvaluator.hpp`, `TriggerEvaluator.cpp`: Evaluates stop conditions, rank filters, and ignore counts.
- `ActionPipeline.hpp`, `ActionPipeline.cpp`: Executes ordered actions on matching event-point hits and records hit history.
- `ActionPipelineLua.hpp`, `ActionPipelineLua.cpp`: Evaluates parameterized Lua breakpoint actions with sanitized inferior variable arguments.
- `TimepointTracker.hpp`, `TimepointTracker.cpp`: Tracks start/end (`T0`/`T1`) timing pairs and elapsed deltas.
- `CheckpointManager.hpp`, `CheckpointManager.cpp`: Coordinates debugger checkpoint creation, listing, and restoration.
- `BackendCapabilities.hpp`, `BackendCapabilities.cpp`: Describes backend support flags for execution-control features.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_execution_control_core --test_output=errors` (`test_execution_control_ui` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_execution_control_core|test_execution_control_ui)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_execution_control_core test_execution_control_ui --print-errorlogs`
