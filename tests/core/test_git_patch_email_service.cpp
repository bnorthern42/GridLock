/**
 * @file test_git_patch_email_service.cpp
 * @brief Headless QTemporaryDir tests for GitPatchEmailService
 *        (format-patch, apply --check / --reverse, am mailbox, request-pull, send-email / imap-send checks).
 */

#include "../../src/core/git/GitPatchEmailService.hpp"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

using gridlock::core::git::GitPatchEmailResult;
using gridlock::core::git::GitPatchEmailService;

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

bool waitForOp(GitPatchEmailService& svc,
               uint64_t reqId,
               GitPatchEmailResult* outRes,
               int timeoutMs = 15000) {
  bool done = false;
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  auto conn = QObject::connect(
      &svc, &GitPatchEmailService::operationFinished, &loop,
      [&](quint64 id, const QString&, const GitPatchEmailResult& res) {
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

bool initRepoWithTwoCommits(const QString& dir) {
  if (!runGitSync(dir, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")})) {
    if (!runGitSync(dir, {QStringLiteral("init")})) return false;
    (void)runGitSync(dir, {QStringLiteral("checkout"), QStringLiteral("-b"), QStringLiteral("main")});
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("patch@gridlock.local")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Patch Tester")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")})) {
    return false;
  }
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral("notes.txt")), "base line\n")) return false;
  if (!runGitSync(dir, {QStringLiteral("add"), QStringLiteral("notes.txt")})) return false;
  if (!runGitSync(dir, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("base commit")})) {
    return false;
  }
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral("notes.txt")), "base line\nfeature patch line\n")) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("add feature line")})) {
    return false;
  }
  return true;
}

}  // namespace

class TestGitPatchEmailService final : public QObject {
  Q_OBJECT

 private slots:
  void testValidatorsAndParsers() {
    QVERIFY(GitPatchEmailService::isSafeFormatRange(QStringLiteral("-1")));
    QVERIFY(GitPatchEmailService::isSafeFormatRange(QStringLiteral("HEAD~2..HEAD")));
    QVERIFY(!GitPatchEmailService::isSafeFormatRange(QStringLiteral("--exec=evil")));
    QVERIFY(GitPatchEmailService::isSafeEmailAddress(QStringLiteral("dev@example.org")));
    QVERIFY(GitPatchEmailService::isSafeEmailAddress(QStringLiteral("Ada <ada@example.org>")));
    QVERIFY(!GitPatchEmailService::isSafeEmailAddress(QStringLiteral("-flag@example.org")));
    QVERIFY(!GitPatchEmailService::isSafeEmailAddress(QStringLiteral("not-an-email")));
    QVERIFY(GitPatchEmailService::isSafeSubjectPrefix(QStringLiteral("RFC PATCH")));
    QVERIFY(!GitPatchEmailService::isSafeSubjectPrefix(QStringLiteral("-bad")));
    QVERIFY(GitPatchEmailService::isSafeUrl(QStringLiteral("https://example.org/repo.git")));
    QVERIFY(!GitPatchEmailService::isSafeUrl(QStringLiteral("--upload-pack=sh")));
    QVERIFY(GitPatchEmailService::isMissingHelperStderr(
        QStringLiteral("git: 'send-email' is not a git command. See 'git --help'.")));

    const QStringList parsed = GitPatchEmailService::parseGeneratedPatchList(
        QStringLiteral("/tmp/0000-cover-letter.patch\n/tmp/0001-add-feature.patch\n"));
    QCOMPARE(parsed.size(), 2);
    QCOMPARE(parsed[1], QStringLiteral("/tmp/0001-add-feature.patch"));
  }

