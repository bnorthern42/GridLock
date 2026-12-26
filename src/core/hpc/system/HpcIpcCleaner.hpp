/// @file HpcIpcCleaner.hpp
/// @brief Stale MPMD FIFO sweeper, multi-node hostfile analyzer, and current-UID PSM3 shared-memory cleaner.

#pragma once

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostInfo>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

namespace gridlock::core {

/// @brief Summary returned by `HpcIpcCleaner::sweepStaleFifoDirectories()`.
struct FifoSweepResult {
  /// @brief Count of dead-PID FIFO directories deleted.
  int removedDirs = 0;
  /// @brief Count of live-PID FIFO directories preserved.
  int preservedLiveDirs = 0;
  /// @brief Absolute paths of directories removed during the sweep.
  QStringList removedPaths;
};

/// @brief Local-versus-remote hostname classification parsed from an MPI hostfile.
struct HostfileAnalysis {
  /// @brief True when at least one hostfile entry resolves outside the local node.
  bool hasRemoteHosts = false;
  /// @brief Deduplicated non-local host entries.
  QStringList remoteHosts;
  /// @brief Deduplicated local host entries.
  QStringList localHosts;
};

/// @brief Summary returned by `HpcIpcCleaner::cleanHpcFabricRemnants()`.
struct ShmCleanupResult {
  /// @brief Count of current-UID `psm3_shm.*` files removed.
  int filesRemoved = 0;
  /// @brief Total bytes reclaimed from removed shared-memory files.
  qint64 bytesReclaimed = 0;
  /// @brief Count of files skipped because they belonged to another UID.
  int skippedOtherUser = 0;
  /// @brief Absolute paths of removed shared-memory files.
  QStringList removedPaths;
  /// @brief Human-readable error messages for files that could not be unlinked.
  QStringList errors;
};

/// @brief Stateless OS and filesystem utilities for MPMD FIFO hygiene, multi-node launch guards, and HPC fabric shared-memory reclamation.
class HpcIpcCleaner {
 public:
  /// @brief Returns true when `dirPath` exists as a non-symlink directory owned by `geteuid()` with `0700` permissions.
  static bool isVerifiedPrivateDir(const QString& dirPath) {
    if (dirPath.trimmed().isEmpty()) return false;
    const QByteArray raw = QFile::encodeName(dirPath);
    struct stat st{};
    if (::lstat(raw.constData(), &st) != 0) return false;
    if (!S_ISDIR(st.st_mode)) return false;
    if (st.st_uid != ::geteuid()) return false;
    if ((st.st_mode & 0777) != 0700) return false;
    return ::access(raw.constData(), W_OK | X_OK) == 0;
  }

  /// @brief Resolves the preferred base directory for private per-session IPC directories:
  ///        prefers verified `0700` `QStandardPaths::RuntimeLocation` (e.g. `/run/user/<uid>`),
  ///        falling back to `QDir::tempPath()`.
  static QString preferredPrivateIpcBaseDir() {
    const QString runtimeDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation).trimmed();
    if (!runtimeDir.isEmpty() && isVerifiedPrivateDir(runtimeDir)) {
      return runtimeDir;
    }
    return QDir::tempPath();
  }

  /// @brief Atomically creates a private `0700` per-session directory `<base>/<prefix>_<pid>_XXXXXX`
  ///        via `mkdtemp()` and verifies ownership (`geteuid()`) and `0700` permissions via `lstat()`.
  static QString createPrivateSessionDirectory(const QString& prefix,
                                               QString* outError = nullptr,
                                               const QString& baseDirOverride = QString()) {
    const QString cleanPrefix = prefix.trimmed().isEmpty() ? QStringLiteral("gridlock_ipc") : prefix.trimmed();
    const QString baseDir = !baseDirOverride.trimmed().isEmpty()
                                ? baseDirOverride.trimmed()
                                : preferredPrivateIpcBaseDir();
    if (baseDir.isEmpty() || !QDir(baseDir).exists()) {
      if (outError) *outError = QStringLiteral("IPC base directory does not exist: %1").arg(baseDir);
      return {};
    }
    const QString tmplStr = QDir(baseDir).filePath(
        QStringLiteral("%1_%2_XXXXXX").arg(cleanPrefix).arg(static_cast<qint64>(::getpid())));
    QByteArray tmpl = QFile::encodeName(tmplStr);
    tmpl.append('\0');
    char* created = ::mkdtemp(tmpl.data());
    if (created == nullptr) {
      if (outError) {
        *outError = QStringLiteral("mkdtemp failed under %1: %2")
                        .arg(baseDir, QString::fromLocal8Bit(std::strerror(errno)));
      }
      return {};
    }
    const QString createdPath = QFile::decodeName(created);
    (void)::chmod(created, 0700);
    if (!isVerifiedPrivateDir(createdPath)) {
      QDir(createdPath).removeRecursively();
      if (outError) *outError = QStringLiteral("Created session directory failed 0700/UID verification: %1").arg(createdPath);
      return {};
    }
    return createdPath;
  }

