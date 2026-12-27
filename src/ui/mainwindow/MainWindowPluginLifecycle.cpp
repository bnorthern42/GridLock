/**
 * @file MainWindowPluginLifecycle.cpp
 * @brief Plugin restart banner, coordinator/session lifecycle notifications, Tools -> Plugins menu rebuild,
 *        editor navigation helper, and localhost MCP SSE server lifecycle for MainWindow.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "MainWindowChromeStyles.hpp"

#include <algorithm>

#include <QAction>
#include <QByteArray>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>

#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/mcp/McpServerHost.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/preferences/PreferencesDialog.hpp"
#include "../views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

namespace {

bool hasNonPluginShortcutCollision(const QKeySequence& seq) {
  if (seq.isEmpty()) return false;
  for (const auto& b : gridlock::core::ShortcutManager::instance().registeredBindings()) {
    if (b.id.startsWith(QStringLiteral("pluginCmd_")) || b.id.startsWith(QStringLiteral("pluginMenuAct_"))) continue;
    if (!b.currentShortcut.isEmpty() && b.currentShortcut == seq) return true;
  }
  return false;
}

void applyPluginShortcutChecked(QAction* act, const QString& shortcutHint) {
  if (!act || shortcutHint.trimmed().isEmpty()) return;
  const QKeySequence seq = QKeySequence::fromString(shortcutHint.trimmed(), QKeySequence::PortableText);
  if (seq.isEmpty()) return;
  if (hasNonPluginShortcutCollision(seq))
    act->setToolTip(QObject::tr("%1 (shortcut '%2' already bound)").arg(act->text(), shortcutHint.trimmed()));
  else act->setShortcut(seq);
}

}  // namespace

bool MainWindow::openFileAtLine(const QString& filePath, int lineOneBased, int columnOneBased) {
  if (filePath.trimmed().isEmpty() || !m_state->chrome.editorTabManager) return false;
  const QFileInfo rawFi(filePath.trimmed());
  const QString resolved = rawFi.exists() ? rawFi.absoluteFilePath() : resolveWorkspacePath(filePath.trimmed());
  if (resolved.isEmpty() || !QFileInfo::exists(resolved)) return false;

  SourceCodeView* view = m_state->chrome.editorTabManager->navigateToLocation(
      resolved, (std::max)(1, lineOneBased), (std::max)(0, columnOneBased - 1));
  if (!view) return false;
  m_state->debug.currentFile = view->currentFile().isEmpty() ? resolved : view->currentFile();
  syncTabBreakpointMetadata(view);
  view->setActiveFocusRank(m_state->debug.focusedRank);
  return true;
}

void MainWindow::setupPluginRestartBanner() {
  QStatusBar* bar = statusBar();
  if (!bar || bar->findChild<QFrame*>(QStringLiteral("mainWindowPluginRestartBanner")) != nullptr) return;
  const auto noticePal = gridlock::core::ThemeManager::activePalette();
  auto* restartNotice = new QFrame(bar);
  restartNotice->setObjectName(QStringLiteral("mainWindowPluginRestartBanner"));
  const QString uiPtStr = QString::number(gridlock::core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
  restartNotice->setStyleSheet(chrome_styles::pluginRestartBannerStyle(
      noticePal, gridlock::core::ThemeManager::uiFontCssStack(), uiPtStr));
  auto* noticeLay = new QHBoxLayout(restartNotice);
  noticeLay->setContentsMargins(8, 1, 6, 1); noticeLay->setSpacing(8);
  auto* noticeLbl = new QLabel(tr("Plugin changes require restart"), restartNotice);
  noticeLbl->setObjectName(QStringLiteral("mainWindowPluginRestartLabel"));
  noticeLay->addWidget(noticeLbl);
  const int bannerBtnMinH = (std::max)(22, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 6);
  auto* hotReloadBtn = new QPushButton(tr("Hot-Reload Now"), restartNotice);
  hotReloadBtn->setObjectName(QStringLiteral("pluginHotReloadBtn")); hotReloadBtn->setMinimumHeight(bannerBtnMinH);
  noticeLay->addWidget(hotReloadBtn);
  auto* restartBtn = new QPushButton(tr("Restart GridLock Now"), restartNotice);
  restartBtn->setObjectName(QStringLiteral("mainWindowRestartGridLockBtn")); restartBtn->setMinimumHeight(bannerBtnMinH);
  noticeLay->addWidget(restartBtn);
  restartNotice->setVisible(false);
  bar->addPermanentWidget(restartNotice);

  connect(restartBtn, &QPushButton::clicked, this, [this]() {
    if (m_state->chrome.editorTabManager && !m_state->chrome.editorTabManager->confirmCloseAllModifiedTabs()) return;
    if (!m_state->debug.activeWorkspaceDir.isEmpty()) saveSession(false);
    if (m_state->debug.debugSessionActive) stopTargetWorkflow();
    gridlock::core::ConfigManager::instance().saveGlobalConfig();
    QSettings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat).sync();
    if (qEnvironmentVariableIntValue("GRIDLOCK_DRY_RUN_SELF_RESTART") == 1) {
      if (qApp != nullptr) qApp->setProperty("gridlock_restart_triggered", true);
      return;
    }
    const QString appPath = QCoreApplication::applicationFilePath();
    if (appPath.isEmpty() || !QProcess::startDetached(appPath, QCoreApplication::arguments().mid(1))) {
      QMessageBox::warning(this, tr("Restart Failed"),
                           tr("Could not launch a new GridLock instance (%1).").arg(appPath));
      return;
    }
    QCoreApplication::quit();
  });
}

void MainWindow::bindPluginCoordinatorSignals(IBackendCoordinator* coord) {
  if (m_state->debug.pluginManager == nullptr) return;
  for (const auto& c : m_state->debug.pluginCoordConns) QObject::disconnect(c);
  m_state->debug.pluginCoordConns.clear();

  m_state->debug.pluginManager->setCoordinator(coord);
  if (coord == nullptr) {
    if (m_state->debug.pluginSessionActive) notifySessionEnd();
    return;
  }

  const QPointer<MainWindow> self(this);
  const QPointer<IBackendCoordinator> coordGuard(coord);
  m_state->debug.pluginCoordConns.append(connect(
      coord, &IBackendCoordinator::rankStateChanged, this,
      [self, coordGuard](int, const RankState& st) {
        if (!self || !coordGuard || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
        if (!self->m_state->debug.pluginSessionActive && coordGuard->processCount() > 0 &&
            (st.isRunning() || st.isStopped())) {
          self->notifySessionStart(coordGuard->processCount(), coordGuard->currentBinaryPath());
        }
      }));
}

void MainWindow::notifySessionStart(int numRanks, const QString& targetPath) {
  if (m_state->debug.pluginManager == nullptr) return;
  m_state->debug.pluginSessionActive = true;
  m_state->debug.pluginManager->notifySessionStarted(static_cast<int32_t>(numRanks));
  m_state->debug.pluginManager->hostBridge()->autocmdDispatcher()->dispatchDebugSessionStart(
      targetPath, static_cast<int32_t>(numRanks));
}

void MainWindow::notifyRankStopped(int rank, const QString& file, int line, const QString& reason) {
  if (m_state->debug.pluginManager == nullptr) return;
  uint64_t pc = 0u;
  QString func;
  if (const auto it = m_state->debug.latestStates.find(rank); it != m_state->debug.latestStates.end()) {
    func = it->second.currentFunction;
    const QString pcStr = it->second.registers.value(16);
    bool ok = false;
    if (pcStr.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) pc = pcStr.mid(2).toULongLong(&ok, 16);
  }
  m_state->debug.pluginManager->notifyRankStopped(rank, file, line, func, pc, reason);
}

void MainWindow::notifySessionEnd() {
  if (m_state->debug.pluginManager == nullptr || !m_state->debug.pluginSessionActive) return;
  m_state->debug.pluginSessionActive = false;
  m_state->debug.pluginManager->notifySessionEnded();
}

void MainWindow::rebuildToolsPluginsMenu() {
  if (m_state->debug.isShuttingDown || m_state->debug.isClosing || m_state->chrome.toolsPluginsMenu == nullptr || m_state->debug.pluginManager == nullptr) return;
  QMenu* pluginsMenu = m_state->chrome.toolsPluginsMenu;
  pluginsMenu->clear();

  auto* bridge = m_state->debug.pluginManager->hostBridge();
  const auto commands = bridge->commandActions();
  const auto nestedMenus = bridge->menuActions();
  const bool addedV2Submenus = populatePluginCommandSubmenus(pluginsMenu);

  if (!commands.isEmpty() || !nestedMenus.isEmpty()) {
    auto bindCommandTrigger = [this](QAction* act, const QString& id, const QString& label,
                                     const QString& hint, bool isMenuPath) {
      applyPluginShortcutChecked(act, hint);
      connect(act, &QAction::triggered, this, [this, id, label, hint, isMenuPath]() {
        if (!m_state->debug.pluginManager) return;
        const QByteArray idUtf8 = id.toUtf8(), lblUtf8 = label.toUtf8(), hintUtf8 = hint.toUtf8();
        GridLockCommandSpec spec = {static_cast<uint32_t>(sizeof(GridLockCommandSpec)),
                                 GRIDLOCK_PLUGIN_ABI_MAJOR, GRIDLOCK_PLUGIN_ABI_MINOR, 0u,
                                 m_state->debug.focusedRank, m_state->debug.coordinator ? m_state->debug.coordinator->processCount() : 0,
                                 idUtf8.constData(), lblUtf8.constData(),
                                 hintUtf8.isEmpty() ? nullptr : hintUtf8.constData(), nullptr};
        auto* hb = m_state->debug.pluginManager->hostBridge();
        (void)(isMenuPath ? hb->invokeMenuAction(id, spec) : hb->invokeCommandAction(id, spec));
      });
    };

    for (const auto& cmd : commands) {
      QAction* act = pluginsMenu->addAction(cmd.menuLabel);
      act->setObjectName(QStringLiteral("pluginCmd_") + cmd.commandId);
      bindCommandTrigger(act, cmd.commandId, cmd.menuLabel, cmd.shortcutHint, false);
    }

    // Clamp nested plugin menu actions to max 1 submenu level under Tools -> Plugins,
    // flattening deeper segments into "Sub: Leaf" labels.
    QHash<QString, QMenu*> submenuByGroup;
    for (const auto& item : nestedMenus) {
      if (item.pathSegments.isEmpty()) continue;
      QMenu* parentMenu = pluginsMenu;
      QString label = item.pathSegments.last();
      if (item.pathSegments.size() >= 2) {
        const QString& group = item.pathSegments.first();
        QMenu* sub = submenuByGroup.value(group, nullptr);
        if (!sub) {
          sub = pluginsMenu->addMenu(group);
          sub->setObjectName(QStringLiteral("pluginSubMenu_") + group);
          submenuByGroup.insert(group, sub);
        }
        parentMenu = sub;
        if (item.pathSegments.size() > 2) {
          label = item.pathSegments.mid(1).join(QStringLiteral(": "));
        }
      }
      QAction* act = parentMenu->addAction(label);
      act->setObjectName(QStringLiteral("pluginMenuAct_") + item.actionId);
      bindCommandTrigger(act, item.actionId, item.menuPath, item.shortcutHint, true);
    }
  }

  // Cap direct active plugin entries inside Tools -> Plugins to 8, routing overflow
  // cleanly to the Command Palette while keeping total menu items <= 12 (8 + 1 + 3).
  constexpr int kMaxDirectPluginEntries = 8;
  QList<QAction*> directPluginEntries;
  for (QAction* act : pluginsMenu->actions()) {
    if (!act || act->isSeparator()) continue;
    directPluginEntries.append(act);
  }
  if (directPluginEntries.size() > kMaxDirectPluginEntries) {
    const int overflowCount = static_cast<int>(directPluginEntries.size()) - kMaxDirectPluginEntries;
    for (int i = kMaxDirectPluginEntries; i < directPluginEntries.size(); ++i) {
      QAction* extra = directPluginEntries[i];
      QMenu* extraSub = extra->menu();
      pluginsMenu->removeAction(extra);
      if (extraSub) {
        extraSub->deleteLater();
      } else {
        extra->deleteLater();
      }
    }
    // Remove any trailing separator left behind by pruned entries.
    while (!pluginsMenu->actions().isEmpty() && pluginsMenu->actions().last()->isSeparator()) {
      QAction* trailingSep = pluginsMenu->actions().last();
      pluginsMenu->removeAction(trailingSep);
      trailingSep->deleteLater();
    }
    QAction* overflowAct = pluginsMenu->addAction(
        tr("More Plugin Commands (%1 more in Command Palette)...").arg(overflowCount));
    overflowAct->setObjectName(QStringLiteral("actionPluginsOverflowCommandPalette"));
    connect(overflowAct, &QAction::triggered, this,
            [this]() { openCommandPalette(QStringLiteral("> ")); });
  }

  if (!pluginsMenu->actions().isEmpty()) {
    pluginsMenu->addSeparator();
  }
  QAction* manageAct = pluginsMenu->addAction(tr("Manage / Install &Plugins..."));
  manageAct->setObjectName(QStringLiteral("actionManagePlugins"));
  connect(manageAct, &QAction::triggered, this, [this]() {
    PreferencesDialog dlg(this, true, 10);
    dlg.exec();
  });

  QAction* reloadAct = pluginsMenu->addAction(tr("&Reload Plugins"));
  reloadAct->setObjectName(QStringLiteral("actionReloadPlugins"));
  connect(reloadAct, &QAction::triggered, this, [this]() {
    if (m_state->debug.pluginManager != nullptr) {
      (void)m_state->debug.pluginManager->discoverAndLoad();
      rebuildToolsPluginsMenu();
    }
  });

  QAction* playgroundAct = pluginsMenu->addAction(tr("Plugin &Sandbox / Playground..."));
  playgroundAct->setObjectName(QStringLiteral("actionOpenPluginPlayground"));
  connect(playgroundAct, &QAction::triggered, this, [this]() {
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
    if (auto* explorerDock = findChild<QDockWidget*>(QStringLiteral("ProjectExplorerDock"))) {
      explorerDock->show();
      explorerDock->raise();
      if (auto* pgBtn = explorerDock->findChild<QPushButton*>(QStringLiteral("explorerPlaygroundModeBtn"))) {
        pgBtn->click();
        return;
      }
    }
#endif
    PreferencesDialog dlg(this, true, 10);
    dlg.exec();
  });

  const bool hasPluginToolbarActions = !commands.isEmpty() || !nestedMenus.isEmpty() || addedV2Submenus;
  if (hasPluginToolbarActions || property("gl_had_plugin_toolbar_actions").toBool()) {
    setProperty("gl_had_plugin_toolbar_actions", hasPluginToolbarActions);
    rebuildToolbarFromLayout(gridlock::core::ConfigManager::instance().toolbarLayout());
  }
}

void MainWindow::syncMcpServerFromSettings() {
  const auto ds = gridlock::core::ConfigManager::instance().debuggerSettings();
  if (!ds.mcpSseEnabled) {
    if (m_state->debug.mcpServerHost) {
      m_state->debug.mcpServerHost->stopSseServer();
      m_state->debug.mcpServerHost->setCoordinator(nullptr);
      m_state->debug.mcpServerHost->setAnalyzers(nullptr, nullptr, nullptr);
      m_state->debug.mcpServerHost->setAccessMode(gridlock::core::mcp::McpAccessMode::ReadOnly);
    }
    if (m_state->chrome.toggleMcpServerAction) {
      const QSignalBlocker sb(m_state->chrome.toggleMcpServerAction);
      m_state->chrome.toggleMcpServerAction->setChecked(false);
    }
    return;
  }

  if (!m_state->debug.mcpServerHost) {
    m_state->debug.mcpServerHost = new gridlock::core::mcp::McpServerHost(this);
  }
  m_state->debug.mcpServerHost->setCoordinator(m_state->debug.coordinator);
  m_state->debug.mcpServerHost->setAnalyzers(m_state->debug.deadlockAnalyzer, m_state->debug.collectiveAnalyzer, m_state->debug.queueAnalyzer);
  m_state->debug.mcpServerHost->setPluginManager(m_state->debug.pluginManager);
  m_state->debug.mcpServerHost->setAccessMode(ds.mcpAllowWriteTools ? gridlock::core::mcp::McpAccessMode::ReadWrite
                                                       : gridlock::core::mcp::McpAccessMode::ReadOnly);
  QString err;
  const bool started = m_state->debug.mcpServerHost->startSseServer(static_cast<quint16>(ds.mcpSsePort), &err);
  if (!started) {
    m_state->debug.mcpServerHost->setCoordinator(nullptr);
    m_state->debug.mcpServerHost->setAnalyzers(nullptr, nullptr, nullptr);
  }
  if (m_state->chrome.toggleMcpServerAction) {
    const QSignalBlocker sb(m_state->chrome.toggleMcpServerAction);
    m_state->chrome.toggleMcpServerAction->setChecked(started);
  }
  if (statusBar()) {
    if (started) {
      statusBar()->showMessage(
          tr("Localhost MCP SSE server listening on %1 (%2)")
              .arg(m_state->debug.mcpServerHost->sseEndpointUrl(),
                   ds.mcpAllowWriteTools ? tr("read-write") : tr("read-only")),
          4000);
    } else if (!err.isEmpty()) {
      statusBar()->showMessage(tr("Failed to start localhost MCP server: %1").arg(err), 5000);
    }
  }
}

void MainWindow::toggleMcpSseServer(bool enabled) {
  auto& cfg = gridlock::core::ConfigManager::instance();
  auto ds = cfg.debuggerSettings();
  if (ds.mcpSseEnabled != enabled) {
    ds.mcpSseEnabled = enabled;
    cfg.saveDebuggerSettings(ds);
  }
  syncMcpServerFromSettings();
  if (enabled && (!m_state->debug.mcpServerHost || !m_state->debug.mcpServerHost->isSseRunning())) {
    ds.mcpSseEnabled = false;
    cfg.saveDebuggerSettings(ds);
  }
}

}  // namespace gridlock::ui
