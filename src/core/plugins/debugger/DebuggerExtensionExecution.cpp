/**
 * @file DebuggerExtensionExecution.cpp
 * @brief Execution Control Center ABI callbacks (`query_event_points`, `add_event_point`,
 *        and `query_timepoints`) for `DebuggerExtensionRegistry`.
 */

#include "DebuggerExtensionRegistry.hpp"

#include "../../execution_control/EventPointRegistry.hpp"
#include "../../execution_control/TimepointTracker.hpp"
#include "../../hpc/gdb/GdbMiParser.hpp"
#include "../../hpc/gdb/GdbRankCoordinator.hpp"
#include "../../hpc/memory/NativeMemoryReader.hpp"
#include "../PluginHostBridge.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

#include <QByteArray>
#include <QCoreApplication>
#include <QMetaObject>
#include <QRegularExpression>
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

namespace {

bool isSafeEnvKey(const char* raw, QString* outKey) {
  if (raw == nullptr || raw[0] == '\0') return false;
  for (const char* p = raw; *p != '\0'; ++p) {
    const unsigned char ch = static_cast<unsigned char>(*p);
    if (ch == '\r' || ch == '\n' || ch == '=' || ch <= 0x20u || ch == 0x7Fu) return false;
  }
  if (outKey != nullptr) *outKey = QString::fromUtf8(raw);
  return true;
}

bool isSafeLaunchToken(const char* raw, bool allowEmpty, QString* outToken) {
  if (raw == nullptr) return false;
  if (!allowEmpty && raw[0] == '\0') return false;
  for (const char* p = raw; *p != '\0'; ++p) {
    if (*p == '\r' || *p == '\n') return false;
  }
  if (outToken != nullptr) *outToken = QString::fromUtf8(raw);
  return true;
}

struct LaunchWriterState {
  QProcessEnvironment* env = nullptr;
  QStringList* wrapperArgs = nullptr;
  QStringList* targetArgs = nullptr;
};

GridLockStatus GRIDLOCK_CALL cbLaunchSetEnv(
    void* writerCtx, const char* keyUtf8, const char* valueUtf8, int32_t overwrite) noexcept {
  try {
    auto* st = static_cast<LaunchWriterState*>(writerCtx);
    QString key;
    QString val;
    if (st == nullptr || st->env == nullptr || !isSafeEnvKey(keyUtf8, &key) ||
        !isSafeLaunchToken(valueUtf8, /*allowEmpty=*/true, &val)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    if (overwrite == 0 && st->env->contains(key)) return GRIDLOCK_OK;
    st->env->insert(key, val);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL cbLaunchAppendPathEnv(
    void* writerCtx, const char* keyUtf8, const char* itemUtf8, char separator) noexcept {
  try {
    auto* st = static_cast<LaunchWriterState*>(writerCtx);
    QString key;
    QString item;
    if (st == nullptr || st->env == nullptr || !isSafeEnvKey(keyUtf8, &key) ||
        !isSafeLaunchToken(itemUtf8, /*allowEmpty=*/false, &item) ||
        separator == '\r' || separator == '\n') {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const char sep = (separator == '\0') ? ':' : separator;
    const QString prev = st->env->value(key);
    st->env->insert(key, prev.isEmpty() ? item : (prev + QLatin1Char(sep) + item));
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL cbLaunchPrependWrapperArg(
    void* writerCtx, const char* argUtf8) noexcept {
  try {
    auto* st = static_cast<LaunchWriterState*>(writerCtx);
    QString arg;
    if (st == nullptr || st->wrapperArgs == nullptr ||
        !isSafeLaunchToken(argUtf8, /*allowEmpty=*/false, &arg)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    st->wrapperArgs->prepend(arg);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL cbLaunchAppendTargetArg(
    void* writerCtx, const char* argUtf8) noexcept {
  try {
    auto* st = static_cast<LaunchWriterState*>(writerCtx);
    QString arg;
    if (st == nullptr || st->targetArgs == nullptr ||
        !isSafeLaunchToken(argUtf8, /*allowEmpty=*/false, &arg)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    st->targetArgs->append(arg);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbRegisterLaunchHook(
    void* hostCtx, const gridlock_launch_hook_desc_t* desc) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    if (self == nullptr || desc == nullptr ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    if (desc->struct_size < sizeof(gridlock_launch_hook_desc_t)) {
      return GRIDLOCK_ERR_ABI_MISMATCH;
    }
    if (desc->hook_id_utf8 == nullptr || desc->hook_id_utf8[0] == '\0' ||
        desc->on_prepare_launch == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString hookId = QString::fromUtf8(desc->hook_id_utf8).trimmed();
    if (hookId.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

    std::lock_guard<std::mutex> lock(self->m_mutex);
    for (auto& existing : self->m_launchHooks) {
      if (existing.ownerPluginId == ctx->numericPluginId && existing.hookId == hookId) {
        existing.priority = desc->priority;
        existing.callback = desc->on_prepare_launch;
        existing.pluginCtx = desc->plugin_ctx;
        existing.hostApi = ctx->boundApi;
        return GRIDLOCK_OK;
      }
    }
    RegisteredLaunchHook rec;
    rec.ownerPluginId = ctx->numericPluginId;
    rec.pluginIdStr = ctx->pluginId;
    rec.hookId = hookId;
    rec.priority = desc->priority;
    rec.registrationOrder = self->m_nextLaunchHookOrder++;
    rec.callback = desc->on_prepare_launch;
    rec.pluginCtx = desc->plugin_ctx;
    rec.hostApi = ctx->boundApi;
    self->m_launchHooks.push_back(std::move(rec));
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbUnregisterLaunchHook(
    void* hostCtx, const char* hookIdUtf8) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    if (self == nullptr || hookIdUtf8 == nullptr || hookIdUtf8[0] == '\0') {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString hookId = QString::fromUtf8(hookIdUtf8).trimmed();
    std::lock_guard<std::mutex> lock(self->m_mutex);
    const size_t removed = std::erase_if(self->m_launchHooks, [&](const RegisteredLaunchHook& h) {
      const bool ownerMatch = (ctx->numericPluginId == 0u || h.ownerPluginId == ctx->numericPluginId);
      return ownerMatch && h.hookId == hookId;
    });
    return (removed > 0u) ? GRIDLOCK_OK : GRIDLOCK_ERR_NOT_FOUND;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

void DebuggerExtensionRegistry::runLaunchHooks(const QString& targetPath,
                                               const QString& workingDir,
                                               int32_t rankCount,
                                               uint32_t launchFlags,
                                               QProcessEnvironment& env,
                                               QStringList& wrapperArgs,
                                               QStringList& targetArgs) {
  std::vector<RegisteredLaunchHook> hooks;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    hooks = m_launchHooks;
  }
  if (hooks.empty()) return;
  std::stable_sort(hooks.begin(), hooks.end(),
                   [](const RegisteredLaunchHook& a, const RegisteredLaunchHook& b) {
                     if (a.priority != b.priority) return a.priority < b.priority;
                     return a.registrationOrder < b.registrationOrder;
                   });
  const QByteArray targetUtf8 = targetPath.toUtf8();
  const QByteArray workDirUtf8 = workingDir.toUtf8();
  LaunchWriterState writer{&env, &wrapperArgs, &targetArgs};
  gridlock_launch_mutation_ctx_t mut{};
  mut.struct_size = static_cast<uint32_t>(sizeof(gridlock_launch_mutation_ctx_t));
  mut.launch_flags = launchFlags;
  mut.rank_count = (std::max)(1, rankCount);
  mut.target_path_utf8 = targetUtf8.isEmpty() ? nullptr : targetUtf8.constData();
  mut.working_dir_utf8 = workDirUtf8.isEmpty() ? nullptr : workDirUtf8.constData();
  mut.writer_ctx = &writer;
  mut.set_env = &cbLaunchSetEnv;
  mut.append_path_env = &cbLaunchAppendPathEnv;
  mut.prepend_wrapper_arg = &cbLaunchPrependWrapperArg;
  mut.append_target_arg = &cbLaunchAppendTargetArg;

  for (const auto& hook : hooks) {
    if (hook.callback == nullptr) continue;
    try {
      (void)hook.callback(hook.pluginCtx, hook.hostApi, &mut);
    } catch (...) {
    }
  }
}

size_t DebuggerExtensionRegistry::launchHookCount() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_launchHooks.size();
}

void DebuggerExtensionRegistry::setFocusRankHandler(FocusRankHandler handler) {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_focusRankHandler = std::move(handler);
}

void DebuggerExtensionRegistry::setHeadlessRankCount(int32_t rankCount) {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_headlessRankCount = rankCount;
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbFocusRank(
    void* hostCtx, int32_t rank, int32_t frameLevel) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    if (self == nullptr || rank < 0 ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    GridLockStatus st = GRIDLOCK_OK;
    if (!invokeOnDbgExecThread(self, [&]() {
          FocusRankHandler handler;
          int32_t headlessCount = -1;
          {
            std::lock_guard<std::mutex> lock(self->m_mutex);
            handler = self->m_focusRankHandler;
            headlessCount = self->m_headlessRankCount;
          }
          auto* coord = ctx->bridge->coordinator();
          const int32_t totalRanks =
              (coord != nullptr) ? static_cast<int32_t>(coord->processCount()) : headlessCount;
          if (totalRanks <= 0 || rank >= totalRanks) {
            st = GRIDLOCK_ERR_INVALID_ARG;
            return;
          }
          if (handler) {
            st = handler(rank, frameLevel);
            if (st != GRIDLOCK_OK) return;
          }
          ctx->bridge->setActiveRank(rank);
          emit self->focusRankRequested(rank, frameLevel);
        })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    return st;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

namespace {

constexpr size_t kMaxPluginMemoryIoBytes = 16u * 1024u * 1024u;

bool isSafeMiExpr(const char* raw, QString* outExpr) {
  if (raw == nullptr) return false;
  const QString s = QString::fromUtf8(raw).trimmed();
  if (s.isEmpty() || s.contains(QChar('\0')) || s.contains(QLatin1Char('\n')) ||
      s.contains(QLatin1Char('\r'))) {
    return false;
  }
  if (outExpr != nullptr) *outExpr = s;
  return true;
}

QString escapeMiQuoted(const QString& raw) {
  QString out = raw;
  out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
      .replace(QLatin1Char('"'), QStringLiteral("\\\""));
  return out;
}

QString extractMiField(const QString& payload, const QString& key) {
  const QRegularExpression re(QStringLiteral("(?:^|[,{])%1=\"((?:\\\\.|[^\"])*)\"").arg(key));
  const auto m = re.match(payload);
  return m.hasMatch() ? gridlock::mi::unescapeMiString(m.captured(1)) : QString();
}

bool parseU64FromMiValue(const QString& raw, uint64_t* outVal) {
  if (outVal == nullptr) return false;
  QString s = raw.trimmed();
  if (s.isEmpty()) return false;
  static const QRegularExpression kHexRe(QStringLiteral("0[xX]([0-9A-Fa-f]+)"));
  if (const auto hm = kHexRe.match(s); hm.hasMatch()) {
    bool ok = false;
    const qulonglong v = hm.captured(1).toULongLong(&ok, 16);
    if (ok) { *outVal = static_cast<uint64_t>(v); return true; }
  }
  static const QRegularExpression kDecRe(QStringLiteral("^([0-9]+)"));
  if (const auto dm = kDecRe.match(s); dm.hasMatch()) {
    bool ok = false;
    const qulonglong v = dm.captured(1).toULongLong(&ok, 10);
    if (ok) { *outVal = static_cast<uint64_t>(v); return true; }
  }
  return false;
}

bool isContiguousContainerType(const QString& typeName) {
  const QString t = typeName.trimmed();
  if (t.isEmpty()) return false;
  if (t.contains(QLatin1String("std::vector<")) || t.contains(QLatin1String("std::__1::vector<")) ||
      t.contains(QLatin1String("std::span<")) || t.contains(QLatin1String("std::__1::span<")) ||
      t.contains(QLatin1String("std::array<")) || t.contains(QLatin1String("std::__1::array<")) ||
      t.contains(QLatin1String("std::valarray<")) || t.contains(QLatin1String("QVector<")) ||
      t.contains(QLatin1String("QList<"))) {
    return true;
  }
  static const QRegularExpression kFixedArrRe(QStringLiteral("\\[\\s*\\d+\\s*\\]\\s*$"));
  return kFixedArrRe.match(t).hasMatch();
}

QString extractFirstTemplateArg(const QString& typeName) {
  const qsizetype lt = typeName.indexOf(QLatin1Char('<'));
  if (lt < 0) return {};
  int depth = 0;
  for (qsizetype i = lt + 1; i < typeName.size(); ++i) {
    const QChar c = typeName.at(i);
    if (c == QLatin1Char('<')) ++depth;
    else if (c == QLatin1Char('>')) {
      if (depth == 0) return typeName.mid(lt + 1, i - lt - 1).trimmed();
      --depth;
    } else if (c == QLatin1Char(',') && depth == 0) {
      return typeName.mid(lt + 1, i - lt - 1).trimmed();
    }
  }
  return {};
}

}  // namespace

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbReadMemory(
    void* hostCtx, int32_t rank, uint64_t address,
    void* outBytes, size_t numBytes, size_t* outRead) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    if (self == nullptr || rank < 0 || numBytes > kMaxPluginMemoryIoBytes ||
        (numBytes > 0u && outBytes == nullptr) ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    if (outRead != nullptr) *outRead = 0u;
    if (numBytes == 0u) return GRIDLOCK_OK;

    qint64 pid = 0;
    GridLockStatus preStatus = GRIDLOCK_OK;
    if (!invokeOnDbgExecThread(self, [&]() {
          auto* coord = ctx->bridge->coordinator();
          if (coord == nullptr || rank >= coord->processCount()) {
            preStatus = GRIDLOCK_ERR_INVALID_RANK;
            return;
          }
          if (!coord->getRankState(rank).isStopped()) {
            preStatus = GRIDLOCK_ERR_NOT_STOPPED;
            return;
          }
          pid = coord->pidForRank(rank);
        })) {
      return GRIDLOCK_ERR_UNSUPPORTED;
    }
    if (preStatus != GRIDLOCK_OK) return preStatus;

    if (pid > 0 && address != 0u) {
      const auto native = NativeMemoryReader::readBytesDetailed(
          static_cast<pid_t>(pid), static_cast<uintptr_t>(address), numBytes);
      if (native.ok() && native.bytes.size() == numBytes) {
        std::memcpy(outBytes, native.bytes.data(), numBytes);
        if (outRead != nullptr) *outRead = numBytes;
        return GRIDLOCK_OK;
      }
    }

    const QString cmd = QStringLiteral("-data-read-memory-bytes 0x%1 %2")
                            .arg(address, 0, 16)
                            .arg(static_cast<qulonglong>(numBytes));
    QString payload;
    const GridLockStatus st = self->runSyncMiCommand(ctx, rank, cmd, &payload, true);
    if (st != GRIDLOCK_OK) {
      return (st == GRIDLOCK_ERR_EVAL_FAILED) ? GRIDLOCK_ERR_MEMORY_READ_FAILED : st;
    }
    const QString hex = extractMiField(payload, QStringLiteral("contents"));
    if (hex.isEmpty()) return GRIDLOCK_ERR_MEMORY_READ_FAILED;
    const QByteArray decoded = QByteArray::fromHex(hex.toLatin1());
    const size_t n = (std::min)(numBytes, static_cast<size_t>(decoded.size()));
    if (n == 0u) return GRIDLOCK_ERR_MEMORY_READ_FAILED;
    std::memcpy(outBytes, decoded.constData(), n);
    if (outRead != nullptr) *outRead = n;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbWriteMemory(
    void* hostCtx, int32_t rank, uint64_t address,
    const void* inBytes, size_t numBytes, size_t* outWritten) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    if (self == nullptr || rank < 0 || numBytes > kMaxPluginMemoryIoBytes ||
        (numBytes > 0u && inBytes == nullptr) ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    if (!ctx->workspaceTrusted) return GRIDLOCK_ERR_PERMISSION_DENIED;
    if (outWritten != nullptr) *outWritten = 0u;
    if (numBytes == 0u) return GRIDLOCK_OK;

    const QByteArray raw(static_cast<const char*>(inBytes), static_cast<qsizetype>(numBytes));
    const QString hex = QString::fromLatin1(raw.toHex());
    const QString cmd = QStringLiteral("-data-write-memory-bytes 0x%1 \"%2\"")
                            .arg(address, 0, 16)
                            .arg(hex);
    QString payload;
    const GridLockStatus st = self->runSyncMiCommand(ctx, rank, cmd, &payload, true);
    if (st != GRIDLOCK_OK) {
      return (st == GRIDLOCK_ERR_EVAL_FAILED) ? GRIDLOCK_ERR_MEMORY_READ_FAILED : st;
    }
    if (outWritten != nullptr) *outWritten = numBytes;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbQueryTypeInfo(
    void* hostCtx, int32_t rank, const char* exprUtf8, GridLockTypeInfo* outInfo) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    QString expr;
    if (self == nullptr || rank < 0 || outInfo == nullptr || !isSafeMiExpr(exprUtf8, &expr) ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    if (outInfo->struct_size < sizeof(GridLockTypeInfo)) return GRIDLOCK_ERR_ABI_MISMATCH;

    const QString esc = escapeMiQuoted(expr);
    QString varPayload;
    const GridLockStatus varSt = self->runSyncMiCommand(
        ctx, rank, QStringLiteral("-var-create - * \"%1\"").arg(esc), &varPayload, true);
    if (varSt != GRIDLOCK_OK) return varSt;

    const QString varName = extractMiField(varPayload, QStringLiteral("name"));
    const QString typeName = extractMiField(varPayload, QStringLiteral("type"));
    if (!varName.isEmpty()) {
      QString delPayload;
      (void)self->runSyncMiCommand(
          ctx, rank, QStringLiteral("-var-delete \"%1\"").arg(escapeMiQuoted(varName)), &delPayload, false);
    }
    if (typeName.isEmpty()) return GRIDLOCK_ERR_EVAL_FAILED;

    uint64_t byteSize = 0u;
    QString szPayload;
    if (self->runSyncMiCommand(
            ctx, rank, QStringLiteral("-data-evaluate-expression \"sizeof(%1)\"").arg(esc),
            &szPayload, true) == GRIDLOCK_OK) {
      (void)parseU64FromMiValue(extractMiField(szPayload, QStringLiteral("value")), &byteSize);
    }

    const uint32_t savedSize = outInfo->struct_size;
    std::memset(outInfo, 0, sizeof(GridLockTypeInfo));
    outInfo->struct_size = savedSize;
    outInfo->abi_major = GRIDLOCK_PLUGIN_ABI_MAJOR;
    outInfo->abi_minor = GRIDLOCK_PLUGIN_ABI_MINOR;
    outInfo->byte_size = byteSize;
    outInfo->is_pointer = (typeName.trimmed().endsWith(QLatin1Char('*')) ||
                           typeName.contains(QLatin1String("(*)")))
                              ? 1
                              : 0;
    outInfo->is_contiguous_container = isContiguousContainerType(typeName) ? 1 : 0;
    copyUtf8Field(outInfo->type_name_utf8, sizeof(outInfo->type_name_utf8), typeName);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbResolveContiguousRange(
    void* hostCtx, int32_t rank, const char* exprUtf8, GridLockContiguousRange* outRange) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    QString expr;
    if (self == nullptr || rank < 0 || outRange == nullptr || !isSafeMiExpr(exprUtf8, &expr) ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    if (outRange->struct_size < sizeof(GridLockContiguousRange)) return GRIDLOCK_ERR_ABI_MISMATCH;

    GridLockTypeInfo ti{};
    ti.struct_size = static_cast<uint32_t>(sizeof(ti));
    const GridLockStatus tiSt = cbQueryTypeInfo(hostCtx, rank, exprUtf8, &ti);
    if (tiSt != GRIDLOCK_OK) return tiSt;

    const QString containerType = QString::fromUtf8(ti.type_name_utf8).trimmed();
    auto evalU64 = [&](const QString& e, uint64_t* outV) -> bool {
      QString p;
      if (self->runSyncMiCommand(
              ctx, rank, QStringLiteral("-data-evaluate-expression \"%1\"").arg(escapeMiQuoted(e)),
              &p, true) != GRIDLOCK_OK) {
        return false;
      }
      return parseU64FromMiValue(extractMiField(p, QStringLiteral("value")), outV);
    };

    uint64_t dataAddr = 0u;
    uint64_t elemCount = 0u;
    uint64_t elemSize = 0u;
    QString elemType;
    bool resolved = false;

    static const QRegularExpression kFixedArrRe(QStringLiteral("^(.+?)\\s*\\[\\s*(\\d+)\\s*\\]$"));
    if (const auto am = kFixedArrRe.match(containerType); am.hasMatch()) {
      elemType = am.captured(1).trimmed();
      elemCount = am.captured(2).toULongLong();
      if (evalU64(QStringLiteral("(unsigned long long)&((%1)[0])").arg(expr), &dataAddr) &&
          evalU64(QStringLiteral("sizeof((%1)[0])").arg(expr), &elemSize)) {
        resolved = true;
      }
    } else if (containerType.contains(QLatin1String("std::vector<")) ||
               containerType.contains(QLatin1String("std::__1::vector<"))) {
      elemType = extractFirstTemplateArg(containerType);
      uint64_t finishAddr = 0u;
      const bool libstd =
          evalU64(QStringLiteral("(unsigned long long)((%1)._M_impl._M_start)").arg(expr), &dataAddr) &&
          evalU64(QStringLiteral("(unsigned long long)((%1)._M_impl._M_finish)").arg(expr), &finishAddr) &&
          evalU64(QStringLiteral("sizeof(*((%1)._M_impl._M_start))").arg(expr), &elemSize);
      const bool libcxx = !libstd &&
          evalU64(QStringLiteral("(unsigned long long)((%1).__begin_)").arg(expr), &dataAddr) &&
          evalU64(QStringLiteral("(unsigned long long)((%1).__end_)").arg(expr), &finishAddr) &&
          evalU64(QStringLiteral("sizeof(*((%1).__begin_))").arg(expr), &elemSize);
      if ((libstd || libcxx) && elemSize > 0u && finishAddr >= dataAddr) {
        elemCount = (finishAddr - dataAddr) / elemSize;
        resolved = true;
      }
    } else if (containerType.contains(QLatin1String("std::span<")) ||
               containerType.contains(QLatin1String("std::__1::span<"))) {
      elemType = extractFirstTemplateArg(containerType);
      const bool libstd =
          evalU64(QStringLiteral("(unsigned long long)((%1)._M_ptr)").arg(expr), &dataAddr) &&
          evalU64(QStringLiteral("(unsigned long long)((%1)._M_extent._M_extent_value)").arg(expr), &elemCount) &&
          evalU64(QStringLiteral("sizeof(*((%1)._M_ptr))").arg(expr), &elemSize);
      const bool libcxx = !libstd &&
          evalU64(QStringLiteral("(unsigned long long)((%1).__data_)").arg(expr), &dataAddr) &&
          evalU64(QStringLiteral("(unsigned long long)((%1).__size_)").arg(expr), &elemCount) &&
          evalU64(QStringLiteral("sizeof(*((%1).__data_))").arg(expr), &elemSize);
      resolved = libstd || libcxx;
    } else if (containerType.contains(QLatin1String("std::array<")) ||
               containerType.contains(QLatin1String("std::__1::array<"))) {
      elemType = extractFirstTemplateArg(containerType);
      const bool ok =
          (evalU64(QStringLiteral("(unsigned long long)&((%1)._M_elems[0])").arg(expr), &dataAddr) ||
           evalU64(QStringLiteral("(unsigned long long)&((%1).__elems_[0])").arg(expr), &dataAddr)) &&
          evalU64(QStringLiteral("sizeof((%1)._M_elems[0])").arg(expr), &elemSize);
      if (ok && elemSize > 0u) {
        elemCount = ti.byte_size / elemSize;
        resolved = true;
      }
    }

    if (!resolved) return GRIDLOCK_ERR_UNSUPPORTED;

    const uint32_t savedSize = outRange->struct_size;
    std::memset(outRange, 0, sizeof(GridLockContiguousRange));
    outRange->struct_size = savedSize;
    outRange->abi_major = GRIDLOCK_PLUGIN_ABI_MAJOR;
    outRange->abi_minor = GRIDLOCK_PLUGIN_ABI_MINOR;
    outRange->data_address = dataAddr;
    outRange->element_count = elemCount;
    outRange->element_size = elemSize;
    copyUtf8Field(outRange->element_type_utf8, sizeof(outRange->element_type_utf8), elemType);
    copyUtf8Field(outRange->container_type_utf8, sizeof(outRange->container_type_utf8), containerType);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DebuggerExtensionRegistry::cbRegisterVariableAction(
    void* hostCtx, const char* actionId, const char* menuLabel, const char* typeRegex,
    GridLockVariableActionCallback cb, void* pluginCtx) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DebuggerExtensionRegistry* self = dbgRegFromHostCtxExec(hostCtx, &ctx);
    if (self == nullptr || actionId == nullptr || menuLabel == nullptr || typeRegex == nullptr ||
        cb == nullptr || ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString id = QString::fromUtf8(actionId).trimmed();
    const QString label = QString::fromUtf8(menuLabel).trimmed();
    const QString pattern = QString::fromUtf8(typeRegex);
    if (id.isEmpty() || label.isEmpty() || pattern.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
    QRegularExpression compiled(pattern);
    if (!compiled.isValid()) return GRIDLOCK_ERR_INVALID_ARG;

    RegisteredVariableAction act;
    act.pluginId = ctx->pluginId;
    act.actionId = id;
    act.menuLabel = label;
    act.typeRegexPattern = pattern;
    act.compiledRegex = std::move(compiled);
    act.callback = cb;
    act.pluginCtx = pluginCtx;
    act.hostApi = ctx->boundApi ? ctx->boundApi : ctx->bridge->hostApi();

    std::lock_guard<std::mutex> lock(self->m_mutex);
    for (auto& existing : self->m_variableActions) {
      if (existing.ownerPluginId == ctx->numericPluginId && existing.action.actionId == id) {
        existing.action = std::move(act);
        return GRIDLOCK_OK;
      }
    }
    self->m_variableActions.push_back(OwnedVariableAction{ctx->numericPluginId, std::move(act)});
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

QVector<RegisteredVariableAction> DebuggerExtensionRegistry::variableActions() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<RegisteredVariableAction> out;
  out.reserve(static_cast<qsizetype>(m_variableActions.size()));
  for (const auto& entry : m_variableActions) out.append(entry.action);
  return out;
}

QVector<RegisteredVariableAction> DebuggerExtensionRegistry::matchingVariableActions(
    const QString& typeName) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<RegisteredVariableAction> out;
  for (const auto& entry : m_variableActions) {
    if (entry.action.compiledRegex.isValid() &&
        entry.action.compiledRegex.match(typeName).hasMatch()) {
      out.append(entry.action);
    }
  }
  return out;
}

std::optional<RegisteredVariableAction> DebuggerExtensionRegistry::findVariableAction(
    const QString& actionId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& entry : m_variableActions) {
    if (entry.action.actionId == actionId) return entry.action;
  }
  return std::nullopt;
}

}  // namespace gridlock::core::plugins
