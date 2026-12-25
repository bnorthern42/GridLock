/**
 * @file GitStagingTab.cpp
 * @brief UI layout, lifecycle, merge banner, and theming implementation for GitStagingTab.
 */

#include "GitStagingTab.hpp"
#include "GitDiffHighlighter.hpp"
#include "../../../core/git/GitConflictResolver.hpp"
#include "core/git/GitProcessTeardown.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>

namespace gridlock::ui {

namespace {

constexpr qsizetype kMaxStashPatchPreviewBytes = 1024 * 1024;

bool isMutatingStagingPowerOp(const QString& op) {
  return op == QLatin1String("stash-push") || op == QLatin1String("stash-apply") ||
         op == QLatin1String("stash-pop") || op == QLatin1String("stash-drop") ||
         op == QLatin1String("stash-branch") || op == QLatin1String("commit-amend") ||
         op == QLatin1String("commit-fixup");
}

}  // namespace

GitStagingTab::GitStagingTab(QWidget* parent)
    : QWidget(parent), m_powerOps(new core::git::GitPowerOpsService(this)) {
  setObjectName(QStringLiteral("GitStagingTab"));
  setupUi();
  reloadStyle();

  connect(m_powerOps, &core::git::GitPowerOpsService::stashesListed, this,
          [this](quint64, const QVector<core::git::GitStashEntry>& entries,
                 const core::git::GitOpResult& res) {
            m_stashListInFlight = false;
            if (!m_stashesTable) return;
            QString prevSelector;
            int prevRow = m_stashesTable->currentRow();
            const int prevCol = std::clamp(
                m_stashesTable->currentColumn(), 0,
                (std::max)(0, m_stashesTable->columnCount() - 1));
            if (prevRow < 0 && m_stashesTable->selectionModel()) {
              const auto selected = m_stashesTable->selectionModel()->selectedRows();
              if (!selected.isEmpty()) prevRow = selected.first().row();
            }
            if (prevRow >= 0 && prevRow < m_stashesTable->rowCount()) {
              if (QTableWidgetItem* it = m_stashesTable->item(prevRow, 0)) {
                prevSelector = it->text().trimmed();
              }
            }
            const bool hadSelection = (prevRow >= 0 && !prevSelector.isEmpty());

            int matchedRow = -1;
            {
              const QSignalBlocker tableBlocker(m_stashesTable);
              QItemSelectionModel* selModel = m_stashesTable->selectionModel();
              std::optional<QSignalBlocker> selBlocker;
              if (selModel) selBlocker.emplace(selModel);

              m_stashesTable->setRowCount(0);
              if (res.ok) {
                for (const auto& s : entries) {
                  const int row = m_stashesTable->rowCount();
                  m_stashesTable->insertRow(row);
                  m_stashesTable->setItem(row, 0, new QTableWidgetItem(s.selector));
                  m_stashesTable->setItem(row, 1, new QTableWidgetItem(s.branch));
                  m_stashesTable->setItem(row, 2, new QTableWidgetItem(s.summary));
                  m_stashesTable->setItem(row, 3, new QTableWidgetItem(s.dateIso));
                  if (hadSelection && matchedRow < 0 && s.selector.trimmed() == prevSelector) {
                    matchedRow = row;
                  }
                }
                if (hadSelection && m_stashesTable->rowCount() > 0) {
                  const int targetRow =
                      (matchedRow >= 0)
                          ? matchedRow
                          : std::clamp(prevRow, 0, m_stashesTable->rowCount() - 1);
                  const QModelIndex idx = m_stashesTable->model()->index(targetRow, prevCol);
                  if (selModel && idx.isValid()) {
                    selModel->setCurrentIndex(
                        idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
                  } else {
                    m_stashesTable->setCurrentCell(targetRow, prevCol);
                    m_stashesTable->selectRow(targetRow);
                  }
                }
              }
            }
            m_stashesTable->viewport()->update();
            if (!res.ok) {
              setStatusText(res.errorMessage, true);
              return;
            }
            if (m_previewSource == PreviewSource::StashPatch && m_stashesTable->rowCount() == 0) {
              m_previewSource = PreviewSource::None;
              if (m_hunkPreview) m_hunkPreview->clear();
            }
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::stashPatchReady, this,
          [this](quint64, const QString&, const QString& patch, const core::git::GitOpResult& res) {
            if (!res.ok) {
              setStatusText(res.errorMessage, true);
              return;
            }
            if (m_previewSource == PreviewSource::StashPatch && m_hunkPreview) {
              m_hunkPreview->setPlainText(patch.left(kMaxStashPatchPreviewBytes));
            }
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitOpResult& res) {
            if (!isMutatingStagingPowerOp(op)) return;
            if (!res.ok) {
              setStatusText(res.errorMessage, true);
              return;
            }
            setStatusText(tr("git %1 succeeded").arg(op));
            if (op.startsWith(QStringLiteral("commit")) && m_commitMsgEdit) {
              m_commitMsgEdit->clear();
            }
            scheduleRefresh();
          });
}

GitStagingTab::~GitStagingTab() {
  ++m_generation;
  m_statusProc = nullptr;
  m_diffProc = nullptr;
  m_mutProc = nullptr;
  core::git::stopAndReapChildGitProcesses(this);
}

void GitStagingTab::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 6, 6, 6);
  root->setSpacing(6);

  // Top action strip for file & hunk staging.
  auto* topRow = new QHBoxLayout();
  topRow->setContentsMargins(0, 0, 0, 0);
  topRow->setSpacing(5);

  m_refreshBtn = new QPushButton(tr("Refresh"), this);
  m_refreshBtn->setObjectName(QStringLiteral("gitStagingRefreshBtn"));
  m_refreshBtn->setAccessibleName(tr("Refresh Git working tree status"));
  connect(m_refreshBtn, &QPushButton::clicked, this, &GitStagingTab::refreshAll);
  topRow->addWidget(m_refreshBtn);

  m_stageFileBtn = new QPushButton(tr("Stage File"), this);
  m_stageFileBtn->setObjectName(QStringLiteral("gitStageFileBtn"));
  m_stageFileBtn->setAccessibleName(tr("Stage selected file"));
  connect(m_stageFileBtn, &QPushButton::clicked, this,
          [this]() { stageOrUnstageFile(selectedFilePath(), false); });
  topRow->addWidget(m_stageFileBtn);

  m_unstageFileBtn = new QPushButton(tr("Unstage File"), this);
  m_unstageFileBtn->setObjectName(QStringLiteral("gitUnstageFileBtn"));
  m_unstageFileBtn->setAccessibleName(tr("Unstage selected file"));
  connect(m_unstageFileBtn, &QPushButton::clicked, this,
          [this]() { stageOrUnstageFile(selectedFilePath(), true); });
  topRow->addWidget(m_unstageFileBtn);

  m_viewUnstagedBtn = new QPushButton(tr("Unstaged Diff"), this);
  m_viewUnstagedBtn->setObjectName(QStringLiteral("gitViewUnstagedBtn"));
  m_viewUnstagedBtn->setAccessibleName(tr("Show unstaged working tree diff"));
  m_viewUnstagedBtn->setCheckable(true);
  m_viewUnstagedBtn->setChecked(true);
  connect(m_viewUnstagedBtn, &QPushButton::clicked, this, [this]() {
    m_viewUnstagedBtn->setChecked(true);
    m_viewStagedBtn->setChecked(false);
    loadDiffForSelectedFile(false);
  });
  topRow->addWidget(m_viewUnstagedBtn);

  m_viewStagedBtn = new QPushButton(tr("Staged Diff"), this);
  m_viewStagedBtn->setObjectName(QStringLiteral("gitViewStagedBtn"));
  m_viewStagedBtn->setAccessibleName(tr("Show staged index diff"));
  m_viewStagedBtn->setCheckable(true);
  connect(m_viewStagedBtn, &QPushButton::clicked, this, [this]() {
    m_viewStagedBtn->setChecked(true);
    m_viewUnstagedBtn->setChecked(false);
    loadDiffForSelectedFile(true);
  });
  topRow->addWidget(m_viewStagedBtn);

  topRow->addStretch(1);
  root->addLayout(topRow);

  // Merge / conflict resolution banner (shown only when conflicts or MERGE_HEAD exist).
  m_mergeBanner = new QFrame(this);
  m_mergeBanner->setObjectName(QStringLiteral("gitStagingMergeBanner"));
  m_mergeBanner->setVisible(false);
  auto* bannerLay = new QHBoxLayout(m_mergeBanner);
  bannerLay->setContentsMargins(8, 4, 8, 4);
  bannerLay->setSpacing(6);

  m_mergeBannerLabel = new QLabel(this);
  m_mergeBannerLabel->setObjectName(QStringLiteral("gitStagingMergeBannerLabel"));
  m_mergeBannerLabel->setAccessibleName(tr("Active Git merge and conflict summary"));

  m_resolveConflictBtn = new QPushButton(tr("Resolve Conflict..."), m_mergeBanner);
  m_resolveConflictBtn->setObjectName(QStringLiteral("gitStagingResolveConflictBtn"));
  m_resolveConflictBtn->setAccessibleName(tr("Open interactive merge conflict resolver"));
  connect(m_resolveConflictBtn, &QPushButton::clicked, this, [this]() {
    const QString target =
        selectedFileIsConflicted() ? selectedFilePath() : firstConflictedFilePath();
    if (!target.isEmpty()) openConflictResolverForFile(target);
  });

  m_continueMergeBtn = new QPushButton(tr("Continue Merge"), m_mergeBanner);
  m_continueMergeBtn->setObjectName(QStringLiteral("gitStagingContinueMergeBtn"));
  m_continueMergeBtn->setAccessibleName(tr("Continue active Git merge after resolving conflicts"));
  connect(m_continueMergeBtn, &QPushButton::clicked, this, &GitStagingTab::onContinueMergeClicked);

  m_abortMergeBtn = new QPushButton(tr("Abort Merge..."), m_mergeBanner);
  m_abortMergeBtn->setObjectName(QStringLiteral("gitStagingAbortMergeBtn"));
  m_abortMergeBtn->setAccessibleName(tr("Abort active Git merge"));
  connect(m_abortMergeBtn, &QPushButton::clicked, this, &GitStagingTab::onAbortMergeClicked);

  bannerLay->addWidget(m_mergeBannerLabel, 1);
  bannerLay->addWidget(m_resolveConflictBtn);
  bannerLay->addWidget(m_continueMergeBtn);
  bannerLay->addWidget(m_abortMergeBtn);
  root->addWidget(m_mergeBanner);

  // Main splitter: left = changed files, right = hunk diff + commit composer.
  auto* mainSplit = new QSplitter(Qt::Horizontal, this);

  m_filesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("Working tree clean. Modified or untracked files appear here."); },
      0, 3, mainSplit);
  m_filesTable->setObjectName(QStringLiteral("gitStagingFilesTable"));
  m_filesTable->setHorizontalHeaderLabels({tr("Staged"), tr("Worktree"), tr("Path")});
  m_filesTable->verticalHeader()->setVisible(false);
  m_filesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_filesTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_filesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_filesTable->setAlternatingRowColors(true);
  m_filesTable->setContextMenuPolicy(Qt::CustomContextMenu);
  m_filesTable->horizontalHeader()->setStretchLastSection(true);
  connect(m_filesTable, &QTableWidget::cellClicked, this, [this](int, int) {
    loadDiffForSelectedFile(m_showingCachedDiff);
  });
  connect(m_filesTable, &QTableWidget::cellActivated, this, [this](int, int) {
    openSelectedFileInEditor();
  });
  connect(m_filesTable, &QTableWidget::customContextMenuRequested, this,
          &GitStagingTab::showFilesContextMenu);
  mainSplit->addWidget(m_filesTable);

  auto* rightPane = new QWidget(mainSplit);
  auto* rightLay = new QVBoxLayout(rightPane);
  rightLay->setContentsMargins(0, 0, 0, 0);
  rightLay->setSpacing(6);

  // Hunk controls row.
  auto* hunkRow = new QHBoxLayout();
  hunkRow->setContentsMargins(0, 0, 0, 0);
  hunkRow->setSpacing(5);
  hunkRow->addWidget(new QLabel(tr("Hunk:"), rightPane));
  m_hunkCombo = new QComboBox(rightPane);
  m_hunkCombo->setObjectName(QStringLiteral("gitHunkSelector"));
  m_hunkCombo->setAccessibleName(tr("Select diff hunk"));
  connect(m_hunkCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx >= 0 && idx < m_currentHunks.size() && m_hunkPreview) {
      m_hunkPreview->setPlainText(m_currentHunks[idx].fullPatch);
    }
  });
  hunkRow->addWidget(m_hunkCombo, 1);

  m_stageHunkBtn = new QPushButton(tr("Stage Hunk"), rightPane);
  m_stageHunkBtn->setObjectName(QStringLiteral("gitStageHunkBtn"));
  m_stageHunkBtn->setAccessibleName(tr("Stage selected diff hunk"));
  connect(m_stageHunkBtn, &QPushButton::clicked, this, [this]() { stageOrUnstageSelectedHunk(false); });
  hunkRow->addWidget(m_stageHunkBtn);

  m_unstageHunkBtn = new QPushButton(tr("Unstage Hunk"), rightPane);
  m_unstageHunkBtn->setObjectName(QStringLiteral("gitUnstageHunkBtn"));
  m_unstageHunkBtn->setAccessibleName(tr("Unstage selected diff hunk"));
  connect(m_unstageHunkBtn, &QPushButton::clicked, this, [this]() { stageOrUnstageSelectedHunk(true); });
  hunkRow->addWidget(m_unstageHunkBtn);
  rightLay->addLayout(hunkRow);

  m_hunkPreview = new QPlainTextEdit(rightPane);
  m_hunkPreview->setObjectName(QStringLiteral("gitHunkPreviewEdit"));
  m_hunkPreview->setAccessibleName(tr("Diff hunk preview"));
  m_hunkPreview->setReadOnly(true);
  m_hunkPreview->setPlaceholderText(tr("Select a modified file or stash entry to inspect its patch..."));
  m_diffHighlighter = new GitDiffHighlighter(m_hunkPreview->document());
  rightLay->addWidget(m_hunkPreview, 2);

  // Commit composer.
  m_commitMsgEdit = new QPlainTextEdit(rightPane);
  m_commitMsgEdit->setObjectName(QStringLiteral("gitCommitMessageEdit"));
  m_commitMsgEdit->setPlaceholderText(tr("Commit message..."));
  m_commitMsgEdit->setAccessibleName(tr("Git commit message"));
  m_commitMsgEdit->setMaximumHeight(
      (std::max)(84, QFontMetrics(core::ThemeManager::codeFont()).lineSpacing() * 5 + 14));
  rightLay->addWidget(m_commitMsgEdit);

  auto* commitOptsRow = new QHBoxLayout();
  commitOptsRow->setContentsMargins(0, 0, 0, 0);
  commitOptsRow->setSpacing(6);
  m_amendCheck = new QCheckBox(tr("Amend"), rightPane);
  m_amendCheck->setObjectName(QStringLiteral("gitCommitAmendCheck"));
  m_fixupCheck = new QCheckBox(tr("Fixup:"), rightPane);
  m_fixupCheck->setObjectName(QStringLiteral("gitCommitFixupCheck"));
  m_fixupTargetEdit = new QLineEdit(rightPane);
  m_fixupTargetEdit->setObjectName(QStringLiteral("gitCommitFixupTargetEdit"));
  m_fixupTargetEdit->setAccessibleName(tr("Target commit hash for fixup commit"));
  m_fixupTargetEdit->setPlaceholderText(tr("commit hash"));
  m_fixupTargetEdit->setEnabled(false);
  connect(m_fixupCheck, &QCheckBox::toggled, m_fixupTargetEdit, &QLineEdit::setEnabled);
  m_signoffCheck = new QCheckBox(tr("Sign-off"), rightPane);
  m_signoffCheck->setObjectName(QStringLiteral("gitCommitSignoffCheck"));
  m_noVerifyCheck = new QCheckBox(tr("No Verify"), rightPane);
  m_noVerifyCheck->setObjectName(QStringLiteral("gitCommitNoVerifyCheck"));
  m_commitBtn = new QPushButton(tr("Commit"), rightPane);
  m_commitBtn->setObjectName(QStringLiteral("gitCommitSubmitBtn"));
  m_commitBtn->setAccessibleName(tr("Create Git commit"));
  connect(m_commitBtn, &QPushButton::clicked, this, &GitStagingTab::onCommitClicked);

  commitOptsRow->addWidget(m_amendCheck);
  commitOptsRow->addWidget(m_fixupCheck);
  commitOptsRow->addWidget(m_fixupTargetEdit);
  commitOptsRow->addWidget(m_signoffCheck);
  commitOptsRow->addWidget(m_noVerifyCheck);
  commitOptsRow->addStretch(1);
  commitOptsRow->addWidget(m_commitBtn);
  rightLay->addLayout(commitOptsRow);

  mainSplit->addWidget(rightPane);
  mainSplit->setStretchFactor(0, 2);
  mainSplit->setStretchFactor(1, 3);
  root->addWidget(mainSplit, 2);

  // Stash toolbars (split into two compact rows) & table.
  auto* stashCreateRow = new QHBoxLayout();
  stashCreateRow->setContentsMargins(0, 0, 0, 0);
  stashCreateRow->setSpacing(5);
  auto* stashActionsRow = new QHBoxLayout();
  stashActionsRow->setContentsMargins(0, 0, 0, 0);
  stashActionsRow->setSpacing(5);
  m_stashMsgEdit = new QLineEdit(this);
  m_stashMsgEdit->setObjectName(QStringLiteral("gitStashMessageEdit"));
  m_stashMsgEdit->setPlaceholderText(tr("Optional stash message..."));
  m_stashMsgEdit->setAccessibleName(tr("Stash message"));
  m_stashUntrackedCheck = new QCheckBox(tr("Untracked"), this);
  m_stashUntrackedCheck->setObjectName(QStringLiteral("gitStashUntrackedCheck"));
  m_stashKeepIndexCheck = new QCheckBox(tr("Keep Index"), this);
  m_stashKeepIndexCheck->setObjectName(QStringLiteral("gitStashKeepIndexCheck"));

  m_stashPushBtn = new QPushButton(tr("Push Stash"), this);
  m_stashPushBtn->setObjectName(QStringLiteral("gitStashPushBtn"));
  m_stashPushBtn->setAccessibleName(tr("Save current changes to a new Git stash"));
  connect(m_stashPushBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_powerOps->stashPush(m_repoRoot, m_stashMsgEdit->text().trimmed(),
                          m_stashUntrackedCheck->isChecked(), m_stashKeepIndexCheck->isChecked());
  });

  m_stashApplyBtn = new QPushButton(tr("Apply"), this);
  m_stashApplyBtn->setObjectName(QStringLiteral("gitStashApplyBtn"));
  m_stashApplyBtn->setAccessibleName(tr("Apply selected Git stash"));
  connect(m_stashApplyBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->stashApply(m_repoRoot, selectedStashSelector());
  });

  m_stashPopBtn = new QPushButton(tr("Pop"), this);
  m_stashPopBtn->setObjectName(QStringLiteral("gitStashPopBtn"));
  m_stashPopBtn->setAccessibleName(tr("Apply and remove selected Git stash"));
  connect(m_stashPopBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->stashPop(m_repoRoot, selectedStashSelector());
  });

  m_stashDropBtn = new QPushButton(tr("Drop"), this);
  m_stashDropBtn->setObjectName(QStringLiteral("gitStashDropBtn"));
  m_stashDropBtn->setAccessibleName(tr("Permanently drop selected Git stash"));
  connect(m_stashDropBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    const QString sel = selectedStashSelector();
    const auto ans = QMessageBox::warning(
        this, tr("Drop Stash"), tr("Permanently drop stash '%1'?").arg(sel),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans == QMessageBox::Yes) m_powerOps->stashDrop(m_repoRoot, sel);
  });

  m_stashBranchBtn = new QPushButton(tr("Branch..."), this);
  m_stashBranchBtn->setObjectName(QStringLiteral("gitStashBranchBtn"));
  m_stashBranchBtn->setAccessibleName(tr("Create a new branch from selected Git stash"));
  connect(m_stashBranchBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    bool ok = false;
    const QString br = QInputDialog::getText(
        this, tr("Branch from Stash"), tr("New branch name:"), QLineEdit::Normal, QString(), &ok);
    if (ok && !br.trimmed().isEmpty()) {
      m_powerOps->stashBranch(m_repoRoot, br.trimmed(), selectedStashSelector());
    }
  });

  stashCreateRow->addWidget(new QLabel(tr("Stash:"), this));
  stashCreateRow->addWidget(m_stashMsgEdit, 1);
  stashCreateRow->addWidget(m_stashUntrackedCheck);
  stashCreateRow->addWidget(m_stashKeepIndexCheck);
  stashCreateRow->addWidget(m_stashPushBtn);
  root->addLayout(stashCreateRow);

  stashActionsRow->addWidget(m_stashApplyBtn);
  stashActionsRow->addWidget(m_stashPopBtn);
  stashActionsRow->addWidget(m_stashDropBtn);
  stashActionsRow->addWidget(m_stashBranchBtn);
  stashActionsRow->addStretch(1);
  root->addLayout(stashActionsRow);

  m_stashesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No stashes saved."); }, 0, 4, this);
  m_stashesTable->setObjectName(QStringLiteral("gitStashesTable"));
  m_stashesTable->setHorizontalHeaderLabels({tr("Stash"), tr("Branch"), tr("Summary"), tr("Date")});
  m_stashesTable->verticalHeader()->setVisible(false);
  m_stashesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_stashesTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_stashesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_stashesTable->setAlternatingRowColors(true);
  m_stashesTable->horizontalHeader()->setStretchLastSection(true);
  connect(m_stashesTable, &QTableWidget::cellClicked, this, [this](int, int) {
    if (m_repoRoot.isEmpty()) return;
    clearFileDiffPreview();
    m_previewSource = PreviewSource::StashPatch;
    m_powerOps->stashShowPatch(m_repoRoot, selectedStashSelector());
  });
  root->addWidget(m_stashesTable, 1);

  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("gitStagingStatusLabel"));
  m_statusLabel->setWordWrap(true);
  root->addWidget(m_statusLabel);
}

