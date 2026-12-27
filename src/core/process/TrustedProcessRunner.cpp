/**
 * @file TrustedProcessRunner.cpp
 * @brief Implementation of `TrustedProcessRunner` with process-group isolation, bounded output
 *        capture, locale hygiene, trust gating, and leak-free teardown.
 */

#include "TrustedProcessRunner.hpp"

#include "../git/GitCommandSafety.hpp"
#include "../managers/ConfigManager.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <mutex>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <signal.h>
#include <unistd.h>
#endif

#if defined(__linux__)
#include <sys/prctl.h>
#endif

namespace gridlock::core::process {

namespace {

constexpr int kMinTimeoutMs = 50;
constexpr int kDefaultTimeoutMs = 10000;
constexpr int kDefaultGraceMs = 250;

bool hasControlOrNul(const QString& s) {
  for (const QChar c : s) {
    const ushort u = c.unicode();
    if (u == 0 || u == '\r' || u == '\n') return true;
  }
  return false;
}

void sendSignalToProcessGroup(qint64 pid, int sig) {
#if defined(__unix__) || defined(__APPLE__)
  if (pid > 0) {
    (void)::kill(-static_cast<pid_t>(pid), sig);
  }
#else
  (void)pid;
  (void)sig;
#endif
}

bool isProcessGroupAlive(qint64 pid) {
#if defined(__unix__) || defined(__APPLE__)
  if (pid <= 0) return false;
  if (::kill(-static_cast<pid_t>(pid), 0) == 0) return true;
  return errno == EPERM;
#else
  (void)pid;
  return false;
#endif
}

void appendBounded(QByteArray& dst, const QByteArray& chunk, qint64 maxBytes, bool& truncated) {
  if (chunk.isEmpty()) return;
  if (maxBytes <= 0) {
    truncated = true;
    return;
  }
  const qint64 remaining = maxBytes - static_cast<qint64>(dst.size());
  if (remaining <= 0) {
    truncated = true;
    return;
  }
  if (static_cast<qint64>(chunk.size()) <= remaining) {
    dst.append(chunk);
  } else {
    dst.append(chunk.constData(), static_cast<qsizetype>(remaining));
    truncated = true;
  }
}

struct PreparedInvocation {
  bool valid = false;
  bool trustBlocked = false;
  QString errorString;
  QString resolvedProgram;
  QStringList effectiveArgs;
  QProcessEnvironment effectiveEnv;
  int effectiveTimeoutMs = kDefaultTimeoutMs;
};

PreparedInvocation prepareInvocation(const TrustedProcessRunner& runner,
                                     const ProcessRequest& req) {
  PreparedInvocation out;
  out.effectiveTimeoutMs = (req.timeoutMs > 0) ? (std::max)(kMinTimeoutMs, req.timeoutMs)
                                               : kDefaultTimeoutMs;

  if (req.program.trimmed().isEmpty() || hasControlOrNul(req.program)) {
    out.errorString = QStringLiteral("Invalid or empty subprocess program.");
    return out;
  }

  if (req.trustPolicy == ProcessTrustPolicy::WorkspaceTrustedRequired) {
    if (!runner.isWorkspaceTrusted(req.workspaceRoot)) {
      out.trustBlocked = true;
      out.errorString = QStringLiteral(
          "Workspace '%1' is untrusted; trust the workspace before running '%2'.")
                            .arg(req.workspaceRoot.isEmpty() ? req.workingDir : req.workspaceRoot,
                                 req.program);
      return out;
    }
  }

  out.resolvedProgram = TrustedProcessRunner::resolveProgramExecutable(
      req.program, req.requireAbsoluteOrPathResolved);
  if (out.resolvedProgram.isEmpty()) {
    out.errorString = QStringLiteral("Executable '%1' was not found.").arg(req.program);
    return out;
  }

  out.effectiveEnv = QProcessEnvironment::systemEnvironment();
  TrustedProcessRunner::applyLocalePolicy(out.effectiveEnv, req.localePolicy);

  if (req.trustPolicy == ProcessTrustPolicy::HardenedUntrustedGitReadOnly) {
    out.effectiveArgs = git::buildHardenedGitArgs(req.args, false);
    git::applySafeGitEnvironment(out.effectiveEnv,
                                 req.localePolicy != ProcessLocalePolicy::Inherit);
  } else {
    out.effectiveArgs = req.args;
  }

  for (auto it = req.extraEnv.cbegin(); it != req.extraEnv.cend(); ++it) {
    if (!it.key().isEmpty()) {
      out.effectiveEnv.insert(it.key(), it.value());
    }
  }

  out.valid = true;
  return out;
}

struct AsyncJob {
  QPointer<QProcess> proc;
  QPointer<QTimer> timeoutTimer;
  qint64 pgid = 0;
  std::atomic<bool> settled{false};
  ProcessResult result;
  qint64 maxStdoutBytes = 16LL * 1024LL * 1024LL;
  qint64 maxStderrBytes = 16LL * 1024LL * 1024LL;
  std::function<void(ProcessResult)> onDone;
};

}  // namespace

struct TrustedProcessRunner::Impl {
  TrustCheckFn trustOverride;
  std::mutex activeMutex;
  std::vector<std::shared_ptr<AsyncJob>> activeJobs;
  std::atomic<bool> shuttingDown{false};

