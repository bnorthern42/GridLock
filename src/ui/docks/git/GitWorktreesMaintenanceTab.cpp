/**
 * @file GitWorktreesMaintenanceTab.cpp
 * @brief Implementation of the Worktrees, Submodules, LFS, rerere, and Bundle/Archive export tab.
 */

#include "GitWorktreesMaintenanceTab.hpp"
#include "GitAdminMaintenancePanel.hpp"
#include "GitDiffHighlighter.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileDialogHelper.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QDir>
#include <QFileDialog>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSizePolicy>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

QString submoduleStatusLabel(QChar code) {
  switch (code.toLatin1()) {
    case '-':
      return QObject::tr("Uninitialized");
    case '+':
      return QObject::tr("Modified");
    case 'U':
      return QObject::tr("Merge conflict");
    default:
      return QObject::tr("Clean");
  }
}

QString worktreeFlagsText(const core::git::GitWorktreeEntry& wt) {
  QStringList flags;
  if (wt.bare) flags << QObject::tr("Bare");
  if (wt.detached) flags << QObject::tr("Detached");
  if (wt.locked) {
    flags << (wt.lockReason.isEmpty() ? QObject::tr("Locked")
                                      : QObject::tr("Locked (%1)").arg(wt.lockReason));
  }
  if (wt.prunable) flags << QObject::tr("Prunable");
  return flags.isEmpty() ? QObject::tr("Active") : flags.join(QStringLiteral(", "));
}

bool isMutatingWorktreeOp(const QString& op) {
  return op == QLatin1String("worktree-add") || op == QLatin1String("worktree-remove") ||
         op == QLatin1String("worktree-lock") || op == QLatin1String("worktree-unlock") ||
         op == QLatin1String("worktree-prune");
}

bool isExportMaintenanceOp(const QString& op) {
  return op == QLatin1String("bundle-create") || op == QLatin1String("bundle-verify") ||
         op == QLatin1String("archive");
}

}  // namespace

