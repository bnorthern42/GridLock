// Native 64-bit ELF binary parser, symbol/string table extractor, virtual
// memory patcher, DWARF line mapper, and Linux `/proc` telemetry reader.
//
// Parses ELF64 binaries directly from disk or memory buffers using `<elf.h>`
// headers without external dependencies, combining optional in-process
// `CapstoneDecoder` and `LibdwDwarfReader` acceleration with `objdump`
// fallbacks when optional libraries are absent or stripped binaries omit DWARF.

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

// Metadata describing a single ELF64 section header (`Elf64_Shdr`).
struct ElfSectionInfo {
    // Section name resolved from `.shstrtab` (for example `.text`, `.rodata`,
    // `.data`, `.bss`).
    QString name;
    // Virtual memory load address (`sh_addr`).
    uint64_t address = 0;
    // Byte offset from the start of the ELF file (`sh_offset`).
    uint64_t offset = 0;
    // Section byte length (`sh_size`).
    uint64_t size = 0;
    // True for `SHT_NOBITS` sections such as `.bss` that occupy no file bytes.
    bool isNobits = false;
};

// Parsed ELF symbol table entry from `.symtab` or `.dynsym`.
struct ElfSymbolInfo {
    // Demangled or raw symbol name.
    QString name;
    // Symbol virtual memory address (`st_value`).
    uint64_t address = 0;
    // Symbol byte size (`st_size`).
    uint64_t size = 0;
    // True when `ELF64_ST_TYPE(st_info) == STT_FUNC`.
    bool isFunction = false;
    // Owning section name (for example `.text`, `.data`, `.bss`, `.rodata`).
    QString sectionName;
    // Raw ELF symbol type (`STT_FUNC`, `STT_OBJECT`, `STT_NOTYPE`, etc.).
    uint8_t elfType = 0;
    // Raw ELF symbol binding (`STB_LOCAL`, `STB_GLOBAL`, `STB_WEAK`).
    uint8_t elfBind = 0;
};

// Printable ASCII/UTF-8 string extracted from read-only or data sections.
struct ElfStringInfo {
    // Virtual address of the first byte of the string.
    uint64_t address = 0;
    // Enclosing section name (for example `.rodata` or `.dynstr`).
    QString section;
    // Extracted printable string payload.
    QString value;
};

// Resolved DWARF source file path and 1-based line number for a machine
// address.
struct DwarfSourceLocation {
    // Resolved source file path or basename.
    QString filePath;
    // 1-based source line number (`-1` when unmapped).
    int line = -1;

    // Returns true when both `filePath` and a positive 1-based `line` are set.
    bool isValid() const noexcept { return !filePath.isEmpty() && line > 0; }
};

// Per-rank process stack/heap footprint and host RAM/CPU utilization snapshot
// parsed from Linux `/proc`.
struct ProcessMemoryTelemetry {
    // Mapped `[stack]` virtual size in KiB.
    quint64 stackKb = 0;
    // Resident `[stack]` memory (`Rss`) in KiB.
    quint64 stackRssKb = 0;
    // Mapped `[heap]`/data virtual size in KiB.
    quint64 heapKb = 0;
    // Resident `[heap]`/data memory (`Rss`) in KiB.
    quint64 heapRssKb = 0;
    // Active stack depth (`stackTopAddr - currentRsp`) in bytes.
    quint64 activeStackBytes = 0;
    // System-wide used physical RAM in KiB from `/proc/meminfo`.
    quint64 sysMemUsedKb = 0;
    // System-wide total physical RAM in KiB from `/proc/meminfo`.
    quint64 sysMemTotalKb = 0;
    // Aggregate host CPU utilization percentage (`0.0..100.0`).
    double sysCpuPercent = 0.0;
};

// Native 64-bit ELF executable and shared library inspector.
//
// Parses section headers, `.symtab`/`.dynsym` symbols, filtered data symbols
// (`m_dataSymbols`), and printable strings in memory with bounds checks against
// malformed or truncated ELF headers. Lazily decodes `.debug_line` mappings via
// `LibdwDwarfReader` (when enabled) or `objdump --dwarf=decodedline` and caches
// disassembly slices invalidated whenever `writeVirtualMemory()` bumps
// `m_patchedByteCount`.
class ElfBinaryInspector {
public:
    // Constructs an empty inspector with `isValid() == false`.
    ElfBinaryInspector() = default;

    // Constructs an inspector and immediately parses `filePath`.
    explicit ElfBinaryInspector(const QString& filePath);

    // Loads and parses a 64-bit ELF binary from disk at `filePath`.
    bool loadFile(const QString& filePath);

