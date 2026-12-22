/**
 * @file GitBranchesTagsRemotesTab.cpp
 * @brief Implementation of the Branches, Tags, Remotes, Merge, Reset, Restore, and Inspection tab.
 */

#include "GitBranchesTagsRemotesTab.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

bool isMutatingBranchOrMergeOp(const QString& op) {
  return op == QLatin1String("branch-create") || op == QLatin1String("branch-rename") ||
         op == QLatin1String("branch-delete") || op == QLatin1String("branch-upstream") ||
         op == QLatin1String("switch") || op == QLatin1String("merge") ||
         op == QLatin1String("merge-abort") || op == QLatin1String("merge-continue") ||
         op == QLatin1String("reset") || op == QLatin1String("restore") ||
         op == QLatin1String("fetch") || op == QLatin1String("pull") ||
         op == QLatin1String("push");
}

bool isMutatingTagOp(const QString& op) {
  return op == QLatin1String("tag-create") || op == QLatin1String("tag-delete") ||
         op == QLatin1String("tag-push");
}

bool isMutatingRemoteOp(const QString& op) {
  return op == QLatin1String("remote-add") || op == QLatin1String("remote-remove") ||
         op == QLatin1String("remote-rename") || op == QLatin1String("remote-set-url") ||
         op == QLatin1String("remote-prune");
}

}  // namespace

