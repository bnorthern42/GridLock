# Structural Refactoring Core (`src/core/refactor/`)

Pure C++23 multi-language refactoring engine: immutable byte-offset coordinate types, optimistic revision validation, polymorphic `IRefactorAction` / `ILanguageRefactorProvider` contracts, language-agnostic provider registry, atomic single-undo-step `WorkspaceEditTransaction`, C/C++ generators/extractors/movers, LSP `[LSP]`+`[AST]` action merging, and zero-regex structural AST/CFG language engines.

## Contents

### Core Framework, Validation & Transactions
- `RefactorTypes.hpp`: Strong byte-offset coordinates (`ByteOffset`, `ByteRange`), `DocumentId`, `DocumentRevision`, `LanguageContext`, `DocumentSnapshot`, `TextEdit`/`DocumentEdit`/`RefactorPlan`, `RefactorError`, and `Availability`.
- `RefactorAction.hpp`: Polymorphic `IRefactorAction` interface, declarative `ActionDescriptor` + `ActionInputSpec`, `StandardActionIds`, `RefactorContext`, and strongly typed `ActionArguments`.
- `ILanguageRefactorProvider.hpp`: Language provider interface composing `IRefactorAction` instances plus `canonicalActionIntent()` for live `[LSP]`+`[AST]` deduplication.
- `RefactorRegistry.hpp`, `RefactorRegistry.cpp`: Language-agnostic registry resolving built-in and ABI v2.2 plugin `ILanguageRefactorProvider` instances by language ID or file extension.
- `RefactorService.hpp`, `RefactorService.cpp`: High-level action discovery (`ActionStatus`), read-only guard, cooperative cancellation, and preflight-validated planning service.
- `RefactorValidator.hpp`, `RefactorValidator.cpp`: Stateless UTF-8 boundary/overlap preflight validator and deterministic reverse-offset edit applier.
- `WorkspaceEditTransaction.hpp`, `WorkspaceEditTransaction.cpp`: Atomic, revision-verified, single-undo-step `RefactorPlan` applier (`TransactionBufferTarget`, `TransactionResult`) across open `BufferEngine` documents and workspace files.
- `LspRefactorAdapter.hpp`, `LspRefactorAdapter.cpp`: Async LSP 3.17 adapter mapping negotiated capabilities, UTF-8/UTF-16 positions, multi-file `WorkspaceEdit` results, and generic `mergeProviderActions()` `[LSP]`+`[AST]` deduplication.

### C & C++ Extractors, Movers & Generators
- `ExtractRefactorEngine.hpp`, `ExtractRefactorEngine.cpp`, `ExtractRefactorSyntax.hpp`, `ExtractRefactorSyntax.cpp`: C/C++ Extract Function / Extract Method analysis (`ExtractPlacement`, `ExtractOptions`, `InferredParameter`) with `const`-preserving inference, `for`-header scoping, and `#include` boundary safety.
- `HeaderSourceMover.hpp`, `HeaderSourceMover.cpp`, `HeaderSourceSyntax.hpp`, `HeaderSourceSyntax.cpp`: Moves C/C++ method and function definitions between headers and sources (`MoveDirection`) with synchronized signatures.
- `ConstructorGenerator.hpp`, `ConstructorGenerator.cpp`: Generates C++ constructors (`AccessSpecifier`, `NonTrivialPassMode`, `ClassFieldInfo`) with declaration-ordered member initializer lists.
- `SpecialMembersGenerator.hpp`, `SpecialMembersGenerator.cpp`: Generates C++ Rule of 5 special member functions (`SpecialMemberKind`, `SpecialMemberMode`, `ExistingSpecialMembers`).
- `ComparisonOperatorGenerator.hpp`, `ComparisonOperatorGenerator.cpp`: Generates C++ equality (`==`/`!=`) and C++20 three-way (`<=>`) operators (`ComparisonOperatorKind`, `ExistingComparisonOperators`).

### Subdirectories
- [ast/](ast/README.md): Shared zero-regex structural AST arena (`AstArena`), trivia-preserving lexer (`SyntaxSpan`), `ScopeGraph`, `InlineSafetyAnalyzer`, `PatchSet`, and formatting helpers.
- [languages/](languages/README.md): Built-in `CRefactorProvider`, `CppRefactorProvider`, `FortranRefactorProvider`, `AsmRefactorProvider`, `LineCommentAction`, `BlockCommentAction`, `ScopedRefactorAction`, `CppGeneratorActions`, and `registerBuiltinRefactorProviders()`.
- [rust/](rust/README.md): Full AST-backed Rust (`.rs`) refactoring suite with `rust-analyzer` deduplication.
- [zig/](zig/README.md): Full AST-backed Zig (`.zig`) refactoring suite complementing `zls`.
- [odin/](odin/README.md): Full AST-backed Odin (`.odin`) refactoring suite complementing `ols`.
- [asm/](asm/README.md): AST + basic-block CFG + register/flag liveness Assembly refactoring engine (`NASM`, GAS x86-64, AArch64, ARM32).
- [makefile/](makefile/README.md): Full AST-backed GNU Make / Makefile refactoring engine (rename, extract variable/`define`/target, inline, flavor conversion, conditional inversion, pattern rules, `.PHONY` sync, and organize).

## Architecture

Arrows below show refactor discovery, planning, validation, and atomic commit flow from the editor UI through `RefactorService`.

```mermaid
flowchart LR
  UI["EditorRefactorController"] --> Svc["RefactorService"]
  Svc --> Reg["RefactorRegistry"]
  Reg --> Builtin["languages/ + rust/ + zig/ + odin/ + asm/ + makefile/"]
  Reg --> Plug["ABI v2.2 Plugin Providers"]
  Builtin --> Ast["ast/ (AstArena / ScopeGraph / PatchSet)"]
  LSP["LspRefactorAdapter"] --> UI
  Svc --> Val["RefactorValidator"]
  Val --> Tx["WorkspaceEditTransaction (Single Undo Step)"]
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_refactor_validator //:test_refactor_registry //:test_refactor_languages //:test_lsp_refactor_adapter //:test_extract_refactor_engine //:test_constructor_generator //:test_special_members_generator //:test_comparison_operator_generator //:test_header_source_mover //:test_structural_ast_refactor_core --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_refactor_validator|test_refactor_registry|test_refactor_languages|test_lsp_refactor_adapter|test_extract_refactor_engine|test_constructor_generator|test_special_members_generator|test_comparison_operator_generator|test_header_source_mover|test_structural_ast_refactor_core)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_refactor_validator test_refactor_registry test_refactor_languages test_lsp_refactor_adapter test_extract_refactor_engine test_constructor_generator test_special_members_generator test_comparison_operator_generator test_header_source_mover test_structural_ast_refactor_core --print-errorlogs`
