/// @file MpiQueueAnalyzer.hpp
/// @brief Point-to-point MPI message queue and non-blocking `MPI_Request` lifecycle analyzer.

#pragma once

#include "core/mpi/MpiCollectiveValidator.hpp"
#include "core/mpi/MpiDatatypeRegistry.hpp"
#include "core/mpi/MpiRmaTracker.hpp"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <utility>

class IBackendCoordinator;

namespace gridlock::core {

class ElfBinaryInspector;
namespace hpc {
class LibdwDwarfReader;
}

/// @brief Queue bucket classification for point-to-point MPI messages.
enum class MpiQueueCategory : int {
  /// @brief Pre-posted `MPI_Irecv` / `MPI_Recv` waiting for matching incoming data.
  PostedReceive = 0,
  /// @brief Arrived incoming message envelope with no matching posted receive yet.
  UnexpectedMessage = 1,
  /// @brief Active outgoing point-to-point send operation (`MPI_Isend`, `MPI_Send`).
  ActiveSend = 2,
};

/// @brief Diagnostic anomaly categories raised across MPI message queues and non-blocking requests.
enum class MpiQueueDiagnosticKind : int {
  /// @brief Sender and receiver peers match on communicator but disagree on tag.
  TagMismatch = 0,
  /// @brief Unmatched posted/active transfers point to non-reciprocating peer ranks.
  PartnerMismatch = 1,
  /// @brief Unexpected message remains unconsumed without a corresponding posted receive.
  UnmatchedUnexpected = 2,
  /// @brief Non-blocking `MPI_Request` handle was overwritten before `MPI_Wait`/`MPI_Test`.
  OverwrittenRequest = 3,
  /// @brief Non-blocking `MPI_Request` handle remained uncompleted at `MPI_Finalize`.
  OrphanedRequest = 4,
  /// @brief Matched sender and receiver disagree on flattened `MPI_Datatype` signature or receive capacity.
  DatatypeMismatch = 5,
  /// @brief Cross-rank collective call disagrees on `MPI_Op`, datatype, count, `root`, `MPI_IN_PLACE`, or NBC order.
  CollectiveSemanticMismatch = 6,
};

/// @brief Single point-to-point MPI queue entry (Posted Receive, Unexpected Message, or Active Send).
struct MpiQueueEntry {
  /// @brief Queue bucket holding this message.
  MpiQueueCategory category = MpiQueueCategory::PostedReceive;
  /// @brief Local rank owning this entry (destination for receive/unexpected, source for send).
  int rank = 0;
  /// @brief Partner rank ID, or negative for `MPI_ANY_SOURCE`.
  int peer = -1;
  /// @brief Message tag, or negative for `MPI_ANY_TAG`.
  int tag = 0;
  /// @brief Payload size in bytes.
  uint64_t bytes = 0;
  /// @brief Communicator display label (default `"MPI_COMM_WORLD"`).
  QString comm = QStringLiteral("MPI_COMM_WORLD");
  /// @brief Target-process buffer virtual address.
  uint64_t bufferAddr = 0;
  /// @brief Target-process `MPI_Request*` pointer address, if non-blocking.
  uint64_t requestPtr = 0;
  /// @brief Raw instruction pointer of the initiating MPI callsite.
  uint64_t callsitePc = 0;
  /// @brief Resolved source file path of the initiating callsite.
  QString callsiteFile;
  /// @brief Resolved 1-based source line number of the initiating callsite.
  int callsiteLine = 0;
  /// @brief Resolved caller function name.
  QString callsiteFunc;
  /// @brief Initiating MPI primitive name (`MPI_Irecv`, `MPI_Isend`, etc.).
  QString primitive;
  /// @brief Lifecycle status label (for example, `"PENDING"` or `"MISMATCH"`).
  QString status = QStringLiteral("PENDING");
  /// @brief Diagnostic hint describing matching peer/tag discrepancies or queue age.
  QString ageOrMatchHint;
  /// @brief Canonical `MPI_Datatype` signature (e.g. `"f64"`, `"vector(2,2,4,f64)"`, `"struct{i32,f64}"`).
  QString datatypeSignature;
  /// @brief Element count passed to the MPI point-to-point call.
  int elementCount = 0;
  /// @brief Decoded leading message elements captured from payload preview bytes.
  QString payloadPreview;
  /// @brief True when this entry participates in a detected queue or request anomaly.
  bool hasIssue = false;

