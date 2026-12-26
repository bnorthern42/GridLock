/// @file ElfBinaryInspector.hpp
/// @brief Native 64-bit ELF binary parser, symbol/string table extractor, virtual memory patcher, DWARF line mapper, and Linux `/proc` telemetry reader.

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
#include "../process/IProcessRunner.hpp"

namespace gridlock {
namespace core {

/// @brief Metadata describing a single ELF64 section header (`Elf64_Shdr`).
struct ElfSectionInfo {
    /// @brief Section name resolved from `.shstrtab` (for example `.text`, `.rodata`, `.data`, `.bss`).
    QString name;
    /// @brief Virtual memory load address (`sh_addr`).
    uint64_t address = 0;
    /// @brief Byte offset from the start of the ELF file (`sh_offset`).
    uint64_t offset = 0;
    /// @brief Section byte length (`sh_size`).
    uint64_t size = 0;
    /// @brief True for `SHT_NOBITS` sections such as `.bss` that occupy no file bytes.
    bool isNobits = false;
};

/// @brief Parsed ELF symbol table entry from `.symtab` or `.dynsym`.
struct ElfSymbolInfo {
    /// @brief Demangled or raw symbol name.
    QString name;
    /// @brief Owning section name (for example `.text`, `.data`, `.bss`, `.rodata`).
    QString sectionName;
    /// @brief Symbol virtual memory address (`st_value`).
    uint64_t address = 0;
    /// @brief Symbol byte size (`st_size`).
    uint64_t size = 0;
    /// @brief True when `ELF64_ST_TYPE(st_info) == STT_FUNC`.
    bool isFunction = false;
    /// @brief Raw ELF symbol type (`STT_FUNC`, `STT_OBJECT`, `STT_NOTYPE`, etc.).
    uint8_t elfType = 0;
    /// @brief Raw ELF symbol binding (`STB_LOCAL`, `STB_GLOBAL`, `STB_WEAK`).
    uint8_t elfBind = 0;
};

/// @brief Printable ASCII/UTF-8 string extracted from read-only or data sections.
struct ElfStringInfo {
    /// @brief Virtual address of the first byte of the string.
    uint64_t address = 0;
    /// @brief Enclosing section name (for example `.rodata` or `.dynstr`).
    QString section;
    /// @brief Extracted printable string payload.
    QString value;
};

/// @brief Resolved DWARF source file path and 1-based line number for a machine address.
struct DwarfSourceLocation {
    /// @brief Resolved source file path or basename.
    QString filePath;
    /// @brief 1-based source line number (`-1` when unmapped).
    int line = -1;

    /// @brief Returns true when both `filePath` and a positive 1-based `line` are set.
    bool isValid() const noexcept { return !filePath.isEmpty() && line > 0; }
};

/// @brief Per-rank process stack/heap footprint and host RAM/CPU utilization snapshot parsed from Linux `/proc`.
struct ProcessMemoryTelemetry {
    /// @brief Mapped `[stack]` virtual size in KiB.
    quint64 stackKb = 0;
    /// @brief Resident `[stack]` memory (`Rss`) in KiB.
    quint64 stackRssKb = 0;
    /// @brief Mapped `[heap]`/data virtual size in KiB.
    quint64 heapKb = 0;
    /// @brief Resident `[heap]`/data memory (`Rss`) in KiB.
    quint64 heapRssKb = 0;
    /// @brief Active stack depth (`stackTopAddr - currentRsp`) in bytes.
    quint64 activeStackBytes = 0;
    /// @brief System-wide used physical RAM in KiB from `/proc/meminfo`.
    quint64 sysMemUsedKb = 0;
    /// @brief System-wide total physical RAM in KiB from `/proc/meminfo`.
    quint64 sysMemTotalKb = 0;
    /// @brief Aggregate host CPU utilization percentage (`0.0..100.0`).
    double sysCpuPercent = 0.0;
};

/// @brief Native 64-bit ELF executable and shared library inspector.
/// @par State & Protocol Invariants
/// Parses ELF64 headers, sections, `.symtab`/`.dynsym` symbols, filtered data symbols (`m_dataSymbols`),
/// and printable strings directly from disk or memory with strict bounds checks against truncated or
/// malformed tables. Lazily decodes `.debug_line` mappings via `LibdwDwarfReader` or `objdump --dwarf=decodedline`
/// and invalidates cached disassembly whenever `writeVirtualMemory()` bumps `m_patchedByteCount`.
class ElfBinaryInspector {
public:
    /// @brief Constructs an empty inspector with `isValid() == false`.
    ElfBinaryInspector() = default;

