/**
 * @file GitStagingTab.cpp
 * @brief Implementation of GitStagingTab for async file/hunk staging, commits, and stashes.
 */

#include "GitStagingTab.hpp"
#include "GitConflictResolverDialog.hpp"
#include "GitDiffHighlighter.hpp"
#include "../../../core/git/GitConflictResolver.hpp"
#include "core/git/GitProcessTeardown.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

constexpr qsizetype kMaxDiffPreviewBytes = 1024 * 1024;

bool isMutatingStagingPowerOp(const QString& op) {
  return op == QLatin1String("stash-push") || op == QLatin1String("stash-apply") ||
         op == QLatin1String("stash-pop") || op == QLatin1String("stash-drop") ||
         op == QLatin1String("stash-branch") || op == QLatin1String("commit-amend") ||
         op == QLatin1String("commit-fixup");
}

void cancelProc(QPointer<QProcess>& p) {
  core::git::cancelGitProcessAsync(p.data());
  p = nullptr;
}

QString normalizePorcelainPath(const QString& rawPath) {
  QString p = rawPath.trimmed();
  const int arrowIdx = p.indexOf(QStringLiteral(" -> "));
  if (arrowIdx >= 0) {
    p = p.mid(arrowIdx + 4).trimmed();
  }
  if (p.size() >= 2 && p.startsWith(QLatin1Char('"')) && p.endsWith(QLatin1Char('"'))) {
    p = p.mid(1, p.size() - 2);
  }
  return p;
}

QVector<QPair<QString, QString>> splitPatchIntoHunks(const QString& diffText) {
  QVector<QPair<QString, QString>> out;
  const QStringList lines = diffText.split(QLatin1Char('\n'));
  QStringList fileHeader;
  QStringList curHunk;
  QString curHeader;
  bool inHunks = false;

  auto flush = [&]() {
    if (!curHunk.isEmpty() && !fileHeader.isEmpty()) {
      QString patch = fileHeader.join(QLatin1Char('\n')) + QLatin1Char('\n') +
                      curHunk.join(QLatin1Char('\n')) + QLatin1Char('\n');
      out.append({curHeader, patch});
    }
    curHunk.clear();
    curHeader.clear();
  };

  for (const QString& ln : lines) {
    if (ln.startsWith(QStringLiteral("@@ "))) {
      flush();
      inHunks = true;
      curHeader = ln;
      curHunk << ln;
    } else if (!inHunks) {
      if (!ln.isEmpty()) fileHeader << ln;
    } else {
      curHunk << ln;
    }
  }
  flush();
  return out;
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
            m_stashesTable->setRowCount(0);
            if (!res.ok) {
              setStatusText(res.errorMessage, true);
              return;
            }
            for (const auto& s : entries) {
              const int row = m_stashesTable->rowCount();
              m_stashesTable->insertRow(row);
              m_stashesTable->setItem(row, 0, new QTableWidgetItem(s.selector));
              m_stashesTable->setItem(row, 1, new QTableWidgetItem(s.branch));
              m_stashesTable->setItem(row, 2, new QTableWidgetItem(s.summary));
              m_stashesTable->setItem(row, 3, new QTableWidgetItem(s.dateIso));
            }
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::stashPatchReady, this,
          [this](quint64, const QString&, const QString& patch, const core::git::GitOpResult& res) {
            if (res.ok && m_hunkPreview) {
              m_hunkPreview->setPlainText(patch.left(kMaxDiffPreviewBytes));
            } else if (!res.ok) {
              setStatusText(res.errorMessage, true);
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
  connect(m_stageFileBtn, &QPushButton::clicked, this, [this]() {
    const QString path = selectedFilePath();
    if (m_repoRoot.isEmpty() || path.isEmpty()) return;
    runGitAsync(QStringLiteral("add"), {QStringLiteral("add"), QStringLiteral("--"), path}, {},
                [this](bool ok, const QString&, const QString& err) {
                  if (!ok) setStatusText(err, true);
                  else refreshAll();
                });
  });
  topRow->addWidget(m_stageFileBtn);

  m_unstageFileBtn = new QPushButton(tr("Unstage File"), this);
  m_unstageFileBtn->setObjectName(QStringLiteral("gitUnstageFileBtn"));
  m_unstageFileBtn->setAccessibleName(tr("Unstage selected file"));
  connect(m_unstageFileBtn, &QPushButton::clicked, this, [this]() {
    const QString path = selectedFilePath();
    if (m_repoRoot.isEmpty() || path.isEmpty()) return;
    runGitAsync(QStringLiteral("reset"), {QStringLiteral("reset"), QStringLiteral("HEAD"), QStringLiteral("--"), path}, {},
                [this](bool ok, const QString&, const QString& err) {
                  if (!ok) setStatusText(err, true);
                  else refreshAll();
                });
  });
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
    if (!m_repoRoot.isEmpty()) m_powerOps->stashShowPatch(m_repoRoot, selectedStashSelector());
  });
  root->addWidget(m_stashesTable, 1);

  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("gitStagingStatusLabel"));
  m_statusLabel->setWordWrap(true);
  root->addWidget(m_statusLabel);
}