  /// @brief Formats the directed `R<src> -> R<dst>` edge label for UI display.
  QString directionLabel() const;

  /// @brief Formats `callsiteFile:callsiteLine`, falling back to function or hex PC.
  QString formattedCallsite() const;

  /// @brief Constructs a `PostedReceive` queue entry.
  static MpiQueueEntry makePostedReceive(int dstRank, int srcPeer, int tag, uint64_t bytes,
                                         const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                                         uint64_t reqPtr = 0, const QString& file = {}, int line = 0,
                                         const QString& primitive = QStringLiteral("MPI_Irecv"));

  /// @brief Constructs an `UnexpectedMessage` queue entry.
  static MpiQueueEntry makeUnexpected(int dstRank, int srcPeer, int tag, uint64_t bytes,
                                      const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                                      uint64_t reqPtr = 0, const QString& file = {}, int line = 0);

  /// @brief Constructs an `ActiveSend` queue entry.
  static MpiQueueEntry makeActiveSend(int srcRank, int dstPeer, int tag, uint64_t bytes,
                                      const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                                      uint64_t reqPtr = 0, const QString& file = {}, int line = 0,
                                      const QString& primitive = QStringLiteral("MPI_Isend"));
};

/// @brief Tracked non-blocking `MPI_Request` handle from `MPI_Isend`/`MPI_Irecv` issuance until `MPI_Wait`, `MPI_Waitall`, or successful `MPI_Test`.
struct MpiOpenRequestEntry {
  /// @brief Owning zero-based MPI rank index.
  int rank = 0;
  /// @brief Target or source peer rank ID, or negative for `MPI_ANY_SOURCE`.
  int peer = -1;
  /// @brief Transfer direction (`"SEND"` or `"RECV"`).
  QString direction = QStringLiteral("SEND");
  /// @brief MPI message tag.
  int tag = 0;
  /// @brief Payload size in bytes.
  uint64_t bytes = 0;
  /// @brief Communicator display label.
  QString comm = QStringLiteral("MPI_COMM_WORLD");
  /// @brief Address of the `MPI_Request` handle in target memory.
  uint64_t requestPtr = 0;
  /// @brief Raw instruction pointer of the request-issuing callsite.
  uint64_t callsitePc = 0;
  /// @brief Resolved source file path of the callsite.
  QString callsiteFile;
  /// @brief Resolved 1-based source line number of the callsite.
  int callsiteLine = 0;
  /// @brief Resolved caller function name.
  QString callsiteFunc;
  /// @brief MPI primitive that allocated the handle (`MPI_Isend`, `MPI_Irecv`, etc.).
  QString primitive = QStringLiteral("MPI_Isend");
  /// @brief True if a second non-blocking call reused `requestPtr` before completion.
  bool overwritten = false;
  /// @brief True if the request remained open when the rank entered `MPI_Finalize`.
  bool orphanedAtFinalize = false;
  /// @brief True if the request is currently flagged as leaked or unwaited.
  bool orphaned = false;
  /// @brief Human-readable request lifecycle badge (`"ACTIVE"`, `"OVERWRITTEN"`, `"ORPHANED"`).
  QString status = QStringLiteral("ACTIVE");

