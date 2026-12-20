/**
 * @file test_git_plumbing_service.cpp
 * @brief Headless QTemporaryDir tests for GitPlumbingService:
 *        catFile, checkIgnore, checkAttr, forEachRef, lsTree, revParse,
 *        dynamic command discovery, and safe zero-shell argument splitting.
 */

#include "../../src/core/git/GitPlumbingService.hpp"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

using gridlock::core::git::GitCatFileMode;
using gridlock::core::git::GitCommandCatalogEntry;
using gridlock::core::git::GitPlumbingResult;
using gridlock::core::git::GitPlumbingService;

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

bool waitForOp(GitPlumbingService& svc,
               uint64_t reqId,
               GitPlumbingResult* outRes,
               int timeoutMs = 15000) {
  bool done = false;
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  auto conn = QObject::connect(
      &svc, &GitPlumbingService::operationFinished, &loop,
      [&](quint64 id, const QString&, const GitPlumbingResult& res) {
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
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("plumb@gridlock.local")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Plumbing Tester")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")})) {
    return false;
  }
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral(".gitignore")), "*.log\n")) return false;
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral(".gitattributes")), "*.bin binary\n")) return false;
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral("src/hello.txt")), "hello plumbing\n")) return false;
  if (!runGitSync(dir, {QStringLiteral("add"), QStringLiteral(".gitignore"), QStringLiteral(".gitattributes"),
                        QStringLiteral("src/hello.txt")})) {
    return false;
  }
  return runGitSync(dir, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("seed plumbing repo")});
}

}  // namespace

class TestGitPlumbingService final : public QObject {
  Q_OBJECT

 private slots:
  void testTokenizerAndZeroShellSafety() {
    QString err;
    const QStringList args = GitPlumbingService::tokenizeArguments(
        QStringLiteral("for-each-ref '--format=%(refname:short) %(objectname:short)' \"refs/heads\""), &err);
    QVERIFY(err.isEmpty());
    QCOMPARE(args.size(), 3);
    QCOMPARE(args[0], QStringLiteral("for-each-ref"));
    QCOMPARE(args[1], QStringLiteral("--format=%(refname:short) %(objectname:short)"));
    QCOMPARE(args[2], QStringLiteral("refs/heads"));

    // Shell metacharacters remain plain literal tokens and are never evaluated by a shell.
    const QStringList meta = GitPlumbingService::tokenizeArguments(
        QStringLiteral("rev-parse HEAD;touch_pwned $(echo_pwned)"), &err);
    QVERIFY(err.isEmpty());
    QCOMPARE(meta.size(), 3);
    QCOMPARE(meta[1], QStringLiteral("HEAD;touch_pwned"));
    QCOMPARE(meta[2], QStringLiteral("$(echo_pwned)"));

    // Unterminated quote produces a parse error cleanly.
    const QStringList bad = GitPlumbingService::tokenizeArguments(QStringLiteral("rev-parse \"unclosed"), &err);
    QVERIFY(bad.isEmpty());
    QVERIFY(!err.isEmpty());
  }

