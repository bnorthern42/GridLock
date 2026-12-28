/**
 * @file MainWindowDocks.cpp
 * @brief Right-sidebar dock stack management, floating/redocking, default layout reset, and dock header events.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "DockOwnershipGuard.hpp"

#include "../../core/managers/ThemeManager.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/PaneLayoutController.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"

#include <QContextMenuEvent>
#include <QDockWidget>
#include <QEvent>
#include <QGuiApplication>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QSplitter>
#include <QTabBar>
#include <QToolButton>
#include <QWindow>
#include <algorithm>

namespace gridlock::ui {

/**
 * @brief Registers `CallStackDockWidget` (`CallStackDock` / `"Call Stack"`) in the lower-right tabbed dock group.
 */
void MainWindow::setupCallStackDock() {
  if (m_state->chrome.callStackDockWidget) return;
  // Instantiate CallStackDockWidget and wrap it in a custom-titled right-area QDockWidget.
  m_state->chrome.callStackDockWidget = new CallStackDockWidget(this);
  m_state->chrome.callStackDockWidget->setProperty("gl_exec_wired", true);
  connect(m_state->chrome.callStackDockWidget, &CallStackDockWidget::forceEarlyReturnRequested, this,
          [this](int) { forceEarlyReturnWorkflow(QString(), true); });
  auto* callStackDock = new QDockWidget(QStringLiteral("Call Stack"), this);
  callStackDock->setObjectName(QStringLiteral("CallStackDock"));
  callStackDock->setWidget(m_state->chrome.callStackDockWidget);
  callStackDock->installEventFilter(this);
  setupDockTitleBar(callStackDock, QStringLiteral("CALL STACK"));
  m_state->zen.dockHomeSlots[callStackDock] = {nullptr, -1, Qt::RightDockWidgetArea};

  // Build the 2-zone right-sidebar stack before setCentralWidget() so MainWindow polish timing stays intact:
  // Upper (Variables | Registers | Watch | Symbols | hidden PluginReportDock) over Lower (Call Stack | Server Rack).
  auto* varsDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* regsDock = findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
  auto* watchDock = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
  auto* symbolsDock = findChild<QDockWidget*>(QStringLiteral("SymbolsDock"));
  auto* pluginDock = findChild<QDockWidget*>(QStringLiteral("PluginReportDock"));
  auto* rackDock = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
  if (varsDock) {
    addDockWidget(Qt::RightDockWidgetArea, varsDock);
    splitDockWidget(varsDock, callStackDock, Qt::Vertical);
    QDockWidget* upperTail = varsDock;
    if (regsDock) {
      tabifyDockWidget(upperTail, regsDock);
      upperTail = regsDock;
    }
    if (watchDock) {
      tabifyDockWidget(upperTail, watchDock);
      upperTail = watchDock;
    }
    if (symbolsDock) {
      addDockWidget(Qt::RightDockWidgetArea, symbolsDock);
      tabifyDockWidget(upperTail, symbolsDock);
      upperTail = symbolsDock;
    }
    if (pluginDock) {
      addDockWidget(Qt::RightDockWidgetArea, pluginDock);
      tabifyDockWidget(upperTail, pluginDock);
      pluginDock->hide();
    }
    if (rackDock) tabifyDockWidget(callStackDock, rackDock);
    resizeDocks({varsDock, callStackDock}, {550, 450}, Qt::Vertical);
    resizeDocks({varsDock}, {310}, Qt::Horizontal);
    varsDock->raise();
    callStackDock->raise();
  } else {
    addDockWidget(Qt::RightDockWidgetArea, callStackDock);
  }
  for (auto* tb : findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (!tb) continue;
    tb->setUsesScrollButtons(true);
    tb->setElideMode(Qt::ElideNone);
    tb->setExpanding(false);
  }
  syncDockHeaderVisibility();
}

/**
 * @brief Ensures right-sidebar docks form a 2-zone upper/lower vertical stack and un-jams legacy >=5-tab layouts.
 */
