/**
 * @file GitAdminMaintenancePanel.cpp
 * @brief Implementation of GitAdminMaintenancePanel controls for repo admin and large-repo maintenance.
 */

#include "GitAdminMaintenancePanel.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

QStringList splitSpaceOrComma(const QString& raw) {
  QString normalized = raw;
  normalized.replace(QLatin1Char(','), QLatin1Char(' '));
  return normalized.split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

}  // namespace

GitAdminMaintenancePanel::GitAdminMaintenancePanel(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("GitAdminMaintenancePanel"));
  m_admin = new core::git::GitAdminService(this);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(4);

  // Row 1a/1b: Clean, Object Stats, Fsck, GC, Repack, Prune (split into two compact rows)
  auto* row1a = new QHBoxLayout();
  row1a->setContentsMargins(0, 0, 0, 0);
  row1a->setSpacing(6);
  auto* row1b = new QHBoxLayout();
  row1b->setContentsMargins(0, 0, 0, 0);
  row1b->setSpacing(6);

  auto* cleanPrevBtn = new QPushButton(tr("Clean Preview"), this);
  cleanPrevBtn->setObjectName(QStringLiteral("gitAdminCleanPreviewBtn"));
  cleanPrevBtn->setAccessibleName(tr("Preview untracked files with git clean -nd"));
  connect(cleanPrevBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_pendingCleanConfirmReq = 0;
    m_admin->previewClean(m_repoRoot, true, false);
  });

  auto* cleanRunBtn = new QPushButton(tr("Clean..."), this);
  cleanRunBtn->setObjectName(QStringLiteral("gitAdminCleanRunBtn"));
  cleanRunBtn->setAccessibleName(tr("Preview and remove untracked files with confirmation"));
  connect(cleanRunBtn, &QPushButton::clicked, this, &GitAdminMaintenancePanel::onRunCleanWithPreview);

  auto* countBtn = new QPushButton(tr("Count Objects"), this);
  countBtn->setObjectName(QStringLiteral("gitAdminCountObjectsBtn"));
  countBtn->setAccessibleName(tr("Inspect repository object storage via git count-objects"));
  connect(countBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->countObjects(m_repoRoot);
  });

  auto* fsckBtn = new QPushButton(tr("Fsck"), this);
  fsckBtn->setObjectName(QStringLiteral("gitAdminFsckBtn"));
  fsckBtn->setAccessibleName(tr("Verify object database integrity with git fsck"));
  connect(fsckBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->runFsck(m_repoRoot, true, true);
  });

  auto* gcBtn = new QPushButton(tr("GC"), this);
  gcBtn->setObjectName(QStringLiteral("gitAdminGcBtn"));
  gcBtn->setAccessibleName(tr("Run git gc garbage collection"));
  connect(gcBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->runGc(m_repoRoot, false);
  });

  auto* repackBtn = new QPushButton(tr("Repack"), this);
  repackBtn->setObjectName(QStringLiteral("gitAdminRepackBtn"));
  repackBtn->setAccessibleName(tr("Repack unpacked objects with git repack -ad"));
  connect(repackBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->runRepack(m_repoRoot, true, true);
  });

  auto* prunePrevBtn = new QPushButton(tr("Prune Preview"), this);
  prunePrevBtn->setObjectName(QStringLiteral("gitAdminPrunePreviewBtn"));
  prunePrevBtn->setAccessibleName(tr("Preview unreachable objects with git prune -n"));
  connect(prunePrevBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->runPrune(m_repoRoot, true);
  });

  auto* pruneRunBtn = new QPushButton(tr("Prune..."), this);
  pruneRunBtn->setObjectName(QStringLiteral("gitAdminPruneRunBtn"));
  pruneRunBtn->setAccessibleName(tr("Prune unreachable objects after confirmation"));
  connect(pruneRunBtn, &QPushButton::clicked, this, &GitAdminMaintenancePanel::onRunPruneConfirmed);

  row1a->addWidget(cleanPrevBtn);
  row1a->addWidget(cleanRunBtn);
  row1a->addWidget(countBtn);
  row1a->addWidget(fsckBtn);
  row1a->addStretch(1);
  root->addLayout(row1a);

  row1b->addWidget(gcBtn);
  row1b->addWidget(repackBtn);
  row1b->addWidget(prunePrevBtn);
  row1b->addWidget(pruneRunBtn);
  row1b->addStretch(1);
  root->addLayout(row1b);

  // Row 2a/2b: Maintenance, Commit-Graph, Replace Refs, Sparse-Checkout, Filter-Branch Notice
  auto* row2a = new QHBoxLayout();
  row2a->setContentsMargins(0, 0, 0, 0);
  row2a->setSpacing(6);
  auto* row2b = new QHBoxLayout();
  row2b->setContentsMargins(0, 0, 0, 0);
  row2b->setSpacing(6);

  m_maintTaskCombo = new QComboBox(this);
  m_maintTaskCombo->setObjectName(QStringLiteral("gitAdminMaintTaskCombo"));
  m_maintTaskCombo->setAccessibleName(tr("Git maintenance task selector"));
  m_maintTaskCombo->addItem(tr("All tasks"), QString());
  m_maintTaskCombo->addItem(QStringLiteral("commit-graph"), QStringLiteral("commit-graph"));
  m_maintTaskCombo->addItem(QStringLiteral("gc"), QStringLiteral("gc"));
  m_maintTaskCombo->addItem(QStringLiteral("loose-objects"), QStringLiteral("loose-objects"));
  m_maintTaskCombo->addItem(QStringLiteral("incremental-repack"), QStringLiteral("incremental-repack"));
  m_maintTaskCombo->addItem(QStringLiteral("pack-refs"), QStringLiteral("pack-refs"));
  m_maintTaskCombo->addItem(QStringLiteral("prefetch"), QStringLiteral("prefetch"));

  auto* maintRunBtn = new QPushButton(tr("Maint Run"), this);
  maintRunBtn->setObjectName(QStringLiteral("gitAdminMaintRunBtn"));
  maintRunBtn->setAccessibleName(tr("Run git maintenance task"));
  connect(maintRunBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) {
      m_admin->maintenanceRun(m_repoRoot, m_maintTaskCombo->currentData().toString());
    }
  });

  auto* maintRegBtn = new QPushButton(tr("Register Maint"), this);
  maintRegBtn->setObjectName(QStringLiteral("gitAdminMaintRegisterBtn"));
  maintRegBtn->setAccessibleName(tr("Register repository for background git maintenance"));
  connect(maintRegBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->maintenanceRegister(m_repoRoot);
  });

  auto* cgWriteBtn = new QPushButton(tr("Graph Write"), this);
  cgWriteBtn->setObjectName(QStringLiteral("gitAdminCommitGraphWriteBtn"));
  cgWriteBtn->setAccessibleName(tr("Write git commit-graph"));
  connect(cgWriteBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->commitGraphWrite(m_repoRoot, true);
  });

  auto* cgVerifyBtn = new QPushButton(tr("Graph Verify"), this);
  cgVerifyBtn->setObjectName(QStringLiteral("gitAdminCommitGraphVerifyBtn"));
  cgVerifyBtn->setAccessibleName(tr("Verify git commit-graph"));
  connect(cgVerifyBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->commitGraphVerify(m_repoRoot);
  });

  auto* replaceBtn = new QPushButton(tr("Replace Refs"), this);
  replaceBtn->setObjectName(QStringLiteral("gitAdminReplaceMenuBtn"));
  replaceBtn->setAccessibleName(tr("Manage git replace references"));
  auto* replaceMenu = new QMenu(replaceBtn);
  replaceMenu->addAction(tr("List Replace Refs"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->listReplaceRefs(m_repoRoot);
  });
  replaceMenu->addAction(tr("Create Replace Ref..."), this,
                         &GitAdminMaintenancePanel::onCreateReplacePrompt);
  replaceMenu->addAction(tr("Delete Replace Ref..."), this,
                         &GitAdminMaintenancePanel::onDeleteReplacePrompt);
  replaceBtn->setMenu(replaceMenu);

  auto* sparseBtn = new QPushButton(tr("Sparse Checkout"), this);
  sparseBtn->setObjectName(QStringLiteral("gitAdminSparseMenuBtn"));
  sparseBtn->setAccessibleName(tr("Manage git sparse-checkout"));
  auto* sparseMenu = new QMenu(sparseBtn);
  sparseMenu->addAction(tr("List Sparse Patterns"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->sparseCheckoutList(m_repoRoot);
  });
  sparseMenu->addAction(tr("Init (Cone Mode)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->sparseCheckoutInit(m_repoRoot, true);
  });
  sparseMenu->addAction(tr("Set Paths..."), this, &GitAdminMaintenancePanel::onSparseSetPrompt);
  sparseMenu->addAction(tr("Add Paths..."), this, &GitAdminMaintenancePanel::onSparseAddPrompt);
  sparseMenu->addAction(tr("Disable Sparse Checkout"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->sparseCheckoutDisable(m_repoRoot);
  });
  sparseBtn->setMenu(sparseMenu);

  auto* filterNoticeBtn = new QPushButton(tr("Filter-Branch Notice"), this);
  filterNoticeBtn->setObjectName(QStringLiteral("gitAdminFilterBranchNoticeBtn"));
  filterNoticeBtn->setAccessibleName(tr("Show read-only deprecation notice for git filter-branch"));
  connect(filterNoticeBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->filterBranchAdvisory(m_repoRoot);
  });

  row2a->addWidget(m_maintTaskCombo);
  row2a->addWidget(maintRunBtn);
  row2a->addWidget(maintRegBtn);
  row2a->addWidget(cgWriteBtn);
  row2a->addWidget(cgVerifyBtn);
  row2a->addStretch(1);
  root->addLayout(row2a);

  row2b->addWidget(replaceBtn);
  row2b->addWidget(sparseBtn);
  row2b->addWidget(filterNoticeBtn);
  row2b->addStretch(1);
  root->addLayout(row2b);

  connect(m_admin, &core::git::GitAdminService::cleanPreviewReady, this,
          [this](quint64 reqId, const QStringList& paths,
                 const core::git::GitAdminOpResult& res) {
            if (!res.ok) {
              emit outputProduced(res.errorMessage);
              emit statusMessage(tr("Clean preview failed: %1").arg(res.errorMessage));
              return;
            }
            if (paths.isEmpty()) {
              emit outputProduced(tr("Clean preview: working tree has no untracked files to remove."));
              emit statusMessage(tr("Nothing to clean."));
              if (reqId == m_pendingCleanConfirmReq) m_pendingCleanConfirmReq = 0;
              return;
            }
            const QString listing = paths.join(QLatin1Char('\n'));
            emit outputProduced(tr("Clean preview (%1 path(s)):\n%2").arg(paths.size()).arg(listing));
            if (reqId == m_pendingCleanConfirmReq) {
              m_pendingCleanConfirmReq = 0;
              const QString shown = paths.size() <= 20
                                        ? listing
                                        : (paths.mid(0, 20).join(QLatin1Char('\n')) +
                                           tr("\n... and %1 more").arg(paths.size() - 20));
              const auto ans = QMessageBox::warning(
                  this, tr("Confirm Git Clean"),
                  tr("Permanently remove %1 untracked path(s)?\n\n%2").arg(paths.size()).arg(shown),
                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
              if (ans == QMessageBox::Yes && !m_repoRoot.isEmpty()) {
                m_admin->runClean(m_repoRoot, true, false);
              }
            } else {
              emit statusMessage(tr("Clean preview found %1 path(s).").arg(paths.size()));
            }
          });

  connect(m_admin, &core::git::GitAdminService::objectStatsReady, this,
          [this](quint64, const QMap<QString, QString>& stats,
                 const core::git::GitAdminOpResult& res) {
            if (!res.ok) {
              emit outputProduced(res.errorMessage);
              emit statusMessage(tr("count-objects failed: %1").arg(res.errorMessage));
              return;
            }
            emit outputProduced(res.stdoutText.trimmed());
            emit statusMessage(tr("Objects: %1 loose, %2 packs.")
                                   .arg(stats.value(QStringLiteral("count"), QStringLiteral("0")),
                                        stats.value(QStringLiteral("packs"), QStringLiteral("0"))));
          });

  connect(m_admin, &core::git::GitAdminService::replaceRefsListed, this,
          [this](quint64, const QStringList& refs, const core::git::GitAdminOpResult& res) {
            if (!res.ok) {
              emit outputProduced(res.errorMessage);
              emit statusMessage(tr("replace -l failed: %1").arg(res.errorMessage));
              return;
            }
            emit outputProduced(refs.isEmpty() ? tr("No git replace references configured.")
                                               : refs.join(QLatin1Char('\n')));
            emit statusMessage(tr("%1 replace reference(s).").arg(refs.size()));
          });

  connect(m_admin, &core::git::GitAdminService::sparseCheckoutListed, this,
          [this](quint64, const QStringList& patterns, const core::git::GitAdminOpResult& res) {
            if (!res.ok) {
              emit outputProduced(res.errorMessage);
              emit statusMessage(tr("sparse-checkout list failed: %1").arg(res.errorMessage));
              return;
            }
            emit outputProduced(patterns.isEmpty() ? tr("Sparse-checkout is not active.")
                                                   : patterns.join(QLatin1Char('\n')));
            emit statusMessage(tr("%1 sparse-checkout pattern(s).").arg(patterns.size()));
          });

  connect(m_admin, &core::git::GitAdminService::filterBranchAdvisoryReady, this,
          [this](quint64, bool installed, const QString& advisory,
                 const core::git::GitAdminOpResult&) {
            emit outputProduced(advisory);
            emit statusMessage(installed ? tr("git filter-repo detected (recommended over filter-branch).")
                                         : tr("git filter-branch is deprecated; install git-filter-repo."));
          });

  connect(m_admin, &core::git::GitAdminService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitAdminOpResult& res) {
            if (op == QLatin1String("clean-preview") || op == QLatin1String("count-objects") ||
                op == QLatin1String("replace-list") || op == QLatin1String("sparse-checkout-list") ||
                op == QLatin1String("filter-branch-advisory")) {
              return;
            }
            const QString msg = res.ok ? tr("Admin: %1 completed.").arg(op)
                                       : tr("Admin: %1 failed: %2").arg(op, res.errorMessage);
            emit statusMessage(msg);
            const QString body =
                res.ok ? (!res.stdoutText.trimmed().isEmpty()
                              ? res.stdoutText.trimmed()
                              : (!res.stderrText.isEmpty() ? res.stderrText : msg))
                       : res.errorMessage;
            emit outputProduced(body);
          });
}

