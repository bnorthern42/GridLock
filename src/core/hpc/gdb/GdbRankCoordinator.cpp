/**
 * @file GdbRankCoordinator.cpp
 * @brief Multi-rank GDB/MI3 process lifecycle, attach, FIFO/QProcess transport, and session teardown.
 */

#include "GdbRankCoordinator.hpp"
#include "../threads/GridlockPthreadTrace.h"
#include "../threads/OsThreadTracker.hpp"
#include "../../managers/BreakpointManager.hpp"
#include "../../utils/ErrorLog.hpp"
#include "../../utils/SourcePathMapper.hpp"
#include "../analysis/MpiQueueAnalyzer.hpp"
#include "MpiLauncherCommandBuilder.hpp"
#include "../system/HpcIpcCleaner.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QThread>

#include "../../managers/ConfigManager.hpp"

namespace gridlock {

namespace detail {
QString escapeGdbMiString(const QString& str);
QString buildBreakInsertCmd(const QString& file, int line, const QString& condition,
                            int ignoreCount = 0, core::BreakInsertFlags insertFlags = core::BreakInsertFlag::None);
}  // namespace detail

GdbRankCoordinator::GdbRankCoordinator(QObject* parent) : IBackendCoordinator(parent) {
  (void)core::HpcIpcCleaner::sweepStaleFifoDirectories();
}
GdbRankCoordinator::~GdbRankCoordinator() { m_inDestructor = true; m_shuttingDown = true; QSignalBlocker b(this); stopAll(true); }

QStringList GdbRankCoordinator::buildGdbBaseArgs(bool loadUserGdbInit) {
  QStringList args = {QStringLiteral("--quiet")};
  if (!loadUserGdbInit) {
    args << QStringLiteral("--nx");
  }
  args << QStringLiteral("-iex") << QStringLiteral("set debuginfod enabled off")
       << QStringLiteral("--interpreter=mi3");
  return args;
}

void GdbRankCoordinator::launchParallelSession(const QString& executable, int explicitRankCount) {
  launchParallelSession(executable, explicitRankCount, core::ConfigManager::instance().mpiArgs());
}

namespace {
const QStringList& defaultDebuggerSearchDirs() {
  static const QStringList kDirs = {QStringLiteral("/opt/rocm/bin"), QStringLiteral("/usr/local/cuda/bin"),
                                    QStringLiteral("/usr/lib64/openmpi/bin"), QStringLiteral("/usr/lib/openmpi/bin"),
                                    QStringLiteral("/usr/lib64/mpich/bin"), QStringLiteral("/usr/lib/mpich/bin"),
                                    QStringLiteral("/usr/local/bin"), QStringLiteral("/usr/bin")};
  return kDirs;
}

QString resolveCachedToolPath(const QString& rawName, const QStringList& fallbackDirs) {
  const QString name = rawName.trimmed();
  if (name.isEmpty()) return {};
  if (name.contains(QLatin1Char('/'))) {
    const QFileInfo fi(name);
    return (fi.exists() && fi.isFile() && fi.isExecutable()) ? fi.absoluteFilePath() : QString();
  }
  static QHash<QString, QString> s_cache;
  const QString key = name + QLatin1Char('|') + qEnvironmentVariable("PATH");
  if (const QString hit = s_cache.value(key); !hit.isEmpty() && QFileInfo(hit).isExecutable()) return hit;
  QString found = QStandardPaths::findExecutable(name);
  if (found.isEmpty() && !fallbackDirs.isEmpty()) found = QStandardPaths::findExecutable(name, fallbackDirs);
  if (!found.isEmpty()) s_cache.insert(key, found);
  return found;
}

struct ResolvedGdbBinary { QString executablePath, extraLdLibraryPath, pythonHome, errorReason; };

bool probeRocgdbVersion(const QString& binPath, const QString& extraLdLib, const QString& pyHome) {
  QProcess proc;
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  if (!extraLdLib.isEmpty()) {
    const QString curLd = env.value(QStringLiteral("LD_LIBRARY_PATH"));
    env.insert(QStringLiteral("LD_LIBRARY_PATH"), curLd.isEmpty() ? extraLdLib : (extraLdLib + QLatin1Char(':') + curLd));
  }
  if (!pyHome.isEmpty()) env.insert(QStringLiteral("PYTHONHOME"), pyHome);
  proc.setProcessEnvironment(env);
  proc.start(binPath, {QStringLiteral("--version")});
  if (!proc.waitForFinished(1500) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) return false;
  const QString out = QString::fromUtf8(proc.readAllStandardOutput()) + QString::fromUtf8(proc.readAllStandardError());
  return out.contains(QStringLiteral("GNU gdb")) && !out.contains(QStringLiteral("No working ROCgdb")) &&
         !out.contains(QStringLiteral("Python initialization failed"));
}

QStringList collectCandidatePythonPrefixes() {
  QStringList prefixes = {QStringLiteral("/usr"), QStringLiteral("/usr/local")};
  const QString home = QDir::homePath();
  auto appendSubdirs = [&](const QString& root, const QStringList& filters = {}) {
    QDir d(root);
    if (!d.exists()) return;
    const auto entries = filters.isEmpty() ? d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)
                                           : d.entryInfoList(filters, QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& fi : entries) prefixes.append(fi.absoluteFilePath());
  };
  appendSubdirs(home + QStringLiteral("/.local/share/uv/python"));
  appendSubdirs(home + QStringLiteral("/.conda/envs"));
  appendSubdirs(home + QStringLiteral("/.conda/pkgs"), {QStringLiteral("python-3.*")});
  for (const QString& dist : {QStringLiteral("/miniforge3"), QStringLiteral("/miniconda3"), QStringLiteral("/anaconda3")})
    if (QDir(home + dist).exists()) { prefixes.append(home + dist); appendSubdirs(home + dist + QStringLiteral("/envs")); }
  appendSubdirs(home + QStringLiteral("/.pyenv/versions"));
  if (QDir visitDir(QStringLiteral("/usr/local/visit")); visitDir.exists()) {
    for (const QFileInfo& ver : visitDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
      for (const QFileInfo& arch : QDir(ver.absoluteFilePath()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
        prefixes.append(arch.absoluteFilePath());
  }
  prefixes.removeDuplicates();
  return prefixes;
}

ResolvedGdbBinary resolveEffectiveGdbLaunch(const QString& explicitOverride = QString()) {
  const auto& cfg = core::ConfigManager::instance();
  const QString engine = cfg.debuggerEngine().trimmed().toLower();
  const QString cfgGdb = explicitOverride.trimmed().isEmpty() ? cfg.gdbPath().trimmed() : explicitOverride.trimmed();
  const bool isDefaultToken = cfgGdb.isEmpty() || cfgGdb == QStringLiteral("gdb") ||
                              cfgGdb == QStringLiteral("cuda-gdb") || cfgGdb == QStringLiteral("rocgdb");
  QString targetName = cfgGdb.isEmpty() ? QStringLiteral("gdb") : cfgGdb;
  if (explicitOverride.trimmed().isEmpty() && isDefaultToken && (engine == QStringLiteral("rocgdb") || engine == QStringLiteral("cuda-gdb")))
    targetName = engine;
  const QString rawBin = resolveCachedToolPath(targetName, isDefaultToken ? defaultDebuggerSearchDirs() : QStringList{});
  if (rawBin.isEmpty()) return {QString(), QString(), QString(), QStringLiteral("Debugger executable ('%1') was not found in PATH.").arg(targetName)};
  const QFileInfo rawInfo(rawBin);
  const QString canonicalBin = rawInfo.canonicalFilePath().isEmpty() ? rawBin : rawInfo.canonicalFilePath();
  if (!QFileInfo(canonicalBin).fileName().startsWith(QStringLiteral("rocgdb"))) return {rawBin, QString(), QString(), QString()};

  static QHash<QString, ResolvedGdbBinary> s_rocgdbCache;
  const QString cacheKey = canonicalBin + QLatin1Char('|') + qEnvironmentVariable("LD_LIBRARY_PATH") + QLatin1Char('|') + qEnvironmentVariable("PYTHONHOME");
  if (s_rocgdbCache.contains(cacheKey)) return s_rocgdbCache.value(cacheKey);

  const QString binDir = QFileInfo(canonicalBin).absolutePath();
  QStringList rocmLibList = {QStringLiteral("/usr/lib64"), QStringLiteral("/lib64")};
  for (const QString& p : {QFileInfo(binDir + QStringLiteral("/../lib")).canonicalFilePath(), QStringLiteral("/opt/rocm/lib"), QStringLiteral("/opt/rocm/lib64")})
    if (!p.isEmpty() && QDir(p).exists() && !rocmLibList.contains(p)) rocmLibList.append(p);
  const QString baseRocmLd = rocmLibList.join(QLatin1Char(':'));

  if (QFileInfo(canonicalBin).fileName() == QStringLiteral("rocgdb")) {
    QFileInfoList pyVariants = QDir(binDir).entryInfoList({QStringLiteral("rocgdb-py_3.*")}, QDir::Files | QDir::Executable);
    std::sort(pyVariants.begin(), pyVariants.end(), [](const QFileInfo& a, const QFileInfo& b) {
      return a.fileName().section(QLatin1Char('.'), -1).toInt() > b.fileName().section(QLatin1Char('.'), -1).toInt();
    });
    for (const QFileInfo& cand : pyVariants) if (probeRocgdbVersion(cand.absoluteFilePath(), baseRocmLd, QString())) {
      const ResolvedGdbBinary ok{cand.absoluteFilePath(), baseRocmLd, QString(), QString()};
      s_rocgdbCache.insert(cacheKey, ok); return ok;
    }
    if (!pyVariants.isEmpty()) {
      const QStringList prefixes = collectCandidatePythonPrefixes();
      for (const QFileInfo& cand : pyVariants) {
        const QString pyVer = cand.fileName().mid(QStringLiteral("rocgdb-py_").size());
        for (const QString& pref : prefixes) {
          if (!QDir(pref + QStringLiteral("/lib/python") + pyVer + QStringLiteral("/encodings")).exists()) continue;
          for (const QString& libSub : {QStringLiteral("/lib"), QStringLiteral("/lib64")}) {
            const QString libDir = pref + libSub;
            if (!QDir(libDir).entryList({QStringLiteral("libpython") + pyVer + QStringLiteral(".so*")}, QDir::Files).isEmpty()) {
              const QString fullLd = baseRocmLd + QLatin1Char(':') + libDir;
              if (probeRocgdbVersion(cand.absoluteFilePath(), fullLd, pref)) {
                const ResolvedGdbBinary ok{cand.absoluteFilePath(), fullLd, pref, QString()};
                s_rocgdbCache.insert(cacheKey, ok); return ok;
              }
            }
          }
        }
      }
    }
  }
  if (probeRocgdbVersion(canonicalBin, baseRocmLd, QString())) {
    const ResolvedGdbBinary ok{canonicalBin, baseRocmLd, QString(), QString()};
    s_rocgdbCache.insert(cacheKey, ok); return ok;
  }
  const ResolvedGdbBinary fail{QString(), QString(), QString(), QStringLiteral("ROCgdb ('%1') could not initialize a compatible Python 3 runtime.").arg(canonicalBin)};
  s_rocgdbCache.insert(cacheKey, fail);
  return fail;
}

void applyResolvedGdbEnv(QProcessEnvironment* env, const ResolvedGdbBinary& resolved) {
  if (!env) return;
  if (!resolved.extraLdLibraryPath.isEmpty()) {
    const QString cur = env->value(QStringLiteral("LD_LIBRARY_PATH"));
    env->insert(QStringLiteral("LD_LIBRARY_PATH"), cur.isEmpty() ? resolved.extraLdLibraryPath : (resolved.extraLdLibraryPath + QLatin1Char(':') + cur));
  }
  if (!resolved.pythonHome.isEmpty()) env->insert(QStringLiteral("PYTHONHOME"), resolved.pythonHome);
}
}  // namespace

bool GdbRankCoordinator::validateLaunchEnvironment(int ranks, QString* outError) const {
  const QStringList& searchDirs = defaultDebuggerSearchDirs();
  const ResolvedGdbBinary resolved = resolveEffectiveGdbLaunch();
  if (resolved.executablePath.isEmpty()) { if (outError) *outError = resolved.errorReason; return false; }
  const QString prefMpi = core::ConfigManager::instance().debuggerSettings().mpiExecutable.trimmed();
  if (!prefMpi.isEmpty() && prefMpi != QStringLiteral("mpirun") && prefMpi != QStringLiteral("mpiexec") && resolveCachedToolPath(prefMpi, searchDirs).isEmpty()) {
    if (outError) *outError = QStringLiteral("Configured MPI launcher ('%1') was not found.").arg(prefMpi);
    return false;
  }
  if (ranks > 1 && resolveCachedToolPath(prefMpi, searchDirs).isEmpty() && resolveCachedToolPath(QStringLiteral("mpirun"), searchDirs).isEmpty() &&
      resolveCachedToolPath(QStringLiteral("mpiexec"), searchDirs).isEmpty()) {
    if (outError) *outError = QStringLiteral("Multi-rank MPI launch (-np %1) requires mpirun or mpiexec in PATH.").arg(ranks);
    return false;
  }
  return true;
}

bool GdbRankCoordinator::attachToProcess(qint64 pid) { return attachToPids({pid}); }

bool GdbRankCoordinator::attachToProcesses(const QList<ProcessEntry>& targets) {
  if (targets.isEmpty()) return false;
  QList<ProcessEntry> ordered = targets;
  std::sort(ordered.begin(), ordered.end(), compareProcessEntriesForAttach);
  QList<qint64> pids;
  for (const ProcessEntry& e : ordered) pids.append(static_cast<qint64>(e.pid));
  return attachToPids(pids);
}

bool GdbRankCoordinator::attachToPids(const QList<qint64>& pids) {
  if (pids.isEmpty()) return false;
  for (qint64 pid : pids) if (pid <= 0 || !QFileInfo::exists(QStringLiteral("/proc/%1/status").arg(pid))) return false;
  terminateAllSessions();
  m_miTranscript.setMpiLauncherMode(QStringLiteral("attach-pid"));
  const ResolvedGdbBinary resolved = resolveEffectiveGdbLaunch();
  if (resolved.executablePath.isEmpty()) return false;
  QProcessEnvironment procEnv = QProcessEnvironment::systemEnvironment();
  applyResolvedGdbEnv(&procEnv, resolved);
  m_currentBinaryPath = QFileInfo(QStringLiteral("/proc/%1/exe").arg(pids.first())).symLinkTarget();
  for (int r = 0; r < pids.size(); ++r) {
    const qint64 pid = pids[r];
    auto rp = std::make_unique<RankProcess>();
    rp->id = r; rp->process = std::make_unique<QProcess>(); rp->inferiorPid = static_cast<pid_t>(pid);
    rp->pendingAttach = true; rp->isAttached = true; rp->state.rankId = r; rp->state.currentState = RankExecutionState::Launching; rp->state.lastFiredTimestamp = "synced";
    rp->process->setProcessEnvironment(procEnv); m_rankPids[r] = pid;
    connect(rp->process.get(), &QProcess::readyReadStandardOutput, this, [this, r]() { handleGdbOutput(r); });
    QStringList args = buildGdbBaseArgs(core::ConfigManager::instance().loadUserGdbInit());
    if (!m_currentBinaryPath.isEmpty() && QFileInfo::exists(m_currentBinaryPath)) args.append(m_currentBinaryPath);
    rp->process->start(resolved.executablePath, args);
    const bool started = rp->process->waitForStarted(2000);
    m_processes.push_back(std::move(rp));
    if (!started) { terminateAllSessions(); return false; }
    const uint64_t sessionGen = m_sessionGeneration;
    attachRankProcessCrashHandlers(r, sessionGen);
    writeCmd(r, "-gdb-set pagination off\n"); writeCmd(r, "-gdb-set confirm off\n");
    writeCmd(r, QStringLiteral("-target-attach %1\n").arg(pid)); writeCmd(r, "-list-thread-groups\n");
    if (!isRankValidForGen(r, sessionGen)) return false;
    emit rankStateChanged(r, m_processes[r]->state);
  }
  return true;
}

bool GdbRankCoordinator::attachToRemoteTargets(const QList<RemoteTargetSpec>& targets) {
  if (targets.isEmpty()) return false;
  for (const RemoteTargetSpec& t : targets) if (t.endpoint.trimmed().isEmpty()) return false;
  terminateAllSessions();
  m_miTranscript.setMpiLauncherMode(QStringLiteral("remote-gdbserver"));
  m_currentBinaryPath = targets.first().localSymbolBinary.trimmed();
  for (int r = 0; r < targets.size(); ++r) {
    const RemoteTargetSpec& t = targets[r];
    QString gdbPath = t.gdbBinary.trimmed().isEmpty() ? core::ConfigManager::instance().gdbPath().trimmed() : t.gdbBinary.trimmed();
    if (!QFileInfo::exists(gdbPath)) gdbPath = QStandardPaths::findExecutable(gdbPath);
    if (gdbPath.isEmpty()) gdbPath = QStandardPaths::findExecutable(QStringLiteral("gdb-multiarch"));
    if (gdbPath.isEmpty()) gdbPath = QStandardPaths::findExecutable(QStringLiteral("gdb"));
    if (gdbPath.isEmpty()) { terminateAllSessions(); return false; }
    auto rp = std::make_unique<RankProcess>();
    rp->id = r; rp->process = std::make_unique<QProcess>(); rp->pendingAttach = true; rp->isAttached = true; rp->isRemoteAttach = true;
    rp->state.rankId = r; rp->state.currentState = RankExecutionState::Launching; rp->state.lastFiredTimestamp = QStringLiteral("synced");
    connect(rp->process.get(), &QProcess::readyReadStandardOutput, this, [this, r]() { handleGdbOutput(r); });
    rp->process->start(gdbPath, buildGdbBaseArgs(core::ConfigManager::instance().loadUserGdbInit()));
    const bool started = rp->process->waitForStarted(2000);
    m_processes.push_back(std::move(rp));
    if (!started) { terminateAllSessions(); return false; }
    const uint64_t sessionGen = m_sessionGeneration;
    attachRankProcessCrashHandlers(r, sessionGen);
    writeCmd(r, "-gdb-set pagination off\n"); writeCmd(r, "-gdb-set confirm off\n");
    for (const auto& [fromPrefix, toPrefix] : t.pathSubstitutions) {
      if (!fromPrefix.trimmed().isEmpty() && !toPrefix.trimmed().isEmpty()) {
        writeCmd(r, QStringLiteral("-gdb-set substitute-path %1 %2\n")
                        .arg(detail::escapeGdbMiString(fromPrefix.trimmed()),
                             detail::escapeGdbMiString(toPrefix.trimmed())));
      }
    }
    if (const QString symBin = t.localSymbolBinary.trimmed(); !symBin.isEmpty())
      writeCmd(r, QStringLiteral("-file-exec-and-symbols %1\n").arg(detail::escapeGdbMiString(symBin)));
    const QString cleanEndpoint = t.endpoint.trimmed();
    if (cleanEndpoint.isEmpty() || cleanEndpoint.contains(QLatin1Char('\n')) ||
        cleanEndpoint.contains(QLatin1Char('\r')) || cleanEndpoint.contains(QChar('\0'))) {
      continue;
    }
    const QString targetSelectCmd = QStringLiteral("-target-select %1 %2\n")
                                        .arg(t.extendedRemote ? QStringLiteral("extended-remote") : QStringLiteral("remote"),
                                             cleanEndpoint);
    if (!isRankValidForGen(r, sessionGen)) return false;
    m_processes[r]->remoteTargetSelectCmd = targetSelectCmd;
    writeCmd(r, targetSelectCmd);
    const auto pendingBpsCopy = m_pendingBreakpoints;
    for (const auto& bp : pendingBpsCopy) {
      if (!isRankValidForGen(r, sessionGen)) return false;
      if (bp.rankFilter < 0 || bp.rankFilter == r)
        writeCmd(r, detail::buildBreakInsertCmd(bp.file, bp.line, bp.condition, bp.ignoreCount, (bp.temporary ? core::BreakInsertFlag::Temporary : core::BreakInsertFlag::None) | (bp.enabled ? core::BreakInsertFlag::None : core::BreakInsertFlag::Disabled)));
    }
    for (auto aIt = m_pendingAddressBreakpoints.constBegin(); aIt != m_pendingAddressBreakpoints.constEnd(); ++aIt) {
      if (!isRankValidForGen(r, sessionGen)) return false;
      if (aIt.value() < 0 || aIt.value() == r) {
        writeCmd(r, QStringLiteral("-break-insert *0x%1\n").arg(aIt.key(), 0, 16));
      }
    }
    if (!m_currentBinaryPath.isEmpty()) {
      const auto cachedBps = core::ConfigManager::instance().breakpoints(m_currentBinaryPath);
      for (auto it = cachedBps.constBegin(); it != cachedBps.constEnd(); ++it) {
        for (int line : *it) { if (!isRankValidForGen(r, sessionGen)) return false; writeCmd(r, detail::buildBreakInsertCmd(it.key(), line, QString())); }
      }
    }
    if (!isRankValidForGen(r, sessionGen)) return false;
    emit rankStateChanged(r, m_processes[r]->state);
  }
  return true;
}

void GdbRankCoordinator::queueOrWriteCmd(int rankId, const QString& cmd) {
  if (rankId < 0 || rankId >= static_cast<int>(m_processes.size()) || !m_processes[rankId]) return;
  auto& rp = m_processes[rankId];
  if (rp->state.isExited()) return;
  if (rp->state.isRunning()) {
    rp->pendingAfterStopCmds.append(cmd);
    if (!rp->autoContinueAfterPending) {
      rp->autoContinueAfterPending = true; ++rp->pendingInterruptSignals;
      if (rp->inferiorPid > 0) ::kill(rp->inferiorPid, SIGINT); else writeCmd(rankId, "-exec-interrupt\n");
    }
    return;
  }
  writeCmd(rankId, cmd);
}

void GdbRankCoordinator::writeCmd(int rankId, const QString& cmd) {
  if (rankId < 0 || rankId >= static_cast<int>(m_processes.size()) || !m_processes[rankId]) return;
  auto& rp = m_processes[rankId];
  const QString trimmedCmd = cmd.trimmed();
  if ((rp->crashed || rp->state.isExited()) &&
      !trimmedCmd.startsWith(QLatin1String("-gdb-exit")) &&
      !trimmedCmd.startsWith(QLatin1String("-target-detach"))) {
    return;
  }
  static const QRegularExpression kInspectMiRe(QStringLiteral("^\\d*-(?:stack|thread|var|data)-"));
  const bool isSiblingFinalizeProbe = (trimmedCmd == QLatin1String("202-stack-list-frames 0 47"));
  if (!rp->state.isStopped() && !isSiblingFinalizeProbe &&
      kInspectMiRe.match(trimmedCmd).hasMatch()) {
    return;
  }
  if (rp->fifoInFd >= 0) {
    const QByteArray bytes = cmd.toUtf8();
    const char* ptr = bytes.constData();
    size_t remaining = static_cast<size_t>(bytes.size());
    bool brokenPipe = false;
    while (remaining > 0u) {
      const ssize_t n = ::write(rp->fifoInFd, ptr, remaining);
      if (n > 0) { ptr += n; remaining -= static_cast<size_t>(n); continue; }
      if (n < 0 && errno == EINTR) continue;
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        struct pollfd pfd{rp->fifoInFd, POLLOUT, 0};
        if (::poll(&pfd, 1, 200) > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) == 0) continue;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) brokenPipe = true;
      } else if (n < 0 && (errno == EPIPE || errno == EBADF)) {
        brokenPipe = true;
      }
      break;
    }
    if (brokenPipe && !m_shuttingDown) {
      onRankProcessCrashed(rankId, QStringLiteral("GDB process terminated unexpectedly (broken FIFO pipe)"));
      return;
    }
    if (remaining == 0u && !bytes.isEmpty()) {
      m_miTranscript.record(rankId, true, trimmedCmd);
      emit commandSentToGdb(rankId, trimmedCmd);
    }
    return;
  }
  if (rp->process) {
    if (rp->process->state() == QProcess::Starting) rp->process->waitForStarted(1000);
    if (rp->process->state() == QProcess::Running && rp->process->isOpen() && rp->process->isWritable()) {
      rp->process->write(cmd.toUtf8());
      m_miTranscript.record(rankId, true, trimmedCmd);
      emit commandSentToGdb(rankId, trimmedCmd);
    } else if (!m_shuttingDown && rp->process->state() == QProcess::NotRunning &&
               !trimmedCmd.startsWith(QLatin1String("-gdb-exit")) &&
               !trimmedCmd.startsWith(QLatin1String("-target-detach"))) {
      onRankProcessCrashed(rankId, QStringLiteral("GDB process terminated unexpectedly"));
    }
  } else {
    m_miTranscript.record(rankId, true, trimmedCmd);
    emit commandSentToGdb(rankId, trimmedCmd);
  }
}

