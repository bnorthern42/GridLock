/**
 * @file MainWindowViewMenu.cpp
 * @brief View menu toolbar/split/dock registration and workspace Vim/Emacs mode synchronization.
 *
 * Implements `MainWindow::registerViewMenuToolbarAndDockActions`,
 * `MainWindow::syncVimModeAcrossWorkspace`, and `MainWindow::updateVimStatusIndicator`.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include <algorithm>
#include <memory>

#include <QAction>
#include <QActionGroup>
#include <QDockWidget>
#include <QFontMetrics>
#include <QLayout>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QSettings>
#include <QSignalBlocker>
#include <QToolBar>

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../EditorTabManager.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

/** @brief Populates View menu toolbar/split/dock toggle actions and clears legacy geometry keys. */
void MainWindow::registerViewMenuToolbarAndDockActions() {
  QMenu* viewMenu = m_state->chrome.viewMenu ? m_state->chrome.viewMenu : findChild<QMenu*>(QStringLiteral("menuView"));
  if (!viewMenu && menuBar()) {
    for (QAction* action : menuBar()->actions()) {
      if (action->menu() && (action->menu()->objectName() == QLatin1String("menuView") ||
                             action->text().remove(QLatin1Char('&')).compare(QStringLiteral("View"), Qt::CaseInsensitive) == 0)) {
        viewMenu = action->menu();
        break;
      }
    }
  }
  if (viewMenu) {
    m_state->chrome.viewMenu = viewMenu;
    m_state->chrome.viewMenuCheckBindings.clear();
    if (m_state->chrome.viewMenuGitBlameConn) {
      disconnect(m_state->chrome.viewMenuGitBlameConn);
      m_state->chrome.viewMenuGitBlameConn = {};
    }
    connect(viewMenu, &QMenu::aboutToShow, this, &MainWindow::syncViewMenuCheckStates, Qt::UniqueConnection);
    for (QAction* act : viewMenu->actions()) {
      if (act && act->objectName() != QLatin1String("actionCommandPalette")) {
        viewMenu->removeAction(act);
        if (act->parent() == viewMenu) delete act;
      }
    }
    for (const char* subObj : {"menuViewToolbars", "menuViewDocks", "menuViewBottomPanels",
                               "menuViewEditorSplits", "menuViewModes", "menuViewOverlays"}) {
      if (auto* oldSub = viewMenu->findChild<QMenu*>(QString::fromLatin1(subObj), Qt::FindDirectChildrenOnly)) {
        delete oldSub;
      }
    }

    // Navigation & quick search (Command Palette already resides at top of #menuView)
    QAction* goToSymAct = viewMenu->addAction(tr("Go to S&ymbol in Editor..."), this, [this]() { openCommandPalette(QStringLiteral("@")); });
    goToSymAct->setObjectName(QStringLiteral("actionGoToSymbol"));
    goToSymAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    auto* navBackAct = viewMenu->addAction(tr("Navigate &Back"), this, &MainWindow::navigateBack);
    navBackAct->setObjectName(QStringLiteral("actionNavigateBack"));
    navBackAct->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
    auto* navFwdAct = viewMenu->addAction(tr("Navigate For&ward"), this, &MainWindow::navigateForward);
    navFwdAct->setObjectName(QStringLiteral("actionNavigateForward"));
    navFwdAct->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Right));

    viewMenu->addSeparator();
    QMenu* splitsMenu = viewMenu->addMenu(tr("Editor &Splits"));
    splitsMenu->setObjectName(QStringLiteral("menuViewEditorSplits"));
    auto* splitRightAct = splitsMenu->addAction(tr("Split Editor &Right"), this, [this]() {
      if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->splitEditor(Qt::Horizontal);
    });
    splitRightAct->setObjectName(QStringLiteral("actionSplitEditorRight"));
    splitRightAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backslash));
    auto* splitDownAct = splitsMenu->addAction(tr("Split Editor &Down"), this, [this]() {
      if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->splitEditor(Qt::Vertical);
    });
    splitDownAct->setObjectName(QStringLiteral("actionSplitEditorDown"));
    splitsMenu->addAction(tr("Close &Split"), this, [this]() {
      if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->closeSplit();
    });
    m_state->chrome.toggleDisassemblySplitAction = splitsMenu->addAction(tr("Toggle Disassembl&y Split"), this, &MainWindow::toggleDisassemblySplit);
    m_state->chrome.toggleDisassemblySplitAction->setObjectName(QStringLiteral("view.toggle_disassembly_split"));
    m_state->chrome.toggleDisassemblySplitAction->setCheckable(true);
    m_state->chrome.toggleDisassemblySplitAction->setChecked(m_state->zen.disassemblySplitPinned);
    m_state->chrome.toggleDisassemblySplitAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_D));

    QMenu* viewModeMenu = viewMenu->addMenu(tr("View &Mode"));
    viewModeMenu->setObjectName(QStringLiteral("menuViewModes"));
    auto* vmGroup = new QActionGroup(viewModeMenu);
    vmGroup->setExclusive(true);
    auto addVmAct = [&](const QString& text, const QString& obj, EditorViewMode mode, const QKeySequence& ks = {}) {
      QAction* a = viewModeMenu->addAction(text);
      a->setObjectName(obj);
      a->setCheckable(true);
      a->setChecked(m_state->zen.editorViewMode == mode);
      if (!ks.isEmpty()) a->setShortcut(ks);
      vmGroup->addAction(a);
      connect(a, &QAction::triggered, this, [this, mode]() { setEditorViewMode(mode); });
    };
    addVmAct(tr("View Mode: &Source Only"), QStringLiteral("actionViewModeSource"), EditorViewMode::SourceOnly);
    addVmAct(tr("View Mode: Split Source + &Assembly"), QStringLiteral("actionViewModeSplit"), EditorViewMode::SplitSourceAsm);
    addVmAct(tr("View Mode: Assembly / &CFG Only"), QStringLiteral("actionViewModeAsmCfg"),
             EditorViewMode::AsmCfgOnly, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_3));
    addVmAct(tr("View Mode: &Decompiler Only"), QStringLiteral("actionViewModeDecompiler"),
             EditorViewMode::DecompilerOnly, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_4));
    addVmAct(tr("View Mode: &Binary (CFG + Decompiler)"), QStringLiteral("actionViewModeBinary"), EditorViewMode::BinaryHex);

    QMenu* overlaysMenu = viewMenu->addMenu(tr("Editor &Overlays && Hints"));
    overlaysMenu->setObjectName(QStringLiteral("menuViewOverlays"));
    QAction* lensAct = overlaysMenu->addAction(tr("&Inline Rank Value Lenses"));
    lensAct->setObjectName(QStringLiteral("actionToggleInlineRankLenses"));
    lensAct->setCheckable(true);
    lensAct->setChecked(m_state->debug.inlineRankLensService.isEnabled());
    connect(lensAct, &QAction::toggled, this, [this](bool on) {
      m_state->debug.inlineRankLensService.setEnabled(on);
      refreshInlineRankLenses();
    });

    QAction* inlayAct = overlaysMenu->addAction(tr("Show LSP &Inlay Hints"));
    inlayAct->setObjectName(QStringLiteral("actionToggleInlayHints"));
    inlayAct->setCheckable(true);
    inlayAct->setChecked(gridlock::core::ConfigManager::instance().inlayHintsEnabled());
    connect(inlayAct, &QAction::toggled, this, [](bool on) {
      gridlock::core::ConfigManager::instance().setInlayHintsEnabled(on);
    });
    gridlock::core::ConfigManager::instance().registerInlayHintsListener(
        inlayAct, [inlayAct](bool on) {
          if (inlayAct->isChecked() != on) {
            const QSignalBlocker b(inlayAct);
            inlayAct->setChecked(on);
          }
        });

    QAction* stickyAct = overlaysMenu->addAction(tr("Sticky Scope &Headers"));
    stickyAct->setObjectName(QStringLiteral("actionToggleStickyScroll"));
    stickyAct->setCheckable(true);
    stickyAct->setChecked(
        QSettings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat)
            .value(QStringLiteral("editor.sticky_scroll"), true)
            .toBool());
    connect(stickyAct, &QAction::toggled, this, [this](bool on) {
      QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("editor.sticky_scroll"), on);
      s.sync();
      if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
          if (sv && sv->editorViewport()) sv->editorViewport()->set_sticky_scroll_enabled(on);
        }
      } else if (SourceCodeView* sv = getSourceCodeView(); sv && sv->editorViewport()) {
        sv->editorViewport()->set_sticky_scroll_enabled(on);
      }
    });
    QAction* gitBlameAct = overlaysMenu->addAction(tr("Show Git Blame"));
    gitBlameAct->setObjectName(QStringLiteral("actionToggleGitBlameGutter"));
    gitBlameAct->setShortcutContext(Qt::WidgetShortcut);
    const QPointer<QAction> gitBlameGuard(gitBlameAct);
    auto syncViewGitBlameLabel = [this, gitBlameGuard]() {
      if (!gitBlameGuard) return;
      const SourceCodeView* sv = getSourceCodeView();
      const bool visible = sv && sv->isGitBlameGutterVisible();
      gitBlameGuard->setText(visible ? tr("Hide Git Blame") : tr("Show Git Blame"));
    };
    syncViewGitBlameLabel();
    m_state->chrome.viewMenuGitBlameConn = connect(viewMenu, &QMenu::aboutToShow, this, syncViewGitBlameLabel);
    connect(overlaysMenu, &QMenu::aboutToShow, this, syncViewGitBlameLabel);
    connect(gitBlameAct, &QAction::triggered, this, [this, syncViewGitBlameLabel]() {
      if (SourceCodeView* sv = getSourceCodeView()) {
        sv->toggleGitBlameGutter();
      }
      syncViewGitBlameLabel();
    });

    auto minimapActHolder = std::make_shared<QPointer<QAction>>();
    const QPointer<QMenu> overlaysMenuGuard(overlaysMenu);
    auto syncViewMinimapAction = [overlaysMenuGuard, minimapActHolder]() {
      if (!overlaysMenuGuard) return;
      auto& cfg = gridlock::core::ConfigManager::instance();
      const bool enabled = cfg.minimapEnabled();
      if (!enabled) {
        if (QAction* existing = minimapActHolder->data()) {
          overlaysMenuGuard->removeAction(existing);
          existing->setParent(nullptr);
          existing->deleteLater();
          minimapActHolder->clear();
        }
        return;
      }
      QAction* act = minimapActHolder->data();
      if (!act) {
        act = overlaysMenuGuard->addAction(tr("Show Code &Minimap"));
        act->setObjectName(QStringLiteral("actionViewToggleMinimap"));
        act->setCheckable(true);
        act->setToolTip(tr("Show or hide the right-edge source code minimap preview"));
        connect(act, &QAction::toggled, overlaysMenuGuard.data(), [](bool on) {
          gridlock::core::ConfigManager::instance().setMinimapVisible(on);
        });
        *minimapActHolder = act;
      }
      const bool visible = cfg.minimapVisible();
      if (act->isChecked() != visible) {
        const QSignalBlocker b(act);
        act->setChecked(visible);
      }
    };
    syncViewMinimapAction();
    connect(overlaysMenu, &QMenu::aboutToShow, overlaysMenu, syncViewMinimapAction);
    gridlock::core::ConfigManager::instance().registerMinimapEnabledListener(
        overlaysMenu, [syncViewMinimapAction](bool) { syncViewMinimapAction(); });
    gridlock::core::ConfigManager::instance().registerMinimapVisibleListener(
        overlaysMenu, [syncViewMinimapAction](bool) { syncViewMinimapAction(); });

    viewMenu->addSeparator();
    QMenu* toolbarsMenu = viewMenu->addMenu(tr("&Toolbars"));
    toolbarsMenu->setObjectName(QStringLiteral("menuViewToolbars"));
    for (auto* tb : findChildren<QToolBar*>()) {
      tb->setMovable(true);
      toolbarsMenu->addAction(tb->toggleViewAction());
    }
    toolbarsMenu->addSeparator();
    QAction* resetTbAct = toolbarsMenu->addAction(tr("&Reset Toolbars"), this, [this]() {
      gridlock::core::ConfigManager::instance().setToolbarLayout(
          gridlock::core::ConfigManager::defaultToolbarLayout());
      auto* mainTb = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
      auto* navTb = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
      const QList<QToolBar*> allTbs = findChildren<QToolBar*>();
      for (auto* tb : allTbs) removeToolBar(tb);
      if (mainTb) {
        const int tbMinH = (std::max)(28, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 12);
        mainTb->setOrientation(Qt::Horizontal);
        mainTb->setMinimumHeight(tbMinH);
        mainTb->setMaximumHeight(QWIDGETSIZE_MAX);
        addToolBar(Qt::TopToolBarArea, mainTb);
        mainTb->setVisible(true);
      }
      if (navTb) {
        addToolBarBreak(Qt::TopToolBarArea);
        navTb->setOrientation(Qt::Horizontal);
        addToolBar(Qt::TopToolBarArea, navTb);
        navTb->setVisible(m_state->zen.workspacePerspective == WorkspacePerspective::Binary ||
                          (m_state->chrome.disassemblyView && !static_cast<QWidget*>(m_state->chrome.disassemblyView)->isHidden()));
      }
      for (auto* tb : allTbs) {
        if (tb != mainTb && tb != navTb) {
          addToolBar(Qt::TopToolBarArea, tb);
          tb->setVisible(true);
        }
      }
    });
    resetTbAct->setObjectName(QStringLiteral("actionResetToolbars"));

    QAction* docksPanelsAct = viewMenu->addAction(tr("&Docks && Panels..."), this, &MainWindow::openDocksAndPanelsPreferences);
    docksPanelsAct->setObjectName(QStringLiteral("actionViewDocksAndPanels"));
    docksPanelsAct->setToolTip(tr("Configure visible docks, bottom workspace tabs, and active session panels in Preferences"));
    QAction* gitPanelAct = viewMenu->addAction(tr("&Git Panel"), this, [this]() { openGitDock(); });
    gitPanelAct->setObjectName(QStringLiteral("actionViewGitPanel"));
    gitPanelAct->setToolTip(tr("Open the Git Notes, Staging, History, Bisect, and Worktrees panel"));
    m_state->chrome.zenModeAction = viewMenu->addAction(tr("&ZEN Editing Mode"), this, &MainWindow::toggleZenMode);
    m_state->chrome.zenModeAction->setObjectName(QStringLiteral("view.toggle_zen_mode"));
    m_state->chrome.zenModeAction->setCheckable(true);
    m_state->chrome.zenModeAction->setChecked(m_state->zen.zenModeActive);
    m_state->chrome.zenModeAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Z));
    m_state->chrome.zenModeAction->setToolTip(tr("Distraction-free full-viewport editing mode (Esc to restore)"));

    registerDocksAndPanelsActions();
  }
  for (auto* dock : findChildren<QDockWidget*>()) {
    dock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    dock->setContentsMargins(0, 0, 0, 0);
    if (QWidget* inner = dock->widget()) {
      inner->setContentsMargins(0, 0, 0, 0);
      if (inner->layout()) {
        inner->layout()->setContentsMargins(0, 0, 0, 0);
        inner->layout()->setSpacing(0);
      }
    }
  }
  gridlock::core::ShortcutManager::instance().syncMenuActionsFromMainWindow();
  QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  settings.remove(QStringLiteral("MainWindow/Geometry_v8"));
  settings.remove(QStringLiteral("MainWindow/State_v8"));
  settings.remove(QStringLiteral("MainWindow/Splitter_v8_MasterHorizontalSplitter"));
  settings.remove(QStringLiteral("MainWindow/Splitter_v8_MainVerticalSplitter"));
}