GitBranchesTagsRemotesTab::GitBranchesTagsRemotesTab(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("GitBranchesTagsRemotesTab"));
  m_service = new core::git::GitWorkflowService(this);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 6, 6, 6);
  root->setSpacing(6);

  // Top workflow strip: Sync, Merge, Reset, Restore, Refresh
  auto* topBar = new QHBoxLayout();
  topBar->setContentsMargins(0, 0, 0, 0);
  topBar->setSpacing(5);

  auto makeBtn = [&](const QString& text, const QString& obj, const QString& a11y,
                     QWidget* p = nullptr) -> QPushButton* {
    auto* b = new QPushButton(text, p ? p : this);
    b->setObjectName(obj);
    b->setAccessibleName(a11y);
    return b;
  };

  auto* fetchBtn = makeBtn(tr("Fetch"), QStringLiteral("gitWfFetchBtn"), tr("Fetch all remotes and prune"));
  connect(fetchBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->fetchRemote(m_repoRoot, QString(), true, true, true);
  });
  auto* pullBtn = makeBtn(tr("Pull"), QStringLiteral("gitWfPullBtn"), tr("Pull from upstream remote"));
  connect(pullBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->pullRemote(m_repoRoot);
  });
  auto* pushBtn = makeBtn(tr("Push"), QStringLiteral("gitWfPushBtn"), tr("Push current branch to remote"));
  connect(pushBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->pushRemote(m_repoRoot);
  });
  auto* mergeBtn = makeBtn(tr("Merge..."), QStringLiteral("gitWfMergeBtn"), tr("Merge selected branch or abort/continue"));
  connect(mergeBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onMergeBranch);
  auto* mergeToolBtn = makeBtn(tr("Mergetool"), QStringLiteral("gitWfMergetoolBtn"), tr("Launch configured git mergetool"));
  connect(mergeToolBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    const bool launched = m_service->launchMergetool(m_repoRoot);
    m_statusLabel->setText(launched ? tr("Launched git mergetool.") : tr("Failed to launch git mergetool."));
  });
  auto* resetBtn = makeBtn(tr("Reset..."), QStringLiteral("gitWfResetBtn"), tr("Reset HEAD (soft, mixed, or hard)"));
  connect(resetBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onResetPrompt);
  auto* refreshBtn = makeBtn(tr("Refresh"), QStringLiteral("gitWfRefreshBtn"), tr("Refresh branches, tags, and remotes"));
  connect(refreshBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::refresh);

  for (QPushButton* b : {fetchBtn, pullBtn, pushBtn, mergeBtn, mergeToolBtn, resetBtn}) {
    topBar->addWidget(b);
  }
  topBar->addStretch(1);
  topBar->addWidget(refreshBtn);
  root->addLayout(topBar);

  // Main vertical splitter: upper 3-column splitter (Branches / Tags / Remotes), lower Inspection
  auto* mainSplit = new QSplitter(Qt::Vertical, this);
  mainSplit->setChildrenCollapsible(false);

  auto* upperSplit = new QSplitter(Qt::Horizontal, mainSplit);
  upperSplit->setChildrenCollapsible(false);

  // --- Pane 1: Branches ---
  auto* brPane = new QWidget(upperSplit);
  auto* brLay = new QVBoxLayout(brPane);
  brLay->setContentsMargins(0, 0, 0, 0);
  brLay->setSpacing(4);
  auto* brRow = new QHBoxLayout();
  brRow->setSpacing(4);
  auto* brLbl = new QLabel(tr("Branches"), brPane);
  brLbl->setObjectName(QStringLiteral("gitBranchesSectionLabel"));
  auto* switchBtn = makeBtn(tr("Switch"), QStringLiteral("gitBranchSwitchBtn"), tr("Switch to selected branch"), brPane);
  connect(switchBtn, &QPushButton::clicked, this, [this]() {
    const QString b = selectedBranchName();
    if (!m_repoRoot.isEmpty() && !b.isEmpty()) m_service->switchBranch(m_repoRoot, b);
  });
  auto* newBrBtn = makeBtn(tr("New..."), QStringLiteral("gitBranchNewBtn"), tr("Create new branch"), brPane);
  connect(newBrBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onCreateBranch);
  auto* renBrBtn = makeBtn(tr("Rename..."), QStringLiteral("gitBranchRenameBtn"), tr("Rename selected branch"), brPane);
  connect(renBrBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onRenameBranch);
  auto* upBrBtn = makeBtn(tr("Upstream..."), QStringLiteral("gitBranchUpstreamBtn"), tr("Set upstream tracking branch"), brPane);
  connect(upBrBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onSetUpstream);
  auto* delBrBtn = makeBtn(tr("Delete"), QStringLiteral("gitBranchDeleteBtn"), tr("Delete selected branch"), brPane);
  connect(delBrBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onDeleteBranch);
  brRow->addWidget(brLbl, 1);
  for (QPushButton* b : {switchBtn, newBrBtn, renBrBtn, upBrBtn, delBrBtn}) brRow->addWidget(b);
  brLay->addLayout(brRow);

  m_branchesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No branches loaded."); }, 0, 4, brPane);
  m_branchesTable->setObjectName(QStringLiteral("gitBranchesTable"));
  m_branchesTable->setHorizontalHeaderLabels({tr("Branch"), tr("HEAD"), tr("Upstream"), tr("Subject")});
  m_branchesTable->verticalHeader()->setVisible(false);
  m_branchesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_branchesTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_branchesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_branchesTable->setAlternatingRowColors(true);
  m_branchesTable->horizontalHeader()->setStretchLastSection(true);
  m_branchesTable->setAccessibleName(tr("Git branches table"));
  brLay->addWidget(m_branchesTable, 1);

  // --- Pane 2: Tags ---
  auto* tagPane = new QWidget(upperSplit);
  auto* tagLay = new QVBoxLayout(tagPane);
  tagLay->setContentsMargins(0, 0, 0, 0);
  tagLay->setSpacing(4);
  auto* tagRow = new QHBoxLayout();
  tagRow->setSpacing(4);
  auto* tagLbl = new QLabel(tr("Tags"), tagPane);
  tagLbl->setObjectName(QStringLiteral("gitTagsSectionLabel"));
  auto* newTagBtn = makeBtn(tr("New..."), QStringLiteral("gitTagNewBtn"), tr("Create Git tag"), tagPane);
  connect(newTagBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onCreateTag);
  auto* pushTagBtn = makeBtn(tr("Push"), QStringLiteral("gitTagPushBtn"), tr("Push selected tag to remote"), tagPane);
  connect(pushTagBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onPushTag);
  auto* delTagBtn = makeBtn(tr("Delete"), QStringLiteral("gitTagDeleteBtn"), tr("Delete selected Git tag"), tagPane);
  connect(delTagBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onDeleteTag);
  tagRow->addWidget(tagLbl, 1);
  for (QPushButton* b : {newTagBtn, pushTagBtn, delTagBtn}) tagRow->addWidget(b);
  tagLay->addLayout(tagRow);

  m_tagsTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No tags in repository."); }, 0, 4, tagPane);
  m_tagsTable->setObjectName(QStringLiteral("gitTagsTable"));
  m_tagsTable->setHorizontalHeaderLabels({tr("Tag"), tr("Commit"), tr("Date"), tr("Subject")});
  m_tagsTable->verticalHeader()->setVisible(false);
  m_tagsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_tagsTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_tagsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_tagsTable->setAlternatingRowColors(true);
  m_tagsTable->horizontalHeader()->setStretchLastSection(true);
  m_tagsTable->setAccessibleName(tr("Git tags table"));
  tagLay->addWidget(m_tagsTable, 1);

  // --- Pane 3: Remotes ---
  auto* remPane = new QWidget(upperSplit);
  auto* remLay = new QVBoxLayout(remPane);
  remLay->setContentsMargins(0, 0, 0, 0);
  remLay->setSpacing(4);
  auto* remRow = new QHBoxLayout();
  remRow->setSpacing(4);
  auto* remLbl = new QLabel(tr("Remotes"), remPane);
  remLbl->setObjectName(QStringLiteral("gitRemotesSectionLabel"));
  auto* addRemBtn = makeBtn(tr("Add..."), QStringLiteral("gitRemoteAddBtn"), tr("Add Git remote"), remPane);
  connect(addRemBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onAddRemote);
  auto* urlRemBtn = makeBtn(tr("URL..."), QStringLiteral("gitRemoteUrlBtn"), tr("Update remote URL"), remPane);
  connect(urlRemBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onSetRemoteUrl);
  auto* renRemBtn = makeBtn(tr("Rename..."), QStringLiteral("gitRemoteRenameBtn"), tr("Rename remote"), remPane);
  connect(renRemBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onRenameRemote);
  auto* pruneRemBtn = makeBtn(tr("Prune"), QStringLiteral("gitRemotePruneBtn"), tr("Prune stale remote branches"), remPane);
  connect(pruneRemBtn, &QPushButton::clicked, this, [this]() {
    const QString rem = selectedRemoteName();
    if (!m_repoRoot.isEmpty() && !rem.isEmpty()) m_service->pruneRemote(m_repoRoot, rem);
  });
  auto* rmRemBtn = makeBtn(tr("Remove"), QStringLiteral("gitRemoteRemoveBtn"), tr("Remove selected remote"), remPane);
  connect(rmRemBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onRemoveRemote);
  remRow->addWidget(remLbl, 1);
  for (QPushButton* b : {addRemBtn, urlRemBtn, renRemBtn, pruneRemBtn, rmRemBtn}) remRow->addWidget(b);
  remLay->addLayout(remRow);

  m_remotesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No Git remotes configured."); }, 0, 3, remPane);
  m_remotesTable->setObjectName(QStringLiteral("gitRemotesTable"));
  m_remotesTable->setHorizontalHeaderLabels({tr("Remote"), tr("Fetch URL"), tr("Push URL")});
  m_remotesTable->verticalHeader()->setVisible(false);
  m_remotesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_remotesTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_remotesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_remotesTable->setAlternatingRowColors(true);
  m_remotesTable->horizontalHeader()->setStretchLastSection(true);
  m_remotesTable->setAccessibleName(tr("Git remotes table"));
  remLay->addWidget(m_remotesTable, 1);

  upperSplit->addWidget(brPane);
  upperSplit->addWidget(tagPane);
  upperSplit->addWidget(remPane);
  upperSplit->setStretchFactor(0, 42);
  upperSplit->setStretchFactor(1, 29);
  upperSplit->setStretchFactor(2, 29);

  // --- Lower pane: Inspection (describe, shortlog, range-diff, grep) ---
  auto* inspectPane = new QWidget(mainSplit);
  auto* inspectLay = new QVBoxLayout(inspectPane);
  inspectLay->setContentsMargins(0, 0, 0, 0);
  inspectLay->setSpacing(4);

  auto* inspectRow = new QHBoxLayout();
  inspectRow->setSpacing(5);
  auto* descBtn = makeBtn(tr("Describe"), QStringLiteral("gitWfDescribeBtn"), tr("Run git describe --tags --always"), inspectPane);
  connect(descBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->describeRef(m_repoRoot);
  });
  auto* shortlogBtn = makeBtn(tr("Shortlog"), QStringLiteral("gitWfShortlogBtn"), tr("Show contributor commit counts via git shortlog -sn"), inspectPane);
  connect(shortlogBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->shortlogSummary(m_repoRoot);
  });
  auto* rangeDiffBtn = makeBtn(tr("Range-Diff..."), QStringLiteral("gitWfRangeDiffBtn"), tr("Compare two commit ranges via git range-diff"), inspectPane);
  connect(rangeDiffBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onRangeDiffPrompt);

  m_grepEdit = new QLineEdit(inspectPane);
  m_grepEdit->setObjectName(QStringLiteral("gitWfGrepEdit"));
  m_grepEdit->setPlaceholderText(tr("git grep pattern..."));
  m_grepEdit->setAccessibleName(tr("Git grep search pattern"));
  auto* grepBtn = makeBtn(tr("Grep"), QStringLiteral("gitWfGrepBtn"), tr("Search repository using git grep"), inspectPane);
  auto runGrep = [this]() {
    if (!m_repoRoot.isEmpty() && !m_grepEdit->text().isEmpty()) {
      m_service->grepSearch(m_repoRoot, m_grepEdit->text());
    }
  };
  connect(grepBtn, &QPushButton::clicked, this, runGrep);
  connect(m_grepEdit, &QLineEdit::returnPressed, this, runGrep);

  inspectRow->addWidget(descBtn);
  inspectRow->addWidget(shortlogBtn);
  inspectRow->addWidget(rangeDiffBtn);
  inspectRow->addWidget(m_grepEdit, 1);
  inspectRow->addWidget(grepBtn);
  inspectLay->addLayout(inspectRow);

  m_outputView = new QPlainTextEdit(inspectPane);
  m_outputView->setObjectName(QStringLiteral("gitWorkflowOutput"));
  m_outputView->setReadOnly(true);
  m_outputView->setPlaceholderText(tr("Describe, shortlog, range-diff, grep, and sync output appears here."));
  m_outputView->setAccessibleName(tr("Git workflow inspection output"));
  inspectLay->addWidget(m_outputView, 1);

  mainSplit->addWidget(upperSplit);
  mainSplit->addWidget(inspectPane);
  mainSplit->setStretchFactor(0, 62);
  mainSplit->setStretchFactor(1, 38);
  root->addWidget(mainSplit, 1);

  m_statusLabel = new QLabel(this);
  m_statusLabel->setObjectName(QStringLiteral("gitWorkflowStatusLabel"));
  root->addWidget(m_statusLabel);

  // Wire service signals
  connect(m_service, &core::git::GitWorkflowService::branchesListed, this,
          [this](quint64, const QVector<core::git::GitBranchEntry>& list,
                 const core::git::GitWorkflowOpResult& res) {
            m_branchesInFlight = false;
            if (!res.ok) return;
            m_branchesTable->setRowCount(list.size());
            for (int r = 0; r < list.size(); ++r) {
              const auto& b = list[r];
              auto* nameItem = new QTableWidgetItem(b.current ? QStringLiteral("* ") + b.name : b.name);
              nameItem->setData(Qt::UserRole, b.name);
              m_branchesTable->setItem(r, 0, nameItem);
              m_branchesTable->setItem(r, 1, new QTableWidgetItem(b.shortHash));
              m_branchesTable->setItem(r, 2, new QTableWidgetItem(b.upstream));
              m_branchesTable->setItem(r, 3, new QTableWidgetItem(b.subject));
            }
            m_branchesTable->resizeColumnToContents(0);
            m_branchesTable->resizeColumnToContents(1);
          });

  connect(m_service, &core::git::GitWorkflowService::tagsListed, this,
          [this](quint64, const QVector<core::git::GitTagEntry>& list,
                 const core::git::GitWorkflowOpResult& res) {
            m_tagsInFlight = false;
            if (!res.ok) return;
            m_tagsTable->setRowCount(list.size());
            for (int r = 0; r < list.size(); ++r) {
              const auto& t = list[r];
              m_tagsTable->setItem(r, 0, new QTableWidgetItem(t.name));
              m_tagsTable->setItem(r, 1, new QTableWidgetItem(t.shortHash));
              m_tagsTable->setItem(r, 2, new QTableWidgetItem(t.dateIso));
              m_tagsTable->setItem(r, 3, new QTableWidgetItem(t.subject));
            }
            m_tagsTable->resizeColumnToContents(0);
            m_tagsTable->resizeColumnToContents(1);
          });

  connect(m_service, &core::git::GitWorkflowService::remotesListed, this,
          [this](quint64, const QVector<core::git::GitRemoteEntry>& list,
                 const core::git::GitWorkflowOpResult& res) {
            m_remotesInFlight = false;
            if (!res.ok) return;
            m_remotesTable->setRowCount(list.size());
            for (int r = 0; r < list.size(); ++r) {
              m_remotesTable->setItem(r, 0, new QTableWidgetItem(list[r].name));
              m_remotesTable->setItem(r, 1, new QTableWidgetItem(list[r].fetchUrl));
              m_remotesTable->setItem(r, 2, new QTableWidgetItem(list[r].pushUrl));
            }
            m_remotesTable->resizeColumnToContents(0);
          });

  connect(m_service, &core::git::GitWorkflowService::describeReady, this,
          [this](quint64, const QString& desc, const core::git::GitWorkflowOpResult& res) {
            m_outputView->setPlainText(res.ok ? tr("HEAD describe: %1").arg(desc) : res.errorMessage);
          });

  connect(m_service, &core::git::GitWorkflowService::shortlogReady, this,
          [this](quint64, const QVector<core::git::GitShortlogEntry>& entries,
                 const core::git::GitWorkflowOpResult& res) {
            if (!res.ok) {
              m_outputView->setPlainText(res.errorMessage);
              return;
            }
            QStringList lines;
            for (const auto& e : entries) {
              lines << QStringLiteral("%1\t%2").arg(e.commitCount, 6).arg(e.author);
            }
            m_outputView->setPlainText(lines.isEmpty() ? tr("No commits in shortlog.") : lines.join(QLatin1Char('\n')));
          });

  connect(m_service, &core::git::GitWorkflowService::rangeDiffReady, this,
          [this](quint64, const QString& diffText, const core::git::GitWorkflowOpResult& res) {
            m_outputView->setPlainText(res.ok ? (diffText.trimmed().isEmpty() ? tr("No differences between ranges.") : diffText)
                                              : res.errorMessage);
          });

  connect(m_service, &core::git::GitWorkflowService::grepResultsReady, this,
          [this](quint64, const QVector<core::git::GitGrepMatch>& matches,
                 const core::git::GitWorkflowOpResult& res) {
            if (!res.ok) {
              m_outputView->setPlainText(res.errorMessage);
              return;
            }
            QStringList lines;
            for (const auto& m : matches) {
              lines << QStringLiteral("%1:%2: %3").arg(m.file).arg(m.line).arg(m.text);
            }
            m_outputView->setPlainText(lines.isEmpty() ? tr("No matches found.") : lines.join(QLatin1Char('\n')));
            m_statusLabel->setText(tr("git grep: %1 match(es)").arg(matches.size()));
          });

  connect(m_service, &core::git::GitWorkflowService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitWorkflowOpResult& res) {
            const bool brMut = isMutatingBranchOrMergeOp(op);
            const bool tagMut = isMutatingTagOp(op);
            const bool remMut = isMutatingRemoteOp(op);
            if (!brMut && !tagMut && !remMut) return;
            const QString msg = res.ok ? tr("git %1 completed.").arg(op)
                                       : tr("git %1 failed: %2").arg(op, res.errorMessage);
            m_statusLabel->setText(msg);
            emit statusMessage(msg);
            if (!res.ok) {
              m_outputView->setPlainText(res.errorMessage);
              return;
            }
            if (brMut && !m_branchesInFlight) {
              m_branchesInFlight = true;
              m_service->listBranches(m_repoRoot);
            }
            if (tagMut && !m_tagsInFlight) {
              m_tagsInFlight = true;
              m_service->listTags(m_repoRoot);
            }
            if (remMut && !m_remotesInFlight) {
              m_remotesInFlight = true;
              m_service->listRemotes(m_repoRoot);
            }
          });

  reloadStyle();
}

