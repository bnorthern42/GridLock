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

QString formatCallsiteImpl(const QString& file, int line, uint64_t pc, const QString& func) {
  if (!file.trimmed().isEmpty() && line > 0) {
    return QStringLiteral("%1:%2").arg(QFileInfo(file).fileName()).arg(line);
  }
  if (!func.trimmed().isEmpty() && pc != 0ULL) {
    return QStringLiteral("%1 (0x%2)").arg(func.trimmed()).arg(pc, 0, 16);
  }
  return pc != 0ULL ? QStringLiteral("0x%1").arg(pc, 0, 16) : QStringLiteral("<unknown>");
}

uint64_t parseHexOrDecU64(const QString& raw) {
  const QString t = raw.trimmed();
  if (t.isEmpty()) return 0ULL;
  bool ok = false;
  const uint64_t v = t.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)
                         ? t.mid(2).toULongLong(&ok, 16)
                         : t.toULongLong(&ok, 10);
  return ok ? v : 0ULL;
}

MpiQueueEntry buildQueueEntry(MpiQueueCategory cat, int rank, int peer, int tag, uint64_t bytes,
                              const QString& comm, uint64_t reqPtr, const QString& file,
                              int line, const QString& primitive) {
  MpiQueueEntry e;
  e.category = cat;
  e.rank = rank;
  e.peer = peer;
  e.tag = tag;
  e.bytes = bytes;
  e.comm = comm.trimmed().isEmpty() ? QStringLiteral("MPI_COMM_WORLD") : comm.trimmed();
  e.requestPtr = reqPtr;
  e.callsiteFile = file;
  e.callsiteLine = line;
  e.primitive = primitive;
  return e;
}

}  // namespace

QString MpiQueueEntry::directionLabel() const {
  switch (category) {
    case MpiQueueCategory::PostedReceive: return QStringLiteral("RECV");
    case MpiQueueCategory::UnexpectedMessage: return QStringLiteral("UNEXP<-");
    case MpiQueueCategory::ActiveSend: return QStringLiteral("SEND");
  }
  return QStringLiteral("RECV");
}

QString MpiQueueEntry::formattedCallsite() const {
  return formatCallsiteImpl(callsiteFile, callsiteLine, callsitePc, callsiteFunc);
}

MpiQueueEntry MpiQueueEntry::makePostedReceive(int dstRank, int srcPeer, int tag, uint64_t bytes,
                                               const QString& comm, uint64_t reqPtr,
                                               const QString& file, int line,
                                               const QString& primitive) {
  return buildQueueEntry(MpiQueueCategory::PostedReceive, dstRank, srcPeer, tag, bytes, comm,
                         reqPtr, file, line,
                         primitive.trimmed().isEmpty() ? QStringLiteral("MPI_Irecv") : primitive.trimmed());
}

MpiQueueEntry MpiQueueEntry::makeUnexpected(int dstRank, int srcPeer, int tag, uint64_t bytes,
                                            const QString& comm, uint64_t reqPtr,
                                            const QString& file, int line) {
  return buildQueueEntry(MpiQueueCategory::UnexpectedMessage, dstRank, srcPeer, tag, bytes, comm,
                         reqPtr, file, line, QStringLiteral("Unexpected"));
}

MpiQueueEntry MpiQueueEntry::makeActiveSend(int srcRank, int dstPeer, int tag, uint64_t bytes,
                                            const QString& comm, uint64_t reqPtr,
                                            const QString& file, int line,
                                            const QString& primitive) {
  return buildQueueEntry(MpiQueueCategory::ActiveSend, srcRank, dstPeer, tag, bytes, comm, reqPtr,
                         file, line,
                         primitive.trimmed().isEmpty() ? QStringLiteral("MPI_Isend") : primitive.trimmed());
}

QString MpiOpenRequestEntry::formattedCallsite() const {
  return formatCallsiteImpl(callsiteFile, callsiteLine, callsitePc, callsiteFunc);
}

