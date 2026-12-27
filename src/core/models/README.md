# Core Models (`src/core/models/`)

Protocol-neutral variable AST structures and Qt `QAbstractItemModel` backing docked variable inspectors, OpenMP outlined-struct unpacking, synthetic assembly/ELF register groups, and cross-step value diff highlighting.

## Contents

- `VariableNode.hpp`:
  - Hierarchical `VariableNode` AST structure representing local variables, struct members, array elements, and synthetic groups via `std::unique_ptr<VariableNode>` children (tracking GDB/MI `varobjName` and DAP `variablesReference` handles).
- `VariableFormatters.hpp`:
  - Pure header-only helpers (`isCompositeVariableNode`, `buildNodeExpressionPath`, `requiresAddressEvaluation`, `formatVariableTooltip`) for composite type detection, C/C++ expression path construction, and diff-aware tooltips.
- `VariableTreeModel.hpp`, `VariableTreeModel.cpp`, `VariableTreeFormatting.cpp`:
  - `VariableTreeModel` (`QAbstractItemModel`) bridging GDB/MI variable objects and DAP scopes/variables exclusively through `IBackendCoordinator` (zero concrete backend casts), tracking cross-step scalar deltas, supporting inline edits, and formatting display values (`VariableTreeFormatting.cpp`).
- `VariableTreeModelOmp.cpp`:
  - Top-level unpacking of OpenMP outlined region structs (`.omp_data_i`, `.omp_data_s`, `.omp_data_o`) so captured variables appear cleanly alongside local frame symbols.
- `AssemblyVariableProvider.hpp`, `AssemblyVariableProvider.cpp`:
  - Synthetic `[Registers & ELF Symbols]` variable-tree builder (`AssemblyInspectionContext`) and ELF data symbol cache for assembly-mode debugging.

## Expected Behavior & Invariants

- **Lazy Tree Population**:
  - Composite structs, arrays, and pointers populate child rows lazily on expand (`canFetchMore` / `fetchMore` -> `requestVariableChildren`).
- **Qt Model Notification Discipline**:
  - Structural mutations bracket changes with `beginInsertRows`/`endInsertRows` or `beginResetModel`/`endResetModel` so proxy models stay consistent.
- **Backend Neutrality & Rank-Switch Isolation**:
  - Operates uniformly across GDB/MI and DAP via `IBackendCoordinator`, invalidating stale handle caches on MPI rank switches.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_dap_suite //:test_hpc_core_suite //:test_models_and_teardown //:advanced_features_tests //:test_elf_assembly_variables --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_dap_suite|test_models_and_teardown|advanced_features_tests|test_elf_assembly_variables)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_dap_suite test_models_and_teardown advanced_features_tests test_elf_assembly_variables --print-errorlogs`