  /// @brief Formats `callsiteFile:callsiteLine`, falling back to function or hex PC.
  QString formattedCallsite() const;
};

/// @brief Actionable diagnostic raised by `MpiQueueAnalyzer` for cross-rank message mismatches or `MPI_Request` lifecycle leaks.
struct MpiQueueDiagnostic {
  /// @brief Anomaly category (`TagMismatch`, `PartnerMismatch`, `OverwrittenRequest`, etc.).
  MpiQueueDiagnosticKind kind = MpiQueueDiagnosticKind::TagMismatch;
  /// @brief Rank on which the anomaly was observed.
  int rank = 0;
  /// @brief Peer rank involved in the mismatch, or `-1` when not applicable.
  int peer = -1;
  /// @brief Expected message tag when `kind == TagMismatch`, or `-1`.
  int expectedTag = -1;
  /// @brief Observed peer message tag when `kind == TagMismatch`, or `-1`.
  int actualTag = -1;
  /// @brief Offending `MPI_Request*` pointer address when applicable.
  uint64_t requestPtr = 0;
  /// @brief Resolved source file path of the offending callsite.
  QString callsiteFile;
  /// @brief Resolved 1-based line number of the offending callsite.
  int callsiteLine = 0;
  /// @brief Raw instruction pointer of the offending callsite.
  uint64_t callsitePc = 0;
  /// @brief Short diagnostic status badge.
  QString status;
  /// @brief Human-readable explanation of the mismatch or request leak.
  QString summary;
};

/// @brief Aggregated queue, open-request, and diagnostic snapshot across all ranks or filtered to a single rank.
struct MpiQueueSnapshot {
  /// @brief Active posted receive queue entries.
  QVector<MpiQueueEntry> postedReceives;
  /// @brief Arrived unexpected messages without a matching posted receive.
  QVector<MpiQueueEntry> unexpectedMessages;
  /// @brief In-flight point-to-point send entries.
  QVector<MpiQueueEntry> activeSends;
  /// @brief Uncompleted or overwritten non-blocking `MPI_Request` handles.
  QVector<MpiOpenRequestEntry> openRequests;
  /// @brief Cross-rank mismatch and request-leak diagnostics computed for this snapshot.
  QVector<MpiQueueDiagnostic> diagnostics;
  /// @brief Recorded blocking and non-blocking MPI collective calls across ranks.
  QVector<mpi::MpiCollectiveCallRecord> collectiveCalls;
  /// @brief Semantic validation and arrival-skew findings computed across collective calls.
  QVector<mpi::MpiCollectiveSemanticFinding> collectiveFindings;
  /// @brief Latest-arriving rank across skewed collectives, if arrival skew exceeds threshold.
  std::optional<mpi::MpiLateRankInfo> lateRank = std::nullopt;
  /// @brief Aggregated MPI-3/4 one-sided RMA windows/epochs and persistent/partitioned request audit report.
  mpi::MpiRmaAuditReport rmaReport;
};

/// @brief Stateful analyzer correlating MPI point-to-point queues and non-blocking `MPI_Request` lifecycles across ranks.
/// @par Ingestion Sources & DWARF Resolution
/// Supports two complementary data sources: (1) zero-stop lock-free POSIX shared memory rings written
/// by `LD_PRELOAD` `libgridlock_pmpi.so` under `/dev/shm/<prefix>_r<rank>`, and (2) stopped-rank
/// GDB/MI probes against OpenMPI/MPICH `MPIR_Recvq_*` debugger symbols. Raw return addresses captured
/// by PMPI are lazily mapped to `file:line` via cached `LibdwDwarfReader` instances (`m_dwarfReaders`)
/// and `m_callsiteCache`.
/// @par Threading & Lifetime
/// When `beginSharedMemorySession()` creates a prefix, `m_ownsShmPrefix` is true and both `clear()`
/// and the destructor unlink all associated `/dev/shm` segments to avoid leaking shared memory on
/// HPC login nodes.
class MpiQueueAnalyzer : public QObject {
  Q_OBJECT

 public:
  /// @brief Constructs the analyzer optionally attached to `coordinator`.
  explicit MpiQueueAnalyzer(::IBackendCoordinator* coordinator = nullptr,
                            QObject* parent = nullptr);

