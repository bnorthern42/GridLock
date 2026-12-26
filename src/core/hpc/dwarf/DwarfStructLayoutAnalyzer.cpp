/**
 * @file DwarfStructLayoutAnalyzer.cpp
 * @brief Implementation of DWARF struct layout, padding hole, 64-byte cache-line, and cast analysis.
 */

#include "DwarfStructLayoutAnalyzer.hpp"
#include "LibdwDwarfReader.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace gridlock::core::hpc {

namespace {

size_t alignUp(size_t value, size_t alignment) {
    if (alignment <= 1) return value;
    const size_t rem = value % alignment;
    return rem == 0 ? value : value + (alignment - rem);
}

size_t inferFieldAlignment(const StructFieldLayout& f) {
    if (f.alignment > 1) return f.alignment;
    if (f.isVptr || f.typeName.contains(QLatin1Char('*'))) return 8;
    const QString t = f.typeName.trimmed();
    if (t.contains(QLatin1Char('['))) {
        const QString base = t.left(t.indexOf(QLatin1Char('['))).trimmed();
        if (base == QStringLiteral("char") || base == QStringLiteral("unsigned char") ||
            base == QStringLiteral("signed char") || base == QStringLiteral("uint8_t") ||
            base == QStringLiteral("int8_t") || base == QStringLiteral("bool") ||
            base == QStringLiteral("std::byte")) {
            return 1;
        }
        if (base == QStringLiteral("short") || base == QStringLiteral("unsigned short") ||
            base == QStringLiteral("uint16_t") || base == QStringLiteral("int16_t")) {
            return 2;
        }
        if (base == QStringLiteral("int") || base == QStringLiteral("unsigned int") ||
            base == QStringLiteral("uint32_t") || base == QStringLiteral("int32_t") ||
            base == QStringLiteral("float")) {
            return 4;
        }
        return 8;
    }
    if (f.byteSize >= 8) return 8;
    if (f.byteSize >= 4) return 4;
    if (f.byteSize >= 2) return 2;
    return 1;
}

void stampCacheLines(StructFieldLayout* f) {
    if (!f) return;
    f->cacheLineStart = f->byteOffset / DwarfStructLayoutAnalyzer::kCacheLineBytes;
    const size_t lastByte = (f->byteSize > 0) ? (f->byteOffset + f->byteSize - 1) : f->byteOffset;
    f->cacheLineEnd = lastByte / DwarfStructLayoutAnalyzer::kCacheLineBytes;
    f->straddlesCacheLine = (f->byteSize > 0 && f->cacheLineEnd > f->cacheLineStart);
}

}  // namespace

