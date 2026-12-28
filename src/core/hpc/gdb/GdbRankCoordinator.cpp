/**
 * @file GdbRankCoordinator.cpp
 * @brief Multi-rank GDB/MI3 coordinator lifecycle, FIFO/QProcess transport, crash handling, and session teardown.
 */

#include "GdbRankCoordinator.hpp"
#include "../../Version.hpp"
#include "../../analyzers/FloatingPointDiagnostics.hpp"
#include "../../utils/ErrorLog.hpp"
#include "../analysis/RegisterCatalog.hpp"
#include "../analysis/MpiQueueAnalyzer.hpp"
#include "../system/HpcIpcCleaner.hpp"

#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <cerrno>

#include <QCoreApplication>
#include <QDir>
#include <QRegularExpression>
#include <QSignalBlocker>

namespace gridlock {

GdbRankCoordinator::GdbRankCoordinator(QObject* parent) : IBackendCoordinator(parent) {
  (void)core::HpcIpcCleaner::sweepDefaultStaleSessionDirectories();
  m_miTranscript.setGridLockVersion(core::Version::string());
  connect(this, &GdbRankCoordinator::gdbOutputReceived, this, &IBackendCoordinator::consoleOutputReceived);
  connect(this, &GdbRankCoordinator::commandSentToGdb, this, &IBackendCoordinator::consoleCommandSent);
}
GdbRankCoordinator::~GdbRankCoordinator() { m_inDestructor = true; m_shuttingDown = true; QSignalBlocker b(this); stopAll(true); }

bool GdbRankCoordinator::applyFloatingPointTrapMask(int rankId,
                                                    uint32_t trapMask,
                                                    int cpuArchHint,
                                                    QString* outStatusMessage) {
  const int targetRank = (std::max)(0, rankId);
  if (trapMask != core::analyzers::kFpTrapNone) {
    setSignalDisposition(QStringLiteral("SIGFPE"), SignalDispositionFlag::StopAndPrint);
  }
  const auto arch = static_cast<core::hpc::CpuArch>(cpuArchHint);
  const QStringList cmds =
      core::analyzers::FloatingPointDiagnostics::buildGdbTrapCommands(trapMask, arch);
  if (cmds.isEmpty()) {
    if (outStatusMessage) {
      *outStatusMessage = QStringLiteral("FP Traps (Rank %1): unsupported architecture (%2)")
                              .arg(targetRank)
                              .arg(core::hpc::RegisterCatalog::architectureLabel(arch));
    }
    return false;
  }
  for (const QString& cmd : cmds) {
    sendDebuggerCommand(targetRank, cmd);
  }
  if (outStatusMessage) {
    *outStatusMessage = QStringLiteral("FP Traps (Rank %1): %2")
                            .arg(targetRank)
                            .arg(core::analyzers::FloatingPointDiagnostics::formatTrapMaskSummary(trapMask));
  }
  return true;
}

QStringList GdbRankCoordinator::buildGdbBaseArgs(bool loadUserGdbInit) {
  QStringList args = {QStringLiteral("--quiet")};
  if (!loadUserGdbInit) {
    args << QStringLiteral("--nx");
  }
  args << QStringLiteral("-iex") << QStringLiteral("set auto-load local-gdbinit off")
       << QStringLiteral("-iex") << QStringLiteral("set auto-load safe-path $debugdir:$datadir/auto-load")
       << QStringLiteral("-iex") << QStringLiteral("set auto-load scripts-directory $debugdir:$datadir/auto-load")
       << QStringLiteral("-iex") << QStringLiteral("set debuginfod enabled off")
       << QStringLiteral("--interpreter=mi3");
  return args;
}

void GdbRankCoordinator::setConsoleStyleEnabled(bool enabled) {
  const QString cmd = enabled ? QStringLiteral("217-gdb-set style enabled on\n")
                              : QStringLiteral("217-gdb-set style enabled off\n");
  for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) {
    if (m_processes[r] && !m_processes[r]->state.isExited() && !m_processes[r]->state.isRunning()) {
      writeCmd(r, cmd);
    }
  }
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
  const bool killRemoteStub = consumeTerminateRemoteTargetOnStop();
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
  const auto pendingMemReads = std::move(m_pendingPluginMemReads);
  const auto pendingMemWrites = std::move(m_pendingPluginMemWrites);
  const auto pendingEvals = std::move(m_pendingPluginEvals);
  const auto pendingTypes = std::move(m_pendingPluginTypeVars);
  m_pendingPluginMemReads.clear(); m_pendingPluginMemWrites.clear(); m_pendingPluginEvals.clear(); m_pendingPluginTypeVars.clear();
  ++m_sessionGeneration;
  m_processes.clear(); m_rankPids.clear(); m_varNameMap.clear(); m_varNameRevMap.clear();
  m_reverseRecordingRanks.clear();
  m_rankFrames.clear(); m_rankThreads.clear(); m_activeThreadIds.clear(); m_pendingFrameSelect.clear();
  m_rankArch.clear(); m_archRegisterNames.clear(); m_activeLaneIds.clear();
  m_rankBreakpointAddresses.clear(); m_rankSlidBreakpointIds.clear();
  m_pendingSiblingProbeRank = -1;
  m_evalTokenExprs.clear(); m_hoverTokenQueries.clear();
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
  if (!m_pthreadTraceDir.isEmpty()) { QDir(m_pthreadTraceDir).removeRecursively(); m_pthreadTraceDir.clear(); }
  m_pthreadTraceFile.clear();
  m_currentBinaryPath.clear();
  if (!m_inDestructor) {
    m_shuttingDown = prevShuttingDown;
  }
  if (!silentShutdown && !m_inDestructor) {
    const QString stopErr = QStringLiteral("Debug session stopped");
    for (auto it = pendingMemReads.constBegin(); it != pendingMemReads.constEnd(); ++it) {
      for (int tok : it.value()) emit pluginMemoryChunkReady(it.key(), tok, QByteArray{}, stopErr);
    }
    for (auto it = pendingMemWrites.constBegin(); it != pendingMemWrites.constEnd(); ++it) {
      for (int tok : it.value()) emit pluginMemoryWriteDone(it.key(), tok, stopErr);
    }
    for (int tok : pendingEvals) emit pluginExpressionReady(0, tok, false, stopErr);
    for (auto it = pendingTypes.constBegin(); it != pendingTypes.constEnd(); ++it) {
      emit pluginTypeReady(0, it.key(), false, stopErr);
    }
    if (hadActiveSession) { emit stackTraceUpdated(0, {}); emit threadsUpdated(0, {}); }
  }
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
