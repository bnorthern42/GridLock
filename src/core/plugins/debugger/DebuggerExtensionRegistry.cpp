/**
 * @file DebuggerExtensionRegistry.cpp
 * @brief Implementation of `gridlock_dbg_api_t` rank telemetry, async GUI-marshaled MI commands,
 *        rank badge overrides, and type visualizer delegation.
 */

#include "DebuggerExtensionRegistry.hpp"

#include "../../hpc/gdb/GdbMiParser.hpp"
#include "../../hpc/gdb/GdbRankCoordinator.hpp"
#include "../../execution_control/EventPointRegistry.hpp"
#include "../../managers/BreakpointManager.hpp"
#include "../PluginHostBridge.hpp"
#include "../core_api/CoreApiSubSystem.hpp"

#include <cstring>
#include <memory>

#include <QByteArray>
#include <QCoreApplication>
#include <QEventLoop>
#include <QMetaObject>
#include <QPointer>
#include <QThread>
#include <QTimer>

namespace gridlock::core::plugins {

namespace {

DebuggerExtensionRegistry* dbgRegFromHostCtx(void* hostCtx, PluginBindingContext** outCtx = nullptr) {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (outCtx != nullptr) *outCtx = ctx;
  if (ctx == nullptr || ctx->bridge == nullptr) return nullptr;
  return ctx->bridge->debuggerRegistry();
}

template <typename Fn>
bool invokeOnDbgThread(DebuggerExtensionRegistry* self, Fn&& fn) {
  if (self == nullptr) return false;
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != self->thread()) {
    return QMetaObject::invokeMethod(self, std::forward<Fn>(fn), Qt::BlockingQueuedConnection);
  }
  std::forward<Fn>(fn)();
  return true;
}

}  // namespace

DebuggerExtensionRegistry::DebuggerExtensionRegistry(TypeVisualizerBridge* visualizerBridge,
                                                     QObject* parent)
    : QObject(parent), m_visualizerBridge(visualizerBridge) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_dbg_api_t));
  m_vtable.active_rank = &DebuggerExtensionRegistry::cbActiveRank;
  m_vtable.rank_count = &DebuggerExtensionRegistry::cbRankCount;
  m_vtable.rank_state = &DebuggerExtensionRegistry::cbRankState;
  m_vtable.send_mi_async = &DebuggerExtensionRegistry::cbSendMiAsync;
  m_vtable.register_type_visualizer = &DebuggerExtensionRegistry::cbRegisterTypeVisualizer;
  m_vtable.unregister_type_visualizer = &DebuggerExtensionRegistry::cbUnregisterTypeVisualizer;
  m_vtable.set_rank_badge = &DebuggerExtensionRegistry::cbSetRankBadge;
  m_vtable.clear_rank_badge = &DebuggerExtensionRegistry::cbClearRankBadge;
  m_vtable.eval_expr = &DebuggerExtensionRegistry::cbEvalExpr;
  m_vtable.read_memory = &DebuggerExtensionRegistry::cbReadMemory;
  m_vtable.write_memory = &DebuggerExtensionRegistry::cbWriteMemory;
  m_vtable.set_breakpoint = &DebuggerExtensionRegistry::cbSetBreakpoint;
  m_vtable.remove_breakpoint = &DebuggerExtensionRegistry::cbRemoveBreakpoint;
  m_vtable.query_type_info = &DebuggerExtensionRegistry::cbQueryTypeInfo;
  m_vtable.resolve_contiguous_range = &DebuggerExtensionRegistry::cbResolveContiguousRange;
  m_vtable.register_variable_action = &DebuggerExtensionRegistry::cbRegisterVariableAction;
  m_vtable.query_mpi_collectives = &DebuggerExtensionRegistry::cbQueryMpiCollectives;
  m_vtable.query_mpi_queues = &DebuggerExtensionRegistry::cbQueryMpiQueues;
  m_vtable.query_event_points = &DebuggerExtensionRegistry::cbQueryEventPoints;
  m_vtable.add_event_point = &DebuggerExtensionRegistry::cbAddEventPoint;
  m_vtable.query_timepoints = &DebuggerExtensionRegistry::cbQueryTimepoints;
  m_vtable.register_launch_hook = &DebuggerExtensionRegistry::cbRegisterLaunchHook;
  m_vtable.unregister_launch_hook = &DebuggerExtensionRegistry::cbUnregisterLaunchHook;
  m_vtable.focus_rank = &DebuggerExtensionRegistry::cbFocusRank;
}

