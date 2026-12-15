/**
 * @file AutocmdDispatcher.cpp
 * @brief Priority-sorted, glob-filtered, GUI-marshaled `gridlock_autocmd_api_t` implementation.
 */

#include "AutocmdDispatcher.hpp"

#include "../PluginHostBridge.hpp"

#include <algorithm>

#include <QByteArray>
#include <QCoreApplication>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QThread>

namespace gridlock::core::plugins {

namespace {

bool matchesHookPattern(const AutocmdDispatcher::AutocmdHook& hook, const QString& fileOrUri) {
  if (hook.matchAll) return true;
  if (fileOrUri.isEmpty()) return false;
  if (hook.compiledGlob.match(fileOrUri).hasMatch()) return true;
  const QString baseName = QFileInfo(fileOrUri).fileName();
  return !baseName.isEmpty() && hook.compiledGlob.match(baseName).hasMatch();
}

}  // namespace

AutocmdDispatcher::AutocmdDispatcher(QObject* parent) : QObject(parent) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_autocmd_api_t));
  m_vtable.subscribe = &AutocmdDispatcher::cbSubscribe;
  m_vtable.unsubscribe = &AutocmdDispatcher::cbUnsubscribe;
  m_vtable.clear_group = &AutocmdDispatcher::cbClearGroup;
}

void AutocmdDispatcher::onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& bucket : m_hooks) {
    std::erase_if(bucket, [&](const AutocmdHook& h) {
      return (numericPluginId != 0u && h.ownerPluginId == numericPluginId) ||
             (!pluginId.isEmpty() && h.pluginIdStr == pluginId);
    });
  }
}

void AutocmdDispatcher::clearAll() {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& bucket : m_hooks) bucket.clear();
}

GridLockStatus AutocmdDispatcher::subscribeHook(uint32_t ownerPluginId,
                                                const QString& pluginIdStr,
                                                const gridlock_autocmd_desc_t* desc,
                                                uint64_t* outHookId) {
  if (desc == nullptr || desc->callback == nullptr ||
      desc->struct_size < sizeof(gridlock_autocmd_desc_t) ||
      desc->event_kind < 0 || desc->event_kind >= GRIDLOCK_AUTOCMD_EVENT_COUNT) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  AutocmdHook hook;
  hook.ownerPluginId = ownerPluginId;
  hook.pluginIdStr = pluginIdStr;
  hook.eventKind = desc->event_kind;
  hook.priority = desc->priority;
  hook.pattern = desc->pattern_utf8 ? QString::fromUtf8(desc->pattern_utf8).trimmed() : QString();
  hook.matchAll = hook.pattern.isEmpty() || hook.pattern == QStringLiteral("*");
  if (!hook.matchAll) {
    hook.compiledGlob = QRegularExpression(
        QRegularExpression::wildcardToRegularExpression(hook.pattern));
  }
  hook.group = desc->group_utf8 ? QString::fromUtf8(desc->group_utf8).trimmed() : QString();
  hook.once = desc->once;
  hook.callback = desc->callback;
  hook.pluginCtx = desc->plugin_ctx;

  std::lock_guard<std::mutex> lock(m_mutex);
  hook.hookId = m_nextHookId++;
  if (outHookId != nullptr) *outHookId = hook.hookId;

  auto& bucket = m_hooks[static_cast<size_t>(hook.eventKind)];
  const auto insertPos = std::upper_bound(
      bucket.begin(), bucket.end(), hook,
      [](const AutocmdHook& a, const AutocmdHook& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.hookId < b.hookId;
      });
  bucket.insert(insertPos, std::move(hook));
  return GRIDLOCK_OK;
}

GridLockStatus AutocmdDispatcher::unsubscribeHook(uint32_t ownerPluginId, uint64_t hookId) {
  if (hookId == 0u) return GRIDLOCK_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& bucket : m_hooks) {
    const size_t removed = std::erase_if(bucket, [&](const AutocmdHook& h) {
      return h.hookId == hookId && (ownerPluginId == 0u || h.ownerPluginId == ownerPluginId);
    });
    if (removed > 0u) return GRIDLOCK_OK;
  }
  return GRIDLOCK_ERR_NOT_FOUND;
}