void GitStagingTab::updateMergeBannerState() {
  if (!m_mergeBanner) return;
  const bool mergeInProgress =
      !m_repoRoot.isEmpty() && core::git::GitConflictResolver::isMergeInProgress(m_repoRoot);
  const bool showBanner = (m_conflictCount > 0 || mergeInProgress);
  m_mergeBanner->setVisible(showBanner);
  if (!showBanner) return;

  if (m_conflictCount > 0 && mergeInProgress) {
    m_mergeBannerLabel->setText(
        tr("Merge in progress: %1 conflicted file(s) remaining.").arg(m_conflictCount));
  } else if (m_conflictCount > 0) {
    m_mergeBannerLabel->setText(tr("%1 conflicted file(s) detected.").arg(m_conflictCount));
  } else {
    m_mergeBannerLabel->setText(
        tr("Merge in progress: all conflicts resolved. Ready to continue merge."));
  }
  if (m_resolveConflictBtn) {
    m_resolveConflictBtn->setEnabled(m_conflictCount > 0);
    m_resolveConflictBtn->setToolTip(
        m_conflictCount > 0 ? tr("Open interactive conflict resolver for a conflicted file")
                            : tr("All conflicted files have been resolved."));
  }
  if (m_continueMergeBtn) {
    const bool canContinue = mergeInProgress && m_conflictCount == 0;
    m_continueMergeBtn->setEnabled(canContinue);
    m_continueMergeBtn->setToolTip(
        canContinue ? tr("Finalize the merge commit now that all conflicts are staged")
                    : tr("Resolve and stage all conflicted files before continuing the merge."));
  }
  if (m_abortMergeBtn) {
    m_abortMergeBtn->setEnabled(mergeInProgress);
    m_abortMergeBtn->setToolTip(
        mergeInProgress ? tr("Abort the active merge and restore the pre-merge state")
                        : tr("No active merge in progress."));
  }
  const auto pal = core::ThemeManager::activePalette();
  m_mergeBanner->setStyleSheet(QStringLiteral(
      "QFrame#gitStagingMergeBanner { background-color: %1; border: 1px solid %2; border-radius: 4px; }"
      "QLabel#gitStagingMergeBannerLabel { color: %3; font-weight: 600; }")
                                   .arg(pal.surfaceHex, m_conflictCount > 0 ? pal.errorHex : pal.warningHex, pal.textHex));
}

