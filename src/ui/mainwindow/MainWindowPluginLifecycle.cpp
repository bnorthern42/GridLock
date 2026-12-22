/**
 * @file MainWindowPluginLifecycle.cpp
 * @brief Plugin restart banner, coordinator/session lifecycle notifications, Tools -> Plugins menu rebuild,
 *        editor navigation helper, and localhost MCP SSE server lifecycle for MainWindow.
 */

#include "MainWindow.hpp"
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
  if (filePath.trimmed().isEmpty() || !m_editorTabManager) return false;
  const QFileInfo rawFi(filePath.trimmed());
  const QString resolved = rawFi.exists() ? rawFi.absoluteFilePath() : resolveWorkspacePath(filePath.trimmed());
  if (resolved.isEmpty() || !QFileInfo::exists(resolved)) return false;

  SourceCodeView* view = m_editorTabManager->navigateToLocation(
      resolved, (std::max)(1, lineOneBased), (std::max)(0, columnOneBased - 1));
  if (!view) return false;
  m_currentFile = view->currentFile().isEmpty() ? resolved : view->currentFile();
  syncTabBreakpointMetadata(view);
  view->setActiveFocusRank(m_focusedRank);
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
    if (m_editorTabManager && !m_editorTabManager->confirmCloseAllModifiedTabs()) return;
    if (!m_activeWorkspaceDir.isEmpty()) saveSession(false);
    if (m_debugSessionActive) stopTargetWorkflow();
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
  if (m_pluginManager == nullptr) return;
  for (const auto& c : m_pluginCoordConns) QObject::disconnect(c);
  m_pluginCoordConns.clear();

  auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(coord);
  m_pluginManager->setCoordinator(gdbCoord);
  if (gdbCoord == nullptr) {
    if (m_pluginSessionActive) notifySessionEnd();
    return;
  }

  const QPointer<MainWindow> self(this);
  const QPointer<gridlock::GdbRankCoordinator> gdbGuard(gdbCoord);
  m_pluginCoordConns.append(connect(
      gdbCoord, &gridlock::GdbRankCoordinator::rankStateChanged, this,
      [self, gdbGuard](int, const RankState& st) {
        if (!self || !gdbGuard || self->m_isShuttingDown || self->m_isClosing) return;
        if (!self->m_pluginSessionActive && gdbGuard->processCount() > 0 &&
            (st.isRunning() || st.isStopped())) {
          self->notifySessionStart(gdbGuard->processCount(), gdbGuard->currentBinaryPath());
        }
      }));
}

void MainWindow::notifySessionStart(int numRanks, const QString& targetPath) {
  if (m_pluginManager == nullptr) return;
  m_pluginSessionActive = true;
  m_pluginManager->notifySessionStarted(static_cast<int32_t>(numRanks));
  m_pluginManager->hostBridge()->autocmdDispatcher()->dispatchDebugSessionStart(
      targetPath, static_cast<int32_t>(numRanks));
}

void MainWindow::notifyRankStopped(int rank, const QString& file, int line, const QString& reason) {
  if (m_pluginManager == nullptr) return;
  uint64_t pc = 0u;
  QString func;
  if (const auto it = m_latestStates.find(rank); it != m_latestStates.end()) {
    func = it->second.currentFunction;
    const QString pcStr = it->second.registers.value(16);
    bool ok = false;
    if (pcStr.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) pc = pcStr.mid(2).toULongLong(&ok, 16);
  }
  m_pluginManager->notifyRankStopped(rank, file, line, func, pc, reason);
}

void MainWindow::notifySessionEnd() {
  if (m_pluginManager == nullptr || !m_pluginSessionActive) return;
  m_pluginSessionActive = false;
  m_pluginManager->notifySessionEnded();
}

