/**
 * @file GitHistoryBisectTab.cpp
 * @brief Implementation of the History, Reflog & interactive Bisect tab.
 */

#include "GitHistoryBisectTab.hpp"
#include "DetachablePaneHost.hpp"
#include "core/git/GitProcessTeardown.hpp"
#include "GitCommitGraphView.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

constexpr QChar kFieldSep = QChar(0x1f);
constexpr QChar kRecordSep = QChar(0x1e);
constexpr qsizetype kMaxGitLogBytes = 2 * 1024 * 1024;

bool isMutatingHistoryOp(const QString& op) {
  return op == QLatin1String("cherry-pick") || op == QLatin1String("revert") ||
         op == QLatin1String("commit-fixup") || op == QLatin1String("reflog-checkout") ||
         op == QLatin1String("reflog-branch");
}

QString signatureBadgeLabel(QChar code, const QString& signer) {
  switch (code.toLatin1()) {
    case 'G':
      return signer.isEmpty() ? QObject::tr("Valid") : QObject::tr("Valid (%1)").arg(signer);
    case 'B':
      return QObject::tr("Bad");
    case 'U':
      return signer.isEmpty() ? QObject::tr("Untrusted") : QObject::tr("Untrusted (%1)").arg(signer);
    case 'X':
      return QObject::tr("Expired");
    case 'Y':
      return QObject::tr("Expired key");
    case 'R':
      return QObject::tr("Revoked");
    case 'E':
      return QObject::tr("Unverified");
    default:
      return QString();
  }
}

QColor signatureBadgeColor(QChar code, const core::ThemeManager::ThemePalette& pal) {
  switch (code.toLatin1()) {
    case 'G':
      return QColor(pal.successHex);
    case 'B':
    case 'R':
      return QColor(pal.errorHex);
    case 'U':
    case 'X':
    case 'Y':
    case 'E':
      return QColor(pal.warningHex);
    default:
      return QColor(pal.mutedTextHex);
  }
}

void cancelProcess(QPointer<QProcess>& proc) {
  core::git::cancelGitProcessAsync(proc.data());
  proc = nullptr;
}

}  // namespace

QVector<GitHistoryCommitRow> GitHistoryBisectTab::parseHistoryLogOutput(const QString& stdoutText) {
  QVector<GitHistoryCommitRow> out;
  const QStringList records = stdoutText.split(kRecordSep, Qt::SkipEmptyParts);
  out.reserve(records.size());
  for (const QString& raw : records) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) continue;
    const QStringList parts = trimmed.split(kFieldSep);
    if (parts.size() < 7) continue;
    GitHistoryCommitRow row;
    row.hash = parts[0].trimmed();
    row.shortHash = parts[1].trimmed();
    const QString sig = parts[2].trimmed();
    row.sigStatus = sig.isEmpty() ? QLatin1Char('N') : sig.at(0);
    row.signer = parts[3].trimmed();
    row.author = parts[4].trimmed();
    row.dateIso = parts[5].trimmed();
    row.subject = parts[6].trimmed();
    if (!row.hash.isEmpty()) out.push_back(std::move(row));
  }
  return out;
}