GridLockStatus AutocmdDispatcher::clearGroup(uint32_t ownerPluginId, const QString& group) {
  if (group.trimmed().isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& bucket : m_hooks) {
    std::erase_if(bucket, [&](const AutocmdHook& h) {
      return h.group == group.trimmed() &&
             (ownerPluginId == 0u || h.ownerPluginId == ownerPluginId);
    });
  }
  return GRIDLOCK_OK;
}

bool AutocmdDispatcher::executeHooksOnGuiThread(int32_t eventKind,
                                                uint64_t bufferId,
                                                const QString& fileOrUri,
                                                uint32_t line,
                                                uint32_t col,
                                                int32_t oldMode,
                                                int32_t newMode,
                                                int32_t exitCode,
                                                const QString& themeId,
                                                ThemePolarity themePolarity,
                                                HookVetoPolicy vetoPolicy,
                                                int32_t rankId,
                                                int32_t rankCount,
                                                const QString& reason,
                                                uint64_t paneId) {
  if (eventKind < 0 || eventKind >= GRIDLOCK_AUTOCMD_EVENT_COUNT) return false;

  std::vector<AutocmdHook> snapshot;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto& bucket = m_hooks[static_cast<size_t>(eventKind)];
    if (bucket.empty()) return false;
    snapshot = bucket;
  }

  const QByteArray fileUtf8 = fileOrUri.toUtf8();
  const QByteArray themeUtf8 = themeId.toUtf8();
  const QByteArray reasonUtf8 = reason.toUtf8();
  bool vetoed = false;
  std::vector<uint64_t> firedOnceIds;

  for (const AutocmdHook& hook : snapshot) {
    if (!matchesHookPattern(hook, fileOrUri)) continue;
    if (hook.once) firedOnceIds.push_back(hook.hookId);

    gridlock_autocmd_event_t ev = {};
    ev.struct_size = static_cast<uint32_t>(sizeof(gridlock_autocmd_event_t));
    ev.event_kind = eventKind;
    ev.buffer_id = bufferId;
    ev.file_or_uri_utf8 = fileUtf8.isEmpty() ? nullptr : fileUtf8.constData();
    ev.line = line;
    ev.col = col;
    ev.old_mode = oldMode;
    ev.new_mode = newMode;
    ev.exit_code = exitCode;
    ev.theme_id_utf8 = themeUtf8.isEmpty() ? nullptr : themeUtf8.constData();
    ev.is_dark_theme = (themePolarity == ThemePolarity::Dark);
    ev.rank_id = rankId;
    ev.rank_count = rankCount;
    ev.reason_utf8 = reasonUtf8.isEmpty() ? nullptr : reasonUtf8.constData();
    ev.veto = (vetoPolicy == HookVetoPolicy::AllowVeto) ? &vetoed : nullptr;
    ev.pane_id = paneId;

    try {
      (void)hook.callback(hook.pluginCtx, &ev);
    } catch (...) {
    }
  }

  if (!firedOnceIds.empty()) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto& bucket = m_hooks[static_cast<size_t>(eventKind)];
    std::erase_if(bucket, [&](const AutocmdHook& h) {
      return std::find(firedOnceIds.begin(), firedOnceIds.end(), h.hookId) != firedOnceIds.end();
    });
  }
  return vetoed;
}

bool AutocmdDispatcher::dispatchBufferEvent(int32_t eventKind,
                                            uint64_t bufferId,
                                            const QString& fileOrUri,
                                            uint32_t lineOneBased,
                                            uint32_t colZeroBased,
                                            bool allowVeto) {
  const HookVetoPolicy vetoPolicy = allowVeto ? HookVetoPolicy::AllowVeto : HookVetoPolicy::NonVetoable;
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    if (allowVeto) {
      bool vetoed = false;
      QMetaObject::invokeMethod(
          this,
          [&]() {
            vetoed = executeHooksOnGuiThread(eventKind, bufferId, fileOrUri, lineOneBased,
                                             colZeroBased, 0, 0, 0, QString(), ThemePolarity::Light,
                                             HookVetoPolicy::AllowVeto);
          },
          Qt::BlockingQueuedConnection);
      return vetoed;
    }
    QPointer<AutocmdDispatcher> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, eventKind, bufferId, fileOrUri, lineOneBased, colZeroBased]() {
          if (self) {
            (void)self->executeHooksOnGuiThread(eventKind, bufferId, fileOrUri, lineOneBased,
                                                colZeroBased, 0, 0, 0, QString(), ThemePolarity::Light,
                                                HookVetoPolicy::NonVetoable);
          }
        },
        Qt::QueuedConnection);
    return false;
  }
  return executeHooksOnGuiThread(eventKind, bufferId, fileOrUri, lineOneBased, colZeroBased,
                                 0, 0, 0, QString(), ThemePolarity::Light, vetoPolicy);
}

