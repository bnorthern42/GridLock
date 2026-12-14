/**
 * @file ActionPipeline.cpp
 * @brief Ordered multi-action hit executor and `HitHistoryStore`.
 */

#include "ActionPipeline.hpp"

#include "ActionPipelineLua.hpp"
#include "../hpc/IBackendCoordinator.hpp"
#include "../managers/BreakpointManager.hpp"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

namespace gridlock::core::execution {

HitHistoryStore& HitHistoryStore::instance() {
  static HitHistoryStore s_inst;
  return s_inst;
}

uint64_t HitHistoryStore::append(HitHistoryRecord record) {
  record.sequence = m_nextSequence++;
  if (record.timestampMs <= 0) {
    record.timestampMs = QDateTime::currentMSecsSinceEpoch();
  }
  if (static_cast<size_t>(m_records.size()) >= m_maxEntries && !m_records.isEmpty()) {
    m_records.removeFirst();
  }
  m_records.append(std::move(record));
  return m_records.back().sequence;
}

QVector<HitHistoryRecord> HitHistoryStore::recordsForEventPoint(uint64_t eventPointId) const {
  QVector<HitHistoryRecord> out;
  for (const auto& r : m_records) {
    if (r.eventPointId == eventPointId) out.append(r);
  }
  return out;
}

QVector<HitHistoryRecord> HitHistoryStore::recordsForRank(int rank) const {
  QVector<HitHistoryRecord> out;
  for (const auto& r : m_records) {
    if (r.rank == rank) out.append(r);
  }
  return out;
}

ActionPipeline::ActionPipeline(EventPointRegistry* registry, QObject* parent)
    : QObject(parent), m_registry(registry) {}

QString ActionPipeline::expandLogTemplate(int rank, const QString& logTemplate) const {
  static const QRegularExpression kPlaceholderRe(QStringLiteral(R"(\{([^{}]+)\})"));
  QString out;
  qsizetype lastPos = 0;
  auto it = kPlaceholderRe.globalMatch(logTemplate);
  while (it.hasNext()) {
    const auto m = it.next();
    out += logTemplate.mid(lastPos, m.capturedStart() - lastPos);
    const QString expr = m.captured(1).trimmed();
    if (m_hooks.evaluateExpression) {
      out += m_hooks.evaluateExpression(rank, expr);
    } else if (expr == QStringLiteral("rank")) {
      out += QString::number(rank);
    } else {
      out += m.captured(0);
    }
    lastPos = m.capturedEnd();
  }
  out += logTemplate.mid(lastPos);
  return out;
}

ActionPipelineResult ActionPipeline::processHit(uint64_t eventPointId,
                                                const TriggerContext& triggerCtx,
                                                const SessionRuntimeContext& runtimeCtx) {
  ActionPipelineResult res;
  if (!m_registry) return res;

  const auto optSpec = m_registry->eventPoint(eventPointId);
  if (!optSpec.has_value()) return res;
  const EventPointSpec spec = *optSpec;

  const TriggerDecision dec = TriggerEvaluator::evaluate(spec, triggerCtx);
  if (dec.countIncremented) {
    res.hitNumber = m_registry->incrementHitCount(eventPointId);
  }
  if (!dec.shouldFire) {
    return res;
  }

  res.fired = true;

  // Activate any downstream event points waiting on `dependsOnId == eventPointId`.
  const QVector<uint64_t> depActivated = m_registry->activateDependentsOf(eventPointId);
  res.enabledEventPointIds.append(depActivated);

  if (dec.autoDisableAfterFire) {
    (void)m_registry->setEventPointEnabled(eventPointId, false);
    res.disabledEventPointIds.append(eventPointId);
  }

  HitHistoryRecord rec;
  rec.eventPointId = spec.id;
  rec.displayCode = spec.displayCode;
  rec.type = spec.type;
  rec.target = spec.effectiveTargetLabel();
  rec.rank = triggerCtx.rank;
  rec.threadId = triggerCtx.threadId;
  rec.hitNumber = res.hitNumber;
  rec.timestampMs = QDateTime::currentMSecsSinceEpoch();

  for (const auto& act : spec.actions) {
    const CapabilityValidation cap = BackendCapabilities::validateAction(act, runtimeCtx);
    if (!cap.supported) {
      res.skippedUnsupportedActions.append(act.kind);
      if (!cap.reason.isEmpty()) rec.warnings.append(cap.reason);
      continue;
    }

    switch (act.kind) {
      case EventActionKind::Suspend:
        res.shouldSuspend = true;
        res.suspendScope = act.suspendScope;
        rec.suspended = true;
        res.executedActions.append(act.kind);
        break;

      case EventActionKind::LogMessage: {
        const QString expanded = expandLogTemplate(triggerCtx.rank, act.payload);
        rec.formattedLog = expanded;
        if (m_hooks.logMessage) {
          m_hooks.logMessage(triggerCtx.rank, rec.target, expanded);
        } else {
          BreakpointManager::instance().recordTraceTelemetry(
              triggerCtx.rank, rec.target, expanded, /*syncExecutionControl=*/false);
        }
        res.executedActions.append(act.kind);
        break;
      }

      case EventActionKind::CaptureStack:
        if (m_hooks.captureStack) {
          rec.capturedFrames = m_hooks.captureStack(triggerCtx.rank, triggerCtx.threadId);
        }
        res.executedActions.append(act.kind);
        break;

      case EventActionKind::CreateCheckpoint:
        if (m_hooks.createCheckpoint) {
          (void)m_hooks.createCheckpoint(triggerCtx.rank, act.payload);
        }
        if (m_checkpointManager) {
          (void)m_checkpointManager->createEventTriggeredCheckpoint(
              spec.id, spec.displayCode, triggerCtx.rank, rec.target, act.payload);
        } else if (!m_hooks.createCheckpoint && m_coordinator) {
          m_coordinator->createCheckpoint(triggerCtx.rank, act.payload);
        }
        res.executedActions.append(act.kind);
        break;

      case EventActionKind::CaptureMemory:
        if (m_hooks.captureMemory) {
          rec.capturedMemory = m_hooks.captureMemory(triggerCtx.rank, act.payload, act.captureByteCount);
        }
        res.executedActions.append(act.kind);
        break;

      case EventActionKind::ExecuteLua: {
        bool executedOk = false;
        const LuaActionContext luaCtx{
            spec.id,
            spec.displayCode,
            rec.target,
            triggerCtx.rank,
            triggerCtx.threadId,
            !triggerCtx.file.isEmpty() ? triggerCtx.file : spec.file,
            triggerCtx.line > 0 ? triggerCtx.line : spec.line,
            !triggerCtx.function.isEmpty() ? triggerCtx.function : spec.symbol,
            res.hitNumber,
            rec.timestampMs * 1'000'000LL,
        };
        QStringList luaOutputLines;

        if (act.luaMode == LuaExecutionMode::ScriptFile) {
          const QString path = act.luaScriptPath.trimmed();
          if (path.isEmpty()) {
            rec.warnings.append(QStringLiteral("ExecuteLua skipped: script path is empty."));
          } else if (m_hooks.executeLuaFile) {
            executedOk = m_hooks.executeLuaFile(triggerCtx.rank, path);
            if (!executedOk) {
              rec.warnings.append(QStringLiteral("Lua script hook returned false: %1").arg(path));
            }
          } else if (m_hooks.executeLua) {
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
              rec.warnings.append(
                  QStringLiteral("Unable to open Lua script '%1': %2").arg(path, f.errorString()));
            } else {
              const QString scriptText = QString::fromUtf8(f.readAll());
              executedOk = m_hooks.executeLua(triggerCtx.rank, scriptText);
              if (!executedOk) {
                rec.warnings.append(
                    QStringLiteral("Lua script execution returned false: %1").arg(path));
              }
            }
          } else {
            const auto evalArgs = evaluateLuaActionArgs(
                act.luaArgs, triggerCtx.rank, m_hooks.evaluateExpression,
                m_coordinator, allowLuaArgSideEffects, luaArgEvalTimeoutMs);
            QString luaErr;
            executedOk = executeActionLuaRuntime(true, path, luaCtx, evalArgs,
                                                 &luaOutputLines, &luaErr);
            if (!executedOk) {
              rec.warnings.append(QStringLiteral("Lua file error (%1): %2").arg(path, luaErr));
            }
          }
        } else {
          const QString code = act.payload;
          if (m_hooks.executeLua) {
            executedOk = m_hooks.executeLua(triggerCtx.rank, code);
            if (!executedOk) {
              rec.warnings.append(QStringLiteral("Inline Lua hook returned false."));
            }
          } else if (!code.trimmed().isEmpty()) {
            const auto evalArgs = evaluateLuaActionArgs(
                act.luaArgs, triggerCtx.rank, m_hooks.evaluateExpression,
                m_coordinator, allowLuaArgSideEffects, luaArgEvalTimeoutMs);
            QString luaErr;
            executedOk = executeActionLuaRuntime(false, code, luaCtx, evalArgs,
                                                 &luaOutputLines, &luaErr);
            if (!executedOk) {
              rec.warnings.append(QStringLiteral("Inline Lua error: %1").arg(luaErr));
            }
          }
        }

        if (!luaOutputLines.isEmpty()) {
          rec.luaOutputLines.append(luaOutputLines);
          const QString joined = luaOutputLines.join(QLatin1Char('\n'));
          if (rec.formattedLog.isEmpty()) {
            rec.formattedLog = joined;
          } else {
            rec.formattedLog.append(QLatin1Char('\n') + joined);
          }
          if (m_hooks.logMessage) {
            m_hooks.logMessage(triggerCtx.rank, rec.target, joined);
          } else {
            BreakpointManager::instance().recordTraceTelemetry(
                triggerCtx.rank, rec.target, joined, /*syncExecutionControl=*/false);
          }
        }

        if (executedOk) {
          res.executedActions.append(act.kind);
        }
        break;
      }

      case EventActionKind::RunDebuggerCommands:
        if (m_hooks.runDebuggerCommands) {
          m_hooks.runDebuggerCommands(triggerCtx.rank, act.commands);
        } else if (m_coordinator) {
          for (const QString& cmd : act.commands) {
            m_coordinator->sendDebuggerCommand(triggerCtx.rank, cmd);
          }
        }
        res.executedActions.append(act.kind);
        break;

      case EventActionKind::EnableEventPoint:
        if (act.targetEventPointId != 0 &&
            m_registry->setEventPointEnabled(act.targetEventPointId, true)) {
          if (!res.enabledEventPointIds.contains(act.targetEventPointId)) {
            res.enabledEventPointIds.append(act.targetEventPointId);
          }
        }
        res.executedActions.append(act.kind);
        break;

      case EventActionKind::DisableEventPoint:
        if (act.targetEventPointId != 0 &&
            m_registry->setEventPointEnabled(act.targetEventPointId, false)) {
          if (!res.disabledEventPointIds.contains(act.targetEventPointId)) {
            res.disabledEventPointIds.append(act.targetEventPointId);
          }
        }
        res.executedActions.append(act.kind);
        break;

      case EventActionKind::NotifyUser:
        if (m_hooks.notifyUser) {
          m_hooks.notifyUser(act.payload);
        }
        res.executedActions.append(act.kind);
        break;
    }
  }

  res.historyRecord = rec;
  res.historyRecord.sequence = m_history.append(std::move(rec));
  emit hitProcessed(res);
  return res;
}

}  // namespace gridlock::core::execution
