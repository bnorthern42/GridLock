/**
 * @file GitDockWidget.cpp
 * @brief Implementation of GitDockWidget shell hosting focused single-purpose Git workflow tabs.
 */

#include "GitDockWidget.hpp"
#include "DetachablePaneHost.hpp"
#include "GitBisectTab.hpp"
#include "GitBranchesTagsRemotesTab.hpp"
#include "GitCommitGraphView.hpp"
#include "GitHistoryBisectTab.hpp"
#include "GitNotesTab.hpp"
#include "GitPaneLayoutController.hpp"
#include "GitPatchEmailDialog.hpp"
#include "GitPlumbingInspectorDialog.hpp"
#include "GitStagingTab.hpp"
#include "GitStashesTab.hpp"
#include "GitWorktreesMaintenanceTab.hpp"
#include "../../../core/git/GitRepoLocator.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAction>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QShowEvent>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

GitDockWidget::GitDockWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("GitDockWidget"));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  m_stack = new QStackedWidget(this);
  m_stack->setObjectName(QStringLiteral("gitDockStack"));

  m_emptyStateView = new EmptyStateItemView<QListWidget>(
      []() {
        return QObject::tr(
            "No Git repository open. Open a Git workspace to manage changes, stashes, graph, and branches.");
      },
      m_stack);
  m_emptyStateView->setObjectName(QStringLiteral("gitDockEmptyStateView"));
  m_emptyStateView->setFrameShape(QFrame::NoFrame);
  m_emptyStateView->setAccessibleName(tr("Git dock empty state"));

  m_tabs = new QTabWidget(m_stack);
  m_tabs->setObjectName(QStringLiteral("gitDockTabs"));
  m_tabs->setDocumentMode(true);
  if (QTabBar* tb = m_tabs->tabBar()) {
    tb->setAccessibleName(tr("Git workflow tabs"));
    tb->setUsesScrollButtons(true);
    tb->setElideMode(Qt::ElideNone);
  }

  m_stagingTab = new GitStagingTab(m_tabs);
  m_stashesTab = new GitStashesTab(m_tabs);
  m_graphView = new GitCommitGraphView(m_tabs);
  m_reflogTab = new GitHistoryBisectTab(m_tabs);
  m_bisectTab = new GitBisectTab(m_tabs);
  m_branchesTab = new GitBranchesTagsRemotesTab(m_tabs);
  m_worktreesTab = new GitWorktreesMaintenanceTab(m_tabs);
  m_notesTab = new GitNotesTab(m_tabs);

  m_tabs->addTab(m_stagingTab, tr("Changes"));
  m_tabs->addTab(m_stashesTab, tr("Stashes"));
  m_tabs->addTab(m_graphView, tr("Graph"));
  m_tabs->addTab(m_reflogTab, tr("Reflog"));
  m_tabs->addTab(m_bisectTab, tr("Bisect"));
  m_tabs->addTab(m_branchesTab, tr("Branches"));
  m_tabs->addTab(m_worktreesTab, tr("Worktrees"));
  m_tabs->addTab(m_notesTab, tr("Notes"));

  m_stagingHost = new DetachablePaneHost(
      QStringLiteral("git.staging"), tr("Git Changes"), m_stagingTab, this);
  m_stagingHost->attachToTabSlot(m_tabs, tr("Changes"));

  m_stashesHost = new DetachablePaneHost(
      QStringLiteral("git.stashes"), tr("Git Stashes"), m_stashesTab, this);
  m_stashesHost->attachToTabSlot(m_tabs, tr("Stashes"));

  m_graphHost = new DetachablePaneHost(
      QStringLiteral("git.graph"), tr("Commit Graph"), m_graphView, this);
  m_graphHost->attachToTabSlot(m_tabs, tr("Graph"));
  m_graphHost->attachToggleButton(m_graphView->popOutButton());
  connect(m_graphView, &GitCommitGraphView::moveMenuRequested, this,
          [this](const QPoint& globalPos) {
            if (m_graphHost) m_graphHost->showContextMenu(globalPos, m_graphView);
          });

  m_reflogHost = new DetachablePaneHost(
      QStringLiteral("git.reflog"), tr("Git Reflog"), m_reflogTab, this);
  m_reflogHost->attachToTabSlot(m_tabs, tr("Reflog"));

  m_bisectHost = new DetachablePaneHost(
      QStringLiteral("git.bisect"), tr("Git Bisect"), m_bisectTab, this);
  m_bisectHost->attachToTabSlot(m_tabs, tr("Bisect"));

  m_branchesHost = new DetachablePaneHost(
      QStringLiteral("git.branches"), tr("Git Branches"), m_branchesTab, this);
  m_branchesHost->attachToTabSlot(m_tabs, tr("Branches"));

  m_worktreesHost = new DetachablePaneHost(
      QStringLiteral("git.worktrees"), tr("Git Worktrees"), m_worktreesTab, this);
  m_worktreesHost->attachToTabSlot(m_tabs, tr("Worktrees"));

  m_notesHost = new DetachablePaneHost(
      QStringLiteral("git.notes"), tr("Git Notes"), m_notesTab, this);
  m_notesHost->attachToTabSlot(m_tabs, tr("Notes"));

  // Left-aligned Pop Out / Redock button right next to the Git tab strip.
  m_leftCorner = new QWidget(m_tabs);
  m_leftCorner->setObjectName(QStringLiteral("gitDockLeftCorner"));
  m_leftCorner->setContextMenuPolicy(Qt::CustomContextMenu);
  auto* leftLay = new QHBoxLayout(m_leftCorner);
  leftLay->setContentsMargins(2, 0, 2, 0);
  leftLay->setSpacing(3);
  m_tabPopOutBtn = DetachablePaneHost::createPopOutToolButton(
      m_leftCorner, QStringLiteral("gitDockPopOutBtn"), tr("Active Git Pane"));
  connect(m_tabPopOutBtn, &QToolButton::clicked, this, [this]() {
    if (DetachablePaneHost* host = paneHostForTabIndex(m_tabs ? m_tabs->currentIndex() : -1)) {
      host->togglePopOut();
    }
  });
  connect(m_leftCorner, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    if (DetachablePaneHost* host = paneHostForTabIndex(m_tabs ? m_tabs->currentIndex() : -1);
        host && m_leftCorner) {
      host->showContextMenu(m_leftCorner->mapToGlobal(pos), m_leftCorner);
    }
  });
  leftLay->addWidget(m_tabPopOutBtn);
  m_tabs->setCornerWidget(m_leftCorner, Qt::TopLeftCorner);

  for (DetachablePaneHost* h :
       {m_stagingHost, m_stashesHost, m_graphHost, m_reflogHost, m_bisectHost,
        m_branchesHost, m_worktreesHost, m_notesHost}) {
    connect(h, &DetachablePaneHost::locationChanged, this,
            [this](const QString&, PaneDockArea) { syncActiveTabPopOutButton(); });
  }
  if (QTabBar* tb = m_tabs->tabBar()) {
    tb->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tb, &QTabBar::customContextMenuRequested, this, [this, tb](const QPoint& pos) {
      int idx = tb->tabAt(pos);
      if (idx < 0) idx = tb->currentIndex();
      if (DetachablePaneHost* host = paneHostForTabIndex(idx)) {
        host->showContextMenu(tb->mapToGlobal(pos), tb);
      }
    });
  }

  // Single compact "More" dropdown button in the top-right corner so tab labels stay uncrowded.
  m_rightCorner = new QWidget(m_tabs);
  m_rightCorner->setObjectName(QStringLiteral("gitDockRightCorner"));
  auto* cornerLay = new QHBoxLayout(m_rightCorner);
  cornerLay->setContentsMargins(2, 0, 2, 0);
  cornerLay->setSpacing(2);

  m_moreBtn = new QToolButton(m_rightCorner);
  m_moreBtn->setObjectName(QStringLiteral("gitDockMoreBtn"));
  m_moreBtn->setText(tr("More"));
  m_moreBtn->setToolTip(tr("Patches & Email, Plumbing Inspector, and Git Command Runner"));
  m_moreBtn->setAccessibleName(tr("More Git tools menu"));
  m_moreBtn->setPopupMode(QToolButton::InstantPopup);
  m_moreBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);

  m_moreMenu = new QMenu(m_moreBtn);
  m_moreMenu->setObjectName(QStringLiteral("gitDockMoreMenu"));
  QAction* patchAct = m_moreMenu->addAction(tr("Patches && Email..."));
  patchAct->setObjectName(QStringLiteral("gitDockMorePatchEmailAction"));
  connect(patchAct, &QAction::triggered, this, [this]() { openPatchEmailDialog(0); });

  QAction* plumbingAct = m_moreMenu->addAction(tr("Plumbing Inspector..."));
  plumbingAct->setObjectName(QStringLiteral("gitDockMorePlumbingAction"));
  connect(plumbingAct, &QAction::triggered, this,
          [this]() { openPlumbingInspectorDialog(0, false); });

  QAction* runCmdAct = m_moreMenu->addAction(tr("Run Git Command..."));
  runCmdAct->setObjectName(QStringLiteral("gitDockMoreRunCommandAction"));
  connect(runCmdAct, &QAction::triggered, this,
          [this]() { openPlumbingInspectorDialog(1, true); });

  m_moreBtn->setMenu(m_moreMenu);
  cornerLay->addWidget(m_moreBtn);
  m_tabs->setCornerWidget(m_rightCorner, Qt::TopRightCorner);

  // Cross-tab signal wiring.
  connect(m_stagingTab, &GitStagingTab::openFileRequested, this,
          &GitDockWidget::openFileRequested);
  connect(m_stashesTab, &GitStashesTab::stashMutationCompleted, this, [this]() {
    if (m_tabLoaded[TabChanges] && m_stagingTab) m_stagingTab->scheduleRefresh();
  });
  connect(m_graphView, &GitCommitGraphView::openCommitNoteRequested, this,
          [this](const QString& commitHash) { openCommitNotes(commitHash); });
  connect(m_graphView, &GitCommitGraphView::openFileRequested, this,
          &GitDockWidget::openFileRequested);
  connect(m_graphView, &GitCommitGraphView::openBisectRequested, this,
          &GitDockWidget::openBisectTab);
  connect(m_reflogTab, &GitHistoryBisectTab::openCommitNoteRequested, this,
          [this](const QString& commitHash) { openCommitNotes(commitHash); });
  connect(m_reflogTab, &GitHistoryBisectTab::startBisectRequested, this,
          [this](const QString& commitHash) {
            openBisectTab();
            if (m_bisectTab) m_bisectTab->startBisectAt(commitHash);
          });
  connect(m_bisectTab, &GitBisectTab::bisectStateChanged, this,
          [this](bool active, const QString& summary) {
            if (m_graphView) m_graphView->setBisectActive(active, summary);
          });
  connect(m_bisectTab, &GitBisectTab::bisectMutatedHistory, this, [this]() {
    if (m_tabLoaded[TabGraph] && m_graphView) m_graphView->scheduleRefresh();
    if (m_tabLoaded[TabReflog] && m_reflogTab) m_reflogTab->scheduleRefresh();
  });
  connect(m_worktreesTab, &GitWorktreesMaintenanceTab::openWorktreeRequested, this,
          &GitDockWidget::openWorktreeRequested);
  connect(m_tabs, &QTabWidget::currentChanged, this, [this](int idx) {
    ensureTabLoaded(idx);
    syncActiveTabPopOutButton();
  });

  m_stack->addWidget(m_emptyStateView);
  m_stack->addWidget(m_tabs);
  m_stack->setCurrentWidget(m_emptyStateView);
  root->addWidget(m_stack, 1);

  m_emptyActionsBar = new QWidget(this);
  m_emptyActionsBar->setObjectName(QStringLiteral("gitDockEmptyActionsBar"));
  auto* emptyBarLay = new QHBoxLayout(m_emptyActionsBar);
  emptyBarLay->setContentsMargins(8, 6, 8, 8);
  emptyBarLay->setSpacing(8);
  emptyBarLay->addStretch(1);
  m_emptyInitRepoBtn = new QPushButton(tr("Init Repository..."), m_emptyActionsBar);
  m_emptyInitRepoBtn->setObjectName(QStringLiteral("gitEmptyInitRepoBtn"));
  m_emptyInitRepoBtn->setAccessibleName(tr("Initialize a new Git repository"));
  m_emptyInitRepoBtn->setToolTip(tr("Initialize a new Git repository in the current folder."));
  connect(m_emptyInitRepoBtn, &QPushButton::clicked, this, &GitDockWidget::initRepoRequested);
  auto* cloneBtn = new QPushButton(tr("Clone Repository..."), m_emptyActionsBar);
  cloneBtn->setObjectName(QStringLiteral("gitEmptyCloneRepoBtn"));
  cloneBtn->setAccessibleName(tr("Clone a Git repository"));
  connect(cloneBtn, &QPushButton::clicked, this, &GitDockWidget::cloneRepoRequested);
  emptyBarLay->addWidget(m_emptyInitRepoBtn);
  emptyBarLay->addWidget(cloneBtn);
  emptyBarLay->addStretch(1);
  root->addWidget(m_emptyActionsBar, 0);

  reloadStyle();
  auto& tm = core::ThemeManager::instance();
  connect(&tm, &core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });
}

