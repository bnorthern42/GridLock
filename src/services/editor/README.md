# Editor Services (`src/services/editor/`)

Background and registry-driven services supporting asynchronous syntax highlighting, AST outline/fold extraction, code formatting, header/source switching, zero-copy file mapping, and inline MPI rank lenses.

## Contents

- `TreeSitterService.hpp`, `TreeSitterService.cpp`:
  - Asynchronous background syntax highlighting worker (`EditorLanguage`, `TreeSitterService`) consuming immutable `PieceTable::Snapshot` views, supporting optional `GRIDLOCK_HAS_TREESITTER=1` runtime grammars with automatic cluster-safe lexical fallback and per-language `[treesitter]` config toggles.
- `TreeSitterLexer.hpp`, `TreeSitterLexer.cpp`, `LexerLanguageRegistry.cpp`, `CudaHipSyntaxOverlay.hpp`, `CudaHipSyntaxOverlay.cpp`, `TreeSitterNasmLexer.cpp`, `TreeSitterShellLexer.cpp`, `TreeSitterMakefileLexer.cpp`, `TreeSitterOrgLexer.cpp`:
  - Thread-safe declarative lexer-language registry (`LexerLanguageSpec`, `LexerLanguageRegistry`, `LexerLineState`) with shebang detection and built-in lexical highlighters for C/C++, CUDA/HIP overlays (`CudaHipSyntaxOverlay.cpp`), Fortran, Rust, Zig, Odin, Assembly, NASM (`.nasm` in `TreeSitterNasmLexer.cpp`), 3-dialect Unix shell scripts (`sh`/`bash`/`zsh`/`ksh`/`dash`, `fish`, `csh`/`tcsh` in `TreeSitterShellLexer.cpp`), Makefiles / GNU Make (`TreeSitterMakefileLexer.cpp`), Org-mode with embedded `#+begin_src <lang>` injection (`TreeSitterOrgLexer.cpp`), Lua, Python, Markdown, JSON, TOML, YAML, and build files.
- `LanguageAstOutlineProvider.hpp`, `LanguageAstOutlineProviders.cpp`, `MakefileAstOutlineProvider.cpp`, `OrgAstOutlineProvider.cpp`:
  - Polymorphic `ILanguageAstOutlineProvider` interface and built-in adapters bridging C/C++/Fortran, Rust, Zig, Odin, Assembly, Makefile, Org-mode (`OrgAstOutlineProvider.cpp`), and ABI v2.2 plugin outline/fold providers into `TreeSitterService` (`extractSymbols`, `ancestorsAtByteOffset`, `extractScopes`, `extractFoldSpans`).
- `CodeFormatterService.hpp`, `CodeFormatterService.cpp`:
  - Registry-driven, trust-gated synchronous/asynchronous code formatter (`ICodeFormatter`, `FormatOptions`, `FormatterLanguage`, `FormatterInputMode`) covering built-in formatters (`clang-format`, `fprettify`, `rustfmt`, `zig fmt`, `odinfmt`) plus ABI v2.2 `PluginFormatterStore` formatters via `IProcessRunner`.
- `HeaderSourceSwitcher.hpp`, `HeaderSourceSwitcher.cpp`:
  - Fast C/C++ companion header/source resolver combining `clangd` `textDocument/switchSourceHeader` with workspace filesystem heuristics.
- `InlineRankLensService.hpp`, `InlineRankLensService.cpp`:
  - Formats live multi-rank variable summaries (`RankVarSample`) and attaches them as `AnchorStore` virtual-text annotations on stopped source lines.
- `MappedFileLoader.hpp`, `MappedFileLoader.cpp`:
  - Zero-copy POSIX `::mmap` / `QFile::map` file loader returning a `PieceTable::MappedBuffer` with safe `QByteArray` fallback for empty or non-mappable files.

## Architecture

Arrows below show how editor services consume immutable snapshots and plug into language, outline, and formatter registries.

```mermaid
flowchart LR
  Snap["PieceTable::Snapshot"] --> TSS["TreeSitterService"]
  TSS --> LLR["LexerLanguageRegistry & TreeSitterLexer"]
  TSS --> OLP["ILanguageAstOutlineProvider (C++/Rust/Zig/Odin/ASM/Plugins)"]
  MFL["MappedFileLoader"] --> Snap
  CFS["CodeFormatterService"] --> PR["IProcessRunner & PluginFormatterStore"]
  IRLS["InlineRankLensService"] --> Anchor["AnchorStore Virtual Text"]
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_editor_services_suite //:test_code_formatter //:test_lexer_registry_and_open_closed //:test_org_mode_core --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_editor_services_suite|test_code_formatter|test_lexer_registry_and_open_closed|test_org_mode_core)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_editor_services_suite test_code_formatter test_lexer_registry_and_open_closed test_org_mode_core --print-errorlogs`
