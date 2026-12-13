/// @file ProcessScanner.hpp
/// @brief Linux `/proc` process scanner, MPI rank-job grouper, and Yama LSM `ptrace_scope` checker.

#pragma once

#include <sys/types.h>
#include <unistd.h>
#include <utility>

#include <QList>
#include <QString>

#include "RemoteTargetConfig.hpp"

namespace gridlock {

/// @brief Metadata for a single running OS process discovered under `/proc/[pid]`.
struct ProcessEntry {
  /// @brief Operating system process ID.
  pid_t pid = 0;
  /// @brief Parent process ID parsed from `/proc/[pid]/status`.
  pid_t ppid = 0;
  /// @brief Effective owner UID parsed from `/proc/[pid]/status`.
  uid_t uid = 0;
  /// @brief Short process command name from `/proc/[pid]/comm` or `Name:`.
  QString name;
  /// @brief Space-joined argument vector from `/proc/[pid]/cmdline`.
  QString cmdline;
  /// @brief Resolved target binary path from `/proc/[pid]/exe`.
  QString executablePath;
  /// @brief Resolved POSIX username for `uid`.
  QString user;
  /// @brief Detected zero-based MPI world rank (`>= 0` when running under MPI).
  int mpiRank = -1;
  /// @brief Detected MPI world communicator size (`> 0` when running under MPI).
  int mpiWorldSize = -1;
  /// @brief Shared job identifier grouping sibling ranks from the same MPI launch.
  QString mpiJobTag;

  /// @brief Returns true when this process belongs to a detected MPI job.
  bool isMpiProcess() const { return mpiRank >= 0 || !mpiJobTag.isEmpty(); }
};

/// @brief Strict weak ordering comparator for multi-process attach lists.
/// @param a First process entry.
/// @param b Second process entry.
/// @returns True if `a` orders ahead of `b` (MPI-ranked processes first, then ascending `mpiRank`, then `pid`).
inline bool compareProcessEntriesForAttach(const ProcessEntry& a, const ProcessEntry& b) noexcept {
  const bool aUnranked = (a.mpiRank < 0);
  const bool bUnranked = (b.mpiRank < 0);
  if (aUnranked != bUnranked) return !aUnranked;
  if (a.mpiRank != b.mpiRank) return a.mpiRank < b.mpiRank;
  return a.pid < b.pid;
}

/// @brief Stateless `/proc` process discovery and Linux Yama `ptrace_scope` inspector, with forwarding helpers delegating remote preset operations to `RemoteTargetConfig`.
/// @par Platform Caveats
/// Reading `/proc/[pid]/environ` requires matching effective UID or `CAP_SYS_PTRACE`; processes
/// belonging to other users still appear in scans when `currentUserOnly == false` but omit MPI
/// rank/job metadata (`OMPI_COMM_WORLD_RANK`, `PMI_RANK`, `PMIX_RANK`, `SLURM_PROCID`). On Linux
/// hosts with `/proc/sys/kernel/yama/ptrace_scope >= 1`, attaching to non-descendant PIDs fails
/// with `EPERM` unless `ptrace_scope` is lowered to `0`.
class ProcessScanner {
 public:
  /// @brief Scans `procRoot` for running processes, extracting MPI rank/world metadata and grouping sibling ranks by shared job tag.
  /// @param procRoot Root procfs mount point (default `"/proc"`).
  /// @param currentUserOnly When true, restrict results to `geteuid()`.
  /// @returns Discovered `ProcessEntry` list.
  static QList<ProcessEntry> scanRunningProcesses(
      const QString& procRoot = QStringLiteral("/proc"),
      bool currentUserOnly = false);

  /// @brief Reads Linux Yama LSM `ptrace_scope` (`0` = permissive, `1` = restricted to descendants, `2` = admin-only, `3` = disabled, `-1` = sysctl absent).
  static int checkPtraceScope(
      const QString& sysctlPath = QStringLiteral("/proc/sys/kernel/yama/ptrace_scope"));

  /// @brief Forwarding wrapper delegating to `RemoteTargetConfig::expandRemoteEndpoints()`.
  static QList<RemoteTargetSpec> expandRemoteEndpoints(
      const QString& specText,
      const QString& localSymbolBinary = QString(),
      const QString& gdbBinary = QStringLiteral("gdb"),
      bool extendedRemote = false,
      const QList<std::pair<QString, QString>>& pathSubstitutions = {}) {
    return RemoteTargetConfig::expandRemoteEndpoints(
        specText, localSymbolBinary, gdbBinary, extendedRemote, pathSubstitutions);
  }

  /// @brief Forwarding wrapper delegating to `RemoteTargetConfig::loadRemoteTomlPreset()`.
  static bool parseRemoteTomlFile(const QString& filePath,
                                  RemoteTargetDialogState* outState,
                                  QString* outError = nullptr) {
    return RemoteTargetConfig::loadRemoteTomlPreset(filePath, outState, outError);
  }

  /// @brief Forwarding wrapper delegating to `RemoteTargetConfig::saveRemoteTomlPreset()`.
  static bool exportRemoteTomlFile(const QString& filePath,
                                   const RemoteTargetDialogState& state,
                                   QString* outError = nullptr) {
    return RemoteTargetConfig::saveRemoteTomlPreset(filePath, state, outError);
  }
};

namespace core {
using ::gridlock::ProcessEntry;
using ::gridlock::ProcessScanner;
namespace hpc {
using ::gridlock::ProcessEntry;
using ::gridlock::ProcessScanner;
}  // namespace hpc
}  // namespace core

}  // namespace gridlock