MpiQueueAnalyzer::MpiQueueAnalyzer(::IBackendCoordinator* coordinator, QObject* parent)
    : QObject(parent) {
  setCoordinator(coordinator);
}

MpiQueueAnalyzer::~MpiQueueAnalyzer() {
  if (m_ownsShmPrefix && !m_shmPrefix.isEmpty()) cleanupSharedMemorySession(m_shmPrefix);
}

void MpiQueueAnalyzer::setCoordinator(::IBackendCoordinator* coordinator) {
  if (m_coordinator == coordinator) return;
  if (m_coordinator) QObject::disconnect(m_coordinator, nullptr, this, nullptr);
  m_pendingMpirEvalTokens.clear();
  m_coordinator = coordinator;
  if (!m_coordinator) return;

  connect(m_coordinator, &::IBackendCoordinator::stackTraceUpdated, this,
          [this](int rankId, const QVector<::StackFrameEntry>&) {
            if (!m_shmPrefix.isEmpty()) {
              (void)ingestSharedMemorySession(m_shmPrefix, (std::max)(8, m_coordinator ? m_coordinator->processCount() : 8));
            } else {
              probeRankViaGdb(rankId);
            }
            markRankPaused(rankId);
          });

  if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator.data())) {
    connect(gdb, &gridlock::GdbRankCoordinator::rankStateChanged, this,
            [this, gdb](int rankId, const gridlock::RankState& st) {
              if (!gdb->activePmpiShmPrefix().isEmpty() && m_shmPrefix != gdb->activePmpiShmPrefix()) {
                setSharedMemoryPrefix(gdb->activePmpiShmPrefix());
              }
              if (st.isStopped() || st.isFinalizing()) {
                if (!m_shmPrefix.isEmpty()) {
                  (void)ingestSharedMemorySession(m_shmPrefix, (std::max)(8, gdb->processCount()));
                }
                if (st.isFinalizing()) markRankFinalizing(rankId);
                else markRankPaused(rankId);
              }
            });
    connect(gdb, &gridlock::GdbRankCoordinator::pluginExpressionReady, this,
            [this](int rankId, int token, bool ok, const QString& val) {
              if (!m_pendingMpirEvalTokens.contains(token)) return;
              const auto meta = m_pendingMpirEvalTokens.take(token);
              if (!ok || isNullOrErrorMpirEval(val)) return;
              const QString prefix = meta.second ? QStringLiteral("UNEXPECTED ") : QStringLiteral("POSTED ");
              ingestMpirQueueDump(rankId, prefix + val);
            });
  }
}

void MpiQueueAnalyzer::setElfInspector(const ElfBinaryInspector* inspector) {
  m_elfInspector = inspector;
}

QString MpiQueueAnalyzer::resolvePmpiLibraryPath() {
  for (const QString& cand : {qEnvironmentVariable("GRIDLOCK_PMPI_SO").trimmed(),
                              QStringLiteral(GRIDLOCK_PMPI_BUILD_SO).trimmed()}) {
    if (!cand.isEmpty() && QFileInfo::exists(cand)) return QFileInfo(cand).canonicalFilePath();
  }
  const QString appDir = QCoreApplication::applicationDirPath();
  if (!appDir.isEmpty()) {
    for (const QString& rel : {QStringLiteral("libgridlock_pmpi.so"),
                               QStringLiteral("../lib/gridlock/libgridlock_pmpi.so"),
                               QStringLiteral("../lib64/gridlock/libgridlock_pmpi.so"),
                               QStringLiteral("../lib/x86_64-linux-gnu/gridlock/libgridlock_pmpi.so"),
                               QStringLiteral("../lib/aarch64-linux-gnu/gridlock/libgridlock_pmpi.so")}) {
      const QString full = QDir(appDir).filePath(rel);
      if (QFileInfo::exists(full)) return QFileInfo(full).canonicalFilePath();
    }
  }
  return QString();
}

