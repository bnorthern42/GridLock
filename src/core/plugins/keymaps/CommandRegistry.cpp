/**
 * @file CommandRegistry.cpp
 * @brief Thread-safe v2.0 plugin command registration, invocation, and unload sweeping.
 */

#include "CommandRegistry.hpp"
#include "../PluginHostBridge.hpp"

#include <QByteArray>

namespace gridlock::core::plugins {

CommandRegistry::CommandRegistry(QObject* parent) : QObject(parent) {}

void CommandRegistry::onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto before = m_commands.size();
    m_commands.removeIf([&](const RegisteredPluginCommand& c) {
      return (numericPluginId != 0u && c.ownerPluginId == numericPluginId) ||
             (!pluginId.isEmpty() && c.pluginIdStr == pluginId);
    });
    changed = (m_commands.size() != before);
  }
  if (changed) emit commandsChanged();
}

void CommandRegistry::clearAll() {
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    changed = !m_commands.isEmpty();
    m_commands.clear();
  }
  if (changed) emit commandsChanged();
}

GridLockStatus CommandRegistry::registerCommand(uint32_t ownerPluginId,
                                                const QString& pluginIdStr,
                                                const gridlock_command_desc_t* desc) {
  if (desc == nullptr || desc->callback == nullptr || desc->command_id_utf8 == nullptr ||
      desc->struct_size < sizeof(gridlock_command_desc_t)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  const QString cmdId = QString::fromUtf8(desc->command_id_utf8).trimmed();
  if (cmdId.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

  RegisteredPluginCommand entry;
  entry.ownerPluginId = ownerPluginId;
  entry.pluginIdStr = pluginIdStr;
  entry.commandId = cmdId;
  const QString rawTitle = (desc->title_utf8 && desc->title_utf8[0] != '\0')
                               ? QString::fromUtf8(desc->title_utf8).trimmed()
                               : cmdId;
  QString rawDesc = desc->description_utf8 ? QString::fromUtf8(desc->description_utf8) : QString();
  static const QString kMenuPrefix = QStringLiteral("__gl_menu__:");
  if (rawDesc.startsWith(kMenuPrefix)) {
    const qsizetype nl = rawDesc.indexOf(QLatin1Char('\n'));
    if (nl < 0) {
      entry.menuPath = rawDesc.mid(kMenuPrefix.size()).trimmed();
      rawDesc.clear();
    } else {
      entry.menuPath = rawDesc.mid(kMenuPrefix.size(), nl - kMenuPrefix.size()).trimmed();
      rawDesc = rawDesc.mid(nl + 1).trimmed();
    }
  } else {
    rawDesc = rawDesc.trimmed();
  }
  entry.isSeparator = (rawTitle == QLatin1String("__gridlock_menu_separator__") ||
                       cmdId.startsWith(QLatin1String("lua.menu_sep_")));
  entry.title = entry.isSeparator ? QString() : rawTitle;
  entry.description = rawDesc;
  entry.faIconCode = desc->fa_icon_code;
  entry.hiddenFromMenu = !entry.isSeparator && cmdId.startsWith(QStringLiteral("lua.keymap_fn_"));
  entry.callback = desc->callback;
  entry.pluginCtx = desc->plugin_ctx;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    bool updated = false;
    for (auto& existing : m_commands) {
      if (existing.commandId == cmdId) {
        existing = entry;
        updated = true;
        break;
      }
    }
    if (!updated) m_commands.append(std::move(entry));
  }
  emit commandsChanged();
  return GRIDLOCK_OK;
}

GridLockStatus CommandRegistry::unregisterCommand(uint32_t ownerPluginId, const QString& commandId) {
  const QString clean = commandId.trimmed();
  if (clean.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
  bool removed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto before = m_commands.size();
    m_commands.removeIf([&](const RegisteredPluginCommand& c) {
      return c.commandId == clean && (ownerPluginId == 0u || c.ownerPluginId == ownerPluginId);
    });
    removed = (m_commands.size() != before);
  }
  if (removed) emit commandsChanged();
  return removed ? GRIDLOCK_OK : GRIDLOCK_ERR_NOT_FOUND;
}

GridLockStatus CommandRegistry::invokeCommand(const QString& commandId, const QString& args) {
  RegisteredPluginCommand target;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    bool found = false;
    for (const auto& c : m_commands) {
      if (c.commandId == commandId) {
        target = c;
        found = true;
        break;
      }
    }
    if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  }
  if (target.isSeparator) return GRIDLOCK_OK;
  const QByteArray idUtf8 = target.commandId.toUtf8();
  const QByteArray argsUtf8 = args.toUtf8();
  auto* hostBridge = qobject_cast<PluginHostBridge*>(parent());
  mcp::McpPluginBridge::ScopedActiveOwner mcpOwner(
      hostBridge ? hostBridge->mcpBridge() : nullptr,
      target.ownerPluginId,
      target.pluginIdStr.isEmpty() ? QStringLiteral("plugin_%1").arg(target.ownerPluginId) : target.pluginIdStr);
  try {
    return target.callback(target.pluginCtx, idUtf8.constData(),
                           args.isNull() ? nullptr : argsUtf8.constData());
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

QVector<RegisteredPluginCommand> CommandRegistry::commands() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_commands;
}

bool CommandRegistry::hasCommand(const QString& commandId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto& c : m_commands) {
    if (c.commandId == commandId) return true;
  }
  return false;
}

void CommandRegistry::updatePluginIdentity(uint32_t numericPluginId,
                                           const QString& pluginIdStr,
                                           const QString& pluginDisplayName) {
  if (numericPluginId == 0u) return;
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& c : m_commands) {
      if (c.ownerPluginId != numericPluginId) continue;
      if (!pluginIdStr.isEmpty() && c.pluginIdStr != pluginIdStr) {
        c.pluginIdStr = pluginIdStr;
        changed = true;
      }
      if (!pluginDisplayName.isEmpty() && c.pluginDisplayName != pluginDisplayName) {
        c.pluginDisplayName = pluginDisplayName;
        changed = true;
      }
    }
  }
  if (changed) emit commandsChanged();
}

}  // namespace gridlock::core::plugins
