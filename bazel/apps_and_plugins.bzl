"""Main application binary, shared runtime modules, and test-only plugin fixtures."""

load("@rules_cc//cc:defs.bzl", "cc_binary")
load("//bazel:common.bzl", "HOST_COPTS", "QT6_LINKOPTS", "qt_moc_cpp", "qt_moc_group")

def define_apps_and_plugins():
    """Registers gridlock executable, PMPI/pthread/Lua/example plugins, and test plugin fixtures."""
    qt_moc_group(
        name = "app_moc_srcs",
        headers = [
            "src/GridLockApp.hpp",
            "src/automation/GridLockAutomationRunner.hpp",
        ],
    )

    cc_binary(
        name = "gridlock",
        srcs = [
            "src/main.cpp",
            "src/GridLockApp.cpp",
            "src/GridLockApp.hpp",
            "src/automation/TestGenerator.cpp",
            "src/automation/TestGenerator.hpp",
            "src/automation/GridLockAutomationRunner.cpp",
            "src/automation/GridLockAutomationRunner.hpp",
            ":app_moc_srcs",
            ":gridlock_resources_cpp",
        ],
        copts = HOST_COPTS,
        linkopts = QT6_LINKOPTS,
        deps = [":gridlock_ui"],
    )

    cc_binary(
        name = "libgridlock_pmpi.so",
        srcs = [
            "src/core/hpc/pmpi/gridlock_pmpi.c",
            "src/core/hpc/pmpi/gridlock_pmpi_types.c",
            "src/core/hpc/pmpi/gridlock_pmpi_rma.c",
            "src/core/hpc/pmpi/gridlock_pmpi_replay.c",
        ] + native.glob(["src/core/hpc/pmpi/*.h"]),
        copts = [
            "-Wall",
            "-Wextra",
            "-Wpedantic",
            "-Werror",
        ],
        includes = ["src"],
        linkopts = [
            "-lmpi",
            "-ldl",
            "-lrt",
        ],
        linkshared = True,
        deps = [":plugin_api_headers"],
    )

    cc_binary(
        name = "libgridlock_pthread.so",
        srcs = [
            "src/core/hpc/threads/gridlock_pthread.c",
            "src/core/hpc/threads/GridlockPthreadTrace.h",
        ],
        copts = [
            "-Wall",
            "-Wextra",
            "-Wpedantic",
            "-Werror",
        ],
        includes = ["src"],
        linkopts = [
            "-ldl",
            "-lpthread",
        ],
        linkshared = True,
    )

    cc_binary(
        name = "pthread_contention_smoke",
        srcs = ["tests/scripts/pthread_contention_smoke.c"],
        linkopts = ["-lpthread"],
    )

    qt_moc_group(
        name = "lua_plugin_moc_srcs",
        headers = ["src/core/git/GitPatchEmailService.hpp"],
    )

    qt_moc_cpp(
        name = "lua_bindings_colors_moc",
        src = "plugins/gridlock_lua/LuaBindingsColors.cpp",
    )

    cc_binary(
        name = "libgridlock_lua.so",
        srcs = [
            "plugins/gridlock_lua/LuaPluginMain.cpp",
            "plugins/gridlock_lua/LuaSandbox.cpp",
            "plugins/gridlock_lua/LuaVmRuntime.cpp",
            "plugins/gridlock_lua/LuaBindingsCore.cpp",
            "plugins/gridlock_lua/LuaBindingsBuffers.cpp",
            "plugins/gridlock_lua/LuaBindingsMarks.cpp",
            "plugins/gridlock_lua/LuaBindingsEditor.cpp",
            "plugins/gridlock_lua/LuaBindingsDbgUi.cpp",
            "plugins/gridlock_lua/LuaBindingsUi.cpp",
            "plugins/gridlock_lua/LuaBindingsDbgHelpers.cpp",
            "plugins/gridlock_lua/LuaBindingsCanvas.cpp",
            "plugins/gridlock_lua/LuaBindingsMcp.cpp",
            "plugins/gridlock_lua/LuaBindingsGitPatchEmail.cpp",
            "plugins/gridlock_lua/LuaBindingsColors.cpp",
            "plugins/gridlock_lua/LuaBindingsLayout.cpp",
            "src/core/git/GitCommandSafety.cpp",
            "src/core/git/GitCommandSafety.hpp",
            "src/core/git/GitPatchEmailService.cpp",
            "src/core/git/GitPatchEmailService.hpp",
            "src/core/git/GitProcessTeardown.hpp",
            ":lua_plugin_moc_srcs",
        ] + native.glob(["plugins/gridlock_lua/*.hpp"]),
        copts = [
            "-Wall",
            "-Wextra",
            "-Wpedantic",
        ],
        includes = ["src"],
        linkopts = [
            "-lluajit-5.1",
            "-lQt6Widgets",
            "-lQt6Gui",
            "-lQt6Core",
        ],
        linkshared = True,
        deps = [
            ":lua_bindings_colors_moc",
            ":plugin_api_headers",
        ],
    )

    cc_binary(
        name = "libsparse_matrix_viz.so",
        srcs = ["plugins/examples/sparse_matrix_viz/sparse_matrix_viz.c"],
        copts = [
            "-std=c99",
            "-Wall",
            "-Wextra",
            "-Wpedantic",
            "-Werror",
        ],
        linkshared = True,
        deps = [":plugin_api_headers"],
    )

    cc_binary(
        name = "liblang_pack_template.so",
        srcs = ["plugins/examples/lang_pack_template/lang_pack_template.c"],
        copts = [
            "-std=c99",
            "-Wall",
            "-Wextra",
            "-Wpedantic",
            "-Werror",
        ],
        linkshared = True,
        deps = [":plugin_api_headers"],
    )

    cc_binary(
        name = "libtest_dummy_plugin.so",
        testonly = True,
        srcs = ["tests/core/test_dummy_plugin.c"],
        copts = [
            "-std=c99",
            "-Wall",
            "-Wextra",
            "-Wpedantic",
            "-Werror",
            "-DGRIDLOCK_MESON_PLUGIN_BUILD=1",
        ],
        linkshared = True,
        deps = [":plugin_api_headers"],
    )

    native.alias(
        name = "test_dummy_plugin",
        testonly = True,
        actual = ":libtest_dummy_plugin.so",
    )

    cc_binary(
        name = "libtest_bad_abi_plugin.so",
        testonly = True,
        srcs = ["tests/core/test_dummy_plugin.c"],
        copts = [
            "-std=c99",
            "-Wall",
            "-Wextra",
            "-Wpedantic",
            "-Werror",
            "-DGRIDLOCK_MESON_PLUGIN_BUILD=1",
            "-DGRIDLOCK_TEST_BAD_ABI_PLUGIN=1",
        ],
        linkshared = True,
        deps = [":plugin_api_headers"],
    )

    native.alias(
        name = "test_bad_abi_plugin",
        testonly = True,
        actual = ":libtest_bad_abi_plugin.so",
    )