void GitDockWidget::setRepositoryRoot(const QString& repoRoot) {
  const QString clean = repoRoot.trimmed();
  const auto repoInfo = core::git::GitRepoLocator::locate(clean);
  const bool validRepo = repoInfo.valid;
  const bool hasDir = !clean.isEmpty() && QFileInfo(clean).isDir();
  if (m_emptyInitRepoBtn) {
    m_emptyInitRepoBtn->setEnabled(hasDir && !validRepo);
    m_emptyInitRepoBtn->setToolTip(
        validRepo ? tr("A Git repository already exists at %1.").arg(repoInfo.workTreeRoot)
                  : (!hasDir ? tr("Open a folder first to initialize a Git repository.")
                             : tr("Initialize a new Git repository in the current folder.")));
  }
  const QString nextRoot = validRepo ? repoInfo.workTreeRoot : QString();
  if (nextRoot == m_repoRoot && (!m_repoRoot.isEmpty() || !validRepo)) {
    return;
  }
  ++m_repoGeneration;
  m_repoRoot = nextRoot;
  for (bool& loaded : m_tabLoaded) loaded = false;

  if (m_stack) {
    m_stack->setCurrentWidget(validRepo ? static_cast<QWidget*>(m_tabs)
                                        : static_cast<QWidget*>(m_emptyStateView));
  }
  if (m_emptyActionsBar) m_emptyActionsBar->setVisible(!validRepo);
  if (m_stagingTab) m_stagingTab->setRepositoryRoot(m_repoRoot, false);
  if (m_stashesTab) m_stashesTab->setRepositoryRoot(m_repoRoot, false);
  if (m_graphView) m_graphView->setRepositoryRoot(m_repoRoot, false);
  if (m_reflogTab) m_reflogTab->setRepositoryRoot(m_repoRoot, false);
  if (m_bisectTab) m_bisectTab->setRepositoryRoot(m_repoRoot, false);
  if (m_branchesTab) m_branchesTab->setRepositoryRoot(m_repoRoot, false);
  if (m_worktreesTab) m_worktreesTab->setRepositoryRoot(m_repoRoot, false);
  if (m_notesTab) m_notesTab->setRepositoryRoot(m_repoRoot, false);
  if (m_plumbingDialog) m_plumbingDialog->setRepositoryRoot(m_repoRoot);

  if (validRepo) scheduleActiveTabLoad();
}

