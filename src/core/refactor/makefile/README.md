# GNU Make / Makefile Refactoring Engine (`src/core/refactor/makefile/`)

Zero-regex structural AST refactoring suite for GNU Make / Makefile files (`Makefile`, `GNUmakefile`, `Makefile.am`, `Makefile.in`, `.mk`, `.mak`, `.make`) built on `src/core/refactor/ast/PatchSet` and `ScopedRefactorAction`.

## Contents

- `MakefileParser.hpp`, `MakefileParser.cpp`:
  - Structural parser (`parseMakefile`, `MakefileDocument`) extracting variable assignments, `define ... endef` macros, rule targets/prerequisites/recipes, `$(VAR)`/`${VAR}` references, `$(call ...)` invocations, conditionals (`ifeq`/`ifneq`/`ifdef`/`ifndef`), `.PHONY` lists, and `include` directives with exact byte spans.
- `MakefileRefactors.hpp`, `MakefileCoreRefactors.cpp`:
  - Core refactoring planners producing validated `ast::PatchSet` plans: `planMakefileRename` (variable, `define` macro, or rule target across `.PHONY` and prerequisites), `planMakefileExtractVariable`, `planMakefileExtractDefine` (`define` + `$(call ...)`), `planMakefileExtractTarget`, `planMakefileInlineVariable`, and `planMakefileInlineDefine`.
- `MakefileStructuralRefactors.cpp`:
  - Structural rewrite planners: `planMakefileConvertAssignmentFlavor` (`=` <-> `:=`), `planMakefileInvertConditional`, `planMakefileSyncPhony`, `planMakefileConvertToPatternRule` (`%.o: %.c` with `$@`/`$<`), and `planMakefileOrganize` (deduplicate and sort `.PHONY` and contiguous `include` blocks).
- `MakefileRefactorProvider.hpp`, `MakefileRefactorProvider.cpp`:
  - `MakefileRefactorProvider` (`ILanguageRefactorProvider`) composing `LineCommentAction("#")` and 11 `ScopedRefactorAction` wrappers into GridLock's grouped `Refactor` menu.

## Verification

Run the headless test suite using any supported build system:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_makefile_refactor_engine --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^test_makefile_refactor_engine$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_makefile_refactor_engine --print-errorlogs`
