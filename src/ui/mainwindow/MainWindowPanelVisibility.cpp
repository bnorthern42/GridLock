/**
 * @file MainWindowPanelVisibility.cpp
 * @brief Dock/disassembly/bottom-tab visibility state, bottom tool-rail group choreography,
 *        layout state persistence, and Suckless ZEN Editing Mode snapshot/restore for `MainWindow`.
 */

#include "MainWindow.hpp"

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
  if (m_editorViewMode == EditorViewMode::SourceOnly && !m_disassemblySplitPinned) {
    return false;
  }
  if (!m_disassemblyView || m_disassemblyView->isHidden() || !m_disassemblyView->isVisibleTo(this)) {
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
  if (!m_bottomTabs || m_bottomRailButtons.isEmpty()) return;
  for (auto it = m_bottomRailButtons.cbegin(); it != m_bottomRailButtons.cend(); ++it) {
    const QString& groupId = it.key();
    QToolButton* btn = it.value();
    if (!btn) continue;
    bool hasEnabledTab = false;
    for (int i = 0; i < m_bottomTabs->count(); ++i) {
      const QString objName = effectiveTabObjectName(m_bottomTabs->widget(i));
      if (bottomToolGroupForTabIndex(i) == groupId && !objName.isEmpty() &&
          !m_hiddenBottomTabs.contains(objName)) {
        hasEnabledTab = true;
        break;
      }
    }
    btn->setVisible(hasEnabledTab);
  }
}

void MainWindow::selectBottomToolGroup(const QString& groupName) {
  if (!m_bottomTabs || m_syncingBottomToolGroup) return;
  QString resolvedGroup;
  for (const QString& g : bottomToolGroups()) {
    if (g.compare(groupName.trimmed(), Qt::CaseInsensitive) == 0) { resolvedGroup = g; break; }
  }
  if (resolvedGroup.isEmpty()) return;

  m_syncingBottomToolGroup = true;
  m_activeBottomToolGroup = resolvedGroup;

  for (auto it = m_bottomRailButtons.cbegin(); it != m_bottomRailButtons.cend(); ++it) {
    if (it.value()) {
      QSignalBlocker blocker(it.value());
      it.value()->setChecked(it.key() == resolvedGroup);
    }
  }

  int firstTabInGroup = -1;
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    const QString objName = effectiveTabObjectName(m_bottomTabs->widget(i));
    const bool match = (bottomToolGroupForTabIndex(i) == resolvedGroup) &&
                       !m_hiddenBottomTabs.contains(objName);
    m_bottomTabs->setTabVisible(i, match);
    if (match && firstTabInGroup < 0) firstTabInGroup = i;
  }
  const int curIdx = m_bottomTabs->currentIndex();
  if (firstTabInGroup >= 0 &&
      (bottomToolGroupForTabIndex(curIdx) != resolvedGroup || !m_bottomTabs->isTabVisible(curIdx))) {
    m_bottomTabs->setCurrentIndex(firstTabInGroup);
  }
  m_syncingBottomToolGroup = false;
}

