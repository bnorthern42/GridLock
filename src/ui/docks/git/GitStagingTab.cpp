/**
 * @file GitStagingTab.cpp
 * @brief UI layout, lifecycle, merge banner, and theming implementation for GitStagingTab (Changes tab).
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
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSizePolicy>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

bool isMutatingCommitPowerOp(const QString& op) {
  return op == QLatin1String("commit-amend") || op == QLatin1String("commit-fixup");
}

}  // namespace

GitStagingTab::GitStagingTab(QWidget* parent)
    : QWidget(parent), m_powerOps(new core::git::GitPowerOpsService(this)) {
  setObjectName(QStringLiteral("GitStagingTab"));
  setupUi();
  reloadStyle();

  connect(m_powerOps, &core::git::GitPowerOpsService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitOpResult& res) {
            if (!isMutatingCommitPowerOp(op)) return;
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
  if (m_powerOps) m_powerOps->cancelAll();
  core::git::stopAndReapChildGitProcesses(this);
}

void GitStagingTab::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(4, 3, 4, 3);
  root->setSpacing(4);

  // Merge / conflict resolution banner (shown only when conflicts or MERGE_HEAD exist).
  m_mergeBanner = new QFrame(this);
  m_mergeBanner->setObjectName(QStringLiteral("gitStagingMergeBanner"));
  m_mergeBanner->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_mergeBanner->setVisible(false);
  auto* bannerLay = new QHBoxLayout(m_mergeBanner);
  bannerLay->setContentsMargins(6, 2, 6, 2);
  bannerLay->setSpacing(5);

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

  // Horizontal splitter: left = changed files + compact commit bar, right = hunk bar + diff preview.
  auto* mainSplit = new QSplitter(Qt::Horizontal, this);
  mainSplit->setObjectName(QStringLiteral("gitStagingMainSplitter"));
  mainSplit->setChildrenCollapsible(false);

  auto* leftPane = new QWidget(mainSplit);
  auto* leftLay = new QVBoxLayout(leftPane);
  leftLay->setContentsMargins(0, 0, 0, 0);
  leftLay->setSpacing(4);

  m_filesActionBar = new QWidget(leftPane);
  m_filesActionBar->setObjectName(QStringLiteral("gitStagingFilesActionBar"));
  m_filesActionBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* topRow = new QHBoxLayout(m_filesActionBar);
  topRow->setContentsMargins(0, 0, 0, 0);
  topRow->setSpacing(4);

  m_refreshBtn = new QPushButton(tr("Refresh"), m_filesActionBar);
  m_refreshBtn->setObjectName(QStringLiteral("gitStagingRefreshBtn"));
  m_refreshBtn->setAccessibleName(tr("Refresh Git working tree status"));
  connect(m_refreshBtn, &QPushButton::clicked, this, &GitStagingTab::refreshAll);
  topRow->addWidget(m_refreshBtn);

  m_stageFileBtn = new QPushButton(tr("Stage"), m_filesActionBar);
  m_stageFileBtn->setObjectName(QStringLiteral("gitStageFileBtn"));
  m_stageFileBtn->setAccessibleName(tr("Stage selected file"));
  connect(m_stageFileBtn, &QPushButton::clicked, this,
          [this]() { stageOrUnstageFile(selectedFilePath(), false); });
  topRow->addWidget(m_stageFileBtn);

  m_unstageFileBtn = new QPushButton(tr("Unstage"), m_filesActionBar);
  m_unstageFileBtn->setObjectName(QStringLiteral("gitUnstageFileBtn"));
  m_unstageFileBtn->setAccessibleName(tr("Unstage selected file"));
  connect(m_unstageFileBtn, &QPushButton::clicked, this,
          [this]() { stageOrUnstageFile(selectedFilePath(), true); });
  topRow->addWidget(m_unstageFileBtn);

  m_viewUnstagedBtn = new QPushButton(tr("Unstaged"), m_filesActionBar);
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

  m_viewStagedBtn = new QPushButton(tr("Staged"), m_filesActionBar);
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

  m_statusLabel = new QLabel(tr("Ready"), m_filesActionBar);
  m_statusLabel->setObjectName(QStringLiteral("gitStagingStatusLabel"));
  m_statusLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  topRow->addWidget(m_statusLabel);
  leftLay->addWidget(m_filesActionBar);

  m_filesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("Working tree clean. Modified or untracked files appear here."); },
      0, 3, leftPane);
  m_filesTable->setObjectName(QStringLiteral("gitStagingFilesTable"));
  m_filesTable->setAccessibleName(tr("Git changed files table"));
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
  leftLay->addWidget(m_filesTable, 1);

  // Compact commit bar + expandable options drawer at bottom of left pane.
  m_commitBar = new QWidget(leftPane);
  m_commitBar->setObjectName(QStringLiteral("gitStagingCommitBar"));
  m_commitBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* commitLay = new QVBoxLayout(m_commitBar);
  commitLay->setContentsMargins(0, 0, 0, 0);
  commitLay->setSpacing(3);

  auto* commitPrimaryRow = new QHBoxLayout();
  commitPrimaryRow->setContentsMargins(0, 0, 0, 0);
  commitPrimaryRow->setSpacing(4);

  m_commitMsgEdit = new QPlainTextEdit(m_commitBar);
  m_commitMsgEdit->setObjectName(QStringLiteral("gitCommitMessageEdit"));
  m_commitMsgEdit->setPlaceholderText(tr("Commit message..."));
  m_commitMsgEdit->setAccessibleName(tr("Git commit message"));
  m_commitMsgEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_commitMsgEdit->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  const int compactMsgH =
      (std::max)(24, QFontMetrics(core::ThemeManager::uiFont()).height() + 8);
  m_commitMsgEdit->setFixedHeight(compactMsgH);

  m_commitOptsToggleBtn = new QPushButton(tr("Options"), m_commitBar);
  m_commitOptsToggleBtn->setObjectName(QStringLiteral("gitCommitOptionsToggleBtn"));
  m_commitOptsToggleBtn->setAccessibleName(tr("Toggle commit amend, fixup, sign-off, and hook options"));
  m_commitOptsToggleBtn->setCheckable(true);

  m_commitBtn = new QPushButton(tr("Commit"), m_commitBar);
  m_commitBtn->setObjectName(QStringLiteral("gitCommitSubmitBtn"));
  m_commitBtn->setAccessibleName(tr("Create Git commit"));
  connect(m_commitBtn, &QPushButton::clicked, this, &GitStagingTab::onCommitClicked);

  commitPrimaryRow->addWidget(m_commitMsgEdit, 1);
  commitPrimaryRow->addWidget(m_commitOptsToggleBtn, 0, Qt::AlignVCenter);
  commitPrimaryRow->addWidget(m_commitBtn, 0, Qt::AlignVCenter);
  commitLay->addLayout(commitPrimaryRow);

  m_commitOptsDrawer = new QWidget(m_commitBar);
  m_commitOptsDrawer->setObjectName(QStringLiteral("gitCommitOptionsDrawer"));
  m_commitOptsDrawer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_commitOptsDrawer->setVisible(false);
  auto* commitOptsRow = new QHBoxLayout(m_commitOptsDrawer);
  commitOptsRow->setContentsMargins(0, 0, 0, 0);
  commitOptsRow->setSpacing(5);

  m_amendCheck = new QCheckBox(tr("Amend"), m_commitOptsDrawer);
  m_amendCheck->setObjectName(QStringLiteral("gitCommitAmendCheck"));
  m_fixupCheck = new QCheckBox(tr("Fixup:"), m_commitOptsDrawer);
  m_fixupCheck->setObjectName(QStringLiteral("gitCommitFixupCheck"));
  m_fixupTargetEdit = new QLineEdit(m_commitOptsDrawer);
  m_fixupTargetEdit->setObjectName(QStringLiteral("gitCommitFixupTargetEdit"));
  m_fixupTargetEdit->setAccessibleName(tr("Target commit hash for fixup commit"));
  m_fixupTargetEdit->setPlaceholderText(tr("commit hash"));
  m_fixupTargetEdit->setEnabled(false);
  connect(m_fixupCheck, &QCheckBox::toggled, m_fixupTargetEdit, &QLineEdit::setEnabled);
  m_signoffCheck = new QCheckBox(tr("Sign-off"), m_commitOptsDrawer);
  m_signoffCheck->setObjectName(QStringLiteral("gitCommitSignoffCheck"));
  m_noVerifyCheck = new QCheckBox(tr("No Verify"), m_commitOptsDrawer);
  m_noVerifyCheck->setObjectName(QStringLiteral("gitCommitNoVerifyCheck"));

  commitOptsRow->addWidget(m_amendCheck);
  commitOptsRow->addWidget(m_fixupCheck);
  commitOptsRow->addWidget(m_fixupTargetEdit, 1);
  commitOptsRow->addWidget(m_signoffCheck);
  commitOptsRow->addWidget(m_noVerifyCheck);
  commitLay->addWidget(m_commitOptsDrawer);
  connect(m_commitOptsToggleBtn, &QPushButton::toggled, this, [this](bool expanded) {
    if (m_commitOptsDrawer) m_commitOptsDrawer->setVisible(expanded);
    if (m_commitMsgEdit) {
      const QFontMetrics fm(core::ThemeManager::uiFont());
      const int h = expanded ? (std::max)(44, fm.lineSpacing() * 3 + 10)
                             : (std::max)(24, fm.height() + 8);
      m_commitMsgEdit->setFixedHeight(h);
    }
  });

  leftLay->addWidget(m_commitBar);
  mainSplit->addWidget(leftPane);

  // Right pane: compact hunk selector bar + diff preview.
  auto* rightPane = new QWidget(mainSplit);
  auto* rightLay = new QVBoxLayout(rightPane);
  rightLay->setContentsMargins(0, 0, 0, 0);
  rightLay->setSpacing(4);

  m_hunkBar = new QWidget(rightPane);
  m_hunkBar->setObjectName(QStringLiteral("gitStagingHunkBar"));
  m_hunkBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* hunkRow = new QHBoxLayout(m_hunkBar);
  hunkRow->setContentsMargins(0, 0, 0, 0);
  hunkRow->setSpacing(4);
  hunkRow->addWidget(new QLabel(tr("Hunk:"), m_hunkBar));

  m_hunkCombo = new QComboBox(m_hunkBar);
  m_hunkCombo->setObjectName(QStringLiteral("gitHunkSelector"));
  m_hunkCombo->setAccessibleName(tr("Select diff hunk"));
  connect(m_hunkCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx >= 0 && idx < m_currentHunks.size() && m_hunkPreview) {
      m_hunkPreview->setPlainText(m_currentHunks[idx].fullPatch);
    }
  });
  hunkRow->addWidget(m_hunkCombo, 1);

  m_stageHunkBtn = new QPushButton(tr("Stage Hunk"), m_hunkBar);
  m_stageHunkBtn->setObjectName(QStringLiteral("gitStageHunkBtn"));
  m_stageHunkBtn->setAccessibleName(tr("Stage selected diff hunk"));
  connect(m_stageHunkBtn, &QPushButton::clicked, this, [this]() { stageOrUnstageSelectedHunk(false); });
  hunkRow->addWidget(m_stageHunkBtn);

  m_unstageHunkBtn = new QPushButton(tr("Unstage Hunk"), m_hunkBar);
  m_unstageHunkBtn->setObjectName(QStringLiteral("gitUnstageHunkBtn"));
  m_unstageHunkBtn->setAccessibleName(tr("Unstage selected diff hunk"));
  connect(m_unstageHunkBtn, &QPushButton::clicked, this, [this]() { stageOrUnstageSelectedHunk(true); });
  hunkRow->addWidget(m_unstageHunkBtn);
  rightLay->addWidget(m_hunkBar);

  m_hunkPreview = new QPlainTextEdit(rightPane);
  m_hunkPreview->setObjectName(QStringLiteral("gitHunkPreviewEdit"));
  m_hunkPreview->setAccessibleName(tr("Diff hunk preview"));
  m_hunkPreview->setReadOnly(true);
  m_hunkPreview->setPlaceholderText(tr("Select a modified file to inspect its patch..."));
  m_diffHighlighter = new GitDiffHighlighter(m_hunkPreview->document());
  rightLay->addWidget(m_hunkPreview, 1);

  mainSplit->addWidget(rightPane);
  mainSplit->setStretchFactor(0, 44);
  mainSplit->setStretchFactor(1, 56);
  root->addWidget(mainSplit, 1);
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
      "QFrame#gitStagingMergeBanner { background-color: %1; border: 1px solid %2; border-radius: 3px; }"
      "QLabel#gitStagingMergeBannerLabel { color: %3; font-weight: 500; }")
                                   .arg(pal.surfaceHex, m_conflictCount > 0 ? pal.errorHex : pal.warningHex, pal.textHex));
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
  const int rowH = (std::max)(22, QFontMetrics(codeF).height() + 6);
  if (m_filesTable) {
    m_filesTable->setFont(codeF);
    m_filesTable->verticalHeader()->setDefaultSectionSize(rowH);
    const QColor errColor(pal.errorHex);
    QFont boldCodeF = codeF;
    boldCodeF.setWeight(QFont::DemiBold);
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
  if (m_hunkPreview) m_hunkPreview->setFont(codeF);
  if (m_diffHighlighter) m_diffHighlighter->reloadStyle();
  updateMergeBannerState();
  if (m_commitMsgEdit) {
    m_commitMsgEdit->setFont(uiF);
    const QFontMetrics fm(uiF);
    const bool expanded = m_commitOptsToggleBtn && m_commitOptsToggleBtn->isChecked();
    m_commitMsgEdit->setFixedHeight(
        expanded ? (std::max)(44, fm.lineSpacing() * 3 + 10) : (std::max)(24, fm.height() + 8));
  }
  if (m_statusLabel) {
    m_statusLabel->setFont(uiF);
    m_statusLabel->setStyleSheet(
        QStringLiteral("QLabel#gitStagingStatusLabel { color: %1; }")
            .arg(m_statusIsError ? pal.errorHex : pal.mutedTextHex));
  }
}

}  // namespace gridlock::ui
