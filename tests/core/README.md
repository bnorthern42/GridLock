# Core Infrastructure, Build, LSP, Refactoring & Plugin Tests (`tests/core/`)

Standalone unit and integration tests for GridLock's core libraries (`src/core/`): CLI parsing, TOML/XDG configuration, build systems and subprocess safety, LSP clients, structural AST refactoring engines, C99/Lua plugin systems, Git services, editor buffer/formatting/snippet cores, and headless execution/HPC utilities.

## Contents

### CLI, Config, XDG, Sessions & Workspace Safety

- `test_cliparser.cpp` (`cliparser_tests`): Tests `CliParser` flags (`--test-mode`, `--tutorial-mode`, `--verbose`, `--headless`, `--snapshot`, `--batch`, `--attach`, `--remote`, `--core`, `--config-dir`, `--no-init-lua`) and pre-`QApplication` offscreen QPA detection.
- `test_config.hpp`, `test_config.cpp`, `test_config_profiles.cpp` (`config_tests`): Tests `ConfigManager` `schema_version = 1` TOML persistence, XDG state/cache separation, session breakpoint and symbolic preservation, corrupt-file fallbacks, clamped validation bounds, and isolated `GRIDLOCK_TEST_CONFIG_DIR` sandboxing.
- `test_config_autoreload.cpp`: Tests config template creation, debounced `QFileSystemWatcher` autoreload, and invalid-TOML rollback safety.
- `test_layout_profiles.cpp` (`layout_profiles_tests`): Tests default layout profile seeding, CRUD operations, and TOML round-trip persistence.
- `test_launch_config.cpp` (`launch_config_tests`): Tests `LaunchConfigManager` TOML persistence, newline-delimited environment variable parsing, and legacy config migration.
- `test_execution_targets.cpp` (`test_execution_targets`): Tests `IExecutionTargetProvider`, `ExecutionTargetRegistry`, Local/Container/LXD-LXC/Remote TOML round-trip & legacy migration, safe argv generation (with mocked `IProcessRunner` for LXD/LXC), injection rejection, and untrusted workspace gating.
- `test_docset.hpp`, `test_docset.cpp` (`docset_tests`): Exercises `DocsetManager` SQLite `docSet.dsidx` indexing, symbol search ranking, and HTML doc entry path resolution.
- `test_filesystem_resilience.cpp` (`filesystem_resilience_tests`): Verifies `SafeFileLoader` guardrails against special files (FIFOs, devices), oversized reads, and broken symlinks.
- `test_state_recovery.cpp` (`state_recovery_tests`): Verifies `BufferRecoveryJournal` crash recovery and handling of corrupted or truncated journal frames.
- `test_search_everywhere_extensions.cpp` (`test_search_everywhere_extensions`): Verifies `SearchEverywhereEngine::scanWorkspaceFiles()` built-in language, assembly, HPC, build/config, exact-filename, binary-exclusion, and dynamic ABI v2.2 plugin extension coverage.
- `test_workspace_replace.cpp` (`workspace_replace_tests`): Tests `WorkspaceReplaceEngine` glob filtering, regex capture substitution, and atomic `QSaveFile` writes.
- `test_workspace_security.cpp` (`workspace_security_tests`): Verifies `WorkspaceSecurityGuard` command/argument isolation, POSIX shell quoting, and workspace trust enforcement.
- `test_stride_security.hpp`, `test_stride_security.cpp` (`stride_security_tests`): Tests `MemoryBoundsValidator` `size_t`/`uintptr_t` overflow guards, oversized stride rejection, out-of-bounds read checks, and null node guards.
- `test_struct_layouts.cpp` (`struct_layouts_tests`): Compile-time LP64 (`x86_64` and `aarch64`) memory-layout, alignment, and cache-line regression locks.
- `test_tier1_leaf_modules.cpp` (`tier1_leaf_modules_tests`): Focused unit tests for Tier 1 leaf modules including `WorkspaceGitBranchProbe` and companion utilities.
- `test_calculator_engine.cpp` (`calculator_engine_tests`): Dedicated unit tests for `ProgrammerCalculatorDialog`'s `CalculatorEngine` expression evaluation and base/bit-width conversions.

