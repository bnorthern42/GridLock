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
  root->setContentsMargins(4, 2, 4, 2);
  root->setSpacing(3);

  auto makeBtn = [&](const QString& text, const QString& obj, const QString& a11y,
                     QWidget* p = nullptr) -> QPushButton* {
    auto* b = new QPushButton(text, p ? p : this);
    b->setObjectName(obj);
    b->setAccessibleName(a11y);
    return b;
  };

  // Single compact top workflow strip: Sync, Merge, Reset, inline status, Refresh.
  m_topBar = new QWidget(this);
  m_topBar->setObjectName(QStringLiteral("gitWfTopBar"));
  m_topBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* topBar = new QHBoxLayout(m_topBar);
  topBar->setContentsMargins(0, 0, 0, 0);
  topBar->setSpacing(4);

  auto* fetchBtn = makeBtn(tr("Fetch"), QStringLiteral("gitWfFetchBtn"), tr("Fetch all remotes and prune"), m_topBar);
  connect(fetchBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->fetchRemote(m_repoRoot, QString(), true, true, true);
  });
  auto* pullBtn = makeBtn(tr("Pull"), QStringLiteral("gitWfPullBtn"), tr("Pull from upstream remote"), m_topBar);
  connect(pullBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->pullRemote(m_repoRoot);
  });
  auto* pushBtn = makeBtn(tr("Push"), QStringLiteral("gitWfPushBtn"), tr("Push current branch to remote"), m_topBar);
  connect(pushBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->pushRemote(m_repoRoot);
  });
  auto* mergeBtn = makeBtn(tr("Merge..."), QStringLiteral("gitWfMergeBtn"), tr("Merge selected branch or abort/continue"), m_topBar);
  connect(mergeBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onMergeBranch);
  auto* mergeToolBtn = makeBtn(tr("Mergetool"), QStringLiteral("gitWfMergetoolBtn"), tr("Launch configured git mergetool"), m_topBar);
  connect(mergeToolBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    const bool launched = m_service->launchMergetool(m_repoRoot);
    m_statusLabel->setText(launched ? tr("Launched git mergetool.") : tr("Failed to launch git mergetool."));
  });
  auto* resetBtn = makeBtn(tr("Reset..."), QStringLiteral("gitWfResetBtn"), tr("Reset HEAD (soft, mixed, or hard)"), m_topBar);
  connect(resetBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onResetPrompt);
  auto* refreshBtn = makeBtn(tr("Refresh"), QStringLiteral("gitWfRefreshBtn"), tr("Refresh branches, tags, and remotes"), m_topBar);
  connect(refreshBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::refresh);

  m_statusLabel = new QLabel(m_topBar);
  m_statusLabel->setObjectName(QStringLiteral("gitWorkflowStatusLabel"));
  m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  m_statusLabel->setMinimumWidth(0);

  for (QPushButton* b : {fetchBtn, pullBtn, pushBtn, mergeBtn, mergeToolBtn, resetBtn}) {
    topBar->addWidget(b);
  }
  topBar->addWidget(m_statusLabel, 1);
  topBar->addWidget(refreshBtn);
  root->addWidget(m_topBar);

  // Horizontal splitter: left = full-height Branches, right = switchable Tags / Remotes / Inspect.
  auto* mainSplit = new QSplitter(Qt::Horizontal, this);
  mainSplit->setObjectName(QStringLiteral("gitBranchesMainSplitter"));
  mainSplit->setChildrenCollapsible(false);

  // --- Left pane: Branches ---
  auto* brPane = new QWidget(mainSplit);
  auto* brLay = new QVBoxLayout(brPane);
  brLay->setContentsMargins(0, 0, 0, 0);
  brLay->setSpacing(3);

  m_branchesBar = new QWidget(brPane);
  m_branchesBar->setObjectName(QStringLiteral("gitBranchesActionBar"));
  m_branchesBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* brRow = new QHBoxLayout(m_branchesBar);
  brRow->setContentsMargins(0, 0, 0, 0);
  brRow->setSpacing(4);
  auto* brLbl = new QLabel(tr("Branches"), m_branchesBar);
  brLbl->setObjectName(QStringLiteral("gitBranchesSectionLabel"));
  auto* switchBtn = makeBtn(tr("Switch"), QStringLiteral("gitBranchSwitchBtn"), tr("Switch to selected branch"), m_branchesBar);
  connect(switchBtn, &QPushButton::clicked, this, [this]() {
    const QString b = selectedBranchName();
    if (!m_repoRoot.isEmpty() && !b.isEmpty()) m_service->switchBranch(m_repoRoot, b);
  });
  auto* newBrBtn = makeBtn(tr("New..."), QStringLiteral("gitBranchNewBtn"), tr("Create new branch"), m_branchesBar);
  connect(newBrBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onCreateBranch);
  auto* renBrBtn = makeBtn(tr("Rename..."), QStringLiteral("gitBranchRenameBtn"), tr("Rename selected branch"), m_branchesBar);
  connect(renBrBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onRenameBranch);
  auto* upBrBtn = makeBtn(tr("Upstream..."), QStringLiteral("gitBranchUpstreamBtn"), tr("Set upstream tracking branch"), m_branchesBar);
  connect(upBrBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onSetUpstream);
  auto* delBrBtn = makeBtn(tr("Delete"), QStringLiteral("gitBranchDeleteBtn"), tr("Delete selected branch"), m_branchesBar);
  connect(delBrBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onDeleteBranch);
  brRow->addWidget(brLbl, 1);
  for (QPushButton* b : {switchBtn, newBrBtn, renBrBtn, upBrBtn, delBrBtn}) brRow->addWidget(b);
  brLay->addWidget(m_branchesBar);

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

  // --- Right pane: switchable Tags / Remotes / Inspect ---
  auto* rightPane = new QWidget(mainSplit);
  auto* rightLay = new QVBoxLayout(rightPane);
  rightLay->setContentsMargins(0, 0, 0, 0);
  rightLay->setSpacing(3);

  m_secondaryBar = new QWidget(rightPane);
  m_secondaryBar->setObjectName(QStringLiteral("gitBranchesSecondaryBar"));
  m_secondaryBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* secRow = new QHBoxLayout(m_secondaryBar);
  secRow->setContentsMargins(0, 0, 0, 0);
  secRow->setSpacing(4);

  m_tagsPageBtn = makeBtn(tr("Tags"), QStringLiteral("gitBranchesShowTagsBtn"), tr("Show Git tags view"), m_secondaryBar);
  m_tagsPageBtn->setCheckable(true);
  m_tagsPageBtn->setChecked(true);
  m_remotesPageBtn = makeBtn(tr("Remotes"), QStringLiteral("gitBranchesShowRemotesBtn"), tr("Show Git remotes view"), m_secondaryBar);
  m_remotesPageBtn->setCheckable(true);
  m_inspectPageBtn = makeBtn(tr("Inspect"), QStringLiteral("gitBranchesShowInspectBtn"), tr("Show Git describe, shortlog, range-diff, and grep view"), m_secondaryBar);
  m_inspectPageBtn->setCheckable(true);
  connect(m_tagsPageBtn, &QPushButton::clicked, this, [this]() { selectSecondaryPage(0); });
  connect(m_remotesPageBtn, &QPushButton::clicked, this, [this]() { selectSecondaryPage(1); });
  connect(m_inspectPageBtn, &QPushButton::clicked, this, [this]() { selectSecondaryPage(2); });

  secRow->addWidget(m_tagsPageBtn);
  secRow->addWidget(m_remotesPageBtn);
  secRow->addWidget(m_inspectPageBtn);

  m_secondaryActionsStack = new QStackedWidget(m_secondaryBar);
  m_secondaryActionsStack->setObjectName(QStringLiteral("gitBranchesSecondaryActionsStack"));
  m_secondaryActionsStack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

  // Page 0 actions: Tags
  auto* tagActions = new QWidget(m_secondaryActionsStack);
  auto* tagRow = new QHBoxLayout(tagActions);
  tagRow->setContentsMargins(0, 0, 0, 0);
  tagRow->setSpacing(4);
  tagRow->addStretch(1);
  auto* newTagBtn = makeBtn(tr("New..."), QStringLiteral("gitTagNewBtn"), tr("Create Git tag"), tagActions);
  connect(newTagBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onCreateTag);
  auto* pushTagBtn = makeBtn(tr("Push"), QStringLiteral("gitTagPushBtn"), tr("Push selected tag to remote"), tagActions);
  connect(pushTagBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onPushTag);
  auto* delTagBtn = makeBtn(tr("Delete"), QStringLiteral("gitTagDeleteBtn"), tr("Delete selected Git tag"), tagActions);
  connect(delTagBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onDeleteTag);
  for (QPushButton* b : {newTagBtn, pushTagBtn, delTagBtn}) tagRow->addWidget(b);
  m_secondaryActionsStack->addWidget(tagActions);

  // Page 1 actions: Remotes
  auto* remActions = new QWidget(m_secondaryActionsStack);
  auto* remRow = new QHBoxLayout(remActions);
  remRow->setContentsMargins(0, 0, 0, 0);
  remRow->setSpacing(4);
  remRow->addStretch(1);
  auto* addRemBtn = makeBtn(tr("Add..."), QStringLiteral("gitRemoteAddBtn"), tr("Add Git remote"), remActions);
  connect(addRemBtn, &QPushButton::clicked, this, &GitBranchesTagsRemotesTab::onAddRemote);
  auto* manageRemBtn = makeBtn(tr("Manage"), QStringLiteral("gitRemoteManageBtn"), tr("Manage selected Git remote (URL, rename, prune, remove)"), remActions);
  auto* remMenu = new QMenu(manageRemBtn);
  remMenu->addAction(tr("Set URL..."), this, &GitBranchesTagsRemotesTab::onSetRemoteUrl);
  remMenu->addAction(tr("Rename..."), this, &GitBranchesTagsRemotesTab::onRenameRemote);
  remMenu->addAction(tr("Prune"), this, [this]() {
    const QString rem = selectedRemoteName();
    if (!m_repoRoot.isEmpty() && !rem.isEmpty()) m_service->pruneRemote(m_repoRoot, rem);
  });
  remMenu->addSeparator();
  remMenu->addAction(tr("Remove"), this, &GitBranchesTagsRemotesTab::onRemoveRemote);
  manageRemBtn->setMenu(remMenu);
  remRow->addWidget(addRemBtn);
  remRow->addWidget(manageRemBtn);
  m_secondaryActionsStack->addWidget(remActions);

  // Page 2 actions: Inspection (Describe / Shortlog / Range-Diff menu + git grep)
  auto* inspectActions = new QWidget(m_secondaryActionsStack);
  auto* inspectRow = new QHBoxLayout(inspectActions);
  inspectRow->setContentsMargins(0, 0, 0, 0);
  inspectRow->setSpacing(4);
  auto* toolsBtn = makeBtn(tr("Tools"), QStringLiteral("gitWfInspectToolsBtn"), tr("Run git describe, shortlog, or range-diff"), inspectActions);
  auto* toolsMenu = new QMenu(toolsBtn);
  toolsMenu->addAction(tr("Describe (git describe --tags --always)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->describeRef(m_repoRoot);
  });
  toolsMenu->addAction(tr("Shortlog (git shortlog -sn)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->shortlogSummary(m_repoRoot);
  });
  toolsMenu->addAction(tr("Range-Diff..."), this, &GitBranchesTagsRemotesTab::onRangeDiffPrompt);
  toolsBtn->setMenu(toolsMenu);

  m_grepEdit = new QLineEdit(inspectActions);
  m_grepEdit->setObjectName(QStringLiteral("gitWfGrepEdit"));
  m_grepEdit->setPlaceholderText(tr("git grep pattern..."));
  m_grepEdit->setAccessibleName(tr("Git grep search pattern"));
  m_grepEdit->setMinimumWidth(80);
  auto* grepBtn = makeBtn(tr("Grep"), QStringLiteral("gitWfGrepBtn"), tr("Search repository using git grep"), inspectActions);
  auto runGrep = [this]() {
    if (!m_repoRoot.isEmpty() && !m_grepEdit->text().isEmpty()) {
      m_service->grepSearch(m_repoRoot, m_grepEdit->text());
    }
  };
  connect(grepBtn, &QPushButton::clicked, this, runGrep);
  connect(m_grepEdit, &QLineEdit::returnPressed, this, runGrep);
  inspectRow->addWidget(toolsBtn);
  inspectRow->addWidget(m_grepEdit, 1);
  inspectRow->addWidget(grepBtn);
  m_secondaryActionsStack->addWidget(inspectActions);

  secRow->addWidget(m_secondaryActionsStack, 1);
  rightLay->addWidget(m_secondaryBar);

  m_secondaryContentStack = new QStackedWidget(rightPane);
  m_secondaryContentStack->setObjectName(QStringLiteral("gitBranchesSecondaryContentStack"));

  m_tagsTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No tags in repository."); }, 0, 4, m_secondaryContentStack);
  m_tagsTable->setObjectName(QStringLiteral("gitTagsTable"));
  m_tagsTable->setHorizontalHeaderLabels({tr("Tag"), tr("Commit"), tr("Date"), tr("Subject")});
  m_tagsTable->verticalHeader()->setVisible(false);
  m_tagsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_tagsTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_tagsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_tagsTable->setAlternatingRowColors(true);
  m_tagsTable->horizontalHeader()->setStretchLastSection(true);
  m_tagsTable->setAccessibleName(tr("Git tags table"));
  m_secondaryContentStack->addWidget(m_tagsTable);

  m_remotesTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No Git remotes configured."); }, 0, 3, m_secondaryContentStack);
  m_remotesTable->setObjectName(QStringLiteral("gitRemotesTable"));
  m_remotesTable->setHorizontalHeaderLabels({tr("Remote"), tr("Fetch URL"), tr("Push URL")});
  m_remotesTable->verticalHeader()->setVisible(false);
  m_remotesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_remotesTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_remotesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_remotesTable->setAlternatingRowColors(true);
  m_remotesTable->horizontalHeader()->setStretchLastSection(true);
  m_remotesTable->setAccessibleName(tr("Git remotes table"));
  m_secondaryContentStack->addWidget(m_remotesTable);

  m_outputView = new QPlainTextEdit(m_secondaryContentStack);
  m_outputView->setObjectName(QStringLiteral("gitWorkflowOutput"));
  m_outputView->setReadOnly(true);
  m_outputView->setPlaceholderText(tr("Describe, shortlog, range-diff, grep, and sync output appears here."));
  m_outputView->setAccessibleName(tr("Git workflow inspection output"));
  m_secondaryContentStack->addWidget(m_outputView);

  rightLay->addWidget(m_secondaryContentStack, 1);

  mainSplit->addWidget(brPane);
  mainSplit->addWidget(rightPane);
  mainSplit->setStretchFactor(0, 52);
  mainSplit->setStretchFactor(1, 48);
  root->addWidget(mainSplit, 1);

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
            selectSecondaryPage(2);
            m_outputView->setPlainText(res.ok ? tr("HEAD describe: %1").arg(desc) : res.errorMessage);
          });

  connect(m_service, &core::git::GitWorkflowService::shortlogReady, this,
          [this](quint64, const QVector<core::git::GitShortlogEntry>& entries,
                 const core::git::GitWorkflowOpResult& res) {
            selectSecondaryPage(2);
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
            selectSecondaryPage(2);
            m_outputView->setPlainText(res.ok ? (diffText.trimmed().isEmpty() ? tr("No differences between ranges.") : diffText)
                                              : res.errorMessage);
          });

  connect(m_service, &core::git::GitWorkflowService::grepResultsReady, this,
          [this](quint64, const QVector<core::git::GitGrepMatch>& matches,
                 const core::git::GitWorkflowOpResult& res) {
            selectSecondaryPage(2);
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

void GitBranchesTagsRemotesTab::selectSecondaryPage(int index) {
  const int clamped = std::clamp(index, 0, 2);
  if (m_secondaryActionsStack) m_secondaryActionsStack->setCurrentIndex(clamped);
  if (m_secondaryContentStack) m_secondaryContentStack->setCurrentIndex(clamped);
  if (m_tagsPageBtn) m_tagsPageBtn->setChecked(clamped == 0);
  if (m_remotesPageBtn) m_remotesPageBtn->setChecked(clamped == 1);
  if (m_inspectPageBtn) m_inspectPageBtn->setChecked(clamped == 2);
}

void GitBranchesTagsRemotesTab::focusGrepInput() {
  selectSecondaryPage(2);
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
  const QFont codeF = core::ThemeManager::codeFont();
  const int rowH = (std::max)(22, QFontMetrics(codeF).height() + 6);
  for (QTableWidget* tbl : {m_branchesTable, m_tagsTable, m_remotesTable}) {
    if (!tbl) continue;
    tbl->setFont(codeF);
    tbl->verticalHeader()->setDefaultSectionSize(rowH);
  }
  if (m_outputView) m_outputView->setFont(codeF);
  setStyleSheet(QStringLiteral(
      "QLabel#gitBranchesSectionLabel, QLabel#gitTagsSectionLabel, QLabel#gitRemotesSectionLabel {"
      " color: %1; font-weight: 500; }"
      "QLabel#gitWorkflowStatusLabel { color: %2; }")
                    .arg(pal.textHex, pal.mutedTextHex));
}

}  // namespace gridlock::ui