StructLayoutReport DwarfStructLayoutAnalyzer::analyzeFromFields(
    const QString& structName,
    const std::vector<StructFieldLayout>& rawFields,
    size_t declaredTotalSize,
    size_t declaredAlign) {
    StructLayoutReport report;
    report.structName = structName.trimmed();
    if (rawFields.empty()) {
        report.errorMessage = QStringLiteral("No fields found for struct '%1'.").arg(report.structName);
        return report;
    }

    std::vector<StructFieldLayout> sorted;
    sorted.reserve(rawFields.size());
    size_t maxAlign = std::max<size_t>(1, declaredAlign);
    for (StructFieldLayout f : rawFields) {
        if (f.isPaddingHole) continue;
        if (f.name.startsWith(QStringLiteral("_vptr"))) f.isVptr = true;
        f.alignment = inferFieldAlignment(f);
        maxAlign = (std::max)(maxAlign, f.alignment);
        stampCacheLines(&f);
        sorted.push_back(std::move(f));
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const StructFieldLayout& a, const StructFieldLayout& b) {
        if (a.byteOffset != b.byteOffset) return a.byteOffset < b.byteOffset;
        return a.bitOffset < b.bitOffset;
    });

    report.naturalAlignment = maxAlign;
    size_t cursor = 0;
    size_t paddingBytes = 0;
    QHash<size_t, int> writableFieldsPerLine;
    bool anyStraddle = false;

    for (const StructFieldLayout& f : sorted) {
        if (f.byteOffset > cursor) {
            StructFieldLayout hole;
            hole.name = QStringLiteral("/* XXX %1-byte hole */").arg(f.byteOffset - cursor);
            hole.typeName = QStringLiteral("padding");
            hole.byteOffset = cursor;
            hole.byteSize = f.byteOffset - cursor;
            hole.alignment = 1;
            hole.isPaddingHole = true;
            stampCacheLines(&hole);
            paddingBytes += hole.byteSize;
            report.entries.push_back(std::move(hole));
        }
        report.entries.push_back(f);
        if (f.straddlesCacheLine) anyStraddle = true;
        if (!f.isVptr && !f.typeName.startsWith(QStringLiteral("const "))) {
            for (size_t cl = f.cacheLineStart; cl <= f.cacheLineEnd; ++cl) {
                writableFieldsPerLine[cl] += 1;
            }
        }
        const size_t endOff = f.byteOffset + f.byteSize;
        if (endOff > cursor) cursor = endOff;
    }

    const size_t inferredSize = alignUp(cursor, maxAlign);
    report.totalSize = (std::max)(declaredTotalSize, inferredSize);
    if (report.totalSize > cursor) {
        StructFieldLayout tail;
        tail.name = QStringLiteral("/* XXX %1-byte tail padding */").arg(report.totalSize - cursor);
        tail.typeName = QStringLiteral("padding");
        tail.byteOffset = cursor;
        tail.byteSize = report.totalSize - cursor;
        tail.alignment = 1;
        tail.isPaddingHole = true;
        stampCacheLines(&tail);
        paddingBytes += tail.byteSize;
        report.entries.push_back(std::move(tail));
    }

    report.totalPaddingBytes = paddingBytes;
    report.wastedPercent = (report.totalSize > 0)
                               ? (100.0 * static_cast<double>(paddingBytes) / static_cast<double>(report.totalSize))
                               : 0.0;
    report.cacheLineCount = (report.totalSize + kCacheLineBytes - 1) / kCacheLineBytes;
    bool sharedLine = false;
    for (auto it = writableFieldsPerLine.constBegin(); it != writableFieldsPerLine.constEnd(); ++it) {
        if (it.value() >= 2) {
            sharedLine = true;
            break;
        }
    }
    report.hasFalseSharingRisk = anyStraddle || sharedLine;

    // Greedy optimal field-reordering preview: pin vptr at offset 0, then sort by descending alignment & size.
    std::vector<StructFieldLayout> packCandidates = sorted;
    std::stable_sort(packCandidates.begin(), packCandidates.end(),
                     [](const StructFieldLayout& a, const StructFieldLayout& b) {
                         if (a.isVptr != b.isVptr) return a.isVptr;
                         if (a.alignment != b.alignment) return a.alignment > b.alignment;
                         return a.byteSize > b.byteSize;
                     });
    size_t packCursor = 0;
    for (const auto& f : packCandidates) {
        packCursor = alignUp(packCursor, f.alignment);
        report.packedOrder.push_back(PackedFieldPreview{f.name, f.typeName, packCursor, f.byteSize, f.alignment, f.isVptr});
        packCursor += f.byteSize;
    }
    report.packedSize = alignUp(packCursor, maxAlign);
    report.bytesSaved = (report.totalSize > report.packedSize) ? (report.totalSize - report.packedSize) : 0;
    return report;
}