  void trackJob(const std::shared_ptr<AsyncJob>& job) {
    std::lock_guard<std::mutex> lock(activeMutex);
    activeJobs.push_back(job);
  }

  void untrackJob(const AsyncJob* jobPtr) {
    std::lock_guard<std::mutex> lock(activeMutex);
    activeJobs.erase(
        std::remove_if(activeJobs.begin(), activeJobs.end(),
                       [jobPtr](const std::shared_ptr<AsyncJob>& j) { return j.get() == jobPtr; }),
        activeJobs.end());
  }
};

TrustedProcessRunner::TrustedProcessRunner(TrustCheckFn trustOverride)
    : m_impl(std::make_shared<Impl>()) {
  m_impl->trustOverride = std::move(trustOverride);
}

TrustedProcessRunner::~TrustedProcessRunner() {
  if (!m_impl) return;
  m_impl->shuttingDown.store(true);
  std::vector<std::shared_ptr<AsyncJob>> remaining;
  {
    std::lock_guard<std::mutex> lock(m_impl->activeMutex);
    remaining.swap(m_impl->activeJobs);
  }
  for (const auto& job : remaining) {
    if (!job) continue;
    job->settled.store(true);
    job->onDone = nullptr;
    if (job->timeoutTimer) {
      job->timeoutTimer->stop();
      job->timeoutTimer->deleteLater();
      job->timeoutTimer.clear();
    }
    if (QProcess* proc = job->proc.data()) {
      job->proc.clear();
      proc->disconnect();
      const qint64 pid = (job->pgid > 0) ? job->pgid : proc->processId();
      terminateProcessGroupSync(proc, pid, kDefaultGraceMs, 500);
      delete proc;
    } else if (job->pgid > 0 && isProcessGroupAlive(job->pgid)) {
      sendSignalToProcessGroup(job->pgid, SIGTERM);
      sendSignalToProcessGroup(job->pgid, SIGKILL);
    }
  }
}

TrustedProcessRunner& TrustedProcessRunner::sharedDefault() {
  static TrustedProcessRunner s_runner;
  return s_runner;
}

bool TrustedProcessRunner::isWorkspaceTrusted(const QString& workspaceRoot) const {
  if (m_impl && m_impl->trustOverride) {
    return m_impl->trustOverride(workspaceRoot);
  }
  if (workspaceRoot.trimmed().isEmpty()) return false;
  return ConfigManager::instance().isWorkspaceTrusted(workspaceRoot);
}

void TrustedProcessRunner::configureChildProcessGroup(QProcess* proc) {
  if (!proc) return;
#if defined(__unix__) || defined(__APPLE__)
  proc->setChildProcessModifier([]() {
    (void)::setpgid(0, 0);
#if defined(__linux__)
    (void)::prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
  });
#endif
}

void TrustedProcessRunner::applyLocalePolicy(QProcessEnvironment& env, ProcessLocalePolicy policy) {
  if (policy == ProcessLocalePolicy::Inherit) return;

  if (policy == ProcessLocalePolicy::MachineParseCLocale) {
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    env.insert(QStringLiteral("LC_MESSAGES"), QStringLiteral("C"));
    env.insert(QStringLiteral("LC_NUMERIC"), QStringLiteral("C"));
    return;
  }

  // MachineParseUtf8: preserve UTF-8 LC_CTYPE while forcing English messages & dot decimals.
  if (env.contains(QStringLiteral("LC_ALL"))) {
    if (!env.contains(QStringLiteral("LC_CTYPE"))) {
      const QString lcAll = env.value(QStringLiteral("LC_ALL"));
      if (!lcAll.isEmpty()) {
        env.insert(QStringLiteral("LC_CTYPE"), lcAll);
      }
    }
    env.remove(QStringLiteral("LC_ALL"));
  }
  env.insert(QStringLiteral("LC_MESSAGES"), QStringLiteral("C"));
  env.insert(QStringLiteral("LC_NUMERIC"), QStringLiteral("C"));
}

void TrustedProcessRunner::terminateProcessGroupAsync(QProcess* proc,
                                                      qint64 pidOverride,
                                                      int graceMs) {
  if (!proc) return;
  const qint64 pid = (pidOverride > 0) ? pidOverride : proc->processId();
  proc->disconnect();

  if (proc->state() == QProcess::NotRunning) {
    if (pid > 0 && isProcessGroupAlive(pid)) {
      sendSignalToProcessGroup(pid, SIGTERM);
      QTimer::singleShot((std::max)(10, graceMs), [pid]() {
        if (isProcessGroupAlive(pid)) sendSignalToProcessGroup(pid, SIGKILL);
      });
    }
    proc->deleteLater();
    return;
  }

  QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                   proc, &QObject::deleteLater);
  QObject::connect(proc, &QProcess::errorOccurred, proc, [proc](QProcess::ProcessError err) {
    if (err == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
      proc->deleteLater();
    }
  });

