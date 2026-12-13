/**
 * @file ElfBinaryInspector.hpp
 * @brief Native 64-bit ELF binary parsing, symbol discovery, and memory inspection.
 *
 * Implements ElfBinaryInspector, providing zero-dependency ELF64 binary parsing
 * using native <elf.h> structures. Extracts section headers (.plt, .text, .rodata,
 * .data, .bss), symbol tables (.symtab, .dynsym), printable ASCII strings,
 * virtual-address memory mappings, and disassembled instruction ranges.
 */

#pragma once

#include <elf.h>
#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>

#include "CapstoneDecoder.hpp"
#include "../hpc/dwarf/LibdwDwarfReader.hpp"

namespace gridlock {
namespace core {

/**
 * @struct ElfSectionInfo
 * @brief Metadata describing an ELF64 section header.
 */
struct ElfSectionInfo {
    QString name;          ///< Section name (e.g., .text, .rodata, .data).
    uint64_t address = 0;  ///< Virtual memory address in process space.
    uint64_t offset = 0;   ///< File byte offset from binary header.
    uint64_t size = 0;     ///< Size of section in bytes.
    bool isNobits = false; ///< True if SHT_NOBITS (occupies no disk space, e.g. .bss).
};

/**
 * @struct ElfSymbolInfo
 * @brief Representation of an ELF symbol table entry.
 */
struct ElfSymbolInfo {
    QString name;            ///< Symbol name (demangled or raw).
    uint64_t address = 0;    ///< Virtual memory address.
    uint64_t size = 0;       ///< Symbol size in bytes.
    bool isFunction = false; ///< True if STT_FUNC; false if STT_OBJECT or other.
    QString sectionName;     ///< Owning ELF section name (e.g., .data, .bss, .rodata, .text).
    uint8_t elfType = 0;     ///< Raw ELF symbol type (STT_FUNC, STT_OBJECT, STT_NOTYPE, ...).
    uint8_t elfBind = 0;     ///< Raw ELF symbol binding (STB_LOCAL, STB_GLOBAL, STB_WEAK).
};

/**
 * @struct ElfStringInfo
 * @brief Printable ASCII/UTF-8 string extracted from binary data sections.
 */
struct ElfStringInfo {
    uint64_t address = 0;    ///< Virtual memory address of first character.
    QString section;         ///< Containing section name (.rodata, .dynstr, etc.).
    QString value;           ///< Printable string payload.
};

/**
 * @struct DwarfSourceLocation
 * @brief Resolved DWARF source file path and 1-based line number for a machine address.
 */
struct DwarfSourceLocation {
    QString filePath; ///< Resolved source file path or basename.
    int line = -1;    ///< 1-based source line number (`-1` when unmapped).

    /** @brief Returns true when both a source file and a positive 1-based line are present. */
    bool isValid() const noexcept { return !filePath.isEmpty() && line > 0; }
};

/**
 * @struct ProcessMemoryTelemetry
 * @brief Per-rank process stack/heap footprint and system-wide RAM/CPU utilization telemetry.
 */
struct ProcessMemoryTelemetry {
    quint64 stackKb = 0;          ///< Mapped stack virtual size in KiB.
    quint64 stackRssKb = 0;       ///< Resident stack memory in KiB.
    quint64 heapKb = 0;           ///< Mapped heap/data virtual size in KiB.
    quint64 heapRssKb = 0;        ///< Resident heap memory in KiB.
    quint64 activeStackBytes = 0; ///< Active stack depth (stackTopAddr - currentRsp) in bytes.
    quint64 sysMemUsedKb = 0;     ///< System-wide used physical RAM in KiB.
    quint64 sysMemTotalKb = 0;    ///< System-wide total physical RAM in KiB.
    double sysCpuPercent = 0.0;   ///< System-wide aggregate CPU utilization percentage (0.0..100.0).
};

/**
 * @class ElfBinaryInspector
 * @brief Native 64-bit ELF executable and shared library binary inspector.
 *
 * Parses 64-bit ELF files directly from disk or memory buffers without
 * external tool dependencies, providing section enumeration, symbol discovery,
 * string extraction, virtual memory reads, and bounded disassembly ranges.
 */
class ElfBinaryInspector {
public:
    /** @brief Constructs an uninitialized inspector. */
    ElfBinaryInspector() = default;

    /**
     * @brief Constructs an inspector and immediately attempts to parse filePath.
     * @param filePath Path to binary on disk.
     */
    explicit ElfBinaryInspector(const QString& filePath);

