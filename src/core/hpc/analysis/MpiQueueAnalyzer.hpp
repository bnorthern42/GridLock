// Point-to-point MPI message queue and non-blocking `MPI_Request` lifecycle
// analyzer.
//
// Ingests per-rank Posted Receives, Unexpected Messages, Active Sends, and open
// `MPI_Request` handles from either `libgridlock_pmpi.so` POSIX shared memory
// segments (`/dev/shm/gridlock_pmpi_*`) or OpenMPI/MPICH MPIR debugger symbols,
// resolves raw callsite PCs via DWARF, and detects cross-rank tag/partner
// mismatches plus overwritten or orphaned request leaks.

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <utility>

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

class IBackendCoordinator;

namespace gridlock::core {

class ElfBinaryInspector;
namespace hpc {
class LibdwDwarfReader;
}

// Queue bucket classification for point-to-point MPI messages.
enum class MpiQueueCategory : int {
  PostedReceive = 0,
  UnexpectedMessage = 1,
  ActiveSend = 2,
};

// Diagnostic anomaly categories raised across MPI message queues and
// non-blocking requests.
enum class MpiQueueDiagnosticKind : int {
  TagMismatch = 0,
  PartnerMismatch = 1,
  UnmatchedUnexpected = 2,
  OverwrittenRequest = 3,
  OrphanedRequest = 4,
};

// Single point-to-point MPI queue entry (Posted Receive, Unexpected Message, or
// Active Send).
struct MpiQueueEntry {
  // Queue bucket holding this message.
  MpiQueueCategory category = MpiQueueCategory::PostedReceive;
  // Local rank owning this entry (destination for receive/unexpected, source
  // for send).
  int rank = 0;
  // Partner rank ID, or negative for `MPI_ANY_SOURCE`.
  int peer = -1;
  // Message tag, or negative for `MPI_ANY_TAG`.
  int tag = 0;
  // Payload size in bytes.
  uint64_t bytes = 0;
  // Communicator display label (default `"MPI_COMM_WORLD"`).
  QString comm = QStringLiteral("MPI_COMM_WORLD");
  // Target-process buffer virtual address.
  uint64_t bufferAddr = 0;
  // Target-process `MPI_Request*` pointer address, if non-blocking.
  uint64_t requestPtr = 0;
  // Raw instruction pointer of the initiating MPI callsite.
  uint64_t callsitePc = 0;
  // Resolved source file path of the initiating callsite.
  QString callsiteFile;
  // Resolved 1-based source line number of the initiating callsite.
  int callsiteLine = 0;
  // Resolved caller function name.
  QString callsiteFunc;
  // Initiating MPI primitive name (`MPI_Irecv`, `MPI_Isend`, etc.).
  QString primitive;
  // Lifecycle status label (for example, `"PENDING"` or `"MISMATCH"`).
  QString status = QStringLiteral("PENDING");
  // Diagnostic hint describing matching peer/tag discrepancies or queue age.
  QString ageOrMatchHint;
  // True when this entry participates in a detected queue or request anomaly.
  bool hasIssue = false;

  // Formats the directed `R<src> -> R<dst>` edge label for UI display.
  QString directionLabel() const;

  // Formats `callsiteFile:callsiteLine`, falling back to function or hex PC.
  QString formattedCallsite() const;

  // Constructs a `PostedReceive` queue entry.
  static MpiQueueEntry makePostedReceive(int dstRank, int srcPeer, int tag, uint64_t bytes,
                                         const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                                         uint64_t reqPtr = 0, const QString& file = {}, int line = 0,
                                         const QString& primitive = QStringLiteral("MPI_Irecv"));

  // Constructs an `UnexpectedMessage` queue entry.
  static MpiQueueEntry makeUnexpected(int dstRank, int srcPeer, int tag, uint64_t bytes,
                                      const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                                      uint64_t reqPtr = 0, const QString& file = {}, int line = 0);

  // Constructs an `ActiveSend` queue entry.
  static MpiQueueEntry makeActiveSend(int srcRank, int dstPeer, int tag, uint64_t bytes,
                                      const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                                      uint64_t reqPtr = 0, const QString& file = {}, int line = 0,
                                      const QString& primitive = QStringLiteral("MPI_Isend"));
};

// Tracked non-blocking `MPI_Request` handle from `MPI_Isend`/`MPI_Irecv`
// issuance until `MPI_Wait`, `MPI_Waitall`, or successful `MPI_Test`.
struct MpiOpenRequestEntry {
  // Owning zero-based MPI rank index.
  int rank = 0;
  // Target or source peer rank ID, or negative for `MPI_ANY_SOURCE`.
  int peer = -1;
  // Transfer direction (`"SEND"` or `"RECV"`).
  QString direction = QStringLiteral("SEND");
  // MPI message tag.
  int tag = 0;
  // Payload size in bytes.
  uint64_t bytes = 0;
  // Communicator display label.
  QString comm = QStringLiteral("MPI_COMM_WORLD");
  // Address of the `MPI_Request` handle in target memory.
  uint64_t requestPtr = 0;
  // Raw instruction pointer of the request-issuing callsite.
  uint64_t callsitePc = 0;
  // Resolved source file path of the callsite.
  QString callsiteFile;
  // Resolved 1-based source line number of the callsite.
  int callsiteLine = 0;
  // Resolved caller function name.
  QString callsiteFunc;
  // MPI primitive that allocated the handle (`MPI_Isend`, `MPI_Irecv`, etc.).
  QString primitive = QStringLiteral("MPI_Isend");
  // True if a second non-blocking call reused `requestPtr` before completion.
  bool overwritten = false;
  // True if the request remained open when the rank entered `MPI_Finalize`.
  bool orphanedAtFinalize = false;
  // True if the request is currently flagged as leaked or unwaited.
  bool orphaned = false;
  // Human-readable request lifecycle badge (`"ACTIVE"`, `"OVERWRITTEN"`,
  // `"ORPHANED"`).
  QString status = QStringLiteral("ACTIVE");