void GitBranchesTagsRemotesTab::setRepositoryRoot(const QString& repoRoot, bool loadNow) {
  ++m_generation;
  m_service->cancelAll();
  m_refreshScheduled = false;
  m_branchesInFlight = false;
  m_tagsInFlight = false;
  m_remotesInFlight = false;
  m_repoRoot = repoRoot.trimmed();
  m_branchesTable->setRowCount(0);
  m_tagsTable->setRowCount(0);
  m_remotesTable->setRowCount(0);
  m_outputView->clear();
  m_statusLabel->clear();
  if (loadNow && !m_repoRoot.isEmpty()) scheduleRefresh();
}

void GitBranchesTagsRemotesTab::scheduleRefresh() {
  if (m_repoRoot.isEmpty() || m_refreshScheduled) return;
  m_refreshScheduled = true;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen]() {
    m_refreshScheduled = false;
    if (gen != m_generation || m_repoRoot.isEmpty()) return;
    refresh();
  });
}

void GitBranchesTagsRemotesTab::refresh() {
  if (m_repoRoot.isEmpty()) return;
  if (!m_branchesInFlight) {
    m_branchesInFlight = true;
    m_service->listBranches(m_repoRoot);
  }
  if (!m_tagsInFlight) {
    m_tagsInFlight = true;
    m_service->listTags(m_repoRoot);
  }
  if (!m_remotesInFlight) {
    m_remotesInFlight = true;
    m_service->listRemotes(m_repoRoot);
  }
}