void MainWindow::ensureTwoZoneRightDocks(bool forceSplit) {
  auto* varsDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* regsDock = findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
  auto* watchDock = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
  auto* symbolsDock = findChild<QDockWidget*>(QStringLiteral("SymbolsDock"));
  auto* cstackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* bpDock = findChild<QDockWidget*>(QStringLiteral("BreakpointsDock"));
  auto* rackDock = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
  if (!varsDock || isDockFloating(varsDock)) return;

  if (regsDock && !isDockFloating(regsDock) && !tabifiedDockWidgets(varsDock).contains(regsDock)) {
    tabifyDockWidget(varsDock, regsDock);
  }
  if (watchDock && !isDockFloating(watchDock) && !tabifiedDockWidgets(varsDock).contains(watchDock)) {
    tabifyDockWidget(regsDock && !isDockFloating(regsDock) ? regsDock : varsDock, watchDock);
  }
  if (symbolsDock && !isDockFloating(symbolsDock) && !tabifiedDockWidgets(varsDock).contains(symbolsDock)) {
    const bool symsHidden = symbolsDock->isHidden();
    QDockWidget* tail = (watchDock && !isDockFloating(watchDock)) ? watchDock
                        : ((regsDock && !isDockFloating(regsDock)) ? regsDock : varsDock);
    addDockWidget(Qt::RightDockWidgetArea, symbolsDock);
    tabifyDockWidget(tail, symbolsDock);
    if (symsHidden) symbolsDock->setVisible(false);
    if (!varsDock->isHidden()) varsDock->raise();
  }

  const QList<QDockWidget*> upperTabs = tabifiedDockWidgets(varsDock);
  int mergedRightCount = 1;
  for (QDockWidget* d : upperTabs) {
    if (d && !isDockFloating(d) && dockWidgetArea(d) == Qt::RightDockWidgetArea &&
        d->objectName() != QLatin1String("PluginReportDock")) {
      ++mergedRightCount;
    }
  }
  const bool cstackMerged = cstackDock && !isDockFloating(cstackDock) && upperTabs.contains(cstackDock);
  const bool rackMerged = rackDock && !isDockFloating(rackDock) && upperTabs.contains(rackDock);
  const bool bpMerged = bpDock && !isDockFloating(bpDock) && upperTabs.contains(bpDock);
  const bool lowerMissingBp = cstackDock && bpDock && !isDockFloating(cstackDock) && !isDockFloating(bpDock) &&
                              !tabifiedDockWidgets(cstackDock).contains(bpDock);
  const bool lowerMissingRack = cstackDock && rackDock && !isDockFloating(cstackDock) && !isDockFloating(rackDock) &&
                                !tabifiedDockWidgets(cstackDock).contains(rackDock);
  const bool lowerMissingTabify = lowerMissingBp || lowerMissingRack;

  if (forceSplit || mergedRightCount >= 5 || cstackMerged || rackMerged || bpMerged) {
    if (cstackDock && !isDockFloating(cstackDock)) {
      auto* pluginDock = findChild<QDockWidget*>(QStringLiteral("PluginReportDock"));
      const bool varsVis = !varsDock->isHidden();
      const bool regsVis = regsDock && !isDockFloating(regsDock) ? !regsDock->isHidden() : false;
      const bool watchVis = watchDock && !isDockFloating(watchDock) ? !watchDock->isHidden() : false;
      const bool symbolsVis = symbolsDock && !isDockFloating(symbolsDock) ? !symbolsDock->isHidden() : false;
      const bool pluginVis = pluginDock && !isDockFloating(pluginDock) ? !pluginDock->isHidden() : false;
      const bool cstackVis = !cstackDock->isHidden();
      const bool bpVis = bpDock && !isDockFloating(bpDock) ? !bpDock->isHidden() : false;
      const bool rackVis = rackDock && !isDockFloating(rackDock) ? !rackDock->isHidden() : false;

      // Remove non-floating right-area docks so splitDockWidget(varsDock, cstackDock, Qt::Vertical)
      // creates two distinct vertical slots before tabifying the upper and lower groups.
      for (QDockWidget* d : {regsDock, watchDock, symbolsDock, pluginDock, bpDock, rackDock, cstackDock, varsDock}) {
        if (d && !isDockFloating(d)) removeDockWidget(d);
      }
      addDockWidget(Qt::RightDockWidgetArea, varsDock);
      splitDockWidget(varsDock, cstackDock, Qt::Vertical);

      QDockWidget* upperAnchor = varsDock;
      if (regsDock && !isDockFloating(regsDock)) {
        tabifyDockWidget(upperAnchor, regsDock);
        upperAnchor = regsDock;
      }
      if (watchDock && !isDockFloating(watchDock)) {
        tabifyDockWidget(upperAnchor, watchDock);
        upperAnchor = watchDock;
      }
      if (symbolsDock && !isDockFloating(symbolsDock)) {
        tabifyDockWidget(upperAnchor, symbolsDock);
        upperAnchor = symbolsDock;
      }
      if (pluginDock && !isDockFloating(pluginDock)) {
        tabifyDockWidget(upperAnchor, pluginDock);
      }
      QDockWidget* lowerAnchor = cstackDock;
      if (bpDock && !isDockFloating(bpDock)) {
        tabifyDockWidget(lowerAnchor, bpDock);
        lowerAnchor = bpDock;
      }
      if (rackDock && !isDockFloating(rackDock)) {
        tabifyDockWidget(lowerAnchor, rackDock);
      }

      auto syncVis = [](QDockWidget* d, bool vis) {
        if (d && (!d->isHidden()) != vis) d->setVisible(vis);
      };
      syncVis(varsDock, varsVis);
      if (regsDock && !isDockFloating(regsDock)) syncVis(regsDock, regsVis);
      if (watchDock && !isDockFloating(watchDock)) syncVis(watchDock, watchVis);
      if (symbolsDock && !isDockFloating(symbolsDock)) syncVis(symbolsDock, symbolsVis);
      if (pluginDock && !isDockFloating(pluginDock)) syncVis(pluginDock, pluginVis);
      syncVis(cstackDock, cstackVis);
      if (bpDock && !isDockFloating(bpDock)) syncVis(bpDock, bpVis);
      if (rackDock && !isDockFloating(rackDock)) syncVis(rackDock, rackVis);

      resizeDocks({varsDock, cstackDock}, {550, 450}, Qt::Vertical);
      resizeDocks({varsDock}, {310}, Qt::Horizontal);
      if (varsVis) varsDock->raise();
      if (cstackVis) {
        cstackDock->raise();
      }
    }
  } else if (lowerMissingTabify && dockWidgetArea(cstackDock) == Qt::RightDockWidgetArea) {
    const bool cstackVis = !cstackDock->isHidden();
    const bool bpDocked = bpDock && !isDockFloating(bpDock) && dockWidgetArea(bpDock) == Qt::RightDockWidgetArea;
    const bool bpVis = bpDocked && !bpDock->isHidden();
    const bool rackDocked = rackDock && !isDockFloating(rackDock) && dockWidgetArea(rackDock) == Qt::RightDockWidgetArea;
    const bool rackVis = rackDocked && !rackDock->isHidden();
    if (bpDocked) removeDockWidget(bpDock);
    if (rackDocked) removeDockWidget(rackDock);
    QDockWidget* lowerTail = cstackDock;
    if (bpDocked) {
      addDockWidget(Qt::RightDockWidgetArea, bpDock);
      tabifyDockWidget(lowerTail, bpDock);
      lowerTail = bpDock;
      bpDock->setVisible(bpVis);
    }
    if (rackDocked) {
      addDockWidget(Qt::RightDockWidgetArea, rackDock);
      tabifyDockWidget(lowerTail, rackDock);
      rackDock->setVisible(rackVis);
    }
    if (cstackVis != !cstackDock->isHidden()) cstackDock->setVisible(cstackVis);
    if (cstackVis) cstackDock->raise();
  }
  for (auto* tb : findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (!tb) continue;
    tb->setUsesScrollButtons(true);
    tb->setElideMode(Qt::ElideNone);
    tb->setExpanding(false);
  }
  syncDockHeaderVisibility();
}

