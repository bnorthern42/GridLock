# Core Infrastructure & Security Tests (`tests/core/`)

Standalone unit and integration tests for CLI parsing, TOML/`QSettings` configuration, offline Dash/Zeal docsets, stride bounds security, and MPI deadlock/trap features.

## Contents

- `test_cliparser.cpp` (`cliparser_tests`):
  - Tests `CliParser` flags (`--test-mode`, `--tutorial-mode`, `--verbose`, `--headless`, `--snapshot`) and pre-`QApplication` offscreen QPA detection (uses `#include "test_cliparser.moc"`).
- `test_config.hpp`, `test_config.cpp` (`config_tests`):
  - Tests `ConfigManager` TOML workspace round-tripping, corrupt-file fallbacks, clamped validation bounds, SLURM/SSH/terminal defaults, and isolated `GRIDLOCK_TEST_CONFIG_DIR` sandboxing.
- `test_docset.hpp`, `test_docset.cpp` (`docset_tests`):
  - Exercises `DocsetManager` SQLite `docSet.dsidx` indexing, symbol search ranking, and HTML doc entry path resolution.
- `test_stride_security.hpp`, `test_stride_security.cpp` (`stride_security_tests`):
  - Tests `MemoryBoundsValidator` `size_t`/`uintptr_t` overflow guards, oversized stride rejection, out-of-bounds read checks, and null node guards.
- `test_advanced_features.hpp`, `test_advanced_features.cpp` (`advanced_features_tests`):
  - Verifies `DeadlockAnalyzer` blocking MPI call patterns, `SIGFPE` trap configuration, conditional breakpoint emission, and variable delta highlighting.
- `test_project_scaffolder.cpp` (`project_scaffolder_tests`):
  - Verifies `ProjectScaffolder` templates (`MpiCpp`, `MpiC`, `MpiOpenMpCpp`, `MpiFortran`, `ImportExisting`, `ExistingBinarySlurm`), build manifests (`CMake`, `Meson`, `Make`, `SingleFile`), hermetic `detectHostToolchain()`, overwrite/traversal guards, and recursive `.gridlock/` TOML persistence.
- `test_editor_core.cpp` (`test_editor_core`):
  - Zero-Qt C++23 unit suite verifying `PieceTable` splits/CRLF/UTF-8 boundaries/100k-line synthetic edits/concurrent `Snapshot` reads, `SelectionSet` multi-cursor normalization/sticky visual columns/`add_next_occurrence()`, `EditHistory` atomic multi-cursor undo/redo/typing coalescing/groups, `AnchorStore` Left/Right gravity, and `BufferEngine` auto-indent and delta callbacks.

## Expected Behavior & Invariants

- **Strict Config Sandboxing**:
  - `test_config.cpp` saves and restores `GRIDLOCK_TEST_CONFIG_DIR` around `QTemporaryDir` instances so test runs never touch `~/.config/gridlock/config.toml`.
- **Fast Sub-Second Targets**:
  - All 5 targets link minimal `QtCore` / `QtSql` / `toml++` dependencies without instantiating `MainWindow`.
- **Security Regression Discipline**:
  - Any array slicing or memory offset bug in `plotter/` or `memory/` must add a failing bounds case to `test_stride_security.cpp` alongside the fix.

## Maintainer & Agent Notes

- MOC & Meson Build Integration:
  - `test_cliparser.cpp` defines its `QObject` class inside the `.cpp` file, so `meson.build` must preserve `sources : 'tests/core/test_cliparser.cpp'` in `qt6.compile_moc(...)`.
  - Add new non-GUI unit suites (`SearchEverywhereEngine`, `ElfBinaryInspector`, `SessionManager`) under `tests/core/` with matching Meson targets in `meson.build`.
- Path & Environment Rules:
  - Use `#include "../../src/..."` relative includes across all files in `tests/core/`.
  - Always clean up temporary directories and restore `GRIDLOCK_TEST_CONFIG_DIR` / `XDG_CONFIG_HOME` using RAII guards on early test exits.
- Maintenance Discipline:
  - Keep every test `.hpp`/`.cpp` file strictly under `< 950` lines.
  - Avoid inline C++ test generation via string streams (`QTextStream`); use physical test fixtures instead.
  - Update this `README.md` whenever adding, moving, or retiring core infrastructure test suites.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:config_tests //:layout_profiles_tests //:docset_tests //:project_scaffolder_tests //:slurm_and_remote_target_tests //:caliper_preset_tests //:calculator_engine_tests //:tier1_leaf_modules_tests //:batch_lua_runner_tests //:init_lua_loader_tests //:test_editor_core //:test_file_color_highlight //:test_lsp_inlay_hints //:test_lsp_completion_popup //:lsp_code_actions_tests //:lsp_code_actions_ui_tests //:lsp_hierarchy_tests //:lsp_semantic_tokens_tests //:lsp_signature_help_tests //:test_git_gutter //:lua_plugin_tests //:lua_vm_lifetimes_tests //:mpi_collective_analyzer_tests //:symbolic_breakpoints_tests //:filesystem_resilience_tests //:launch_config_tests //:state_recovery_tests //:workspace_replace_tests //:workspace_security_tests //:struct_layouts_tests //:test_execution_control_core //:test_fp_diagnostics //:test_elf_assembly_variables //:test_register_simd_and_mpir //:capstone_decoder_tests //:code_folding_tests //:plugin_abi_tests //:plugin_abi_v2_tests //:test_code_formatter //:test_header_source_switcher //:test_snippets //:test_what_key_and_previews //:test_hardware_topology //:test_split_and_jump_history //:concurrency_and_marshaling_tests //:advanced_features_tests //:batch_mode_tests //:build_profiles_tests //:cliparser_tests //:plugin_manager_tests --test_output=errors` (`debugger_lifetimes_tests`, `mpi_queue_analyzer_tests`, and `test_fortran_toolchain` are registered in CMake and Meson; Git and Refactor core suites are registered in all three build systems)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(config_tests|layout_profiles_tests|docset_tests|cliparser_tests|advanced_features_tests|plugin_abi_tests|plugin_manager_tests|test_editor_core)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir config_tests layout_profiles_tests docset_tests cliparser_tests advanced_features_tests plugin_abi_tests plugin_manager_tests test_editor_core --print-errorlogs`
