/**
 * @file MainWindowPanelVisibility.cpp
 * @brief Dock/disassembly/bottom-tab visibility state, bottom tool-rail group choreography,
 *        layout state persistence, and Suckless ZEN Editing Mode snapshot/restore for `MainWindow`.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../EditorTabManager.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../../include/gridlock/plugin_api.h"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QMenuBar>
#include <QPointer>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>

#include <algorithm>

namespace gridlock::ui {

namespace {

bool isDockObscuredInTabGroup(const MainWindow* mw, const QDockWidget* dock) {
  if (!mw || !dock) return false;
  const QList<QDockWidget*> tabSiblings = mw->tabifiedDockWidgets(const_cast<QDockWidget*>(dock));
  if (tabSiblings.isEmpty()) return false;
  bool hasVisibleSibling = false;
  for (const QDockWidget* sib : tabSiblings) {
    if (sib && sib != dock && !sib->isHidden() && sib->isVisibleTo(mw) && !mw->isDockFloating(sib)) {
      hasVisibleSibling = true;
      break;
    }
  }
  if (!hasVisibleSibling) return false;

  const quintptr targetPtr = reinterpret_cast<quintptr>(dock);
  const QString targetTitle = dock->windowTitle().trimmed();
  const auto tabMatchesDock = [targetPtr, &targetTitle](const QTabBar* tb, int idx) {
    if (!tb || idx < 0 || idx >= tb->count()) return false;
    const quintptr rawPtr = tb->tabData(idx).value<quintptr>();
    if (rawPtr != 0) return rawPtr == targetPtr;
    if (targetTitle.isEmpty()) return false;
    QString cleanLabel = tb->tabText(idx);
    cleanLabel.remove(QLatin1Char('&'));
    return cleanLabel.trimmed().compare(targetTitle, Qt::CaseInsensitive) == 0;
  };

  const QList<QTabBar*> directBars = mw->findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly);
  for (QTabBar* tb : directBars) {
    if (!tb || tb->isHidden() || tb->count() == 0) continue;
    bool containsGroup = false;
    for (int i = 0; i < tb->count(); ++i) {
      if (tabMatchesDock(tb, i)) {
        containsGroup = true;
        break;
      }
    }
    if (containsGroup) {
      return !tabMatchesDock(tb, tb->currentIndex());
    }
  }
  return false;
}

}  // namespace

bool MainWindow::isDockTrulyVisible(const QDockWidget* dock) const {
  if (!dock || dock->isHidden()) {
    return false;
  }
  if (isDockFloating(dock)) {
    return !dock->isHidden();
  }
  if (!dock->isVisibleTo(this)) {
    return false;
  }
  return !isDockObscuredInTabGroup(this, dock);
}

bool MainWindow::isDisassemblyPanelTrulyVisible() const {
  if (m_state->zen.editorViewMode == EditorViewMode::SourceOnly && !m_state->zen.disassemblySplitPinned) {
    return false;
  }
  if (!m_state->chrome.disassemblyView || m_state->chrome.disassemblyView->isHidden() || !m_state->chrome.disassemblyView->isVisibleTo(this)) {
    return false;
  }
  if (const auto* masterSplitter = findChild<const QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
      masterSplitter && masterSplitter->count() >= 2 && masterSplitter->width() > 0) {
    const QList<int> sizes = masterSplitter->sizes();
    if (sizes.size() >= 2 && sizes[1] <= 0) {
      return false;
    }
  }
  return true;
}

void MainWindow::syncBottomRailVisibility() {
  if (!m_state->chrome.bottomTabs || m_state->chrome.bottomRailButtons.isEmpty()) return;
  for (auto it = m_state->chrome.bottomRailButtons.cbegin(); it != m_state->chrome.bottomRailButtons.cend(); ++it) {
    const QString& groupId = it.key();
    QToolButton* btn = it.value();
    if (!btn) continue;
    bool hasEnabledTab = false;
    for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
      const QString objName = effectiveTabObjectName(m_state->chrome.bottomTabs->widget(i));
      if (bottomToolGroupForTabIndex(i) == groupId && !objName.isEmpty() &&
          !m_state->zen.hiddenBottomTabs.contains(objName)) {
        hasEnabledTab = true;
        break;
      }
    }
    btn->setVisible(hasEnabledTab);
  }
}

void MainWindow::selectBottomToolGroup(const QString& groupName) {
  if (!m_state->chrome.bottomTabs || m_state->zen.syncingBottomToolGroup) return;
  QString resolvedGroup;
  for (const QString& g : bottomToolGroups()) {
    if (g.compare(groupName.trimmed(), Qt::CaseInsensitive) == 0) { resolvedGroup = g; break; }
  }
  if (resolvedGroup.isEmpty()) return;

  m_state->zen.syncingBottomToolGroup = true;
  m_state->zen.activeBottomToolGroup = resolvedGroup;

  for (auto it = m_state->chrome.bottomRailButtons.cbegin(); it != m_state->chrome.bottomRailButtons.cend(); ++it) {
    if (it.value()) {
      QSignalBlocker blocker(it.value());
      it.value()->setChecked(it.key() == resolvedGroup);
    }
  }

  int firstTabInGroup = -1;
  for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
    const QString objName = effectiveTabObjectName(m_state->chrome.bottomTabs->widget(i));
    const bool match = (bottomToolGroupForTabIndex(i) == resolvedGroup) &&
                       !m_state->zen.hiddenBottomTabs.contains(objName);
    m_state->chrome.bottomTabs->setTabVisible(i, match);
    if (match && firstTabInGroup < 0) firstTabInGroup = i;
  }
  const int curIdx = m_state->chrome.bottomTabs->currentIndex();
  if (firstTabInGroup >= 0 &&
      (bottomToolGroupForTabIndex(curIdx) != resolvedGroup || !m_state->chrome.bottomTabs->isTabVisible(curIdx))) {
    m_state->chrome.bottomTabs->setCurrentIndex(firstTabInGroup);
  }
  m_state->zen.syncingBottomToolGroup = false;
}

void MainWindow::activateBottomTab(QWidget* page) {
  if (!m_state->chrome.bottomTabs || !page) return;
  int idx = m_state->chrome.bottomTabs->indexOf(page);
  if (idx < 0) return;
  page = materializeBottomTabAt(idx);
  if (!page) return;
  idx = m_state->chrome.bottomTabs->indexOf(page);
  if (idx < 0) return;
  if (auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
    bottomContainer->show();
  }
  if (auto* mainVertSplitter = findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
      mainVertSplitter && mainVertSplitter->count() >= 2) {
    const QList<int> sizes = mainVertSplitter->sizes();
    const int bottomH = sizes.value(1);
    if (bottomH < 180) {
      const int totalH = (std::max)(mainVertSplitter->height(), sizes.value(0) + bottomH);
      const int targetBottom = (std::max)(260, totalH * 32 / 100);
      const int targetTop = (std::max)(240, totalH - targetBottom);
      mainVertSplitter->setSizes({targetTop, targetBottom});
    }
  }
  const QString targetObj = effectiveTabObjectName(page);
  if (!targetObj.isEmpty()) m_state->zen.hiddenBottomTabs.remove(targetObj);
  const QString grp = bottomToolGroupForTabIndex(idx);
  if (!grp.isEmpty()) selectBottomToolGroup(grp);
  m_state->chrome.bottomTabs->setTabVisible(idx, true);
  m_state->chrome.bottomTabs->setCurrentWidget(page);
  syncBottomRailVisibility();
  syncViewMenuCheckStates();
}

void MainWindow::setOpenMpInspectorDockVisible(bool visible) {
  setBottomTabVisibleByName(QStringLiteral("OsThreadsView"), QStringLiteral("Threading"), visible);
  setBottomTabVisibleByName(QStringLiteral("OpenMpInspectorWidget"), QStringLiteral("Threading"), visible);
  QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("MainWindow/OpenMpInspectorVisible"), visible);
  syncViewMenuCheckStates();
}

bool MainWindow::isBottomTabCurrentlyShown(const QString& targetObjName) const {
  const auto* bottomContainer = findChild<const QWidget*>(QStringLiteral("bottomDockContainer"));
  if (targetObjName.isEmpty() || !m_state->chrome.bottomTabs || !bottomContainer ||
      bottomContainer->isHidden() || !bottomContainer->isVisibleTo(this)) {
    return false;
  }
  if (const auto* mainVertSplitter = findChild<const QSplitter*>(QStringLiteral("MainVerticalSplitter"));
      mainVertSplitter && mainVertSplitter->count() >= 2 && mainVertSplitter->height() > 0) {
    const QList<int> sizes = mainVertSplitter->sizes();
    if (sizes.size() >= 2 && sizes[1] <= 0) {
      return false;
    }
  }
  if (m_state->zen.hiddenBottomTabs.contains(targetObjName)) {
    return false;
  }
  for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
    if (effectiveTabObjectName(m_state->chrome.bottomTabs->widget(i)) == targetObjName) {
      const QString grp = bottomToolGroupForTabIndex(i);
      if (!grp.isEmpty() && grp == m_state->zen.activeBottomToolGroup && !m_state->chrome.bottomTabs->isTabVisible(i)) {
        return false;
      }
      return true;
    }
  }
  return false;
}

void MainWindow::setBottomTabVisibleByName(const QString& targetObjName,
                                           const QString& group,
                                           bool visible) {
  auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
  if (targetObjName.isEmpty() || !m_state->chrome.bottomTabs) return;

  if (visible) {
    m_state->zen.hiddenBottomTabs.remove(targetObjName);
    QWidget* page = materializeBottomTabByName(targetObjName);
    if (!page) {
      for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
        if (effectiveTabObjectName(m_state->chrome.bottomTabs->widget(i)) == targetObjName) {
          page = m_state->chrome.bottomTabs->widget(i);
          break;
        }
      }
    }
    if (bottomContainer) bottomContainer->setVisible(true);
    if (!group.isEmpty()) selectBottomToolGroup(group);
    if (page) {
      activateBottomTab(page);
    }
    syncBottomRailVisibility();
    syncViewMenuCheckStates();
    return;
  }

  // Hide ONLY this single bottom tab; keep bottom workspace open while any other tab remains open.
  m_state->zen.hiddenBottomTabs.insert(targetObjName);
  int hiddenIdx = -1;
  for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
    if (effectiveTabObjectName(m_state->chrome.bottomTabs->widget(i)) == targetObjName) {
      hiddenIdx = i;
      m_state->chrome.bottomTabs->setTabVisible(i, false);
      break;
    }
  }
  syncBottomRailVisibility();

  // 1. Prefer an adjacent already-visible tab in the current bottom rail group.
  int fallbackIdx = -1;
  for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
    if (i != hiddenIdx && m_state->chrome.bottomTabs->isTabVisible(i)) {
      fallbackIdx = i;
      break;
    }
  }
  if (fallbackIdx >= 0) {
    m_state->chrome.bottomTabs->setCurrentIndex(fallbackIdx);
    syncViewMenuCheckStates();
    return;
  }

  // 2. Otherwise switch to any remaining non-hidden tab in another rail group.
  for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
    const QString obj = effectiveTabObjectName(m_state->chrome.bottomTabs->widget(i));
    if (!obj.isEmpty() && !m_state->zen.hiddenBottomTabs.contains(obj)) {
      const QString otherGrp = bottomToolGroupForTabIndex(i);
      if (!otherGrp.isEmpty()) selectBottomToolGroup(otherGrp);
      m_state->chrome.bottomTabs->setTabVisible(i, true);
      m_state->chrome.bottomTabs->setCurrentIndex(i);
      syncBottomRailVisibility();
      syncViewMenuCheckStates();
      return;
    }
  }

  // 3. Only collapse the outer bottom workspace container when zero bottom tabs remain open.
  if (bottomContainer) bottomContainer->setVisible(false);
  syncViewMenuCheckStates();
}

void MainWindow::showActiveSessionPanels() {
  m_state->zen.hiddenBottomTabs.clear();
  const bool multiRank = (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 1) ||
                         (configuredRankCount() > 1);
  if (auto* varsDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"))) {
    varsDock->setVisible(true);
    varsDock->raise();
  }
  if (auto* csDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
    csDock->setVisible(true);
    csDock->raise();
  }
  if (auto* bpDock = findChild<QDockWidget*>(QStringLiteral("BreakpointsDock"))) {
    bpDock->setVisible(true);
  }
  if (auto* rackDock = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"))) {
    rackDock->setVisible(multiRank);
  }
  if (auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
    bottomContainer->setVisible(true);
  }
  syncBottomRailVisibility();
  if (multiRank) {
    if (auto* mpi = ensureMpiDiagnosticsWidget()) {
      selectBottomToolGroup(QStringLiteral("MPI"));
      activateBottomTab(mpi);
    }
  } else if (auto* gdb = ensureGdbConsoleWidget()) {
    selectBottomToolGroup(QStringLiteral("Debug"));
    activateBottomTab(gdb);
  }
  syncViewMenuCheckStates();
}

void MainWindow::persistWindowLayoutState() const {
  QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  settings.setValue(QStringLiteral("MainWindow/Geometry_v9"), saveGeometry());
  settings.setValue(QStringLiteral("MainWindow/State_v9"), saveState());
  settings.setValue(QStringLiteral("MainWindow/Perspective_v9"),
                    workspacePerspectiveToString(m_state->zen.workspacePerspective));
  settings.setValue(QStringLiteral("MainWindow/DisassemblySplitPinned_v9"), m_state->zen.disassemblySplitPinned);
  const int disOri = !m_state->zen.disassemblySplitOrientationOverride.has_value()
                         ? 0
                         : (*m_state->zen.disassemblySplitOrientationOverride == Qt::Horizontal ? 1 : 2);
  settings.setValue(QStringLiteral("MainWindow/DisassemblySplitOrientation_v9"), disOri);
  settings.setValue(QStringLiteral("MainWindow/BottomRailGroup_v9"), m_state->zen.activeBottomToolGroup);
  const auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
  QString activeBottomTabObj;
  if (m_state->chrome.bottomTabs && m_state->chrome.bottomTabs->currentWidget() &&
      (!bottomContainer || !bottomContainer->isHidden())) {
    const QString candidate = effectiveTabObjectName(m_state->chrome.bottomTabs->currentWidget());
    if (!m_state->zen.hiddenBottomTabs.contains(candidate)) {
      activeBottomTabObj = candidate;
    }
  }
  settings.setValue(QStringLiteral("MainWindow/BottomActiveTab_v9"), activeBottomTabObj);
  QStringList hiddenTabs(m_state->zen.hiddenBottomTabs.cbegin(), m_state->zen.hiddenBottomTabs.cend());
  hiddenTabs.sort();
  settings.setValue(QStringLiteral("MainWindow/HiddenBottomTabs_v9"), hiddenTabs);

  QStringList floatingDocks;
  for (QDockWidget* dock : findChildren<QDockWidget*>()) {
    if (!dock || dock->objectName().isEmpty() ||
        dock->objectName() == QLatin1String("ExecutionControlDock")) {
      continue;
    }
    if (!dock->isHidden() && isDockFloating(dock)) {
      floatingDocks.append(dock->objectName());
      settings.setValue(QStringLiteral("MainWindow/FloatingDockRect_v9_") + dock->objectName(),
                        dock->geometry());
    } else {
      settings.remove(QStringLiteral("MainWindow/FloatingDockRect_v9_") + dock->objectName());
    }
  }
  settings.setValue(QStringLiteral("MainWindow/FloatingDocks_v9"), floatingDocks);
  for (auto* splitter : findChildren<QSplitter*>()) {
    if (!splitter->objectName().isEmpty()) {
      settings.setValue(QStringLiteral("MainWindow/Splitter_v9_") + splitter->objectName(),
                        splitter->saveState());
    }
  }
  settings.sync();
}

void MainWindow::setZenMode(bool enabled) {
  if (enabled == m_state->zen.zenModeActive) return;

  if (enabled) {
    // 1. Snapshot complete pre-ZEN layout, view mode, and chrome state before modifying anything.
    m_state->zen.zenSavedWindowState = saveState();
    m_state->zen.zenSavedEditorViewMode = m_state->zen.editorViewMode;
    m_state->zen.zenSavedMenuBarVisible = (menuBar() != nullptr) ? !menuBar()->isHidden() : true;
    m_state->zen.zenSavedStatusBarVisible = (statusBar() != nullptr) ? !statusBar()->isHidden() : true;
    m_state->zen.zenSavedStatusWidgetVisibility.clear();
    if (QStatusBar* sb = statusBar()) {
      for (QObject* child : sb->children()) {
        auto* w = qobject_cast<QWidget*>(child);
        if (!w || w == m_state->chrome.statusVimModeLabel || w == m_state->chrome.statusVimPendingLabel || w->inherits("QSizeGrip")) continue;
        m_state->zen.zenSavedStatusWidgetVisibility.append({QPointer<QWidget>(w), !w->isHidden()});
      }
    }
    m_state->zen.zenSavedToolbarVisibility.clear();
    const QList<QToolBar*> toolbars = findChildren<QToolBar*>();
    for (QToolBar* tb : toolbars) {
      if (!tb) continue;
      const QString key = tb->objectName().isEmpty()
                              ? QStringLiteral("toolbar_%1").arg(reinterpret_cast<quintptr>(tb), 0, 16)
                              : tb->objectName();
      m_state->zen.zenSavedToolbarVisibility.insert(key, !tb->isHidden());
    }
    QWidget* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    m_state->zen.zenSavedBottomContainerVisible = bottomContainer ? !bottomContainer->isHidden() : true;
    if (auto* vertSplit = qobject_cast<QSplitter*>(centralWidget())) {
      m_state->zen.zenSavedVerticalSplitterSizes = vertSplit->sizes();
    } else {
      m_state->zen.zenSavedVerticalSplitterSizes.clear();
    }

    // 2. Enforce pure SourceOnly editor layout so DISASM / CFG / Decompiler / Hex panes are hidden.
    applyEditorViewModeInternal(EditorViewMode::SourceOnly, /*preserveAutoAsmBackup=*/true);

    // 3. Hide all toolbars, side/floating docks, bottom workspace/rail, menu bar, and status bar.
    for (QToolBar* tb : toolbars) {
      if (tb) tb->setVisible(false);
    }
    const QList<QDockWidget*> docks = findChildren<QDockWidget*>();
    for (QDockWidget* dock : docks) {
      if (dock) dock->setVisible(false);
    }
    if (bottomContainer) bottomContainer->setVisible(false);
    if (m_state->chrome.bottomToolRail) m_state->chrome.bottomToolRail->setVisible(false);
    if (auto* vertSplit = qobject_cast<QSplitter*>(centralWidget())) {
      vertSplit->setSizes({(std::max)(vertSplit->height(), 600), 0});
    }
    if (menuBar()) menuBar()->setVisible(false);

    m_state->zen.zenModeActive = true;
    syncZenStatusBarVisibility();
    updateVimStatusIndicator();
    const bool hideInlayInZen = gridlock::core::ConfigManager::instance().hideInlayHintsInZenMode();
    if (m_state->chrome.editorTabManager) {
      for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
        if (sv && sv->editorViewport()) sv->editorViewport()->set_inlay_hints_zen_suppressed(hideInlayInZen);
      }
    } else if (SourceCodeView* sv = getSourceCodeView(); sv && sv->editorViewport()) {
      sv->editorViewport()->set_inlay_hints_zen_suppressed(hideInlayInZen);
    }
    if (m_state->chrome.zenModeAction) {
      const QSignalBlocker blocker(m_state->chrome.zenModeAction);
      m_state->chrome.zenModeAction->setChecked(true);
    }
    if (SourceCodeView* sv = getSourceCodeView()) {
      sv->setFocus(Qt::OtherFocusReason);
    }
  } else {
    m_state->zen.zenModeActive = false;
    if (m_state->chrome.editorTabManager) {
      for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
        if (sv && sv->editorViewport()) sv->editorViewport()->set_inlay_hints_zen_suppressed(false);
      }
    } else if (SourceCodeView* sv = getSourceCodeView(); sv && sv->editorViewport()) {
      sv->editorViewport()->set_inlay_hints_zen_suppressed(false);
    }

    // 1. Restore pre-ZEN editor view mode (e.g. SplitSourceAsm, AsmCfgOnly, BinaryHex).
    setEditorViewMode(m_state->zen.zenSavedEditorViewMode);

    // 2. Restore bottom workspace container, rail, and vertical splitter proportions.
    if (QWidget* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
      bottomContainer->setVisible(m_state->zen.zenSavedBottomContainerVisible);
    }
    if (m_state->chrome.bottomToolRail) {
      m_state->chrome.bottomToolRail->setVisible(m_state->zen.zenSavedBottomContainerVisible);
    }
    if (auto* vertSplit = qobject_cast<QSplitter*>(centralWidget());
        vertSplit && !m_state->zen.zenSavedVerticalSplitterSizes.isEmpty()) {
      vertSplit->setSizes(m_state->zen.zenSavedVerticalSplitterSizes);
    }

    // 3. Restore menu bar, status bar, docks, and toolbars.
    if (menuBar()) menuBar()->setVisible(m_state->zen.zenSavedMenuBarVisible);
    for (const auto& entry : m_state->zen.zenSavedStatusWidgetVisibility) {
      if (entry.first) entry.first->setVisible(entry.second);
    }
    m_state->zen.zenSavedStatusWidgetVisibility.clear();
    if (statusBar()) statusBar()->setVisible(m_state->zen.zenSavedStatusBarVisible);
    updateVimStatusIndicator();
    if (!m_state->zen.zenSavedWindowState.isEmpty()) {
      (void)restoreState(m_state->zen.zenSavedWindowState);
    }
    const QList<QToolBar*> toolbars = findChildren<QToolBar*>();
    for (QToolBar* tb : toolbars) {
      if (!tb) continue;
      const QString key = tb->objectName().isEmpty()
                              ? QStringLiteral("toolbar_%1").arg(reinterpret_cast<quintptr>(tb), 0, 16)
                              : tb->objectName();
      if (m_state->zen.zenSavedToolbarVisibility.contains(key)) {
        tb->setVisible(m_state->zen.zenSavedToolbarVisibility.value(key));
      }
    }
    m_state->zen.zenSavedWindowState.clear();
    m_state->zen.zenSavedToolbarVisibility.clear();
    m_state->zen.zenSavedVerticalSplitterSizes.clear();
    if (m_state->chrome.zenModeAction) {
      const QSignalBlocker blocker(m_state->chrome.zenModeAction);
      m_state->chrome.zenModeAction->setChecked(false);
    }
    syncViewMenuCheckStates();
    if (QWidget* fw = QApplication::focusWidget(); !fw || fw->isHidden()) {
      if (SourceCodeView* sv = getSourceCodeView()) {
        sv->setFocus(Qt::OtherFocusReason);
      } else {
        setFocus(Qt::OtherFocusReason);
      }
    }
  }
}