GitHistoryBisectTab::GitHistoryBisectTab(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("GitHistoryBisectTab"));
  m_powerOps = new core::git::GitPowerOpsService(this);
  m_notesService = new core::git::GitNotesService(this);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 6, 6, 6);
  root->setSpacing(6);

  // Interactive Bisect status & action bar
  m_bisectBar = new QFrame(this);
  m_bisectBar->setObjectName(QStringLiteral("gitBisectBar"));
  auto* bisectLayout = new QHBoxLayout(m_bisectBar);
  bisectLayout->setContentsMargins(8, 5, 8, 5);
  bisectLayout->setSpacing(6);

  m_bisectStatusLabel = new QLabel(tr("Bisect inactive"), m_bisectBar);
  m_bisectStatusLabel->setObjectName(QStringLiteral("gitBisectStatusLabel"));
  m_bisectStatusLabel->setAccessibleName(tr("Git bisect status"));

  m_bisectStartBtn = new QPushButton(tr("Start Bisect"), m_bisectBar);
  m_bisectStartBtn->setObjectName(QStringLiteral("gitBisectStartBtn"));
  m_bisectStartBtn->setAccessibleName(tr("Start git bisect session"));
  m_bisectGoodBtn = new QPushButton(tr("Good"), m_bisectBar);
  m_bisectGoodBtn->setObjectName(QStringLiteral("gitBisectGoodBtn"));
  m_bisectGoodBtn->setAccessibleName(tr("Mark current commit good in bisect"));
  m_bisectBadBtn = new QPushButton(tr("Bad"), m_bisectBar);
  m_bisectBadBtn->setObjectName(QStringLiteral("gitBisectBadBtn"));
  m_bisectBadBtn->setAccessibleName(tr("Mark current commit bad in bisect"));
  m_bisectSkipBtn = new QPushButton(tr("Skip"), m_bisectBar);
  m_bisectSkipBtn->setObjectName(QStringLiteral("gitBisectSkipBtn"));
  m_bisectSkipBtn->setAccessibleName(tr("Skip current commit in bisect"));
  m_bisectResetBtn = new QPushButton(tr("Reset"), m_bisectBar);
  m_bisectResetBtn->setObjectName(QStringLiteral("gitBisectResetBtn"));
  m_bisectResetBtn->setAccessibleName(tr("Reset and end git bisect session"));
  m_refreshBtn = new QPushButton(tr("Refresh"), m_bisectBar);
  m_refreshBtn->setObjectName(QStringLiteral("gitHistoryRefreshBtn"));
  m_refreshBtn->setAccessibleName(tr("Refresh commit history, reflog, and bisect status"));

  bisectLayout->addWidget(m_bisectStatusLabel, 1);
  bisectLayout->addWidget(m_bisectStartBtn);
  bisectLayout->addWidget(m_bisectGoodBtn);
  bisectLayout->addWidget(m_bisectBadBtn);
  bisectLayout->addWidget(m_bisectSkipBtn);
  bisectLayout->addWidget(m_bisectResetBtn);
  bisectLayout->addWidget(m_refreshBtn);
  root->addWidget(m_bisectBar);

  // Split: Commit History (top) + Reflog Viewer (bottom)
  auto* splitter = new QSplitter(Qt::Vertical, this);
  splitter->setObjectName(QStringLiteral("gitHistoryReflogSplitter"));
  splitter->setChildrenCollapsible(false);

  // Top pane: Commit History table
  auto* historyPane = new QWidget(splitter);
  auto* historyLayout = new QVBoxLayout(historyPane);
  historyLayout->setContentsMargins(0, 0, 0, 0);
  historyLayout->setSpacing(4);

  auto* historyHdr = new QLabel(tr("Commit History (right-click for Note, Cherry-pick, Revert, Fixup, Branch, Bisect)"), historyPane);
  historyHdr->setObjectName(QStringLiteral("gitHistorySectionLabel"));
  historyLayout->addWidget(historyHdr);

  m_historyTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No commits loaded. Open a Git repository to inspect history, signatures, and notes."); },
      historyPane);
  m_historyTable->setObjectName(QStringLiteral("gitHistoryTable"));
  m_historyTable->setColumnCount(6);
  m_historyTable->setHorizontalHeaderLabels(
      {tr("Hash"), tr("Signature"), tr("Note"), tr("Author"), tr("Date"), tr("Subject")});
  m_historyTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_historyTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_historyTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_historyTable->setAlternatingRowColors(true);
  m_historyTable->setContextMenuPolicy(Qt::CustomContextMenu);
  m_historyTable->verticalHeader()->setVisible(false);
  m_historyTable->horizontalHeader()->setStretchLastSection(true);
  m_historyTable->setAccessibleName(tr("Git commit history table"));
  historyLayout->addWidget(m_historyTable, 1);

  // Bottom pane: Reflog viewer + recovery buttons
  auto* reflogPane = new QWidget(splitter);
  auto* reflogLayout = new QVBoxLayout(reflogPane);
  reflogLayout->setContentsMargins(0, 0, 0, 0);
  reflogLayout->setSpacing(4);

  auto* reflogBar = new QHBoxLayout();
  reflogBar->setContentsMargins(0, 0, 0, 0);
  reflogBar->setSpacing(6);
  auto* reflogHdr = new QLabel(tr("Reflog"), reflogPane);
  reflogHdr->setObjectName(QStringLiteral("gitReflogSectionLabel"));
  m_reflogBranchBtn = new QPushButton(tr("Recover Branch..."), reflogPane);
  m_reflogBranchBtn->setObjectName(QStringLiteral("gitReflogBranchBtn"));
  m_reflogBranchBtn->setAccessibleName(tr("Create recovery branch from selected reflog entry"));
  m_reflogDetachBtn = new QPushButton(tr("Checkout Detached"), reflogPane);
  m_reflogDetachBtn->setObjectName(QStringLiteral("gitReflogDetachBtn"));
  m_reflogDetachBtn->setAccessibleName(tr("Checkout selected reflog entry as detached HEAD"));
  reflogBar->addWidget(reflogHdr, 1);
  reflogBar->addWidget(m_reflogBranchBtn);
  reflogBar->addWidget(m_reflogDetachBtn);
  reflogLayout->addLayout(reflogBar);

  m_reflogTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No reflog entries available."); },
      reflogPane);
  m_reflogTable->setObjectName(QStringLiteral("gitReflogTable"));
  m_reflogTable->setColumnCount(5);
  m_reflogTable->setHorizontalHeaderLabels(
      {tr("Selector"), tr("Hash"), tr("Action"), tr("Subject"), tr("Date")});
  m_reflogTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_reflogTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_reflogTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_reflogTable->setAlternatingRowColors(true);
  m_reflogTable->setContextMenuPolicy(Qt::CustomContextMenu);
  m_reflogTable->verticalHeader()->setVisible(false);
  m_reflogTable->horizontalHeader()->setStretchLastSection(true);
  m_reflogTable->setAccessibleName(tr("Git reflog table"));
  reflogLayout->addWidget(m_reflogTable, 1);

  splitter->addWidget(historyPane);
  splitter->addWidget(reflogPane);
  splitter->setStretchFactor(0, 62);
  splitter->setStretchFactor(1, 38);

  m_subTabs = new QTabWidget(this);
  m_subTabs->setObjectName(QStringLiteral("gitHistorySubTabs"));
  m_subTabs->setDocumentMode(true);
  m_graphView = new GitCommitGraphView(m_subTabs);
  connect(m_graphView, &GitCommitGraphView::openCommitNoteRequested, this,
          &GitHistoryBisectTab::openCommitNoteRequested);
  connect(m_graphView, &GitCommitGraphView::openFileRequested, this,
          &GitHistoryBisectTab::openFileRequested);
  connect(m_graphView, &GitCommitGraphView::statusMessage, this, [this](const QString& msg) {
    if (m_statusLabel) m_statusLabel->setText(msg);
    emit statusMessage(msg);
  });
  m_subTabs->addTab(m_graphView, tr("Commit Graph"));
  m_subTabs->addTab(splitter, tr("History && Reflog"));
  m_graphHost = new DetachablePaneHost(
      QStringLiteral("git.graph"), tr("Commit Graph"), m_graphView, this);
  m_graphHost->attachToTabSlot(m_subTabs, tr("Commit Graph"));
  m_graphHost->attachToggleButton(m_graphView->popOutButton());
  m_reflogHost = new DetachablePaneHost(
      QStringLiteral("git.reflog"), tr("Git History & Reflog"), splitter, this);
  m_reflogHost->attachToTabSlot(m_subTabs, tr("History && Reflog"));
  connect(m_graphView, &GitCommitGraphView::moveMenuRequested, this,
          [this](const QPoint& globalPos) {
            if (m_graphHost) m_graphHost->showContextMenu(globalPos, m_graphView);
          });
  if (QTabBar* subBar = m_subTabs->tabBar()) {
    subBar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(subBar, &QTabBar::customContextMenuRequested, this, [this, subBar](const QPoint& pos) {
      int idx = subBar->tabAt(pos);
      if (idx < 0) idx = subBar->currentIndex();
      DetachablePaneHost* targetHost = (idx == 0) ? m_graphHost : ((idx == 1) ? m_reflogHost : nullptr);
      if (targetHost) {
        targetHost->showContextMenu(subBar->mapToGlobal(pos), subBar);
      }
    });
  }
  root->addWidget(m_subTabs, 1);

  m_statusLabel = new QLabel(this);
  m_statusLabel->setObjectName(QStringLiteral("gitHistoryStatusLabel"));
  m_statusLabel->setAccessibleName(tr("Git history and bisect status message"));
  root->addWidget(m_statusLabel);

  // Wire buttons
  connect(m_refreshBtn, &QPushButton::clicked, this, &GitHistoryBisectTab::refresh);
  connect(m_bisectStartBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    const QString sel = selectedHistoryHash();
    m_powerOps->bisectStart(m_repoRoot, sel.isEmpty() ? QStringLiteral("HEAD") : sel);
  });
  connect(m_bisectGoodBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->bisectGood(m_repoRoot);
  });
  connect(m_bisectBadBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->bisectBad(m_repoRoot);
  });
  connect(m_bisectSkipBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->bisectSkip(m_repoRoot);
  });
  connect(m_bisectResetBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_powerOps->bisectReset(m_repoRoot);
  });

  connect(m_historyTable, &QTableWidget::customContextMenuRequested,
          this, &GitHistoryBisectTab::showHistoryContextMenu);
  connect(m_reflogTable, &QTableWidget::customContextMenuRequested,
          this, &GitHistoryBisectTab::showReflogContextMenu);
  connect(m_reflogBranchBtn, &QPushButton::clicked, this, [this]() {
    const QString sel = selectedReflogSelector();
    if (!sel.isEmpty()) promptCreateBranchFromReflog(sel);
  });
  connect(m_reflogDetachBtn, &QPushButton::clicked, this, [this]() {
    const QString sel = selectedReflogSelector();
    if (!m_repoRoot.isEmpty() && !sel.isEmpty()) {
      m_powerOps->reflogCheckoutDetached(m_repoRoot, sel);
    }
  });

  // Wire services
  connect(m_notesService, &core::git::GitNotesService::notesListed, this,
          [this](quint64, const QVector<core::git::GitNoteEntry>& entries,
                 const core::git::GitNotesOpResult& res) {
            m_notesInFlight = false;
            if (!res.ok) return;
            m_notedCommits.clear();
            for (const auto& e : entries) {
              m_notedCommits.insert(e.objectHash);
            }
            rebuildHistoryTable();
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::bisectUpdated, this,
          [this](quint64, const core::git::GitBisectState& state,
                 const core::git::GitOpResult& res) {
            if (res.op == QLatin1String("bisect-status")) m_bisectInFlight = false;
            updateBisectUi(state);
            if (!res.ok && !res.errorMessage.isEmpty()) {
              m_statusLabel->setText(res.errorMessage);
              emit statusMessage(res.errorMessage);
            } else if (!state.summary.isEmpty()) {
              m_statusLabel->setText(state.summary);
            }
            if (res.ok && res.op != QLatin1String("bisect-status")) {
              refreshHistoryLog();
              refreshReflog();
            }
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::reflogListed, this,
          [this](quint64, const QVector<core::git::GitReflogEntry>& entries,
                 const core::git::GitOpResult& res) {
            m_reflogInFlight = false;
            if (!res.ok) return;
            m_reflogEntries = entries;
            m_reflogTable->setRowCount(entries.size());
            for (int r = 0; r < entries.size(); ++r) {
              const auto& e = entries[r];
              auto* selItem = new QTableWidgetItem(e.selector);
              selItem->setData(Qt::UserRole, e.selector);
              m_reflogTable->setItem(r, 0, selItem);
              m_reflogTable->setItem(r, 1, new QTableWidgetItem(e.shortHash));
              m_reflogTable->setItem(r, 2, new QTableWidgetItem(e.action));
              m_reflogTable->setItem(r, 3, new QTableWidgetItem(e.subject));
              m_reflogTable->setItem(r, 4, new QTableWidgetItem(e.dateIso));
            }
            m_reflogTable->resizeColumnsToContents();
          });

  connect(m_powerOps, &core::git::GitPowerOpsService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitOpResult& res) {
            if (!isMutatingHistoryOp(op)) return;
            const QString msg = res.ok ? tr("%1 succeeded.").arg(op)
                                       : tr("%1 failed: %2").arg(op, res.errorMessage);
            m_statusLabel->setText(msg);
            emit statusMessage(msg);
            if (res.ok) scheduleRefresh();
          });

  updateBisectUi(core::git::GitBisectState{});
  reloadStyle();
}

