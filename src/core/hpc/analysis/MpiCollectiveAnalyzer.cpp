/**
 * @file MpiCollectiveAnalyzer.cpp
 * @brief Implementation of MPI/UCX/OFI progress-spin classification, caller unwinding,
 *        Collective Alignment Matrix grouping/mismatch detection, and single-rank resume guard.
 */

#include "MpiCollectiveAnalyzer.hpp"

#include <algorithm>

#include <QFileInfo>
#include <QSet>
#include <QStringList>

#include "../../../RankState.hpp"
#include "../dap/DapCoordinator.hpp"
#include "../gdb/GdbRankCoordinator.hpp"

namespace gridlock::core {
namespace {

struct MpiCanonicalEntry {
  const char* lowerStem;
  const char* canonicalName;
  bool isCollective;
};

constexpr MpiCanonicalEntry kKnownMpiPrimitives[] = {
    {"allreduce", "MPI_Allreduce", true},
    {"iallreduce", "MPI_Iallreduce", true},
    {"bcast", "MPI_Bcast", true},
    {"ibcast", "MPI_Ibcast", true},
    {"barrier", "MPI_Barrier", true},
    {"ibarrier", "MPI_Ibarrier", true},
    {"reduce_scatter_block", "MPI_Reduce_scatter_block", true},
    {"reduce_scatter", "MPI_Reduce_scatter", true},
    {"reduce", "MPI_Reduce", true},
    {"ireduce", "MPI_Ireduce", true},
    {"allgatherv", "MPI_Allgatherv", true},
    {"allgather", "MPI_Allgather", true},
    {"gatherv", "MPI_Gatherv", true},
    {"gather", "MPI_Gather", true},
    {"scatterv", "MPI_Scatterv", true},
    {"scatter", "MPI_Scatter", true},
    {"alltoallw", "MPI_Alltoallw", true},
    {"alltoallv", "MPI_Alltoallv", true},
    {"alltoall", "MPI_Alltoall", true},
    {"exscan", "MPI_Exscan", true},
    {"scan", "MPI_Scan", true},
    {"finalize", "MPI_Finalize", true},
    {"init_thread", "MPI_Init_thread", true},
    {"init", "MPI_Init", true},
    {"sendrecv_replace", "MPI_Sendrecv_replace", false},
    {"sendrecv", "MPI_Sendrecv", false},
    {"waitall", "MPI_Waitall", false},
    {"waitany", "MPI_Waitany", false},
    {"waitsome", "MPI_Waitsome", false},
    {"wait", "MPI_Wait", false},
    {"ssend", "MPI_Ssend", false},
    {"bsend", "MPI_Bsend", false},
    {"rsend", "MPI_Rsend", false},
    {"isend", "MPI_Isend", false},
    {"irecv", "MPI_Irecv", false},
    {"send", "MPI_Send", false},
    {"recv", "MPI_Recv", false},
    {"probe", "MPI_Probe", false},
};

QString stripSymbolDecorations(const QString& rawSymbol) {
  QString sym = rawSymbol.trimmed();
  const int paren = sym.indexOf(QLatin1Char('('));
  if (paren > 0) sym = sym.left(paren).trimmed();
  const int at = sym.indexOf(QLatin1Char('@'));
  if (at > 0) sym = sym.left(at).trimmed();
  while (sym.endsWith(QLatin1Char('_')) && sym.size() > 4) {
    sym.chop(1);
  }
  return sym;
}

bool isRuntimeLibraryPath(const QString& pathLower) {
  if (pathLower.isEmpty()) return false;
  static const char* const kLibTokens[] = {
      "libmpi",      "libopen-pal", "libopen-rte", "libucp",    "libucs",
      "libuct",      "libfabric",   "libpsm2",     "libpmix",   "libmpich",
      "mca_pml_",    "mca_btl_",    "mca_coll_",   "mca_mtl_",  "/openmpi/",
      "/mpich/",     "/ucx/",       "/libfabric/", "libc.so",   "libpthread",
  };
  for (const char* tok : kLibTokens) {
    if (pathLower.contains(QLatin1String(tok))) return true;
  }
  return false;
}

bool isRuntimeFunctionName(const QString& fnLower) {
  if (fnLower.isEmpty() || fnLower == QLatin1String("??")) return false;
  static const char* const kPrefixes[] = {
      "mpi_",          "pmpi_",         "ompi_",        "mpir_",
      "mpid_",         "mpidi_",        "opal_",        "orte_",
      "prte_",         "mca_btl_",      "mca_pml_",     "mca_coll_",
      "mca_mtl_",      "ucp_",          "uct_",         "ucs_",
      "ucm_",          "fi_",           "ofi_",         "rxm_",
      "psm2_",         "pmix_",
  };
  for (const char* pfx : kPrefixes) {
    if (fnLower.startsWith(QLatin1String(pfx))) return true;
  }
  if (fnLower.contains(QLatin1String("_progress")) &&
      (fnLower.contains(QLatin1String("btl")) || fnLower.contains(QLatin1String("pml")) ||
       fnLower.contains(QLatin1String("opal")) || fnLower.contains(QLatin1String("ucp")) ||
       fnLower.contains(QLatin1String("uct")) || fnLower.contains(QLatin1String("ofi")))) {
    return true;
  }
  static const char* const kPollingSyscalls[] = {
      "poll", "__poll", "ppoll", "epoll_wait", "epoll_pwait",
      "sched_yield", "nanosleep", "clock_nanosleep", "__lll_lock_wait", "futex",
  };
  for (const char* sc : kPollingSyscalls) {
    if (fnLower == QLatin1String(sc)) return true;
  }
  return false;
}

}  // namespace

MpiCollectiveAnalyzer::MpiCollectiveAnalyzer(::IBackendCoordinator* coordinator, QObject* parent)
    : QObject(parent) {
  setCoordinator(coordinator);
}

void MpiCollectiveAnalyzer::setCoordinator(::IBackendCoordinator* coordinator) {
  if (m_coordinator == coordinator) return;
  if (m_coordinator) {
    QObject::disconnect(m_coordinator.data(), nullptr, this, nullptr);
  }
  m_coordinator = coordinator;
  reset();
  if (!m_coordinator) return;

  connect(m_coordinator.data(), &::IBackendCoordinator::stackTraceUpdated,
          this, &MpiCollectiveAnalyzer::updateRankBacktrace);
  if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator.data())) {
    connect(gdb, &gridlock::GdbRankCoordinator::rankStateChanged,
            this, &MpiCollectiveAnalyzer::updateRankExecutionState);
  } else if (auto* dap = dynamic_cast<DapCoordinator*>(m_coordinator.data())) {
    connect(dap, &DapCoordinator::stateChanged, this, [this](SessionState st) {
      if (st == SessionState::Running || st == SessionState::Disconnected) reset();
    });
  }
}

