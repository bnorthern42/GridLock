/**
 * @file GitStagingTab.cpp
 * @brief Implementation of GitStagingTab for async file/hunk staging, commits, and stashes.
 */

#include "GitStagingTab.hpp"
#include "core/git/GitProcessTeardown.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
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
  m_filesTable->horizontalHeader()->setStretchLastSection(true);
  connect(m_filesTable, &QTableWidget::cellClicked, this, [this](int, int) {
    loadDiffForSelectedFile(m_showingCachedDiff);
  });
  connect(m_filesTable, &QTableWidget::cellActivated, this, [this](int, int) {
    loadDiffForSelectedFile(m_showingCachedDiff);
  });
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
  m_currentHunks.clear();
  if (m_filesTable) m_filesTable->setRowCount(0);
  if (m_stashesTable) m_stashesTable->setRowCount(0);
  if (m_hunkCombo) m_hunkCombo->clear();
  if (m_hunkPreview) m_hunkPreview->clear();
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
                if (!ok) {
                  setStatusText(err, true);
                  return;
                }
                for (const QString& line : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                  if (line.size() < 4) continue;
                  const QString idxCol = line.mid(0, 1);
                  const QString wtCol = line.mid(1, 1);
                  const QString path = line.mid(3).trimmed();
                  const int row = m_filesTable->rowCount();
                  m_filesTable->insertRow(row);
                  m_filesTable->setItem(row, 0, new QTableWidgetItem(idxCol));
                  m_filesTable->setItem(row, 1, new QTableWidgetItem(wtCol));
                  m_filesTable->setItem(row, 2, new QTableWidgetItem(path));
                }
                setStatusText(tr("%1 changed file(s)").arg(m_filesTable->rowCount()));
              },
              &m_statusProc);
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
  return it ? it->text().trimmed() : QString();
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
  if (m_filesTable) m_filesTable->setFont(codeF);
  if (m_stashesTable) m_stashesTable->setFont(codeF);
  if (m_hunkPreview) m_hunkPreview->setFont(codeF);
  if (m_commitMsgEdit) {
    m_commitMsgEdit->setFont(uiF);
    m_commitMsgEdit->setMaximumHeight((std::max)(84, QFontMetrics(uiF).lineSpacing() * 5 + 14));
  }
  if (m_statusLabel) {
    m_statusLabel->setFont(uiF);
    m_statusLabel->setStyleSheet(
        QStringLiteral("QLabel#gitStagingStatusLabel { color: %1; }").arg(pal.mutedTextHex));
  }
}

}  // namespace gridlock::ui