QString MpiQueueAnalyzer::beginSharedMemorySession() {
  if (m_ownsShmPrefix && !m_shmPrefix.isEmpty()) cleanupSharedMemorySession(m_shmPrefix);
  sweepStaleSharedMemorySegments();
  static std::atomic<uint32_t> s_seq{1u};
  m_shmPrefix = QStringLiteral("/gridlock_pmpi_%1_%2_%3")
                    .arg(::getuid()).arg(QCoreApplication::applicationPid()).arg(s_seq.fetch_add(1u));
  m_ownsShmPrefix = true;
  m_rankStates.clear();
  m_datatypeRegistry.clear();
  m_cachedSnapshot = {};
  return m_shmPrefix;
}

void MpiQueueAnalyzer::setSharedMemoryPrefix(const QString& shmPrefix) {
  const QString cleaned = shmPrefix.trimmed();
  if (m_ownsShmPrefix && !m_shmPrefix.isEmpty() && m_shmPrefix != cleaned) {
    cleanupSharedMemorySession(m_shmPrefix);
  }
  m_shmPrefix = cleaned;
  m_ownsShmPrefix = false;
}

void MpiQueueAnalyzer::cleanupSharedMemorySession(const QString& shmPrefix) {
  const QString clean = shmPrefix.trimmed();
  if (clean.isEmpty()) return;
  const QString baseName = clean.startsWith(QLatin1Char('/')) ? clean.mid(1) : clean;
  QDir shmDir(QStringLiteral("/dev/shm"));
  if (!shmDir.exists()) return;
  for (const QString& name : shmDir.entryList({baseName + QStringLiteral("_r*")}, QDir::Files)) {
    const QByteArray posixName = (QLatin1Char('/') + name).toUtf8();
    (void)::shm_unlink(posixName.constData());
  }
}

void MpiQueueAnalyzer::sweepStaleSharedMemorySegments() {
  QDir shmDir(QStringLiteral("/dev/shm"));
  if (!shmDir.exists()) return;
  const QString pattern = QStringLiteral("gridlock_pmpi_%1_*").arg(::getuid());
  for (const QString& fileName : shmDir.entryList({pattern}, QDir::Files)) {
    const QByteArray posixName = (QLatin1Char('/') + fileName).toUtf8();
    const int fd = ::shm_open(posixName.constData(), O_RDONLY, 0600);
    if (fd < 0) continue;
    struct stat st{};
    bool stale = false;
    if (::fstat(fd, &st) == 0 && static_cast<size_t>(st.st_size) >= sizeof(gridlock_pmpi_rank_shm_t)) {
      void* mapped = ::mmap(nullptr, sizeof(gridlock_pmpi_rank_shm_t), PROT_READ, MAP_SHARED, fd, 0);
      if (mapped != MAP_FAILED) {
        const auto* hdr = static_cast<const gridlock_pmpi_rank_shm_t*>(mapped);
        if (hdr->magic == GRIDLOCK_PMPI_SHM_MAGIC && hdr->host_pid > 0 &&
            ::kill(hdr->host_pid, 0) == -1 && errno == ESRCH) {
          stale = true;
        }
        ::munmap(mapped, sizeof(gridlock_pmpi_rank_shm_t));
      }
    }
    ::close(fd);
    if (stale) (void)::shm_unlink(posixName.constData());
  }
}