QString MpiCollectiveAnalyzer::extractCanonicalMpiSymbol(const QString& rawSymbol) {
  const QString clean = stripSymbolDecorations(rawSymbol);
  const QString lower = clean.toLower();
  if (lower.isEmpty()) return {};

  auto matchStem = [](const QString& stem) -> QString {
    for (const auto& entry : kKnownMpiPrimitives) {
      if (stem == QLatin1String(entry.lowerStem)) {
        return QString::fromLatin1(entry.canonicalName);
      }
    }
    return {};
  };

  for (const char* pfx : {"pmpi_", "mpi_", "ompi_mpi_", "mpir_"}) {
    const QLatin1String prefix(pfx);
    if (lower.startsWith(prefix)) {
      const QString stem = lower.mid(prefix.size());
      if (const QString known = matchStem(stem); !known.isEmpty()) return known;
      if (lower.startsWith(QLatin1String("mpi_")) || lower.startsWith(QLatin1String("pmpi_"))) {
        const QString tail = clean.mid(lower.startsWith(QLatin1String("pmpi_")) ? 5 : 4);
        if (!tail.isEmpty()) return QStringLiteral("MPI_") + tail;
      }
    }
  }

  if (lower.startsWith(QLatin1String("ompi_coll_")) || lower.startsWith(QLatin1String("mpir_"))) {
    for (const auto& entry : kKnownMpiPrimitives) {
      if (entry.isCollective && lower.contains(QLatin1String(entry.lowerStem))) {
        return QString::fromLatin1(entry.canonicalName);
      }
    }
  }
  return {};
}

bool MpiCollectiveAnalyzer::isCollectiveMpiSymbol(const QString& mpiSymbol) {
  const QString lower = stripSymbolDecorations(mpiSymbol).toLower();
  const QString stem = lower.startsWith(QLatin1String("pmpi_"))
                           ? lower.mid(5)
                           : (lower.startsWith(QLatin1String("mpi_")) ? lower.mid(4) : lower);
  for (const auto& entry : kKnownMpiPrimitives) {
    if (stem == QLatin1String(entry.lowerStem)) return entry.isCollective;
  }
  return false;
}