    /// @brief Constructs an inspector and immediately parses `filePath`.
    /// @param filePath Path to the 64-bit ELF binary on disk.
    explicit ElfBinaryInspector(const QString& filePath);

    /// @brief Loads and parses a 64-bit ELF binary from disk at `filePath`.
    /// @param filePath Filesystem path to the ELF64 binary.
    /// @returns True if the file was readable and contained a valid ELF64 header.
    bool loadFile(const QString& filePath);

    /// @brief Parses a 64-bit ELF image from raw bytes `data` tagged with `sourcePath`.
    /// @param data Raw ELF64 image bytes.
    /// @param sourcePath Optional display path or identifier for diagnostics.
    /// @returns True if `data` contains a valid ELF64 image.
    bool loadFromData(const QByteArray& data, const QString& sourcePath = QString());

    /// @brief Returns true if a valid ELF64 image is loaded.
    bool isValid() const { return m_valid; }

    /// @brief Returns the ELF program entry point virtual address (`e_entry`).
    uint64_t entryPoint() const { return m_entryPoint; }

    /// @brief Returns the ELF `e_machine` code (`EM_X86_64`, `EM_AARCH64`, etc.).
    uint16_t elfMachine() const noexcept { return m_elfMachine; }

    /// @brief Enables or disables in-process `CapstoneDecoder` disassembly (falls back to `objdump` when false).
    void setUseCapstone(bool enabled);

    /// @brief Returns true if Capstone decoding is active on this inspector.
    bool useCapstone() const noexcept { return m_useCapstone; }

    /// @brief Enables or disables in-process `LibdwDwarfReader` DWARF loading (falls back to `objdump --dwarf` when false).
    void setUseLibdw(bool enabled);

    /// @brief Returns true if `libdw` DWARF reading is active on this inspector.
    bool useLibdw() const noexcept { return m_useLibdw; }

    /// @brief Unwinds DWARF inline call-site frames covering `address` via `libdw`.
    /// @param address Target virtual instruction address.
    /// @returns Ordered inline frames from outermost caller to innermost inlined callee.
    QVector<hpc::DwarfInlineFrame> inlineChainAtAddress(uint64_t address) const;

    /// @brief Decodes raw instructions covering `[startAddr, startAddr + size)` via Capstone when available.
    /// @param startAddr Start virtual address.
    /// @param size Byte span to decode.
    /// @returns Decoded machine instructions.
    QVector<DecodedInstruction> decodeRange(uint64_t startAddr, uint64_t size) const;

    /// @brief Returns structured Capstone instructions cached from the most recent `disassembleRange()` call.
    const QVector<DecodedInstruction>& lastDecodedInstructions() const noexcept { return m_cachedDecodedInstructions; }

    /// @brief Returns the disk path of the loaded binary.
    QString filePath() const { return m_filePath; }

    /// @brief Returns the file modification timestamp (ms since epoch) captured during `loadFile()`, or `0` for in-memory buffers.
    qint64 binaryMtimeMs() const noexcept { return m_binaryMtimeMs; }

    /// @brief Returns parsed ELF64 section headers.
    const QList<ElfSectionInfo>& sections() const { return m_sections; }

    /// @brief Returns all parsed function and data symbols from `.symtab` and `.dynsym`.
    const QList<ElfSymbolInfo>& symbols() const { return m_symbols; }

    /// @brief Returns non-compiler-internal `STT_OBJECT` and global `STT_NOTYPE` data symbols outside `.plt`/`.got`/`.init`/`.fini`, sorted by virtual address.
    const QList<ElfSymbolInfo>& dataSymbols() const { return m_dataSymbols; }

    /// @brief Resolves `address` to `"symbol"` or `"symbol+0xoffset"`.
    /// @param address Virtual memory address to symbolize.
    /// @returns Symbolized string, or empty if no parsed symbol covers `address`.
    QString symbolizeAddress(uint64_t address) const;

    /// @brief Returns extracted printable strings from read-only and data sections.
    const QList<ElfStringInfo>& strings() const { return m_strings; }

