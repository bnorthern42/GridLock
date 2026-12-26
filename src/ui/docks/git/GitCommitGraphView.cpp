/**
 * @file GitCommitGraphView.cpp
 * @brief Implementation of GitCommitGraphView with bounded pagination, context actions,
 *        and live split commit inspection.
 */

#include "GitCommitGraphView.hpp"
#include "DetachablePaneHost.hpp"
#include "core/git/GitCommandSafety.hpp"
#include "core/git/GitProcessTeardown.hpp"
#include "GitCommitGraphDelegate.hpp"
#include "GitCommitInspectorWidget.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QSplitter>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

constexpr qsizetype kMaxGraphLogBytes = 4 * 1024 * 1024;

void cancelLogProc(QPointer<QProcess>& proc) {
  core::git::cancelGitProcessAsync(proc.data());
  proc = nullptr;
}

bool isMutatingGraphAction(const QString& op) {
  return op == QLatin1String("switch") || op == QLatin1String("branch-create") ||
         op == QLatin1String("tag-create");
}

}  // namespace

GitCommitGraphView::GitCommitGraphView(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("GitCommitGraphView"));
  m_workflow = new core::git::GitWorkflowService(this);
  m_model = new core::git::GitCommitGraphModel(this);
  m_delegate = new GitCommitGraphDelegate(m_model, this);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(4, 2, 4, 2);
  root->setSpacing(3);

  m_headerBar = new QWidget(this);
  m_headerBar->setObjectName(QStringLiteral("gitCommitGraphHeaderBar"));
  m_headerBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_headerBar->setFocusPolicy(Qt::ClickFocus);
  m_headerBar->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_headerBar, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    if (m_headerBar) emit moveMenuRequested(m_headerBar->mapToGlobal(pos));
  });
  auto* bar = new QHBoxLayout(m_headerBar);
  bar->setContentsMargins(0, 0, 0, 0);
  bar->setSpacing(4);

  m_popOutBtn = DetachablePaneHost::createPopOutToolButton(
      m_headerBar, QStringLiteral("gitGraphPopOutBtn"), tr("Commit Graph"));

  m_filterEdit = new QLineEdit(m_headerBar);
  m_filterEdit->setObjectName(QStringLiteral("gitCommitGraphFilterEdit"));
  m_filterEdit->setPlaceholderText(tr("Filter commits by SHA, branch, tag, subject, or author..."));
  m_filterEdit->setClearButtonEnabled(true);
  m_filterEdit->setAccessibleName(tr("Filter commit graph rows"));
  connect(m_filterEdit, &QLineEdit::textChanged, this, &GitCommitGraphView::applyFilter);

  m_bisectActiveChip = new QPushButton(tr("Bisect active"), m_headerBar);
  m_bisectActiveChip->setObjectName(QStringLiteral("gitGraphBisectActiveChip"));
  m_bisectActiveChip->setAccessibleName(tr("Active git bisect indicator; click to open Bisect tab"));
  m_bisectActiveChip->setVisible(false);
  connect(m_bisectActiveChip, &QPushButton::clicked, this, &GitCommitGraphView::openBisectRequested);

  m_refreshBtn = new QPushButton(tr("Refresh"), m_headerBar);
  m_refreshBtn->setObjectName(QStringLiteral("gitCommitGraphRefreshBtn"));
  m_refreshBtn->setAccessibleName(tr("Refresh commit graph"));
  m_refreshBtn->setEnabled(false);
  m_refreshBtn->setToolTip(tr("Open a Git repository to refresh the commit graph."));
  connect(m_refreshBtn, &QPushButton::clicked, this, &GitCommitGraphView::refresh);

  m_loadMoreBtn = new QPushButton(tr("Load More (%1)").arg(kPageSize), m_headerBar);
  m_loadMoreBtn->setObjectName(QStringLiteral("gitCommitGraphLoadMoreBtn"));
  m_loadMoreBtn->setAccessibleName(tr("Load next batch of commits into the graph"));
  m_loadMoreBtn->setEnabled(false);
  connect(m_loadMoreBtn, &QPushButton::clicked, this, &GitCommitGraphView::loadMore);

  m_countLabel = new QLabel(tr("0 commits"), m_headerBar);
  m_countLabel->setObjectName(QStringLiteral("gitCommitGraphCountLabel"));

  bar->addWidget(m_popOutBtn);
  bar->addWidget(m_filterEdit, 1);
  bar->addWidget(m_bisectActiveChip);
  bar->addWidget(m_countLabel);
  bar->addWidget(m_loadMoreBtn);
  bar->addWidget(m_refreshBtn);
  root->addWidget(m_headerBar);

  m_splitter = new QSplitter(Qt::Horizontal, this);
  m_splitter->setObjectName(QStringLiteral("gitCommitGraphSplitter"));
  m_splitter->setChildrenCollapsible(false);

  m_tableView = new EmptyStateItemView<QTableView>(
      []() { return QObject::tr("No commits loaded. Open a Git repository to view the commit graph."); },
      m_splitter);
  m_tableView->setObjectName(QStringLiteral("gitCommitGraphTableView"));
  m_tableView->setModel(m_model);
  m_tableView->setItemDelegate(m_delegate);
  m_tableView->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_tableView->setSelectionMode(QAbstractItemView::SingleSelection);
  m_tableView->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_tableView->setShowGrid(false);
  m_tableView->setWordWrap(false);
  m_tableView->setContextMenuPolicy(Qt::CustomContextMenu);
  m_tableView->verticalHeader()->setVisible(false);
  m_tableView->horizontalHeader()->setStretchLastSection(false);
  m_tableView->horizontalHeader()->setSectionResizeMode(
      core::git::GitCommitGraphModel::ColMessage, QHeaderView::Stretch);
  m_tableView->setAccessibleName(tr("Multi-lane Git commit graph table"));

  connect(m_tableView->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
          [this](const QModelIndex&, const QModelIndex&) { onSelectionChanged(); });
  connect(m_tableView, &QTableView::customContextMenuRequested, this,
          &GitCommitGraphView::showContextMenu);
  connect(m_tableView, &QTableView::activated, this, [this](const QModelIndex&) {
    if (const auto* c = selectedCommit()) {
      m_inspector->inspectCommit(m_repoRoot, c->sha, c->shortSha, c->subject);
    }
  });

  m_inspector = new GitCommitInspectorWidget(m_splitter);
  connect(m_inspector, &GitCommitInspectorWidget::openFileRequested, this,
          &GitCommitGraphView::openFileRequested);

  m_splitter->addWidget(m_tableView);
  m_splitter->addWidget(m_inspector);
  m_splitter->setStretchFactor(0, 48);
  m_splitter->setStretchFactor(1, 52);
  root->addWidget(m_splitter, 1);

  m_inspectorHost = new DetachablePaneHost(
      QStringLiteral("git.inspector"), tr("Commit Diff Inspector"), m_inspector, this);
  m_inspectorHost->attachToSplitterSlot(m_splitter, 1, 52);
  m_inspectorHost->attachToggleButton(m_inspector->popOutButton());
  connect(m_inspector, &GitCommitInspectorWidget::moveMenuRequested, this,
          [this](const QPoint& globalPos) {
            if (m_inspectorHost) m_inspectorHost->showContextMenu(globalPos, m_inspector);
          });

  connect(m_workflow, &core::git::GitWorkflowService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitWorkflowOpResult& res) {
            if (!isMutatingGraphAction(op)) return;
            const QString msg = res.ok ? tr("Git %1 completed.").arg(op)
                                       : tr("Git %1 failed: %2").arg(op, res.errorMessage);
            emit statusMessage(msg);
            if (res.ok) refresh();
          });

  reloadStyle();
}

