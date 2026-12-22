# `src/core/refactor/languages`

Lightweight composition-based refactoring providers for GridLock's built-in HPC languages.

## Key Files

- `LineCommentAction.{hpp,cpp}`: Shared pure UTF-8 byte-offset line-comment toggling action parameterized by an explicit comment prefix string.
- `CRefactorProvider.{hpp,cpp}`: C provider (`c`, `.c`/`.h`) composing `LineCommentAction("//")`.
- `CppRefactorProvider.{hpp,cpp}`: C++ provider (`cpp`, `.cpp`/`.cc`/`.cxx`/`.hpp`/`.hh`/`.hxx`) composing `LineCommentAction("//")` independently without inheriting from `CRefactorProvider`.
- `FortranRefactorProvider.{hpp,cpp}`: Fortran provider (`fortran`, `.f90`/`.f95`/`.f03`/`.f08`/`.F90`/`.f`/`.for`) composing `LineCommentAction("!")` for free-form source and preserving column-1 comment rules without shifting columns 2-72 for fixed-form source.
- `AsmRefactorProvider.{hpp,cpp}`: Dialect-aware Assembly provider (`asm`, `.s`/`.S`/`.asm`/`.nasm`) mapping explicit dialect/target-triple combinations (`x86`/`x86_64` GAS `#`, NASM/MASM `;`, `ARM32` GAS `@`, `AArch64` GAS `//`) and reporting `AvailabilityState::Ambiguous` when the dialect is unknown.
- `BuiltinRefactorProviders.{hpp,cpp}`: Registers the four built-in providers (`c`, `cpp`, `fortran`, `asm`) into a `RefactorRegistry`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_refactor_languages //:test_refactor_registry --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_refactor_languages|test_refactor_registry)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_refactor_languages test_refactor_registry --print-errorlogs`