StructLayoutReport DwarfStructLayoutAnalyzer::parseGdbPtypeOutput(const QString& structName,
                                                                  const QString& ptypeOutput) {
    std::vector<StructFieldLayout> fields;
    size_t totalSize = 0;

    static const QRegularExpression kFieldRe(
        QStringLiteral("^/\\*\\s*(\\d+)(?::\\s*(\\d+))?\\s*\\|\\s*(\\d+)\\s*\\*/\\s*(.+?);\\s*$"));
    static const QRegularExpression kTotalRe(
        QStringLiteral("total size \\(bytes\\):\\s*(\\d+)"));
    static const QRegularExpression kBitWidthRe(QStringLiteral(":\\s*(\\d+)$"));

    const QStringList lines = ptypeOutput.split(QLatin1Char('\n'));
    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (const auto tm = kTotalRe.match(line); tm.hasMatch()) {
            totalSize = tm.captured(1).toULongLong();
            continue;
        }
        const auto m = kFieldRe.match(line);
        if (!m.hasMatch()) continue;

        StructFieldLayout f;
        f.byteOffset = m.captured(1).toULongLong();
        if (!m.captured(2).isEmpty()) {
            f.isBitfield = true;
            f.bitOffset = m.captured(2).toInt();
        }
        f.byteSize = m.captured(3).toULongLong();

        QString decl = m.captured(4).trimmed();
        if (const auto bw = kBitWidthRe.match(decl); bw.hasMatch()) {
            f.isBitfield = true;
            f.bitWidth = bw.captured(1).toInt();
            decl = decl.left(bw.capturedStart()).trimmed();
        }
        // Split declaration into typeName and field name (handling array suffix `name[N]` and pointer `*name`).
        int arrayIdx = decl.indexOf(QLatin1Char('['));
        QString arraySuffix;
        if (arrayIdx > 0) {
            arraySuffix = decl.mid(arrayIdx).trimmed();
            decl = decl.left(arrayIdx).trimmed();
        }
        const int lastSep = (std::max)(decl.lastIndexOf(QLatin1Char(' ')), decl.lastIndexOf(QLatin1Char('*')));
        if (lastSep >= 0 && lastSep + 1 < decl.size()) {
            f.name = decl.mid(lastSep + 1).trimmed();
            f.typeName = decl.left(lastSep + 1).trimmed() + arraySuffix;
        } else {
            f.name = decl;
            f.typeName = QStringLiteral("unknown") + arraySuffix;
        }
        if (f.name.startsWith(QStringLiteral("_vptr"))) f.isVptr = true;
        fields.push_back(std::move(f));
    }
    return analyzeFromFields(structName, fields, totalSize, 0);
}

