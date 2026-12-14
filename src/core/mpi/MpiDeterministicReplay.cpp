/// @file MpiDeterministicReplay.cpp
/// @brief Binary trace I/O and environment helpers for deterministic MPI wildcard record & replay.

#include "core/mpi/MpiDeterministicReplay.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <cstring>

namespace gridlock::core::mpi {

namespace {

MpiReplayOpKind mapOpKind(uint32_t raw) noexcept {
    switch (raw) {
        case GRIDLOCK_MPI_REPLAY_OP_IRECV: return MpiReplayOpKind::Irecv;
        case GRIDLOCK_MPI_REPLAY_OP_TEST: return MpiReplayOpKind::Test;
        case GRIDLOCK_MPI_REPLAY_OP_WAITANY: return MpiReplayOpKind::Waitany;
        case GRIDLOCK_MPI_REPLAY_OP_WAITSOME: return MpiReplayOpKind::Waitsome;
        default: return MpiReplayOpKind::Recv;
    }
}

}  // namespace

QString MpiDeterministicReplay::modeToString(MpiReplayMode mode) {
    switch (mode) {
        case MpiReplayMode::Record: return QStringLiteral("record");
        case MpiReplayMode::Replay: return QStringLiteral("replay");
        case MpiReplayMode::Off:
        default: return QStringLiteral("off");
    }
}

MpiReplayMode MpiDeterministicReplay::modeFromString(QStringView text) noexcept {
    const QStringView trimmed = text.trimmed();
    if (trimmed.compare(u"record", Qt::CaseInsensitive) == 0) return MpiReplayMode::Record;
    if (trimmed.compare(u"replay", Qt::CaseInsensitive) == 0) return MpiReplayMode::Replay;
    return MpiReplayMode::Off;
}

QString MpiDeterministicReplay::modeDisplayLabel(MpiReplayMode mode) {
    switch (mode) {
        case MpiReplayMode::Record: return QStringLiteral("Record Wildcards");
        case MpiReplayMode::Replay: return QStringLiteral("Deterministic Replay");
        case MpiReplayMode::Off:
        default: return QStringLiteral("Off");
    }
}

QString MpiDeterministicReplay::opKindLabel(MpiReplayOpKind kind) {
    switch (kind) {
        case MpiReplayOpKind::Recv: return QStringLiteral("MPI_Recv");
        case MpiReplayOpKind::Irecv: return QStringLiteral("MPI_Irecv");
        case MpiReplayOpKind::Test: return QStringLiteral("MPI_Test");
        case MpiReplayOpKind::Waitany: return QStringLiteral("MPI_Waitany");
        case MpiReplayOpKind::Waitsome: return QStringLiteral("MPI_Waitsome");
    }
    return QStringLiteral("MPI_Recv");
}

QString MpiDeterministicReplay::traceFilePath(const QString& workspaceRoot, int rank) {
    const int clampedRank = (std::clamp)(rank, 0, kMaxReplaySingleHostRanks - 1);
    const QString root = workspaceRoot.trimmed().isEmpty() ? QDir::currentPath() : workspaceRoot.trimmed();
    return QDir(root).filePath(QStringLiteral(".gridlock/mpi_replay_rank_%1.bin").arg(clampedRank));
}

bool MpiDeterministicReplay::saveTrace(const QString& filePath,
                                       const MpiReplayTrace& trace,
                                       QString* errorOut) {
    const QFileInfo fi(filePath);
    if (!fi.dir().exists() && !QDir().mkpath(fi.dir().absolutePath())) {
        if (errorOut) *errorOut = QStringLiteral("Failed to create trace directory: %1").arg(fi.dir().absolutePath());
        return false;
    }

    const uint32_t count = static_cast<uint32_t>(
        (std::min)(static_cast<size_t>(trace.events.size()),
                   static_cast<size_t>(GRIDLOCK_MPI_REPLAY_MAX_EVENTS)));

    gridlock_mpi_replay_header_t hdr{};
    hdr.magic = GRIDLOCK_MPI_REPLAY_MAGIC;
    hdr.version = GRIDLOCK_MPI_REPLAY_VERSION;
    hdr.rank = trace.rank;
    hdr.world_size = (std::max)(1, trace.worldSize);
    hdr.event_count = count;
    hdr.reserved0 = 0u;

    QSaveFile out(filePath);
    if (!out.open(QIODevice::WriteOnly)) {
        if (errorOut) *errorOut = QStringLiteral("Failed to open replay trace for writing: %1").arg(out.errorString());
        return false;
    }
    if (out.write(reinterpret_cast<const char*>(&hdr), static_cast<qint64>(sizeof(hdr))) !=
        static_cast<qint64>(sizeof(hdr))) {
        if (errorOut) *errorOut = QStringLiteral("Failed to write replay trace header");
        return false;
    }

    for (uint32_t i = 0u; i < count; ++i) {
        const auto& ev = trace.events[static_cast<qsizetype>(i)];
        gridlock_mpi_replay_event_t rec{};
        rec.seq = ev.seq;
        rec.op_kind = static_cast<uint32_t>(ev.opKind);
        rec.source_rank = ev.sourceRank;
        rec.tag = ev.tag;
        rec.completed_index = ev.completedIndex;
        rec.batch_count = (std::max)(1, ev.batchCount);
        rec.flags = (ev.wasAnySource ? static_cast<uint32_t>(GRIDLOCK_MPI_REPLAY_FLAG_ANY_SOURCE) : 0u) |
                    (ev.wasAnyTag ? static_cast<uint32_t>(GRIDLOCK_MPI_REPLAY_FLAG_ANY_TAG) : 0u) |
                    (ev.testCompleted ? static_cast<uint32_t>(GRIDLOCK_MPI_REPLAY_FLAG_TEST_COMPLETED) : 0u);
        rec.reserved0 = 0u;
        if (out.write(reinterpret_cast<const char*>(&rec), static_cast<qint64>(sizeof(rec))) !=
            static_cast<qint64>(sizeof(rec))) {
            if (errorOut) *errorOut = QStringLiteral("Failed to write replay trace event %1").arg(i);
            return false;
        }
    }

    if (!out.commit()) {
        if (errorOut) *errorOut = QStringLiteral("Failed to commit replay trace: %1").arg(out.errorString());
        return false;
    }
    return true;
}

std::optional<MpiReplayTrace> MpiDeterministicReplay::loadTrace(const QString& filePath,
                                                                QString* errorOut) {
    QFile in(filePath);
    if (!in.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("Cannot open replay trace: %1").arg(in.errorString());
        return std::nullopt;
    }
    gridlock_mpi_replay_header_t hdr{};
    if (in.read(reinterpret_cast<char*>(&hdr), static_cast<qint64>(sizeof(hdr))) !=
        static_cast<qint64>(sizeof(hdr))) {
        if (errorOut) *errorOut = QStringLiteral("Truncated replay trace header");
        return std::nullopt;
    }
    if (hdr.magic != GRIDLOCK_MPI_REPLAY_MAGIC || hdr.version != GRIDLOCK_MPI_REPLAY_VERSION) {
        if (errorOut) *errorOut = QStringLiteral("Invalid replay trace magic or version");
        return std::nullopt;
    }
    if (hdr.rank < 0 || hdr.rank >= kMaxReplaySingleHostRanks ||
        hdr.event_count > GRIDLOCK_MPI_REPLAY_MAX_EVENTS) {
        if (errorOut) *errorOut = QStringLiteral("Replay trace header out of single-host bounds");
        return std::nullopt;
    }
    const qint64 expectedSize =
        static_cast<qint64>(sizeof(hdr)) +
        static_cast<qint64>(hdr.event_count) * static_cast<qint64>(sizeof(gridlock_mpi_replay_event_t));
    if (in.size() != expectedSize) {
        if (errorOut) {
            *errorOut = QStringLiteral("Replay trace size mismatch (expected %1 bytes, got %2)")
                            .arg(expectedSize)
                            .arg(in.size());
        }
        return std::nullopt;
    }

    MpiReplayTrace trace;
    trace.rank = hdr.rank;
    trace.worldSize = (std::max)(1, hdr.world_size);
    trace.events.reserve(static_cast<qsizetype>(hdr.event_count));

    for (uint32_t i = 0u; i < hdr.event_count; ++i) {
        gridlock_mpi_replay_event_t rec{};
        if (in.read(reinterpret_cast<char*>(&rec), static_cast<qint64>(sizeof(rec))) !=
            static_cast<qint64>(sizeof(rec))) {
            if (errorOut) *errorOut = QStringLiteral("Truncated replay trace at event %1").arg(i);
            return std::nullopt;
        }
        MpiReplayEvent ev;
        ev.seq = rec.seq;
        ev.opKind = mapOpKind(rec.op_kind);
        ev.sourceRank = rec.source_rank;
        ev.tag = rec.tag;
        ev.completedIndex = rec.completed_index;
        ev.batchCount = (std::max)(1, rec.batch_count);
        ev.wasAnySource = (rec.flags & GRIDLOCK_MPI_REPLAY_FLAG_ANY_SOURCE) != 0u;
        ev.wasAnyTag = (rec.flags & GRIDLOCK_MPI_REPLAY_FLAG_ANY_TAG) != 0u;
        ev.testCompleted = (rec.flags & GRIDLOCK_MPI_REPLAY_FLAG_TEST_COMPLETED) != 0u;
        trace.events.push_back(ev);
    }
    return trace;
}

QVector<MpiReplayTrace> MpiDeterministicReplay::loadWorkspaceTraces(const QString& workspaceRoot,
                                                                    int maxRanks) {
    QVector<MpiReplayTrace> traces;
    const int cap = (std::clamp)(maxRanks, 1, kMaxReplaySingleHostRanks);
    for (int r = 0; r < cap; ++r) {
        const QString path = traceFilePath(workspaceRoot, r);
        if (!QFileInfo::exists(path)) continue;
        if (auto tr = loadTrace(path); tr.has_value()) {
            traces.push_back(std::move(*tr));
        }
    }
    return traces;
}

bool MpiDeterministicReplay::hasRecordedTraces(const QString& workspaceRoot, int maxRanks) {
    const int cap = (std::clamp)(maxRanks, 1, kMaxReplaySingleHostRanks);
    for (int r = 0; r < cap; ++r) {
        if (QFileInfo::exists(traceFilePath(workspaceRoot, r))) return true;
    }
    return false;
}

bool MpiDeterministicReplay::clearWorkspaceTraces(const QString& workspaceRoot, int maxRanks) {
    const int cap = (std::clamp)(maxRanks, 1, kMaxReplaySingleHostRanks);
    bool allOk = true;
    for (int r = 0; r < cap; ++r) {
        const QString path = traceFilePath(workspaceRoot, r);
        if (QFileInfo::exists(path) && !QFile::remove(path)) {
            allOk = false;
        }
    }
    return allOk;
}

QHash<QString, QString> MpiDeterministicReplay::buildPmpiEnvironment(MpiReplayMode mode,
                                                                     const QString& workspaceRoot) {
    QHash<QString, QString> env;
    if (mode == MpiReplayMode::Off) return env;
    const QString root = workspaceRoot.trimmed().isEmpty() ? QDir::currentPath() : workspaceRoot.trimmed();
    env.insert(QStringLiteral("GRIDLOCK_MPI_REPLAY_MODE"), modeToString(mode));
    env.insert(QStringLiteral("GRIDLOCK_MPI_REPLAY_DIR"), QDir(root).filePath(QStringLiteral(".gridlock")));
    return env;
}

}  // namespace gridlock::core::mpi