void GitBranchesTagsRemotesTab::focusGrepInput() {
  if (m_grepEdit) m_grepEdit->setFocus();
}

QString GitBranchesTagsRemotesTab::selectedBranchName() const {
  const int r = m_branchesTable ? m_branchesTable->currentRow() : -1;
  if (r < 0) return {};
  if (auto* it = m_branchesTable->item(r, 0)) return it->data(Qt::UserRole).toString();
  return {};
}

QString GitBranchesTagsRemotesTab::selectedTagName() const {
  const int r = m_tagsTable ? m_tagsTable->currentRow() : -1;
  if (r < 0) return {};
  if (auto* it = m_tagsTable->item(r, 0)) return it->text().trimmed();
  return {};
}

QString GitBranchesTagsRemotesTab::selectedRemoteName() const {
  const int r = m_remotesTable ? m_remotesTable->currentRow() : -1;
  if (r < 0) return {};
  if (auto* it = m_remotesTable->item(r, 0)) return it->text().trimmed();
  return {};
}

void GitBranchesTagsRemotesTab::onCreateBranch() {
  if (m_repoRoot.isEmpty()) return;
  bool ok = false;
  const QString name = QInputDialog::getText(
      this, tr("Create & Switch Branch"), tr("New branch name:"), QLineEdit::Normal, QString(), &ok).trimmed();
  if (ok && !name.isEmpty()) m_service->switchBranch(m_repoRoot, name, true);
}