### Build Systems, Process Runner & Project Scaffolding

- `test_project_scaffolder.cpp` (`project_scaffolder_tests`): Verifies `ProjectScaffolder` templates, build manifests, hermetic `detectHostToolchain()`, overwrite/traversal guards, and recursive `.gridlock/` TOML persistence.
- `test_build_profiles.cpp` (`build_profiles_tests`): Headless unit tests for `BuildProfileManager` command synthesis and `CompilerDiagnosticParser`.
- `test_build_system_registry.cpp`: Tests `IBuildSystemProvider`, `BuildSystemRegistry` priority ordering, and the native Bazel provider.
- `test_extra_core_build_providers.cpp`: Unit tests for the Ninja, FPM, Spack, Xmake, and opt-in `generic_script` build providers.
- `test_make_autotools.cpp`: Unit and conditional smoke tests for GNU Make and GNU Autotools detection, static target parsing, and `./configure` option discovery.
- `test_toolchain_builds.cpp`: Unit and conditional smoke tests for Cargo/Rust, Odin, and Zig build system detection, target discovery, and diagnostics.
- `test_build_trust_and_shell_safety.cpp`: Security tests for build-layer workspace trust gates, structured argv execution, POSIX shell quoting, and `PATH` safety.
- `test_process_runner.cpp`: Unit tests for `IProcessRunner` and `TrustedProcessRunner` (trust gates, Git hardening, process-group isolation, timeout handling, and bounded output caps).
- `test_cleanup_wiring.cpp`: Focused unit tests for `LaunchConfiguration::buildProfile` propagation and post-refactor cleanup wiring invariants.

### Editor Core, Formatting, Folding & Navigation

- `test_editor_core.cpp` (`test_editor_core`): Zero-Qt C++23 unit suite verifying `PieceTable`, `SelectionSet`, `EditHistory`, `AnchorStore`, and `BufferEngine`.
- `test_box_selection_and_batch_edits.cpp`: Offscreen Qt6 tests for UTF-8 column/box selection (`SelectionSet::setBoxSelection`) and batched multi-line edits.
- `test_code_folding.cpp` (`code_folding_tests`): Behavioral tests for AST and preprocessor code folding and hierarchical `FoldTree` invariants.
- `test_code_formatter.cpp` (`test_code_formatter`): Behavioral tests for `CodeFormatterService` registry dispatch, trust gating, and minimal line-diff application.
- `test_file_color_highlight.cpp` (`test_file_color_highlight`): Unit and offscreen UI tests for `FileColorHighlightService` color token detection and highlights.
- `test_shell_syntax_highlighting.cpp` (`test_shell_syntax_highlighting`): Headless Red-Green TDD tests for 3-dialect Unix shell syntax highlighting (POSIX/Bash/Zsh/Ksh/Dash, Fish, Csh/Tcsh), shebang/dotfile detection, heredoc and quote state machines, `#` line-comment toggling, open-file filters, and Search Everywhere indexing.
- `test_makefile_syntax_highlighting.cpp` (`test_makefile_syntax_highlighting`): Headless Red-Green TDD tests for Makefile / GNU Make syntax highlighting, filename/shebang matching and rejections, assignments vs rules, automatic variables and built-in functions, recipe/continuation/`define` block state, comment escaping, literal-TAB indentation, comment toggling, open-file filters, and Search Everywhere indexing.
- `test_cuda_hip_syntax_highlighting.cpp` (`test_cuda_hip_syntax_highlighting`): Headless Red-Green TDD tests for CUDA (`.cu`, `.cuh`) and HIP (`.hip`) lightweight overlays on C/C++ highlighting, balanced `<<<`/`>>>` launch delimiters vs nested templates/shifts, boundary guards, `//` comment toggle, and Prompt 710 `clangd` gating preservation.
- `test_header_source_switcher.cpp` (`test_header_source_switcher`): Behavioral tests for `HeaderSourceSwitcher`, already-open tab focus, and Vim `:A`/`:AV`/`:AS` switching.
- `test_snippets.cpp` (`test_snippets`): Behavioral tests for `SnippetEngine`, `SnippetSession`, and TOML `SnippetRegistry` placeholder expansion.
- `test_split_and_jump_history.cpp` (`test_split_and_jump_history`): Behavioral tests for `CursorJumpHistory` (`Ctrl+O` / `Ctrl+I`) and shared-buffer split synchronization.
- `test_what_key_and_previews.cpp` (`test_what_key_and_previews`): Behavioral tests for the unified `KeySequenceDispatcher` (`KeyChordDispatcher`), `WhichKeyPopup` (`WhatKeyPopup`), and Vim `<leader>` chord routing.
- `test_keybinding_trie_manager.cpp` (`test_keybinding_trie_manager`): Core tests for arbitrary-depth `KeyStroke`/`KeySequence`, `KeyBindingTrie` auto-categorization and cycle prevention, unified `KeyChordTrie` defaults, `KeyBindingManager` 5-case conflict detection and all 5 ambiguous-prefix policies, all 15 `[which_key]` preferences with legacy delay migration, bounded JSON import/export, and `CommandRegistry` integration.
- `test_org_mode_core.cpp` (`test_org_mode_core`): Headless tests for built-in Org-mode (`.org`, `.org_archive`) detection, `OrgDocumentParser`, `TreeSitterOrgLexer` with `#+begin_src <lang>` language injection, `OrgAstOutlineProvider` nested outline and folding, `data_doc` gating, file icons, open-file filters, Search Everywhere indexing, and `clangd` exclusion.
- `test_org_mode_actions.cpp` (`test_org_mode_actions`): Headless tests for `OrgActions` (TODO workflow cycling, checkbox toggling with `[n/m]`/`[n%]` progress cookies, UTF-8 pipe table alignment with untouched `#+TBLFM:`, link classification and security blocks), `.org`-only context menu gating (`editorContextOrgMenu`), single-step Undo, workspace-confined `file:` links, and `Editor Org` command/dispatcher integration.