  // Formats `callsiteFile:callsiteLine`, falling back to function or hex PC.
  QString formattedCallsite() const;
};

// Actionable diagnostic raised by `MpiQueueAnalyzer` for cross-rank message
// mismatches or `MPI_Request` lifecycle leaks.
struct MpiQueueDiagnostic {
  // Anomaly category (`TagMismatch`, `PartnerMismatch`, `OverwrittenRequest`,
  // etc.).
  MpiQueueDiagnosticKind kind = MpiQueueDiagnosticKind::TagMismatch;
  // Rank on which the anomaly was observed.
  int rank = 0;
  // Peer rank involved in the mismatch, or `-1` when not applicable.
  int peer = -1;
  // Expected message tag when `kind == TagMismatch`, or `-1`.
  int expectedTag = -1;
  // Observed peer message tag when `kind == TagMismatch`, or `-1`.
  int actualTag = -1;
  // Offending `MPI_Request*` pointer address when applicable.
  uint64_t requestPtr = 0;
  // Resolved source file path of the offending callsite.
  QString callsiteFile;
  // Resolved 1-based line number of the offending callsite.
  int callsiteLine = 0;
  // Raw instruction pointer of the offending callsite.
  uint64_t callsitePc = 0;
  // Short diagnostic status badge.
  QString status;
  // Human-readable explanation of the mismatch or request leak.
  QString summary;
};

// Aggregated queue, open-request, and diagnostic snapshot across all ranks or
// filtered to a single rank.
struct MpiQueueSnapshot {
  // Active posted receive queue entries.
  QVector<MpiQueueEntry> postedReceives;
  // Arrived unexpected messages without a matching posted receive.
  QVector<MpiQueueEntry> unexpectedMessages;
  // In-flight point-to-point send entries.
  QVector<MpiQueueEntry> activeSends;
  // Uncompleted or overwritten non-blocking `MPI_Request` handles.
  QVector<MpiOpenRequestEntry> openRequests;
  // Cross-rank mismatch and request-leak diagnostics computed for this snapshot.
  QVector<MpiQueueDiagnostic> diagnostics;
};

// Stateful analyzer correlating MPI point-to-point queues and non-blocking
// `MPI_Request` lifecycles across ranks.
//
// Supports two complementary data sources: (1) zero-stop lock-free POSIX shared
// memory rings written by `LD_PRELOAD` `libgridlock_pmpi.so` under
// `/dev/shm/<prefix>_r<rank>`, and (2) stopped-rank GDB/MI probes against
// OpenMPI/MPICH `MPIR_Recvq_*` debugger symbols. Raw return addresses captured
// by PMPI are lazily mapped to `file:line` via cached `LibdwDwarfReader`
// instances (`m_dwarfReaders`) and `m_callsiteCache`.
//
// Ownership & cleanup: when `beginSharedMemorySession()` creates a prefix,
// `m_ownsShmPrefix` is true and both `clear()` and the destructor unlink all
// associated `/dev/shm` segments to avoid leaking shared memory on HPC login
// nodes.
class MpiQueueAnalyzer : public QObject {
  Q_OBJECT

 public:
  // Constructs the analyzer optionally attached to `coordinator`.
  explicit MpiQueueAnalyzer(::IBackendCoordinator* coordinator = nullptr,
                            QObject* parent = nullptr);

  // Destroys the analyzer and unlinks any owned POSIX shared-memory segments.
  ~MpiQueueAnalyzer() override;

  // Attaches or replaces the observed `IBackendCoordinator`.
  void setCoordinator(::IBackendCoordinator* coordinator);

  // Sets the non-owning `ElfBinaryInspector` used as a fallback for callsite
  // symbol resolution.
  void setElfInspector(const ElfBinaryInspector* inspector);

  // Returns the configured `ElfBinaryInspector`, or nullptr.
  const ElfBinaryInspector* elfInspector() const noexcept { return m_elfInspector; }

  // Locates the compiled `libgridlock_pmpi.so` interposer library on disk, or
  // returns an empty string if unavailable.
  static QString resolvePmpiLibraryPath();