QString GitStagingTab::selectedStashSelector() const {
  if (!m_stashesTable) return QStringLiteral("stash@{0}");
  const int row = m_stashesTable->currentRow();
  if (row >= 0) {
    if (QTableWidgetItem* it = m_stashesTable->item(row, 0); it && !it->text().trimmed().isEmpty()) {
      return it->text().trimmed();
    }
  }
  return QStringLiteral("stash@{0}");
}

void GitStagingTab::setStatusText(const QString& text, bool isError) {
  m_statusIsError = isError;
  if (!m_statusLabel) return;
  const auto pal = core::ThemeManager::activePalette();
  m_statusLabel->setText(text);
  m_statusLabel->setStyleSheet(QStringLiteral("QLabel#gitStagingStatusLabel { color: %1; }")
                                   .arg(isError ? pal.errorHex : pal.mutedTextHex));
}

void GitStagingTab::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  if (m_filesTable) {
    m_filesTable->setFont(codeF);
    const QColor errColor(pal.errorHex);
    QFont boldCodeF = codeF;
    boldCodeF.setBold(true);
    for (int row = 0; row < m_filesTable->rowCount(); ++row) {
      QTableWidgetItem* pathIt = m_filesTable->item(row, 2);
      if (pathIt && pathIt->data(Qt::UserRole + 1).toBool()) {
        for (int col = 0; col < 3; ++col) {
          if (QTableWidgetItem* cell = m_filesTable->item(row, col)) {
            cell->setForeground(errColor);
            cell->setFont(boldCodeF);
          }
        }
      }
    }
  }
  if (m_stashesTable) m_stashesTable->setFont(codeF);
  if (m_hunkPreview) m_hunkPreview->setFont(codeF);
  if (m_diffHighlighter) m_diffHighlighter->reloadStyle();
  updateMergeBannerState();
  if (m_commitMsgEdit) {
    m_commitMsgEdit->setFont(uiF);
    m_commitMsgEdit->setMaximumHeight((std::max)(84, QFontMetrics(uiF).lineSpacing() * 5 + 14));
  }
  if (m_statusLabel) {
    m_statusLabel->setFont(uiF);
    m_statusLabel->setStyleSheet(
        QStringLiteral("QLabel#gitStagingStatusLabel { color: %1; }")
            .arg(m_statusIsError ? pal.errorHex : pal.mutedTextHex));
  }
}

}  // namespace gridlock::ui
