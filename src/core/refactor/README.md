# `src/core/refactor`

Pure C++23 multi-language refactoring core: immutable coordinate types, optimistic revision validation, polymorphic actions, language-agnostic provider registry, and service orchestration.

## Key Files

- `RefactorTypes.hpp`: Strong byte-offset coordinates, `DocumentId`, `DocumentRevision`, `LanguageContext`, `DocumentSnapshot`, `TextEdit`/`DocumentEdit`/`RefactorPlan`, `RefactorError`, and `Availability`.
- `RefactorValidator.{hpp,cpp}`: Stateless preflight validator and deterministic UTF-8 edit applier with transactional staging.
- `RefactorAction.hpp`: Polymorphic `IRefactorAction` interface, `ActionDescriptor`, `RefactorContext`, and `ActionArguments`.
- `ILanguageRefactorProvider.hpp`: Language provider interface composing `IRefactorAction` instances.
- `RefactorRegistry.{hpp,cpp}`: Language-agnostic registry resolving providers by language ID or file extension.
- `RefactorService.{hpp,cpp}`: High-level discovery, read-only guard, cancellation, and preflight-validated planning service.
- `LspRefactorAdapter.{hpp,cpp}`: Async LSP 3.17 adapter mapping negotiated capabilities, UTF-8/UTF-16 positions, and multi-file `WorkspaceEdit` results into versioned `RefactorPlan` values with stale-revision rejection.
- `languages/`: Built-in composition-based providers (`c`, `cpp`, `fortran`, `asm`) and shared `LineCommentAction`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_refactor_validator //:test_refactor_registry //:test_refactor_languages //:test_lsp_refactor_adapter //:test_extract_refactor_engine //:test_constructor_generator //:test_special_members_generator //:test_comparison_operator_generator //:test_header_source_mover --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_refactor_validator|test_refactor_registry|test_refactor_languages|test_lsp_refactor_adapter|test_extract_refactor_engine|test_constructor_generator|test_special_members_generator|test_comparison_operator_generator|test_header_source_mover)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_refactor_validator test_refactor_registry test_refactor_languages test_lsp_refactor_adapter test_extract_refactor_engine test_constructor_generator test_special_members_generator test_comparison_operator_generator test_header_source_mover --print-errorlogs`
