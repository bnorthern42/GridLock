/**
 * @file DapCoordinatorEvents.cpp
 * @brief Incoming DAP response/event dispatch, process error/exit handlers, and async heatmap reads.
 */

#include "DapCoordinator.hpp"

#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QStringList>
#include <QtConcurrent/QtConcurrent>

#include "../memory/NativeMemoryReader.hpp"
#include "core/managers/ConfigManager.hpp"
#include <algorithm>
#include <utility>

void DapCoordinator::handleMessage(const QJsonObject& message) {
  // Log incoming DAP traffic only when opt-in GRIDLOCK_DAP_TRACE or gridlock.dap debug logging is enabled.
  if (isTraceLoggingEnabled()) {
    if (message["type"].toString() == "response" && message["command"].toString() == "evaluate") {
      logDapTrace("[DAP Sniffer] Evaluate Response:", message);
    } else {
      logDapTrace("[DAP Sniffer] RX:", message);
    }
  }

  const QString type = message["type"].toString();
  if (type == "response") {
    const int respSeq = message["request_seq"].toInt(-1);
    if (respSeq > 0) {
      m_pendingRequests.remove(respSeq);
      if (m_pendingRequests.isEmpty() && m_requestTimeoutTimer) m_requestTimeoutTimer->stop();
    }
    const QString command = message["command"].toString();
    const bool okResp = message["success"].toBool(true);
    if (!okResp) {
      QString errMsg = message["message"].toString().trimmed();
      if (errMsg.isEmpty()) {
        errMsg = message["body"].toObject()["error"].toObject()["format"].toString().trimmed();
      }
      if (errMsg.isEmpty()) errMsg = QStringLiteral("DAP %1 failed").arg(command);
      if (respSeq > 0) {
        if (m_stackTraceRequests.contains(respSeq)) {
          const int rankId = m_stackTraceRequests.take(respSeq);
          invalidateActiveFrames(rankId);
          emit stackTraceUpdated(rankId, {});
          if (m_pendingStoppedEvents.contains(rankId)) {
            const PendingStoppedEvent stopEv = m_pendingStoppedEvents.take(rankId);
            emit rankStopped(rankId, stopEv.threadId, stopEv.reason, QString(), 0, QString(), 0ULL);
          }
        }
        if (m_scopesRequests.contains(respSeq)) {
          emit scopesUpdated(m_scopesRequests.take(respSeq), QJsonArray{});
        }
        if (m_varChildRequests.contains(respSeq)) {
          const auto cr = m_varChildRequests.take(respSeq);
          emit variableChildrenUpdated(cr.first, cr.second, {});
        }
        if (m_variablesRequests.contains(respSeq)) {
          const auto pair = m_variablesRequests.take(respSeq);
          emit localsUpdated(pair.first, pair.second, QJsonArray{});
        }
        if (m_registersRequests.contains(respSeq) || m_registerGroupRequests.contains(respSeq)) {
          handleRegistersVariablesResponse(respSeq, false, QJsonArray{});
        }
        m_memoryRequests.remove(respSeq);
        m_heatmapRequests.remove(respSeq);
        m_dataBpInfoRequests.remove(respSeq);
        m_setBreakpointsRequests.remove(respSeq);
        if (m_setVariableRequests.contains(respSeq)) {
          const auto sv = m_setVariableRequests.take(respSeq);
          sendDebuggerCommand(sv.rankId, QStringLiteral("expr %1 = %2").arg(sv.expression, sv.newValue));
          const int activeFrame = activeFrameId(sv.rankId);
          if (activeFrame >= 0) requestScopes(activeFrame, sv.rankId);
        }
        if (m_replRequests.contains(respSeq)) {
          emit debuggerConsoleOutput(m_replRequests.take(respSeq), errMsg, true);
        }
        if (m_sizeFallbackRequests.contains(respSeq)) {
          const auto pair = m_sizeFallbackRequests.take(respSeq);
          emit expressionEvaluated(pair.first, pair.second, QStringLiteral("Error: ") + errMsg);
        } else if (m_evaluateRequests.contains(respSeq)) {
          const auto pair = m_evaluateRequests.take(respSeq);
          if (!tryFallbackSizeEvaluate(pair.first, pair.second, errMsg)) {
            emit expressionEvaluated(pair.first, pair.second, QStringLiteral("Error: ") + errMsg);
          }
        }
      }
      emit errorOccurred(errMsg);
      if (command == QLatin1String("initialize") || command == QLatin1String("attach") ||
          command == QLatin1String("launch")) {
        terminateSession();
        emit sessionErrorOccurred(errMsg);
      }
      emit messageReceived(message);
      return;
    }

    if (command == "initialize") {
      // Dispatch live PID `attach` when `attachToProcess(pid)` initiated this session.
      if (m_pendingAttachPid > 0) {
        const qint64 attachPid = m_pendingAttachPid;
        m_pendingAttachPid = 0;
        sendRequest("attach", QJsonObject{{"pid", attachPid}, {"stopOnEntry", true}});
        emit messageReceived(message);
        return;
      }
      // Upon `initialize` response, send `launch` configured from execution context / `ProjectSettings`.
      const auto settings = gridlock::core::ConfigManager::instance().loadProjectSettings();
      const QString programToLaunch =
          m_currentBinaryPath.isEmpty() ? QString::fromStdString(settings.targetBinary) : m_currentBinaryPath;
      QString rawArgs = targetArguments().trimmed();
      if (rawArgs.isEmpty()) {
        rawArgs = !settings.targetArguments.isEmpty()
                      ? settings.targetArguments.trimmed()
                      : QString::fromStdString(settings.programArguments).trimmed();
      }
      QString cwd = workingDirectory().trimmed();
      if (cwd.isEmpty()) cwd = QString::fromStdString(settings.workingDirectory).trimmed();
      const QString wsRoot = gridlock::core::ConfigManager::instance().workspacePath().trimmed();
      if (cwd.isEmpty()) cwd = wsRoot;
      if (cwd.isEmpty()) cwd = QFileInfo(programToLaunch).absolutePath();
      const QString trustRoot = !wsRoot.isEmpty() ? wsRoot : cwd;
      const bool trusted =
          !trustRoot.isEmpty() && gridlock::core::ConfigManager::instance().isWorkspaceTrusted(trustRoot);
      sendRequest(QStringLiteral("launch"),
                  buildLaunchArguments(programToLaunch, rawArgs,
                                       QString::fromStdString(settings.environmentVariables), cwd, trusted));
    } else if (command == "stackTrace") {
      // Parse up to 64 unwound stack frames, cache frame descriptors, and broadcast `stackTraceUpdated`.
      if (m_stackTraceRequests.contains(respSeq)) {
        const int rankId = m_stackTraceRequests.take(respSeq);
        const QJsonArray stackFrames = message["body"].toObject()["stackFrames"].toArray();
        QVector<StackFrameEntry> frames;
        frames.reserve(stackFrames.size());
        for (int idx = 0; idx < stackFrames.size(); ++idx) {
          const QJsonObject fObj = stackFrames.at(idx).toObject();
          StackFrameEntry entry;
          entry.level = idx;
          entry.frameId = fObj["id"].toInt();
          entry.function = fObj["name"].toString(QStringLiteral("??"));
          if (fObj.contains("source")) entry.file = fObj["source"].toObject()["path"].toString();
          entry.line = fObj["line"].toInt(0);
          const QString ipRef = fObj["instructionPointerReference"].toString();
          if (ipRef.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
            bool ok = false;
            entry.address = ipRef.mid(2).toULongLong(&ok, 16);
          }
          frames.append(entry);
        }
        m_rankFrames[rankId] = frames;
        const bool hadPendingSelect = m_pendingFrameSelect.contains(rankId);
        const int targetLevel = hadPendingSelect ? m_pendingFrameSelect.take(rankId) : 0;
        const StackFrameEntry* chosen = nullptr;
        if (!frames.isEmpty()) {
          for (const auto& f : frames) {
            if (f.level == targetLevel) {
              chosen = &f;
              break;
            }
          }
          if (!chosen) chosen = &frames.front();
          m_activeFrameIds[rankId] = chosen->frameId;
        } else {
          m_activeFrameIds.remove(rankId);
        }
        emit stackTraceUpdated(rankId, frames);
        if (m_pendingStoppedEvents.contains(rankId)) {
          const PendingStoppedEvent stopEv = m_pendingStoppedEvents.take(rankId);
          const QString stopFile = chosen ? chosen->file : QString();
          const int stopLine = chosen ? chosen->line : 0;
          const QString stopFunc = chosen ? chosen->function : QString();
          const uint64_t stopPc = chosen ? chosen->address : 0ULL;
          emit rankStopped(rankId, stopEv.threadId, stopEv.reason, stopFile, stopLine, stopFunc, stopPc);
        }
        if (chosen) {
          if (!chosen->file.isEmpty() && chosen->line > 0) emit locationChanged(rankId, chosen->file, chosen->line);
          requestScopes(chosen->frameId, rankId);
          evaluateRegisteredWatches(rankId);
        }
      }
    } else if (command == "threads") {
      const QJsonArray rawThreads = message["body"].toObject()["threads"].toArray();
      const int curThread = m_activeThreadIds.value(0, 1);
      QVector<ThreadEntry> threads;
      threads.reserve(rawThreads.size());
      for (const QJsonValue& tv : rawThreads) {
        const QJsonObject tObj = tv.toObject();
        ThreadEntry th;
        th.threadId = tObj["id"].toInt(1);
        th.name = tObj["name"].toString(QStringLiteral("main"));
        // Honor ThreadEntry::osTid contract: leave 0 when the adapter does not report a real OS LWP/TID.
        th.osTid = parseOsTidFromTargetId(th.name);
        th.state = QStringLiteral("stopped");
        th.isCurrent = (th.threadId == curThread);
        threads.append(th);
      }
      m_rankThreads[0] = threads;
      emit threadsUpdated(0, threads);
    } else if (command == "scopes") {
      if (m_scopesRequests.contains(respSeq)) {
        const int rankId = m_scopesRequests.take(respSeq);
        const QJsonArray scopes = message["body"].toObject()["scopes"].toArray();
        int localsRef = 0;
        int fallbackRef = 0;
        for (const QJsonValue& scVal : scopes) {
          const QJsonObject scObj = scVal.toObject();
          const QString scName = scObj["name"].toString();
          const int ref = scObj["variablesReference"].toInt(0);
          if (ref <= 0) continue;
          if (scName.contains(QStringLiteral("Register"), Qt::CaseInsensitive)) {
            const int regSeq = sendRequest("variables", QJsonObject{{"variablesReference", ref}});
            if (regSeq > 0) m_registersRequests[regSeq] = rankId;
          } else if (scName.contains(QStringLiteral("Local"), Qt::CaseInsensitive)) {
            if (localsRef == 0) localsRef = ref;
          } else if (fallbackRef == 0) {
            fallbackRef = ref;
          }
        }
        const int resolvedLocalsRef = (localsRef > 0) ? localsRef : fallbackRef;
        if (resolvedLocalsRef > 0) m_localsScopeRef[rankId] = resolvedLocalsRef;
        else m_localsScopeRef.remove(rankId);
        emit scopesUpdated(rankId, scopes);
        flushPendingDataWatchpoints(rankId);
      }
    } else if (command == "setVariable") {
      if (m_setVariableRequests.contains(respSeq)) {
        const auto sv = m_setVariableRequests.take(respSeq);
        const int activeFrame = activeFrameId(sv.rankId);
        if (activeFrame >= 0) requestScopes(activeFrame, sv.rankId);
      }
    } else if (command == "variables") {
      const QJsonArray vars = message["body"].toObject()["variables"].toArray();
      if (m_varChildRequests.contains(respSeq)) {
        const auto cr = m_varChildRequests.take(respSeq);
        QVariantList children;
        for (const QJsonValue& v : vars) {
          const QJsonObject o = v.toObject();
          const int vr = o["variablesReference"].toInt(0);
          const QString val = o["value"].toString();
          children.append(QVariantMap{{"name", o["name"].toString()},
                                      {"value", val},
                                      {"type", o["type"].toString()},
                                      {"hasChildren", vr > 0 || val.trimmed().startsWith('{')},
                                      {"variablesReference", vr}});
        }
        emit variableChildrenUpdated(cr.first, cr.second, children);
      }
      if (m_variablesRequests.contains(respSeq)) {
        const auto pair = m_variablesRequests.take(respSeq);
        emit localsUpdated(pair.first, pair.second, vars);
      } else if (m_registersRequests.contains(respSeq) || m_registerGroupRequests.contains(respSeq)) {
        handleRegistersVariablesResponse(respSeq, true, vars);
      }
    } else if (command == "readMemory") {
      if (m_memoryRequests.contains(respSeq)) {
        const int rankId = m_memoryRequests.take(respSeq);
        const QJsonObject body = message["body"].toObject();
        emit memoryRead(rankId, body["address"].toString(),
                        QByteArray::fromBase64(body["data"].toString().toUtf8()));
      }
    } else if (command == "evaluate") {
      const QString result = message["body"].toObject()["result"].toString();
      if (m_replRequests.contains(respSeq)) {
        emit debuggerConsoleOutput(m_replRequests.take(respSeq), result, false);
      } else if (m_heatmapRequests.contains(respSeq)) {
        const auto req = m_heatmapRequests.take(respSeq);
        static const QRegularExpression re("(0x[0-9a-fA-F]+)");
        const QRegularExpressionMatch match = re.match(result);
        if (match.hasMatch() && m_rankToPid.contains(req.rankId)) {
          bool ok = false;
          const uintptr_t baseAddress = match.captured(1).toULongLong(&ok, 16);
          if (ok) dispatchAsyncHeatmapRead(m_rankToPid[req.rankId], baseAddress, req.rows, req.cols);
        }
      } else if (m_sizeFallbackRequests.contains(respSeq)) {
        const auto pair = m_sizeFallbackRequests.take(respSeq);
        static const QRegularExpression kSizeSummaryRe(QStringLiteral("\\bsize\\s*=\\s*(\\d+)"));
        const auto sm = kSizeSummaryRe.match(result);
        emit expressionEvaluated(pair.first, pair.second, sm.hasMatch() ? sm.captured(1) : result);
      } else if (m_evaluateRequests.contains(respSeq)) {
        const auto pair = m_evaluateRequests.take(respSeq);
        emit expressionEvaluated(pair.first, pair.second, result);
      }
    } else if (command == "dataBreakpointInfo") {
      if (m_dataBpInfoRequests.contains(respSeq)) {
        const auto spec = m_dataBpInfoRequests.take(respSeq);
        const QString dataId = message["body"].toObject()["dataId"].toString();
        if (!dataId.isEmpty()) {
          m_activeDataBreakpoints[spec.first] = std::make_pair(dataId, spec.second);
          syncDataBreakpoints();
        }
      }
    } else if (command == "setBreakpoints") {
      if (m_setBreakpointsRequests.contains(respSeq)) {
        const auto req = m_setBreakpointsRequests.take(respSeq);
        const QJsonArray bps = message["body"].toObject()["breakpoints"].toArray();
        for (int i = 0; i < bps.size() && i < req.second.size(); ++i) {
          const QJsonObject obj = bps.at(i).toObject();
          ResolvedBreakpointInfo info;
          info.rank = 0;
          info.backendId = obj.value(QStringLiteral("id")).toInt(-1);
          info.requestedFile = req.first;
          info.requestedLine = req.second.at(i);
          const QJsonObject srcObj = obj.value(QStringLiteral("source")).toObject();
          info.resolvedFile = srcObj.value(QStringLiteral("path")).toString(req.first);
          info.resolvedLine = obj.value(QStringLiteral("line")).toInt(info.requestedLine);
          const QString ref = obj.value(QStringLiteral("instructionReference")).toString().trimmed();
          if (ref.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
            bool ok = false;
            const uint64_t addr = ref.mid(2).toULongLong(&ok, 16);
            if (ok) info.resolvedAddress = addr;
          }
          if (info.resolvedLine > 0 || info.resolvedAddress != 0ULL) {
            emit breakpointResolved(info);
          }
        }
      }
    } else if (command == "setFunctionBreakpoints") {
      const QJsonArray bps = message["body"].toObject()["breakpoints"].toArray();
      for (const auto& v : bps) {
        const QJsonObject obj = v.toObject();
        ResolvedBreakpointInfo info;
        info.rank = 0;
        info.backendId = obj.value(QStringLiteral("id")).toInt(-1);
        info.resolvedFile = obj.value(QStringLiteral("source")).toObject().value(QStringLiteral("path")).toString();
        info.resolvedLine = obj.value(QStringLiteral("line")).toInt(0);
        const QString ref = obj.value(QStringLiteral("instructionReference")).toString().trimmed();
        if (ref.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
          bool ok = false;
          const uint64_t addr = ref.mid(2).toULongLong(&ok, 16);
          if (ok) info.resolvedAddress = addr;
        }
        if (info.resolvedLine > 0 || info.resolvedAddress != 0ULL) emit breakpointResolved(info);
      }
    } else if (command == "setInstructionBreakpoints") {
      const QJsonArray bps = message["body"].toObject()["breakpoints"].toArray();
      for (const auto& v : bps) {
        const QJsonObject obj = v.toObject();
        ResolvedBreakpointInfo info;
        info.rank = 0;
        info.backendId = obj.value(QStringLiteral("id")).toInt(-1);
        info.isAddressBreakpoint = true;
        info.resolvedFile = obj.value(QStringLiteral("source")).toObject().value(QStringLiteral("path")).toString();
        info.resolvedLine = obj.value(QStringLiteral("line")).toInt(0);
        const QString ref = obj.value(QStringLiteral("instructionReference")).toString().trimmed();
        if (ref.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
          bool ok = false;
          const uint64_t addr = ref.mid(2).toULongLong(&ok, 16);
          if (ok) info.resolvedAddress = addr;
        }
        if (info.resolvedAddress != 0ULL) emit breakpointResolved(info);
      }
    } else if (command == "setDataBreakpoints") {
      if (m_setDataBpRequests.contains(respSeq)) {
        const QStringList exprs = m_setDataBpRequests.take(respSeq);
        const QJsonArray bps = message["body"].toObject()["breakpoints"].toArray();
        m_dataBpIdToExpr.clear();
        for (int i = 0; i < bps.size() && i < exprs.size(); ++i) {
          const int bpId = bps.at(i).toObject()["id"].toInt(-1);
          if (bpId >= 0) m_dataBpIdToExpr.insert(bpId, exprs.at(i));
        }
      }
    }
  } else if (type == "event") {
    // Handle asynchronous adapter notifications (`initialized`, `stopped`, `continued`, `output`, `process`, `terminated`).
    const QString event = message["event"].toString();
    if (event == "initialized") {
      for (auto it = m_breakpoints.constBegin(); it != m_breakpoints.constEnd(); ++it) {
        if (!it.value().isEmpty()) sendFileBreakpoints(it.key());
      }
      if (!m_symbolicBreakpoints.isEmpty()) {
        sendFunctionBreakpoints();
      }
      if (!m_instructionBreakpoints.isEmpty()) {
        QJsonArray arr;
        for (uint64_t addr : std::as_const(m_instructionBreakpoints)) {
          arr.append(QJsonObject{{QStringLiteral("instructionReference"), QStringLiteral("0x%1").arg(addr, 0, 16)}});
        }
        sendRequest(QStringLiteral("setInstructionBreakpoints"), QJsonObject{{QStringLiteral("breakpoints"), arr}});
      }
      sendRequest("configurationDone");
      m_state = SessionState::Running;
      emit stateChanged(m_state);
    } else if (event == "continued") {
      const QJsonObject body = message["body"].toObject();
      const bool allCont = body["allThreadsContinued"].toBool(true);
      const int tid = body["threadId"].toInt(0);
      transitionToRunningState((allCont || tid <= 0) ? -1 : resolveRankIdForThread(tid));
    } else if (event == "stopped") {
      const QJsonObject body = message["body"].toObject();
      const QString reason = body["reason"].toString();
      const int threadId = body["threadId"].toInt(1);
      const int rankId = resolveRankIdForThread(threadId);
      m_activeThreadIds[rankId] = threadId;
      invalidateActiveFrames(rankId);

      m_state = SessionState::Paused;
      emit stateChanged(m_state);
      if (reason.contains(QStringLiteral("data"), Qt::CaseInsensitive) ||
          reason.contains(QStringLiteral("watchpoint"), Qt::CaseInsensitive)) {
        QString expr;
        const QJsonArray hitIds = body["hitBreakpointIds"].toArray();
        for (const QJsonValue& idVal : hitIds) {
          const int bpId = idVal.toInt(-1);
          if (bpId >= 0 && m_dataBpIdToExpr.contains(bpId)) {
            expr = m_dataBpIdToExpr.value(bpId);
            break;
          }
        }
        if (expr.isEmpty()) {
          if (!m_activeDataBreakpoints.isEmpty()) {
            QStringList keys = m_activeDataBreakpoints.keys();
            keys.sort();
            expr = keys.first();
          } else {
            expr = QStringLiteral("watchpoint");
          }
        }
        emit watchpointHit(rankId, expr, QString(), body["description"].toString(body["text"].toString()));
      }
      emit executionStopped(rankId, reason);
      m_pendingStoppedEvents.insert(rankId, PendingStoppedEvent{threadId, reason});
      if (m_processCount > 0) sendRequest("threads");
      const int prevStackReqCount = m_stackTraceRequests.size();
      requestStackTrace(rankId);
      if (m_stackTraceRequests.size() == prevStackReqCount && m_pendingStoppedEvents.contains(rankId)) {
        const PendingStoppedEvent stopEv = m_pendingStoppedEvents.take(rankId);
        emit rankStopped(rankId, stopEv.threadId, stopEv.reason, QString(), 0, QString(), 0ULL);
      }
    } else if (event == "output") {
      const QJsonObject body = message["body"].toObject();
      const QString output = body["output"].toString();
      static const QRegularExpression re("(?:Submitted batch job |Granted job allocation )(\\d+)");
      const QRegularExpressionMatch match = re.match(output);
      if (match.hasMatch()) {
        m_slurmJobId = match.captured(1).toInt();
        m_state = SessionState::Queued;
        emit stateChanged(m_state);
      }
      const QString category = body["category"].toString();
      emit targetOutputReceived(category, output);
      if (category == QLatin1String("stdout") || category == QLatin1String("stderr")) {
        emit programOutputReceived(0, output.trimmed(), category == QLatin1String("stderr"));
      }
    } else if (event == "process") {
      const qint64 pid = message["body"].toObject()["systemProcessId"].toVariant().toLongLong();
      if (pid > 0) {
        const pid_t targetPid = static_cast<pid_t>(pid);
        if (!m_isAttachedSession) {
          m_launchedPidStartTicks.insert(targetPid, readProcessStartTicks(targetPid));
        }
        bool alreadyMapped = false;
        for (auto it = m_rankToPid.constBegin(); it != m_rankToPid.constEnd(); ++it) {
          if (it.value() == targetPid) {
            alreadyMapped = true;
            break;
          }
        }
        const int maxRanks = (std::max)(1, m_processCount);
        if (!alreadyMapped && m_rankToPid.size() < maxRanks) {
          m_rankToPid[m_rankToPid.size()] = targetPid;
        }
      }
    } else if (event == "terminated" || event == "exited") {
      resetSessionState();
      m_state = SessionState::Disconnected;
      emit stateChanged(m_state);
    }
  }
  emit messageReceived(message);
}

