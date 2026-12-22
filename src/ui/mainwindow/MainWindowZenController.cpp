/**
 * @file MainWindowZenController.cpp
 * @brief Implementation of Suckless ZEN Editing Mode layout snapshotting, restoration, and status-bar visibility.
 */

#include "MainWindowZenController.hpp"

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QLabel>
#include <QMenuBar>
#include <QPointer>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>
#include <algorithm>

#include "../../core/managers/ConfigManager.hpp"
#include "../EditorTabManager.hpp"
#include "../editor/EditorViewport.hpp"
#include "../views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

void MainWindowZenController::setZenMode(bool enabled) {
  if (enabled == m_state.zen.zenModeActive) return;

  if (enabled) {
    // 1. Snapshot complete pre-ZEN layout, view mode, and chrome state before modifying anything.
    m_state.zen.zenSavedWindowState = m_mw.saveState();
    m_state.zen.zenSavedEditorViewMode = m_state.zen.editorViewMode;
    m_state.zen.zenSavedMenuBarVisible = (m_mw.menuBar() != nullptr) ? !m_mw.menuBar()->isHidden() : true;
    m_state.zen.zenSavedStatusBarVisible = (m_mw.statusBar() != nullptr) ? !m_mw.statusBar()->isHidden() : true;
    m_state.zen.zenSavedStatusWidgetVisibility.clear();
    if (QStatusBar* sb = m_mw.statusBar()) {
      for (QObject* child : sb->children()) {
        auto* w = qobject_cast<QWidget*>(child);
        if (!w || w == m_state.chrome.statusVimModeLabel || w == m_state.chrome.statusVimPendingLabel ||
            w->inherits("QSizeGrip")) {
          continue;
        }
        m_state.zen.zenSavedStatusWidgetVisibility.append({QPointer<QWidget>(w), !w->isHidden()});
      }
    }
    m_state.zen.zenSavedToolbarVisibility.clear();
    const QList<QToolBar*> toolbars = m_mw.findChildren<QToolBar*>();
    for (QToolBar* tb : toolbars) {
      if (!tb) continue;
      const QString key = tb->objectName().isEmpty()
                              ? QStringLiteral("toolbar_%1").arg(reinterpret_cast<quintptr>(tb), 0, 16)
                              : tb->objectName();
      m_state.zen.zenSavedToolbarVisibility.insert(key, !tb->isHidden());
    }
    QWidget* bottomContainer = m_mw.findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    m_state.zen.zenSavedBottomContainerVisible = bottomContainer ? !bottomContainer->isHidden() : true;
    if (auto* vertSplit = qobject_cast<QSplitter*>(m_mw.centralWidget())) {
      m_state.zen.zenSavedVerticalSplitterSizes = vertSplit->sizes();
    } else {
      m_state.zen.zenSavedVerticalSplitterSizes.clear();
    }

    // 2. Enforce pure SourceOnly editor layout so DISASM / CFG / Decompiler / Hex panes are hidden.
    m_mw.applyEditorViewModeInternal(EditorViewMode::SourceOnly, /*preserveAutoAsmBackup=*/true);

    // 3. Hide all toolbars, side/floating docks, bottom workspace/rail, menu bar, and status bar.
    for (QToolBar* tb : toolbars) {
      if (tb) tb->setVisible(false);
    }
    const QList<QDockWidget*> docks = m_mw.findChildren<QDockWidget*>();
    for (QDockWidget* dock : docks) {
      if (dock) dock->setVisible(false);
    }
    if (bottomContainer) bottomContainer->setVisible(false);
    if (m_state.chrome.bottomToolRail) m_state.chrome.bottomToolRail->setVisible(false);
    if (auto* vertSplit = qobject_cast<QSplitter*>(m_mw.centralWidget())) {
      vertSplit->setSizes({(std::max)(vertSplit->height(), 600), 0});
    }
    if (m_mw.menuBar()) m_mw.menuBar()->setVisible(false);

    m_state.zen.zenModeActive = true;
    syncZenStatusBarVisibility();
    m_mw.updateVimStatusIndicator();
    const bool hideInlayInZen = gridlock::core::ConfigManager::instance().hideInlayHintsInZenMode();
    if (m_state.chrome.editorTabManager) {
      for (SourceCodeView* sv : m_state.chrome.editorTabManager->openViews()) {
        if (sv && sv->editorViewport()) sv->editorViewport()->set_inlay_hints_zen_suppressed(hideInlayInZen);
      }
    } else if (SourceCodeView* sv = m_mw.getSourceCodeView(); sv && sv->editorViewport()) {
      sv->editorViewport()->set_inlay_hints_zen_suppressed(hideInlayInZen);
    }
    if (m_state.chrome.zenModeAction) {
      const QSignalBlocker blocker(m_state.chrome.zenModeAction);
      m_state.chrome.zenModeAction->setChecked(true);
    }
    if (SourceCodeView* sv = m_mw.getSourceCodeView()) {
      sv->setFocus(Qt::OtherFocusReason);
    }
  } else {
    m_state.zen.zenModeActive = false;
    if (m_state.chrome.editorTabManager) {
      for (SourceCodeView* sv : m_state.chrome.editorTabManager->openViews()) {
        if (sv && sv->editorViewport()) sv->editorViewport()->set_inlay_hints_zen_suppressed(false);
      }
    } else if (SourceCodeView* sv = m_mw.getSourceCodeView(); sv && sv->editorViewport()) {
      sv->editorViewport()->set_inlay_hints_zen_suppressed(false);
    }

    // 1. Restore pre-ZEN editor view mode (e.g. SplitSourceAsm, AsmCfgOnly, BinaryHex).
    m_mw.setEditorViewMode(m_state.zen.zenSavedEditorViewMode);

    // 2. Restore bottom workspace container, rail, and vertical splitter proportions.
    if (QWidget* bottomContainer = m_mw.findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
      bottomContainer->setVisible(m_state.zen.zenSavedBottomContainerVisible);
    }
    if (m_state.chrome.bottomToolRail) {
      m_state.chrome.bottomToolRail->setVisible(m_state.zen.zenSavedBottomContainerVisible);
    }
    if (auto* vertSplit = qobject_cast<QSplitter*>(m_mw.centralWidget());
        vertSplit && !m_state.zen.zenSavedVerticalSplitterSizes.isEmpty()) {
      vertSplit->setSizes(m_state.zen.zenSavedVerticalSplitterSizes);
    }

    // 3. Restore menu bar, status bar, docks, and toolbars.
    if (m_mw.menuBar()) m_mw.menuBar()->setVisible(m_state.zen.zenSavedMenuBarVisible);
    for (const auto& entry : m_state.zen.zenSavedStatusWidgetVisibility) {
      if (entry.first) entry.first->setVisible(entry.second);
    }
    m_state.zen.zenSavedStatusWidgetVisibility.clear();
    if (m_mw.statusBar()) m_mw.statusBar()->setVisible(m_state.zen.zenSavedStatusBarVisible);
    m_mw.updateVimStatusIndicator();
    if (!m_state.zen.zenSavedWindowState.isEmpty()) {
      (void)m_mw.restoreState(m_state.zen.zenSavedWindowState);
    }
    const QList<QToolBar*> toolbars = m_mw.findChildren<QToolBar*>();
    for (QToolBar* tb : toolbars) {
      if (!tb) continue;
      const QString key = tb->objectName().isEmpty()
                              ? QStringLiteral("toolbar_%1").arg(reinterpret_cast<quintptr>(tb), 0, 16)
                              : tb->objectName();
      if (m_state.zen.zenSavedToolbarVisibility.contains(key)) {
        tb->setVisible(m_state.zen.zenSavedToolbarVisibility.value(key));
      }
    }
    m_state.zen.zenSavedWindowState.clear();
    m_state.zen.zenSavedToolbarVisibility.clear();
    m_state.zen.zenSavedVerticalSplitterSizes.clear();
    if (m_state.chrome.zenModeAction) {
      const QSignalBlocker blocker(m_state.chrome.zenModeAction);
      m_state.chrome.zenModeAction->setChecked(false);
    }
    m_mw.syncViewMenuCheckStates();
    if (QWidget* fw = QApplication::focusWidget(); !fw || fw->isHidden()) {
      if (SourceCodeView* sv = m_mw.getSourceCodeView()) {
        sv->setFocus(Qt::OtherFocusReason);
      } else {
        m_mw.setFocus(Qt::OtherFocusReason);
      }
    }
  }
}