void MpiQueueAnalyzer::resolveCallsiteIfNeeded(const QString& modulePath, uint64_t elfOffset,
                                               uint64_t rawPc, QString& ioFile, int& ioLine,
                                               QString& ioFunc) const {
  if (!ioFile.isEmpty() && ioLine > 0) return;
  const QString cacheKey = QStringLiteral("%1|%2|%3")
                               .arg(modulePath)
                               .arg(elfOffset, 0, 16)
                               .arg(rawPc, 0, 16);
  if (const auto cached = m_callsiteCache.constFind(cacheKey); cached != m_callsiteCache.constEnd()) {
    if (!cached->first.isEmpty()) ioFile = cached->first;
    if (cached->second > 0) ioLine = cached->second;
    return;
  }
  auto storeCache = [&](const QString& file, int line) {
    if (m_callsiteCache.size() >= 4096) m_callsiteCache.clear();
    m_callsiteCache.insert(cacheKey, {file, line});
  };
  if (!modulePath.isEmpty() && QFileInfo::exists(modulePath) && hpc::LibdwDwarfReader::isAvailable()) {
    auto it = m_dwarfReaders.find(modulePath);
    if (it == m_dwarfReaders.end()) {
      if (m_dwarfReaders.size() >= 32u) m_dwarfReaders.clear();
      it = m_dwarfReaders.emplace(modulePath, std::make_unique<hpc::LibdwDwarfReader>(modulePath)).first;
    }
    if (it->second && it->second->isValid()) {
      for (uint64_t addr : {elfOffset, rawPc}) {
        if (addr == 0ULL) continue;
        const auto loc = it->second->addressToLine(addr);
        if (!loc.filePath.isEmpty() && loc.line > 0) {
          ioFile = loc.filePath;
          ioLine = loc.line;
          storeCache(ioFile, ioLine);
          return;
        }
      }
    }
  }
  if (m_elfInspector && m_elfInspector->isValid()) {
    for (uint64_t addr : {elfOffset, rawPc}) {
      if (addr == 0ULL) continue;
      if (const auto loc = m_elfInspector->addressToSourceLocation(addr); loc.isValid()) {
        ioFile = loc.filePath;
        ioLine = loc.line;
        storeCache(ioFile, ioLine);
        return;
      }
    }
  }
  if (ioFile.isEmpty() && !modulePath.isEmpty()) ioFile = modulePath;
  storeCache(ioFile, ioLine);
  (void)ioFunc;
}