bool MpiCollectiveAnalyzer::isMpiOrFabricRuntimeFrame(const StackFrameEntry& frame) {
  const QString fnClean = stripSymbolDecorations(frame.function);
  const QString fnLower = fnClean.toLower();
  const QString fileLower = frame.file.trimmed().toLower();
  if (isRuntimeLibraryPath(fileLower) || isRuntimeFunctionName(fnLower)) {
    return true;
  }
  if (fnLower == QLatin1String("??") && (fileLower.isEmpty() || frame.line <= 0)) {
    return true;
  }
  return false;
}

QString MpiCollectiveAnalyzer::formatCompactRankSet(const QVector<int>& sortedRanks) {
  if (sortedRanks.isEmpty()) return QStringLiteral("—");
  QStringList parts;
  int i = 0;
  while (i < sortedRanks.size()) {
    const int start = sortedRanks[i];
    int end = start;
    while (i + 1 < sortedRanks.size() && sortedRanks[i + 1] == end + 1) {
      ++i;
      end = sortedRanks[i];
    }
    if (end == start) {
      parts.append(QStringLiteral("R%1").arg(start));
    } else if (end == start + 1) {
      parts.append(QStringLiteral("R%1, R%2").arg(start).arg(end));
    } else {
      parts.append(QStringLiteral("R%1-R%2").arg(start).arg(end));
    }
    ++i;
  }
  return QStringLiteral("%1 (%2)").arg(parts.join(QStringLiteral(", "))).arg(sortedRanks.size());
}

RankCollectiveState MpiCollectiveAnalyzer::classifyFrames(int rankId,
                                                          const QVector<StackFrameEntry>& frames) {
  RankCollectiveState out;
  out.rank = rankId;
  out.isActive = true;
  out.isRunning = false;
  if (frames.isEmpty()) return out;

  // Check whether top frame(s) sit inside MPI/UCX/OFI/PAL progress or an MPI_* entry point.
  const bool topInRuntime = isMpiOrFabricRuntimeFrame(frames.first()) ||
                            !extractCanonicalMpiSymbol(frames.first().function).isEmpty();
  if (!topInRuntime) {
    out.inMpiWait = false;
    out.callerFile = frames.first().file;
    out.callerLine = frames.first().line;
    out.callerFunc = frames.first().function;
    out.callerAddress = frames.first().address;
    return out;
  }

  // Ensure an OS polling syscall (`poll`/`epoll_wait`) at frame 0 is backed by MPI/fabric below it.
  bool confirmedMpiOrFabric = false;
  for (const auto& f : frames) {
    const QString fnLower = stripSymbolDecorations(f.function).toLower();
    const QString fileLower = f.file.trimmed().toLower();
    if (!extractCanonicalMpiSymbol(f.function).isEmpty() || isRuntimeLibraryPath(fileLower) ||
        fnLower.startsWith(QLatin1String("opal_")) || fnLower.startsWith(QLatin1String("mca_")) ||
        fnLower.startsWith(QLatin1String("ompi_")) || fnLower.startsWith(QLatin1String("mpir_")) ||
        fnLower.startsWith(QLatin1String("mpid")) || fnLower.startsWith(QLatin1String("ucp_")) ||
        fnLower.startsWith(QLatin1String("uct_")) || fnLower.startsWith(QLatin1String("fi_")) ||
        fnLower.startsWith(QLatin1String("ofi_")) || fnLower.contains(QLatin1String("_progress"))) {
      confirmedMpiOrFabric = true;
      break;
    }
  }
  if (!confirmedMpiOrFabric) {
    out.callerFile = frames.first().file;
    out.callerLine = frames.first().line;
    out.callerFunc = frames.first().function;
    out.callerAddress = frames.first().address;
    return out;
  }

  out.inMpiWait = true;

  // Extract innermost canonical MPI_* symbol (preferring explicit MPI_*/PMPI_* wrapper over coll helper).
  QString fallbackCollSym;
  for (const auto& f : frames) {
    const QString cleanLower = stripSymbolDecorations(f.function).toLower();
    const QString sym = extractCanonicalMpiSymbol(f.function);
    if (sym.isEmpty()) continue;
    if (cleanLower.startsWith(QLatin1String("mpi_")) || cleanLower.startsWith(QLatin1String("pmpi_"))) {
      out.collective = sym;
      break;
    }
    if (fallbackCollSym.isEmpty()) fallbackCollSym = sym;
  }
  if (out.collective.isEmpty()) out.collective = fallbackCollSym;
  out.isCollective = isCollectiveMpiSymbol(out.collective);

  // Unwind past all MPI/UCX/OFI/PAL runtime frames to the first user/solver caller frame.
  for (const auto& f : frames) {
    if (!isMpiOrFabricRuntimeFrame(f)) {
      out.callerFile = f.file;
      out.callerLine = f.line;
      out.callerFunc = f.function;
      out.callerAddress = f.address;
      break;
    }
  }
  if (out.callerFile.isEmpty() && out.callerFunc.isEmpty()) {
    for (const auto& f : frames) {
      if (!f.file.isEmpty() && f.line > 0 && !isRuntimeLibraryPath(f.file.toLower())) {
        out.callerFile = f.file;
        out.callerLine = f.line;
        out.callerFunc = f.function;
        out.callerAddress = f.address;
        break;
      }
    }
  }

  out.statusBadge = out.collective.isEmpty()
                        ? QStringLiteral("[MPI WAIT]")
                        : QStringLiteral("[MPI WAIT] (%1)").arg(out.collective);
  return out;
}