GitHistoryBisectTab::~GitHistoryBisectTab() {
  ++m_generation;
  m_logProc = nullptr;
  m_auxProc = nullptr;
  core::git::stopAndReapChildGitProcesses(this);
}

void GitHistoryBisectTab::setRepositoryRoot(const QString& repoRoot, bool loadNow) {
  ++m_generation;
  cancelProcess(m_logProc);
  cancelProcess(m_auxProc);
  m_powerOps->cancelAll();
  m_notesService->cancelAll();
  m_refreshScheduled = false;
  m_bisectInFlight = false;
  m_reflogInFlight = false;
  m_notesInFlight = false;
  m_repoRoot = repoRoot.trimmed();
  m_commits.clear();
  m_reflogEntries.clear();
  m_notedCommits.clear();
  m_historyTable->setRowCount(0);
  m_reflogTable->setRowCount(0);
  if (m_graphView) m_graphView->setRepositoryRoot(m_repoRoot, false);
  m_statusLabel->clear();
  updateBisectUi(core::git::GitBisectState{});
  if (loadNow && !m_repoRoot.isEmpty()) scheduleRefresh();
}

void GitHistoryBisectTab::scheduleRefresh() {
  if (m_repoRoot.isEmpty() || m_refreshScheduled) return;
  m_refreshScheduled = true;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen]() {
    m_refreshScheduled = false;
    if (gen != m_generation || m_repoRoot.isEmpty()) return;
    refresh();
  });
}