void GitStagingTab::runGitAsync(const QString& op, const QStringList& args, const QByteArray& stdinData,
                                std::function<void(bool, const QString&, const QString&)> onDone,
                                QPointer<QProcess>* slot) {
  if (slot) cancelProc(*slot);
  auto* proc = new QProcess(this);
  if (slot) *slot = proc;
  const uint64_t gen = m_generation;
  proc->setWorkingDirectory(m_repoRoot);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  proc->setProcessEnvironment(env);
  connect(proc, &QProcess::started, proc, [proc, stdinData]() {
    if (!stdinData.isEmpty()) proc->write(stdinData);
    proc->closeWriteChannel();
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, op, gen, slot, cb = std::move(onDone)](int code, QProcess::ExitStatus status) {
            QByteArray rawOut = proc->readAllStandardOutput();
            if (rawOut.size() > kMaxDiffPreviewBytes) rawOut.truncate(kMaxDiffPreviewBytes);
            const QString out = QString::fromUtf8(rawOut);
            const QString err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
            if (slot && *slot == proc) *slot = nullptr;
            proc->deleteLater();
            if (gen != m_generation) return;
            const bool ok = (status == QProcess::NormalExit && code == 0);
            if (cb) cb(ok, out, ok ? QString() : (err.isEmpty() ? QStringLiteral("git %1 failed").arg(op) : err));
          });
  connect(proc, &QProcess::errorOccurred, this, [this, proc, slot](QProcess::ProcessError) {
    if (slot && *slot == proc) *slot = nullptr;
    proc->deleteLater();
  });
  proc->start(QStringLiteral("git"), args);
}

void GitStagingTab::setRepositoryRoot(const QString& repoRoot, bool loadNow) {
  ++m_generation;
  cancelProc(m_statusProc);
  cancelProc(m_diffProc);
  cancelProc(m_mutProc);
  m_repoRoot = repoRoot.trimmed();
  m_powerOps->cancelAll();
  m_refreshScheduled = false;
  m_stashListInFlight = false;
  m_conflictCount = 0;
  m_currentHunks.clear();
  if (m_filesTable) m_filesTable->setRowCount(0);
  if (m_stashesTable) m_stashesTable->setRowCount(0);
  if (m_hunkCombo) m_hunkCombo->clear();
  if (m_hunkPreview) m_hunkPreview->clear();
  updateMergeBannerState();
  if (m_repoRoot.isEmpty()) {
    setStatusText(tr("No Git repository open"));
    return;
  }
  if (loadNow) scheduleRefresh();
}

void GitStagingTab::scheduleRefresh() {
  if (m_repoRoot.isEmpty() || m_refreshScheduled) return;
  m_refreshScheduled = true;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen]() {
    m_refreshScheduled = false;
    if (gen != m_generation || m_repoRoot.isEmpty()) return;
    refreshAll();
  });
}

void GitStagingTab::refreshAll() {
  if (m_repoRoot.isEmpty()) return;
  refreshStatus();
  if (!m_stashListInFlight) {
    m_stashListInFlight = true;
    m_powerOps->stashList(m_repoRoot);
  }
}

