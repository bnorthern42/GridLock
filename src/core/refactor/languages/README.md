# Built-In Language Refactor Providers & Shared Actions (`src/core/refactor/languages/`)

Composition-based `ILanguageRefactorProvider` implementations for C, C++, Fortran, and Assembly, reusable `IRefactorAction` building blocks shared by all built-in language packs, and the `registerBuiltinRefactorProviders()` composition root.

## Contents

- `BuiltinRefactorProviders.hpp`, `BuiltinRefactorProviders.cpp`:
  - `registerBuiltinRefactorProviders()` registering all built-in providers (`c`, `cpp`, `fortran`, `asm`, `odin`, `rust`, `zig`, `shell`, `makefile`) into a `RefactorRegistry`.
- `LineCommentAction.hpp`, `LineCommentAction.cpp`:
  - Reusable pure UTF-8 byte-offset line-comment toggling action (`LineCommentAction`) parameterized by explicit comment prefix.
- `BlockCommentAction.hpp`, `BlockCommentAction.cpp`:
  - Reusable byte-offset block-comment wrapping and unwrapping action (`BlockCommentAction`).
- `ScopedRefactorAction.hpp`, `ScopedRefactorAction.cpp`:
  - Shared `IRefactorAction` adapter centralizing read-only checks, selection validation, and uniform error mapping across language providers.
- `CRefactorProvider.hpp`, `CRefactorProvider.cpp`:
  - C provider (`c`, `.c`/`.h`) composing `LineCommentAction("//")`, `BlockCommentAction`, and C Extract Function / Header-Source Move actions.
- `CppRefactorProvider.hpp`, `CppRefactorProvider.cpp`, `CppGeneratorActions.hpp`, `CppGeneratorActions.cpp`:
  - C++ provider (`cpp`, `.cpp`/`.cc`/`.cxx`/`.hpp`/`.hh`/`.hxx`) composing `LineCommentAction("//")`, `BlockCommentAction`, and pure `IRefactorAction` wrappers (`CppGeneratorActions`) for Extract Function/Method, Constructor, Rule of 5 Special Members, Comparison Operators, and Header-Source Move.
- `FortranRefactorProvider.hpp`, `FortranRefactorProvider.cpp`:
  - Fortran provider (`fortran`, `.f90`/`.f95`/`.f03`/`.f08`/`.F90`/`.f`/`.for`) composing `LineCommentAction("!")` for free-form source and preserving column-1 comment rules without shifting columns 2-72 for fixed-form source.
- `AsmRefactorProvider.hpp`, `AsmRefactorProvider.cpp`, `AsmRefactorActions.hpp`, `AsmRefactorActions.cpp`:
  - Dialect-aware Assembly provider (`asm`, `.s`/`.S`/`.asm`/`.nasm`, `AsmDialect`) delegating to `IAsmDialectProfile` and `src/core/refactor/asm/` CFG/liveness actions plus Rename Label, Extract Equate, and GAS Block Comment actions (`AsmRefactorActions`).
- `ShellRefactorProvider.hpp`, `ShellRefactorProvider.cpp`:
  - Unix shell provider (`shell`, `.sh`/`.bash`/`.zsh`/`.ksh`/`.dash`/`.ash`/`.mksh`/`.ebuild`/`.install`/`.fish`/`.csh`/`.tcsh`) composing `LineCommentAction("#")` for `#` line-comment toggling.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_refactor_languages //:test_refactor_registry //:test_asm_refactor_gates --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_refactor_languages|test_refactor_registry|test_asm_refactor_gates)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_refactor_languages test_refactor_registry test_asm_refactor_gates --print-errorlogs`
