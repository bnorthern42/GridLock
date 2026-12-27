# AST & CFG Liveness-Backed Assembly Refactoring Engine (`src/core/refactor/asm/`)

Conservative, polymorphic Assembly refactoring engine covering **NASM**, **GAS x86-64** (AT&T and `.intel_syntax noprefix`), **GAS AArch64**, and **GAS ARM32** with real basic-block CFG construction, register-alias equivalence classes, and condition-flag liveness verification.

## Contents

### Polymorphic Dialect Profiles & ISA/ABI Tables
- `AsmDialectProfile.hpp`, `AsmDialectProfile.cpp`:
  - Pure-virtual `IAsmDialectProfile` interface (`AsmLexerOptions`, singleton dispatch `IAsmDialectProfile::forDialect`) unifying comment prefixes, lexer syntax rules, register aliases, and ABI callee-saved sets.
- `AsmProfilesX86.cpp`, `AsmProfilesArm.cpp`:
  - Concrete `IAsmDialectProfile` implementations for x86-64 (`NasmX86Profile`, `GasX86Profile`) and ARM (`GasAArch64Profile`, `GasArm32Profile` via `GasArmProfileBase`).
- `AsmIsaTables.hpp`, `AsmIsaTables.cpp`:
  - Register alias equivalence classes (`RegWidth`, `RegBitSet`), implicit operand/flag side-effect tables, and public ISA/ABI facades delegating polymorphically to `IAsmDialectProfile`.

### Lexer, Typed IR & CFG Liveness
- `AsmTokens.hpp`, `AsmLexer.cpp`:
  - Dialect-aware trivia-preserving Assembly token and line structures (`AsmSyntaxMode`, `AsmTokenKind`).
- `AsmParser.hpp`, `AsmParserInternal.hpp`, `AsmParser.cpp`, `AsmParserOperands.cpp`:
  - Single-source typed Assembly IR (`AsmProgram`, `AsmLabelKind`, `AsmDirectiveKind`), structured operand parsing, AT&T mnemonic suffix splitting, and data-directive handling.
- `AsmCfgLiveness.hpp`, `AsmCfgLiveness.cpp`:
  - Basic-block CFG builder (`AsmBasicBlock`) and bounded backward iterative register-alias and condition-flag liveness analyzer.

### Conservative Refactoring Planners
- `AsmRefactorEngine.hpp`:
  - Public API and canonical action IDs consumed by `src/core/refactor/languages/AsmRefactorProvider.cpp`.
- `AsmRefactorRenameData.cpp`, `AsmRefactorDataAndMove.cpp`:
  - Symbol/label rename (Global, NASM `.local` + `parent.local`, `%macro`), data-width conversion, `.rodata` extraction, and header directive organization.
- `AsmRefactorControlAbi.cpp`, `AsmRefactorAbiAndMacros.cpp`:
  - CFG- and liveness-safe Extract/Inline Subroutine planners plus ABI callee-saved prologue/epilogue generation (SysV AMD64, AAPCS64, AAPCS32).
- `AsmRefactorSyntaxAndFormat.cpp`:
  - Bidirectional GAS x86-64 AT&T <-> `.intel_syntax noprefix` conversion and conservative column alignment/formatting.

## Architecture

Arrows below show dialect dispatch, typed IR parsing, CFG/liveness verification, and conservative plan synthesis.

```mermaid
flowchart LR
  Dial["IAsmDialectProfile (NASM / GAS x86-64 / AArch64 / ARM32)"] --> Lex["AsmLexer & AsmParser (AsmProgram)"]
  Dial --> ISA["AsmIsaTables (Register Aliases & Flags)"]
  Lex --> CFG["AsmCfgLiveness (Basic Blocks + Backward Liveness)"]
  ISA --> CFG
  CFG --> Planners["Rename / Control / ABI / Data / Syntax Planners"]
  Planners --> Plan["PatchSet -> RefactorPlan (With Safety Warnings)"]
```

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_asm_refactor_engine //:test_asm_refactor_gates --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_asm_refactor_engine|test_asm_refactor_gates)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_asm_refactor_engine test_asm_refactor_gates --print-errorlogs`
