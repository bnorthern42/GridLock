/**
 * @file CoreApiSubSystem.cpp
 * @brief Backing implementation of `gridlock_core_api_t` callbacks and per-plugin resource reclamation.
 */

#include "CoreApiSubSystem.hpp"

#include "../../managers/ConfigManager.hpp"
#include "../../utils/WorkspaceSecurityGuard.hpp"

#include <cstdlib>
#include <cstring>
#include <limits>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>

namespace gridlock::core::plugins {

CoreApiSubSystem::CoreApiSubSystem(QObject* parent) : QObject(parent) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_core_api_t));
  m_vtable.alloc_bytes = &CoreApiSubSystem::cbAllocBytes;
  m_vtable.free_bytes = &CoreApiSubSystem::cbFreeBytes;
  m_vtable.log_message = &CoreApiSubSystem::cbLogMessage;
  m_vtable.get_config_dir = &CoreApiSubSystem::cbGetConfigDir;
  m_vtable.get_data_dir = &CoreApiSubSystem::cbGetDataDir;
  m_vtable.get_workspace_root = &CoreApiSubSystem::cbGetWorkspaceRoot;
  m_vtable.is_workspace_trusted = &CoreApiSubSystem::cbIsWorkspaceTrusted;
  m_vtable.defer_fn = &CoreApiSubSystem::cbDeferFn;
}

CoreApiSubSystem::~CoreApiSubSystem() {
  clearAll();
}

GridLockStatus CoreApiSubSystem::writeUtf8Output(const QByteArray& utf8,
                                                 char* outBuf,
                                                 size_t cap,
                                                 size_t* outLen) noexcept {
  const size_t payloadLen = static_cast<size_t>(utf8.size());
  if (outLen != nullptr) *outLen = payloadLen;
  if (outBuf == nullptr || cap <= payloadLen) {
    if (outBuf != nullptr && cap > 0u) outBuf[0] = '\0';
    return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
  }
  if (payloadLen > 0u) std::memcpy(outBuf, utf8.constData(), payloadLen);
  outBuf[payloadLen] = '\0';
  return GRIDLOCK_OK;
}

void CoreApiSubSystem::onPluginUnloading(uint32_t numericPluginId, const QString& /*pluginId*/) {
  {
    std::lock_guard<std::mutex> tlock(m_timerMutex);
    for (auto it = m_activeTimersByToken.begin(); it != m_activeTimersByToken.end();) {
      if (it->second == numericPluginId) it = m_activeTimersByToken.erase(it);
      else ++it;
    }
  }
  std::unordered_set<const PluginBindingContext*> ctxSet;
  {
    std::lock_guard<std::mutex> lock(m_allocMutex);
    auto it = m_contextsByPluginId.find(numericPluginId);
    if (it != m_contextsByPluginId.end()) {
      ctxSet = std::move(it->second);
      m_contextsByPluginId.erase(it);
    }
  }
  for (const PluginBindingContext* ctx : ctxSet) {
    (void)reclaimContextAllocations(ctx);
  }
}

void CoreApiSubSystem::clearAll() {
  {
    std::lock_guard<std::mutex> tlock(m_timerMutex);
    m_activeTimersByToken.clear();
  }
  decltype(m_ownedAllocs) leftover;
  {
    std::lock_guard<std::mutex> lock(m_allocMutex);
    leftover.swap(m_ownedAllocs);
    m_contextsByPluginId.clear();
  }
  int32_t freed = 0;
  for (const auto& [ctxPtr, ptrs] : leftover) {
    (void)ctxPtr;
    for (void* p : ptrs) {
      std::free(p);
      ++freed;
    }
  }
  if (freed > 0) m_liveAllocations.fetch_sub(freed, std::memory_order_relaxed);
}

