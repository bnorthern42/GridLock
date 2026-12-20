/**
 * @file MainWindowVcsMenu.cpp
 * @brief Top-level VCS dropdown menu wiring all Git dock tabs and async Git actions.
 */

#include "MainWindow.hpp"
#include "../../core/git/GitGutterWorker.hpp"
#include "../../core/git/GitPowerOpsService.hpp"
#include "../docks/git/GitDockWidget.hpp"
#include "../docks/git/GitNotesTab.hpp"
#include "../docks/git/GitStagingTab.hpp"
#include "../docks/git/GitWorktreesMaintenanceTab.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"

#include <QAction>
#include <QDir>
#include <QFileInfo>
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

bool isGitRepoDirectory(const QString& dirPath) {
  const QString clean = dirPath.trimmed();
  if (clean.isEmpty() || !QFileInfo(clean).isDir()) return false;
  if (QFileInfo::exists(QDir(clean).filePath(QStringLiteral(".git")))) return true;
  return core::git::GitGutterWorker::isFileInGitRepo(QDir(clean).filePath(QStringLiteral("HEAD")));
}

void runAsyncVcsGit(MainWindow* mw,
                    const QString& workDir,
                    const QStringList& args,
                    const QString& label,
                    std::function<void(bool, const QString&, const QString&)> onDone = {}) {
  if (!mw || workDir.trimmed().isEmpty()) return;
  auto* proc = new QProcess(mw);
  proc->setWorkingDirectory(workDir);
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  proc->setProcessEnvironment(env);

  const QPointer<MainWindow> mwGuard(mw);
  QObject::connect(
      proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), mw,
      [mwGuard, proc, label, cb = std::move(onDone)](int code, QProcess::ExitStatus status) {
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
  QObject::connect(proc, &QProcess::errorOccurred, mw, [mwGuard, proc, label](QProcess::ProcessError) {
    const QString err = proc->errorString();
    proc->deleteLater();
    if (mwGuard && mwGuard->statusBar()) {
      mwGuard->statusBar()->showMessage(QObject::tr("VCS: failed to start git for %1: %2").arg(label, err), 5000);
    }
  });
  proc->start(QStringLiteral("git"), args);
}

}  // namespace

