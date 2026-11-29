/**
 * @file ProcSmapsCollector.hpp
 * @brief Headless `/proc/<pid>/smaps`, `/proc/<pid>/maps`, and `LD_PRELOAD` heap-tracker collector.
 */

#pragma once

#include <cstdint>

#include <QColor>
#include <QString>
#include <QVector>

namespace gridlock::core {

/**
 * @brief Aggregated memory usage record for a shared library, VMA category, or heap call site.
 */
struct MemoryProfileEntry {
  QString name;              ///< Display module or region label (e.g. `libHYPRE.so`, `barrier_hex`).
  QString fullPath;          ///< Full filesystem path or VMA region tag.
  QString category;          ///< Classification (`Shared Lib`, `Heap / Call Site`, `Anon mmap`, `MPI /dev/shm`, `Stack`).
  QString topSymbolOrRange;  ///< Demangled top allocator call site or representative hex VMA range.
  uint64_t liveBytes = 0;    ///< Active resident (`Rss`) or caller-attributed live heap bytes.
  uint64_t dirtyBytes = 0;   ///< Private dirty bytes (`Private_Dirty` or live heap bytes).
  uint64_t peakBytes = 0;    ///< Peak observed bytes (from `LD_PRELOAD` tracker or VMA `Size`).
  uint64_t startAddress = 0; ///< Lowest virtual start address for double-click hex inspection.
  uint64_t endAddress = 0;   ///< Highest virtual end address for range display.
  uint64_t allocCount = 0;   ///< Tracked allocation count when Engine B data is available.
  QColor color;              ///< Theme-harmonized tile color used in the stacked bar and treemap.
};

/**
 * @class ProcSmapsCollector
 * @brief Stateless collector parsing `/proc/<pid>/smaps` and `/tmp/gridlock_mem_<pid>.tsv` plus managing `GRIDLOCK_MEMTRACK_SO`.
 */
class ProcSmapsCollector {
 public:
  /** @brief Compiles `/tmp/gridlock_memtrack_v2_<uid>.so` if available and syncs `GRIDLOCK_MEMTRACK_SO`. */
  static QString syncPreloadTrackerEnvironment(bool enabled);

  /** @brief Collects VMA Resident/Dirty segments from `/proc/<pid>/smaps` and merges `/tmp/gridlock_mem_<pid>.tsv`. */
  static QVector<MemoryProfileEntry> collectEntriesForPid(qint64 pid);

  /** @brief Collects and merges memory profile entries across multiple rank PIDs (thread-safe for background workers). */
  static QVector<MemoryProfileEntry> collectMergedEntriesForPids(const QVector<qint64>& pids,
                                                                 int* outSampledRanks = nullptr);

  /** @brief Demangles an Itanium C++ ABI symbol name (`_Z...`) using `abi::__cxa_demangle`. */
  static QString demangleSymbol(const QString& rawSym);

  /** @brief Formats a byte count into a fixed-precision megabyte display string (`"X.XX MB"`). */
  static QString formatMegabytes(uint64_t bytes);
};

}  // namespace gridlock::core
