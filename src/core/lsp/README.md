# Clangd LSP Integration (`src/core/lsp/`)

Canonical `clangd` Language Server Protocol client for code navigation, diagnostics, hover, rename, and virtual-buffer expression autocomplete.

## Contents

- `ClangdLspClient.hpp`, `ClangdLspClient.cpp`:
  - Manages the `clangd` child process with bounded crash-restart backoff, `JsonRpcFramer` framing (`src/core/utils/JsonRpcFramer.hpp`), `compile_commands.json` discovery, document sync (`didOpen`/`didChange`/`didClose`), hover, diagnostics, and virtual-buffer completion.
- `ClangdLspNavigation.cpp`, `ClangdLspWorkspaceSync.cpp`:
  - `ClangdLspNavigation.cpp` implements hover, go-to-definition (`F12`), find references, cross-file `WorkspaceEdit` symbol rename, and source/header switching.
  - `ClangdLspWorkspaceSync.cpp` implements workspace root management, `compile_commands.json` discovery and MPI/OpenMP fallback overrides, `didOpen`/`didChange`/`didClose` document synchronization, and `publishDiagnostics` parsing and inline diagnostics.
- `ClangdLspScopeAnalyzer.hpp`:
  - Deterministic local C++ struct/STL scope fallback used when `clangd` is absent or unresponsive.
- `ClangdLspTextHelpers.hpp`:
  - Shared UTF-16 position conversion, URI normalization, and identifier/snippet text utilities.
- `FortlsLspClient.hpp`, `FortlsLspClient.cpp`, `FortlsLspRequests.cpp`, `FortlsLspCodeActions.cpp`:
  - Manages the `fortls` Fortran Language Server child process, config discovery, document sync, and JSON-RPC dispatch (`FortlsLspClient.cpp`), LSP response parsers, offline Fortran symbol/definition/completion fallbacks, and completion/hover/definition/symbol requests (`FortlsLspRequests.cpp`), plus code actions, inlay hints, and signature help (`FortlsLspCodeActions.cpp`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:lsp_tests //:test_lsp_inlay_hints //:test_lsp_completion_popup //:lsp_code_actions_tests //:lsp_code_actions_ui_tests //:lsp_signature_help_tests //:lsp_hierarchy_tests //:lsp_semantic_tokens_tests --test_output=errors` (CMake and Meson name the inlay-hints and completion-popup targets `lsp_inlay_hints_tests` and `lsp_completion_popup_tests`)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(lsp_tests|lsp_inlay_hints_tests|lsp_completion_popup_tests|lsp_code_actions_tests|lsp_signature_help_tests|lsp_hierarchy_tests|lsp_semantic_tokens_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir lsp_tests lsp_inlay_hints_tests lsp_completion_popup_tests lsp_code_actions_tests lsp_signature_help_tests lsp_hierarchy_tests lsp_semantic_tokens_tests --print-errorlogs`
