/// @file MpirMessageQueueAdapter.hpp
/// @brief Standard MPIR / `mqs_` host adapter (`libompi_dbg_msgq.so` / `libtvmpich.so`), mockable `IMpiQueueProvider` interface, and 2D Rank-by-Rank Communication Matrix builder.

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

/// @brief Aggregated point-to-point message counts for one `(senderRank, receiverRank)` cell in the 2D Communication Matrix.
struct CommMatrixCell {
  /// @brief Zero-based sending MPI rank ID.
  int senderRank = 0;
  /// @brief Zero-based receiving MPI rank ID.
  int receiverRank = 0;
  /// @brief Number of active non-blocking or blocking sends observed on this pair.
  int pendingSendCount = 0;
  /// @brief Number of posted receives awaiting messages on this pair.
  int postedRecvCount = 0;
  /// @brief Number of arrived unexpected messages buffered on `receiverRank`.
  int unexpectedCount = 0;
  /// @brief Number of send/receive entries paired cleanly by tag and communicator.
  int matchedCount = 0;
  /// @brief Number of send/receive entries exhibiting tag or partner mismatches.
  int unmatchedCount = 0;

  /// @brief Returns the combined count of pending sends, posted receives, and unexpected messages in this cell.
  [[nodiscard]] int totalTraffic() const noexcept {
    return pendingSendCount + postedRecvCount + unexpectedCount;
  }

  /// @brief Returns true when this rank pair has unexpected or unmatched message traffic.
  [[nodiscard]] bool hasUnmatchedTraffic() const noexcept {
    return unexpectedCount > 0 || unmatchedCount > 0;
  }
};

/// @brief N-by-N Rank-by-Rank Communication Matrix derived from an `MpiQueueSnapshot`.
struct CommMatrix {
  /// @brief Matrix dimension (highest observed rank + 1, or requested minimum size).
  int rankCount = 0;
  /// @brief Sparse map from `(senderRank, receiverRank)` to non-empty traffic cells.
  std::map<std::pair<int, int>, CommMatrixCell> cells;

  /// @brief Returns the cell at `(senderRank, receiverRank)`, or a zero-initialized `CommMatrixCell` if no traffic was observed on that pair.
  [[nodiscard]] CommMatrixCell cellAt(int senderRank, int receiverRank) const;
};

/// @brief Mockable queue-provider interface allowing `MpirMessageQueueAdapter` callers and unit tests to inject deterministic MPI message-queue snapshots without a live vendor MPIR debug DLL.
class IMpiQueueProvider {
 public:
  /// @brief Virtual destructor for polymorphic provider ownership.
  virtual ~IMpiQueueProvider() = default;

  /// @brief Returns a human-readable identifier for this queue provider.
  [[nodiscard]] virtual QString providerName() const = 0;

  /// @brief Collects a point-to-point `MpiQueueSnapshot` across the requested `ranks`.
  [[nodiscard]] virtual MpiQueueSnapshot collectQueues(const QVector<int>& ranks) = 0;
};

/// @brief Bridges standard vendor `mqs_*` MPI debugger DLLs (`libompi_dbg_msgq.so` / `libtvmpich.so`) or injected `IMpiQueueProvider` instances to GridLock's paused-rank GDB/MI memory reader.
/// @par Threading & Lifetime
/// When a vendor DLL is loaded via `loadDebugLibrary()`, the adapter resolves the portable
/// Etnus/TotalView `mqs_basic_entrypoints` table and translates `mqs_fetch_data` / `mqs_find_symbol`
/// C callbacks directly onto the caller's `MemoryReadFn` and `SymbolLookupFn` closures.
/// Non-copyable because it owns the `dlopen` handle (`m_dlHandle`), which is closed in the
/// destructor.
class MpirMessageQueueAdapter {
 public:
  /// @brief Callback reading `length` bytes from paused `rank` at target virtual `address` (typically backed by GDB/MI `-data-read-memory-bytes`).
  using MemoryReadFn = std::function<QByteArray(int rank, uint64_t address, size_t length)>;
  /// @brief Callback resolving a target symbol name (`MPIR_dll_name`, `MPIR_proctable`, `MPIR_debug_state`, etc.) to its virtual address.
  using SymbolLookupFn = std::function<std::optional<uint64_t>(const QString& symbolName)>;

  /// @brief Constructs an unloaded adapter.
  MpirMessageQueueAdapter() = default;

  /// @brief Unloads any `dlopen`-ed MPIR debug library handle.
  ~MpirMessageQueueAdapter();

  MpirMessageQueueAdapter(const MpirMessageQueueAdapter&) = delete;
  MpirMessageQueueAdapter& operator=(const MpirMessageQueueAdapter&) = delete;

  /// @brief Configures the paused-rank memory reader and symbol resolver callbacks used by the C `mqs_image_callbacks` and `mqs_process_callbacks` bridges.
  void setDebuggerCallbacks(MemoryReadFn memoryReader, SymbolLookupFn symbolLookup);

  /// @brief Installs a custom or mock `IMpiQueueProvider` that takes precedence over any loaded `dlopen` DLL.
  void setMockProvider(std::shared_ptr<IMpiQueueProvider> provider);

  /// @brief Attempts to `dlopen` `explicitPath` (or probe `defaultLibrarySearchNames()` when empty) and bind all required `mqs_*` entrypoints.
  /// @param explicitPath Optional explicit path to `libompi_dbg_msgq.so` or `libtvmpich.so`.
  /// @returns False on failure with diagnostics recorded in `lastError()`.
  bool loadDebugLibrary(const QString& explicitPath = QString());

  /// @brief Unloads any currently opened MPIR debug shared library.
  void unloadLibrary();

  /// @brief Returns true when a vendor MPIR debug library is currently loaded.
  [[nodiscard]] bool isLibraryLoaded() const noexcept { return m_dlHandle != nullptr; }

  /// @brief Returns the resolved path of the loaded MPIR debug library, or empty.
  [[nodiscard]] QString loadedLibraryPath() const { return m_loadedPath; }

  /// @brief Returns the most recent `dlopen` or `mqs_*` error message.
  [[nodiscard]] QString lastError() const { return m_lastError; }

  /// @brief Returns the ordered fallback list of vendor MPIR shared library filenames searched when `loadDebugLibrary()` is called without an explicit path.
  [[nodiscard]] static QStringList defaultLibrarySearchNames();

  /// @brief Collects Posted Receives, Pending Sends, and Unexpected Messages across `ranks` via the active mock provider or loaded `mqs_*` DLL.
  [[nodiscard]] MpiQueueSnapshot collectSnapshot(const QVector<int>& ranks);

  /// @brief Collects message queues directly through an explicit `mqs_basic_entrypoints` dispatch table using GridLock's C callback bridge.
  [[nodiscard]] MpiQueueSnapshot collectFromEntrypoints(const mqs_basic_entrypoints& entrypoints,
                                                        const QVector<int>& ranks);

  /// @brief Aggregates `snapshot` into an N-by-N Sender-vs-Receiver `CommMatrix` with at least `minimumRankCount` rows and columns.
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