void AutocmdDispatcher::dispatchModeChanged(uint64_t bufferId,
                                            const QString& fileOrUri,
                                            int32_t oldMode,
                                            int32_t newMode) {
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    QPointer<AutocmdDispatcher> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, bufferId, fileOrUri, oldMode, newMode]() {
          if (self) {
            (void)self->executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_MODE_CHANGED, bufferId, fileOrUri,
                                                1u, 0u, oldMode, newMode, 0, QString(),
                                                ThemePolarity::Light, HookVetoPolicy::NonVetoable);
          }
        },
        Qt::QueuedConnection);
    return;
  }
  (void)executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_MODE_CHANGED, bufferId, fileOrUri,
                                1u, 0u, oldMode, newMode, 0, QString(),
                                ThemePolarity::Light, HookVetoPolicy::NonVetoable);
}

void AutocmdDispatcher::dispatchBuildFinished(const QString& workspaceOrTarget, int32_t exitCode) {
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    QPointer<AutocmdDispatcher> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, workspaceOrTarget, exitCode]() {
          if (self) {
            (void)self->executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_BUILD_FINISHED, 0u,
                                                workspaceOrTarget, 1u, 0u, 0, 0, exitCode,
                                                QString(), ThemePolarity::Light, HookVetoPolicy::NonVetoable);
          }
        },
        Qt::QueuedConnection);
    return;
  }
  (void)executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_BUILD_FINISHED, 0u, workspaceOrTarget,
                                1u, 0u, 0, 0, exitCode, QString(),
                                ThemePolarity::Light, HookVetoPolicy::NonVetoable);
}

void AutocmdDispatcher::dispatchThemeChanged(const QString& themeId, bool isDark) {
  const ThemePolarity polarity = isDark ? ThemePolarity::Dark : ThemePolarity::Light;
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    QPointer<AutocmdDispatcher> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, themeId, polarity]() {
          if (self) {
            (void)self->executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_THEME_CHANGED, 0u, QString(),
                                                1u, 0u, 0, 0, 0, themeId, polarity,
                                                HookVetoPolicy::NonVetoable);
          }
        },
        Qt::QueuedConnection);
    return;
  }
  (void)executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_THEME_CHANGED, 0u, QString(),
                                1u, 0u, 0, 0, 0, themeId, polarity, HookVetoPolicy::NonVetoable);
}

bool AutocmdDispatcher::dispatchDebugLaunchPre(const QString& targetPath, int32_t rankCount) {
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    bool vetoed = false;
    QMetaObject::invokeMethod(
        this,
        [&]() {
          vetoed = executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE, 0u, targetPath,
                                           1u, 0u, 0, 0, 0, QString(), ThemePolarity::Light,
                                           HookVetoPolicy::AllowVeto, -1, rankCount);
        },
        Qt::BlockingQueuedConnection);
    return vetoed;
  }
  return executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE, 0u, targetPath,
                                 1u, 0u, 0, 0, 0, QString(), ThemePolarity::Light,
                                 HookVetoPolicy::AllowVeto, -1, rankCount);
}

void AutocmdDispatcher::dispatchDebugSessionStart(const QString& targetPath, int32_t rankCount) {
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    QPointer<AutocmdDispatcher> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, targetPath, rankCount]() {
          if (self) {
            (void)self->executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_DEBUG_SESSION_START, 0u, targetPath,
                                                1u, 0u, 0, 0, 0, QString(), ThemePolarity::Light,
                                                HookVetoPolicy::NonVetoable, -1, rankCount);
          }
        },
        Qt::QueuedConnection);
    return;
  }
  (void)executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_DEBUG_SESSION_START, 0u, targetPath,
                                1u, 0u, 0, 0, 0, QString(), ThemePolarity::Light,
                                HookVetoPolicy::NonVetoable, -1, rankCount);
}