void MainWindow::activateBottomTab(QWidget* page) {
  if (!m_bottomTabs || !page) return;
  int idx = m_bottomTabs->indexOf(page);
  if (idx < 0) return;
  page = materializeBottomTabAt(idx);
  if (!page) return;
  idx = m_bottomTabs->indexOf(page);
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
  if (!targetObj.isEmpty()) m_hiddenBottomTabs.remove(targetObj);
  const QString grp = bottomToolGroupForTabIndex(idx);
  if (!grp.isEmpty()) selectBottomToolGroup(grp);
  m_bottomTabs->setTabVisible(idx, true);
  m_bottomTabs->setCurrentWidget(page);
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
  if (targetObjName.isEmpty() || !m_bottomTabs || !bottomContainer ||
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
  if (m_hiddenBottomTabs.contains(targetObjName)) {
    return false;
  }
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    if (effectiveTabObjectName(m_bottomTabs->widget(i)) == targetObjName) {
      const QString grp = bottomToolGroupForTabIndex(i);
      if (!grp.isEmpty() && grp == m_activeBottomToolGroup && !m_bottomTabs->isTabVisible(i)) {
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
  if (targetObjName.isEmpty() || !m_bottomTabs) return;

  if (visible) {
    m_hiddenBottomTabs.remove(targetObjName);
    QWidget* page = materializeBottomTabByName(targetObjName);
    if (!page) {
      for (int i = 0; i < m_bottomTabs->count(); ++i) {
        if (effectiveTabObjectName(m_bottomTabs->widget(i)) == targetObjName) {
          page = m_bottomTabs->widget(i);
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
  m_hiddenBottomTabs.insert(targetObjName);
  int hiddenIdx = -1;
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    if (effectiveTabObjectName(m_bottomTabs->widget(i)) == targetObjName) {
      hiddenIdx = i;
      m_bottomTabs->setTabVisible(i, false);
      break;
    }
  }
  syncBottomRailVisibility();

  // 1. Prefer an adjacent already-visible tab in the current bottom rail group.
  int fallbackIdx = -1;
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    if (i != hiddenIdx && m_bottomTabs->isTabVisible(i)) {
      fallbackIdx = i;
      break;
    }
  }
  if (fallbackIdx >= 0) {
    m_bottomTabs->setCurrentIndex(fallbackIdx);
    syncViewMenuCheckStates();
    return;
  }

  // 2. Otherwise switch to any remaining non-hidden tab in another rail group.
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    const QString obj = effectiveTabObjectName(m_bottomTabs->widget(i));
    if (!obj.isEmpty() && !m_hiddenBottomTabs.contains(obj)) {
      const QString otherGrp = bottomToolGroupForTabIndex(i);
      if (!otherGrp.isEmpty()) selectBottomToolGroup(otherGrp);
      m_bottomTabs->setTabVisible(i, true);
      m_bottomTabs->setCurrentIndex(i);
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
  m_hiddenBottomTabs.clear();
  const bool multiRank = (m_coordinator && m_coordinator->processCount() > 1) ||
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
                    workspacePerspectiveToString(m_workspacePerspective));
  settings.setValue(QStringLiteral("MainWindow/DisassemblySplitPinned_v9"), m_disassemblySplitPinned);
  const int disOri = !m_disassemblySplitOrientationOverride.has_value()
                         ? 0
                         : (*m_disassemblySplitOrientationOverride == Qt::Horizontal ? 1 : 2);
  settings.setValue(QStringLiteral("MainWindow/DisassemblySplitOrientation_v9"), disOri);
  settings.setValue(QStringLiteral("MainWindow/BottomRailGroup_v9"), m_activeBottomToolGroup);
  const auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
  QString activeBottomTabObj;
  if (m_bottomTabs && m_bottomTabs->currentWidget() &&
      (!bottomContainer || !bottomContainer->isHidden())) {
    const QString candidate = effectiveTabObjectName(m_bottomTabs->currentWidget());
    if (!m_hiddenBottomTabs.contains(candidate)) {
      activeBottomTabObj = candidate;
    }
  }
  settings.setValue(QStringLiteral("MainWindow/BottomActiveTab_v9"), activeBottomTabObj);
  QStringList hiddenTabs(m_hiddenBottomTabs.cbegin(), m_hiddenBottomTabs.cend());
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
  if (enabled == m_zenModeActive) return;

  if (enabled) {
    // 1. Snapshot complete pre-ZEN layout, view mode, and chrome state before modifying anything.
    m_zenSavedWindowState = saveState();
    m_zenSavedEditorViewMode = m_editorViewMode;
    m_zenSavedMenuBarVisible = (menuBar() != nullptr) ? !menuBar()->isHidden() : true;
    m_zenSavedStatusBarVisible = (statusBar() != nullptr) ? !statusBar()->isHidden() : true;
    m_zenSavedStatusWidgetVisibility.clear();
    if (QStatusBar* sb = statusBar()) {
      for (QObject* child : sb->children()) {
        auto* w = qobject_cast<QWidget*>(child);
        if (!w || w == m_statusVimModeLabel || w == m_statusVimPendingLabel || w->inherits("QSizeGrip")) continue;
        m_zenSavedStatusWidgetVisibility.append({QPointer<QWidget>(w), !w->isHidden()});
      }
    }
    m_zenSavedToolbarVisibility.clear();
    const QList<QToolBar*> toolbars = findChildren<QToolBar*>();
    for (QToolBar* tb : toolbars) {
      if (!tb) continue;
      const QString key = tb->objectName().isEmpty()
                              ? QStringLiteral("toolbar_%1").arg(reinterpret_cast<quintptr>(tb), 0, 16)
                              : tb->objectName();
      m_zenSavedToolbarVisibility.insert(key, !tb->isHidden());
    }
    QWidget* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    m_zenSavedBottomContainerVisible = bottomContainer ? !bottomContainer->isHidden() : true;
    if (auto* vertSplit = qobject_cast<QSplitter*>(centralWidget())) {
      m_zenSavedVerticalSplitterSizes = vertSplit->sizes();
    } else {
      m_zenSavedVerticalSplitterSizes.clear();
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
    if (m_bottomToolRail) m_bottomToolRail->setVisible(false);
    if (auto* vertSplit = qobject_cast<QSplitter*>(centralWidget())) {
      vertSplit->setSizes({(std::max)(vertSplit->height(), 600), 0});
    }
    if (menuBar()) menuBar()->setVisible(false);

    m_zenModeActive = true;
    syncZenStatusBarVisibility();
    updateVimStatusIndicator();
    const bool hideInlayInZen = gridlock::core::ConfigManager::instance().hideInlayHintsInZenMode();
    if (m_editorTabManager) {
      for (SourceCodeView* sv : m_editorTabManager->openViews()) {
        if (sv && sv->editorViewport()) sv->editorViewport()->set_inlay_hints_zen_suppressed(hideInlayInZen);
      }
    } else if (SourceCodeView* sv = getSourceCodeView(); sv && sv->editorViewport()) {
      sv->editorViewport()->set_inlay_hints_zen_suppressed(hideInlayInZen);
    }
    if (m_zenModeAction) {
      const QSignalBlocker blocker(m_zenModeAction);
      m_zenModeAction->setChecked(true);
    }
    if (SourceCodeView* sv = getSourceCodeView()) {
      sv->setFocus(Qt::OtherFocusReason);
    }
  } else {
    m_zenModeActive = false;
    if (m_editorTabManager) {
      for (SourceCodeView* sv : m_editorTabManager->openViews()) {
        if (sv && sv->editorViewport()) sv->editorViewport()->set_inlay_hints_zen_suppressed(false);
      }
    } else if (SourceCodeView* sv = getSourceCodeView(); sv && sv->editorViewport()) {
      sv->editorViewport()->set_inlay_hints_zen_suppressed(false);
    }

    // 1. Restore pre-ZEN editor view mode (e.g. SplitSourceAsm, AsmCfgOnly, BinaryHex).
    setEditorViewMode(m_zenSavedEditorViewMode);

    // 2. Restore bottom workspace container, rail, and vertical splitter proportions.
    if (QWidget* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
      bottomContainer->setVisible(m_zenSavedBottomContainerVisible);
    }
    if (m_bottomToolRail) {
      m_bottomToolRail->setVisible(m_zenSavedBottomContainerVisible);
    }
    if (auto* vertSplit = qobject_cast<QSplitter*>(centralWidget());
        vertSplit && !m_zenSavedVerticalSplitterSizes.isEmpty()) {
      vertSplit->setSizes(m_zenSavedVerticalSplitterSizes);
    }

    // 3. Restore menu bar, status bar, docks, and toolbars.
    if (menuBar()) menuBar()->setVisible(m_zenSavedMenuBarVisible);
    for (const auto& entry : m_zenSavedStatusWidgetVisibility) {
      if (entry.first) entry.first->setVisible(entry.second);
    }
    m_zenSavedStatusWidgetVisibility.clear();
    if (statusBar()) statusBar()->setVisible(m_zenSavedStatusBarVisible);
    updateVimStatusIndicator();
    if (!m_zenSavedWindowState.isEmpty()) {
      (void)restoreState(m_zenSavedWindowState);
    }
    const QList<QToolBar*> toolbars = findChildren<QToolBar*>();
    for (QToolBar* tb : toolbars) {
      if (!tb) continue;
      const QString key = tb->objectName().isEmpty()
                              ? QStringLiteral("toolbar_%1").arg(reinterpret_cast<quintptr>(tb), 0, 16)
                              : tb->objectName();
      if (m_zenSavedToolbarVisibility.contains(key)) {
        tb->setVisible(m_zenSavedToolbarVisibility.value(key));
      }
    }
    m_zenSavedWindowState.clear();
    m_zenSavedToolbarVisibility.clear();
    m_zenSavedVerticalSplitterSizes.clear();
    if (m_zenModeAction) {
      const QSignalBlocker blocker(m_zenModeAction);
      m_zenModeAction->setChecked(false);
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
  setZenMode(!m_zenModeActive);
}

bool MainWindow::shouldEscapeExitZenMode() const {
  if (!m_zenModeActive) return false;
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
  if (!m_zenModeActive) return;
  QStatusBar* sb = statusBar();
  if (!sb) return;
  SourceCodeView* sv = getSourceCodeView();
  const bool vimEnabled = (sv != nullptr) ? sv->isVimModeEnabled()
                                          : gridlock::core::ConfigManager::instance().vimModeEnabled();
  if (vimEnabled) {
    for (QObject* child : sb->children()) {
      auto* w = qobject_cast<QWidget*>(child);
      if (!w || w == m_statusVimModeLabel || w == m_statusVimPendingLabel || w->inherits("QSizeGrip")) continue;
      w->setVisible(false);
    }
    sb->setVisible(true);
  } else {
    sb->setVisible(false);
  }
}

}  // namespace gridlock::ui