### LSP Clients & Language Services

- `test_lsp_client_registry.cpp`: Unit tests for `ILspClient` and `LspClientRegistry` file routing and dynamic server registration.
- `test_clangd_gpu_sdk_gating.cpp` (`test_clangd_gpu_sdk_gating`): Headless Red-Green TDD tests for CUDA (`.cu`/`.cuh`) and ROCm/HIP (`.hip`) `clangd` gating (`GpuSdkDetector`), SDK isolation, `libdevice` policy, `compile_commands.json`/trusted `.clangd` overrides, cache invalidation, workspace-open GPU-only gating, and skip-log deduplication.
- `test_polyglot_lsp_client.cpp`: Unit tests for `PolyglotLspClient` (`rust-analyzer`, `zls`, `ols`), trust gating, and transactional `WorkspaceEdit` application.
- `test_lsp_code_actions.cpp` (`lsp_code_actions_tests`): Unit tests for LSP `textDocument/codeAction` capabilities, serialization, and `codeAction/resolve`.
- `test_lsp_code_actions_ui.cpp` (`lsp_code_actions_ui_tests`): Offscreen editor UI tests for gutter lightbulb non-collision and `Alt+Enter` / Vim `ga` triggers.
- `test_lsp_completion_popup.cpp` (`test_lsp_completion_popup`): Unit and offscreen UI tests for LSP completion trigger suppression and popup window flags.
- `test_lsp_hierarchy.cpp` (`lsp_hierarchy_tests`): Unit tests for LSP Call Hierarchy and Type Hierarchy JSON parsing and cycle detection.
- `test_lsp_inlay_hints.cpp` (`test_lsp_inlay_hints`): Unit and offscreen rendering/hit-testing tests for LSP `textDocument/inlayHint`.
- `test_lsp_refactor_adapter.cpp`: Unit tests for `LspRefactorAdapter` UTF-8/UTF-16 position mapping, multi-file edits, and `[LSP]`/`[AST]` action deduplication.
- `test_lsp_semantic_tokens.cpp` (`lsp_semantic_tokens_tests`): Unit tests for LSP 3.17 Semantic Tokens 5-tuple delta decoding and `SemanticTokensDelta`.
- `test_lsp_signature_help.cpp` (`lsp_signature_help`): Unit and offscreen widget tests for LSP `textDocument/signatureHelp` and UTF-16 active parameter slicing.
- `test_fortran_toolchain.cpp`: Unit and offscreen UI tests for `fortls` LSP integration and `FortranArrayDescriptorResolver`.