void AutocmdDispatcher::dispatchRankStopped(int32_t rankId,
                                            const QString& file,
                                            uint32_t lineOneBased,
                                            const QString& reason) {
  auto fireOnGui = [this, rankId, file, lineOneBased, reason]() {
    (void)executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_RANK_STOPPED, 0u, file, lineOneBased, 0u,
                                  0, 0, 0, QString(), ThemePolarity::Light,
                                  HookVetoPolicy::NonVetoable, rankId, 0, reason);
    if (reason.contains(QStringLiteral("breakpoint"), Qt::CaseInsensitive)) {
      (void)executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_BREAKPOINT_HIT, 0u, file, lineOneBased, 0u,
                                    0, 0, 0, QString(), ThemePolarity::Light,
                                    HookVetoPolicy::NonVetoable, rankId, 0, reason);
    }
  };
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    QPointer<AutocmdDispatcher> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, rankId, file, lineOneBased, reason]() {
          if (self) self->dispatchRankStopped(rankId, file, lineOneBased, reason);
        },
        Qt::QueuedConnection);
    return;
  }
  fireOnGui();
}

void AutocmdDispatcher::dispatchFinalizeDetected(int32_t rankId,
                                                 const QString& file,
                                                 uint32_t lineOneBased,
                                                 const QString& primitive) {
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    QPointer<AutocmdDispatcher> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, rankId, file, lineOneBased, primitive]() {
          if (self) self->dispatchFinalizeDetected(rankId, file, lineOneBased, primitive);
        },
        Qt::QueuedConnection);
    return;
  }
  (void)executeHooksOnGuiThread(GRIDLOCK_AUTOCMD_FINALIZE_DETECTED, 0u, file, lineOneBased, 0u,
                                0, 0, 0, QString(), ThemePolarity::Light,
                                HookVetoPolicy::NonVetoable, rankId, 0, primitive);
}

GridLockStatus GRIDLOCK_CALL AutocmdDispatcher::cbSubscribe(
    void* hostCtx, const gridlock_autocmd_desc_t* desc, uint64_t* outHookId) noexcept {
  try {
    auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
    if (ctx == nullptr || ctx->bridge == nullptr || ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return ctx->bridge->autocmdDispatcher()->subscribeHook(
        ctx->numericPluginId, ctx->pluginId, desc, outHookId);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL AutocmdDispatcher::cbUnsubscribe(void* hostCtx, uint64_t hookId) noexcept {
  try {
    auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
    if (ctx == nullptr || ctx->bridge == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    return ctx->bridge->autocmdDispatcher()->unsubscribeHook(ctx->numericPluginId, hookId);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL AutocmdDispatcher::cbClearGroup(void* hostCtx, const char* groupUtf8) noexcept {
  try {
    auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
    if (ctx == nullptr || ctx->bridge == nullptr || groupUtf8 == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    return ctx->bridge->autocmdDispatcher()->clearGroup(ctx->numericPluginId, QString::fromUtf8(groupUtf8));
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

void AutocmdDispatcher::dispatchPaneFocusChanged(uint64_t paneId,
                                                 uint64_t bufferId,
                                                 const QString& fileOrUri) {
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != thread()) {
    QPointer<AutocmdDispatcher> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, paneId, bufferId, fileOrUri]() {
          if (self) {
            (void)self->executeHooksOnGuiThread(GRIDLOCK_EVENT_PANE_FOCUS_CHANGED, bufferId,
                                                fileOrUri, 0u, 0u, 0, 0, 0, QString(),
                                                ThemePolarity::Light, HookVetoPolicy::NonVetoable,
                                                -1, 0, QString(), paneId);
          }
        },
        Qt::QueuedConnection);
    return;
  }
  (void)executeHooksOnGuiThread(GRIDLOCK_EVENT_PANE_FOCUS_CHANGED, bufferId, fileOrUri, 0u, 0u, 0,
                                0, 0, QString(), ThemePolarity::Light, HookVetoPolicy::NonVetoable,
                                -1, 0, QString(), paneId);
}

}  // namespace gridlock::core::plugins