/** @brief Checks if a dock widget is currently detached in a top-level floating window. */
bool MainWindow::isDockFloating(const QDockWidget* dock) const {
  return dock != nullptr && (dock->isFloating() || dock->isWindow() || (dock->windowFlags() & Qt::Window));
}

/** @brief Toggles a dock widget between floating top-level state and docked workspace slot. */
void MainWindow::toggleDockFloating(QDockWidget* dock) {
  if (!dock) return;
  if (m_state->chrome.dockOwnershipGuard && m_state->chrome.dockOwnershipGuard->isForeignDock(dock)) return;
  if (m_state->chrome.dockOwnershipGuard) m_state->chrome.dockOwnershipGuard->registerDock(dock);
  if (isDockFloating(dock)) { redockWidget(dock); return; }
  if (!m_state->zen.dockHomeSlots.contains(dock)) {
    DockHomeSlot slot;
    if (auto* spl = qobject_cast<QSplitter*>(dock->parentWidget())) {
      slot.splitter = spl; slot.splitterIndex = spl->indexOf(dock);
    } else {
      slot.splitter = nullptr; slot.area = dockWidgetArea(dock);
      if (slot.area == Qt::NoDockWidgetArea) slot.area = Qt::RightDockWidgetArea;
    }
    m_state->zen.dockHomeSlots.insert(dock, slot);
  }
  dock->setFloating(false);
  dock->setParent(this, Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                            Qt::WindowMinimizeButtonHint | Qt::WindowMaximizeButtonHint |
                            Qt::WindowCloseButtonHint);
  dock->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
  dock->resize((std::max)(280, dock->width()), (std::max)(220, dock->height()));
  dock->move(mapToGlobal(rect().center()) - QPoint(dock->width() / 2, dock->height() / 2));
  dock->show(); dock->raise();
  if (m_state->chrome.dockOwnershipGuard) {
    m_state->chrome.dockOwnershipGuard->syncDockFloatingTitle(dock);
  }
  if (auto* floatBtn = dock->findChild<QToolButton*>(QStringLiteral("dockFloatBtn"))) {
    DetachablePaneHost::syncPopOutButtonVisuals(floatBtn, true, DockOwnershipGuard::baseTitleForWidget(dock));
  }
  if (auto* host = qobject_cast<DetachablePaneHost*>(
          dock->property("gl_detachable_pane_host").value<QObject*>())) {
    host->notifyManagedDockStateChanged(PaneDockArea::Floating);
  }
  syncDockHeaderVisibility();
}