GitCommitGraphView::~GitCommitGraphView() {
  ++m_generation;
  m_logProc = nullptr;
  core::git::stopAndReapChildGitProcesses(this);
}

void GitCommitGraphView::setRepositoryRoot(const QString& repoRoot, bool loadNow) {
  ++m_generation;
  cancelLogProc(m_logProc);
  m_workflow->cancelAll();
  m_refreshScheduled = false;
  m_loadedCount = 0;
  m_allCommits.clear();
  m_allHasMore = false;
  m_repoRoot = repoRoot.trimmed();
  m_model->clear();
  m_inspector->clear();
  m_countLabel->setText(tr("0 commits"));
  m_loadMoreBtn->setEnabled(false);
  if (m_refreshBtn) {
    const bool hasRepo = !m_repoRoot.isEmpty();
    m_refreshBtn->setEnabled(hasRepo);
    m_refreshBtn->setToolTip(hasRepo ? tr("Refresh commit graph")
                                     : tr("Open a Git repository to refresh the commit graph."));
  }
  if (loadNow && !m_repoRoot.isEmpty()) scheduleRefresh();
}

void GitCommitGraphView::scheduleRefresh() {
  if (m_repoRoot.isEmpty() || m_refreshScheduled) return;
  m_refreshScheduled = true;
  const uint64_t gen = m_generation;
  QTimer::singleShot(0, this, [this, gen]() {
    m_refreshScheduled = false;
    if (gen != m_generation || m_repoRoot.isEmpty()) return;
    refresh();
  });
}