  if (pid > 0) {
    sendSignalToProcessGroup(pid, SIGTERM);
  }
  proc->terminate();

  const QPointer<QProcess> safeProc(proc);
  QTimer::singleShot((std::max)(10, graceMs), [safeProc, pid]() {
    if (pid > 0 && isProcessGroupAlive(pid)) {
      sendSignalToProcessGroup(pid, SIGKILL);
    }
    if (safeProc && safeProc->state() != QProcess::NotRunning) {
      safeProc->kill();
    }
  });
}

void TrustedProcessRunner::terminateProcessGroupSync(QProcess* proc,
                                                     qint64 pidOverride,
                                                     int graceMs,
                                                     int killWaitMs) {
  if (!proc) return;
  const qint64 pid = (pidOverride > 0) ? pidOverride : proc->processId();
  if (proc->state() != QProcess::NotRunning) {
    if (pid > 0) sendSignalToProcessGroup(pid, SIGTERM);
    proc->terminate();
    if (proc->state() != QProcess::NotRunning && !proc->waitForFinished((std::max)(10, graceMs))) {
      if (pid > 0) sendSignalToProcessGroup(pid, SIGKILL);
      proc->kill();
      (void)proc->waitForFinished((std::max)(50, killWaitMs));
    }
  }
  // Ensure any lingering grandchild in the same process group is terminated even after parent exit.
  if (pid > 0 && isProcessGroupAlive(pid)) {
    sendSignalToProcessGroup(pid, SIGTERM);
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < (std::min)(100, (std::max)(10, graceMs)) && isProcessGroupAlive(pid)) {
      QThread::msleep(10);
    }
    if (isProcessGroupAlive(pid)) {
      sendSignalToProcessGroup(pid, SIGKILL);
    }
  }
}

QString TrustedProcessRunner::resolveProgramExecutable(const QString& program,
                                                       bool requireAbsoluteOrPathResolved) {
  const QString trimmed = program.trimmed();
  if (trimmed.isEmpty() || hasControlOrNul(trimmed)) return {};

  const QFileInfo fi(trimmed);
  if (fi.isAbsolute()) {
    return (fi.exists() && fi.isFile() && fi.isExecutable()) ? fi.absoluteFilePath() : QString();
  }

  const bool hasDirSep = trimmed.contains(QLatin1Char('/')) || trimmed.contains(QLatin1Char('\\'));
  if (hasDirSep) {
    if (requireAbsoluteOrPathResolved) return {};
    return (fi.exists() && fi.isFile() && fi.isExecutable()) ? fi.absoluteFilePath() : QString();
  }

  return QStandardPaths::findExecutable(trimmed);
}

