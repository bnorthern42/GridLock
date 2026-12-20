/// @file BatchLuaSession.cpp
/// @brief Implementation of headless build, GDB/MPI session orchestration, and stop inspection for Lua batch scripts.

#include "BatchLuaSession.hpp"

#include "core/Version.hpp"
#include "core/mpi/MpiLimits.hpp"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace gridlock::cli {

namespace {

bool hasElfMagic(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray hdr = f.read(4);
  return hdr.size() == 4 && hdr[0] == '\x7f' && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F';
}

QString formatShellQuotedArgs(const QStringList& args) {
  QStringList quoted;
  quoted.reserve(args.size());
  for (const QString& tok : args) {
    if (tok.isEmpty() || tok.contains(QLatin1Char(' ')) ||
        tok.contains(QLatin1Char('\t')) || tok.contains(QLatin1Char('"'))) {
      QString esc = tok;
      esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
          .replace(QLatin1Char('"'), QStringLiteral("\\\""));
      quoted.append(QStringLiteral("\"%1\"").arg(esc));
    } else {
      quoted.append(tok);
    }
  }
  return quoted.join(QLatin1Char(' '));
}

QString escapeHtml(const QString& in) {
  QString out;
  out.reserve(in.size() + 16);
  for (const QChar c : in) {
    switch (c.unicode()) {
      case '&': out.append(QStringLiteral("&amp;")); break;
      case '<': out.append(QStringLiteral("&lt;")); break;
      case '>': out.append(QStringLiteral("&gt;")); break;
      case '"': out.append(QStringLiteral("&quot;")); break;
      case '\'': out.append(QStringLiteral("&#39;")); break;
      default: out.append(c); break;
    }
  }
  return out;
}

bool needsShellExecution(const QString& cmd) {
  for (const QChar c : cmd) {
    if (c == QLatin1Char('|') || c == QLatin1Char('&') || c == QLatin1Char(';') ||
        c == QLatin1Char('>') || c == QLatin1Char('<') || c == QLatin1Char('$') ||
        c == QLatin1Char('`')) {
      return true;
    }
  }
  return false;
}

}  // namespace

BatchLuaSession::BatchLuaSession() {
  m_report.toolVersion = gridlock::core::Version::string();
  m_report.startedAtUtc = QDateTime::currentDateTimeUtc();
}

BatchLuaSession::~BatchLuaSession() { stopSession(); }

void BatchLuaSession::requestCancel() {
  m_cancelled = true;
  if (m_activeBuildProcess && m_activeBuildProcess->state() != QProcess::NotRunning) {
    m_activeBuildProcess->kill();
  }
  if (m_activeLoop && m_activeLoop->isRunning()) {
    m_activeLoop->quit();
  }
  if (m_coordinator) {
    m_coordinator->stopAll(true);
  }
}

void BatchLuaSession::stopSession() {
  if (m_activeBuildProcess && m_activeBuildProcess->state() != QProcess::NotRunning) {
    m_activeBuildProcess->kill();
    m_activeBuildProcess->waitForFinished(1000);
  }
  if (m_activeLoop && m_activeLoop->isRunning()) {
    m_activeLoop->quit();
  }
  if (m_coordinator) {
    m_coordinator->stopAll(true);
    m_coordinator.reset();
  }
  m_sessionStarted = false;
  m_pausedByScript = false;
  m_pendingStops.clear();
}

