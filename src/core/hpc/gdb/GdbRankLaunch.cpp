/**
 * @file GdbRankLaunch.cpp
 * @brief GDB/ROCgdb/MPI environment resolution, parallel session launch, and local/remote attach flows for GdbRankCoordinator.
 */

#include "GdbRankCoordinator.hpp"
#include "../threads/GridlockPthreadTrace.h"
#include "../threads/OsThreadTracker.hpp"
#include "../../managers/BreakpointManager.hpp"
#include "../../managers/ConfigManager.hpp"
#include "../../managers/LaunchConfigManager.hpp"
#include "../../project/ToolchainBuildRunner.hpp"
#include "../../utils/ErrorLog.hpp"
#include "../../utils/SourcePathMapper.hpp"
#include "../analysis/MpiQueueAnalyzer.hpp"
#include "../system/HpcIpcCleaner.hpp"
#include "MpiLauncherCommandBuilder.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QThread>

namespace gridlock {

namespace detail {
QString escapeGdbMiString(const QString& str);
QString buildBreakInsertCmd(const QString& file, int line, const QString& condition,
                            int ignoreCount = 0, core::BreakInsertFlags insertFlags = core::BreakInsertFlag::None);
}  // namespace detail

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

ResolvedGdbBinary resolveEffectiveGdbLaunch(const QString& explicitOverride = QString(),
                                              const QString& targetBinary = QString()) {
  const auto& cfg = core::ConfigManager::instance();
  const QString engine = cfg.debuggerEngine().trimmed().toLower();
  const QString cfgGdb = explicitOverride.trimmed().isEmpty() ? cfg.gdbPath().trimmed() : explicitOverride.trimmed();
  const bool isDefaultToken = cfgGdb.isEmpty() || cfgGdb == QStringLiteral("gdb") ||
                              cfgGdb == QStringLiteral("cuda-gdb") || cfgGdb == QStringLiteral("rocgdb");
  QString targetName = cfgGdb.isEmpty() ? QStringLiteral("gdb") : cfgGdb;
  if (explicitOverride.trimmed().isEmpty() && isDefaultToken && (engine == QStringLiteral("rocgdb") || engine == QStringLiteral("cuda-gdb"))) {
    targetName = engine;
  } else if (explicitOverride.trimmed().isEmpty() && isDefaultToken && targetName == QStringLiteral("gdb")) {
    const QString rustGdb = core::ToolchainBuildRunner::resolveTrustedRustDebuggerPath(
        cfg.workspacePath(), /*preferLldb=*/false, targetBinary);
    if (!rustGdb.isEmpty()) targetName = rustGdb;
  }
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

void applyDeterministicGdbLocale(QProcessEnvironment* env) {
  if (!env) return;
  if (env->contains(QStringLiteral("LC_ALL"))) {
    if (!env->contains(QStringLiteral("LC_CTYPE"))) {
      const QString lcAll = env->value(QStringLiteral("LC_ALL"));
      if (!lcAll.isEmpty()) env->insert(QStringLiteral("LC_CTYPE"), lcAll);
    }
    env->remove(QStringLiteral("LC_ALL"));
  }
  env->insert(QStringLiteral("LC_MESSAGES"), QStringLiteral("C"));
  env->insert(QStringLiteral("LC_NUMERIC"), QStringLiteral("C"));
}

void applyResolvedGdbEnv(QProcessEnvironment* env, const ResolvedGdbBinary& resolved) {
  if (!env) return;
  applyDeterministicGdbLocale(env);
  if (!resolved.extraLdLibraryPath.isEmpty()) {
    const QString cur = env->value(QStringLiteral("LD_LIBRARY_PATH"));
    env->insert(QStringLiteral("LD_LIBRARY_PATH"), cur.isEmpty() ? resolved.extraLdLibraryPath : (resolved.extraLdLibraryPath + QLatin1Char(':') + cur));
  }
  if (!resolved.pythonHome.isEmpty()) env->insert(QStringLiteral("PYTHONHOME"), resolved.pythonHome);
}
}  // namespace

QHash<QString, QString> GdbRankCoordinator::mergeUserLaunchEnvironment(const QString& hpcEnvRaw,
                                                                       const QString& projectEnvRaw) {
  QHash<QString, QString> merged = core::LaunchConfigManager::parseEnvironmentLines(hpcEnvRaw);
  const QHash<QString, QString> projEnv = core::LaunchConfigManager::parseEnvironmentLines(projectEnvRaw);
  for (auto it = projEnv.constBegin(); it != projEnv.constEnd(); ++it) {
    merged.insert(it.key(), it.value());
  }
  return merged;
}

QHash<QString, QString> GdbRankCoordinator::resolveEffectiveLaunchEnvironment(
    const QString& hpcEnvRaw,
    const QString& projectEnvRaw,
    bool workspaceTrusted,
    bool* outBlockedUntrusted) {
  if (outBlockedUntrusted) *outBlockedUntrusted = false;
  if (!workspaceTrusted) {
    const QHash<QString, QString> projEnv = core::LaunchConfigManager::parseEnvironmentLines(projectEnvRaw);
    if (!projEnv.isEmpty() && outBlockedUntrusted) *outBlockedUntrusted = true;
    return core::LaunchConfigManager::parseEnvironmentLines(hpcEnvRaw);
  }
  return mergeUserLaunchEnvironment(hpcEnvRaw, projectEnvRaw);
}

QString GdbRankCoordinator::resolveEffectiveMpiArgs(const QString& customMpiArgs,
                                                    bool workspaceTrusted,
                                                    bool* outBlockedUntrusted) {
  if (outBlockedUntrusted) *outBlockedUntrusted = false;
  const QString trimmed = customMpiArgs.trimmed();
  if (!workspaceTrusted && !trimmed.isEmpty()) {
    if (outBlockedUntrusted) *outBlockedUntrusted = true;
    return {};
  }
  return trimmed;
}

QStringList GdbRankCoordinator::buildGdbSetEnvironmentCommands(const QHash<QString, QString>& envMap) {
  QStringList keys = envMap.keys();
  std::sort(keys.begin(), keys.end());
  QStringList cmds;
  cmds.reserve(keys.size());
  for (const QString& rawKey : keys) {
    const QString key = rawKey.trimmed();
    const QString val = envMap.value(rawKey);
    if (key.isEmpty() || key.contains(QLatin1Char('=')) || key.contains(QLatin1Char('\n')) ||
        key.contains(QLatin1Char('\r')) || key.contains(QChar('\0')) ||
        val.contains(QLatin1Char('\n')) || val.contains(QLatin1Char('\r')) || val.contains(QChar('\0'))) {
      continue;
    }
    bool hasSpace = false;
    for (const QChar ch : key) {
      if (ch.isSpace()) {
        hasSpace = true;
        break;
      }
    }
    if (hasSpace) continue;
    cmds.append(QStringLiteral("-gdb-set environment %1=%2\n").arg(key, val));
  }
  return cmds;
}

void GdbRankCoordinator::launchParallelSession(const QString& executable, int explicitRankCount) {
  launchParallelSession(executable, explicitRankCount, core::ConfigManager::instance().mpiArgs());
}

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
    writeCmd(r, core::ConfigManager::instance().colorizeGdbOutput()
                    ? QStringLiteral("217-gdb-set style enabled on\n")
                    : QStringLiteral("217-gdb-set style enabled off\n"));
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
    QProcessEnvironment remoteEnv = QProcessEnvironment::systemEnvironment();
    applyDeterministicGdbLocale(&remoteEnv);
    rp->process->setProcessEnvironment(remoteEnv);
    connect(rp->process.get(), &QProcess::readyReadStandardOutput, this, [this, r]() { handleGdbOutput(r); });
    rp->process->start(gdbPath, buildGdbBaseArgs(core::ConfigManager::instance().loadUserGdbInit()));
    const bool started = rp->process->waitForStarted(2000);
    m_processes.push_back(std::move(rp));
    if (!started) { terminateAllSessions(); return false; }
    const uint64_t sessionGen = m_sessionGeneration;
    attachRankProcessCrashHandlers(r, sessionGen);
    writeCmd(r, "-gdb-set pagination off\n"); writeCmd(r, "-gdb-set confirm off\n");
    writeCmd(r, core::ConfigManager::instance().colorizeGdbOutput()
                    ? QStringLiteral("217-gdb-set style enabled on\n")
                    : QStringLiteral("217-gdb-set style enabled off\n"));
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
    QSet<QString> insertedRemoteLocs;
    for (const auto& bp : pendingBpsCopy) {
      if (!isRankValidForGen(r, sessionGen)) return false;
      if (bp.rankFilter < 0 || bp.rankFilter == r) {
        if (!bp.file.isEmpty() && bp.line > 0) {
          insertedRemoteLocs.insert(QStringLiteral("%1:%2").arg(QFileInfo(bp.file).absoluteFilePath()).arg(bp.line));
        }
        writeCmd(r, detail::buildBreakInsertCmd(bp.file, bp.line, bp.condition, bp.ignoreCount, (bp.temporary ? core::BreakInsertFlag::Temporary : core::BreakInsertFlag::None) | (bp.enabled ? core::BreakInsertFlag::None : core::BreakInsertFlag::Disabled)));
      }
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
        const QString absKey = QFileInfo(it.key()).absoluteFilePath();
        for (int line : *it) {
          if (!isRankValidForGen(r, sessionGen)) return false;
          const QString locKey = QStringLiteral("%1:%2").arg(absKey).arg(line);
          if (insertedRemoteLocs.contains(locKey)) continue;
          insertedRemoteLocs.insert(locKey);
          writeCmd(r, detail::buildBreakInsertCmd(it.key(), line, QString()));
        }
      }
    }
    if (!isRankValidForGen(r, sessionGen)) return false;
    emit rankStateChanged(r, m_processes[r]->state);
  }
  return true;
}

