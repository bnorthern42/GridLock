# Multi-Server LSP Client & WorkspaceEdit Subsystem (`src/core/lsp/`)

Polymorphic Language Server Protocol (LSP 3.17) client registry unifying `clangd`, `fortls`, and trust-gated polyglot servers (`rust-analyzer`, `zls`, `ols`, `autotools-language-server`, and ABI v2.2 plugin server profiles), along with transactional multi-file `WorkspaceEdit` application.

## Contents

### Polymorphic Registry & Shared LSP 3.17 Types
- `ILspClient.hpp`:
  - Polymorphic `ILspClient` interface and core protocol structs (`LspDiagnostic`, `LspLocation`, `LspCompletionItem`, `LspCodeActionItem`, hover, references, rename, formatting).
- `LspClientRegistry.hpp`, `LspClientRegistry.cpp`:
  - Central `LspClientRegistry` routing source files by extension/filename to registered `ILspClient` backends without procedural `if/else` chains in UI code.
- `WorkspaceEditApplier.hpp`, `WorkspaceEditApplierInternal.hpp`, `WorkspaceEditApplier.cpp`, `WorkspaceEditResourceOps.cpp`, `WorkspaceEditParser.cpp`:
  - LSP 3.17 `textDocument/codeAction` builders/parsers and transactional `WorkspaceEditApplier` supporting both fast-path text edits (`WorkspaceEditApplier.cpp`) and ordered resource operations (`CreateFile`, `RenameFile`, `DeleteFile` with rollback journal in `WorkspaceEditResourceOps.cpp`), open-buffer registry sync, and workspace containment checks.
- `LspHierarchyTypes.hpp`, `LspHierarchyTypes.cpp`:
  - LSP 3.17 Call Hierarchy (`prepareCallHierarchy`, `incomingCalls`, `outgoingCalls`) and Type Hierarchy builders and parsers (`LspCallHierarchyItem`, `LspCallHierarchyEdge`).
- `LspInlayHintTypes.hpp`, `LspInlayHintTypes.cpp`:
  - `textDocument/inlayHint` capability, request, and response parsers (`LspInlayHintKind`, `LspInlayHintLabelPart`).
- `LspSemanticTokenTypes.hpp`, `LspSemanticTokenTypes.cpp`:
  - Semantic Tokens (`full`, `full/delta`, `range`) 5-tuple delta decoder and modifier bitmask definitions (`LspSemanticTokenCategory`).
- `LspSignatureHelpTypes.hpp`, `LspSignatureHelpTypes.cpp`:
  - `textDocument/signatureHelp` request/response builders and active-parameter tracking (`LspSignatureTriggerKind`, `LspSignatureParameterInfo`).

### `clangd` Client (C / C++ / CUDA)
- `ClangdLspClient.hpp`, `ClangdLspClient.cpp`, `ClangdLspClientLifecycle.cpp`, `ClangdLspPendingTypes.hpp`:
  - `ClangdLspClient` (`ILspClient`) process lifecycle, workspace trust gating, bounded crash-restart backoff, `JsonRpcFramer` framing, and pending request state structs.
- `ClangdLspWorkspaceSync.cpp`, `GpuSdkDetector.hpp`, `GpuSdkDetector.cpp`, `ClangdConfigGenerator.hpp`, `ClangdConfigGenerator.cpp`:
  - Workspace root discovery, `compile_commands.json` search (including `build-autotools/` and custom `buildDirectory`), CUDA (`.cu`/`.cuh`) and ROCm/HIP (`.hip`) SDK/config gating (`GpuSdkDetector`), MPI/OpenMP fallback config generation (`ClangdCalmConfigOptions`), `didOpen`/`didChange`/`didClose` sync, and `publishDiagnostics`.
- `ClangdLspRequests.cpp`, `ClangdLspNavigation.cpp`, `ClangdLspCodeActions.cpp`, `ClangdLspSemanticTokens.cpp`:
  - Completion/virtual-buffer completion, hover, go-to-definition (`F12`), find references, AST rename, header/source switch, `codeAction`/`codeAction/resolve`, and semantic tokens.
- `ClangdLspScopeAnalyzer.hpp`, `ClangdLspTextHelpers.hpp`:
  - Offline C++ struct/STL scope completion fallback and shared UTF-16 position/URI text utilities.

### `fortls` Client (Fortran)
- `FortlsLspClient.hpp`, `FortlsLspClient.cpp`, `FortlsLspRequests.cpp`, `FortlsLspCodeActions.cpp`:
  - `FortlsLspClient` (`ILspClient`) lifecycle, JSON-RPC 2.0 transport, offline Fortran symbol/completion fallbacks, and code actions / inlay hints / signature help.

### Polyglot Multi-Server Client (Rust, Zig, Odin, Autotools & ABI v2.2 Plugins)
- `PolyglotLspTypes.hpp`, `PolyglotLspClient.hpp`, `PolyglotLspClient.cpp`, `PolyglotLspRequests.cpp`:
  - Trust-gated multi-server `PolyglotLspClient` (`ILspClient`, `PolyglotLspKind`, `PolyglotServerProfile`) dynamically managing `QHash<QString, ServerSession>` backends for `rust-analyzer`, `zls`, `ols`, `autotools-language-server`, and ABI v2.2 plugin-registered stdio server profiles.

## Architecture

Arrows below show file routing from editors through `LspClientRegistry` to concrete `ILspClient` backends and `WorkspaceEditApplier`.

```mermaid
flowchart TD
  Editor["SourceCodeView & EditorRefactorController"] --> Reg["LspClientRegistry"]
  Reg --> Iface["ILspClient"]
  Iface --> Clangd["ClangdLspClient (C/C++/CUDA)"]
  Iface --> Fortls["FortlsLspClient (Fortran)"]
  Iface --> Poly["PolyglotLspClient (rust-analyzer / zls / ols / Plugins)"]
  Clangd --> Types["LspHierarchy / InlayHint / SemanticToken / SignatureHelp Types"]
  Poly --> Applier["WorkspaceEditApplier & WorkspaceEditParser"]
  Clangd --> Applier
  Applier --> Editor
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:lsp_tests //:test_lsp_client_registry //:test_polyglot_lsp_client //:test_lsp_inlay_hints //:test_lsp_completion_popup //:lsp_code_actions_tests //:lsp_code_actions_ui_tests //:lsp_signature_help_tests //:lsp_hierarchy_tests //:lsp_semantic_tokens_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(lsp_tests|test_lsp_client_registry|test_polyglot_lsp_client|lsp_inlay_hints_tests|lsp_completion_popup_tests|lsp_code_actions_tests|lsp_signature_help_tests|lsp_hierarchy_tests|lsp_semantic_tokens_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir lsp_tests test_lsp_client_registry test_polyglot_lsp_client lsp_inlay_hints_tests lsp_completion_popup_tests lsp_code_actions_tests lsp_signature_help_tests lsp_hierarchy_tests lsp_semantic_tokens_tests --print-errorlogs`
