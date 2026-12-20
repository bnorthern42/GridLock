/**
 * @file test_git_setup_config_service.cpp
 * @brief Headless QTemporaryDir unit tests for GitSetupConfigService (init, clone, config, aliases, credentials, bugreport, help).
 */

#include "../../src/core/git/GitSetupConfigService.hpp"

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

bool runGitSync(const QString& dir, const QStringList& args) {
  QProcess p;
  p.setWorkingDirectory(dir);
  p.start(QStringLiteral("git"), args);
  return p.waitForFinished(10000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

template <typename SignalSpyT>
bool waitForSpy(SignalSpyT& spy, int targetCount = 1, int timeoutMs = 15000) {
  QTimer timer;
  timer.setSingleShot(true);
  timer.start(timeoutMs);
  while (timer.isActive() && spy.count() < targetCount) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
  }
  return spy.count() >= targetCount;
}

}  // namespace

class TestGitSetupConfigService final : public QObject {
  Q_OBJECT

 private slots:
  void testValidatorsAndParsers() {
    QVERIFY(GitSetupConfigService::isSafeConfigKey(QStringLiteral("user.name")));
    QVERIFY(GitSetupConfigService::isSafeConfigKey(QStringLiteral("remote.origin.url")));
    QVERIFY(!GitSetupConfigService::isSafeConfigKey(QStringLiteral("--evil")));
    QVERIFY(!GitSetupConfigService::isSafeConfigKey(QStringLiteral("no_dot")));

    QVERIFY(GitSetupConfigService::isSafeAliasName(QStringLiteral("st")));
    QVERIFY(GitSetupConfigService::isSafeAliasName(QStringLiteral("lg-short")));
    QVERIFY(!GitSetupConfigService::isSafeAliasName(QStringLiteral("-bad")));
    QVERIFY(!GitSetupConfigService::isSafeAliasName(QStringLiteral("a b")));

    QVERIFY(GitSetupConfigService::isSafeBranchName(QStringLiteral("main")));
    QVERIFY(GitSetupConfigService::isSafeBranchName(QStringLiteral("release/v0.18")));
    QVERIFY(!GitSetupConfigService::isSafeBranchName(QStringLiteral("bad..name")));
    QVERIFY(!GitSetupConfigService::isSafeBranchName(QStringLiteral("--flag")));

    QVERIFY(GitSetupConfigService::isSafeHelpTopic(QStringLiteral("config")));
    QVERIFY(!GitSetupConfigService::isSafeHelpTopic(QStringLiteral("--all")));

    QByteArray raw;
    raw.append("file:.git/config");
    raw.append('\0');
    raw.append("user.name\nAda Lovelace");
    raw.append('\0');
    raw.append("file:.git/config");
    raw.append('\0');
    raw.append("alias.st\nstatus -sb");
    raw.append('\0');
    raw.append("file:/etc/gitconfig");
    raw.append('\0');
    raw.append("credential.helper\ncache --timeout=900");
    raw.append('\0');

    const auto entries = GitSetupConfigService::parseNullDelimitedConfigOutput(raw);
    QCOMPARE(entries.size(), 3);
    QCOMPARE(entries[0].key, QStringLiteral("user.name"));
    QCOMPARE(entries[0].value, QStringLiteral("Ada Lovelace"));

    const auto aliases = GitSetupConfigService::extractAliases(entries);
    QCOMPARE(aliases.size(), 1);
    QCOMPARE(aliases[0].name, QStringLiteral("st"));
    QCOMPARE(aliases[0].command, QStringLiteral("status -sb"));

    const auto creds = GitSetupConfigService::extractCredentialHelpers(entries);
    QCOMPARE(creds.size(), 1);
    QCOMPARE(creds[0].key, QStringLiteral("credential.helper"));
    QCOMPARE(creds[0].helper, QStringLiteral("cache --timeout=900"));
  }