bool MpiQueueAnalyzer::ingestSharedMemorySession(const QString& shmPrefix, int maxRanks) {
  const QString clean = shmPrefix.trimmed();
  if (clean.isEmpty()) return false;
  const QString posixPrefix = clean.startsWith(QLatin1Char('/')) ? clean : (QLatin1Char('/') + clean);
  const int rankCap = (std::clamp)(maxRanks, 1, static_cast<int>(GRIDLOCK_PMPI_MAX_WORLD_RANKS));
  auto copyPtr = std::make_unique<gridlock_pmpi_rank_shm_t>();
  bool anyLoaded = false;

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

    PerRankQueueState state;
    state.finalizingFlagged = (copy.in_finalize != 0u);
    m_datatypeRegistry.ingestRankShmDtypes(r, copy);
    m_rmaTracker.ingestRankShm(r, copy);
    const uint32_t limit = (std::min)(copy.slot_count, static_cast<uint32_t>(GRIDLOCK_PMPI_MAX_SLOTS));
    const auto boundedUtf8 = [](const char* buf, size_t maxLen) {
      return QString::fromUtf8(buf, static_cast<qsizetype>(::strnlen(buf, maxLen)));
    };
    for (uint32_t i = 0u; i < limit; ++i) {
      const auto& s = copy.entries[i];
      if (s.state == GRIDLOCK_PMPI_SLOT_EMPTY || s.state == GRIDLOCK_PMPI_SLOT_COMPLETED) continue;

      QString file;
      int line = 0;
      QString func = boundedUtf8(s.func_utf8, sizeof(s.func_utf8));
      const QString mod = boundedUtf8(s.module_utf8, sizeof(s.module_utf8));
      const QString comm = s.comm_utf8[0] ? boundedUtf8(s.comm_utf8, sizeof(s.comm_utf8))
                                          : QStringLiteral("MPI_COMM_WORLD");
      resolveCallsiteIfNeeded(mod, s.elf_offset, s.caller_pc, file, line, func);

      const bool isSend = (s.op_kind == GRIDLOCK_PMPI_OP_ISEND || s.op_kind == GRIDLOCK_PMPI_OP_SEND);
      const bool isNonBlocking = (s.op_kind == GRIDLOCK_PMPI_OP_ISEND || s.op_kind == GRIDLOCK_PMPI_OP_IRECV);
      const QString prim = (s.op_kind == GRIDLOCK_PMPI_OP_ISEND)   ? QStringLiteral("MPI_Isend")
                           : (s.op_kind == GRIDLOCK_PMPI_OP_IRECV) ? QStringLiteral("MPI_Irecv")
                           : (s.op_kind == GRIDLOCK_PMPI_OP_SEND)  ? QStringLiteral("MPI_Send")
                                                                   : QStringLiteral("MPI_Recv");
      if (s.state == GRIDLOCK_PMPI_SLOT_ACTIVE) {
        MpiQueueEntry qe = buildQueueEntry(
            isSend ? MpiQueueCategory::ActiveSend : MpiQueueCategory::PostedReceive,
            r, s.peer, s.tag, s.bytes, comm, s.request_ptr, file, line, prim);
        qe.callsitePc = s.caller_pc;
        qe.callsiteFunc = func;
        qe.datatypeSignature = boundedUtf8(s.datatype_sig_utf8, sizeof(s.datatype_sig_utf8));
        qe.elementCount = s.elem_count;
        const uint32_t plen = (std::min)(s.preview_len, static_cast<uint32_t>(GRIDLOCK_PMPI_PREVIEW_BYTES));
        if (plen > 0u) {
          qe.payloadPreview = m_datatypeRegistry.decodeLeadingElements(
              r, s.datatype_handle, qe.datatypeSignature, qe.elementCount,
              std::span<const uint8_t>(s.preview_bytes, plen));
        }
        if (isSend) state.explicitActiveSends.push_back(std::move(qe));
        else state.explicitPostedRecvs.push_back(std::move(qe));
      }
      if (isNonBlocking && s.request_ptr != 0ULL) {
        MpiOpenRequestEntry req;
        req.rank = r;
        req.peer = s.peer;
        req.direction = isSend ? QStringLiteral("SEND") : QStringLiteral("RECV");
        req.tag = s.tag;
        req.bytes = s.bytes;
        req.comm = comm;
        req.requestPtr = s.request_ptr;
        req.callsitePc = s.caller_pc;
        req.callsiteFile = file;
        req.callsiteLine = line;
        req.callsiteFunc = func;
        req.primitive = prim;
        if (s.state == GRIDLOCK_PMPI_SLOT_OVERWRITTEN) {
          req.overwritten = true;
          req.orphaned = true;
          req.status = QStringLiteral("OVERWRITTEN LEAK");
          state.overwrittenRequests.push_back(std::move(req));
        } else {
          req.orphanedAtFinalize = (s.state == GRIDLOCK_PMPI_SLOT_ORPHANED_FINALIZE || state.finalizingFlagged);
          req.orphaned = req.orphanedAtFinalize;
          req.status = req.orphanedAtFinalize ? QStringLiteral("ORPHANED AT FINALIZE") : QStringLiteral("ACTIVE");
          state.activeRequests.insert(req.requestPtr, std::move(req));
        }
      }
    }
    const uint32_t collLimit = (std::min)(copy.coll_count, static_cast<uint32_t>(GRIDLOCK_PMPI_MAX_COLLECTIVES));
    for (uint32_t ci = 0u; ci < collLimit; ++ci) {
      const auto& c = copy.collectives[ci];
      if (c.active == 0u) continue;
      mpi::MpiCollectiveCallRecord rec;
      rec.rank = r;
      rec.communicator = c.comm_utf8[0] ? boundedUtf8(c.comm_utf8, sizeof(c.comm_utf8))
                                        : QStringLiteral("MPI_COMM_WORLD");
      rec.primitive = boundedUtf8(c.primitive_utf8, sizeof(c.primitive_utf8));
      rec.opName = boundedUtf8(c.op_utf8, sizeof(c.op_utf8));
      rec.datatypeSignature = boundedUtf8(c.dtype_sig_utf8, sizeof(c.dtype_sig_utf8));
      rec.elementCount = c.elem_count;
      rec.root = c.root;
      rec.isNonBlocking = (c.is_nonblocking != 0u);
      rec.seqOrder = c.seq_order;
      rec.inPlaceFlags = c.in_place_flags;
      rec.requestPtr = c.request_ptr;
      rec.enterNs = c.enter_ns;
      rec.callsiteFunction = boundedUtf8(c.func_utf8, sizeof(c.func_utf8));
      const QString cMod = boundedUtf8(c.module_utf8, sizeof(c.module_utf8));
      resolveCallsiteIfNeeded(cMod, c.elf_offset, c.caller_pc,
                              rec.callsiteFile, rec.callsiteLine, rec.callsiteFunction);
      state.collectiveCalls.push_back(std::move(rec));
    }
    m_rankStates[r] = std::move(state);
  }
  if (anyLoaded) recomputeAnalysis();
  return anyLoaded;
}

