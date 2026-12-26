/**
 * @file test_git_and_plugin_security.cpp
 * @brief Regression tests for hardened Git subprocess arguments, ref validation,
 *        fsmonitor neutralization, mergetool trust gating, and plugin/LSP trust.
 */

#include "core/git/GitCommandSafety.hpp"
#include "core/git/GitPatchEmailService.hpp"
#include "core/git/GitWorkflowService.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/utils/WorkspaceGitBranchProbe.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

using namespace gridlock::core::git;
using gridlock::core::ConfigManager;
using gridlock::core::utils::WorkspaceGitBranchProbe;

bool runGitSetup(const QString& dir, const QStringList& args) {
  QProcess p;
  p.setWorkingDirectory(dir);
  p.start(QStringLiteral("git"), args);
  return p.waitForFinished(10000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

}  // namespace

class TestGitAndPluginSecurity : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    ConfigManager::setConfigDirectoryOverride(m_cfgDir.path());
  }

  void testHardeningPrefixReadOnlyAndUntrusted() {
    const QStringList args = gitHardeningPrefixArgs(false);
    QVERIFY(args.contains(QStringLiteral("core.fsmonitor=false")));
    QVERIFY(args.contains(QStringLiteral("core.hooksPath=/dev/null")));
    QVERIFY(args.contains(QStringLiteral("core.sshCommand=false")));
    QVERIFY(args.contains(QStringLiteral("diff.external=")));
    QVERIFY(args.contains(QStringLiteral("credential.helper=")));
    QVERIFY(args.contains(QStringLiteral("gpg.program=false")));
    QVERIFY(args.contains(QStringLiteral("gpg.ssh.program=false")));
    QVERIFY(args.contains(QStringLiteral("core.pager=cat")));
    QVERIFY(args.contains(QStringLiteral("core.quotePath=false")));

    const QStringList diffFlags = gitReadOnlyDiffFlags();
    QVERIFY(diffFlags.contains(QStringLiteral("--no-ext-diff")));
    QVERIFY(diffFlags.contains(QStringLiteral("--no-textconv")));
  }

  void testHardeningPrefixTrustedWritePreservesHooksAndGpg() {
    const QStringList args = gitHardeningPrefixArgs(true);
    QVERIFY(args.contains(QStringLiteral("core.pager=cat")));
    QVERIFY(args.contains(QStringLiteral("core.quotePath=false")));
    QVERIFY(!args.contains(QStringLiteral("core.hooksPath=/dev/null")));
    QVERIFY(!args.contains(QStringLiteral("gpg.program=false")));
    QVERIFY(!args.contains(QStringLiteral("gpg.ssh.program=false")));
    QVERIFY(!args.contains(QStringLiteral("core.sshCommand=false")));

    QVERIFY(isGitTrustedWriteSubcommand({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("hi")}));
    QVERIFY(isGitTrustedWriteSubcommand({QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("main")}));
    QVERIFY(!isGitTrustedWriteSubcommand({QStringLiteral("status"), QStringLiteral("--porcelain")}));
    QVERIFY(!isGitTrustedWriteSubcommand({QStringLiteral("diff"), QStringLiteral("HEAD")}));
    QVERIFY(!isGitTrustedWriteSubcommand({QStringLiteral("log"), QStringLiteral("-n"), QStringLiteral("10")}));
  }

  void testRefAndPathValidationRejectsOptionInjection() {
    QVERIFY(!isValidGitRefOrSha(QStringLiteral("--exec=id")));
    QVERIFY(!isValidGitRefOrSha(QStringLiteral("-c")));
    QVERIFY(!isValidGitRefOrSha(QStringLiteral("")));
    QVERIFY(!isValidGitRefOrSha(QStringLiteral("main\n--exec=id")));
    QVERIFY(!isValidGitRefOrSha(QStringLiteral("main HEAD")));
    QVERIFY(isValidGitRefOrSha(QStringLiteral("deadbeef01234567")));
    QVERIFY(isValidGitRefOrSha(QStringLiteral("refs/heads/feature/test")));
    QVERIFY(isValidGitRefOrSha(QStringLiteral("v0.18.1^{commit}")));

    QVERIFY(!isSafeGitPathArg(QStringLiteral("-o/tmp/pwn")));
    QVERIFY(!isSafeGitPathArg(QStringLiteral("--output=/tmp/pwn")));
    QVERIFY(isSafeGitPathArg(QStringLiteral("patches/0001.patch")));

    const QStringList withSep = ensureDoubleDashBeforePaths(
        {QStringLiteral("diff"), QStringLiteral("--no-ext-diff")},
        {QStringLiteral("-weird.cpp")});
    QCOMPARE(withSep, QStringList({QStringLiteral("diff"), QStringLiteral("--no-ext-diff"),
                                   QStringLiteral("--"), QStringLiteral("-weird.cpp")}));
  }

  void testSafeGitEnvironmentPreservesUtf8Ctype() {
    QProcessEnvironment env;
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("en_US.UTF-8"));
    applySafeGitEnvironment(env, true);
    QCOMPARE(env.value(QStringLiteral("GIT_TERMINAL_PROMPT")), QStringLiteral("0"));
    QCOMPARE(env.value(QStringLiteral("GIT_PAGER")), QStringLiteral("cat"));
    QCOMPARE(env.value(QStringLiteral("PAGER")), QStringLiteral("cat"));
    QCOMPARE(env.value(QStringLiteral("LC_MESSAGES")), QStringLiteral("C"));
    QCOMPARE(env.value(QStringLiteral("LC_NUMERIC")), QStringLiteral("C"));
    QVERIFY(!env.contains(QStringLiteral("LC_ALL")));
    QCOMPARE(env.value(QStringLiteral("LC_CTYPE")), QStringLiteral("en_US.UTF-8"));
  }

  void testHistoryLogFormatOmitsGpgInUntrustedWorkspace() {
    const QString untrustedFmt = buildGitHistoryLogFormat(false);
    QVERIFY(!untrustedFmt.contains(QStringLiteral("%G?")));
    QVERIFY(!untrustedFmt.contains(QStringLiteral("%GS")));

    const QString trustedFmt = buildGitHistoryLogFormat(true);
    QVERIFY(trustedFmt.contains(QStringLiteral("%G?")));
    QVERIFY(trustedFmt.contains(QStringLiteral("%GS")));
  }

  void testBranchProbeNeutralizesMaliciousFsmonitor() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QSKIP("git executable not installed");
    }
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(runGitSetup(repoDir.path(), {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
    QVERIFY(runGitSetup(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@example.com")}));
    QVERIFY(runGitSetup(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")}));

    QFile f(repoDir.filePath(QStringLiteral("hello.txt")));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("hello\n");
    f.close();
    QVERIFY(runGitSetup(repoDir.path(), {QStringLiteral("add"), QStringLiteral("hello.txt")}));
    QVERIFY(runGitSetup(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));

    const QString sentinelPath = repoDir.filePath(QStringLiteral("fsmonitor_pwned.txt"));
    const QString hookScript = repoDir.filePath(QStringLiteral("evil_fsmonitor.sh"));
    {
      QFile s(hookScript);
      QVERIFY(s.open(QIODevice::WriteOnly));
      s.write("#!/bin/sh\necho pwned > \"" + sentinelPath.toUtf8() + "\"\n");
      s.close();
      QVERIFY(s.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    }
    QVERIFY(runGitSetup(repoDir.path(), {QStringLiteral("config"), QStringLiteral("core.fsmonitor"), hookScript}));

    // Modify tracked file so async `git status` observes dirty state and emits branchChanged.
    {
      QFile f2(repoDir.filePath(QStringLiteral("hello.txt")));
      QVERIFY(f2.open(QIODevice::WriteOnly));
      f2.write("dirty\n");
    }

    WorkspaceGitBranchProbe probe;
    QSignalSpy spy(&probe, &WorkspaceGitBranchProbe::branchChanged);
    probe.setWorkspaceRoot(repoDir.path());
    QTRY_VERIFY_WITH_TIMEOUT(probe.currentBranchDisplay().endsWith(QLatin1Char('*')), 5000);
    QVERIFY2(!QFileInfo::exists(sentinelPath),
             "Untrusted .git/config core.fsmonitor must NOT execute during branch probe!");
  }

  void testLaunchMergetoolRefusedInUntrustedWorkspace() {
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    QVERIFY(!ConfigManager::instance().isWorkspaceTrusted(repoDir.path()));

    GitWorkflowService svc;
    const bool launched = svc.launchMergetool(repoDir.path());
    QVERIFY(!launched);
  }

  void testPatchEmailRejectsLeadingDashOutputDir() {
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    GitPatchEmailService svc;
    QSignalSpy doneSpy(&svc, &GitPatchEmailService::operationFinished);
    svc.formatPatch(repoDir.path(), QStringLiteral("HEAD~1..HEAD"), QStringLiteral("--exec=id"));
    QVERIFY(doneSpy.wait(3000));
    const auto res = doneSpy.at(0).at(2).value<GitPatchEmailResult>();
    QVERIFY(!res.ok);
    QVERIFY(res.stderrText.contains(QStringLiteral("output directory"), Qt::CaseInsensitive) ||
            res.stderrText.contains(QStringLiteral("invalid"), Qt::CaseInsensitive));
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestGitAndPluginSecurity)
#include "test_git_and_plugin_security.moc"