  void testFormatPatchApplyCheckReverseAndAmMailbox() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) QSKIP("git not available");

    QTemporaryDir srcRepo;
    QTemporaryDir patchOut;
    QTemporaryDir dstRepo;
    QVERIFY(srcRepo.isValid() && patchOut.isValid() && dstRepo.isValid());
    QVERIFY(initRepoWithTwoCommits(srcRepo.path()));

    GitPatchEmailService svc;
    GitPatchEmailResult res;

    // 1. format-patch with reroll v2, subject prefix, and cover letter.
    QStringList generated;
    QObject::connect(&svc, &GitPatchEmailService::patchFormatted, &svc,
                     [&](quint64, const QStringList& files, const GitPatchEmailResult&) {
                       generated = files;
                     });
    QVERIFY(waitForOp(svc, svc.formatPatch(srcRepo.path(), QStringLiteral("-1"), patchOut.path(),
                                           true, 2, QStringLiteral("RFC PATCH")),
                      &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QCOMPARE(generated.size(), 2);  // cover letter + 1 commit patch
    QString commitPatch;
    for (const QString& p : generated) {
      QVERIFY(QFileInfo::exists(p));
      if (!QFileInfo(p).fileName().contains(QStringLiteral("cover-letter"))) commitPatch = p;
    }
    QVERIFY(!commitPatch.isEmpty());
    QVERIFY(readTextFile(commitPatch).contains("[RFC PATCH v2"));

    // 2. Clone srcRepo at HEAD~1 into dstRepo to test apply --check, apply, apply --reverse, and git am.
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("clone"), srcRepo.path(), QStringLiteral(".")}));
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("dst@gridlock.local")}));
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Dst Tester")}));
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("reset"), QStringLiteral("--hard"), QStringLiteral("HEAD~1")}));

    // apply --check
    QVERIFY(waitForOp(svc, svc.applyPatch(dstRepo.path(), commitPatch, true, false, false, false), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(!readTextFile(QDir(dstRepo.path()).filePath(QStringLiteral("notes.txt"))).contains("feature patch line"));

    // real apply
    QVERIFY(waitForOp(svc, svc.applyPatch(dstRepo.path(), commitPatch, false, false, false, false), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(readTextFile(QDir(dstRepo.path()).filePath(QStringLiteral("notes.txt"))).contains("feature patch line"));

    // apply --reverse
    QVERIFY(waitForOp(svc, svc.applyPatch(dstRepo.path(), commitPatch, false, false, true, false), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(!readTextFile(QDir(dstRepo.path()).filePath(QStringLiteral("notes.txt"))).contains("feature patch line"));

    // git am (--3way --signoff)
    QVERIFY(waitForOp(svc, svc.applyMailbox(dstRepo.path(), {commitPatch}, true, true), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(readTextFile(QDir(dstRepo.path()).filePath(QStringLiteral("notes.txt"))).contains("feature patch line"));
    QString lastCommitBody;
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--pretty=%B")},
                       &lastCommitBody));
    QVERIFY(lastCommitBody.contains(QStringLiteral("Signed-off-by:")));
  }

  void testRequestPullAndAvailabilityChecks() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) QSKIP("git not available");

    QTemporaryDir srcRepo;
    QTemporaryDir barePub;
    QVERIFY(srcRepo.isValid() && barePub.isValid());
    QVERIFY(initRepoWithTwoCommits(srcRepo.path()));
    QVERIFY(runGitSync(barePub.path(), {QStringLiteral("init"), QStringLiteral("--bare")}));
    QVERIFY(runGitSync(srcRepo.path(), {QStringLiteral("push"), barePub.path(), QStringLiteral("main")}));

    GitPatchEmailService svc;
    GitPatchEmailResult res;

    QString summary;
    QObject::connect(&svc, &GitPatchEmailService::pullRequestReady, &svc,
                     [&](quint64, const QString& txt, const GitPatchEmailResult&) { summary = txt; });
    QVERIFY(waitForOp(svc, svc.requestPull(srcRepo.path(), QStringLiteral("HEAD~1"), barePub.path(),
                                           QStringLiteral("main")),
                      &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(summary.contains(barePub.path()));
    QVERIFY(summary.contains(QStringLiteral("add feature line")));
    QVERIFY(summary.contains(QStringLiteral("notes.txt")));

    // Availability checks must complete cleanly without crashing regardless of whether helpers are installed.
    bool gotSendCheck = false;
    QObject::connect(&svc, &GitPatchEmailService::sendEmailAvailabilityReady, &svc,
                     [&](quint64, bool, bool, const QString&, const GitPatchEmailResult&) {
                       gotSendCheck = true;
                     });
    QVERIFY(waitForOp(svc, svc.checkSendEmailAvailability(srcRepo.path()), &res));
    QVERIFY(gotSendCheck);

    bool gotImapCheck = false;
    QObject::connect(&svc, &GitPatchEmailService::imapSendAvailabilityReady, &svc,
                     [&](quint64, bool, const QString&, const GitPatchEmailResult&) {
                       gotImapCheck = true;
                     });
    QVERIFY(waitForOp(svc, svc.imapSendCheck(srcRepo.path()), &res));
    QVERIFY(gotImapCheck);

    // sendEmail rejects invalid email addresses cleanly before spawning git.
    const QString dummyPatch = QDir(srcRepo.path()).filePath(QStringLiteral("notes.txt"));
    QVERIFY(waitForOp(svc, svc.sendEmail(srcRepo.path(), {dummyPatch}, {QStringLiteral("bad-addr")}, {}, true),
                      &res));
    QVERIFY(!res.ok);
    QVERIFY(res.errorMessage.contains(QStringLiteral("Invalid To address")));
  }
};

QTEST_MAIN(TestGitPatchEmailService)
#include "test_git_patch_email_service.moc"