  /// @brief Destroys the analyzer and unlinks any owned POSIX shared-memory segments.
  ~MpiQueueAnalyzer() override;

  /// @brief Attaches or replaces the observed `IBackendCoordinator`.
  void setCoordinator(::IBackendCoordinator* coordinator);

  /// @brief Sets the non-owning `ElfBinaryInspector` used as a fallback for callsite symbol resolution.
  void setElfInspector(const ElfBinaryInspector* inspector);

  /// @brief Returns the configured `ElfBinaryInspector`, or nullptr.
  const ElfBinaryInspector* elfInspector() const noexcept { return m_elfInspector; }

  /// @brief Locates the compiled `libgridlock_pmpi.so` interposer library on disk, or returns an empty string if unavailable.
  static QString resolvePmpiLibraryPath();

  /// @brief Generates a unique POSIX SHM prefix (`/gridlock_pmpi_<uid>_<pid>_<seq>`), sweeps stale segments from dead GridLock PIDs, and marks ownership.
  /// @returns Generated SHM session prefix string.
  QString beginSharedMemorySession();

  /// @brief Returns the currently configured POSIX SHM session prefix.
  QString activeSharedMemoryPrefix() const { return m_shmPrefix; }

  /// @brief Returns true if this analyzer created and owns `activeSharedMemoryPrefix()`.
  bool ownsSharedMemoryPrefix() const noexcept { return m_ownsShmPrefix; }

  /// @brief Attaches to an externally managed POSIX SHM session `shmPrefix` without taking unlink ownership.
  void setSharedMemoryPrefix(const QString& shmPrefix);

  /// @brief Reads `/dev/shm/<shmPrefix>_r<rank>` segments for up to `maxRanks` ranks, merges their queue/request tables, and triggers `recomputeAnalysis()`.
  /// @param shmPrefix Shared-memory session prefix to inspect.
  /// @param maxRanks Maximum number of rank segments to probe.
  /// @returns True if at least one valid rank segment was ingested.
  bool ingestSharedMemorySession(const QString& shmPrefix, int maxRanks = 256);

  /// @brief Unlinks all POSIX shared-memory segments matching `shmPrefix`.
  static void cleanupSharedMemorySession(const QString& shmPrefix);

  /// @brief Removes orphaned `/dev/shm/gridlock_pmpi_*` segments belonging to dead PIDs owned by the current UID.
  static void sweepStaleSharedMemorySegments();

  /// @brief Returns true when a GDB/MI MPIR evaluation string represents null, zero, or an evaluation error.
  static bool isNullOrErrorMpirEval(const QString& value);

  /// @brief Parses OpenMPI/MPICH MPIR queue dump records in `rawDump` for `rank`.
  void ingestMpirQueueDump(int rank, const QString& rawDump);

  /// @brief Issues asynchronous GDB/MI evaluations against `MPIR_Recvq_posted_head_ptr` and `MPIR_Recvq_unexpected_head_ptr` while `rank` is stopped.
  void probeRankViaGdb(int rank);

  /// @brief Replaces the explicit queue buckets for `rank` and recomputes cross-rank matching.
  void setRankQueueEntries(int rank,
                           const QVector<MpiQueueEntry>& postedRecvs,
                           const QVector<MpiQueueEntry>& unexpectedMsgs,
                           const QVector<MpiQueueEntry>& activeSends);

  /// @brief Records a non-blocking `MPI_Isend` or `MPI_Irecv` issuance on `rank`, flagging an `OverwrittenRequest` diagnostic if `requestPtr` is already live.
  void recordRequestIssued(int rank, uint64_t requestPtr, const QString& primitive,
                           const QString& direction, int peer, int tag, uint64_t bytes,
                           const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                           const QString& callsiteFile = {}, int callsiteLine = 0,
                           uint64_t callsitePc = 0, const QString& callsiteFunc = {});

  /// @brief Marks an active `MPI_Request` completed (`MPI_Wait` or completed `MPI_Test`).
  void recordRequestCompleted(int rank, uint64_t requestPtr);

