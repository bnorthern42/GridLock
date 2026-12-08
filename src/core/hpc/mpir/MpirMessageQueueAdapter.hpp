/**
 * @file MpirMessageQueueAdapter.hpp
 * @brief Standard `MPIR` / `mqs_` host adapter (`libompi_dbg_msgq.so` / `libtvmpich.so`),
 *        mockable `IMpiQueueProvider` interface, and 2D Rank-by-Rank Communication Matrix builder.
 */

#pragma once

#include "../analysis/MpiQueueAnalyzer.hpp"
#include "mpi_interface.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>

namespace gridlock::core::mpir {

/** @brief Aggregated traffic metrics for one `(senderRank, receiverRank)` cell in the 2D matrix. */
struct CommMatrixCell {
  int senderRank = 0;
  int receiverRank = 0;
  int pendingSendCount = 0;
  int postedRecvCount = 0;
  int unexpectedCount = 0;
  int matchedCount = 0;
  int unmatchedCount = 0;

  [[nodiscard]] int totalTraffic() const noexcept {
    return pendingSendCount + postedRecvCount + unexpectedCount;
  }
  [[nodiscard]] bool hasUnmatchedTraffic() const noexcept {
    return unexpectedCount > 0 || unmatchedCount > 0;
  }
};

/** @brief N x N Rank-by-Rank Communication Matrix derived from an `MpiQueueSnapshot`. */
struct CommMatrix {
  int rankCount = 0;
  std::map<std::pair<int, int>, CommMatrixCell> cells;

  [[nodiscard]] CommMatrixCell cellAt(int senderRank, int receiverRank) const;
};

/** @brief Mockable queue provider interface used by `MpirMessageQueueAdapter` and tests. */
class IMpiQueueProvider {
 public:
  virtual ~IMpiQueueProvider() = default;
  [[nodiscard]] virtual QString providerName() const = 0;
  [[nodiscard]] virtual MpiQueueSnapshot collectQueues(const QVector<int>& ranks) = 0;
};

/**
 * @class MpirMessageQueueAdapter
 * @brief Bridges standard `mqs_*` MPI debugger libraries (`libompi_dbg_msgq.so` / `libtvmpich.so`)
 *        or injected `IMpiQueueProvider` instances to GridLock's paused-rank GDB/MI memory reader.
 */
class MpirMessageQueueAdapter {
 public:
  /** @brief Reads `length` bytes from paused rank `rank` at `address` (`-data-read-memory-bytes`). */
  using MemoryReadFn = std::function<QByteArray(int rank, uint64_t address, size_t length)>;
  /** @brief Resolves symbol `symbolName` (`MPIR_dll_name`, `MPIR_proctable`, `MPIR_debug_state`, etc.). */
  using SymbolLookupFn = std::function<std::optional<uint64_t>(const QString& symbolName)>;

  MpirMessageQueueAdapter() = default;
  ~MpirMessageQueueAdapter();

  MpirMessageQueueAdapter(const MpirMessageQueueAdapter&) = delete;
  MpirMessageQueueAdapter& operator=(const MpirMessageQueueAdapter&) = delete;

  /** @brief Configures the paused-rank GDB/MI memory reader and symbol resolver callbacks. */
  void setDebuggerCallbacks(MemoryReadFn memoryReader, SymbolLookupFn symbolLookup);

  /** @brief Installs an explicit mock/custom queue provider (takes precedence over `dlopen` DLL). */
  void setMockProvider(std::shared_ptr<IMpiQueueProvider> provider);

  /** @brief Attempts to `dlopen` an explicit or well-known MPIR debug DLL (`libompi_dbg_msgq.so` / `libtvmpich.so`). */
  bool loadDebugLibrary(const QString& explicitPath = QString());

  /** @brief Unloads any `dlopen`-ed MPIR debug DLL cleanly. */
  void unloadLibrary();

  [[nodiscard]] bool isLibraryLoaded() const noexcept { return m_dlHandle != nullptr; }
  [[nodiscard]] QString loadedLibraryPath() const { return m_loadedPath; }
  [[nodiscard]] QString lastError() const { return m_lastError; }
  [[nodiscard]] static QStringList defaultLibrarySearchNames();

  /** @brief Collects Posted Receives, Pending Sends, and Unexpected Messages across `ranks`. */
  [[nodiscard]] MpiQueueSnapshot collectSnapshot(const QVector<int>& ranks);

  /**
   * @brief Collects queues directly through an explicit `mqs_basic_entrypoints` table using
   *        GridLock's real C `mqs_image_callbacks` + `mqs_process_callbacks` bridge.
   */
  [[nodiscard]] MpiQueueSnapshot collectFromEntrypoints(const mqs_basic_entrypoints& entrypoints,
                                                        const QVector<int>& ranks);

  /** @brief Computes the N x N Sender-vs-Receiver 2D Communication Matrix from `snapshot`. */
  [[nodiscard]] static CommMatrix computeCommMatrix(const MpiQueueSnapshot& snapshot,
                                                    int minimumRankCount = 0);

 private:
  void* m_dlHandle = nullptr;
  QString m_loadedPath;
  QString m_lastError;
  mqs_basic_entrypoints m_entrypoints = {};
  MemoryReadFn m_memoryReader;
  SymbolLookupFn m_symbolLookup;
  std::shared_ptr<IMpiQueueProvider> m_mockProvider;
};

}  // namespace gridlock::core::mpir
