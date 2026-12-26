/**
 * @file LocalSlurmBackend.cpp
 * @brief Implementation of real Slurm submission, queue polling, node discovery, SSH port forwarding, and scancel cleanup.
 */

#include "LocalSlurmBackend.hpp"
#include "SlurmScriptBuilder.hpp"

#include "../../managers/ConfigManager.hpp"

#include <memory>

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTcpServer>
#include <QVector>
#include <algorithm>

namespace gridlock::core {

LocalSlurmBackend::LocalSlurmBackend(QObject* parent)
    : HpcBackend(parent),
      m_pollTimer(new QTimer(this)),
      m_ownedRunner(std::make_unique<process::TrustedProcessRunner>()),
      m_runner(m_ownedRunner.get()) {
  m_pollTimer->setInterval(m_pollInterval);
  connect(m_pollTimer, &QTimer::timeout, this, &LocalSlurmBackend::pollActiveJobState);
}

void LocalSlurmBackend::setProcessRunner(process::IProcessRunner* runner) {
  m_runner = runner ? runner : m_ownedRunner.get();
}

LocalSlurmBackend::~LocalSlurmBackend() {
  m_shuttingDown = true;
  const QSignalBlocker selfBlocker(this);
  if (m_pollTimer) {
    m_pollTimer->stop();
    m_pollTimer->disconnect(this);
  }
  for (const auto& h : m_activeHandles) {
    if (h) h->cancel();
  }
  m_activeHandles.clear();
  stopSshTunnel();
  if (m_activeJobId > 0) {
    const int activeId = m_activeJobId;
    m_activeJobId = -1;
    const auto sl = ConfigManager::instance().slurmSettings();
    QString sibDir = m_activeSiblingBinDir;
    if (sibDir.isEmpty() && sl.sbatchPath.contains(QLatin1Char('/'))) {
      sibDir = QFileInfo(sl.sbatchPath.trimmed()).absolutePath();
    }
    const QString scancelExe = resolveSlurmExecutable(QStringLiteral("scancel"), QStringLiteral("scancel"), sibDir);
    if (!scancelExe.isEmpty() && !QProcess::startDetached(scancelExe, {QString::number(activeId)})) {
      qWarning() << "[Slurm] Destructor failed to start detached scancel for job" << activeId;
    }
  }
  m_ownedRunner.reset();
}

void LocalSlurmBackend::setPollInterval(std::chrono::milliseconds interval) {
  m_pollInterval = (std::max)(std::chrono::milliseconds(10), interval);
  if (m_pollTimer) m_pollTimer->setInterval(m_pollInterval);
}

void LocalSlurmBackend::setBasePort(int basePort) {
  m_basePort = std::clamp(basePort, 1024, 65000);
  m_basePortOverridden = true;
}

int LocalSlurmBackend::basePort() const {
  if (m_basePortOverridden) return m_basePort;
  return std::clamp(ConfigManager::instance().hpcSettings().baseGdbserverPort, 1024, 65000);
}

void LocalSlurmBackend::setStagingDirectory(const QString& dirPath) {
  m_stagingDirOverride = dirPath.trimmed();
}

QString LocalSlurmBackend::resolveSlurmExecutable(const QString& configuredPath,
                                                  const QString& defaultName,
                                                  const QString& siblingDirHint) {
  const QString cand = configuredPath.trimmed().isEmpty() ? defaultName : configuredPath.trimmed();
  if (cand.contains(QLatin1Char('/'))) {
    const QFileInfo fi(cand);
    return (fi.exists() && fi.isFile() && fi.isExecutable()) ? fi.absoluteFilePath() : QString();
  }
  if (!siblingDirHint.trimmed().isEmpty()) {
    const QFileInfo sib(QDir(siblingDirHint).filePath(cand));
    if (sib.exists() && sib.isFile() && sib.isExecutable()) return sib.absoluteFilePath();
  }
  return QStandardPaths::findExecutable(cand);
}

int LocalSlurmBackend::inferTotalRanksFromScript(const QString& scriptText,
                                                 int fallbackNodes,
                                                 int fallbackTasksPerNode) {
  return SlurmScriptBuilder::inferTotalRanksFromScript(scriptText, fallbackNodes, fallbackTasksPerNode);
}

QStringList LocalSlurmBackend::buildComputeRankEndpoints(const QStringList& hostnames,
                                                         int totalRanks,
                                                         int basePort) {
  return SlurmScriptBuilder::buildComputeRankEndpoints(hostnames, totalRanks, basePort);
}

int LocalSlurmBackend::pruneOldStagingDirectories(const QString& stagingRoot, int keepNewest) {
  const QDir root(stagingRoot);
  if (stagingRoot.trimmed().isEmpty() || !root.exists()) return 0;
  const int keep = (std::max)(0, keepNewest);
  int removed = 0;

  // 1. Prune stale per-job subdirectories beyond the newest `keep` entries.
  const QFileInfoList dirs = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
  for (int i = keep; i < dirs.size(); ++i) {
    if (QDir(dirs[i].absoluteFilePath()).removeRecursively()) ++removed;
  }

  // 2. Prune stale flat staged scripts/markers (`gridlock_job_*.sbatch`, `gridlock_nodelist_*.txt`).
  const QFileInfoList scripts = root.entryInfoList(
      {QStringLiteral("gridlock_job_*.sbatch"), QStringLiteral("gridlock_nodelist_*.txt")},
      QDir::Files, QDir::Time);
  for (int i = keep; i < scripts.size(); ++i) {
    if (QFile::remove(scripts[i].absoluteFilePath())) ++removed;
  }
  return removed;
}

QVector<int> LocalSlurmBackend::allocateEphemeralLocalPorts(int count) {
  if (count <= 0 || count > 4096) return {};
  std::vector<std::unique_ptr<QTcpServer>> probes;
  probes.reserve(static_cast<size_t>(count));
  QVector<int> ports;
  ports.reserve(count);
  for (int i = 0; i < count; ++i) {
    auto srv = std::make_unique<QTcpServer>();
    if (!srv->listen(QHostAddress::LocalHost, 0)) {
      return {};
    }
    const int port = static_cast<int>(srv->serverPort());
    if (port <= 0) return {};
    ports.append(port);
    probes.push_back(std::move(srv));
  }
  return ports;
}

QString LocalSlurmBackend::resolveSharedStagingDirectory(const QString& workingDir,
                                                         const QString& targetBinary) const {
  if (!m_stagingDirOverride.isEmpty()) {
    QDir().mkpath(m_stagingDirOverride);
    return m_stagingDirOverride;
  }
  QStringList bases;
  if (!workingDir.trimmed().isEmpty()) bases << workingDir.trimmed();
  if (const QString ws = ConfigManager::instance().workspacePath().trimmed(); !ws.isEmpty()) bases << ws;
  if (!targetBinary.trimmed().isEmpty()) bases << QFileInfo(targetBinary).absolutePath();
  if (const QString testCfg = qEnvironmentVariable("GRIDLOCK_TEST_CONFIG_DIR").trimmed(); !testCfg.isEmpty()) bases << testCfg;
  bases << QDir::currentPath();

  for (const QString& base : bases) {
    if (base.isEmpty()) continue;
    const QString dirPath = QDir(base).filePath(QStringLiteral(".gridlock/slurm_staging"));
    if (QDir().mkpath(dirPath)) return dirPath;
  }
  const QString fallback = QDir(QDir::homePath()).filePath(QStringLiteral(".gridlock/slurm_staging"));
  QDir().mkpath(fallback);
  return fallback;
}

QString LocalSlurmBackend::buildStagedBatchScript(const QString& rawScript,
                                                  const QString& wrapperPath,
                                                  const QString& targetBinary,
                                                  const QString& targetArgs,
                                                  const QString& stagingDir) const {
  return SlurmScriptBuilder::buildStagedBatchScript(
      rawScript, ConfigManager::instance().slurmSettings(),
      wrapperPath, targetBinary, targetArgs, stagingDir, basePort());
}

void LocalSlurmBackend::fetchPackages() {
  const auto sl = ConfigManager::instance().slurmSettings();
  const QString configuredRoot = sl.spackRoot.trimmed();
  QString spackBin;
  if (!configuredRoot.isEmpty()) {
    const QFileInfo rootInfo(configuredRoot);
    if (rootInfo.isFile()) {
      spackBin = rootInfo.absoluteFilePath();
    } else {
      const QFileInfo cand(QDir(configuredRoot).filePath(QStringLiteral("bin/spack")));
      if (cand.exists() || configuredRoot != QStringLiteral("/opt/spack")) {
        spackBin = cand.absoluteFilePath();
      }
    }
  }
  if (spackBin.isEmpty()) spackBin = QStandardPaths::findExecutable(QStringLiteral("spack"));
  if (spackBin.isEmpty()) spackBin = QStringLiteral("spack");

  process::ProcessRequest req;
  req.program = spackBin;
  req.args = {QStringLiteral("find")};
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 15000;

  const QPointer<LocalSlurmBackend> self(this);
  auto handle = m_runner->runAsync(req, [self, spackBin, configuredRoot](process::ProcessResult res) {
    if (!self || self->m_shuttingDown) return;
    HpcResult r;
    if (!res.started || res.timedOut) {
      r.success = false;
      r.errorOutput = res.timedOut
                          ? QStringLiteral("spack find timed out after 15 seconds.")
                          : QStringLiteral("Failed to start spack ('%1', root '%2'): %3")
                                .arg(spackBin, configuredRoot, res.errorString);
      emit self->statusMessage(r.errorOutput, true);
      emit self->packagesReady(r);
      return;
    }
    r.output = QString::fromUtf8(res.stdoutBytes);
    r.errorOutput = QString::fromUtf8(res.stderrBytes);
    r.success = res.succeeded();
    if (!r.success && r.errorOutput.trimmed().isEmpty()) r.errorOutput = r.output;
    emit self->packagesReady(r);
  });
  m_activeHandles.append(std::move(handle));
}

void LocalSlurmBackend::submitSlurmJob(const QString& script) {
  submitDebugJob(script, m_stagedTargetBinary);
}

void LocalSlurmBackend::submitDebugJob(const QString& scriptTemplate,
                                       const QString& targetBinary,
                                       const QString& targetArgs,
                                       const QString& workingDir) {
  if (m_pollTimer) m_pollTimer->stop();
  stopSshTunnel();
  if (m_activeJobId > 0) {
    const int supersededId = m_activeJobId;
    m_activeJobId = -1;
    cancelSlurmJob(supersededId);
  }
  m_pollInFlight = false;
  m_emptyPollRetries = 0;
  m_lastReportedState.clear();
  m_resolvedComputeEndpoints.clear();

  const auto sl = ConfigManager::instance().slurmSettings();
  const QString resolvedSbatch = resolveSlurmExecutable(sl.sbatchPath, QStringLiteral("sbatch"));
  const QString sbatchExe = resolvedSbatch.isEmpty() && (m_runner != m_ownedRunner.get())
                                ? QStringLiteral("sbatch")
                                : resolvedSbatch;
  if (sbatchExe.isEmpty()) {
    const QString configured = sl.sbatchPath.trimmed().isEmpty() ? QStringLiteral("sbatch") : sl.sbatchPath.trimmed();
    const QString err = QStringLiteral(
        "Slurm 'sbatch' executable was not found in PATH or configured path ('%1'). "
        "Run GridLock on a cluster login / Open OnDemand node or set 'sbatch Path' in Preferences -> HPC Integration.")
                            .arg(configured);
    HpcResult r = {false, QString(), err};
    emit statusMessage(err, true);
    emit slurmJobSubmitted(r);
    emit jobFailed(-1, err);
    return;
  }

  m_activeSiblingBinDir = QFileInfo(sbatchExe).absolutePath();
  m_activeTargetBinary = targetBinary.trimmed();
  m_expectedRanks = inferTotalRanksFromScript(scriptTemplate, sl.nodes, sl.tasksPerNode);
  m_activeStagingDir = resolveSharedStagingDirectory(workingDir, m_activeTargetBinary);
  (void)pruneOldStagingDirectories(m_activeStagingDir, 10);

  m_lastWrapperScriptPath = QDir(m_activeStagingDir).filePath(QStringLiteral("gridlock_gdbserver_wrap.sh"));
  {
    QFile wf(m_lastWrapperScriptPath);
    const QByteArray wrapperBytes = SlurmScriptBuilder::gdbserverWrapperScriptBody();
    const bool opened = wf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);
    const qint64 written = opened ? wf.write(wrapperBytes) : -1;
    const bool flushed = opened && wf.flush();
    const QFileDevice::FileError werr = wf.error();
    if (opened) wf.close();
    if (!opened || written != wrapperBytes.size() || !flushed || werr != QFileDevice::NoError ||
        wf.error() != QFileDevice::NoError) {
      const QString err = QStringLiteral("Failed to write gdbserver wrapper script to shared directory '%1': %2")
                              .arg(m_lastWrapperScriptPath, wf.errorString());
      emit statusMessage(err, true);
      emit slurmJobSubmitted(HpcResult{false, QString(), err});
      emit jobFailed(-1, err);
      return;
    }
    QFile::setPermissions(m_lastWrapperScriptPath,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                              QFileDevice::ReadGroup | QFileDevice::ExeGroup);
  }