/** @brief Re-docks a floating dock widget into its recorded home splitter or dock area. */
void MainWindow::redockWidget(QDockWidget* dock) {
  if (!dock) return;
  if (m_state->chrome.dockOwnershipGuard && m_state->chrome.dockOwnershipGuard->isForeignDock(dock)) return;
  if (dock->objectName() == QLatin1String("ExecutionControlDock")) dock->setMinimumSize(320, 260);
  if (m_state->zen.dockHomeSlots.contains(dock)) {
    const auto slot = m_state->zen.dockHomeSlots.value(dock);
    dock->setWindowFlags(Qt::Widget);
    if (slot.splitter) {
      slot.splitter->insertWidget(std::clamp(slot.splitterIndex, 0, slot.splitter->count()), dock);
      dock->setFloating(false); dock->show();
      QList<int> sizes = slot.splitter->sizes();
      int idx = slot.splitter->indexOf(dock);
      if (idx >= 0 && idx < sizes.size() && sizes[idx] < 120) { sizes[idx] = 160; slot.splitter->setSizes(sizes); }
    } else {
      addDockWidget(slot.area, dock); dock->setFloating(false); dock->show();
      // Preserve 2-zone right-sidebar hierarchy (Variables|Registers|Watch|Symbols over CallStack|Breakpoints|ServerRack).
      if (slot.area == Qt::RightDockWidgetArea) {
        auto* vars = findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
        auto* regs = findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
        auto* watch = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
        auto* syms = findChild<QDockWidget*>(QStringLiteral("SymbolsDock"));
        auto* pluginDock = findChild<QDockWidget*>(QStringLiteral("PluginReportDock"));
        auto* cstack = findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
        auto* bp = findChild<QDockWidget*>(QStringLiteral("BreakpointsDock"));
        auto* rack = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
        auto retabifyRightGroup = [&](const QList<QDockWidget*>& canonicalOrder) {
          QDockWidget* firstPeer = nullptr;
          for (QDockWidget* d : canonicalOrder) {
            if (d && d != dock && !isDockFloating(d) && dockWidgetArea(d) == Qt::RightDockWidgetArea) {
              firstPeer = d;
              break;
            }
          }
          if (!firstPeer) return false;
          tabifyDockWidget(firstPeer, dock);
          QList<QPair<QDockWidget*, bool>> ordered;
          for (QDockWidget* d : canonicalOrder) {
            if (d && !isDockFloating(d) && dockWidgetArea(d) == Qt::RightDockWidgetArea) {
              ordered.append({d, !d->isHidden()});
            }
          }
          if (ordered.size() >= 2) {
            QDockWidget* anchor = ordered.first().first;
            // Keep anchor docked so Qt preserves the 2-zone vertical split while reordering peers.
            if (anchor != firstPeer) {
              for (int i = 0; i < ordered.size(); ++i) {
                if (ordered[i].first != anchor) removeDockWidget(ordered[i].first);
              }
            } else {
              for (int i = 1; i < ordered.size(); ++i) removeDockWidget(ordered[i].first);
            }
            QDockWidget* tail = anchor;
            for (int i = 1; i < ordered.size(); ++i) {
              addDockWidget(Qt::RightDockWidgetArea, ordered[i].first);
              tabifyDockWidget(tail, ordered[i].first);
              ordered[i].first->setVisible(ordered[i].second);
              tail = ordered[i].first;
            }
            anchor->setVisible(ordered.first().second);
          }
          dock->raise();
          return true;
        };
        if (dock == vars || dock == regs || dock == watch || dock == syms || dock == pluginDock) {
          (void)retabifyRightGroup({vars, regs, watch, syms, pluginDock});
        } else if (dock == cstack || dock == bp || dock == rack) {
          if (!retabifyRightGroup({cstack, bp, rack}) && vars && !isDockFloating(vars)) {
            splitDockWidget(vars, dock, Qt::Vertical);
            resizeDocks({vars, dock}, {550, 450}, Qt::Vertical);
          }
        }
      }
    }
  } else {
    dock->setWindowFlags(Qt::Widget); addDockWidget(Qt::RightDockWidgetArea, dock);
    dock->setFloating(false); dock->show();
  }
  if (m_state->chrome.dockOwnershipGuard) {
    m_state->chrome.dockOwnershipGuard->syncDockFloatingTitle(dock);
  }
  if (auto* floatBtn = dock->findChild<QToolButton*>(QStringLiteral("dockFloatBtn"))) {
    DetachablePaneHost::syncPopOutButtonVisuals(floatBtn, false, DockOwnershipGuard::baseTitleForWidget(dock));
  }
  if (auto* host = qobject_cast<DetachablePaneHost*>(
          dock->property("gl_detachable_pane_host").value<QObject*>())) {
    const Qt::DockWidgetArea a = dockWidgetArea(dock);
    host->notifyManagedDockStateChanged(
        a == Qt::LeftDockWidgetArea
            ? PaneDockArea::Left
            : (a == Qt::BottomDockWidgetArea ? PaneDockArea::Bottom : PaneDockArea::Right));
  }
  syncDockHeaderVisibility();
}

