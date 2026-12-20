# `src/core/refactor`

Pure C++23 multi-language refactoring core: immutable coordinate types, optimistic revision validation, polymorphic actions, language-agnostic provider registry, and service orchestration.

## Key Files

- `RefactorTypes.hpp`: Strong byte-offset coordinates, `DocumentId`, `DocumentRevision`, `LanguageContext`, `DocumentSnapshot`, `TextEdit`/`DocumentEdit`/`RefactorPlan`, `RefactorError`, and `Availability`.
- `RefactorValidator.{hpp,cpp}`: Stateless preflight validator and deterministic UTF-8 edit applier with transactional staging.
- `RefactorAction.hpp`: Polymorphic `IRefactorAction` interface, `ActionDescriptor`, `RefactorContext`, and `ActionArguments`.
- `ILanguageRefactorProvider.hpp`: Language provider interface composing `IRefactorAction` instances.
- `RefactorRegistry.{hpp,cpp}`: Language-agnostic registry resolving providers by language ID or file extension.
- `RefactorService.{hpp,cpp}`: High-level discovery, read-only guard, cancellation, and preflight-validated planning service.
- `languages/`: Built-in composition-based providers (`c`, `cpp`, `fortran`, `asm`) and shared `LineCommentAction`.
