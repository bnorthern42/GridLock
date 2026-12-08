/**
 * @file ProcessScanner.hpp
 * @brief Linux `/proc` process scanner, MPI job rank grouper, and Yama ptrace_scope checker.
 *
 * Parses `/proc/[pid]/comm`, `/proc/[pid]/cmdline`, `/proc/[pid]/exe`, `/proc/[pid]/status`,
 * and `/proc/[pid]/environ` (`OMPI_COMM_WORLD_RANK`, `PMI_RANK`, `PMIX_RANK`, `SLURM_PROCID`)
 * to enumerate running user/system processes and group sibling ranks of active MPI jobs.
 */

#pragma once

#include <sys/types.h>
#include <unistd.h>
#include <QList>
#include <QString>

#include "RemoteTargetConfig.hpp"
#include <utility>

namespace gridlock {

/**
 * @struct ProcessEntry
 * @brief Metadata for a single running OS process discovered under `/proc/[pid]`.
 */
struct ProcessEntry {
  pid_t pid = 0;            ///< Operating system process ID.
  pid_t ppid = 0;           ///< Parent process ID from `/proc/[pid]/status`.
  uid_t uid = 0;            ///< Effective owner UID from `/proc/[pid]/status`.
  QString name;             ///< Process short command name (`comm` or `Name:`).
  QString cmdline;          ///< Space-joined command line arguments from `cmdline`.
  QString executablePath;   ///< Resolved target binary path from `/proc/[pid]/exe`.
  QString user;             ///< Resolved POSIX account username for `uid`.
  int mpiRank = -1;         ///< Detected MPI world rank (`>= 0` when running under MPI).
  int mpiWorldSize = -1;    ///< Detected MPI world size (`> 0` when running under MPI).
  QString mpiJobTag;        ///< Shared job identifier grouping sibling MPI ranks together.

  /** @brief Returns true if this process belongs to a detected MPI communicator/job. */
  bool isMpiProcess() const { return mpiRank >= 0 || !mpiJobTag.isEmpty(); }
};

/**
 * @brief Strict weak ordering comparator for multi-process attach targets.
 *
 * Orders MPI-ranked processes (`mpiRank >= 0`) ahead of unranked processes (`mpiRank < 0`),
 * then by ascending `mpiRank`, and finally by ascending OS `pid`.
 */
inline bool compareProcessEntriesForAttach(const ProcessEntry& a, const ProcessEntry& b) noexcept {
  const bool aUnranked = (a.mpiRank < 0);
  const bool bUnranked = (b.mpiRank < 0);
  if (aUnranked != bUnranked) return !aUnranked;
  if (a.mpiRank != b.mpiRank) return a.mpiRank < b.mpiRank;
  return a.pid < b.pid;
}

/**
 * @class ProcessScanner
 * @brief Stateless `/proc` process discovery and `ptrace_scope` utility (forwarding remote preset helpers to `RemoteTargetConfig`).
 */
class ProcessScanner {
 public:
  /**
   * @brief Scans @p procRoot for running processes and groups sibling MPI ranks by job tag.
   */
  static QList<ProcessEntry> scanRunningProcesses(
      const QString& procRoot = QStringLiteral("/proc"),
      bool currentUserOnly = false);

  /**
   * @brief Reads the Linux Yama LSM ptrace scope (`0` = permissive, `1` = restricted, `2` = admin, `3` = disabled).
   */
  static int checkPtraceScope(
      const QString& sysctlPath = QStringLiteral("/proc/sys/kernel/yama/ptrace_scope"));

  /** @brief Forwarding wrapper delegating to `RemoteTargetConfig::expandRemoteEndpoints()`. */
  static QList<RemoteTargetSpec> expandRemoteEndpoints(
      const QString& specText,
      const QString& localSymbolBinary = QString(),
      const QString& gdbBinary = QStringLiteral("gdb"),
      bool extendedRemote = false,
      const QList<std::pair<QString, QString>>& pathSubstitutions = {}) {
    return RemoteTargetConfig::expandRemoteEndpoints(
        specText, localSymbolBinary, gdbBinary, extendedRemote, pathSubstitutions);
  }

  /** @brief Forwarding wrapper delegating to `RemoteTargetConfig::loadRemoteTomlPreset()`. */
  static bool parseRemoteTomlFile(const QString& filePath,
                                  RemoteTargetDialogState* outState,
                                  QString* outError = nullptr) {
    return RemoteTargetConfig::loadRemoteTomlPreset(filePath, outState, outError);
  }

  /** @brief Forwarding wrapper delegating to `RemoteTargetConfig::saveRemoteTomlPreset()`. */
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