    /// @brief Reads `length` bytes starting at virtual address `vaddr`, zero-filling `SHT_NOBITS` (`.bss`) spans.
    /// @param vaddr Starting virtual address.
    /// @param length Number of bytes to read.
    /// @returns Byte slice read from the loaded image, or empty if unmapped.
    QByteArray readVirtualMemory(uint64_t vaddr, size_t length) const;

    /// @brief Patches `data` into the in-memory ELF image at `vaddr`.
    /// @param vaddr Target virtual address inside a file-backed section.
    /// @param data Replacement bytes to write.
    /// @returns False if `vaddr` does not map to a file-backed section.
    bool writeVirtualMemory(uint64_t vaddr, const QByteArray& data);

    /// @brief Writes the patched in-memory ELF image to `outputPath` with executable permissions.
    /// @param outputPath Destination filesystem path.
    /// @returns True on write success.
    bool savePatchedBinary(const QString& outputPath) const;

    /// @brief Returns the cumulative number of bytes patched via `writeVirtualMemory()`.
    int patchedByteCount() const { return m_patchedByteCount; }

    /// @brief Disassembles `[startAddr, startAddr + size)` into formatted assembly text annotated with optional `symbolName` and DWARF source lines.
    /// @param startAddr Start virtual address.
    /// @param size Byte span to disassemble.
    /// @param symbolName Optional symbol header label.
    /// @param sourceFilterOverride Optional source basename filter overriding `m_sourceFileFilter`.
    /// @returns Formatted disassembly listing.
    QString disassembleRange(uint64_t startAddr, uint64_t size,
                             const QString& symbolName = QString(),
                             const QString& sourceFilterOverride = QString()) const;

    /// @brief Sets a basename filter restricting single-file DWARF line table extraction (for example `"deadlock_ring.cpp"`).
    void setSourceFileFilter(const QString& sourceFileName);

    /// @brief Returns the configured DWARF source filename filter.
    QString sourceFileFilter() const { return m_sourceFileFilter; }

    /// @brief Disassembles named function `symbolName` (such as `"main"` or `"sym.main"`) and populates optional DWARF maps.
    /// @param symbolName Target function symbol name.
    /// @param sourceFilter Optional source basename filter.
    /// @param outLineToAddr Optional output map from 1-based line to virtual address.
    /// @param outAddrToLine Optional output map from virtual address to 1-based line.
    /// @returns Formatted disassembly listing for `symbolName`.
    QString disassembleSymbol(const QString& symbolName,
                              const QString& sourceFilter = QString(),
                              std::map<int, uint64_t>* outLineToAddr = nullptr,
                              std::map<uint64_t, int>* outAddrToLine = nullptr) const;

    /// @brief Returns the cached DWARF 1-based line-to-address map.
    const std::map<int, uint64_t>& dwarfLineToAddress() const { return m_dwarfLineToAddr; }

    /// @brief Returns the cached DWARF instruction-address-to-line map.
    const std::map<uint64_t, int>& dwarfAddressToLine() const { return m_dwarfAddrToLine; }

    /// @brief Resolves `filePath` and 1-based `lineOneBased` to its first DWARF virtual instruction address, or `0` if unmapped.
    uint64_t sourceLocationToAddress(const QString& filePath, int lineOneBased) const;

    /// @brief Resolves instruction `address` to its DWARF source file and 1-based line (returns an invalid `DwarfSourceLocation` when stripped or unmapped).
    DwarfSourceLocation addressToSourceLocation(uint64_t address) const;

    /// @brief Parses Linux `/proc/<pid>/smaps` (or `/proc/<pid>/status`) and `/proc/meminfo` text into a `ProcessMemoryTelemetry` snapshot.
    /// @param statusOrSmapsText Raw contents of `/proc/<pid>/smaps` or `/proc/<pid>/status`.
    /// @param currentRsp Current stack pointer value (`$rsp`/`$sp`) for active stack depth calculation.
    /// @param stackTopAddr Upper virtual boundary of `[stack]` from `queryStackTopAddress()`.
    /// @param meminfoText Optional `/proc/meminfo` contents for system-wide RAM totals.
    /// @returns Populated `ProcessMemoryTelemetry` snapshot.
    static ProcessMemoryTelemetry parseProcMemoryTelemetry(const QString& statusOrSmapsText,
                                                           quint64 currentRsp = 0,
                                                           quint64 stackTopAddr = 0,
                                                           const QString& meminfoText = QString());

