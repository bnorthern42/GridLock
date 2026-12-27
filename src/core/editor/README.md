# Headless Text Buffer Engine & Editor Core (`src/core/editor/`)

C++23 headless text buffer, multi-cursor selection, transactional undo/redo, byte anchors, code folding, AST outline, sticky scopes, Vim motion/text-object engines, jump history, and snippet expansion/registry (`gridlock::core::editor`).

## Contents

### Zero-Qt Core Library (`gridlock_editor_core`)
- `EditorTypes.hpp`:
  - Foundational value types (`TextPoint`, `LineRange`, `AnchorId`, `Gravity`, `BufferEditDelta`, `BufferChangeEvent`) and `utf8::*` codepoint boundary/decoding helpers.
- `PieceTable.hpp`, `PieceTable.cpp`:
  - Persistent AVL-tree piece table storing an immutable `original` buffer plus append-only `add` chunks with per-chunk sorted newline offset indexes for O(log P + log L) byte-to-line lookup, CRLF handling across piece splits, UTF-8 codepoint stepping, tab-expanded visual column mapping, and lock-free `PieceTable::Snapshot` views safe for background worker threads.
- `SelectionSet.hpp`, `SelectionSet.cpp`:
  - Sorted, automatically deduplicated and overlap-merged `SelectionRange` container supporting multi-cursor tracking, sticky `preferred_visual_col` vertical navigation, UTF-8 codepoint/word/line motion, and `add_next_occurrence()` (`Ctrl+D`).
- `AnchorStore.hpp`, `AnchorStore.cpp`:
  - Persistent `AnchorId` registry (`AnchorCategory`, `VirtualTextChunk`) with `Gravity::Left` and `Gravity::Right` insertion rules plus pre-edit touched-anchor capture for exact `undo()` restoration.
- `EditHistory.hpp`, `EditHistory.cpp`:
  - Bounded atomic multi-cursor undo/redo stack (`EditTransaction`, `SingleEdit`, `TransactionKind`) with contiguous single-character typing coalescing across active cursors and explicit `begin_group()` / `end_group()` compound transactions.
- `BufferEngine.hpp`, `BufferEngine.cpp`:
  - Unified headless document facade coordinating `PieceTable`, `SelectionSet`, `EditHistory`, `AnchorStore`, simultaneous multi-cursor edits, monotonic `revision()`, and `BufferChangeEvent` delta listeners.
- `LexicalMask.hpp`:
  - Header-only single-pass lexical comment and string-literal byte mask shared by C/C++ editor analyzers.
- `FoldTree.hpp`, `FoldTree.cpp`, `FoldRangeEngine.cpp`:
  - Pure C++23 AST, preprocessor, comment, and LSP-fallback fold range extraction (`FoldSourceLanguage`, `FoldSpanKind`, `FoldSpan`, `FoldRangeEngine`) and hierarchical fold-state tree (`FoldTree`).
- `AstOutline.hpp`, `AstOutline.cpp`:
  - Zero-Qt AST symbol outline extractor (`AstSymbolKind`, `AstSymbol`, `AstByteRange`) and incremental byte-range ancestor walker powering outline navigation, breadcrumbs, and selection expansion.
- `StickyScopeResolver.hpp`, `StickyScopeResolver.cpp`:
  - Zero-Qt sticky scope header resolver (`StickyScopeKind`, `StickyScopeRange`, `StickyScopeHeader`) over `PieceTable` and `AstOutline`.
- `CursorJumpHistory.hpp`, `CursorJumpHistory.cpp`:
  - Cross-file cursor jump-list history (`CursorJumpEntry`, `CursorJumpHistory`) backing `Ctrl+O` / `Ctrl+I` and toolbar Back/Forward navigation with nearby-edit coalescing.
- `VimMotionEngine.hpp`, `VimMotionEngine.cpp`:
  - Pure C++23 UTF-8 Vim motion evaluator (`VimMode`, `VimCharFindKind`, `VimLastCharFind`) over `PieceTable` returning uniform `{target_byte, inclusive, linewise}` spans.
- `VimTextObjectResolver.hpp`, `VimTextObjectResolver.cpp`:
  - Standard (`iw`/`aw`, quotes, balanced `()[]{}<>`) and AST-aware (`if`/`af`, `ic`/`ac`, `il`/`al`) Vim text-object byte-span resolver (`VimByteSpan`, `VimTextObjectResolver`).
- `SnippetEngine.hpp`, `SnippetEngine.cpp`:
  - TextMate/LSP snippet parser (`$1`, `${1:default}`, `${2|a,b|}`, `$0`, `\$`) and active tabstop session controller (`SnippetSpan`, `SnippetTabStop`, `ParsedSnippet`, `SnippetSession`).

### QtCore-Backed Snippet Registry & Pack Importer (`gridlock_core`)
- `SnippetRegistry.hpp`, `SnippetRegistry.cpp`, `SnippetRegistryToml.cpp`:
  - Layered global, workspace-local, and imported-pack `snippets.toml` registry (`SnippetOrigin`, `SnippetPackMeta`, `SnippetTemplate`) with `tomlplusplus` parsing/serialization, duplicate detection, and filesystem watching.
- `SnippetPackImporter.hpp`, `SnippetPackImporter.cpp`, `SnippetPackTreeFetcher.cpp`:
  - Multi-forge and custom Git asynchronous snippet-pack fetcher (`SnippetFetchStrategy`, `ResolvedSnippetSource`), recursive repository/Gist tree discovery, and TOML pack validation.

## Architecture

Arrows below show core data flow and ownership from `BufferEngine` to structural analyzers and modal/snippet engines.

```mermaid
flowchart TD
  BE["BufferEngine"] --> PT["PieceTable (Snapshots)"]
  BE --> SS["SelectionSet"]
  BE --> EH["EditHistory"]
  BE --> AS["AnchorStore"]
  PT --> LM["LexicalMask"]
  PT --> AO["AstOutline"]
  PT --> FT["FoldTree & FoldRangeEngine"]
  AO --> SSR["StickyScopeResolver"]
  PT --> VME["VimMotionEngine & VimTextObjectResolver"]
  BE --> SE["SnippetEngine"]
  SR["SnippetRegistry & SnippetPackImporter"] --> SE
  BE --> CJH["CursorJumpHistory"]
```

## Expected Behavior & Invariants

- **Qt-Free `gridlock_editor_core` Boundary**:
  - Core buffer, folding, outline, sticky-scope, Vim, jump-history, and snippet-engine files compile into `gridlock_editor_core` with zero Qt dependencies (`SnippetRegistry*` and `SnippetPackImporter*` are compiled in `gridlock_core` where QtCore/QtNetwork are available).
- **UTF-8 & CRLF Integrity**:
  - All offsets are UTF-8 byte offsets clamped onto valid codepoint boundaries; `\r\n` pairs are treated atomically during codepoint stepping and stripped cleanly in `line_text()` even when `\r` and `\n` straddle separate pieces.
- **Lock-Free Snapshot Isolation**:
  - `PieceTable::snapshot()` seals the active append chunk so immutable `Snapshot` instances can be read concurrently from background threads while the main `PieceTable` continues mutating.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_editor_core //:test_snippets //:test_code_formatter //:code_folding_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_editor_core|test_snippets|test_code_formatter|code_folding_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_editor_core test_snippets test_code_formatter gridlock_code_folding_tests --print-errorlogs`