void GitDockWidget::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!m_repoRoot.isEmpty()) scheduleActiveTabLoad();
}

void GitDockWidget::scheduleActiveTabLoad() {
  if (m_repoRoot.isEmpty() || !m_tabs) return;
  const uint64_t gen = m_repoGeneration;
  QTimer::singleShot(0, this, [this, gen]() {
    if (gen != m_repoGeneration || m_repoRoot.isEmpty() || !m_tabs) return;
    ensureTabLoaded(m_tabs->currentIndex());
  });
}

void GitDockWidget::ensureTabLoaded(int index) {
  if (m_repoRoot.isEmpty() || index < 0 || index >= TabCount || m_tabLoaded[index]) return;
  m_tabLoaded[index] = true;
  switch (index) {
    case TabChanges:
      if (m_stagingTab) m_stagingTab->scheduleRefresh();
      break;
    case TabStashes:
      if (m_stashesTab) m_stashesTab->scheduleRefresh();
      break;
    case TabGraph:
      if (m_graphView) m_graphView->scheduleRefresh();
      break;
    case TabReflog:
      if (m_reflogTab) m_reflogTab->scheduleRefresh();
      break;
    case TabBisect:
      if (m_bisectTab) m_bisectTab->scheduleRefresh();
      break;
    case TabBranches:
      if (m_branchesTab) m_branchesTab->scheduleRefresh();
      break;
    case TabWorktrees:
      if (m_worktreesTab) m_worktreesTab->scheduleRefresh();
      break;
    case TabNotes:
      if (m_notesTab) m_notesTab->scheduleRefresh();
      break;
    default:
      break;
  }
}