void MainWindowZenController::toggleZenMode() {
  setZenMode(!m_state.zen.zenModeActive);
}

bool MainWindowZenController::shouldEscapeExitZenMode() const {
  if (!m_state.zen.zenModeActive) return false;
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
  if (const SourceCodeView* sv = m_mw.getSourceCodeView()) {
    if (sv->isVimModeEnabled() && sv->editorMode() != GRIDLOCK_KEYMAP_MODE_NORMAL) {
      return false;
    }
  }
  return true;
}

void MainWindowZenController::syncZenStatusBarVisibility() {
  if (!m_state.zen.zenModeActive) return;
  QStatusBar* sb = m_mw.statusBar();
  if (!sb) return;
  SourceCodeView* sv = m_mw.getSourceCodeView();
  const bool vimEnabled = (sv != nullptr) ? sv->isVimModeEnabled()
                                          : gridlock::core::ConfigManager::instance().vimModeEnabled();
  if (vimEnabled) {
    for (QObject* child : sb->children()) {
      auto* w = qobject_cast<QWidget*>(child);
      if (!w || w == m_state.chrome.statusVimModeLabel || w == m_state.chrome.statusVimPendingLabel ||
          w->inherits("QSizeGrip")) {
        continue;
      }
      w->setVisible(false);
    }
    sb->setVisible(true);
  } else {
    sb->setVisible(false);
  }
}

}  // namespace gridlock::ui