### Structural AST & Language Refactoring Engines

- `test_refactor_registry.cpp`: Headless unit tests for polymorphic `IRefactorAction`, `ILanguageRefactorProvider`, `ActionInputSpec`, and `RefactorRegistry`.
- `test_refactor_validator.cpp`: Headless unit tests for `RefactorTypes`, `DocumentRevision` optimistic concurrency, and `RefactorValidator` overlap/UTF-8 checks.
- `test_refactor_languages.cpp`: Headless unit tests for C, C++, Fortran (free/fixed), and dialect-aware Assembly baseline providers.
- `test_structural_ast_refactor_core.cpp`: Unit tests for the shared structural AST refactoring core (`src/core/refactor/ast/`).
- `test_extract_refactor_engine.cpp`: Headless unit tests for `ExtractRefactorEngine` (C/C++ free functions, class/struct methods, `for`-loop declarations, `#include` boundaries, `const` preservation).
- `test_constructor_generator.cpp`: Headless unit tests for `ConstructorGenerator` (`explicit` specifier, declaration-order member initialization).
- `test_comparison_operator_generator.cpp`: Headless unit tests for `ComparisonOperatorGenerator` (C++20/23 defaulted `operator<=>`).
- `test_special_members_generator.cpp`: Headless unit tests for `SpecialMembersGenerator` (Rule of 5 in Default/Delete/Stub modes).
- `test_header_source_mover.cpp`: Headless unit tests for `HeaderSourceMover` (`.hpp` <-> `.cpp` synchronized declaration/definition moves).
- `test_rust_refactor_engine.cpp`: Unit tests for the AST-backed Rust refactoring engine (`src/core/refactor/rust/`).
- `test_zig_refactor_engine.cpp`: Unit tests for the AST-backed Zig refactoring engine (`src/core/refactor/zig/`).
- `test_odin_refactor_engine.cpp`: Unit tests for the AST-backed Odin refactoring engine (`src/core/refactor/odin/`).
- `test_asm_refactor_engine.cpp`: Unit and conditional host-assembler tests for the AST/CFG-backed Assembly refactoring engine (`src/core/refactor/asm/`).
- `test_asm_refactor_gates.cpp`: Real host assembler verification gates (NASM, GAS x86-64 `as --64`, AArch64, ARM32 when installed).
- `test_makefile_refactor_engine.cpp` (`test_makefile_refactor_engine`): Headless Red-Green TDD tests for the AST-backed Makefile refactoring engine (`src/core/refactor/makefile/`) and Makefile outline/fold extraction.

### Plugin ABI v2.0-v2.2, Plugin Manager & LuaJIT Host

