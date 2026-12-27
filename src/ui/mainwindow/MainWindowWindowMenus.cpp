/**
 * @file MainWindowWindowMenus.cpp
 * @brief Top-level `&Refactor` and `&Window` menus dynamically populated from
 *        EditorRefactorController and PaneLayoutController / DetachablePaneHost.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include "../views/editor/EditorRefactorController.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/PaneLayoutController.hpp"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QDockWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QTabWidget>
#include <QWidget>

#include <utility>

namespace gridlock::ui {

namespace {

bool isHostCurrentlyVisible(const DetachablePaneHost* host, const QTabWidget* bottomTabs) {
  if (!host) return false;
  if (host->isFloating()) {
    return host->floatingHostWidget() && host->floatingHostWidget()->isVisible();
  }
  if (host->isManagedDock()) {
    const QDockWidget* d = host->externalDockWidget();
    return d && !d->isHidden();
  }
  if (const QDockWidget* ext = host->externalDockWidget();
      ext && host->location() != host->homeArea()) {
    return !ext->isHidden();
  }
  if (bottomTabs && !bottomTabs->isHidden()) {
    return host->matchesTabWidgetPage(bottomTabs->currentWidget());
  }
  return host->contentWidget() && host->contentWidget()->isVisible();
}

/** @brief Resolves the active detachable pane host (focus -> floating -> last focused -> active tab -> visible dock). */
DetachablePaneHost* resolveFocusedPaneHost(MainWindow* mw,
                                           PaneLayoutController* controller,
                                           QTabWidget* bottomTabs) {
  if (!mw) return nullptr;
  QWidget* focusW = QApplication::focusWidget();
  QWidget* activeWin = QApplication::activeWindow();
  const QList<DetachablePaneHost*> hosts = mw->findChildren<DetachablePaneHost*>();

  auto matchesWidget = [](const DetachablePaneHost* host, const QWidget* probe) -> bool {
    if (!host || !probe) return false;
    if (const QWidget* content = host->contentWidget();
        content && (probe == content || content->isAncestorOf(probe))) {
      return true;
    }
    if (const QWidget* floatWin = host->floatingHostWidget();
        floatWin && (probe == floatWin || floatWin->isAncestorOf(probe))) {
      return true;
    }
    if (const QDockWidget* extDock = host->externalDockWidget();
        extDock && (probe == extDock || extDock->isAncestorOf(probe))) {
      return true;
    }
    return false;
  };

  if (focusW) {
    if (controller) {
      if (DetachablePaneHost* hit = controller->hostForWidget(focusW)) {
        controller->setLastFocusedPaneHost(hit);
        return hit;
      }
    }
    for (DetachablePaneHost* host : hosts) {
      if (matchesWidget(host, focusW)) return host;
    }
  }
  if (activeWin && activeWin != mw) {
    for (DetachablePaneHost* host : hosts) {
      if (host && host->floatingHostWidget() == activeWin) return host;
    }
  }
  // Clicking the Window menu steals focus onto QMenuBar; reuse the last focused pane if still open.
  if (controller) {
    if (DetachablePaneHost* lastHost = controller->lastFocusedPaneHost();
        lastHost && isHostCurrentlyVisible(lastHost, bottomTabs)) {
      return lastHost;
    }
  }
  // Fall back to the currently active visible bottom tab's pane host.
  if (bottomTabs && !bottomTabs->isHidden()) {
    if (QWidget* curPage = bottomTabs->currentWidget()) {
      for (DetachablePaneHost* host : hosts) {
        if (host && !host->isManagedDock() && !host->isFloating() &&
            host->matchesTabWidgetPage(curPage)) {
          return host;
        }
      }
    }
  }
  // Final fallback: first visible floating or docked detachable pane.
  for (DetachablePaneHost* host : hosts) {
    if (host && host->isFloating() && isHostCurrentlyVisible(host, bottomTabs)) return host;
  }
  for (DetachablePaneHost* host : hosts) {
    if (host && isHostCurrentlyVisible(host, bottomTabs)) return host;
  }
  return nullptr;
}

bool hasAnyFloatingDetachablePane(MainWindow* mw) {
  if (!mw) return false;
  for (DetachablePaneHost* host : mw->findChildren<DetachablePaneHost*>()) {
    if (!host || !host->isFloating() || host->homeArea() == PaneDockArea::Floating) continue;
    if (host->isManagedDock()) {
      const QDockWidget* d = host->externalDockWidget();
      if (!d || d->isHidden()) continue;
    }
    return true;
  }
  for (QDockWidget* d : mw->findChildren<QDockWidget*>()) {
    if (d && mw->isDockFloating(d) && !d->isHidden() &&
        d->objectName() != QLatin1String("ExecutionControlDock")) {
      return true;
    }
  }
  return false;
}

}  // namespace