  // Generates a unique POSIX SHM prefix (`/gridlock_pmpi_<uid>_<pid>_<seq>`),
  // sweeps stale segments from dead GridLock PIDs, and marks ownership.
  QString beginSharedMemorySession();

  // Returns the currently configured POSIX SHM session prefix.
  QString activeSharedMemoryPrefix() const { return m_shmPrefix; }

  // Returns true if this analyzer created and owns `activeSharedMemoryPrefix()`.
  bool ownsSharedMemoryPrefix() const noexcept { return m_ownsShmPrefix; }

  // Attaches to an externally managed POSIX SHM session `shmPrefix` without
  // taking unlink ownership.
  void setSharedMemoryPrefix(const QString& shmPrefix);

  // Reads `/dev/shm/<shmPrefix>_r<rank>` segments for up to `maxRanks` ranks,
  // merges their queue/request tables, and triggers `recomputeAnalysis()`.
  // Returns true if at least one valid rank segment was ingested.
  bool ingestSharedMemorySession(const QString& shmPrefix, int maxRanks = 64);

  // Unlinks all POSIX shared-memory segments matching `shmPrefix`.
  static void cleanupSharedMemorySession(const QString& shmPrefix);

  // Removes orphaned `/dev/shm/gridlock_pmpi_*` segments belonging to dead PIDs
  // owned by the current UID.
  static void sweepStaleSharedMemorySegments();

  // Returns true when a GDB/MI MPIR evaluation string represents null, zero, or
  // an evaluation error.
  static bool isNullOrErrorMpirEval(const QString& value);

  // Parses OpenMPI/MPICH MPIR queue dump records in `rawDump` for `rank`.
  void ingestMpirQueueDump(int rank, const QString& rawDump);

  // Issues asynchronous GDB/MI evaluations against `MPIR_Recvq_posted_head_ptr`
  // and `MPIR_Recvq_unexpected_head_ptr` while `rank` is stopped.
  void probeRankViaGdb(int rank);

  // Replaces the explicit queue buckets for `rank` and recomputes cross-rank
  // matching.
  void setRankQueueEntries(int rank,
                           const QVector<MpiQueueEntry>& postedRecvs,
                           const QVector<MpiQueueEntry>& unexpectedMsgs,
                           const QVector<MpiQueueEntry>& activeSends);

  // Records a non-blocking `MPI_Isend` or `MPI_Irecv` issuance on `rank`,
  // flagging an `OverwrittenRequest` diagnostic if `requestPtr` is already live.
  void recordRequestIssued(int rank, uint64_t requestPtr, const QString& primitive,
                           const QString& direction, int peer, int tag, uint64_t bytes,
                           const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                           const QString& callsiteFile = {}, int callsiteLine = 0,
                           uint64_t callsitePc = 0, const QString& callsiteFunc = {});

  // Marks an active `MPI_Request` completed (`MPI_Wait` or completed
  // `MPI_Test`).
  void recordRequestCompleted(int rank, uint64_t requestPtr);

  // Handles `MPI_Test`, completing `requestPtr` only when `completedFlag` is
  // true.
  void recordRequestTested(int rank, uint64_t requestPtr, bool completedFlag);

  // Marks a batch of `MPI_Request` pointers completed (`MPI_Waitall`).
  void recordRequestsCompletedAll(int rank, const QVector<uint64_t>& requestPtrs);

  // Marks any uncompleted `MPI_Request` handles on `rank` as paused-pending.
  void markRankPaused(int rank);

  // Flags any uncompleted `MPI_Request` handles on `rank` as `OrphanedRequest`
  // leaks at `MPI_Finalize`.
  void markRankFinalizing(int rank);

  // Correlates posted receives, unexpected messages, active sends, and open
  // requests across all ranks to refresh `m_cachedSnapshot` and emit
  // `queuesUpdated()`.
  void recomputeAnalysis();

  // Returns the latest analyzed snapshot, filtered to `rankFilter` when
  // `rankFilter >= 0` or across all ranks when `rankFilter < 0`.
  MpiQueueSnapshot snapshot(int rankFilter = -1) const;

  // Clears all tracked queue entries, open requests, and diagnostics, unlinking
  // the active SHM session when owned.
  void clear();

 signals:
  // Emitted whenever `m_cachedSnapshot` is recomputed or cleared.
  void queuesUpdated();

 private:
  struct PerRankQueueState {
    QVector<MpiQueueEntry> explicitPostedRecvs;
    QVector<MpiQueueEntry> explicitUnexpected;
    QVector<MpiQueueEntry> explicitActiveSends;
    QHash<uint64_t, MpiOpenRequestEntry> activeRequests;
    QVector<MpiOpenRequestEntry> overwrittenRequests;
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
  MpiQueueSnapshot m_cachedSnapshot;
  mutable std::map<QString, std::unique_ptr<hpc::LibdwDwarfReader>> m_dwarfReaders;
  mutable QHash<QString, std::pair<QString, int>> m_callsiteCache;
};

}  // namespace gridlock::core