- `test_dummy_plugin.c`: Pure C99 ABI v2.0 test plugin compiled as a fixture to verify `gridlock_host_api_t` handshake, ELF constructor canary gating, and legacy v1.0 ABI rejection (`-DGRIDLOCK_TEST_BAD_ABI_MAJOR=1`).
- `test_plugin_abi.cpp` (`plugin_abi_tests`): ABI v2.0 layout, vtable handshake, and Milestone 1 subsystem contract tests.
- `test_plugin_abi_v2.cpp` (`plugin_abi_v2_tests`): Keymap trie chords, canvas panel commands, workspace trust, and extended v2.0/v2.1 plugin host tests.
- `test_plugin_abi_v22_ide_hooks.cpp`: End-to-end tests for ABI v2.2 (`0x00020002u`) IDE hooks (build provider, refactor, LSP profile, formatter, and file-icon registration).
- `test_plugin_language_pack_c99.cpp`: End-to-end tests for ABI v2.2 pure-C99 language metadata, diagnostic parser hooks, and starter language-pack loading.
- `test_plugin_manager.cpp` (`plugin_manager_tests`): Headless tests for `PluginManager` discovery, `UserGlobal` SHA-256 verification against `plugins-lock.toml`, and workspace trust gates.
- `test_lua_plugin_host.cpp` (`lua_plugin_tests`): End-to-end tests for the optional `gridlock_lua` Tier-2 plugin host and deny-by-default untrusted-workspace sandboxing.
- `test_lua_vm_lifetimes.cpp` (`lua_vm_lifetimes_tests`): Regression tests for Lua VM reload callback lifetimes and teardown safety.
- `test_init_lua_loader.cpp` (`init_lua_loader_tests`): Unit tests for global `<config_dir>/init.lua` loading, sandbox safety, watchdog limits, and `--no-init-lua`.
- `test_batch_lua_runner.cpp` (`batch_lua_runner_tests`): Unit and integration tests for `--batch-script` and `BatchLuaRunner` restricted stdlib sandboxing.
- `test_lua_file_color_highlight.cpp`: Headless tests for Lua `gl.colors.*` bindings exposing `FileColorHighlightService`.
- `test_lua_git_patch_email.cpp`: Headless tests for Lua `gl.git.*` patch/email bindings.

### Git & VCS Services

- `test_git_and_plugin_security.cpp`: Regression tests for hardened Git subprocess arguments, ref validation, and plugin installer trust gates.
- `test_git_workflow_service.cpp`: Unit and temporary-repo async tests for `GitWorkflowService`.
- `test_git_commit_graph.cpp`: Unit tests for `GitCommitGraphLayout` and `GitCommitGraphModel` lane assignment and topological ordering.
- `test_git_gutter.cpp` (`test_git_gutter`): Behavioral tests for `GitGutterWorker` unified diff hunk parsing and atomic hunk revert.
- `test_git_admin_service.cpp`: `QTemporaryDir` tests for `GitAdminService` worktree, GC, and submodule workflows.
- `test_git_notes_service.cpp`: Async tests for `GitNotesService` against temporary Git repositories.
- `test_git_patch_email_service.cpp`: `QTemporaryDir` tests for `GitPatchEmailService` (`format-patch`, `am`, `apply`).
- `test_git_plumbing_service.cpp`: `QTemporaryDir` tests for `GitPlumbingService` object/index inspection.
- `test_git_power_ops_service.cpp`: Async tests for `GitPowerOpsService` (bisect, reflog, cherry-pick, rebase).
- `test_git_setup_config_service.cpp`: `QTemporaryDir` tests for `GitSetupConfigService` (`init`, `clone`, `config`, aliases, credentials, `bugreport`, `help`).

### Execution Control, Batch Mode, HPC & Binary Analysis