    // Parses a 64-bit ELF image from raw bytes `data` tagged with `sourcePath`.
    bool loadFromData(const QByteArray& data, const QString& sourcePath = QString());

    // Returns true if a valid ELF64 image is loaded.
    bool isValid() const { return m_valid; }

    // Returns the ELF program entry point virtual address (`e_entry`).
    uint64_t entryPoint() const { return m_entryPoint; }

    // Returns the ELF `e_machine` code (`EM_X86_64`, `EM_AARCH64`, etc.).
    uint16_t elfMachine() const noexcept { return m_elfMachine; }

    // Enables or disables in-process `CapstoneDecoder` disassembly (falls back
    // to `objdump` when false).
    void setUseCapstone(bool enabled);

    // Returns true if Capstone decoding is active on this inspector.
    bool useCapstone() const noexcept { return m_useCapstone; }

    // Enables or disables in-process `LibdwDwarfReader` DWARF loading (falls
    // back to `objdump --dwarf` when false).
    void setUseLibdw(bool enabled);

    // Returns true if `libdw` DWARF reading is active on this inspector.
    bool useLibdw() const noexcept { return m_useLibdw; }

    // Unwinds DWARF inline call-site frames covering `address` via `libdw`.
    QVector<hpc::DwarfInlineFrame> inlineChainAtAddress(uint64_t address) const;

    // Decodes raw instructions covering `[startAddr, startAddr + size)` via
    // Capstone when available.
    QVector<DecodedInstruction> decodeRange(uint64_t startAddr, uint64_t size) const;

    // Returns structured Capstone instructions cached from the most recent
    // `disassembleRange()` call.
    const QVector<DecodedInstruction>& lastDecodedInstructions() const noexcept { return m_cachedDecodedInstructions; }

    // Returns the disk path of the loaded binary.
    QString filePath() const { return m_filePath; }

    // Returns the file modification timestamp (ms since epoch) captured during
    // `loadFile()`, or `0` for in-memory buffers.
    qint64 binaryMtimeMs() const noexcept { return m_binaryMtimeMs; }

    // Returns parsed ELF64 section headers.
    const QList<ElfSectionInfo>& sections() const { return m_sections; }

    // Returns all parsed function and data symbols from `.symtab` and `.dynsym`.
    const QList<ElfSymbolInfo>& symbols() const { return m_symbols; }

    // Returns non-compiler-internal `STT_OBJECT` and global `STT_NOTYPE` data
    // symbols outside `.plt`/`.got`/`.init`/`.fini`, sorted by virtual address.
    const QList<ElfSymbolInfo>& dataSymbols() const { return m_dataSymbols; }

    // Resolves `address` to `"symbol"` or `"symbol+0xoffset"`, returning an
    // empty string when no parsed symbol covers `address`.
    QString symbolizeAddress(uint64_t address) const;

    // Returns extracted printable strings from read-only and data sections.
    const QList<ElfStringInfo>& strings() const { return m_strings; }

    // Reads `length` bytes starting at virtual address `vaddr`, zero-filling
    // `SHT_NOBITS` (`.bss`) spans.
    QByteArray readVirtualMemory(uint64_t vaddr, size_t length) const;

    // Patches `data` into the in-memory ELF image at `vaddr`, returning false
    // if `vaddr` does not map to a file-backed section.
    bool writeVirtualMemory(uint64_t vaddr, const QByteArray& data);

    // Writes the patched in-memory ELF image to `outputPath` with executable
    // permissions.
    bool savePatchedBinary(const QString& outputPath) const;

    // Returns the cumulative number of bytes patched via `writeVirtualMemory()`.
    int patchedByteCount() const { return m_patchedByteCount; }

    // Disassembles `[startAddr, startAddr + size)` into formatted assembly text
    // annotated with optional `symbolName` and DWARF source lines.
    QString disassembleRange(uint64_t startAddr, uint64_t size,
                             const QString& symbolName = QString(),
                             const QString& sourceFilterOverride = QString()) const;

    // Sets a basename filter restricting single-file DWARF line table
    // extraction (for example `"deadlock_ring.cpp"`).
    void setSourceFileFilter(const QString& sourceFileName);

    // Returns the configured DWARF source filename filter.
    QString sourceFileFilter() const { return m_sourceFileFilter; }

    // Disassembles named function `symbolName` (such as `"main"` or
    // `"sym.main"`) and populates optional `outLineToAddr` and `outAddrToLine`
    // DWARF mappings.
    QString disassembleSymbol(const QString& symbolName,
                              const QString& sourceFilter = QString(),
                              std::map<int, uint64_t>* outLineToAddr = nullptr,
                              std::map<uint64_t, int>* outAddrToLine = nullptr) const;

