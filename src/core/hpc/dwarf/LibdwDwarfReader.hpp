/**
 * @file LibdwDwarfReader.hpp
 * @brief Optional RAII elfutils libdw in-process DWARF 4/5 reader for `.debug_line`, inline chains, and `.debug_info`.
 */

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

/** @brief Single DWARF `.debug_line` mapping entry between a source file/line and a machine address. */
struct DwarfLineEntry {
    QString filePath;
    int line = -1;
    int column = 0;
    uint64_t address = 0;
};

/** @brief One frame in an unwound DWARF inline call-site chain (`DW_TAG_inlined_subroutine` / `DW_TAG_subprogram`). */
struct DwarfInlineFrame {
    QString functionName;
    QString callFile;
    int callLine = -1;
    uint64_t lowPc = 0;
    uint64_t highPc = 0;
    bool isInlined = false;
};

/** @brief Raw struct/class/union layout metadata extracted directly from DWARF `.debug_info`. */
struct DwarfStructRawLayout {
    QString structName;
    size_t totalSize = 0;
    size_t alignment = 1;
    bool isUnion = false;
    std::vector<StructFieldLayout> fields;
    QString errorMessage;

    bool isValid() const noexcept { return totalSize > 0 && !fields.empty() && errorMessage.isEmpty(); }
};

/**
 * @class LibdwDwarfReader
 * @brief RAII wrapper around `elfutils` `libdwfl`/`libdw` handles for fast in-process DWARF 4/5 queries.
 *
 * When built with `GRIDLOCK_HAS_LIBDW == 0`, all methods remain link-safe and report
 * `isAvailable() == false` so callers degrade cleanly to `objdump` / GDB `ptype /o`.
 */
class LibdwDwarfReader {
public:
    explicit LibdwDwarfReader(const QString& binaryPath = QString());
    ~LibdwDwarfReader();

    LibdwDwarfReader(const LibdwDwarfReader&) = delete;
    LibdwDwarfReader& operator=(const LibdwDwarfReader&) = delete;
    LibdwDwarfReader(LibdwDwarfReader&& other) noexcept;
    LibdwDwarfReader& operator=(LibdwDwarfReader&& other) noexcept;

    /** @brief Returns true when GridLock was compiled with `elfutils` `libdw` enabled. */
    static bool isAvailable() noexcept;

    /** @brief Opens an ELF binary offline via `dwfl_report_offline` and attaches its DWARF descriptor. */
    bool open(const QString& binaryPath);

    /** @brief Releases all `Dwfl*` handles deterministically. */
    void close() noexcept;

    /** @brief Returns true if the binary was opened and contains readable DWARF debug info. */
    bool isValid() const noexcept { return m_valid; }

    /** @brief Returns the path of the opened ELF binary. */
    QString binaryPath() const { return m_binaryPath; }

    /** @brief Resolves a virtual address to its DWARF `.debug_line` source file and 1-based line. */
    DwarfLineEntry addressToLine(uint64_t address) const;

    /** @brief Resolves a source file path/basename and 1-based line number to its first instruction address. */
    uint64_t lineToAddress(const QString& filePath, int lineOneBased) const;

    /** @brief Scans all CU `.debug_line` tables in-process and returns all mapped entries. */
    QVector<DwarfLineEntry> collectAllLineEntries() const;

    /** @brief Unwinds innermost-to-outermost `DW_TAG_inlined_subroutine` / `DW_TAG_subprogram` chain at @p address. */
    QVector<DwarfInlineFrame> inlineChainAtAddress(uint64_t address) const;

    /** @brief Extracts struct/class/union members, bitfields, inheritance, and vptr slots from `.debug_info`. */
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