/** @brief Calculates the global screen rectangle of a dock widget's home drop zone. */
QRect MainWindow::dockHomeGlobalRect(const QDockWidget* dock) const {
  if (m_state->zen.dockHomeSlots.contains(const_cast<QDockWidget*>(dock))) {
    const auto& slot = m_state->zen.dockHomeSlots[const_cast<QDockWidget*>(dock)];
    if (slot.splitter && slot.splitter->isVisible()) return QRect(slot.splitter->mapToGlobal(QPoint(0, 0)), slot.splitter->size());
    if (slot.area == Qt::LeftDockWidgetArea) return QRect(mapToGlobal(QPoint(0, 0)), QSize(280, height()));
    if (slot.area == Qt::RightDockWidgetArea) return QRect(mapToGlobal(QPoint(width() - 280, 0)), QSize(280, height()));
    if (slot.area == Qt::BottomDockWidgetArea) return QRect(mapToGlobal(QPoint(0, height() - 260)), QSize(width(), 260));
  }
  return QRect(mapToGlobal(QPoint(0, 0)), size());
}

/**
 * @brief Evaluates mouse release position during dock drag and redocks if dropped in home zone.
 * @param dock Pointer to the dock widget being dragged.
 * @param globalReleasePos Global cursor release position.
 * @return True if redocked, false otherwise.
 */
bool MainWindow::handleDockDragRelease(QDockWidget* dock, const QPoint& globalReleasePos) {
  if (!dock) return false;
  if (m_state->chrome.dockOwnershipGuard && m_state->chrome.dockOwnershipGuard->isForeignDock(dock)) return false;
  const QRect homeRect = dockHomeGlobalRect(dock).adjusted(-60, -60, 60, 60);
  const QRect mainRect = QRect(mapToGlobal(QPoint(0, 0)), size()).adjusted(-40, -40, 40, 40);
  if (homeRect.contains(globalReleasePos) || mainRect.contains(globalReleasePos)) {
    redockWidget(dock);
    return true;
  }
  return false;
}

