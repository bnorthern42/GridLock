# Custom Editor Engine UI (`src/ui/editor/`)

Pure Qt6 Widgets source editor viewport, line-keyed text layout cache, synchronized gutter, and modal Vim/Emacs input handlers (`gridlock::ui::editor`).

## Contents

- `EditorViewport.hpp`, `EditorViewport.cpp`:
  - Pixel-scrolled `QAbstractScrollArea` viewport rendering `BufferEngine` via `TextLayoutCache`, handling carets, multi-cursor selections, scrollbars, rainbow brackets, whitespace markers, and sticky scope headers.
- `EditorViewportInlayHints.cpp`:
  - Non-destructive virtual pill layout, painting, tooltip hit-testing, and horizontal scroll adjustment for inline LSP inlay hints (`EditorInlayHint`, `InlayHintKind`).
- `EditorViewportSemanticTokens.cpp`:
  - LSP semantic token modifier styling (`deduced`, `virtual`, `readonly`, `deprecated`), inactive preprocessor dimming, and vertical edge-column guide rendering.
- `EditorViewportSync.cpp`:
  - Split-pane selection synchronization, incremental `BufferChangeEvent` invalidation, and viewport-to-engine cursor/scroll sync.
- `TextLayoutCache.hpp`, `TextLayoutCache.cpp`:
  - Line-keyed `QTextLayout` cache with selective delta invalidation, font metrics, syntax/dimming formatting, and UTF-8 byte-to-pixel mapping.
- `EditorGutter.hpp`, `EditorGutter.cpp`:
  - `QPainter`-rendered editor gutter (`RankLocation`, `EditorGutterPalette`) displaying line numbers, breakpoints, MPI rank pills, fold chevrons, and Git diff markers synced with `EditorViewport`.
- `EditorController.hpp`, `EditorController.cpp`:
  - Event-filter input controller routing keyboard, IME, mouse, wheel, and multi-cursor interactions to `BufferEngine`, `VimInputHandler`, and `EmacsInputHandler`.
- `VimInputHandler.hpp`, `VimInputHandler.cpp`, `VimInputHandlerDispatch.cpp`:
  - Stateful Vim modal processor (`Normal`, `Insert`, `Visual`, `VisualLine`, `VisualBlock`) and key-event grammar parser (`["reg][count1][operator][count2][motion | text-object]`).
- `VimOperatorExecutor.hpp`, `VimOperatorExecutor.cpp`:
  - Atomic `BufferEngine` execution helpers for Vim operators (`d`, `c`, `y`, `>`, `<`, `gU`, `gu`, `~`, `VimOperatorKind`) and text-object edits.
- `VimRegisterBank.hpp`, `VimRegisterBank.cpp`:
  - Session-wide Vim yank/delete register and macro storage (`""`, `"0`, `"a`-`"z`, `"A`-`"Z`, `"+`, `"*`, `VimRegisterValue`, `VimRecordedKey`).
- `EmacsInputHandler.hpp`, `EmacsInputHandler.cpp`:
  - Emacs editing keymap handler (`EmacsHostCallbacks`) with mark/region tracking, kill ring, and `C-x`/`C-g`/`Ctrl+*` chord handling.

## Architecture

Arrows below show input routing and paint/invalidation flow across the editor UI layer.

```mermaid
flowchart LR
  Events["Qt Key / Mouse / IME Events"] --> EC["EditorController"]
  EC --> Vim["VimInputHandler + VimOperatorExecutor + VimRegisterBank"]
  EC --> Emacs["EmacsInputHandler"]
  EC --> BE["BufferEngine (src/core/editor)"]
  Vim --> BE
  Emacs --> BE
  BE --> Sync["EditorViewportSync"]
  Sync --> VP["EditorViewport + InlayHints + SemanticTokens"]
  VP --> TLC["TextLayoutCache"]
  VP --> Gutter["EditorGutter"]
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_editor_core //:test_editor_ui_suite //:test_source_code_view_cutover --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_editor_core|test_editor_ui_suite|test_source_code_view_cutover)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_editor_core test_editor_ui_suite test_source_code_view_cutover --print-errorlogs`