  void testPlumbingQueriesDiscoveryAndSafeRunner() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) QSKIP("git not available");

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QVERIFY(initRepo(tmp.path()));

    GitPlumbingService svc;
    GitPlumbingResult res;

    // 1. Dynamic command discovery (`git --list-cmds=main,others,plumbing`) + cache hit.
    QVector<GitCommandCatalogEntry> cmds;
    QObject::connect(&svc, &GitPlumbingService::commandsDiscovered, &svc,
                     [&](quint64, const QVector<GitCommandCatalogEntry>& c, const GitPlumbingResult&) {
                       cmds = c;
                     });
    QVERIFY(waitForOp(svc, svc.discoverCommands(tmp.path(), true), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(cmds.size() >= 30);
    bool hasCatFile = false;
    bool hasRevParse = false;
    for (const auto& entry : cmds) {
      if (entry.name == QLatin1String("cat-file")) hasCatFile = true;
      if (entry.name == QLatin1String("rev-parse")) hasRevParse = true;
    }
    QVERIFY(hasCatFile && hasRevParse);

    // 2. revParse and catFile (-t, -s, -p).
    QVERIFY(waitForOp(svc, svc.revParse(tmp.path(), QStringLiteral("HEAD")), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    const QString headHash = res.stdoutText.trimmed();
    QCOMPARE(headHash.size(), 40);

    QVERIFY(waitForOp(svc, svc.catFile(tmp.path(), headHash, GitCatFileMode::Type), &res));
    QVERIFY(res.ok);
    QCOMPARE(res.stdoutText.trimmed(), QStringLiteral("commit"));

    QVERIFY(waitForOp(svc, svc.catFile(tmp.path(), headHash, true), &res));
    QVERIFY(res.ok);
    QVERIFY(res.stdoutText.contains(QStringLiteral("seed plumbing repo")));

    // 3. checkIgnore (-v) and checkAttr.
    QVERIFY(waitForOp(svc, svc.checkIgnore(tmp.path(), {QStringLiteral("debug.log")}), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(res.stdoutText.contains(QStringLiteral(".gitignore")));
    QVERIFY(res.stdoutText.contains(QStringLiteral("debug.log")));

    QVERIFY(waitForOp(svc, svc.checkAttr(tmp.path(), QStringLiteral("--all"), {QStringLiteral("data.bin")}), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(res.stdoutText.contains(QStringLiteral("data.bin")));

    // 4. forEachRef, showRef, symbolicRef, lsTree (-r), lsFiles, revList.
    QVERIFY(waitForOp(svc, svc.forEachRef(tmp.path(), QStringLiteral("%(refname:short)")), &res));
    QVERIFY(res.ok);
    QVERIFY(res.stdoutText.contains(QStringLiteral("main")));

    QVERIFY(waitForOp(svc, svc.showRef(tmp.path()), &res));
    QVERIFY(res.ok);
    QVERIFY(res.stdoutText.contains(QStringLiteral("refs/heads/main")));

    QVERIFY(waitForOp(svc, svc.symbolicRef(tmp.path(), QStringLiteral("HEAD")), &res));
    QVERIFY(res.ok);
    QCOMPARE(res.stdoutText.trimmed(), QStringLiteral("refs/heads/main"));

    QVERIFY(waitForOp(svc, svc.lsTree(tmp.path(), QStringLiteral("HEAD"), true), &res));
    QVERIFY(res.ok);
    QVERIFY(res.stdoutText.contains(QStringLiteral("src/hello.txt")));

    QVERIFY(waitForOp(svc, svc.lsFiles(tmp.path()), &res));
    QVERIFY(res.ok);
    QVERIFY(res.stdoutText.contains(QStringLiteral("src/hello.txt")));

    // 5. Safe zero-shell custom runner: shell metacharacters MUST NOT execute a side-effect command!
    const QString marker = QDir(tmp.path()).filePath(QStringLiteral("shell_injected.txt"));
    const QString malicious =
        QStringLiteral("rev-parse HEAD;touch %1; $(touch %1)").arg(marker);
    QVERIFY(waitForOp(svc, svc.runCommandLine(tmp.path(), malicious), &res));
    QVERIFY(!res.ok);
    QVERIFY2(!QFileInfo::exists(marker), "Custom runner must never invoke a shell");

    // Clean argument-array command succeeds.
    QVERIFY(waitForOp(svc, svc.runCommandLine(tmp.path(), QStringLiteral("rev-parse --short HEAD")), &res));
    QVERIFY2(res.ok, qPrintable(res.errorMessage));
    QVERIFY(!res.stdoutText.trimmed().isEmpty());
  }
};

QTEST_MAIN(TestGitPlumbingService)
#include "test_git_plumbing_service.moc"
