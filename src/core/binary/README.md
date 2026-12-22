# Native ELF Binary Inspection (`src/core/binary/`)

Dependency-free ELF64 parsing, symbol/string extraction, binary patching, and DWARF-annotated disassembly helpers.

## Contents

- `CapstoneDecoder.hpp`, `CapstoneDecoder.cpp`:
  - Optional RAII Capstone (`GRIDLOCK_HAS_CAPSTONE=1/0`, `-Dcapstone=auto|enabled|disabled`) multi-architecture (`x86_64` and `aarch64`) machine-code decoder producing `DecodedInstruction` structs with exact branch/call/return classifications, direct target addresses, and normalized explicit/implicit register read/write sets (`regsRead`, `regsWritten`).
- `ElfBinaryInspector.hpp`:
  - Public structs (`ElfSectionInfo`, `ElfSymbolInfo`, `ElfStringInfo`, `DwarfSourceLocation`, `ProcessMemoryTelemetry`) and `ElfBinaryInspector` API including `elfMachine()`, `setUseCapstone()`, `decodeRange()`, and `lastDecodedInstructions()`.
- `ElfBinaryParser.cpp`:
  - Overflow-checked `<elf.h>` ELF64 header validation (including `e_machine`), `.shstrtab` sections, `.symtab`/`.dynsym` symbols, printable ASCII strings, virtual-address memory slicing, and byte patching.
- `ElfBinaryInspector.cpp`:
  - DWARF-annotated symbol/range disassembly preferring `CapstoneDecoder` on `EM_X86_64` / `EM_AARCH64` when enabled and falling back seamlessly to `objdump` and deterministic x86_64 byte decoding.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:pointer_graph_and_decompiler_tests //:mem_reg_watch_hardening_tests --test_output=errors` (`capstone_decoder_tests` and `test_elf_assembly_variables` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(capstone_decoder_tests|test_elf_assembly_variables|pointer_graph_and_decompiler_tests|mem_reg_watch_hardening_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir capstone_decoder_tests test_elf_assembly_variables pointer_graph_and_decompiler_tests mem_reg_watch_hardening_tests --print-errorlogs`
