"""Core, build, HPC, binary, CLI, MCP, and plugin unit test targets."""

load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")
load(
    "//bazel:common.bzl",
    "HOST_COPTS",
    "QT6_TEST_LINKOPTS",
    "QT_WIDGET_TEST_COPTS",
    "qt_moc_cpp",
    "qt_moc_cpp_group",
    "qt_moc_group",
)

def define_core_tests():
    """Registers core, build, HPC, binary, CLI, MCP, and plugin test targets."""
    qt_moc_group(
        name = "fake_backend_coordinator_moc",
        headers = ["tests/support/FakeBackendCoordinator.hpp"],
    )

    cc_library(
        name = "fake_backend_coordinator_support",
        testonly = True,
        srcs = [
            "tests/support/FakeBackendCoordinator.cpp",
            ":fake_backend_coordinator_moc",
        ],
        hdrs = ["tests/support/FakeBackendCoordinator.hpp"],
        copts = HOST_COPTS,
        includes = ["tests"],
        deps = [":gridlock_hpc"],
    )

    cc_test(
        name = "test_editor_core",
        srcs = ["tests/core/test_editor_core.cpp"],
        copts = HOST_COPTS,
        deps = [":gridlock_editor_core"],
    )

    qt_moc_group(
        name = "coordinator_tests_moc",
        headers = ["tests/hpc/test_coordinator.hpp"],
    )

    cc_test(
        name = "coordinator_tests",
        srcs = [
            "tests/hpc/test_coordinator.cpp",
            "tests/hpc/test_coordinator.hpp",
            "tests/hpc/test_gdb_hardening.cpp",
            ":coordinator_tests_moc",
        ],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_hpc"],
    )

    qt_moc_group(
        name = "config_tests_moc",
        headers = ["tests/core/test_config.hpp"],
    )

    cc_test(
        name = "config_tests",
        srcs = [
            "tests/core/test_config.cpp",
            "tests/core/test_config_autoreload.cpp",
            "tests/core/test_config_profiles.cpp",
            "tests/core/test_config.hpp",
            ":config_tests_moc",
        ],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_hpc"],
    )

    qt_moc_group(
        name = "docset_tests_moc",
        headers = ["tests/core/test_docset.hpp"],
    )

    cc_test(
        name = "docset_tests",
        srcs = [
            "tests/core/test_docset.cpp",
            "tests/core/test_docset.hpp",
            ":docset_tests_moc",
        ],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core"],
    )

    qt_moc_group(
        name = "dap_suite_moc",
        headers = [
            "tests/dap/test_dap_parser.hpp",
            "tests/dap/test_dap_variables.hpp",
            "tests/dap/test_dap_lifecycle.hpp",
            "tests/dap/test_dap_native_bridge.hpp",
        ],
    )

    cc_test(
        name = "test_dap_suite",
        srcs = [
            "tests/dap/test_dap_suite_main.cpp",
            "tests/dap/test_dap_parser.cpp",
            "tests/dap/test_dap_parser.hpp",
            "tests/dap/test_dap_variables.cpp",
            "tests/dap/test_dap_variables.hpp",
            "tests/dap/test_dap_lifecycle.cpp",
            "tests/dap/test_dap_lifecycle.hpp",
            "tests/dap/test_dap_native_bridge.cpp",
            "tests/dap/test_dap_native_bridge.hpp",
            ":dap_suite_moc",
        ],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_hpc"],
    )

    qt_moc_cpp(
        name = "layout_profiles_tests_moc",
        src = "tests/core/test_layout_profiles.cpp",
    )

    cc_test(
        name = "layout_profiles_tests",
        srcs = ["tests/core/test_layout_profiles.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":layout_profiles_tests_moc"],
    )

    qt_moc_cpp(
        name = "caliper_preset_tests_moc",
        src = "tests/core/test_caliper_presets.cpp",
    )

    cc_test(
        name = "caliper_preset_tests",
        srcs = ["tests/core/test_caliper_presets.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":caliper_preset_tests_moc"],
    )

    qt_moc_group(
        name = "hpc_core_suite_hdr_moc",
        headers = [
            "tests/core/test_stride_security.hpp",
            "tests/hpc/test_sanitizer.hpp",
            "tests/hpc/test_memory_export.hpp",
        ],
    )

    qt_moc_cpp_group(
        name = "hpc_core_suite_cpp_moc",
        srcs = [
            "tests/core/test_sysv_abi_decoder.cpp",
            "tests/core/test_source_path_mapper.cpp",
            "tests/core/test_debug_step_mode_controller.cpp",
            "tests/hpc/test_memory_differ.cpp",
            "tests/hpc/test_finalize_wait_detection.cpp",
            "tests/hpc/test_adversarial_parsers.cpp",
            "tests/hpc/test_ompd_hierarchy.cpp",
            "tests/hpc/test_omp_concurrency.cpp",
            "tests/hpc/test_omp_task_affinity.cpp",
            "tests/hpc/test_mpi_communicator_registry.cpp",
            "tests/hpc/test_mpi_datatype_and_collectives.cpp",
            "tests/hpc/test_mpi_rma_and_persistent.cpp",
            "tests/hpc/test_mpi_deterministic_replay.cpp",
            "tests/hpc/test_hybrid_mpi_omp_analyzer.cpp",
        ],
    )

    cc_test(
        name = "test_hpc_core_suite",
        srcs = [
            "tests/hpc/test_hpc_core_suite_main.cpp",
            "tests/core/test_sysv_abi_decoder.cpp",
            "tests/core/test_source_path_mapper.cpp",
            "tests/core/test_debug_step_mode_controller.cpp",
            "tests/core/test_stride_security.cpp",
            "tests/core/test_stride_security.hpp",
            "tests/hpc/test_sanitizer.cpp",
            "tests/hpc/test_sanitizer.hpp",
            "tests/hpc/test_memory_export.cpp",
            "tests/hpc/test_memory_export.hpp",
            "tests/hpc/test_memory_differ.cpp",
            "tests/hpc/test_finalize_wait_detection.cpp",
            "tests/hpc/test_adversarial_parsers.cpp",
            "tests/hpc/test_ompd_hierarchy.cpp",
            "tests/hpc/test_omp_concurrency.cpp",
            "tests/hpc/test_omp_task_affinity.cpp",
            "tests/hpc/test_mpi_communicator_registry.cpp",
            "tests/hpc/test_mpi_datatype_and_collectives.cpp",
            "tests/hpc/test_mpi_rma_and_persistent.cpp",
            "tests/hpc/test_mpi_deterministic_replay.cpp",
            "tests/hpc/test_hybrid_mpi_omp_analyzer.cpp",
            ":hpc_core_suite_hdr_moc",
        ],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_hpc", ":hpc_core_suite_cpp_moc"],
    )

    qt_moc_cpp(
        name = "tier1_leaf_modules_tests_moc",
        src = "tests/core/test_tier1_leaf_modules.cpp",
    )

    cc_test(
        name = "tier1_leaf_modules_tests",
        srcs = ["tests/core/test_tier1_leaf_modules.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_hpc", ":tier1_leaf_modules_tests_moc"],
    )

    qt_moc_cpp(
        name = "calculator_engine_tests_moc",
        src = "tests/core/test_calculator_engine.cpp",
    )

    cc_test(
        name = "calculator_engine_tests",
        srcs = ["tests/core/test_calculator_engine.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":calculator_engine_tests_moc"],
    )

    qt_moc_cpp(
        name = "init_lua_loader_tests_moc",
        src = "tests/core/test_init_lua_loader.cpp",
    )

    cc_test(
        name = "init_lua_loader_tests",
        srcs = ["tests/core/test_init_lua_loader.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":init_lua_loader_tests_moc"],
    )

    qt_moc_cpp(
        name = "batch_lua_runner_tests_moc",
        src = "tests/core/test_batch_lua_runner.cpp",
    )

    cc_test(
        name = "batch_lua_runner_tests",
        srcs = ["tests/core/test_batch_lua_runner.cpp"],
        copts = HOST_COPTS,
        data = [":gridlock"],
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_BIN_PATH=\\"./gridlock\\"'],
        deps = [":gridlock_hpc", ":batch_lua_runner_tests_moc"],
    )

    qt_moc_cpp(
        name = "slurm_and_remote_target_tests_moc",
        src = "tests/core/test_slurm_and_remote_target.cpp",
    )

    cc_test(
        name = "slurm_and_remote_target_tests",
        srcs = ["tests/core/test_slurm_and_remote_target.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_hpc", ":slurm_and_remote_target_tests_moc"],
    )

    qt_moc_cpp(
        name = "os_threads_and_deadlock_tests_moc",
        src = "tests/hpc/test_os_threads_and_deadlock.cpp",
    )

    cc_test(
        name = "os_threads_and_deadlock_tests",
        srcs = ["tests/hpc/test_os_threads_and_deadlock.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        data = [
            ":libgridlock_pthread.so",
            ":pthread_contention_smoke",
        ],
        env = {"GRIDLOCK_PTHREAD_SO": "./libgridlock_pthread.so"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_PTHREAD_SMOKE_BIN=\\"./pthread_contention_smoke\\"'],
        deps = [":gridlock_ui", ":os_threads_and_deadlock_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_refactor_validator_moc",
        src = "tests/core/test_refactor_validator.cpp",
    )

    cc_test(
        name = "test_refactor_validator",
        srcs = ["tests/core/test_refactor_validator.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_refactor_validator_moc"],
    )

    qt_moc_cpp(
        name = "test_structural_ast_refactor_core_moc",
        src = "tests/core/test_structural_ast_refactor_core.cpp",
    )

    cc_test(
        name = "test_structural_ast_refactor_core",
        srcs = ["tests/core/test_structural_ast_refactor_core.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_structural_ast_refactor_core_moc"],
    )

    qt_moc_cpp(
        name = "test_rust_refactor_engine_moc",
        src = "tests/core/test_rust_refactor_engine.cpp",
    )

    cc_test(
        name = "test_rust_refactor_engine",
        srcs = ["tests/core/test_rust_refactor_engine.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_rust_refactor_engine_moc"],
    )

    qt_moc_cpp(
        name = "test_zig_refactor_engine_moc",
        src = "tests/core/test_zig_refactor_engine.cpp",
    )

    cc_test(
        name = "test_zig_refactor_engine",
        srcs = ["tests/core/test_zig_refactor_engine.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_zig_refactor_engine_moc"],
    )

    qt_moc_cpp(
        name = "test_clangd_gpu_sdk_gating_moc",
        src = "tests/core/test_clangd_gpu_sdk_gating.cpp",
    )

    cc_test(
        name = "test_clangd_gpu_sdk_gating",
        srcs = ["tests/core/test_clangd_gpu_sdk_gating.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_clangd_gpu_sdk_gating_moc"],
    )

    qt_moc_cpp(
        name = "test_odin_refactor_engine_moc",
        src = "tests/core/test_odin_refactor_engine.cpp",
    )

    cc_test(
        name = "test_odin_refactor_engine",
        srcs = ["tests/core/test_odin_refactor_engine.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_odin_refactor_engine_moc"],
    )

    qt_moc_cpp(
        name = "test_asm_refactor_engine_moc",
        src = "tests/core/test_asm_refactor_engine.cpp",
    )

    cc_test(
        name = "test_asm_refactor_engine",
        srcs = ["tests/core/test_asm_refactor_engine.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_asm_refactor_engine_moc"],
    )

    qt_moc_cpp(
        name = "test_asm_refactor_gates_moc",
        src = "tests/core/test_asm_refactor_gates.cpp",
    )

    cc_test(
        name = "test_asm_refactor_gates",
        srcs = ["tests/core/test_asm_refactor_gates.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_asm_refactor_gates_moc"],
    )

    qt_moc_cpp(
        name = "test_refactor_registry_moc",
        src = "tests/core/test_refactor_registry.cpp",
    )

    cc_test(
        name = "test_refactor_registry",
        srcs = ["tests/core/test_refactor_registry.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_refactor_registry_moc"],
    )

    qt_moc_cpp(
        name = "test_refactor_languages_moc",
        src = "tests/core/test_refactor_languages.cpp",
    )

    cc_test(
        name = "test_refactor_languages",
        srcs = ["tests/core/test_refactor_languages.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_refactor_languages_moc"],
    )

    qt_moc_cpp(
        name = "test_extract_refactor_engine_moc",
        src = "tests/core/test_extract_refactor_engine.cpp",
    )

    cc_test(
        name = "test_extract_refactor_engine",
        srcs = ["tests/core/test_extract_refactor_engine.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_extract_refactor_engine_moc"],
    )

    qt_moc_cpp(
        name = "test_constructor_generator_moc",
        src = "tests/core/test_constructor_generator.cpp",
    )

    cc_test(
        name = "test_constructor_generator",
        srcs = ["tests/core/test_constructor_generator.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_constructor_generator_moc"],
    )

    qt_moc_cpp(
        name = "test_special_members_generator_moc",
        src = "tests/core/test_special_members_generator.cpp",
    )

    cc_test(
        name = "test_special_members_generator",
        srcs = ["tests/core/test_special_members_generator.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_special_members_generator_moc"],
    )

    qt_moc_cpp(
        name = "test_comparison_operator_generator_moc",
        src = "tests/core/test_comparison_operator_generator.cpp",
    )

    cc_test(
        name = "test_comparison_operator_generator",
        srcs = ["tests/core/test_comparison_operator_generator.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_comparison_operator_generator_moc"],
    )

    qt_moc_cpp(
        name = "test_header_source_mover_moc",
        src = "tests/core/test_header_source_mover.cpp",
    )

    cc_test(
        name = "test_header_source_mover",
        srcs = ["tests/core/test_header_source_mover.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_header_source_mover_moc"],
    )

    qt_moc_cpp(
        name = "project_scaffolder_tests_moc",
        src = "tests/core/test_project_scaffolder.cpp",
    )

    cc_test(
        name = "project_scaffolder_tests",
        srcs = [
            "tests/core/test_project_scaffolder.cpp",
        ],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":project_scaffolder_tests_moc"],
    )

    qt_moc_cpp(
        name = "filesystem_resilience_tests_moc",
        src = "tests/core/test_filesystem_resilience.cpp",
    )

    cc_test(
        name = "filesystem_resilience_tests",
        srcs = ["tests/core/test_filesystem_resilience.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":filesystem_resilience_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_keybinding_trie_manager_moc",
        src = "tests/core/test_keybinding_trie_manager.cpp",
    )

    cc_test(
        name = "test_keybinding_trie_manager",
        srcs = ["tests/core/test_keybinding_trie_manager.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":gridlock_plugins", ":test_keybinding_trie_manager_moc"],
    )

    qt_moc_cpp(
        name = "launch_config_tests_moc",
        src = "tests/core/test_launch_config.cpp",
    )

    cc_test(
        name = "launch_config_tests",
        srcs = ["tests/core/test_launch_config.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":launch_config_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_execution_targets_moc",
        src = "tests/core/test_execution_targets.cpp",
    )

    cc_test(
        name = "test_execution_targets",
        srcs = ["tests/core/test_execution_targets.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_execution_targets_moc"],
    )

    qt_moc_cpp(
        name = "state_recovery_tests_moc",
        src = "tests/core/test_state_recovery.cpp",
    )

    cc_test(
        name = "state_recovery_tests",
        srcs = ["tests/core/test_state_recovery.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":state_recovery_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_search_everywhere_extensions_moc",
        src = "tests/core/test_search_everywhere_extensions.cpp",
    )

    cc_test(
        name = "test_search_everywhere_extensions",
        srcs = ["tests/core/test_search_everywhere_extensions.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_search_everywhere_extensions_moc"],
    )

    qt_moc_cpp(
        name = "workspace_replace_tests_moc",
        src = "tests/core/test_workspace_replace.cpp",
    )

    cc_test(
        name = "workspace_replace_tests",
        srcs = ["tests/core/test_workspace_replace.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":workspace_replace_tests_moc"],
    )

    qt_moc_cpp(
        name = "workspace_security_tests_moc",
        src = "tests/core/test_workspace_security.cpp",
    )

    cc_test(
        name = "workspace_security_tests",
        srcs = ["tests/core/test_workspace_security.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":workspace_security_tests_moc"],
    )

    qt_moc_cpp(
        name = "struct_layouts_tests_moc",
        src = "tests/core/test_struct_layouts.cpp",
    )

    cc_test(
        name = "struct_layouts_tests",
        srcs = ["tests/core/test_struct_layouts.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_hpc", ":struct_layouts_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_execution_control_core_moc",
        src = "tests/core/test_execution_control_core.cpp",
    )

    cc_test(
        name = "test_execution_control_core",
        srcs = ["tests/core/test_execution_control_core.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_hpc", ":test_execution_control_core_moc"],
    )

    qt_moc_cpp(
        name = "test_dap_eventpoints_and_checkpoints_moc",
        src = "tests/core/test_dap_eventpoints_and_checkpoints.cpp",
    )

    cc_test(
        name = "test_dap_eventpoints_and_checkpoints",
        srcs = ["tests/core/test_dap_eventpoints_and_checkpoints.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_hpc", ":test_dap_eventpoints_and_checkpoints_moc"],
    )

    qt_moc_cpp(
        name = "test_fp_diagnostics_moc",
        src = "tests/core/test_fp_diagnostics.cpp",
    )

    cc_test(
        name = "test_fp_diagnostics",
        srcs = ["tests/core/test_fp_diagnostics.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_hpc", ":test_fp_diagnostics_moc"],
    )

    qt_moc_cpp(
        name = "test_elf_assembly_variables_moc",
        src = "tests/core/test_elf_assembly_variables.cpp",
    )

    cc_test(
        name = "test_elf_assembly_variables",
        srcs = ["tests/core/test_elf_assembly_variables.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_hpc", ":test_elf_assembly_variables_moc"],
    )

    qt_moc_cpp(
        name = "test_process_runner_moc",
        src = "tests/core/test_process_runner.cpp",
    )

    cc_test(
        name = "test_process_runner",
        srcs = ["tests/core/test_process_runner.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":gridlock_hpc", ":test_process_runner_moc"],
    )

    qt_moc_cpp(
        name = "test_build_system_registry_moc",
        src = "tests/core/test_build_system_registry.cpp",
    )

    cc_test(
        name = "test_build_system_registry",
        srcs = ["tests/core/test_build_system_registry.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_build_system_registry_moc"],
    )

    qt_moc_cpp(
        name = "test_extra_core_build_providers_moc",
        src = "tests/core/test_extra_core_build_providers.cpp",
    )

    cc_test(
        name = "test_extra_core_build_providers",
        srcs = ["tests/core/test_extra_core_build_providers.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_extra_core_build_providers_moc"],
    )

    qt_moc_cpp(
        name = "test_backend_coordinator_polymorphism_moc",
        src = "tests/core/test_backend_coordinator_polymorphism.cpp",
    )

    cc_test(
        name = "test_backend_coordinator_polymorphism",
        srcs = ["tests/core/test_backend_coordinator_polymorphism.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [
            ":fake_backend_coordinator_support",
            ":gridlock_hpc",
            ":gridlock_ui",
            ":test_backend_coordinator_polymorphism_moc",
        ],
    )

    qt_moc_cpp(
        name = "test_cleanup_wiring_moc",
        src = "tests/core/test_cleanup_wiring.cpp",
    )

    cc_test(
        name = "test_cleanup_wiring",
        srcs = ["tests/core/test_cleanup_wiring.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [
            ":fake_backend_coordinator_support",
            ":gridlock_hpc",
            ":gridlock_ui",
            ":test_cleanup_wiring_moc",
        ],
    )

    qt_moc_cpp(
        name = "test_register_simd_and_mpir_moc",
        src = "tests/core/test_register_simd_and_mpir.cpp",
    )

    cc_test(
        name = "test_register_simd_and_mpir",
        srcs = ["tests/core/test_register_simd_and_mpir.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_hpc", ":test_register_simd_and_mpir_moc"],
    )

    qt_moc_cpp(
        name = "mcp_server_tests_moc",
        src = "tests/mcp/test_mcp_server.cpp",
    )

    cc_test(
        name = "mcp_server_tests",
        srcs = [
            "tests/mcp/test_mcp_server.cpp",
            "tests/mcp/McpTestHelpers.hpp",
        ],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_hpc", ":gridlock_plugins", ":mcp_server_tests_moc"],
    )

    qt_moc_cpp(
        name = "capstone_decoder_tests_moc",
        src = "tests/core/test_capstone_decoder.cpp",
    )

    cc_test(
        name = "capstone_decoder_tests",
        srcs = ["tests/core/test_capstone_decoder.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":capstone_decoder_tests_moc"],
    )

    qt_moc_cpp(
        name = "plugin_abi_tests_moc",
        src = "tests/core/test_plugin_abi.cpp",
    )

    cc_test(
        name = "plugin_abi_tests",
        srcs = ["tests/core/test_plugin_abi.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ["GRIDLOCK_PLUGIN_ABI_STANDALONE_MAIN"],
        deps = [":gridlock_plugins", ":plugin_abi_tests_moc"],
    )

    qt_moc_cpp(
        name = "plugin_abi_v2_tests_moc",
        src = "tests/core/test_plugin_abi_v2.cpp",
    )

    cc_test(
        name = "plugin_abi_v2_tests",
        srcs = ["tests/core/test_plugin_abi_v2.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_plugins", ":plugin_abi_v2_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_hardware_topology_moc",
        src = "tests/core/test_hardware_topology.cpp",
    )

    cc_test(
        name = "test_hardware_topology",
        srcs = ["tests/core/test_hardware_topology.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_hardware_topology_moc"],
    )

    qt_moc_cpp(
        name = "mpi_collective_analyzer_tests_moc",
        src = "tests/core/test_mpi_collective_analyzer.cpp",
    )

    cc_test(
        name = "mpi_collective_analyzer_tests",
        srcs = ["tests/core/test_mpi_collective_analyzer.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        data = [":libgridlock_lua.so"],
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_LUA_PLUGIN_SO=\\"libgridlock_lua.so\\"'],
        deps = [":gridlock_ui", ":gridlock_plugins", ":gridlock_hpc", ":mpi_collective_analyzer_tests_moc"],
    )

    qt_moc_cpp(
        name = "symbolic_breakpoints_tests_moc",
        src = "tests/core/test_symbolic_breakpoints.cpp",
    )

    cc_test(
        name = "symbolic_breakpoints_tests",
        srcs = ["tests/core/test_symbolic_breakpoints.cpp"],
        copts = HOST_COPTS,
        data = [":libgridlock_lua.so"],
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_LUA_PLUGIN_SO=\\"libgridlock_lua.so\\"'],
        deps = [":gridlock_plugins", ":gridlock_hpc", ":symbolic_breakpoints_tests_moc"],
    )

    qt_moc_cpp(
        name = "concurrency_and_marshaling_tests_moc",
        src = "tests/core/test_concurrency_and_marshaling.cpp",
    )

    cc_test(
        name = "concurrency_and_marshaling_tests",
        srcs = ["tests/core/test_concurrency_and_marshaling.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_plugins", ":gridlock_hpc", ":concurrency_and_marshaling_tests_moc"],
    )

    qt_moc_group(
        name = "advanced_features_tests_moc",
        headers = ["tests/core/test_advanced_features.hpp"],
    )

    cc_test(
        name = "advanced_features_tests",
        srcs = [
            "tests/core/test_advanced_features.cpp",
            "tests/core/test_advanced_features.hpp",
            ":advanced_features_tests_moc",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_hpc"],
    )

    qt_moc_cpp(
        name = "batch_mode_tests_moc",
        src = "tests/core/test_batch_mode.cpp",
    )

    cc_test(
        name = "batch_mode_tests",
        srcs = ["tests/core/test_batch_mode.cpp"],
        copts = HOST_COPTS,
        data = [":gridlock"],
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_BIN_PATH=\\"./gridlock\\"'],
        tags = ["exclusive"],
        deps = [":gridlock_hpc", ":batch_mode_tests_moc"],
    )

    qt_moc_cpp(
        name = "build_profiles_tests_moc",
        src = "tests/core/test_build_profiles.cpp",
    )

    cc_test(
        name = "build_profiles_tests",
        srcs = ["tests/core/test_build_profiles.cpp"],
        copts = HOST_COPTS,
        data = native.glob(["tutorial/*.s"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":build_profiles_tests_moc"],
    )

    qt_moc_cpp(
        name = "make_autotools_tests_moc",
        src = "tests/core/test_make_autotools.cpp",
    )

    cc_test(
        name = "make_autotools_tests",
        srcs = ["tests/core/test_make_autotools.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":make_autotools_tests_moc"],
    )

    qt_moc_cpp(
        name = "toolchain_builds_tests_moc",
        src = "tests/core/test_toolchain_builds.cpp",
    )

    cc_test(
        name = "toolchain_builds_tests",
        srcs = ["tests/core/test_toolchain_builds.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":toolchain_builds_tests_moc"],
    )

    qt_moc_cpp(
        name = "build_trust_and_shell_safety_tests_moc",
        src = "tests/core/test_build_trust_and_shell_safety.cpp",
    )

    cc_test(
        name = "build_trust_and_shell_safety_tests",
        srcs = ["tests/core/test_build_trust_and_shell_safety.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":build_trust_and_shell_safety_tests_moc"],
    )

    qt_moc_cpp(
        name = "git_and_plugin_security_tests_moc",
        src = "tests/core/test_git_and_plugin_security.cpp",
    )

    cc_test(
        name = "git_and_plugin_security_tests",
        srcs = ["tests/core/test_git_and_plugin_security.cpp"],
        copts = HOST_COPTS,
        data = native.glob(["include/**"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_plugins", ":git_and_plugin_security_tests_moc"],
    )

    qt_moc_cpp(
        name = "debugger_safe_init_and_fifo_tests_moc",
        src = "tests/core/test_debugger_safe_init_and_fifo.cpp",
    )

    cc_test(
        name = "debugger_safe_init_and_fifo_tests",
        srcs = ["tests/core/test_debugger_safe_init_and_fifo.cpp"],
        copts = HOST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_hpc", ":debugger_safe_init_and_fifo_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_debugger_autoload_console_and_stop_moc",
        src = "tests/core/test_debugger_autoload_console_and_stop.cpp",
    )

    cc_test(
        name = "test_debugger_autoload_console_and_stop",
        srcs = ["tests/core/test_debugger_autoload_console_and_stop.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_debugger_autoload_console_and_stop_moc"],
    )

    qt_moc_cpp(
        name = "mi_parser_tests_moc",
        src = "tests/hpc/test_mi_parser.cpp",
    )

    cc_test(
        name = "mi_parser_tests",
        srcs = ["tests/hpc/test_mi_parser.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        data = native.glob(["tests/hpc/fixtures/**"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_MI_FIXTURES_DIR=\\"tests/hpc/fixtures\\"'],
        deps = [":gridlock_ui", ":mi_parser_tests_moc"],
    )

    qt_moc_cpp(
        name = "cliparser_tests_moc",
        src = "tests/core/test_cliparser.cpp",
    )

    cc_test(
        name = "cliparser_tests",
        srcs = ["tests/core/test_cliparser.cpp"],
        copts = HOST_COPTS,
        data = [
            ":gridlock",
            ":test_dummy_plugin",
            ":test_bad_abi_plugin",
        ],
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = [
            'GRIDLOCK_BIN_PATH=\\"./gridlock\\"',
            'GRIDLOCK_TEST_DUMMY_PLUGIN_SO=\\"./libtest_dummy_plugin.so\\"',
            'GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO=\\"./libtest_bad_abi_plugin.so\\"',
        ],
        tags = ["exclusive"],
        deps = [":gridlock_plugins", ":cliparser_tests_moc"],
    )

    qt_moc_cpp(
        name = "plugin_manager_tests_moc",
        src = "tests/core/test_plugin_manager.cpp",
    )

    cc_test(
        name = "plugin_manager_tests",
        srcs = ["tests/core/test_plugin_manager.cpp"],
        copts = HOST_COPTS,
        data = [
            ":test_dummy_plugin",
            ":test_bad_abi_plugin",
            ":libsparse_matrix_viz.so",
            ":libgridlock_lua.so",
            "tests/core/test_dummy_plugin.c",
        ] + native.glob(["include/**"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = [
            'GRIDLOCK_TEST_DUMMY_PLUGIN_SO=\\"./libtest_dummy_plugin.so\\"',
            'GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO=\\"./libtest_bad_abi_plugin.so\\"',
            'GRIDLOCK_TEST_DUMMY_PLUGIN_SRC=\\"tests/core/test_dummy_plugin.c\\"',
            'GRIDLOCK_TEST_INCLUDE_DIR=\\"include\\"',
            'GRIDLOCK_EXAMPLE_SPARSE_MATRIX_SO=\\"./libsparse_matrix_viz.so\\"',
            'GRIDLOCK_LUA_PLUGIN_SO=\\"./libgridlock_lua.so\\"',
        ],
        deps = [":gridlock_plugins", ":plugin_manager_tests_moc"],
    )

    qt_moc_cpp(
        name = "mcp_plugins_and_e2e_tests_moc",
        src = "tests/mcp/test_mcp_plugins_and_e2e.cpp",
    )

    cc_test(
        name = "mcp_plugins_and_e2e_tests",
        srcs = [
            "tests/mcp/McpTestHelpers.hpp",
            "tests/mcp/test_mcp_plugins_and_e2e.cpp",
        ],
        copts = HOST_COPTS,
        data = [
            ":gridlock",
            ":libgridlock_lua.so",
        ] + native.glob([
            "include/**",
            "tutorial/**",
        ]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        env_inherit = ["PATH"],
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = [
            'GRIDLOCK_BIN_PATH=\\"./gridlock\\"',
            'GRIDLOCK_SOURCE_DIR=\\".\\"',
            'GRIDLOCK_PLAYGROUND_INCLUDE_DIR=\\"include\\"',
            'GRIDLOCK_LUA_PLUGIN_SO=\\"./libgridlock_lua.so\\"',
        ],
        tags = ["exclusive"],
        deps = [
            ":gridlock_hpc",
            ":gridlock_plugins",
            ":mcp_plugins_and_e2e_tests_moc",
        ],
    )