GitWorktreesMaintenanceTab::GitWorktreesMaintenanceTab(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("GitWorktreesMaintenanceTab"));
  m_powerOps = new core::git::GitPowerOpsService(this);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(4, 2, 4, 2);
  root->setSpacing(3);

  auto* splitter = new QSplitter(Qt::Horizontal, this);
  splitter->setObjectName(QStringLiteral("gitWorktreesSplitter"));
  splitter->setChildrenCollapsible(false);

  // Left pane: full-height Worktrees table + single compact toolbar.
  auto* wtPane = new QWidget(splitter);
  auto* wtLayout = new QVBoxLayout(wtPane);
  wtLayout->setContentsMargins(0, 0, 0, 0);
  wtLayout->setSpacing(3);

  m_wtBar = new QWidget(wtPane);
  m_wtBar->setObjectName(QStringLiteral("gitWorktreesActionBar"));
  m_wtBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* wtBar = new QHBoxLayout(m_wtBar);
  wtBar->setContentsMargins(0, 0, 0, 0);
  wtBar->setSpacing(4);
  auto* wtHdr = new QLabel(tr("Worktrees"), m_wtBar);
  wtHdr->setObjectName(QStringLiteral("gitWorktreesSectionLabel"));

  m_openWtBtn = new QPushButton(tr("Open"), m_wtBar);
  m_openWtBtn->setObjectName(QStringLiteral("gitWorktreeOpenBtn"));
  m_openWtBtn->setAccessibleName(tr("Open selected Git worktree as workspace"));
  m_addWtBtn = new QPushButton(tr("Add..."), m_wtBar);
  m_addWtBtn->setObjectName(QStringLiteral("gitWorktreeAddBtn"));
  m_addWtBtn->setAccessibleName(tr("Add a new Git worktree"));
  m_lockWtBtn = new QPushButton(tr("Lock"), m_wtBar);
  m_lockWtBtn->setObjectName(QStringLiteral("gitWorktreeLockBtn"));
  m_lockWtBtn->setToolTip(tr("Toggle lock state of selected Git worktree"));
  m_lockWtBtn->setAccessibleName(tr("Toggle lock state of selected Git worktree"));
  m_removeWtBtn = new QPushButton(tr("Remove"), m_wtBar);
  m_removeWtBtn->setObjectName(QStringLiteral("gitWorktreeRemoveBtn"));
  m_removeWtBtn->setAccessibleName(tr("Remove selected Git worktree"));
  m_pruneWtBtn = new QPushButton(tr("Prune"), m_wtBar);
  m_pruneWtBtn->setObjectName(QStringLiteral("gitWorktreePruneBtn"));
  m_pruneWtBtn->setAccessibleName(tr("Prune stale Git worktree metadata"));
  m_refreshBtn = new QPushButton(tr("Refresh"), m_wtBar);
  m_refreshBtn->setObjectName(QStringLiteral("gitWorktreeRefreshBtn"));
  m_refreshBtn->setAccessibleName(tr("Refresh worktrees, submodules, LFS, and maintenance status"));

  wtBar->addWidget(wtHdr, 1);
  wtBar->addWidget(m_openWtBtn);
  wtBar->addWidget(m_addWtBtn);
  wtBar->addWidget(m_lockWtBtn);
  wtBar->addWidget(m_removeWtBtn);
  wtBar->addWidget(m_pruneWtBtn);
  wtBar->addWidget(m_refreshBtn);
  wtLayout->addWidget(m_wtBar);

  m_worktreesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No Git worktrees found."); },
      wtPane);
  m_worktreesTable->setObjectName(QStringLiteral("gitWorktreesTable"));
  m_worktreesTable->setColumnCount(4);
  m_worktreesTable->setHorizontalHeaderLabels({tr("Path"), tr("Branch"), tr("HEAD"), tr("Status")});
  m_worktreesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_worktreesTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_worktreesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_worktreesTable->setAlternatingRowColors(true);
  m_worktreesTable->verticalHeader()->setVisible(false);
  m_worktreesTable->horizontalHeader()->setStretchLastSection(true);
  m_worktreesTable->setAccessibleName(tr("Git worktrees table"));
  wtLayout->addWidget(m_worktreesTable, 1);

  // Right pane: switchable Maintenance & Output / Submodules alongside compact LFS & blame-ignore info.
  auto* rightPane = new QWidget(splitter);
  auto* rightLayout = new QVBoxLayout(rightPane);
  rightLayout->setContentsMargins(0, 0, 0, 0);
  rightLayout->setSpacing(3);

  m_rightBar = new QWidget(rightPane);
  m_rightBar->setObjectName(QStringLiteral("gitWorktreesRightHeaderBar"));
  m_rightBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* rightHdrLay = new QHBoxLayout(m_rightBar);
  rightHdrLay->setContentsMargins(0, 0, 0, 0);
  rightHdrLay->setSpacing(4);

  m_maintPageBtn = new QPushButton(tr("Maintenance"), m_rightBar);
  m_maintPageBtn->setObjectName(QStringLiteral("gitWorktreesShowMaintBtn"));
  m_maintPageBtn->setAccessibleName(tr("Show Git repository maintenance and export tools"));
  m_maintPageBtn->setCheckable(true);
  m_maintPageBtn->setChecked(true);

  m_submodulesPageBtn = new QPushButton(tr("Submodules"), m_rightBar);
  m_submodulesPageBtn->setObjectName(QStringLiteral("gitWorktreesShowSubmodulesBtn"));
  m_submodulesPageBtn->setAccessibleName(tr("Show Git submodules status table"));
  m_submodulesPageBtn->setCheckable(true);

  connect(m_maintPageBtn, &QPushButton::clicked, this, [this]() { selectRightPage(0); });
  connect(m_submodulesPageBtn, &QPushButton::clicked, this, [this]() { selectRightPage(1); });

  m_lfsStatusLabel = new QLabel(tr("Git LFS: Unknown"), m_rightBar);
  m_lfsStatusLabel->setObjectName(QStringLiteral("gitLfsStatusLabel"));
  m_lfsStatusLabel->setAccessibleName(tr("Git LFS status summary"));
  m_lfsStatusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  m_lfsStatusLabel->setMinimumWidth(0);

  m_blameIgnoreRevsLabel = new QLabel(tr(".git-blame-ignore-revs: Not configured"), m_rightBar);
  m_blameIgnoreRevsLabel->setObjectName(QStringLiteral("gitBlameIgnoreRevsLabel"));
  m_blameIgnoreRevsLabel->setAccessibleName(tr("Git blame ignore revisions file status"));
  m_blameIgnoreRevsLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  m_blameIgnoreRevsLabel->setMinimumWidth(0);

  rightHdrLay->addWidget(m_maintPageBtn);
  rightHdrLay->addWidget(m_submodulesPageBtn);
  rightHdrLay->addWidget(m_lfsStatusLabel, 1);
  rightHdrLay->addWidget(m_blameIgnoreRevsLabel, 1);
  rightLayout->addWidget(m_rightBar);

  m_rightStack = new QStackedWidget(rightPane);
  m_rightStack->setObjectName(QStringLiteral("gitWorktreesRightStack"));

  // Page 0: Maintenance controls + command output.
  auto* maintPage = new QWidget(m_rightStack);
  auto* maintPageLay = new QVBoxLayout(maintPage);
  maintPageLay->setContentsMargins(0, 0, 0, 0);
  maintPageLay->setSpacing(3);

  m_maintBar = new QWidget(maintPage);
  m_maintBar->setObjectName(QStringLiteral("gitMaintenanceActionBar"));
  m_maintBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* maintBar = new QHBoxLayout(m_maintBar);
  maintBar->setContentsMargins(0, 0, 0, 0);
  maintBar->setSpacing(4);

  m_adminPanel = new GitAdminMaintenancePanel(m_maintBar);
  connect(m_adminPanel, &GitAdminMaintenancePanel::outputProduced, this,
          [this](const QString& text) {
            selectRightPage(0);
            if (m_rerereOutput) m_rerereOutput->setPlainText(text);
          });
  connect(m_adminPanel, &GitAdminMaintenancePanel::statusMessage, this,
          [this](const QString& msg) {
            if (m_statusLabel) m_statusLabel->setText(msg);
            emit statusMessage(msg);
          });
  maintBar->addWidget(m_adminPanel);

  m_exportMenuBtn = new QPushButton(tr("Export"), m_maintBar);
  m_exportMenuBtn->setObjectName(QStringLiteral("gitExportMenuBtn"));
  m_exportMenuBtn->setToolTip(tr("Export and verify Git bundles or snapshot archives"));
  m_exportMenuBtn->setAccessibleName(tr("Export and verify Git bundles or snapshot archives"));
  auto* exportMenu = new QMenu(m_exportMenuBtn);
  exportMenu->addAction(tr("Export Git Bundle..."), this, &GitWorktreesMaintenanceTab::onExportBundle);
  exportMenu->addAction(tr("Verify Git Bundle..."), this, &GitWorktreesMaintenanceTab::onVerifyBundle);
  exportMenu->addSeparator();
  exportMenu->addAction(tr("Export Archive Snapshot..."), this, &GitWorktreesMaintenanceTab::onExportArchive);
  m_exportMenuBtn->setMenu(exportMenu);
  maintBar->addWidget(m_exportMenuBtn);

  m_rerereMenuBtn = new QPushButton(tr("Rerere"), m_maintBar);
  m_rerereMenuBtn->setObjectName(QStringLiteral("gitRerereMenuBtn"));
  m_rerereMenuBtn->setToolTip(tr("Inspect or clear Git rerere recorded conflict resolutions"));
  m_rerereMenuBtn->setAccessibleName(tr("Inspect or clear Git rerere recorded conflict resolutions"));
  auto* rerereMenu = new QMenu(m_rerereMenuBtn);
  rerereMenu->addAction(tr("Show Recorded Resolutions (Status)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->rerereStatus(m_repoRoot);
  });
  rerereMenu->addAction(tr("Show Recorded Resolution Diff"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->rerereDiff(m_repoRoot);
  });
  rerereMenu->addSeparator();
  rerereMenu->addAction(tr("Clear Rerere Cache..."), this, &GitWorktreesMaintenanceTab::onClearRerere);
  m_rerereMenuBtn->setMenu(rerereMenu);
  maintBar->addWidget(m_rerereMenuBtn);

  m_statusLabel = new QLabel(m_maintBar);
  m_statusLabel->setObjectName(QStringLiteral("gitMaintenanceStatusLabel"));
  m_statusLabel->setAccessibleName(tr("Git worktrees and maintenance status message"));
  m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  m_statusLabel->setMinimumWidth(0);
  maintBar->addWidget(m_statusLabel, 1);

  maintPageLay->addWidget(m_maintBar);
  updateMaintenanceButtonStates();

  m_rerereOutput = new QPlainTextEdit(maintPage);
  m_rerereOutput->setObjectName(QStringLiteral("gitRerereOutput"));
  m_rerereOutput->setReadOnly(true);
  m_rerereOutput->setPlaceholderText(tr("Rerere, bundle/archive, and repository maintenance output will appear here."));
  m_rerereOutput->setAccessibleName(tr("Git maintenance command output"));
  m_outputHighlighter = new GitDiffHighlighter(m_rerereOutput->document());
  maintPageLay->addWidget(m_rerereOutput, 1);
  m_rightStack->addWidget(maintPage);

  // Page 1: Submodules status table (full height).
  m_submodulesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No Git submodules configured in this repository."); },
      m_rightStack);
  m_submodulesTable->setObjectName(QStringLiteral("gitSubmodulesTable"));
  m_submodulesTable->setColumnCount(4);
  m_submodulesTable->setHorizontalHeaderLabels({tr("Status"), tr("Commit"), tr("Path"), tr("Describe")});
  m_submodulesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_submodulesTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_submodulesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_submodulesTable->setAlternatingRowColors(true);
  m_submodulesTable->verticalHeader()->setVisible(false);
  m_submodulesTable->horizontalHeader()->setStretchLastSection(true);
  m_submodulesTable->setAccessibleName(tr("Git submodules status table"));
  m_rightStack->addWidget(m_submodulesTable);

  rightLayout->addWidget(m_rightStack, 1);

  splitter->addWidget(wtPane);
  splitter->addWidget(rightPane);
  splitter->setStretchFactor(0, 48);
  splitter->setStretchFactor(1, 52);
  root->addWidget(splitter, 1);

  // Wire buttons
  connect(m_refreshBtn, &QPushButton::clicked, this, &GitWorktreesMaintenanceTab::refresh);
  connect(m_openWtBtn, &QPushButton::clicked, this, [this]() {
    const int row = selectedWorktreeRow();
    if (row >= 0 && row < m_worktrees.size()) {
      emit openWorktreeRequested(m_worktrees[row].path);
    }
  });
  connect(m_addWtBtn, &QPushButton::clicked, this, &GitWorktreesMaintenanceTab::onAddWorktree);
  connect(m_lockWtBtn, &QPushButton::clicked, this, &GitWorktreesMaintenanceTab::onToggleLockWorktree);
  connect(m_removeWtBtn, &QPushButton::clicked, this, &GitWorktreesMaintenanceTab::onRemoveWorktree);
  connect(m_pruneWtBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->worktreePrune(m_repoRoot);
  });

  // Wire service signals
  connect(m_powerOps, &core::git::GitPowerOpsService::worktreesListed, this,
          [this](quint64, const QVector<core::git::GitWorktreeEntry>& entries,
                 const core::git::GitOpResult& res) {
            m_worktreesInFlight = false;
            if (!res.ok) return;
            m_worktrees = entries;
            m_worktreesTable->setRowCount(entries.size());
            for (int r = 0; r < entries.size(); ++r) {
              const auto& wt = entries[r];
              m_worktreesTable->setItem(r, 0, new QTableWidgetItem(wt.path));
              m_worktreesTable->setItem(r, 1, new QTableWidgetItem(
                                                   wt.branch.isEmpty() ? tr("(detached)") : wt.branch));
              m_worktreesTable->setItem(r, 2, new QTableWidgetItem(wt.headHash.left(10)));
              m_worktreesTable->setItem(r, 3, new QTableWidgetItem(worktreeFlagsText(wt)));
            }
            m_worktreesTable->resizeColumnToContents(1);
            m_worktreesTable->resizeColumnToContents(2);
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::submodulesListed, this,
          [this](quint64, const QVector<core::git::GitSubmoduleEntry>& entries,
                 const core::git::GitOpResult& res) {
            m_submodulesInFlight = false;
            if (!res.ok) return;
            m_submodulesTable->setRowCount(entries.size());
            for (int r = 0; r < entries.size(); ++r) {
              const auto& sm = entries[r];
              m_submodulesTable->setItem(r, 0, new QTableWidgetItem(submoduleStatusLabel(sm.statusChar)));
              m_submodulesTable->setItem(r, 1, new QTableWidgetItem(sm.commitHash.left(10)));
              m_submodulesTable->setItem(r, 2, new QTableWidgetItem(sm.path));
              m_submodulesTable->setItem(r, 3, new QTableWidgetItem(sm.describe));
            }
            m_submodulesTable->resizeColumnToContents(0);
            m_submodulesTable->resizeColumnToContents(1);
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::lfsStatusReady, this,
          [this](quint64, const core::git::GitLfsStatus& status,
                 const core::git::GitOpResult&) {
            m_lfsInFlight = false;
            if (!status.available) {
              m_lfsStatusLabel->setText(tr("Git LFS: Not installed"));
            } else if (status.trackedPatterns.isEmpty()) {
              m_lfsStatusLabel->setText(tr("Git LFS: Available (no tracked patterns)"));
            } else {
              m_lfsStatusLabel->setText(tr("Git LFS: %1 pattern(s) tracked (%2)")
                                            .arg(status.trackedPatterns.size())
                                            .arg(status.trackedPatterns.mid(0, 3).join(QStringLiteral(", "))));
            }
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::rerereOutputReady, this,
          [this](quint64, const QString& op, const QString& output,
                 const core::git::GitOpResult& res) {
            selectRightPage(0);
            if (!res.ok) {
              m_rerereOutput->setPlainText(res.errorMessage);
            } else {
              m_rerereOutput->setPlainText(
                  output.trimmed().isEmpty() ? tr("%1: no recorded resolutions.").arg(op) : output);
            }
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitOpResult& res) {
            const bool isWtMut = isMutatingWorktreeOp(op);
            const bool isExp = isExportMaintenanceOp(op);
            if (!isWtMut && !isExp) return;
            const QString msg = res.ok ? tr("%1 completed.").arg(op)
                                       : tr("%1 failed: %2").arg(op, res.errorMessage);
            m_statusLabel->setText(msg);
            emit statusMessage(msg);
            if (isExp) {
              selectRightPage(0);
              const QString detail = res.ok
                                         ? (res.stdoutText.trimmed().isEmpty() ? msg : res.stdoutText)
                                         : res.errorMessage;
              m_rerereOutput->setPlainText(detail);
            }
            if (res.ok && isWtMut && !m_repoRoot.isEmpty() && !m_worktreesInFlight) {
              m_worktreesInFlight = true;
              m_powerOps->worktreeList(m_repoRoot);
            }
          });

  reloadStyle();
}

void GitWorktreesMaintenanceTab::selectRightPage(int index) {
  const int clamped = std::clamp(index, 0, 1);
  if (m_rightStack) m_rightStack->setCurrentIndex(clamped);
  if (m_maintPageBtn) m_maintPageBtn->setChecked(clamped == 0);
  if (m_submodulesPageBtn) m_submodulesPageBtn->setChecked(clamped == 1);
}

void GitWorktreesMaintenanceTab::setRepositoryRoot(const QString& repoRoot, bool loadNow) {
  ++m_generation;
  m_powerOps->cancelAll();
  m_refreshScheduled = false;
  m_worktreesInFlight = false;
  m_submodulesInFlight = false;
  m_lfsInFlight = false;
  m_repoRoot = repoRoot.trimmed();
  m_worktrees.clear();
  m_worktreesTable->setRowCount(0);
  m_submodulesTable->setRowCount(0);
  m_rerereOutput->clear();
  m_statusLabel->clear();
  if (m_adminPanel) m_adminPanel->setRepositoryRoot(m_repoRoot);
  updateMaintenanceButtonStates();
  m_lfsStatusLabel->setText(tr("Git LFS: Unknown"));
  updateBlameIgnoreIndicator();
  if (loadNow && !m_repoRoot.isEmpty()) scheduleRefresh();
}

void GitWorktreesMaintenanceTab::scheduleRefresh() {
  if (m_repoRoot.isEmpty() || m_refreshScheduled) return;
  m_refreshScheduled = true;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen]() {
    m_refreshScheduled = false;
    if (gen != m_generation || m_repoRoot.isEmpty()) return;
    refresh();
  });
}