void GitHistoryBisectTab::refresh() {
  if (m_repoRoot.isEmpty()) return;
  if (m_graphView) m_graphView->refresh();
  refreshHistoryLog();
  refreshNotesIndex();
  refreshBisect();
  refreshReflog();
}

void GitHistoryBisectTab::focusBisectSection() {
  if (m_bisectBar) m_bisectBar->setFocus();
  if (!m_repoRoot.isEmpty()) refreshBisect();
}

void GitHistoryBisectTab::focusReflogSection() {
  if (m_subTabs) m_subTabs->setCurrentIndex(1);
  if (m_reflogTable) m_reflogTable->setFocus();
  if (!m_repoRoot.isEmpty()) refreshReflog();
}

void GitHistoryBisectTab::refreshHistoryLog() {
  cancelProcess(m_logProc);
  if (m_repoRoot.isEmpty()) return;
  auto* proc = new QProcess(this);
  m_logProc = proc;
  const uint64_t gen = m_generation;
  proc->setWorkingDirectory(m_repoRoot);
  const QString fmt = QStringLiteral("--format=%H%x1f%h%x1f%G?%x1f%GS%x1f%an%x1f%ad%x1f%s%x1e");
  const QStringList args = {QStringLiteral("log"), QStringLiteral("-n"), QStringLiteral("100"),
                            QStringLiteral("--date=short"), fmt};
  connect(proc, &QProcess::finished, this,
          [this, proc, gen](int exitCode, QProcess::ExitStatus status) {
            QByteArray rawOut = proc->readAllStandardOutput();
            if (rawOut.size() > kMaxGitLogBytes) rawOut.truncate(kMaxGitLogBytes);
            const QString out = QString::fromUtf8(rawOut);
            proc->deleteLater();
            if (m_logProc == proc) m_logProc = nullptr;
            if (gen != m_generation) return;
            if (status != QProcess::NormalExit || exitCode != 0) return;
            m_commits = parseHistoryLogOutput(out);
            rebuildHistoryTable();
          });
  connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
    if (m_logProc == proc) m_logProc = nullptr;
    proc->deleteLater();
  });
  proc->start(QStringLiteral("git"), args);
}