  /// @brief Opens an existing FIFO path strictly with `O_NOFOLLOW` and verifies via `fstat()`
  ///        that the open descriptor is a FIFO (`S_ISFIFO`) owned by `geteuid()` with no group/other perms.
  static int openExistingPrivateFifoNoFollow(const QString& fifoPath, QString* outError = nullptr) {
    const QByteArray raw = QFile::encodeName(fifoPath);
    const int fd = ::open(raw.constData(), O_RDWR | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
      if (outError) {
        *outError = QStringLiteral("Failed to open FIFO %1 (O_NOFOLLOW): %2")
                        .arg(fifoPath, QString::fromLocal8Bit(std::strerror(errno)));
      }
      return -1;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISFIFO(st.st_mode) || st.st_uid != ::geteuid() ||
        (st.st_mode & 0077) != 0) {
      ::close(fd);
      if (outError) {
        *outError = QStringLiteral("FIFO failed S_ISFIFO / owner / 0600 verification: %1").arg(fifoPath);
      }
      return -1;
    }
    return fd;
  }

  /// @brief Verifies parent directory is private `0700`, creates a `0600` FIFO (rejecting any
  ///        pre-existing path or symlink), opens it with `O_NOFOLLOW`, and verifies `fstat()`.
  static int createAndOpenPrivateFifo(const QString& fifoPath, QString* outError = nullptr) {
    const QString parentDir = QFileInfo(fifoPath).absolutePath();
    if (!isVerifiedPrivateDir(parentDir)) {
      if (outError) {
        *outError = QStringLiteral("Refused creating FIFO inside non-private parent directory: %1").arg(parentDir);
      }
      return -1;
    }
    const QByteArray raw = QFile::encodeName(fifoPath);
    if (::mkfifo(raw.constData(), 0600) != 0) {
      if (outError) {
        *outError = QStringLiteral("mkfifo failed for %1: %2")
                        .arg(fifoPath, QString::fromLocal8Bit(std::strerror(errno)));
      }
      return -1;
    }
    (void)::chmod(raw.constData(), 0600);
    const int fd = openExistingPrivateFifoNoFollow(fifoPath, outError);
    if (fd < 0) {
      (void)::unlink(raw.constData());
      return -1;
    }
    return fd;
  }

