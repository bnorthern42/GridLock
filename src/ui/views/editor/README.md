# Source Editor & CSV Preview Views (`src/ui/views/editor/`)

Full workstation source code editor (`SourceCodeView`) integrating `BufferEngine`/`EditorViewport`, two-lane breakpoint/Git gutter, multi-server LSP popups and hover cards, ABI v2.2 plugin highlighting and outlines, refactoring orchestration, and virtualized `.csv`/`.tsv` table preview.

## Contents

### Core `SourceCodeView` & Split Implementation Units
- `SourceCodeTypes.hpp`: Lightweight value types, hook aliases, and gutter widget declarations for `SourceCodeView`.
- `SourceCodeView.hpp`, `SourceCodeView.cpp`: Core `SourceCodeView` initialization, `BufferEngine`/`EditorViewport`/`EditorController` synchronization, cursor/viewport accessors, rainbow brackets, and active-line stepping state.
- `CodeMinimapWidget.hpp`, `CodeMinimapWidget.cpp`: Cached, theme-aware right-edge source code minimap preview strip with syntax-colored token bars, viewport slider, marker ticks (breakpoints, diagnostics, search matches), and click/drag scroll navigation.
- `SourceCodeViewBufferSync.cpp`: Plugin buffer-store sync, Git diff/blame gutter computation and hunk revert, file/language setup, and execution-line navigation.
- `SourceCodeViewGutter.cpp`, `SourceCodeViewGutterPaint.cpp`: `AnchorStore`-backed breakpoint model, MPI rank pills, code folding (`Ctrl+Shift+[` / `Ctrl+Shift+]`), gutter hit-testing, and painting.
- `SourceCodeViewOverlays.cpp`: Extra-selection computation, diagnostic anchoring, inline ghost values, and plugin annotations.
- `SourceCodeViewInputEvents.cpp`, `SourceCodeViewInteraction.cpp`: Viewport event filtering, keyboard/mouse/zoom forwarding, Emacs/jump-history `ShortcutOverride` exemptions, context menus, PC drag-and-drop, and fold/navigation actions.
- `SourceCodeViewHover.cpp`, `SourceCodeViewCompletion.cpp`: Debugger and LSP symbol/diagnostic/snippet hover cards, signature help, atomic file persistence, formatting, breadcrumbs, and completion popup triggering/acceptance.
- `SourceCodeViewCodeActions.cpp`: LSP `textDocument/codeAction` dispatch, `[LSP]`+`[AST]` action merging, and gutter lightbulb synchronization.
- `SourceCodeViewExCommands.cpp`, `SourceCodeViewEventPoints.cpp`: Vim `:ex` command parser, atomic `PieceTable` substitution, Emacs callbacks, gutter event-point markers, and timepoint/logpoint menus.
- `SourceCodeViewGitMenu.cpp`: Context-aware right-click `Git` submenu and async single-line blame inspection.
- `SourceCodeViewOrgActions.cpp`: Org-only right-click `Org` submenu (`editorContextOrgMenu` + 7 `orgAction*` items), atomic `ScopedUndoGroup` editing wrappers (`orgCycleTodo`, `orgToggleCheckbox`, `orgAlignTable`), heading navigation/folding, and safe link activation refusing `shell:`/`elisp:`/`#+TBLFM:`/`#+begin_src` execution.
- `SourceCodeViewPluginLang.cpp`: ABI v2.2 plugin highlight, nested injection, fold, and outline provider integration for `SourceCodeView`.
- `SourceCodeViewTheme.cpp`: Engine change sync, subwidget layout, multi-server LSP document sync, and `reloadStyle()` theme palette updates.