std::shared_ptr<ProcessHandle> TrustedProcessRunner::runAsync(
    const ProcessRequest& request,
    std::function<void(ProcessResult)> onDone) {
  auto impl = m_impl;
  const PreparedInvocation prep = prepareInvocation(*this, request);

  if (!prep.valid) {
    ProcessResult res;
    res.trustBlocked = prep.trustBlocked;
    res.errorString = prep.errorString;
    if (onDone) {
      if (QCoreApplication::instance()) {
        QTimer::singleShot(0, [impl, cb = std::move(onDone), r = std::move(res)]() mutable {
          if (impl && impl->shuttingDown.load()) return;
          cb(std::move(r));
        });
      } else if (!impl || !impl->shuttingDown.load()) {
        onDone(std::move(res));
      }
    }
    return std::make_shared<ProcessHandle>();
  }

  auto job = std::make_shared<AsyncJob>();
  job->maxStdoutBytes = request.maxStdoutBytes;
  job->maxStderrBytes = request.maxStderrBytes;
  job->onDone = std::move(onDone);

  auto* proc = new QProcess();
  job->proc = proc;
  configureChildProcessGroup(proc);
  proc->setProcessEnvironment(prep.effectiveEnv);
  if (!request.workingDir.trimmed().isEmpty() && QFileInfo(request.workingDir.trimmed()).isDir()) {
    proc->setWorkingDirectory(request.workingDir.trimmed());
  }
  if (request.mergeStderrIntoStdout) {
    proc->setProcessChannelMode(QProcess::MergedChannels);
  }

  auto* timer = new QTimer(proc);
  timer->setSingleShot(true);
  timer->setInterval(prep.effectiveTimeoutMs);
  job->timeoutTimer = timer;
  impl->trackJob(job);

  auto settleJob = [impl, job](bool timedOut, bool canceled, const QString& errMsg) {
    bool expected = false;
    if (!job->settled.compare_exchange_strong(expected, true)) return;

    if (job->timeoutTimer) {
      job->timeoutTimer->stop();
    }
    if (QProcess* p = job->proc.data()) {
      appendBounded(job->result.stdoutBytes, p->readAllStandardOutput(),
                    job->maxStdoutBytes, job->result.truncated);
      if (p->processChannelMode() != QProcess::MergedChannels) {
        appendBounded(job->result.stderrBytes, p->readAllStandardError(),
                      job->maxStderrBytes, job->result.truncated);
      }
      const qint64 pid = (job->pgid > 0) ? job->pgid : p->processId();
      job->proc.clear();
      if (timedOut || canceled) {
        job->result.timedOut = timedOut;
        job->result.canceled = canceled;
        if (!errMsg.isEmpty()) job->result.errorString = errMsg;
        terminateProcessGroupAsync(p, pid, kDefaultGraceMs);
      } else {
        p->disconnect();
        if (p->state() == QProcess::NotRunning) {
          p->deleteLater();
        } else {
          terminateProcessGroupAsync(p, pid, kDefaultGraceMs);
        }
      }
    } else {
      if (timedOut) job->result.timedOut = true;
      if (canceled) job->result.canceled = true;
      if (!errMsg.isEmpty()) job->result.errorString = errMsg;
    }

    impl->untrackJob(job.get());
    auto cb = std::move(job->onDone);
    if (cb && !impl->shuttingDown.load()) {
      cb(std::move(job->result));
    }
  };

  QObject::connect(proc, &QProcess::started, proc, [job, stdinBytes = request.stdinBytes]() {
    if (QProcess* p = job->proc.data()) {
      job->pgid = p->processId();
      job->result.started = true;
      if (!stdinBytes.isEmpty()) {
        p->write(stdinBytes);
      }
      p->closeWriteChannel();
    }
  });

  QObject::connect(proc, &QProcess::readyReadStandardOutput, proc, [job]() {
    if (QProcess* p = job->proc.data()) {
      appendBounded(job->result.stdoutBytes, p->readAllStandardOutput(),
                    job->maxStdoutBytes, job->result.truncated);
    }
  });

  if (!request.mergeStderrIntoStdout) {
    QObject::connect(proc, &QProcess::readyReadStandardError, proc, [job]() {
      if (QProcess* p = job->proc.data()) {
        appendBounded(job->result.stderrBytes, p->readAllStandardError(),
                      job->maxStderrBytes, job->result.truncated);
      }
    });
  }

  QObject::connect(proc, &QProcess::errorOccurred, proc,
                   [job, settleJob](QProcess::ProcessError err) {
                     if (err == QProcess::FailedToStart) {
                       const QString errStr = job->proc ? job->proc->errorString()
                                                        : QStringLiteral("Failed to start process.");
                       job->result.started = false;
                       job->result.errorString = errStr;
                       settleJob(false, false, errStr);
                     }
                   });

  QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), proc,
                   [job, settleJob](int code, QProcess::ExitStatus status) {
                     job->result.started = true;
                     job->result.exitCode = code;
                     job->result.exitStatus = status;
                     settleJob(false, false, QString());
                   });

  QObject::connect(timer, &QTimer::timeout, proc,
                   [prog = request.program, timeoutMs = prep.effectiveTimeoutMs, settleJob]() {
                     settleJob(true, false,
                               QStringLiteral("Process '%1' timed out after %2 ms.")
                                   .arg(prog)
                                   .arg(timeoutMs));
                   });

  auto handle = std::make_shared<ProcessHandle>([settleJob]() {
    settleJob(false, true, QStringLiteral("Process canceled."));
  });

  timer->start();
  proc->start(prep.resolvedProgram, prep.effectiveArgs, QIODevice::ReadWrite);
  return handle;
}

