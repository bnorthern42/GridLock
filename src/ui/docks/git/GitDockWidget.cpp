/**
 * @file GitDockWidget.cpp
 * @brief Implementation of GitDockWidget shell with Notes and Staging & Hunks tabs.
 */

#include "GitDockWidget.hpp"
#include "GitBranchesTagsRemotesTab.hpp"
#include "GitHistoryBisectTab.hpp"
#include "GitNotesTab.hpp"
#include "GitPatchEmailDialog.hpp"
#include "GitPlumbingInspectorDialog.hpp"
#include "GitStagingTab.hpp"
#include "GitWorktreesMaintenanceTab.hpp"
#include "../../../core/git/GitGutterWorker.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QDir>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QListWidget>
#include <QPushButton>
#include <QShowEvent>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

bool isGitRepositoryDir(const QString& dirPath) {
  const QString clean = dirPath.trimmed();
  if (clean.isEmpty() || !QFileInfo(clean).isDir()) return false;
  if (QFileInfo::exists(QDir(clean).filePath(QStringLiteral(".git")))) return true;
  return core::git::GitGutterWorker::isFileInGitRepo(QDir(clean).filePath(QStringLiteral("HEAD")));
}

}  // namespace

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
            "No Git repository open. Open a Git workspace to manage notes, staging, hunks, and stashes.");
      },
      m_stack);
  m_emptyStateView->setObjectName(QStringLiteral("gitDockEmptyStateView"));
  m_emptyStateView->setFrameShape(QFrame::NoFrame);
  m_emptyStateView->setAccessibleName(tr("Git dock empty state"));

  m_tabs = new QTabWidget(m_stack);
  m_tabs->setObjectName(QStringLiteral("gitDockTabs"));
  m_tabs->setDocumentMode(true);

  m_notesTab = new GitNotesTab(m_tabs);
  m_stagingTab = new GitStagingTab(m_tabs);
  m_historyTab = new GitHistoryBisectTab(m_tabs);
  m_worktreesTab = new GitWorktreesMaintenanceTab(m_tabs);
  m_branchesTab = new GitBranchesTagsRemotesTab(m_tabs);
  m_tabs->addTab(m_notesTab, tr("Notes"));
  m_tabs->addTab(m_stagingTab, tr("Staging && Hunks"));
  m_tabs->addTab(m_historyTab, tr("History, Reflog && Bisect"));
  m_tabs->addTab(m_worktreesTab, tr("Worktrees && Maintenance"));
  m_tabs->addTab(m_branchesTab, tr("Branches, Tags && Remotes"));

  auto* cornerWrap = new QWidget(m_tabs);
  auto* cornerLay = new QHBoxLayout(cornerWrap);
  cornerLay->setContentsMargins(2, 0, 2, 0);
  cornerLay->setSpacing(4);
  auto* patchBtn = new QPushButton(tr("Patches && Email..."), cornerWrap);
  patchBtn->setObjectName(QStringLiteral("gitDockPatchEmailBtn"));
  patchBtn->setAccessibleName(tr("Open Git Patches and Email workflows dialog"));
  connect(patchBtn, &QPushButton::clicked, this, [this]() { openPatchEmailDialog(0); });
  auto* plumbingBtn = new QPushButton(tr("Plumbing..."), cornerWrap);
  plumbingBtn->setObjectName(QStringLiteral("gitDockPlumbingBtn"));
  plumbingBtn->setAccessibleName(tr("Open Git Plumbing Inspector and Command Catalog"));
  connect(plumbingBtn, &QPushButton::clicked, this, [this]() { openPlumbingInspectorDialog(0, false); });
  cornerLay->addWidget(patchBtn);
  cornerLay->addWidget(plumbingBtn);
  m_tabs->setCornerWidget(cornerWrap, Qt::TopRightCorner);

  connect(m_stagingTab, &GitStagingTab::openFileRequested, this,
          &GitDockWidget::openFileRequested);
  connect(m_historyTab, &GitHistoryBisectTab::openCommitNoteRequested, this,
          [this](const QString& commitHash) { openCommitNotes(commitHash); });
  connect(m_historyTab, &GitHistoryBisectTab::openFileRequested, this,
          &GitDockWidget::openFileRequested);
  connect(m_worktreesTab, &GitWorktreesMaintenanceTab::openWorktreeRequested, this,
          &GitDockWidget::openWorktreeRequested);
  connect(m_tabs, &QTabWidget::currentChanged, this, [this](int idx) {
    ensureTabLoaded(idx);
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
  const bool validRepo = isGitRepositoryDir(clean);
  if (m_emptyInitRepoBtn) {
    m_emptyInitRepoBtn->setEnabled(!validRepo);
    m_emptyInitRepoBtn->setToolTip(
        validRepo ? tr("A Git repository already exists in this folder.")
                  : tr("Initialize a new Git repository in the current folder."));
  }
  const QString nextRoot = validRepo ? clean : QString();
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
  if (m_notesTab) m_notesTab->setRepositoryRoot(m_repoRoot, false);
  if (m_stagingTab) m_stagingTab->setRepositoryRoot(m_repoRoot, false);
  if (m_historyTab) m_historyTab->setRepositoryRoot(m_repoRoot, false);
  if (m_worktreesTab) m_worktreesTab->setRepositoryRoot(m_repoRoot, false);
  if (m_branchesTab) m_branchesTab->setRepositoryRoot(m_repoRoot, false);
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
  if (m_repoRoot.isEmpty() || index < 0 || index >= 5 || m_tabLoaded[index]) return;
  m_tabLoaded[index] = true;
  switch (index) {
    case 0:
      if (m_notesTab) m_notesTab->scheduleRefresh();
      break;
    case 1:
      if (m_stagingTab) m_stagingTab->scheduleRefresh();
      break;
    case 2:
      if (m_historyTab) m_historyTab->scheduleRefresh();
      break;
    case 3:
      if (m_worktreesTab) m_worktreesTab->scheduleRefresh();
      break;
    case 4:
      if (m_branchesTab) m_branchesTab->scheduleRefresh();
      break;
    default:
      break;
  }
}

void GitDockWidget::openCommitNotes(const QString& commitHash, const QString& ref) {
  if (m_repoRoot.isEmpty() || !m_tabs || !m_notesTab) return;
  if (m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_notesTab);
  ensureTabLoaded(0);
  m_notesTab->focusCommitNote(commitHash, ref);
}

void GitDockWidget::openNotesTab() {
  if (!m_tabs || !m_notesTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_notesTab);
  ensureTabLoaded(0);
}

void GitDockWidget::openHistoryTab(bool focusReflog, bool focusBisect) {
  if (!m_tabs || !m_historyTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_historyTab);
  ensureTabLoaded(2);
  if (focusBisect) m_historyTab->focusBisectSection();
  else if (focusReflog) m_historyTab->focusReflogSection();
}

void GitDockWidget::openWorktreesTab() {
  if (!m_tabs || !m_worktreesTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_worktreesTab);
  ensureTabLoaded(3);
}

void GitDockWidget::openBranchesTab(bool focusGrep) {
  if (!m_tabs || !m_branchesTab) return;
  if (!m_repoRoot.isEmpty() && m_stack) m_stack->setCurrentWidget(m_tabs);
  m_tabs->setCurrentWidget(m_branchesTab);
  ensureTabLoaded(4);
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
  const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);

  setStyleSheet(QStringLiteral(
      "QWidget#GitDockWidget { background-color: %1; color: %2; font-family: %8; font-size: %10pt; }"
      "QListWidget#gitDockEmptyStateView { background-color: %1; color: %2; border: none; }"
      "QTabWidget#gitDockTabs::pane { border: none; border-top: 1px solid %4; background-color: %1; }"
      "QTabWidget#gitDockTabs QTabBar { background-color: %17; }"
      "QTabWidget#gitDockTabs QTabBar::tab { background-color: %17; color: %16; border-right: 1px solid %4; "
      "  padding: 4px 12px; min-height: %12px; font-family: %8; font-size: %10pt; font-weight: 600; }"
      "QTabWidget#gitDockTabs QTabBar::tab:selected { background-color: %1; color: %2; border-bottom: 2px solid %6; }"
      "QWidget#GitDockWidget QPushButton { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 2px 9px; min-height: %12px; font-family: %8; font-size: %10pt; font-weight: 600; }"
      "QWidget#GitDockWidget QPushButton:hover { background-color: %5; border-color: %6; }"
      "QWidget#GitDockWidget QPushButton:pressed { background-color: %4; border-color: %6; }"
      "QWidget#GitDockWidget QPushButton:checked { background-color: %6; color: %7; border-color: %6; }"
      "QWidget#GitDockWidget QPushButton:focus { border: 1.5px solid %6; outline: none; }"
      "QWidget#GitDockWidget QPushButton:disabled { background-color: %13; color: %14; border-color: %4; }"
      "QWidget#GitDockWidget QLineEdit, QWidget#GitDockWidget QComboBox { background-color: %15; color: %2; "
      "  border: 1px solid %4; border-radius: 3px; padding: 2px 6px; min-height: %12px; font-family: %8; font-size: %10pt; }"
      "QWidget#GitDockWidget QLineEdit:focus, QWidget#GitDockWidget QComboBox:focus { border: 1.5px solid %6; }"
      "QWidget#GitDockWidget QPlainTextEdit { background-color: %15; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; font-family: %9; font-size: %11pt; }"
      "QWidget#GitDockWidget QPlainTextEdit:focus { border: 1.5px solid %6; }"
      "QWidget#GitDockWidget QTableWidget { background-color: %1; alternate-background-color: %3; color: %2; "
      "  border: 1px solid %4; font-family: %9; font-size: %11pt; }"
      "QWidget#GitDockWidget QHeaderView::section { background-color: %17; color: %2; border: none; "
      "  border-right: 1px solid %4; border-bottom: 1px solid %4; padding: 3px 6px; font-family: %8; font-size: %10pt; font-weight: 600; }")
                    .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
                         pal.hoverHex, pal.accentHex, pal.accentTextHex, uiStack, codeStack)
                    .arg(uiPt, codePt)
                    .arg(ctrlH)
                    .arg(pal.disabledBgHex, pal.disabledTextHex, pal.inputHex, pal.mutedTextHex, pal.headerHex));

  if (m_notesTab) m_notesTab->reloadStyle();
  if (m_stagingTab) m_stagingTab->reloadStyle();
  if (m_historyTab) m_historyTab->reloadStyle();
  if (m_worktreesTab) m_worktreesTab->reloadStyle();
  if (m_branchesTab) m_branchesTab->reloadStyle();
}

}  // namespace gridlock::ui