void MpiCollectiveAnalyzer::reset(int configuredRanks) {
  m_ranks.clear();
  m_groups.clear();
  m_hasMismatch = false;
  for (int r = 0; r < configuredRanks; ++r) {
    RankCollectiveState st;
    st.rank = r;
    st.isActive = false;
    m_ranks.insert(r, st);
  }
  emit collectiveAlignmentUpdated();
}

void MpiCollectiveAnalyzer::updateRankBacktrace(int rankId, const QVector<StackFrameEntry>& frames) {
  if (rankId < 0) return;
  if (frames.isEmpty()) {
    if (m_coordinator && m_coordinator->processCount() == 0) reset();
    return;
  }
  RankCollectiveState classified = classifyFrames(rankId, frames);
  classified.isActive = true;
  classified.isRunning = false;
  m_ranks[rankId] = classified;
  recomputeAlignment();
  emit collectiveAlignmentUpdated();
}

void MpiCollectiveAnalyzer::updateRankExecutionState(int rankId, const gridlock::RankState& state) {
  if (rankId < 0) return;
  if (state.isIdle() || state.isExited()) {
    auto& entry = m_ranks[rankId];
    entry = RankCollectiveState{};
    entry.rank = rankId;
    entry.isActive = false;
    recomputeAlignment();
    emit collectiveAlignmentUpdated();
  } else if (state.isRunning()) {
    auto& entry = m_ranks[rankId];
    entry = RankCollectiveState{};
    entry.rank = rankId;
    entry.isActive = true;
    entry.isRunning = true;
    recomputeAlignment();
    emit collectiveAlignmentUpdated();
  }
}

