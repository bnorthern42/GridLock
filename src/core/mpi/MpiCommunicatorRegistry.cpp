/// @file MpiCommunicatorRegistry.cpp
/// @brief Implementation of `MpiCommunicatorRegistry`, PMPI SHM communicator ingestion, and Cartesian topology mapping.

#include "MpiCommunicatorRegistry.hpp"

#include "../hpc/pmpi/GridlockPmpiShm.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <utility>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

namespace gridlock::core::mpi {

namespace {

MpiCommCreationOp opFromWire(uint32_t raw) {
    switch (raw) {
        case GRIDLOCK_PMPI_COMM_WORLD: return MpiCommCreationOp::World;
        case GRIDLOCK_PMPI_COMM_SPLIT: return MpiCommCreationOp::Split;
        case GRIDLOCK_PMPI_COMM_SPLIT_TYPE: return MpiCommCreationOp::SplitType;
        case GRIDLOCK_PMPI_COMM_CREATE: return MpiCommCreationOp::Create;
        case GRIDLOCK_PMPI_COMM_CREATE_GRP: return MpiCommCreationOp::CreateGroup;
        case GRIDLOCK_PMPI_COMM_DUP: return MpiCommCreationOp::Dup;
        case GRIDLOCK_PMPI_COMM_CART: return MpiCommCreationOp::CartCreate;
        default: return MpiCommCreationOp::Create;
    }
}

MpiCommCreationOp opFromString(const QString& text) {
    const QString s = text.trimmed().toLower();
    if (s == QLatin1String("world") || s == QLatin1String("mpi_comm_world")) return MpiCommCreationOp::World;
    if (s == QLatin1String("split") || s == QLatin1String("mpi_comm_split")) return MpiCommCreationOp::Split;
    if (s == QLatin1String("split_type") || s == QLatin1String("mpi_comm_split_type")) return MpiCommCreationOp::SplitType;
    if (s == QLatin1String("create_group") || s == QLatin1String("mpi_comm_create_group")) return MpiCommCreationOp::CreateGroup;
    if (s == QLatin1String("dup") || s == QLatin1String("mpi_comm_dup")) return MpiCommCreationOp::Dup;
    if (s == QLatin1String("cart") || s == QLatin1String("cart_create") || s == QLatin1String("mpi_cart_create")) {
        return MpiCommCreationOp::CartCreate;
    }
    return MpiCommCreationOp::Create;
}

QString formatRankListSignature(const QVector<int>& worldRanks) {
    QStringList parts;
    parts.reserve(worldRanks.size());
    for (int r : worldRanks) parts.append(QString::number(r));
    return parts.join(QLatin1Char(','));
}

QString defaultLabelForInfo(const MpiCommunicatorInfo& info) {
    if (info.op == MpiCommCreationOp::World) {
        return QStringLiteral("MPI_COMM_WORLD (%1)").arg(info.worldRanks.size());
    }
    if (info.op == MpiCommCreationOp::CartCreate && info.cart.isValid()) {
        return QStringLiteral("Cart %1 (%2)").arg(info.cart.summaryText()).arg(info.worldRanks.size());
    }
    if (info.op == MpiCommCreationOp::Split) {
        return QStringLiteral("Split[c=%1] (%2)").arg(info.color).arg(info.worldRanks.size());
    }
    if (info.op == MpiCommCreationOp::SplitType) {
        return QStringLiteral("SplitType[%1] (%2)").arg(info.color).arg(info.worldRanks.size());
    }
    return QStringLiteral("%1 (%2)")
        .arg(MpiCommunicatorRegistry::creationOpName(info.op))
        .arg(info.worldRanks.size());
}

void synthesizeCartCoordsIfMissing(MpiCommunicatorInfo& info) {
    if (!info.cart.isValid() || info.worldRanks.isEmpty()) return;
    if (info.cart.coordsByWorldRank.size() >= info.worldRanks.size()) return;
    const int nd = info.cart.ndims;
    for (int subRank = 0; subRank < info.worldRanks.size(); ++subRank) {
        const int wr = info.worldRanks.at(subRank);
        if (info.cart.coordsByWorldRank.contains(wr)) continue;
        // Standard MPI C row-major Cartesian ordering (last dimension varies fastest).
        QVector<int> coords(nd, 0);
        int rem = subRank;
        for (int d = nd - 1; d >= 0; --d) {
            const int ext = (std::max)(1, info.cart.dims.at(d));
            coords[d] = rem % ext;
            rem /= ext;
        }
        info.cart.coordsByWorldRank.insert(wr, std::move(coords));
    }
}

}  // namespace

bool MpiCartTopology::isValid() const {
    if (ndims < 1 || ndims > static_cast<int>(GRIDLOCK_PMPI_MAX_CART_DIMS)) return false;
    if (dims.size() != ndims) return false;
    int product = 1;
    for (int d : dims) {
        if (d <= 0 || d > kMaxSingleHostMpiRanks) return false;
        if (product > kMaxSingleHostMpiRanks / d) return false;
        product *= d;
    }
    return true;
}

QString MpiCartTopology::summaryText() const {
    if (!isValid()) return {};
    QStringList dimParts;
    for (int d : dims) dimParts.append(QString::number(d));
    QStringList perAxes;
    const char axisNames[3] = {'X', 'Y', 'Z'};
    for (int d = 0; d < ndims && d < periods.size(); ++d) {
        if (periods.at(d)) perAxes.append(QString(QLatin1Char(axisNames[d])));
    }
    const QString shape = dimParts.join(QLatin1Char('x'));
    if (perAxes.isEmpty()) return shape;
    return QStringLiteral("%1 (periodic %2)").arg(shape).arg(perAxes.join(QLatin1Char(',')));
}

int MpiCartTopology::worldRankAt(int x, int y, int z) const {
    if (!isValid()) return -1;
    for (auto it = coordsByWorldRank.constBegin(); it != coordsByWorldRank.constEnd(); ++it) {
        const QVector<int>& c = it.value();
        if (c.size() < ndims) continue;
        if (c.at(0) != x) continue;
        if (ndims >= 2 && c.at(1) != y) continue;
        if (ndims >= 3 && c.at(2) != z) continue;
        return it.key();
    }
    return -1;
}

QSet<int> MpiCommunicatorInfo::worldRankSet() const {
    QSet<int> out;
    out.reserve(worldRanks.size());
    for (int r : worldRanks) out.insert(r);
    return out;
}

int MpiCommunicatorInfo::worldRankForSubRank(int subRank) const {
    if (subRank < 0 || subRank >= worldRanks.size()) return -1;
    return worldRanks.at(subRank);
}

int MpiCommunicatorInfo::subRankForWorldRank(int worldRank) const {
    const auto it = subRankByWorldRank.constFind(worldRank);
    return (it != subRankByWorldRank.constEnd()) ? it.value() : -1;
}

MpiCommunicatorRegistry::MpiCommunicatorRegistry(QObject* parent) : QObject(parent) {}

QString MpiCommunicatorRegistry::creationOpName(MpiCommCreationOp op) {
    switch (op) {
        case MpiCommCreationOp::World: return QStringLiteral("MPI_COMM_WORLD");
        case MpiCommCreationOp::Split: return QStringLiteral("MPI_Comm_split");
        case MpiCommCreationOp::SplitType: return QStringLiteral("MPI_Comm_split_type");
        case MpiCommCreationOp::Create: return QStringLiteral("MPI_Comm_create");
        case MpiCommCreationOp::CreateGroup: return QStringLiteral("MPI_Comm_create_group");
        case MpiCommCreationOp::Dup: return QStringLiteral("MPI_Comm_dup");
        case MpiCommCreationOp::CartCreate: return QStringLiteral("MPI_Cart_create");
    }
    return QStringLiteral("MPI_Comm");
}

QString MpiCommunicatorRegistry::canonicalCommunicatorId(MpiCommCreationOp op,
                                                         int color,
                                                         const QVector<int>& worldRanks,
                                                         const MpiCartTopology& cart) {
    if (op == MpiCommCreationOp::World) return QStringLiteral("MPI_COMM_WORLD");
    QStringList keyParts;
    keyParts.append(creationOpName(op));
    if (op == MpiCommCreationOp::Split || op == MpiCommCreationOp::SplitType ||
        op == MpiCommCreationOp::CreateGroup) {
        keyParts.append(QStringLiteral("c%1").arg(color));
    }
    if (op == MpiCommCreationOp::CartCreate && cart.isValid()) {
        QStringList dParts;
        for (int d : cart.dims) dParts.append(QString::number(d));
        keyParts.append(dParts.join(QLatin1Char('x')));
    }
    keyParts.append(QStringLiteral("r[%1]").arg(formatRankListSignature(worldRanks)));
    return keyParts.join(QLatin1Char(':'));
}

void MpiCommunicatorRegistry::normalizeCommunicatorInfo(MpiCommunicatorInfo& info,
                                                        bool synthesizeMissingCartCoords) {
    QVector<int> clamped;
    clamped.reserve((std::min)(info.worldRanks.size(), static_cast<qsizetype>(kMaxSingleHostMpiRanks)));
    QSet<int> seen;
    for (int r : std::as_const(info.worldRanks)) {
        if (clamped.size() >= kMaxSingleHostMpiRanks) break;
        if (r < 0 || r >= kMaxSingleHostMpiRanks || seen.contains(r)) continue;
        seen.insert(r);
        clamped.append(r);
    }
    info.worldRanks = std::move(clamped);
    info.subRankByWorldRank.clear();
    for (int sub = 0; sub < info.worldRanks.size(); ++sub) {
        info.subRankByWorldRank.insert(info.worldRanks.at(sub), sub);
    }
    if (info.cart.isValid()) {
        while (info.cart.periods.size() < info.cart.ndims) info.cart.periods.append(false);
        if (synthesizeMissingCartCoords) {
            synthesizeCartCoordsIfMissing(info);
        }
    }
    if (info.id.trimmed().isEmpty()) {
        info.id = canonicalCommunicatorId(info.op, info.color, info.worldRanks, info.cart);
    }
    if (info.label.trimmed().isEmpty()) {
        info.label = defaultLabelForInfo(info);
    }
}

void MpiCommunicatorRegistry::ensureWorldCommunicator(int worldSize) {
    const int clamped = (std::clamp)(worldSize, 0, kMaxSingleHostMpiRanks);
    if (clamped <= 0) return;
    m_worldSize = (std::max)(m_worldSize, clamped);

    MpiCommunicatorInfo world;
    world.id = QStringLiteral("MPI_COMM_WORLD");
    world.op = MpiCommCreationOp::World;
    world.worldRanks.reserve(m_worldSize);
    for (int r = 0; r < m_worldSize; ++r) world.worldRanks.append(r);
    world.label = QStringLiteral("MPI_COMM_WORLD (%1)").arg(m_worldSize);
    normalizeCommunicatorInfo(world);

    if (!m_commsById.contains(world.id)) {
        m_commOrder.prepend(world.id);
    }
    m_commsById.insert(world.id, std::move(world));
}

void MpiCommunicatorRegistry::reset(int worldSize) {
    m_worldSize = 0;
    m_commOrder.clear();
    m_commsById.clear();
    if (worldSize > 0) ensureWorldCommunicator(worldSize);
    emit communicatorsChanged();
}

QString MpiCommunicatorRegistry::registerCommunicator(const MpiCommunicatorInfo& info) {
    MpiCommunicatorInfo copy = info;
    const QHash<int, QVector<int>> explicitCoords = info.cart.coordsByWorldRank;
    normalizeCommunicatorInfo(copy, /*synthesizeMissingCartCoords=*/false);
    if (copy.worldRanks.isEmpty()) return {};

    int maxRank = 0;
    for (int r : std::as_const(copy.worldRanks)) maxRank = (std::max)(maxRank, r + 1);
    if (copy.op != MpiCommCreationOp::World && m_worldSize < maxRank) {
        ensureWorldCommunicator(maxRank);
    } else if (copy.op == MpiCommCreationOp::World) {
        m_worldSize = (std::max)(m_worldSize, static_cast<int>(copy.worldRanks.size()));
    }

    if (m_commsById.contains(copy.id)) {
        MpiCommunicatorInfo& existing = m_commsById[copy.id];
        if (copy.op == MpiCommCreationOp::World && copy.worldRanks.size() > existing.worldRanks.size()) {
            existing.worldRanks = copy.worldRanks;
            existing.subRankByWorldRank = copy.subRankByWorldRank;
            existing.label = QStringLiteral("MPI_COMM_WORLD (%1)").arg(existing.worldRanks.size());
        }
        for (auto it = copy.handleByWorldRank.constBegin(); it != copy.handleByWorldRank.constEnd(); ++it) {
            existing.handleByWorldRank.insert(it.key(), it.value());
        }
        if (copy.cart.isValid()) {
            if (!existing.cart.isValid()) {
                existing.cart = copy.cart;
            } else {
                for (auto it = explicitCoords.constBegin(); it != explicitCoords.constEnd(); ++it) {
                    existing.cart.coordsByWorldRank.insert(it.key(), it.value());
                }
            }
            synthesizeCartCoordsIfMissing(existing);
        }
        existing.active = true;
    } else {
        if (copy.cart.isValid()) synthesizeCartCoordsIfMissing(copy);
        if (copy.id == QLatin1String("MPI_COMM_WORLD")) m_commOrder.prepend(copy.id);
        else m_commOrder.append(copy.id);
        m_commsById.insert(copy.id, copy);
    }
    emit communicatorsChanged();
    return copy.id;
}

bool MpiCommunicatorRegistry::unregisterCommunicatorByHandle(int worldRank, uint64_t commHandle) {
    if (commHandle == 0ULL) return false;
    bool changed = false;
    QVector<QString> toRemove;
    for (const QString& id : std::as_const(m_commOrder)) {
        if (id == QLatin1String("MPI_COMM_WORLD")) continue;
        auto it = m_commsById.find(id);
        if (it == m_commsById.end()) continue;
        if (it->handleByWorldRank.value(worldRank, 0ULL) == commHandle) {
            it->handleByWorldRank.remove(worldRank);
            changed = true;
            if (it->handleByWorldRank.isEmpty()) toRemove.append(id);
        }
    }
    for (const QString& id : std::as_const(toRemove)) {
        m_commsById.remove(id);
        m_commOrder.removeAll(id);
    }
    if (changed) emit communicatorsChanged();
    return changed;
}

bool MpiCommunicatorRegistry::removeCommunicator(const QString& commId) {
    if (commId.isEmpty() || commId == QLatin1String("MPI_COMM_WORLD")) return false;
    if (!m_commsById.contains(commId)) return false;
    m_commsById.remove(commId);
    m_commOrder.removeAll(commId);
    emit communicatorsChanged();
    return true;
}

bool MpiCommunicatorRegistry::ingestSharedMemorySession(const QString& shmPrefix, int maxRanks) {
    const QString clean = shmPrefix.trimmed();
    if (clean.isEmpty()) return false;
    const QString posixPrefix = clean.startsWith(QLatin1Char('/')) ? clean : (QLatin1Char('/') + clean);
    const int rankCap = (std::clamp)(maxRanks, 1, kMaxSingleHostMpiRanks);

    QVector<QString> nextOrder;
    QHash<QString, MpiCommunicatorInfo> nextComms;
    int discoveredWorldSize = 0;
    bool anyLoaded = false;

    auto copyPtr = std::make_unique<gridlock_pmpi_rank_shm_t>();
    for (int r = 0; r < rankCap; ++r) {
        const QByteArray segName = QStringLiteral("%1_r%2").arg(posixPrefix).arg(r).toUtf8();
        const int fd = ::shm_open(segName.constData(), O_RDONLY, 0600);
        if (fd < 0) continue;
        struct stat st{};
        if (::fstat(fd, &st) != 0 || static_cast<size_t>(st.st_size) < sizeof(gridlock_pmpi_rank_shm_t)) {
            ::close(fd);
            continue;
        }
        void* mapped = ::mmap(nullptr, sizeof(gridlock_pmpi_rank_shm_t), PROT_READ, MAP_SHARED, fd, 0);
        ::close(fd);
        if (mapped == MAP_FAILED) continue;

        bool consistent = false;
        const auto* shmSeg = static_cast<const gridlock_pmpi_rank_shm_t*>(mapped);
        for (int attempt = 0; attempt < 4; ++attempt) {
            const uint32_t seq1 = __atomic_load_n(&shmSeg->seq, __ATOMIC_ACQUIRE);
            if ((seq1 & 1u) != 0u) continue;
            std::memcpy(copyPtr.get(), mapped, sizeof(gridlock_pmpi_rank_shm_t));
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint32_t seq2 = __atomic_load_n(&shmSeg->seq, __ATOMIC_ACQUIRE);
            if (seq1 == seq2) {
                consistent = true;
                break;
            }
        }
        ::munmap(mapped, sizeof(gridlock_pmpi_rank_shm_t));
        if (!consistent) continue;

        const gridlock_pmpi_rank_shm_t& copy = *copyPtr;
        if (copy.magic != GRIDLOCK_PMPI_SHM_MAGIC || copy.version != GRIDLOCK_PMPI_SHM_VERSION) continue;
        anyLoaded = true;
        discoveredWorldSize = (std::max)(discoveredWorldSize,
                                         (std::min)(static_cast<int>(copy.world_size), kMaxSingleHostMpiRanks));

        const uint32_t limit = (std::min)(copy.comm_count, static_cast<uint32_t>(GRIDLOCK_PMPI_MAX_COMMS));
        for (uint32_t i = 0u; i < limit; ++i) {
            const auto& entry = copy.comms[i];
            if (entry.active == 0u || entry.comm_size <= 0) continue;

            MpiCommunicatorInfo info;
            info.op = opFromWire(entry.op_kind);
            info.color = entry.color;
            const int sz = (std::min)(static_cast<int>(entry.comm_size), kMaxSingleHostMpiRanks);
            info.worldRanks.reserve(sz);
            for (int k = 0; k < sz; ++k) {
                if (entry.world_ranks[k] >= 0 && entry.world_ranks[k] < kMaxSingleHostMpiRanks) {
                    info.worldRanks.append(entry.world_ranks[k]);
                }
            }
            if (info.worldRanks.isEmpty()) continue;

            if (entry.cart_ndims > 0 && entry.cart_ndims <= static_cast<int>(GRIDLOCK_PMPI_MAX_CART_DIMS)) {
                info.cart.ndims = entry.cart_ndims;
                for (int d = 0; d < entry.cart_ndims; ++d) {
                    info.cart.dims.append(entry.cart_dims[d]);
                    info.cart.periods.append(entry.cart_periods[d] != 0);
                }
                QVector<int> myCoords;
                for (int d = 0; d < entry.cart_ndims; ++d) myCoords.append(entry.cart_coords[d]);
                if (copy.rank >= 0 && copy.rank < kMaxSingleHostMpiRanks) {
                    info.cart.coordsByWorldRank.insert(copy.rank, std::move(myCoords));
                }
            }

            if (entry.label_utf8[0] != '\0') {
                const QString rawLabel = QString::fromUtf8(
                    entry.label_utf8, static_cast<qsizetype>(::strnlen(entry.label_utf8, sizeof(entry.label_utf8))));
                if (!rawLabel.isEmpty()) {
                    info.label = (info.op == MpiCommCreationOp::World)
                                     ? QStringLiteral("MPI_COMM_WORLD (%1)").arg(info.worldRanks.size())
                                     : QStringLiteral("%1 (%2)").arg(rawLabel).arg(info.worldRanks.size());
                }
            }
            if (copy.rank >= 0 && copy.rank < kMaxSingleHostMpiRanks && entry.comm_handle != 0ULL) {
                info.handleByWorldRank.insert(copy.rank, entry.comm_handle);
            }
            // Do not synthesize missing Cartesian coords yet so real PMPI_Cart_get coordinates from
            // other ranks are never overwritten during cross-rank merging.
            normalizeCommunicatorInfo(info, /*synthesizeMissingCartCoords=*/false);

            if (nextComms.contains(info.id)) {
                MpiCommunicatorInfo& merged = nextComms[info.id];
                for (auto it = info.handleByWorldRank.constBegin(); it != info.handleByWorldRank.constEnd(); ++it) {
                    merged.handleByWorldRank.insert(it.key(), it.value());
                }
                if (info.cart.isValid()) {
                    for (auto it = info.cart.coordsByWorldRank.constBegin();
                         it != info.cart.coordsByWorldRank.constEnd(); ++it) {
                        merged.cart.coordsByWorldRank.insert(it.key(), it.value());
                    }
                }
            } else {
                if (info.id == QLatin1String("MPI_COMM_WORLD")) nextOrder.prepend(info.id);
                else nextOrder.append(info.id);
                nextComms.insert(info.id, std::move(info));
            }
        }
    }

    if (!anyLoaded) return false;
    for (auto it = nextComms.begin(); it != nextComms.end(); ++it) {
        if (it->cart.isValid()) synthesizeCartCoordsIfMissing(it.value());
    }
    if (discoveredWorldSize > 0 && !nextComms.contains(QStringLiteral("MPI_COMM_WORLD"))) {
        MpiCommunicatorInfo world;
        world.id = QStringLiteral("MPI_COMM_WORLD");
        world.op = MpiCommCreationOp::World;
        world.worldRanks.reserve(discoveredWorldSize);
        for (int r = 0; r < discoveredWorldSize; ++r) world.worldRanks.append(r);
        world.label = QStringLiteral("MPI_COMM_WORLD (%1)").arg(discoveredWorldSize);
        normalizeCommunicatorInfo(world, /*synthesizeMissingCartCoords=*/false);
        nextOrder.prepend(world.id);
        nextComms.insert(world.id, std::move(world));
    }

    auto sameCommunicatorState = [&]() -> bool {
        if (m_worldSize != discoveredWorldSize || m_commOrder != nextOrder ||
            m_commsById.size() != nextComms.size()) {
            return false;
        }
        for (const QString& id : std::as_const(nextOrder)) {
            const auto oldIt = m_commsById.constFind(id);
            const auto newIt = nextComms.constFind(id);
            if (oldIt == m_commsById.constEnd() || newIt == nextComms.constEnd()) return false;
            const auto& a = oldIt.value();
            const auto& b = newIt.value();
            if (a.label != b.label || a.op != b.op || a.color != b.color ||
                a.worldRanks != b.worldRanks || a.active != b.active ||
                a.cart.ndims != b.cart.ndims || a.cart.dims != b.cart.dims ||
                a.cart.periods != b.cart.periods ||
                a.cart.coordsByWorldRank != b.cart.coordsByWorldRank) {
                return false;
            }
        }
        return true;
    };

    const bool changed = !sameCommunicatorState();
    m_worldSize = discoveredWorldSize;
    m_commOrder = std::move(nextOrder);
    m_commsById = std::move(nextComms);
    if (changed) emit communicatorsChanged();
    return true;
}

bool MpiCommunicatorRegistry::ingestStructuredJson(const QByteArray& jsonUtf8) {
    QJsonParseError err = {};
    const QJsonDocument doc = QJsonDocument::fromJson(jsonUtf8, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return false;

    const QJsonObject root = doc.object();
    const int worldSz = (std::clamp)(root.value(QStringLiteral("world_size")).toInt(0), 0, kMaxSingleHostMpiRanks);
    m_worldSize = 0;
    m_commOrder.clear();
    m_commsById.clear();
    if (worldSz > 0) ensureWorldCommunicator(worldSz);

    const QJsonArray arr = root.value(QStringLiteral("communicators")).toArray();
    constexpr qsizetype kMaxJsonComms = 256;
    for (const QJsonValue& cv : arr) {
        if (m_commsById.size() >= kMaxJsonComms) break;
        if (!cv.isObject()) continue;
        const QJsonObject co = cv.toObject();
        MpiCommunicatorInfo info;
        info.id = co.value(QStringLiteral("id")).toString();
        info.label = co.value(QStringLiteral("label")).toString();
        info.op = opFromString(co.value(QStringLiteral("op")).toString());
        info.color = co.value(QStringLiteral("color")).toInt(-1);
        const QJsonArray wrArr = co.value(QStringLiteral("world_ranks")).toArray();
        for (const QJsonValue& rv : wrArr) {
            const int r = rv.toInt(-1);
            if (r >= 0 && r < kMaxSingleHostMpiRanks) info.worldRanks.append(r);
        }
        if (co.value(QStringLiteral("cart")).isObject()) {
            const QJsonObject cartObj = co.value(QStringLiteral("cart")).toObject();
            const QJsonArray dimsArr = cartObj.value(QStringLiteral("dims")).toArray();
            const QJsonArray perArr = cartObj.value(QStringLiteral("periods")).toArray();
            const int nd = (std::min)(static_cast<int>(dimsArr.size()), static_cast<int>(GRIDLOCK_PMPI_MAX_CART_DIMS));
            info.cart.ndims = nd;
            for (int d = 0; d < nd; ++d) {
                info.cart.dims.append(dimsArr.at(d).toInt(1));
                info.cart.periods.append(d < perArr.size() ? perArr.at(d).toBool(false) : false);
            }
            if (cartObj.value(QStringLiteral("coords")).isObject()) {
                const QJsonObject coordsObj = cartObj.value(QStringLiteral("coords")).toObject();
                for (auto it = coordsObj.constBegin(); it != coordsObj.constEnd(); ++it) {
                    bool ok = false;
                    const int wr = it.key().toInt(&ok);
                    if (!ok || wr < 0 || wr >= kMaxSingleHostMpiRanks) continue;
                    const QJsonArray cArr = it.value().toArray();
                    QVector<int> cVec;
                    for (int d = 0; d < nd && d < cArr.size(); ++d) cVec.append(cArr.at(d).toInt(0));
                    if (cVec.size() == nd) info.cart.coordsByWorldRank.insert(wr, std::move(cVec));
                }
            }
        }
        normalizeCommunicatorInfo(info);
        if (info.worldRanks.isEmpty()) continue;
        if (!m_commsById.contains(info.id)) {
            if (info.id == QLatin1String("MPI_COMM_WORLD")) m_commOrder.prepend(info.id);
            else m_commOrder.append(info.id);
        }
        m_commsById.insert(info.id, std::move(info));
    }
    emit communicatorsChanged();
    return true;
}

QVector<MpiCommunicatorInfo> MpiCommunicatorRegistry::communicators() const {
    QVector<MpiCommunicatorInfo> out;
    out.reserve(m_commOrder.size());
    for (const QString& id : std::as_const(m_commOrder)) {
        const auto it = m_commsById.constFind(id);
        if (it != m_commsById.constEnd() && it->active) out.append(*it);
    }
    return out;
}

std::optional<MpiCommunicatorInfo> MpiCommunicatorRegistry::communicatorById(const QString& commId) const {
    const auto it = m_commsById.constFind(commId);
    if (it == m_commsById.constEnd() || !it->active) return std::nullopt;
    return *it;
}

QSet<int> MpiCommunicatorRegistry::worldRanksForCommunicator(const QString& commId) const {
    const auto it = m_commsById.constFind(commId);
    if (it == m_commsById.constEnd() || !it->active) return {};
    return it->worldRankSet();
}

int MpiCommunicatorRegistry::mapToWorldRank(const QString& commId, int subRank) const {
    const auto it = m_commsById.constFind(commId);
    if (it == m_commsById.constEnd() || !it->active) return -1;
    return it->worldRankForSubRank(subRank);
}

int MpiCommunicatorRegistry::mapToSubRank(const QString& commId, int worldRank) const {
    const auto it = m_commsById.constFind(commId);
    if (it == m_commsById.constEnd() || !it->active) return -1;
    return it->subRankForWorldRank(worldRank);
}

}  // namespace gridlock::core::mpi