  /// @brief Handles `MPI_Test`, completing `requestPtr` only when `completedFlag` is true.
  void recordRequestTested(int rank, uint64_t requestPtr, bool completedFlag);

  /// @brief Marks a batch of `MPI_Request` pointers completed (`MPI_Waitall`).
  void recordRequestsCompletedAll(int rank, const QVector<uint64_t>& requestPtrs);

  /// @brief Marks any uncompleted `MPI_Request` handles on `rank` as paused-pending.
  void markRankPaused(int rank);

  /// @brief Flags any uncompleted `MPI_Request` handles on `rank` as `OrphanedRequest` leaks at `MPI_Finalize`.
  void markRankFinalizing(int rank);

  /// @brief Appends a recorded MPI collective call for cross-rank semantic and skew validation.
  void recordCollectiveCall(const mpi::MpiCollectiveCallRecord& call);

  /// @brief Replaces all recorded MPI collective calls for `rank` and triggers recomputation.
  void setRankCollectiveCalls(int rank, const QVector<mpi::MpiCollectiveCallRecord>& calls);

  /// @brief Accesses the tracked derived `MPI_Datatype` registry for payload decoding and signature inspection.
  mpi::MpiDatatypeRegistry& datatypeRegistry() noexcept { return m_datatypeRegistry; }
  const mpi::MpiDatatypeRegistry& datatypeRegistry() const noexcept { return m_datatypeRegistry; }

  /// @brief Accesses the MPI-3/4 RMA epoch and persistent/partitioned request tracker.
  mpi::MpiRmaTracker& rmaTracker() noexcept { return m_rmaTracker; }
  const mpi::MpiRmaTracker& rmaTracker() const noexcept { return m_rmaTracker; }

  /// @brief Correlates posted receives, unexpected messages, active sends, and open requests across all ranks to refresh `m_cachedSnapshot` and emit `queuesUpdated()`.
  void recomputeAnalysis();

  /// @brief Returns the latest analyzed snapshot, filtered to `rankFilter` when `rankFilter >= 0` or across all ranks when `rankFilter < 0`.
  MpiQueueSnapshot snapshot(int rankFilter = -1) const;

  /// @brief Clears all tracked queue entries, open requests, and diagnostics, unlinking the active SHM session when owned.
  void clear();

 signals:
  /// @brief Emitted whenever `m_cachedSnapshot` is recomputed or cleared.
  void queuesUpdated();

 private:
  struct PerRankQueueState {
    QVector<MpiQueueEntry> explicitPostedRecvs;
    QVector<MpiQueueEntry> explicitUnexpected;
    QVector<MpiQueueEntry> explicitActiveSends;
    QHash<uint64_t, MpiOpenRequestEntry> activeRequests;
    QVector<MpiOpenRequestEntry> overwrittenRequests;
    QVector<mpi::MpiCollectiveCallRecord> collectiveCalls;
    bool pausedFlagged = false;
    bool finalizingFlagged = false;
  };

  void resolveCallsiteIfNeeded(const QString& modulePath, uint64_t elfOffset, uint64_t rawPc,
                               QString& ioFile, int& ioLine, QString& ioFunc) const;

  QPointer<::IBackendCoordinator> m_coordinator;
  const ElfBinaryInspector* m_elfInspector = nullptr;
  QString m_shmPrefix;
  bool m_ownsShmPrefix = false;
  QHash<int, PerRankQueueState> m_rankStates;
  QHash<int, std::pair<int, bool>> m_pendingMpirEvalTokens;
  mpi::MpiDatatypeRegistry m_datatypeRegistry;
  mpi::MpiRmaTracker m_rmaTracker;
  MpiQueueSnapshot m_cachedSnapshot;
  mutable std::map<QString, std::unique_ptr<hpc::LibdwDwarfReader>> m_dwarfReaders;
  mutable QHash<QString, std::pair<QString, int>> m_callsiteCache;
};

}  // namespace gridlock::core