size_t CoreApiSubSystem::reclaimContextAllocations(const PluginBindingContext* ctx) noexcept {
  if (ctx == nullptr) return 0u;
  try {
    std::unordered_set<void*> leaked;
    {
      std::lock_guard<std::mutex> lock(m_allocMutex);
      auto it = m_ownedAllocs.find(ctx);
      if (it != m_ownedAllocs.end()) {
        leaked.swap(it->second);
        m_ownedAllocs.erase(it);
      }
      if (auto pit = m_contextsByPluginId.find(ctx->numericPluginId); pit != m_contextsByPluginId.end()) {
        pit->second.erase(ctx);
      }
    }
    for (void* ptr : leaked) std::free(ptr);
    if (!leaked.empty()) {
      m_liveAllocations.fetch_sub(static_cast<int32_t>(leaked.size()), std::memory_order_relaxed);
    }
    return leaked.size();
  } catch (...) {
    return 0u;
  }
}

namespace {
CoreApiSubSystem* coreFromHostCtx(void* hostCtx, PluginBindingContext** outCtx = nullptr);
}  // namespace

}  // namespace gridlock::core::plugins

#include "../PluginHostBridge.hpp"

namespace gridlock::core::plugins {
namespace {
CoreApiSubSystem* coreFromHostCtx(void* hostCtx, PluginBindingContext** outCtx) {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (outCtx != nullptr) *outCtx = ctx;
  if (ctx == nullptr || ctx->bridge == nullptr) return nullptr;
  return ctx->bridge->coreSubSystem();
}
}  // namespace

void* GRIDLOCK_CALL CoreApiSubSystem::cbAllocBytes(void* hostCtx, size_t numBytes) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    CoreApiSubSystem* self = coreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || numBytes == 0u || numBytes > (256u * 1024u * 1024u)) return nullptr;
    void* mem = std::malloc(numBytes);
    if (mem != nullptr) {
      {
        std::lock_guard<std::mutex> lock(self->m_allocMutex);
        self->m_ownedAllocs[ctx].insert(mem);
        if (ctx->numericPluginId != 0u) self->m_contextsByPluginId[ctx->numericPluginId].insert(ctx);
      }
      self->m_liveAllocations.fetch_add(1, std::memory_order_relaxed);
    }
    return mem;
  } catch (...) {
    return nullptr;
  }
}

void GRIDLOCK_CALL CoreApiSubSystem::cbFreeBytes(void* hostCtx, void* ptr) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    CoreApiSubSystem* self = coreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || ptr == nullptr) return;
    bool owned = false;
    {
      std::lock_guard<std::mutex> lock(self->m_allocMutex);
      auto it = self->m_ownedAllocs.find(ctx);
      if (it != self->m_ownedAllocs.end() && it->second.erase(ptr) > 0u) {
        owned = true;
        if (it->second.empty()) self->m_ownedAllocs.erase(it);
      }
    }
    if (owned) {
      self->m_liveAllocations.fetch_sub(1, std::memory_order_relaxed);
      std::free(ptr);
    }
  } catch (...) {
  }
}

