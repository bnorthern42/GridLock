# Core Org-Mode Subsystem (`src/core/org/`)

Pure-C++23, zero-Qt-Widgets Org-mode parser and interactive static-edit engine backing GridLock's built-in `.org` and `.org_archive` language support (no external `gridlock-org` plugin required).

## Contents

- `OrgDocumentParser.hpp`, `OrgDocumentParser.cpp`:
  - Structural parser (`OrgDocument`, `OrgHeading`, `OrgBlockSpan`, `OrgDrawerSpan`, `OrgTodoKeywords`, `parseOrgDocument`, `parseOrgTodoKeywordLine`, `parseOrgBlockBegin`, `parseOrgBlockEnd`, `parseOrgDrawerBegin`, `isOrgDrawerEnd`) extracting nested headings, priority cookies (`[#A]`-`[#C]`), `:tags:`, document-local `#+TODO:` / `#+SEQ_TODO:` / `#+TYP_TODO:` workflows, `:PROPERTIES:` / `:LOGBOOK:` drawers, and `#+begin_*` ... `#+end_*` block spans.
- `OrgActions.hpp`, `OrgActions.cpp`:
  - Pure-core static document transforms and link classifiers producing atomic `OrgEditPlan` (`OrgLineEdit`) patches:
    - `cycleTodoAtLine(lines, cursorLine, forward)`: cycles heading TODO keywords through document-local workflows (stripping `(k)` fast-access keys), preserving stars, priority, title, and `:tags:`, and ignoring lines inside `#+begin_*` blocks.
    - `toggleCheckboxAtLine(lines, cursorLine)`: toggles `[ ]`/`[-]` <-> `[X]` on `-`/`+`/`*`/ordered list items, propagates parent checkbox states (`[ ]`/`[-]`/`[X]`), and recalculates `[n/m]` and `[n%]` (`floor(100.0 * done / total + 0.5)`) progress cookies on ancestor list items and the enclosing heading.
    - `alignPipeTableAtLine(lines, cursorLine)`: aligns contiguous pipe tables using UTF-8 column display widths (`utf8DisplayWidth`), pads missing cells in uneven rows, formats `|---+---|` separators, preserves escaped `\|` and leading indentation, leaves `#+TBLFM:` lines untouched, and ignores blocks.
    - `classifyOrgLinkAtColumn`, `findNextHeadingLine`, `findHeadingLineByTitle`, `findCustomIdLine`, and `kOrgExecutionBlockedNotice`: resolves internal headings (`[[*...]]`), `:CUSTOM_ID:` targets (`[[#...]]`), `file:` links (with optional `::line`), and `http(s)://` URLs while blocking `shell:`, `elisp:`, `javascript:`, `data:`, `vbscript:`, and `file://`.

## Architecture

Arrows below show how `src/core/org/` feeds the Org syntax lexer, AST outline/fold provider, and `SourceCodeView` editor actions without touching `PieceTable.cpp`.

```mermaid
flowchart LR
  Parser["OrgDocumentParser"] --> Lexer["TreeSitterOrgLexer (src/services/editor/)"]
  Parser --> Outline["OrgAstOutlineProvider (src/services/editor/)"]
  Parser --> Actions["OrgActions (TODO / Checkboxes / Tables / Links)"]
  Actions --> View["SourceCodeViewOrgActions (ScopedUndoGroup)"]
```

## Expected Behavior & Invariants

- **Strict No-Execution Security Default:**
  - `src/core/org/` performs static parsing and text transforms only. It never executes `#+begin_src` code blocks, `#+TBLFM:` formulas, `shell:` links, or `elisp:` links.
- **Zero `PieceTable.cpp` Modifications:**
  - `OrgActions` emits pure `OrgEditPlan` line replacements applied bottom-to-top inside `BufferEngine::ScopedUndoGroup` via `line_range()` (`start_byte..content_end_byte`), guaranteeing single-step Undo and exact `\n`/`\r\n` preservation.
- **Zero `clangd` Leakage:**
  - `.org` and `.org_archive` files are excluded from `ClangdLspClient` routing and workspace-open auto-launch; syntax highlighting is gated by `TreeSitterService::is_data_doc_language(EditorLanguage::Org)`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_org_mode_core //:test_org_mode_actions --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake --output-on-failure -R '^test_org_mode_(core|actions)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C build-meson test_org_mode_core test_org_mode_actions --print-errorlogs`