void MainWindow::rebuildToolsPluginsMenu() {
  if (m_isShuttingDown || m_isClosing || m_toolsPluginsMenu == nullptr || m_pluginManager == nullptr) return;
  m_toolsPluginsMenu->clear();

  auto* bridge = m_pluginManager->hostBridge();
  const auto commands = bridge->commandActions();
  const auto nestedMenus = bridge->menuActions();
  const bool addedV2Submenus = populatePluginCommandSubmenus(m_toolsPluginsMenu);

  if (commands.isEmpty() && !addedV2Submenus && nestedMenus.isEmpty()) {
    QAction* emptyAct = m_toolsPluginsMenu->addAction(tr("(No plugin commands registered)"));
    emptyAct->setEnabled(false);
  } else {
    auto bindCommandTrigger = [this](QAction* act, const QString& id, const QString& label,
                                     const QString& hint, bool isMenuPath) {
      applyPluginShortcutChecked(act, hint);
      connect(act, &QAction::triggered, this, [this, id, label, hint, isMenuPath]() {
        if (!m_pluginManager) return;
        const QByteArray idUtf8 = id.toUtf8(), lblUtf8 = label.toUtf8(), hintUtf8 = hint.toUtf8();
        GridLockCommandSpec spec = {static_cast<uint32_t>(sizeof(GridLockCommandSpec)),
                                 GRIDLOCK_PLUGIN_ABI_MAJOR, GRIDLOCK_PLUGIN_ABI_MINOR, 0u,
                                 m_focusedRank, m_coordinator ? m_coordinator->processCount() : 0,
                                 idUtf8.constData(), lblUtf8.constData(),
                                 hintUtf8.isEmpty() ? nullptr : hintUtf8.constData(), nullptr};
        auto* hb = m_pluginManager->hostBridge();
        (void)(isMenuPath ? hb->invokeMenuAction(id, spec) : hb->invokeCommandAction(id, spec));
      });
    };

    for (const auto& cmd : commands) {
      QAction* act = m_toolsPluginsMenu->addAction(cmd.menuLabel);
      act->setObjectName(QStringLiteral("pluginCmd_") + cmd.commandId);
      bindCommandTrigger(act, cmd.commandId, cmd.menuLabel, cmd.shortcutHint, false);
    }

    QHash<QString, QMenu*> submenuByPrefix;
    for (const auto& item : nestedMenus) {
      if (item.pathSegments.isEmpty()) continue;
      QMenu* parentMenu = m_toolsPluginsMenu;
      QString prefix;
      for (int i = 0; i + 1 < item.pathSegments.size(); ++i) {
        const QString& seg = item.pathSegments.at(i);
        prefix = prefix.isEmpty() ? seg : (prefix + QLatin1Char('/') + seg);
        QMenu* sub = submenuByPrefix.value(prefix, nullptr);
        if (!sub) {
          sub = parentMenu->addMenu(seg);
          sub->setObjectName(QStringLiteral("pluginSubMenu_") + prefix);
          submenuByPrefix.insert(prefix, sub);
        }
        parentMenu = sub;
      }
      QAction* act = parentMenu->addAction(item.pathSegments.last());
      act->setObjectName(QStringLiteral("pluginMenuAct_") + item.actionId);
      bindCommandTrigger(act, item.actionId, item.menuPath, item.shortcutHint, true);
    }
  }

  m_toolsPluginsMenu->addSeparator();
  QAction* manageAct = m_toolsPluginsMenu->addAction(tr("Manage Plugins..."));
  manageAct->setObjectName(QStringLiteral("actionManagePlugins"));
  connect(manageAct, &QAction::triggered, this, [this]() {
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
    if (m_mcpServerHost) {
      m_mcpServerHost->stopSseServer();
      m_mcpServerHost->setCoordinator(nullptr);
      m_mcpServerHost->setAnalyzers(nullptr, nullptr, nullptr);
      m_mcpServerHost->setAccessMode(gridlock::core::mcp::McpAccessMode::ReadOnly);
    }
    if (m_toggleMcpServerAction) {
      const QSignalBlocker sb(m_toggleMcpServerAction);
      m_toggleMcpServerAction->setChecked(false);
    }
    return;
  }

  if (!m_mcpServerHost) {
    m_mcpServerHost = new gridlock::core::mcp::McpServerHost(this);
  }
  m_mcpServerHost->setCoordinator(m_coordinator);
  m_mcpServerHost->setAnalyzers(m_deadlockAnalyzer, m_collectiveAnalyzer, m_queueAnalyzer);
  m_mcpServerHost->setPluginManager(m_pluginManager);
  m_mcpServerHost->setAccessMode(ds.mcpAllowWriteTools ? gridlock::core::mcp::McpAccessMode::ReadWrite
                                                       : gridlock::core::mcp::McpAccessMode::ReadOnly);
  QString err;
  const bool started = m_mcpServerHost->startSseServer(static_cast<quint16>(ds.mcpSsePort), &err);
  if (!started) {
    m_mcpServerHost->setCoordinator(nullptr);
    m_mcpServerHost->setAnalyzers(nullptr, nullptr, nullptr);
  }
  if (m_toggleMcpServerAction) {
    const QSignalBlocker sb(m_toggleMcpServerAction);
    m_toggleMcpServerAction->setChecked(started);
  }
  if (statusBar()) {
    if (started) {
      statusBar()->showMessage(
          tr("Localhost MCP SSE server listening on %1 (%2)")
              .arg(m_mcpServerHost->sseEndpointUrl(),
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
  if (enabled && (!m_mcpServerHost || !m_mcpServerHost->isSseRunning())) {
    ds.mcpSseEnabled = false;
    cfg.saveDebuggerSettings(ds);
  }
}

}  // namespace gridlock::ui