BatchBuildResult BatchLuaSession::runBuild(const QString& dir,
                                           const QString& command,
                                           const QString& profile,
                                           const QStringList& args,
                                           const QHash<QString, QString>& envVars,
                                           int timeoutMs) {
  BatchBuildResult res;
  if (m_cancelled) {
    res.errorMessage = QStringLiteral("Build cancelled.");
    return res;
  }

  const QString workDir = dir.trimmed().isEmpty() ? QDir::currentPath()
                                                  : QFileInfo(dir.trimmed()).absoluteFilePath();
  if (!QFileInfo(workDir).isDir()) {
    res.errorMessage = QStringLiteral("Build directory does not exist: %1").arg(workDir);
    res.stderrText = res.errorMessage;
    return res;
  }

  QString program;
  QStringList procArgs;
  const QString trimmedCmd = command.trimmed();
  if (!trimmedCmd.isEmpty()) {
    if (!args.isEmpty()) {
      program = trimmedCmd;
      procArgs = args;
    } else if (needsShellExecution(trimmedCmd)) {
      program = QStringLiteral("/bin/sh");
      procArgs = {QStringLiteral("-c"), trimmedCmd};
    } else {
      const QStringList parts = QProcess::splitCommand(trimmedCmd);
      if (parts.isEmpty()) {
        res.errorMessage = QStringLiteral("Empty build command.");
        res.stderrText = res.errorMessage;
        return res;
      }
      program = parts.first();
      procArgs = parts.mid(1);
    }
  } else {
    const QDir d(workDir);
    if (d.exists(QStringLiteral("meson.build"))) {
      program = QStringLiteral("meson");
      procArgs = {QStringLiteral("compile"), QStringLiteral("-C"), QStringLiteral("builddir")};
      procArgs.append(args);
    } else if (d.exists(QStringLiteral("CMakeLists.txt"))) {
      program = QStringLiteral("cmake");
      procArgs = {QStringLiteral("--build"), QStringLiteral("build")};
      if (!profile.trimmed().isEmpty()) {
        procArgs << QStringLiteral("--config") << profile.trimmed();
      }
      procArgs.append(args);
    } else if (d.exists(QStringLiteral("Makefile")) || d.exists(QStringLiteral("makefile"))) {
      program = QStringLiteral("make");
      procArgs = args;
    } else {
      res.errorMessage = QStringLiteral("No build command specified and no build system detected in %1").arg(workDir);
      res.stderrText = res.errorMessage;
      return res;
    }
  }

  QProcess proc;
  m_activeBuildProcess = &proc;
  auto clearProc = qScopeGuard([this]() { m_activeBuildProcess = nullptr; });

  proc.setWorkingDirectory(workDir);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  for (auto it = envVars.constBegin(); it != envVars.constEnd(); ++it) {
    env.insert(it.key(), it.value());
  }
  proc.setProcessEnvironment(env);

  QEventLoop loop;
  m_activeLoop = &loop;
  auto clearLoop = qScopeGuard([this]() { m_activeLoop = nullptr; });

  bool timedOut = false;
  QObject::connect(&proc, &QProcess::readyReadStandardOutput, &loop, [&]() {
    res.stdoutText.append(QString::fromUtf8(proc.readAllStandardOutput()));
  });
  QObject::connect(&proc, &QProcess::readyReadStandardError, &loop, [&]() {
    res.stderrText.append(QString::fromUtf8(proc.readAllStandardError()));
  });
  QObject::connect(&proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), &loop,
                   [&](int code, QProcess::ExitStatus status) {
                     res.exitCode = (status == QProcess::NormalExit) ? code : -1;
                     loop.quit();
                   });
  QObject::connect(&proc, &QProcess::errorOccurred, &loop, [&](QProcess::ProcessError err) {
    if (err == QProcess::FailedToStart) {
      res.errorMessage = QStringLiteral("Failed to start build command '%1': %2")
                             .arg(program, proc.errorString());
      res.stderrText.append(res.errorMessage);
      loop.quit();
    }
  });

  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
    timedOut = true;
    proc.kill();
    loop.quit();
  });
  timer.start(std::clamp(timeoutMs > 0 ? timeoutMs : 60000, 100, 3'600'000));

  proc.start(program, procArgs);
  if (proc.state() != QProcess::NotRunning || !res.errorMessage.isEmpty()) {
    if (res.errorMessage.isEmpty()) loop.exec();
  }
  timer.stop();

  if (proc.state() != QProcess::NotRunning) {
    proc.kill();
    proc.waitForFinished(1000);
  }
  res.stdoutText.append(QString::fromUtf8(proc.readAllStandardOutput()));
  res.stderrText.append(QString::fromUtf8(proc.readAllStandardError()));

  if (timedOut) {
    res.exitCode = -1;
    res.errorMessage = QStringLiteral("Build timed out after %1 ms.").arg(timeoutMs);
    res.stderrText.append(QLatin1Char('\n') + res.errorMessage);
  }
  res.ok = !timedOut && !m_cancelled && res.errorMessage.isEmpty() && res.exitCode == 0;
  return res;
}

