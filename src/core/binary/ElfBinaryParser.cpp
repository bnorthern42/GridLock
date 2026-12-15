/**
 * @file ElfBinaryParser.cpp
 * @brief Native 64-bit ELF header validation, section/symbol/string extraction, and virtual memory I/O.
 *
 * Implements overflow-checked `<elf.h>` parsing of ELF64 headers, `.shstrtab` section
 * metadata, `.symtab`/`.dynsym` symbol tables, printable ASCII string extraction,
 * virtual-address memory slicing, and in-memory binary byte patching.
 */

#include "ElfBinaryInspector.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <type_traits>

#include <QDateTime>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>

namespace gridlock {
namespace core {

namespace {

bool isExcludedElfDataSection(const QString& secName) {
    if (secName.isEmpty()) return false;
    static const QStringList kExactExcluded = {
        QStringLiteral(".plt"),          QStringLiteral(".plt.got"),
        QStringLiteral(".plt.sec"),      QStringLiteral(".got"),
        QStringLiteral(".got.plt"),      QStringLiteral(".init"),
        QStringLiteral(".fini"),         QStringLiteral(".init_array"),
        QStringLiteral(".fini_array"),   QStringLiteral(".preinit_array"),
        QStringLiteral(".dynamic"),      QStringLiteral(".interp"),
        QStringLiteral(".eh_frame"),     QStringLiteral(".eh_frame_hdr"),
        QStringLiteral(".gcc_except_table"), QStringLiteral(".comment"),
        QStringLiteral(".ctors"),        QStringLiteral(".dtors"),
        QStringLiteral(".jcr"),
    };
    if (kExactExcluded.contains(secName)) return true;
    return secName.startsWith(QLatin1String(".note.")) ||
           secName.startsWith(QLatin1String(".debug_")) ||
           secName.startsWith(QLatin1String(".rela.")) ||
           secName.startsWith(QLatin1String(".rel."));
}

bool isCompilerInternalElfSymbol(const QString& name) {
    if (name.isEmpty()) return true;
    if (name.startsWith(QLatin1Char('.')) || name.startsWith(QLatin1Char('$'))) return true;
    static const QStringList kExactInternal = {
        QStringLiteral("_DYNAMIC"),            QStringLiteral("_GLOBAL_OFFSET_TABLE_"),
        QStringLiteral("_IO_stdin_used"),      QStringLiteral("__bss_start"),
        QStringLiteral("_edata"),              QStringLiteral("_end"),
        QStringLiteral("data_start"),          QStringLiteral("__data_start"),
        QStringLiteral("__dso_handle"),        QStringLiteral("__TMC_END__"),
        QStringLiteral("_start"),              QStringLiteral("_init"),
        QStringLiteral("_fini"),               QStringLiteral("__abi_tag"),
        QStringLiteral("__ehdr_start"),
    };
    if (kExactInternal.contains(name)) return true;
    static const QStringList kPrefixInternal = {
        QStringLiteral("_GLOBAL_"),       QStringLiteral("__GNU"),
        QStringLiteral("__gnu_"),         QStringLiteral("__libc_"),
        QStringLiteral("__cxa_"),         QStringLiteral("__gxx_"),
        QStringLiteral("__dso_"),         QStringLiteral("__TMC_"),
        QStringLiteral("__JCR_"),         QStringLiteral("__CTOR_"),
        QStringLiteral("__DTOR_"),        QStringLiteral("__init_array"),
        QStringLiteral("__fini_array"),   QStringLiteral("__preinit_array"),
        QStringLiteral("__frame_dummy"),  QStringLiteral("__do_global"),
        QStringLiteral("completed."),     QStringLiteral("__start_"),
        QStringLiteral("__stop_"),
    };
    for (const QString& pfx : kPrefixInternal) {
        if (name.startsWith(pfx)) return true;
    }
    return false;
}

template <typename T>
bool readElfStruct(const QByteArray& buf, uint64_t offset, T& out) {
    static_assert(std::is_trivially_copyable_v<T>);
    uint64_t end = 0;
    if (__builtin_add_overflow(offset, static_cast<uint64_t>(sizeof(T)), &end) ||
        end > static_cast<uint64_t>(buf.size())) {
        return false;
    }
    std::memcpy(&out, buf.constData() + offset, sizeof(T));
    return true;
}

}  // namespace

/**
 * @brief Constructs an inspector and immediately attempts to parse the specified file.
 *
 * Automatically opens the target filesystem path and invokes loadFile().
 *
 * @param filePath Path to binary executable or shared object.
 */
ElfBinaryInspector::ElfBinaryInspector(const QString& filePath) {
    loadFile(filePath);
}

/**
 * @brief Loads and parses a 64-bit ELF binary file from disk.
 *
 * Reads the complete binary file payload into memory and forwards the
 * data buffer to loadFromData() for structured parsing and validation.
 *
 * @param filePath Path to binary on disk.
 * @return True if valid 64-bit ELF and parsed successfully; false otherwise.
 */
bool ElfBinaryInspector::loadFile(const QString& filePath) {
    QFile file(filePath);
    // Attempt to open target binary in binary read-only mode
    if (!file.open(QIODevice::ReadOnly)) {
        m_valid = false;
        return false;
    }
    // Ingest entire file contents into local buffer
    const QByteArray data = file.readAll();
    file.close();
    // Clean up 0-byte interrupted build artifacts when a companion source file exists
    if (data.isEmpty() && !filePath.isEmpty() &&
        (QFileInfo::exists(filePath + QStringLiteral(".cpp")) ||
         QFileInfo::exists(filePath + QStringLiteral(".c")))) {
        QFile::remove(filePath);
    }
    // Parse in-memory image
    const bool ok = loadFromData(data, filePath);
    if (ok) {
        const QFileInfo fi(filePath);
        m_binaryMtimeMs = fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : 0;
    }
    return ok;
}

/**
 * @brief Parses an in-memory 64-bit ELF buffer and populates metadata structures.
 *
 * Validates the ELF header magic identifiers, verifies 64-bit architecture,
 * checks section header table bounds, and triggers parsing of sections,
 * symbol tables, and printable ASCII strings.
 *
 * @param data Raw byte array representing the ELF file.
 * @param sourcePath Filesystem path or label for logging.
 * @return True if valid 64-bit ELF format.
 */
bool ElfBinaryInspector::loadFromData(const QByteArray& data, const QString& sourcePath) {
    // Step 1: Reset all internal state before beginning parsing pass
    m_valid = false;
    m_elfMachine = EM_NONE;
    m_entryPoint = 0;
    m_binaryMtimeMs = 0;
    m_sections.clear();
    m_symbols.clear();
    m_dataSymbols.clear();
    m_strings.clear();
    m_patchedByteCount = 0;
    m_dwarfLineToAddr.clear();
    m_dwarfAddrToLine.clear();
    m_dwarfAddrToLoc.clear();
    m_dwarfFileLineToAddr.clear();
    m_dwarfLineTableLoaded = false;
    m_cachedDisasmStart = 0;
    m_cachedDisasmSize = 0;
    m_cachedPatchGen = -1;
    m_cachedDisasmText.clear();
    m_cachedDisasmFilter.clear();
    m_cachedDecodedInstructions.clear();
    m_inlineDwarfReader.reset();
    m_fileData = data;
    m_filePath = sourcePath;

    // Step 2: Verify buffer is large enough to contain an ELF64 header
    Elf64_Ehdr ehdr{};
    if (!readElfStruct(m_fileData, 0, ehdr)) {
        return false;
    }

    // Step 3: Validate ELF magic bytes: 0x7F, 'E', 'L', 'F'
    if (ehdr.e_ident[EI_MAG0] != ELFMAG0 ||
        ehdr.e_ident[EI_MAG1] != ELFMAG1 ||
        ehdr.e_ident[EI_MAG2] != ELFMAG2 ||
        ehdr.e_ident[EI_MAG3] != ELFMAG3) {
        return false;
    }

    // Step 4: Require 64-bit ELF class (ELFCLASS64) and valid header size
    if (ehdr.e_ident[EI_CLASS] != ELFCLASS64 ||
        ehdr.e_ehsize < sizeof(Elf64_Ehdr) ||
        static_cast<uint64_t>(ehdr.e_ehsize) > static_cast<uint64_t>(m_fileData.size())) {
        return false;
    }

    // Record entry point virtual memory address and ELF machine architecture
    m_entryPoint = ehdr.e_entry;
    m_elfMachine = ehdr.e_machine;

    // Step 5: Validate section header table presence and entry size consistency
    const uint64_t fileSize = static_cast<uint64_t>(m_fileData.size());
    if (ehdr.e_shoff == 0) {
        if (ehdr.e_shnum != 0) {
            return false;
        }
        m_valid = true;
        return true;
    }
    if (ehdr.e_shentsize != sizeof(Elf64_Shdr) ||
        ehdr.e_shoff < sizeof(Elf64_Ehdr) ||
        ehdr.e_shoff >= fileSize) {
        return false;
    }

    // Step 6: Overflow-safe verification that section header table resides within buffer bounds
    uint64_t shTableBytes = 0;
    uint64_t shTableEnd = 0;
    if (__builtin_mul_overflow(static_cast<uint64_t>(ehdr.e_shnum),
                               static_cast<uint64_t>(sizeof(Elf64_Shdr)),
                               &shTableBytes) ||
        __builtin_add_overflow(ehdr.e_shoff, shTableBytes, &shTableEnd) ||
        shTableEnd > fileSize) {
        return false;
    }

    // Validate section header string table index and each file-backed section span
    if (ehdr.e_shstrndx != SHN_UNDEF && ehdr.e_shstrndx >= ehdr.e_shnum) {
        return false;
    }
    for (uint16_t i = 0; i < ehdr.e_shnum; ++i) {
        Elf64_Shdr sh{};
        if (!readElfStruct(m_fileData, ehdr.e_shoff + static_cast<uint64_t>(i) * sizeof(Elf64_Shdr), sh)) {
            return false;
        }
        if (sh.sh_type != SHT_NOBITS && sh.sh_type != SHT_NULL) {
            uint64_t secEnd = 0;
            if (__builtin_add_overflow(sh.sh_offset, sh.sh_size, &secEnd) ||
                secEnd > fileSize) {
                return false;
            }
        }
    }

    // Step 7: Parse sections, symbols, and printable strings
    parseSections();
    parseSymbols();
    extractStrings();

    m_valid = true;
    return true;
}

/**
 * @brief Iterates section headers and populates the m_sections list.
 *
 * Maps each Elf64_Shdr entry to an ElfSectionInfo structure, resolving
 * section names from the .shstrtab section header string table.
 */
void ElfBinaryInspector::parseSections() {
    Elf64_Ehdr ehdr{};
    if (!readElfStruct(m_fileData, 0, ehdr)) {
        return;
    }

    // Locate section header string table (.shstrtab) if index is within range
    const char* shstrtab = nullptr;
    size_t shstrtabSize = 0;
    if (ehdr.e_shstrndx < ehdr.e_shnum) {
        Elf64_Shdr strSec{};
        uint64_t strEnd = 0;
        // Ensure string table data is fully contained within the file buffer without overflow
        if (readElfStruct(m_fileData,
                          ehdr.e_shoff + static_cast<uint64_t>(ehdr.e_shstrndx) * sizeof(Elf64_Shdr),
                          strSec) &&
            !__builtin_add_overflow(strSec.sh_offset, strSec.sh_size, &strEnd) &&
            strEnd <= static_cast<uint64_t>(m_fileData.size())) {
            shstrtab = m_fileData.constData() + strSec.sh_offset;
            shstrtabSize = static_cast<size_t>(strSec.sh_size);
        }
    }

    // Allocate storage for each section entry
    m_sections.reserve(ehdr.e_shnum);
    for (uint16_t i = 0; i < ehdr.e_shnum; ++i) {
        Elf64_Shdr sh{};
        if (!readElfStruct(m_fileData, ehdr.e_shoff + static_cast<uint64_t>(i) * sizeof(Elf64_Shdr), sh)) {
            break;
        }
        if (sh.sh_type == SHT_NULL) {
            continue;
        }
        ElfSectionInfo info;
        // Resolve section name string using bounded length scan inside .shstrtab
        if (shstrtab && sh.sh_name < shstrtabSize) {
            const size_t maxLen = shstrtabSize - sh.sh_name;
            const size_t nameLen = strnlen(shstrtab + sh.sh_name, maxLen);
            info.name = QString::fromUtf8(shstrtab + sh.sh_name, static_cast<qsizetype>(nameLen));
        } else {
            info.name = QStringLiteral("[sec_%1]").arg(i);
        }
        // Populate address, file offset, size, and nobits classification
        info.address = sh.sh_addr;
        info.offset = sh.sh_offset;
        info.size = sh.sh_size;
        info.isNobits = (sh.sh_type == SHT_NOBITS);
        m_sections.append(info);
    }
}

/**
 * @brief Inspects .symtab and .dynsym sections to extract function and object symbols.
 *
 * Parses symbols from standard ELF symbol tables, resolving names via the
 * associated string table, filtering to functions and objects, sorting by
 * virtual address, and deduplicating entries.
 */
void ElfBinaryInspector::parseSymbols() {
    Elf64_Ehdr ehdr{};
    if (!readElfStruct(m_fileData, 0, ehdr)) {
        return;
    }

    const char* shstrtab = nullptr;
    size_t shstrtabSize = 0;
    if (ehdr.e_shstrndx < ehdr.e_shnum) {
        Elf64_Shdr secStr{};
        uint64_t secStrEnd = 0;
        if (readElfStruct(m_fileData,
                          ehdr.e_shoff + static_cast<uint64_t>(ehdr.e_shstrndx) * sizeof(Elf64_Shdr),
                          secStr) &&
            !__builtin_add_overflow(secStr.sh_offset, secStr.sh_size, &secStrEnd) &&
            secStrEnd <= static_cast<uint64_t>(m_fileData.size())) {
            shstrtab = m_fileData.constData() + secStr.sh_offset;
            shstrtabSize = static_cast<size_t>(secStr.sh_size);
        }
    }
    auto sectionNameForIndex = [&](uint16_t shndx) -> QString {
        if (shndx == SHN_UNDEF || shndx >= SHN_LORESERVE || shndx >= ehdr.e_shnum) return {};
        if (!shstrtab) return {};
        Elf64_Shdr targetSec{};
        if (!readElfStruct(m_fileData,
                           ehdr.e_shoff + static_cast<uint64_t>(shndx) * sizeof(Elf64_Shdr),
                           targetSec)) {
            return {};
        }
        if (targetSec.sh_name >= shstrtabSize) return {};
        const size_t maxLen = shstrtabSize - targetSec.sh_name;
        const size_t nameLen = strnlen(shstrtab + targetSec.sh_name, maxLen);
        return QString::fromUtf8(shstrtab + targetSec.sh_name, static_cast<qsizetype>(nameLen));
    };

    // Scan all sections looking for symbol tables (static symtab or dynamic dynsym)
    for (uint16_t i = 0; i < ehdr.e_shnum; ++i) {
        Elf64_Shdr sh{};
        if (!readElfStruct(m_fileData, ehdr.e_shoff + static_cast<uint64_t>(i) * sizeof(Elf64_Shdr), sh)) {
            break;
        }
        if (sh.sh_type != SHT_SYMTAB && sh.sh_type != SHT_DYNSYM) {
            continue;
        }
        // Link field in section header points to associated string table section index
        if (sh.sh_link >= ehdr.e_shnum) {
            continue;
        }

        // Linked section contains corresponding symbol string table
        Elf64_Shdr strSec{};
        uint64_t strEnd = 0;
        if (!readElfStruct(m_fileData,
                           ehdr.e_shoff + static_cast<uint64_t>(sh.sh_link) * sizeof(Elf64_Shdr),
                           strSec) ||
            __builtin_add_overflow(strSec.sh_offset, strSec.sh_size, &strEnd) ||
            strEnd > static_cast<uint64_t>(m_fileData.size())) {
            continue;
        }
        const char* strtab = m_fileData.constData() + strSec.sh_offset;
        const size_t strtabSize = static_cast<size_t>(strSec.sh_size);

        // Validate symbol table entry size and bounds
        uint64_t symEnd = 0;
        if (sh.sh_entsize < sizeof(Elf64_Sym) ||
            __builtin_add_overflow(sh.sh_offset, sh.sh_size, &symEnd) ||
            symEnd > static_cast<uint64_t>(m_fileData.size())) {
            continue;
        }

        const size_t numSyms = static_cast<size_t>(sh.sh_size / sh.sh_entsize);

        // Iterate all symbol entries within the table respecting sh_entsize stride
        for (size_t s = 0; s < numSyms; ++s) {
            Elf64_Sym sym{};
            if (!readElfStruct(m_fileData, sh.sh_offset + static_cast<uint64_t>(s) * sh.sh_entsize, sym)) {
                break;
            }
            // Ensure symbol name index points within the string table bounds
            if (sym.st_name == 0 || sym.st_name >= strtabSize) {
                continue;
            }
            const char* symNameCStr = strtab + sym.st_name;
            const size_t maxSymLen = strtabSize - sym.st_name;
            const size_t symLen = strnlen(symNameCStr, maxSymLen);
            const QString symName = QString::fromUtf8(symNameCStr, static_cast<qsizetype>(symLen));
            if (symName.trimmed().isEmpty()) {
                continue;
            }

            const unsigned char type = ELF64_ST_TYPE(sym.st_info);
            const unsigned char bind = ELF64_ST_BIND(sym.st_info);
            const bool isFunc = (type == STT_FUNC);
            const bool isObj = (type == STT_OBJECT);
            const bool isNotype = (type == STT_NOTYPE);
            const QString secName = sectionNameForIndex(sym.st_shndx);

            ElfSymbolInfo symInfo;
            symInfo.name = symName;
            symInfo.address = sym.st_value;
            symInfo.size = sym.st_size;
            symInfo.isFunction = isFunc;
            symInfo.sectionName = secName;
            symInfo.elfType = type;
            symInfo.elfBind = bind;

            if (isFunc || isObj) {
                m_symbols.append(symInfo);
            }

            if (sym.st_value != 0 && sym.st_shndx != SHN_UNDEF &&
                sym.st_shndx < SHN_LORESERVE && sym.st_shndx < ehdr.e_shnum &&
                !isExcludedElfDataSection(secName) && !isCompilerInternalElfSymbol(symName)) {
                Elf64_Shdr symSec{};
                const bool hasSymSec = readElfStruct(
                    m_fileData,
                    ehdr.e_shoff + static_cast<uint64_t>(sym.st_shndx) * sizeof(Elf64_Shdr),
                    symSec);
                const bool secIsExec = hasSymSec && ((symSec.sh_flags & SHF_EXECINSTR) != 0);
                const bool isGlobalDataLabel =
                    isNotype && (bind == STB_GLOBAL || bind == STB_WEAK) && !secIsExec;
                if (isObj || isGlobalDataLabel) {
                    m_dataSymbols.append(symInfo);
                }
            }
        }
    }

    auto sortAndDedupe = [](QList<ElfSymbolInfo>& list) {
        std::sort(list.begin(), list.end(),
                  [](const ElfSymbolInfo& a, const ElfSymbolInfo& b) {
                      if (a.address != b.address) return a.address < b.address;
                      return a.name < b.name;
                  });
        auto it = std::unique(list.begin(), list.end(),
                              [](const ElfSymbolInfo& a, const ElfSymbolInfo& b) {
                                  return a.address == b.address && a.name == b.name;
                              });
        list.erase(it, list.end());
    };
    sortAndDedupe(m_symbols);
    sortAndDedupe(m_dataSymbols);

    // Cap loaded symbols at 800 for responsive UI tables while always preserving main
    if (m_symbols.size() > 800) {
        ElfSymbolInfo preservedMain;
        for (int idx = 800; idx < m_symbols.size(); ++idx) {
            if (m_symbols[idx].name == QStringLiteral("main") ||
                m_symbols[idx].name == QStringLiteral("sym.main")) {
                preservedMain = m_symbols[idx];
                break;
            }
        }
        m_symbols.resize(800);
        if (!preservedMain.name.isEmpty()) {
            m_symbols[799] = preservedMain;
        }
    }
}

QString ElfBinaryInspector::symbolizeAddress(uint64_t address) const {
    if (!m_valid || address == 0ULL) return {};
    const ElfSymbolInfo* best = nullptr;
    uint64_t bestDelta = UINT64_MAX;
    auto consider = [&](const QList<ElfSymbolInfo>& syms) {
        for (const auto& s : syms) {
            if (s.address == 0ULL || s.address > address) continue;
            const uint64_t delta = address - s.address;
            const uint64_t limit = (s.size > 0ULL) ? s.size : 0x1000ULL;
            if (delta >= limit) continue;
            if (delta < bestDelta || (delta == bestDelta && best && !best->isFunction && s.isFunction)) {
                best = &s;
                bestDelta = delta;
            }
        }
    };
    consider(m_symbols);
    consider(m_dataSymbols);
    if (!best) return {};
    if (bestDelta == 0ULL) return best->name;
    return QStringLiteral("%1+0x%2").arg(best->name).arg(bestDelta, 0, 16);
}

/**
 * @brief Scans read-only data sections for printable ASCII strings (length >= 4).
 *
 * Scans .rodata, .dynstr, and .interp sections for consecutive printable ASCII
 * characters and records their virtual memory addresses and section origin.
 */
void ElfBinaryInspector::extractStrings() {
    // Examine data sections suitable for string analysis
    for (const auto& sec : m_sections) {
        if (sec.isNobits || sec.size == 0) {
            continue;
        }
        // Focus on read-only constant data and dynamic string sections
        if (sec.name != QStringLiteral(".rodata") &&
            sec.name != QStringLiteral(".dynstr") &&
            sec.name != QStringLiteral(".interp")) {
            continue;
        }

        // Verify section boundaries reside within raw file buffer without overflow
        uint64_t secEnd = 0;
        if (__builtin_add_overflow(sec.offset, sec.size, &secEnd) ||
            secEnd > static_cast<uint64_t>(m_fileData.size())) {
            continue;
        }

        const char* start = m_fileData.constData() + sec.offset;
        const size_t secSize = static_cast<size_t>(sec.size);

        size_t currentRunStart = 0;
        size_t currentRunLen = 0;

        // Linear scan for runs of printable ASCII characters
        for (size_t i = 0; i < secSize; ++i) {
            const unsigned char c = static_cast<unsigned char>(start[i]);
            // Check for printable ASCII range [32..126] (space to tilde)
            if (c >= 32 && c <= 126) {
                if (currentRunLen == 0) {
                    currentRunStart = i;
                }
                ++currentRunLen;
            } else {
                // String terminated; save if length meets minimum threshold of 4 bytes
                if (currentRunLen >= 4) {
                    ElfStringInfo strInfo;
                    strInfo.address = sec.address + currentRunStart;
                    strInfo.section = sec.name;
                    strInfo.value = QString::fromUtf8(start + currentRunStart,
                                                      static_cast<int>(currentRunLen));
                    m_strings.append(strInfo);
                    // Cap extracted strings at 500 entries for fast table loading
                    if (m_strings.size() >= 500) {
                        return;
                    }
                }
                currentRunLen = 0;
            }
        }
        // Handle trailing string run extending to section boundary
        if (currentRunLen >= 4) {
            ElfStringInfo strInfo;
            strInfo.address = sec.address + currentRunStart;
            strInfo.section = sec.name;
            strInfo.value = QString::fromUtf8(start + currentRunStart,
                                              static_cast<int>(currentRunLen));
            m_strings.append(strInfo);
            if (m_strings.size() >= 500) {
                return;
            }
        }
    }
}

/**
 * @brief Reads bytes from the virtual address space mapped from containing ELF sections.
 *
 * Locates the ELF section containing the requested address range, extracts the
 * raw byte slice from disk image, and returns zero-filled bytes for BSS regions.
 *
 * @param vaddr Target virtual memory address.
 * @param length Byte length to read.
 * @return Slice of raw binary data, or zeroed bytes for uninitialized BSS sections.
 */
QByteArray ElfBinaryInspector::readVirtualMemory(uint64_t vaddr, size_t length) const {
    if (!m_valid || length == 0) {
        return {};
    }
    // Search for section header containing vaddr
    const uint64_t fileSize = static_cast<uint64_t>(m_fileData.size());
    for (const auto& sec : m_sections) {
        if (vaddr >= sec.address && (vaddr - sec.address) < sec.size) {
            const uint64_t delta = vaddr - sec.address;
            const uint64_t avail = sec.size - delta;
            const size_t toRead = std::min<size_t>(length, static_cast<size_t>(avail));
            // SHT_NOBITS (.bss) occupies no file space; return zero-initialized block
            if (sec.isNobits) {
                return QByteArray(static_cast<int>(toRead), '\0');
            }
            // Verify file offset range fits within disk buffer without overflow
            uint64_t fileOff = 0;
            uint64_t readEnd = 0;
            if (!__builtin_add_overflow(sec.offset, delta, &fileOff) &&
                !__builtin_add_overflow(fileOff, static_cast<uint64_t>(toRead), &readEnd) &&
                readEnd <= fileSize) {
                return m_fileData.mid(static_cast<qsizetype>(fileOff),
                                      static_cast<qsizetype>(toRead));
            }
        }
    }
    return {};
}

/**
 * @brief Writes bytes into the virtual memory image loaded in memory.
 *
 * Locates the ELF section containing the target virtual address, validates that
 * the range fits within the section and file data buffer, and overwrites the bytes.
 *
 * @param vaddr Target virtual memory address.
 * @param data Byte payload to write.
 * @return True if written successfully; false otherwise.
 */
bool ElfBinaryInspector::writeVirtualMemory(uint64_t vaddr, const QByteArray& data) {
    if (!m_valid || data.isEmpty()) {
        return false;
    }
    // Search for section header containing vaddr
    const uint64_t fileSize = static_cast<uint64_t>(m_fileData.size());
    for (const auto& sec : m_sections) {
        if (vaddr >= sec.address && (vaddr - sec.address) < sec.size) {
            const uint64_t delta = vaddr - sec.address;
            const uint64_t avail = sec.size - delta;
            // Ensure payload fits within section boundaries
            if (static_cast<uint64_t>(data.size()) > avail) {
                return false;
            }
            // SHT_NOBITS (.bss) has no disk file backing
            if (sec.isNobits) {
                return false;
            }
            // Overwrite bytes within the memory buffer using overflow-safe bounds
            uint64_t fileOff = 0;
            uint64_t writeEnd = 0;
            if (!__builtin_add_overflow(sec.offset, delta, &fileOff) &&
                !__builtin_add_overflow(fileOff, static_cast<uint64_t>(data.size()), &writeEnd) &&
                writeEnd <= fileSize) {
                memcpy(m_fileData.data() + fileOff, data.constData(), data.size());
                m_patchedByteCount += data.size();
                return true;
            }
        }
    }
    return false;
}

/**
 * @brief Saves the patched ELF binary image to disk with executable permissions.
 *
 * Flushes the in-memory binary image to the specified disk path and marks
 * the output file with executable read/write/execute permissions.
 *
 * @param outputPath Destination file system path.
 * @return True on successful write and permission configuration; false otherwise.
 */
bool ElfBinaryInspector::savePatchedBinary(const QString& outputPath) const {
    const QString cleanPath = outputPath.trimmed();
    if (!m_valid || m_fileData.isEmpty() || cleanPath.isEmpty()) {
        return false;
    }
    QSaveFile outFile(cleanPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        return false;
    }
    const qint64 written = outFile.write(m_fileData);
    if (written != m_fileData.size() || !outFile.commit()) {
        return false;
    }
    QFile::setPermissions(cleanPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                         QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                         QFileDevice::ExeGroup);
    return true;
}

template <typename T>
bool readElfStruct(const QByteArray& buf, uint64_t offset, T& out) {
    static_assert(std::is_trivially_copyable_v<T>);
    uint64_t end = 0;
    if (__builtin_add_overflow(offset, static_cast<uint64_t>(sizeof(T)), &end) ||
        end > static_cast<uint64_t>(buf.size())) {
        return false;
    }
    std::memcpy(&out, buf.constData() + offset, sizeof(T));
    return true;
}

}  // namespace core
template <typename T>
bool readElfStruct(const QByteArray& buf, uint64_t offset, T& out) {
    static_assert(std::is_trivially_copyable_v<T>);
    uint64_t end = 0;
    if (__builtin_add_overflow(offset, static_cast<uint64_t>(sizeof(T)), &end) ||
        end > static_cast<uint64_t>(buf.size())) {
        return false;
    }
    std::memcpy(&out, buf.constData() + offset, sizeof(T));
    return true;
}

}  // namespace gridlock
