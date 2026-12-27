# Shared Structural AST Refactoring Core (`src/core/refactor/ast/`)

Zero-regex, language-agnostic structural AST infrastructure shared by GridLock's Rust, Zig, Odin, and Assembly refactoring engines (working offline even when no LSP server is installed and `GRIDLOCK_HAS_TREESITTER=0`).

## Contents

- `SyntaxSpan.hpp`, `SyntaxSpan.cpp`:
  - Exact UTF-8 `SyntaxSpan` byte ranges, capability-descriptor-driven trivia-preserving lexer (`SyntaxLexProfile`), balanced delimiter matcher, and line-ending/indentation detection.
- `TokenCursor.hpp`:
  - Shared CRTP cursor mixin (`TokenCursorMixin`) eliminating duplicated token-stream navigation across language parsers.
- `AstArena.hpp`, `AstArena.cpp`:
  - Lightweight flat index-based `AstArena` (`AstNodeKind`, `AstNode` storing non-dangling `SyntaxSpan` slices) with explicit recursion-depth and node-count guards plus iterative tree walks.
- `ScopeGraph.hpp`, `ScopeGraph.cpp`:
  - Iterative lexical scope tree and symbol binding/reference resolver (`SymbolKind`) supporting lexical shadowing and safe capture/rename analysis.
- `InlineSafetyAnalyzer.hpp`, `InlineSafetyAnalyzer.cpp`:
  - Semantic safety analyzer (`InlineRiskKind`, `InlineAlphaRename`, `InlineSafetyRequest`) checking side effects, evaluation order, temporary bindings, and variable capture prior to inlining.
- `CodeFormatHelpers.hpp`, `CodeFormatHelpers.cpp`:
  - Non-colliding fresh identifier generator, precedence-aware expression parenthesizer (`ExprPrecedence`, `ParentSlot`), and block re-indenter.
- `AstTextUtils.hpp`, `AstTextUtils.cpp`:
  - Shared language-neutral text trimming, line-offset/indentation, token-span lookup, comma-splitting, and precedence utilities.
- `PatchSet.hpp`, `PatchSet.cpp`:
  - Structural `PatchSet` / `FileEdit` / `SpanEdit` / `ActionKind` builder unified directly onto `RefactorPlan` and `RefactorValidator` for UTF-8 boundary, overlap, and reverse-offset checks.

## Architecture

Arrows below show the structural analysis pipeline shared across language refactoring engines.

```mermaid
flowchart LR
  Source["UTF-8 Source Snapshot"] --> Lex["SyntaxSpan (Trivia-Preserving Lexer)"]
  Lex --> Cursor["TokenCursorMixin"]
  Cursor --> Arena["AstArena (Flat Indexed AST)"]
  Arena --> Scope["ScopeGraph (Bindings & Shadowing)"]
  Arena --> Inline["InlineSafetyAnalyzer"]
  Scope --> Helpers["AstTextUtils & CodeFormatHelpers"]
  Inline --> Patch["PatchSet -> RefactorPlan / RefactorValidator"]
  Helpers --> Patch
```

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_structural_ast_refactor_core --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_structural_ast_refactor_core$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_structural_ast_refactor_core --print-errorlogs`