void GitWorktreesMaintenanceTab::refresh() {
  if (m_repoRoot.isEmpty()) return;
  updateBlameIgnoreIndicator();
  if (!m_worktreesInFlight) {
    m_worktreesInFlight = true;
    m_powerOps->worktreeList(m_repoRoot);
  }
  if (!m_submodulesInFlight) {
    m_submodulesInFlight = true;
    m_powerOps->submoduleStatus(m_repoRoot);
  }
  if (!m_lfsInFlight) {
    m_lfsInFlight = true;
    m_powerOps->lfsStatus(m_repoRoot);
  }
}

void GitWorktreesMaintenanceTab::updateMaintenanceButtonStates() {
  const bool hasRepo = !m_repoRoot.isEmpty();
  const QString tip = hasRepo ? QString() : tr("Open a Git repository to use this action.");
  if (m_exportMenuBtn) {
    m_exportMenuBtn->setEnabled(hasRepo);
    m_exportMenuBtn->setToolTip(tip);
  }
  if (m_rerereMenuBtn) {
    m_rerereMenuBtn->setEnabled(hasRepo);
    m_rerereMenuBtn->setToolTip(tip);
  }
}

void GitWorktreesMaintenanceTab::updateBlameIgnoreIndicator() {
  if (m_repoRoot.isEmpty()) {
    m_blameIgnoreRevsLabel->setText(tr(".git-blame-ignore-revs: Not configured"));
    return;
  }
  const QString found = core::git::GitPowerOpsService::detectBlameIgnoreRevsFile(m_repoRoot);
  if (found.isEmpty()) {
    m_blameIgnoreRevsLabel->setText(tr(".git-blame-ignore-revs: Not configured"));
    m_blameIgnoreRevsLabel->setToolTip(tr("No .git-blame-ignore-revs file detected in repository root"));
  } else {
    const QString rel = QDir(m_repoRoot).relativeFilePath(found);
    m_blameIgnoreRevsLabel->setText(tr(".git-blame-ignore-revs: Active (%1)").arg(rel));
    m_blameIgnoreRevsLabel->setToolTip(found);
  }
}

