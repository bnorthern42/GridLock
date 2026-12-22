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

HOST_COPTS = [
    "-DGRIDLOCK_BUILDING_HOST",
    "-DGRIDLOCK_HAS_QT_SVG=1",
    "-DGRIDLOCK_HAS_QT_SQL=1",
    "-DHAVE_QTERMWIDGET6=0",
    "-DGRIDLOCK_HAS_CAPSTONE=0",
    "-DGRIDLOCK_HAS_LIBDW=0",
    "-DGRIDLOCK_HAS_TREESITTER=0",
    "-DGRIDLOCK_HAS_LUA=0",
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
]

QT6_TEST_LINKOPTS = QT6_LINKOPTS + [
    "-lQt6Test",
]

QT_WIDGET_TEST_COPTS = HOST_COPTS + [
    "-DQT_WIDGETS_LIB",
    "-DQT_GUI_LIB",
    "-DQT_CORE_LIB",
]