void DebuggerExtensionRegistry::onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  bool badgesChanged = false;
  std::vector<PluginBreakpointRecord> removedBps;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto it = m_rankBadges.begin(); it != m_rankBadges.end();) {
      if ((numericPluginId != 0u && it->second.ownerPluginId == numericPluginId) ||
          (!pluginId.isEmpty() && it->second.pluginIdStr == pluginId)) {
        it = m_rankBadges.erase(it);
        badgesChanged = true;
      } else {
        ++it;
      }
    }
    for (auto it = m_pendingMi.begin(); it != m_pendingMi.end();) {
      if (numericPluginId != 0u && it->second.ownerPluginId == numericPluginId) {
        it = m_pendingMi.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = m_pluginBreakpoints.begin(); it != m_pluginBreakpoints.end();) {
      if ((numericPluginId != 0u && it->second.ownerPluginId == numericPluginId) ||
          (!pluginId.isEmpty() && it->second.pluginIdStr == pluginId)) {
        removedBps.push_back(std::move(it->second));
        it = m_pluginBreakpoints.erase(it);
      } else {
        ++it;
      }
    }
    std::erase_if(m_launchHooks, [&](const RegisteredLaunchHook& h) {
      return (numericPluginId != 0u && h.ownerPluginId == numericPluginId) ||
             (!pluginId.isEmpty() && h.pluginIdStr == pluginId);
    });
    std::erase_if(m_variableActions, [&](const OwnedVariableAction& v) {
      return (numericPluginId != 0u && v.ownerPluginId == numericPluginId) ||
             (!pluginId.isEmpty() && v.action.pluginId == pluginId);
    });
  }
  removeBreakpointRecords(std::move(removedBps));
  if (badgesChanged) emit rankBadgesChanged();
}

void DebuggerExtensionRegistry::clearAll() {
  bool hadBadges = false;
  std::vector<PluginBreakpointRecord> removedBps;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    hadBadges = !m_rankBadges.empty();
    m_rankBadges.clear();
    m_pendingMi.clear();
    removedBps.reserve(m_pluginBreakpoints.size());
    for (auto& [_, rec] : m_pluginBreakpoints) {
      removedBps.push_back(std::move(rec));
    }
    m_pluginBreakpoints.clear();
    m_launchHooks.clear();
    m_variableActions.clear();
  }
  removeBreakpointRecords(std::move(removedBps));
  if (hadBadges) emit rankBadgesChanged();
}

void DebuggerExtensionRegistry::removeBreakpointRecords(std::vector<PluginBreakpointRecord> records) {
  if (records.empty()) return;
  QPointer<DebuggerExtensionRegistry> selfGuard(this);
  auto removeFn = [selfGuard, records = std::move(records)]() {
    auto* fallbackBridge = selfGuard ? qobject_cast<PluginHostBridge*>(selfGuard->parent()) : nullptr;
    for (const auto& rec : records) {
      auto* bridge = qobject_cast<PluginHostBridge*>(rec.bridge.data());
      if (bridge == nullptr) bridge = fallbackBridge;
      auto* coord = bridge ? bridge->coordinator() : nullptr;
      if (!rec.symbol.isEmpty()) {
        gridlock::core::BreakpointManager::instance().removeSymbolicBreakpoint(rec.symbol);
        if (coord != nullptr) coord->removeSymbolicBreakpoint(rec.symbol);
      } else if (!rec.file.isEmpty() && rec.line > 0) {
        auto& reg = execution::EventPointRegistry::instance();
        execution::EventPointFilter f;
        f.type = execution::EventPointType::SourceBreakpoint;
        for (const auto& ep : reg.query(f)) {
          if (ep.file == rec.file && ep.line == rec.line) {
            (void)reg.removeEventPoint(ep.id);
          }
        }
        if (coord != nullptr) coord->broadcastBreakpoint(rec.file, rec.line, false);
      }
    }
  };
  if (QThread::currentThread() == thread()) removeFn();
  else QMetaObject::invokeMethod(this, std::move(removeFn), Qt::QueuedConnection);
}