  m_lastStagedScriptPath = QDir(m_activeStagingDir)
                               .filePath(QStringLiteral("gridlock_job_%1.sbatch").arg(QDateTime::currentMSecsSinceEpoch()));
  {
    QFile sf(m_lastStagedScriptPath);
    const QString rendered = buildStagedBatchScript(
        scriptTemplate, m_lastWrapperScriptPath, m_activeTargetBinary, targetArgs, m_activeStagingDir);
    const QByteArray scriptBytes = rendered.toUtf8();
    const bool opened = sf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);
    const qint64 written = opened ? sf.write(scriptBytes) : -1;
    const bool flushed = opened && sf.flush();
    const QFileDevice::FileError serr = sf.error();
    if (opened) sf.close();
    if (!opened || written != scriptBytes.size() || !flushed || serr != QFileDevice::NoError ||
        sf.error() != QFileDevice::NoError) {
      const QString err = QStringLiteral("Failed to write staged Slurm script '%1': %2")
                              .arg(m_lastStagedScriptPath, sf.errorString());
      emit statusMessage(err, true);
      emit slurmJobSubmitted(HpcResult{false, QString(), err});
      emit jobFailed(-1, err);
      return;
    }
    QFile::setPermissions(m_lastStagedScriptPath,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                              QFileDevice::ReadGroup | QFileDevice::ExeGroup);
  }

  process::ProcessRequest req;
  req.program = sbatchExe;
  req.args = {QStringLiteral("--parsable"), m_lastStagedScriptPath};
  if (!workingDir.trimmed().isEmpty() && QFileInfo(workingDir.trimmed()).isDir()) {
    req.workingDir = workingDir.trimmed();
  }
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 15000;

  const QPointer<LocalSlurmBackend> self(this);
  auto handle = m_runner->runAsync(req, [self](process::ProcessResult res) {
    if (!self || self->m_shuttingDown) return;
    if (!res.started || res.timedOut) {
      const QString err = res.timedOut
                              ? QStringLiteral("Slurm sbatch submission timed out.")
                              : QStringLiteral("Failed to execute sbatch: %1").arg(res.errorString);
      emit self->statusMessage(err, true);
      emit self->slurmJobSubmitted(HpcResult{false, QString(), err});
      emit self->jobFailed(-1, err);
      return;
    }
    const QString out = QString::fromUtf8(res.stdoutBytes).trimmed();
    const QString err = QString::fromUtf8(res.stderrBytes).trimmed();
    if (!res.succeeded()) {
      const QString msg = err.isEmpty()
                              ? QStringLiteral("sbatch exited with code %1: %2").arg(res.exitCode).arg(out)
                              : err;
      emit self->statusMessage(msg, true);
      emit self->slurmJobSubmitted(HpcResult{false, out, msg});
      emit self->jobFailed(-1, msg);
      return;
    }

    const int jobId = SlurmScriptBuilder::parseJobIdFromSbatchStdout(out);
    if (jobId <= 0) {
      const QString msg = QStringLiteral("Unable to parse numeric SLURM_JOB_ID from sbatch output: '%1'").arg(out);
      emit self->statusMessage(msg, true);
      emit self->slurmJobSubmitted(HpcResult{false, out, msg});
      emit self->jobFailed(-1, msg);
      return;
    }

    self->m_activeJobId = jobId;
    self->m_lastReportedState = QStringLiteral("SUBMITTED");
    const QString okMsg = QStringLiteral("Submitted Slurm batch job %1 (%2 rank%3); polling queue state...")
                              .arg(jobId)
                              .arg(self->m_expectedRanks)
                              .arg(self->m_expectedRanks == 1 ? QString() : QStringLiteral("s"));
    emit self->statusMessage(okMsg, false);
    emit self->slurmJobSubmitted(HpcResult{true, okMsg, QString()});
    emit self->jobStateChanged(jobId, self->m_lastReportedState);
    self->m_pollTimer->start();
    QTimer::singleShot((std::min)(std::chrono::milliseconds(50), self->m_pollInterval),
                       self.data(), &LocalSlurmBackend::pollActiveJobState);
  });
  m_activeHandles.append(std::move(handle));
}

