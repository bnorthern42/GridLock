# `src/core/hpc/dwarf/`

Core DWARF struct layout, alignment padding, and 64-byte cache-line analysis utilities.

| File | Responsibility |
| :--- | :--- |
| `DwarfStructLayoutAnalyzer.{hpp,cpp}` | Computes struct `sizeof`, natural alignment, field/bitfield/`vptr` byte offsets, alignment padding holes (`/* XXX N-byte hole */`), wasted-byte percentage, 64-byte cache-line straddle and false-sharing risk flags, greedy packed reordering previews, GDB `ptype /o` parsing, and `(StructType*)0x...` typed memory cast decoding. |
