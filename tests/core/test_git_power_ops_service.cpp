/**
 * @file test_git_power_ops_service.cpp
 * @brief Headless unit tests for async GitPowerOpsService against temporary Git repositories.
 */

#include "../../src/core/git/GitPowerOpsService.hpp"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

using namespace gridlock::core::git;

namespace {

bool runGitSync(const QString& workDir, const QStringList& args, QString* stdoutOut = nullptr) {
  QProcess proc;
  proc.setWorkingDirectory(workDir);
  proc.start(QStringLiteral("git"), args);
  if (!proc.waitForFinished(10000)) return false;
  if (stdoutOut) *stdoutOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
  return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

bool waitForSpy(QSignalSpy& spy, int expectedCount = 1, int timeoutMs = 10000) {
  if (spy.count() >= expectedCount) return true;
  QTimer timer;
  timer.setSingleShot(true);
  timer.start(timeoutMs);
  while (spy.count() < expectedCount && timer.isActive()) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
  }
  return spy.count() >= expectedCount;
}

bool initRepo(const QString& dir) {
  return runGitSync(dir, {QStringLiteral("init")}) &&
         runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@gridlock.local")}) &&
         runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("GridLock Tester")}) &&
         runGitSync(dir, {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")});
}

bool writeCommit(const QString& dir, const QString& file, const QString& content, const QString& msg, QString* hashOut = nullptr) {
  QFile f(QDir(dir).filePath(file));
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  f.write(content.toUtf8());
  f.close();
  if (!runGitSync(dir, {QStringLiteral("add"), file})) return false;
  if (!runGitSync(dir, {QStringLiteral("commit"), QStringLiteral("-m"), msg})) return false;
  if (hashOut) {
    return runGitSync(dir, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, hashOut) && !hashOut->isEmpty();
  }
  return true;
}

}  // namespace