void LocalSlurmBackend::pollActiveJobState() {
  if (m_activeJobId <= 0 || m_pollInFlight) return;
  const auto sl = ConfigManager::instance().slurmSettings();
  const QString resolvedSqueue = resolveSlurmExecutable(sl.squeuePath, QStringLiteral("squeue"), m_activeSiblingBinDir);
  const QString squeueExe = resolvedSqueue.isEmpty() && (m_runner != m_ownedRunner.get())
                                ? QStringLiteral("squeue")
                                : resolvedSqueue;
  if (squeueExe.isEmpty()) {
    m_pollTimer->stop();
    const int failedId = m_activeJobId;
    m_activeJobId = -1;
    const QString err = QStringLiteral("Slurm 'squeue' executable was not found in PATH or '%1'.").arg(sl.squeuePath);
    emit statusMessage(err, true);
    emit jobFailed(failedId, err);
    return;
  }

  m_pollInFlight = true;
  const int polledJobId = m_activeJobId;
  process::ProcessRequest req;
  req.program = squeueExe;
  req.args = {QStringLiteral("-j"), QString::number(polledJobId),
              QStringLiteral("-h"), QStringLiteral("-o"), QStringLiteral("%T")};
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 10000;

  const QPointer<LocalSlurmBackend> self(this);
  auto handle = m_runner->runAsync(req, [self, polledJobId](process::ProcessResult res) {
    if (!self) return;
    self->m_pollInFlight = false;
    if (self->m_shuttingDown || self->m_activeJobId != polledJobId) return;

    if (res.timedOut) {
      emit self->statusMessage(
          QStringLiteral("Slurm squeue poll for job %1 timed out; retrying on next interval.").arg(polledJobId),
          true);
      return;
    }
    if (!res.started) {
      const QString msg = QStringLiteral("Slurm squeue error: %1").arg(res.errorString);
      if (self->m_pollTimer) self->m_pollTimer->stop();
      self->m_activeJobId = -1;
      emit self->statusMessage(msg, true);
      emit self->jobFailed(polledJobId, msg);
      return;
    }

    const QString out = QString::fromUtf8(res.stdoutBytes).trimmed();
    const QString err = QString::fromUtf8(res.stderrBytes).trimmed();
    if (!res.succeeded()) {
      self->m_pollTimer->stop();
      self->m_activeJobId = -1;
      const QString msg = err.isEmpty() ? QStringLiteral("squeue exited with code %1").arg(res.exitCode) : err;
      emit self->statusMessage(msg, true);
      emit self->jobFailed(polledJobId, msg);
      return;
    }

    QString rawToken = out.section(QRegularExpression(QStringLiteral("\\s+")), 0, 0).toUpper();
    if (rawToken.endsWith(QLatin1Char('+'))) rawToken.chop(1);

    if (rawToken.isEmpty()) {
      if (++self->m_emptyPollRetries >= 3) {
        self->m_pollTimer->stop();
        self->m_activeJobId = -1;
        const QString msg = QStringLiteral("Slurm job %1 exited or disappeared from squeue before attach.").arg(polledJobId);
        emit self->statusMessage(msg, true);
        emit self->jobFailed(polledJobId, msg);
      }
      return;
    }
    self->m_emptyPollRetries = 0;

    if (SlurmScriptBuilder::isPendingSlurmState(rawToken)) {
      if (self->m_lastReportedState != rawToken) {
        self->m_lastReportedState = rawToken;
        emit self->jobStateChanged(polledJobId, rawToken);
        emit self->statusMessage(QStringLiteral("Slurm job %1 state: %2").arg(polledJobId).arg(rawToken), false);
      }
      return;
    }

    if (SlurmScriptBuilder::isRunningSlurmState(rawToken)) {
      self->m_pollTimer->stop();
      self->m_lastReportedState = QStringLiteral("RUNNING");
      emit self->jobStateChanged(polledJobId, self->m_lastReportedState);
      emit self->statusMessage(
          QStringLiteral("Slurm job %1 is RUNNING; discovering allocated compute nodes...").arg(polledJobId), false);
      self->resolveRunningJobNodes(polledJobId);
      return;
    }

    if (SlurmScriptBuilder::isTerminalFailureSlurmState(rawToken)) {
      self->m_pollTimer->stop();
      self->m_activeJobId = -1;
      self->m_lastReportedState = rawToken;
      emit self->jobStateChanged(polledJobId, rawToken);
      const QString msg = QStringLiteral("Slurm job %1 ended in state %2 before debugger attach.").arg(polledJobId).arg(rawToken);
      emit self->statusMessage(msg, true);
      emit self->jobFailed(polledJobId, msg);
    }
  });
  if (m_activeHandles.size() > 32) m_activeHandles.removeFirst();
  m_activeHandles.append(std::move(handle));
}

