# Clangd LSP Integration (`src/core/lsp/`)

Canonical `clangd` Language Server Protocol client for code navigation, diagnostics, hover, rename, and virtual-buffer expression autocomplete.

## Contents

- `ClangdLspClient.hpp`, `ClangdLspClient.cpp`:
  - Manages the `clangd` child process with bounded crash-restart backoff, `JsonRpcFramer` framing (`src/core/utils/JsonRpcFramer.hpp`), `compile_commands.json` discovery, document sync (`didOpen`/`didChange`/`didClose`), hover, diagnostics, and virtual-buffer completion.
- `ClangdLspNavigation.cpp`:
  - Implements go-to-definition (`F12`), find references, and cross-file `WorkspaceEdit` symbol rename.
- `ClangdLspScopeAnalyzer.hpp`:
  - Deterministic local C++ struct/STL scope fallback used when `clangd` is absent or unresponsive.
- `ClangdLspTextHelpers.hpp`:
  - Shared UTF-16 position conversion, URI normalization, and identifier/snippet text utilities.

## Verification

- Run `QT_QPA_PLATFORM=offscreen meson test -C builddir lsp_tests --print-errorlogs`.
