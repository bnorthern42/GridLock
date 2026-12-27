# Project Explorer, Search & Spack Widgets (`src/ui/widgets/explorer/`)

Workspace navigation, folder-first language detection, declarative vector file icons, inline editor search/replace, and Spack controller widgets.

## Contents

- `ProjectExplorerWidget.hpp`, `ProjectExplorerWidget.cpp`, `ProjectExplorerActions.cpp`, `ProjectExplorerFiltering.cpp`:
  - Tri-mode explorer dock (`FILES | SYMBOLS | STRINGS`) with directory tree, Git status badges, and ELF symbol/string extraction (`ProjectExplorerWidget.cpp`), language-aware file creation context menus and filesystem CRUD (`ProjectExplorerActions.cpp`), and background file indexing, `lang:<id>` filtering, and `isRecognizedSourceFile()` integrating `BuildSystemRegistry` and ABI v2.2 `PluginLanguageMetadataStore` (`ProjectExplorerFiltering.cpp`).
- `ProjectLanguageDetector.hpp`, `ProjectLanguageDetector.cpp`:
  - Deterministic folder-first project language detection (`ExplorerProjectLanguage`, `DetectedProjectLanguage`, `detectDirectoryLanguage`, `detectDirectoryLanguageInfo`), filename extension resolution (`resolveNewFileName`), and starter file templates (`starterTemplateForFile`) covering Odin, Zig, Rust, Fortran, C, C++, and registered ABI v2.2 plugin languages.
- `FileIconProvider.hpp`, `FileIconProvider.cpp`:
  - Declarative, registry-backed `@2x` HiDPI theme-aware `QPainter` file and semantic folder icon provider merging built-in entries with ABI v2.2 `PluginFileIconStore` badge/SVG icons.
- `InlineFindBar.hpp`, `InlineFindBar.cpp`, `InlineFindBarSearch.cpp`:
  - Compact `Ctrl+F` / `Ctrl+H` floating inline find/replace bar (`InlineFindBar.cpp`) with RFC 3629 UTF-8 matching, context-aware regex replacement, and split-pane selection support (`InlineFindBarSearch.cpp`).
- `SpackManager.hpp`, `SpackManager.cpp`:
  - `QWidget` controller binding `HpcBackend` into Spack package browser and Slurm output console views.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_file_icon_registry //:test_file_color_highlight //:ui_docks_and_terminal_tests //:test_plugin_language_pack_c99 --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_file_icon_registry|test_file_color_highlight|ui_docks_and_terminal_tests|test_plugin_language_pack_c99)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_file_icon_registry test_file_color_highlight ui_docks_and_terminal_tests test_plugin_language_pack_c99 --print-errorlogs`