void GitHistoryBisectTab::refreshNotesIndex() {
  if (m_repoRoot.isEmpty() || m_notesInFlight) return;
  m_notesInFlight = true;
  m_notesService->listNotes(m_repoRoot);
}

void GitHistoryBisectTab::refreshBisect() {
  if (m_repoRoot.isEmpty() || m_bisectInFlight) return;
  m_bisectInFlight = true;
  m_powerOps->bisectStatus(m_repoRoot);
}

void GitHistoryBisectTab::refreshReflog() {
  if (m_repoRoot.isEmpty() || m_reflogInFlight) return;
  m_reflogInFlight = true;
  m_powerOps->reflogList(m_repoRoot, 100);
}

void GitHistoryBisectTab::rebuildHistoryTable() {
  const auto pal = core::ThemeManager::activePalette();
  m_historyTable->setRowCount(m_commits.size());
  for (int r = 0; r < m_commits.size(); ++r) {
    const auto& c = m_commits[r];
    auto* hashItem = new QTableWidgetItem(c.shortHash);
    hashItem->setData(Qt::UserRole, c.hash);
    hashItem->setToolTip(c.hash);
    m_historyTable->setItem(r, 0, hashItem);

    const QString sigLabel = signatureBadgeLabel(c.sigStatus, c.signer);
    auto* sigItem = new QTableWidgetItem(sigLabel.isEmpty() ? tr("None") : sigLabel);
    sigItem->setForeground(signatureBadgeColor(c.sigStatus, pal));
    sigItem->setToolTip(sigLabel.isEmpty() ? tr("Unsigned commit") : sigLabel);
    m_historyTable->setItem(r, 1, sigItem);

    const bool hasNote = m_notedCommits.contains(c.hash);
    auto* noteItem = new QTableWidgetItem(hasNote ? tr("Note") : QString());
    if (hasNote) {
      noteItem->setIcon(core::ThemeManager::iconForRole(u"info", QColor(pal.accentHex)));
      noteItem->setForeground(QColor(pal.accentHex));
      noteItem->setToolTip(tr("This commit has a Git note attached"));
    }
    m_historyTable->setItem(r, 2, noteItem);

    m_historyTable->setItem(r, 3, new QTableWidgetItem(c.author));
    m_historyTable->setItem(r, 4, new QTableWidgetItem(c.dateIso));
    m_historyTable->setItem(r, 5, new QTableWidgetItem(c.subject));
  }
  m_historyTable->resizeColumnToContents(0);
  m_historyTable->resizeColumnToContents(1);
  m_historyTable->resizeColumnToContents(2);
  m_historyTable->resizeColumnToContents(4);
}