void MainWindow::setupVcsMenu(QMenuBar* menuBar) {
  if (!menuBar) return;
  QMenu* vcsMenu = menuBar->addMenu(tr("&VCS"));
  vcsMenu->setObjectName(QStringLiteral("vcsMenu"));

  auto activeRepoRoot = [this]() -> QString {
    const QString candidate = !m_activeWorkspaceDir.isEmpty()
                                  ? m_activeWorkspaceDir
                                  : (m_projectExplorerWidget ? m_projectExplorerWidget->rootPath() : QString());
    return isGitRepoDirectory(candidate) ? candidate : QString();
  };

  QVector<QPointer<QAction>> repoDependentActions;
  auto addVcsAction = [&](const QString& text, const QString& objName, bool requiresRepo,
                          std::function<void()> onTrigger) -> QAction* {
    QAction* act = vcsMenu->addAction(text);
    act->setObjectName(objName);
    connect(act, &QAction::triggered, this, std::move(onTrigger));
    if (requiresRepo) repoDependentActions.append(act);
    return act;
  };

  // --- Section 1: Panel & Setup ---
  addVcsAction(tr("Open &Git Dock"), QStringLiteral("actionVcsOpenGitDock"), false,
               [this]() { openGitDock(); });
  addVcsAction(tr("&Init Repository..."), QStringLiteral("actionVcsInitRepo"), false, [this]() {
    const QString startDir = !m_activeWorkspaceDir.isEmpty() ? m_activeWorkspaceDir : QDir::homePath();
    const QString targetDir = FileDialogHelper::getExistingDirectory(
        this, tr("Initialize Git Repository"), startDir);
    if (targetDir.isEmpty()) return;
    runAsyncVcsGit(this, targetDir, {QStringLiteral("init")}, tr("Init Repository"),
                   [this, targetDir](bool ok, const QString&, const QString&) {
                     if (!ok) return;
                     (void)switchWorkspaceDirectory(targetDir);
                     openGitDock();
                   });
  });
  addVcsAction(tr("&Clone Repository..."), QStringLiteral("actionVcsCloneRepo"), false, [this]() {
    bool ok = false;
    const QString url = QInputDialog::getText(
        this, tr("Clone Git Repository"), tr("Repository URL:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || url.isEmpty() || url.startsWith(QLatin1Char('-'))) return;
    const QString startDir = !m_activeWorkspaceDir.isEmpty() ? m_activeWorkspaceDir : QDir::homePath();
    const QString parentDir = FileDialogHelper::getExistingDirectory(
        this, tr("Select Destination Directory"), startDir);
    if (parentDir.isEmpty()) return;
    runAsyncVcsGit(this, parentDir, {QStringLiteral("clone"), QStringLiteral("--"), url},
                   tr("Clone Repository"));
  });
  addVcsAction(tr("Config && &Aliases..."), QStringLiteral("actionVcsConfigAliases"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 openGitDock(3);
                 runAsyncVcsGit(this, root,
                                {QStringLiteral("config"), QStringLiteral("--list"), QStringLiteral("--show-origin")},
                                tr("Config & Aliases"));
               });

  vcsMenu->addSeparator();

  // --- Section 2: Staging & Stash ---
  addVcsAction(tr("Open &Staging && Hunks"), QStringLiteral("actionVcsOpenStaging"), false,
               [this]() { openGitDock(1); });
  addVcsAction(tr("Stash &Changes..."), QStringLiteral("actionVcsStashChanges"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 bool ok = false;
                 const QString msg = QInputDialog::getText(
                     this, tr("Stash Changes"), tr("Optional stash message:"),
                     QLineEdit::Normal, QString(), &ok).trimmed();
                 if (!ok) return;
                 openGitDock(1);
                 if (auto* gd = gitDockWidget(); gd && gd->stagingTab() && gd->stagingTab()->powerOps()) {
                   gd->stagingTab()->powerOps()->stashPush(root, msg, false, false);
                 }
               });
  addVcsAction(tr("&Pop Stash"), QStringLiteral("actionVcsPopStash"), true, [this, activeRepoRoot]() {
    const QString root = activeRepoRoot();
    if (root.isEmpty()) return;
    openGitDock(1);
    if (auto* gd = gitDockWidget(); gd && gd->stagingTab() && gd->stagingTab()->powerOps()) {
      gd->stagingTab()->powerOps()->stashPop(root);
    }
  });

  vcsMenu->addSeparator();

  // --- Section 3: Branches, Tags & Remotes ---
  addVcsAction(tr("Open &Branches / Tags / Remotes"), QStringLiteral("actionVcsOpenBranches"), false,
               [this]() { openGitDock(2); });
  addVcsAction(tr("&Fetch"), QStringLiteral("actionVcsFetch"), true, [this, activeRepoRoot]() {
    const QString root = activeRepoRoot();
    if (root.isEmpty()) return;
    runAsyncVcsGit(this, root, {QStringLiteral("fetch"), QStringLiteral("--all"), QStringLiteral("--prune")},
                   tr("Fetch"));
  });
  addVcsAction(tr("P&ull"), QStringLiteral("actionVcsPull"), true, [this, activeRepoRoot]() {
    const QString root = activeRepoRoot();
    if (root.isEmpty()) return;
    runAsyncVcsGit(this, root, {QStringLiteral("pull")}, tr("Pull"));
  });
  addVcsAction(tr("P&ush"), QStringLiteral("actionVcsPush"), true, [this, activeRepoRoot]() {
    const QString root = activeRepoRoot();
    if (root.isEmpty()) return;
    runAsyncVcsGit(this, root, {QStringLiteral("push")}, tr("Push"));
  });

  vcsMenu->addSeparator();

  // --- Section 4: History, Bisect & Notes ---
  addVcsAction(tr("Open &History / Reflog / Bisect"), QStringLiteral("actionVcsOpenHistory"), false,
               [this]() { openGitDock(2); });
  addVcsAction(tr("Start &Bisect..."), QStringLiteral("actionVcsStartBisect"), true,
               [this]() { openGitDock(2, false, true); });
  addVcsAction(tr("Open &Notes"), QStringLiteral("actionVcsOpenNotes"), false,
               [this]() { openGitDock(0); });
  addVcsAction(tr("Add &Note..."), QStringLiteral("actionVcsAddNote"), true, [this]() {
    openGitDock(0);
    if (auto* gd = gitDockWidget(); gd && gd->notesTab() && gd->notesTab()->noteEditor()) {
      gd->notesTab()->noteEditor()->setFocus();
    }
  });

  vcsMenu->addSeparator();

  // --- Section 5: Worktrees & Maintenance ---
  addVcsAction(tr("Open &Worktrees && Maintenance"), QStringLiteral("actionVcsOpenWorktrees"), false,
               [this]() { openGitDock(3); });
  addVcsAction(tr("Clean Pre&view..."), QStringLiteral("actionVcsCleanPreview"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 openGitDock(3);
                 runAsyncVcsGit(this, root, {QStringLiteral("clean"), QStringLiteral("-ndx")},
                                tr("Clean Preview (dry-run)"));
               });
  addVcsAction(tr("Run &Garbage Collection / Fsck"), QStringLiteral("actionVcsGcFsck"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 const auto ans = QMessageBox::question(
                     this, tr("Run Git Garbage Collection & Fsck"),
                     tr("Run 'git gc --auto' and 'git fsck --no-progress' on this repository?"),
                     QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
                 if (ans != QMessageBox::Yes) return;
                 openGitDock(3);
                 runAsyncVcsGit(this, root, {QStringLiteral("gc"), QStringLiteral("--auto")}, tr("Git GC"),
                                [this, root](bool ok, const QString&, const QString&) {
                                  if (ok) {
                                    runAsyncVcsGit(this, root,
                                                   {QStringLiteral("fsck"), QStringLiteral("--no-progress")},
                                                   tr("Git Fsck"));
                                  }
                                });
               });

  vcsMenu->addSeparator();

  // --- Section 6: Patches & Plumbing ---
  addVcsAction(tr("Format Patch / Apply &Patch..."), QStringLiteral("actionVcsPatchOps"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 const QStringList choices = {tr("Format Patch (HEAD)"), tr("Apply Patch File...")};
                 bool ok = false;
                 const QString choice = QInputDialog::getItem(
                     this, tr("Git Patch Operations"), tr("Action:"), choices, 0, false, &ok);
                 if (!ok || choice.isEmpty()) return;
                 openGitDock(3);
                 if (choice == choices[0]) {
                   const QString outDir = FileDialogHelper::getExistingDirectory(
                       this, tr("Select Output Directory for Patch"), root);
                   if (outDir.isEmpty()) return;
                   runAsyncVcsGit(this, root,
                                  {QStringLiteral("format-patch"), QStringLiteral("-1"), QStringLiteral("HEAD"),
                                   QStringLiteral("-o"), outDir},
                                  tr("Format Patch"));
                 } else {
                   const QString patchFile = FileDialogHelper::getOpenFileName(
                       this, tr("Select Patch File to Apply"), root,
                       tr("Patch Files (*.patch *.diff);;All Files (*)"));
                   if (patchFile.isEmpty()) return;
                   runAsyncVcsGit(this, root, {QStringLiteral("apply"), QStringLiteral("--"), patchFile},
                                  tr("Apply Patch"));
                 }
               });
  addVcsAction(tr("Plumbing Inspector / Run Git Co&mmand..."), QStringLiteral("actionVcsPlumbingCommand"), true,
               [this, activeRepoRoot]() {
                 const QString root = activeRepoRoot();
                 if (root.isEmpty()) return;
                 bool ok = false;
                 const QString cmdLine = QInputDialog::getText(
                     this, tr("Run Git Plumbing / Command"),
                     tr("Git arguments (for example: rev-parse HEAD or cat-file -t HEAD):"),
                     QLineEdit::Normal, QStringLiteral("rev-parse --short HEAD"), &ok).trimmed();
                 if (!ok || cmdLine.isEmpty()) return;
                 const QStringList args = QProcess::splitCommand(cmdLine);
                 if (args.isEmpty()) return;
                 openGitDock(3);
                 runAsyncVcsGit(this, root, args, tr("Git %1").arg(args.first()));
               });

  connect(vcsMenu, &QMenu::aboutToShow, this, [activeRepoRoot, repoDependentActions]() {
    const bool hasRepo = !activeRepoRoot().isEmpty();
    for (const QPointer<QAction>& act : repoDependentActions) {
      if (act) act->setEnabled(hasRepo);
    }
  });
}

}  // namespace gridlock::ui
