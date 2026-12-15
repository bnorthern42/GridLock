/**
 * @file MpiQueueAnalyzer.cpp
 * @brief Implementation of MpiQueueAnalyzer: POSIX SHM PMPI ingestion, MPIR queue parsing,
 *        cross-rank tag/partner mismatch diagnostics, and MPI_Request leak tracking.
 */

#include "MpiQueueAnalyzer.hpp"

#include "../IBackendCoordinator.hpp"
#include "../dwarf/LibdwDwarfReader.hpp"
#include "../gdb/GdbRankCoordinator.hpp"
#include "../pmpi/GridlockPmpiShm.h"
#include "../../binary/ElfBinaryInspector.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <span>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

#ifndef GRIDLOCK_PMPI_BUILD_SO
#define GRIDLOCK_PMPI_BUILD_SO ""
#endif

namespace gridlock::core {

namespace {

bool sameComm(const QString& a, const QString& b) {
  const QString ta = a.trimmed().isEmpty() ? QStringLiteral("MPI_COMM_WORLD") : a.trimmed();
  const QString tb = b.trimmed().isEmpty() ? QStringLiteral("MPI_COMM_WORLD") : b.trimmed();
  return ta.compare(tb, Qt::CaseInsensitive) == 0;
}

bool peerMatchesPosted(int postedPeer, int senderRank) {
  return postedPeer < 0 || postedPeer == senderRank;
}

bool tagMatchesPosted(int postedTag, int msgTag) {
  return postedTag < 0 || postedTag == msgTag;
}


}  // namespace

void MpiQueueAnalyzer::recomputeAnalysis() {
  MpiQueueSnapshot snap;
  for (auto it = m_rankStates.constBegin(); it != m_rankStates.constEnd(); ++it) {
    for (const auto& pr : it.value().explicitPostedRecvs) snap.postedReceives.push_back(pr);
    for (const auto& ux : it.value().explicitUnexpected) snap.unexpectedMessages.push_back(ux);
    for (const auto& as : it.value().explicitActiveSends) snap.activeSends.push_back(as);
  }

  for (qsizetype si = 0; si < snap.activeSends.size(); ++si) {
    auto& send = snap.activeSends[si];
    if (send.peer < 0 || !m_rankStates.contains(send.peer)) continue;
    int matchedPostedIdx = -1;
    for (int pi = 0; pi < snap.postedReceives.size(); ++pi) {
      const auto& pr = snap.postedReceives[pi];
      if (pr.rank == send.peer && peerMatchesPosted(pr.peer, send.rank) &&
          tagMatchesPosted(pr.tag, send.tag) && sameComm(pr.comm, send.comm)) {
        matchedPostedIdx = pi;
        break;
      }
    }
    if (matchedPostedIdx >= 0) {
      auto& pr = snap.postedReceives[matchedPostedIdx];
      QString mismatchReason;
      if (!mpi::MpiDatatypeRegistry::signaturesCompatible(
              send.datatypeSignature, send.elementCount,
              pr.datatypeSignature, pr.elementCount,
              /*exactCount=*/false, &mismatchReason)) {
        send.hasIssue = true;
        send.status = QStringLiteral("DATATYPE MISMATCH");
        pr.hasIssue = true;
        pr.status = QStringLiteral("DATATYPE MISMATCH");
        snap.diagnostics.push_back({pr.requestPtr != 0ULL ? pr.requestPtr : send.requestPtr,
                                    pr.callsitePc != 0ULL ? pr.callsitePc : send.callsitePc,
                                    !pr.callsiteFile.isEmpty() ? pr.callsiteFile : send.callsiteFile,
                                    QStringLiteral("DATATYPE MISMATCH"),
                                    QStringLiteral("Datatype Mismatch R%1 -> R%2 (tag=%3): %4")
                                        .arg(send.rank).arg(pr.rank).arg(send.tag).arg(mismatchReason),
                                    MpiQueueDiagnosticKind::DatatypeMismatch, pr.rank, send.rank,
                                    pr.tag, send.tag,
                                    pr.callsiteLine > 0 ? pr.callsiteLine : send.callsiteLine});
      }
      continue;
    }
    bool alreadyUnexpected = false;
    for (const auto& ux : snap.unexpectedMessages) {
      if (ux.rank == send.peer && ux.peer == send.rank && ux.tag == send.tag && sameComm(ux.comm, send.comm)) {
        alreadyUnexpected = true;
        break;
      }
    }
    if (!alreadyUnexpected) {
      auto synth = MpiQueueEntry::makeUnexpected(send.peer, send.rank, send.tag, send.bytes,
                                                 send.comm, send.requestPtr,
                                                 send.callsiteFile, send.callsiteLine);
      synth.callsitePc = send.callsitePc;
      synth.callsiteFunc = send.callsiteFunc;
      synth.datatypeSignature = send.datatypeSignature;
      synth.elementCount = send.elementCount;
      synth.payloadPreview = send.payloadPreview;
      snap.unexpectedMessages.push_back(std::move(synth));
    }
  }

  for (int ui = 0; ui < snap.unexpectedMessages.size(); ++ui) {
    auto& ux = snap.unexpectedMessages[ui];
    int exactIdx = -1, tagMismatchIdx = -1, peerMismatchIdx = -1;
    for (int pi = 0; pi < snap.postedReceives.size(); ++pi) {
      const auto& pr = snap.postedReceives[pi];
      if (pr.rank != ux.rank || !sameComm(pr.comm, ux.comm)) continue;
      if (peerMatchesPosted(pr.peer, ux.peer) && tagMatchesPosted(pr.tag, ux.tag)) {
        exactIdx = pi;
        break;
      }
      if (peerMatchesPosted(pr.peer, ux.peer) && pr.tag >= 0 && pr.tag != ux.tag && tagMismatchIdx < 0) {
        tagMismatchIdx = pi;
      } else if (tagMatchesPosted(pr.tag, ux.tag) && pr.peer >= 0 && pr.peer != ux.peer) {
        if (peerMismatchIdx < 0 ||
            std::abs(pr.peer - ux.peer) < std::abs(snap.postedReceives[peerMismatchIdx].peer - ux.peer)) {
          peerMismatchIdx = pi;
        }
      }
    }

    if (exactIdx >= 0) {
      auto& pr = snap.postedReceives[exactIdx];
      QString mismatchReason;
      if (!mpi::MpiDatatypeRegistry::signaturesCompatible(
              ux.datatypeSignature, ux.elementCount,
              pr.datatypeSignature, pr.elementCount,
              /*exactCount=*/false, &mismatchReason)) {
        ux.hasIssue = true;
        ux.status = QStringLiteral("DATATYPE MISMATCH");
        pr.hasIssue = true;
        pr.status = QStringLiteral("DATATYPE MISMATCH");
        snap.diagnostics.push_back({pr.requestPtr != 0ULL ? pr.requestPtr : ux.requestPtr,
                                    pr.callsitePc != 0ULL ? pr.callsitePc : ux.callsitePc,
                                    !pr.callsiteFile.isEmpty() ? pr.callsiteFile : ux.callsiteFile,
                                    QStringLiteral("DATATYPE MISMATCH"),
                                    QStringLiteral("Datatype Mismatch R%1 -> R%2 (tag=%3): %4")
                                        .arg(ux.peer).arg(ux.rank).arg(ux.tag).arg(mismatchReason),
                                    MpiQueueDiagnosticKind::DatatypeMismatch, ux.rank, ux.peer,
                                    pr.tag, ux.tag,
                                    pr.callsiteLine > 0 ? pr.callsiteLine : ux.callsiteLine});
      } else {
        ux.status = QStringLiteral("MATCHABLE");
      }
      continue;
    }
    ux.hasIssue = true;
    if (tagMismatchIdx >= 0) {
      auto& pr = snap.postedReceives[tagMismatchIdx];
      pr.hasIssue = true;
      pr.status = QStringLiteral("TAG MISMATCH (expected %1, got %2)").arg(pr.tag).arg(ux.tag);
      ux.status = QStringLiteral("TAG MISMATCH (got %1, posted %2)").arg(ux.tag).arg(pr.tag);
      snap.diagnostics.push_back({pr.requestPtr != 0ULL ? pr.requestPtr : ux.requestPtr,
                                  pr.callsitePc != 0ULL ? pr.callsitePc : ux.callsitePc,
                                  !pr.callsiteFile.isEmpty() ? pr.callsiteFile : ux.callsiteFile,
                                  QStringLiteral("TAG MISMATCH"),
                                  QStringLiteral("Tag Mismatch on Rank %1 from Rank %2: arrived tag=%3 vs PostedReceive tag=%4 (%5)")
                                      .arg(ux.rank).arg(ux.peer).arg(ux.tag).arg(pr.tag).arg(pr.formattedCallsite()),
                                  MpiQueueDiagnosticKind::TagMismatch, ux.rank, ux.peer, pr.tag, ux.tag,
                                  pr.callsiteLine > 0 ? pr.callsiteLine : ux.callsiteLine});
    } else if (peerMismatchIdx >= 0) {
      auto& pr = snap.postedReceives[peerMismatchIdx];
      pr.hasIssue = true;
      const bool offByOne = (std::abs(pr.peer - ux.peer) == 1);
      const QString label = offByOne ? QStringLiteral("OFF-BY-ONE PEER") : QStringLiteral("PEER MISMATCH");
      pr.status = QStringLiteral("%1 (expected %2, got %3)").arg(label).arg(pr.peer).arg(ux.peer);
      ux.status = pr.status;
      snap.diagnostics.push_back({pr.requestPtr,
                                  pr.callsitePc,
                                  !pr.callsiteFile.isEmpty() ? pr.callsiteFile : ux.callsiteFile,
                                  label,
                                  QStringLiteral("%1 on Rank %2 (tag=%3): message from Rank %4 while PostedReceive waits on Rank %5 (%6)")
                                      .arg(label).arg(ux.rank).arg(ux.tag).arg(ux.peer).arg(pr.peer).arg(pr.formattedCallsite()),
                                  MpiQueueDiagnosticKind::PartnerMismatch, ux.rank, ux.peer, pr.tag, ux.tag,
                                  pr.callsiteLine > 0 ? pr.callsiteLine : ux.callsiteLine});
    } else {
      ux.status = QStringLiteral("UNMATCHED UNEXPECTED");
      snap.diagnostics.push_back({ux.requestPtr, ux.callsitePc, ux.callsiteFile,
                                  QStringLiteral("UNMATCHED"),
                                  QStringLiteral("Unmatched Unexpected Message on Rank %1 from Rank %2 (tag=%3, %4 B)")
                                      .arg(ux.rank).arg(ux.peer).arg(ux.tag).arg(ux.bytes),
                                  MpiQueueDiagnosticKind::UnmatchedUnexpected, ux.rank, ux.peer, -1, ux.tag,
                                  ux.callsiteLine});
    }
  }

  for (auto& send : snap.activeSends) {
    for (const auto& d : snap.diagnostics) {
      if (d.rank == send.peer && d.peer == send.rank && d.actualTag == send.tag) {
        send.hasIssue = true;
        send.status = d.status;
        break;
      }
    }
  }

  for (auto it = m_rankStates.constBegin(); it != m_rankStates.constEnd(); ++it) {
    const int rank = it.key();
    const auto& st = it.value();
    for (const auto& ov : st.overwrittenRequests) {
      snap.openRequests.push_back(ov);
      snap.diagnostics.push_back({ov.requestPtr, ov.callsitePc, ov.callsiteFile,
                                  QStringLiteral("OVERWRITTEN LEAK"),
                                  QStringLiteral("Overwritten MPI_Request 0x%1 on Rank %2 (%3 -> peer %4, tag=%5 at %6) before MPI_Wait/Test")
                                      .arg(ov.requestPtr, 0, 16).arg(rank).arg(ov.primitive)
                                      .arg(ov.peer).arg(ov.tag).arg(ov.formattedCallsite()),
                                  MpiQueueDiagnosticKind::OverwrittenRequest, rank, ov.peer, -1, ov.tag,
                                  ov.callsiteLine});
    }
    for (auto reqIt = st.activeRequests.constBegin(); reqIt != st.activeRequests.constEnd(); ++reqIt) {
      MpiOpenRequestEntry req = reqIt.value();
      if (st.finalizingFlagged || req.orphanedAtFinalize) {
        req.orphanedAtFinalize = true;
        req.orphaned = true;
        req.status = QStringLiteral("ORPHANED AT FINALIZE");
      } else if (st.pausedFlagged) {
        req.orphaned = true;
        req.status = QStringLiteral("UNWAITED (PAUSED)");
      } else {
        req.status = QStringLiteral("ACTIVE");
      }
      snap.openRequests.push_back(req);
      if (req.orphanedAtFinalize || st.pausedFlagged) {
        snap.diagnostics.push_back({req.requestPtr, req.callsitePc, req.callsiteFile, req.status,
                                    QStringLiteral("%1 MPI_Request 0x%2 on Rank %3 (%4 peer %5, tag=%6 at %7)")
                                        .arg(req.orphanedAtFinalize ? QStringLiteral("Orphaned") : QStringLiteral("Unwaited"))
                                        .arg(req.requestPtr, 0, 16).arg(rank).arg(req.primitive)
                                        .arg(req.peer).arg(req.tag).arg(req.formattedCallsite()),
                                    MpiQueueDiagnosticKind::OrphanedRequest, rank, req.peer, -1, req.tag,
                                    req.callsiteLine});
      }
    }
    for (const auto& coll : st.collectiveCalls) {
      snap.collectiveCalls.push_back(coll);
    }
  }

  const mpi::MpiCollectiveValidationReport collReport =
      mpi::MpiCollectiveValidator::validate(snap.collectiveCalls);
  snap.collectiveFindings = collReport.findings;
  snap.lateRank = collReport.lateRank;
  for (const auto& f : snap.collectiveFindings) {
    if (!f.isError) continue;
    const int primaryRank = f.involvedRanks.isEmpty() ? 0 : f.involvedRanks.first();
    snap.diagnostics.push_back({0ULL, 0ULL, {},
                                mpi::MpiCollectiveValidator::issueKindLabel(f.kind),
                                f.summary,
                                MpiQueueDiagnosticKind::CollectiveSemanticMismatch, primaryRank, -1,
                                -1, -1, 0});
  }

  snap.rmaReport = m_rmaTracker.buildReport();

  m_cachedSnapshot = std::move(snap);
  emit queuesUpdated();
}

MpiQueueSnapshot MpiQueueAnalyzer::snapshot(int rankFilter) const {
  if (rankFilter < 0) return m_cachedSnapshot;
  MpiQueueSnapshot filtered;
  for (const auto& e : m_cachedSnapshot.postedReceives) if (e.rank == rankFilter) filtered.postedReceives.push_back(e);
  for (const auto& e : m_cachedSnapshot.unexpectedMessages) if (e.rank == rankFilter) filtered.unexpectedMessages.push_back(e);
  for (const auto& e : m_cachedSnapshot.activeSends) if (e.rank == rankFilter) filtered.activeSends.push_back(e);
  for (const auto& r : m_cachedSnapshot.openRequests) if (r.rank == rankFilter) filtered.openRequests.push_back(r);
  for (const auto& d : m_cachedSnapshot.diagnostics) if (d.rank == rankFilter) filtered.diagnostics.push_back(d);
  for (const auto& c : m_cachedSnapshot.collectiveCalls) if (c.rank == rankFilter) filtered.collectiveCalls.push_back(c);
  for (const auto& f : m_cachedSnapshot.collectiveFindings) {
    if (f.involvedRanks.isEmpty() || f.involvedRanks.contains(rankFilter)) {
      filtered.collectiveFindings.push_back(f);
    }
  }
  if (m_cachedSnapshot.lateRank.has_value() && m_cachedSnapshot.lateRank->rank == rankFilter) {
    filtered.lateRank = m_cachedSnapshot.lateRank;
  }
  return filtered;
}

void MpiQueueAnalyzer::clear() {
  if (!m_shmPrefix.isEmpty()) {
    if (m_ownsShmPrefix) cleanupSharedMemorySession(m_shmPrefix);
    m_shmPrefix.clear();
  }
  m_ownsShmPrefix = false;
  m_pendingMpirEvalTokens.clear();
  m_rankStates.clear();
  m_datatypeRegistry.clear();
  m_rmaTracker.clear();
  m_dwarfReaders.clear();
  m_callsiteCache.clear();
  m_cachedSnapshot = {};
  emit queuesUpdated();
}

}  // namespace gridlock::core