GridLockStatus DebuggerExtensionRegistry::setRankBadge(uint32_t ownerPluginId,
                                                       const QString& pluginIdStr,
                                                       const gridlock_rank_badge_desc_t* desc) {
  if (desc == nullptr || desc->struct_size < sizeof(gridlock_rank_badge_desc_t) || desc->rank < 0) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  const QString text = desc->badge_text_utf8 ? QString::fromUtf8(desc->badge_text_utf8).trimmed() : QString();
  if (text.isEmpty()) {
    return clearRankBadge(ownerPluginId, desc->rank);
  }
  RankBadgeOverride ov;
  ov.ownerPluginId = ownerPluginId;
  ov.pluginIdStr = pluginIdStr;
  ov.rank = desc->rank;
  ov.badgeText = text.left(16);
  ov.tooltip = desc->tooltip_utf8 ? QString::fromUtf8(desc->tooltip_utf8).trimmed() : QString();
  ov.severity = (desc->severity >= GRIDLOCK_BADGE_INFO && desc->severity <= GRIDLOCK_BADGE_ERROR)
                    ? desc->severity
                    : GRIDLOCK_BADGE_INFO;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rankBadges[desc->rank] = std::move(ov);
  }
  emit rankBadgesChanged();
  return GRIDLOCK_OK;
}

GridLockStatus DebuggerExtensionRegistry::clearRankBadge(uint32_t ownerPluginId, int32_t rank) {
  if (rank < 0) return GRIDLOCK_ERR_INVALID_ARG;
  bool removed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_rankBadges.find(rank);
    if (it != m_rankBadges.end() && (ownerPluginId == 0u || it->second.ownerPluginId == ownerPluginId)) {
      m_rankBadges.erase(it);
      removed = true;
    }
  }
  if (removed) emit rankBadgesChanged();
  return removed ? GRIDLOCK_OK : GRIDLOCK_ERR_NOT_FOUND;
}

std::optional<RankBadgeOverride> DebuggerExtensionRegistry::rankBadgeForRank(int32_t rank) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_rankBadges.find(rank);
  if (it == m_rankBadges.end()) return std::nullopt;
  return it->second;
}

