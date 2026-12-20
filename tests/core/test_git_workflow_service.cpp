/**
 * @file test_git_workflow_service.cpp
 * @brief Unit and temporary-repo async tests for GitWorkflowService.
 */

#include "../../src/core/git/GitWorkflowService.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

using gridlock::core::git::GitBranchEntry;
using gridlock::core::git::GitGrepMatch;
using gridlock::core::git::GitMergeMode;
using gridlock::core::git::GitRemoteEntry;
using gridlock::core::git::GitResetMode;
using gridlock::core::git::GitShortlogEntry;
using gridlock::core::git::GitTagEntry;
using gridlock::core::git::GitWorkflowOpResult;
using gridlock::core::git::GitWorkflowService;

namespace {

bool runGitSync(const QString& workDir, const QStringList& args, QString* out = nullptr) {
  QProcess p;
  p.setWorkingDirectory(workDir);
  p.start(QStringLiteral("git"), args);
  if (!p.waitForFinished(10000)) return false;
  if (out) *out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
  return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

bool writeTextFile(const QString& path, const QByteArray& content) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

QByteArray readTextFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return {};
  return f.readAll();
}

bool waitForOp(GitWorkflowService& svc, uint64_t reqId, GitWorkflowOpResult* outRes, int timeoutMs = 15000) {
  bool done = false;
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  auto conn = QObject::connect(
      &svc, &GitWorkflowService::operationFinished, &loop,
      [&](quint64 id, const QString&, const GitWorkflowOpResult& res) {
        if (id == reqId) {
          if (outRes) *outRes = res;
          done = true;
          loop.quit();
        }
      });
  timer.start(timeoutMs);
  loop.exec();
  QObject::disconnect(conn);
  return done;
}

bool initSeedRepo(const QString& dir) {
  if (!runGitSync(dir, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")})) {
    if (!runGitSync(dir, {QStringLiteral("init")})) return false;
    (void)runGitSync(dir, {QStringLiteral("checkout"), QStringLiteral("-b"), QStringLiteral("main")});
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("wf@gridlock.local")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Workflow Tester")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")})) {
    return false;
  }
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral("alpha.txt")), "line1\nneedle_token\n")) return false;
  if (!runGitSync(dir, {QStringLiteral("add"), QStringLiteral("alpha.txt")})) return false;
  return runGitSync(dir, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial commit")});
}

}  // namespace

class TestGitWorkflowService final : public QObject {
  Q_OBJECT

