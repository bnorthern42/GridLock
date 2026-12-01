# Source Editor & CSV Preview Views (`src/ui/views/editor/`)

Source code editor with two-lane breakpoint/Git gutter, syntax highlighting, `clangd` LSP integration, and virtualized large `.csv`/`.tsv` table preview.

## Contents

- `SourceCodeTypes.hpp`: Auxiliary POD types and `LineNumberArea` declaration.
- `SourceCodeView.hpp`, `SourceCodeView.cpp`: Breakpoint-gutter editor, fold-chevron lane (`▾`/`▸`), active-line stepper highlight, rainbow brackets, and inline plugin annotations.
- `SourceCodeViewGutter.cpp`: Out-of-line gutter hit-testing, unified Git diff computation, breakpoint state mutators, and `SourceCodeFoldEngine`-backed code folding (`foldBlockAtLine`, `unfoldBlockAtLine`, `foldAll`, `unfoldAll`, `unfoldEnclosingLine`, `goToLine`).
- `SourceCodeViewInteraction.cpp`: Context menus, breakpoint popovers, PC drag-and-drop, hover inspect, inline ghost values, folded `...` indicators, fold-lane click and `Ctrl+Shift+[` / `Ctrl+Shift+]` shortcuts, and `clangd` navigation/rename.
- `EditorSyntaxHighlighter.hpp`, `EditorSyntaxHighlighter.cpp`: Multi-language syntax highlighter (bypassed for files `>= 512 KB`).
- `CsvTablePreviewWidget.hpp`, `CsvTablePreviewWidget.cpp`: Virtualized `QTableView` + newline offset indexer for `.csv`/`.tsv` files `>= 256 KB`.