    /**
     * @brief Loads and parses a 64-bit ELF executable or shared library from disk.
     * @param filePath Absolute or relative path to ELF binary.
     * @return True if file is valid 64-bit ELF and successfully parsed; false otherwise.
     */
    bool loadFile(const QString& filePath);

    /**
     * @brief Loads and parses a 64-bit ELF from raw in-memory byte buffer.
     * @param data Raw binary data buffer.
     * @param sourcePath Optional label or origin path for error reporting.
     * @return True if valid ELF64.
     */
    bool loadFromData(const QByteArray& data, const QString& sourcePath = QString());

    /** @brief Returns true if an ELF64 binary was successfully loaded and parsed. */
    bool isValid() const { return m_valid; }

    /** @brief Returns virtual address of the program entry point (e_entry). */
    uint64_t entryPoint() const { return m_entryPoint; }

    /** @brief Returns ELF e_machine architecture code (e.g., EM_X86_64, EM_AARCH64). */
    uint16_t elfMachine() const noexcept { return m_elfMachine; }

    /** @brief Enables or bypasses optional Capstone disassembly (falls back to objdump when false). */
    void setUseCapstone(bool enabled);

    /** @brief Returns true if Capstone decoding is enabled for this inspector instance. */
    bool useCapstone() const noexcept { return m_useCapstone; }

    /** @brief Enables or bypasses optional libdw in-process DWARF loading (falls back to objdump when false). */
    void setUseLibdw(bool enabled);

    /** @brief Returns true if libdw DWARF reading is enabled for this inspector instance. */
    bool useLibdw() const noexcept { return m_useLibdw; }

    /** @brief Unwinds DWARF inline call-site frames at @p address via libdw when available. */
    QVector<hpc::DwarfInlineFrame> inlineChainAtAddress(uint64_t address) const;

    /** @brief Decodes raw instructions in virtual address range using Capstone when available. */
    QVector<DecodedInstruction> decodeRange(uint64_t startAddr, uint64_t size) const;

    /** @brief Returns structured Capstone instructions from the most recent disassembleRange() call. */
    const QVector<DecodedInstruction>& lastDecodedInstructions() const noexcept { return m_cachedDecodedInstructions; }

    /** @brief Returns disk path of the inspected binary. */
    QString filePath() const { return m_filePath; }

    /** @brief Returns filesystem modification timestamp (ms since epoch) captured on loadFile(), or 0 if in-memory. */
    qint64 binaryMtimeMs() const noexcept { return m_binaryMtimeMs; }

    /** @brief Returns parsed section headers. */
    const QList<ElfSectionInfo>& sections() const { return m_sections; }

    /** @brief Returns extracted function and object symbols. */
    const QList<ElfSymbolInfo>& symbols() const { return m_symbols; }

    /**
     * @brief Returns non-compiler-internal `STT_OBJECT` and global `STT_NOTYPE` data symbols
     *        outside `.plt`/`.got`/`.init`/`.fini`, sorted by virtual address.
     */
    const QList<ElfSymbolInfo>& dataSymbols() const { return m_dataSymbols; }

    /**
     * @brief Resolves a virtual address to `symbol` or `symbol+0xoffset` using parsed ELF symbols.
     * @return Empty string if no symbol covers @p address.
     */
    QString symbolizeAddress(uint64_t address) const;

    /** @brief Returns extracted printable ASCII strings from data sections. */
    const QList<ElfStringInfo>& strings() const { return m_strings; }

    /**
     * @brief Reads bytes from the virtual address space mapped from the ELF sections.
     * @param vaddr Target virtual memory address.
     * @param length Number of bytes to read.
     * @return Byte array containing read data, or zero-filled for BSS regions.
     */
    QByteArray readVirtualMemory(uint64_t vaddr, size_t length) const;

    /**
     * @brief Writes bytes into the virtual memory image loaded in memory.
     * @param vaddr Target virtual memory address.
     * @param data Byte payload to write.
     * @return True if vaddr maps to a valid writable section and data was written; false otherwise.
     */
    bool writeVirtualMemory(uint64_t vaddr, const QByteArray& data);

    /**
     * @brief Saves the patched ELF binary image to disk with executable permissions.
     * @param outputPath Target file system path.
     * @return True if the binary was successfully written; false otherwise.
     */
    bool savePatchedBinary(const QString& outputPath) const;

    /** @brief Returns total count of bytes patched into the loaded binary. */
    int patchedByteCount() const { return m_patchedByteCount; }

