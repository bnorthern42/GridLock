/**
 * @file MainWindowVcsMenu.cpp
 * @brief Top-level VCS dropdown menu wiring all Git dock tabs and async Git actions.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "../../core/git/GitCommandSafety.hpp"
#include "../../core/git/GitGutterWorker.hpp"
#include "../../core/git/GitPowerOpsService.hpp"
#include "../../core/git/GitProcessTeardown.hpp"
#include "../../core/git/GitRepoLocator.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../docks/git/GitDockWidget.hpp"
#include "../docks/git/GitNotesTab.hpp"
#include "../docks/git/GitPatchEmailDialog.hpp"
#include "../docks/git/GitPlumbingInspectorDialog.hpp"
#include "../docks/git/GitSetupConfigDialog.hpp"
#include "../docks/git/GitStagingTab.hpp"
#include "../docks/git/GitStashesTab.hpp"
#include "../docks/git/GitWorktreesMaintenanceTab.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QInputDialog>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStatusBar>
#include <QVector>

namespace gridlock::ui {

namespace {

class VcsMenuProcessRunner final : public QObject {
 public:
  explicit VcsMenuProcessRunner(QObject* parent) : QObject(parent) {
    setObjectName(QStringLiteral("vcsMenuProcessRunner"));
  }
  ~VcsMenuProcessRunner() override {
    m_activeByOp.clear();
    core::git::stopAndReapChildGitProcesses(this);
  }

  bool isRunning(const QString& opKey) const {
    const auto it = m_activeByOp.constFind(opKey);
    return it != m_activeByOp.constEnd() && it.value() &&
           it.value()->state() != QProcess::NotRunning;
  }

  QProcess* spawn(const QString& opKey) {
    auto* proc = new QProcess(this);
    m_activeByOp.insert(opKey, proc);
    return proc;
  }

  void clear(const QString& opKey, QProcess* proc) {
    const auto it = m_activeByOp.find(opKey);
    if (it != m_activeByOp.end() && it.value() == proc) {
      m_activeByOp.erase(it);
    }
  }

 private:
  QHash<QString, QPointer<QProcess>> m_activeByOp;
};

VcsMenuProcessRunner* ensureVcsProcessRunner(MainWindow* mw) {
  if (!mw) return nullptr;
  if (QObject* existing = mw->findChild<QObject*>(
          QStringLiteral("vcsMenuProcessRunner"), Qt::FindDirectChildrenOnly)) {
    if (auto* runner = dynamic_cast<VcsMenuProcessRunner*>(existing)) {
      return runner;
    }
  }
  return new VcsMenuProcessRunner(mw);
}

void runAsyncVcsGit(MainWindow* mw,
                    const QString& workDir,
                    const QStringList& args,
                    const QString& label,
                    std::function<void(bool, const QString&, const QString&)> onDone = {}) {
  if (!mw || workDir.trimmed().isEmpty()) return;
  VcsMenuProcessRunner* runner = ensureVcsProcessRunner(mw);
  if (!runner) return;
  const QString opKey = label.trimmed().toLower();
  if (runner->isRunning(opKey)) {
    if (mw->statusBar()) {
      mw->statusBar()->showMessage(QObject::tr("VCS: %1 is already running.").arg(label), 3000);
    }
    return;
  }

  auto* proc = runner->spawn(opKey);
  proc->setWorkingDirectory(workDir);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  core::git::applySafeGitEnvironment(env, true);
  proc->setProcessEnvironment(env);

  const QPointer<MainWindow> mwGuard(mw);
  const QPointer<VcsMenuProcessRunner> runnerGuard(runner);
  core::git::attachGitProcessTimeout(proc, 30000, [mwGuard, runnerGuard, opKey, proc, label]() {
    if (runnerGuard) runnerGuard->clear(opKey, proc);
    if (mwGuard && mwGuard->statusBar()) {
      mwGuard->statusBar()->showMessage(QObject::tr("VCS: %1 timed out.").arg(label), 5000);
    }
  });
  QObject::connect(
      proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), mw,
      [mwGuard, runnerGuard, opKey, proc, label, cb = std::move(onDone)](int code, QProcess::ExitStatus status) {
        if (runnerGuard) runnerGuard->clear(opKey, proc);
        constexpr qsizetype kMaxOutBytes = 512 * 1024;
        QByteArray rawOut = proc->readAllStandardOutput();
        if (rawOut.size() > kMaxOutBytes) rawOut.truncate(kMaxOutBytes);
        const QString out = QString::fromUtf8(rawOut).trimmed();
        const QString err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
        proc->deleteLater();
        const bool ok = (status == QProcess::NormalExit && code == 0);
        if (mwGuard) {
          const QString summary = ok ? QObject::tr("VCS: %1 completed.").arg(label)
                                     : QObject::tr("VCS: %1 failed: %2").arg(label, err);
          if (mwGuard->statusBar()) mwGuard->statusBar()->showMessage(summary, 5000);
          if (GitDockWidget* gd = mwGuard->gitDockWidget()) {
            if (auto* wt = gd->worktreesTab(); wt && wt->rerereOutput()) {
              const QString combined = !out.isEmpty() ? out : (err.isEmpty() ? summary : err);
              wt->rerereOutput()->setPlainText(combined);
            }
          }
        }
        if (cb) cb(ok, out, err);
      });
  QObject::connect(proc, &QProcess::errorOccurred, mw,
                   [mwGuard, runnerGuard, opKey, proc, label](QProcess::ProcessError errCode) {
                     const QString err = proc->errorString();
                     if (errCode == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
                       if (runnerGuard) runnerGuard->clear(opKey, proc);
                       proc->deleteLater();
                     }
                     if (mwGuard && mwGuard->statusBar()) {
                       mwGuard->statusBar()->showMessage(
                           QObject::tr("VCS: failed to start git for %1: %2").arg(label, err), 5000);
                     }
                   });
  const bool trustedWrite = core::ConfigManager::instance().isWorkspaceTrusted(workDir) &&
                            core::git::isGitTrustedWriteSubcommand(args);
  proc->start(QStringLiteral("git"), core::git::buildHardenedGitArgs(args, trustedWrite));
}

}  // namespace

void MainWindow::setupVcsMenu(QMenuBar* menuBar) {
  if (!menuBar) return;
  QMenu* vcsMenu = menuBar->addMenu(tr("VC&S"));
  vcsMenu->setObjectName(QStringLiteral("vcsMenu"));
  vcsMenu->setToolTipsVisible(true);

  auto activeRepoRoot = [this]() -> QString {
    return core::git::GitRepoLocator::findWorkTreeRoot(effectiveWorkspaceDirectory());
  };

  auto addVcsAction = [&](QMenu* target, const QString& text, const QString& objName,
                          bool requiresRepo, std::function<void()> onTrigger) -> QAction* {
    QAction* act = target->addAction(text);
    act->setObjectName(objName);
    act->setProperty("vcsRequiresRepo", requiresRepo);
    connect(act, &QAction::triggered, this, std::move(onTrigger));
    return act;
  };

  auto addSubmenu = [&](const QString& title, const QString& objName) -> QMenu* {
    QMenu* sub = vcsMenu->addMenu(title);
    sub->setObjectName(objName);
    sub->setToolTipsVisible(true);
    return sub;
  };

  // --- Section 1: High-Frequency Dock & Remote Sync ---
  addVcsAction(vcsMenu, tr("Open &Git Dock"), QStringLiteral("actionVcsOpenGitDock"), false,
               [this]() { openGitDock(); });
  addVcsAction(vcsMenu, tr("Open &Changes && Hunks"), QStringLiteral("actionVcsOpenStaging"), false,
               [this]() { openGitDock(GitDockWidget::TabChanges); });

  vcsMenu->addSeparator();

  addVcsAction(vcsMenu, tr("&Fetch"), QStringLiteral("actionVcsFetch"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 runAsyncVcsGit(this, root,
                                {QStringLiteral("fetch"), QStringLiteral("--all"), QStringLiteral("--prune")},
                                tr("Fetch"));
               });
  addVcsAction(vcsMenu, tr("P&ull"), QStringLiteral("actionVcsPull"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 runAsyncVcsGit(this, root, {QStringLiteral("pull")}, tr("Pull"));
               });
  addVcsAction(vcsMenu, tr("P&ush"), QStringLiteral("actionVcsPush"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 runAsyncVcsGit(this, root, {QStringLiteral("push")}, tr("Push"));
               });

  vcsMenu->addSeparator();

  // --- Section 2: Depth-1 Workflow Submenus ---
  QMenu* setupSub = addSubmenu(tr("Repository &Setup"), QStringLiteral("menuVcsRepositorySetup"));
  addVcsAction(setupSub, tr("&Init Repository..."), QStringLiteral("actionVcsInitRepo"), false,
               [this]() { openGitSetupConfigDialog(0); });
  addVcsAction(setupSub, tr("&Clone Repository..."), QStringLiteral("actionVcsCloneRepo"), false,
               [this]() { openGitSetupConfigDialog(0); });
  addVcsAction(setupSub, tr("Config && &Aliases..."), QStringLiteral("actionVcsConfigAliases"), false,
               [this]() { openGitSetupConfigDialog(1); });

  QMenu* workingTreeSub =
      addSubmenu(tr("Working &Tree && Stashes"), QStringLiteral("menuVcsWorkingTreeStashes"));
  addVcsAction(workingTreeSub, tr("Resolve &Merge Conflicts..."),
               QStringLiteral("actionVcsResolveConflicts"), true, [this]() {
                 openGitDock(GitDockWidget::TabChanges);
                 if (auto* gd = gitDockWidget(); gd && gd->stagingTab()) {
                   const QString firstConflict = gd->stagingTab()->firstConflictedFilePath();
                   if (!firstConflict.isEmpty()) {
                     gd->stagingTab()->openConflictResolverForFile(firstConflict);
                   } else {
                     gd->stagingTab()->refreshAll();
                     if (statusBar()) {
                       statusBar()->showMessage(
                           tr("Opened Changes view and refreshed conflict status."), 4000);
                     }
                   }
                 }
               });
  addVcsAction(workingTreeSub, tr("Stash &Changes..."), QStringLiteral("actionVcsStashChanges"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 bool ok = false;
                 const QString msg = QInputDialog::getText(
                     this, tr("Stash Changes"), tr("Optional stash message:"),
                     QLineEdit::Normal, QString(), &ok).trimmed();
                 if (!ok) return;
                 openGitDock(GitDockWidget::TabStashes);
                 if (auto* gd = gitDockWidget(); gd && gd->stashesTab() && gd->stashesTab()->powerOps()) {
                   gd->stashesTab()->powerOps()->stashPush(root, msg, false, false);
                 }
               });
  addVcsAction(workingTreeSub, tr("&Pop Stash"), QStringLiteral("actionVcsPopStash"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 openGitDock(GitDockWidget::TabStashes);
                 if (auto* gd = gitDockWidget(); gd && gd->stashesTab() && gd->stashesTab()->powerOps()) {
                   gd->stashesTab()->powerOps()->stashPop(root);
                 }
               });

  QMenu* historySub =
      addSubmenu(tr("&History, Branches && Notes"), QStringLiteral("menuVcsHistoryBranchesNotes"));
  addVcsAction(historySub, tr("Open &Branches / Tags / Remotes"),
               QStringLiteral("actionVcsOpenBranches"), false,
               [this]() { openGitDock(GitDockWidget::TabBranches); });
  addVcsAction(historySub, tr("Open &Graph / History"), QStringLiteral("actionVcsOpenHistory"), false,
               [this]() { openGitDock(GitDockWidget::TabGraph); });
  addVcsAction(historySub, tr("Start &Bisect..."), QStringLiteral("actionVcsStartBisect"), true,
               [this]() { openGitDock(GitDockWidget::TabBisect, false, true); });
  addVcsAction(historySub, tr("Open &Notes"), QStringLiteral("actionVcsOpenNotes"), false,
               [this]() { openGitDock(GitDockWidget::TabNotes); });
  addVcsAction(historySub, tr("Add &Note..."), QStringLiteral("actionVcsAddNote"), true, [this]() {
    openGitDock(GitDockWidget::TabNotes);
    if (auto* gd = gitDockWidget(); gd && gd->notesTab() && gd->notesTab()->noteEditor()) {
      gd->notesTab()->noteEditor()->setFocus();
    }
  });

  QMenu* worktreesSub =
      addSubmenu(tr("&Worktrees && Maintenance"), QStringLiteral("menuVcsWorktreesMaintenance"));
  addVcsAction(worktreesSub, tr("Open &Worktrees && Maintenance"),
               QStringLiteral("actionVcsOpenWorktrees"), false,
               [this]() { openGitDock(GitDockWidget::TabWorktrees); });
  addVcsAction(worktreesSub, tr("Clean Pre&view..."), QStringLiteral("actionVcsCleanPreview"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 openGitDock(GitDockWidget::TabWorktrees);
                 runAsyncVcsGit(this, root, {QStringLiteral("clean"), QStringLiteral("-ndx")},
                                tr("Clean Preview (dry-run)"));
               });
  addVcsAction(worktreesSub, tr("Run &Garbage Collection / Fsck"), QStringLiteral("actionVcsGcFsck"),
               true, [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 const auto ans = QMessageBox::question(
                     this, tr("Run Git Garbage Collection & Fsck"),
                     tr("Run 'git gc --auto' and 'git fsck --no-progress' on this repository?"),
                     QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
                 if (ans != QMessageBox::Yes) return;
                 openGitDock(GitDockWidget::TabWorktrees);
                 runAsyncVcsGit(this, root, {QStringLiteral("gc"), QStringLiteral("--auto")}, tr("Git GC"),
                                [this, root](bool ok, const QString&, const QString&) {
                                  if (ok) {
                                    runAsyncVcsGit(this, root,
                                                   {QStringLiteral("fsck"), QStringLiteral("--no-progress")},
                                                   tr("Git Fsck"));
                                  }
                                });
               });

  QMenu* advancedSub = addSubmenu(tr("Ad&vanced Workflows"), QStringLiteral("menuVcsAdvancedWorkflows"));
  addVcsAction(advancedSub, tr("Patches && &Email Workflows..."), QStringLiteral("actionVcsPatchOps"),
               true, [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 GitPatchEmailDialog dlg(root, 0, this);
                 dlg.exec();
               });
  addVcsAction(advancedSub, tr("Plumbing Inspector / Run Git Co&mmand..."),
               QStringLiteral("actionVcsPlumbingCommand"), true, [this]() {
                 openGitDock();
                 if (auto* gd = gitDockWidget()) gd->openPlumbingInspectorDialog(1, true);
               });

  connect(vcsMenu, &QMenu::aboutToShow, this, [this]() { refreshVcsMenuActionStates(); });
  refreshVcsMenuActionStates();
}

QString MainWindow::effectiveWorkspaceDirectory() const {
  if (!m_state->debug.activeWorkspaceDir.trimmed().isEmpty()) {
    return m_state->debug.activeWorkspaceDir.trimmed();
  }
  if (m_state->chrome.projectExplorerWidget) {
    const QString root = m_state->chrome.projectExplorerWidget->rootPath().trimmed();
    if (!root.isEmpty()) return root;
  }
  if (!m_state->debug.currentFile.trimmed().isEmpty()) {
    const QFileInfo fi(m_state->debug.currentFile.trimmed());
    if (fi.exists()) return fi.absolutePath();
  }
  return QString();
}

bool MainWindow::hasActiveGitRepository() const {
  return core::git::GitRepoLocator::isInsideRepository(effectiveWorkspaceDirectory());
}

void MainWindow::refreshVcsMenuActionStates() {
  const QString wsDir = effectiveWorkspaceDirectory();
  const auto repoInfo = core::git::GitRepoLocator::locate(wsDir);
  const bool hasRepo = repoInfo.valid;
  const bool hasWsDir = !wsDir.isEmpty() && QFileInfo(wsDir).isDir();
  const bool canInitRepo = hasWsDir && !hasRepo;
  const QString initTip =
      hasRepo ? tr("A Git repository already exists at %1.").arg(repoInfo.workTreeRoot)
              : (!hasWsDir ? tr("Open a folder first to initialize a Git repository.")
                           : tr("Initialize a new Git repository in the current folder."));

  auto applyInitState = [&](QAction* act) {
    if (!act) return;
    act->setVisible(true);
    act->setEnabled(canInitRepo);
    act->setToolTip(initTip);
    act->setStatusTip(initTip);
  };

  QMenu* vcsMenu = findChild<QMenu*>(QStringLiteral("vcsMenu"));
  if (!vcsMenu) return;
  auto updateMenuRecursive = [&](auto& self, QMenu* menu) -> void {
    if (!menu) return;
    for (QAction* act : menu->actions()) {
      if (!act || act->isSeparator()) continue;
      if (QMenu* sub = act->menu()) {
        self(self, sub);
        continue;
      }
      if (act->objectName() == QLatin1String("actionVcsInitRepo")) {
        applyInitState(act);
      } else if (act->property("vcsRequiresRepo").toBool()) {
        act->setEnabled(hasRepo);
      }
    }
  };
  updateMenuRecursive(updateMenuRecursive, vcsMenu);
}

void MainWindow::openGitSetupConfigDialog(int initialPage) {
  const QString wsRoot = effectiveWorkspaceDirectory();
  const auto repoInfo = core::git::GitRepoLocator::locate(wsRoot);
  GitSetupConfigDialog dlg(repoInfo.valid ? repoInfo.workTreeRoot : wsRoot, initialPage, this);
  connect(&dlg, &GitSetupConfigDialog::repositoryReady, this, [this](const QString& newRepoPath) {
    if (!newRepoPath.isEmpty()) {
      (void)switchWorkspaceDirectory(newRepoPath);
      openGitDock();
    }
    refreshVcsMenuActionStates();
  });
  dlg.exec();
  refreshVcsMenuActionStates();
}

}  // namespace gridlock::ui