bool BatchLuaSession::configureLaunch(const BatchLaunchSpec& spec, QString* errorOut) {
  stopSession();
  m_launchConfigured = false;
  m_exitedRanks.clear();
  m_crashedRanks.clear();
  m_rankExitCodes.clear();
  m_latestLocals.clear();
  m_latestStacks.clear();
  m_latestRegisters.clear();
  m_targetStdout.clear();
  m_targetStderr.clear();
  m_sessionError.clear();

  if (spec.ranks < 1 || spec.ranks > gridlock::core::mpi::kMaxMpiRanks) {
    if (errorOut) {
      *errorOut = QStringLiteral("Invalid rank count %1 (expected 1..%2).")
                      .arg(spec.ranks)
                      .arg(gridlock::core::mpi::kMaxMpiRanks);
    }
    return false;
  }

  const QString rawProg = spec.program.trimmed();
  const QFileInfo progInfo(rawProg);
  if (rawProg.isEmpty() || !progInfo.exists() || !progInfo.isFile() || !progInfo.isReadable()) {
    if (errorOut) *errorOut = QStringLiteral("Target binary does not exist or is not readable: %1").arg(rawProg);
    return false;
  }
  const QString absProg = progInfo.absoluteFilePath();
  if (hasElfMagic(absProg) && !progInfo.isExecutable()) {
    if (errorOut) *errorOut = QStringLiteral("Target ELF binary is not executable: %1").arg(absProg);
    return false;
  }

  m_launchSpec = spec;
  m_launchSpec.program = absProg;
  if (m_launchSpec.workingDir.trimmed().isEmpty()) {
    m_launchSpec.workingDir = QDir::currentPath();
  }
  m_launchConfigured = true;
  populateReportMetadata();
  return true;
}

int BatchLuaSession::addBreakpointRule(BatchBreakpointRule rule) {
  rule.id = m_nextBreakpointId++;
  const QString loc = rule.location.trimmed();
  const int colon = loc.lastIndexOf(QLatin1Char(':'));
  if (colon > 0 && colon + 1 < loc.size()) {
    bool ok = false;
    const int ln = loc.mid(colon + 1).toInt(&ok);
    if (ok && ln > 0) {
      rule.file = loc.left(colon).trimmed();
      rule.line = ln;
    } else {
      rule.symbol = loc;
    }
  } else {
    rule.symbol = loc;
  }

  m_breakpoints.append(rule);
  if (m_coordinator && m_sessionStarted) {
    armBreakpointOnCoordinator(m_breakpoints.last());
  }
  return rule.id;
}

void BatchLuaSession::armBreakpointOnCoordinator(const BatchBreakpointRule& rule) {
  if (!m_coordinator || !rule.enabled) return;
  const int rankFilter = (rule.rankFilter.size() == 1) ? *rule.rankFilter.cbegin() : -1;
  if (!rule.file.isEmpty() && rule.line > 0) {
    if (rule.once && rule.rankFilter.size() <= 1) {
      m_coordinator->insertTemporaryBreakpoint(rule.file, rule.line, rule.condition, rankFilter);
    } else {
      m_coordinator->setBreakpoint(rule.file, rule.line, rule.condition, rankFilter);
    }
  } else if (!rule.symbol.isEmpty()) {
    m_coordinator->setSymbolicBreakpoint(rule.symbol, rule.condition, rankFilter, true);
  }
}

void BatchLuaSession::disarmBreakpointOnCoordinator(const BatchBreakpointRule& rule) {
  if (!m_coordinator) return;
  if (!rule.file.isEmpty() && rule.line > 0) {
    m_coordinator->setBreakpointEnabled(rule.file, rule.line, false);
  } else if (!rule.symbol.isEmpty()) {
    m_coordinator->setSymbolicBreakpointEnabled(rule.symbol, false);
  }
}