GridLockStatus GRIDLOCK_CALL CoreApiSubSystem::cbLogMessage(
    void* hostCtx, GridLockLogLevel level, const char* utf8Msg) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    CoreApiSubSystem* self = coreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || utf8Msg == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    const int clampedLevel = (level < GRIDLOCK_LOG_TRACE || level > GRIDLOCK_LOG_ERROR)
                                 ? static_cast<int>(GRIDLOCK_LOG_INFO)
                                 : static_cast<int>(level);
    const QString safeMsg =
        gridlock::core::utils::WorkspaceSecurityGuard::sanitizeProcessOutput(QString::fromUtf8(utf8Msg));
    emit self->logMessageReceived(ctx->pluginId, clampedLevel, safeMsg);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL CoreApiSubSystem::cbGetConfigDir(
    void* hostCtx, char* outUtf8, size_t cap, size_t* outLen) noexcept {
  try {
    if (coreFromHostCtx(hostCtx) == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    return writeUtf8Output(ConfigManager::configDirectory().toUtf8(), outUtf8, cap, outLen);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL CoreApiSubSystem::cbGetDataDir(
    void* hostCtx, char* outUtf8, size_t cap, size_t* outLen) noexcept {
  try {
    if (coreFromHostCtx(hostCtx) == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    const QString dataDir = ConfigManager::hasConfigDirectoryOverride()
                                ? QDir::cleanPath(ConfigManager::configDirectory() + QStringLiteral("/data"))
                                : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return writeUtf8Output(dataDir.toUtf8(), outUtf8, cap, outLen);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL CoreApiSubSystem::cbGetWorkspaceRoot(
    void* hostCtx, char* outUtf8, size_t cap, size_t* outLen) noexcept {
  try {
    if (coreFromHostCtx(hostCtx) == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    return writeUtf8Output(ConfigManager::instance().workspacePath().toUtf8(), outUtf8, cap, outLen);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL CoreApiSubSystem::cbIsWorkspaceTrusted(
    void* hostCtx, bool* outTrusted) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    if (coreFromHostCtx(hostCtx, &ctx) == nullptr || outTrusted == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    *outTrusted = false;
    if (!ctx->workspaceTrusted) return GRIDLOCK_OK;
    const QString wsRoot = ConfigManager::instance().workspacePath().trimmed();
    if (wsRoot.isEmpty()) return GRIDLOCK_OK;

    QStringList entryScripts;
    const QFileInfo initFi(QDir(wsRoot).filePath(QStringLiteral(".gridlock/init.lua")));
    if (initFi.exists() && initFi.isFile()) {
      entryScripts.append(initFi.canonicalFilePath().isEmpty() ? initFi.absoluteFilePath() : initFi.canonicalFilePath());
    }
    const QDir pluginsDir(QDir(wsRoot).filePath(QStringLiteral(".gridlock/plugins")));
    if (pluginsDir.exists()) {
      for (const QFileInfo& sub : pluginsDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QFileInfo subInit(QDir(sub.absoluteFilePath()).filePath(QStringLiteral("init.lua")));
        if (subInit.exists() && subInit.isFile()) {
          entryScripts.append(subInit.canonicalFilePath().isEmpty() ? subInit.absoluteFilePath()
                                                                    : subInit.canonicalFilePath());
        }
      }
    }
    if (entryScripts.isEmpty()) return GRIDLOCK_OK;

    for (const QString& scriptPath : entryScripts) {
      QFile f(scriptPath);
      QString sha256Hex;
      if (f.open(QIODevice::ReadOnly)) {
        QCryptographicHash h(QCryptographicHash::Sha256);
        if (h.addData(&f)) sha256Hex = QString::fromLatin1(h.result().toHex()).toLower();
      }
      if (sha256Hex.isEmpty() || !ConfigManager::instance().isWorkspacePluginTrusted(scriptPath, sha256Hex)) {
        *outTrusted = false;
        return GRIDLOCK_OK;
      }
    }
    *outTrusted = true;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL CoreApiSubSystem::cbDeferFn(
    void* hostCtx, uint32_t delayMs, gridlock_deferred_fn_t fn, void* userData) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    CoreApiSubSystem* self = coreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || fn == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    if (delayMs > static_cast<uint32_t>((std::numeric_limits<int>::max)())) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    if (ctx->shuttingDown.load(std::memory_order_acquire)) return GRIDLOCK_ERR_CANCELLED;

    uint64_t token = 0u;
    const uint32_t ownerId = ctx->numericPluginId;
    {
      std::lock_guard<std::mutex> tlock(self->m_timerMutex);
      token = self->m_nextTimerToken++;
      self->m_activeTimersByToken[token] = ownerId;
    }

    QPointer<CoreApiSubSystem> selfGuard(self);
    QMetaObject::invokeMethod(
        self,
        [selfGuard, token, delayMs, fn, userData]() {
          if (!selfGuard) return;
          auto fire = [selfGuard, token, fn, userData]() {
            if (!selfGuard) return;
            bool stillValid = false;
            {
              std::lock_guard<std::mutex> tlock(selfGuard->m_timerMutex);
              auto it = selfGuard->m_activeTimersByToken.find(token);
              if (it != selfGuard->m_activeTimersByToken.end()) {
                stillValid = true;
                selfGuard->m_activeTimersByToken.erase(it);
              }
            }
            if (stillValid) {
              try {
                fn(userData);
              } catch (...) {
              }
            }
          };
          if (delayMs == 0u) fire();
          else QTimer::singleShot(static_cast<int>(delayMs), selfGuard.data(), fire);
        },
        Qt::QueuedConnection);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace gridlock::core::plugins
