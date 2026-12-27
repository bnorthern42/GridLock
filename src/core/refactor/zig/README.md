# AST-Backed Zig Refactoring Engine (`src/core/refactor/zig/`)

Full offline-capable AST refactoring suite for Zig (`.zig`) built on `src/core/refactor/ast/`, filling code-manipulation gaps beyond `zls` (extractions, inlining, Change Signature, container method moves, and struct/switch generators).

## Contents

- `ZigRefactorProvider.hpp`, `ZigRefactorProvider.cpp`:
  - `ZigRefactorProvider` (`ILanguageRefactorProvider`) composing `LineCommentAction("//")` and `ScopedRefactorAction` wrappers with `canonicalActionIntent()` mapping for `zls` synergy.
- `ZigParser.hpp`, `ZigParserInternal.hpp`, `ZigParser.cpp`, `ZigParserBodies.cpp`:
  - Zero-regex structural Zig parser (`ZigParserImpl` using `TokenCursorMixin`) populating `ast::AstArena` and `ast::ScopeGraph` (`ZigImportInfo`, `ZigParamInfo`, payload captures, labeled blocks).
- `ZigCoreRefactors.hpp`, `ZigCoreRefactorsInternal.hpp`, `ZigRenameAndVarRefactors.cpp`, `ZigExtractAndInlineRefactors.cpp`:
  - Rename (locals, payload captures, quoted `@"..."` identifiers, block labels, `ZigSiblingFile` cross-file), Extract/Inline Variable, and Extract/Inline Function/Method (`*T` mutated params, `self`, `!T`/`?T`).
- `ZigStructuralRefactors.hpp`, `ZigSignatureAndMove.cpp`, `ZigImportsAndControlFlow.cpp`, `ZigIdiomsAndGenerators.cpp`:
  - Change Signature (`ZigParamSpec`, `ZigSignatureChange`), Move Declaration, Free `fn` <-> Container Method conversion, `@import` organizer/pruner, `const` <-> `var` toggle, and missing struct-field / enum-switch prong generators.

## Architecture

Arrows below show parsing and refactor planning flow inside the Zig refactoring pack.

```mermaid
flowchart LR
  Prov["ZigRefactorProvider (ScopedRefactorAction)"] --> Parser["ZigParser & ZigParserBodies"]
  Parser --> Core["src/core/refactor/ast/ (AstArena + ScopeGraph)"]
  Core --> Ops["Rename / Extract / Inline / Signature / Move / Imports / Generators"]
  Ops --> Plan["PatchSet -> RefactorPlan"]
```

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_zig_refactor_engine --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_zig_refactor_engine$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_zig_refactor_engine --print-errorlogs`
