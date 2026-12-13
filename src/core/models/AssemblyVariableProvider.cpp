/**
 * @file AssemblyVariableProvider.cpp
 * @brief Implementation of `[Registers & ELF Symbols]` variable-tree population and ELF symbol caching.
 */

#include "AssemblyVariableProvider.hpp"

#include <algorithm>
#include <cstring>

#include <QHash>

namespace gridlock::models {

namespace {

using core::hpc::CpuArch;
using core::hpc::RegisterCatalog;

bool is32BitArch(CpuArch arch) noexcept {
    return arch == CpuArch::X86_32 || arch == CpuArch::Arm32;
}

uint64_t decodeLittleEndianWord(const QByteArray& bytes, int offset, int width) {
    if (offset < 0 || width <= 0 || offset + width > bytes.size()) return 0ULL;
    uint64_t out = 0ULL;
    const int n = (std::min)(width, 8);
    std::memcpy(&out, bytes.constData() + offset, static_cast<size_t>(n));
    return out;
}

QString formatHexAddress(uint64_t addr, bool is32Bit) {
    const int digits = is32Bit ? 8 : (addr > 0xFFFFFFFFULL ? 16 : 8);
    return QStringLiteral("0x%1").arg(addr, digits, 16, QLatin1Char('0'));
}

QString typedDereferenceExpr(uint64_t addr, int byteWidth) {
    const QString addrHex = QStringLiteral("0x%1").arg(addr, 0, 16);
    switch (byteWidth) {
        case 1: return QStringLiteral("*(uint8_t*)%1").arg(addrHex);
        case 2: return QStringLiteral("*(uint16_t*)%1").arg(addrHex);
        case 4: return QStringLiteral("*(uint32_t*)%1").arg(addrHex);
        default: return QStringLiteral("*(uint64_t*)%1").arg(addrHex);
    }
}

QString stackSlotWatchExpr(const QString& spRegExpr, int byteOffset, bool is32Bit) {
    const QString castPrefix = is32Bit ? QStringLiteral("*(uint32_t*)") : QStringLiteral("*(uint64_t*)");
    if (byteOffset == 0) {
        return QStringLiteral("%1(%2)").arg(castPrefix, spRegExpr);
    }
    return QStringLiteral("%1(%2 + %3)").arg(castPrefix, spRegExpr).arg(byteOffset);
}

bool isFlagRegisterName(const QString& regLower) {
    return regLower == QLatin1String("eflags") || regLower == QLatin1String("rflags") ||
           regLower == QLatin1String("cpsr") || regLower == QLatin1String("nzcv") ||
           regLower == QLatin1String("fcsr");
}

bool isCodePointerRegisterName(const QString& regLower) {
    return regLower == QLatin1String("rip") || regLower == QLatin1String("eip") ||
           regLower == QLatin1String("pc") || regLower == QLatin1String("lr") ||
           regLower == QLatin1String("ra") || regLower == QLatin1String("x30");
}

}  // namespace

QStringList AssemblyVariableProvider::coreRegistersForArch(CpuArch arch) {
    switch (arch) {
        case CpuArch::X86_64:
            return {QStringLiteral("rax"), QStringLiteral("rbx"), QStringLiteral("rcx"), QStringLiteral("rdx"),
                    QStringLiteral("rsi"), QStringLiteral("rdi"), QStringLiteral("rbp"), QStringLiteral("rsp"),
                    QStringLiteral("r8"),  QStringLiteral("r9"),  QStringLiteral("r10"), QStringLiteral("r11"),
                    QStringLiteral("r12"), QStringLiteral("r13"), QStringLiteral("r14"), QStringLiteral("r15"),
                    QStringLiteral("rip"), QStringLiteral("eflags"), QStringLiteral("rflags")};
        case CpuArch::X86_32:
            return {QStringLiteral("eax"), QStringLiteral("ebx"), QStringLiteral("ecx"), QStringLiteral("edx"),
                    QStringLiteral("esi"), QStringLiteral("edi"), QStringLiteral("ebp"), QStringLiteral("esp"),
                    QStringLiteral("eip"), QStringLiteral("eflags")};
        case CpuArch::AArch64: {
            QStringList regs;
            regs.reserve(35);
            for (int i = 0; i <= 30; ++i) regs.append(QStringLiteral("x%1").arg(i));
            regs << QStringLiteral("sp") << QStringLiteral("pc") << QStringLiteral("cpsr") << QStringLiteral("nzcv");
            return regs;
        }
        case CpuArch::Arm32: {
            QStringList regs;
            regs.reserve(20);
            for (int i = 0; i <= 15; ++i) regs.append(QStringLiteral("r%1").arg(i));
            regs << QStringLiteral("sp") << QStringLiteral("lr") << QStringLiteral("pc") << QStringLiteral("cpsr");
            return regs;
        }
        case CpuArch::RiscV64:
            return {QStringLiteral("ra"), QStringLiteral("sp"), QStringLiteral("gp"), QStringLiteral("tp"),
                    QStringLiteral("t0"), QStringLiteral("t1"), QStringLiteral("t2"), QStringLiteral("s0"),
                    QStringLiteral("s1"), QStringLiteral("a0"), QStringLiteral("a1"), QStringLiteral("a2"),
                    QStringLiteral("a3"), QStringLiteral("a4"), QStringLiteral("a5"), QStringLiteral("a6"),
                    QStringLiteral("a7"), QStringLiteral("pc"), QStringLiteral("fcsr")};
        case CpuArch::Unknown:
            break;
    }
    return {};
}

QString AssemblyVariableProvider::formatRegisterValue(uint64_t value, bool is32Bit, const QString& symbolized) {
    QString base;
    if (is32Bit) {
        const uint32_t u32 = static_cast<uint32_t>(value & 0xFFFFFFFFULL);
        const int32_t s32 = static_cast<int32_t>(u32);
        if (s32 < 0) {
            base = QStringLiteral("0x%1 (%2 / %3u)").arg(u32, 8, 16, QLatin1Char('0')).arg(s32).arg(u32);
        } else {
            base = QStringLiteral("0x%1 (%2)").arg(u32, 8, 16, QLatin1Char('0')).arg(u32);
        }
    } else {
        const int64_t s64 = static_cast<int64_t>(value);
        if (s64 < 0) {
            base = QStringLiteral("0x%1 (%2 / %3u)").arg(value, 16, 16, QLatin1Char('0')).arg(s64).arg(value);
        } else {
            base = QStringLiteral("0x%1 (%2)").arg(value, 16, 16, QLatin1Char('0')).arg(value);
        }
    }
    if (!symbolized.isEmpty()) {
        base += QStringLiteral("  <%1>").arg(symbolized);
    }
    return base;
}

void AssemblyVariableProvider::invalidateCache() {
    m_cachedBinaryPath.clear();
    m_cachedBinaryMtimeMs = 0;
    m_cachedInspectorPtr = nullptr;
    m_cachedRawSymbolCount = -1;
    m_cachedDataSymbols.clear();
}

const QVector<core::ElfSymbolInfo>& AssemblyVariableProvider::cachedDataSymbols(
    const core::ElfBinaryInspector* inspector,
    int* totalCountOut) {
    static const QVector<core::ElfSymbolInfo> kEmpty;
    if (!inspector || !inspector->isValid()) {
        if (totalCountOut) *totalCountOut = 0;
        return kEmpty;
    }

    const QString path = inspector->filePath();
    const qint64 mtimeMs = inspector->binaryMtimeMs();
    const int rawCount = inspector->dataSymbols().size();

    const bool pathMatch = !path.isEmpty() && path == m_cachedBinaryPath && mtimeMs == m_cachedBinaryMtimeMs;
    const bool memMatch = path.isEmpty() && m_cachedBinaryPath.isEmpty() &&
                          inspector == m_cachedInspectorPtr && rawCount == m_cachedRawSymbolCount;
    if ((pathMatch || memMatch) && m_cachedRawSymbolCount >= 0) {
        ++m_cacheHits;
        if (totalCountOut) *totalCountOut = m_cachedDataSymbols.size();
        return m_cachedDataSymbols;
    }

    ++m_cacheMisses;
    m_cachedBinaryPath = path;
    m_cachedBinaryMtimeMs = mtimeMs;
    m_cachedInspectorPtr = inspector;
    m_cachedRawSymbolCount = rawCount;
    m_cachedDataSymbols.clear();
    m_cachedDataSymbols.reserve(rawCount);
    for (const auto& sym : inspector->dataSymbols()) {
        m_cachedDataSymbols.append(sym);
    }
    if (totalCountOut) *totalCountOut = m_cachedDataSymbols.size();
    return m_cachedDataSymbols;
}

std::unique_ptr<VariableNode> AssemblyVariableProvider::buildSyntheticRoot(
    const AssemblyInspectionContext& ctx,
    VariableNode* modelRoot) {
    // Resolve architecture from explicit context, registers, or ELF e_machine.
    CpuArch arch = ctx.arch;
    if (arch == CpuArch::Unknown && !ctx.registers.isEmpty()) {
        QVector<QString> regNames;
        regNames.reserve(ctx.registers.size());
        for (const auto& p : ctx.registers) regNames.append(p.first);
        arch = RegisterCatalog::detectArchitecture(regNames);
    }
    if (arch == CpuArch::Unknown && ctx.elfInspector && ctx.elfInspector->isValid()) {
        arch = RegisterCatalog::architectureFromElfMachine(ctx.elfInspector->elfMachine());
    }

    const bool is32 = is32BitArch(arch);
    const int wordBytes = is32 ? 4 : 8;

    auto synthRoot = std::make_unique<VariableNode>(
        QString::fromLatin1(kSyntheticRootName),
        QStringLiteral("assembly"),
        QString(),
        QString(),
        0,
        0,
        modelRoot);
    synthRoot->isSynthetic = true;
    synthRoot->childrenLoaded = true;

    // Index normalized register names -> raw values for fast lookup.
    QHash<QString, QString> regMap;
    regMap.reserve(ctx.registers.size());
    for (const auto& p : ctx.registers) {
        const QString key = p.first.trimmed().toLower();
        if (!key.isEmpty()) regMap.insert(key, p.second.trimmed());
    }

    // 1. Core General-Purpose & Flag Registers (`Registers` child group).
    auto regsGroup = std::make_unique<VariableNode>(
        QString::fromLatin1(kRegistersGroupName),
        QStringLiteral("group"),
        QString(),
        QString(),
        0,
        0,
        synthRoot.get());
    regsGroup->isSynthetic = true;
    regsGroup->childrenLoaded = true;

    const QStringList canonicalRegs = coreRegistersForArch(arch);
    QList<std::pair<QString, QString>> selectedRegs;
    if (!canonicalRegs.isEmpty()) {
        for (const QString& rn : canonicalRegs) {
            const auto it = regMap.constFind(rn);
            if (it != regMap.constEnd()) {
                selectedRegs.append({rn, it.value()});
            }
        }
    }
    if (selectedRegs.isEmpty() && !ctx.registers.isEmpty()) {
        for (const auto& p : ctx.registers) {
            const QString key = p.first.trimmed().toLower();
            if (key.isEmpty() || RegisterCatalog::isVectorRegister(key, arch)) continue;
            selectedRegs.append({key, p.second.trimmed()});
            if (selectedRegs.size() >= 32) break;
        }
    }

    for (const auto& [regName, rawVal] : selectedRegs) {
        uint64_t parsed = 0ULL;
        const bool ok = RegisterCatalog::parseScalarValue(rawVal, &parsed);
        QString symName;
        if (ok && isCodePointerRegisterName(regName) && ctx.elfInspector && ctx.elfInspector->isValid()) {
            symName = ctx.elfInspector->symbolizeAddress(parsed);
        }
        const QString formattedVal = ok ? formatRegisterValue(parsed, is32, symName) : rawVal;
        const QString regType = isFlagRegisterName(regName)
                                    ? QStringLiteral("flags")
                                    : (is32 ? QStringLiteral("reg32") : QStringLiteral("reg64"));

        auto regNode = std::make_unique<VariableNode>(
            regName, regType, formattedVal, QString(), 0, 0, regsGroup.get());
        regNode->isSynthetic = true;
        regNode->childrenLoaded = true;
        regNode->watchExpression = QStringLiteral("$%1").arg(regName);
        if (ok && parsed >= 0x1000ULL) {
            regNode->memoryBaseAddress = static_cast<uintptr_t>(parsed);
        }
        regsGroup->children.push_back(std::move(regNode));
    }
    if (!regsGroup->children.empty()) {
        regsGroup->numChildren = static_cast<int>(regsGroup->children.size());
        regsGroup->value = QStringLiteral("%1 registers (%2)")
                               .arg(regsGroup->numChildren)
                               .arg(RegisterCatalog::architectureLabel(arch));
        synthRoot->children.push_back(std::move(regsGroup));
    }

    // 2. ELF Data Symbols (`ELF Symbols` child group, bounded to top 128).
    int totalElfDataSyms = 0;
    const auto& dataSyms = cachedDataSymbols(ctx.elfInspector, &totalElfDataSyms);
    if (!dataSyms.isEmpty()) {
        auto elfGroup = std::make_unique<VariableNode>(
            QString::fromLatin1(kElfSymbolsGroupName),
            QStringLiteral("group"),
            QString(),
            QString(),
            0,
            0,
            synthRoot.get());
        elfGroup->isSynthetic = true;
        elfGroup->childrenLoaded = true;

        const int showCount = (std::min)(static_cast<int>(dataSyms.size()), kMaxDisplayedElfDataSymbols);
        for (int i = 0; i < showCount; ++i) {
            const auto& sym = dataSyms[i];
            int previewBytes = wordBytes;
            if (sym.size == 1 || sym.size == 2 || sym.size == 4 || sym.size == 8) {
                previewBytes = static_cast<int>(sym.size);
            }

            QByteArray rawBytes;
            if (ctx.memoryReader && sym.address != 0ULL) {
                rawBytes = ctx.memoryReader(ctx.rankId, sym.address, previewBytes);
            }
            if (rawBytes.size() < previewBytes && ctx.elfInspector && ctx.elfInspector->isValid()) {
                rawBytes = ctx.elfInspector->readVirtualMemory(sym.address, static_cast<size_t>(previewBytes));
            }

            QString valStr = formatHexAddress(sym.address, is32);
            if (rawBytes.size() >= previewBytes) {
                const uint64_t wordVal = decodeLittleEndianWord(rawBytes, 0, previewBytes);
                valStr += QStringLiteral(" = 0x%1 (%2)")
                              .arg(wordVal, previewBytes * 2, 16, QLatin1Char('0'))
                              .arg(wordVal);
            }

            const QString secLabel = sym.sectionName.isEmpty() ? QStringLiteral("data") : sym.sectionName;
            const QString typeStr = (sym.size > 0ULL)
                                        ? QStringLiteral("elf %1 (%2 B)").arg(secLabel).arg(sym.size)
                                        : QStringLiteral("elf %1").arg(secLabel);

            auto symNode = std::make_unique<VariableNode>(
                sym.name, typeStr, valStr, QString(), 0, 0, elfGroup.get());
            symNode->isSynthetic = true;
            symNode->childrenLoaded = true;
            symNode->watchExpression = typedDereferenceExpr(sym.address, previewBytes);
            symNode->memoryBaseAddress = static_cast<uintptr_t>(sym.address);
            symNode->memoryAllocatedBytes = static_cast<size_t>(sym.size);
            elfGroup->children.push_back(std::move(symNode));
        }

        if (totalElfDataSyms > kMaxDisplayedElfDataSymbols) {
            const int remaining = totalElfDataSyms - kMaxDisplayedElfDataSymbols;
            auto noteNode = std::make_unique<VariableNode>(
                QStringLiteral("... (%1 more symbols)").arg(remaining),
                QStringLiteral("status"),
                QStringLiteral("Showing top %1 of %2 ELF data symbols; filter or inspect in MemView")
                    .arg(kMaxDisplayedElfDataSymbols)
                    .arg(totalElfDataSyms),
                QString(),
                0,
                0,
                elfGroup.get());
            noteNode->isSynthetic = true;
            noteNode->childrenLoaded = true;
            elfGroup->children.push_back(std::move(noteNode));
        }

        elfGroup->numChildren = static_cast<int>(elfGroup->children.size());
        elfGroup->value = (totalElfDataSyms > showCount)
                              ? QStringLiteral("%1 / %2 symbols").arg(showCount).arg(totalElfDataSyms)
                              : QStringLiteral("%1 symbols").arg(showCount);
        synthRoot->children.push_back(std::move(elfGroup));
    }

    // 3. Top-of-Stack Words (`Stack [$rsp / $esp / $sp]` child group).
    const QString spRegExpr = RegisterCatalog::stackPointerRegisterName(arch);
    QStringList spCandidates;
    if (arch == CpuArch::X86_64) {
        spCandidates = {QStringLiteral("rsp"), QStringLiteral("esp"), QStringLiteral("sp")};
    } else if (arch == CpuArch::X86_32) {
        spCandidates = {QStringLiteral("esp"), QStringLiteral("rsp"), QStringLiteral("sp")};
    } else if (arch == CpuArch::Arm32) {
        spCandidates = {QStringLiteral("sp"), QStringLiteral("r13")};
    } else {
        spCandidates = {QStringLiteral("sp"), QStringLiteral("rsp"), QStringLiteral("esp"), QStringLiteral("r13")};
    }

    uint64_t spAddr = 0ULL;
    for (const QString& cand : spCandidates) {
        const auto it = regMap.constFind(cand);
        if (it == regMap.constEnd()) continue;
        uint64_t parsed = 0ULL;
        if (RegisterCatalog::parseScalarValue(it.value(), &parsed) && parsed != 0ULL) {
            spAddr = parsed;
            break;
        }
    }

    if (spAddr != 0ULL) {
        const int totalStackBytes = kStackWordCount * wordBytes;
        QByteArray stackBytes;
        if (ctx.memoryReader) {
            stackBytes = ctx.memoryReader(ctx.rankId, spAddr, totalStackBytes);
        }
        if (stackBytes.size() < wordBytes && ctx.elfInspector && ctx.elfInspector->isValid()) {
            stackBytes = ctx.elfInspector->readVirtualMemory(spAddr, static_cast<size_t>(totalStackBytes));
        }

        auto stackGroup = std::make_unique<VariableNode>(
            QStringLiteral("Stack [%1]").arg(spRegExpr),
            QStringLiteral("group"),
            QStringLiteral("%1 (%2 words)").arg(formatHexAddress(spAddr, is32)).arg(kStackWordCount),
            QString(),
            0,
            0,
            synthRoot.get());
        stackGroup->isSynthetic = true;
        stackGroup->childrenLoaded = true;
        stackGroup->memoryBaseAddress = static_cast<uintptr_t>(spAddr);

        for (int slot = 0; slot < kStackWordCount; ++slot) {
            const int offset = slot * wordBytes;
            const uint64_t slotAddr = spAddr + static_cast<uint64_t>(offset);
            const QString slotName = QStringLiteral("[sp + 0x%1]").arg(offset, 2, 16, QLatin1Char('0'));
            QString slotVal;
            if (offset + wordBytes <= stackBytes.size()) {
                const uint64_t wordVal = decodeLittleEndianWord(stackBytes, offset, wordBytes);
                slotVal = QStringLiteral("0x%1").arg(wordVal, wordBytes * 2, 16, QLatin1Char('0'));
                if (ctx.elfInspector && ctx.elfInspector->isValid()) {
                    const QString sym = ctx.elfInspector->symbolizeAddress(wordVal);
                    if (!sym.isEmpty()) {
                        slotVal += QStringLiteral("  <%1>").arg(sym);
                    }
                }
            } else {
                slotVal = QStringLiteral("<unreadable @ %1>").arg(formatHexAddress(slotAddr, is32));
            }

            auto slotNode = std::make_unique<VariableNode>(
                slotName,
                is32 ? QStringLiteral("uint32_t (stack)") : QStringLiteral("uint64_t (stack)"),
                slotVal,
                QString(),
                0,
                0,
                stackGroup.get());
            slotNode->isSynthetic = true;
            slotNode->childrenLoaded = true;
            slotNode->watchExpression = stackSlotWatchExpr(spRegExpr, offset, is32);
            slotNode->memoryBaseAddress = static_cast<uintptr_t>(slotAddr);
            stackGroup->children.push_back(std::move(slotNode));
        }
        stackGroup->numChildren = static_cast<int>(stackGroup->children.size());
        synthRoot->children.push_back(std::move(stackGroup));
    }

    if (synthRoot->children.empty()) {
        return nullptr;
    }
    synthRoot->numChildren = static_cast<int>(synthRoot->children.size());
    synthRoot->value = QStringLiteral("%1 groups").arg(synthRoot->numChildren);
    return synthRoot;
}

}  // namespace gridlock::models