void GitCommitGraphView::refresh() {
  if (m_repoRoot.isEmpty()) return;
  m_loadedCount = 0;
  m_allCommits.clear();
  m_allHasMore = false;
  fetchLogPage(0, false);
}

void GitCommitGraphView::loadMore() {
  if (m_repoRoot.isEmpty() || !m_allHasMore) return;
  fetchLogPage(m_loadedCount, true);
}

void GitCommitGraphView::setBisectActive(bool active, const QString& summary) {
  if (!m_bisectActiveChip) return;
  m_bisectActiveChip->setVisible(active);
  if (active) {
    m_bisectActiveChip->setToolTip(
        summary.isEmpty() ? tr("Git bisect is active. Click to open Bisect tab.") : summary);
  }
}

void GitCommitGraphView::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (!m_splitter) return;
  const Qt::Orientation desired =
      (width() > 0 && width() < 720 && height() > 420) ? Qt::Vertical : Qt::Horizontal;
  if (m_splitter->orientation() != desired) {
    m_splitter->setOrientation(desired);
  }
}

void GitCommitGraphView::fetchLogPage(int skipCount, bool append) {
  cancelLogProc(m_logProc);
  if (m_repoRoot.isEmpty()) return;

  const uint64_t gen = m_generation;
  auto* proc = new QProcess(this);
  m_logProc = proc;
  proc->setWorkingDirectory(m_repoRoot);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  core::git::applySafeGitEnvironment(env, true);
  proc->setProcessEnvironment(env);
  core::git::attachGitProcessTimeout(proc, 15000, [this, proc]() {
    if (m_logProc == proc) m_logProc = nullptr;
  });

  // Request kPageSize + 1 so we know deterministically whether more commits exist.
  const QStringList args = core::git::buildHardenedGitArgs(
      {
          QStringLiteral("log"),
          QStringLiteral("--topo-order"),
          QStringLiteral("--all"),
          QStringLiteral("--parents"),
          QStringLiteral("--decorate=full"),
          QStringLiteral("-n"),
          QString::number(kPageSize + 1),
          QStringLiteral("--skip=%1").arg(skipCount),
          QStringLiteral("--format=%H%x1f%h%x1f%P%x1f%D%x1f%an%x1f%ai%x1f%s%x1e"),
      },
      false);

  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, gen, append](int exitCode, QProcess::ExitStatus status) {
            QByteArray raw = proc->readAllStandardOutput();
            if (raw.size() > kMaxGraphLogBytes) raw.truncate(kMaxGraphLogBytes);
            proc->deleteLater();
            if (m_logProc == proc) m_logProc = nullptr;
            if (gen != m_generation || status != QProcess::NormalExit || exitCode != 0) return;

            auto parsed = core::git::GitCommitGraphLayout::parseLogOutput(QString::fromUtf8(raw));
            const bool hasMore = parsed.size() > kPageSize;
            if (hasMore) parsed.resize(kPageSize);

            if (!append) {
              m_allCommits = std::move(parsed);
            } else {
              m_allCommits.append(parsed);
            }
            m_loadedCount = static_cast<int>(m_allCommits.size());
            m_allHasMore = hasMore;
            m_loadMoreBtn->setEnabled(hasMore);
            applyFilter();
          });

  connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError err) {
    if (err == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
      if (m_logProc == proc) m_logProc = nullptr;
      proc->deleteLater();
    }
  });

  proc->start(QStringLiteral("git"), args);
  proc->closeWriteChannel();
}

void GitCommitGraphView::applyFilter() {
  const QString needle = m_filterEdit ? m_filterEdit->text().trimmed().toLower() : QString();
  if (needle.isEmpty()) {
    m_model->setCommits(m_allCommits, m_allHasMore);
  } else {
    QVector<core::git::GitCommitNode> filtered;
    for (const auto& c : m_allCommits) {
      bool hit = c.sha.toLower().contains(needle) || c.subject.toLower().contains(needle) ||
                 c.author.toLower().contains(needle);
      if (!hit) {
        for (const auto& d : c.decorations) {
          if (d.label.toLower().contains(needle)) {
            hit = true;
            break;
          }
        }
      }
      if (hit) filtered.push_back(c);
    }
    m_model->setCommits(std::move(filtered), m_allHasMore);
  }

  m_countLabel->setText(
      m_allHasMore ? tr("%1+ commits").arg(m_model->totalCommits())
                   : tr("%1 commit(s)").arg(m_model->totalCommits()));

  const QFontMetrics codeFm(core::ThemeManager::codeFont());
  m_tableView->setColumnWidth(core::git::GitCommitGraphModel::ColSha,
                              codeFm.horizontalAdvance(QStringLiteral("00000000")) + 18);
  m_tableView->setColumnWidth(core::git::GitCommitGraphModel::ColGraph,
                              GitCommitGraphDelegate::preferredGraphWidth(m_model->maxLanes()));
  m_tableView->setColumnWidth(core::git::GitCommitGraphModel::ColAuthor, 130);
  m_tableView->setColumnWidth(core::git::GitCommitGraphModel::ColDate,
                              codeFm.horizontalAdvance(QStringLiteral("2026-12-20 04:12")) + 18);

  if (m_model->rowCount() > 0) {
    m_tableView->selectRow(0);
    onSelectionChanged();
  } else {
    m_inspector->clear();
  }
}