void DapCoordinator::handleProcessError(QProcess::ProcessError error) {
  if (m_shuttingDown) return;
  resetSessionState();
  const QString errStr = m_process ? m_process->errorString() : QStringLiteral("DAP adapter process error");
  qWarning() << "[DAP] Adapter process error:" << error << "-" << errStr;
  emit errorOccurred(errStr);
  m_state = SessionState::Disconnected;
  emit stateChanged(m_state);
}

void DapCoordinator::handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
  if (m_shuttingDown) return;
  resetSessionState();
  emit adapterExited(exitCode, exitStatus);
  m_state = SessionState::Disconnected;
  emit stateChanged(m_state);
}

void DapCoordinator::dispatchAsyncHeatmapRead(pid_t pid, uintptr_t baseAddress, int rows, int cols) {
  if (pid <= 0 || baseAddress == 0 || rows <= 0 || cols <= 0) return;
  const qint64 count64 = static_cast<qint64>(rows) * static_cast<qint64>(cols);
  if (count64 <= 0 || count64 > (32LL * 1024 * 1024) / static_cast<qint64>(sizeof(double))) return;
  const QPointer<DapCoordinator> self(this);
  const size_t count = static_cast<size_t>(count64);
  try {
    (void)QtConcurrent::run([self, pid, baseAddress, count, rows, cols]() {
      try {
        std::vector<double> data = NativeMemoryReader::readDoubles(pid, baseAddress, count);
        if (data.empty()) return;
        if (QCoreApplication* app = QCoreApplication::instance()) {
          QMetaObject::invokeMethod(
              app,
              [self, data = std::move(data), rows, cols]() {
                if (self) emit self->heatmapDataReady(data, rows, cols);
              },
              Qt::QueuedConnection);
        }
      } catch (const std::exception& e) {
        qWarning() << "[Heatmap] Native memory read failed:" << e.what();
      } catch (...) {
        qWarning() << "[Heatmap] Native memory read failed with unknown exception.";
      }
    });
  } catch (const std::exception& e) {
    qWarning() << "Heatmap memory read failed:" << e.what();
  }
}