void GitDockWidget::openCommitNotes(const QString& commitHash, const QString& ref) {
  if (m_repoRoot.isEmpty() || !m_tabs || !m_notesTab) return;
  if (m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_notesTab);
  ensureTabLoaded(TabNotes);
  m_notesTab->focusCommitNote(commitHash, ref);
}

void GitDockWidget::openChangesTab() {
  if (!m_tabs || !m_stagingTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_stagingTab);
  ensureTabLoaded(TabChanges);
}

void GitDockWidget::openStashesTab() {
  if (!m_tabs || !m_stashesTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_stashesTab);
  ensureTabLoaded(TabStashes);
}

void GitDockWidget::openGraphTab() {
  if (!m_tabs || !m_graphView) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_graphView);
  ensureTabLoaded(TabGraph);
}

void GitDockWidget::openReflogTab() {
  if (!m_tabs || !m_reflogTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_reflogTab);
  ensureTabLoaded(TabReflog);
  m_reflogTab->focusReflogSection();
}

void GitDockWidget::openBisectTab() {
  if (!m_tabs || !m_bisectTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_bisectTab);
  ensureTabLoaded(TabBisect);
}

void GitDockWidget::openNotesTab() {
  if (!m_tabs || !m_notesTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_notesTab);
  ensureTabLoaded(TabNotes);
}

