/**
 * @file MpiQueueAnalyzer.hpp
 * @brief Point-to-point MPI message queue & MPI_Request lifecycle/mismatch analyzer.
 *
 * Collects per-rank Posted Receives, Unexpected Messages, Active Sends, and open
 * non-blocking `MPI_Request` handles from either `libgridlock_pmpi.so` POSIX shared
 * memory segments or OpenMPI/MPICH `MPIR` debugger symbols, detects cross-rank tag
 * and off-by-one partner mismatches, and flags overwritten or unwaited `MPI_Request`
 * leaks before `MPI_Finalize`.
 */

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>

#include <QHash>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QString>
#include <QVector>

class IBackendCoordinator;

namespace gridlock::core {

class ElfBinaryInspector;
namespace hpc {
class LibdwDwarfReader;
}

/** @brief Queue bucket classification for point-to-point MPI messages. */
enum class MpiQueueCategory : int {
  PostedReceive = 0,
  UnexpectedMessage = 1,
  ActiveSend = 2,
};

/** @brief Diagnostic anomaly categories detected across MPI point-to-point queues and requests. */
enum class MpiQueueDiagnosticKind : int {
  TagMismatch = 0,
  PartnerMismatch = 1,
  UnmatchedUnexpected = 2,
  OverwrittenRequest = 3,
  OrphanedRequest = 4,
};

/** @brief Single point-to-point queue entry (Posted Receive, Unexpected Message, or Active Send). */
struct MpiQueueEntry {
  MpiQueueCategory category = MpiQueueCategory::PostedReceive;
  int rank = 0;          ///< Local rank owning this queue entry (dst for Recv/Unexpected, src for Send).
  int peer = -1;         ///< Partner rank (`MPI_ANY_SOURCE` < 0).
  int tag = 0;           ///< Message tag (`MPI_ANY_TAG` < 0).
  uint64_t bytes = 0;    ///< Message payload byte count.
  QString comm = QStringLiteral("MPI_COMM_WORLD");
  uint64_t bufferAddr = 0;
  uint64_t requestPtr = 0;
  uint64_t callsitePc = 0;
  QString callsiteFile;
  int callsiteLine = 0;
  QString callsiteFunc;
  QString primitive;
  QString status = QStringLiteral("PENDING");
  QString ageOrMatchHint;
  bool hasIssue = false;

  QString directionLabel() const;
  QString formattedCallsite() const;

  static MpiQueueEntry makePostedReceive(int dstRank, int srcPeer, int tag, uint64_t bytes,
                                         const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                                         uint64_t reqPtr = 0, const QString& file = {}, int line = 0,
                                         const QString& primitive = QStringLiteral("MPI_Irecv"));
  static MpiQueueEntry makeUnexpected(int dstRank, int srcPeer, int tag, uint64_t bytes,
                                      const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                                      uint64_t reqPtr = 0, const QString& file = {}, int line = 0);
  static MpiQueueEntry makeActiveSend(int srcRank, int dstPeer, int tag, uint64_t bytes,
                                      const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                                      uint64_t reqPtr = 0, const QString& file = {}, int line = 0,
                                      const QString& primitive = QStringLiteral("MPI_Isend"));
};

/** @brief Tracked non-blocking `MPI_Request` handle (`Isend`/`Irecv` until `Wait`/`Waitall`/`Test`). */
struct MpiOpenRequestEntry {
  int rank = 0;
  int peer = -1;
  QString direction = QStringLiteral("SEND");  ///< `"SEND"` or `"RECV"`.
  int tag = 0;
  uint64_t bytes = 0;
  QString comm = QStringLiteral("MPI_COMM_WORLD");
  uint64_t requestPtr = 0;
  uint64_t callsitePc = 0;
  QString callsiteFile;
  int callsiteLine = 0;
  QString callsiteFunc;
  QString primitive = QStringLiteral("MPI_Isend");
  bool overwritten = false;
  bool orphanedAtFinalize = false;
  bool orphaned = false;
  QString status = QStringLiteral("ACTIVE");

  QString formattedCallsite() const;
};

/** @brief Actionable diagnostic raised by `MpiQueueAnalyzer` on mismatch or request leak. */
struct MpiQueueDiagnostic {
  MpiQueueDiagnosticKind kind = MpiQueueDiagnosticKind::TagMismatch;
  int rank = 0;
  int peer = -1;
  int expectedTag = -1;
  int actualTag = -1;
  uint64_t requestPtr = 0;
  QString callsiteFile;
  int callsiteLine = 0;
  uint64_t callsitePc = 0;
  QString status;
  QString summary;
};

/** @brief Aggregated snapshot across all ranks (or filtered to a single rank). */
struct MpiQueueSnapshot {
  QVector<MpiQueueEntry> postedReceives;
  QVector<MpiQueueEntry> unexpectedMessages;
  QVector<MpiQueueEntry> activeSends;
  QVector<MpiOpenRequestEntry> openRequests;
  QVector<MpiQueueDiagnostic> diagnostics;
};

/**
 * @class MpiQueueAnalyzer
 * @brief Stateful + snapshot MPI point-to-point queue & `MPI_Request` analyzer.
 */
class MpiQueueAnalyzer : public QObject {
  Q_OBJECT