class TestGitPowerOpsService final : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not found on PATH");
    }
    qRegisterMetaType<GitOpResult>("GitOpResult");
    qRegisterMetaType<GitBisectState>("GitBisectState");
    qRegisterMetaType<GitWorktreeEntry>("GitWorktreeEntry");
    qRegisterMetaType<QVector<GitWorktreeEntry>>("QVector<GitWorktreeEntry>");
    qRegisterMetaType<GitReflogEntry>("GitReflogEntry");
    qRegisterMetaType<QVector<GitReflogEntry>>("QVector<GitReflogEntry>");
    qRegisterMetaType<GitStashEntry>("GitStashEntry");
    qRegisterMetaType<QVector<GitStashEntry>>("QVector<GitStashEntry>");
    qRegisterMetaType<GitSignatureInfo>("GitSignatureInfo");
    qRegisterMetaType<GitSubmoduleEntry>("GitSubmoduleEntry");
    qRegisterMetaType<QVector<GitSubmoduleEntry>>("QVector<GitSubmoduleEntry>");
    qRegisterMetaType<GitLfsStatus>("GitLfsStatus");
  }

  void testParsersAndTokenSafety() {
    QVERIFY(GitPowerOpsService::isSafeRevisionToken(QStringLiteral("HEAD~2")));
    QVERIFY(!GitPowerOpsService::isSafeRevisionToken(QStringLiteral("--exec=evil")));
    QVERIFY(!GitPowerOpsService::isSafeBranchName(QStringLiteral("-bad")));
    QVERIFY(!GitPowerOpsService::isSafeBranchName(QStringLiteral("bad..branch")));
    QVERIFY(GitPowerOpsService::isSafeBranchName(QStringLiteral("feature/git-ops")));

    const auto sig = GitPowerOpsService::parseSignatureOutput(
        QStringLiteral("deadbeef") + QChar(0x1f) + QStringLiteral("G") + QChar(0x1f) +
        QStringLiteral("Ada Lovelace <ada@example.org>\n"));
    QCOMPARE(sig.commitHash, QStringLiteral("deadbeef"));
    QCOMPARE(sig.statusCode, QLatin1Char('G'));
    QCOMPARE(sig.signer, QStringLiteral("Ada Lovelace <ada@example.org>"));
    QVERIFY(sig.valid);

    const auto subs = GitPowerOpsService::parseSubmoduleStatusOutput(
        QStringLiteral(" 0123456789abcdef0123456789abcdef01234567 third_party/foo (v1.0)\n"
                       "+fedcba9876543210fedcba9876543210fedcba98 third_party/bar\n"));
    QCOMPARE(subs.size(), 2);
    QCOMPARE(subs[0].statusChar, QLatin1Char(' '));
    QCOMPARE(subs[0].path, QStringLiteral("third_party/foo"));
    QCOMPARE(subs[1].statusChar, QLatin1Char('+'));
    QCOMPARE(subs[1].path, QStringLiteral("third_party/bar"));
  }

  void testWorktreesReflogAndStashWithMetacharacters() {
    QTemporaryDir baseTmp;
    QVERIFY(baseTmp.isValid());
    const QString repoDir = baseTmp.filePath(QStringLiteral("repo"));
    QVERIFY(QDir().mkpath(repoDir));
    QVERIFY(initRepo(repoDir));

    QString c1, c2;
    QVERIFY(writeCommit(repoDir, QStringLiteral("file.txt"), QStringLiteral("v1\n"), QStringLiteral("commit 1"), &c1));
    QVERIFY(writeCommit(repoDir, QStringLiteral("file.txt"), QStringLiteral("v2\n"), QStringLiteral("commit 2"), &c2));

    GitPowerOpsService svc;
    QSignalSpy opSpy(&svc, &GitPowerOpsService::operationFinished);
    QSignalSpy wtSpy(&svc, &GitPowerOpsService::worktreesListed);
    QSignalSpy rlSpy(&svc, &GitPowerOpsService::reflogListed);
    QSignalSpy stSpy(&svc, &GitPowerOpsService::stashesListed);
    QSignalSpy patchSpy(&svc, &GitPowerOpsService::stashPatchReady);

    // 1. Worktree add with spaces and shell metacharacters in directory name.
    const QString wtPath = baseTmp.filePath(QStringLiteral("wt with spaces $(echo safe)"));
    svc.worktreeAdd(repoDir, wtPath, QStringLiteral("wt-branch"), true);
    QVERIFY(waitForSpy(opSpy, 1));
    QVERIFY2(opSpy.last().at(2).value<GitOpResult>().ok,
             qPrintable(opSpy.last().at(2).value<GitOpResult>().errorMessage));

    svc.worktreeList(repoDir);
    QVERIFY(waitForSpy(wtSpy, 1));
    const auto wts = wtSpy.last().at(1).value<QVector<GitWorktreeEntry>>();
    QCOMPARE(wts.size(), 2);
    QCOMPARE(wts[1].branch, QStringLiteral("wt-branch"));

    svc.worktreeLock(repoDir, wtPath, QStringLiteral("holding lock"));
    QVERIFY(waitForSpy(opSpy, 3));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);

    svc.worktreeUnlock(repoDir, wtPath);
    QVERIFY(waitForSpy(opSpy, 4));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);

    svc.worktreeRemove(repoDir, wtPath, true);
    QVERIFY(waitForSpy(opSpy, 5));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);

    // 2. Reflog parsing and branch creation.
    svc.reflogList(repoDir, 10);
    QVERIFY(waitForSpy(rlSpy, 1));
    const auto reflogs = rlSpy.last().at(1).value<QVector<GitReflogEntry>>();
    QVERIFY(reflogs.size() >= 2);
    QCOMPARE(reflogs[0].hash, c2);
    QVERIFY(reflogs[0].selector.startsWith(QStringLiteral("HEAD@{")));

    svc.reflogCreateBranch(repoDir, QStringLiteral("recovered-c1"), reflogs[1].selector);
    QVERIFY(waitForSpy(opSpy, 7));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);

    // 3. Stash push (--include-untracked, metacharacter message), list, show patch, pop, drop.
    {
      QFile f(QDir(repoDir).filePath(QStringLiteral("file.txt")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("v2-dirty\n");
      f.close();
      QFile u(QDir(repoDir).filePath(QStringLiteral("untracked.txt")));
      QVERIFY(u.open(QIODevice::WriteOnly | QIODevice::Truncate));
      u.write("hello untracked\n");
      u.close();
    }
    const QString stashMsg = QStringLiteral("WIP \"quoted\" $(echo nope) ; $HOME");
    svc.stashPush(repoDir, stashMsg, true, false);
    QVERIFY(waitForSpy(opSpy, 8));
    QVERIFY2(opSpy.last().at(2).value<GitOpResult>().ok,
             qPrintable(opSpy.last().at(2).value<GitOpResult>().errorMessage));

    svc.stashList(repoDir);
    QVERIFY(waitForSpy(stSpy, 1));
    const auto stashes = stSpy.last().at(1).value<QVector<GitStashEntry>>();
    QCOMPARE(stashes.size(), 1);
    QVERIFY(stashes[0].summary.contains(stashMsg));

    svc.stashShowPatch(repoDir, QStringLiteral("stash@{0}"));
    QVERIFY(waitForSpy(patchSpy, 1));
    QVERIFY(patchSpy.last().at(2).toString().contains(QStringLiteral("v2-dirty")));

    svc.stashPop(repoDir, QStringLiteral("stash@{0}"));
    QVERIFY(waitForSpy(opSpy, 11));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);
    QVERIFY(QFileInfo::exists(QDir(repoDir).filePath(QStringLiteral("untracked.txt"))));

    // Push again and drop cleanly.
    svc.stashPush(repoDir, QStringLiteral("to-drop"), true, false);
    QVERIFY(waitForSpy(opSpy, 12));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);
    svc.stashDrop(repoDir, QStringLiteral("stash@{0}"));
    QVERIFY(waitForSpy(opSpy, 13));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);
  }

  void testBisectAndExtras() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QVERIFY(initRepo(tmp.path()));

    QString c1, c2, c3, c4;
    QVERIFY(writeCommit(tmp.path(), QStringLiteral("n.txt"), QStringLiteral("1\n"), QStringLiteral("c1"), &c1));
    QVERIFY(writeCommit(tmp.path(), QStringLiteral("n.txt"), QStringLiteral("2\n"), QStringLiteral("c2"), &c2));
    QVERIFY(writeCommit(tmp.path(), QStringLiteral("n.txt"), QStringLiteral("3\n"), QStringLiteral("c3"), &c3));
    QVERIFY(writeCommit(tmp.path(), QStringLiteral("n.txt"), QStringLiteral("4\n"), QStringLiteral("c4"), &c4));

    GitPowerOpsService svc;
    QSignalSpy biSpy(&svc, &GitPowerOpsService::bisectUpdated);
    QSignalSpy opSpy(&svc, &GitPowerOpsService::operationFinished);
    QSignalSpy sigSpy(&svc, &GitPowerOpsService::signatureInspected);

    // 1. Bisect start -> active == true -> good/bad -> reset -> active == false.
    svc.bisectStart(tmp.path(), c4, c1);
    QVERIFY(waitForSpy(biSpy, 1));
    const auto stStart = biSpy.last().at(1).value<GitBisectState>();
    QVERIFY(biSpy.last().at(2).value<GitOpResult>().ok);
    QVERIFY(stStart.active);

    svc.bisectGood(tmp.path());
    QVERIFY(waitForSpy(biSpy, 2));
    QVERIFY(biSpy.last().at(2).value<GitOpResult>().ok);

    svc.bisectReset(tmp.path());
    QVERIFY(waitForSpy(biSpy, 3));
    const auto stReset = biSpy.last().at(1).value<GitBisectState>();
    QVERIFY(biSpy.last().at(2).value<GitOpResult>().ok);
    QVERIFY(!stReset.active);

    // 2. Commit amend with metacharacter message.
    const QString amendMsg = QStringLiteral("Amended msg $(id) 'safe'");
    svc.commitAmend(tmp.path(), amendMsg, false, true);
    QVERIFY(waitForSpy(opSpy, 4));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);
    QString actualMsg;
    QVERIFY(runGitSync(tmp.path(), {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%s")}, &actualMsg));
    QCOMPARE(actualMsg, amendMsg);

    // 3. Blame ignore-revs detection, signature inspection, bundle create/verify, archive export.
    {
      QFile ig(QDir(tmp.path()).filePath(QStringLiteral(".git-blame-ignore-revs")));
      QVERIFY(ig.open(QIODevice::WriteOnly | QIODevice::Truncate));
      ig.write((c2 + QStringLiteral("\n")).toUtf8());
      ig.close();
    }
    QVERIFY(!GitPowerOpsService::detectBlameIgnoreRevsFile(tmp.path()).isEmpty());
    svc.blameWithIgnoreRevs(tmp.path(), QStringLiteral("n.txt"));
    QVERIFY(waitForSpy(opSpy, 5));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);

    svc.inspectCommitSignature(tmp.path(), QStringLiteral("HEAD"));
    QVERIFY(waitForSpy(sigSpy, 1));
    QCOMPARE(sigSpy.last().at(1).value<GitSignatureInfo>().statusCode, QLatin1Char('N'));

    const QString bundlePath = QDir(tmp.path()).filePath(QStringLiteral("out bundle.bundle"));
    svc.bundleCreate(tmp.path(), bundlePath);
    QVERIFY(waitForSpy(opSpy, 7));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);
    QVERIFY(QFileInfo::exists(bundlePath));

    svc.bundleVerify(tmp.path(), bundlePath);
    QVERIFY(waitForSpy(opSpy, 8));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);

    const QString archivePath = QDir(tmp.path()).filePath(QStringLiteral("snap.tar"));
    svc.archiveExport(tmp.path(), QStringLiteral("HEAD"), archivePath, QStringLiteral("tar"));
    QVERIFY(waitForSpy(opSpy, 9));
    QVERIFY(opSpy.last().at(2).value<GitOpResult>().ok);
    QVERIFY(QFileInfo(archivePath).size() > 0);
  }
};

QTEST_MAIN(TestGitPowerOpsService)
#include "test_git_power_ops_service.moc"