QVector<int> BatchLuaSession::matchRulesForStop(const BatchStopEvent& ev) const {
  QVector<int> matched;
  const QString baseFile = QFileInfo(ev.file).fileName();
  for (int i = 0; i < m_breakpoints.size(); ++i) {
    const auto& rule = m_breakpoints[i];
    if (!rule.enabled) continue;
    if (rule.once && rule.hitCount > 0) continue;
    if (!rule.rankFilter.isEmpty() && !rule.rankFilter.contains(ev.rank)) continue;

    bool locMatch = false;
    if (!rule.file.isEmpty() && rule.line > 0) {
      if (rule.line == ev.line &&
          (rule.file == ev.file || QFileInfo(rule.file).fileName() == baseFile)) {
        locMatch = true;
      }
    } else if (!rule.symbol.isEmpty()) {
      if (ev.function == rule.symbol ||
          ev.function.startsWith(rule.symbol + QLatin1Char('(')) ||
          ev.function.endsWith(QStringLiteral("::") + rule.symbol)) {
        locMatch = true;
      }
    }
    if (locMatch) matched.append(i);
  }
  return matched;
}

bool BatchLuaSession::startCoordinator(QString* errorOut) {
  if (!m_launchConfigured) {
    if (errorOut) *errorOut = QStringLiteral("No target configured. Call batch.launch(...) before batch.run().");
    return false;
  }

  m_coordinator = std::make_unique<gridlock::GdbRankCoordinator>();
  QString envErr;
  if (!m_coordinator->validateLaunchEnvironment(m_launchSpec.ranks, &envErr)) {
    if (errorOut) {
      *errorOut = envErr.isEmpty() ? QStringLiteral("GDB/MPI launch environment preflight failed.") : envErr;
    }
    m_coordinator.reset();
    return false;
  }

  m_coordinator->clearBreakpoints();
  m_coordinator->setTargetExecutionContext(
      m_launchSpec.args.isEmpty() ? QString() : formatShellQuotedArgs(m_launchSpec.args),
      m_launchSpec.workingDir);

  if (!m_launchSpec.envVars.isEmpty()) {
    const QHash<QString, QString> extraEnv = m_launchSpec.envVars;
    m_coordinator->setLaunchHookCallback(
        [extraEnv](const QString&, const QString&, int32_t, uint32_t,
                   QProcessEnvironment& env, QStringList&, QStringList&) {
          for (auto it = extraEnv.constBegin(); it != extraEnv.constEnd(); ++it) {
            env.insert(it.key(), it.value());
          }
        });
  }

  for (const auto& rule : std::as_const(m_breakpoints)) {
    armBreakpointOnCoordinator(rule);
  }

  QObject::connect(m_coordinator.get(), &IBackendCoordinator::programOutputReceived,
                   m_coordinator.get(), [this](int, const QString& text, bool isErr) {
                     if (isErr) m_targetStderr.append(text);
                     else m_targetStdout.append(text);
                   });
  QObject::connect(m_coordinator.get(), &IBackendCoordinator::targetOutputReceived,
                   m_coordinator.get(), [this](const QString& cat, const QString& text) {
                     if (cat == QLatin1String("stderr")) m_targetStderr.append(text);
                     else m_targetStdout.append(text);
                   });
  QObject::connect(m_coordinator.get(), &IBackendCoordinator::sessionErrorOccurred,
                   m_coordinator.get(), [this](const QString& errMsg) {
                     m_sessionError = errMsg;
                     if (m_activeLoop && m_activeLoop->isRunning()) m_activeLoop->quit();
                   });
  QObject::connect(m_coordinator.get(), &gridlock::GdbRankCoordinator::rankProcessCrashed,
                   m_coordinator.get(), [this](int rankId, const QString& reason) {
                     m_crashedRanks.insert(rankId);
                     m_sessionError = QStringLiteral("Rank %1 terminated unexpectedly: %2").arg(rankId).arg(reason);
                     if (m_activeLoop && m_activeLoop->isRunning()) m_activeLoop->quit();
                   });
  QObject::connect(m_coordinator.get(), &IBackendCoordinator::stackTraceUpdated,
                   m_coordinator.get(), [this](int rankId, const QVector<StackFrameEntry>& frames) {
                     m_latestStacks[rankId] = frames;
                   });
  QObject::connect(m_coordinator.get(), &gridlock::GdbRankCoordinator::localsUpdated,
                   m_coordinator.get(), [this](int rankId, const QJsonArray& locals) {
                     m_latestLocals[rankId] = locals;
                   });
  QObject::connect(m_coordinator.get(), &IBackendCoordinator::registersUpdated,
                   m_coordinator.get(), [this](int rankId, const QJsonArray& regs) {
                     m_latestRegisters[rankId] = regs;
                   });
  QObject::connect(m_coordinator.get(), &gridlock::GdbRankCoordinator::gdbOutputReceived,
                   m_coordinator.get(), [this](int rankId, const QString& line) {
                     if (line.startsWith(QLatin1String("=thread-group-exited")) ||
                         (line.startsWith(QLatin1String("*stopped")) &&
                          line.contains(QLatin1String("reason=\"exited")))) {
                       static const QRegularExpression exitCodeRe(QStringLiteral("exit-code=\"([^\"]+)\""));
                       if (const auto m = exitCodeRe.match(line); m.hasMatch()) {
                         bool ok = false;
                         const int code = m.captured(1).toInt(&ok, 0);
                         if (ok) m_rankExitCodes[rankId] = code;
                       } else if (!m_rankExitCodes.contains(rankId)) {
                         m_rankExitCodes[rankId] = 0;
                       }
                       if (line.contains(QLatin1String("reason=\"exited-signalled\""))) {
                         m_crashedRanks.insert(rankId);
                       }
                     }
                   });
  QObject::connect(m_coordinator.get(), &gridlock::GdbRankCoordinator::rankStateChanged,
                   m_coordinator.get(), [this](int rankId, const RankState& st) {
                     if (st.isExited()) {
                       m_exitedRanks.insert(rankId);
                       if (m_exitedRanks.size() >= m_launchSpec.ranks &&
                           m_activeLoop && m_activeLoop->isRunning()) {
                         QTimer::singleShot(40, m_activeLoop, &QEventLoop::quit);
                       }
                     }
                   });
  QObject::connect(m_coordinator.get(), &IBackendCoordinator::rankStopped,
                   m_coordinator.get(),
                   [this](int rankId, int threadId, const QString& stopReason,
                          const QString& file, int lineNum, const QString& func, uint64_t pc) {
                     BatchStopEvent ev;
                     ev.rank = rankId;
                     ev.threadId = threadId > 0 ? threadId : 1;
                     ev.reason = stopReason;
                     ev.file = file;
                     ev.line = lineNum;
                     ev.function = func;
                     ev.pc = pc;
                     m_pendingStops.enqueue(ev);
                     if (m_activeLoop && m_activeLoop->isRunning()) {
                       m_activeLoop->quit();
                     }
                   });

  m_sessionStarted = true;
  m_pausedByScript = false;
  m_coordinator->launchParallelSession(m_launchSpec.program, m_launchSpec.ranks);
  if (m_launchSpec.trapFpe) {
    m_coordinator->setSignalDisposition(QStringLiteral("SIGFPE"), SignalDispositionFlag::StopAndPrint);
  }
  return true;
}