    // Returns the cached DWARF 1-based line-to-address map.
    const std::map<int, uint64_t>& dwarfLineToAddress() const { return m_dwarfLineToAddr; }

    // Returns the cached DWARF instruction-address-to-line map.
    const std::map<uint64_t, int>& dwarfAddressToLine() const { return m_dwarfAddrToLine; }

    // Resolves `filePath` and 1-based `lineOneBased` to its first DWARF
    // virtual instruction address, or `0` if unmapped.
    uint64_t sourceLocationToAddress(const QString& filePath, int lineOneBased) const;

    // Resolves instruction `address` to its DWARF source file and 1-based line
    // (returns an invalid `DwarfSourceLocation` when stripped or unmapped).
    DwarfSourceLocation addressToSourceLocation(uint64_t address) const;

    // Parses Linux `/proc/<pid>/smaps` (or `/proc/<pid>/status`) and
    // `/proc/meminfo` text into a `ProcessMemoryTelemetry` snapshot.
    static ProcessMemoryTelemetry parseProcMemoryTelemetry(const QString& statusOrSmapsText,
                                                           quint64 currentRsp = 0,
                                                           quint64 stackTopAddr = 0,
                                                           const QString& meminfoText = QString());

    // Reads `/proc/<pid>/maps` to resolve the upper virtual boundary of the
    // `[stack]` region, returning `0` when `pid <= 0` or unreadable under
    // `yama/ptrace_scope` restrictions.
    static quint64 queryStackTopAddress(qint64 pid);

    // Queries live `/proc/<pid>/smaps` (falling back to the current process if
    // `pid <= 0`) and host RAM/CPU counters.
    static ProcessMemoryTelemetry queryProcessMemory(qint64 pid,
                                                     quint64 currentRsp = 0,
                                                     quint64 stackTopAddr = 0);

    // Formats `mem` into a compact status-bar ribbon summary using
    // `displayFormat` (`"gb"`, `"percent"`, or `"both"`).
    static QString formatStatusBarSummary(const ProcessMemoryTelemetry& mem,
                                          const QString& displayFormat = QStringLiteral("gb"));

private:
    void parseSections();
    void parseSymbols();
    void extractStrings();
    void ensureDwarfLineTableLoaded() const;

    QString m_filePath;
    qint64 m_binaryMtimeMs = 0;
    QByteArray m_fileData;
    bool m_valid = false;
    uint16_t m_elfMachine = EM_NONE;
    bool m_useCapstone = (GRIDLOCK_HAS_CAPSTONE != 0);
    bool m_useLibdw = (GRIDLOCK_HAS_LIBDW != 0);
    uint64_t m_entryPoint = 0;
    QList<ElfSectionInfo> m_sections;
    QList<ElfSymbolInfo> m_symbols;
    QList<ElfSymbolInfo> m_dataSymbols;
    QList<ElfStringInfo> m_strings;
    int m_patchedByteCount = 0;
    QString m_sourceFileFilter;
    mutable std::map<int, uint64_t> m_dwarfLineToAddr;
    mutable std::map<uint64_t, int> m_dwarfAddrToLine;
    mutable std::map<uint64_t, DwarfSourceLocation> m_dwarfAddrToLoc;
    mutable QHash<QString, std::map<int, uint64_t>> m_dwarfFileLineToAddr;
    mutable bool m_dwarfLineTableLoaded = false;
    mutable uint64_t m_cachedDisasmStart = 0;
    mutable uint64_t m_cachedDisasmSize = 0;
    mutable int m_cachedPatchGen = -1;
    mutable QString m_cachedDisasmText;
    mutable QString m_cachedDisasmFilter;
    mutable QVector<DecodedInstruction> m_cachedDecodedInstructions;
    mutable std::unique_ptr<hpc::LibdwDwarfReader> m_inlineDwarfReader;
};

namespace utils {
// Backward-compatibility aliases under `gridlock::core::utils`.
using ElfSectionInfo = core::ElfSectionInfo;
using ElfSymbolInfo = core::ElfSymbolInfo;
using ElfStringInfo = core::ElfStringInfo;
using DwarfSourceLocation = core::DwarfSourceLocation;
using ProcessMemoryTelemetry = core::ProcessMemoryTelemetry;
using ElfBinaryInspector = core::ElfBinaryInspector;
}  // namespace utils

}  // namespace core
}  // namespace gridlock