void GitDockWidget::openHistoryTab(bool focusReflog, bool focusBisect) {
  if (focusBisect) {
    openBisectTab();
  } else if (focusReflog) {
    openReflogTab();
  } else {
    openGraphTab();
  }
}

void GitDockWidget::openWorktreesTab() {
  if (!m_tabs || !m_worktreesTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_worktreesTab);
  ensureTabLoaded(TabWorktrees);
}

void GitDockWidget::openBranchesTab(bool focusGrep) {
  if (!m_tabs || !m_branchesTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_branchesTab);
  ensureTabLoaded(TabBranches);
  if (focusGrep) m_branchesTab->focusGrepInput();
}

void GitDockWidget::openPatchEmailDialog(int initialTab) {
  GitPatchEmailDialog dlg(m_repoRoot, initialTab, this);
  dlg.exec();
}

void GitDockWidget::openPlumbingInspectorDialog(int initialTab, bool focusRunner) {
  if (!m_plumbingDialog) {
    m_plumbingDialog = new GitPlumbingInspectorDialog(m_repoRoot, initialTab, this);
    m_plumbingDialog->setAttribute(Qt::WA_DeleteOnClose, true);
  } else {
    m_plumbingDialog->setRepositoryRoot(m_repoRoot);
    m_plumbingDialog->selectTab(initialTab, focusRunner);
  }
  m_plumbingDialog->show();
  m_plumbingDialog->raise();
  m_plumbingDialog->activateWindow();
}