int GitWorktreesMaintenanceTab::selectedWorktreeRow() const {
  return m_worktreesTable ? m_worktreesTable->currentRow() : -1;
}

void GitWorktreesMaintenanceTab::onAddWorktree() {
  if (m_repoRoot.isEmpty()) return;
  const QString targetDir = FileDialogHelper::getExistingDirectory(
      this, tr("Select Parent Directory for New Worktree"), m_repoRoot);
  if (targetDir.isEmpty()) return;

  bool ok = false;
  const QString branch = QInputDialog::getText(
      this, tr("Add Worktree"), tr("Branch name (new or existing):"),
      QLineEdit::Normal, QString(), &ok).trimmed();
  if (!ok || branch.isEmpty()) return;
  const QString wtPath = QDir(targetDir).filePath(QString(branch).replace(QLatin1Char('/'), QLatin1Char('-')));
  m_powerOps->worktreeAdd(m_repoRoot, wtPath, branch, true);
}

void GitWorktreesMaintenanceTab::onToggleLockWorktree() {
  if (m_repoRoot.isEmpty()) return;
  const int row = selectedWorktreeRow();
  if (row < 0 || row >= m_worktrees.size()) return;
  const auto& wt = m_worktrees[row];
  if (wt.locked) {
    m_powerOps->worktreeUnlock(m_repoRoot, wt.path);
  } else {
    m_powerOps->worktreeLock(m_repoRoot, wt.path);
  }
}