void LocalSlurmBackend::resolveRunningJobNodes(int jobId) {
  const QString markerPath = QDir(m_activeStagingDir)
                                 .filePath(QStringLiteral("gridlock_nodelist_%1.txt").arg(jobId));
  if (QFile mf(markerPath); mf.open(QIODevice::ReadOnly | QIODevice::Text)) {
    const QString markerExpr = QString::fromUtf8(mf.readAll()).trimmed();
    if (!markerExpr.isEmpty()) {
      runScontrolShowHostnames(jobId, markerExpr);
      return;
    }
  }

  const auto sl = ConfigManager::instance().slurmSettings();
  const QString resolvedSqueue = resolveSlurmExecutable(sl.squeuePath, QStringLiteral("squeue"), m_activeSiblingBinDir);
  const QString squeueExe = resolvedSqueue.isEmpty() && (m_runner != m_ownedRunner.get())
                                ? QStringLiteral("squeue")
                                : resolvedSqueue;
  if (squeueExe.isEmpty()) {
    runScontrolShowHostnames(jobId, QString());
    return;
  }

  process::ProcessRequest req;
  req.program = squeueExe;
  req.args = {QStringLiteral("-j"), QString::number(jobId),
              QStringLiteral("-h"), QStringLiteral("-o"), QStringLiteral("%N")};
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 10000;

  const QPointer<LocalSlurmBackend> self(this);
  auto handle = m_runner->runAsync(req, [self, jobId](process::ProcessResult res) {
    if (!self || self->m_shuttingDown || self->m_activeJobId != jobId) return;
    QString nodelist = res.succeeded() ? QString::fromUtf8(res.stdoutBytes).trimmed() : QString();
    const QString upper = nodelist.toUpper();
    if (SlurmScriptBuilder::isRunningSlurmState(upper) || SlurmScriptBuilder::isPendingSlurmState(upper) ||
        nodelist.contains(QRegularExpression(QStringLiteral("\\s")))) {
      nodelist.clear();
    }
    self->runScontrolShowHostnames(jobId, nodelist);
  });
  m_activeHandles.append(std::move(handle));
}