void GitBranchesTagsRemotesTab::onRenameBranch() {
  if (m_repoRoot.isEmpty()) return;
  const QString oldName = selectedBranchName();
  if (oldName.isEmpty()) return;
  bool ok = false;
  const QString newName = QInputDialog::getText(
      this, tr("Rename Branch"), tr("New name for '%1':").arg(oldName), QLineEdit::Normal, oldName, &ok).trimmed();
  if (ok && !newName.isEmpty() && newName != oldName) m_service->renameBranch(m_repoRoot, oldName, newName);
}

void GitBranchesTagsRemotesTab::onDeleteBranch() {
  if (m_repoRoot.isEmpty()) return;
  const QString name = selectedBranchName();
  if (name.isEmpty()) return;
  const auto ans = QMessageBox::warning(
      this, tr("Delete Branch"), tr("Delete branch '%1'?").arg(name),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (ans == QMessageBox::Yes) m_service->deleteBranch(m_repoRoot, name, false);
}

void GitBranchesTagsRemotesTab::onSetUpstream() {
  if (m_repoRoot.isEmpty()) return;
  const QString name = selectedBranchName();
  if (name.isEmpty()) return;
  bool ok = false;
  const QString up = QInputDialog::getText(
      this, tr("Set Upstream"), tr("Upstream ref for '%1' (e.g. origin/%1):").arg(name),
      QLineEdit::Normal, QStringLiteral("origin/") + name, &ok).trimmed();
  if (ok && !up.isEmpty()) m_service->setBranchUpstream(m_repoRoot, name, up);
}

void GitBranchesTagsRemotesTab::onMergeBranch() {
  if (m_repoRoot.isEmpty()) return;
  const QStringList modes = {tr("Default Merge"), tr("Fast-Forward Only (--ff-only)"),
                             tr("No Fast-Forward (--no-ff)"), tr("Squash (--squash)"),
                             tr("Abort Merge (--abort)"), tr("Continue Merge (--continue)")};
  bool ok = false;
  const QString chosen = QInputDialog::getItem(this, tr("Git Merge"), tr("Operation:"), modes, 0, false, &ok);
  if (!ok || chosen.isEmpty()) return;
  if (chosen == modes[4]) {
    m_service->mergeAbort(m_repoRoot);
    return;
  }
  if (chosen == modes[5]) {
    m_service->mergeContinue(m_repoRoot);
    return;
  }
  const QString target = selectedBranchName();
  const QString ref = QInputDialog::getText(
      this, tr("Merge Ref"), tr("Branch or ref to merge into HEAD:"), QLineEdit::Normal, target, &ok).trimmed();
  if (!ok || ref.isEmpty()) return;
  auto mode = core::git::GitMergeMode::Default;
  if (chosen == modes[1]) mode = core::git::GitMergeMode::FastForwardOnly;
  else if (chosen == modes[2]) mode = core::git::GitMergeMode::NoFastForward;
  else if (chosen == modes[3]) mode = core::git::GitMergeMode::Squash;
  m_service->mergeRef(m_repoRoot, ref, mode);
}

void GitBranchesTagsRemotesTab::onResetPrompt() {
  if (m_repoRoot.isEmpty()) return;
  const QStringList modes = {tr("Soft (--soft)"), tr("Mixed (--mixed)"), tr("Hard (--hard)")};
  bool ok = false;
  const QString chosen = QInputDialog::getItem(this, tr("Git Reset"), tr("Reset mode:"), modes, 1, false, &ok);
  if (!ok || chosen.isEmpty()) return;
  const QString ref = QInputDialog::getText(
      this, tr("Reset Target"), tr("Target commit or ref:"), QLineEdit::Normal, QStringLiteral("HEAD"), &ok).trimmed();
  if (!ok || ref.isEmpty()) return;
  auto mode = core::git::GitResetMode::Mixed;
  if (chosen == modes[0]) mode = core::git::GitResetMode::Soft;
  else if (chosen == modes[2]) {
    mode = core::git::GitResetMode::Hard;
    const auto ans = QMessageBox::warning(
        this, tr("Confirm Hard Reset"),
        tr("Reset HEAD to '%1' with --hard? All uncommitted working tree changes will be permanently discarded.").arg(ref),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans != QMessageBox::Yes) return;
  }
  m_service->resetToRef(m_repoRoot, ref, mode);
}

void GitBranchesTagsRemotesTab::onCreateTag() {
  if (m_repoRoot.isEmpty()) return;
  bool ok = false;
  const QString name = QInputDialog::getText(
      this, tr("Create Tag"), tr("Tag name (e.g. v0.18.1):"), QLineEdit::Normal, QString(), &ok).trimmed();
  if (!ok || name.isEmpty()) return;
  const QString msg = QInputDialog::getText(
      this, tr("Tag Message"), tr("Annotation message (leave empty for lightweight tag):"),
      QLineEdit::Normal, QString(), &ok).trimmed();
  if (!ok) return;
  m_service->createTag(m_repoRoot, name, QString(), !msg.isEmpty(), msg, false);
}

void GitBranchesTagsRemotesTab::onDeleteTag() {
  if (m_repoRoot.isEmpty()) return;
  const QString tag = selectedTagName();
  if (tag.isEmpty()) return;
  const auto ans = QMessageBox::warning(
      this, tr("Delete Tag"), tr("Delete local tag '%1'?").arg(tag),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (ans == QMessageBox::Yes) m_service->deleteTag(m_repoRoot, tag);
}

void GitBranchesTagsRemotesTab::onPushTag() {
  if (m_repoRoot.isEmpty()) return;
  const QString tag = selectedTagName();
  if (tag.isEmpty()) return;
  const QString rem = selectedRemoteName().isEmpty() ? QStringLiteral("origin") : selectedRemoteName();
  m_service->pushTag(m_repoRoot, rem, tag);
}

void GitBranchesTagsRemotesTab::onAddRemote() {
  if (m_repoRoot.isEmpty()) return;
  bool ok = false;
  const QString name = QInputDialog::getText(
      this, tr("Add Remote"), tr("Remote name:"), QLineEdit::Normal, QStringLiteral("upstream"), &ok).trimmed();
  if (!ok || name.isEmpty()) return;
  const QString url = QInputDialog::getText(
      this, tr("Remote URL"), tr("URL for '%1':").arg(name), QLineEdit::Normal, QString(), &ok).trimmed();
  if (ok && !url.isEmpty()) m_service->addRemote(m_repoRoot, name, url);
}

void GitBranchesTagsRemotesTab::onRenameRemote() {
  if (m_repoRoot.isEmpty()) return;
  const QString oldName = selectedRemoteName();
  if (oldName.isEmpty()) return;
  bool ok = false;
  const QString newName = QInputDialog::getText(
      this, tr("Rename Remote"), tr("New name for '%1':").arg(oldName), QLineEdit::Normal, oldName, &ok).trimmed();
  if (ok && !newName.isEmpty() && newName != oldName) m_service->renameRemote(m_repoRoot, oldName, newName);
}

void GitBranchesTagsRemotesTab::onSetRemoteUrl() {
  if (m_repoRoot.isEmpty()) return;
  const QString name = selectedRemoteName();
  if (name.isEmpty()) return;
  bool ok = false;
  const QString url = QInputDialog::getText(
      this, tr("Set Remote URL"), tr("New URL for '%1':").arg(name), QLineEdit::Normal, QString(), &ok).trimmed();
  if (ok && !url.isEmpty()) m_service->setRemoteUrl(m_repoRoot, name, url);
}

void GitBranchesTagsRemotesTab::onRemoveRemote() {
  if (m_repoRoot.isEmpty()) return;
  const QString name = selectedRemoteName();
  if (name.isEmpty()) return;
  const auto ans = QMessageBox::warning(
      this, tr("Remove Remote"), tr("Remove remote '%1'?").arg(name),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (ans == QMessageBox::Yes) m_service->removeRemote(m_repoRoot, name);
}

void GitBranchesTagsRemotesTab::onRangeDiffPrompt() {
  if (m_repoRoot.isEmpty()) return;
  bool ok = false;
  const QString rangeA = QInputDialog::getText(
      this, tr("Git Range-Diff"), tr("First range (e.g. main..topic@{1}):"),
      QLineEdit::Normal, QStringLiteral("HEAD~2..HEAD~1"), &ok).trimmed();
  if (!ok || rangeA.isEmpty()) return;
  const QString rangeB = QInputDialog::getText(
      this, tr("Git Range-Diff"), tr("Second range (e.g. main..topic):"),
      QLineEdit::Normal, QStringLiteral("HEAD~1..HEAD"), &ok).trimmed();
  if (ok && !rangeB.isEmpty()) m_service->rangeDiff(m_repoRoot, rangeA, rangeB);
}

void GitBranchesTagsRemotesTab::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  const int rowH = (std::max)(22, QFontMetrics(uiF).height() + 6);
  for (QTableWidget* tbl : {m_branchesTable, m_tagsTable, m_remotesTable}) {
    if (!tbl) continue;
    tbl->setFont(codeF);
    tbl->verticalHeader()->setDefaultSectionSize(rowH);
  }
  if (m_outputView) m_outputView->setFont(codeF);
  setStyleSheet(QStringLiteral(
      "QLabel#gitBranchesSectionLabel, QLabel#gitTagsSectionLabel, QLabel#gitRemotesSectionLabel {"
      " color: %1; font-weight: 600; }"
      "QLabel#gitWorkflowStatusLabel { color: %2; }")
                    .arg(pal.textHex, pal.mutedTextHex));
}

}  // namespace gridlock::ui