    /**
     * @brief Disassembles an instruction range into formatted assembly lines.
     * @param startAddr Starting virtual memory address.
     * @param size Byte size of region to disassemble.
     * @param symbolName Optional enclosing function symbol name.
     * @return Formatted multiline disassembly text suitable for DisassemblyView.
     */
    QString disassembleRange(uint64_t startAddr, uint64_t size,
                             const QString& symbolName = QString(),
                             const QString& sourceFilterOverride = QString()) const;

    /**
     * @brief Sets an optional C/C++ source filename basename filter for DWARF line table extraction.
     * @param sourceFileName Basename or path of primary source file (e.g., "deadlock_ring.cpp").
     */
    void setSourceFileFilter(const QString& sourceFileName);

    /** @brief Returns the configured DWARF source filename filter. */
    QString sourceFileFilter() const { return m_sourceFileFilter; }

    /**
     * @brief Disassembles a named function symbol (e.g. "main") using objdump -d -l -C -M intel
     *        and populates DWARF source-line-to-address and address-to-line lookup maps.
     * @param symbolName Function symbol name (e.g., "main" or "sym.main").
     * @param sourceFilter Optional basename filter for DWARF file entries.
     * @param outLineToAddr Optional output map of 1-based source line -> first instruction address.
     * @param outAddrToLine Optional output map of instruction address -> 1-based source line.
     * @return Formatted multiline disassembly text suitable for DisassemblyView.
     */
    QString disassembleSymbol(const QString& symbolName,
                              const QString& sourceFilter = QString(),
                              std::map<int, uint64_t>* outLineToAddr = nullptr,
                              std::map<uint64_t, int>* outAddrToLine = nullptr) const;

    /** @brief Returns the last extracted DWARF line-to-address map. */
    const std::map<int, uint64_t>& dwarfLineToAddress() const { return m_dwarfLineToAddr; }

    /** @brief Returns the last extracted DWARF address-to-line map. */
    const std::map<uint64_t, int>& dwarfAddressToLine() const { return m_dwarfAddrToLine; }

    /**
     * @brief Resolves a source file path and 1-based line number to its first DWARF instruction address.
     * @param filePath Full path or basename of the source file (e.g., `/path/to/helper.hpp` or `main.cpp`).
     * @param lineOneBased 1-based source line number.
     * @return Virtual instruction address, or `0` if no mapping exists.
     */
    uint64_t sourceLocationToAddress(const QString& filePath, int lineOneBased) const;

    /**
     * @brief Resolves a virtual instruction address to its DWARF source file and 1-based line number.
     * @param address Virtual instruction address.
     * @return Populated DwarfSourceLocation (invalid when unmapped).
     */
    DwarfSourceLocation addressToSourceLocation(uint64_t address) const;

    /**
     * @brief Parses Linux /proc/<pid>/smaps (or /proc/<pid>/status) and /proc/meminfo text into telemetry.
     * @param statusOrSmapsText Raw text of /proc/<pid>/smaps or /proc/<pid>/status.
     * @param currentRsp Current stack pointer register value ($rsp), or 0 if unavailable.
     * @param stackTopAddr Stack top base address, or 0 if unavailable.
     * @param meminfoText Optional raw text of /proc/meminfo (reads /proc/meminfo from disk if empty).
     * @return Populated ProcessMemoryTelemetry structure.
     */
    static ProcessMemoryTelemetry parseProcMemoryTelemetry(const QString& statusOrSmapsText,
                                                           quint64 currentRsp = 0,
                                                           quint64 stackTopAddr = 0,
                                                           const QString& meminfoText = QString());

    /**
     * @brief Resolves the upper `[stack]` boundary address from `/proc/<pid>/maps`.
     * @param pid Target OS process identifier (`<= 0` returns `0`).
     * @return Upper virtual address of the target `[stack]` mapping, or `0` if unavailable.
     */
    static quint64 queryStackTopAddress(qint64 pid);

    /**
     * @brief Queries live per-rank process memory (/proc/<pid>/smaps or status) and host RAM/CPU telemetry.
     * @param pid Target rank OS process identifier (falls back to current process if <= 0).
     * @param currentRsp Current stack pointer register ($rsp).
     * @param stackTopAddr Stack base top address.
     * @return Live ProcessMemoryTelemetry snapshot.
     */
    static ProcessMemoryTelemetry queryProcessMemory(qint64 pid,
                                                     quint64 currentRsp = 0,
                                                     quint64 stackTopAddr = 0);