BatchRunStatus BatchLuaSession::runOrContinue(bool resumeExisting, const StopDispatcher& onStop) {
  BatchRunStatus status;
  QElapsedTimer wallTimer;
  wallTimer.start();

  if (!m_sessionStarted) {
    QString startErr;
    if (!startCoordinator(&startErr)) {
      status.ok = false;
      status.errorMessage = startErr;
      return status;
    }
  } else if (resumeExisting && m_coordinator) {
    m_pausedByScript = false;
    m_coordinator->continueAll();
  }

  const int timeoutMs = std::clamp(m_launchSpec.timeoutMs > 0 ? m_launchSpec.timeoutMs : 30000, 200, 3'600'000);
  QSet<int> steppedRanks;
  bool abortedByCallback = false;

  while (!m_cancelled && !abortedByCallback) {
    // Drain any queued stops safely outside Qt signal frames.
    while (!m_pendingStops.isEmpty() && !m_cancelled && !abortedByCallback) {
      const BatchStopEvent ev = m_pendingStops.dequeue();
      if (ev.reason.contains(QLatin1String("exited"))) continue;

      const QVector<int> matched = matchRulesForStop(ev);
      const bool wasStep = steppedRanks.remove(ev.rank);

      if (matched.isEmpty() && !wasStep) {
        if (ev.reason.contains(QLatin1String("signal-received")) &&
            !ev.reason.contains(QLatin1String("SIGTRAP")) &&
            !ev.reason.contains(QLatin1String("SIGINT"))) {
          m_crashedRanks.insert(ev.rank);
          status.ok = false;
          status.errorMessage = QStringLiteral("Rank %1 stopped on signal (%2)").arg(ev.rank).arg(ev.reason);
          break;
        }
        if (m_coordinator && !m_exitedRanks.contains(ev.rank)) {
          m_coordinator->continueExecution(ev.rank + 1);
        }
        continue;
      }

      BatchStopAction nextAction = BatchStopAction::Continue;
      bool abortScript = false;
      if (onStop && !matched.isEmpty()) {
        nextAction = onStop(ev, matched, &abortScript);
      }

      for (const int idx : matched) {
        if (idx >= 0 && idx < m_breakpoints.size()) {
          ++m_breakpoints[idx].hitCount;
          if (m_breakpoints[idx].once) {
            m_breakpoints[idx].enabled = false;
            disarmBreakpointOnCoordinator(m_breakpoints[idx]);
          }
        }
      }

      if (abortScript || m_cancelled) {
        abortedByCallback = true;
        status.ok = false;
        break;
      }
      if (nextAction == BatchStopAction::Stop) {
        m_pausedByScript = true;
        status.stoppedByScript = true;
        status.ok = true;
        status.stdoutText = m_targetStdout;
        status.stderrText = m_targetStderr;
        populateReportMetadata();
        return status;
      }
      if (m_coordinator && !m_exitedRanks.contains(ev.rank)) {
        if (nextAction == BatchStopAction::Step) {
          steppedRanks.insert(ev.rank);
          m_coordinator->stepOver(ev.rank + 1);
        } else {
          m_coordinator->continueExecution(ev.rank + 1);
        }
      }
    }

    if (abortedByCallback || m_cancelled || !m_sessionError.isEmpty() || !m_crashedRanks.isEmpty()) break;
    if (m_exitedRanks.size() >= m_launchSpec.ranks) {
      status.exited = true;
      break;
    }

    const qint64 remainingMs = static_cast<qint64>(timeoutMs) - wallTimer.elapsed();
    if (remainingMs <= 0) {
      status.timedOut = true;
      status.ok = false;
      status.errorMessage = QStringLiteral("Target execution timed out after %1 ms.").arg(timeoutMs);
      if (m_coordinator) m_coordinator->haltAll();
      break;
    }

    QEventLoop loop;
    m_activeLoop = &loop;
    auto clearLoop = qScopeGuard([this]() { m_activeLoop = nullptr; });

    QTimer waitTimer(&loop);
    waitTimer.setSingleShot(true);
    QObject::connect(&waitTimer, &QTimer::timeout, &loop, &QEventLoop::quit);
    waitTimer.start(static_cast<int>(std::min<qint64>(remainingMs, 500)));
    loop.exec();
  }

  for (auto it = m_rankExitCodes.constBegin(); it != m_rankExitCodes.constEnd(); ++it) {
    if (it.value() != 0) {
      status.targetExitCode = it.value();
      break;
    }
  }
  if (!m_sessionError.isEmpty() && status.errorMessage.isEmpty()) {
    status.errorMessage = m_sessionError;
  }
  status.stdoutText = m_targetStdout;
  status.stderrText = m_targetStderr;
  status.ok = !status.timedOut && !m_cancelled && m_crashedRanks.isEmpty() &&
              m_sessionError.isEmpty() && status.targetExitCode == 0;

  m_report.durationMs = wallTimer.elapsed();
  m_report.timedOut = status.timedOut;
  m_report.targetExitedCleanly = status.exited && status.ok;
  m_report.exitCode = status.ok ? 0 : (status.targetExitCode != 0 ? status.targetExitCode : 1);
  m_report.summaryStatus = status.timedOut ? QStringLiteral("timeout")
                                           : (status.ok ? QStringLiteral("passed") : QStringLiteral("failed"));
  m_report.stdoutText = m_targetStdout;
  m_report.stderrText = m_targetStderr;
  populateReportMetadata();
  return status;
}