void GitStagingTab::refreshStatus() {
  runGitAsync(QStringLiteral("status"),
              {QStringLiteral("status"), QStringLiteral("--porcelain=v1")}, {},
              [this](bool ok, const QString& out, const QString& err) {
                if (!m_filesTable) return;
                m_filesTable->setRowCount(0);
                m_conflictCount = 0;
                if (!ok) {
                  updateMergeBannerState();
                  setStatusText(err, true);
                  return;
                }
                const auto pal = core::ThemeManager::activePalette();
                for (const QString& line : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                  if (line.size() < 4) continue;
                  const QString idxCol = line.mid(0, 1);
                  const QString wtCol = line.mid(1, 1);
                  const QString rawPath = line.mid(3).trimmed();
                  const QString relPath = normalizePorcelainPath(rawPath);
                  const bool conflicted =
                      core::git::GitConflictResolver::isConflictedPorcelainCode(idxCol + wtCol);
                  const int row = m_filesTable->rowCount();
                  m_filesTable->insertRow(row);
                  auto* idxItem = new QTableWidgetItem(idxCol);
                  auto* wtItem = new QTableWidgetItem(wtCol);
                  auto* pathItem = new QTableWidgetItem(
                      conflicted ? tr("[CONFLICT] %1").arg(rawPath) : rawPath);
                  pathItem->setData(Qt::UserRole, relPath);
                  pathItem->setData(Qt::UserRole + 1, conflicted);
                  if (conflicted) {
                    ++m_conflictCount;
                    const QColor errColor(pal.errorHex);
                    QFont boldF = m_filesTable->font();
                    boldF.setBold(true);
                    const QString tip = tr("Unmerged conflict (%1%2). Right-click or click Resolve Conflict.")
                                            .arg(idxCol, wtCol);
                    for (QTableWidgetItem* it : {idxItem, wtItem, pathItem}) {
                      it->setForeground(errColor);
                      it->setFont(boldF);
                      it->setToolTip(tip);
                    }
                  }
                  m_filesTable->setItem(row, 0, idxItem);
                  m_filesTable->setItem(row, 1, wtItem);
                  m_filesTable->setItem(row, 2, pathItem);
                }
                updateMergeBannerState();
                if (m_conflictCount > 0) {
                  setStatusText(
                      tr("%1 changed file(s) (%2 conflicted)")
                          .arg(m_filesTable->rowCount())
                          .arg(m_conflictCount),
                      true);
                } else {
                  setStatusText(tr("%1 changed file(s)").arg(m_filesTable->rowCount()));
                }
              },
              &m_statusProc);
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

void GitStagingTab::loadDiffForSelectedFile(bool cached) {
  m_showingCachedDiff = cached;
  const QString path = selectedFilePath();
  m_currentHunks.clear();
  if (m_hunkCombo) m_hunkCombo->clear();
  if (m_repoRoot.isEmpty() || path.isEmpty()) return;

  QStringList args = {QStringLiteral("diff"), QStringLiteral("--no-color")};
  if (cached) args << QStringLiteral("--cached");
  args << QStringLiteral("--") << path;
  runGitAsync(QStringLiteral("diff"), args, {}, [this](bool ok, const QString& out, const QString& err) {
    if (!ok) {
      setStatusText(err, true);
      return;
    }
    const auto hunks = splitPatchIntoHunks(out);
    for (int i = 0; i < hunks.size(); ++i) {
      m_currentHunks.append(ParsedPatchHunk{hunks[i].first, hunks[i].second});
      if (m_hunkCombo) {
        m_hunkCombo->addItem(tr("Hunk %1: %2").arg(i + 1).arg(hunks[i].first));
      }
    }
    if (m_hunkPreview) {
      m_hunkPreview->setPlainText(m_currentHunks.isEmpty() ? out : m_currentHunks.first().fullPatch);
    }
  },
  &m_diffProc);
}

void GitStagingTab::stageOrUnstageSelectedHunk(bool unstage) {
  if (m_repoRoot.isEmpty() || !m_hunkCombo) return;
  const int idx = m_hunkCombo->currentIndex();
  if (idx < 0 || idx >= m_currentHunks.size()) return;
  QStringList args = {QStringLiteral("apply"), QStringLiteral("--cached"), QStringLiteral("--unidiff-zero")};
  if (unstage) args << QStringLiteral("-R");
  args << QStringLiteral("-");
  runGitAsync(unstage ? QStringLiteral("unstage-hunk") : QStringLiteral("stage-hunk"),
              args, m_currentHunks[idx].fullPatch.toUtf8(),
              [this, unstage](bool ok, const QString&, const QString& err) {
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                setStatusText(unstage ? tr("Unstaged selected hunk") : tr("Staged selected hunk"));
                refreshAll();
                loadDiffForSelectedFile(m_showingCachedDiff);
              });
}

void GitStagingTab::onCommitClicked() {
  if (m_repoRoot.isEmpty()) return;
  const bool noVerify = m_noVerifyCheck && m_noVerifyCheck->isChecked();
  if (m_fixupCheck && m_fixupCheck->isChecked()) {
    const QString target = m_fixupTargetEdit ? m_fixupTargetEdit->text().trimmed() : QString();
    m_powerOps->commitFixup(m_repoRoot, target, noVerify);
    return;
  }
  const QString msg = m_commitMsgEdit ? m_commitMsgEdit->toPlainText() : QString();
  if (m_amendCheck && m_amendCheck->isChecked()) {
    m_powerOps->commitAmend(m_repoRoot, msg, msg.trimmed().isEmpty(), noVerify);
    return;
  }
  if (msg.trimmed().isEmpty()) {
    setStatusText(tr("Enter a commit message before committing."), true);
    return;
  }
  QStringList args = {QStringLiteral("commit"), QStringLiteral("-F"), QStringLiteral("-")};
  if (m_signoffCheck && m_signoffCheck->isChecked()) args << QStringLiteral("--signoff");
  if (noVerify) args << QStringLiteral("--no-verify");
  runGitAsync(QStringLiteral("commit"), args, msg.toUtf8(),
              [this](bool ok, const QString&, const QString& err) {
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                if (m_commitMsgEdit) m_commitMsgEdit->clear();
                setStatusText(tr("Commit created"));
                refreshAll();
              });
}

QString GitStagingTab::selectedFilePath() const {
  if (!m_filesTable) return QString();
  const int row = m_filesTable->currentRow();
  if (row < 0) return QString();
  QTableWidgetItem* it = m_filesTable->item(row, 2);
  if (!it) return QString();
  const QString stored = it->data(Qt::UserRole).toString().trimmed();
  return stored.isEmpty() ? normalizePorcelainPath(it->text()) : stored;
}

bool GitStagingTab::selectedFileIsConflicted() const {
  if (!m_filesTable) return false;
  const int row = m_filesTable->currentRow();
  if (row < 0) return false;
  QTableWidgetItem* it = m_filesTable->item(row, 2);
  return it ? it->data(Qt::UserRole + 1).toBool() : false;
}

QString GitStagingTab::firstConflictedFilePath() const {
  if (!m_filesTable) return QString();
  for (int row = 0; row < m_filesTable->rowCount(); ++row) {
    if (QTableWidgetItem* it = m_filesTable->item(row, 2);
        it && it->data(Qt::UserRole + 1).toBool()) {
      const QString stored = it->data(Qt::UserRole).toString().trimmed();
      return stored.isEmpty() ? normalizePorcelainPath(it->text()) : stored;
    }
  }
  return QString();
}

void GitStagingTab::openSelectedFileInEditor() {
  const QString relPath = selectedFilePath();
  if (m_repoRoot.isEmpty() || relPath.isEmpty()) return;
  const QString absPath = QDir(m_repoRoot).filePath(relPath);
  if (!QFileInfo::exists(absPath)) {
    setStatusText(tr("File '%1' does not exist in the working tree.").arg(relPath), true);
    return;
  }
  emit openFileRequested(absPath);
}

void GitStagingTab::openConflictResolverForFile(const QString& relativeFilePath) {
  if (m_repoRoot.isEmpty() || relativeFilePath.trimmed().isEmpty()) return;
  GitConflictResolverDialog dlg(m_repoRoot, relativeFilePath.trimmed(), this);
  connect(&dlg, &GitConflictResolverDialog::openFileRequested, this,
          &GitStagingTab::openFileRequested);
  connect(&dlg, &GitConflictResolverDialog::fileResolvedAndStaged, this,
          [this](const QString& rel) {
            setStatusText(tr("Resolved and staged '%1'.").arg(rel));
            refreshAll();
          });
  dlg.exec();
}

void GitStagingTab::showFilesContextMenu(const QPoint& pos) {
  if (!m_filesTable || m_repoRoot.isEmpty()) return;
  QTableWidgetItem* clicked = m_filesTable->itemAt(pos);
  if (!clicked) return;
  m_filesTable->setCurrentCell(clicked->row(), 2);

  const QString relPath = selectedFilePath();
  if (relPath.isEmpty()) return;
  const bool conflicted = selectedFileIsConflicted();
  const QString absPath = QDir(m_repoRoot).filePath(relPath);
  const bool existsOnDisk = QFileInfo::exists(absPath);

  QMenu menu(this);
  menu.setToolTipsVisible(true);
  QAction* openAct = menu.addAction(tr("Open in Editor"));
  openAct->setObjectName(QStringLiteral("gitStagingOpenInEditorAction"));
  if (existsOnDisk) {
    connect(openAct, &QAction::triggered, this, [this, absPath]() {
      emit openFileRequested(absPath);
    });
  } else {
    openAct->setEnabled(false);
    openAct->setToolTip(tr("File does not exist in the working tree."));
  }

  if (conflicted) {
    QAction* resolveAct = menu.addAction(tr("Resolve Conflicts..."));
    resolveAct->setObjectName(QStringLiteral("gitStagingResolveAction"));
    connect(resolveAct, &QAction::triggered, this,
            [this, relPath]() { openConflictResolverForFile(relPath); });
  }

  menu.addSeparator();
  menu.addAction(tr("Stage File"), this, [this, relPath]() {
    runGitAsync(QStringLiteral("add"), {QStringLiteral("add"), QStringLiteral("--"), relPath}, {},
                [this](bool ok, const QString&, const QString& err) {
                  if (!ok) setStatusText(err, true);
                  else refreshAll();
                });
  });
  menu.addAction(tr("Unstage File"), this, [this, relPath]() {
    runGitAsync(QStringLiteral("reset"),
                {QStringLiteral("reset"), QStringLiteral("HEAD"), QStringLiteral("--"), relPath}, {},
                [this](bool ok, const QString&, const QString& err) {
                  if (!ok) setStatusText(err, true);
                  else refreshAll();
                });
  });

  menu.exec(m_filesTable->viewport()->mapToGlobal(pos));
}

void GitStagingTab::onContinueMergeClicked() {
  if (m_repoRoot.isEmpty()) return;
  runGitAsync(QStringLiteral("merge-continue"),
              {QStringLiteral("-c"), QStringLiteral("core.editor=true"), QStringLiteral("merge"),
               QStringLiteral("--continue")},
              {},
              [this](bool ok, const QString&, const QString& err) {
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                setStatusText(tr("Merge completed."));
                refreshAll();
              },
              &m_mutProc);
}

void GitStagingTab::onAbortMergeClicked() {
  if (m_repoRoot.isEmpty()) return;
  const auto ans = QMessageBox::warning(
      this, tr("Abort Merge"),
      tr("Abort the active merge and discard uncommitted merge state?"),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (ans != QMessageBox::Yes) return;
  runGitAsync(QStringLiteral("merge-abort"),
              {QStringLiteral("merge"), QStringLiteral("--abort")}, {},
              [this](bool ok, const QString&, const QString& err) {
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                setStatusText(tr("Merge aborted."));
                refreshAll();
              },
              &m_mutProc);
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
