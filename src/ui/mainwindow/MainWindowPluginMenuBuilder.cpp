/**
 * @file MainWindowPluginMenuBuilder.cpp
 * @brief Builds and cleans up plugin-contributed menu items, submenus, and horizontal separator bars.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/keymaps/CommandRegistry.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"

#include <QAction>
#include <QHash>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QVector>

namespace gridlock::ui {

bool MainWindow::populatePluginCommandSubmenus(QMenu* rootMenu) {
  // 1. Clean up previously injected plugin actions, separators, and submenus across top-level menus.
  auto pruneInjected = [](auto& self, QMenu* menu) -> void {
    if (!menu) return;
    const QList<QAction*> acts = menu->actions();
    for (QAction* act : acts) {
      if (!act) continue;
      if (QMenu* sub = act->menu()) {
        if (sub->property("gl_plugin_injected_submenu").toBool()) {
          menu->removeAction(act);
          sub->deleteLater();
          continue;
        }
        self(self, sub);
      } else if (act->property("gl_plugin_injected_menu_item").toBool()) {
        menu->removeAction(act);
        act->deleteLater();
      }
    }
  };
  if (QMenuBar* mb = menuBar()) {
    for (QAction* topAct : mb->actions()) {
      if (topAct && topAct->menu()) pruneInjected(pruneInjected, topAct->menu());
    }
  }
  if (!rootMenu || !m_state->debug.pluginManager || !m_state->debug.pluginManager->hostBridge()) return false;
  auto* bridge = m_state->debug.pluginManager->hostBridge();
  const auto v2Commands = bridge->commandRegistry()->commands();
  if (v2Commands.isEmpty()) return false;

  QHash<QString, QString> displayNamesById;
  for (const auto& info : m_state->debug.pluginManager->plugins()) {
    if (!info.id.isEmpty() && !info.name.isEmpty()) displayNamesById.insert(info.id, info.name);
  }
  auto findTopLevelMenu = [this](const QString& seg) -> QMenu* {
    if (!menuBar()) return nullptr;
    for (QAction* topAct : menuBar()->actions()) {
      QMenu* m = topAct ? topAct->menu() : nullptr;
      if (!m) continue;
      QString clean = m->title();
      clean.remove(QLatin1Char('&'));
      if (clean.compare(seg, Qt::CaseInsensitive) == 0) return m;
    }
    return nullptr;
  };

  struct ResolvedTarget {
    QMenu* menu = nullptr;
    QString labelPrefix;
  };
  struct PendingCommand {
    gridlock::core::plugins::RegisteredPluginCommand cmd;
    QString labelPrefix;
  };

  QHash<QString, QMenu*> defaultSubByPlugin;
  QHash<QString, QMenu*> customSubByPath;
  QVector<QMenu*> targetOrder;
  QHash<QMenu*, QVector<PendingCommand>> entriesByMenu;
  auto ensureDepth1Submenu = [&](QMenu* parentMenu, const QString& segLabel) -> QMenu* {
    const QString key = parentMenu->objectName() + QLatin1Char('/') + segLabel.toLower();
    QMenu* sub = customSubByPath.value(key, nullptr);
    if (!sub) {
      sub = parentMenu->addMenu(segLabel);
      sub->setProperty("gl_plugin_injected_submenu", true);
      customSubByPath.insert(key, sub);
    }
    return sub;
  };

  auto resolveTargetMenu = [&](const gridlock::core::plugins::RegisteredPluginCommand& v2c) -> ResolvedTarget {
    const QString path = v2c.menuPath.trimmed();
    if (path.isEmpty()) {
      const QString groupKey = !v2c.pluginIdStr.trimmed().isEmpty()
                                   ? v2c.pluginIdStr.trimmed()
                                   : (v2c.ownerPluginId != 0u
                                          ? QStringLiteral("plugin_%1").arg(v2c.ownerPluginId)
                                          : QStringLiteral("plugins"));
      QMenu* sub = defaultSubByPlugin.value(groupKey, nullptr);
      if (!sub) {
        QString label = v2c.pluginDisplayName.trimmed();
        if (label.isEmpty()) label = displayNamesById.value(groupKey).trimmed();
        if (label.isEmpty()) label = groupKey;
        sub = rootMenu->addMenu(label);
        sub->setObjectName(QStringLiteral("pluginCmdGroup_") + groupKey);
        defaultSubByPlugin.insert(groupKey, sub);
      }
      return {sub, QString()};
    }
    QStringList segs;
    for (const QString& rawSeg : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
      const QString trimmed = rawSeg.trimmed();
      if (!trimmed.isEmpty()) segs.append(trimmed);
    }
    if (segs.isEmpty()) return {rootMenu, QString()};

    // Special-case "Tools/Plugins[/...]" so entries stay inside Tools -> Plugins.
    if (segs.size() >= 2 &&
        segs[0].compare(QStringLiteral("Tools"), Qt::CaseInsensitive) == 0 &&
        segs[1].compare(QStringLiteral("Plugins"), Qt::CaseInsensitive) == 0) {
      if (segs.size() == 2) return {rootMenu, QString()};
      QMenu* sub = ensureDepth1Submenu(rootMenu, segs[2]);
      const QString prefix = segs.size() > 3 ? segs.mid(3).join(QStringLiteral(": ")) : QString();
      return {sub, prefix};
    }

    // Clamp nesting to depth 1 relative to the target top-level menu; flatten deeper
    // path segments (e.g. "Tools/MyPlugin/Sub/Deep") into "Sub: Deep" label prefixes.
    QMenu* top = findTopLevelMenu(segs[0]);
    if (top) {
      if (segs.size() == 1) return {top, QString()};
      QMenu* sub = ensureDepth1Submenu(top, segs[1]);
      const QString prefix = segs.size() > 2 ? segs.mid(2).join(QStringLiteral(": ")) : QString();
      return {sub, prefix};
    }

    QMenu* sub = ensureDepth1Submenu(rootMenu, segs[0]);
    const QString prefix = segs.size() > 1 ? segs.mid(1).join(QStringLiteral(": ")) : QString();
    return {sub, prefix};
  };

  for (const auto& v2c : v2Commands) {
    if (v2c.hiddenFromMenu) continue;
    const ResolvedTarget resolved = resolveTargetMenu(v2c);
    if (!resolved.menu) continue;
    if (!entriesByMenu.contains(resolved.menu)) targetOrder.append(resolved.menu);
    entriesByMenu[resolved.menu].append(PendingCommand{v2c, resolved.labelPrefix});
  }
  if (targetOrder.isEmpty()) return false;

  bool addedAnyToRoot = !defaultSubByPlugin.isEmpty();
  const QPointer<MainWindow> self(this);
  for (QMenu* target : targetOrder) {
    const auto& list = entriesByMenu[target];
    bool hasAddedItem = false;
    bool pendingSep = false;
    const bool existingHostMenu = (target != rootMenu && !defaultSubByPlugin.values().contains(target) &&
                                   !target->property("gl_plugin_injected_submenu").toBool());
    for (const auto& pending : list) {
      const auto& v2c = pending.cmd;
      if (v2c.isSeparator) {
        if (hasAddedItem) pendingSep = true;
        continue;
      }
      if (!hasAddedItem && existingHostMenu && !target->actions().isEmpty() && !target->actions().last()->isSeparator()) {
        QAction* boundarySep = target->addSeparator();
        boundarySep->setProperty("gl_plugin_injected_menu_item", true);
      } else if (pendingSep) {
        if (target->actions().isEmpty() || !target->actions().last()->isSeparator()) {
          QAction* sep = target->addSeparator();
          sep->setProperty("gl_plugin_injected_menu_item", true);
        }
        pendingSep = false;
      }
      const QString actionLabel =
          pending.labelPrefix.isEmpty()
              ? v2c.title
              : (v2c.title.isEmpty() ? pending.labelPrefix
                                     : QStringLiteral("%1: %2").arg(pending.labelPrefix, v2c.title));
      QAction* act = target->addAction(actionLabel);
      act->setObjectName(QStringLiteral("pluginCmd_") + v2c.commandId);
      act->setProperty("gl_plugin_injected_menu_item", true);
      if (!v2c.description.isEmpty()) act->setToolTip(v2c.description);
      connect(act, &QAction::triggered, this, [self, cmdId = v2c.commandId]() {
        if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing || !self->m_state->debug.pluginManager) return;
        auto* hb = self->m_state->debug.pluginManager->hostBridge();
        if (!hb || !hb->commandRegistry()) return;
        (void)hb->commandRegistry()->executeCommand(cmdId);
      });
      hasAddedItem = true;
      if (target == rootMenu) addedAnyToRoot = true;
    }
  }
  return addedAnyToRoot;
}

}  // namespace gridlock::ui