bool MpiQueueAnalyzer::isNullOrErrorMpirEval(const QString& value) {
  const QString trimmed = value.trimmed();
  if (trimmed.isEmpty()) return true;
  static const QRegularExpression kNullRe(
      QStringLiteral(R"(^(?:\([^)]+\)\s*)?(?:0x0+|0|NULL|nullptr)$)"),
      QRegularExpression::CaseInsensitiveOption);
  if (kNullRe.match(trimmed).hasMatch()) return true;
  return trimmed.startsWith(QStringLiteral("<error"), Qt::CaseInsensitive) ||
         trimmed.startsWith(QStringLiteral("No symbol"), Qt::CaseInsensitive) ||
         trimmed.startsWith(QStringLiteral("Cannot access"), Qt::CaseInsensitive) ||
         trimmed.startsWith(QStringLiteral("Attempt to"), Qt::CaseInsensitive);
}

void MpiQueueAnalyzer::ingestMpirQueueDump(int rank, const QString& rawDump) {
  QVector<MpiQueueEntry> posted, unexpected, sends;
  bool touchedPosted = false;
  bool touchedUnexpected = false;
  bool touchedSends = false;
  static const QRegularExpression kvRe(QStringLiteral(R"(([A-Za-z_]+)\s*=\s*([^\s,;{}]+))"));
  for (const QString& rawLine : rawDump.split(QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts)) {
    const QString line = rawLine.trimmed();
    if (line.isEmpty()) continue;
    MpiQueueCategory cat = MpiQueueCategory::PostedReceive;
    if (line.contains(QStringLiteral("unexpected"), Qt::CaseInsensitive)) {
      cat = MpiQueueCategory::UnexpectedMessage;
      touchedUnexpected = true;
    } else if (line.startsWith(QStringLiteral("SEND"), Qt::CaseInsensitive) ||
               line.startsWith(QStringLiteral("ACTIVE_SEND"), Qt::CaseInsensitive)) {
      cat = MpiQueueCategory::ActiveSend;
      touchedSends = true;
    } else if (line.contains(QStringLiteral("posted"), Qt::CaseInsensitive)) {
      touchedPosted = true;
    } else {
      continue;
    }

    int peer = -1, tag = 0, srcLine = 0;
    uint64_t bytes = 0, req = 0, pc = 0;
    QString comm = QStringLiteral("MPI_COMM_WORLD"), file;
    bool hasAnyField = false;
    auto it = kvRe.globalMatch(line);
    while (it.hasNext()) {
      const auto m = it.next();
      const QString k = m.captured(1).toLower(), v = m.captured(2);
      if (k == QStringLiteral("peer") || k == QStringLiteral("src") || k == QStringLiteral("dst") || k == QStringLiteral("rank")) { peer = v.toInt(); hasAnyField = true; }
      else if (k == QStringLiteral("tag")) { tag = v.toInt(); hasAnyField = true; }
      else if (k == QStringLiteral("bytes") || k == QStringLiteral("length") || k == QStringLiteral("size")) { bytes = parseHexOrDecU64(v); hasAnyField = true; }
      else if (k == QStringLiteral("comm") || k == QStringLiteral("context_id")) { comm = v; hasAnyField = true; }
      else if (k == QStringLiteral("req") || k == QStringLiteral("request")) { req = parseHexOrDecU64(v); hasAnyField = true; }
      else if (k == QStringLiteral("pc")) { pc = parseHexOrDecU64(v); hasAnyField = true; }
      else if (k == QStringLiteral("file")) { file = v; hasAnyField = true; }
      else if (k == QStringLiteral("line")) { srcLine = v.toInt(); hasAnyField = true; }
    }
    if (!hasAnyField) continue;
    const QString prim = (cat == MpiQueueCategory::PostedReceive)       ? QStringLiteral("MPI_Irecv")
                         : (cat == MpiQueueCategory::UnexpectedMessage) ? QStringLiteral("MPIR_Unexpected")
                                                                        : QStringLiteral("MPI_Isend");
    MpiQueueEntry e = buildQueueEntry(cat, rank, peer, tag, bytes, comm, req, file, srcLine, prim);
    e.callsitePc = pc;
    if (cat == MpiQueueCategory::PostedReceive) posted.push_back(std::move(e));
    else if (cat == MpiQueueCategory::UnexpectedMessage) unexpected.push_back(std::move(e));
    else sends.push_back(std::move(e));
  }
  if (!touchedPosted && !touchedUnexpected && !touchedSends) return;
  auto& st = m_rankStates[rank];
  if (touchedPosted) {
    st.explicitPostedRecvs = std::move(posted);
    for (auto& e : st.explicitPostedRecvs) { e.rank = rank; e.category = MpiQueueCategory::PostedReceive; }
  }
  if (touchedUnexpected) {
    st.explicitUnexpected = std::move(unexpected);
    for (auto& e : st.explicitUnexpected) { e.rank = rank; e.category = MpiQueueCategory::UnexpectedMessage; }
  }
  if (touchedSends) {
    st.explicitActiveSends = std::move(sends);
    for (auto& e : st.explicitActiveSends) { e.rank = rank; e.category = MpiQueueCategory::ActiveSend; }
  }
  recomputeAnalysis();
}