 private slots:
  void testValidatorsAndParsers() {
    QVERIFY(GitWorkflowService::isSafeRefName(QStringLiteral("feature/hpc-mpi")));
    QVERIFY(GitWorkflowService::isSafeRefName(QStringLiteral("v0.18.0-rc1")));
    QVERIFY(GitWorkflowService::isSafeRefName(QStringLiteral("HEAD~2..HEAD")));
    QVERIFY(!GitWorkflowService::isSafeRefName(QStringLiteral("-evil")));
    QVERIFY(!GitWorkflowService::isSafeRefName(QStringLiteral("foo;bar")));
    QVERIFY(!GitWorkflowService::isSafeRefName(QStringLiteral("bad space")));
    QVERIFY(GitWorkflowService::isSafeRemoteName(QStringLiteral("origin")));
    QVERIFY(!GitWorkflowService::isSafeRemoteName(QStringLiteral("-flag")));
    QVERIFY(!GitWorkflowService::isSafeRemoteName(QStringLiteral("bad/name")));

    const QString branchSample = QStringLiteral(
        "*\x1f""main\x1f""1111111\x1f""origin/main\x1f""refs/heads/main\x1f""Initial\n"
        " \x1f""origin/main\x1f""1111111\x1f""\x1f""refs/remotes/origin/main\x1f""Initial\n");
    const auto branches = GitWorkflowService::parseBranchOutput(branchSample);
    QCOMPARE(branches.size(), 2);
    QVERIFY(branches[0].current);
    QVERIFY(!branches[0].isRemote);
    QCOMPARE(branches[0].upstream, QStringLiteral("origin/main"));
    QVERIFY(branches[1].isRemote);

    const QString tagSample = QStringLiteral("v1.0.0\x1f""abc1234\x1f""Release 1.0\x1f""2026-12-20T00:00:00Z\n");
    const auto tags = GitWorkflowService::parseTagOutput(tagSample);
    QCOMPARE(tags.size(), 1);
    QCOMPARE(tags[0].name, QStringLiteral("v1.0.0"));
    QCOMPARE(tags[0].shortHash, QStringLiteral("abc1234"));

    const QString remoteSample = QStringLiteral(
        "origin\thttps://example.invalid/repo.git (fetch)\n"
        "origin\tgit@example.invalid:repo.git (push)\n");
    const auto remotes = GitWorkflowService::parseRemoteOutput(remoteSample);
    QCOMPARE(remotes.size(), 1);
    QCOMPARE(remotes[0].name, QStringLiteral("origin"));
    QCOMPARE(remotes[0].fetchUrl, QStringLiteral("https://example.invalid/repo.git"));
    QCOMPARE(remotes[0].pushUrl, QStringLiteral("git@example.invalid:repo.git"));

    const auto shortlog = GitWorkflowService::parseShortlogOutput(QStringLiteral("   12\tAda Lovelace\n    3\tGrace Hopper\n"));
    QCOMPARE(shortlog.size(), 2);
    QCOMPARE(shortlog[0].commitCount, 12);
    QCOMPARE(shortlog[0].author, QStringLiteral("Ada Lovelace"));

    const auto matches = GitWorkflowService::parseGrepOutput(QStringLiteral("src/main.cpp:42:int main() {\n"));
    QCOMPARE(matches.size(), 1);
    QCOMPARE(matches[0].file, QStringLiteral("src/main.cpp"));
    QCOMPARE(matches[0].line, 42);
    QCOMPARE(matches[0].text, QStringLiteral("int main() {"));
  }