  void testInitCloneConfigAliasesCredentialsHelpAndBugReport() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not installed");
    }

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    GitSetupConfigService svc;

    // 1. Init a normal repo with custom initial branch and a bare repo.
    const QString workRepo = QDir(tmp.path()).filePath(QStringLiteral("work"));
    const QString bareRepo = QDir(tmp.path()).filePath(QStringLiteral("origin.git"));
    QSignalSpy opSpy(&svc, &GitSetupConfigService::operationFinished);
    svc.initRepo(workRepo, false, QStringLiteral("main"));
    QVERIFY(waitForSpy(opSpy, 1));
    QVERIFY(opSpy.last().at(2).value<GitSetupOpResult>().ok);
    QVERIFY(QFileInfo::exists(QDir(workRepo).filePath(QStringLiteral(".git/HEAD"))));

    svc.initRepo(bareRepo, true, QStringLiteral("main"));
    QVERIFY(waitForSpy(opSpy, 2));
    QVERIFY(opSpy.last().at(2).value<GitSetupOpResult>().ok);
    QVERIFY(QFileInfo::exists(QDir(bareRepo).filePath(QStringLiteral("HEAD"))));

    // 2. Config CRUD (--local): set, get, list, unset.
    QSignalSpy valSpy(&svc, &GitSetupConfigService::configValueReady);
    QSignalSpy listSpy(&svc, &GitSetupConfigService::configListed);

    svc.setConfig(workRepo, QStringLiteral("user.name"), QStringLiteral("GridLock Tester"), GitConfigScope::Local);
    QVERIFY(waitForSpy(opSpy, 3));
    QVERIFY(opSpy.last().at(2).value<GitSetupOpResult>().ok);

    svc.setConfig(workRepo, QStringLiteral("user.email"), QStringLiteral("tester@gridlock.local"), GitConfigScope::Local);
    QVERIFY(waitForSpy(opSpy, 4));
    QVERIFY(opSpy.last().at(2).value<GitSetupOpResult>().ok);

    svc.setConfig(workRepo, QStringLiteral("commit.gpgsign"), QStringLiteral("false"), GitConfigScope::Local);
    QVERIFY(waitForSpy(opSpy, 5));

    svc.getConfig(workRepo, QStringLiteral("user.name"), GitConfigScope::Local);
    QVERIFY(waitForSpy(valSpy, 1));
    QCOMPARE(valSpy.last().at(2).toString(), QStringLiteral("GridLock Tester"));

    svc.listConfig(workRepo, GitConfigScope::Local);
    QVERIFY(waitForSpy(listSpy, 1));
    const auto cfgEntries = listSpy.last().at(1).value<QVector<GitConfigEntry>>();
    bool foundName = false;
    for (const auto& e : cfgEntries) {
      if (e.key == QLatin1String("user.name") && e.value == QLatin1String("GridLock Tester")) foundName = true;
    }
    QVERIFY(foundName);

    svc.setConfig(workRepo, QStringLiteral("gridlock.temp"), QStringLiteral("remove-me"), GitConfigScope::Local);
    QVERIFY(waitForSpy(opSpy, 8));
    svc.unsetConfig(workRepo, QStringLiteral("gridlock.temp"), GitConfigScope::Local);
    QVERIFY(waitForSpy(opSpy, 9));
    QVERIFY(opSpy.last().at(2).value<GitSetupOpResult>().ok);

    // 3. Alias CRUD.
    QSignalSpy aliasSpy(&svc, &GitSetupConfigService::aliasesListed);
    svc.setAlias(workRepo, QStringLiteral("st"), QStringLiteral("status -sb"), GitConfigScope::Local);
    QVERIFY(waitForSpy(opSpy, 10));
    QVERIFY(opSpy.last().at(2).value<GitSetupOpResult>().ok);

    svc.listAliases(workRepo);
    QVERIFY(waitForSpy(aliasSpy, 1));
    const auto aliases = aliasSpy.last().at(1).value<QVector<GitAliasEntry>>();
    bool foundAlias = false;
    for (const auto& a : aliases) {
      if (a.name == QLatin1String("st") && a.command == QLatin1String("status -sb")) foundAlias = true;
    }
    QVERIFY(foundAlias);

    svc.unsetAlias(workRepo, QStringLiteral("st"), GitConfigScope::Local);
    QVERIFY(waitForSpy(opSpy, 12));
    QVERIFY(opSpy.last().at(2).value<GitSetupOpResult>().ok);

    // 4. Credential helper listing.
    QSignalSpy credSpy(&svc, &GitSetupConfigService::credentialHelpersListed);
    svc.setConfig(workRepo, QStringLiteral("credential.helper"), QStringLiteral("cache"), GitConfigScope::Local);
    QVERIFY(waitForSpy(opSpy, 13));
    svc.listCredentialHelpers(workRepo);
    QVERIFY(waitForSpy(credSpy, 1));
    const auto creds = credSpy.last().at(1).value<QVector<GitCredentialHelperEntry>>();
    bool foundCred = false;
    for (const auto& c : creds) {
      if (c.key == QLatin1String("credential.helper") && c.helper == QLatin1String("cache")) foundCred = true;
    }
    QVERIFY(foundCred);

    // 5. Commit & push to bare repo, then clone from bare repo with progress streaming.
    {
      QFile f(QDir(workRepo).filePath(QStringLiteral("README.md")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("# Demo\n");
      f.close();
    }
    QVERIFY(runGitSync(workRepo, {QStringLiteral("add"), QStringLiteral("README.md")}));
    QVERIFY(runGitSync(workRepo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial")}));
    QVERIFY(runGitSync(workRepo, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), bareRepo}));
    QVERIFY(runGitSync(workRepo, {QStringLiteral("push"), QStringLiteral("-u"), QStringLiteral("origin"), QStringLiteral("main")}));

    const QString clonedRepo = QDir(tmp.path()).filePath(QStringLiteral("cloned"));
    QSignalSpy progSpy(&svc, &GitSetupConfigService::cloneProgress);
    const int beforeCloneCount = opSpy.count();
    svc.cloneRepo(bareRepo, clonedRepo, QStringLiteral("main"), 0, false);
    QVERIFY(waitForSpy(opSpy, beforeCloneCount + 1));
    QVERIFY(opSpy.last().at(2).value<GitSetupOpResult>().ok);
    QVERIFY(QFileInfo::exists(QDir(clonedRepo).filePath(QStringLiteral("README.md"))));
    QVERIFY(progSpy.count() >= 1);

    // 6. Bugreport generation creates a real report file on disk.
    const QString reportDir = QDir(tmp.path()).filePath(QStringLiteral("reports"));
    QVERIFY(QDir().mkpath(reportDir));
    const int beforeReportCount = opSpy.count();
    svc.generateBugReport(workRepo, reportDir, false);
    QVERIFY(waitForSpy(opSpy, beforeReportCount + 1));
    const auto reportRes = opSpy.last().at(2).value<GitSetupOpResult>();
    QVERIFY2(reportRes.ok, qPrintable(reportRes.errorMessage));
    QVERIFY2(!reportRes.artifactPath.isEmpty() && QFileInfo::exists(reportRes.artifactPath),
             qPrintable(QStringLiteral("Expected git-bugreport artifact in %1").arg(reportDir)));

    // 7. Git help output.
    QSignalSpy helpSpy(&svc, &GitSetupConfigService::helpTextReady);
    svc.showHelp(QStringLiteral("init"));
    QVERIFY(waitForSpy(helpSpy, 1));
    QVERIFY(!helpSpy.last().at(2).toString().trimmed().isEmpty());
  }
};

QTEST_MAIN(TestGitSetupConfigService)
#include "test_git_setup_config_service.moc"