StructLayoutReport DwarfStructLayoutAnalyzer::analyzeStructFromBinary(const QString& binaryPath,
                                                                      const QString& typeName,
                                                                      std::chrono::milliseconds timeout,
                                                                      bool allowLibdw) {
    StructLayoutReport err;
    err.structName = typeName.trimmed();
    if (err.structName.isEmpty()) {
        err.errorMessage = QStringLiteral("Struct name must not be empty.");
        return err;
    }
    auto isSafeTypeChar = [](char16_t u) -> bool {
        if ((u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z') || (u >= u'0' && u <= u'9')) return true;
        return u == u'_' || u == u':' || u == u'<' || u == u'>' || u == u',' || u == u' ' ||
               u == u'*' || u == u'&' || u == u'[' || u == u']' || u == u'~';
    };
    bool validTypeName = !err.structName.startsWith(QLatin1Char('-')) && err.structName.size() <= 256;
    for (qsizetype i = 0; i < err.structName.size(); ++i) {
        if (!isSafeTypeChar(err.structName.at(i).unicode())) {
            validTypeName = false;
            break;
        }
    }
    if (!validTypeName) {
        err.errorMessage = QStringLiteral("Invalid C/C++ type identifier: '%1'.").arg(err.structName);
        return err;
    }
    const QFileInfo binInfo(binaryPath);
    if (!binInfo.exists() || !binInfo.isFile()) {
        err.errorMessage = QStringLiteral("Binary file does not exist: %1").arg(binaryPath);
        return err;
    }

    // Fast path: in-process elfutils libdw DWARF 4/5 .debug_info traversal (no GDB needed).
    if (allowLibdw && LibdwDwarfReader::isAvailable()) {
        LibdwDwarfReader reader(binInfo.absoluteFilePath());
        if (reader.isValid()) {
            const DwarfStructRawLayout raw = reader.inspectStructLayout(err.structName);
            if (raw.isValid()) {
                return analyzeFromFields(raw.structName, raw.fields, raw.totalSize, raw.alignment);
            }
        }
    }

    // Fallback path: batch GDB `ptype /o <StructType>`.
    const QString gdbPath = QStandardPaths::findExecutable(QStringLiteral("gdb"));
    if (gdbPath.isEmpty()) {
        err.errorMessage = QStringLiteral("gdb executable not found in PATH for DWARF struct inspection.");
        return err;
    }
    QProcess proc;
    QProcessEnvironment gdbEnv = QProcessEnvironment::systemEnvironment();
    if (gdbEnv.contains(QStringLiteral("LC_ALL"))) {
        if (!gdbEnv.contains(QStringLiteral("LC_CTYPE"))) {
            const QString lcAll = gdbEnv.value(QStringLiteral("LC_ALL"));
            if (!lcAll.isEmpty()) gdbEnv.insert(QStringLiteral("LC_CTYPE"), lcAll);
        }
        gdbEnv.remove(QStringLiteral("LC_ALL"));
    }
    gdbEnv.insert(QStringLiteral("LC_MESSAGES"), QStringLiteral("C"));
    gdbEnv.insert(QStringLiteral("LC_NUMERIC"), QStringLiteral("C"));
    proc.setProcessEnvironment(gdbEnv);
    proc.start(gdbPath, {QStringLiteral("-batch"), QStringLiteral("-nx"), QStringLiteral("-q"),
                         QStringLiteral("-iex"), QStringLiteral("set auto-load off"),
                         QStringLiteral("-ex"), QStringLiteral("ptype /o ") + err.structName,
                         QStringLiteral("--"), binInfo.absoluteFilePath()});
    const auto clamped = std::clamp(timeout, std::chrono::milliseconds(500), std::chrono::milliseconds(15000));
    if (!proc.waitForFinished(static_cast<int>(clamped / std::chrono::milliseconds(1)))) {
        proc.kill();
        (void)proc.waitForFinished(1000);
        err.errorMessage = QStringLiteral("Timed out inspecting struct '%1' via gdb.").arg(err.structName);
        return err;
    }
    const QString out = QString::fromUtf8(proc.readAllStandardOutput());
    StructLayoutReport rep = parseGdbPtypeOutput(err.structName, out);
    if (!rep.isValid() && rep.errorMessage.isEmpty()) {
        rep.errorMessage = QStringLiteral("Could not parse DWARF layout for '%1'.").arg(err.structName);
    }
    return rep;
}

StructLayoutReport DwarfStructLayoutAnalyzer::inspectBinaryStruct(const QString& binaryPath,
                                                                  const QString& structName,
                                                                  std::chrono::milliseconds timeout) {
    return analyzeStructFromBinary(binaryPath, structName, timeout, true);
}

QString DwarfStructLayoutAnalyzer::decodeFieldValue(const StructFieldLayout& field,
                                                    const QByteArray& rawBytes,
                                                    size_t baseOffset) {
    if (field.isPaddingHole) return QStringLiteral("<padding>");
    const size_t totalSize = static_cast<size_t>(std::max<qsizetype>(0, rawBytes.size()));
    if (field.byteSize == 0 || baseOffset > totalSize || field.byteOffset > totalSize - baseOffset ||
        field.byteSize > totalSize - baseOffset - field.byteOffset) {
        return QStringLiteral("<out of range>");
    }
    const size_t off = baseOffset + field.byteOffset;
    const char* ptr = rawBytes.constData() + off;
    const QString t = field.typeName.trimmed().toLower();
    if (field.isVptr || t.contains(QLatin1Char('*'))) {
        if (field.byteSize == 8) {
            uint64_t v = 0;
            std::memcpy(&v, ptr, 8);
            return QStringLiteral("0x%1").arg(v, 16, 16, QChar('0'));
        }
        if (field.byteSize == 4) {
            uint32_t v = 0;
            std::memcpy(&v, ptr, 4);
            return QStringLiteral("0x%1").arg(v, 8, 16, QChar('0'));
        }
    }
    if (field.isBitfield && field.bitWidth > 0 && field.byteSize > 0 && field.byteSize <= 8) {
        const int storageBits = static_cast<int>(field.byteSize) * 8;
        if (field.bitOffset < 0 || field.bitOffset >= storageBits) {
            return QStringLiteral("<out of range>");
        }
        uint64_t raw = 0;
        std::memcpy(&raw, ptr, field.byteSize);
        const int clampedWidth = (std::min)(field.bitWidth, storageBits - field.bitOffset);
        const uint64_t mask = (clampedWidth >= 64) ? ~uint64_t(0) : ((uint64_t(1) << clampedWidth) - 1ULL);
        const uint64_t bits = (raw >> static_cast<unsigned>(field.bitOffset)) & mask;
        if (t == QLatin1String("bool")) {
            return (bits != 0) ? QStringLiteral("true") : QStringLiteral("false");
        }
        return QStringLiteral("%1 (0x%2)").arg(bits).arg(bits, 0, 16);
    }
    if (t == QLatin1String("bool") && field.byteSize == 1) {
        return (static_cast<uint8_t>(*ptr) != 0) ? QStringLiteral("true") : QStringLiteral("false");
    }
    if (t == QLatin1String("float") && field.byteSize == 4) {
        float v = 0.0f;
        std::memcpy(&v, ptr, 4);
        return QString::number(v, 'g', 6);
    }
    if (t == QLatin1String("double") && field.byteSize == 8) {
        double v = 0.0;
        std::memcpy(&v, ptr, 8);
        return QString::number(v, 'g', 10);
    }
    const bool isUnsigned = t.contains(QStringLiteral("unsigned")) || t.startsWith(QStringLiteral("uint")) || t == QLatin1String("size_t");
    if (field.byteSize == 1) {
        return isUnsigned ? QString::number(static_cast<uint8_t>(*ptr))
                          : QString::number(static_cast<int8_t>(*ptr));
    }
    if (field.byteSize == 2) {
        if (isUnsigned) { uint16_t v = 0; std::memcpy(&v, ptr, 2); return QString::number(v); }
        int16_t v = 0; std::memcpy(&v, ptr, 2); return QString::number(v);
    }
    if (field.byteSize == 4) {
        if (isUnsigned) { uint32_t v = 0; std::memcpy(&v, ptr, 4); return QString::number(v); }
        int32_t v = 0; std::memcpy(&v, ptr, 4); return QString::number(v);
    }
    if (field.byteSize == 8) {
        if (isUnsigned) { uint64_t v = 0; std::memcpy(&v, ptr, 8); return QString::number(v); }
        int64_t v = 0; std::memcpy(&v, ptr, 8); return QString::number(v);
    }
    return QStringLiteral("0x") + QString::fromLatin1(rawBytes.mid(static_cast<int>(off), std::min<int>(static_cast<int>(field.byteSize), 8)).toHex());
}

bool DwarfStructLayoutAnalyzer::parseTypedCastExpression(const QString& expr,
                                                         QString* outTypeName,
                                                         uint64_t* outAddress) {
    static const QRegularExpression kCastRe(
        QStringLiteral("^\\(\\s*(?:const\\s+)?(?:struct\\s+|class\\s+)?([A-Za-z_][A-Za-z0-9_:]*)\\s*\\*\\s*\\)\\s*(0[xX][0-9a-fA-F]+)\\s*$"));
    const auto m = kCastRe.match(expr.trimmed());
    if (!m.hasMatch()) return false;
    bool ok = false;
    const uint64_t addr = m.captured(2).mid(2).toULongLong(&ok, 16);
    if (!ok) return false;
    if (outTypeName) *outTypeName = m.captured(1).trimmed();
    if (outAddress) *outAddress = addr;
    return true;
}

}  // namespace gridlock::core::hpc