### Editing Helpers, Refactoring, Outlines & Popups
- `SourceCodeEditingHelpers.hpp`, `SourceCodeEditingHelpers.cpp`: Smart `Enter` auto-indentation, delimiter auto-closing/skip-over, paired `Backspace`, and `BracketMatchResult` matching.
- `EditorRefactorController.hpp`, `EditorRefactorController.cpp`, `EditorRefactorActions.cpp`, `RefactorMenuBuilder.hpp`, `RefactorMenuBuilder.cpp`: Dynamic Refactor/Generate menu wiring with metadata-driven 1-level category submenus (`RefactorMenuBuilder`), `ActionInputSpec` prompting, Command Palette registration, LSP rename, language-metadata comment-toggle fallback, atomic `WorkspaceEditTransaction` apply, and interactive C/C++ workflows.
- `EditorBreadcrumbBar.hpp`, `EditorBreadcrumbBar.cpp`: Interactive clickable workspace-path and symbol-scope breadcrumb bar (`CustomOutlineSymbol`) above `EditorTabManager`.
- `AstOutlineWidget.hpp`, `AstOutlineWidget.cpp`: Hierarchical AST and ABI v2.2 plugin outline tree model (`AstOutlineTreeModel`) and clickable navigation panel (`AstOutlinePanel`).
- `PluginLanguageHighlighter.hpp`, `PluginLanguageHighlighter.cpp`: Theme-derived ABI v2.2 semantic token mapping and nested language-injection composition (`PluginLanguageHighlighter`).
- `EventPointVisuals.hpp`, `EventPointVisuals.cpp`: Shared shape-by-event-type and color-by-rank renderer (`EventPointShape`, `EventPointColorStyle`, `GutterEventMarker`).
- `GitGutterPopovers.hpp`, `GitGutterPopovers.cpp`: Floating popovers for Git Blame commit cards and Git Diff hunk revert.
- `LspCodeActionPopup.hpp`, `LspCodeActionPopup.cpp`: Keyboard-navigable quick-fix and code-action menu grouped by kind.
- `LspDiagnosticHoverCard.hpp`, `LspDiagnosticHoverCard.cpp`: Non-activating diagnostic hover card with clickable `Quick Fix...` and `Refactor...` actions.
- `LspSignaturePopup.hpp`, `LspSignaturePopup.cpp`: Floating `textDocument/signatureHelp` overload and active-parameter popup.
- `LspSymbolHoverCard.hpp`, `LspSymbolHoverCard.cpp`: Non-activating, theme-aware, AT-SPI2-accessible LSP symbol hover card with HTML-escaped Markdown rendering.
- `SnippetHoverCard.hpp`, `SnippetHoverCard.cpp`, `SnippetSyntaxHighlighter.hpp`, `SnippetSyntaxHighlighter.cpp`: Floating snippet preview card and shared `QSyntaxHighlighter` for snippet previews.
- `CsvTablePreviewWidget.hpp`, `CsvTablePreviewWidget.cpp`: Virtualized `QTableView` + newline offset indexer for `.csv`/`.tsv` files `>= 256 KB`.

## Architecture

Arrows below show how `SourceCodeView` coordinates the custom editor viewport with LSP, refactoring, Git gutter, and ABI v2.2 language plugins.

```mermaid
flowchart TD
  SCV["SourceCodeView (Gutter / Overlays / Input / Theme)"] --> EVP["EditorViewport & BufferEngine"]
  SCV --> LSP["LspClientRegistry & Popups (Hover / Completion / CodeAction / Sig)"]
  SCV --> Ref["EditorRefactorController"]
  SCV --> Plug["SourceCodeViewPluginLang & PluginLanguageHighlighter"]
  SCV --> Git["GitGutterPopovers & SourceCodeViewGitMenu"]
  SCV --> Outline["AstOutlineWidget & EditorBreadcrumbBar"]
  SCV --> EP["EventPointVisuals & SourceCodeViewEventPoints"]
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_refactor_editor_integration //:test_refactor_e2e //:test_lsp_completion_popup //:test_lsp_symbol_hover //:test_split_and_jump_history //:test_editor_ui_suite //:test_source_code_view_cutover //:test_git_gutter //:test_org_mode_actions --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_refactor_editor_integration|test_refactor_e2e|test_editor_ui_suite|test_source_code_view_cutover|test_git_gutter|test_split_and_jump_history|test_org_mode_actions)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_refactor_editor_integration test_refactor_e2e test_editor_ui_suite test_source_code_view_cutover test_git_gutter test_split_and_jump_history test_org_mode_actions --print-errorlogs`