void MpiCollectiveAnalyzer::recomputeAlignment() {
  m_groups.clear();
  m_hasMismatch = false;

  struct GroupKey {
    QString callerLoc;
    QString collective;
    bool isCollective = false;
    QString callerFile;
    int callerLine = 0;
    QString callerFunc;
    QVector<int> ranks;
  };
  QVector<GroupKey> buckets;
  int collectiveBucketCount = 0;
  int nonCollectiveStoppedRanks = 0;

  for (auto it = m_ranks.begin(); it != m_ranks.end(); ++it) {
    RankCollectiveState& rs = it.value();
    rs.mismatch = false;
    if (!rs.isActive || rs.isRunning) continue;
    if (rs.callerFile.isEmpty() && rs.callerFunc.isEmpty() && !rs.inMpiWait) continue;

    const QString locLabel = (!rs.callerFile.isEmpty() && rs.callerLine > 0)
                                 ? QStringLiteral("%1:%2")
                                       .arg(QFileInfo(rs.callerFile).fileName())
                                       .arg(rs.callerLine)
                                 : (!rs.callerFunc.isEmpty() ? rs.callerFunc : QStringLiteral("(unknown)"));
    const QString collLabel = rs.inMpiWait ? (rs.collective.isEmpty() ? QStringLiteral("MPI_Progress") : rs.collective)
                                           : QString();

    int foundIdx = -1;
    for (int i = 0; i < buckets.size(); ++i) {
      if (buckets[i].callerLoc == locLabel && buckets[i].collective == collLabel) {
        foundIdx = i;
        break;
      }
    }
    if (foundIdx < 0) {
      GroupKey gk;
      gk.callerLoc = locLabel;
      gk.collective = collLabel;
      gk.isCollective = rs.isCollective;
      gk.callerFile = rs.callerFile;
      gk.callerLine = rs.callerLine;
      gk.callerFunc = rs.callerFunc;
      gk.ranks.append(rs.rank);
      buckets.append(gk);
      if (rs.isCollective) ++collectiveBucketCount;
    } else {
      buckets[foundIdx].ranks.append(rs.rank);
    }
    if (!rs.isCollective) ++nonCollectiveStoppedRanks;
  }

  const bool splitCollectives = (collectiveBucketCount > 1);
  const bool mixedWithUserLine = (collectiveBucketCount >= 1 && nonCollectiveStoppedRanks >= 1);
  m_hasMismatch = splitCollectives || mixedWithUserLine;

  m_groups.reserve(buckets.size());
  for (auto& b : buckets) {
    std::sort(b.ranks.begin(), b.ranks.end());
    CollectiveAlignmentGroup grp;
    grp.callerLocation = b.callerLoc;
    grp.callerFile = b.callerFile;
    grp.callerLine = b.callerLine;
    grp.callerFunc = b.callerFunc;
    grp.collective = b.collective;
    grp.ranks = b.ranks;
    grp.rankSetLabel = formatCompactRankSet(b.ranks);
    grp.isMismatch = m_hasMismatch;
    if (!m_hasMismatch) {
      grp.status = QStringLiteral("ALIGNED");
    } else if (splitCollectives && b.isCollective) {
      grp.status = QStringLiteral("MISMATCH: SPLIT COLLECTIVES");
    } else {
      grp.status = QStringLiteral("MISMATCH: PEER AT USER LINE");
    }
    m_groups.append(grp);
  }

  if (m_hasMismatch) {
    for (auto it = m_ranks.begin(); it != m_ranks.end(); ++it) {
      if (it.value().isActive && !it.value().isRunning) {
        it.value().mismatch = true;
      }
    }
  }
}

QVector<RankCollectiveState> MpiCollectiveAnalyzer::rankStates() const {
  QVector<RankCollectiveState> out;
  out.reserve(m_ranks.size());
  for (auto it = m_ranks.cbegin(); it != m_ranks.cend(); ++it) {
    if (it.value().isActive || !it.value().callerFile.isEmpty() || it.value().inMpiWait) {
      out.append(it.value());
    }
  }
  std::sort(out.begin(), out.end(), [](const RankCollectiveState& a, const RankCollectiveState& b) {
    return a.rank < b.rank;
  });
  return out;
}

std::optional<RankCollectiveState> MpiCollectiveAnalyzer::rankState(int rankId) const {
  const auto it = m_ranks.constFind(rankId);
  if (it == m_ranks.constEnd()) return std::nullopt;
  return it.value();
}

bool MpiCollectiveAnalyzer::shouldGuardSingleRankContinue(int targetRank,
                                                          bool isAllRanksScope,
                                                          QString* outWarningMessage) const {
  if (isAllRanksScope || targetRank < 0) return false;
  const int procCount = m_coordinator ? m_coordinator->processCount() : 0;
  int activeCount = 0;
  for (auto it = m_ranks.cbegin(); it != m_ranks.cend(); ++it) {
    if (it.value().isActive) ++activeCount;
  }
  if ((std::max)(procCount, activeCount) <= 1) return false;

  const auto it = m_ranks.constFind(targetRank);
  if (it == m_ranks.constEnd()) return false;
  const RankCollectiveState& st = it.value();
  if (!st.isActive || st.isRunning || !st.inMpiWait || !st.isCollective) return false;

  if (outWarningMessage) {
    const QString loc = (!st.callerFile.isEmpty() && st.callerLine > 0)
                            ? QStringLiteral("%1:%2")
                                  .arg(QFileInfo(st.callerFile).fileName())
                                  .arg(st.callerLine)
                            : st.callerFunc;
    *outWarningMessage =
        tr("Rank %1 is currently waiting inside %2 (%3).\n\n"
           "Resuming a single rank inside an MPI collective synchronization point "
           "will stall until all communicator peers enter %2.")
            .arg(targetRank)
            .arg(st.collective, loc.isEmpty() ? tr("MPI runtime") : loc);
  }
  return true;
}

}  // namespace gridlock::core