void GitDockWidget::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const QString codeStack = core::ThemeManager::codeFontCssStack();
  const qreal baseUiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const qreal baseCodePt = codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 9.0;
  const QString uiPt = QString::number((std::max)(8.0, baseUiPt), 'f', 1);
  const QString codePt = QString::number((std::max)(8.0, baseCodePt), 'f', 1);
  const int ctrlH = (std::max)(20, QFontMetrics(uiF).height() + 4);

  setStyleSheet(QStringLiteral(
      "QWidget#GitDockWidget { background-color: %1; color: %2; font-family: %8; font-size: %10pt; }"
      "QListWidget#gitDockEmptyStateView { background-color: %1; color: %2; border: none; }"
      "QTabWidget#gitDockTabs::pane { border: none; border-top: 1px solid %4; background-color: %1; }"
      "QTabWidget#gitDockTabs QTabBar { background-color: %17; }"
      "QTabWidget#gitDockTabs QTabBar::tab { background-color: %17; color: %16; border-right: 1px solid %4; "
      "  padding: 3px 9px; min-height: %12px; font-family: %8; font-size: %10pt; font-weight: 500; }"
      "QTabWidget#gitDockTabs QTabBar::tab:selected { background-color: %1; color: %2; "
      "  border-bottom: 2px solid %6; font-weight: 600; }"
      "QWidget#GitDockWidget QPushButton { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 1px 8px; min-height: %12px; font-family: %8; font-size: %10pt; font-weight: 400; }"
      "QWidget#GitDockWidget QPushButton#gitCommitSubmitBtn { font-weight: 500; }"
      "QWidget#GitDockWidget QPushButton:hover { background-color: %5; border-color: %6; }"
      "QWidget#GitDockWidget QPushButton:pressed { background-color: %4; border-color: %6; }"
      "QWidget#GitDockWidget QPushButton:checked { background-color: %6; color: %7; border-color: %6; }"
      "QWidget#GitDockWidget QPushButton:focus { border: 1.5px solid %6; outline: none; }"
      "QWidget#GitDockWidget QPushButton:disabled { background-color: %13; color: %14; border-color: %4; }"
      "QWidget#GitDockWidget QToolButton#gitDockMoreBtn { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 1px 14px 1px 7px; min-height: %12px; font-family: %8; font-size: %10pt; font-weight: 400; }"
      "QWidget#GitDockWidget QToolButton#gitDockMoreBtn:hover { background-color: %5; border-color: %6; }"
      "QWidget#GitDockWidget QToolButton[paneHostRole=\"popout\"] { padding: 1px 3px; min-height: %12px; border: none; }"
      "QWidget#GitDockWidget QCheckBox { font-weight: 400; }"
      "QWidget#GitDockWidget QLineEdit, QWidget#GitDockWidget QComboBox, QWidget#GitDockWidget QSpinBox { "
      "  background-color: %15; color: %2; border: 1px solid %4; border-radius: 3px; padding: 1px 5px; "
      "  min-height: %12px; font-family: %8; font-size: %10pt; }"
      "QWidget#GitDockWidget QLineEdit:focus, QWidget#GitDockWidget QComboBox:focus, "
      "  QWidget#GitDockWidget QSpinBox:focus { border: 1.5px solid %6; }"
      "QWidget#GitDockWidget QPlainTextEdit { background-color: %15; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; font-family: %9; font-size: %11pt; }"
      "QWidget#GitDockWidget QPlainTextEdit:focus { border: 1.5px solid %6; }"
      "QWidget#GitDockWidget QTableWidget { background-color: %1; alternate-background-color: %3; color: %2; "
      "  border: 1px solid %4; font-family: %9; font-size: %11pt; }"
      "QWidget#GitDockWidget QHeaderView::section { background-color: %17; color: %2; border: none; "
      "  border-right: 1px solid %4; border-bottom: 1px solid %4; padding: 2px 6px; font-family: %8; font-size: %10pt; font-weight: 500; }")
                    .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
                         pal.hoverHex, pal.accentHex, pal.accentTextHex, uiStack, codeStack)
                    .arg(uiPt, codePt)
                    .arg(ctrlH)
                    .arg(pal.disabledBgHex, pal.disabledTextHex, pal.inputHex, pal.mutedTextHex, pal.headerHex));

  if (m_leftCorner) {
    m_leftCorner->setStyleSheet(DetachablePaneHost::hostHeaderStyleSheet(
        QStringLiteral("gitDockLeftCorner"), QStringLiteral("gitDockLeftCornerLabel")));
  }
  if (m_stagingTab) m_stagingTab->reloadStyle();
  if (m_stashesTab) m_stashesTab->reloadStyle();
  if (m_graphView) m_graphView->reloadStyle();
  if (m_reflogTab) m_reflogTab->reloadStyle();
  if (m_bisectTab) m_bisectTab->reloadStyle();
  if (m_branchesTab) m_branchesTab->reloadStyle();
  if (m_worktreesTab) m_worktreesTab->reloadStyle();
  if (m_notesTab) m_notesTab->reloadStyle();
  syncActiveTabPopOutButton();
}

