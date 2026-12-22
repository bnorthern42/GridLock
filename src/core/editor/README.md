# Headless Text Buffer Engine (`src/core/editor/`)

Zero-Qt C++23 text buffer, multi-cursor selection, transactional undo/redo, and byte-anchor engine (`gridlock::core::editor`).

## Contents

- `EditorTypes.hpp`:
  - Core value types (`TextPoint`, `LineRange`, `AnchorId`, `Gravity`, `BufferEditDelta`, `BufferChangeEvent`) and `utf8::*` codepoint boundary/decoding helpers.
- `PieceTable.hpp`, `PieceTable.cpp`:
  - Persistent balanced-tree piece table storing an immutable `original` buffer plus append-only `add` chunks with per-chunk sorted newline offset indexes for $O(\log P + \log L)$ byte <-> 0-based line lookup, CRLF handling across piece splits, UTF-8 codepoint stepping, tab-expanded visual column mapping, and $O(1)$ lock-free `PieceTable::Snapshot` views safe for background worker threads.
- `SelectionSet.hpp`, `SelectionSet.cpp`:
  - Sorted, automatically deduplicated and overlap-merged `SelectionRange` container supporting multi-cursor tracking, sticky `preferred_visual_col` vertical navigation, UTF-8 codepoint/word/line motion, and `add_next_occurrence()` (`Ctrl+D` word-under-cursor expansion and wrap-around match selection).
- `AnchorStore.hpp`, `AnchorStore.cpp`:
  - Persistent `AnchorId` registry with `Gravity::Left` and `Gravity::Right` insertion rules plus pre-edit touched-anchor capture for exact `undo()` restoration.
- `EditHistory.hpp`, `EditHistory.cpp`:
  - Bounded atomic multi-cursor undo/redo stack (`EditTransaction`, `SingleEdit`) with contiguous single-character typing coalescing across all active cursors and explicit `begin_group()` / `end_group()` compound transactions.
- `BufferEngine.hpp`, `BufferEngine.cpp`:
  - Unified headless document facade coordinating `PieceTable`, `SelectionSet`, `EditHistory`, `AnchorStore`, simultaneous multi-cursor `insert_text` / `backspace` / `delete_forward` / `newline_with_autoindent` / `replace_range`, monotonic `revision()`, and `BufferChangeEvent` delta listeners.

## Expected Behavior & Invariants

- **100% Qt-Free Build Boundary**:
  - `gridlock_editor_core_lib` compiles with `dependencies : []` in `meson.build`. Never include `<QString>`, `<QObject>`, or any Qt headers in `src/core/editor/`.
- **UTF-8 & CRLF Integrity**:
  - All offsets are UTF-8 byte offsets clamped onto valid codepoint boundaries; `\r\n` pairs are treated atomically during codepoint stepping and stripped cleanly in `line_text()` even when `\r` and `\n` straddle separate pieces.
- **Lock-Free Snapshot Isolation**:
  - `PieceTable::snapshot()` seals the active append chunk so immutable `Snapshot` instances can be read concurrently from background threads while the main `PieceTable` continues mutating.

## Maintainer & Agent Notes

- Keep every `.hpp` and `.cpp` file strictly under `< 800` lines.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_editor_core --test_output=errors` (`test_snippets`, `test_code_formatter`, and `code_folding_tests` (`gridlock_code_folding_tests` in Meson) are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_editor_core|test_snippets|test_code_formatter|code_folding_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_editor_core test_snippets test_code_formatter gridlock_code_folding_tests --print-errorlogs`
