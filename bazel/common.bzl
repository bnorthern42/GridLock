"""Shared build flags, constants, and Qt6 moc helpers for GridLock Bazel targets."""

load(
    "//:qt_moc.bzl",
    _qt_moc_cpp = "qt_moc_cpp",
    _qt_moc_cpp_group = "qt_moc_cpp_group",
    _qt_moc_group = "qt_moc_group",
)

qt_moc_cpp = _qt_moc_cpp
qt_moc_cpp_group = _qt_moc_cpp_group
qt_moc_group = _qt_moc_group

GRIDLOCK_VERSION = "0.18.1"

FEATURE_COPTS = (
    select({
        "//bazel:with_qtermwidget6": [
            "-DHAVE_QTERMWIDGET6=1",
            "-isystem/usr/include/qtermwidget6",
        ],
        "//conditions:default": ["-DHAVE_QTERMWIDGET6=0"],
    }) +
    select({
        "//bazel:with_capstone": [
            "-DGRIDLOCK_HAS_CAPSTONE=1",
            "-isystem/usr/include/capstone",
        ],
        "//conditions:default": ["-DGRIDLOCK_HAS_CAPSTONE=0"],
    }) +
    select({
        "//bazel:with_libdw": ["-DGRIDLOCK_HAS_LIBDW=1"],
        "//conditions:default": ["-DGRIDLOCK_HAS_LIBDW=0"],
    }) +
    select({
        "//bazel:with_treesitter": ["-DGRIDLOCK_HAS_TREESITTER=1"],
        "//conditions:default": ["-DGRIDLOCK_HAS_TREESITTER=0"],
    }) +
    select({
        "//bazel:with_lua": ["-DGRIDLOCK_HAS_LUA=1"],
        "//conditions:default": ["-DGRIDLOCK_HAS_LUA=0"],
    }) +
    select({
        "//bazel:with_hwloc": ["-DGRIDLOCK_HAS_HWLOC=1"],
        "//conditions:default": ["-DGRIDLOCK_HAS_HWLOC=0"],
    })
)

FEATURE_LINKOPTS = (
    select({
        "//bazel:with_qtermwidget6": ["-lqtermwidget6"],
        "//conditions:default": [],
    }) +
    select({
        "//bazel:with_capstone": ["-lcapstone"],
        "//conditions:default": [],
    }) +
    select({
        "//bazel:with_libdw": ["-ldw", "-lelf"],
        "//conditions:default": [],
    }) +
    select({
        "//bazel:with_treesitter": ["-ltree-sitter"],
        "//conditions:default": [],
    }) +
    select({
        "//bazel:with_lua": ["-lluajit-5.1"],
        "//conditions:default": [],
    }) +
    select({
        "//bazel:with_hwloc": ["-lhwloc"],
        "//conditions:default": [],
    })
)

HOST_COPTS = [
    "-DGRIDLOCK_BUILDING_HOST",
    "-DGRIDLOCK_HAS_QT_SVG=1",
    "-DGRIDLOCK_HAS_QT_SQL=1",
] + FEATURE_COPTS + [
    "-Wall",
    "-Wextra",
    "-Wpedantic",
    "-Wunused-variable",
    "-Wunused-parameter",
]

QT6_LINKOPTS = [
    "-lQt6Widgets",
    "-lQt6Gui",
    "-lQt6Core",
    "-lQt6Network",
    "-lQt6Concurrent",
    "-lQt6Svg",
    "-lQt6Sql",
] + FEATURE_LINKOPTS

QT6_TEST_LINKOPTS = QT6_LINKOPTS + [
    "-lQt6Test",
]

QT_WIDGET_TEST_COPTS = HOST_COPTS + [
    "-DQT_WIDGETS_LIB",
    "-DQT_GUI_LIB",
    "-DQT_CORE_LIB",
]
