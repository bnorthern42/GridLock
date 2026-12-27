# AST-Backed Odin Refactoring Engine (`src/core/refactor/odin/`)

Full offline-capable AST refactoring suite for Odin (`.odin`) built on `src/core/refactor/ast/`, filling code-manipulation gaps beyond `ols` (extractions, inlining, Change Signature with named-argument updates, package-file moves, and enum/struct generators).

## Contents

- `OdinRefactorProvider.hpp`, `OdinRefactorProvider.cpp`:
  - `OdinRefactorProvider` (`ILanguageRefactorProvider`) composing `LineCommentAction("//")`, `BlockCommentAction`, and `ScopedRefactorAction` wrappers with `canonicalActionIntent()` mapping for `ols` synergy.
- `OdinParser.hpp`, `OdinParserInternal.hpp`, `OdinParser.cpp`, `OdinParserBodies.cpp`:
  - Zero-regex structural Odin parser (`OdinParserImpl` using `TokenCursorMixin`) populating `ast::AstArena` and `ast::ScopeGraph` (`OdinImportInfo`, `OdinParamInfo`, attributes, grouped/default/`using` params).
- `OdinCoreRefactors.hpp`, `OdinCoreRefactorsInternal.hpp`, `OdinRenameAndVarRefactors.cpp`, `OdinExtractAndInlineRefactors.cpp`:
  - Rename (locals, proc params + named-arg call labels, `OdinSiblingFile` package-level), Extract/Inline Variable, and Extract/Inline Procedure (`^T` pointer mutation with `.field` auto-deref).
- `OdinStructuralRefactors.hpp`, `OdinSignatureAndMove.cpp`, `OdinImportsAndControlFlow.cpp`, `OdinIdiomsAndGenerators.cpp`:
  - Change Signature (`OdinVisibility`, `OdinParamSpec`, `OdinSignatureChange`, positional + named call rewrites, `@(private)`), Move Decl Up/Down & Same-Package File Move, `import` organizer/pruner, `invert if` (preserving `if init; cond`), missing enum-case / struct-field generators, and `#partial switch` toggling.

## Architecture

Arrows below show parsing and refactor planning flow inside the Odin refactoring pack.

```mermaid
flowchart LR
  Prov["OdinRefactorProvider (ScopedRefactorAction)"] --> Parser["OdinParser & OdinParserBodies"]
  Parser --> Core["src/core/refactor/ast/ (AstArena + ScopeGraph)"]
  Core --> Ops["Rename / Extract / Inline / Signature / Move / Imports / Generators"]
  Ops --> Plan["PatchSet -> RefactorPlan"]
```

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_odin_refactor_engine --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_odin_refactor_engine$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_odin_refactor_engine --print-errorlogs`