void MpiQueueAnalyzer::probeRankViaGdb(int rank) {
  auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator.data());
  if (!gdb) return;
  if (const int t = gdb->requestPluginExpressionEval(rank, QStringLiteral("*MPIR_Recvq_posted_head_ptr")); t > 0)
    m_pendingMpirEvalTokens.insert(t, std::make_pair(rank, false));
  if (const int t = gdb->requestPluginExpressionEval(rank, QStringLiteral("*MPIR_Recvq_unexpected_head_ptr")); t > 0)
    m_pendingMpirEvalTokens.insert(t, std::make_pair(rank, true));
}

void MpiQueueAnalyzer::setRankQueueEntries(int rank,
                                           const QVector<MpiQueueEntry>& postedRecvs,
                                           const QVector<MpiQueueEntry>& unexpectedMsgs,
                                           const QVector<MpiQueueEntry>& activeSends) {
  auto& st = m_rankStates[rank];
  st.explicitPostedRecvs = postedRecvs;
  st.explicitUnexpected = unexpectedMsgs;
  st.explicitActiveSends = activeSends;
  for (auto& e : st.explicitPostedRecvs) { e.rank = rank; e.category = MpiQueueCategory::PostedReceive; }
  for (auto& e : st.explicitUnexpected) { e.rank = rank; e.category = MpiQueueCategory::UnexpectedMessage; }
  for (auto& e : st.explicitActiveSends) { e.rank = rank; e.category = MpiQueueCategory::ActiveSend; }
  recomputeAnalysis();
}