void GitAdminMaintenancePanel::setRepositoryRoot(const QString& repoRoot) {
  m_admin->cancelAll();
  m_pendingCleanConfirmReq = 0;
  m_repoRoot = repoRoot.trimmed();
}

void GitAdminMaintenancePanel::onRunCleanWithPreview() {
  if (m_repoRoot.isEmpty()) return;
  m_pendingCleanConfirmReq = m_admin->previewClean(m_repoRoot, true, false);
}

void GitAdminMaintenancePanel::onRunPruneConfirmed() {
  if (m_repoRoot.isEmpty()) return;
  const auto ans = QMessageBox::warning(
      this, tr("Confirm Git Prune"),
      tr("Permanently remove unreachable loose objects from the object database using 'git prune'?"),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (ans != QMessageBox::Yes) return;
  m_admin->runPrune(m_repoRoot, false);
}

void GitAdminMaintenancePanel::onCreateReplacePrompt() {
  if (m_repoRoot.isEmpty()) return;
  bool ok = false;
  const QString obj = QInputDialog::getText(
      this, tr("Create Replace Ref"), tr("Original object hash/ref:"), QLineEdit::Normal,
      QString(), &ok).trimmed();
  if (!ok || obj.isEmpty()) return;
  const QString rep = QInputDialog::getText(
      this, tr("Create Replace Ref"), tr("Replacement object hash/ref:"), QLineEdit::Normal,
      QString(), &ok).trimmed();
  if (!ok || rep.isEmpty()) return;
  m_admin->createReplace(m_repoRoot, obj, rep, false);
}

void GitAdminMaintenancePanel::onDeleteReplacePrompt() {
  if (m_repoRoot.isEmpty()) return;
  bool ok = false;
  const QString obj = QInputDialog::getText(
      this, tr("Delete Replace Ref"), tr("Replace object hash/ref to remove:"), QLineEdit::Normal,
      QString(), &ok).trimmed();
  if (!ok || obj.isEmpty()) return;
  const auto ans = QMessageBox::warning(
      this, tr("Confirm Delete Replace Ref"),
      tr("Delete git replace reference for '%1'?").arg(obj),
      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
  if (ans != QMessageBox::Yes) return;
  m_admin->deleteReplace(m_repoRoot, obj);
}

void GitAdminMaintenancePanel::onSparseSetPrompt() {
  if (m_repoRoot.isEmpty()) return;
  bool ok = false;
  const QString raw = QInputDialog::getText(
      this, tr("Sparse Checkout Set"), tr("Space- or comma-separated directories/patterns:"),
      QLineEdit::Normal, QString(), &ok).trimmed();
  if (!ok || raw.isEmpty()) return;
  m_admin->sparseCheckoutSet(m_repoRoot, splitSpaceOrComma(raw), true);
}

void GitAdminMaintenancePanel::onSparseAddPrompt() {
  if (m_repoRoot.isEmpty()) return;
  bool ok = false;
  const QString raw = QInputDialog::getText(
      this, tr("Sparse Checkout Add"), tr("Space- or comma-separated directories/patterns to add:"),
      QLineEdit::Normal, QString(), &ok).trimmed();
  if (!ok || raw.isEmpty()) return;
  m_admin->sparseCheckoutAdd(m_repoRoot, splitSpaceOrComma(raw));
}

}  // namespace gridlock::ui