bool BatchLuaSession::evalExpression(int rank, const QString& expr, QString* outValue, QString* outError) {
  if (!m_coordinator || !m_sessionStarted) {
    if (outError) *outError = QStringLiteral("No active debug session.");
    return false;
  }
  int token = -1;
  const int rc = m_coordinator->requestPluginExpressionEval(rank, expr, &token);
  if (rc < 0 || token < 0) {
    if (outError) *outError = QStringLiteral("Expression evaluation request rejected for rank %1.").arg(rank);
    return false;
  }

  QEventLoop loop;
  bool gotReply = false;
  bool evalOk = false;
  QString reply;

  auto conn = QObject::connect(
      m_coordinator.get(), &gridlock::GdbRankCoordinator::pluginExpressionReady, &loop,
      [&](int r, int tok, bool ok, const QString& resOrErr) {
        if (r == rank && tok == token) {
          gotReply = true;
          evalOk = ok;
          reply = resOrErr;
          loop.quit();
        }
      });

  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2500);
  loop.exec();
  QObject::disconnect(conn);

  if (!gotReply) {
    m_coordinator->cancelPluginEvalRequest(token);
    if (outError) *outError = QStringLiteral("Timed out evaluating expression '%1'.").arg(expr);
    return false;
  }
  if (!evalOk) {
    if (outError) *outError = reply.isEmpty() ? QStringLiteral("Evaluation failed.") : reply;
    return false;
  }
  if (outValue) *outValue = reply;
  return true;
}