void LocalSlurmBackend::runScontrolShowHostnames(int jobId, const QString& nodelistExpr) {
  const auto sl = ConfigManager::instance().slurmSettings();
  const QString resolvedScontrol = resolveSlurmExecutable(sl.scontrolPath, QStringLiteral("scontrol"), m_activeSiblingBinDir);
  const QString scontrolExe = resolvedScontrol.isEmpty() && (m_runner != m_ownedRunner.get())
                                  ? QStringLiteral("scontrol")
                                  : resolvedScontrol;
  if (scontrolExe.isEmpty()) {
    const int failedId = m_activeJobId;
    m_activeJobId = -1;
    const QString err = QStringLiteral("Slurm 'scontrol' executable was not found in PATH or '%1'.").arg(sl.scontrolPath);
    emit statusMessage(err, true);
    emit jobFailed(failedId, err);
    return;
  }

  const QPointer<LocalSlurmBackend> self(this);
  auto launchHostnames = [this, self, scontrolExe, jobId](const QString& expr) {
    if (!self || self->m_shuttingDown) return;
    if (!expr.isEmpty() && !isSafeSshOrSlurmToken(expr)) {
      m_activeJobId = -1;
      const QString msg = QStringLiteral("Rejected unsafe Slurm nodelist expression '%1'.").arg(expr);
      emit statusMessage(msg, true); emit jobFailed(jobId, msg); return;
    }
    process::ProcessRequest req;
    req.program = scontrolExe;
    req.args = {QStringLiteral("show"), QStringLiteral("hostnames")};
    if (!expr.isEmpty()) {
      req.args.append(expr);
      req.extraEnv.insert(QStringLiteral("SLURM_NODELIST"), expr);
    }
    req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
    req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
    req.timeoutMs = 10000;

    auto handle = m_runner->runAsync(req, [self, jobId](process::ProcessResult res) {
      if (!self || self->m_shuttingDown || self->m_activeJobId != jobId) return;
      if (!res.started || res.timedOut) {
        self->m_activeJobId = -1;
        const QString msg = res.timedOut
                                ? QStringLiteral("Slurm scontrol show hostnames timed out.")
                                : QStringLiteral("Slurm scontrol error: %1").arg(res.errorString);
        emit self->statusMessage(msg, true);
        emit self->jobFailed(jobId, msg);
        return;
      }
      const QString out = QString::fromUtf8(res.stdoutBytes);
      const QString err = QString::fromUtf8(res.stderrBytes).trimmed();
      if (!res.succeeded()) {
        self->m_activeJobId = -1;
        const QString msg = err.isEmpty()
                                ? QStringLiteral("scontrol show hostnames exited with code %1").arg(res.exitCode)
                                : err;
        emit self->statusMessage(msg, true);
        emit self->jobFailed(jobId, msg);
        return;
      }
      QStringList hosts;
      for (const QString& ln : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString h = ln.trimmed();
        if (!h.isEmpty()) hosts.append(h);
      }
      self->finalizeAttachTargets(jobId, hosts);
    });
    m_activeHandles.append(std::move(handle));
  };

  if (!nodelistExpr.trimmed().isEmpty()) {
    launchHostnames(nodelistExpr.trimmed());
    return;
  }

  process::ProcessRequest jobReq;
  jobReq.program = scontrolExe;
  jobReq.args = {QStringLiteral("show"), QStringLiteral("job"), QString::number(jobId)};
  jobReq.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  jobReq.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  jobReq.timeoutMs = 10000;

  auto jobHandle = m_runner->runAsync(jobReq, [self, jobId, launchHostnames](process::ProcessResult res) {
    if (!self || self->m_shuttingDown || self->m_activeJobId != jobId) return;
    if (!res.started || res.timedOut) {
      self->m_activeJobId = -1;
      const QString msg = res.timedOut
                              ? QStringLiteral("Slurm scontrol show job timed out.")
                              : QStringLiteral("Slurm scontrol show job error: %1").arg(res.errorString);
      emit self->statusMessage(msg, true);
      emit self->jobFailed(jobId, msg);
      return;
    }
    const QString out = QString::fromUtf8(res.stdoutBytes);
    QString extracted;
    static const QRegularExpression nlRx(QStringLiteral("\\bNodeList=(\\S+)"));
    if (const auto m = nlRx.match(out); m.hasMatch() && m.captured(1) != QLatin1String("(null)")) {
      extracted = m.captured(1).trimmed();
    }
    launchHostnames(extracted);
  });
  m_activeHandles.append(std::move(jobHandle));
}