    /**
     * @brief Formats a ProcessMemoryTelemetry snapshot into a compact status bar ribbon summary.
     * @param mem Telemetry snapshot to format.
     * @param displayFormat Display mode: "gb" (default), "percent", or "both".
     * @return Formatted string (e.g. "STACK: 136 KB | HEAP: 2.1 MB | RAM: 8.0 / 32.0 GB | CPU: 14.2%").
     */
    static QString formatStatusBarSummary(const ProcessMemoryTelemetry& mem,
                                          const QString& displayFormat = QStringLiteral("gb"));

private:
    /** @brief Iterates section headers and populates m_sections. */
    void parseSections();

    /** @brief Inspects symbol tables (.symtab, .dynsym) and populates m_symbols. */
    void parseSymbols();

    /** @brief Scans read-only data sections for printable ASCII strings. */
    void extractStrings();

    /** @brief Lazily populates file-aware DWARF `.debug_line` mappings via `objdump --dwarf=decodedline`. */
    void ensureDwarfLineTableLoaded() const;

    QString m_filePath;               ///< Filesystem path to inspected binary.
    qint64 m_binaryMtimeMs = 0;       ///< Filesystem mtime (ms since epoch) captured on loadFile().
    QByteArray m_fileData;            ///< Raw binary file contents in memory.
    bool m_valid = false;             ///< True if file is valid ELF64.
    uint16_t m_elfMachine = EM_NONE;  ///< ELF e_machine architecture identifier.
    bool m_useCapstone = (GRIDLOCK_HAS_CAPSTONE != 0); ///< When true, prefer Capstone over objdump.
    bool m_useLibdw = (GRIDLOCK_HAS_LIBDW != 0);       ///< When true, prefer libdw over objdump --dwarf.
    uint64_t m_entryPoint = 0;        ///< Program entry point virtual address.
    QList<ElfSectionInfo> m_sections; ///< List of parsed section headers.
    QList<ElfSymbolInfo> m_symbols;   ///< List of parsed symbols.
    QList<ElfSymbolInfo> m_dataSymbols; ///< Cached non-internal STT_OBJECT and global STT_NOTYPE data symbols.
    QList<ElfStringInfo> m_strings;   ///< List of extracted printable strings.
    int m_patchedByteCount = 0;       ///< Total number of patched bytes.
    QString m_sourceFileFilter;       ///< Optional source file basename filter for DWARF entries.
    mutable std::map<int, uint64_t> m_dwarfLineToAddr; ///< Cached DWARF 1-based line -> first instruction address.
    mutable std::map<uint64_t, int> m_dwarfAddrToLine; ///< Cached DWARF instruction address -> 1-based line.
    mutable std::map<uint64_t, DwarfSourceLocation> m_dwarfAddrToLoc; ///< Multi-file DWARF address -> file:line cache.
    mutable QHash<QString, std::map<int, uint64_t>> m_dwarfFileLineToAddr; ///< Normalized file key -> (line -> addr).
    mutable bool m_dwarfLineTableLoaded = false;   ///< True once `.debug_line` table has been decoded.
    mutable uint64_t m_cachedDisasmStart = 0;      ///< Start address of cached disassembly region.
    mutable uint64_t m_cachedDisasmSize = 0;       ///< Byte size of cached disassembly region.
    mutable int m_cachedPatchGen = -1;             ///< Patch generation counter of cached disassembly.
    mutable QString m_cachedDisasmText;            ///< Cached formatted disassembly listing.
    mutable QString m_cachedDisasmFilter;          ///< Source filename filter used for cached disassembly.
    mutable QVector<DecodedInstruction> m_cachedDecodedInstructions; ///< Cached Capstone decoded instructions.
    mutable std::unique_ptr<hpc::LibdwDwarfReader> m_inlineDwarfReader; ///< Cached libdw reader for inline chains.
};

namespace utils {
// Backward-compatibility aliases under gridlock::core::utils
using ElfSectionInfo = core::ElfSectionInfo;
using ElfSymbolInfo = core::ElfSymbolInfo;
using ElfStringInfo = core::ElfStringInfo;
using DwarfSourceLocation = core::DwarfSourceLocation;
using ProcessMemoryTelemetry = core::ProcessMemoryTelemetry;
using ElfBinaryInspector = core::ElfBinaryInspector;
}  // namespace utils

}  // namespace core
}  // namespace gridlock