DetachablePaneHost* GitDockWidget::paneHostForTabIndex(int index) const noexcept {
  switch (index) {
    case TabChanges:
      return m_stagingHost;
    case TabStashes:
      return m_stashesHost;
    case TabGraph:
      return m_graphHost;
    case TabReflog:
      return m_reflogHost;
    case TabBisect:
      return m_bisectHost;
    case TabBranches:
      return m_branchesHost;
    case TabWorktrees:
      return m_worktreesHost;
    case TabNotes:
      return m_notesHost;
    default:
      return nullptr;
  }
}

void GitDockWidget::syncActiveTabPopOutButton() {
  if (!m_tabPopOutBtn || !m_tabs) return;
  DetachablePaneHost* host = paneHostForTabIndex(m_tabs->currentIndex());
  if (!host) {
    m_tabPopOutBtn->setEnabled(false);
    return;
  }
  m_tabPopOutBtn->setEnabled(true);
  DetachablePaneHost::syncPopOutButtonVisuals(m_tabPopOutBtn, host->isFloating(), host->title());
}

void GitDockWidget::registerPanesWith(GitPaneLayoutController* controller) {
  if (!controller) return;
  controller->registerPane(m_stagingHost);
  controller->registerPane(m_stashesHost);
  controller->registerPane(m_graphHost);
  if (m_graphView && m_graphView->inspectorPaneHost()) {
    controller->registerPane(m_graphView->inspectorPaneHost());
  }
  controller->registerPane(m_reflogHost);
  controller->registerPane(m_bisectHost);
  controller->registerPane(m_branchesHost);
  controller->registerPane(m_worktreesHost);
  controller->registerPane(m_notesHost);
}

}  // namespace gridlock::ui
