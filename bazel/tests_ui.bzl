"""Editor, LSP, Git, Lua-backed, widget, and MainWindow UI test targets."""

load("@rules_cc//cc:defs.bzl", "cc_test")
load(
    "//bazel:common.bzl",
    "HOST_COPTS",
    "QT6_TEST_LINKOPTS",
    "QT_WIDGET_TEST_COPTS",
    "qt_moc_cpp",
    "qt_moc_group",
)

def define_ui_tests():
    """Registers editor, LSP, Git, Lua-backed, widget, and MainWindow UI test targets."""
    qt_moc_group(
        name = "lsp_tests_moc",
        headers = ["tests/hpc/test_lsp.hpp"],
    )

    cc_test(
        name = "lsp_tests",
        srcs = [
            "tests/hpc/test_lsp.cpp",
            "tests/hpc/test_lsp.hpp",
            ":lsp_tests_moc",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui"],
    )

    qt_moc_cpp(
        name = "caliper_report_tests_moc",
        src = "tests/ui/test_caliper_report_widget.cpp",
    )

    cc_test(
        name = "caliper_report_tests",
        srcs = ["tests/ui/test_caliper_report_widget.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":caliper_report_tests_moc"],
    )

    qt_moc_cpp(
        name = "html_doc_browser_tests_moc",
        src = "tests/ui/test_html_doc_browser.cpp",
    )

    cc_test(
        name = "html_doc_browser_tests",
        srcs = [
            "tests/ui/test_html_doc_browser.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":html_doc_browser_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_git_notes_service_moc",
        src = "tests/core/test_git_notes_service.cpp",
    )

    cc_test(
        name = "test_git_notes_service",
        srcs = ["tests/core/test_git_notes_service.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_git_notes_service_moc"],
    )

    qt_moc_cpp(
        name = "test_git_power_ops_service_moc",
        src = "tests/core/test_git_power_ops_service.cpp",
    )

    cc_test(
        name = "test_git_power_ops_service",
        srcs = ["tests/core/test_git_power_ops_service.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_git_power_ops_service_moc"],
    )

    qt_moc_cpp(
        name = "test_git_setup_config_service_moc",
        src = "tests/core/test_git_setup_config_service.cpp",
    )

    cc_test(
        name = "test_git_setup_config_service",
        srcs = ["tests/core/test_git_setup_config_service.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_git_setup_config_service_moc"],
    )

    qt_moc_cpp(
        name = "test_git_workflow_service_moc",
        src = "tests/core/test_git_workflow_service.cpp",
    )

    cc_test(
        name = "test_git_workflow_service",
        srcs = ["tests/core/test_git_workflow_service.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_git_workflow_service_moc"],
    )

    qt_moc_cpp(
        name = "test_git_patch_email_service_moc",
        src = "tests/core/test_git_patch_email_service.cpp",
    )

    cc_test(
        name = "test_git_patch_email_service",
        srcs = ["tests/core/test_git_patch_email_service.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_git_patch_email_service_moc"],
    )

    qt_moc_cpp(
        name = "test_git_admin_service_moc",
        src = "tests/core/test_git_admin_service.cpp",
    )

    cc_test(
        name = "test_git_admin_service",
        srcs = ["tests/core/test_git_admin_service.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_git_admin_service_moc"],
    )

    qt_moc_cpp(
        name = "test_git_plumbing_service_moc",
        src = "tests/core/test_git_plumbing_service.cpp",
    )

    cc_test(
        name = "test_git_plumbing_service",
        srcs = ["tests/core/test_git_plumbing_service.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_git_plumbing_service_moc"],
    )

    qt_moc_cpp(
        name = "test_git_commit_graph_moc",
        src = "tests/core/test_git_commit_graph.cpp",
    )

    cc_test(
        name = "test_git_commit_graph",
        srcs = ["tests/core/test_git_commit_graph.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_git_commit_graph_moc"],
    )

    qt_moc_cpp(
        name = "test_lsp_refactor_adapter_moc",
        src = "tests/core/test_lsp_refactor_adapter.cpp",
    )

    cc_test(
        name = "test_lsp_refactor_adapter",
        srcs = ["tests/core/test_lsp_refactor_adapter.cpp"],
        copts = HOST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_core", ":test_lsp_refactor_adapter_moc"],
    )

    qt_moc_cpp(
        name = "test_file_color_highlight_moc",
        src = "tests/core/test_file_color_highlight.cpp",
    )

    cc_test(
        name = "test_file_color_highlight",
        srcs = [
            "tests/core/test_file_color_highlight.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_file_color_highlight_moc"],
    )

    qt_moc_cpp(
        name = "test_lua_git_patch_email_moc",
        src = "tests/core/test_lua_git_patch_email.cpp",
    )

    cc_test(
        name = "test_lua_git_patch_email",
        srcs = ["tests/core/test_lua_git_patch_email.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        data = [":libgridlock_lua.so"],
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_LUA_PLUGIN_SO=\\"libgridlock_lua.so\\"'],
        deps = [":gridlock_plugins", ":test_lua_git_patch_email_moc"],
    )

    qt_moc_cpp(
        name = "test_lua_file_color_highlight_moc",
        src = "tests/core/test_lua_file_color_highlight.cpp",
    )

    cc_test(
        name = "test_lua_file_color_highlight",
        srcs = ["tests/core/test_lua_file_color_highlight.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        data = [":libgridlock_lua.so"],
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_LUA_PLUGIN_SO=\\"libgridlock_lua.so\\"'],
        deps = [":gridlock_plugins", ":test_lua_file_color_highlight_moc"],
    )

    qt_moc_cpp(
        name = "test_git_dock_ui_moc",
        src = "tests/ui/test_git_dock_ui.cpp",
    )

    cc_test(
        name = "test_git_dock_ui",
        srcs = [
            "tests/ui/test_git_dock_ui.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_git_dock_ui_moc"],
    )

    qt_moc_cpp(
        name = "test_git_diff_and_conflicts_moc",
        src = "tests/ui/test_git_diff_and_conflicts.cpp",
    )

    cc_test(
        name = "test_git_diff_and_conflicts",
        srcs = [
            "tests/ui/test_git_diff_and_conflicts.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_git_diff_and_conflicts_moc"],
    )

    qt_moc_cpp(
        name = "test_git_detachable_panes_moc",
        src = "tests/ui/test_git_detachable_panes.cpp",
    )

    cc_test(
        name = "test_git_detachable_panes",
        srcs = [
            "tests/ui/test_git_detachable_panes.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = [":libgridlock_lua.so"],
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_LUA_PLUGIN_SO=\\"libgridlock_lua.so\\"'],
        deps = [":gridlock_ui", ":test_git_detachable_panes_moc"],
    )

    qt_moc_cpp(
        name = "ui_helpers_and_dialogs_tests_moc",
        src = "tests/ui/test_ui_helpers_and_dialogs.cpp",
    )

    cc_test(
        name = "ui_helpers_and_dialogs_tests",
        srcs = [
            "tests/ui/test_ui_helpers_and_dialogs.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":ui_helpers_and_dialogs_tests_moc"],
    )

    qt_moc_cpp(
        name = "project_wizard_templates_and_lsp_log_tests_moc",
        src = "tests/ui/test_project_wizard_templates_and_lsp_log.cpp",
    )

    cc_test(
        name = "project_wizard_templates_and_lsp_log_tests",
        srcs = [
            "tests/ui/test_project_wizard_templates_and_lsp_log.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":project_wizard_templates_and_lsp_log_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_refactor_menu_submenus_moc",
        src = "tests/ui/test_refactor_menu_submenus.cpp",
    )

    cc_test(
        name = "test_refactor_menu_submenus",
        srcs = [
            "tests/ui/test_refactor_menu_submenus.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_refactor_menu_submenus_moc"],
    )

    qt_moc_cpp(
        name = "test_context_menu_submenus_moc",
        src = "tests/ui/test_context_menu_submenus.cpp",
    )

    cc_test(
        name = "test_context_menu_submenus",
        srcs = [
            "tests/ui/test_context_menu_submenus.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_context_menu_submenus_moc"],
    )

    qt_moc_cpp(
        name = "test_code_minimap_moc",
        src = "tests/ui/test_code_minimap.cpp",
    )

    cc_test(
        name = "test_code_minimap",
        srcs = [
            "tests/ui/test_code_minimap.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_code_minimap_moc"],
    )

    qt_moc_cpp(
        name = "test_tldr_viewer_moc",
        src = "tests/ui/test_tldr_viewer.cpp",
    )

    cc_test(
        name = "test_tldr_viewer",
        srcs = [
            "tests/ui/test_tldr_viewer.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_tldr_viewer_moc"],
    )

    qt_moc_cpp(
        name = "test_keybind_whatkey_preferences_moc",
        src = "tests/ui/test_keybind_whatkey_preferences.cpp",
    )

    cc_test(
        name = "test_keybind_whatkey_preferences",
        srcs = [
            "tests/ui/test_keybind_whatkey_preferences.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_keybind_whatkey_preferences_moc"],
    )

    qt_moc_cpp(
        name = "test_open_project_window_choice_moc",
        src = "tests/ui/test_open_project_window_choice.cpp",
    )

    cc_test(
        name = "test_open_project_window_choice",
        srcs = [
            "tests/ui/test_open_project_window_choice.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_open_project_window_choice_moc"],
    )

    qt_moc_cpp(
        name = "test_output_colorization_moc",
        src = "tests/ui/test_output_colorization.cpp",
    )

    cc_test(
        name = "test_output_colorization",
        srcs = [
            "tests/ui/test_output_colorization.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_output_colorization_moc"],
    )

    qt_moc_cpp(
        name = "test_new_project_wizard_ux_moc",
        src = "tests/ui/test_new_project_wizard_ux.cpp",
    )

    cc_test(
        name = "test_new_project_wizard_ux",
        srcs = [
            "tests/ui/test_new_project_wizard_ux.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_new_project_wizard_ux_moc"],
    )

    qt_moc_cpp(
        name = "test_which_key_dispatcher_moc",
        src = "tests/ui/test_which_key_dispatcher.cpp",
    )

    cc_test(
        name = "test_which_key_dispatcher",
        srcs = [
            "tests/ui/test_which_key_dispatcher.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_which_key_dispatcher_moc"],
    )

    qt_moc_cpp(
        name = "test_which_key_preferences_page_moc",
        src = "tests/ui/test_which_key_preferences_page.cpp",
    )

    cc_test(
        name = "test_which_key_preferences_page",
        srcs = [
            "tests/ui/test_which_key_preferences_page.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_which_key_preferences_page_moc"],
    )

    qt_moc_cpp(
        name = "test_full_ui_visual_audit_moc",
        src = "tests/ui/test_full_ui_visual_audit.cpp",
    )

    cc_test(
        name = "test_full_ui_visual_audit",
        srcs = [
            "tests/ui/test_full_ui_visual_audit.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_full_ui_visual_audit_moc"],
    )

    qt_moc_cpp(
        name = "test_menu_bar_submenus_moc",
        src = "tests/ui/test_menu_bar_submenus.cpp",
    )

    cc_test(
        name = "test_menu_bar_submenus",
        srcs = [
            "tests/ui/test_menu_bar_submenus.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_menu_bar_submenus_moc"],
    )

    qt_moc_cpp(
        name = "test_dynamic_menu_caps_moc",
        src = "tests/ui/test_dynamic_menu_caps.cpp",
    )

    cc_test(
        name = "test_dynamic_menu_caps",
        srcs = [
            "tests/ui/test_dynamic_menu_caps.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_dynamic_menu_caps_moc"],
    )

    qt_moc_cpp(
        name = "test_file_trust_workspace_moc",
        src = "tests/ui/test_file_trust_workspace.cpp",
    )

    cc_test(
        name = "test_file_trust_workspace",
        srcs = [
            "tests/ui/test_file_trust_workspace.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_file_trust_workspace_moc"],
    )

    qt_moc_cpp(
        name = "test_execution_target_ui_moc",
        src = "tests/ui/test_execution_target_ui.cpp",
    )

    cc_test(
        name = "test_execution_target_ui",
        srcs = [
            "tests/ui/test_execution_target_ui.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_execution_target_ui_moc"],
    )

    qt_moc_cpp(
        name = "test_open_source_file_filters_moc",
        src = "tests/ui/test_open_source_file_filters.cpp",
    )

    cc_test(
        name = "test_open_source_file_filters",
        srcs = [
            "tests/ui/test_open_source_file_filters.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_open_source_file_filters_moc"],
    )

    qt_moc_cpp(
        name = "test_run_config_parallel_templates_moc",
        src = "tests/ui/test_run_config_parallel_templates.cpp",
    )

    cc_test(
        name = "test_run_config_parallel_templates",
        srcs = [
            "tests/ui/test_run_config_parallel_templates.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_run_config_parallel_templates_moc"],
    )

    qt_moc_cpp(
        name = "test_launch_config_style_and_a11y_moc",
        src = "tests/ui/test_launch_config_style_and_a11y.cpp",
    )

    cc_test(
        name = "test_launch_config_style_and_a11y",
        srcs = [
            "tests/ui/test_launch_config_style_and_a11y.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_launch_config_style_and_a11y_moc"],
    )

    qt_moc_cpp(
        name = "test_launch_config_async_probes_and_a11y_moc",
        src = "tests/ui/test_launch_config_async_probes_and_a11y.cpp",
    )

    cc_test(
        name = "test_launch_config_async_probes_and_a11y",
        srcs = [
            "tests/ui/test_launch_config_async_probes_and_a11y.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_launch_config_async_probes_and_a11y_moc"],
    )

    qt_moc_cpp(
        name = "test_launch_config_workflow_fixes_moc",
        src = "tests/ui/test_launch_config_workflow_fixes.cpp",
    )

    cc_test(
        name = "test_launch_config_workflow_fixes",
        srcs = [
            "tests/ui/test_launch_config_workflow_fixes.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_launch_config_workflow_fixes_moc"],
    )

    qt_moc_cpp(
        name = "test_launch_config_ux_upgrades_moc",
        src = "tests/ui/test_launch_config_ux_upgrades.cpp",
    )

    cc_test(
        name = "test_launch_config_ux_upgrades",
        srcs = [
            "tests/ui/test_launch_config_ux_upgrades.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_launch_config_ux_upgrades_moc"],
    )

    qt_moc_cpp(
        name = "test_alt_b_shortcut_collision_moc",
        src = "tests/ui/test_alt_b_shortcut_collision.cpp",
    )

    cc_test(
        name = "test_alt_b_shortcut_collision",
        srcs = [
            "tests/ui/test_alt_b_shortcut_collision.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_alt_b_shortcut_collision_moc"],
    )

    qt_moc_cpp(
        name = "test_testbed_e2e_regressions_moc",
        src = "tests/ui/test_testbed_e2e_regressions.cpp",
    )

    cc_test(
        name = "test_testbed_e2e_regressions",
        srcs = [
            "tests/ui/test_testbed_e2e_regressions.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_testbed_e2e_regressions_moc"],
    )

    qt_moc_cpp(
        name = "test_recovery_journal_discard_and_virtual_moc",
        src = "tests/ui/test_recovery_journal_discard_and_virtual.cpp",
    )

    cc_test(
        name = "test_recovery_journal_discard_and_virtual",
        srcs = [
            "tests/ui/test_recovery_journal_discard_and_virtual.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_recovery_journal_discard_and_virtual_moc"],
    )

    qt_moc_cpp(
        name = "test_multiwindow_popout_ownership_moc",
        src = "tests/ui/test_multiwindow_popout_ownership.cpp",
    )

    cc_test(
        name = "test_multiwindow_popout_ownership",
        srcs = [
            "tests/ui/test_multiwindow_popout_ownership.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_multiwindow_popout_ownership_moc"],
    )

    qt_moc_cpp(
        name = "test_tutorial_breakpoint_injection_moc",
        src = "tests/ui/test_tutorial_breakpoint_injection.cpp",
    )

    cc_test(
        name = "test_tutorial_breakpoint_injection",
        srcs = [
            "tests/ui/test_tutorial_breakpoint_injection.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_tutorial_breakpoint_injection_moc"],
    )

    qt_moc_cpp(
        name = "test_simd_register_view_layout_moc",
        src = "tests/ui/test_simd_register_view_layout.cpp",
    )

    cc_test(
        name = "test_simd_register_view_layout",
        srcs = [
            "tests/ui/test_simd_register_view_layout.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_simd_register_view_layout_moc"],
    )

    qt_moc_cpp(
        name = "test_preferences_icons_moc",
        src = "tests/ui/test_preferences_icons.cpp",
    )

    cc_test(
        name = "test_preferences_icons",
        srcs = [
            "tests/ui/test_preferences_icons.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_preferences_icons_moc"],
    )

    qt_moc_cpp(
        name = "test_open_project_from_build_file_moc",
        src = "tests/ui/test_open_project_from_build_file.cpp",
    )

    cc_test(
        name = "test_open_project_from_build_file",
        srcs = [
            "tests/ui/test_open_project_from_build_file.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_open_project_from_build_file_moc"],
    )

    qt_moc_cpp(
        name = "test_file_icon_registry_moc",
        src = "tests/ui/test_file_icon_registry.cpp",
    )

    cc_test(
        name = "test_file_icon_registry",
        srcs = [
            "tests/ui/test_file_icon_registry.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_file_icon_registry_moc"],
    )

    qt_moc_cpp(
        name = "test_lexer_registry_and_open_closed_moc",
        src = "tests/ui/test_lexer_registry_and_open_closed.cpp",
    )

    cc_test(
        name = "test_lexer_registry_and_open_closed",
        srcs = [
            "tests/ui/test_lexer_registry_and_open_closed.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_lexer_registry_and_open_closed_moc"],
    )

    qt_moc_cpp(
        name = "ui_docks_and_terminal_tests_moc",
        src = "tests/ui/test_ui_docks_and_terminal.cpp",
    )

    cc_test(
        name = "ui_docks_and_terminal_tests",
        srcs = [
            "tests/ui/test_ui_docks_and_terminal.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":ui_docks_and_terminal_tests_moc"],
    )

    qt_moc_group(
        name = "automation_runner_moc",
        headers = ["src/automation/GridLockAutomationRunner.hpp"],
    )

    qt_moc_cpp(
        name = "automation_harness_tests_moc",
        src = "tests/ui/test_automation_harness.cpp",
    )

    cc_test(
        name = "automation_harness_tests",
        srcs = [
            "tests/ui/test_automation_harness.cpp",
            "src/automation/TestGenerator.cpp",
            "src/automation/TestGenerator.hpp",
            "src/automation/GridLockAutomationRunner.cpp",
            "src/automation/GridLockAutomationRunner.hpp",
            ":automation_runner_moc",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":automation_harness_tests_moc"],
    )

    qt_moc_cpp(
        name = "pointer_graph_and_decompiler_tests_moc",
        src = "tests/ui/test_pointer_graph_and_decompiler.cpp",
    )

    cc_test(
        name = "pointer_graph_and_decompiler_tests",
        srcs = [
            "tests/ui/test_pointer_graph_and_decompiler.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":pointer_graph_and_decompiler_tests_moc"],
    )

    qt_moc_cpp(
        name = "mem_reg_watch_hardening_tests_moc",
        src = "tests/ui/test_mem_reg_watch_hardening.cpp",
    )

    cc_test(
        name = "mem_reg_watch_hardening_tests",
        srcs = [
            "tests/ui/test_mem_reg_watch_hardening.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":mem_reg_watch_hardening_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_theme_importer_and_prefs_rollback_moc",
        src = "tests/ui/test_theme_importer_and_prefs_rollback.cpp",
    )

    cc_test(
        name = "test_theme_importer_and_prefs_rollback",
        srcs = [
            "tests/ui/test_theme_importer_and_prefs_rollback.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_theme_importer_and_prefs_rollback_moc"],
    )

    qt_moc_cpp(
        name = "test_layout_profile_state_persistence_moc",
        src = "tests/ui/test_layout_profile_state_persistence.cpp",
    )

    cc_test(
        name = "test_layout_profile_state_persistence",
        srcs = [
            "tests/ui/test_layout_profile_state_persistence.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_layout_profile_state_persistence_moc"],
    )

    qt_moc_cpp(
        name = "test_disasm_header_arch_and_symbol_moc",
        src = "tests/ui/test_disasm_header_arch_and_symbol.cpp",
    )

    cc_test(
        name = "test_disasm_header_arch_and_symbol",
        srcs = [
            "tests/ui/test_disasm_header_arch_and_symbol.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [
            ":fake_backend_coordinator_support",
            ":gridlock_ui",
            ":test_disasm_header_arch_and_symbol_moc",
        ],
    )

    qt_moc_cpp(
        name = "test_plugin_settings_page_moc",
        src = "tests/ui/test_plugin_settings_page.cpp",
    )

    cc_test(
        name = "test_plugin_settings_page",
        srcs = [
            "tests/ui/test_plugin_settings_page.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_plugin_settings_page_moc"],
    )

    qt_moc_cpp(
        name = "test_appearance_and_terminal_theme_moc",
        src = "tests/ui/test_appearance_and_terminal_theme.cpp",
    )

    cc_test(
        name = "test_appearance_and_terminal_theme",
        srcs = [
            "tests/ui/test_appearance_and_terminal_theme.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_appearance_and_terminal_theme_moc"],
    )

    qt_moc_cpp(
        name = "test_light_themes_and_importer_moc",
        src = "tests/ui/test_light_themes_and_importer.cpp",
    )

    cc_test(
        name = "test_light_themes_and_importer",
        srcs = [
            "tests/ui/test_light_themes_and_importer.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_light_themes_and_importer_moc"],
    )

    qt_moc_cpp(
        name = "test_lsp_inlay_hints_moc",
        src = "tests/core/test_lsp_inlay_hints.cpp",
    )

    cc_test(
        name = "test_lsp_inlay_hints",
        srcs = [
            "tests/core/test_lsp_inlay_hints.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_lsp_inlay_hints_moc"],
    )

    qt_moc_cpp(
        name = "test_lsp_completion_popup_moc",
        src = "tests/core/test_lsp_completion_popup.cpp",
    )

    cc_test(
        name = "test_lsp_completion_popup",
        srcs = [
            "tests/core/test_lsp_completion_popup.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_lsp_completion_popup_moc"],
    )

    qt_moc_cpp(
        name = "test_refactor_editor_integration_moc",
        src = "tests/ui/test_refactor_editor_integration.cpp",
    )

    cc_test(
        name = "test_refactor_editor_integration",
        srcs = [
            "tests/ui/test_refactor_editor_integration.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_refactor_editor_integration_moc"],
    )

    qt_moc_cpp(
        name = "test_refactor_dialogs_moc",
        src = "tests/ui/test_refactor_dialogs.cpp",
    )

    cc_test(
        name = "test_refactor_dialogs",
        srcs = [
            "tests/ui/test_refactor_dialogs.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_refactor_dialogs_moc"],
    )

    qt_moc_cpp(
        name = "test_refactor_e2e_moc",
        src = "tests/ui/test_refactor_e2e.cpp",
    )

    cc_test(
        name = "test_refactor_e2e",
        srcs = [
            "tests/ui/test_refactor_e2e.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_refactor_e2e_moc"],
    )

    qt_moc_cpp(
        name = "code_folding_tests_moc",
        src = "tests/core/test_code_folding.cpp",
    )

    cc_test(
        name = "code_folding_tests",
        srcs = ["tests/core/test_code_folding.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":code_folding_tests_moc"],
    )

    qt_moc_cpp(
        name = "editor_vim_correctness_tests_moc",
        src = "tests/ui/test_editor_vim_correctness.cpp",
    )

    cc_test(
        name = "editor_vim_correctness_tests",
        srcs = ["tests/ui/test_editor_vim_correctness.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_plugins", ":editor_vim_correctness_tests_moc"],
    )

    qt_moc_cpp(
        name = "lsp_signature_help_tests_moc",
        src = "tests/core/test_lsp_signature_help.cpp",
    )

    cc_test(
        name = "lsp_signature_help_tests",
        srcs = ["tests/core/test_lsp_signature_help.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":lsp_signature_help_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_code_formatter_moc",
        src = "tests/core/test_code_formatter.cpp",
    )

    cc_test(
        name = "test_code_formatter",
        srcs = ["tests/core/test_code_formatter.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_editor_services", ":test_code_formatter_moc"],
    )

    qt_moc_cpp(
        name = "test_emacs_mode_moc",
        src = "tests/ui/test_emacs_mode.cpp",
    )

    cc_test(
        name = "test_emacs_mode",
        srcs = [
            "tests/ui/test_emacs_mode.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_plugins", ":gridlock_hpc", ":test_emacs_mode_moc"],
    )

    qt_moc_cpp(
        name = "test_header_source_switcher_moc",
        src = "tests/core/test_header_source_switcher.cpp",
    )

    cc_test(
        name = "test_header_source_switcher",
        srcs = [
            "tests/core/test_header_source_switcher.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_header_source_switcher_moc"],
    )

    qt_moc_cpp(
        name = "test_plugin_buf_engine_bridge_moc",
        src = "tests/ui/test_plugin_buf_engine_bridge.cpp",
    )

    cc_test(
        name = "test_plugin_buf_engine_bridge",
        srcs = [
            "tests/ui/test_plugin_buf_engine_bridge.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_plugin_buf_engine_bridge_moc"],
    )

    qt_moc_cpp(
        name = "test_snippets_moc",
        src = "tests/core/test_snippets.cpp",
    )

    cc_test(
        name = "test_snippets",
        srcs = [
            "tests/core/test_snippets.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_core", ":gridlock_editor_core", ":test_snippets_moc"],
    )

    qt_moc_cpp(
        name = "test_what_key_and_previews_moc",
        src = "tests/core/test_what_key_and_previews.cpp",
    )

    cc_test(
        name = "test_what_key_and_previews",
        srcs = [
            "tests/core/test_what_key_and_previews.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_plugins", ":gridlock_core", ":gridlock_editor_core", ":test_what_key_and_previews_moc"],
    )

    qt_moc_cpp(
        name = "mpi_diagnostics_timestamp_tests_moc",
        src = "tests/ui/test_mpi_diagnostics_timestamps.cpp",
    )

    cc_test(
        name = "mpi_diagnostics_timestamp_tests",
        srcs = [
            "tests/ui/test_mpi_diagnostics_timestamps.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":mpi_diagnostics_timestamp_tests_moc"],
    )

    qt_moc_cpp(
        name = "perf_hud_tests_moc",
        src = "tests/ui/test_perf_hud.cpp",
    )

    cc_test(
        name = "perf_hud_tests",
        srcs = ["tests/ui/test_perf_hud.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":perf_hud_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_qtawesome_icons_moc",
        src = "tests/ui/test_qtawesome_icons.cpp",
    )

    cc_test(
        name = "test_qtawesome_icons",
        srcs = [
            "tests/ui/test_qtawesome_icons.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_qtawesome_icons_moc"],
    )

    qt_moc_cpp(
        name = "test_split_and_jump_history_moc",
        src = "tests/core/test_split_and_jump_history.cpp",
    )

    cc_test(
        name = "test_split_and_jump_history",
        srcs = [
            "tests/core/test_split_and_jump_history.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_editor_core", ":test_split_and_jump_history_moc"],
    )

    qt_moc_cpp(
        name = "test_split_syntax_highlighting_moc",
        src = "tests/ui/test_split_syntax_highlighting.cpp",
    )

    cc_test(
        name = "test_split_syntax_highlighting",
        srcs = ["tests/ui/test_split_syntax_highlighting.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_split_syntax_highlighting_moc"],
    )

    qt_moc_cpp(
        name = "test_theme_icon_search_path_moc",
        src = "tests/ui/test_theme_icon_search_path.cpp",
    )

    cc_test(
        name = "test_theme_icon_search_path",
        srcs = [
            "tests/ui/test_theme_icon_search_path.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_theme_icon_search_path_moc"],
    )

    qt_moc_cpp(
        name = "lsp_code_actions_tests_moc",
        src = "tests/core/test_lsp_code_actions.cpp",
    )

    cc_test(
        name = "lsp_code_actions_tests",
        srcs = ["tests/core/test_lsp_code_actions.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":lsp_code_actions_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_polyglot_lsp_client_moc",
        src = "tests/core/test_polyglot_lsp_client.cpp",
    )

    cc_test(
        name = "test_polyglot_lsp_client",
        srcs = ["tests/core/test_polyglot_lsp_client.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_polyglot_lsp_client_moc"],
    )

    qt_moc_cpp(
        name = "test_lsp_client_registry_moc",
        src = "tests/core/test_lsp_client_registry.cpp",
    )

    cc_test(
        name = "test_lsp_client_registry",
        srcs = ["tests/core/test_lsp_client_registry.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_lsp_client_registry_moc"],
    )

    qt_moc_cpp(
        name = "test_lsp_symbol_hover_moc",
        src = "tests/ui/test_lsp_symbol_hover.cpp",
    )

    cc_test(
        name = "test_lsp_symbol_hover",
        srcs = ["tests/ui/test_lsp_symbol_hover.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_lsp_symbol_hover_moc"],
    )

    qt_moc_cpp(
        name = "test_lsp_find_references_moc",
        src = "tests/ui/test_lsp_find_references.cpp",
    )

    cc_test(
        name = "test_lsp_find_references",
        srcs = ["tests/ui/test_lsp_find_references.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_lsp_find_references_moc"],
    )

    qt_moc_cpp(
        name = "lsp_code_actions_ui_tests_moc",
        src = "tests/core/test_lsp_code_actions_ui.cpp",
    )

    cc_test(
        name = "lsp_code_actions_ui_tests",
        srcs = ["tests/core/test_lsp_code_actions_ui.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":lsp_code_actions_ui_tests_moc"],
    )

    qt_moc_cpp(
        name = "lsp_hierarchy_tests_moc",
        src = "tests/core/test_lsp_hierarchy.cpp",
    )

    cc_test(
        name = "lsp_hierarchy_tests",
        srcs = ["tests/core/test_lsp_hierarchy.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":lsp_hierarchy_tests_moc"],
    )

    qt_moc_cpp(
        name = "lsp_semantic_tokens_tests_moc",
        src = "tests/core/test_lsp_semantic_tokens.cpp",
    )

    cc_test(
        name = "lsp_semantic_tokens_tests",
        srcs = ["tests/core/test_lsp_semantic_tokens.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":lsp_semantic_tokens_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_git_gutter_moc",
        src = "tests/core/test_git_gutter.cpp",
    )

    cc_test(
        name = "test_git_gutter",
        srcs = [
            "tests/core/test_git_gutter.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":gridlock_core", ":gridlock_editor_core", ":test_git_gutter_moc"],
    )

    qt_moc_cpp(
        name = "test_source_code_view_cutover_moc",
        src = "tests/ui/test_source_code_view_cutover.cpp",
    )

    cc_test(
        name = "test_source_code_view_cutover",
        srcs = [
            "tests/ui/test_source_code_view_cutover.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_source_code_view_cutover_moc"],
    )

    qt_moc_cpp(
        name = "lua_plugin_tests_moc",
        src = "tests/core/test_lua_plugin_host.cpp",
    )

    cc_test(
        name = "lua_plugin_tests",
        srcs = ["tests/core/test_lua_plugin_host.cpp"],
        copts = HOST_COPTS,
        data = [
            ":libgridlock_lua.so",
            "plugins/examples/mpi_workflow_lua/init.lua",
        ],
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = [
            'GRIDLOCK_LUA_PLUGIN_SO=\\"./libgridlock_lua.so\\"',
            'GRIDLOCK_MPI_WORKFLOW_LUA_SRC=\\"plugins/examples/mpi_workflow_lua/init.lua\\"',
        ],
        deps = [":gridlock_plugins", ":lua_plugin_tests_moc"],
    )

    qt_moc_cpp(
        name = "lua_vm_lifetimes_tests_moc",
        src = "tests/core/test_lua_vm_lifetimes.cpp",
    )

    cc_test(
        name = "lua_vm_lifetimes_tests",
        srcs = ["tests/core/test_lua_vm_lifetimes.cpp"],
        copts = HOST_COPTS,
        data = [":libgridlock_lua.so"],
        linkopts = QT6_TEST_LINKOPTS + ["-ldl"],
        local_defines = ['GRIDLOCK_LUA_PLUGIN_SO=\\"./libgridlock_lua.so\\"'],
        deps = [":plugin_api_headers", ":lua_vm_lifetimes_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_editor_viewport_moc",
        src = "tests/ui/test_editor_viewport.cpp",
    )

    qt_moc_cpp(
        name = "test_editor_controller_moc",
        src = "tests/ui/test_editor_controller.cpp",
    )

    qt_moc_cpp(
        name = "test_editor_gutter_moc",
        src = "tests/ui/test_editor_gutter.cpp",
    )

    qt_moc_cpp(
        name = "test_box_selection_and_batch_edits_moc",
        src = "tests/core/test_box_selection_and_batch_edits.cpp",
    )

    qt_moc_cpp(
        name = "test_anchor_virt_lines_moc",
        src = "tests/ui/test_anchor_virt_lines.cpp",
    )

    cc_test(
        name = "test_editor_ui_suite",
        srcs = [
            "tests/ui/test_editor_ui_suite_main.cpp",
            "tests/ui/test_editor_viewport.cpp",
            "tests/ui/test_editor_controller.cpp",
            "tests/ui/test_editor_gutter.cpp",
            "tests/core/test_box_selection_and_batch_edits.cpp",
            "tests/ui/test_anchor_virt_lines.cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = [":libgridlock_lua.so"],
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_LUA_PLUGIN_SO=\\"./libgridlock_lua.so\\"'],
        deps = [
            ":gridlock_editor_ui",
            ":gridlock_plugins",
            ":test_editor_viewport_moc",
            ":test_editor_controller_moc",
            ":test_editor_gutter_moc",
            ":test_box_selection_and_batch_edits_moc",
            ":test_anchor_virt_lines_moc",
        ],
    )

    qt_moc_cpp(
        name = "test_vim_motions_moc",
        src = "tests/ui/test_vim_motions.cpp",
    )

    qt_moc_cpp(
        name = "test_vim_operators_textobjects_moc",
        src = "tests/ui/test_vim_operators_textobjects.cpp",
    )

    qt_moc_cpp(
        name = "test_vim_repeat_macros_ex_moc",
        src = "tests/ui/test_vim_repeat_macros_ex.cpp",
    )

    cc_test(
        name = "test_vim_suite",
        srcs = [
            "tests/ui/test_vim_suite_main.cpp",
            "tests/ui/test_vim_motions.cpp",
            "tests/ui/test_vim_operators_textobjects.cpp",
            "tests/ui/test_vim_repeat_macros_ex.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = [":libgridlock_lua.so"],
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_LUA_PLUGIN_SO=\\"libgridlock_lua.so\\"'],
        deps = [
            ":gridlock_ui",
            ":gridlock_plugins",
            ":gridlock_hpc",
            ":test_vim_motions_moc",
            ":test_vim_operators_textobjects_moc",
            ":test_vim_repeat_macros_ex_moc",
        ],
    )

    qt_moc_cpp(
        name = "test_treesitter_service_moc",
        src = "tests/services/test_treesitter_service.cpp",
    )

    qt_moc_cpp(
        name = "test_ast_outline_and_selection_moc",
        src = "tests/services/test_ast_outline_and_selection.cpp",
    )

    qt_moc_cpp(
        name = "test_sticky_scope_headers_moc",
        src = "tests/services/test_sticky_scope_headers.cpp",
    )

    qt_moc_cpp(
        name = "test_inline_rank_lens_moc",
        src = "tests/services/test_inline_rank_lens.cpp",
    )

    qt_moc_cpp(
        name = "test_large_file_performance_moc",
        src = "tests/services/test_large_file_performance.cpp",
    )

    cc_test(
        name = "test_editor_services_suite",
        srcs = [
            "tests/services/test_editor_services_suite_main.cpp",
            "tests/services/test_treesitter_service.cpp",
            "tests/services/test_ast_outline_and_selection.cpp",
            "tests/services/test_sticky_scope_headers.cpp",
            "tests/services/test_inline_rank_lens.cpp",
            "tests/services/test_large_file_performance.cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [
            ":gridlock_editor_services",
            ":test_treesitter_service_moc",
            ":test_ast_outline_and_selection_moc",
            ":test_sticky_scope_headers_moc",
            ":test_inline_rank_lens_moc",
            ":test_large_file_performance_moc",
        ],
    )

    qt_moc_cpp(
        name = "test_execution_control_dock_moc",
        src = "tests/ui/test_execution_control_dock.cpp",
    )

    qt_moc_cpp(
        name = "test_event_point_dialog_moc",
        src = "tests/ui/test_event_point_dialog.cpp",
    )

    qt_moc_cpp(
        name = "test_event_point_actions_ui_moc",
        src = "tests/ui/test_event_point_actions_ui.cpp",
    )

    qt_moc_cpp(
        name = "test_timepoints_moc",
        src = "tests/ui/test_timepoints.cpp",
    )

    qt_moc_cpp(
        name = "test_execution_control_integration_moc",
        src = "tests/ui/test_execution_control_integration.cpp",
    )

    cc_test(
        name = "test_execution_control_ui",
        srcs = [
            "tests/ui/test_execution_control_ui_main.cpp",
            "tests/ui/test_execution_control_dock.cpp",
            "tests/ui/test_event_point_dialog.cpp",
            "tests/ui/test_event_point_actions_ui.cpp",
            "tests/ui/test_timepoints.cpp",
            "tests/ui/test_execution_control_integration.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [
            ":gridlock_ui",
            ":test_execution_control_dock_moc",
            ":test_event_point_dialog_moc",
            ":test_event_point_actions_ui_moc",
            ":test_timepoints_moc",
            ":test_execution_control_integration_moc",
        ],
    )

    qt_moc_cpp(
        name = "test_mainwindow_chrome_and_lifecycle_moc",
        src = "tests/ui/test_ui_mainwindow_chrome_and_lifecycle.cpp",
    )

    cc_test(
        name = "test_mainwindow_chrome_and_lifecycle",
        srcs = [
            "tests/ui/test_ui_mainwindow_chrome_and_lifecycle.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = native.glob(["tutorial/**"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_mainwindow_chrome_and_lifecycle_moc"],
    )

    qt_moc_cpp(
        name = "test_lazy_view_binding_contracts_moc",
        src = "tests/ui/test_lazy_view_binding_contracts.cpp",
    )

    cc_test(
        name = "test_lazy_view_binding_contracts",
        srcs = [
            "tests/ui/test_lazy_view_binding_contracts.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = native.glob(["tutorial/**"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_lazy_view_binding_contracts_moc"],
    )

    qt_moc_cpp(
        name = "test_models_and_teardown_moc",
        src = "tests/ui/test_ui_models_and_teardown.cpp",
    )

    cc_test(
        name = "test_models_and_teardown",
        srcs = [
            "tests/ui/test_ui_models_and_teardown.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_models_and_teardown_moc"],
    )

    qt_moc_cpp(
        name = "test_ui_bottom_dock_rail_moc",
        src = "tests/ui/test_ui_bottom_dock_rail.cpp",
    )

    cc_test(
        name = "test_ui_bottom_dock_rail",
        srcs = [
            "tests/ui/test_ui_bottom_dock_rail.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_ui_bottom_dock_rail_moc"],
    )

    qt_moc_cpp(
        name = "test_view_modes_moc",
        src = "tests/ui/test_view_modes.cpp",
    )

    cc_test(
        name = "test_view_modes",
        srcs = [
            "tests/ui/test_view_modes.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = native.glob(["tutorial/**"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_view_modes_moc"],
    )

    qt_moc_cpp(
        name = "test_disasm_breakpoint_gutter_moc",
        src = "tests/ui/test_disasm_breakpoint_gutter.cpp",
    )

    cc_test(
        name = "test_disasm_breakpoint_gutter",
        srcs = [
            "tests/ui/test_disasm_breakpoint_gutter.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = native.glob(["tutorial/**"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_SOURCE_DIR=\\".\\"'],
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_disasm_breakpoint_gutter_moc"],
    )

    qt_moc_cpp(
        name = "test_plugin_lang_providers_moc",
        src = "tests/ui/test_plugin_lang_providers.cpp",
    )

    cc_test(
        name = "test_plugin_lang_providers",
        srcs = [
            "tests/ui/test_plugin_lang_providers.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = native.glob(["include/**"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_TEST_INCLUDE_DIR=\\"include\\"'],
        deps = [":gridlock_ui", ":test_plugin_lang_providers_moc"],
    )

    qt_moc_cpp(
        name = "test_plugin_abi_v22_ide_hooks_moc",
        src = "tests/core/test_plugin_abi_v22_ide_hooks.cpp",
    )

    cc_test(
        name = "test_plugin_abi_v22_ide_hooks",
        srcs = [
            "tests/core/test_plugin_abi_v22_ide_hooks.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = native.glob(["include/**"]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = ['GRIDLOCK_TEST_INCLUDE_DIR=\\"include\\"'],
        deps = [":gridlock_ui", ":test_plugin_abi_v22_ide_hooks_moc"],
    )

    qt_moc_cpp(
        name = "test_plugin_language_pack_c99_moc",
        src = "tests/core/test_plugin_language_pack_c99.cpp",
    )

    cc_test(
        name = "test_plugin_language_pack_c99",
        srcs = [
            "tests/core/test_plugin_language_pack_c99.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = native.glob(["include/**"]) + [
            ":liblang_pack_template.so",
            "plugins/examples/lang_pack_template/lang_pack_template.c",
        ],
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = [
            'GRIDLOCK_TEST_INCLUDE_DIR=\\"include\\"',
            'GRIDLOCK_LANG_PACK_TEMPLATE_SRC=\\"plugins/examples/lang_pack_template/lang_pack_template.c\\"',
            'GRIDLOCK_EXAMPLE_LANG_PACK_SO=\\"./liblang_pack_template.so\\"',
        ],
        deps = [":gridlock_ui", ":test_plugin_language_pack_c99_moc"],
    )

    qt_moc_cpp(
        name = "plugin_playground_tests_moc",
        src = "tests/ui/test_ui_plugin_playground.cpp",
    )

    cc_test(
        name = "plugin_playground_tests",
        srcs = [
            "tests/ui/test_ui_plugin_playground.cpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        data = [":libgridlock_lua.so"] + native.glob([
            "include/**",
            "tutorial/**",
        ]),
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        local_defines = [
            "GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND=1",
            'GRIDLOCK_PLAYGROUND_INCLUDE_DIR=\\"include\\"',
            'GRIDLOCK_PLAYGROUND_LUA_SO=\\"./libgridlock_lua.so\\"',
        ],
        tags = ["exclusive"],
        deps = [":gridlock_ui_playground", ":plugin_playground_tests_moc"],
    )

    qt_moc_cpp(
        name = "rust_odin_zig_dialog_security_tests_moc",
        src = "tests/ui/test_rust_odin_zig_dialog_security.cpp",
    )

    cc_test(
        name = "rust_odin_zig_dialog_security_tests",
        srcs = ["tests/ui/test_rust_odin_zig_dialog_security.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":rust_odin_zig_dialog_security_tests_moc"],
    )

    qt_moc_cpp(
        name = "test_shell_syntax_highlighting_moc",
        src = "tests/core/test_shell_syntax_highlighting.cpp",
    )

    cc_test(
        name = "test_shell_syntax_highlighting",
        srcs = ["tests/core/test_shell_syntax_highlighting.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_shell_syntax_highlighting_moc"],
    )

    qt_moc_cpp(
        name = "test_makefile_syntax_highlighting_moc",
        src = "tests/core/test_makefile_syntax_highlighting.cpp",
    )

    cc_test(
        name = "test_makefile_syntax_highlighting",
        srcs = ["tests/core/test_makefile_syntax_highlighting.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_makefile_syntax_highlighting_moc"],
    )

    qt_moc_cpp(
        name = "test_org_mode_core_moc",
        src = "tests/core/test_org_mode_core.cpp",
    )

    cc_test(
        name = "test_org_mode_core",
        srcs = [
            "tests/core/test_org_mode_core.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_org_mode_core_moc"],
    )

    qt_moc_cpp(
        name = "test_org_mode_actions_moc",
        src = "tests/core/test_org_mode_actions.cpp",
    )

    cc_test(
        name = "test_org_mode_actions",
        srcs = [
            "tests/core/test_org_mode_actions.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_org_mode_actions_moc"],
    )

    qt_moc_cpp(
        name = "test_makefile_refactor_engine_moc",
        src = "tests/core/test_makefile_refactor_engine.cpp",
    )

    cc_test(
        name = "test_makefile_refactor_engine",
        srcs = ["tests/core/test_makefile_refactor_engine.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_editor_services", ":test_makefile_refactor_engine_moc"],
    )

    qt_moc_cpp(
        name = "test_cuda_hip_syntax_highlighting_moc",
        src = "tests/core/test_cuda_hip_syntax_highlighting.cpp",
    )

    cc_test(
        name = "test_cuda_hip_syntax_highlighting",
        srcs = ["tests/core/test_cuda_hip_syntax_highlighting.cpp"],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        deps = [":gridlock_ui", ":test_cuda_hip_syntax_highlighting_moc"],
    )

    qt_moc_cpp(
        name = "test_explorer_build_reg_and_highlight_root_moc",
        src = "tests/ui/test_explorer_build_reg_and_highlight_root.cpp",
    )

    cc_test(
        name = "test_explorer_build_reg_and_highlight_root",
        srcs = [
            "tests/ui/test_explorer_build_reg_and_highlight_root.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_explorer_build_reg_and_highlight_root_moc"],
    )

    qt_moc_cpp(
        name = "test_chrome_button_weights_moc",
        src = "tests/ui/test_chrome_button_weights.cpp",
    )

    cc_test(
        name = "test_chrome_button_weights",
        srcs = [
            "tests/ui/test_chrome_button_weights.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_chrome_button_weights_moc"],
    )

    qt_moc_cpp(
        name = "test_memview_theme_colors_moc",
        src = "tests/ui/test_memview_theme_colors.cpp",
    )

    cc_test(
        name = "test_memview_theme_colors",
        srcs = [
            "tests/ui/test_memview_theme_colors.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_memview_theme_colors_moc"],
    )

    qt_moc_cpp(
        name = "test_input_vertical_alignment_moc",
        src = "tests/ui/test_input_vertical_alignment.cpp",
    )

    cc_test(
        name = "test_input_vertical_alignment",
        srcs = [
            "tests/ui/test_input_vertical_alignment.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_input_vertical_alignment_moc"],
    )

    qt_moc_cpp(
        name = "test_minimap_scrollbar_modes_moc",
        src = "tests/ui/test_minimap_scrollbar_modes.cpp",
    )

    cc_test(
        name = "test_minimap_scrollbar_modes",
        srcs = [
            "tests/ui/test_minimap_scrollbar_modes.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_minimap_scrollbar_modes_moc"],
    )

    qt_moc_cpp(
        name = "test_keybindings_ux_polish_moc",
        src = "tests/ui/test_keybindings_ux_polish.cpp",
    )

    cc_test(
        name = "test_keybindings_ux_polish",
        srcs = [
            "tests/ui/test_keybindings_ux_polish.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_keybindings_ux_polish_moc"],
    )

    qt_moc_cpp(
        name = "test_review_724_fixes_moc",
        src = "tests/ui/test_review_724_fixes.cpp",
    )

    cc_test(
        name = "test_review_724_fixes",
        srcs = [
            "tests/ui/test_review_724_fixes.cpp",
            "tests/ui/ScopedEnvGuard.hpp",
            ":gridlock_resources_cpp",
        ],
        copts = QT_WIDGET_TEST_COPTS,
        env = {"QT_QPA_PLATFORM": "offscreen"},
        linkopts = QT6_TEST_LINKOPTS,
        tags = ["exclusive"],
        deps = [":gridlock_ui", ":test_review_724_fixes_moc"],
    )

