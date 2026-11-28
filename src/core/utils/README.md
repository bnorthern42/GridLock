# Core Utilities (`src/core/utils/`)

Standalone infrastructure utilities for CLI argument parsing, Search Everywhere fuzzy ranking, native ELF64 binary inspection, and virtual-buffer `clangd` expression autocomplete.

## Contents

- `CliParser.hpp` (`114` lines), `CliParser.cpp`:
  - Defines `CliOptions` and `CliParser`, wrapping `QCommandLineParser` for `--test-mode`, `--tutorial-mode`, `--verbose`, `--headless`, and `--snapshot <file>`.
  - Exposes `shouldEnableOffscreenPlatform()` prior to `QApplication` initialization (`tests/core/test_cliparser.cpp`).
- `SearchEverywhereEngine.hpp` (`125` lines), `SearchEverywhereEngine.cpp`:
  - Defines `SearchScope`, `IndexedSymbol`, `TextSearchHit`, and `IndexedFile`.
  - Implements deterministic CamelCase, `snake_case`, and path-segment fuzzy scoring.
  - Caches workspace file/symbol indices, performs fast capped text grep, and extracts context-window source snippets.
- `ElfBinaryInspector.hpp` (`267` lines), `ElfBinaryParser.cpp` (`494` lines), `ElfBinaryInspector.cpp` (`455` lines):
  - Overflow-checked `<elf.h>` ELF64 header validation, `.shstrtab` section metadata, `.symtab`/`.dynsym` symbol tables, printable ASCII strings, virtual-address memory slicing, and binary patching (`ElfBinaryParser.cpp`).
  - DWARF-annotated `objdump` symbol/range disassembly, deterministic x86_64 fallback decoding, and `/proc/<pid>/smaps` + `/proc/meminfo` + `/proc/stat` `ProcessMemoryTelemetry` parsing (`ElfBinaryInspector.cpp`).
- `ClangdLspClient.hpp`, `ClangdLspClient.cpp`, `ClangdLspNavigation.cpp`, `ClangdLspScopeAnalyzer.hpp`, `ClangdLspTextHelpers.hpp`, `JsonRpcFramer.hpp`:
  - Single canonical `clangd` LSP client for GridLock using shared bounded `Content-Length` JSON-RPC framing (`JsonRpcFramer`), `compile_commands.json` auto-discovery and explicit override, `didOpen`/`didChange`/`didClose` document synchronization, async hover, diagnostics, virtual-buffer completion, go-to-definition, references, and cross-file `WorkspaceEdit` rename.

## Expected Behavior & Invariants

- **Bounded Indexing & ELF Bounds Validation**:
  - `SearchEverywhereEngine` enforces file count, binary exclusion, and result caps to keep Search Everywhere interactive.
  - `ElfBinaryInspector` bounds-checks section headers, symbol tables, and string offsets before reading binary buffers (`tests/core/test_stride_security.cpp`).
- **Graceful `clangd` Fallback**:
  - When `clangd` is absent or slow, `ClangdLspClient` falls back reliably to deterministic local C++ struct/STL scope analysis.
- **Translation Unit Line Budget**:
  - Keep all `src/core/utils/` C++ source and header files strictly under `800` lines (`agent.md`).
- **Verification**:
  - Run `meson test -C builddir cliparser_tests stride_security_tests lsp_tests ui_tests --print-errorlogs`.

## Maintainer & Agent Notes

- Keep `CliParser` completely free of `QtWidgets` so `src/main.cpp` resolves headless QPA flags before instantiating `QApplication`.
- Keep all Search Everywhere fuzzy scoring, workspace file walking, and grep caps inside `SearchEverywhereEngine` rather than inside `CommandPaletteDialog.cpp`.
- Route all LSP transport framing through `JsonRpcFramer` (`src/core/utils/JsonRpcFramer.hpp`) and all `clangd` lifecycle management through `ClangdLspClient` (`src/core/utils/ClangdLspClient.hpp`).
- Keep `ElfBinaryParser.cpp` and `ElfBinaryInspector.cpp` dependency-free (`<elf.h>` + QtCore) and `< 500` lines each; note `tests/core/test_stride_security.cpp` includes `ElfBinaryInspector.cpp` directly and links `ElfBinaryParser.cpp` via `stride_security_test_src` in `meson.build`.
- Update this `README.md` and `meson.build` whenever splitting utility units.