void GitHistoryBisectTab::updateBisectUi(const core::git::GitBisectState& state) {
  m_bisectState = state;
  const bool active = state.active;
  if (active) {
    QString text = tr("Bisect active");
    if (state.stepsRemaining >= 0) {
      text += tr(" (~%1 steps left)").arg(state.stepsRemaining);
    } else if (state.remainingCommits >= 0) {
      text += tr(" (%1 commits left)").arg(state.remainingCommits);
    }
    if (!state.currentHead.isEmpty()) {
      text += tr(" at %1").arg(state.currentHead.left(10));
    }
    m_bisectStatusLabel->setText(text);
  } else {
    m_bisectStatusLabel->setText(tr("Bisect inactive"));
  }
  const bool hasRepo = !m_repoRoot.isEmpty();
  m_bisectStartBtn->setEnabled(hasRepo && !active);
  m_bisectGoodBtn->setEnabled(hasRepo && active);
  m_bisectBadBtn->setEnabled(hasRepo && active);
  m_bisectSkipBtn->setEnabled(hasRepo && active);
  m_bisectResetBtn->setEnabled(hasRepo && active);
}

QString GitHistoryBisectTab::selectedHistoryHash() const {
  const int row = m_historyTable ? m_historyTable->currentRow() : -1;
  if (row < 0) return {};
  if (auto* item = m_historyTable->item(row, 0)) {
    return item->data(Qt::UserRole).toString();
  }
  return {};
}

QString GitHistoryBisectTab::selectedReflogSelector() const {
  const int row = m_reflogTable ? m_reflogTable->currentRow() : -1;
  if (row < 0) return {};
  if (auto* item = m_reflogTable->item(row, 0)) {
    return item->data(Qt::UserRole).toString();
  }
  return {};
}

void GitHistoryBisectTab::showHistoryContextMenu(const QPoint& pos) {
  if (m_repoRoot.isEmpty()) return;
  const QString hash = selectedHistoryHash();
  if (hash.isEmpty()) return;

  QMenu menu(this);
  menu.addAction(tr("Add/Edit Note"), this, [this, hash]() { emit openCommitNoteRequested(hash); });
  menu.addSeparator();
  menu.addAction(tr("Cherry-pick"), this, [this, hash]() { m_powerOps->cherryPick(m_repoRoot, hash); });
  menu.addAction(tr("Revert"), this, [this, hash]() { m_powerOps->revertCommit(m_repoRoot, hash); });
  menu.addAction(tr("Create Fixup"), this, [this, hash]() { m_powerOps->commitFixup(m_repoRoot, hash); });
  menu.addAction(tr("Create Branch..."), this, [this, hash]() { promptCreateBranchFromCommit(hash); });
  menu.addSeparator();
  menu.addAction(tr("Start Bisect Here"), this, [this, hash]() { m_powerOps->bisectStart(m_repoRoot, hash); });
  menu.exec(m_historyTable->viewport()->mapToGlobal(pos));
}