void MpiQueueAnalyzer::recordRequestIssued(int rank, uint64_t requestPtr, const QString& primitive,
                                           const QString& direction, int peer, int tag,
                                           uint64_t bytes, const QString& comm,
                                           const QString& callsiteFile, int callsiteLine,
                                           uint64_t callsitePc, const QString& callsiteFunc) {
  if (requestPtr == 0ULL) return;
  auto& st = m_rankStates[rank];
  if (auto prevIt = st.activeRequests.find(requestPtr); prevIt != st.activeRequests.end()) {
    MpiOpenRequestEntry leaked = prevIt.value();
    leaked.overwritten = true;
    leaked.orphaned = true;
    leaked.status = QStringLiteral("OVERWRITTEN LEAK");
    st.overwrittenRequests.push_back(std::move(leaked));
    st.activeRequests.erase(prevIt);
  }
  MpiOpenRequestEntry entry;
  entry.rank = rank;
  entry.peer = peer;
  entry.direction = direction.trimmed().toUpper() == QStringLiteral("RECV")
                        ? QStringLiteral("RECV")
                        : QStringLiteral("SEND");
  entry.tag = tag;
  entry.bytes = bytes;
  entry.comm = comm.trimmed().isEmpty() ? QStringLiteral("MPI_COMM_WORLD") : comm.trimmed();
  entry.requestPtr = requestPtr;
  entry.callsitePc = callsitePc;
  entry.callsiteFile = callsiteFile;
  entry.callsiteLine = callsiteLine;
  entry.callsiteFunc = callsiteFunc;
  entry.primitive = primitive.trimmed().isEmpty()
                        ? (entry.direction == QStringLiteral("RECV") ? QStringLiteral("MPI_Irecv") : QStringLiteral("MPI_Isend"))
                        : primitive.trimmed();
  entry.status = QStringLiteral("ACTIVE");
  st.activeRequests.insert(requestPtr, std::move(entry));
  recomputeAnalysis();
}

void MpiQueueAnalyzer::recordRequestCompleted(int rank, uint64_t requestPtr) {
  if (requestPtr == 0ULL) return;
  if (auto it = m_rankStates.find(rank); it != m_rankStates.end() && it->activeRequests.remove(requestPtr) > 0) {
    recomputeAnalysis();
  }
}

void MpiQueueAnalyzer::recordRequestTested(int rank, uint64_t requestPtr, bool completedFlag) {
  if (completedFlag) recordRequestCompleted(rank, requestPtr);
}

void MpiQueueAnalyzer::recordRequestsCompletedAll(int rank, const QVector<uint64_t>& requestPtrs) {
  auto it = m_rankStates.find(rank);
  if (it == m_rankStates.end()) return;
  bool changed = false;
  for (uint64_t ptr : requestPtrs) {
    if (ptr != 0ULL && it->activeRequests.remove(ptr) > 0) changed = true;
  }
  if (changed) recomputeAnalysis();
}

void MpiQueueAnalyzer::markRankPaused(int rank) {
  m_rankStates[rank].pausedFlagged = true;
  recomputeAnalysis();
}

void MpiQueueAnalyzer::markRankFinalizing(int rank) {
  m_rankStates[rank].finalizingFlagged = true;
  recomputeAnalysis();
}

void MpiQueueAnalyzer::recordCollectiveCall(const mpi::MpiCollectiveCallRecord& call) {
  if (call.rank < 0) return;
  m_rankStates[call.rank].collectiveCalls.push_back(call);
  recomputeAnalysis();
}

void MpiQueueAnalyzer::setRankCollectiveCalls(int rank,
                                              const QVector<mpi::MpiCollectiveCallRecord>& calls) {
  auto& dst = m_rankStates[rank].collectiveCalls;
  dst.clear();
  dst.reserve(calls.size());
  for (const auto& src : calls) {
    auto copy = src;
    copy.rank = rank;
    dst.push_back(std::move(copy));
  }
  recomputeAnalysis();
}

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
