/**
 * @file MpirMessageQueueAdapter.cpp
 * @brief `dlopen` loader for OpenMPI/MPICH MPIR debug libraries (`libompi_dbg_msgq.so`,
 *        `libtvmpich.so`), `mqs_*` C callback bridge to GDB/MI memory reads, and 2D CommMatrix builder.
 */

#include "MpirMessageQueueAdapter.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

struct mqs_image_t {
  gridlock::core::mpir::MpirMessageQueueAdapter::SymbolLookupFn symbolLookup;
  mqs_image_info* info = nullptr;
};

struct mqs_process_t {
  int globalRank = 0;
  mqs_image* image = nullptr;
  gridlock::core::mpir::MpirMessageQueueAdapter::MemoryReadFn memoryReader;
  mqs_process_info* info = nullptr;
};

namespace gridlock::core::mpir {

namespace {

void* cbMalloc(size_t bytes) { return std::malloc(bytes); }
void cbFree(void* ptr) { std::free(ptr); }
void cbDprints(const char*) {}
char* cbErrorString(int) {
  static char kErr[] = "MPIR mqs error";
  return kErr;
}
void cbPutImageInfo(mqs_image* image, mqs_image_info* info) {
  if (image) image->info = info;
}
mqs_image_info* cbGetImageInfo(mqs_image* image) { return image ? image->info : nullptr; }
void cbPutProcessInfo(mqs_process* proc, mqs_process_info* info) {
  if (proc) proc->info = info;
}
mqs_process_info* cbGetProcessInfo(mqs_process* proc) { return proc ? proc->info : nullptr; }

void cbGetTypeSizes(mqs_process*, mqs_target_type_sizes* sizes) {
  if (!sizes) return;
  sizes->short_size = 2;
  sizes->int_size = 4;
  sizes->long_size = 8;
  sizes->long_long_size = 8;
  sizes->pointer_size = 8;
}

int cbFindSymbol(mqs_image* image, char* name, mqs_taddr_t* addr) {
  if (!image || !name || !image->symbolLookup) return MQS_FIRST_USER_CODE;
  const auto resolved = image->symbolLookup(QString::fromUtf8(name));
  if (!resolved.has_value()) return MQS_FIRST_USER_CODE;
  if (addr) *addr = *resolved;
  return MQS_OK;
}

int cbFindFunction(mqs_image* image, char* name, int, mqs_taddr_t* addr) {
  return cbFindSymbol(image, name, addr);
}

mqs_type* cbFindType(mqs_image*, char*, int) { return nullptr; }
int cbFieldOffset(mqs_type*, char*) { return -1; }
int cbSizeof(mqs_type*) { return 0; }

int cbGetGlobalRank(mqs_process* proc) { return proc ? proc->globalRank : 0; }
mqs_image* cbGetImage(mqs_process* proc) { return proc ? proc->image : nullptr; }

int cbFetchData(mqs_process* proc, mqs_taddr_t addr, int asize, void* data) {
  if (!proc || asize < 0 || !proc->memoryReader) return MQS_FIRST_USER_CODE;
  if (asize == 0) return MQS_OK;
  if (!data) return MQS_FIRST_USER_CODE;
  const QByteArray bytes = proc->memoryReader(proc->globalRank, addr, static_cast<size_t>(asize));
  if (bytes.size() < asize) return MQS_FIRST_USER_CODE;
  std::memcpy(data, bytes.constData(), static_cast<size_t>(asize));
  return MQS_OK;
}

void cbTargetToHost(mqs_process*, const void* inData, void* outData, int asize) {
  if (!inData || !outData || asize <= 0) return;
  std::memcpy(outData, inData, static_cast<size_t>(asize));
}

QString formatMqsStatus(int statusCode, mqs_op_class opClass) {
  if (statusCode == mqs_st_complete) return QStringLiteral("COMPLETE");
  if (statusCode == mqs_st_matched) return QStringLiteral("MATCHED");
  if (opClass == mqs_unexpected_messages) return QStringLiteral("UNEXPECTED");
  return QStringLiteral("PENDING");
}

}  // namespace

CommMatrixCell CommMatrix::cellAt(int senderRank, int receiverRank) const {
  if (const auto it = cells.find({senderRank, receiverRank}); it != cells.end()) return it->second;
  return CommMatrixCell{senderRank, receiverRank};
}

MpirMessageQueueAdapter::~MpirMessageQueueAdapter() { unloadLibrary(); }

void MpirMessageQueueAdapter::setDebuggerCallbacks(MemoryReadFn memoryReader,
                                                   SymbolLookupFn symbolLookup) {
  m_memoryReader = std::move(memoryReader);
  m_symbolLookup = std::move(symbolLookup);
}

void MpirMessageQueueAdapter::setMockProvider(std::shared_ptr<IMpiQueueProvider> provider) {
  m_mockProvider = std::move(provider);
}

QStringList MpirMessageQueueAdapter::defaultLibrarySearchNames() {
  return {
      QStringLiteral("libompi_dbg_msgq.so"),
      QStringLiteral("libompi_dbg_msgq.so.0"),
      QStringLiteral("libtvmpich.so"),
      QStringLiteral("libtvmpich.so.12"),
      QStringLiteral("/usr/lib64/openmpi/lib/openmpi/libompi_dbg_msgq.so"),
      QStringLiteral("/usr/lib/x86_64-linux-gnu/openmpi/lib/openmpi3/libompi_dbg_msgq.so"),
      QStringLiteral("/usr/lib64/mpich/lib/libtvmpich.so"),
      QStringLiteral("/usr/lib/x86_64-linux-gnu/mpich/lib/libtvmpich.so"),
  };
}

bool MpirMessageQueueAdapter::loadDebugLibrary(const QString& explicitPath) {
  unloadLibrary();
  m_lastError.clear();

  QStringList candidates;
  if (!explicitPath.trimmed().isEmpty()) {
    candidates.append(explicitPath.trimmed());
  } else {
    candidates = defaultLibrarySearchNames();
  }

  for (const QString& path : candidates) {
    const QByteArray utf8 = path.toUtf8();
    void* handle = dlopen(utf8.constData(), RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
      const char* err = dlerror();
      if (err) m_lastError = QString::fromUtf8(err);
      continue;
    }

    mqs_basic_entrypoints ep = {};
    ep.version_compatibility =
        reinterpret_cast<mqs_version_compatibility_ft>(dlsym(handle, "mqs_version_compatibility"));
    ep.version_string = reinterpret_cast<mqs_version_string_ft>(dlsym(handle, "mqs_version_string"));
    ep.setup_basic_callbacks =
        reinterpret_cast<mqs_setup_basic_callbacks_ft>(dlsym(handle, "mqs_setup_basic_callbacks"));
    ep.setup_image = reinterpret_cast<mqs_setup_image_ft>(dlsym(handle, "mqs_setup_image"));
    ep.image_has_queues =
        reinterpret_cast<mqs_image_has_queues_ft>(dlsym(handle, "mqs_image_has_queues"));
    ep.setup_process = reinterpret_cast<mqs_setup_process_ft>(dlsym(handle, "mqs_setup_process"));
    ep.process_has_queues =
        reinterpret_cast<mqs_process_has_queues_ft>(dlsym(handle, "mqs_process_has_queues"));
    ep.update_communicator_list = reinterpret_cast<mqs_update_communicator_list_ft>(
        dlsym(handle, "mqs_update_communicator_list"));
    ep.setup_communicator_iterator = reinterpret_cast<mqs_setup_communicator_iterator_ft>(
        dlsym(handle, "mqs_setup_communicator_iterator"));
    ep.get_communicator =
        reinterpret_cast<mqs_get_communicator_ft>(dlsym(handle, "mqs_get_communicator"));
    ep.next_communicator =
        reinterpret_cast<mqs_next_communicator_ft>(dlsym(handle, "mqs_next_communicator"));
    ep.setup_operation_iterator = reinterpret_cast<mqs_setup_operation_iterator_ft>(
        dlsym(handle, "mqs_setup_operation_iterator"));
    ep.next_operation = reinterpret_cast<mqs_next_operation_ft>(dlsym(handle, "mqs_next_operation"));
    ep.destroy_process_info =
        reinterpret_cast<mqs_destroy_process_info_ft>(dlsym(handle, "mqs_destroy_process_info"));
    ep.destroy_image_info =
        reinterpret_cast<mqs_destroy_image_info_ft>(dlsym(handle, "mqs_destroy_image_info"));

    if (!ep.setup_image || !ep.setup_process || !ep.setup_operation_iterator || !ep.next_operation) {
      m_lastError = QStringLiteral("Loaded library '%1' is missing required mqs_* entrypoints.").arg(path);
      dlclose(handle);
      continue;
    }

    m_dlHandle = handle;
    m_loadedPath = path;
    m_entrypoints = ep;
    m_lastError.clear();
    return true;
  }

  if (m_lastError.isEmpty()) {
    m_lastError = QStringLiteral("No OpenMPI (libompi_dbg_msgq.so) or MPICH (libtvmpich.so) DLL found.");
  }
  return false;
}

void MpirMessageQueueAdapter::unloadLibrary() {
  if (m_dlHandle) {
    dlclose(m_dlHandle);
    m_dlHandle = nullptr;
  }
  m_loadedPath.clear();
  m_entrypoints = {};
}

MpiQueueSnapshot MpirMessageQueueAdapter::collectSnapshot(const QVector<int>& ranks) {
  if (m_mockProvider) {
    return m_mockProvider->collectQueues(ranks);
  }
  if (!m_dlHandle) {
    return {};
  }
  return collectFromEntrypoints(m_entrypoints, ranks);
}

MpiQueueSnapshot MpirMessageQueueAdapter::collectFromEntrypoints(
    const mqs_basic_entrypoints& ep,
    const QVector<int>& ranks) {
  MpiQueueSnapshot snap;
  if (!ep.setup_operation_iterator || !ep.next_operation) return snap;

  static const mqs_basic_callbacks kBasicCbs = {
      &cbMalloc,       &cbFree,           &cbDprints,         &cbErrorString,
      &cbPutImageInfo, &cbGetImageInfo,   &cbPutProcessInfo,  &cbGetProcessInfo,
  };
  static const mqs_image_callbacks kImageCbs = {
      &cbGetTypeSizes, &cbFindFunction, &cbFindSymbol, &cbFindType, &cbFieldOffset, &cbSizeof,
  };
  static const mqs_process_callbacks kProcessCbs = {
      &cbGetGlobalRank, &cbGetImage, &cbFetchData, &cbTargetToHost,
  };

  if (ep.setup_basic_callbacks) (void)ep.setup_basic_callbacks(&kBasicCbs);
  if (ep.version_compatibility && ep.version_compatibility() < 1) {
    m_lastError = QStringLiteral("Incompatible MPIR mqs_ interface version.");
    return snap;
  }

  mqs_image img = {};
  img.symbolLookup = m_symbolLookup;
  if (ep.setup_image && ep.setup_image(&img, &kImageCbs) != MQS_OK) {
    m_lastError = QStringLiteral("mqs_setup_image failed.");
    return snap;
  }

  char* imgMsg = nullptr;
  if (ep.image_has_queues && ep.image_has_queues(&img, &imgMsg) != MQS_OK) {
    if (imgMsg) m_lastError = QString::fromUtf8(imgMsg);
    if (ep.destroy_image_info && img.info) ep.destroy_image_info(img.info);
    return snap;
  }

  for (int rank : ranks) {
    mqs_process proc = {};
    proc.globalRank = rank;
    proc.image = &img;
    proc.memoryReader = m_memoryReader;
    if (ep.setup_process && ep.setup_process(&proc, &kProcessCbs) != MQS_OK) continue;
    if (ep.process_has_queues) {
      char* procMsg = nullptr;
      if (ep.process_has_queues(&proc, &procMsg) != MQS_OK) {
        if (procMsg) m_lastError = QString::fromUtf8(procMsg);
        if (ep.destroy_process_info && proc.info) ep.destroy_process_info(proc.info);
        continue;
      }
    }

    if (ep.update_communicator_list) (void)ep.update_communicator_list(&proc);

    auto collectForCurrentComm = [&](const QString& commName) {
      constexpr mqs_op_class kClasses[3] = {
          mqs_pending_receives, mqs_pending_sends, mqs_unexpected_messages};
      for (mqs_op_class cls : kClasses) {
        if (ep.setup_operation_iterator(&proc, static_cast<int>(cls)) != MQS_OK) continue;
        mqs_pending_operation op = {};
        int guard = 0;
        while (guard++ < 4096 && ep.next_operation(&proc, &op) == MQS_OK) {
          const bool isUnexpected = (cls == mqs_unexpected_messages);
          const int peer = static_cast<int>(
              isUnexpected
                  ? (op.actual_global_rank >= 0 ? op.actual_global_rank : op.desired_global_rank)
                  : (op.desired_global_rank >= 0 ? op.desired_global_rank : op.actual_global_rank));
          const int tag = isUnexpected
                              ? static_cast<int>(op.actual_tag >= 0 ? op.actual_tag : (op.tag_wild ? -1 : op.desired_tag))
                              : (op.tag_wild ? -1 : static_cast<int>(op.desired_tag));
          const uint64_t bytes = static_cast<uint64_t>(std::max<mqs_tword_t>(
              0, isUnexpected
                     ? (op.actual_length > 0 ? op.actual_length : op.desired_length)
                     : (op.desired_length > 0 ? op.desired_length : op.actual_length)));
          const size_t hintLen = strnlen(op.extra_text[0], sizeof(op.extra_text[0]));
          const QString hint = (hintLen > 0)
                                   ? QString::fromUtf8(op.extra_text[0], static_cast<qsizetype>(hintLen))
                                   : QString();

          if (cls == mqs_pending_receives) {
            MpiQueueEntry e = MpiQueueEntry::makePostedReceive(rank, peer, tag, bytes, commName);
            e.bufferAddr = op.buffer;
            e.status = formatMqsStatus(op.status, cls);
            e.ageOrMatchHint = hint;
            snap.postedReceives.append(std::move(e));
          } else if (cls == mqs_pending_sends) {
            MpiQueueEntry e = MpiQueueEntry::makeActiveSend(rank, peer, tag, bytes, commName);
            e.bufferAddr = op.buffer;
            e.status = formatMqsStatus(op.status, cls);
            e.ageOrMatchHint = hint;
            snap.activeSends.append(std::move(e));
          } else {
            MpiQueueEntry e = MpiQueueEntry::makeUnexpected(rank, peer, tag, bytes, commName);
            e.bufferAddr = op.buffer;
            e.status = formatMqsStatus(op.status, cls);
            e.ageOrMatchHint = hint.isEmpty() ? QStringLiteral("Unmatched unexpected message") : hint;
            e.hasIssue = true;
            snap.unexpectedMessages.append(std::move(e));
          }
          std::memset(&op, 0, sizeof(op));
        }
      }
    };

    if (ep.setup_communicator_iterator && ep.get_communicator && ep.next_communicator &&
        ep.setup_communicator_iterator(&proc) == MQS_OK) {
      int commGuard = 0;
      mqs_communicator comm = {};
      while (commGuard++ < 256 && ep.get_communicator(&proc, &comm) == MQS_OK) {
        const size_t cnameLen = strnlen(comm.name, sizeof(comm.name));
        const QString cname = (cnameLen > 0)
                                  ? QString::fromUtf8(comm.name, static_cast<qsizetype>(cnameLen))
                                  : QStringLiteral("MPI_COMM_WORLD");
        collectForCurrentComm(cname);
        if (ep.next_communicator(&proc) != MQS_OK) break;
        std::memset(&comm, 0, sizeof(comm));
      }
    } else {
      collectForCurrentComm(QStringLiteral("MPI_COMM_WORLD"));
    }

    if (ep.destroy_process_info && proc.info) ep.destroy_process_info(proc.info);
  }

  if (ep.destroy_image_info && img.info) ep.destroy_image_info(img.info);
  return snap;
}

CommMatrix MpirMessageQueueAdapter::computeCommMatrix(const MpiQueueSnapshot& snapshot,
                                                      int minimumRankCount) {
  CommMatrix mat;
  int maxRank = (std::max)(0, minimumRankCount - 1);

  auto touchRank = [&](int r) {
    if (r >= 0) maxRank = (std::max)(maxRank, r);
  };

  for (const auto& s : snapshot.activeSends) {
    touchRank(s.rank);
    touchRank(s.peer);
    if (s.rank >= 0 && s.peer >= 0) {
      auto& cell = mat.cells[{s.rank, s.peer}];
      cell.senderRank = s.rank;
      cell.receiverRank = s.peer;
      cell.pendingSendCount++;
    }
  }
  for (const auto& r : snapshot.postedReceives) {
    touchRank(r.rank);
    touchRank(r.peer);
    if (r.peer >= 0 && r.rank >= 0) {
      auto& cell = mat.cells[{r.peer, r.rank}];
      cell.senderRank = r.peer;
      cell.receiverRank = r.rank;
      cell.postedRecvCount++;
    }
  }
  for (const auto& u : snapshot.unexpectedMessages) {
    touchRank(u.rank);
    touchRank(u.peer);
    if (u.peer >= 0 && u.rank >= 0) {
      auto& cell = mat.cells[{u.peer, u.rank}];
      cell.senderRank = u.peer;
      cell.receiverRank = u.rank;
      cell.unexpectedCount++;
    }
  }

  for (auto& [key, c] : mat.cells) {
    (void)key;
    c.matchedCount = (std::min)(c.pendingSendCount, c.postedRecvCount);
    const int asymmetric = std::abs(c.pendingSendCount - c.postedRecvCount);
    c.unmatchedCount = asymmetric + c.unexpectedCount;
  }

  const bool hasAny = !snapshot.activeSends.isEmpty() || !snapshot.postedReceives.isEmpty() ||
                      !snapshot.unexpectedMessages.isEmpty();
  mat.rankCount = (hasAny || minimumRankCount > 0) ? (maxRank + 1) : 0;
  return mat;
}

}  // namespace gridlock::core::mpir
