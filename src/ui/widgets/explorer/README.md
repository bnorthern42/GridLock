# Project Explorer, Search & Spack Widgets (`src/ui/widgets/explorer/`)

Workspace navigation, vector file icons, inline editor search, and Spack controller widgets.

## Contents

- `ProjectExplorerWidget.hpp`, `ProjectExplorerWidget.cpp`, `ProjectExplorerActions.cpp`: Tri-mode explorer dock (`FILES | SYMBOLS | STRINGS`), directory tree, Git status badges, and ELF symbol/string extraction.
- `FileIconProvider.hpp`, `FileIconProvider.cpp`: High-DPI `@2x` theme-aware `QPainter` vector file and folder icon provider.
- `InlineFindBar.hpp`, `InlineFindBar.cpp`: Compact `Ctrl+F` inline search bar attached to `QPlainTextEdit` viewports with `Esc` focus return.
- `SpackManager.hpp`, `SpackManager.cpp`: `QWidget` controller binding `HpcBackend` into Spack/Slurm console views.
