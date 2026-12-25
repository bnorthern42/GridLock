/**
 * @file GitAdminMaintenancePanel.cpp
 * @brief Implementation of GitAdminMaintenancePanel controls for repo admin and large-repo maintenance.
 */

#include "GitAdminMaintenancePanel.hpp"

#include <QHBoxLayout>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>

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

  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(4);

  // 1. Cleanup & Storage menu (clean, gc, repack, prune)
  auto* cleanupBtn = new QPushButton(tr("Cleanup"), this);
  cleanupBtn->setObjectName(QStringLiteral("gitAdminCleanupMenuBtn"));
  cleanupBtn->setToolTip(tr("Repository cleanup and object storage actions"));
  cleanupBtn->setAccessibleName(tr("Repository cleanup and object storage actions"));
  auto* cleanupMenu = new QMenu(cleanupBtn);
  cleanupMenu->addAction(tr("Preview Untracked Files (git clean -nd)"), this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_pendingCleanConfirmReq = 0;
    m_admin->previewClean(m_repoRoot, true, false);
  });
  cleanupMenu->addAction(tr("Clean Untracked Files..."), this,
                         &GitAdminMaintenancePanel::onRunCleanWithPreview);
  cleanupMenu->addSeparator();
  cleanupMenu->addAction(tr("Garbage Collect (git gc)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->runGc(m_repoRoot, false);
  });
  cleanupMenu->addAction(tr("Repack Objects (git repack -ad)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->runRepack(m_repoRoot, true, true);
  });
  cleanupMenu->addSeparator();
  cleanupMenu->addAction(tr("Preview Unreachable Objects (git prune -n)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->runPrune(m_repoRoot, true);
  });
  cleanupMenu->addAction(tr("Prune Unreachable Objects..."), this,
                         &GitAdminMaintenancePanel::onRunPruneConfirmed);
  cleanupBtn->setMenu(cleanupMenu);
  m_menuButtons.push_back(cleanupBtn);
  row->addWidget(cleanupBtn);

  // 2. Integrity & Maintenance menu (count-objects, fsck, maintenance, commit-graph)
  auto* maintBtn = new QPushButton(tr("Maintenance"), this);
  maintBtn->setObjectName(QStringLiteral("gitAdminMaintMenuBtn"));
  maintBtn->setToolTip(tr("Repository integrity verification and scheduled maintenance actions"));
  maintBtn->setAccessibleName(tr("Repository integrity verification and scheduled maintenance actions"));
  auto* maintMenu = new QMenu(maintBtn);
  maintMenu->addAction(tr("Count Objects (git count-objects)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->countObjects(m_repoRoot);
  });
  maintMenu->addAction(tr("Verify Repository (git fsck)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->runFsck(m_repoRoot, true, true);
  });
  maintMenu->addSeparator();
  maintMenu->addAction(tr("Run Maintenance (All Tasks)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->maintenanceRun(m_repoRoot, QString());
  });
  auto* taskSubMenu = maintMenu->addMenu(tr("Run Specific Maintenance Task"));
  const QStringList tasks = {QStringLiteral("commit-graph"), QStringLiteral("gc"),
                             QStringLiteral("loose-objects"), QStringLiteral("incremental-repack"),
                             QStringLiteral("pack-refs"), QStringLiteral("prefetch")};
  for (const QString& task : tasks) {
    taskSubMenu->addAction(task, this, [this, task]() {
      if (!m_repoRoot.isEmpty()) m_admin->maintenanceRun(m_repoRoot, task);
    });
  }
  maintMenu->addAction(tr("Register Background Maintenance"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->maintenanceRegister(m_repoRoot);
  });
  maintMenu->addSeparator();
  maintMenu->addAction(tr("Write Commit-Graph"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->commitGraphWrite(m_repoRoot, true);
  });
  maintMenu->addAction(tr("Verify Commit-Graph"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->commitGraphVerify(m_repoRoot);
  });
  maintBtn->setMenu(maintMenu);
  m_menuButtons.push_back(maintBtn);
  row->addWidget(maintBtn);

  // 3. Advanced menu (sparse-checkout, replace refs, filter-branch advisory)
  auto* advBtn = new QPushButton(tr("Advanced"), this);
  advBtn->setObjectName(QStringLiteral("gitAdminAdvancedMenuBtn"));
  advBtn->setAccessibleName(tr("Advanced Git repository tools: sparse checkout, replace refs, and history rewrite guidance"));
  auto* advMenu = new QMenu(advBtn);

  auto* sparseMenu = advMenu->addMenu(tr("Sparse Checkout"));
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

  auto* replaceMenu = advMenu->addMenu(tr("Replace Refs"));
  replaceMenu->addAction(tr("List Replace Refs"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->listReplaceRefs(m_repoRoot);
  });
  replaceMenu->addAction(tr("Create Replace Ref..."), this,
                         &GitAdminMaintenancePanel::onCreateReplacePrompt);
  replaceMenu->addAction(tr("Delete Replace Ref..."), this,
                         &GitAdminMaintenancePanel::onDeleteReplacePrompt);

  advMenu->addSeparator();
  advMenu->addAction(tr("History Rewrite Info (filter-branch / filter-repo)"), this, [this]() {
    if (!m_repoRoot.isEmpty()) m_admin->filterBranchAdvisory(m_repoRoot);
  });
  advBtn->setMenu(advMenu);
  m_menuButtons.push_back(advBtn);
  row->addWidget(advBtn);

  updateRepoButtonStates();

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
  updateRepoButtonStates();
}

void GitAdminMaintenancePanel::updateRepoButtonStates() {
  const bool hasRepo = !m_repoRoot.isEmpty();
  for (QPushButton* btn : m_menuButtons) {
    if (!btn) continue;
    btn->setEnabled(hasRepo);
    btn->setToolTip(hasRepo ? QString()
                            : tr("Open a Git repository to run repository maintenance actions."));
  }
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