 public:
  explicit MpiQueueAnalyzer(::IBackendCoordinator* coordinator = nullptr,
                            QObject* parent = nullptr);
  ~MpiQueueAnalyzer() override;

  void setCoordinator(::IBackendCoordinator* coordinator);
  void setElfInspector(const ElfBinaryInspector* inspector);
  const ElfBinaryInspector* elfInspector() const noexcept { return m_elfInspector; }

  /** @brief Resolves the compiled `libgridlock_pmpi.so` path if available on disk. */
  static QString resolvePmpiLibraryPath();

  /** @brief Generates a fresh POSIX SHM session prefix (`/gridlock_pmpi_<uid>_<pid>_<seq>`) and sweeps stale segments. */
  QString beginSharedMemorySession();
  QString activeSharedMemoryPrefix() const { return m_shmPrefix; }
  bool ownsSharedMemoryPrefix() const noexcept { return m_ownsShmPrefix; }
  void setSharedMemoryPrefix(const QString& shmPrefix);

  /** @brief Reads all `/dev/shm/<prefix>_r<rank>` segments for @p maxRanks and updates analyzer state. */
  bool ingestSharedMemorySession(const QString& shmPrefix, int maxRanks = 64);

  /** @brief Unlinks all POSIX shared-memory segments matching @p shmPrefix (or active session). */
  static void cleanupSharedMemorySession(const QString& shmPrefix);
  static void sweepStaleSharedMemorySegments();

  /** @brief Returns true when a GDB/MI MPIR probe evaluation string represents null or an evaluation error. */
  static bool isNullOrErrorMpirEval(const QString& value);

  /** @brief Parses OpenMPI/MPICH `MPIR` queue dump lines or GDB/MI evaluation records for @p rank. */
  void ingestMpirQueueDump(int rank, const QString& rawDump);

  /** @brief Probes `MPIR_Recvq_posted_head_ptr` / `MPIR_Recvq_unexpected_head_ptr` via GDB/MI when stopped. */
  void probeRankViaGdb(int rank);

  /** @brief Replaces explicit queue buckets for @p rank and recomputes cross-rank matching. */
  void setRankQueueEntries(int rank,
                           const QVector<MpiQueueEntry>& postedRecvs,
                           const QVector<MpiQueueEntry>& unexpectedMsgs,
                           const QVector<MpiQueueEntry>& activeSends);

  /** @brief Records a non-blocking `MPI_Isend` / `MPI_Irecv` initiation on @p rank. */
  void recordRequestIssued(int rank, uint64_t requestPtr, const QString& primitive,
                           const QString& direction, int peer, int tag, uint64_t bytes,
                           const QString& comm = QStringLiteral("MPI_COMM_WORLD"),
                           const QString& callsiteFile = {}, int callsiteLine = 0,
                           uint64_t callsitePc = 0, const QString& callsiteFunc = {});

  /** @brief Marks an active `MPI_Request` completed (`MPI_Wait` or `MPI_Test` with `flag != 0`). */
  void recordRequestCompleted(int rank, uint64_t requestPtr);

  /** @brief Evaluates `MPI_Test`: completes @p requestPtr only when `completedFlag != 0`. */
  void recordRequestTested(int rank, uint64_t requestPtr, bool completedFlag);

  /** @brief Marks a batch of `MPI_Request` pointers completed (`MPI_Waitall`). */
  void recordRequestsCompletedAll(int rank, const QVector<uint64_t>& requestPtrs);

  /** @brief Flags any uncompleted open `MPI_Request` handles on @p rank when paused. */
  void markRankPaused(int rank);

  /** @brief Flags any uncompleted open `MPI_Request` handles on @p rank as orphaned at `MPI_Finalize`. */
  void markRankFinalizing(int rank);

  /** @brief Recomputes cross-rank tag/partner mismatches and request diagnostics. */
  void recomputeAnalysis();

  /** @brief Returns the analyzed queue & request snapshot (`rankFilter < 0` returns all ranks). */
  MpiQueueSnapshot snapshot(int rankFilter = -1) const;

  /** @brief Clears all tracked queue entries, requests, and diagnostics (unlinking active SHM if owned). */
  void clear();

 signals:
  void queuesUpdated();

 private:
  struct PerRankQueueState {
    QVector<MpiQueueEntry> explicitPostedRecvs;
    QVector<MpiQueueEntry> explicitUnexpected;
    QVector<MpiQueueEntry> explicitActiveSends;
    QMap<uint64_t, MpiOpenRequestEntry> activeRequests;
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
  QMap<int, PerRankQueueState> m_rankStates;
  QMap<int, QPair<int, bool>> m_pendingMpirEvalTokens;  ///< token -> (rank, isUnexpected)
  MpiQueueSnapshot m_cachedSnapshot;
  mutable std::map<QString, std::unique_ptr<hpc::LibdwDwarfReader>> m_dwarfReaders;
  mutable QHash<QString, QPair<QString, int>> m_callsiteCache;
};

}  // namespace gridlock::core