void GdbRankCoordinator::stopAll(bool silentShutdown) {
  if (!m_processes.empty() || m_mpirunProcess) {
    glLogInfo("mpi", QStringLiteral("Stopping active MPI/GDB debug session"),
              QStringLiteral("ranks=%1 silent=%2")
                  .arg(static_cast<int>(m_processes.size()))
                  .arg(silentShutdown));
  }
  const bool prevShuttingDown = m_shuttingDown;
  m_shuttingDown = true;
  if (m_workerWatchdog) m_workerWatchdog->stop();
  if (m_siblingFinalizeProbeTimer) m_siblingFinalizeProbeTimer->stop();
  const bool deferQtSenders = !m_inDestructor && QCoreApplication::instance() != nullptr;
  auto retireSender = [this, deferQtSenders](QObject* obj) {
    if (!obj) return;
    obj->disconnect();
    if (deferQtSenders) { obj->setParent(this); obj->deleteLater(); }
    else delete obj;
  };
  QVector<pid_t> spawnedPids;
  if (m_mpirunProcess) m_mpirunProcess->disconnect();
  const bool killRemoteStub = property("gl_terminate_remote_gdbserver").toBool();
  if (killRemoteStub) setProperty("gl_terminate_remote_gdbserver", false);
  for (const auto& rp : m_processes) {
    if (!rp) continue;
    const bool wasFifo = (rp->fifoInFd >= 0 || rp->fifoOutFd >= 0), wasAttached = rp->isAttached || rp->pendingAttach;
    if (rp->fifoNotifier) { rp->fifoNotifier->setEnabled(false); auto* nf = rp->fifoNotifier; rp->fifoNotifier = nullptr; retireSender(nf); }
    if (rp->process) rp->process->disconnect();
    if (!wasAttached && rp->inferiorPid > 0) { spawnedPids.append(rp->inferiorPid); ::kill(rp->inferiorPid, SIGINT); }
    if (rp->fifoInFd >= 0) { [[maybe_unused]] const ssize_t n = ::write(rp->fifoInFd, "-gdb-exit\n", 10); ::close(rp->fifoInFd); rp->fifoInFd = -1; }
    if (rp->fifoOutFd >= 0) { ::close(rp->fifoOutFd); rp->fifoOutFd = -1; }
    if (wasFifo && !wasAttached && rp->inferiorPid > 0) ::kill(rp->inferiorPid, SIGTERM);
    if (rp->process) {
      if (rp->process->state() == QProcess::Starting) rp->process->waitForStarted(250);
      if (rp->process->state() == QProcess::Running && rp->process->isOpen() && rp->process->isWritable()) {
        if (killRemoteStub && rp->isRemoteAttach) {
          rp->process->write("-interpreter-exec console \"monitor exit\"\n-gdb-exit\n");
        } else {
          rp->process->write(wasAttached ? "-target-detach\n-gdb-exit\n" : "-gdb-exit\n");
        }
      }
      if (rp->process->state() != QProcess::NotRunning && !rp->process->waitForFinished(250)) {
        rp->process->terminate();
        if (!rp->process->waitForFinished(250)) { rp->process->kill(); rp->process->waitForFinished(250); }
      }
      retireSender(rp->process.release());
    }
    rp->inferiorPid = 0;
  }
  const bool hadActiveSession = !m_processes.empty() || !m_rankFrames.isEmpty() || !m_rankThreads.isEmpty();
  if (!m_pmpiShmPrefix.isEmpty()) {
    core::MpiQueueAnalyzer::cleanupSharedMemorySession(m_pmpiShmPrefix);
    m_pmpiShmPrefix.clear();
  }
  ++m_sessionGeneration;
  m_processes.clear(); m_rankPids.clear(); m_varNameMap.clear(); m_varNameRevMap.clear();
  m_reverseRecordingRanks.clear();
  m_rankFrames.clear(); m_rankThreads.clear(); m_activeThreadIds.clear(); m_pendingFrameSelect.clear();
  m_rankArch.clear(); m_activeLaneIds.clear(); m_pendingPluginMemReads.clear(); m_pendingPluginMemWrites.clear(); m_pendingPluginEvals.clear(); m_pendingPluginTypeVars.clear();
  m_evalTokenExprs.clear();
  m_pendingConsoleCmdCount.clear(); m_consoleReplyBuffer.clear(); m_watchpointIds.clear(); m_pendingWatchpoints.clear();
  m_pendingWatchCreateTokenToName.clear(); m_symbolicBreakpointIds.clear();
  m_pendingInfoHandle.clear(); m_infoHandleBuffer.clear();
  m_pendingCompletePrefix.clear(); m_completeBuffer.clear();
  m_pendingCheckpointCreate.clear(); m_checkpointCreateBuffer.clear(); m_pendingCheckpointNote.clear();
  m_pendingInfoCheckpoints.clear(); m_infoCheckpointsBuffer.clear(); m_rankCheckpoints.clear();
  m_varChildQueries.clear(); m_tokenToVarCreateQuery.clear(); m_tokenToVarListQuery.clear();
  m_rankLanguage.clear(); m_regexCreatedBreakpoints.clear(); m_rankTemporaryBkptIds.clear();
  m_pendingCatchpointInstalls.clear();
  for (auto& tc : m_trackedCatchpoints) { tc.rankGdbIds.clear(); tc.spec.gdbId = -tc.handleId; }
  if (m_mpirunProcess) {
    if (m_mpirunProcess->state() == QProcess::Starting) m_mpirunProcess->waitForStarted(250);
    if (m_mpirunProcess->state() != QProcess::NotRunning && !m_mpirunProcess->waitForFinished(250)) {
      m_mpirunProcess->terminate();
      if (!m_mpirunProcess->waitForFinished(250)) { m_mpirunProcess->kill(); m_mpirunProcess->waitForFinished(250); }
    }
    retireSender(m_mpirunProcess.release());
  }
  for (pid_t pid : spawnedPids) if (pid > 0 && ::kill(pid, 0) == 0) ::kill(pid, SIGKILL);
  if (!m_fifoTempDir.isEmpty()) { QDir(m_fifoTempDir).removeRecursively(); m_fifoTempDir.clear(); }
  m_currentBinaryPath.clear();
  if (!silentShutdown) {
    m_shuttingDown = prevShuttingDown;
    if (hadActiveSession) { emit stackTraceUpdated(0, {}); emit threadsUpdated(0, {}); }
  }
}