const core::git::GitCommitNode* GitCommitGraphView::selectedCommit() const {
  if (!m_tableView || !m_tableView->selectionModel()) return nullptr;
  const QModelIndex idx = m_tableView->selectionModel()->currentIndex();
  if (!idx.isValid()) return nullptr;
  return m_model->commitAt(idx.row());
}

void GitCommitGraphView::onSelectionChanged() {
  const auto* c = selectedCommit();
  if (!c || m_repoRoot.isEmpty()) return;
  m_inspector->inspectCommit(m_repoRoot, c->sha, c->shortSha, c->subject);
}

void GitCommitGraphView::showContextMenu(const QPoint& pos) {
  const QModelIndex idx = m_tableView->indexAt(pos);
  if (!idx.isValid()) return;
  m_tableView->selectRow(idx.row());
  const auto* c = m_model->commitAt(idx.row());
  if (!c) return;

  const QString sha = c->sha;
  QMenu menu(this);
  menu.addAction(tr("Copy SHA (%1)").arg(c->shortSha), this, [sha]() {
    if (QClipboard* cb = QApplication::clipboard()) cb->setText(sha);
  });
  menu.addAction(tr("View Commit Notes"), this,
                 [this, sha]() { emit openCommitNoteRequested(sha); });
  menu.addSeparator();
  menu.addAction(tr("Checkout Detached..."), this, [this, sha]() { checkoutCommit(sha); });
  menu.addAction(tr("Create Branch Here..."), this, [this, sha]() { createBranchAtCommit(sha); });
  menu.addAction(tr("Create Tag Here..."), this, [this, sha]() { createTagAtCommit(sha); });
  menu.exec(m_tableView->viewport()->mapToGlobal(pos));
}

void GitCommitGraphView::checkoutCommit(const QString& sha) {
  if (m_repoRoot.isEmpty() || sha.isEmpty()) return;
  m_workflow->switchBranch(m_repoRoot, sha, false, true);
}

void GitCommitGraphView::createBranchAtCommit(const QString& sha) {
  if (m_repoRoot.isEmpty() || sha.isEmpty()) return;
  bool ok = false;
  const QString name = QInputDialog::getText(
      this, tr("Create Branch"), tr("New branch name at %1:").arg(sha.left(8)),
      QLineEdit::Normal, QString(), &ok).trimmed();
  if (!ok || name.isEmpty()) return;
  m_workflow->createBranch(m_repoRoot, name, sha);
}

void GitCommitGraphView::createTagAtCommit(const QString& sha) {
  if (m_repoRoot.isEmpty() || sha.isEmpty()) return;
  bool ok = false;
  const QString name = QInputDialog::getText(
      this, tr("Create Tag"), tr("New tag name at %1:").arg(sha.left(8)),
      QLineEdit::Normal, QString(), &ok).trimmed();
  if (!ok || name.isEmpty()) return;
  m_workflow->createTag(m_repoRoot, name, sha, false);
}

void GitCommitGraphView::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const int rowH = (std::max)(22, QFontMetrics(core::ThemeManager::uiFont()).height() + 6);
  if (m_tableView) {
    m_tableView->verticalHeader()->setDefaultSectionSize(rowH);
    m_tableView->viewport()->update();
  }
  if (m_inspector) m_inspector->reloadStyle();

  setStyleSheet(QStringLiteral(
      "QTableView#gitCommitGraphTableView { background-color: %1; color: %2; border: 1px solid %3; "
      "  selection-background-color: transparent; }"
      "QLabel#gitCommitGraphCountLabel { color: %4; }"
      "QPushButton#gitGraphBisectActiveChip { background-color: %5; color: %2; border: 1px solid %6; "
      "  border-radius: 9px; padding: 1px 8px; font-weight: 500; }")
                    .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.mutedTextHex,
                         pal.surfaceHex, pal.warningHex));
}

}  // namespace gridlock::ui