void GitWorktreesMaintenanceTab::onRemoveWorktree() {
  if (m_repoRoot.isEmpty()) return;
  const int row = selectedWorktreeRow();
  if (row < 0 || row >= m_worktrees.size()) return;
  const auto& wt = m_worktrees[row];
  const auto reply = QMessageBox::warning(
      this, tr("Remove Git Worktree"),
      tr("Remove worktree at '%1'? Uncommitted changes inside it may be lost.").arg(wt.path),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (reply != QMessageBox::Yes) return;
  m_powerOps->worktreeRemove(m_repoRoot, wt.path, false);
}

void GitWorktreesMaintenanceTab::onClearRerere() {
  if (m_repoRoot.isEmpty()) return;
  const auto reply = QMessageBox::warning(
      this, tr("Clear Rerere Cache"),
      tr("Run 'git rerere gc' to prune old recorded conflict resolutions?"),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (reply != QMessageBox::Yes) return;
  m_powerOps->rerereGc(m_repoRoot);
}

void GitWorktreesMaintenanceTab::onExportBundle() {
  if (m_repoRoot.isEmpty()) return;
  const QString outFile = FileDialogHelper::getSaveFileName(
      this, tr("Export Git Bundle"), m_repoRoot, QStringLiteral("repo.bundle"),
      tr("Git Bundles (*.bundle);;All Files (*)"));
  if (outFile.isEmpty()) return;
  m_powerOps->bundleCreate(m_repoRoot, outFile);
}

void GitWorktreesMaintenanceTab::onVerifyBundle() {
  if (m_repoRoot.isEmpty()) return;
  const QString inFile = FileDialogHelper::getOpenFileName(
      this, tr("Verify Git Bundle"), m_repoRoot,
      tr("Git Bundles (*.bundle);;All Files (*)"));
  if (inFile.isEmpty()) return;
  m_powerOps->bundleVerify(m_repoRoot, inFile);
}

void GitWorktreesMaintenanceTab::onExportArchive() {
  if (m_repoRoot.isEmpty()) return;
  const QString outFile = FileDialogHelper::getSaveFileName(
      this, tr("Export Git Archive"), m_repoRoot, QStringLiteral("snapshot.tar.gz"),
      tr("Archives (*.tar.gz *.zip *.tar);;All Files (*)"));
  if (outFile.isEmpty()) return;
  m_powerOps->archiveExport(m_repoRoot, QStringLiteral("HEAD"), outFile);
}

void GitWorktreesMaintenanceTab::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont codeF = core::ThemeManager::codeFont();
  const int rowH = (std::max)(22, QFontMetrics(codeF).height() + 6);
  if (m_worktreesTable) m_worktreesTable->verticalHeader()->setDefaultSectionSize(rowH);
  if (m_submodulesTable) m_submodulesTable->verticalHeader()->setDefaultSectionSize(rowH);
  if (m_outputHighlighter) m_outputHighlighter->reloadStyle();

  setStyleSheet(QStringLiteral(
      "QFrame#gitMaintenanceInfoBar { background-color: %1; border: 1px solid %2; border-radius: 3px; }"
      "QLabel#gitWorktreesSectionLabel, QLabel#gitSubmodulesSectionLabel, "
      "QLabel#gitMaintenanceToolbarLabel { color: %3; font-weight: 500; }"
      "QLabel#gitLfsStatusLabel, QLabel#gitBlameIgnoreRevsLabel { color: %3; }"
      "QLabel#gitMaintenanceStatusLabel { color: %4; }")
                    .arg(pal.surfaceHex, pal.borderHex, pal.textHex, pal.mutedTextHex));
}

}  // namespace gridlock::ui
