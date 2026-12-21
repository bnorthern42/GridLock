/**
 * @file MainWindowDocks.cpp
 * @brief Dock management, floating/redocking, status bar setup, and bottom tool rail routing.
 */

#include "MainWindow.hpp"
#include "../EditorTabManager.hpp"
#include "../../core/utils/WorkspaceSecurityGuard.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/utils/WorkspaceGitBranchProbe.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/git/GitDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/PaneLayoutController.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../views/threads/OsThreadsView.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QDockWidget>
#include <QEvent>
#include <QFileInfo>
#include <QSpinBox>
#include <QStandardPaths>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QStyleOption>
#include <QCheckBox>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTextCursor>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <utility>

namespace gridlock::ui {

/**
 * @brief Registers `CallStackDockWidget` (`CallStackDock` / `"Call Stack"`) in the lower-right tabbed dock group.
 */
void MainWindow::setupCallStackDock() {
  if (m_callStackDockWidget) return;
  // Instantiate CallStackDockWidget and wrap it in a custom-titled right-area QDockWidget.
  m_callStackDockWidget = new CallStackDockWidget(this);
  auto* callStackDock = new QDockWidget(QStringLiteral("Call Stack"), this);
  callStackDock->setObjectName(QStringLiteral("CallStackDock"));
  callStackDock->setWidget(m_callStackDockWidget);
  callStackDock->installEventFilter(this);
  setupDockTitleBar(callStackDock, QStringLiteral("CALL STACK"));
  m_dockHomeSlots[callStackDock] = {nullptr, -1, Qt::RightDockWidgetArea};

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
  if (isDockFloating(dock)) { redockWidget(dock); return; }
  if (!m_dockHomeSlots.contains(dock)) {
    DockHomeSlot slot;
    if (auto* spl = qobject_cast<QSplitter*>(dock->parentWidget())) {
      slot.splitter = spl; slot.splitterIndex = spl->indexOf(dock);
    } else {
      slot.splitter = nullptr; slot.area = dockWidgetArea(dock);
      if (slot.area == Qt::NoDockWidgetArea) slot.area = Qt::RightDockWidgetArea;
    }
    m_dockHomeSlots.insert(dock, slot);
  }
  dock->setFloating(false);
  dock->setParent(this, Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                            Qt::WindowMinimizeButtonHint | Qt::WindowMaximizeButtonHint |
                            Qt::WindowCloseButtonHint);
  dock->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
  dock->resize((std::max)(280, dock->width()), (std::max)(220, dock->height()));
  dock->move(mapToGlobal(rect().center()) - QPoint(dock->width() / 2, dock->height() / 2));
  dock->show(); dock->raise();
  if (auto* floatBtn = dock->findChild<QToolButton*>(QStringLiteral("dockFloatBtn"))) {
    DetachablePaneHost::syncPopOutButtonVisuals(floatBtn, true, dock->windowTitle());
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
  if (dock->objectName() == QLatin1String("ExecutionControlDock")) dock->setMinimumSize(320, 260);
  if (m_dockHomeSlots.contains(dock)) {
    const auto slot = m_dockHomeSlots.value(dock);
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
  if (auto* floatBtn = dock->findChild<QToolButton*>(QStringLiteral("dockFloatBtn"))) {
    DetachablePaneHost::syncPopOutButtonVisuals(floatBtn, false, dock->windowTitle());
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
  if (m_dockHomeSlots.contains(const_cast<QDockWidget*>(dock))) {
    const auto& slot = m_dockHomeSlots[const_cast<QDockWidget*>(dock)];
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
  for (auto* dock : m_dockHomeSlots.keys()) {
    if (dock && !dock->isHidden() && isDockFloating(dock)) redockWidget(dock);
  }
  for (auto* dock : findChildren<QDockWidget*>()) {
    if (dock && !dock->isHidden() && isDockFloating(dock)) redockWidget(dock);
  }
  if (m_gitPaneLayoutController) m_gitPaneLayoutController->redockAllFloatingPanes();
}

void MainWindow::resetDefaultWindowLayout() {
  m_hiddenBottomTabs.clear();
  redockAllFloatingPanels();
  if (m_projectExplorerWidget) {
    removeDockWidget(m_projectExplorerWidget);
    addDockWidget(Qt::LeftDockWidgetArea, m_projectExplorerWidget);
    m_projectExplorerWidget->setVisible(true);
    resizeDocks({m_projectExplorerWidget}, {230}, Qt::Horizontal);
  }
  ensureTwoZoneRightDocks(true);
  auto* varsDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* regsDock = findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
  auto* watchDock = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
  auto* symbolsDock = findChild<QDockWidget*>(QStringLiteral("SymbolsDock"));
  auto* cstackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* bpDock = findChild<QDockWidget*>(QStringLiteral("BreakpointsDock"));
  const bool hideIdleRight = (m_workspacePerspective == WorkspacePerspective::Source && !m_debugSessionActive);
  for (QDockWidget* d : {varsDock, regsDock, watchDock, symbolsDock, cstackDock, bpDock}) {
    if (d && !isDockFloating(d)) d->setVisible(!hideIdleRight);
  }
  if (auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
    bottomContainer->setVisible(true);
  }
  if (auto* mainVertSplitter = findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"))) {
    const int totalH = (std::max)(mainVertSplitter->height(), 860);
    const int bottomH = (std::max)(220, (std::min)(260, totalH * 30 / 100));
    mainVertSplitter->setSizes({(std::max)(300, totalH - bottomH), bottomH});
    m_bottomConsoleMaximized = false;
  }
  if (auto* masterSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"))) {
    masterSplitter->setOrientation(Qt::Horizontal);
    const int totalW = (std::max)(masterSplitter->width(), 900);
    const bool disVis = m_disassemblyView && !m_disassemblyView->isHidden();
    const bool edVis = m_editorTabManager && !m_editorTabManager->isHidden();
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
  if (m_projectExplorerWidget && !isDockFloating(m_projectExplorerWidget)) {
    resizeDocks({m_projectExplorerWidget}, {230}, Qt::Horizontal);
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
      m_draggingDock = dock; m_dragOffset = me->globalPosition().toPoint() - dock->pos();
      event->accept(); return true;
    }
  } else if (event->type() == QEvent::MouseMove) {
    auto* me = static_cast<QMouseEvent*>(event);
    if ((me->buttons() & Qt::LeftButton) && m_draggingDock == dock) {
      // If the user drags a docked panel header by > 10px, automatically pop it out so it can be dragged.
      if (!isDockFloating(dock) &&
          (me->globalPosition().toPoint() - (dock->pos() + m_dragOffset)).manhattanLength() > 10) {
        toggleDockFloating(dock); m_dragOffset = QPoint(dock->width() / 2, 12);
      }
      if (isDockFloating(dock)) {
        // On Wayland, delegate interactive top-level window movement to the compositor via startSystemMove().
        if (QGuiApplication::platformName().contains(QStringLiteral("wayland"), Qt::CaseInsensitive)) {
          if (QWindow* win = dock->windowHandle(); win && win->startSystemMove()) {
            m_draggingDock = nullptr; event->accept(); return true;
          }
        }
        dock->move(me->globalPosition().toPoint() - m_dragOffset);
        event->accept(); return true;
      }
    }
  } else if (event->type() == QEvent::MouseButtonRelease) {
    auto* me = static_cast<QMouseEvent*>(event);
    // Release mouse: check if dropped in home dock zone and redock if so.
    if (me->button() == Qt::LeftButton && m_draggingDock == dock) {
      m_draggingDock = nullptr;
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

namespace {
class ElidingStatusLabel final : public QLabel {
 public:
  using QLabel::QLabel;
  QSize minimumSizeHint() const override { return QSize(0, QLabel::minimumSizeHint().height()); }
 protected:
  void updateElidedProperty() {
    setProperty("gl_elided_text", fontMetrics().elidedText(text(), Qt::ElideRight, (std::max)(0, contentsRect().width())));
  }
  void resizeEvent(QResizeEvent* e) override {
    QLabel::resizeEvent(e);
    updateElidedProperty();
  }
  void changeEvent(QEvent* e) override {
    QLabel::changeEvent(e);
    if (e && (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange)) {
      updateElidedProperty();
    }
  }
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    QStyleOption opt;
    opt.initFrom(this);
    const QString elided = fontMetrics().elidedText(text(), Qt::ElideRight, (std::max)(0, contentsRect().width()));
    style()->drawItemText(&p, contentsRect(), static_cast<int>(alignment()), opt.palette, isEnabled(), elided, foregroundRole());
  }
};
}  // namespace

/** @brief Constructs status bar telemetry, Vim mode indicator, and Git branch labels. */
void MainWindow::setupStatusBar() {
  QStatusBar *bar = statusBar();
  bar->setObjectName(QStringLiteral("cutterStatusBar"));
  bar->setSizeGripEnabled(false); bar->setContentsMargins(6, 0, 6, 0);
  if (m_currentSeekOrPc == QStringLiteral("0x00000000") || m_currentSeekOrPc.isEmpty()) m_currentSeekOrPc = QStringLiteral("—");
  m_statusTelemetryLabel = new ElidingStatusLabel(bar);
  m_statusTelemetryLabel->setObjectName(QStringLiteral("cutterStatusTelemetry"));
  m_statusTelemetryLabel->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
  m_statusTelemetryLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_statusTelemetryLabel->setMinimumWidth(0);
  bar->addWidget(m_statusTelemetryLabel, 1);

  m_statusVimPendingLabel = new QLabel(bar); m_statusVimPendingLabel->setObjectName(QStringLiteral("statusVimPendingKeys"));
  m_statusVimPendingLabel->setVisible(false); bar->addPermanentWidget(m_statusVimPendingLabel, 0);
  m_statusVimModeLabel = new QLabel(bar); m_statusVimModeLabel->setObjectName(QStringLiteral("statusVimModePill"));
  m_statusVimModeLabel->setVisible(false); bar->addPermanentWidget(m_statusVimModeLabel, 0);

  m_statusDiagnosticsBtn = new QToolButton(bar);
  m_statusDiagnosticsBtn->setObjectName(QStringLiteral("statusCodeDiagnosticsPill"));
  m_statusDiagnosticsBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_statusDiagnosticsBtn->setIconSize(QSize(13, 13));
  m_statusDiagnosticsBtn->setCursor(Qt::PointingHandCursor);
  m_statusDiagnosticsBtn->setFocusPolicy(Qt::NoFocus);
  connect(m_statusDiagnosticsBtn, &QToolButton::clicked, this, &MainWindow::toggleCodeDiagnosticsPanel);
  bar->addPermanentWidget(m_statusDiagnosticsBtn, 0);

  m_statusGitBranchLabel = new QLabel(bar); m_statusGitBranchLabel->setObjectName(QStringLiteral("cutterStatusGitBranch"));
  m_statusGitBranchLabel->setAlignment(Qt::AlignVCenter | Qt::AlignRight);
  m_statusGitBranchLabel->setVisible(false); bar->addPermanentWidget(m_statusGitBranchLabel, 0);

  m_gitBranchProbe = new gridlock::core::utils::WorkspaceGitBranchProbe(this);
  connect(m_gitBranchProbe, &gridlock::core::utils::WorkspaceGitBranchProbe::branchChanged,
          this, &MainWindow::updateGitBranchStatusBadge);
  syncVcsStatusConfig();
  m_gitBranchProbe->setWorkspaceRoot(m_activeWorkspaceDir.isEmpty() ? QDir::currentPath() : m_activeWorkspaceDir);

  updateStatusTelemetry(m_currentSeekOrPc, m_currentTargetState);
  updateVimStatusIndicator();
  updateCodeDiagnosticsUi();
}

/** @brief Returns true if backward address history traversal is possible. */
bool MainWindow::canNavigateBack() const { return m_seekHistoryIndex > 0; }

/** @brief Returns true if forward address history traversal is possible. */
bool MainWindow::canNavigateForward() const {
  return m_seekHistoryIndex >= 0 && m_seekHistoryIndex + 1 < m_seekHistory.size();
}

/** @brief Synchronizes enabled/disabled state of toolbar navigation buttons. */
void MainWindow::updateNavigationButtons() {
  if (m_navBackBtn) m_navBackBtn->setEnabled(canNavigateBack());
  if (m_navForwardBtn) m_navForwardBtn->setEnabled(canNavigateForward());
}

/** @brief Navigates backward in the address seek history stack. */
bool MainWindow::navigateBack() {
  if (!canNavigateBack()) return false;
  --m_seekHistoryIndex;
  m_isNavigatingHistory = true;
  const bool ok = seekToAddressOrExpression(m_seekHistory.at(m_seekHistoryIndex));
  m_isNavigatingHistory = false;
  updateNavigationButtons();
  return ok;
}

/** @brief Navigates forward in the address seek history stack. */
bool MainWindow::navigateForward() {
  if (!canNavigateForward()) return false;
  ++m_seekHistoryIndex;
  m_isNavigatingHistory = true;
  const bool ok = seekToAddressOrExpression(m_seekHistory.at(m_seekHistoryIndex));
  m_isNavigatingHistory = false;
  updateNavigationButtons();
  return ok;
}

/** @brief Returns the ordered list of bottom tool-window icon rail group identifiers. */
QStringList MainWindow::bottomToolGroups() const {
  return {QStringLiteral("Build"), QStringLiteral("Debug"), QStringLiteral("MPI"),
          QStringLiteral("Threading"), QStringLiteral("Terminal"), QStringLiteral("Git"),
          QStringLiteral("Docs")};
}

/** @brief Maps a BottomConsoleTabs index to its parent tool-window rail group name. */
QString MainWindow::bottomToolGroupForTabIndex(int tabIndex) const {
  if (!m_bottomTabs || tabIndex < 0 || tabIndex >= m_bottomTabs->count()) return {};
  const QWidget* page = m_bottomTabs->widget(tabIndex);
  if (const QString lazyGroup = effectiveTabToolGroup(page); !lazyGroup.isEmpty()) return lazyGroup;
  if (page == m_terminalDock) return QStringLiteral("Terminal");
  if (page == m_gitDockWidget ||
      (page && page->objectName() == QStringLiteral("GitDockWidget"))) {
    return QStringLiteral("Git");
  }
  if (page == m_referenceManualWidget || page == m_spackManager) {
    return QStringLiteral("Docs");
  }
  if (page == m_openMpInspectorWidget || page == m_osThreadsView) return QStringLiteral("Threading");
  if (page == m_mpiDiagnosticsWidget) return QStringLiteral("MPI");
  if (page == m_buildDiagnosticsDock || page == m_codeDiagnosticsPanel || page == m_findInFilesDock ||
      (page && (page->objectName() == QStringLiteral("BuildDiagnosticsDock") ||
                page->objectName() == QStringLiteral("CodeDiagnosticsDock") ||
                page->objectName() == QStringLiteral("FindInFilesDock") ||
                page->objectName() == QStringLiteral("ProgramOutputDock")))) {
    return QStringLiteral("Build");
  }
  if (page == m_gdbConsoleWidget || page == m_memView || page == m_expressionEvaluatorWidget ||
      (page && (page->objectName() == QStringLiteral("GdbConsoleWidget") ||
                page->objectName() == QStringLiteral("MemViewDock") ||
                page->objectName() == QStringLiteral("ExpressionEvaluatorDock")))) {
    return QStringLiteral("Debug");
  }
  const QString title = m_bottomTabs->tabText(tabIndex);
  if (title.contains(QStringLiteral("Terminal"), Qt::CaseInsensitive)) return QStringLiteral("Terminal");
  if (title.compare(QStringLiteral("Git"), Qt::CaseInsensitive) == 0) return QStringLiteral("Git");
  if (title.contains(QStringLiteral("Reference"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Package"), Qt::CaseInsensitive)) {
    return QStringLiteral("Docs");
  }
  if (title.contains(QStringLiteral("OpenMP"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Thread"), Qt::CaseInsensitive)) return QStringLiteral("Threading");
  if (title.contains(QStringLiteral("MPI"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("HPC"), Qt::CaseInsensitive)) return QStringLiteral("MPI");
  if (title.contains(QStringLiteral("Build"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Code Diagnostics"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Find in Files"), Qt::CaseInsensitive) ||
      title.contains(QStringLiteral("Program Output"), Qt::CaseInsensitive)) {
    return QStringLiteral("Build");
  }
  return QStringLiteral("Debug");
}

/**
 * @brief Updates the Build tab title inside BottomConsoleTabs with live error/warning count badge.
 */
void MainWindow::updateBuildTabTitle() {
  if (!m_bottomTabs || !m_buildDiagnosticsDock) return;
  const int idx = m_bottomTabs->indexOf(m_buildDiagnosticsDock);
  if (idx < 0) return;
  const int total = m_buildDiagnosticsDock->errorCount() + m_buildDiagnosticsDock->warningCount();
  m_bottomTabs->setTabText(idx, total > 0 ? tr("Build (%1)").arg(total) : tr("Build"));
}

/**
 * @brief Synchronizes the bottom tool rail button state with the specified tab index.
 * @param tabIndex Selected tab index in m_bottomTabs.
 */
void MainWindow::syncBottomToolRailToTab(int tabIndex) {
  const QString grp = bottomToolGroupForTabIndex(tabIndex);
  if (!grp.isEmpty() && grp != m_activeBottomToolGroup) {
    selectBottomToolGroup(grp);
  }
}

/**
 * @brief Resolves a monitor hint string to an active QScreen display.
 * @param monitorHint Substring match for screen name, manufacturer, or geometry.
 * @return Matched QScreen pointer or primaryScreen() fallback.
 */
QScreen* MainWindow::resolvePreferredScreen(const QString& monitorHint) const {
  const QList<QScreen*> screens = QGuiApplication::screens();
  if (screens.isEmpty()) return nullptr;
  const QString hint = monitorHint.trimmed();
  if (hint.isEmpty()) return QGuiApplication::primaryScreen();
  for (QScreen* scr : screens) {
    if (!scr) continue;
    const QRect geom = scr->geometry();
    const QSizeF phys = scr->physicalSize();
    const int diagInches = qRound(std::hypot(phys.width(), phys.height()) / 25.4);
    const QString meta = QString("%1 %2 %3 %4x%5 %6\" %6in")
                             .arg(scr->name(), scr->model(), scr->manufacturer())
                             .arg(geom.width()).arg(geom.height()).arg(diagInches);
    if (meta.contains(hint, Qt::CaseInsensitive)) return scr;
  }
  return QGuiApplication::primaryScreen();
}

/**
 * @brief Moves and routes window placement to a preferred secondary monitor.
 * @param monitorHint Display descriptor query string.
 * @param openUnfocused Whether window should remain unfocused on launch.
 */
void MainWindow::applyPreferredScreenRouting(const QString& monitorHint, bool openUnfocused) {
  m_preferredMonitorHint = monitorHint.trimmed();
  if (m_preferredMonitorHint.isEmpty()) { setAttribute(Qt::WA_ShowWithoutActivating, false); return; }
  setAttribute(Qt::WA_ShowWithoutActivating, openUnfocused);
  if (QScreen* target = resolvePreferredScreen(m_preferredMonitorHint)) {
    if (target != QGuiApplication::primaryScreen()) {
      setScreen(target);
      if (windowHandle()) windowHandle()->setScreen(target);
      move(target->availableGeometry().topLeft());
    }
  }
}

/** @brief Updates automatic `Stop at main()` launch behavior and syncs `#launchOptionsStopAtMainCheck`. */
void MainWindow::setStopAtMainOnLaunch(bool enabled) {
  m_stopAtMainOnLaunch = enabled; m_stopAtMainExplicit = true; m_sessionRestoredEmptyBps = false;
  if (m_launchOptionsStopAtMainCheck) { QSignalBlocker b(m_launchOptionsStopAtMainCheck); m_launchOptionsStopAtMainCheck->setChecked(enabled); }
  QSettings s(QStringLiteral("gridlock"), QStringLiteral("gridlock")); s.setValue(QStringLiteral("debugger/stopOnEntry"), enabled);
}

/** @brief Applies CLI `<binary_or_workspace_dir>` and `-- <program_args...>` into the active workspace and `ProjectSettings`. */
bool MainWindow::applyCliLaunchOptions(const QString& targetPath, const QStringList& programArgs) {
  bool ok = false; const QString rawTarget = targetPath.trimmed(); QString resolvedFile;
  if (!rawTarget.isEmpty()) {
    const QFileInfo rawFi(rawTarget); const QFileInfo fi(rawFi.exists() ? rawFi.absoluteFilePath() : resolveWorkspacePath(rawTarget));
    if (fi.exists() && fi.isDir()) { ok = switchWorkspaceDirectory(fi.absoluteFilePath()); }
    else if (fi.exists() && fi.isFile()) {
      resolvedFile = fi.absoluteFilePath(); QDir wsDir = fi.dir();
      if (wsDir.dirName().startsWith(QStringLiteral("build"), Qt::CaseInsensitive)) wsDir.cdUp();
      if (wsDir.exists() && m_activeWorkspaceDir != wsDir.absolutePath()) switchWorkspaceDirectory(wsDir.absolutePath());
      if (m_targetSelector && !selectTargetByName(resolvedFile)) {
        const QString lbl = QStringLiteral("%1 (%2)").arg(fi.fileName(), fi.suffix().isEmpty() ? QStringLiteral("ELF") : QStringLiteral("Source"));
        m_targetSelector->blockSignals(true); m_targetSelector->insertItem(0, lbl, resolvedFile); m_targetSelector->blockSignals(false);
        selectTargetByName(resolvedFile);
      }
      gridlock::core::ConfigManager::instance().recordRecentSession(resolvedFile);
      ok = true;
    }
  }
  if (!programArgs.isEmpty() || !resolvedFile.isEmpty()) {
    QStringList qArgs; for (const QString& t : programArgs) { QString e = t; if (t.isEmpty() || t.contains(QLatin1Char(' ')) || t.contains(QLatin1Char('"'))) { e.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\"")); qArgs << QStringLiteral("\"%1\"").arg(e); } else qArgs << t; }
    auto& cfg = gridlock::core::ConfigManager::instance(); auto ps = cfg.loadProjectSettings();
    if (!resolvedFile.isEmpty()) ps.targetBinary = activeTargetBinaryPath().toStdString();
    if (!programArgs.isEmpty()) { ps.targetArguments = qArgs.join(QLatin1Char(' ')); ps.programArguments = ps.targetArguments.toStdString(); }
    cfg.saveProjectSettings(ps);
    if (!programArgs.isEmpty() && m_launchOptionsArgsEdit) { QSignalBlocker b(m_launchOptionsArgsEdit); m_launchOptionsArgsEdit->setText(ps.targetArguments); }
    syncCoordinatorWithConfig(); ok = true;
  }
  return ok;
}

/** @brief Launches a multi-rank MPI debugging session through the unified `startTargetWorkflow()` pipeline. */
void MainWindow::startDebuggingSession(const QString &binaryPath, int ranks) {
  m_sessionRestoredEmptyBps = false;
  if (ranks > 0 && m_rankCountSpin) { m_rankCountSpin->setValue(std::clamp(ranks, 1, 256)); }
  const QString resolvedBin = binaryPath.trimmed().isEmpty() ? QString() : resolveWorkspacePath(binaryPath.trimmed());
  if (!resolvedBin.isEmpty() && QFileInfo::exists(resolvedBin) && QFileInfo(resolvedBin).isFile()) {
    m_previewFixtureOnly = false;
    auto &cfg = gridlock::core::ConfigManager::instance(); auto ps = cfg.loadProjectSettings();
    ps.targetBinary = resolvedBin.toStdString(); if (ranks > 0) ps.mpiRanks = ranks; cfg.saveProjectSettings(ps);
    if (m_targetSelector && !selectTargetByName(resolvedBin)) {
      m_targetSelector->blockSignals(true); m_targetSelector->insertItem(0, QStringLiteral("%1 (ELF)").arg(QFileInfo(resolvedBin).fileName()), resolvedBin); m_targetSelector->blockSignals(false);
      selectTargetByName(resolvedBin);
    }
  }
  startTargetWorkflow();
  updateDebugToolbarState();
}
/** @brief Builds the Program Output bottom tab with read-only launch command banner and batched stdout view. */
QWidget* MainWindow::createProgramOutputTab() {
  auto* page = new QWidget(m_bottomTabs); page->setObjectName(QStringLiteral("ProgramOutputDock")); auto* lay = new QVBoxLayout(page); lay->setContentsMargins(0, 0, 0, 0); lay->setSpacing(0);
  const int barMinH = (std::max)(28, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 10);
  auto* bar = new QWidget(page); bar->setMinimumHeight(barMinH); auto* hb = new QHBoxLayout(bar); hb->setContentsMargins(6, 2, 6, 2); hb->setSpacing(6);
  m_programLaunchCommandEdit = new QLineEdit(bar); m_programLaunchCommandEdit->setObjectName(QStringLiteral("programLaunchCommandEdit")); m_programLaunchCommandEdit->setReadOnly(true);
  m_programLaunchCommandEdit->setToolTip(tr("Resolved MPI / debugger launch command for the current session"));
  auto* copyBtn = new QPushButton(tr("Copy Cmd"), bar); copyBtn->setObjectName(QStringLiteral("programOutputCopyCmdBtn")); copyBtn->setToolTip(tr("Copy launch command to clipboard"));
  auto* clearBtn = new QPushButton(tr("Clear"), bar); clearBtn->setObjectName(QStringLiteral("programOutputClearBtn")); clearBtn->setToolTip(tr("Clear program output log"));
  m_programOutputRankFilter = new QComboBox(bar); m_programOutputRankFilter->addItem(QStringLiteral("All Ranks"), -1); m_programOutputRankFilter->setToolTip(tr("Filter program stdout/stderr by MPI rank"));
  hb->addWidget(new QLabel(tr("CMD:"), bar)); hb->addWidget(m_programLaunchCommandEdit, 1); hb->addWidget(copyBtn); hb->addWidget(m_programOutputRankFilter); hb->addWidget(clearBtn);
  m_programOutputView = new QPlainTextEdit(page); m_programOutputView->setObjectName(QStringLiteral("programOutputView")); m_programOutputView->setReadOnly(true);
  // Disable undo/redo and wrapping and coalesce burst inserts at 60 FPS so 8-rank stdout never jitters.
  m_programOutputView->setUndoRedoEnabled(false); m_programOutputView->setMaximumBlockCount(10000); m_programOutputView->setWordWrapMode(QTextOption::NoWrap); m_programOutputView->setFont(gridlock::core::ThemeManager::codeFont());
  m_programOutputFlushTimer = new QTimer(this); m_programOutputFlushTimer->setSingleShot(true); m_programOutputFlushTimer->setInterval(16);
  connect(m_programOutputFlushTimer, &QTimer::timeout, this, &MainWindow::flushProgramOutputBatch);
  connect(copyBtn, &QPushButton::clicked, this, [this]() { if (m_programLaunchCommandEdit) QApplication::clipboard()->setText(m_programLaunchCommandEdit->text()); });
  connect(clearBtn, &QPushButton::clicked, this, [this]() { m_programOutputLines.clear(); m_pendingProgramOutputBatch.clear(); if (m_programOutputFlushTimer) m_programOutputFlushTimer->stop(); if (m_programOutputView) m_programOutputView->clear(); });
  // Rebuild filtered viewport in one pass while preserving user scroll position when scrolled up.
  connect(m_programOutputRankFilter, &QComboBox::currentIndexChanged, this, [this]() {
    if (!m_programOutputView || !m_programOutputRankFilter) return;
    if (m_programOutputFlushTimer) m_programOutputFlushTimer->stop();
    m_pendingProgramOutputBatch.clear(); QStringList match; const int w = m_programOutputRankFilter->currentData().toInt();
    for (const auto& e : m_programOutputLines) if (w < 0 || e.first == w) match << e.second;
    QScrollBar* sb = m_programOutputView->verticalScrollBar(); const int pv = sb ? sb->value() : 0; const bool stick = sb && (pv >= sb->maximum() - 8);
    m_programOutputView->setUpdatesEnabled(false); m_programOutputView->setPlainText(match.join(QLatin1Char('\n')));
    m_programOutputView->setUpdatesEnabled(true); if (sb) sb->setValue(stick ? sb->maximum() : pv);
  });
  lay->addWidget(bar); lay->addWidget(m_programOutputView, 1); return page;
}
/** @brief Clears buffered Program Output and populates the rank filter for a new launch. */
void MainWindow::syncProgramOutputForLaunch(int rankCount) {
  m_programOutputLines.clear(); m_pendingProgramOutputBatch.clear(); if (m_programOutputFlushTimer) m_programOutputFlushTimer->stop(); if (m_programOutputView) m_programOutputView->clear();
  if (m_programLaunchCommandEdit && m_coordinator) m_programLaunchCommandEdit->setText(m_coordinator->lastLaunchCommandSummary());
  if (!m_programOutputRankFilter) return;
  m_programOutputRankFilter->blockSignals(true); m_programOutputRankFilter->clear(); m_programOutputRankFilter->addItem(QStringLiteral("All Ranks"), -1);
  for (int r = 0; r < (std::max)(1, rankCount); ++r) { m_programOutputRankFilter->addItem(QStringLiteral("Rank %1").arg(r), r); } m_programOutputRankFilter->blockSignals(false);
  m_programOutputRankFilter->setVisible(rankCount > 1);
}
/** @brief Queues one or more cleaned rank stdout/stderr lines and arms the 16ms coalescing timer. */
void MainWindow::appendProgramOutput(int rank, const QString& text, bool isError) {
  const QString sanitized = gridlock::core::utils::WorkspaceSecurityGuard::sanitizeProcessOutput(text);
  const int filterRank = m_programOutputRankFilter ? m_programOutputRankFilter->currentData().toInt() : -1; bool queued = false;
  for (const QString& ln : sanitized.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QString clean = ln.trimmed(); if (clean.isEmpty()) continue;
    const QString fmt = (rank < 0)
                            ? (clean.startsWith(QLatin1Char('[')) ? clean : QStringLiteral("[Diagnostics] %1").arg(clean))
                            : QStringLiteral("[Rank %1%2] %3").arg(rank).arg(isError ? QStringLiteral(" stderr") : QString()).arg(clean);
    m_programOutputLines.append(std::make_pair(rank, fmt));
    if (m_programOutputView && (filterRank < 0 || rank < 0 || filterRank == rank)) { m_pendingProgramOutputBatch.append(fmt); queued = true; }
  }
  // Cap retained line history and start the single-shot 60 FPS flush timer once per burst.
  if (m_programOutputLines.size() > 12000) m_programOutputLines.remove(0, m_programOutputLines.size() - 10000);
  if (queued && m_programOutputFlushTimer && !m_programOutputFlushTimer->isActive()) m_programOutputFlushTimer->start();
}
/** @brief Flushes pending Program Output lines in a single cursor insert while preserving scroll position. */
void MainWindow::flushProgramOutputBatch() {
  if (m_programOutputFlushTimer) m_programOutputFlushTimer->stop();
  if (!m_programOutputView || m_pendingProgramOutputBatch.isEmpty()) return;
  QScrollBar* sb = m_programOutputView->verticalScrollBar(); const int pv = sb ? sb->value() : 0; const bool stick = sb && (pv >= sb->maximum() - 8);
  const QString batch = m_pendingProgramOutputBatch.join(QLatin1Char('\n')); m_pendingProgramOutputBatch.clear();
  // Lock repaint during cursor insertion and keep scrolled-up viewport offsets pinned.
  m_programOutputView->setUpdatesEnabled(false); QTextCursor cur(m_programOutputView->document()); cur.movePosition(QTextCursor::End);
  cur.insertText(m_programOutputView->document()->isEmpty() ? batch : (QLatin1Char('\n') + batch));
  m_programOutputView->setUpdatesEnabled(true); if (sb) sb->setValue(stick ? sb->maximum() : pv);
}

void MainWindow::setVulkanInstance([[maybe_unused]] QVulkanInstance *inst) {}

}  // namespace gridlock::ui