QJsonArray BatchLuaSession::queryLocals(int rank) {
  if (!m_coordinator || !m_sessionStarted) return {};
  QEventLoop loop;
  bool gotReply = false;
  QJsonArray result;

  auto conn = QObject::connect(
      m_coordinator.get(), &gridlock::GdbRankCoordinator::localsUpdated, &loop,
      [&](int r, const QJsonArray& arr) {
        if (r == rank) {
          gotReply = true;
          result = arr;
          loop.quit();
        }
      });

  m_coordinator->requestFrameLocals(rank);
  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2000);
  loop.exec();
  QObject::disconnect(conn);

  return gotReply ? result : m_latestLocals.value(rank);
}

QVector<StackFrameEntry> BatchLuaSession::queryBacktrace(int rank, int maxDepth) {
  if (!m_coordinator || !m_sessionStarted) return {};
  QEventLoop loop;
  bool gotReply = false;
  QVector<StackFrameEntry> frames;

  auto conn = QObject::connect(
      m_coordinator.get(), &IBackendCoordinator::stackTraceUpdated, &loop,
      [&](int r, const QVector<StackFrameEntry>& fr) {
        if (r == rank) {
          gotReply = true;
          frames = fr;
          loop.quit();
        }
      });

  m_coordinator->requestStackAndThreads(rank);
  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2000);
  loop.exec();
  QObject::disconnect(conn);

  QVector<StackFrameEntry> out = gotReply ? frames : m_latestStacks.value(rank);
  if (maxDepth > 0 && out.size() > maxDepth) {
    out.resize(maxDepth);
  }
  return out;
}

QJsonArray BatchLuaSession::queryRegisters(int rank) {
  if (!m_coordinator || !m_sessionStarted) return {};
  QEventLoop loop;
  bool gotReply = false;
  QJsonArray regs;

  auto conn = QObject::connect(
      m_coordinator.get(), &IBackendCoordinator::registersUpdated, &loop,
      [&](int r, const QJsonArray& arr) {
        if (r == rank) {
          gotReply = true;
          regs = arr;
          loop.quit();
        }
      });

  m_coordinator->sendCommand(rank, QStringLiteral("-data-list-register-values x"));
  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2000);
  loop.exec();
  QObject::disconnect(conn);

  if (gotReply && !regs.isEmpty()) return regs;
  if (const auto cached = m_latestRegisters.value(rank); !cached.isEmpty()) return cached;

  QJsonArray fallback;
  const RankState st = m_coordinator->getRankState(rank);
  for (auto it = st.registers.constBegin(); it != st.registers.constEnd(); ++it) {
    fallback.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("r%1").arg(it.key())},
                                {QStringLiteral("value"), it.value()}});
  }
  return fallback;
}

