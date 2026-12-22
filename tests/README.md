# GridLock Test Suite (`tests/`)

Domain-organized Qt Test suites spanning headless `MainWindow` UI workflows (`ui/`), DAP protocol coverage (`dap/`), GDB/MI and native HPC tooling (`hpc/`), and core config/security utilities (`core/`).

## Contents

- `ui/`:
  - Headless Qt integration and UX regression suite (`gridlock_ui_tests` / CMake & Meson targets `ui_tests_part1`..`4`).
  - Covers docking, views, dialogs, Search Everywhere, visual cohesion, and screenshot captures.
- `dap/`:
  - Nine standalone `DapCoordinator` suites (`dap_parser_tests`, `dap_lifecycle_tests`, `dap_commands_tests`, `dap_breakpoints_tests`, `dap_stacktrace_tests`, `dap_variables_tests`, `dap_evaluate_tests`, `dap_memory_tests`, `dap_native_bridge_tests`).
- `hpc/`:
  - Seven backend/system test suites (`coordinator_tests`, `mi_parser_tests`, `lsp_tests`, `test_hpc_core_suite`, `os_threads_and_deadlock_tests`, `libdw_dwarf_tests`, `gdb_crash_resilience_tests`).
- `core/`:
  - Five infrastructure suites (`cliparser_tests`, `config_tests`, `docset_tests`, `stride_security_tests`, `advanced_features_tests`).
- `../scripts/e2e_cli_suite.mjs` (plus `../scripts/lib/e2e_helpers.mjs`, **manual developer-only**):
  - Standalone zero-dependency Node.js CLI runner driving `./builddir/gridlock` externally across CLI flags, `tutorial/` sources, synthetic crash/args/5 MB CSV stress targets, XDG config unification, Recent Sessions, and `/dev/shm/psm3_shm*` teardown hygiene.
  - **Policy**: Strictly manual developer-invoked only; never run during routine per-commit testing, never add to `meson.build`, and never add to `.github/workflows/release.yml`.

## Expected Behavior & Invariants

- **Config & Environment Isolation**:
  - Config-mutating tests isolate paths in `QTemporaryDir` via `GRIDLOCK_TEST_CONFIG_DIR` or RAII-restored `XDG_CONFIG_HOME` wrappers so live `~/.config/gridlock/` state is never altered.
  - When launching local OpenMPI smoke binaries in restricted sandboxes, isolate `FI_PROVIDER` (e.g., `FI_PROVIDER=tcp`) as needed to avoid fabric probe stalls.
- **Zero Cluster Dependency**:
  - All 22 suites execute deterministically offline without live SSH hosts or SLURM daemons.

## Maintainer & Agent Notes

- Build & Registration Sync:
  - Update `meson.build` whenever adding, moving, or splitting test files (`*_test_src`, `*_moc_headers`, `sources :` in `qt6.compile_moc`, and `test(...)`).
  - Remember that `gridlock_ui_tests` uses `build_by_default : false`, so rebuild it explicitly (`ninja -C builddir gridlock_ui_tests`) before direct runs.
- Include & Working Directory Paths:
  - Use `#include "../../src/..."` inside test files located under `tests/<subdir>/`.
  - Meson executes tests with CWD set to `builddir/`, so runtime source-tree inspections (`../src/...`, `../docs/...`) resolve relative to `builddir/`.
- Cleanliness & Size Limits:
  - Delete temporary compiled tutorial binaries under `tutorial/` before staging commits.
  - Keep every `.hpp`/`.cpp` file under `< 950` lines and update the matching subdirectory `README.md` on test changes.

## Verification

Run the full headless test suite across all supported build systems (112 Bazel test targets; 121 CMake/Meson test targets, where the extra 9 cover `ui_tests_part1`..`4` and host-toolchain/optional-library suites `mpi_queue_analyzer_tests`, `debugger_lifetimes_tests`, `gdb_crash_resilience_tests`, `libdw_dwarf_tests`, and `test_fortran_toolchain`):

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`