    /// @brief Reads `/proc/<pid>/maps` to resolve the upper virtual boundary of the `[stack]` region.
    /// @par Platform Caveats
    /// Returns `0` when `pid <= 0` or `/proc/<pid>/maps` is unreadable under `yama/ptrace_scope` restrictions.
    /// @param pid Target OS process ID.
    /// @returns Highest virtual address of `[stack]`, or `0` on failure.
    static quint64 queryStackTopAddress(qint64 pid);

    /// @brief Queries live `/proc/<pid>/smaps` (falling back to the current process if `pid <= 0`) and host RAM/CPU counters.
    /// @param pid Target OS process ID.
    /// @param currentRsp Current stack pointer register value.
    /// @param stackTopAddr Pre-resolved stack top address (`0` skips active depth subtraction).
    /// @returns Populated `ProcessMemoryTelemetry` snapshot.
    static ProcessMemoryTelemetry queryProcessMemory(qint64 pid,
                                                     quint64 currentRsp = 0,
                                                     quint64 stackTopAddr = 0);

    /// @brief Formats `mem` into a compact status-bar ribbon summary using `displayFormat` (`"gb"`, `"percent"`, or `"both"`).
    static QString formatStatusBarSummary(const ProcessMemoryTelemetry& mem,
                                          const QString& displayFormat = QStringLiteral("gb"));

    /// @brief Overrides the `IProcessRunner` used for fallback `objdump` invocations (nullptr restores default).
    void setProcessRunner(process::IProcessRunner* runner) noexcept { m_processRunner = runner; }

private:
    void parseSections();
    void parseSymbols();
    void extractStrings();
    void ensureDwarfLineTableLoaded() const;

    QString m_filePath;
    qint64 m_binaryMtimeMs = 0;
    QByteArray m_fileData;
    uint64_t m_entryPoint = 0;
    QList<ElfSectionInfo> m_sections;
    QList<ElfSymbolInfo> m_symbols;
    QList<ElfSymbolInfo> m_dataSymbols;
    QList<ElfStringInfo> m_strings;
    QString m_sourceFileFilter;
    mutable std::map<int, uint64_t> m_dwarfLineToAddr;
    mutable std::map<uint64_t, int> m_dwarfAddrToLine;
    mutable std::map<uint64_t, DwarfSourceLocation> m_dwarfAddrToLoc;
    mutable QHash<QString, std::map<int, uint64_t>> m_dwarfFileLineToAddr;
    mutable uint64_t m_cachedDisasmStart = 0;
    mutable uint64_t m_cachedDisasmSize = 0;
    mutable QString m_cachedDisasmText;
    mutable QString m_cachedDisasmFilter;
    mutable QVector<DecodedInstruction> m_cachedDecodedInstructions;
    mutable std::unique_ptr<hpc::LibdwDwarfReader> m_inlineDwarfReader;
    int m_patchedByteCount = 0;
    mutable int m_cachedPatchGen = -1;
    uint16_t m_elfMachine = EM_NONE;
    bool m_valid = false;
    bool m_useCapstone = (GRIDLOCK_HAS_CAPSTONE != 0);
    bool m_useLibdw = (GRIDLOCK_HAS_LIBDW != 0);
    mutable bool m_dwarfLineTableLoaded = false;
    process::IProcessRunner* m_processRunner = nullptr;
};

namespace utils {
/// @brief Backward-compatibility alias for `gridlock::core::ElfSectionInfo`.
using ElfSectionInfo = core::ElfSectionInfo;
/// @brief Backward-compatibility alias for `gridlock::core::ElfSymbolInfo`.
using ElfSymbolInfo = core::ElfSymbolInfo;
/// @brief Backward-compatibility alias for `gridlock::core::ElfStringInfo`.
using ElfStringInfo = core::ElfStringInfo;
/// @brief Backward-compatibility alias for `gridlock::core::DwarfSourceLocation`.
using DwarfSourceLocation = core::DwarfSourceLocation;
/// @brief Backward-compatibility alias for `gridlock::core::ProcessMemoryTelemetry`.
using ProcessMemoryTelemetry = core::ProcessMemoryTelemetry;
/// @brief Backward-compatibility alias for `gridlock::core::ElfBinaryInspector`.
using ElfBinaryInspector = core::ElfBinaryInspector;
}  // namespace utils

}  // namespace core
}  // namespace gridlock
