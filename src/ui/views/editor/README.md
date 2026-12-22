# Source Editor & CSV Preview Views (`src/ui/views/editor/`)

Source code editor with two-lane breakpoint/Git gutter, syntax highlighting, `clangd` LSP integration, and virtualized large `.csv`/`.tsv` table preview.

## Contents

- `SourceCodeTypes.hpp`: Auxiliary POD types and `LineNumberArea` declaration.
- `SourceCodeView.hpp`, `SourceCodeView.cpp`: Breakpoint-gutter editor, fold-chevron lane (`▾`/`▸`), active-line stepper highlight, rainbow brackets, matching-bracket highlights, and inline plugin annotations.
- `SourceCodeEditingHelpers.hpp`, `SourceCodeEditingHelpers.cpp`: Smart `Enter`/`Return` auto-indentation (C/C++ braces and Fortran blocks), bracket/quote auto-closing, delimiter skip-over, paired `Backspace`, and balanced matching-bracket `ExtraSelection` builder.
- `EditorBreadcrumbBar.hpp`, `EditorBreadcrumbBar.cpp`: Interactive workspace-path and symbol-scope breadcrumb bar above `EditorTabManager` tabs with sibling-file and symbol quick-jump popup menus.
- `SourceCodeViewGutter.cpp`: Out-of-line gutter hit-testing, unified Git diff computation, breakpoint state mutators, and `SourceCodeFoldEngine`-backed code folding (`foldBlockAtLine`, `unfoldBlockAtLine`, `foldAll`, `unfoldAll`, `unfoldEnclosingLine`, `goToLine`).
- `SourceCodeViewInteraction.cpp`: Context menus, breakpoint popovers, PC drag-and-drop, hover inspect, inline ghost values, folded `...` indicators, fold-lane click and `Ctrl+Shift+[` / `Ctrl+Shift+]` shortcuts, and `clangd` navigation/rename.
- `SourceCodeViewHover.cpp`, `SourceCodeViewCompletion.cpp`: Diagnostic/snippet hover cards, LSP signature help, atomic file persistence, formatting, breadcrumbs, and symbol navigation (`SourceCodeViewHover.cpp`), alongside LSP completion popup triggering, cursor anchoring, item acceptance, and snippet expansion (`SourceCodeViewCompletion.cpp`).
- `SourceCodeViewExCommands.cpp`, `SourceCodeViewEventPoints.cpp`: Vim `:ex` command execution, atomic substitution, and Emacs host callbacks (`SourceCodeViewExCommands.cpp`), alongside gutter event-point markers, timepoint/logpoint actions, and breakpoint context menus (`SourceCodeViewEventPoints.cpp`).
- `EditorRefactorController.hpp`, `EditorRefactorController.cpp`, `EditorRefactorActions.cpp`: Dynamic Refactor/Generate menu wiring, Command Palette registration, LSP rename, and atomic plan apply (`EditorRefactorController.cpp`), alongside interactive C/C++ extract, constructor, special-member, comparison-operator, and header/source move workflows (`EditorRefactorActions.cpp`).
- `EditorSyntaxHighlighter.hpp`, `EditorSyntaxHighlighter.cpp`, `EditorSyntaxRules.hpp`, `EditorSyntaxRules.cpp`: Theme-driven multi-language syntax highlighter (C/C++, Fortran free-form & fixed-form with `!$omp`/`!$acc` directives, Nix with multi-line `/* ... */` and `'' ... ''` strings + `${...}` interpolation, JSON/JSONC with distinct object keys vs. string values and `\uXXXX` escapes, TOML, YAML, Markdown, CSV/TSV) deriving all token colors from `ThemeManager::activePalette()` with WCAG-AA contrast enforcement and live `ThemeManager::themeModeChanged` updates (bypassed for files `>= 512 KB`).
- `CsvTablePreviewWidget.hpp`, `CsvTablePreviewWidget.cpp`: Virtualized `QTableView` + newline offset indexer for `.csv`/`.tsv` files `>= 256 KB`.