bool BatchLuaSession::readMemoryBytes(int rank,
                                      uint64_t address,
                                      int length,
                                      QByteArray* outBytes,
                                      QString* outError) {
  if (!m_coordinator || !m_sessionStarted) {
    if (outError) *outError = QStringLiteral("No active debug session.");
    return false;
  }
  if (length <= 0 || length > kMaxSafeMemoryReadBytes) {
    if (outError) {
      *outError = QStringLiteral("Invalid memory read length %1 (allowed 1..%2).")
                      .arg(length)
                      .arg(kMaxSafeMemoryReadBytes);
    }
    return false;
  }

  const int token = m_coordinator->allocatePluginMiToken();
  QEventLoop loop;
  bool gotReply = false;
  QByteArray data;
  QString errStr;

  auto conn = QObject::connect(
      m_coordinator.get(), &gridlock::GdbRankCoordinator::pluginMemoryChunkReady, &loop,
      [&](int r, int tok, const QByteArray& bytes, const QString& err) {
        if (r == rank && tok == token) {
          gotReply = true;
          data = bytes;
          errStr = err;
          loop.quit();
        }
      });

  m_coordinator->sendPluginMemoryRead(rank, token, address, static_cast<size_t>(length));
  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2500);
  loop.exec();
  QObject::disconnect(conn);

  if (!gotReply) {
    m_coordinator->cancelPluginMemoryRequest(rank, token);
    if (outError) *outError = QStringLiteral("Timed out reading target memory.");
    return false;
  }
  if (!errStr.isEmpty()) {
    if (outError) *outError = errStr;
    return false;
  }
  if (outBytes) *outBytes = data;
  return true;
}

void BatchLuaSession::populateReportMetadata() {
  m_report.targetPath = m_launchSpec.program;
  m_report.targetArgs = m_launchSpec.args;
  m_report.requestedRanks = m_launchSpec.ranks;
  m_report.timeoutSeconds = std::max(1, m_launchSpec.timeoutMs / 1000);
}

bool BatchLuaSession::exportReport(const QString& path, const QString& format, QString* errorOut) const {
  const QString fmt = format.trimmed().toLower();
  if (fmt == QLatin1String("html")) {
    const QFileInfo fi(path);
    if (!fi.absolutePath().isEmpty()) QDir().mkpath(fi.absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
      if (errorOut) *errorOut = f.errorString();
      return false;
    }
    QString html = QStringLiteral(
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>GridLock Batch Report</title></head>"
        "<body><h1>GridLock Batch Report</h1>"
        "<p><strong>Target:</strong> %1</p>"
        "<p><strong>Status:</strong> %2 (exit code %3, ranks: %4)</p>"
        "<h2>Findings (%5)</h2><ul>")
                       .arg(escapeHtml(m_report.targetPath),
                            escapeHtml(m_report.summaryStatus))
                       .arg(m_report.exitCode)
                       .arg(m_report.requestedRanks)
                       .arg(m_report.findings.size());
    for (const auto& finding : m_report.findings) {
      html.append(QStringLiteral("<li><strong>%1</strong>: %2</li>")
                      .arg(escapeHtml(finding.ruleId), escapeHtml(finding.message)));
    }
    html.append(QStringLiteral("</ul></body></html>\n"));
    f.write(html.toUtf8());
    if (!f.commit()) {
      if (errorOut) *errorOut = f.errorString();
      return false;
    }
    return true;
  }

  const auto parsed = BatchReportExporter::parseFormat(fmt.isEmpty() ? QStringLiteral("json") : fmt);
  if (!parsed.has_value()) {
    if (errorOut) *errorOut = QStringLiteral("Unsupported report format '%1' (expected json, sarif, junit, or html).").arg(format);
    return false;
  }
  return BatchReportExporter::writeToFileOrStdout(m_report, *parsed, path, errorOut);
}

}  // namespace gridlock::cli