QString GdbRankCoordinator::resolveMpiLdLibraryPath(const QProcessEnvironment& env, const QString& mpiBinPath, const QStringList& systemOpenMpiLibCandidates) {
  const QString existingLd = env.value(QStringLiteral("LD_LIBRARY_PATH"));
  for (const char* varName : {"MPI_ROOT", "I_MPI_ROOT", "MPICH_DIR", "OPENMPI_DIR", "CRAY_MPICH_DIR"})
    if (!env.value(QLatin1String(varName)).trimmed().isEmpty()) return existingLd;
  const QString lowerLd = existingLd.toLower();
  if (lowerLd.contains(QLatin1String("mpi")) || lowerLd.contains(QLatin1String("spack"))) return existingLd;
  const QString lowerBin = mpiBinPath.trimmed().toLower();
  if (lowerBin.isEmpty()) return existingLd;
  const bool isSystemOpenMpi = lowerBin.startsWith(QLatin1String("/usr/lib64/openmpi/")) ||
      lowerBin.startsWith(QLatin1String("/usr/lib/openmpi/")) ||
      lowerBin == QLatin1String("/usr/bin/mpirun") || lowerBin == QLatin1String("/usr/bin/mpiexec");
  if (!isSystemOpenMpi) return existingLd;
  QStringList parts = existingLd.split(QLatin1Char(':'), Qt::SkipEmptyParts);
  for (const QString& cand : systemOpenMpiLibCandidates) {
    if (const QString t = cand.trimmed(); !t.isEmpty() && QDir(t).exists() && !parts.contains(t)) parts.append(t);
  }
  return parts.join(QLatin1Char(':'));
}

