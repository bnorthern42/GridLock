# Native ELF Binary Inspection (`src/core/binary/`)

Dependency-free ELF64 parsing, symbol/string extraction, binary patching, and DWARF-annotated disassembly helpers.

## Contents

- `ElfBinaryInspector.hpp`:
  - Public structs (`ElfSectionInfo`, `ElfSymbolInfo`, `ElfStringEntry`, `DisassemblyLine`, `BinaryAnalysisSummary`) and `ElfBinaryInspector` API.
- `ElfBinaryParser.cpp`:
  - Overflow-checked `<elf.h>` ELF64 header validation, `.shstrtab` sections, `.symtab`/`.dynsym` symbols, printable ASCII strings, virtual-address memory slicing, and byte patching.
- `ElfBinaryInspector.cpp`:
  - DWARF-annotated `objdump` symbol/range disassembly and deterministic x86_64 fallback decoding.

## Verification

- Run `QT_QPA_PLATFORM=offscreen meson test -C builddir stride_security_tests ui_tests --print-errorlogs`.
