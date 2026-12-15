/**
 * @file PluginManager.cpp
 * @brief Shared-library discovery, SHA-256 workspace trust gating, ABI v2.0 enforcement, and lifecycle dispatch.
 */

#include "PluginManager.hpp"

#include "PluginManifestParser.hpp"
#include "../../utils/ErrorLog.hpp"

#ifdef __linux__
#include <elf.h>
#ifndef STB_GNU_UNIQUE
#define STB_GNU_UNIQUE 10
#endif
#endif

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <exception>
#include <utility>

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QProcess>
#include <QSettings>

#include "../../hpc/gdb/GdbRankCoordinator.hpp"
#include "../../managers/ConfigManager.hpp"

namespace gridlock::core::plugins {

namespace {

LoadedPluginInfo* findInfoById(QVector<LoadedPluginInfo>& list, const QString& id) {
  if (id.isEmpty()) return nullptr;
  for (auto& info : list) if (info.id == id) return &info;
  return nullptr;
}

template <typename Fn>
void invokePluginHook(const char* hookName, const QString& pluginId, Fn&& fn) noexcept {
  try {
    fn();
  } catch (const std::exception& e) {
    qWarning() << "[Plugins] Exception in" << hookName << "for" << pluginId << ":" << e.what();
  } catch (...) {
    qWarning() << "[Plugins] Unknown exception in" << hookName << "for" << pluginId;
  }
}

}  // namespace

void PluginManager::shutdownAndUnloadHandle(ActivePluginHandle& handle) {
  if (handle.bindingCtx) handle.bindingCtx->shuttingDown.store(true, std::memory_order_release);
  const gridlock_host_api_t* api = handle.hostApi ? handle.hostApi.get() : m_bridge.hostApi();
  if (m_sessionActive && handle.descriptor.on_session_end != nullptr) {
    ScopedCallbackDepth guard(this);
    mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(m_bridge.mcpBridge(), handle.numericId, handle.id);
    invokePluginHook("on_session_end", handle.id, [&]() { (void)handle.descriptor.on_session_end(handle.descriptor.plugin_ctx, api); });
  }
  if (handle.descriptor.shutdown != nullptr) {
    ScopedCallbackDepth guard(this);
    mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(m_bridge.mcpBridge(), handle.numericId, handle.id);
    invokePluginHook("shutdown", handle.id, [&]() { handle.descriptor.shutdown(handle.descriptor.plugin_ctx, api); });
  }
  if (const size_t reclaimed = m_bridge.reclaimPluginAllocations(handle.bindingCtx.get()); reclaimed > 0u) {
    const QString msg = QStringLiteral("Reclaimed %1 leaked host allocation(s) on unload of plugin '%2'")
                            .arg(reclaimed).arg(handle.id);
    qWarning() << "[Plugins]" << msg;
    emit m_bridge.pluginLogReceived(handle.id, GRIDLOCK_LOG_WARN, msg);
  }
  m_bridge.notifyPluginUnloading(handle.numericId, handle.id);
  if (handle.library) { handle.library->unload(); handle.library.reset(); }
}

bool PluginManager::setPluginEnabled(const QString& pluginId, bool enabled) {
  const QString trimmed = pluginId.trimmed();
  LoadedPluginInfo* info = findInfoById(m_pluginInfos, trimmed);
  if (info == nullptr) return false;
  ConfigManager::instance().setPluginDisabled(trimmed, !enabled);
  if (!enabled) {
    if (m_callbackDepth > 0) { info->enabled = false; m_pendingDiscoverAndLoad = true; emit pluginsChanged(); return true; }
    for (auto it = m_activePlugins.begin(); it != m_activePlugins.end(); ++it) {
      if (it->id == trimmed) {
        ActivePluginHandle retiring = std::move(*it);
        m_activePlugins.erase(it);
        ScopedCallbackDepth guard(this);
        shutdownAndUnloadHandle(retiring);
        break;
      }
    }
    if (auto* refreshed = findInfoById(m_pluginInfos, trimmed); refreshed != nullptr) refreshed->enabled = false;
    emit pluginsChanged();
    return true;
  }
  if (info->scope == PluginScope::Workspace && !info->trusted) return false;
  if (findActiveHandle(trimmed) != nullptr) { info->enabled = true; return true; }
  const bool ok = loadPluginInternal(info->libraryPath, info->scope);
  emit pluginsChanged();
  return ok;
}

bool PluginManager::isPluginGloballyEnabled(const QString& pluginId) const { return ConfigManager::instance().isPluginGloballyEnabled(pluginId); }
bool PluginManager::isPluginWorkspaceEnabled(const QString& pluginId) const { return ConfigManager::instance().isPluginWorkspaceEnabled(pluginId); }

bool PluginManager::setPluginGloballyEnabled(const QString& pluginId, bool enabled) {
  const QString trimmed = pluginId.trimmed();
  if (trimmed.isEmpty()) return false;
  ConfigManager::instance().setPluginGloballyEnabled(trimmed, enabled);
  if (LoadedPluginInfo* info = findInfoById(m_pluginInfos, trimmed)) info->requiresRestart = true;
  emit pluginsChanged(); return true;
}

bool PluginManager::setPluginWorkspaceEnabled(const QString& pluginId, bool enabled) {
  const QString trimmed = pluginId.trimmed();
  if (trimmed.isEmpty()) return false;
  ConfigManager::instance().setPluginWorkspaceEnabled(trimmed, enabled);
  if (LoadedPluginInfo* info = findInfoById(m_pluginInfos, trimmed)) info->requiresRestart = true;
  emit pluginsChanged(); return true;
}

bool PluginManager::effectivePluginEnabled(const QString& pluginId) const {
  const QString trimmed = pluginId.trimmed();
  if (!ConfigManager::instance().effectivePluginEnabled(trimmed)) return false;
  for (const auto& i : m_pluginInfos) if (i.id == trimmed && i.scope == PluginScope::Workspace && !i.trusted) return false;
  return true;
}

bool PluginManager::trustWorkspacePlugin(const QString& pluginId) {
  const QString trimmed = pluginId.trimmed();
  LoadedPluginInfo* info = findInfoById(m_pluginInfos, trimmed);
  if (info == nullptr || info->libraryPath.isEmpty()) return false;
  if (info->sha256Hex.isEmpty()) info->sha256Hex = computeFileSha256Hex(info->libraryPath);
  if (info->sha256Hex.isEmpty()) return false;
  ConfigManager::instance().trustWorkspacePlugin(info->libraryPath, info->sha256Hex);
  info->trusted = true; info->errorMessage.clear();
  if (ConfigManager::instance().effectivePluginEnabled(trimmed) && findActiveHandle(trimmed) == nullptr) {
    (void)loadPluginInternal(info->libraryPath, PluginScope::Workspace);
  }
  emit pluginsChanged(); return true;
}

bool PluginManager::revokeWorkspacePluginTrust(const QString& pluginId) {
  const QString trimmed = pluginId.trimmed();
  LoadedPluginInfo* info = findInfoById(m_pluginInfos, trimmed);
  if (info == nullptr || info->libraryPath.isEmpty()) return false;
  ConfigManager::instance().revokeWorkspacePluginTrust(info->libraryPath);
  info->trusted = false;
  if (findActiveHandle(trimmed) != nullptr) info->requiresRestart = true;
  emit pluginsChanged(); return true;
}

void PluginManager::unloadAll() {
  if (!m_inDestructor && m_callbackDepth > 0) { m_pendingUnloadAll = true; return; }
  m_pendingStops.clear();
  auto retiring = std::move(m_activePlugins);
  m_activePlugins.clear(); m_pluginInfos.clear(); m_loadDiagnostics.clear();
  if (!retiring.empty()) {
    glLogInfo("plugins", QStringLiteral("Unloading active plugins"),
              QStringLiteral("count=%1").arg(static_cast<int>(retiring.size())));
  }
  ScopedCallbackDepth guard(this);
  for (auto it = retiring.rbegin(); it != retiring.rend(); ++it) shutdownAndUnloadHandle(*it);
  m_sessionActive = false;
}

void PluginManager::notifySessionStarted(int32_t rankCount) {
  m_sessionActive = true;
  ScopedCallbackDepth guard(this);
  for (size_t i = 0; i < m_activePlugins.size() && !m_pendingUnloadAll && !m_pendingDiscoverAndLoad; ++i) {
    auto& h = m_activePlugins[i];
    if (h.descriptor.on_session_start != nullptr) {
      mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(m_bridge.mcpBridge(), h.numericId, h.id);
      invokePluginHook("on_session_start", h.id, [&]() { (void)h.descriptor.on_session_start(h.descriptor.plugin_ctx, h.hostApi.get(), rankCount); });
    }
  }
}

void PluginManager::notifyRankStopped(const GridLockStopInfo& stopInfo) {
  PendingStopEvent ev;
  ev.reservedFlags = stopInfo.reserved_flags;
  ev.rank = stopInfo.rank;
  ev.threadId = stopInfo.thread_id;
  ev.line = stopInfo.line;
  ev.frameLevel = stopInfo.frame_level;
  ev.pcAddress = stopInfo.pc_address;
  if (stopInfo.reason_utf8 != nullptr) { ev.reasonUtf8 = QByteArray(stopInfo.reason_utf8); ev.hasReason = true; }
  if (stopInfo.file_utf8 != nullptr) { ev.fileUtf8 = QByteArray(stopInfo.file_utf8); ev.hasFile = true; }
  if (stopInfo.function_utf8 != nullptr) { ev.functionUtf8 = QByteArray(stopInfo.function_utf8); ev.hasFunction = true; }
  m_pendingStops.enqueue(std::move(ev));
  if (m_dispatchingStop) return;

  m_dispatchingStop = true;
  ScopedCallbackDepth guard(this);
  while (!m_pendingStops.isEmpty() && !m_pendingUnloadAll && !m_pendingDiscoverAndLoad) {
    const PendingStopEvent cur = m_pendingStops.dequeue();
    GridLockStopInfo info = {static_cast<uint32_t>(sizeof(GridLockStopInfo)), GRIDLOCK_PLUGIN_ABI_MAJOR,
                          GRIDLOCK_PLUGIN_ABI_MINOR, cur.reservedFlags, cur.rank, cur.threadId,
                          cur.line, cur.frameLevel, cur.pcAddress,
                          cur.hasReason ? cur.reasonUtf8.constData() : nullptr,
                          cur.hasFile ? cur.fileUtf8.constData() : nullptr,
                          cur.hasFunction ? cur.functionUtf8.constData() : nullptr};
    for (size_t i = 0; i < m_activePlugins.size() && !m_pendingUnloadAll && !m_pendingDiscoverAndLoad; ++i) {
      auto& h = m_activePlugins[i];
      if (h.descriptor.on_rank_stopped != nullptr) {
        mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(m_bridge.mcpBridge(), h.numericId, h.id);
        invokePluginHook("on_rank_stopped", h.id, [&]() { (void)h.descriptor.on_rank_stopped(h.descriptor.plugin_ctx, h.hostApi.get(), &info); });
      }
    }
    m_bridge.autocmdDispatcher()->dispatchRankStopped(
        cur.rank,
        cur.hasFile ? QString::fromUtf8(cur.fileUtf8) : QString(),
        static_cast<uint32_t>((std::max)(1, cur.line)),
        cur.hasReason ? QString::fromUtf8(cur.reasonUtf8) : QStringLiteral("stopped"));
  }
  m_dispatchingStop = false;
}

void PluginManager::notifyRankStopped(int32_t rank, const QString& file, int32_t line,
                                      const QString& function, uint64_t pcAddress, const QString& reason) {
  const QByteArray reasonUtf8 = reason.toUtf8(), fileUtf8 = file.toUtf8(), funcUtf8 = function.toUtf8();
  GridLockStopInfo info = {};
  info.struct_size = static_cast<uint32_t>(sizeof(GridLockStopInfo));
  info.abi_major = GRIDLOCK_PLUGIN_ABI_MAJOR; info.abi_minor = GRIDLOCK_PLUGIN_ABI_MINOR;
  info.rank = rank; info.thread_id = rank + 1; info.line = line; info.pc_address = pcAddress;
  info.reason_utf8 = reasonUtf8.constData();
  info.file_utf8 = fileUtf8.isEmpty() ? nullptr : fileUtf8.constData();
  info.function_utf8 = funcUtf8.isEmpty() ? nullptr : funcUtf8.constData();
  notifyRankStopped(info);
}

void PluginManager::notifySessionEnded() {
  m_sessionActive = false;
  m_pendingStops.clear();
  ScopedCallbackDepth guard(this);
  for (size_t i = 0; i < m_activePlugins.size() && !m_pendingUnloadAll && !m_pendingDiscoverAndLoad; ++i) {
    auto& h = m_activePlugins[i];
    if (h.descriptor.on_session_end != nullptr) {
      mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(m_bridge.mcpBridge(), h.numericId, h.id);
      invokePluginHook("on_session_end", h.id, [&]() { (void)h.descriptor.on_session_end(h.descriptor.plugin_ctx, h.hostApi.get()); });
    }
  }
}

void PluginManager::notifyThemeChanged(const GridLockThemeInfo& theme) {
  m_bridge.autocmdDispatcher()->dispatchThemeChanged(
      QString::fromUtf8(theme.theme_id_utf8), theme.is_dark != 0);
  ScopedCallbackDepth guard(this);
  for (size_t i = 0; i < m_activePlugins.size() && !m_pendingUnloadAll && !m_pendingDiscoverAndLoad; ++i) {
    auto& h = m_activePlugins[i];
    if (h.descriptor.on_theme_changed != nullptr) {
      mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(m_bridge.mcpBridge(), h.numericId, h.id);
      invokePluginHook("on_theme_changed", h.id, [&]() { h.descriptor.on_theme_changed(h.descriptor.plugin_ctx, &theme); });
    }
  }
}

}  // namespace gridlock::core::plugins