ProcessResult TrustedProcessRunner::runBoundedSync(const ProcessRequest& request) {
  ProcessResult result;
  const PreparedInvocation prep = prepareInvocation(*this, request);
  if (!prep.valid) {
    result.trustBlocked = prep.trustBlocked;
    result.errorString = prep.errorString;
    return result;
  }

  QProcess proc;
  configureChildProcessGroup(&proc);
  proc.setProcessEnvironment(prep.effectiveEnv);
  if (!request.workingDir.trimmed().isEmpty() && QFileInfo(request.workingDir.trimmed()).isDir()) {
    proc.setWorkingDirectory(request.workingDir.trimmed());
  }
  if (request.mergeStderrIntoStdout) {
    proc.setProcessChannelMode(QProcess::MergedChannels);
  }

  QElapsedTimer elapsed;
  elapsed.start();

  proc.start(prep.resolvedProgram, prep.effectiveArgs, QIODevice::ReadWrite);
  const int startWait = (std::min)(prep.effectiveTimeoutMs, 3000);
  if (!proc.waitForStarted(startWait)) {
    result.started = false;
    result.errorString = proc.errorString().isEmpty()
                             ? QStringLiteral("Failed to start '%1'.").arg(request.program)
                             : proc.errorString();
    terminateProcessGroupSync(&proc, proc.processId(), kDefaultGraceMs, 300);
    return result;
  }

  result.started = true;
  const qint64 pgid = proc.processId();

  if (!request.stdinBytes.isEmpty()) {
    proc.write(request.stdinBytes);
  }
  proc.closeWriteChannel();

  // Incrementally drain stdout/stderr while respecting the overall deadline so large outputs
  // never deadlock on OS pipe buffers and never exceed maxStdoutBytes/maxStderrBytes.
  while (proc.state() != QProcess::NotRunning) {
    const qint64 remaining = static_cast<qint64>(prep.effectiveTimeoutMs) - elapsed.elapsed();
    if (remaining <= 0) {
      result.timedOut = true;
      result.errorString = QStringLiteral("Process '%1' timed out after %2 ms.")
                               .arg(request.program)
                               .arg(prep.effectiveTimeoutMs);
      terminateProcessGroupSync(&proc, pgid, kDefaultGraceMs, 500);
      break;
    }
    const int sliceMs = static_cast<int>((std::min)(remaining, qint64{50}));
    (void)proc.waitForReadyRead(sliceMs);
    appendBounded(result.stdoutBytes, proc.readAllStandardOutput(),
                  request.maxStdoutBytes, result.truncated);
    if (!request.mergeStderrIntoStdout) {
      appendBounded(result.stderrBytes, proc.readAllStandardError(),
                    request.maxStderrBytes, result.truncated);
    }
    if (proc.state() != QProcess::NotRunning) {
      (void)proc.waitForFinished(1);
    }
  }

  appendBounded(result.stdoutBytes, proc.readAllStandardOutput(),
                request.maxStdoutBytes, result.truncated);
  if (!request.mergeStderrIntoStdout) {
    appendBounded(result.stderrBytes, proc.readAllStandardError(),
                  request.maxStderrBytes, result.truncated);
  }

  if (!result.timedOut) {
    result.exitCode = proc.exitCode();
    result.exitStatus = proc.exitStatus();
  }
  return result;
}

}  // namespace gridlock::core::process
