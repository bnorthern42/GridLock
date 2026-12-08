/**
 * @file DebuggerExtensionExecution.cpp
 * @brief Execution Control Center ABI callbacks (`query_event_points`, `add_event_point`,
 *        and `query_timepoints`) for `DebuggerExtensionRegistry`.
 */

#include "DebuggerExtensionRegistry.hpp"

#include "../../execution_control/EventPointRegistry.hpp"
#include "../../execution_control/TimepointTracker.hpp"
#include "../PluginHostBridge.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

#include <QCoreApplication>
#include <QMetaObject>
#include <QThread>

namespace gridlock::core::plugins {

namespace {

DebuggerExtensionRegistry* dbgRegFromHostCtxExec(void* hostCtx, PluginBindingContext** outCtx) {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (outCtx != nullptr) *outCtx = ctx;
  if (ctx == nullptr || ctx->bridge == nullptr) return nullptr;
  return ctx->bridge->debuggerRegistry();
}

template <typename Fn>
bool invokeOnDbgExecThread(DebuggerExtensionRegistry* self, Fn&& fn) {
  if (self == nullptr) return false;
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != self->thread()) {
    return QMetaObject::invokeMethod(self, std::forward<Fn>(fn), Qt::BlockingQueuedConnection);
  }
  std::forward<Fn>(fn)();
  return true;
}

void copyUtf8Field(char* dst, size_t cap, const QString& s) {
  if (cap == 0u) return;
  const QByteArray b = s.toUtf8();
  const size_t n = (std::min)(cap - 1u, static_cast<size_t>(b.size()));
  if (n > 0u) std::memcpy(dst, b.constData(), n);
  dst[n] = '\0';
}

}  // namespace

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbQueryEventPoints(
    void* hostCtx,
    gridlock_event_point_record_t* outRecords,
    size_t maxRecords,
    size_t* outCount) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    if (self == nullptr || outCount == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    QVector<execution::EventPointSpec> all;
    if (!invokeOnDbgExecThread(self, [&]() {
          all = execution::EventPointRegistry::instance().allEventPoints();
        })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    *outCount = static_cast<size_t>(all.size());
    if (outRecords == nullptr || maxRecords == 0u) return GRIDLOCK_OK;
    if (maxRecords < static_cast<size_t>(all.size())) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    for (qsizetype i = 0; i < all.size(); ++i) {
      auto& r = outRecords[i];
      r = gridlock_event_point_record_t{};
      r.struct_size = static_cast<uint32_t>(sizeof(gridlock_event_point_record_t));
      r.id = all[i].id;
      r.type = static_cast<int32_t>(all[i].type);
      r.enabled = all[i].enabled ? 1 : 0;
      r.hit_count = all[i].hitCount;
      r.line = all[i].line;
      copyUtf8Field(r.display_code_utf8, sizeof(r.display_code_utf8), all[i].displayCode);
      copyUtf8Field(r.type_utf8, sizeof(r.type_utf8), execution::eventPointTypeToString(all[i].type));
      copyUtf8Field(r.target_utf8, sizeof(r.target_utf8), all[i].effectiveTargetLabel());
      copyUtf8Field(r.scope_utf8, sizeof(r.scope_utf8), all[i].scope.toDisplayString());
      copyUtf8Field(r.condition_utf8, sizeof(r.condition_utf8), all[i].condition);
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbAddEventPoint(
    void* hostCtx,
    const gridlock_event_point_create_desc_t* desc,
    uint64_t* outId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    if (self == nullptr || desc == nullptr ||
        desc->struct_size < sizeof(gridlock_event_point_create_desc_t) ||
        desc->target_utf8 == nullptr || desc->target_utf8[0] == '\0' ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    execution::EventPointSpec spec;
    const QString typeStr =
        desc->type_utf8 ? QString::fromUtf8(desc->type_utf8).trimmed() : QString();
    bool okType = false;
    spec.type = typeStr.isEmpty() ? execution::EventPointType::SourceBreakpoint
                                  : execution::eventPointTypeFromString(typeStr, &okType);
    if (!typeStr.isEmpty() && !okType) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString target = QString::fromUtf8(desc->target_utf8).trimmed();
    if (spec.type == execution::EventPointType::SourceBreakpoint ||
        spec.type == execution::EventPointType::Tracepoint ||
        spec.type == execution::EventPointType::Timepoint) {
      const qsizetype colon = target.lastIndexOf(QLatin1Char(':'));
      bool okLn = false;
      const int ln = (colon > 0) ? target.mid(colon + 1).toInt(&okLn) : 0;
      if (okLn && ln > 0) {
        spec.file = target.left(colon).trimmed();
        spec.line = ln;
      } else {
        spec.symbol = target;
      }
    } else if (spec.type == execution::EventPointType::SymbolicBreakpoint) {
      spec.symbol = target;
    } else if (spec.type == execution::EventPointType::Watchpoint) {
      spec.watchExpression = target;
    } else if (spec.type == execution::EventPointType::Catchpoint) {
      spec.catchFilter = target;
    } else if (spec.type == execution::EventPointType::MpiEvent) {
      spec.mpiSymbolFilter = target;
    }
    spec.condition =
        desc->condition_utf8 ? QString::fromUtf8(desc->condition_utf8).trimmed() : QString();
    if (desc->scope_utf8 && desc->scope_utf8[0] != '\0') {
      spec.scope = execution::TriggerScope::parseSpec(QString::fromUtf8(desc->scope_utf8));
    }
    if (desc->log_template_utf8 && desc->log_template_utf8[0] != '\0') {
      spec.actions.append(
          execution::EventAction::logMessage(QString::fromUtf8(desc->log_template_utf8)));
    }
    if (desc->capture_stack != 0) spec.actions.append(execution::EventAction::captureStack());
    if (desc->create_checkpoint != 0) {
      spec.actions.append(execution::EventAction::createCheckpoint());
    }
    if (desc->suspend != 0) spec.actions.append(execution::EventAction::suspend());
    spec.target = spec.effectiveTargetLabel();
    uint64_t assigned = 0u;
    if (!invokeOnDbgExecThread(self, [&]() {
          assigned = execution::EventPointRegistry::instance().addEventPoint(std::move(spec));
        })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    if (outId != nullptr) *outId = assigned;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbQueryTimepoints(
    void* hostCtx,
    gridlock_timepoint_record_t* outRecords,
    size_t maxRecords,
    size_t* outCount) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    if (self == nullptr || outCount == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    QVector<execution::TimepointSummary> summaries;
    if (!invokeOnDbgExecThread(self, [&]() {
          auto& reg = execution::EventPointRegistry::instance();
          const auto& tracker = execution::TimepointTracker::instance();
          for (const auto& ep : reg.allEventPoints()) {
            if (ep.type == execution::EventPointType::Timepoint) {
              summaries.append(tracker.summary(ep.id, &reg));
            }
          }
        })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    *outCount = static_cast<size_t>(summaries.size());
    if (outRecords == nullptr || maxRecords == 0u) return GRIDLOCK_OK;
    if (maxRecords < static_cast<size_t>(summaries.size())) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    for (qsizetype i = 0; i < summaries.size(); ++i) {
      const auto& sum = summaries[i];
      auto& r = outRecords[i];
      r = gridlock_timepoint_record_t{};
      r.struct_size = static_cast<uint32_t>(sizeof(gridlock_timepoint_record_t));
      r.id = sum.eventPointId;
      copyUtf8Field(r.display_code_utf8, sizeof(r.display_code_utf8), sum.displayCode);
      copyUtf8Field(r.start_target_utf8, sizeof(r.start_target_utf8), sum.startTarget);
      copyUtf8Field(r.end_target_utf8, sizeof(r.end_target_utf8), sum.endTarget);
      r.total_samples = sum.totalSamples;
      r.min_ms = sum.minMs;
      r.avg_ms = sum.avgMs;
      r.max_ms = sum.maxMs;
      r.skew_pct = sum.skewPct;
      const uint32_t nRanks = static_cast<uint32_t>(
          std::min<qsizetype>(sum.perRank.size(), GRIDLOCK_MAX_TIMEPOINT_RANK_STATS));
      r.rank_stat_count = nRanks;
      for (uint32_t j = 0; j < nRanks; ++j) {
        r.per_rank[j].rank = sum.perRank[j].rank;
        r.per_rank[j].sample_count = sum.perRank[j].sampleCount;
        r.per_rank[j].last_ms = sum.perRank[j].lastMs;
        r.per_rank[j].min_ms = sum.perRank[j].minMs;
        r.per_rank[j].avg_ms = sum.perRank[j].avgMs;
        r.per_rank[j].max_ms = sum.perRank[j].maxMs;
      }
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace gridlock::core::plugins