void GdbRankCoordinator::launchParallelSession(const QString& executable, int explicitRankCount, const QString& customMpiArgs) {
  terminateAllSessions();
  if (executable.trimmed().isEmpty()) return;
  const auto ds = core::ConfigManager::instance().debuggerSettings();
  const auto hs = core::ConfigManager::instance().hpcSettings();
  const int rankCount = (std::max)(1, (explicitRankCount > 0) ? explicitRankCount : ds.defaultRanks);
  m_currentBinaryPath = executable;

  const QStringList& searchDirs = defaultDebuggerSearchDirs();
  const ResolvedGdbBinary resolvedGdb = resolveEffectiveGdbLaunch();
  const QString gdbPath = resolvedGdb.executablePath;
  if (gdbPath.isEmpty()) { qWarning() << "[GDB]" << resolvedGdb.errorReason; emit sessionErrorOccurred(resolvedGdb.errorReason); return; }

  const QString preferredMpi = ds.mpiExecutable.trimmed().isEmpty() ? QStringLiteral("mpirun") : ds.mpiExecutable.trimmed();
  QString mpiBin = resolveCachedToolPath(preferredMpi, searchDirs);
  if (mpiBin.isEmpty()) mpiBin = resolveCachedToolPath(QStringLiteral("mpirun"), searchDirs);
  if (mpiBin.isEmpty()) mpiBin = resolveCachedToolPath(QStringLiteral("mpiexec"), searchDirs);

  const auto projCfg = core::ConfigManager::instance().loadProjectSettings();
  QString execArgs = targetArguments().trimmed();
  if (execArgs.isEmpty()) execArgs = !projCfg.targetArguments.isEmpty() ? projCfg.targetArguments.trimmed() : QString::fromStdString(projCfg.programArguments).trimmed();
  QString workDir = workingDirectory().trimmed();
  if (workDir.isEmpty()) workDir = QString::fromStdString(projCfg.workingDirectory).trimmed();
  if (workDir.isEmpty()) workDir = core::ConfigManager::instance().workspacePath().trimmed();
  if (workDir.isEmpty()) workDir = QFileInfo(executable).absolutePath();
  const QStringList splitExecArgs = execArgs.isEmpty() ? QStringList{} : QProcess::splitCommand(execArgs);

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
#ifdef Q_OS_LINUX
  if (::geteuid() == 0) {
    if (!env.contains(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT"))) {
      env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT"), QStringLiteral("1"));
    }
    if (!env.contains(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT_CONFIRM"))) {
      env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT_CONFIRM"), QStringLiteral("1"));
    }
  }
#endif
  env.insert(QStringLiteral("PATH"), searchDirs.join(QLatin1Char(':')) + QLatin1Char(':') + env.value(QStringLiteral("PATH")));
  if (const QString resolvedLd = resolveMpiLdLibraryPath(env, mpiBin); !resolvedLd.isEmpty()) {
    env.insert(QStringLiteral("LD_LIBRARY_PATH"), resolvedLd);
  }
  applyResolvedGdbEnv(&env, resolvedGdb);
  for (const QString& pair : hs.envVars.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
    if (const int eq = pair.indexOf(QLatin1Char('=')); eq > 0) env.insert(pair.left(eq).trimmed(), pair.mid(eq + 1).trimmed());
  core::applyCaliperEnv(env, core::ConfigManager::instance().caliperConfig());

  QStringList pluginWrapperArgs;
  QStringList pluginTargetArgs;
  if (m_launchHookCallback) {
    const uint32_t launchFlags = (!mpiBin.isEmpty() && rankCount > 1) ? 1u : 0u;
    m_launchHookCallback(executable, workDir, static_cast<int32_t>(rankCount), launchFlags, env,
                         pluginWrapperArgs, pluginTargetArgs);
  }
  const QString effectiveExecArgs = pluginTargetArgs.isEmpty()
      ? execArgs
      : (execArgs.isEmpty() ? pluginTargetArgs.join(QLatin1Char(' '))
                            : (execArgs + QLatin1Char(' ') + pluginTargetArgs.join(QLatin1Char(' '))));
  const QString pluginLdPreload = env.value(QStringLiteral("LD_PRELOAD")).trimmed();

  QStringList userMpiTokens = pluginWrapperArgs;
  const QStringList rawMpiTokens = QProcess::splitCommand(customMpiArgs);
  for (int ti = 0; ti < rawMpiTokens.size(); ++ti) {
    const QString& tok = rawMpiTokens[ti];
    if ((tok == QStringLiteral("-np") || tok == QStringLiteral("-n")) && ti + 1 < rawMpiTokens.size()) { ++ti; continue; }
    if (tok == QStringLiteral("-x") && ti + 1 < rawMpiTokens.size() && rawMpiTokens[ti + 1].contains(QLatin1Char('='))) {
      const QString kv = rawMpiTokens[++ti]; const int eq = kv.indexOf(QLatin1Char('='));
      if (eq > 0) env.insert(kv.left(eq).trimmed(), kv.mid(eq + 1).trimmed());
      continue;
    }
    userMpiTokens << tok;
  }
  if (env.value(QStringLiteral("OMP_NUM_THREADS")).trimmed().isEmpty() && !customMpiArgs.contains(QStringLiteral("OMP_NUM_THREADS")))
    env.insert(QStringLiteral("OMP_NUM_THREADS"), QString::number((std::max)(1, QThread::idealThreadCount() / (std::max)(1, rankCount))));
  if (env.value(QStringLiteral("OMP_WAIT_POLICY")).trimmed().isEmpty() && !customMpiArgs.contains(QStringLiteral("OMP_WAIT_POLICY")))
    env.insert(QStringLiteral("OMP_WAIT_POLICY"), QStringLiteral("PASSIVE"));

  const QString ompDisp = QStringLiteral("OMP_NUM_THREADS=%1 OMP_WAIT_POLICY=%2 ").arg(env.value(QStringLiteral("OMP_NUM_THREADS")), env.value(QStringLiteral("OMP_WAIT_POLICY")));
  const QString mpiDisp = mpiBin.isEmpty() ? QString() : (QFileInfo(mpiBin).fileName() + (customMpiArgs.trimmed().isEmpty() ? QString() : QStringLiteral(" ") + customMpiArgs.trimmed()) + QStringLiteral(" -np %1 ").arg(rankCount));
  m_lastLaunchCommandSummary = QStringLiteral("[CWD: %1] %2%3%4%5").arg(workDir, ompDisp, mpiDisp, executable, execArgs.isEmpty() ? QString() : QStringLiteral(" ") + execArgs);

  const QString pmpiSo = (projCfg.enablePmpiQueueSidecar || qEnvironmentVariableIntValue("GRIDLOCK_ENABLE_PMPI_SIDECAR") > 0)
                             ? core::MpiQueueAnalyzer::resolvePmpiLibraryPath()
                             : QString();
  if (!pmpiSo.isEmpty()) {
    core::MpiQueueAnalyzer::sweepStaleSharedMemorySegments();
    static std::atomic<uint32_t> s_pmpiSeq{1u};
    m_pmpiShmPrefix = QStringLiteral("/gridlock_pmpi_%1_%2_%3").arg(::getuid()).arg(QCoreApplication::applicationPid()).arg(s_pmpiSeq.fetch_add(1u));
  }
  const QString pthreadSo = (projCfg.enablePthreadTracing || qEnvironmentVariableIntValue("GRIDLOCK_ENABLE_PTHREAD_TRACE") > 0)
                                ? core::hpc::threads::OsThreadTracker::resolvePthreadLibraryPath()
                                : QString();
  if (!pthreadSo.isEmpty()) {
    static std::atomic<uint32_t> s_ptSeq{1u};
    m_pthreadTraceFile = QDir::temp().filePath(
        QStringLiteral("gridlock_pthread_%1_%2_%3.trace")
            .arg(::getuid())
            .arg(QCoreApplication::applicationPid())
            .arg(s_ptSeq.fetch_add(1u)));
    QFile::remove(m_pthreadTraceFile);
  } else {
    m_pthreadTraceFile.clear();
  }

  const uint64_t sessionGen = m_sessionGeneration;
  const auto bootstrapRankGdb = [this, sessionGen, effectiveExecArgs, workDir, pmpiSo, pthreadSo, pluginLdPreload](int id) {
    writeCmd(id, "-gdb-set pagination off\n"); writeCmd(id, "-gdb-set confirm off\n");
    writeCmd(id, "-gdb-set non-stop off\n"); writeCmd(id, "-gdb-set breakpoint pending on\n");
    for (const char* sig : {"SIGPIPE", "SIGUSR1", "SIGUSR2", "SIG32", "SIG33", "SIG34"})
      writeCmd(id, QString("-interpreter-exec console \"handle %1 nostop noprint pass\"\n").arg(sig));
    const auto sigDisps = m_signalDispositions;
    for (auto it = sigDisps.constBegin(); it != sigDisps.constEnd(); ++it)
      writeCmd(id, QStringLiteral("-interpreter-exec console \"handle %1 %2 %3 %4\"\n")
                       .arg(it.value().signal, it.value().stop ? QStringLiteral("stop") : QStringLiteral("nostop"),
                            it.value().print ? QStringLiteral("print") : QStringLiteral("noprint"),
                            it.value().pass ? QStringLiteral("pass") : QStringLiteral("nopass")));
    writeCmd(id, "-gdb-set max-value-size unlimited\n");
    const auto caliCfg = core::ConfigManager::instance().caliperConfig();
    if (caliCfg.preset != core::CaliperPreset::Off) {
      const QString caliVal = core::buildCaliConfigValue(caliCfg);
      if (!caliVal.isEmpty()) {
        writeCmd(id, QStringLiteral("-gdb-set environment CALI_CONFIG %1\n").arg(caliVal));
      }
      if (caliCfg.preset == core::CaliperPreset::OpenMpReport) {
        writeCmd(id, QStringLiteral("-gdb-set environment CALI_USE_OMPT 1\n"));
      }
    }
    QStringList preloads;
    if (!pluginLdPreload.isEmpty()) preloads << pluginLdPreload;
    if (const QString memTrackSo = qEnvironmentVariable("GRIDLOCK_MEMTRACK_SO"); !memTrackSo.isEmpty() && QFileInfo::exists(memTrackSo))
      preloads << memTrackSo;
    if (!pmpiSo.isEmpty()) {
      preloads << pmpiSo;
      writeCmd(id, QStringLiteral("-gdb-set environment GRIDLOCK_PMPI_SHM_PREFIX %1\n").arg(m_pmpiShmPrefix));
      writeCmd(id, QStringLiteral("-gdb-set environment GRIDLOCK_PMPI_RANK %1\n").arg(id));
      writeCmd(id, QStringLiteral("-gdb-set environment GRIDLOCK_PMPI_HOST_PID %1\n").arg(QCoreApplication::applicationPid()));
      writeCmd(id, QStringLiteral("-gdb-set environment GRIDLOCK_PMPI_HOST_MANAGED 1\n"));
      const auto replayPs = core::ConfigManager::instance().loadProjectSettings();
      const QString replayModeStr = replayPs.mpiReplayMode.trimmed().toLower();
      if (replayModeStr == QLatin1String("record") || replayModeStr == QLatin1String("replay")) {
        const QString wsRoot = core::ConfigManager::instance().workspacePath().trimmed();
        const QString replayDir = QDir(wsRoot.isEmpty() ? QDir::currentPath() : wsRoot)
                                      .filePath(QStringLiteral(".gridlock"));
        writeCmd(id, QStringLiteral("-gdb-set environment GRIDLOCK_MPI_REPLAY_MODE %1\n").arg(replayModeStr));
        writeCmd(id, QStringLiteral("-gdb-set environment GRIDLOCK_MPI_REPLAY_DIR %1\n").arg(replayDir));
      }
    }
    if (!pthreadSo.isEmpty() && !m_pthreadTraceFile.isEmpty()) {
      preloads << pthreadSo;
      writeCmd(id, QStringLiteral("-gdb-set environment %1 %2\n")
                       .arg(QStringLiteral(GRIDLOCK_PTHREAD_TRACE_FILE_ENV), m_pthreadTraceFile));
      writeCmd(id, QStringLiteral("-gdb-set environment %1 %2\n")
                       .arg(QStringLiteral(GRIDLOCK_PTHREAD_RANK_ENV))
                       .arg(id));
    }
    if (!preloads.isEmpty())
      writeCmd(id, QStringLiteral("-gdb-set environment LD_PRELOAD %1\n").arg(preloads.join(QLatin1Char(':'))));
    if (!workDir.isEmpty() && QFileInfo(workDir).isDir()) {
      QString escWd = workDir; escWd.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
      writeCmd(id, QStringLiteral("-environment-cd \"%1\"\n").arg(escWd));
    }
    for (const QString& subCmd : core::utils::SourcePathMapper::buildGdbSubstitutePathCommands(
             core::ConfigManager::instance().sourceSubstitutions())) {
      writeCmd(id, subCmd);
    }
    if (!effectiveExecArgs.isEmpty() && !effectiveExecArgs.contains(QLatin1Char('\n')) &&
        !effectiveExecArgs.contains(QLatin1Char('\r')) && !effectiveExecArgs.contains(QChar('\0'))) {
      writeCmd(id, QStringLiteral("-exec-arguments %1\n").arg(effectiveExecArgs));
    }
    const auto pendingBps = m_pendingBreakpoints;
    if (!pendingBps.empty()) {
      for (const auto& bp : pendingBps) {
        if (!isRankValidForGen(id, sessionGen)) return;
        if (bp.rankFilter >= 0 && bp.rankFilter != id) continue;
        const core::BreakInsertFlags bpFlags = (bp.temporary ? core::BreakInsertFlag::Temporary : core::BreakInsertFlag::None) | (bp.enabled ? core::BreakInsertFlag::None : core::BreakInsertFlag::Disabled) | (bp.pending ? core::BreakInsertFlag::Pending : core::BreakInsertFlag::None);
        if (!bp.symbol.trimmed().isEmpty()) {
          const QString cmd = core::BreakpointManager::formatSymbolicBreakInsertMi(bp.symbol, bp.condition, bp.ignoreCount, bpFlags);
          if (!cmd.isEmpty()) writeCmd(id, cmd);
        } else { writeCmd(id, detail::buildBreakInsertCmd(bp.file, bp.line, bp.condition, bp.ignoreCount, bpFlags)); }
      }
    } else if (!m_breakpointsCleared) {
      const auto persisted = core::ConfigManager::instance().breakpoints(m_currentBinaryPath);
      for (auto it = persisted.constBegin(); it != persisted.constEnd(); ++it) for (int ln : *it) writeCmd(id, detail::buildBreakInsertCmd(it.key(), ln, QString()));
      for (const auto& bc : core::ConfigManager::instance().breakpointConfigs(m_currentBinaryPath)) {
        if (bc.symbol.trimmed().isEmpty() || (bc.rankFilter >= 0 && bc.rankFilter != id)) continue;
        const core::BreakInsertFlags bcFlags = (bc.enabled ? core::BreakInsertFlag::None : core::BreakInsertFlag::Disabled) | (bc.pending ? core::BreakInsertFlag::Pending : core::BreakInsertFlag::None);
        if (const QString cmd = core::BreakpointManager::formatSymbolicBreakInsertMi(bc.symbol, bc.condition, bc.ignoreCount, bcFlags); !cmd.isEmpty()) writeCmd(id, cmd);
      }
    }
    for (auto aIt = m_pendingAddressBreakpoints.constBegin(); aIt != m_pendingAddressBreakpoints.constEnd(); ++aIt) {
      if (!isRankValidForGen(id, sessionGen)) return;
      if (aIt.value() < 0 || aIt.value() == id) {
        writeCmd(id, QStringLiteral("-break-insert *0x%1\n").arg(aIt.key(), 0, 16));
      }
    }
    const QStringList pendingRegex = m_pendingRegexBreakpoints;
    for (const QString& rx : pendingRegex) {
      if (!isRankValidForGen(id, sessionGen)) return;
      const QString pat = rx.trimmed();
      if (pat.isEmpty() || pat.contains(QLatin1Char('\n')) || pat.contains(QLatin1Char('\r')) || pat.contains(QChar('\0'))) continue;
      QString esc = pat; esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
      writeCmd(id, QStringLiteral("-interpreter-exec console \"rbreak %1\"\n").arg(esc));
    }
    const auto trackedCatches = m_trackedCatchpoints;
    for (const auto& tc : trackedCatches) {
      if (!tc.spec.enabled) continue;
      if (!isRankValidForGen(id, sessionGen) || m_processes[id]->crashed || m_processes[id]->state.isExited()) return;
      const QString cmd = buildSanitizedCatchpointCommand(tc.spec);
      if (cmd.isEmpty()) continue;
      const int tok = m_nextCatchpointMiToken++;
      m_pendingCatchpointInstalls[id].append(PendingCatchpointInstall{tok, tc.handleId, false, false});
      writeCmd(id, QStringLiteral("%1%2").arg(tok).arg(cmd));
    }
    if (!isRankValidForGen(id, sessionGen) || m_processes[id]->crashed || m_processes[id]->state.isExited()) return;
    writeCmd(id, "-exec-run\n");
    if (!isRankValidForGen(id, sessionGen) || m_processes[id]->crashed || m_processes[id]->state.isExited()) return;
    m_processes[id]->state.currentState = RankExecutionState::Running; m_processes[id]->state.executionTimer.start();
  };

  if (mpiBin.isEmpty()) {
    m_miTranscript.setMpiLauncherMode(QStringLiteral("single-rank"));
    auto rp = std::make_unique<RankProcess>();
    rp->id = 0; rp->process = std::make_unique<QProcess>(); rp->state.rankId = 0;
    rp->state.currentState = RankExecutionState::Launching; rp->state.lastFiredTimestamp = "synced"; rp->process->setProcessEnvironment(env);
    connect(rp->process.get(), &QProcess::readyReadStandardOutput, this, [this]() { handleGdbOutput(0); });
    if (!workDir.isEmpty() && QFileInfo(workDir).isDir()) rp->process->setWorkingDirectory(workDir);
    QStringList gdbArgs = buildGdbBaseArgs(ds.loadUserGdbInit);
    if (!splitExecArgs.isEmpty()) gdbArgs << QStringLiteral("--args") << executable << splitExecArgs; else gdbArgs << executable;
    rp->process->start(gdbPath, gdbArgs); m_processes.push_back(std::move(rp));
    attachRankProcessCrashHandlers(0, sessionGen);
    bootstrapRankGdb(0); if (isRankValidForGen(0, sessionGen)) emit rankStateChanged(0, m_processes[0]->state); return;
  }

  const auto configuredFamily = core::mpiLauncherFamilyFromKey(ds.mpiLauncherFamily);
  const auto effectiveFamily = core::MpiLauncherCommandBuilder::resolveEffectiveFamily(configuredFamily, mpiBin);
  core::MpiLaunchOptions launchOpts;
  launchOpts.family = effectiveFamily;
  launchOpts.launcherExecutable = mpiBin;
  launchOpts.ranks = rankCount;
  launchOpts.hostfile = hs.hostsFile;
  launchOpts.mapByNode = hs.strictAffinity;
  launchOpts.oversubscribe = (effectiveFamily == core::MpiLauncherFamily::OpenMpi &&
                              mpiBin.contains(QStringLiteral("openmpi"), Qt::CaseInsensitive));
  launchOpts.rawExtraFlags = userMpiTokens.join(QLatin1Char(' '));
  QStringList mpiArgs = core::MpiLauncherCommandBuilder::buildGlobalFlags(launchOpts, effectiveFamily);

  // Guard against multi-node launches attempting to open node-local /tmp/gridlock_mi_* FIFOs.
  const QString activeHostfile = core::HpcIpcCleaner::extractHostfileFromArgs(mpiArgs, hs.hostsFile);
  const auto hostAnalysis = core::HpcIpcCleaner::analyzeHostfile(activeHostfile);
  const bool multiNodeSlurm = core::HpcIpcCleaner::isMultiNodeSlurmAllocation(env);
  if (hostAnalysis.hasRemoteHosts || multiNodeSlurm) {
    const QString msg = core::HpcIpcCleaner::multiNodeFifoWarningMessage(hostAnalysis.remoteHosts, multiNodeSlurm);
    qWarning() << "[MPI]" << msg;
    emit sessionErrorOccurred(msg);
    return;
  }

  // Sweep orphaned FIFO directories from dead GridLock PIDs before creating a new session directory.
  (void)core::HpcIpcCleaner::sweepStaleFifoDirectories();
  static std::atomic<int> s_sessionSeq{1};
  m_fifoTempDir = QStringLiteral("/tmp/gridlock_mi_%1_%2").arg(QCoreApplication::applicationPid()).arg(s_sessionSeq.fetch_add(1));
  QDir().mkpath(m_fifoTempDir);
  const QString perRankFlag = core::MpiLauncherCommandBuilder::rankCountFlag(effectiveFamily);
  for (int i = 0; i < rankCount; ++i) {
    const QString inFifo = QStringLiteral("%1/r%2.in").arg(m_fifoTempDir).arg(i), outFifo = QStringLiteral("%1/r%2.out").arg(m_fifoTempDir).arg(i);
    if ((::mkfifo(inFifo.toUtf8().constData(), 0600) != 0 && errno != EEXIST) ||
        (::mkfifo(outFifo.toUtf8().constData(), 0600) != 0 && errno != EEXIST)) {
      emit sessionErrorOccurred(QStringLiteral("Failed to create GDB/MI FIFO pipes in %1: %2")
                                    .arg(m_fifoTempDir, QString::fromLocal8Bit(std::strerror(errno))));
      stopAll();
      return;
    }
    const int inFd = ::open(inFifo.toUtf8().constData(), O_RDWR | O_NONBLOCK), outFd = ::open(outFifo.toUtf8().constData(), O_RDWR | O_NONBLOCK);
    if (inFd < 0 || outFd < 0) {
      if (inFd >= 0) ::close(inFd);
      if (outFd >= 0) ::close(outFd);
      emit sessionErrorOccurred(QStringLiteral("Failed to open GDB/MI FIFO pipes in %1: %2")
                                    .arg(m_fifoTempDir, QString::fromLocal8Bit(std::strerror(errno))));
      stopAll();
      return;
    }
    auto rp = std::make_unique<RankProcess>();
    rp->id = i; rp->fifoInFd = inFd; rp->fifoOutFd = outFd;
    rp->state.rankId = i; rp->state.currentState = RankExecutionState::Launching; rp->state.lastFiredTimestamp = "synced";
    if (outFd >= 0) {
      rp->fifoNotifier = new QSocketNotifier(outFd, QSocketNotifier::Read, this);
      connect(rp->fifoNotifier, &QSocketNotifier::activated, this, [this, id = i]() { handleGdbOutput(id); });
    }
    m_processes.push_back(std::move(rp));
    const QString pidFile = QStringLiteral("%1/r%2.pid").arg(m_fifoTempDir).arg(i);
    if (i > 0) mpiArgs << QStringLiteral(":");
    mpiArgs << perRankFlag << QStringLiteral("1") << QStringLiteral("/bin/sh") << QStringLiteral("-c")
            << QStringLiteral("in=\"$1\"; out=\"$2\"; pf=\"$3\"; shift 3; echo $$ >\"$pf\"; exec \"$@\" <\"$in\" >\"$out\" 2>&1")
            << QStringLiteral("sh") << inFifo << outFifo << pidFile << gdbPath << buildGdbBaseArgs(ds.loadUserGdbInit);
    if (!splitExecArgs.isEmpty()) mpiArgs << QStringLiteral("--args") << executable << splitExecArgs; else mpiArgs << executable;
  }
  m_mpirunProcess = std::make_unique<QProcess>();
  m_miTranscript.setMpiLauncherMode(QStringLiteral("mpi:%1 (ranks=%2)").arg(QFileInfo(mpiBin).fileName()).arg(rankCount));
  if (!workDir.isEmpty() && QFileInfo(workDir).isDir()) m_mpirunProcess->setWorkingDirectory(workDir);
  m_mpirunProcess->setProcessEnvironment(env);
  connect(m_mpirunProcess.get(), &QProcess::readyReadStandardOutput, this, [this]() { emit targetOutputReceived("stdout", QString::fromUtf8(m_mpirunProcess->readAllStandardOutput())); });
  connect(m_mpirunProcess.get(), &QProcess::readyReadStandardError, this, [this]() { emit targetOutputReceived("stderr", QString::fromUtf8(m_mpirunProcess->readAllStandardError())); });
  const uint64_t mpiGen = m_sessionGeneration;
  connect(m_mpirunProcess.get(), &QProcess::errorOccurred, this, [this, mpiGen](QProcess::ProcessError err) {
    if (m_shuttingDown || m_sessionGeneration != mpiGen) return;
    if (err == QProcess::Crashed || err == QProcess::WriteError || err == QProcess::ReadError) {
      for (int i = 0; i < static_cast<int>(m_processes.size()); ++i) {
        if (isRankActiveForCoordination(i)) {
          onRankProcessCrashed(i, QStringLiteral("MPI launcher/GDB process terminated unexpectedly"));
        }
      }
    }
  });
  connect(m_mpirunProcess.get(), qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, mpiGen](int exitCode, QProcess::ExitStatus exitStatus) {
            if (m_shuttingDown || m_sessionGeneration != mpiGen) return;
            if (exitStatus == QProcess::CrashExit || exitCode != 0) {
              const QString reason = (exitStatus == QProcess::CrashExit)
                                         ? QStringLiteral("MPI launcher/GDB process terminated unexpectedly (crashed)")
                                         : QStringLiteral("MPI launcher/GDB process terminated unexpectedly (exit %1)").arg(exitCode);
              for (int i = 0; i < static_cast<int>(m_processes.size()); ++i) {
                if (isRankActiveForCoordination(i)) onRankProcessCrashed(i, reason);
              }
            }
          });
  m_mpirunProcess->start(mpiBin, mpiArgs);
  glLogInfo("mpi", QStringLiteral("Started MPI/GDB debug session"),
            QStringLiteral("launcher=%1 ranks=%2 bin=%3")
                .arg(QFileInfo(mpiBin).fileName())
                .arg(rankCount)
                .arg(executable));
  if (!m_workerWatchdog) {
    m_workerWatchdog = new QTimer(this);
    m_workerWatchdog->setInterval(80);
    connect(m_workerWatchdog, &QTimer::timeout, this, &GdbRankCoordinator::pollFifoWorkerHealth);
  }
  m_workerWatchdog->start();
  for (int i = 0; i < rankCount; ++i) { bootstrapRankGdb(i); if (isRankValidForGen(i, sessionGen)) emit rankStateChanged(i, m_processes[i]->state); }
}

void GdbRankCoordinator::attachRankProcessCrashHandlers(int rankId, uint64_t sessionGen) {
  if (!isRankValidForGen(rankId, sessionGen) || !m_processes[rankId]->process) return;
  QProcess* proc = m_processes[rankId]->process.get();
  connect(proc, &QProcess::errorOccurred, this, [this, rankId, sessionGen](QProcess::ProcessError err) {
    if (!isRankValidForGen(rankId, sessionGen)) return;
    if (err == QProcess::Crashed || err == QProcess::WriteError || err == QProcess::ReadError) {
      onRankProcessCrashed(rankId, QStringLiteral("GDB process terminated unexpectedly (QProcess error %1)").arg(static_cast<int>(err)));
    }
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, rankId, sessionGen](int exitCode, QProcess::ExitStatus exitStatus) {
            if (!isRankValidForGen(rankId, sessionGen)) return;
            const auto& rp = m_processes[rankId];
            if (exitStatus == QProcess::CrashExit || (!rp->state.isExited() && !rp->crashed)) {
              const QString reason = (exitStatus == QProcess::CrashExit)
                                         ? QStringLiteral("GDB process terminated unexpectedly (signal/crash)")
                                         : QStringLiteral("GDB process terminated unexpectedly (exit %1)").arg(exitCode);
              onRankProcessCrashed(rankId, reason);
            }
          });
}

void GdbRankCoordinator::handleGdbOutput(int rankId) {
  if (m_shuttingDown || rankId < 0 || rankId >= static_cast<int>(m_processes.size()) || !m_processes[rankId]) return;
  auto& rp = m_processes[rankId];
  if (rp->fifoOutFd >= 0) {
    QByteArray acc; char buf[8192];
    while (!m_shuttingDown) { const ssize_t n = ::read(rp->fifoOutFd, buf, sizeof(buf)); if (n <= 0) break; acc.append(buf, static_cast<qsizetype>(n)); }
    if (!m_shuttingDown && !acc.isEmpty()) processGdbOutput(rankId, QString::fromUtf8(acc));
    return;
  }
  if (!m_shuttingDown && rp->process) processGdbOutput(rankId, QString::fromUtf8(rp->process->readAllStandardOutput()));
}

}  // namespace gridlock