void GitHistoryBisectTab::showReflogContextMenu(const QPoint& pos) {
  if (m_repoRoot.isEmpty()) return;
  const QString sel = selectedReflogSelector();
  if (sel.isEmpty()) return;

  QMenu menu(this);
  menu.addAction(tr("Create Branch from Reflog..."), this, [this, sel]() { promptCreateBranchFromReflog(sel); });
  menu.addAction(tr("Checkout Detached"), this, [this, sel]() { m_powerOps->reflogCheckoutDetached(m_repoRoot, sel); });
  menu.exec(m_reflogTable->viewport()->mapToGlobal(pos));
}

void GitHistoryBisectTab::promptCreateBranchFromCommit(const QString& commitHash) {
  bool ok = false;
  const QString branch = QInputDialog::getText(
      this, tr("Create Branch"), tr("Branch name at %1:").arg(commitHash.left(10)),
      QLineEdit::Normal, QString(), &ok).trimmed();
  if (!ok || branch.isEmpty()) return;
  if (!core::git::GitPowerOpsService::isSafeBranchName(branch)) {
    m_statusLabel->setText(tr("Invalid branch name."));
    return;
  }
  runGitAsync({QStringLiteral("branch"), branch, commitHash}, tr("Create branch %1").arg(branch));
}

void GitHistoryBisectTab::promptCreateBranchFromReflog(const QString& selector) {
  bool ok = false;
  const QString branch = QInputDialog::getText(
      this, tr("Recover Branch from Reflog"), tr("New branch name for %1:").arg(selector),
      QLineEdit::Normal, QString(), &ok).trimmed();
  if (!ok || branch.isEmpty()) return;
  m_powerOps->reflogCreateBranch(m_repoRoot, branch, selector);
}

void GitHistoryBisectTab::runGitAsync(const QStringList& args, const QString& label) {
  cancelProcess(m_auxProc);
  auto* proc = new QProcess(this);
  m_auxProc = proc;
  const uint64_t gen = m_generation;
  proc->setWorkingDirectory(m_repoRoot);
  connect(proc, &QProcess::finished, this,
          [this, proc, gen, label](int exitCode, QProcess::ExitStatus status) {
            const QString err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
            proc->deleteLater();
            if (m_auxProc == proc) m_auxProc = nullptr;
            if (gen != m_generation) return;
            const bool ok = (status == QProcess::NormalExit && exitCode == 0);
            const QString msg = ok ? tr("%1 succeeded.").arg(label)
                                   : tr("%1 failed: %2").arg(label, err);
            m_statusLabel->setText(msg);
            emit statusMessage(msg);
            if (ok) refresh();
          });
  connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
    if (m_auxProc == proc) m_auxProc = nullptr;
    proc->deleteLater();
  });
  proc->start(QStringLiteral("git"), args);
}

void GitHistoryBisectTab::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const int rowH = (std::max)(22, QFontMetrics(uiF).height() + 6);
  if (m_historyTable) m_historyTable->verticalHeader()->setDefaultSectionSize(rowH);
  if (m_reflogTable) m_reflogTable->verticalHeader()->setDefaultSectionSize(rowH);
  if (m_graphView) m_graphView->reloadStyle();

  setStyleSheet(QStringLiteral(
      "QFrame#gitBisectBar { background-color: %1; border: 1px solid %2; border-radius: 4px; }"
      "QLabel#gitBisectStatusLabel { color: %3; font-weight: 600; }"
      "QLabel#gitHistorySectionLabel, QLabel#gitReflogSectionLabel { color: %3; font-weight: 600; }"
      "QLabel#gitHistoryStatusLabel { color: %4; }")
                    .arg(pal.surfaceHex, pal.borderHex, pal.textHex, pal.mutedTextHex));
  if (!m_commits.isEmpty()) rebuildHistoryTable();
}

}  // namespace gridlock::ui