void MainWindow::toggleZenMode() {
  setZenMode(!m_state->zen.zenModeActive);
}

bool MainWindow::shouldEscapeExitZenMode() const {
  if (!m_state->zen.zenModeActive) return false;
  if (QApplication::activePopupWidget() != nullptr ||
      QApplication::activeModalWidget() != nullptr) {
    return false;
  }
  // Do not hijack Escape when an inline find bar or Vim Ex command bar holds focus.
  if (QWidget* fw = QApplication::focusWidget()) {
    for (QWidget* cur = fw; cur != nullptr; cur = cur->parentWidget()) {
      const QString obj = cur->objectName();
      if (obj.contains(QLatin1String("FindBar"), Qt::CaseInsensitive) ||
          obj.contains(QLatin1String("VimEx"), Qt::CaseInsensitive) ||
          cur->inherits("gridlock::ui::InlineFindBar") ||
          cur->inherits("gridlock::ui::VimExCommandBar")) {
        return false;
      }
    }
  }
  // Do not hijack Escape when Vim modal editing is in Insert / Visual / Command sub-state.
  if (const SourceCodeView* sv = getSourceCodeView()) {
    if (sv->isVimModeEnabled() && sv->editorMode() != GRIDLOCK_KEYMAP_MODE_NORMAL) {
      return false;
    }
  }
  return true;
}

void MainWindow::syncZenStatusBarVisibility() {
  if (!m_state->zen.zenModeActive) return;
  QStatusBar* sb = statusBar();
  if (!sb) return;
  SourceCodeView* sv = getSourceCodeView();
  const bool vimEnabled = (sv != nullptr) ? sv->isVimModeEnabled()
                                          : gridlock::core::ConfigManager::instance().vimModeEnabled();
  if (vimEnabled) {
    for (QObject* child : sb->children()) {
      auto* w = qobject_cast<QWidget*>(child);
      if (!w || w == m_state->chrome.statusVimModeLabel || w == m_state->chrome.statusVimPendingLabel || w->inherits("QSizeGrip")) continue;
      w->setVisible(false);
    }
    sb->setVisible(true);
  } else {
    sb->setVisible(false);
  }
}

}  // namespace gridlock::ui