/**
 * @brief Restores all floating or detached panels back into their home workstation slots.
 */
void MainWindow::redockAllFloatingPanels() {
  for (auto* dock : m_state->zen.dockHomeSlots.keys()) {
    if (dock && !dock->isHidden() && isDockFloating(dock) &&
        (!m_state->chrome.dockOwnershipGuard || m_state->chrome.dockOwnershipGuard->canAdoptDock(dock))) {
      redockWidget(dock);
    }
  }
  for (auto* dock : findChildren<QDockWidget*>()) {
    if (dock && !dock->isHidden() && isDockFloating(dock) &&
        (!m_state->chrome.dockOwnershipGuard || m_state->chrome.dockOwnershipGuard->canAdoptDock(dock))) {
      redockWidget(dock);
    }
  }
  if (m_state->chrome.gitPaneLayoutController) m_state->chrome.gitPaneLayoutController->redockAllFloatingPanes();
}

void MainWindow::resetDefaultWindowLayout() {
  m_state->zen.hiddenBottomTabs.clear();
  redockAllFloatingPanels();
  if (m_state->chrome.projectExplorerWidget) {
    removeDockWidget(m_state->chrome.projectExplorerWidget);
    addDockWidget(Qt::LeftDockWidgetArea, m_state->chrome.projectExplorerWidget);
    m_state->chrome.projectExplorerWidget->setVisible(true);
    resizeDocks({m_state->chrome.projectExplorerWidget}, {230}, Qt::Horizontal);
  }
  ensureTwoZoneRightDocks(true);
  auto* varsDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* regsDock = findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
  auto* watchDock = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
  auto* symbolsDock = findChild<QDockWidget*>(QStringLiteral("SymbolsDock"));
  auto* cstackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* bpDock = findChild<QDockWidget*>(QStringLiteral("BreakpointsDock"));
  auto* hierarchyDock = m_state->chrome.hierarchyDock;
  const bool hideIdleRight = (m_state->zen.workspacePerspective == WorkspacePerspective::Source && !m_state->debug.debugSessionActive);
  for (QDockWidget* d : {varsDock, regsDock, watchDock, symbolsDock, cstackDock, bpDock, hierarchyDock}) {
    if (d && !isDockFloating(d)) d->setVisible(!hideIdleRight);
  }
  if (auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
    bottomContainer->setVisible(true);
  }
  if (auto* mainVertSplitter = findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"))) {
    const int totalH = (std::max)(mainVertSplitter->height(), 860);
    const int bottomH = (std::max)(220, (std::min)(260, totalH * 30 / 100));
    mainVertSplitter->setSizes({(std::max)(300, totalH - bottomH), bottomH});
    m_state->zen.bottomConsoleMaximized = false;
  }
  if (auto* masterSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"))) {
    masterSplitter->setOrientation(Qt::Horizontal);
    const int totalW = (std::max)(masterSplitter->width(), 900);
    const bool disVis = m_state->chrome.disassemblyView && !m_state->chrome.disassemblyView->isHidden();
    const bool edVis = m_state->chrome.editorTabManager && !m_state->chrome.editorTabManager->isHidden();
    if (edVis && disVis) {
      const int leftW = (std::max)(140, totalW / 2);
      masterSplitter->setSizes({leftW, (std::max)(140, totalW - leftW)});
    } else if (disVis) {
      masterSplitter->setSizes({0, totalW});
    } else {
      masterSplitter->setSizes({totalW, 0});
    }
  }
  syncRankCountChrome();
  if (!hideIdleRight) {
    if (varsDock && !isDockFloating(varsDock)) {
      resizeDocks({varsDock}, {310}, Qt::Horizontal);
      varsDock->raise();
    }
    if (cstackDock && !isDockFloating(cstackDock)) cstackDock->raise();
  }
  if (m_state->chrome.projectExplorerWidget && !isDockFloating(m_state->chrome.projectExplorerWidget)) {
    resizeDocks({m_state->chrome.projectExplorerWidget}, {230}, Qt::Horizontal);
  }
  selectBottomToolGroup(QStringLiteral("Debug"));
  syncBottomRailVisibility();
  syncDockHeaderVisibility();
  syncViewMenuCheckStates();
}

