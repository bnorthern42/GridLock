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

/// @brief Aggregated memory usage record for a shared library, VMA category, or heap call site.
struct MemoryProfileEntry {
  /// @brief Display module or region label (for example `libHYPRE.so` or `barrier_hex`).
  QString name;
  /// @brief Full filesystem path or kernel VMA region tag.
  QString fullPath;
  /// @brief Classification (`Shared Lib`, `Heap / Call Site`, `Anon mmap`, `MPI /dev/shm`, or `Stack`).
  QString category;
  /// @brief Demangled top allocator call site or representative hex VMA range.
  QString topSymbolOrRange;
  /// @brief Active resident (`Rss`) or caller-attributed live heap bytes.
  uint64_t liveBytes = 0;
  /// @brief Private dirty bytes (`Private_Dirty` or live heap bytes).
  uint64_t dirtyBytes = 0;
  /// @brief Peak observed bytes from the `LD_PRELOAD` tracker or VMA `Size`.
  uint64_t peakBytes = 0;
  /// @brief Lowest virtual start address for double-click hex inspection.
  uint64_t startAddress = 0;
  /// @brief Highest virtual end address for range display.
  uint64_t endAddress = 0;
  /// @brief Tracked live allocation count when `LD_PRELOAD` heap-tracker data is present.
  uint64_t allocCount = 0;
  /// @brief Theme-harmonized tile color used in stacked bar and treemap views.
  QColor color;
};

/// @brief Stateless Linux collector parsing `/proc/<pid>/smaps` and heap-tracker snapshots.
///
/// Parses `/proc/<pid>/smaps` alongside `/tmp/gridlock_mem_<pid>.tsv` and manages the
/// `GRIDLOCK_MEMTRACK_SO` preload helper.
///
/// @par Threading
/// `collectEntriesForPid()` and `collectMergedEntriesForPids()` perform blocking `/proc`
/// I/O and are safe to execute on `QtConcurrent` worker threads.
class ProcSmapsCollector {
 public:
  /// @brief Compiles `/tmp/gridlock_memtrack_v2_<uid>.so` when enabled and updates `GRIDLOCK_MEMTRACK_SO`.
  /// @param enabled True to enable and build the preload tracker; false to clear it.
  /// @returns Path to the compiled preload library, or empty when disabled or failed.
  static QString syncPreloadTrackerEnvironment(bool enabled);

  /// @brief Collects VMA Resident and Private_Dirty segments from `<procRoot>/<pid>/smaps` and merges tracker data.
  /// @param pid Target OS process ID.
  /// @param procRoot Root procfs mount point (default `"/proc"`).
  /// @returns Aggregated memory profile entries for @p pid.
  static QVector<MemoryProfileEntry> collectEntriesForPid(
      qint64 pid, const QString& procRoot = QStringLiteral("/proc"));

  /// @brief Collects and merges memory profile entries across multiple rank PIDs.
  /// @param pids List of target OS process IDs across MPI ranks.
  /// @param[out] outSampledRanks Optional output receiving the number of readable ranks.
  /// @param procRoot Root procfs mount point (default `"/proc"`).
  /// @returns Merged memory profile entries across all readable ranks.
  static QVector<MemoryProfileEntry> collectMergedEntriesForPids(
      const QVector<qint64>& pids, int* outSampledRanks = nullptr,
      const QString& procRoot = QStringLiteral("/proc"));

  /// @brief Demangles an Itanium C++ ABI symbol name (`_Z...`) via `abi::__cxa_demangle`.
  /// @param rawSym Mangled symbol name.
  /// @returns Demangled symbol name, or @p rawSym unchanged on failure.
  static QString demangleSymbol(const QString& rawSym);

  /// @brief Formats @p bytes into a fixed-precision megabyte display string (`"X.XX MB"`).
  static QString formatMegabytes(uint64_t bytes);
};

}  // namespace gridlock::core
