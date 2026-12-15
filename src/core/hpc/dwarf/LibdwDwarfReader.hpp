/// @file LibdwDwarfReader.hpp
/// @brief Optional RAII `elfutils` `libdw` in-process DWARF 4/5 reader for `.debug_line`, inline call-site chains, and `.debug_info` struct layouts.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <QString>
#include <QVector>

#include "DwarfStructLayoutAnalyzer.hpp"

#ifndef GRIDLOCK_HAS_LIBDW
#define GRIDLOCK_HAS_LIBDW 0
#endif

namespace gridlock::core::hpc {

/// @brief Single DWARF `.debug_line` mapping between a source location and a virtual machine instruction address.
struct DwarfLineEntry {
    /// @brief Resolved source file path from the CU line table.
    QString filePath;
    /// @brief 1-based source line number (`-1` when unmapped).
    int line = -1;
    /// @brief 1-based source column number (`0` when absent).
    int column = 0;
    /// @brief Virtual instruction address after subtracting module bias.
    uint64_t address = 0;
};

/// @brief Single frame in an unwound DWARF inline call-site chain (`DW_TAG_inlined_subroutine` / `DW_TAG_subprogram`).
struct DwarfInlineFrame {
    /// @brief Demangled or raw function name resolved via `DW_AT_abstract_origin` or `DW_AT_specification`.
    QString functionName;
    /// @brief Caller source file (`DW_AT_call_file`).
    QString callFile;
    /// @brief Inclusive low PC of the subprogram or inlined range.
    uint64_t lowPc = 0;
    /// @brief Exclusive high PC of the subprogram or inlined range.
    uint64_t highPc = 0;
    /// @brief 1-based caller line (`DW_AT_call_line`, `-1` if unavailable).
    int callLine = -1;
    /// @brief True for `DW_TAG_inlined_subroutine`; false for the enclosing concrete `DW_TAG_subprogram`.
    bool isInlined = false;
};

/// @brief Raw struct, class, or union layout metadata extracted directly from DWARF `.debug_info` DIE trees.
struct DwarfStructRawLayout {
    /// @brief Qualified struct, class, or union name.
    QString structName;
    /// @brief Declared `DW_AT_byte_size` in bytes.
    size_t totalSize = 0;
    /// @brief Declared or inferred natural alignment in bytes.
    size_t alignment = 1;
    /// @brief True for `DW_TAG_union_type`.
    bool isUnion = false;
    /// @brief Extracted members, bitfields, flattened base-class fields, and vptr slots.
    std::vector<StructFieldLayout> fields;
    /// @brief Diagnostic message populated when the type is missing, forward-declared only, or the binary is stripped.
    QString errorMessage;

    /// @brief Returns true when `totalSize > 0`, `fields` is non-empty, and `errorMessage` is empty.
    bool isValid() const noexcept { return totalSize > 0 && !fields.empty() && errorMessage.isEmpty(); }
};

/// @brief Move-only RAII wrapper around `elfutils` `libdwfl`/`libdw` handles for fast in-process DWARF 4/5 queries.
/// @par Complexity & Safety
/// DIE traversal in `inspectStructLayout()` bounds recursive typedef, pointer, and inheritance
/// resolution depth to prevent infinite loops on malformed or cyclic DWARF type graphs, and
/// degrades gracefully on stripped or partial debug sections (`isValid() == false`). When built with
/// `GRIDLOCK_HAS_LIBDW == 0`, all methods remain link-safe and report `isAvailable() == false` so
/// callers fall back to `objdump` or GDB `ptype /o`.
class LibdwDwarfReader {
public:
    /// @brief Constructs a reader, immediately opening `binaryPath` when non-empty.
    /// @param binaryPath Optional ELF binary path to open immediately.
    explicit LibdwDwarfReader(const QString& binaryPath = QString());

    /// @brief Releases all `Dwfl*` handles via `close()`.
    ~LibdwDwarfReader();

    LibdwDwarfReader(const LibdwDwarfReader&) = delete;
    LibdwDwarfReader& operator=(const LibdwDwarfReader&) = delete;

    /// @brief Transfers ownership of underlying `libdwfl` handles from `other`.
    LibdwDwarfReader(LibdwDwarfReader&& other) noexcept;

    /// @brief Transfers ownership from `other`, closing any previously open handle.
    LibdwDwarfReader& operator=(LibdwDwarfReader&& other) noexcept;

    /// @brief Returns true when GridLock was compiled with `elfutils` `libdw` support.
    static bool isAvailable() noexcept;

    /// @brief Opens ELF `binaryPath` offline via `dwfl_report_offline()` and attaches its `Dwarf*` descriptor.
    /// @param binaryPath Filesystem path to the ELF binary.
    /// @returns False if stripped, unreadable, or `libdw` is unavailable.
    bool open(const QString& binaryPath);

    /// @brief Deterministically releases all `Dwfl*` resources and resets state.
    void close() noexcept;

    /// @brief Returns true when `binaryPath` is open and exposes readable DWARF sections.
    bool isValid() const noexcept { return m_valid; }

    /// @brief Returns the filesystem path of the opened ELF binary.
    QString binaryPath() const { return m_binaryPath; }

    /// @brief Resolves virtual `address` to its `.debug_line` source file and 1-based line.
    DwarfLineEntry addressToLine(uint64_t address) const;

    /// @brief Resolves `filePath` (full path or basename) and 1-based `lineOneBased` to its first instruction address, or `0` if unmapped.
    uint64_t lineToAddress(const QString& filePath, int lineOneBased) const;

    /// @brief Scans all compilation-unit `.debug_line` tables in-process and returns all mapped entries.
    QVector<DwarfLineEntry> collectAllLineEntries() const;

    /// @brief Unwinds innermost-to-outermost `DW_TAG_inlined_subroutine` / `DW_TAG_subprogram` frames covering `address`.
    QVector<DwarfInlineFrame> inlineChainAtAddress(uint64_t address) const;

    /// @brief Extracts struct, class, or union members, bitfields, inherited base subobjects, and `_vptr$` slots for `typeName` from `.debug_info`.
    DwarfStructRawLayout inspectStructLayout(const QString& typeName) const;

private:
    QString m_binaryPath;
    void* m_dwfl = nullptr;
    void* m_module = nullptr;
    void* m_dwarf = nullptr;
    uint64_t m_bias = 0;
    bool m_valid = false;
};

}  // namespace gridlock::core::hpc