  void testBranchSwitchRenameDeleteAndMergeConflictAbort() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) QSKIP("git not available");

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QVERIFY(initSeedRepo(tmp.path()));

    GitWorkflowService svc;
    GitWorkflowOpResult res;

    // Create branch, list branches, switch, rename, and delete.
    QVERIFY(waitForOp(svc, svc.createBranch(tmp.path(), QStringLiteral("feat-one")), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    QVector<GitBranchEntry> listedBranches;
    QObject::connect(&svc, &GitWorkflowService::branchesListed, &svc,
                     [&](quint64, const QVector<GitBranchEntry>& b, const GitWorkflowOpResult&) { listedBranches = b; });
    QVERIFY(waitForOp(svc, svc.listBranches(tmp.path(), false), &res));
    QVERIFY(res.ok);
    QVERIFY(listedBranches.size() >= 2);

    QVERIFY(waitForOp(svc, svc.switchBranch(tmp.path(), QStringLiteral("feat-one")), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(waitForOp(svc, svc.renameBranch(tmp.path(), QStringLiteral("feat-one"), QStringLiteral("feat-renamed")), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    // Commit a non-conflicting file on feat-renamed, switch back to main, merge --no-ff, and delete branch.
    QVERIFY(writeTextFile(QDir(tmp.path()).filePath(QStringLiteral("beta.txt")), "beta content\n"));
    QVERIFY(waitForOp(svc, svc.stagePaths(tmp.path(), {QStringLiteral("beta.txt")}), &res));
    QVERIFY(res.ok);
    QVERIFY(runGitSync(tmp.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("add beta")}));

    QVERIFY(waitForOp(svc, svc.switchBranch(tmp.path(), QStringLiteral("main")), &res));
    QVERIFY(res.ok);
    QVERIFY(waitForOp(svc, svc.mergeRef(tmp.path(), QStringLiteral("feat-renamed"), GitMergeMode::NoFastForward), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(QFileInfo::exists(QDir(tmp.path()).filePath(QStringLiteral("beta.txt"))));

    QVERIFY(waitForOp(svc, svc.deleteBranch(tmp.path(), QStringLiteral("feat-renamed"), false), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    // Create a genuine merge conflict and abort cleanly.
    QVERIFY(waitForOp(svc, svc.switchBranch(tmp.path(), QStringLiteral("conflict-branch"), true), &res));
    QVERIFY(res.ok);
    QVERIFY(writeTextFile(QDir(tmp.path()).filePath(QStringLiteral("alpha.txt")), "conflict from branch\n"));
    QVERIFY(runGitSync(tmp.path(), {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("branch edit")}));

    QVERIFY(waitForOp(svc, svc.switchBranch(tmp.path(), QStringLiteral("main")), &res));
    QVERIFY(res.ok);
    QVERIFY(writeTextFile(QDir(tmp.path()).filePath(QStringLiteral("alpha.txt")), "conflict from main\n"));
    QVERIFY(runGitSync(tmp.path(), {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("main edit")}));

    QVERIFY(waitForOp(svc, svc.mergeRef(tmp.path(), QStringLiteral("conflict-branch"), GitMergeMode::Default), &res));
    QVERIFY2(!res.ok, "Conflicting merge must fail");
    QVERIFY(waitForOp(svc, svc.mergeAbort(tmp.path()), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QCOMPARE(readTextFile(QDir(tmp.path()).filePath(QStringLiteral("alpha.txt"))), QByteArray("conflict from main\n"));
  }

  void testTagsDescribeRestoreResetRemotesAndGrep() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) QSKIP("git not available");

    QTemporaryDir tmp;
    QTemporaryDir bareRemote;
    QVERIFY(tmp.isValid() && bareRemote.isValid());
    QVERIFY(initSeedRepo(tmp.path()));
    QVERIFY(runGitSync(bareRemote.path(), {QStringLiteral("init"), QStringLiteral("--bare")}));

    GitWorkflowService svc;
    GitWorkflowOpResult res;

    // Tags: lightweight + annotated + list + describe + delete.
    QVERIFY(waitForOp(svc, svc.createTag(tmp.path(), QStringLiteral("v0.1.0"), QString(), false), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(waitForOp(svc, svc.createTag(tmp.path(), QStringLiteral("v0.2.0"), QStringLiteral("HEAD"),
                                         true, QStringLiteral("Release 0.2.0")),
                      &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    QVector<GitTagEntry> tags;
    QObject::connect(&svc, &GitWorkflowService::tagsListed, &svc,
                     [&](quint64, const QVector<GitTagEntry>& t, const GitWorkflowOpResult&) { tags = t; });
    QVERIFY(waitForOp(svc, svc.listTags(tmp.path()), &res));
    QVERIFY(res.ok);
    QCOMPARE(tags.size(), 2);

    QString described;
    QObject::connect(&svc, &GitWorkflowService::describeReady, &svc,
                     [&](quint64, const QString& d, const GitWorkflowOpResult&) { described = d; });
    QVERIFY(waitForOp(svc, svc.describeRef(tmp.path(), QStringLiteral("HEAD")), &res));
    QVERIFY(res.ok);
    QVERIFY(described.contains(QStringLiteral("v0.")));

    QVERIFY(waitForOp(svc, svc.deleteTag(tmp.path(), QStringLiteral("v0.1.0")), &res));
    QVERIFY(res.ok);

    // Restore (--worktree and --staged) and reset --soft.
    const QString alphaPath = QDir(tmp.path()).filePath(QStringLiteral("alpha.txt"));
    QVERIFY(writeTextFile(alphaPath, "dirty worktree\n"));
    QVERIFY(waitForOp(svc, svc.restorePaths(tmp.path(), {QStringLiteral("alpha.txt")}, false, true), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(readTextFile(alphaPath).contains("needle_token"));

    QVERIFY(writeTextFile(alphaPath, "staged edit\nneedle_token\n"));
    QVERIFY(waitForOp(svc, svc.stagePaths(tmp.path(), {QStringLiteral("alpha.txt")}), &res));
    QVERIFY(res.ok);
    QVERIFY(waitForOp(svc, svc.restorePaths(tmp.path(), {QStringLiteral("alpha.txt")}, true, false), &res));
    QVERIFY(res.ok);
    QVERIFY(runGitSync(tmp.path(), {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("second commit")}));

    QString revBeforeReset;
    QVERIFY(runGitSync(tmp.path(), {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, &revBeforeReset));
    QVERIFY(waitForOp(svc, svc.resetToRef(tmp.path(), QStringLiteral("HEAD~1"), GitResetMode::Soft), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QString revAfterReset;
    QVERIFY(runGitSync(tmp.path(), {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, &revAfterReset));
    QVERIFY(revAfterReset != revBeforeReset);
    QVERIFY(readTextFile(alphaPath).contains("staged edit"));

    // Remotes CRUD + push/fetch against local bare repo.
    QVERIFY(waitForOp(svc, svc.addRemote(tmp.path(), QStringLiteral("upstream"), bareRemote.path()), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    QVector<GitRemoteEntry> remotes;
    QObject::connect(&svc, &GitWorkflowService::remotesListed, &svc,
                     [&](quint64, const QVector<GitRemoteEntry>& r, const GitWorkflowOpResult&) { remotes = r; });
    QVERIFY(waitForOp(svc, svc.listRemotes(tmp.path()), &res));
    QVERIFY(res.ok);
    QCOMPARE(remotes.size(), 1);
    QCOMPARE(remotes[0].name, QStringLiteral("upstream"));

    QVERIFY(waitForOp(svc, svc.renameRemote(tmp.path(), QStringLiteral("upstream"), QStringLiteral("origin")), &res));
    QVERIFY(res.ok);
    QVERIFY(waitForOp(svc, svc.setRemoteUrl(tmp.path(), QStringLiteral("origin"), bareRemote.path()), &res));
    QVERIFY(res.ok);
    QVERIFY(waitForOp(svc, svc.pushRemote(tmp.path(), QStringLiteral("origin"), QStringLiteral("main"), true), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(waitForOp(svc, svc.fetchRemote(tmp.path(), QStringLiteral("origin"), false, true, true), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(waitForOp(svc, svc.removeRemote(tmp.path(), QStringLiteral("origin")), &res));
    QVERIFY(res.ok);

    // Inspection: shortlog + grep.
    QVector<GitShortlogEntry> shortlog;
    QObject::connect(&svc, &GitWorkflowService::shortlogReady, &svc,
                     [&](quint64, const QVector<GitShortlogEntry>& s, const GitWorkflowOpResult&) { shortlog = s; });
    QVERIFY(waitForOp(svc, svc.shortlogSummary(tmp.path(), QStringLiteral("HEAD")), &res));
    QVERIFY(res.ok);
    QCOMPARE(shortlog.size(), 1);
    QCOMPARE(shortlog[0].author, QStringLiteral("Workflow Tester"));

    QVector<GitGrepMatch> matches;
    QObject::connect(&svc, &GitWorkflowService::grepResultsReady, &svc,
                     [&](quint64, const QVector<GitGrepMatch>& m, const GitWorkflowOpResult&) { matches = m; });
    QVERIFY(waitForOp(svc, svc.grepSearch(tmp.path(), QStringLiteral("needle_token")), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QCOMPARE(matches.size(), 1);
    QCOMPARE(matches[0].file, QStringLiteral("alpha.txt"));
  }
};

QTEST_MAIN(TestGitWorkflowService)
#include "test_git_workflow_service.moc"