  /// @brief Sweeps dead-PID session directories in both verified `RuntimeLocation` and `QDir::tempPath()`.
  static FifoSweepResult sweepDefaultStaleSessionDirectories(pid_t currentPid = ::getpid()) {
    FifoSweepResult total = sweepStaleFifoDirectories(QDir::tempPath(), currentPid);
    const QString runtimeDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation).trimmed();
    if (!runtimeDir.isEmpty() && runtimeDir != QDir::tempPath() && isVerifiedPrivateDir(runtimeDir)) {
      const FifoSweepResult rt = sweepStaleFifoDirectories(runtimeDir, currentPid);
      total.removedDirs += rt.removedDirs;
      total.preservedLiveDirs += rt.preservedLiveDirs;
      total.removedPaths.append(rt.removedPaths);
    }
    return total;
  }

  /// @brief Sweeps `gridlock_mi_<pid>_*` and `gridlock_pthread*_` directories in `baseDir` whose owning PID is no longer alive.
  /// @par Safety & Ownership Checks
  /// Probes ownership via `kill(pid, 0)` and deletes a directory strictly when `errno == ESRCH`,
  /// `pid > 1`, `pid != currentPid`, and the directory is owned by `geteuid()` without following
  /// symlinks. Live or permission-gated directories (`rc == 0` or `EPERM`) are preserved.
  /// @param baseDir Base temporary directory containing `gridlock_mi_<pid>_*` folders.
  /// @param currentPid PID of the running GridLock process (always preserved).
  /// @returns Sweep counts and removed directory paths.
  static FifoSweepResult sweepStaleFifoDirectories(const QString& baseDir = QStringLiteral("/tmp"),
                                                   pid_t currentPid = ::getpid()) {
    FifoSweepResult res;
    QDir root(baseDir);
    if (!root.exists()) {
      return res;
    }
    static const QRegularExpression kFifoDirRe(
        QStringLiteral("^gridlock_(?:mi|pthread|pthread_run)_(\\d+)_[A-Za-z0-9_]+$"));
    const QFileInfoList entries = root.entryInfoList(
        {QStringLiteral("gridlock_mi_*"), QStringLiteral("gridlock_pthread_*")},
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    const uint myUid = static_cast<uint>(::geteuid());
    for (const QFileInfo& fi : entries) {
      if (fi.isSymLink() || fi.ownerId() != myUid) continue;
      const QRegularExpressionMatch m = kFifoDirRe.match(fi.fileName());
      if (!m.hasMatch()) continue;
      bool ok = false;
      const qint64 pidVal = m.captured(1).toLongLong(&ok);
      if (!ok || pidVal <= 1 || pidVal > static_cast<qint64>((std::numeric_limits<pid_t>::max)())) continue;
      const pid_t ownerPid = static_cast<pid_t>(pidVal);
      if (ownerPid == currentPid) {
        ++res.preservedLiveDirs;
        continue;
      }
      errno = 0;
      const int rc = ::kill(ownerPid, 0);
      if (rc == -1 && errno == ESRCH) {
        const QString fullPath = fi.absoluteFilePath();
        if (QDir(fullPath).removeRecursively()) {
          ++res.removedDirs;
          res.removedPaths.append(fullPath);
        }
      } else {
        ++res.preservedLiveDirs;
      }
    }
    return res;
  }

  /// @brief Returns true when `rawHost` refers to the local workstation or login node (`localhost`, loopback addresses, or short/FQDN match against `localHostName`), stripping `user@` and MPICH `host:slots` suffixes.
  static bool isLocalHostname(const QString& rawHost,
                              const QString& localHostName = QHostInfo::localHostName()) {
    QString host = rawHost.trimmed().toLower();
    if (host.isEmpty()) return true;
    const int atIdx = host.indexOf(QLatin1Char('@'));
    if (atIdx >= 0) host = host.mid(atIdx + 1);
    // Strip MPICH `host:slots` suffix while keeping IPv6 `::1` intact.
    if (host != QStringLiteral("::1") && host.count(QLatin1Char(':')) == 1) {
      host = host.left(host.indexOf(QLatin1Char(':')));
    }
    if (host == QStringLiteral("localhost") || host == QStringLiteral("localhost.localdomain") ||
        host == QStringLiteral("127.0.0.1") || host == QStringLiteral("::1")) {
      return true;
    }
    const QString localFull = localHostName.trimmed().toLower();
    if (!localFull.isEmpty()) {
      if (host == localFull) return true;
      const QString localShort = localFull.section(QLatin1Char('.'), 0, 0);
      const QString hostShort = host.section(QLatin1Char('.'), 0, 0);
      if (!localShort.isEmpty() && host == localShort) return true;
      if (!localShort.isEmpty() && hostShort == localShort && host.endsWith(QLatin1Char('.') + localFull.section(QLatin1Char('.'), 1))) {
        return true;
      }
    }
    return false;
  }

  /// @brief Parses OpenMPI, MPICH, or Intel MPI hostfile `content` and classifies each host token into local versus remote nodes.
  static HostfileAnalysis analyzeHostfileContent(const QString& content,
                                                 const QString& localHostName = QHostInfo::localHostName()) {
    HostfileAnalysis analysis;
    const QStringList lines = content.split(QLatin1Char('\n'));
    for (QString line : lines) {
      const int hashIdx = line.indexOf(QLatin1Char('#'));
      if (hashIdx >= 0) line = line.left(hashIdx);
      const QString trimmed = line.trimmed();
      if (trimmed.isEmpty()) continue;
      const QString firstToken = trimmed.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).value(0);
      if (firstToken.isEmpty()) continue;
      if (isLocalHostname(firstToken, localHostName)) {
        if (!analysis.localHosts.contains(firstToken)) analysis.localHosts.append(firstToken);
      } else {
        if (!analysis.remoteHosts.contains(firstToken)) analysis.remoteHosts.append(firstToken);
      }
    }
    analysis.hasRemoteHosts = !analysis.remoteHosts.isEmpty();
    return analysis;
  }

  /// @brief Reads `hostfilePath` from disk and classifies its entries into local versus remote hosts; returns an empty analysis if unreadable.
  static HostfileAnalysis analyzeHostfile(const QString& hostfilePath,
                                          const QString& localHostName = QHostInfo::localHostName()) {
    const QString p = hostfilePath.trimmed();
    if (p.isEmpty()) return {};
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    return analyzeHostfileContent(QString::fromUtf8(f.readAll()), localHostName);
  }

  /// @brief Extracts the active hostfile path from `configuredHostfile` or CLI launcher flags (`--hostfile`, `-hostfile`, `-f`, `--machinefile`) in `args`.
  static QString extractHostfileFromArgs(const QStringList& args, const QString& configuredHostfile = QString()) {
    if (!configuredHostfile.trimmed().isEmpty()) {
      return configuredHostfile.trimmed();
    }
    for (int i = 0; i < args.size(); ++i) {
      const QString& tok = args[i];
      if ((tok == QStringLiteral("--hostfile") || tok == QStringLiteral("-hostfile") ||
           tok == QStringLiteral("-f") || tok == QStringLiteral("--machinefile") ||
           tok == QStringLiteral("-machinefile")) && i + 1 < args.size()) {
        return args[i + 1].trimmed();
      }
      for (const QString& prefix : {QStringLiteral("--hostfile="), QStringLiteral("-hostfile="),
                                    QStringLiteral("-f="), QStringLiteral("--machinefile=")}) {
        if (tok.startsWith(prefix)) {
          return tok.mid(prefix.size()).trimmed();
        }
      }
    }
    return {};
  }

  /// @brief Returns true when `SLURM_NNODES` or `SLURM_JOB_NUM_NODES` in `env` indicates a multi-node allocation (`> 1` nodes).
  static bool isMultiNodeSlurmAllocation(const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment()) {
    for (const char* varName : {"SLURM_NNODES", "SLURM_JOB_NUM_NODES"}) {
      bool ok = false;
      const int nodes = env.value(QLatin1String(varName)).trimmed().toInt(&ok);
      if (ok && nodes > 1) return true;
    }
    return false;
  }

  /// @brief Formats an actionable warning steering multi-node launches away from node-local MPMD FIFOs toward `LocalSlurmBackend` or remote `gdbserver --multi`.
  static QString multiNodeFifoWarningMessage(const QStringList& remoteHosts, bool fromSlurmEnv) {
    const QString reason = !remoteHosts.isEmpty()
                               ? QStringLiteral("Hostfile targets remote node(s): %1.")
                                     .arg(remoteHosts.mid(0, 4).join(QStringLiteral(", ")))
                               : QStringLiteral("Multi-node Slurm allocation detected (SLURM_NNODES > 1).");
    Q_UNUSED(fromSlurmEnv);
    return QStringLiteral(
               "Local MPMD FIFO launch blocked: %1 Node-local MPMD session FIFOs cannot be opened "
               "by ranks on remote hosts. Use File -> Submit Slurm Job... (LocalSlurmBackend) or "
               "Debug -> Attach to Remote gdbserver --multi for multi-node debugging.")
        .arg(reason);
  }

  /// @brief Removes stale `psm3_shm.*` files in `shmDir` owned strictly by `currentUid`, skipping symlinks and files owned by other users.
  /// @param shmDir Shared-memory directory path (default `/dev/shm`).
  /// @param currentUid Effective user ID permitted to unlink remnants.
  /// @returns Cleanup counts, reclaimed bytes, and any unlink errors.
  static ShmCleanupResult cleanHpcFabricRemnants(const QString& shmDir = QStringLiteral("/dev/shm"),
                                                 uint currentUid = static_cast<uint>(::geteuid())) {
    ShmCleanupResult res;
    QDir dir(shmDir);
    if (!dir.exists()) {
      return res;
    }
    const QFileInfoList entries = dir.entryInfoList(
        {QStringLiteral("psm3_shm.*")}, QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks);
    for (const QFileInfo& fi : entries) {
      if (fi.isSymLink()) continue;
      if (fi.ownerId() != currentUid) {
        ++res.skippedOtherUser;
        continue;
      }
      const qint64 sz = fi.size();
      const QString fullPath = fi.absoluteFilePath();
      if (QFile::remove(fullPath)) {
        ++res.filesRemoved;
        res.bytesReclaimed += (std::max<qint64>)(0, sz);
        res.removedPaths.append(fullPath);
      } else {
        res.errors.append(QStringLiteral("Failed to remove %1").arg(fullPath));
      }
    }
    return res;
  }
};

}  // namespace gridlock::core
