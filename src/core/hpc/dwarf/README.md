# `src/core/hpc/dwarf/`

Core DWARF struct layout, alignment padding, and 64-byte cache-line analysis utilities.

| File | Responsibility |
| :--- | :--- |
| `LibdwDwarfReader.{hpp,cpp}` | Optional RAII `elfutils` `libdw` (`GRIDLOCK_HAS_LIBDW=1/0`, `-Dlibdw=auto|enabled|disabled`) in-process DWARF 4/5 reader providing sub-millisecond `.debug_line` bidirectional lookup, `DW_TAG_inlined_subroutine` call-site chain unwinding, and `.debug_info` struct/class/union/bitfield/inheritance/vptr extraction. |
| `DwarfStructLayoutAnalyzer.{hpp,cpp}` | Computes struct `sizeof`, natural alignment, field/bitfield/`vptr` byte offsets, alignment padding holes (`/* XXX N-byte hole */`), wasted-byte percentage, 64-byte cache-line straddle and false-sharing risk flags, greedy packed reordering previews, direct binary inspection via `analyzeStructFromBinary()` (preferring `LibdwDwarfReader` with automatic GDB `ptype /o` fallback), and `(StructType*)0x...` typed memory cast decoding. |

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `bazel build //...` (compile check; `libdw_dwarf_tests` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^libdw_dwarf_tests$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir libdw_dwarf_tests --print-errorlogs`
