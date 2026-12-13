/**
 * @file LibdwDwarfReader.cpp
 * @brief Optional RAII elfutils libdw DWARF 4/5 `.debug_line`, inline chain, and `.debug_info` reader.
 */

#include "LibdwDwarfReader.hpp"

#include <algorithm>
#include <cstdlib>
#include <memory>

#include <QDir>
#include <QFileInfo>
#include <QStringList>

#if GRIDLOCK_HAS_LIBDW
#include <dwarf.h>
#include <elfutils/libdw.h>
#include <elfutils/libdwfl.h>
#endif

namespace gridlock::core::hpc {

namespace {

#if GRIDLOCK_HAS_LIBDW
struct FreeDeleter {
    void operator()(void* ptr) const noexcept { std::free(ptr); }
};

QString normalizeJoinedPath(const QString& compDir, const char* rawPath) {
    if (!rawPath || rawPath[0] == '\0') return {};
    const QString path = QString::fromUtf8(rawPath);
    if (QFileInfo(path).isAbsolute() || compDir.isEmpty()) return QDir::cleanPath(path);
    return QDir::cleanPath(compDir + QLatin1Char('/') + path);
}

QString readCompDir(Dwarf_Die* cuDie) {
    if (!cuDie) return {};
    Dwarf_Attribute attr;
    if (dwarf_attr_integrate(cuDie, DW_AT_comp_dir, &attr) != nullptr) {
        if (const char* s = dwarf_formstring(&attr)) return QString::fromUtf8(s);
    }
    return {};
}

QString resolveDieName(Dwarf_Die* die, int depth = 0) {
    if (!die || depth > 8) return {};
    if (const char* n = dwarf_diename(die); n && n[0] != '\0') return QString::fromUtf8(n);
    Dwarf_Attribute attr;
    if (dwarf_attr(die, DW_AT_linkage_name, &attr) != nullptr ||
        dwarf_attr(die, DW_AT_MIPS_linkage_name, &attr) != nullptr) {
        if (const char* s = dwarf_formstring(&attr); s && s[0] != '\0') return QString::fromUtf8(s);
    }
    for (unsigned int refAttr : {static_cast<unsigned int>(DW_AT_abstract_origin),
                                 static_cast<unsigned int>(DW_AT_specification)}) {
        if (dwarf_attr(die, refAttr, &attr) != nullptr) {
            Dwarf_Die target;
            if (dwarf_formref_die(&attr, &target) != nullptr) {
                const QString resolved = resolveDieName(&target, depth + 1);
                if (!resolved.isEmpty()) return resolved;
            }
        }
    }
    return {};
}

bool readUnsignedAttr(Dwarf_Die* die, unsigned int attrName, uint64_t* outVal) {
    if (!die || !outVal) return false;
    Dwarf_Attribute attr;
    if (dwarf_attr_integrate(die, attrName, &attr) == nullptr) return false;
    Dwarf_Word uval = 0;
    if (dwarf_formudata(&attr, &uval) == 0) {
        *outVal = static_cast<uint64_t>(uval);
        return true;
    }
    Dwarf_Sword sval = 0;
    if (dwarf_formsdata(&attr, &sval) == 0 && sval >= 0) {
        *outVal = static_cast<uint64_t>(sval);
        return true;
    }
    return false;
}

bool readMemberLocation(Dwarf_Die* memberDie, bool isUnion, size_t* outOffset) {
    if (!outOffset) return false;
    if (isUnion) {
        *outOffset = 0;
        return true;
    }
    if (!memberDie) return false;
    Dwarf_Attribute attr;
    if (dwarf_attr(memberDie, DW_AT_data_member_location, &attr) == nullptr) return false;
    Dwarf_Word uval = 0;
    if (dwarf_formudata(&attr, &uval) == 0) {
        *outOffset = static_cast<size_t>(uval);
        return true;
    }
    Dwarf_Op* expr = nullptr;
    size_t exprLen = 0;
    if (dwarf_getlocation(&attr, &expr, &exprLen) == 0 && expr && exprLen > 0) {
        auto readConstOp = [](const Dwarf_Op& op, size_t* out) -> bool {
            if (op.atom == DW_OP_plus_uconst || op.atom == DW_OP_constu ||
                op.atom == DW_OP_const1u || op.atom == DW_OP_const2u ||
                op.atom == DW_OP_const4u || op.atom == DW_OP_const8u) {
                *out = static_cast<size_t>(op.number);
                return true;
            }
            if (op.atom >= DW_OP_lit0 && op.atom <= DW_OP_lit31) {
                *out = static_cast<size_t>(op.atom - DW_OP_lit0);
                return true;
            }
            return false;
        };
        if (exprLen == 1) return readConstOp(expr[0], outOffset);
        if (exprLen == 2 && expr[1].atom == DW_OP_plus) return readConstOp(expr[0], outOffset);
    }
    return false;
}

bool followTypeAttr(Dwarf_Die* die, Dwarf_Die* outTypeDie) {
    if (!die || !outTypeDie) return false;
    Dwarf_Attribute attr;
    if (dwarf_attr_integrate(die, DW_AT_type, &attr) == nullptr) return false;
    return dwarf_formref_die(&attr, outTypeDie) != nullptr;
}

bool unwrapToAggregateType(Dwarf_Die* startDie, Dwarf_Die* outAggDie, int depth = 0) {
    if (!startDie || !outAggDie || depth > 12) return false;
    const int tag = dwarf_tag(startDie);
    if (tag == DW_TAG_structure_type || tag == DW_TAG_class_type || tag == DW_TAG_union_type) {
        if (dwarf_hasattr(startDie, DW_AT_declaration) && !dwarf_hasattr(startDie, DW_AT_byte_size)) {
            return false;
        }
        *outAggDie = *startDie;
        return true;
    }
    if (tag == DW_TAG_typedef || tag == DW_TAG_const_type ||
        tag == DW_TAG_volatile_type || tag == DW_TAG_restrict_type) {
        Dwarf_Die nextDie;
        if (followTypeAttr(startDie, &nextDie)) {
            return unwrapToAggregateType(&nextDie, outAggDie, depth + 1);
        }
    }
    return false;
}

size_t computeTypeAlignment(Dwarf_Die* typeDie, int depth = 0);

void describeType(Dwarf_Die* typeDie, QString* outName, size_t* outSize, size_t* outAlign, int depth = 0) {
    if (!typeDie || depth > 16) {
        if (outName) *outName = QStringLiteral("void");
        if (outSize) *outSize = 0;
        if (outAlign) *outAlign = 1;
        return;
    }

    Dwarf_Word aggSize = 0;
    size_t sz = 0;
    if (dwarf_aggregate_size(typeDie, &aggSize) == 0) {
        sz = static_cast<size_t>(aggSize);
    } else if (const int bs = dwarf_bytesize(typeDie); bs > 0) {
        sz = static_cast<size_t>(bs);
    }

    const int tag = dwarf_tag(typeDie);
    QString name;
    if (tag == DW_TAG_pointer_type) {
        Dwarf_Die pointee;
        if (followTypeAttr(typeDie, &pointee)) {
            QString inner;
            describeType(&pointee, &inner, nullptr, nullptr, depth + 1);
            name = inner + QStringLiteral("*");
        } else {
            name = QStringLiteral("void*");
        }
        if (sz == 0) sz = sizeof(void*);
    } else if (tag == DW_TAG_reference_type || tag == DW_TAG_rvalue_reference_type) {
        Dwarf_Die target;
        if (followTypeAttr(typeDie, &target)) {
            QString inner;
            describeType(&target, &inner, nullptr, nullptr, depth + 1);
            name = inner + (tag == DW_TAG_rvalue_reference_type ? QStringLiteral("&&") : QStringLiteral("&"));
        } else {
            name = QStringLiteral("void&");
        }
        if (sz == 0) sz = sizeof(void*);
    } else if (tag == DW_TAG_const_type) {
        Dwarf_Die target;
        if (followTypeAttr(typeDie, &target)) {
            QString inner;
            describeType(&target, &inner, nullptr, nullptr, depth + 1);
            name = QStringLiteral("const ") + inner;
        } else {
            name = QStringLiteral("const void");
        }
    } else if (tag == DW_TAG_volatile_type) {
        Dwarf_Die target;
        if (followTypeAttr(typeDie, &target)) {
            QString inner;
            describeType(&target, &inner, nullptr, nullptr, depth + 1);
            name = QStringLiteral("volatile ") + inner;
        } else {
            name = QStringLiteral("volatile void");
        }
    } else if (tag == DW_TAG_array_type) {
        Dwarf_Die elemDie;
        QString elemName = QStringLiteral("byte");
        size_t elemSize = 1;
        if (followTypeAttr(typeDie, &elemDie)) {
            describeType(&elemDie, &elemName, &elemSize, nullptr, depth + 1);
        }
        QString dims;
        size_t totalElems = 1;
        bool hasDim = false;
        Dwarf_Die child;
        if (dwarf_child(typeDie, &child) == 0) {
            do {
                if (dwarf_tag(&child) == DW_TAG_subrange_type) {
                    uint64_t count = 0;
                    if (readUnsignedAttr(&child, DW_AT_count, &count)) {
                        dims += QStringLiteral("[%1]").arg(count);
                        totalElems *= static_cast<size_t>(count);
                        hasDim = true;
                    } else if (readUnsignedAttr(&child, DW_AT_upper_bound, &count)) {
                        dims += QStringLiteral("[%1]").arg(count + 1);
                        totalElems *= static_cast<size_t>(count + 1);
                        hasDim = true;
                    }
                }
            } while (dwarf_siblingof(&child, &child) == 0);
        }
        name = elemName + (hasDim ? dims : QStringLiteral("[]"));
        if (sz == 0 && hasDim) sz = elemSize * totalElems;
    } else {
        name = resolveDieName(typeDie);
        if (name.isEmpty()) {
            if (tag == DW_TAG_structure_type) name = QStringLiteral("struct <anon>");
            else if (tag == DW_TAG_class_type) name = QStringLiteral("class <anon>");
            else if (tag == DW_TAG_union_type) name = QStringLiteral("union <anon>");
            else if (tag == DW_TAG_enumeration_type) name = QStringLiteral("enum <anon>");
            else name = QStringLiteral("unknown");
        }
    }

    if (outName) *outName = name;
    if (outSize) *outSize = sz;
    if (outAlign) *outAlign = computeTypeAlignment(typeDie, depth);
}

size_t computeTypeAlignment(Dwarf_Die* typeDie, int depth) {
    if (!typeDie || depth > 16) return 1;
    uint64_t explicitAlign = 0;
    if (readUnsignedAttr(typeDie, DW_AT_alignment, &explicitAlign) && explicitAlign > 0) {
        return static_cast<size_t>(explicitAlign);
    }
    const int tag = dwarf_tag(typeDie);
    if (tag == DW_TAG_pointer_type || tag == DW_TAG_reference_type || tag == DW_TAG_rvalue_reference_type) {
        return sizeof(void*);
    }
    if (tag == DW_TAG_const_type || tag == DW_TAG_volatile_type ||
        tag == DW_TAG_restrict_type || tag == DW_TAG_typedef || tag == DW_TAG_array_type) {
        Dwarf_Die inner;
        if (followTypeAttr(typeDie, &inner)) return computeTypeAlignment(&inner, depth + 1);
    }
    if (tag == DW_TAG_structure_type || tag == DW_TAG_class_type || tag == DW_TAG_union_type) {
        size_t maxA = 1;
        Dwarf_Die child;
        if (dwarf_child(typeDie, &child) == 0) {
            do {
                const int ctag = dwarf_tag(&child);
                if (ctag == DW_TAG_member || ctag == DW_TAG_inheritance) {
                    if (ctag == DW_TAG_member && dwarf_hasattr(&child, DW_AT_declaration)) continue;
                    Dwarf_Die mType;
                    if (followTypeAttr(&child, &mType)) {
                        maxA = (std::max)(maxA, computeTypeAlignment(&mType, depth + 1));
                    }
                }
            } while (dwarf_siblingof(&child, &child) == 0);
        }
        return maxA;
    }
    const int bs = dwarf_bytesize(typeDie);
    if (bs >= 16) return 16;
    if (bs >= 8) return 8;
    if (bs >= 4) return 4;
    if (bs >= 2) return 2;
    return 1;
}

void collectAggregateMembers(Dwarf_Die* aggDie,
                             size_t baseOffset,
                             const QString& namePrefix,
                             std::vector<StructFieldLayout>& outFields,
                             int depth = 0) {
    if (!aggDie || depth > 12) return;
    const bool isUnion = (dwarf_tag(aggDie) == DW_TAG_union_type);
    uint64_t aggByteSize = 0;
    (void)readUnsignedAttr(aggDie, DW_AT_byte_size, &aggByteSize);
    Dwarf_Die child;
    if (dwarf_child(aggDie, &child) != 0) return;

    do {
        const int tag = dwarf_tag(&child);
        if (tag == DW_TAG_inheritance) {
            size_t inhOff = 0;
            if (!readMemberLocation(&child, false, &inhOff)) continue;
            Dwarf_Die baseType;
            Dwarf_Die baseAgg;
            if (followTypeAttr(&child, &baseType) && unwrapToAggregateType(&baseType, &baseAgg)) {
                collectAggregateMembers(&baseAgg, baseOffset + inhOff, namePrefix, outFields, depth + 1);
            }
            continue;
        }
        if (tag != DW_TAG_member) continue;
        // Skip static class members (declarations/external variables without instance offset).
        if (dwarf_hasattr(&child, DW_AT_declaration) || dwarf_hasattr(&child, DW_AT_external)) {
            if (!dwarf_hasattr(&child, DW_AT_data_member_location) &&
                !dwarf_hasattr(&child, DW_AT_data_bit_offset)) {
                continue;
            }
        }

        Dwarf_Die memberType;
        if (!followTypeAttr(&child, &memberType)) continue;

        QString fieldName = resolveDieName(&child);
        const bool isAnon = fieldName.isEmpty();

        uint64_t bitSize = 0;
        const bool hasBitSize = readUnsignedAttr(&child, DW_AT_bit_size, &bitSize) && bitSize > 0;
        uint64_t dataBitOff = 0;
        const bool hasDataBitOff = readUnsignedAttr(&child, DW_AT_data_bit_offset, &dataBitOff);
        uint64_t legacyBitOff = 0;
        const bool hasLegacyBitOff = readUnsignedAttr(&child, DW_AT_bit_offset, &legacyBitOff);
        size_t memberLoc = 0;
        const bool hasMemberLoc = readMemberLocation(&child, isUnion, &memberLoc);

        if (!hasDataBitOff && !hasMemberLoc) continue;

        // Flatten anonymous nested struct/union members directly into parent offset space.
        Dwarf_Die anonAgg;
        if (isAnon && !hasBitSize && unwrapToAggregateType(&memberType, &anonAgg)) {
            collectAggregateMembers(&anonAgg, baseOffset + memberLoc, namePrefix, outFields, depth + 1);
            continue;
        }

        StructFieldLayout f;
        f.name = namePrefix.isEmpty() ? (isAnon ? QStringLiteral("<anonymous>") : fieldName)
                                      : (namePrefix + QLatin1Char('.') + (isAnon ? QStringLiteral("<anonymous>") : fieldName));
        describeType(&memberType, &f.typeName, &f.byteSize, &f.alignment);

        if (f.name.startsWith(QStringLiteral("_vptr")) ||
            (dwarf_hasattr(&child, DW_AT_artificial) && f.name.contains(QStringLiteral("vptr")))) {
            f.isVptr = true;
            f.alignment = std::max<size_t>(f.alignment, sizeof(void*));
        }

        if (hasBitSize) {
            const size_t unitSize = std::max<size_t>(1, f.byteSize);
            const uint64_t unitBits = static_cast<uint64_t>(unitSize) * 8ULL;
            if (bitSize == 0 || bitSize > unitBits || bitSize > 64ULL) continue;
            f.isBitfield = true;
            f.bitWidth = static_cast<int>(bitSize);
            if (hasDataBitOff) {
                uint64_t baseBits = 0, totalBits = 0;
                if (__builtin_mul_overflow(static_cast<uint64_t>(baseOffset), 8ULL, &baseBits) ||
                    __builtin_add_overflow(baseBits, dataBitOff, &totalBits)) continue;
                const uint64_t unitByteOff = (totalBits / unitBits) * unitSize;
                const uint64_t bitInUnit = totalBits - unitByteOff * 8ULL;
                if (bitInUnit + bitSize <= unitBits && (aggByteSize == 0 || unitByteOff + unitSize <= baseOffset + aggByteSize)) {
                    f.byteOffset = static_cast<size_t>(unitByteOff);
                    f.bitOffset = static_cast<int>(bitInUnit);
                    f.byteSize = unitSize;
                } else {
                    const uint64_t byteOff = totalBits / 8ULL;
                    const uint64_t bitOff = totalBits % 8ULL;
                    const uint64_t neededBytes = (bitOff + bitSize + 7ULL) / 8ULL;
                    if (aggByteSize > 0 && byteOff + neededBytes > baseOffset + aggByteSize) continue;
                    f.byteOffset = static_cast<size_t>(byteOff);
                    f.bitOffset = static_cast<int>(bitOff);
                    f.byteSize = static_cast<size_t>(neededBytes);
                }
            } else {
                f.byteOffset = baseOffset + memberLoc;
                if (hasLegacyBitOff) {
                    f.bitOffset = (legacyBitOff + bitSize <= unitBits) ? static_cast<int>(unitBits - legacyBitOff - bitSize) : 0;
                }
            }
        } else {
            f.byteOffset = baseOffset + memberLoc;
        }

        outFields.push_back(std::move(f));
    } while (dwarf_siblingof(&child, &child) == 0);
}

bool findNamedAggregateInDie(Dwarf_Die* parentDie,
                             const QString& targetName,
                             const QString& scopePrefix,
                             Dwarf_Die* outDie,
                             int depth = 0) {
    if (!parentDie || !outDie || depth > 16) return false;
    Dwarf_Die child;
    if (dwarf_child(parentDie, &child) != 0) return false;

    do {
        const int tag = dwarf_tag(&child);
        const QString dieName = resolveDieName(&child);
        const QString qualifiedName = (!scopePrefix.isEmpty() && !dieName.isEmpty())
                                          ? (scopePrefix + QStringLiteral("::") + dieName)
                                          : dieName;
        const bool nameMatches = !dieName.isEmpty() &&
                                 (dieName == targetName || qualifiedName == targetName);

        if (nameMatches && (tag == DW_TAG_structure_type || tag == DW_TAG_class_type ||
                            tag == DW_TAG_union_type || tag == DW_TAG_typedef)) {
            Dwarf_Die aggDie;
            if (unwrapToAggregateType(&child, &aggDie)) {
                *outDie = aggDie;
                return true;
            }
        }

        if (tag == DW_TAG_namespace || tag == DW_TAG_structure_type ||
            tag == DW_TAG_class_type || tag == DW_TAG_subprogram || tag == DW_TAG_lexical_block) {
            const QString nextScope = (tag == DW_TAG_namespace || tag == DW_TAG_structure_type || tag == DW_TAG_class_type)
                                          ? (qualifiedName.isEmpty() ? scopePrefix : qualifiedName)
                                          : scopePrefix;
            if (findNamedAggregateInDie(&child, targetName, nextScope, outDie, depth + 1)) {
                return true;
            }
        }
    } while (dwarf_siblingof(&child, &child) == 0);
    return false;
}
#endif

}  // namespace

LibdwDwarfReader::LibdwDwarfReader(const QString& binaryPath) {
    if (!binaryPath.isEmpty()) (void)open(binaryPath);
}

LibdwDwarfReader::~LibdwDwarfReader() { close(); }

LibdwDwarfReader::LibdwDwarfReader(LibdwDwarfReader&& other) noexcept
    : m_binaryPath(std::move(other.m_binaryPath)),
      m_dwfl(other.m_dwfl),
      m_module(other.m_module),
      m_dwarf(other.m_dwarf),
      m_bias(other.m_bias),
      m_valid(other.m_valid) {
    other.m_dwfl = nullptr;
    other.m_module = nullptr;
    other.m_dwarf = nullptr;
    other.m_bias = 0;
    other.m_valid = false;
}

LibdwDwarfReader& LibdwDwarfReader::operator=(LibdwDwarfReader&& other) noexcept {
    if (this != &other) {
        close();
        m_binaryPath = std::move(other.m_binaryPath);
        m_dwfl = other.m_dwfl;
        m_module = other.m_module;
        m_dwarf = other.m_dwarf;
        m_bias = other.m_bias;
        m_valid = other.m_valid;
        other.m_dwfl = nullptr;
        other.m_module = nullptr;
        other.m_dwarf = nullptr;
        other.m_bias = 0;
        other.m_valid = false;
    }
    return *this;
}

bool LibdwDwarfReader::isAvailable() noexcept {
    return GRIDLOCK_HAS_LIBDW != 0;
}

bool LibdwDwarfReader::open(const QString& binaryPath) {
    close();
#if GRIDLOCK_HAS_LIBDW
    const QFileInfo fi(binaryPath.trimmed());
    if (!fi.exists() || !fi.isFile()) return false;

    static const Dwfl_Callbacks kOfflineCallbacks = {
        dwfl_build_id_find_elf,
        dwfl_standard_find_debuginfo,
        dwfl_offline_section_address,
        nullptr
    };

    Dwfl* dwfl = dwfl_begin(&kOfflineCallbacks);
    if (!dwfl) return false;

    const QByteArray absUtf8 = fi.absoluteFilePath().toUtf8();
    const QByteArray nameUtf8 = fi.fileName().toUtf8();
    dwfl_report_begin(dwfl);
    Dwfl_Module* mod = dwfl_report_offline(dwfl, nameUtf8.constData(), absUtf8.constData(), -1);
    dwfl_report_end(dwfl, nullptr, nullptr);
    if (!mod) {
        dwfl_end(dwfl);
        return false;
    }

    Dwarf_Addr bias = 0;
    Dwarf* dbg = dwfl_module_getdwarf(mod, &bias);
    if (!dbg) {
        dwfl_end(dwfl);
        return false;
    }

    m_binaryPath = fi.absoluteFilePath();
    m_dwfl = dwfl;
    m_module = mod;
    m_dwarf = dbg;
    m_bias = static_cast<uint64_t>(bias);
    m_valid = true;
    return true;
#else
    Q_UNUSED(binaryPath);
    return false;
#endif
}

void LibdwDwarfReader::close() noexcept {
#if GRIDLOCK_HAS_LIBDW
    if (m_dwfl) {
        dwfl_end(static_cast<Dwfl*>(m_dwfl));
    }
#endif
    m_dwfl = nullptr;
    m_module = nullptr;
    m_dwarf = nullptr;
    m_bias = 0;
    m_valid = false;
    m_binaryPath.clear();
}

DwarfLineEntry LibdwDwarfReader::addressToLine(uint64_t address) const {
    DwarfLineEntry out;
#if GRIDLOCK_HAS_LIBDW
    if (!m_valid || !m_module || address == 0ULL) return out;
    auto* mod = static_cast<Dwfl_Module*>(m_module);
    Dwfl_Line* line = dwfl_module_getsrc(mod, static_cast<Dwarf_Addr>(address + m_bias));
    if (!line) return out;

    Dwarf_Addr lineAddr = 0;
    int lineNo = -1;
    int col = 0;
    const char* src = dwfl_lineinfo(line, &lineAddr, &lineNo, &col, nullptr, nullptr);
    if (!src || lineNo <= 0) return out;

    const char* compDir = dwfl_line_comp_dir(line);
    out.filePath = normalizeJoinedPath(compDir ? QString::fromUtf8(compDir) : QString(), src);
    out.line = lineNo;
    out.column = col;
    out.address = (static_cast<uint64_t>(lineAddr) >= m_bias)
                      ? (static_cast<uint64_t>(lineAddr) - m_bias)
                      : static_cast<uint64_t>(lineAddr);
#else
    Q_UNUSED(address);
#endif
    return out;
}

uint64_t LibdwDwarfReader::lineToAddress(const QString& filePath, int lineOneBased) const {
#if GRIDLOCK_HAS_LIBDW
    if (!m_valid || !m_dwarf || lineOneBased <= 0) return 0ULL;
    const QString cleaned = filePath.trimmed();
    if (cleaned.isEmpty()) return 0ULL;
    const QFileInfo queryFi(cleaned);
    const QString queryAbs = queryFi.exists() ? queryFi.canonicalFilePath().toLower()
                                              : queryFi.absoluteFilePath().toLower();
    const QString queryBase = queryFi.fileName().toLower();

    auto* dbg = static_cast<Dwarf*>(m_dwarf);
    Dwarf_Off off = 0;
    Dwarf_Off nextOff = 0;
    size_t hdrSize = 0;
    uint64_t exactAddr = 0ULL;
    uint64_t nearestAddr = 0ULL;
    int nearestLine = -1;

    while (dwarf_nextcu(dbg, off, &nextOff, &hdrSize, nullptr, nullptr, nullptr) == 0) {
        Dwarf_Die cuDie;
        if (dwarf_offdie(dbg, off + hdrSize, &cuDie) != nullptr) {
            const QString compDir = readCompDir(&cuDie);
            Dwarf_Lines* lines = nullptr;
            size_t nlines = 0;
            if (dwarf_getsrclines(&cuDie, &lines, &nlines) == 0 && lines) {
                for (size_t i = 0; i < nlines; ++i) {
                    Dwarf_Line* l = dwarf_onesrcline(lines, i);
                    if (!l) continue;
                    int ln = 0;
                    Dwarf_Addr addr = 0;
                    if (dwarf_lineno(l, &ln) != 0 || ln <= 0 || dwarf_lineaddr(l, &addr) != 0 || addr == 0) {
                        continue;
                    }
                    const char* rawSrc = dwarf_linesrc(l, nullptr, nullptr);
                    if (!rawSrc || rawSrc[0] == '\0') continue;
                    const QString fullPath = normalizeJoinedPath(compDir, rawSrc);
                    const QString normFull = fullPath.toLower();
                    const QString normBase = QFileInfo(fullPath).fileName().toLower();
                    if (normFull != queryAbs && normBase != queryBase) continue;

                    if (ln == lineOneBased) {
                        if (exactAddr == 0ULL || static_cast<uint64_t>(addr) < exactAddr) {
                            exactAddr = static_cast<uint64_t>(addr);
                        }
                    } else if (ln > lineOneBased && (nearestLine < 0 || ln < nearestLine)) {
                        nearestLine = ln;
                        nearestAddr = static_cast<uint64_t>(addr);
                    }
                }
            }
        }
        off = nextOff;
    }
    return (exactAddr != 0ULL) ? exactAddr : nearestAddr;
#else
    Q_UNUSED(filePath);
    Q_UNUSED(lineOneBased);
    return 0ULL;
#endif
}

QVector<DwarfLineEntry> LibdwDwarfReader::collectAllLineEntries() const {
    QVector<DwarfLineEntry> entries;
#if GRIDLOCK_HAS_LIBDW
    if (!m_valid || !m_dwarf) return entries;
    auto* dbg = static_cast<Dwarf*>(m_dwarf);
    Dwarf_Off off = 0;
    Dwarf_Off nextOff = 0;
    size_t hdrSize = 0;

    while (dwarf_nextcu(dbg, off, &nextOff, &hdrSize, nullptr, nullptr, nullptr) == 0) {
        Dwarf_Die cuDie;
        if (dwarf_offdie(dbg, off + hdrSize, &cuDie) != nullptr) {
            const QString compDir = readCompDir(&cuDie);
            Dwarf_Lines* lines = nullptr;
            size_t nlines = 0;
            if (dwarf_getsrclines(&cuDie, &lines, &nlines) == 0 && lines) {
                entries.reserve(entries.size() + static_cast<int>(nlines));
                for (size_t i = 0; i < nlines; ++i) {
                    Dwarf_Line* l = dwarf_onesrcline(lines, i);
                    if (!l) continue;
                    int ln = 0;
                    int col = 0;
                    Dwarf_Addr addr = 0;
                    if (dwarf_lineno(l, &ln) != 0 || ln <= 0 || dwarf_lineaddr(l, &addr) != 0 || addr == 0) {
                        continue;
                    }
                    (void)dwarf_linecol(l, &col);
                    const char* rawSrc = dwarf_linesrc(l, nullptr, nullptr);
                    if (!rawSrc || rawSrc[0] == '\0') continue;
                    const QString fullPath = normalizeJoinedPath(compDir, rawSrc);
                    if (fullPath.startsWith(QStringLiteral("/usr/include")) ||
                        fullPath.startsWith(QStringLiteral("/usr/lib"))) {
                        continue;
                    }
                    entries.append(DwarfLineEntry{fullPath, ln, col, static_cast<uint64_t>(addr)});
                }
            }
        }
        off = nextOff;
    }
#endif
    return entries;
}

QVector<DwarfInlineFrame> LibdwDwarfReader::inlineChainAtAddress(uint64_t address) const {
    QVector<DwarfInlineFrame> chain;
#if GRIDLOCK_HAS_LIBDW
    if (!m_valid || !m_dwarf || address == 0ULL) return chain;
    auto* dbg = static_cast<Dwarf*>(m_dwarf);
    Dwarf_Die cuDie;
    if (dwarf_addrdie(dbg, static_cast<Dwarf_Addr>(address), &cuDie) == nullptr) {
        return chain;
    }

    Dwarf_Die* rawScopes = nullptr;
    const int nScopes = dwarf_getscopes(&cuDie, static_cast<Dwarf_Addr>(address), &rawScopes);
    std::unique_ptr<Dwarf_Die, FreeDeleter> scopesGuard(rawScopes);
    if (nScopes <= 0 || !rawScopes) return chain;

    // dwarf_getscopes() follows DW_AT_abstract_origin out of concrete inlined
    // call sites (for lexical variable lookup). Walk concrete parent DIEs via
    // dwarf_getscopes_die() from the innermost DIE to recover the full inline
    // call chain plus enclosing concrete DW_TAG_subprogram.
    Dwarf_Die* concreteScopes = nullptr;
    const int nConcrete = dwarf_getscopes_die(&rawScopes[0], &concreteScopes);
    std::unique_ptr<Dwarf_Die, FreeDeleter> concreteGuard(concreteScopes);
    Dwarf_Die* walkScopes = (nConcrete > 0 && concreteScopes) ? concreteScopes : rawScopes;
    const int walkCount = (nConcrete > 0 && concreteScopes) ? nConcrete : nScopes;

    Dwarf_Files* cuFiles = nullptr;
    size_t cuFileCount = 0;
    (void)dwarf_getsrcfiles(&cuDie, &cuFiles, &cuFileCount);
    const QString compDir = readCompDir(&cuDie);

    for (int i = 0; i < walkCount; ++i) {
        Dwarf_Die* die = &walkScopes[i];
        const int tag = dwarf_tag(die);
        if (tag != DW_TAG_inlined_subroutine && tag != DW_TAG_subprogram) continue;

        DwarfInlineFrame frame;
        frame.functionName = resolveDieName(die);
        frame.isInlined = (tag == DW_TAG_inlined_subroutine);

        Dwarf_Addr lo = 0;
        Dwarf_Addr hi = 0;
        if (dwarf_lowpc(die, &lo) == 0) frame.lowPc = static_cast<uint64_t>(lo);
        if (dwarf_highpc(die, &hi) == 0) frame.highPc = static_cast<uint64_t>(hi);

        if (frame.isInlined) {
            uint64_t callLine = 0;
            if (readUnsignedAttr(die, DW_AT_call_line, &callLine)) {
                frame.callLine = static_cast<int>(callLine);
            }
            uint64_t callFileIdx = 0;
            if (cuFiles && readUnsignedAttr(die, DW_AT_call_file, &callFileIdx) && callFileIdx < cuFileCount) {
                if (const char* cf = dwarf_filesrc(cuFiles, callFileIdx, nullptr, nullptr)) {
                    frame.callFile = normalizeJoinedPath(compDir, cf);
                }
            }
        }
        chain.append(std::move(frame));
    }
#else
    Q_UNUSED(address);
#endif
    return chain;
}

DwarfStructRawLayout LibdwDwarfReader::inspectStructLayout(const QString& typeName) const {
    DwarfStructRawLayout out;
    QString clean = typeName.trimmed();
    for (const QString& prefix : {QStringLiteral("const "), QStringLiteral("struct "),
                                  QStringLiteral("class "), QStringLiteral("union ")}) {
        if (clean.startsWith(prefix)) clean = clean.mid(prefix.size()).trimmed();
    }
    out.structName = clean;

#if GRIDLOCK_HAS_LIBDW
    if (!m_valid || !m_dwarf) {
        out.errorMessage = QStringLiteral("No DWARF debug info available in '%1'.").arg(m_binaryPath);
        return out;
    }
    if (clean.isEmpty()) {
        out.errorMessage = QStringLiteral("Struct name must not be empty.");
        return out;
    }

    auto* dbg = static_cast<Dwarf*>(m_dwarf);
    Dwarf_Off off = 0;
    Dwarf_Off nextOff = 0;
    size_t hdrSize = 0;
    Dwarf_Die matchedDie;
    bool found = false;

    while (!found && dwarf_nextcu(dbg, off, &nextOff, &hdrSize, nullptr, nullptr, nullptr) == 0) {
        Dwarf_Die cuDie;
        if (dwarf_offdie(dbg, off + hdrSize, &cuDie) != nullptr) {
            if (findNamedAggregateInDie(&cuDie, clean, QString(), &matchedDie)) {
                found = true;
                break;
            }
        }
        off = nextOff;
    }

    if (!found) {
        out.errorMessage = QStringLiteral("Type '%1' not found in DWARF .debug_info.").arg(clean);
        return out;
    }

    const int bs = dwarf_bytesize(&matchedDie);
    out.totalSize = (bs > 0) ? static_cast<size_t>(bs) : 0;
    out.alignment = computeTypeAlignment(&matchedDie);
    out.isUnion = (dwarf_tag(&matchedDie) == DW_TAG_union_type);
    collectAggregateMembers(&matchedDie, 0, QString(), out.fields);
    if (out.fields.empty()) {
        out.errorMessage = QStringLiteral("No member fields found for type '%1' in DWARF .debug_info.").arg(clean);
    }
#else
    out.errorMessage = QStringLiteral("libdw support is disabled in this build.");
#endif
    return out;
}

}  // namespace gridlock::core::hpc
