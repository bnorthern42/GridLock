// Headless `/proc/<pid>/smaps`, `/proc/<pid>/maps`, and `LD_PRELOAD`
// heap-tracker memory profile collector.

#pragma once

#include <cstdint>

#include <QColor>
#include <QString>
#include <QVector>

namespace gridlock::core {

// Aggregated memory usage record for a shared library, VMA category, or heap
// allocation call site.
struct MemoryProfileEntry {
  // Display module or region label (for example `libHYPRE.so` or `barrier_hex`).
  QString name;
  // Full filesystem path or kernel VMA region tag.
  QString fullPath;
  // Classification (`Shared Lib`, `Heap / Call Site`, `Anon mmap`,
  // `MPI /dev/shm`, or `Stack`).
  QString category;
  // Demangled top allocator call site or representative hex VMA range.
  QString topSymbolOrRange;
  // Active resident (`Rss`) or caller-attributed live heap bytes.
  uint64_t liveBytes = 0;
  // Private dirty bytes (`Private_Dirty` or live heap bytes).
  uint64_t dirtyBytes = 0;
  // Peak observed bytes from the `LD_PRELOAD` tracker or VMA `Size`.
  uint64_t peakBytes = 0;
  // Lowest virtual start address for double-click hex inspection.
  uint64_t startAddress = 0;
  // Highest virtual end address for range display.
  uint64_t endAddress = 0;
  // Tracked live allocation count when `LD_PRELOAD` heap-tracker data is
  // present.
  uint64_t allocCount = 0;
  // Theme-harmonized tile color used in the stacked bar and treemap views.
  QColor color;
};

// Stateless Linux collector parsing `/proc/<pid>/smaps` and
// `/tmp/gridlock_mem_<pid>.tsv` plus managing the `GRIDLOCK_MEMTRACK_SO`
// preload helper.
//
// `collectEntriesForPid()` and `collectMergedEntriesForPids()` perform blocking
// `/proc` I/O and are safe to execute on `QtConcurrent` worker threads.
class ProcSmapsCollector {
 public:
  // Compiles `/tmp/gridlock_memtrack_v2_<uid>.so` when `enabled` is true and
  // updates `GRIDLOCK_MEMTRACK_SO` in the process environment.
  static QString syncPreloadTrackerEnvironment(bool enabled);

  // Collects VMA Resident and Private_Dirty segments from `/proc/<pid>/smaps`
  // and merges any `/tmp/gridlock_mem_<pid>.tsv` heap-tracker snapshot.
  static QVector<MemoryProfileEntry> collectEntriesForPid(qint64 pid);

  // Collects and merges memory profile entries across multiple rank `pids`,
  // optionally writing the number of readable ranks into `outSampledRanks`.
  static QVector<MemoryProfileEntry> collectMergedEntriesForPids(const QVector<qint64>& pids,
                                                                 int* outSampledRanks = nullptr);

  // Demangles an Itanium C++ ABI symbol name (`_Z...`) via
  // `abi::__cxa_demangle`, returning `rawSym` unchanged on failure.
  static QString demangleSymbol(const QString& rawSym);

  // Formats `bytes` into a fixed-precision megabyte display string (`"X.XX MB"`).
  static QString formatMegabytes(uint64_t bytes);
};

}  // namespace gridlock::core
