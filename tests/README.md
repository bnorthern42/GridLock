# GridLock Test Suite (`tests/`)

Domain-organized Qt Test, C++23, and harness suites spanning core infrastructure and refactoring (`core/`), DAP protocol coverage (`dap/`), GDB/MI and native HPC tooling (`hpc/`), MCP server and plugin bindings (`mcp/`), editor background services (`services/`), headless Qt Widgets UI workflows (`ui/`), stress harnesses (`stress/`), end-to-end probes (`e2e/`), packaging/Docker checks (`scripts/`), and shared test doubles (`support/`).

## Architecture

Layered mapping from GridLock test subdirectories and shared test doubles to the core, HPC, plugin, and UI libraries under test.

```mermaid
flowchart LR
  subgraph Support["Shared Test Doubles"]
    Fake["support/FakeBackendCoordinator"]
  end

  subgraph Suites["Test Subdirectories"]
    Core["core/ (Config, Builds, LSP, Refactor, Plugins, Git)"]
    Dap["dap/ (DapCoordinator & DAP Wire)"]
    Hpc["hpc/ (GDB/MI, MPI, OpenMP, DWARF, Memory)"]
    Mcp["mcp/ (MCP JSON-RPC & Plugin Tools)"]
    Services["services/ (Tree-sitter, AST Outline, Perf)"]
    Ui["ui/ (Headless MainWindow, Editor, Docks, Themes)"]
    Aux["e2e/, scripts/, stress/ (Probes, Packaging, Soak)"]
  end

  subgraph Targets["Production Libraries"]
    LibCore["gridlock_core & gridlock_editor"]
    LibHpc["gridlock_hpc"]
    LibPlugins["gridlock_plugins & gridlock_lua"]
    LibUi["gridlock_ui"]
  end

  Fake --> Core
  Fake --> Hpc
  Fake --> Mcp
  Fake --> Ui
  Core --> LibCore
  Core --> LibPlugins
  Dap --> LibHpc
  Hpc --> LibHpc
  Mcp --> LibCore
  Mcp --> LibPlugins
  Services --> LibCore
  Ui --> LibUi
```

## Subdirectories

- [`core/`](core/README.md): Core unit and integration tests covering CLI parsing, `config.toml` / XDG config isolation, build-system providers and subprocess safety, LSP clients, structural AST refactoring engines (C, C++, Fortran, Rust, Zig, Odin, Assembly), C99 Plugin ABI v2.0-v2.2 and LuaJIT host sandboxing, Git services, editor buffer/snippet/formatting engines, and execution control core.
- [`dap/`](dap/README.md): Consolidated `test_dap_suite` exercising `DapCoordinator` `Content-Length` wire framing, session lifecycle, variable inspection, and Linux `NativeMemoryReader` bridge routing.
- [`e2e/`](e2e/README.md): Headless Phase 0 golden-output CLI probe (`e2e/phase0_probe.py`) plus input fixtures and expected outputs.
- [`hpc/`](hpc/README.md): Multi-rank `GdbRankCoordinator` and GDB/MI3 coordination, adversarial MI fuzzing and sanitization, `ClangdLspClient`, `libdw` DWARF lookup, Linux memory diff/export, OpenMP OMPD/concurrency/affinity, OS thread deadlock detection, and MPI communicator/datatype/RMA/replay suites (plus [`hpc/fixtures/`](hpc/fixtures/README.md)).
- [`mcp/`](mcp/README.md): Model Context Protocol (MCP) JSON-RPC server routing, schema validation, and Lua/C99 plugin tool registration tests.
- [`scripts/`](scripts/README.md): Python packaging/doc script unit tests (`scripts/test_build_deb.py`, `scripts/test_prepare_mkdocs_from_wiki.py`), helper smoke targets (`scripts/mpi_pingpong.cpp`, `scripts/pthread_contention_smoke.c`), and the local Docker Slurm test harness.
- [`services/`](services/README.md): Editor background service tests covering `TreeSitterService`, AST outline and selection expansion, sticky scope headers, inline rank lenses, and large-file performance benchmarks.
- [`stress/`](stress/README.md): Standalone multi-rank MPI chaos target and long-running soak harness for memory/stability stress testing.
- `support/` (shared test double library, 2 files):
  - `support/FakeBackendCoordinator.hpp`, `support/FakeBackendCoordinator.cpp`: Process-free in-memory `IBackendCoordinator` test double recording polymorphic control, breakpoint, attach, hover, FP trap, and command calls while driving analyzers, models, docks, and `MainWindow` controllers deterministically without spawning GDB or LLDB.
- [`ui/`](ui/README.md): Headless Qt Widgets integration and UX regression suites covering `MainWindow` lifecycle, lazy view contracts, modal Vim/Emacs/editor views, refactoring and LSP UI, Execution Control Center, Git dock and detachable panes, themes/contrast, and `gridlock_ui_tests` (`ui_tests_part1`..`4`).
- External manual harness: [`../scripts/e2e_cli_suite.mjs`](../scripts/README.md) (strictly manual developer-invoked CLI runner; never registered in Bazel, CMake, Meson, or release workflows).

## Expected Behavior & Invariants

- **Config & Environment Isolation**:
  - Config-mutating tests isolate paths in `QTemporaryDir` via `GRIDLOCK_TEST_CONFIG_DIR` / `ConfigManager::setConfigDirectoryOverride(...)` or RAII-restored `XDG_CONFIG_HOME` guards (`tests/ui/ScopedEnvGuard.hpp`) so live `~/.config/gridlock/` state is never altered.
  - When launching local OpenMPI smoke binaries in restricted sandboxes, isolate `FI_PROVIDER` (for example, `FI_PROVIDER=tcp`) as needed to avoid fabric probe stalls.
- **Deterministic Offline Execution**:
  - Default headless unit and UI suites execute deterministically offline without live SSH hosts, SLURM daemons, or external language servers.

## Maintainer & Agent Notes

- **Three-Build-System Registration**:
  - Register new test targets consistently across Bazel (`BUILD.bazel` / `bazel/tests_*.bzl`), `CMakeLists.txt`, and `meson.build` (including `qt6.compile_moc` entries for `.cpp`-defined `QObject` fixtures).
  - Remember that `gridlock_ui_tests` uses `build_by_default : false` in Meson, so rebuild it explicitly (`ninja -C builddir gridlock_ui_tests`) before direct runs.
- **Include & Working Directory Paths**:
  - Use `src/`-rooted includes or `#include "../../src/..."` consistently with the surrounding target's include paths.
  - Keep every `.hpp`/`.cpp` file strictly under `< 950` lines and update the matching subdirectory `README.md` on test changes.

## Verification

Run the full headless test suite across any supported build system:

- **Bazel:** `bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`