void LocalSlurmBackend::finalizeAttachTargets(int jobId, const QStringList& hostnames) {
  if (hostnames.isEmpty()) {
    m_activeJobId = -1;
    const QString err = QStringLiteral("scontrol show hostnames returned zero compute nodes for job %1.").arg(jobId);
    emit statusMessage(err, true);
    emit jobFailed(jobId, err);
    return;
  }

  const int effBasePort = basePort();
  m_resolvedComputeEndpoints = buildComputeRankEndpoints(hostnames, m_expectedRanks, effBasePort);
  const auto ssh = ConfigManager::instance().sshSettings();
  const QString gdbPath = ConfigManager::instance().gdbPath().trimmed().isEmpty()
                              ? QStringLiteral("gdb")
                              : ConfigManager::instance().gdbPath().trimmed();

  bool useSshForwards = !ssh.host.trimmed().isEmpty();
  QVector<int> localForwardPorts;
  if (useSshForwards) {
    const QString sshExe = resolveSlurmExecutable(QStringLiteral("ssh"), QStringLiteral("ssh"), m_activeSiblingBinDir);
    if (sshExe.isEmpty()) {
      m_activeJobId = -1;
      const QString err = QStringLiteral("SSH Host '%1' is configured, but 'ssh' executable was not found in PATH.").arg(ssh.host);
      emit statusMessage(err, true);
      emit jobFailed(jobId, err);
      return;
    }
    localForwardPorts = allocateEphemeralLocalPorts(m_resolvedComputeEndpoints.size());
    if (localForwardPorts.size() != m_resolvedComputeEndpoints.size()) {
      m_activeJobId = -1;
      const QString err = QStringLiteral("Failed to probe %1 free local TCP port(s) on 127.0.0.1 for SSH tunnel forwards.")
                              .arg(m_resolvedComputeEndpoints.size());
      emit statusMessage(err, true);
      emit jobFailed(jobId, err);
      return;
    }
    const QString sshHost = ssh.host.trimmed(), sshUser = ssh.user.trimmed();
    const QString targetLogin = sshUser.isEmpty() ? sshHost : QStringLiteral("%1@%2").arg(sshUser, sshHost);
    if (!isSafeSshOrSlurmToken(sshHost) || (!sshUser.isEmpty() && !isSafeSshOrSlurmToken(sshUser)) ||
        !isSafeSshOrSlurmToken(targetLogin)) {
      m_activeJobId = -1;
      const QString err = QStringLiteral("Rejected unsafe SSH login target '%1'.").arg(targetLogin);
      emit statusMessage(err, true); emit jobFailed(jobId, err); return;
    }
    QStringList sshArgs = {QStringLiteral("-N"),
                        QStringLiteral("-o"), QStringLiteral("ExitOnForwardFailure=yes"),
                        QStringLiteral("-o"), QStringLiteral("BatchMode=yes")};
    if (!ssh.keyPath.trimmed().isEmpty()) {
      QString kp = ssh.keyPath.trimmed();
      if (kp.startsWith(QStringLiteral("~/"))) kp = QDir::homePath() + kp.mid(1);
      if (kp.startsWith(QLatin1Char('-')) || kp.contains(QChar('\0')) || kp.contains(QLatin1Char('\n')) || kp.contains(QLatin1Char('\r'))) {
        m_activeJobId = -1;
        const QString err = QStringLiteral("Rejected unsafe SSH identity file path.");
        emit statusMessage(err, true); emit jobFailed(jobId, err); return;
      }
      sshArgs << QStringLiteral("-i") << kp;
    }
    for (int r = 0; r < m_resolvedComputeEndpoints.size(); ++r) {
      if (!isSafeSshOrSlurmToken(m_resolvedComputeEndpoints[r])) {
        m_activeJobId = -1;
        const QString err = QStringLiteral("Rejected unsafe compute forward endpoint '%1'.").arg(m_resolvedComputeEndpoints[r]);
        emit statusMessage(err, true); emit jobFailed(jobId, err); return;
      }
      sshArgs << QStringLiteral("-L")
              << QStringLiteral("127.0.0.1:%1:%2").arg(localForwardPorts[r]).arg(m_resolvedComputeEndpoints[r]);
    }
    sshArgs << QStringLiteral("--") << targetLogin;

    m_sshTunnelProcess = std::make_unique<QProcess>();
    process::TrustedProcessRunner::configureChildProcessGroup(m_sshTunnelProcess.get());
    connect(m_sshTunnelProcess.get(), &QProcess::errorOccurred, this, [this, targetLogin](QProcess::ProcessError) {
      if (!m_shuttingDown && m_sshTunnelProcess) {
        emit statusMessage(QStringLiteral("SSH tunnel error (%1): %2").arg(targetLogin, m_sshTunnelProcess->errorString()), true);
      }
    });
    m_sshTunnelProcess->start(sshExe, sshArgs);
    if (!m_sshTunnelProcess->waitForStarted(2500)) {
      const QString err = QStringLiteral("Failed to start SSH port-forwarding tunnel to '%1': %2")
                              .arg(targetLogin, m_sshTunnelProcess->errorString());
      stopSshTunnel();
      m_activeJobId = -1;
      emit statusMessage(err, true);
      emit jobFailed(jobId, err);
      return;
    }
  }

  QList<gridlock::RemoteTargetSpec> specs;
  specs.reserve(m_resolvedComputeEndpoints.size());
  for (int r = 0; r < m_resolvedComputeEndpoints.size(); ++r) {
    gridlock::RemoteTargetSpec spec;
    spec.endpoint = useSshForwards ? QStringLiteral("127.0.0.1:%1").arg(localForwardPorts[r])
                                   : m_resolvedComputeEndpoints[r];
    spec.localSymbolBinary = m_activeTargetBinary;
    spec.gdbBinary = gdbPath;
    spec.extendedRemote = true;
    spec.mpiRank = r;
    specs.append(spec);
  }

  emit statusMessage(QStringLiteral("Slurm job %1 nodes resolved (%2); attaching %3 rank%4...")
                         .arg(jobId)
                         .arg(m_resolvedComputeEndpoints.join(QStringLiteral(", ")))
                         .arg(specs.size())
                         .arg(specs.size() == 1 ? QString() : QStringLiteral("s")),
                     false);
  emit attachTargetsReady(jobId, specs, m_resolvedComputeEndpoints);
}