void DebuggerExtensionRegistry::completePendingMiRequest(uint64_t reqId,
                                                         int32_t rank,
                                                         GridLockStatus status,
                                                         const QString& payload) {
  PendingMiRequest req;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_pendingMi.find(reqId);
    if (it == m_pendingMi.end()) return;
    req = it->second;
    m_pendingMi.erase(it);
  }
  if (req.callback != nullptr) {
    const QByteArray utf8 = payload.toUtf8();
    try {
      req.callback(req.userData, rank, status, utf8.constData());
    } catch (...) {
    }
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbActiveRank(void* hostCtx, int32_t* outRank) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || outRank == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    int32_t rank = -1;
    if (!invokeOnDbgThread(self, [&]() { rank = ctx->bridge->activeRank(); })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    *outRank = rank;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbRankCount(void* hostCtx, int32_t* outRanks) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || outRanks == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    int32_t count = 0;
    if (!invokeOnDbgThread(self, [&]() {
          auto* coord = ctx->bridge->coordinator();
          count = coord ? static_cast<int32_t>(coord->processCount()) : 0;
        })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    *outRanks = count;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbRankState(
    void* hostCtx, int32_t rank, char* outStateUtf8, size_t cap, size_t* outLen) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || rank < 0) return GRIDLOCK_ERR_INVALID_ARG;
    QString state;
    if (!invokeOnDbgThread(self, [&]() {
          auto* coord = ctx->bridge->coordinator();
          state = (coord != nullptr) ? coord->getRankState(rank).stateString() : QStringLiteral("idle");
        })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    const QString norm = state.trimmed().isEmpty() ? QStringLiteral("idle") : state.trimmed();
    return CoreApiSubSystem::writeUtf8Output(norm.toUtf8(), outStateUtf8, cap, outLen);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbSendMiAsync(
    void* hostCtx, int32_t rank, const char* miCommandUtf8,
    gridlock_mi_reply_fn_t replyCb, void* userData) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || miCommandUtf8 == nullptr || rank < 0 ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString cmd = QString::fromUtf8(miCommandUtf8).trimmed();
    if (cmd.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

    uint64_t reqId = 0u;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      reqId = self->m_nextMiReqId++;
      self->m_pendingMi.emplace(reqId, PendingMiRequest{ctx->numericPluginId, rank, replyCb, userData});
    }

    QPointer<DebuggerExtensionRegistry> selfGuard(self);
    QPointer<PluginHostBridge> bridgeGuard(ctx->bridge);
    const std::chrono::milliseconds timeout = ctx->bridge->requestTimeout();

    QMetaObject::invokeMethod(
        self,
        [selfGuard, bridgeGuard, reqId, rank, cmd, timeout]() {
          if (!selfGuard || !bridgeGuard) return;
          auto* coord = bridgeGuard->coordinator();
          if (coord == nullptr || rank < 0 || rank >= coord->processCount()) {
            selfGuard->completePendingMiRequest(reqId, rank, GRIDLOCK_ERR_NOT_STOPPED, QString());
            return;
          }
          if (!coord->supportsRawMiProtocol()) {
            selfGuard->completePendingMiRequest(reqId, rank, GRIDLOCK_ERR_UNSUPPORTED, QString());
            return;
          }
          static const QRegularExpression kInspectRe(QStringLiteral("^-(?:stack|thread|var|data)-"));
          if (kInspectRe.match(cmd).hasMatch() &&
              !coord->getRankState(rank).isStopped()) {
            selfGuard->completePendingMiRequest(reqId, rank, GRIDLOCK_ERR_NOT_STOPPED, QString());
            return;
          }
          const int miTok = coord->allocatePluginMiToken();
          const QString tokPrefix = QString::number(miTok);
          QString fullCmd;
          if (cmd.startsWith(QLatin1Char('-'))) {
            fullCmd = tokPrefix + cmd;
          } else {
            QString escaped = cmd;
            escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
            escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
            fullCmd = QStringLiteral("%1-interpreter-exec console \"%2\"").arg(tokPrefix, escaped);
          }

          auto connHolder = std::make_shared<QMetaObject::Connection>();
          *connHolder = QObject::connect(
              coord, &::IBackendCoordinator::consoleOutputReceived, selfGuard.data(),
              [selfGuard, connHolder, reqId, rank, tokPrefix](int outRank, const QString& line) {
                if (!selfGuard || outRank != rank) return;
                const QString trimmed = line.trimmed();
                if (!trimmed.startsWith(tokPrefix + QLatin1Char('^'))) return;
                QObject::disconnect(*connHolder);
                const QString strippedPayload = trimmed.mid(tokPrefix.size());
                const bool isErr = strippedPayload.startsWith(QLatin1String("^error"));
                selfGuard->completePendingMiRequest(
                    reqId, rank, isErr ? GRIDLOCK_ERR_EVAL_FAILED : GRIDLOCK_OK, strippedPayload);
              });

          QTimer::singleShot(timeout, selfGuard.data(), [selfGuard, connHolder, reqId, rank]() {
            QObject::disconnect(*connHolder);
            if (selfGuard) {
              selfGuard->completePendingMiRequest(reqId, rank, GRIDLOCK_ERR_TIMEOUT, QString());
            }
          });

          coord->sendRawMiCommand(rank, fullCmd);
        },
        Qt::QueuedConnection);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbRegisterTypeVisualizer(
    void* hostCtx, const gridlock_type_visualizer_desc_t* desc) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || self->m_visualizerBridge == nullptr ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return self->m_visualizerBridge->registerVisualizer(
        ctx->numericPluginId, ctx->pluginId, ctx->boundApi ? ctx->boundApi : ctx->bridge->hostApi(), desc);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbUnregisterTypeVisualizer(
    void* hostCtx, const char* visualizerIdUtf8) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || self->m_visualizerBridge == nullptr || visualizerIdUtf8 == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return self->m_visualizerBridge->unregisterVisualizer(ctx->numericPluginId, QString::fromUtf8(visualizerIdUtf8));
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbSetRankBadge(
    void* hostCtx, const gridlock_rank_badge_desc_t* desc) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || ctx->shuttingDown.load(std::memory_order_acquire)) return GRIDLOCK_ERR_INVALID_ARG;
    return self->setRankBadge(ctx->numericPluginId, ctx->pluginId, desc);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbClearRankBadge(void* hostCtx, int32_t rank) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    return self->clearRankBadge(ctx->numericPluginId, rank);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus DebuggerExtensionRegistry::runSyncMiCommand(PluginBindingContext* ctx,
                                                           int32_t rank,
                                                           const QString& miCommand,
                                                           QString* outPayload,
                                                           bool requireStopped) {
  if (ctx == nullptr || ctx->bridge == nullptr || rank < 0 || miCommand.isEmpty()) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  const std::chrono::milliseconds timeout = ctx->bridge->requestTimeout();
  GridLockStatus status = GRIDLOCK_ERR_TIMEOUT;
  QString payload;

  auto runOnGui = [&]() {
    if (m_evalDepth >= 4) {
      status = GRIDLOCK_ERR_TIMEOUT;
      return;
    }
    QPointer<DebuggerExtensionRegistry> selfGuard(this);
    QPointer<::IBackendCoordinator> coordGuard(ctx->bridge->coordinator());
    if (!coordGuard || rank >= coordGuard->processCount()) {
      status = GRIDLOCK_ERR_INVALID_RANK;
      return;
    }
    if (!coordGuard->supportsRawMiProtocol()) {
      status = GRIDLOCK_ERR_UNSUPPORTED;
      return;
    }
    if (requireStopped && !coordGuard->getRankState(rank).isStopped()) {
      status = GRIDLOCK_ERR_NOT_STOPPED;
      return;
    }
    ++m_evalDepth;
    const int tok = coordGuard->allocatePluginMiToken();
    const QString tokPrefix = QString::number(tok);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
      status = GRIDLOCK_ERR_TIMEOUT;
      loop.quit();
    });
    const auto destroyConn = QObject::connect(coordGuard.data(), &QObject::destroyed, &loop, [&]() {
      status = GRIDLOCK_ERR_NOT_STOPPED;
      loop.quit();
    });
    const auto conn = QObject::connect(
        coordGuard.data(), &::IBackendCoordinator::consoleOutputReceived, &loop,
        [&](int outRank, const QString& line) {
          if (outRank != rank) return;
          const QString trimmed = line.trimmed();
          if (!trimmed.startsWith(tokPrefix + QLatin1Char('^'))) return;
          payload = trimmed.mid(tokPrefix.size());
          status = payload.startsWith(QLatin1String("^error")) ? GRIDLOCK_ERR_EVAL_FAILED : GRIDLOCK_OK;
          loop.quit();
        });
    timer.start(timeout);
    coordGuard->sendRawMiCommand(rank, tokPrefix + miCommand);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    QObject::disconnect(conn);
    QObject::disconnect(destroyConn);
    if (selfGuard && selfGuard->m_evalDepth > 0) --selfGuard->m_evalDepth;
  };

  if (QThread::currentThread() == thread()) {
    runOnGui();
  } else if (!QMetaObject::invokeMethod(this, runOnGui, Qt::BlockingQueuedConnection)) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  if (outPayload != nullptr) *outPayload = payload;
  return status;
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbEvalExpr(
    void* hostCtx, int32_t rank, const char* exprUtf8,
    char* outUtf8, size_t cap, size_t* outLen) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || exprUtf8 == nullptr || rank < 0 ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString expr = QString::fromUtf8(exprUtf8).trimmed();
    if (expr.isEmpty() || expr.contains(QChar('\0')) ||
        expr.contains(QLatin1Char('\n')) || expr.contains(QLatin1Char('\r'))) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }

    QString escaped = expr;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
    const QString miExprCmd = QStringLiteral("-data-evaluate-expression \"%1\"").arg(escaped);
    QString payload;
    GridLockStatus evalStatus = self->runSyncMiCommand(ctx, rank, miExprCmd, &payload, true);
    if (evalStatus == GRIDLOCK_ERR_INVALID_RANK) evalStatus = GRIDLOCK_ERR_NOT_STOPPED;

    QString evalOutput;
    if (evalStatus == GRIDLOCK_ERR_EVAL_FAILED) {
      static const QRegularExpression msgRe(QStringLiteral("msg=\"((?:\\\\.|[^\"])*)\""));
      const auto m = msgRe.match(payload);
      evalOutput = m.hasMatch() ? gridlock::mi::unescapeMiString(m.captured(1)) : payload;
    } else if (evalStatus == GRIDLOCK_OK) {
      static const QRegularExpression valRe(QStringLiteral("value=\"((?:\\\\.|[^\"])*)\""));
      const auto m = valRe.match(payload);
      evalOutput = m.hasMatch() ? gridlock::mi::unescapeMiString(m.captured(1)) : payload;
    }

    if (!evalOutput.isEmpty()) {
      const GridLockStatus writeSt = CoreApiSubSystem::writeUtf8Output(evalOutput.toUtf8(), outUtf8, cap, outLen);
      return (evalStatus == GRIDLOCK_OK) ? writeSt : evalStatus;
    }
    if (outLen != nullptr) *outLen = 0u;
    return evalStatus;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbSetBreakpoint(
    void* hostCtx, const char* fileUtf8, int32_t line,
    const char* conditionUtf8, int32_t* outBpId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || fileUtf8 == nullptr ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString target = QString::fromUtf8(fileUtf8).trimmed();
    if (target.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
    const QString cond = conditionUtf8 ? QString::fromUtf8(conditionUtf8).trimmed() : QString();

    int32_t assignedId = 0;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      assignedId = self->m_nextPluginBpId++;
      PluginBreakpointRecord rec;
      rec.ownerPluginId = ctx->numericPluginId;
      rec.pluginIdStr = ctx->pluginId;
      rec.bridge = ctx->bridge;
      if (line > 0) {
        rec.file = target;
        rec.line = line;
      } else {
        rec.symbol = target;
      }
      self->m_pluginBreakpoints.emplace(assignedId, std::move(rec));
    }
    if (outBpId != nullptr) *outBpId = assignedId;

    QPointer<DebuggerExtensionRegistry> selfGuard(self);
    QPointer<PluginHostBridge> bridgeGuard(ctx->bridge);
    auto apply = [selfGuard, bridgeGuard, target, line, cond]() {
      if (!selfGuard || !bridgeGuard) return;
      auto* coord = bridgeGuard->coordinator();
      if (line > 0) {
        auto& reg = execution::EventPointRegistry::instance();
        execution::EventPointFilter f;
        f.type = execution::EventPointType::SourceBreakpoint;
        bool updatedExisting = false;
        for (const auto& ep : reg.query(f)) {
          if (ep.file == target && ep.line == line) {
            auto updated = ep;
            updated.condition = cond;
            updated.enabled = true;
            (void)reg.updateEventPoint(updated);
            updatedExisting = true;
            break;
          }
        }
        if (!updatedExisting) {
          execution::EventPointSpec spec;
          spec.type = execution::EventPointType::SourceBreakpoint;
          spec.file = target;
          spec.line = line;
          spec.condition = cond;
          spec.actions = {execution::EventAction::suspend()};
          (void)reg.addEventPoint(std::move(spec));
        }
        if (coord != nullptr) coord->setBreakpoint(target, line, cond, -1);
      } else {
        gridlock::core::BreakpointManager::instance().addSymbolicBreakpoint(target, -1, cond, true);
        if (coord != nullptr) coord->setSymbolicBreakpoint(target, cond, -1, true);
      }
    };
    if (QThread::currentThread() == self->thread()) apply();
    else QMetaObject::invokeMethod(self, apply, Qt::QueuedConnection);

    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbRemoveBreakpoint(void* hostCtx, int32_t bpId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || bpId <= 0) return GRIDLOCK_ERR_INVALID_ARG;
    PluginBreakpointRecord rec;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      auto it = self->m_pluginBreakpoints.find(bpId);
      if (it == self->m_pluginBreakpoints.end()) return GRIDLOCK_ERR_NOT_FOUND;
      rec = std::move(it->second);
      self->m_pluginBreakpoints.erase(it);
    }
    if (!rec.bridge && ctx != nullptr) rec.bridge = ctx->bridge;
    std::vector<PluginBreakpointRecord> batch;
    batch.push_back(std::move(rec));
    self->removeBreakpointRecords(std::move(batch));
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbQueryMpiCollectives(
    void* hostCtx,
    gridlock_mpi_collective_info_t* outEntries,
    size_t maxEntries,
    size_t* outCount) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || ctx == nullptr || ctx->bridge == nullptr || outCount == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    bool hasAnalyzer = false;
    QVector<gridlock::core::RankCollectiveState> states;
    if (!invokeOnDbgThread(self, [&]() {
          const auto* analyzer = ctx->bridge->collectiveAnalyzer();
          if (analyzer != nullptr) {
            hasAnalyzer = true;
            states = analyzer->rankStates();
          }
        })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    if (!hasAnalyzer) {
      *outCount = 0u;
      return GRIDLOCK_OK;
    }
    *outCount = static_cast<size_t>(states.size());
    if (outEntries == nullptr) return GRIDLOCK_OK;
    if (maxEntries < static_cast<size_t>(states.size())) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;

    auto copyUtf8 = [](char* dst, size_t cap, const QString& src) {
      if (cap == 0u) return;
      const QByteArray u8 = src.toUtf8();
      const size_t n = std::min<size_t>(cap - 1u, static_cast<size_t>(u8.size()));
      if (n > 0u) std::memcpy(dst, u8.constData(), n);
      dst[n] = '\0';
    };

    for (int i = 0; i < states.size(); ++i) {
      const auto& s = states.at(i);
      auto& dst = outEntries[i];
      dst = gridlock_mpi_collective_info_t{};
      dst.struct_size = static_cast<uint32_t>(sizeof(gridlock_mpi_collective_info_t));
      dst.rank = s.rank;
      dst.in_mpi_wait = s.inMpiWait ? 1 : 0;
      dst.caller_line = s.callerLine;
      dst.mismatch = s.mismatch ? 1 : 0;
      copyUtf8(dst.collective_utf8, sizeof(dst.collective_utf8), s.collective);
      copyUtf8(dst.caller_file_utf8, sizeof(dst.caller_file_utf8), s.callerFile);
      copyUtf8(dst.caller_func_utf8, sizeof(dst.caller_func_utf8), s.callerFunc);
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbQueryMpiQueues(
    void* hostCtx,
    int32_t rankFilter,
    gridlock_mpi_queue_record_t* outRecords,
    size_t maxRecords,
    size_t* outCount) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || ctx == nullptr || ctx->bridge == nullptr || outCount == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    bool hasAnalyzer = false;
    gridlock::core::MpiQueueSnapshot snap;
    if (!invokeOnDbgThread(self, [&]() {
          const auto* analyzer = ctx->bridge->queueAnalyzer();
          if (analyzer != nullptr) {
            hasAnalyzer = true;
            snap = analyzer->snapshot(rankFilter);
          }
        })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    if (!hasAnalyzer) {
      *outCount = 0u;
      return GRIDLOCK_OK;
    }
    const size_t total = static_cast<size_t>(snap.postedReceives.size()) +
                         static_cast<size_t>(snap.unexpectedMessages.size()) +
                         static_cast<size_t>(snap.activeSends.size()) +
                         static_cast<size_t>(snap.openRequests.size()) +
                         static_cast<size_t>(snap.diagnostics.size());
    *outCount = total;
    if (outRecords == nullptr) return GRIDLOCK_OK;
    if (maxRecords < total) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;

    auto copyUtf8 = [](char* dst, size_t cap, const QString& src) {
      if (cap == 0u) return;
      const QByteArray u8 = src.toUtf8();
      const size_t n = std::min<size_t>(cap - 1u, static_cast<size_t>(u8.size()));
      if (n > 0u) std::memcpy(dst, u8.constData(), n);
      dst[n] = '\0';
    };

    size_t idx = 0u;
    auto pushQueue = [&](const QVector<gridlock::core::MpiQueueEntry>& vec, GridLockMpiQueueKind kind) {
      for (const auto& e : vec) {
        auto& r = outRecords[idx++];
        r = gridlock_mpi_queue_record_t{};
        r.struct_size = static_cast<uint32_t>(sizeof(gridlock_mpi_queue_record_t));
        r.kind = static_cast<int32_t>(kind);
        r.rank = e.rank;
        r.peer = e.peer;
        r.tag = e.tag;
        r.expected_tag = -1;
        r.callsite_line = e.callsiteLine;
        r.has_issue = e.hasIssue ? 1u : 0u;
        r.bytes = e.bytes;
        r.request_ptr = e.requestPtr;
        r.callsite_pc = e.callsitePc;
        copyUtf8(r.direction_utf8, sizeof(r.direction_utf8), e.directionLabel());
        copyUtf8(r.primitive_utf8, sizeof(r.primitive_utf8), e.primitive);
        copyUtf8(r.comm_utf8, sizeof(r.comm_utf8), e.comm);
        copyUtf8(r.status_utf8, sizeof(r.status_utf8), e.status);
        copyUtf8(r.callsite_file_utf8, sizeof(r.callsite_file_utf8), e.callsiteFile);
      }
    };
    pushQueue(snap.postedReceives, GRIDLOCK_MPI_QUEUE_POSTED_RECV);
    pushQueue(snap.unexpectedMessages, GRIDLOCK_MPI_QUEUE_UNEXPECTED);
    pushQueue(snap.activeSends, GRIDLOCK_MPI_QUEUE_ACTIVE_SEND);

    for (const auto& req : snap.openRequests) {
      auto& r = outRecords[idx++];
      r = gridlock_mpi_queue_record_t{};
      r.struct_size = static_cast<uint32_t>(sizeof(gridlock_mpi_queue_record_t));
      r.kind = static_cast<int32_t>(GRIDLOCK_MPI_QUEUE_OPEN_REQ);
      r.rank = req.rank;
      r.peer = req.peer;
      r.tag = req.tag;
      r.expected_tag = -1;
      r.callsite_line = req.callsiteLine;
      r.has_issue = (req.overwritten || req.orphaned) ? 1u : 0u;
      r.overwritten = req.overwritten ? 1u : 0u;
      r.orphaned = req.orphaned ? 1u : 0u;
      r.bytes = req.bytes;
      r.request_ptr = req.requestPtr;
      r.callsite_pc = req.callsitePc;
      copyUtf8(r.direction_utf8, sizeof(r.direction_utf8), req.direction);
      copyUtf8(r.primitive_utf8, sizeof(r.primitive_utf8), req.primitive);
      copyUtf8(r.comm_utf8, sizeof(r.comm_utf8), req.comm);
      copyUtf8(r.status_utf8, sizeof(r.status_utf8), req.status);
      copyUtf8(r.callsite_file_utf8, sizeof(r.callsite_file_utf8), req.callsiteFile);
    }

    for (const auto& d : snap.diagnostics) {
      auto& r = outRecords[idx++];
      r = gridlock_mpi_queue_record_t{};
      r.struct_size = static_cast<uint32_t>(sizeof(gridlock_mpi_queue_record_t));
      r.kind = static_cast<int32_t>(GRIDLOCK_MPI_QUEUE_DIAGNOSTIC);
      r.rank = d.rank;
      r.peer = d.peer;
      r.tag = d.actualTag;
      r.expected_tag = d.expectedTag;
      r.callsite_line = d.callsiteLine;
      r.has_issue = 1u;
      r.request_ptr = d.requestPtr;
      r.callsite_pc = d.callsitePc;
      copyUtf8(r.status_utf8, sizeof(r.status_utf8), d.status);
      copyUtf8(r.callsite_file_utf8, sizeof(r.callsite_file_utf8), d.callsiteFile);
      copyUtf8(r.summary_utf8, sizeof(r.summary_utf8), d.summary);
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace gridlock::core::plugins
