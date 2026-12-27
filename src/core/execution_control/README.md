# Execution Control Core (`src/core/execution_control/`)

Unified Execution Control Center (ECC) domain model: EventPoint registry, trigger evaluation, live ordered action pipelines, sandboxed Lua hit actions, paired timepoint latency/skew tracking, Copy-on-Write checkpoint management, and GDB/DAP backend capability matrices.

## Contents

- `EventPointTypes.hpp`:
  - Core enums and structs (`EventPointType`, `CatchpointEventKind`, `TriggerScope`, `HitPolicy`, `EventActionKind`) covering source/symbolic/address breakpoints, watchpoints, catchpoints, tracepoints/logpoints, MPI event points, paired timepoints, and hit history records.
- `EventPointRegistry.hpp`, `EventPointRegistry.cpp`, `EventPointSerializer.cpp`:
  - Unified CRUD store (`EventPointFilter`), multi-axis filtering, dependency chaining (`dependsOnId`), hit counting, and lossless TOML/JSON preset/session serialization (`EventPointSerializer.cpp`).
- `TriggerEvaluator.hpp`, `TriggerEvaluator.cpp`:
  - Stateless evaluator (`TriggerContext`, `TriggerDecision`) for `TriggerScope`, conditional expressions, rank filters, and `HitPolicy` trigger gates.
- `ActionPipeline.hpp`, `ActionPipeline.cpp`:
  - Ordered multi-action hit executor (`ActionPipeline::processHit()` runs on live GUI and batch `IBackendCoordinator::rankStopped` hits as the single source of truth for hit counting) and bounded chronological `HitHistoryStore`.
- `ActionPipelineLua.hpp`, `ActionPipelineLua.cpp`:
  - Hit-time inferior variable/expression evaluation (`LuaEvaluatedKind`, `LuaEvaluatedArg`), type coercion, and watchdog-guarded sandboxed Lua execution for `EventActionKind::ExecuteLua`.
- `TimepointTracker.hpp`, `TimepointTracker.cpp`:
  - Per-rank and cross-rank `Start -> End` monotonic timing tracker (`PendingTimepointStart`, `TimepointHitEntry`), latency/skew aggregator, and `AnchorStore` inline timing lens formatter.
- `CheckpointManager.hpp`, `CheckpointManager.cpp`:
  - Per-rank Copy-on-Write (`fork`) checkpoint tracker (`EventCheckpointRecord`) supporting event-triggered snapshots and bounded rolling retention per rank.
- `BackendCapabilities.hpp`, `BackendCapabilities.cpp`:
  - Capability matrix (`SessionRuntimeContext`, `BackendCapabilityFlags`) and pre-execution validation differentiating `GDB/MI3` and `LLDB-DAP` across local and remote sessions.

## Architecture

Arrows below show the live stop-event evaluation pipeline from `IBackendCoordinator::rankStopped` through `TriggerEvaluator` and `ActionPipeline`.

```mermaid
flowchart LR
  Stop["IBackendCoordinator::rankStopped"] --> AP["ActionPipeline::processHit"]
  Reg["EventPointRegistry & Serializer"] --> AP
  AP --> Eval["TriggerEvaluator (Scope / Condition / HitPolicy)"]
  Eval --> History["HitHistoryStore"]
  Eval --> Lua["ActionPipelineLua (Sandboxed Hit Action)"]
  Eval --> TP["TimepointTracker"]
  Eval --> CP["CheckpointManager"]
  Cap["BackendCapabilities"] --> Reg
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_execution_control_core //:test_execution_control_ui //:test_dap_eventpoints_and_checkpoints --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_execution_control_core|test_execution_control_ui|test_dap_eventpoints_and_checkpoints)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_execution_control_core test_execution_control_ui test_dap_eventpoints_and_checkpoints --print-errorlogs`
