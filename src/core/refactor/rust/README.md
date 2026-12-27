# AST-Backed Rust Refactoring Engine (`src/core/refactor/rust/`)

Full offline-capable AST refactoring suite for Rust (`.rs`) built on `src/core/refactor/ast/`, exposing canonical action intents that deduplicate cleanly alongside live `rust-analyzer` LSP code actions.

## Contents

- `RustRefactorProvider.hpp`, `RustRefactorProvider.cpp`:
  - `RustRefactorProvider` (`ILanguageRefactorProvider`) composing `LineCommentAction("//")`, `BlockCommentAction`, and `ScopedRefactorAction` wrappers with `canonicalActionIntent()` mapping for `[LSP]`+`[AST]` deduplication.
- `RustParser.hpp`, `RustParserInternal.hpp`, `RustParser.cpp`, `RustParserBodies.cpp`:
  - Zero-regex structural Rust parser (`RustParserImpl` using `TokenCursorMixin`) populating `ast::AstArena` and `ast::ScopeGraph` (`RustParamInfo`, `RustFnInfo`).
- `RustCoreRefactors.hpp`, `RustCoreRefactorsInternal.hpp`, `RustRenameAndVarRefactors.cpp`, `RustExtractAndInlineRefactors.cpp`:
  - Rename (locals, lifetimes, shorthand struct fields, `RustSiblingFile` cross-file), Extract/Inline Variable, and Extract/Inline Function/Method (`&mut`, `self`, generics, `async`, `unsafe`, `?`).
- `RustStructuralRefactors.hpp`, `RustSignatureAndMove.cpp`, `RustImportsAndVisibility.cpp`, `RustControlFlowAndIdioms.cpp`:
  - Change Signature (`RustParamSpec`, `RustSignatureChange`), Move Item Up/Down or to Sibling Module, Free `fn` <-> `impl` Method conversion, `use` import organizer/extractor, visibility updates, and control-flow/idiom rewrites (`invert if`, `if let` <-> `match`).

## Architecture

Arrows below show parsing and refactor planning flow inside the Rust refactoring pack.

```mermaid
flowchart LR
  Prov["RustRefactorProvider (ScopedRefactorAction)"] --> Parser["RustParser & RustParserBodies"]
  Parser --> Core["src/core/refactor/ast/ (AstArena + ScopeGraph)"]
  Core --> Ops["Rename / Extract / Inline / Signature / Move / Imports / Idioms"]
  Ops --> Plan["PatchSet -> RefactorPlan"]
```

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_rust_refactor_engine --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_rust_refactor_engine$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_rust_refactor_engine --print-errorlogs`