void MainWindow::syncVimModeAcrossWorkspace() {
  const bool vimEnabled = gridlock::core::ConfigManager::instance().vimModeEnabled();
  const bool emacsEnabled = !vimEnabled && gridlock::core::ConfigManager::instance().emacsModeEnabled();
  if (m_state->chrome.editorTabManager) {
    for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
      if (!sv) continue;
      if (emacsEnabled) {
        sv->setEmacsModeEnabled(true);
      } else if (vimEnabled) {
        sv->setVimModeEnabled(true);
      } else {
        sv->setVimModeEnabled(false);
        sv->setEmacsModeEnabled(false);
      }
    }
  }
  updateVimStatusIndicator();
  if (m_state->zen.zenModeActive) m_state->zenController->syncZenStatusBarVisibility();
}

void MainWindow::updateVimStatusIndicator() {
  if (!m_state->chrome.statusVimModeLabel || !m_state->chrome.statusVimPendingLabel) return;
  SourceCodeView* sv = getSourceCodeView();
  const bool vimEnabled = (sv != nullptr) ? sv->isVimModeEnabled()
                                          : gridlock::core::ConfigManager::instance().vimModeEnabled();
  const bool emacsEnabled = !vimEnabled &&
                            ((sv != nullptr) ? sv->isEmacsModeEnabled()
                                             : gridlock::core::ConfigManager::instance().emacsModeEnabled());
  if (!vimEnabled && !emacsEnabled) {
    m_state->chrome.statusVimModeLabel->setVisible(false);
    m_state->chrome.statusVimPendingLabel->setVisible(false);
    return;
  }

  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString uiPtStr = QString::number(gridlock::core::ThemeManager::uiFont().pointSizeF(), 'g', 4);

  QString modeText;
  QString pendingText;
  QString bg = pal.headerHex;
  QString fg = pal.accentHex;

  if (emacsEnabled) {
    modeText = QStringLiteral("EMACS");
    if (sv && sv->editorController()) {
      modeText = sv->editorController()->emacs_handler().mode_indicator_text();
      pendingText = sv->editorController()->emacs_handler().pending_keys_text();
      if (sv->editorController()->emacs_handler().is_mark_active()) {
        bg = pal.warningBgHex;
        fg = pal.warningHex;
      }
    }
  } else {
    modeText = QStringLiteral("-- NORMAL --");
    core::editor::VimMode mode = core::editor::VimMode::Normal;
    if (sv && sv->editorController()) {
      mode = sv->editorController()->vim_mode();
      modeText = sv->editorController()->vim_handler().mode_indicator_text();
      pendingText = sv->editorController()->vim_handler().pending_keys_text();
    }
    bg = (mode == core::editor::VimMode::Insert)   ? pal.successBgHex
         : (mode == core::editor::VimMode::Normal) ? pal.headerHex
                                                   : pal.warningBgHex;
    fg = (mode == core::editor::VimMode::Insert)   ? pal.successHex
         : (mode == core::editor::VimMode::Normal) ? pal.accentHex
                                                   : pal.warningHex;
  }

  if (gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(QColor(fg), QColor(bg)) < 4.5) {
    fg = pal.contrastTextFor(bg);
  }
  m_state->chrome.statusVimModeLabel->setText(modeText);
  m_state->chrome.statusVimModeLabel->setStyleSheet(
      QStringLiteral("color: %1; background: %2; border: 1px solid %1; border-radius: 3px; "
                     "padding: 1px 8px; font-family: %3; font-size: %4pt; font-weight: 700; margin-right: 4px;")
          .arg(fg, bg, uiStack, uiPtStr));
  m_state->chrome.statusVimModeLabel->setVisible(true);

  m_state->chrome.statusVimPendingLabel->setText(pendingText);
  m_state->chrome.statusVimPendingLabel->setStyleSheet(
      QStringLiteral("color: %1; font-family: %2; font-size: %3pt; font-weight: 700; padding: 1px 6px;")
          .arg(pal.textHex, uiStack, uiPtStr));
  m_state->chrome.statusVimPendingLabel->setVisible(!pendingText.isEmpty());
}

}  // namespace gridlock::ui
