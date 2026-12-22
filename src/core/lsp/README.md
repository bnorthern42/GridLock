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
- `FortlsLspClient.hpp`, `FortlsLspClient.cpp`, `FortlsLspRequests.cpp`, `FortlsLspCodeActions.cpp`:
  - Manages the `fortls` Fortran Language Server child process, config discovery, document sync, and JSON-RPC dispatch (`FortlsLspClient.cpp`), LSP response parsers, offline Fortran symbol/definition/completion fallbacks, and completion/hover/definition/symbol requests (`FortlsLspRequests.cpp`), plus code actions, inlay hints, and signature help (`FortlsLspCodeActions.cpp`).

## Verification

- Bazel: `QT_QPA_PLATFORM=offscreen bazel test //:lsp_tests //:test_lsp_inlay_hints //:test_lsp_completion_popup --test_output=errors`
- CMake: `ctest --test-dir build-cmake -R lsp --output-on-failure`
- Meson: `QT_QPA_PLATFORM=offscreen meson test -C builddir lsp_tests --print-errorlogs`
