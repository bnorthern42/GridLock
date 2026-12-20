/**
 * @file test_git_admin_service.cpp
 * @brief Headless QTemporaryDir tests for GitAdminService
 *        (clean preview, count-objects, fsck, commit-graph, replace refs, sparse-checkout, filter-branch notice).
 */

#include "../../src/core/git/GitAdminService.hpp"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

using gridlock::core::git::GitAdminOpResult;
using gridlock::core::git::GitAdminService;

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
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

bool waitForOp(GitAdminService& svc,
               uint64_t reqId,
               GitAdminOpResult* outRes,
               int timeoutMs = 15000) {
  bool done = false;
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  auto conn = QObject::connect(
      &svc, &GitAdminService::operationFinished, &loop,
      [&](quint64 id, const QString&, const GitAdminOpResult& res) {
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

bool initRepo(const QString& dir) {
  if (!runGitSync(dir, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")})) {
    if (!runGitSync(dir, {QStringLiteral("init")})) return false;
    (void)runGitSync(dir, {QStringLiteral("checkout"), QStringLiteral("-b"), QStringLiteral("main")});
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("admin@gridlock.local")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Admin Tester")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")})) {
    return false;
  }
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral("src/app.cpp")), "int main(){return 0;}\n")) return false;
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral("docs/readme.txt")), "doc\n")) return false;
  if (!runGitSync(dir, {QStringLiteral("add"), QStringLiteral("src/app.cpp"), QStringLiteral("docs/readme.txt")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("first commit")})) {
    return false;
  }
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral("src/app.cpp")), "int main(){return 1;}\n")) return false;
  return runGitSync(dir, {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("second commit")});
}

}  // namespace

class TestGitAdminService final : public QObject {
  Q_OBJECT

 private slots:
  void testValidatorsAndParsers() {
    QVERIFY(GitAdminService::isSafeObjectSpec(QStringLiteral("HEAD~1")));
    QVERIFY(!GitAdminService::isSafeObjectSpec(QStringLiteral("--evil")));
    QVERIFY(GitAdminService::isAllowedMaintenanceTask(QString()));
    QVERIFY(GitAdminService::isAllowedMaintenanceTask(QStringLiteral("commit-graph")));
    QVERIFY(!GitAdminService::isAllowedMaintenanceTask(QStringLiteral("rm -rf")));

    const QStringList cleaned = GitAdminService::parseCleanPreviewPaths(
        QStringLiteral("Would remove untracked.tmp\nWould remove scratch/\n"));
    QCOMPARE(cleaned.size(), 2);
    QCOMPARE(cleaned[0], QStringLiteral("untracked.tmp"));
    QCOMPARE(cleaned[1], QStringLiteral("scratch/"));

    const auto stats = GitAdminService::parseCountObjectsOutput(
        QStringLiteral("count: 7\nsize: 28.00 KiB\nin-pack: 0\npacks: 0\n"));
    QCOMPARE(stats.value(QStringLiteral("count")), QStringLiteral("7"));
    QCOMPARE(stats.value(QStringLiteral("size")), QStringLiteral("28.00 KiB"));
  }

  void testCleanPreviewCountObjectsFsckCommitGraphReplaceAndSparse() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) QSKIP("git not available");

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QVERIFY(initRepo(tmp.path()));

    GitAdminService svc;
    GitAdminOpResult res;

    // 1. previewClean must report untracked files WITHOUT deleting them.
    const QString scratchFile = QDir(tmp.path()).filePath(QStringLiteral("scratch.tmp"));
    QVERIFY(writeTextFile(scratchFile, "temp data\n"));
    QStringList previewPaths;
    QObject::connect(&svc, &GitAdminService::cleanPreviewReady, &svc,
                     [&](quint64, const QStringList& paths, const GitAdminOpResult&) {
                       previewPaths = paths;
                     });
    QVERIFY(waitForOp(svc, svc.previewClean(tmp.path(), true, false), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(previewPaths.contains(QStringLiteral("scratch.tmp")));
    QVERIFY2(QFileInfo::exists(scratchFile), "previewClean must never delete files");

    // 2. count-objects and fsck.
    QMap<QString, QString> stats;
    QObject::connect(&svc, &GitAdminService::objectStatsReady, &svc,
                     [&](quint64, const QMap<QString, QString>& s, const GitAdminOpResult&) {
                       stats = s;
                     });
    QVERIFY(waitForOp(svc, svc.countObjects(tmp.path()), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(stats.contains(QStringLiteral("count")));

    QVERIFY(waitForOp(svc, svc.runFsck(tmp.path(), true, true), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    // 3. commit-graph write + verify.
    QVERIFY(waitForOp(svc, svc.commitGraphWrite(tmp.path(), true), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(waitForOp(svc, svc.commitGraphVerify(tmp.path()), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    // 4. replace create / list / delete.
    QString firstHash;
    QString secondHash;
    QVERIFY(runGitSync(tmp.path(), {QStringLiteral("rev-parse"), QStringLiteral("HEAD~1")}, &firstHash));
    QVERIFY(runGitSync(tmp.path(), {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, &secondHash));

    QVERIFY(waitForOp(svc, svc.createReplace(tmp.path(), firstHash, secondHash, false), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    QStringList replaceRefs;
    QObject::connect(&svc, &GitAdminService::replaceRefsListed, &svc,
                     [&](quint64, const QStringList& refs, const GitAdminOpResult&) {
                       replaceRefs = refs;
                     });
    QVERIFY(waitForOp(svc, svc.listReplaceRefs(tmp.path()), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(replaceRefs.contains(firstHash));

    QVERIFY(waitForOp(svc, svc.deleteReplace(tmp.path(), firstHash), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(waitForOp(svc, svc.listReplaceRefs(tmp.path()), &res));
    QVERIFY(res.ok);
    QVERIFY(!replaceRefs.contains(firstHash));

    // 5. sparse-checkout init / set / list / disable.
    QVERIFY(waitForOp(svc, svc.sparseCheckoutInit(tmp.path(), true), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(waitForOp(svc, svc.sparseCheckoutSet(tmp.path(), {QStringLiteral("src")}, true), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    QStringList sparsePatterns;
    QObject::connect(&svc, &GitAdminService::sparseCheckoutListed, &svc,
                     [&](quint64, const QStringList& p, const GitAdminOpResult&) {
                       sparsePatterns = p;
                     });
    QVERIFY(waitForOp(svc, svc.sparseCheckoutList(tmp.path()), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(sparsePatterns.contains(QStringLiteral("src")));

    QVERIFY(waitForOp(svc, svc.sparseCheckoutDisable(tmp.path()), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));

    // 6. Read-only filter-branch deprecation advisory.
    QString advisory;
    QObject::connect(&svc, &GitAdminService::filterBranchAdvisoryReady, &svc,
                     [&](quint64, bool, const QString& text, const GitAdminOpResult&) {
                       advisory = text;
                     });
    QVERIFY(waitForOp(svc, svc.filterBranchAdvisory(tmp.path()), &res));
    QVERIFY(res.ok);
    QVERIFY(advisory.contains(QStringLiteral("filter-repo")));
  }
};

QTEST_MAIN(TestGitAdminService)
#include "test_git_admin_service.moc"
