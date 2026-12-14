/// @file MpiDatatypeRegistry.cpp
/// @brief Derived `MPI_Datatype` registry, signature flattener/comparator, and binary payload preview decoder.

#include "core/mpi/MpiDatatypeRegistry.hpp"
#include "core/hpc/pmpi/GridlockPmpiShm.h"

#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cstring>
#include <limits>

namespace gridlock::core::mpi {

namespace {

constexpr int kMaxFlattenedPrefix = 512;
constexpr int kMaxSignatureLength = 256;
constexpr int kMaxStructFields = 64;

int clampI64ToInt(int64_t v) noexcept {
    if (v <= 0) return 0;
    if (v > static_cast<int64_t>((std::numeric_limits<int>::max)())) {
        return (std::numeric_limits<int>::max)();
    }
    return static_cast<int>(v);
}

QStringList splitTopLevelArgs(const QString& text) {
    QStringList parts;
    int depthParen = 0;
    int depthBrace = 0;
    int start = 0;
    for (int i = 0; i < text.size(); ++i) {
        const char16_t ch = text.at(i).unicode();
        if (ch == u'(') {
            ++depthParen;
        } else if (ch == u')') {
            if (depthParen > 0) --depthParen;
        } else if (ch == u'{') {
            ++depthBrace;
        } else if (ch == u'}') {
            if (depthBrace > 0) --depthBrace;
        } else if (ch == u',' && depthParen == 0 && depthBrace == 0) {
            parts.append(text.mid(start, i - start).trimmed());
            start = i + 1;
        }
    }
    if (start <= text.size()) {
        const QString tail = text.mid(start).trimmed();
        if (!tail.isEmpty()) parts.append(tail);
    }
    return parts;
}

void appendRepeated(MpiFlattenedSignature& dst, const MpiFlattenedSignature& unit, qint64 reps) {
    if (unit.overflowed) {
        dst.valid = false;
        dst.overflowed = true;
        return;
    }
    if (!unit.valid || reps <= 0 || unit.totalScalars <= 0) return;
    constexpr qint64 kMaxScalars = (std::numeric_limits<qint64>::max)();
    if (unit.totalScalars > kMaxScalars / reps) {
        dst.valid = false;
        dst.overflowed = true;
        return;
    }
    const qint64 delta = unit.totalScalars * reps;
    if (dst.totalScalars > kMaxScalars - delta) {
        dst.valid = false;
        dst.overflowed = true;
        return;
    }
    dst.valid = true;
    dst.totalScalars += delta;
    for (qint64 r = 0; r < reps && dst.prefix.size() < kMaxFlattenedPrefix; ++r) {
        for (const MpiPrimitiveScalar sc : unit.prefix) {
            if (dst.prefix.size() >= kMaxFlattenedPrefix) break;
            dst.prefix.append(sc);
        }
    }
}

MpiFlattenedSignature flattenOne(const QString& rawSig, int depth) {
    MpiFlattenedSignature out;
    if (depth > 8 || rawSig.size() > kMaxSignatureLength) return out;
    const QString sig = rawSig.trimmed();
    if (sig.isEmpty() || sig.compare(QStringLiteral("opaque"), Qt::CaseInsensitive) == 0) {
        return out;
    }

    const MpiPrimitiveScalar direct = MpiDatatypeRegistry::scalarFromName(sig);
    if (direct != MpiPrimitiveScalar::Unknown) {
        out.valid = true;
        out.totalScalars = 1;
        out.prefix.append(direct);
        return out;
    }

    if (sig.startsWith(QStringLiteral("struct{")) && sig.endsWith(QLatin1Char('}'))) {
        const QString inner = sig.mid(7, sig.size() - 8);
        const QStringList fields = splitTopLevelArgs(inner);
        if (fields.size() > kMaxStructFields) return MpiFlattenedSignature{};
        for (const QString& f : fields) {
            int mul = 1;
            QString base = f;
            const int starIdx = f.lastIndexOf(QLatin1Char('*'));
            if (starIdx > 0) {
                bool ok = false;
                const int parsed = f.mid(starIdx + 1).trimmed().toInt(&ok);
                if (ok && parsed > 0) {
                    mul = parsed;
                    base = f.left(starIdx).trimmed();
                }
            }
            const MpiFlattenedSignature sub = flattenOne(base, depth + 1);
            if (sub.overflowed) {
                MpiFlattenedSignature ov;
                ov.overflowed = true;
                return ov;
            }
            if (!sub.valid) return MpiFlattenedSignature{};
            appendRepeated(out, sub, mul);
            if (out.overflowed) return out;
        }
        return out;
    }

    const int openIdx = sig.indexOf(QLatin1Char('('));
    if (openIdx > 0 && sig.endsWith(QLatin1Char(')'))) {
        const QString ctor = sig.left(openIdx).trimmed().toLower();
        const QString inner = sig.mid(openIdx + 1, sig.size() - openIdx - 2);
        const QStringList args = splitTopLevelArgs(inner);
        if (ctor == QStringLiteral("contiguous") && args.size() == 2) {
            bool ok = false;
            const int count = args.at(0).toInt(&ok);
            const MpiFlattenedSignature sub = flattenOne(args.at(1), depth + 1);
            if (sub.overflowed) return sub;
            if (ok && count > 0 && sub.valid) {
                appendRepeated(out, sub, count);
            }
            return out;
        }
        if (ctor == QStringLiteral("vector") && args.size() == 4) {
            bool okC = false;
            bool okB = false;
            const int count = args.at(0).toInt(&okC);
            const int bl = args.at(1).toInt(&okB);
            const MpiFlattenedSignature sub = flattenOne(args.at(3), depth + 1);
            if (sub.overflowed) return sub;
            if (okC && okB && count > 0 && bl > 0 && sub.valid) {
                appendRepeated(out, sub, static_cast<qint64>(count) * static_cast<qint64>(bl));
            }
            return out;
        }
        if ((ctor == QStringLiteral("indexed") || ctor == QStringLiteral("subarray")) && args.size() == 2) {
            bool ok = false;
            const int total = args.at(0).toInt(&ok);
            const MpiFlattenedSignature sub = flattenOne(args.at(1), depth + 1);
            if (sub.overflowed) return sub;
            if (ok && total > 0 && sub.valid) {
                appendRepeated(out, sub, total);
            }
            return out;
        }
    }

    return out;
}

} // namespace

uint64_t MpiDatatypeRegistry::makeKey(int rank, uint64_t handle) noexcept {
    const uint64_t r = static_cast<uint64_t>(static_cast<uint32_t>(rank));
    return (r << 48) ^ (handle * 11400714819323198485ull) ^ handle;
}

void MpiDatatypeRegistry::upsertDatatype(const MpiDatatypeInfo& info) {
    m_typesByKey.insert(makeKey(info.rank, info.handle), info);
    for (qsizetype i = 0; i < m_orderedTypes.size(); ++i) {
        if (m_orderedTypes[i].rank == info.rank && m_orderedTypes[i].handle == info.handle) {
            m_orderedTypes[i] = info;
            return;
        }
    }
    m_orderedTypes.append(info);
}

void MpiDatatypeRegistry::clear() {
    m_typesByKey.clear();
    m_orderedTypes.clear();
}

void MpiDatatypeRegistry::registerContiguous(int rank,
                                             uint64_t handle,
                                             int count,
                                             const QString& oldSig,
                                             MpiPrimitiveScalar baseScalar,
                                             uint64_t oldSizeBytes) {
    MpiDatatypeInfo info;
    info.rank = rank;
    info.handle = handle;
    info.kind = MpiDatatypeKind::Contiguous;
    info.baseScalar = baseScalar;
    info.elementCount = (std::max)(1, count);
    info.sizeBytes = oldSizeBytes * static_cast<uint64_t>(info.elementCount);
    info.extentBytes = info.sizeBytes;
    info.signature = QStringLiteral("contiguous(%1,%2)").arg(info.elementCount).arg(oldSig);
    info.name = QStringLiteral("contiguous");
    info.fields.append(MpiTypeField{0, baseScalar, info.elementCount});
    upsertDatatype(info);
}

void MpiDatatypeRegistry::registerVector(int rank,
                                         uint64_t handle,
                                         int count,
                                         int blocklength,
                                         int stride,
                                         const QString& oldSig,
                                         MpiPrimitiveScalar baseScalar,
                                         uint64_t oldExtentBytes) {
    MpiDatatypeInfo info;
    info.rank = rank;
    info.handle = handle;
    info.kind = MpiDatatypeKind::Vector;
    info.baseScalar = baseScalar;
    const int safeCount = (std::max)(1, count);
    const int safeBl = (std::max)(1, blocklength);
    const int safeStride = (std::max)(1, stride);
    info.elementCount = clampI64ToInt(static_cast<int64_t>(safeCount) * static_cast<int64_t>(safeBl));
    info.sizeBytes = scalarByteSize(baseScalar) * static_cast<uint64_t>(info.elementCount);
    const uint64_t stepBytes = (oldExtentBytes > 0 ? oldExtentBytes : scalarByteSize(baseScalar));
    info.extentBytes = (static_cast<uint64_t>(safeCount - 1) * static_cast<uint64_t>(safeStride)
                        + static_cast<uint64_t>(safeBl)) * stepBytes;
    info.signature = QStringLiteral("vector(%1,%2,%3,%4)")
                         .arg(safeCount)
                         .arg(safeBl)
                         .arg(safeStride)
                         .arg(oldSig);
    info.name = QStringLiteral("vector");
    const int fieldBlocks = (std::min)(safeCount, static_cast<int>(GRIDLOCK_PMPI_MAX_TYPE_FIELDS));
    for (int b = 0; b < fieldBlocks; ++b) {
        MpiTypeField f;
        f.offsetBytes = static_cast<uint64_t>(b) * static_cast<uint64_t>(safeStride) * stepBytes;
        f.scalar = baseScalar;
        f.count = safeBl;
        info.fields.append(f);
    }
    upsertDatatype(info);
}

void MpiDatatypeRegistry::registerIndexed(int rank,
                                          uint64_t handle,
                                          const QVector<int>& blocklengths,
                                          const QVector<int>& displacements,
                                          const QString& oldSig,
                                          MpiPrimitiveScalar baseScalar,
                                          uint64_t oldExtentBytes) {
    MpiDatatypeInfo info;
    info.rank = rank;
    info.handle = handle;
    info.kind = MpiDatatypeKind::Indexed;
    info.baseScalar = baseScalar;
    const uint64_t stepBytes = (oldExtentBytes > 0 ? oldExtentBytes : scalarByteSize(baseScalar));
    int64_t total = 0;
    const int n = static_cast<int>((std::min)(blocklengths.size(), displacements.size()));
    for (int i = 0; i < n; ++i) {
        const int bl = (std::max)(0, blocklengths.at(i));
        total += static_cast<int64_t>(bl);
        if (i < static_cast<int>(GRIDLOCK_PMPI_MAX_TYPE_FIELDS)) {
            MpiTypeField f;
            f.offsetBytes = displacements.at(i) > 0
                                ? static_cast<uint64_t>(displacements.at(i)) * stepBytes
                                : 0u;
            f.scalar = baseScalar;
            f.count = bl;
            info.fields.append(f);
        }
    }
    info.elementCount = clampI64ToInt(total);
    info.sizeBytes = scalarByteSize(baseScalar) * static_cast<uint64_t>(info.elementCount);
    info.signature = QStringLiteral("indexed(%1,%2)").arg(info.elementCount).arg(oldSig);
    info.name = QStringLiteral("indexed");
    upsertDatatype(info);
}

void MpiDatatypeRegistry::registerStruct(int rank,
                                         uint64_t handle,
                                         const QVector<MpiTypeField>& fields,
                                         const QString& explicitSignature) {
    MpiDatatypeInfo info;
    info.rank = rank;
    info.handle = handle;
    info.kind = MpiDatatypeKind::Struct;
    info.fields = fields;
    int64_t total = 0;
    uint64_t sz = 0;
    uint64_t maxEnd = 0;
    QStringList parts;
    for (const MpiTypeField& f : fields) {
        const int cnt = (std::max)(1, f.count);
        total += static_cast<int64_t>(cnt);
        const uint64_t fBytes = scalarByteSize(f.scalar) * static_cast<uint64_t>(cnt);
        sz += fBytes;
        maxEnd = (std::max)(maxEnd, f.offsetBytes + fBytes);
        const QString sname = scalarName(f.scalar);
        parts.append(cnt > 1 ? QStringLiteral("%1*%2").arg(sname).arg(cnt) : sname);
    }
    info.elementCount = clampI64ToInt(total);
    info.sizeBytes = sz;
    info.extentBytes = maxEnd;
    info.signature = explicitSignature.isEmpty()
                         ? QStringLiteral("struct{%1}").arg(parts.join(QLatin1Char(',')))
                         : explicitSignature;
    info.name = QStringLiteral("struct");
    upsertDatatype(info);
}

void MpiDatatypeRegistry::registerSubarray(int rank,
                                           uint64_t handle,
                                           const QVector<int>& sizes,
                                           const QVector<int>& subsizes,
                                           const QVector<int>& starts,
                                           const QString& oldSig,
                                           MpiPrimitiveScalar baseScalar,
                                           uint64_t oldExtentBytes) {
    Q_UNUSED(sizes)
    Q_UNUSED(starts)
    MpiDatatypeInfo info;
    info.rank = rank;
    info.handle = handle;
    info.kind = MpiDatatypeKind::Subarray;
    info.baseScalar = baseScalar;
    int64_t total = 1;
    for (const int sub : subsizes) {
        const int64_t dim = static_cast<int64_t>((std::max)(1, sub));
        if (total > static_cast<int64_t>((std::numeric_limits<int>::max)()) / dim) {
            total = static_cast<int64_t>((std::numeric_limits<int>::max)());
            break;
        }
        total *= dim;
    }
    info.elementCount = clampI64ToInt(total);
    const uint64_t elemBytes = (oldExtentBytes > 0 ? oldExtentBytes : scalarByteSize(baseScalar));
    info.sizeBytes = elemBytes * static_cast<uint64_t>(info.elementCount);
    info.extentBytes = info.sizeBytes;
    info.signature = QStringLiteral("subarray(%1,%2)").arg(info.elementCount).arg(oldSig);
    info.name = QStringLiteral("subarray");
    info.fields.append(MpiTypeField{0, baseScalar, info.elementCount});
    upsertDatatype(info);
}

bool MpiDatatypeRegistry::commitDatatype(int rank,
                                         uint64_t handle,
                                         uint64_t sizeBytes,
                                         uint64_t extentBytes) {
    const uint64_t key = makeKey(rank, handle);
    auto it = m_typesByKey.find(key);
    if (it == m_typesByKey.end()) return false;
    it->committed = true;
    if (sizeBytes > 0) it->sizeBytes = sizeBytes;
    if (extentBytes > 0) it->extentBytes = extentBytes;
    for (MpiDatatypeInfo& item : m_orderedTypes) {
        if (item.rank == rank && item.handle == handle) {
            item.committed = true;
            if (sizeBytes > 0) item.sizeBytes = sizeBytes;
            if (extentBytes > 0) item.extentBytes = extentBytes;
        }
    }
    return true;
}

bool MpiDatatypeRegistry::freeDatatype(int rank, uint64_t handle) {
    const uint64_t key = makeKey(rank, handle);
    auto it = m_typesByKey.find(key);
    if (it == m_typesByKey.end()) return false;
    it->active = false;
    for (MpiDatatypeInfo& item : m_orderedTypes) {
        if (item.rank == rank && item.handle == handle) {
            item.active = false;
        }
    }
    return true;
}

void MpiDatatypeRegistry::ingestRankShmDtypes(int rank, const gridlock_pmpi_rank_shm_t& shm) {
    QSet<uint64_t> activeHandles;
    const uint32_t limit = (std::min)(shm.dtype_count, static_cast<uint32_t>(GRIDLOCK_PMPI_MAX_DTYPES));
    for (uint32_t i = 0; i < limit; ++i) {
        const gridlock_pmpi_dtype_entry_t& src = shm.dtypes[i];
        if (src.dtype_handle == 0) continue;
        MpiDatatypeInfo info;
        info.rank = rank;
        info.handle = src.dtype_handle;
        info.kind = static_cast<MpiDatatypeKind>(src.kind);
        info.baseScalar = static_cast<MpiPrimitiveScalar>(src.base_scalar);
        info.committed = (src.committed != 0);
        info.active = (src.active != 0);
        info.sizeBytes = src.type_size;
        info.extentBytes = src.extent;
        info.elementCount = src.elem_count;
        info.signature = QString::fromUtf8(src.sig_utf8, static_cast<int>(strnlen(src.sig_utf8, sizeof(src.sig_utf8))));
        info.name = QString::fromUtf8(src.name_utf8, static_cast<int>(strnlen(src.name_utf8, sizeof(src.name_utf8))));
        const uint32_t fc = (std::min)(src.field_count, static_cast<uint32_t>(GRIDLOCK_PMPI_MAX_TYPE_FIELDS));
        for (uint32_t f = 0; f < fc; ++f) {
            MpiTypeField tf;
            tf.offsetBytes = src.field_offsets[f];
            tf.scalar = static_cast<MpiPrimitiveScalar>(src.field_scalars[f]);
            tf.count = src.field_counts[f];
            info.fields.append(tf);
        }
        if (info.active) activeHandles.insert(info.handle);
        upsertDatatype(info);
    }
    // Deactivate handles previously seen on this rank whose SHM slots were freed/recycled.
    for (qsizetype i = 0; i < m_orderedTypes.size(); ++i) {
        if (m_orderedTypes[i].rank == rank && m_orderedTypes[i].active &&
            !activeHandles.contains(m_orderedTypes[i].handle)) {
            m_orderedTypes[i].active = false;
            const auto it = m_typesByKey.find(makeKey(rank, m_orderedTypes[i].handle));
            if (it != m_typesByKey.end()) it->active = false;
        }
    }
}

std::optional<MpiDatatypeInfo> MpiDatatypeRegistry::lookup(int rank, uint64_t handle) const {
    const auto it = m_typesByKey.constFind(makeKey(rank, handle));
    if (it == m_typesByKey.constEnd()) return std::nullopt;
    return it.value();
}

std::optional<MpiDatatypeInfo> MpiDatatypeRegistry::lookupBySignature(const QString& signature) const {
    if (signature.isEmpty()) return std::nullopt;
    for (const MpiDatatypeInfo& info : m_orderedTypes) {
        if (info.active && info.signature == signature) return info;
    }
    return std::nullopt;
}

QVector<MpiDatatypeInfo> MpiDatatypeRegistry::activeDatatypes(int rank) const {
    QVector<MpiDatatypeInfo> out;
    for (const MpiDatatypeInfo& info : m_orderedTypes) {
        if (!info.active) continue;
        if (rank >= 0 && info.rank != rank) continue;
        out.append(info);
    }
    return out;
}

MpiPrimitiveScalar MpiDatatypeRegistry::scalarFromName(const QString& name) {
    const QString k = name.trimmed().toLower();
    if (k == QStringLiteral("i8") || k == QStringLiteral("mpi_char") || k == QStringLiteral("mpi_int8_t")) {
        return MpiPrimitiveScalar::I8;
    }
    if (k == QStringLiteral("u8") || k == QStringLiteral("mpi_byte") || k == QStringLiteral("mpi_uint8_t")) {
        return MpiPrimitiveScalar::U8;
    }
    if (k == QStringLiteral("i16") || k == QStringLiteral("mpi_short") || k == QStringLiteral("mpi_int16_t")) {
        return MpiPrimitiveScalar::I16;
    }
    if (k == QStringLiteral("u16") || k == QStringLiteral("mpi_unsigned_short") || k == QStringLiteral("mpi_uint16_t")) {
        return MpiPrimitiveScalar::U16;
    }
    if (k == QStringLiteral("i32") || k == QStringLiteral("mpi_int") || k == QStringLiteral("mpi_int32_t")) {
        return MpiPrimitiveScalar::I32;
    }
    if (k == QStringLiteral("u32") || k == QStringLiteral("mpi_unsigned") || k == QStringLiteral("mpi_uint32_t")) {
        return MpiPrimitiveScalar::U32;
    }
    if (k == QStringLiteral("i64") || k == QStringLiteral("mpi_long") || k == QStringLiteral("mpi_long_long")
        || k == QStringLiteral("mpi_int64_t")) {
        return MpiPrimitiveScalar::I64;
    }
    if (k == QStringLiteral("u64") || k == QStringLiteral("mpi_unsigned_long")
        || k == QStringLiteral("mpi_unsigned_long_long") || k == QStringLiteral("mpi_uint64_t")) {
        return MpiPrimitiveScalar::U64;
    }
    if (k == QStringLiteral("f32") || k == QStringLiteral("mpi_float")) {
        return MpiPrimitiveScalar::F32;
    }
    if (k == QStringLiteral("f64") || k == QStringLiteral("mpi_double")) {
        return MpiPrimitiveScalar::F64;
    }
    return MpiPrimitiveScalar::Unknown;
}

QString MpiDatatypeRegistry::scalarName(MpiPrimitiveScalar scalar) {
    switch (scalar) {
        case MpiPrimitiveScalar::I8: return QStringLiteral("i8");
        case MpiPrimitiveScalar::U8: return QStringLiteral("u8");
        case MpiPrimitiveScalar::I16: return QStringLiteral("i16");
        case MpiPrimitiveScalar::U16: return QStringLiteral("u16");
        case MpiPrimitiveScalar::I32: return QStringLiteral("i32");
        case MpiPrimitiveScalar::U32: return QStringLiteral("u32");
        case MpiPrimitiveScalar::I64: return QStringLiteral("i64");
        case MpiPrimitiveScalar::U64: return QStringLiteral("u64");
        case MpiPrimitiveScalar::F32: return QStringLiteral("f32");
        case MpiPrimitiveScalar::F64: return QStringLiteral("f64");
        case MpiPrimitiveScalar::Unknown: break;
    }
    return QStringLiteral("opaque");
}

uint64_t MpiDatatypeRegistry::scalarByteSize(MpiPrimitiveScalar scalar) {
    switch (scalar) {
        case MpiPrimitiveScalar::I8:
        case MpiPrimitiveScalar::U8: return 1;
        case MpiPrimitiveScalar::I16:
        case MpiPrimitiveScalar::U16: return 2;
        case MpiPrimitiveScalar::I32:
        case MpiPrimitiveScalar::U32:
        case MpiPrimitiveScalar::F32: return 4;
        case MpiPrimitiveScalar::I64:
        case MpiPrimitiveScalar::U64:
        case MpiPrimitiveScalar::F64: return 8;
        case MpiPrimitiveScalar::Unknown: break;
    }
    return 0;
}

QString MpiDatatypeRegistry::kindName(MpiDatatypeKind kind) {
    switch (kind) {
        case MpiDatatypeKind::Predefined: return QStringLiteral("predefined");
        case MpiDatatypeKind::Contiguous: return QStringLiteral("contiguous");
        case MpiDatatypeKind::Vector: return QStringLiteral("vector");
        case MpiDatatypeKind::Indexed: return QStringLiteral("indexed");
        case MpiDatatypeKind::Struct: return QStringLiteral("struct");
        case MpiDatatypeKind::Subarray: return QStringLiteral("subarray");
    }
    return QStringLiteral("unknown");
}

MpiFlattenedSignature MpiDatatypeRegistry::flattenSignature(const QString& signature, int repeatCount) {
    MpiFlattenedSignature out;
    if (repeatCount <= 0) return out;
    const MpiFlattenedSignature unit = flattenOne(signature, 0);
    if (unit.overflowed) {
        out.overflowed = true;
        return out;
    }
    if (!unit.valid) return out;
    appendRepeated(out, unit, repeatCount);
    return out;
}

bool MpiDatatypeRegistry::signaturesCompatible(const QString& sendSig,
                                               int sendCount,
                                               const QString& recvSig,
                                               int recvCount,
                                               bool exactCount,
                                               QString* mismatchReason) {
    if (sendSig.trimmed().isEmpty() || recvSig.trimmed().isEmpty()
        || sendSig.compare(QStringLiteral("opaque"), Qt::CaseInsensitive) == 0
        || recvSig.compare(QStringLiteral("opaque"), Qt::CaseInsensitive) == 0) {
        return true;
    }
    const MpiFlattenedSignature lhs = flattenSignature(sendSig, (std::max)(1, sendCount));
    const MpiFlattenedSignature rhs = flattenSignature(recvSig, (std::max)(1, recvCount));
    if (lhs.overflowed || rhs.overflowed) {
        if (mismatchReason) {
            *mismatchReason = QStringLiteral("Datatype signature scalar count overflow: '%1' vs '%2'")
                                  .arg(sendSig)
                                  .arg(recvSig);
        }
        return false;
    }
    if (!lhs.valid || !rhs.valid) {
        if (sendSig.trimmed() != recvSig.trimmed()) {
            if (mismatchReason) {
                *mismatchReason = QStringLiteral("Datatype signature mismatch: '%1' vs '%2'")
                                      .arg(sendSig, recvSig);
            }
            return false;
        }
        return true;
    }

    const int cmpLen = static_cast<int>((std::min)(lhs.prefix.size(), rhs.prefix.size()));
    for (int i = 0; i < cmpLen; ++i) {
        if (lhs.prefix.at(i) != rhs.prefix.at(i)) {
            if (mismatchReason) {
                *mismatchReason = QStringLiteral("Datatype signature mismatch at element %1: %2 (%3x%4) vs %5 (%6x%7)")
                                      .arg(i)
                                      .arg(scalarName(lhs.prefix.at(i)), sendSig)
                                      .arg(sendCount)
                                      .arg(scalarName(rhs.prefix.at(i)), recvSig)
                                      .arg(recvCount);
            }
            return false;
        }
    }

    if (exactCount && lhs.totalScalars != rhs.totalScalars) {
        if (mismatchReason) {
            *mismatchReason = QStringLiteral("Total element count mismatch: %1 scalars (%2x%3) vs %4 scalars (%5x%6)")
                                  .arg(lhs.totalScalars)
                                  .arg(sendSig)
                                  .arg(sendCount)
                                  .arg(rhs.totalScalars)
                                  .arg(recvSig)
                                  .arg(recvCount);
        }
        return false;
    }
    if (!exactCount && rhs.totalScalars > 0 && lhs.totalScalars > rhs.totalScalars) {
        if (mismatchReason) {
            *mismatchReason = QStringLiteral("Receive buffer truncation: sender sends %1 scalars (%2x%3) into %4-scalar buffer (%5x%6)")
                                  .arg(lhs.totalScalars)
                                  .arg(sendSig)
                                  .arg(sendCount)
                                  .arg(rhs.totalScalars)
                                  .arg(recvSig)
                                  .arg(recvCount);
        }
        return false;
    }
    return true;
}

QString MpiDatatypeRegistry::formatScalarValue(MpiPrimitiveScalar scalar, std::span<const uint8_t> bytes) {
    const uint64_t sz = scalarByteSize(scalar);
    if (sz == 0 || bytes.size() < sz) return QStringLiteral("?");
    switch (scalar) {
        case MpiPrimitiveScalar::I8: {
            int8_t v = 0;
            std::memcpy(&v, bytes.data(), sizeof(v));
            return QString::number(v);
        }
        case MpiPrimitiveScalar::U8: {
            return QString::number(bytes[0]);
        }
        case MpiPrimitiveScalar::I16: {
            int16_t v = 0;
            std::memcpy(&v, bytes.data(), sizeof(v));
            return QString::number(v);
        }
        case MpiPrimitiveScalar::U16: {
            uint16_t v = 0;
            std::memcpy(&v, bytes.data(), sizeof(v));
            return QString::number(v);
        }
        case MpiPrimitiveScalar::I32: {
            int32_t v = 0;
            std::memcpy(&v, bytes.data(), sizeof(v));
            return QString::number(v);
        }
        case MpiPrimitiveScalar::U32: {
            uint32_t v = 0;
            std::memcpy(&v, bytes.data(), sizeof(v));
            return QString::number(v);
        }
        case MpiPrimitiveScalar::I64: {
            int64_t v = 0;
            std::memcpy(&v, bytes.data(), sizeof(v));
            return QString::number(static_cast<qlonglong>(v));
        }
        case MpiPrimitiveScalar::U64: {
            uint64_t v = 0;
            std::memcpy(&v, bytes.data(), sizeof(v));
            return QString::number(static_cast<qulonglong>(v));
        }
        case MpiPrimitiveScalar::F32: {
            float v = 0.0f;
            std::memcpy(&v, bytes.data(), sizeof(v));
            return QString::number(static_cast<double>(v), 'g', 5);
        }
        case MpiPrimitiveScalar::F64: {
            double v = 0.0;
            std::memcpy(&v, bytes.data(), sizeof(v));
            return QString::number(v, 'g', 6);
        }
        case MpiPrimitiveScalar::Unknown: break;
    }
    return QStringLiteral("?");
}

QString MpiDatatypeRegistry::decodeLeadingElements(const MpiDatatypeInfo& info,
                                                   int count,
                                                   std::span<const uint8_t> previewBytes,
                                                   int maxElements) {
    if (previewBytes.empty() || maxElements <= 0) return {};
    const int safeCount = (std::max)(1, count);
    const uint64_t totalBytes = static_cast<uint64_t>(previewBytes.size());

    if (info.kind == MpiDatatypeKind::Struct && !info.fields.isEmpty()) {
        QStringList structs;
        const uint64_t stride = info.extentBytes > 0 ? info.extentBytes : info.sizeBytes;
        const int maxStructs = (std::min)(safeCount, (std::max)(1, maxElements / 2));
        for (int s = 0; s < maxStructs; ++s) {
            uint64_t baseOff = 0;
            if (s > 0) {
                if (stride == 0 || stride > totalBytes / static_cast<uint64_t>(s)) break;
                baseOff = static_cast<uint64_t>(s) * stride;
                if (baseOff >= totalBytes) break;
            }
            QStringList fieldStrs;
            for (const MpiTypeField& f : info.fields) {
                const uint64_t sz = scalarByteSize(f.scalar);
                if (sz == 0) continue;
                if (f.offsetBytes > totalBytes - baseOff) break;
                const uint64_t fOff = baseOff + f.offsetBytes;
                if (sz > totalBytes - fOff) break;
                const int cnt = (std::min)((std::max)(1, f.count), 3);
                if (cnt == 1) {
                    fieldStrs.append(QStringLiteral("%1=%2")
                                         .arg(scalarName(f.scalar))
                                         .arg(formatScalarValue(f.scalar, previewBytes.subspan(fOff, sz))));
                } else {
                    QStringList arr;
                    for (int k = 0; k < cnt; ++k) {
                        const uint64_t kOff = static_cast<uint64_t>(k) * sz;
                        if (kOff > totalBytes - fOff) break;
                        const uint64_t eOff = fOff + kOff;
                        if (sz > totalBytes - eOff) break;
                        arr.append(formatScalarValue(f.scalar, previewBytes.subspan(eOff, sz)));
                    }
                    if (!arr.isEmpty()) {
                        fieldStrs.append(QStringLiteral("%1=[%2]")
                                             .arg(scalarName(f.scalar))
                                             .arg(arr.join(QStringLiteral(", "))));
                    }
                }
            }
            if (fieldStrs.isEmpty()) break;
            structs.append(QStringLiteral("{%1}").arg(fieldStrs.join(QStringLiteral(", "))));
        }
        if (!structs.isEmpty()) {
            return QStringLiteral("[%1%2]")
                .arg(structs.join(QStringLiteral(", ")))
                .arg(safeCount > structs.size() ? QStringLiteral(", ...") : QString());
        }
    }

    if (!info.fields.isEmpty()
        && (info.kind == MpiDatatypeKind::Vector || info.kind == MpiDatatypeKind::Indexed)) {
        QStringList vals;
        const uint64_t typeStride = info.extentBytes > 0 ? info.extentBytes : info.sizeBytes;
        for (int c = 0; c < safeCount && vals.size() < maxElements; ++c) {
            uint64_t baseOff = 0;
            if (c > 0) {
                if (typeStride == 0 || typeStride > totalBytes / static_cast<uint64_t>(c)) break;
                baseOff = static_cast<uint64_t>(c) * typeStride;
                if (baseOff >= totalBytes) break;
            }
            for (const MpiTypeField& f : info.fields) {
                const uint64_t sz = scalarByteSize(f.scalar);
                if (sz == 0) continue;
                if (f.offsetBytes > totalBytes - baseOff) break;
                const uint64_t fBase = baseOff + f.offsetBytes;
                for (int k = 0; k < f.count && vals.size() < maxElements; ++k) {
                    const uint64_t kOff = static_cast<uint64_t>(k) * sz;
                    if (kOff > totalBytes - fBase) break;
                    const uint64_t off = fBase + kOff;
                    if (sz > totalBytes - off) break;
                    vals.append(formatScalarValue(f.scalar, previewBytes.subspan(off, sz)));
                }
            }
        }
        if (!vals.isEmpty()) {
            const int64_t totalElems =
                static_cast<int64_t>((std::max)(0, info.elementCount)) * static_cast<int64_t>(safeCount);
            const bool truncated = (totalElems > static_cast<int64_t>(vals.size()));
            return QStringLiteral("[%1%2]")
                .arg(vals.join(QStringLiteral(", ")))
                .arg(truncated ? QStringLiteral(", ...") : QString());
        }
    }

    // Fallback: tightly packed flattened primitives
    const MpiFlattenedSignature flat = flattenSignature(info.signature, safeCount);
    if (!flat.valid || flat.prefix.isEmpty()) return {};
    QStringList vals;
    uint64_t off = 0;
    for (int i = 0; i < flat.prefix.size() && vals.size() < maxElements; ++i) {
        const MpiPrimitiveScalar sc = flat.prefix.at(i);
        const uint64_t sz = scalarByteSize(sc);
        if (sz == 0 || sz > totalBytes - off) break;
        vals.append(formatScalarValue(sc, previewBytes.subspan(off, sz)));
        off += sz;
    }
    if (vals.isEmpty()) return {};
    const bool truncated = (flat.totalScalars > static_cast<qint64>(vals.size()));
    return QStringLiteral("[%1%2]")
        .arg(vals.join(QStringLiteral(", ")))
        .arg(truncated ? QStringLiteral(", ...") : QString());
}

QString MpiDatatypeRegistry::decodeLeadingElements(int rank,
                                                   uint64_t handle,
                                                   const QString& signature,
                                                   int count,
                                                   std::span<const uint8_t> previewBytes,
                                                   int maxElements) const {
    if (previewBytes.empty()) return {};
    if (handle != 0) {
        if (const auto info = lookup(rank, handle); info.has_value()) {
            const QString decoded = decodeLeadingElements(*info, count, previewBytes, maxElements);
            if (!decoded.isEmpty()) return decoded;
        }
    }
    if (const auto bySig = lookupBySignature(signature); bySig.has_value()) {
        const QString decoded = decodeLeadingElements(*bySig, count, previewBytes, maxElements);
        if (!decoded.isEmpty()) return decoded;
    }
    MpiDatatypeInfo synth;
    synth.rank = rank;
    synth.handle = handle;
    synth.signature = signature;
    synth.baseScalar = scalarFromName(signature);
    synth.elementCount = 1;
    return decodeLeadingElements(synth, count, previewBytes, maxElements);
}

} // namespace gridlock::core::mpi