bool GdbRankCoordinator::loadCoreDump(const QString& coreFilePath,
                                      const QString& executablePath,
                                      QString* outError) {
  const QString cleanCore = coreFilePath.trimmed();
  const QFileInfo coreFi(cleanCore);
  if (cleanCore.isEmpty() || cleanCore.contains(QLatin1Char('\n')) || cleanCore.contains(QLatin1Char('\r')) ||
      cleanCore.contains(QChar('\0')) || !coreFi.exists() || !coreFi.isFile() || !coreFi.isReadable()) {
    if (outError) *outError = QStringLiteral("Core dump file does not exist or is not readable: %1").arg(cleanCore);
    return false;
  }
  terminateAllSessions();
  m_miTranscript.setMpiLauncherMode(QStringLiteral("core-dump"));
  const ResolvedGdbBinary resolved = resolveEffectiveGdbLaunch();
  if (resolved.executablePath.isEmpty()) {
    if (outError) *outError = resolved.errorReason;
    return false;
  }
  QProcessEnvironment procEnv = QProcessEnvironment::systemEnvironment();
  applyResolvedGdbEnv(&procEnv, resolved);
  const QString cleanExe = executablePath.trimmed();
  const bool hasExe = !cleanExe.isEmpty() && QFileInfo::exists(cleanExe) && QFileInfo(cleanExe).isFile() &&
                      QFileInfo(cleanExe).isReadable();
  m_currentBinaryPath = hasExe ? QFileInfo(cleanExe).absoluteFilePath() : QString();

  auto rp = std::make_unique<RankProcess>();
  rp->id = 0;
  rp->process = std::make_unique<QProcess>();
  rp->state.rankId = 0;
  rp->state.currentState = RankExecutionState::Stopped;
  rp->state.lastFiredTimestamp = QStringLiteral("core");
  rp->process->setProcessEnvironment(procEnv);
  connect(rp->process.get(), &QProcess::readyReadStandardOutput, this, [this]() { handleGdbOutput(0); });
  QStringList args = buildGdbBaseArgs(core::ConfigManager::instance().loadUserGdbInit());
  if (hasExe) args.append(m_currentBinaryPath);
  rp->process->start(resolved.executablePath, args);
  const bool started = rp->process->waitForStarted(2000);
  m_processes.push_back(std::move(rp));
  if (!started) {
    terminateAllSessions();
    if (outError) *outError = QStringLiteral("Failed to launch GDB ('%1') for core dump inspection.").arg(resolved.executablePath);
    return false;
  }
  const uint64_t sessionGen = m_sessionGeneration;
  attachRankProcessCrashHandlers(0, sessionGen);
  writeCmd(0, "-gdb-set pagination off\n");
  writeCmd(0, "-gdb-set confirm off\n");
  writeCmd(0, core::ConfigManager::instance().colorizeGdbOutput()
                  ? QStringLiteral("217-gdb-set style enabled on\n")
                  : QStringLiteral("217-gdb-set style enabled off\n"));
  writeCmd(0, QStringLiteral("-target-select core %1\n").arg(detail::escapeGdbMiString(coreFi.absoluteFilePath())));
  writeCmd(0, QStringLiteral("202-stack-list-frames 0 63\n"));
  writeCmd(0, QStringLiteral("203-thread-info\n"));
  writeCmd(0, QStringLiteral("201-stack-list-variables --all-values\n"));
  writeCmd(0, QStringLiteral("-data-list-register-values x\n"));
  if (!isRankValidForGen(0, sessionGen)) return false;
  emit rankStateChanged(0, m_processes[0]->state);
  return true;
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
  const ResolvedGdbBinary resolvedGdb = resolveEffectiveGdbLaunch(QString(), executable);
  const QString gdbPath = resolvedGdb.executablePath;
  if (gdbPath.isEmpty()) { qWarning() << "[GDB]" << resolvedGdb.errorReason; emit sessionErrorOccurred(resolvedGdb.errorReason); return; }

  const QString activeWsRootEarly = core::ConfigManager::instance().workspacePath().trimmed();
  const bool earlyTrusted = !activeWsRootEarly.isEmpty() &&
                            core::ConfigManager::instance().isWorkspaceTrusted(activeWsRootEarly);
  core::LaunchConfiguration activeLaunchCfg;
  if (!activeWsRootEarly.isEmpty()) {
    activeLaunchCfg = core::LaunchConfigManager::instance().activeConfig(activeWsRootEarly);
  }
  QString preferredMpi = ds.mpiExecutable.trimmed().isEmpty() ? QStringLiteral("mpirun") : ds.mpiExecutable.trimmed();
  if (core::LaunchConfigParallel::hasMpiSection(activeLaunchCfg.parallel.mode) &&
      !activeLaunchCfg.parallel.mpi.launcherExecutable.trimmed().isEmpty()) {
    preferredMpi = core::LaunchConfigParallel::resolveEffectiveMpiLauncher(activeLaunchCfg, earlyTrusted);
  }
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
  env.insert(QStringLiteral("PATH"), searchDirs.join(QLatin1Char(':')) + QLatin1Char(':') + env.value(QStringLiteral("PATH")));
  if (const QString resolvedLd = resolveMpiLdLibraryPath(env, mpiBin); !resolvedLd.isEmpty()) {
    env.insert(QStringLiteral("LD_LIBRARY_PATH"), resolvedLd);
  }
  applyResolvedGdbEnv(&env, resolvedGdb);
  const QString activeWsRoot = core::ConfigManager::instance().workspacePath().trimmed();
  const QString trustRoot = !activeWsRoot.isEmpty() ? activeWsRoot : workDir;
  const bool workspaceTrusted = !trustRoot.isEmpty() && core::ConfigManager::instance().isWorkspaceTrusted(trustRoot);
  bool blockedEnv = false;
  const QHash<QString, QString> userEnv = resolveEffectiveLaunchEnvironment(
      hs.envVars, QString::fromStdString(projCfg.environmentVariables), workspaceTrusted, &blockedEnv);
  if (blockedEnv) {
    glLogWarn("gdb", QStringLiteral("Blocked workspace environmentVariables in untrusted workspace"),
              QStringLiteral("root=%1").arg(trustRoot));
  }
  for (auto it = userEnv.constBegin(); it != userEnv.constEnd(); ++it) {
    env.insert(it.key(), it.value());
  }
  const QStringList userEnvMiCmds = buildGdbSetEnvironmentCommands(userEnv);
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

  bool blockedMpiArgs = false;
  const QString effectiveCustomMpiArgs = resolveEffectiveMpiArgs(customMpiArgs, workspaceTrusted, &blockedMpiArgs);
  if (blockedMpiArgs) {
    glLogWarn("gdb", QStringLiteral("Blocked workspace mpiArgs in untrusted workspace"),
              QStringLiteral("root=%1").arg(trustRoot));
  }
  QStringList userMpiTokens = pluginWrapperArgs;
  const QStringList rawMpiTokens = QProcess::splitCommand(effectiveCustomMpiArgs);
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

  const QString replayModeCfg = projCfg.mpiReplayMode.trimmed().toLower();
  const bool wantReplay =
      (replayModeCfg == QLatin1String("record") || replayModeCfg == QLatin1String("replay"));
  const QString pmpiSo = (projCfg.enablePmpiQueueSidecar || wantReplay ||
                          qEnvironmentVariableIntValue("GRIDLOCK_ENABLE_PMPI_SIDECAR") > 0)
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
    QString ptDirErr;
    m_pthreadTraceDir = core::HpcIpcCleaner::createPrivateSessionDirectory(
        QStringLiteral("gridlock_pthread"), &ptDirErr);
    if (!m_pthreadTraceDir.isEmpty()) {
      m_pthreadTraceFile = QDir(m_pthreadTraceDir).filePath(QStringLiteral("events.trace"));
    } else {
      m_pthreadTraceFile.clear();
    }
  } else {
    m_pthreadTraceFile.clear();
  }

  const uint64_t sessionGen = m_sessionGeneration;
  const auto bootstrapRankGdb = [this, sessionGen, effectiveExecArgs, workDir, pmpiSo, pthreadSo, pluginLdPreload, userEnvMiCmds](int id) {
    writeCmd(id, "-gdb-set pagination off\n"); writeCmd(id, "-gdb-set confirm off\n");
    writeCmd(id, core::ConfigManager::instance().colorizeGdbOutput()
                     ? QStringLiteral("217-gdb-set style enabled on\n")
                     : QStringLiteral("217-gdb-set style enabled off\n"));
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
    if (!m_schedulerLockingMode.isEmpty() && m_schedulerLockingMode != QLatin1String("off")) {
      writeCmd(id, QStringLiteral("-gdb-set scheduler-locking %1\n").arg(m_schedulerLockingMode));
    }
    for (const QString& envCmd : userEnvMiCmds) {
      writeCmd(id, envCmd);
    }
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

  const QString cfgFamilyKey =
      (core::LaunchConfigParallel::hasMpiSection(activeLaunchCfg.parallel.mode) &&
       !activeLaunchCfg.parallel.mpi.launcherFamily.trimmed().isEmpty() &&
       activeLaunchCfg.parallel.mpi.launcherFamily.trimmed().toLower() != QLatin1String("auto"))
          ? activeLaunchCfg.parallel.mpi.launcherFamily.trimmed().toLower()
          : ds.mpiLauncherFamily;
  const auto configuredFamily = core::mpiLauncherFamilyFromKey(cfgFamilyKey);
  const auto effectiveFamily = core::MpiLauncherCommandBuilder::resolveEffectiveFamily(configuredFamily, mpiBin);
  core::MpiLaunchOptions launchOpts;
  launchOpts.family = effectiveFamily;
  launchOpts.launcherExecutable = mpiBin;
  launchOpts.ranks = rankCount;
  launchOpts.hostfile = hs.hostsFile;
  launchOpts.mapByNode = hs.strictAffinity;
  launchOpts.oversubscribe = (effectiveFamily == core::MpiLauncherFamily::OpenMpi);
  launchOpts.rawExtraFlags = userMpiTokens.join(QLatin1Char(' '));
  QStringList mpiArgs = core::MpiLauncherCommandBuilder::buildGlobalFlags(launchOpts, effectiveFamily);

  // Guard against multi-node launches attempting to open node-local MPMD session FIFOs.
  const QString activeHostfile = core::HpcIpcCleaner::extractHostfileFromArgs(mpiArgs, hs.hostsFile);
  const auto hostAnalysis = core::HpcIpcCleaner::analyzeHostfile(activeHostfile);
  const bool multiNodeSlurm = core::HpcIpcCleaner::isMultiNodeSlurmAllocation(env);
  if (hostAnalysis.hasRemoteHosts || multiNodeSlurm) {
    const QString msg = core::HpcIpcCleaner::multiNodeFifoWarningMessage(hostAnalysis.remoteHosts, multiNodeSlurm);
    qWarning() << "[MPI]" << msg;
    emit sessionErrorOccurred(msg);
    return;
  }

  // Sweep orphaned FIFO directories from dead GridLock PIDs before creating a private 0700 session directory.
  (void)core::HpcIpcCleaner::sweepDefaultStaleSessionDirectories();
  QString fifoDirErr;
  m_fifoTempDir = core::HpcIpcCleaner::createPrivateSessionDirectory(QStringLiteral("gridlock_mi"), &fifoDirErr);
  if (m_fifoTempDir.isEmpty()) {
    emit sessionErrorOccurred(QStringLiteral("Failed to create private 0700 GDB/MI FIFO directory: %1").arg(fifoDirErr));
    stopAll();
    return;
  }
  const QString perRankFlag = core::MpiLauncherCommandBuilder::rankCountFlag(effectiveFamily);
  for (int i = 0; i < rankCount; ++i) {
    const QString inFifo = QStringLiteral("%1/r%2.in").arg(m_fifoTempDir).arg(i), outFifo = QStringLiteral("%1/r%2.out").arg(m_fifoTempDir).arg(i);
    QString fifoErr;
    const int inFd = core::HpcIpcCleaner::createAndOpenPrivateFifo(inFifo, &fifoErr);
    const int outFd = (inFd >= 0) ? core::HpcIpcCleaner::createAndOpenPrivateFifo(outFifo, &fifoErr) : -1;
    if (inFd < 0 || outFd < 0) {
      if (inFd >= 0) ::close(inFd);
      if (outFd >= 0) ::close(outFd);
      emit sessionErrorOccurred(QStringLiteral("Failed to create/open private GDB/MI FIFO pipes: %1").arg(fifoErr));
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
  }
  // Launch all ranks in one SPMD invocation and route each rank to its per-rank FIFO/PID files via
  // standard MPI rank env vars (avoids Open MPI 5.0.7 PRRTE SIGSEGV on MPMD ':' app contexts and
  // keeps argv O(1) at high rank counts).
  mpiArgs << perRankFlag << QString::number(rankCount) << QStringLiteral("/bin/sh") << QStringLiteral("-c")
          << QStringLiteral(
                 "dir=\"$1\"; shift; "
                 "r=${OMPI_COMM_WORLD_RANK:-${PMIX_RANK:-${PMI_RANK:-${SLURM_PROCID:-${MV2_COMM_WORLD_RANK:-0}}}}}; "
                 "echo $$ >\"$dir/r$r.pid\"; exec \"$@\" <\"$dir/r$r.in\" >\"$dir/r$r.out\" 2>&1")
          << QStringLiteral("sh") << m_fifoTempDir << gdbPath << buildGdbBaseArgs(ds.loadUserGdbInit);
  if (!splitExecArgs.isEmpty()) mpiArgs << QStringLiteral("--args") << executable << splitExecArgs; else mpiArgs << executable;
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

}  // namespace gridlock