- `test_advanced_features.hpp`, `test_advanced_features.cpp` (`advanced_features_tests`): Verifies `DeadlockAnalyzer` blocking MPI call patterns, `SIGFPE` trap configuration, conditional breakpoint emission, and variable delta highlighting.
- `test_execution_control_core.cpp` (`test_execution_control_core`): Unit tests for `EventPointRegistry`, `TriggerEvaluator`, and `ActionPipeline`.
- `test_symbolic_breakpoints.cpp` (`symbolic_breakpoints_tests`): Tests for `BreakpointManager` symbolic function breakpoints and persistence.
- `test_backend_coordinator_polymorphism.cpp`: Tests proving analyzers, MCP, docks, `HpcBackend`, and `BatchRunner` operate polymorphically via `IBackendCoordinator`.
- `test_dap_eventpoints_and_checkpoints.cpp`: Regression tests for DAP `rankStopped`, `osTid` contract, watchpoint deferral, `stopSession`, and EventPoint/checkpoint sync.
- `test_debugger_lifetimes.cpp`: Regression tests for debugger, coordinator, analyzer, and plugin breakpoint teardown lifetimes.
- `test_debugger_safe_init_and_fifo.cpp`: Regression tests for GDB/LLDB-DAP safe-init flags, untrusted workspace guards, and `0700` FIFO permissions.
- `test_debugger_autoload_console_and_stop.cpp`: Regression tests for GDB auto-load safe-path xmethods, GDB console `204` dual-echo suppression, untrusted `Ctrl+F5` launch env gating, and LLDB-DAP `stopAll()` reaping of stopped inferiors.
- `test_debug_step_mode_controller.cpp`: Unit tests for Auto-Assembly Step Mode transitions on sourceless frames.
- `test_batch_mode.cpp` (`batch_mode_tests`): Unit and headless CLI integration tests for `gridlock --batch` and `BatchRunner`.
- `test_slurm_and_remote_target.cpp` (`slurm_and_remote_target_tests`): Hardening tests for `LocalSlurmBackend`, `SlurmScriptBuilder`, and `RemoteTargetConfig`.
- `test_caliper_presets.cpp` (`caliper_preset_tests`): Unit and widget tests for LLNL Caliper `CALI_CONFIG` presets, TOML persistence, and Execution Center controls.
- `test_mpi_collective_analyzer.cpp` (`mpi_collective_analyzer_tests`): Unit, offscreen UI, and Lua binding tests for `MpiCollectiveAnalyzer`.
- `test_mpi_queue_analyzer.cpp`: Unit and offscreen UI tests for `MpiQueueAnalyzer`, `MpiMessageQueueWidget`, and `gl.mpi.queues`.
- `test_hardware_topology.cpp` (`test_hardware_topology`): Unit and offscreen UI tests for `HardwareTopologyProbe` using synthetic Linux sysfs/proc fixtures.
- `test_fp_diagnostics.cpp` (`test_fp_diagnostics`): Unit and offscreen UI tests for hardware FP exception trap controls and direct register write commands.
- `test_elf_assembly_variables.cpp` (`test_elf_assembly_variables`): Unit and offscreen UI tests for `ElfBinaryInspector` data-symbol filtering.
- `test_register_simd_and_mpir.cpp` (`test_register_simd_and_mpir`): Unit and offscreen UI tests for SIMD register lane formatting and MPIR proctable decoding.
- `test_capstone_decoder.cpp` (`capstone_decoder_tests`): Headless QTest suite for optional Capstone `x86_64`/`AArch64` decoding, CFG partitioning, and `objdump` fallback.
- `test_source_path_mapper.cpp`: Unit tests for DWARF source-path remapping and longest-prefix precedence.
- `test_sysv_abi_decoder.cpp`: Unit tests for System V AMD64 ABI argument decoding, pointer heuristics, and cast formatting.
- `test_concurrency_and_marshaling.cpp` (`concurrency_and_marshaling_tests`): Regression tests for seqlock SHM hardening, POSIX `mmap` worker-thread ownership, and marshaling safety.

## Expected Behavior & Invariants

- **Strict Config Sandboxing**: Config-mutating suites save and restore `GRIDLOCK_TEST_CONFIG_DIR` / `ConfigManager::setConfigDirectoryOverride(...)` around `QTemporaryDir` instances so test runs never touch `~/.config/gridlock/config.toml`.
- **Minimal GUI Surface**: Core targets avoid instantiating `MainWindow` unless explicitly exercising a lightweight offscreen widget companion.
- **Security Regression Discipline**: Every bounds, trust-gate, shell-quoting, or sandbox fix must ship with a dedicated regression test in `tests/core/`.

## Maintainer & Agent Notes

- Keep every test `.hpp`/`.cpp` file strictly under `< 950` lines.
- Register new targets across Bazel (`BUILD.bazel` / `bazel/tests_*.bzl`), `CMakeLists.txt`, and `meson.build` (preserving `qt6.compile_moc` entries for `.cpp`-defined `QObject` classes).
- Update this `README.md` whenever adding, moving, or retiring core test suites.

## Verification

Run core test suites across any supported build system:

- **Bazel:** `bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(config_tests|layout_profiles_tests|docset_tests|cliparser_tests|advanced_features_tests|plugin_abi_tests|plugin_manager_tests|test_editor_core)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir config_tests layout_profiles_tests docset_tests cliparser_tests advanced_features_tests plugin_abi_tests plugin_manager_tests test_editor_core --print-errorlogs`