void MainWindow::setupRefactorMenu(QMenuBar* menuBar) {
  if (!menuBar) return;
  QMenu* refactorMenu = menuBar->addMenu(tr("&Refactor"));
  refactorMenu->setObjectName(QStringLiteral("menuRefactor"));
  refactorMenu->setToolTipsVisible(true);

  connect(refactorMenu, &QMenu::aboutToShow, this, [this, refactorMenu]() {
    EditorRefactorController::populateRefactorMenu(refactorMenu, sourceCodeView(), this);
  });
}

void MainWindow::setupWindowMenu(QMenuBar* menuBar) {
  if (!menuBar) return;
  QMenu* windowMenu = menuBar->addMenu(tr("&Window"));
  windowMenu->setObjectName(QStringLiteral("menuWindow"));
  windowMenu->setToolTipsVisible(true);

  connect(windowMenu, &QMenu::aboutToShow, this, [this, windowMenu]() {
    windowMenu->clear();
    windowMenu->setToolTipsVisible(true);

    DetachablePaneHost* focusedHost =
        resolveFocusedPaneHost(this, m_state->chrome.gitPaneLayoutController, m_state->chrome.bottomTabs);
    const QPointer<DetachablePaneHost> hostGuard(focusedHost);
    const QString noFocusTip = tr("No detachable pane or tool window is currently open.");

    // --- Section 1: Active Pane Placement ---
    QMenu* moveSub = windowMenu->addMenu(tr("Move Current Pane &To"));
    moveSub->setObjectName(QStringLiteral("menuWindowMoveCurrentPane"));
    moveSub->setToolTipsVisible(true);
    auto addAreaMove = [&](const QString& label, const QString& objName, PaneDockArea area) {
      QAction* act = moveSub->addAction(label);
      act->setObjectName(objName);
      act->setCheckable(true);
      if (focusedHost) {
        const bool isCurrent = (focusedHost->location() == area);
        act->setChecked(isCurrent);
        act->setEnabled(!isCurrent);
        act->setToolTip(isCurrent
                            ? tr("%1 is already docked in this area.").arg(focusedHost->title())
                            : tr("Move %1 to %2.").arg(focusedHost->title(), paneDockAreaToString(area)));
        connect(act, &QAction::triggered, this, [hostGuard, area]() {
          if (hostGuard) (void)hostGuard->moveToArea(area, true);
        });
      } else {
        act->setChecked(false);
        act->setEnabled(false);
        act->setToolTip(noFocusTip);
      }
    };
    addAreaMove(tr("&Bottom"), QStringLiteral("actionWindowMovePaneBottom"), PaneDockArea::Bottom);
    addAreaMove(tr("&Left"), QStringLiteral("actionWindowMovePaneLeft"), PaneDockArea::Left);
    addAreaMove(tr("&Right"), QStringLiteral("actionWindowMovePaneRight"), PaneDockArea::Right);
    if (!focusedHost) {
      moveSub->setToolTip(noFocusTip);
    }

    QAction* popOutAct = windowMenu->addAction(tr("&Pop Out / Float Current Pane"));
    popOutAct->setObjectName(QStringLiteral("actionWindowPopOutCurrentPane"));
    if (focusedHost && !focusedHost->isFloating()) {
      popOutAct->setEnabled(true);
      popOutAct->setToolTip(tr("Detach %1 into a resizable floating window.").arg(focusedHost->title()));
      connect(popOutAct, &QAction::triggered, this, [hostGuard]() {
        if (hostGuard) (void)hostGuard->popOut(true);
      });
    } else {
      popOutAct->setEnabled(false);
      popOutAct->setToolTip(focusedHost ? tr("%1 is already floating.").arg(focusedHost->title())
                                        : noFocusTip);
    }

    QAction* redockCurAct = windowMenu->addAction(tr("&Redock Current Pane"));
    redockCurAct->setObjectName(QStringLiteral("actionWindowRedockCurrentPane"));
    const bool canRedockCur =
        focusedHost && (focusedHost->isFloating() || focusedHost->location() != focusedHost->homeArea());
    if (canRedockCur) {
      redockCurAct->setEnabled(true);
      redockCurAct->setToolTip(tr("Return %1 to its docked workspace location.").arg(focusedHost->title()));
      connect(redockCurAct, &QAction::triggered, this, [hostGuard]() {
        if (!hostGuard) return;
        if (hostGuard->isFloating()) {
          (void)hostGuard->redock(true);
        } else {
          (void)hostGuard->moveToArea(hostGuard->homeArea(), true);
        }
      });
    } else {
      redockCurAct->setEnabled(false);
      redockCurAct->setToolTip(
          focusedHost ? tr("%1 is already docked in its home location.").arg(focusedHost->title())
                      : noFocusTip);
    }

    const bool anyFloating = hasAnyFloatingDetachablePane(this);
    QAction* redockAllAct =
        windowMenu->addAction(tr("Redock &All Floating Panes"), this, &MainWindow::redockAllFloatingPanels);
    redockAllAct->setObjectName(QStringLiteral("actionWindowRedockAllFloating"));
    redockAllAct->setEnabled(anyFloating);
    redockAllAct->setToolTip(anyFloating ? tr("Return all floating tool panes to the main window.")
                                         : tr("No floating panes are currently open."));

    // --- Section 2: Workspace Perspectives, Zen & Layout ---
    windowMenu->addSeparator();
    QMenu* perspSub = windowMenu->addMenu(tr("Workspace &Perspective"));
    perspSub->setObjectName(QStringLiteral("menuWindowWorkspacePerspective"));
    perspSub->setToolTipsVisible(true);
    auto* perspGroup = new QActionGroup(perspSub);
    perspGroup->setExclusive(true);
    auto addPerspectiveAct = [&](const QString& label, const QString& objName,
                                 WorkspacePerspective persp, const QString& tip) {
      QAction* act = perspSub->addAction(label);
      act->setObjectName(objName);
      act->setCheckable(true);
      act->setChecked(m_state->zen.workspacePerspective == persp);
      act->setToolTip(tip);
      perspGroup->addAction(act);
      connect(act, &QAction::triggered, this, [this, persp]() { setWorkspacePerspective(persp); });
    };
    addPerspectiveAct(tr("&Source Perspective"), QStringLiteral("actionWindowPerspectiveSource"),
                      WorkspacePerspective::Source, tr("Switch to the focused source editing layout."));
    addPerspectiveAct(tr("&Debug Perspective"), QStringLiteral("actionWindowPerspectiveDebug"),
                      WorkspacePerspective::Debug, tr("Switch to the parallel debugging layout."));
    addPerspectiveAct(tr("B&inary Perspective"), QStringLiteral("actionWindowPerspectiveBinary"),
                      WorkspacePerspective::Binary,
                      tr("Switch to the disassembly, CFG, and decompiler layout."));

    QAction* zenAct = windowMenu->addAction(tr("&Zen Mode"));
    zenAct->setObjectName(QStringLiteral("actionWindowZenMode"));
    zenAct->setCheckable(true);
    zenAct->setChecked(m_state->zen.zenModeActive);
    const QString zenTip =
        tr("Toggle distraction-free Zen Mode to maximize the editor workspace (Ctrl+Alt+Z).");
    zenAct->setToolTip(zenTip);
    zenAct->setStatusTip(zenTip);
    connect(zenAct, &QAction::triggered, this, &MainWindow::toggleZenMode);

    QAction* resetLayoutAct =
        windowMenu->addAction(tr("Reset &Layout"), this, &MainWindow::resetDefaultWindowLayout);
    resetLayoutAct->setObjectName(QStringLiteral("actionWindowResetLayout"));
    resetLayoutAct->setToolTip(tr("Restore default dock positions, split ratios, and panel visibility."));

    // --- Section 3: Tool Windows & Panels (3 sibling depth-1 submenus) ---
    windowMenu->addSeparator();
    auto isDebugHpcBottomPane = [](const QString& paneId) -> bool {
      return paneId.startsWith(QLatin1String("debug.")) ||
             paneId.startsWith(QLatin1String("memory.")) ||
             paneId.startsWith(QLatin1String("mpi.")) ||
             paneId.startsWith(QLatin1String("threads."));
    };

    if (m_state->chrome.gitPaneLayoutController) {
      const QStringList paneIds = m_state->chrome.gitPaneLayoutController->listPanes();
      QVector<DetachablePaneHost*> sidebarHosts;
      QVector<DetachablePaneHost*> debugHpcHosts;
      QVector<DetachablePaneHost*> workspaceToolHosts;
      for (const QString& id : paneIds) {
        if (id.startsWith(QStringLiteral("git.")) && id != QLatin1String("git.dock")) continue;
        DetachablePaneHost* h = m_state->chrome.gitPaneLayoutController->paneHost(id);
        if (!h) continue;
        if (h->isManagedDock()) {
          if (h->externalDockWidget()) sidebarHosts.push_back(h);
        } else if (isDebugHpcBottomPane(id)) {
          debugHpcHosts.push_back(h);
        } else {
          workspaceToolHosts.push_back(h);
        }
      }

      auto addSidebarDockAction = [this](QMenu* target, DetachablePaneHost* h) {
        QDockWidget* dock = h->externalDockWidget();
        if (!dock) return;
        const QPointer<QDockWidget> dockGuard(dock);
        QAction* act = target->addAction(h->title());
        act->setObjectName(QStringLiteral("actionWindowPanel_") + h->paneId());
        act->setCheckable(true);
        act->setChecked(isDockTrulyVisible(dock));
        act->setToolTip(tr("Show or hide the %1 tool window.").arg(h->title()));
        connect(act, &QAction::triggered, this, [this, dockGuard](bool checked) {
          if (!dockGuard) return;
          if (checked) {
            dockGuard->show();
            dockGuard->raise();
          } else {
            dockGuard->hide();
          }
          syncDockHeaderVisibility();
          syncViewMenuCheckStates();
        });
      };

      auto addBottomPaneAction = [this](QMenu* target, DetachablePaneHost* h) {
        const QPointer<DetachablePaneHost> paneGuard(h);
        QAction* act = target->addAction(h->title());
        act->setObjectName(QStringLiteral("actionWindowPanel_") + h->paneId());
        act->setCheckable(true);
        bool active = false;
        if (h->isFloating()) {
          active = h->floatingHostWidget() && h->floatingHostWidget()->isVisible();
        } else if (QDockWidget* ext = h->externalDockWidget(); ext && ext->isVisible()) {
          active = true;
        } else if (m_state->chrome.bottomTabs && m_state->chrome.bottomTabs->isVisible()) {
          active = h->matchesTabWidgetPage(m_state->chrome.bottomTabs->currentWidget());
        }
        act->setChecked(active);
        act->setToolTip(tr("Focus or toggle the %1 panel.").arg(h->title()));
        connect(act, &QAction::triggered, this, [this, paneGuard](bool checked) {
          if (!paneGuard) return;
          if (!checked && paneGuard->isFloating()) {
            (void)paneGuard->redock(true);
            return;
          }
          if (paneGuard->isFloating() && paneGuard->floatingHostWidget()) {
            paneGuard->floatingHostWidget()->show();
            paneGuard->floatingHostWidget()->raise();
            paneGuard->floatingHostWidget()->activateWindow();
            return;
          }
          if (QDockWidget* ext = paneGuard->externalDockWidget();
              ext && paneGuard->location() != paneGuard->homeArea()) {
            ext->setVisible(checked);
            if (checked) ext->raise();
            return;
          }
          if (m_state->chrome.bottomTabs) {
            for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
              if (paneGuard->matchesTabWidgetPage(m_state->chrome.bottomTabs->widget(i))) {
                activateBottomTab(m_state->chrome.bottomTabs->widget(i));
                break;
              }
            }
          }
        });
      };

      auto populateGroup = [&](const QString& title, const QString& objName,
                               const QVector<DetachablePaneHost*>& hosts, auto addItemFn) {
        if (hosts.isEmpty()) return;
        if (hosts.size() == 1) {
          addItemFn(windowMenu, hosts.first());
          return;
        }
        QMenu* sub = windowMenu->addMenu(title);
        sub->setObjectName(objName);
        sub->setToolTipsVisible(true);
        for (DetachablePaneHost* h : hosts) addItemFn(sub, h);
      };

      populateGroup(tr("&Sidebar Docks"), QStringLiteral("menuWindowSidebarDocks"),
                    sidebarHosts, addSidebarDockAction);
      populateGroup(tr("Debug && &HPC Panels"), QStringLiteral("menuWindowDebugHpcPanels"),
                    debugHpcHosts, addBottomPaneAction);
      populateGroup(tr("&Workspace && Tool Panels"), QStringLiteral("menuWindowWorkspaceToolPanels"),
                    workspaceToolHosts, addBottomPaneAction);
    }

    windowMenu->addSeparator();
    QAction* cfgPanelsAct =
        windowMenu->addAction(tr("Configure Docks && &Panels..."), this,
                              &MainWindow::openDocksAndPanelsPreferences);
    cfgPanelsAct->setObjectName(QStringLiteral("actionWindowConfigurePanels"));
  });
}

}  // namespace gridlock::ui