bool LocalSlurmBackend::isSafeSshOrSlurmToken(const QString& token) {
  if (token.isEmpty() || token.startsWith(QLatin1Char('-'))) return false;
  for (const QChar ch : token) if (ch.isSpace() || ch.unicode() < 0x20 || ch.unicode() == 0x7F) return false;
  return true;
}

void LocalSlurmBackend::stopSshTunnel() {
  if (!m_sshTunnelProcess) return;
  m_sshTunnelProcess->disconnect(this);
  m_sshTunnelProcess->disconnect();
  process::TrustedProcessRunner::terminateProcessGroupSync(m_sshTunnelProcess.get(),
                                                           m_sshTunnelProcess->processId(), 300, 200);
  m_sshTunnelProcess.reset();
}

void LocalSlurmBackend::cancelActiveJob() {
  if (m_pollTimer) m_pollTimer->stop();
  for (const auto& h : m_activeHandles) {
    if (h) h->cancel();
  }
  m_activeHandles.clear();
  stopSshTunnel();
  if (m_activeJobId > 0) { const int id = m_activeJobId; m_activeJobId = -1; cancelSlurmJob(id); }
}

void LocalSlurmBackend::cancelSlurmJob(int jobId) {
  if (jobId <= 0) return;
  if (m_activeJobId == jobId) { if (m_pollTimer) m_pollTimer->stop(); m_activeJobId = -1; stopSshTunnel(); }
  const auto sl = ConfigManager::instance().slurmSettings();
  QString sibDir = m_activeSiblingBinDir;
  if (sibDir.isEmpty() && sl.sbatchPath.contains(QLatin1Char('/'))) sibDir = QFileInfo(sl.sbatchPath.trimmed()).absolutePath();
  const QString scancelExe = resolveSlurmExecutable(QStringLiteral("scancel"), QStringLiteral("scancel"), sibDir);
  if (scancelExe.isEmpty()) {
    HpcResult r{false, QString(), QStringLiteral("Slurm 'scancel' executable not found for job %1.").arg(jobId)};
    emit statusMessage(r.errorOutput, true); emit commandFinished(QStringLiteral("scancel"), r); return;
  }

  process::ProcessRequest req;
  req.program = scancelExe;
  req.args = {QString::number(jobId)};
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 10000;

  const QPointer<LocalSlurmBackend> self(this);
  auto handle = m_runner->runAsync(req, [self, jobId](process::ProcessResult res) {
    if (!self || self->m_shuttingDown) return;
    if (!res.started || res.timedOut) {
      const QString err = res.timedOut
                              ? QStringLiteral("Slurm scancel timed out for job %1.").arg(jobId)
                              : QStringLiteral("Slurm scancel error for job %1: %2").arg(jobId).arg(res.errorString);
      emit self->statusMessage(err, true);
      emit self->commandFinished(QStringLiteral("scancel"), {false, QString(), err});
      return;
    }
    const QString out = QString::fromUtf8(res.stdoutBytes).trimmed();
    const QString err = QString::fromUtf8(res.stderrBytes).trimmed();
    HpcResult r{res.succeeded(),
                out.isEmpty() ? QStringLiteral("Cancelled Slurm job %1 (scancel)").arg(jobId) : out, err};
    emit self->statusMessage(r.success ? r.output : (err.isEmpty() ? QStringLiteral("scancel %1 failed").arg(jobId) : err), !r.success);
    emit self->commandFinished(QStringLiteral("scancel"), r);
  });
  m_activeHandles.append(std::move(handle));
}

}  // namespace gridlock::core
