# Custom Editor Engine UI (`src/ui/editor/`)

Pure Qt6 Widgets source editor viewport, text layout cache, gutter, and modal Vim/Emacs input handlers.

## Contents

- `EditorViewport.hpp`, `EditorViewport.cpp`: Custom `QAbstractScrollArea` renderer handling paint passes, selections, carets, scrollbars, and sticky headers.
- `EditorViewportInlayHints.cpp`: Hit-testing and painting support for inline LSP inlay hints.
- `EditorViewportSemanticTokens.cpp`: Semantic token modifier styling, inactive preprocessor dimming, and faint edge-column vertical line rendering.
- `TextLayoutCache.hpp`, `TextLayoutCache.cpp`: Cached `QTextLayout` lines, font metrics, and syntax/dimming styling.
- `EditorGutter.hpp`, `EditorGutter.cpp`: Line-number, breakpoint, fold, and Git diff gutter widget synced with `EditorViewport`.
- `EditorController.hpp`, `EditorController.cpp`: Connects `BufferEngine`, undo/redo, and modal input handlers to `EditorViewport`.
- `VimInputHandler.hpp`, `VimInputHandler.cpp`, `VimInputHandlerDispatch.cpp`: Vim modal state machine, motions, and command dispatch.
- `VimOperatorExecutor.hpp`, `VimOperatorExecutor.cpp`: Executes Vim operators and text-object edits.
- `VimRegisterBank.hpp`, `VimRegisterBank.cpp`: Manages Vim yank/delete registers and macro storage.
- `EmacsInputHandler.hpp`, `EmacsInputHandler.cpp`: Emacs editing chords, region selection, kill ring, and `C-x`/`C-g` handling.