/** @brief Intercepts and handles mouse/context-menu events on custom dock headers. */
bool MainWindow::handleDockHeaderEvent(QObject* watched, QEvent* event) {
  QWidget* w = qobject_cast<QWidget*>(watched);
  if (!w) return false;
  // Resolve customDockHeader whether the event targeted the header directly or its child QLabel.
  QWidget* header = (w->objectName() == QStringLiteral("customDockHeader"))
                        ? w
                        : ((w->parentWidget() && w->parentWidget()->objectName() == QStringLiteral("customDockHeader"))
                               ? w->parentWidget()
                               : nullptr);
  if (!header || qobject_cast<QToolButton*>(w)) return false;

  auto* dock = qobject_cast<QDockWidget*>(header->parentWidget());
  if (!dock) dock = reinterpret_cast<QDockWidget*>(header->property("associatedDock").value<void*>());
  if (!dock) return false;

  // Double-clicking anywhere on custom title bar toggles floating vs docked state.
  if (event->type() == QEvent::MouseButtonDblClick) {
    toggleDockFloating(dock); event->accept(); return true;
  }
  // Consume left-button press on the custom header so QDockWidgetPrivate::mousePressEvent
  // never invokes grabMouse() (which fails on Wayland non-popup windows).
  if (event->type() == QEvent::MouseButtonPress) {
    auto* me = static_cast<QMouseEvent*>(event);
    if (me->button() == Qt::LeftButton) {
      m_state->zen.draggingDock = dock; m_state->zen.dragOffset = me->globalPosition().toPoint() - dock->pos();
      event->accept(); return true;
    }
  } else if (event->type() == QEvent::MouseMove) {
    auto* me = static_cast<QMouseEvent*>(event);
    if ((me->buttons() & Qt::LeftButton) && m_state->zen.draggingDock == dock) {
      // If the user drags a docked panel header by > 10px, automatically pop it out so it can be dragged.
      if (!isDockFloating(dock) &&
          (me->globalPosition().toPoint() - (dock->pos() + m_state->zen.dragOffset)).manhattanLength() > 10) {
        toggleDockFloating(dock); m_state->zen.dragOffset = QPoint(dock->width() / 2, 12);
      }
      if (isDockFloating(dock)) {
        // On Wayland, delegate interactive top-level window movement to the compositor via startSystemMove().
        if (QGuiApplication::platformName().contains(QStringLiteral("wayland"), Qt::CaseInsensitive)) {
          if (QWindow* win = dock->windowHandle(); win && win->startSystemMove()) {
            m_state->zen.draggingDock = nullptr; event->accept(); return true;
          }
        }
        dock->move(me->globalPosition().toPoint() - m_state->zen.dragOffset);
        event->accept(); return true;
      }
    }
  } else if (event->type() == QEvent::MouseButtonRelease) {
    auto* me = static_cast<QMouseEvent*>(event);
    // Release mouse: check if dropped in home dock zone and redock if so.
    if (me->button() == Qt::LeftButton && m_state->zen.draggingDock == dock) {
      m_state->zen.draggingDock = nullptr;
      if (isDockFloating(dock)) handleDockDragRelease(dock, me->globalPosition().toPoint());
      event->accept(); return true;
    }
  } else if (event->type() == QEvent::ContextMenu) {
    // Show themed context menu with Move To, Pop Out / Float, Redock, and Redock All.
    auto* ce = static_cast<QContextMenuEvent*>(event);
    const QPointer<QDockWidget> dockGuard(dock);
    auto* menu = new QMenu(header);
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    if (auto* host = qobject_cast<DetachablePaneHost*>(
            dock->property("gl_detachable_pane_host").value<QObject*>())) {
      host->populateMoveMenu(menu);
      menu->addSeparator();
    } else {
      menu->setObjectName(QStringLiteral("detachablePaneContextMenu"));
      menu->setFont(gridlock::core::ThemeManager::uiFont());
      menu->setStyleSheet(DetachablePaneHost::contextMenuStyleSheet());
      const bool floating = isDockFloating(dock);
      menu->addAction(floating ? tr("Redock") : tr("Pop Out / Float"),
                      this, [this, dockGuard]() { if (dockGuard) toggleDockFloating(dockGuard); });
    }
    menu->addAction(tr("Redock All Floating Panels"), this, &MainWindow::redockAllFloatingPanels);
    menu->popup(ce->globalPos());
    return true;
  }
  return false;
}

}  // namespace gridlock::ui

