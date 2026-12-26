/**
 * @file test_git_and_plugin_security.cpp
 * @brief Regression tests for hardened Git subprocess arguments, ref validation,
 *        fsmonitor neutralization, mergetool trust gating, and plugin/LSP trust.
 */

#include "core/git/GitCommandSafety.hpp"
#include "core/git/GitPatchEmailService.hpp"
#include "core/git/GitWorkflowService.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/FortlsLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginInstaller.hpp"
#include "core/plugins/PluginVerifier.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "core/plugins/loader/PluginManifestParser.hpp"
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

  void testSyncFromManifestsRefusedInUntrustedWorkspace() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    QVERIFY(!ConfigManager::instance().isWorkspaceTrusted(wsDir.path()));

    const QString gridlockDir = wsDir.filePath(QStringLiteral(".gridlock"));
    QVERIFY(QDir().mkpath(gridlockDir));
    const QString wsManifest = QDir(gridlockDir).filePath(QStringLiteral("plugins.toml"));
    {
      QFile f(wsManifest);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("[[plugins]]\nrepo = \"https://example.invalid/org/demo.git\"\nref = \"main\"\n");
    }

    ConfigManager::instance().setWorkspace(wsDir.path());
    gridlock::core::plugins::PluginInstaller installer;
    QSignalSpy doneSpy(&installer, &gridlock::core::plugins::PluginInstaller::installFinished);
    const bool started = installer.syncFromManifests(
        QString(), wsManifest, gridlock::core::plugins::PluginScope::Workspace);
    QVERIFY(!started);
    QCOMPARE(doneSpy.count(), 1);
    const auto buildRes = doneSpy.at(0).at(0).value<gridlock::core::plugins::PluginBuildResult>();
    QVERIFY(!buildRes.success);
    QVERIFY(buildRes.errors.join(QLatin1Char('\n')).contains(QStringLiteral("untrusted"), Qt::CaseInsensitive));
  }

  void testClangdAndFortlsRefuseUntrustedWorkspace() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    QVERIFY(!ConfigManager::instance().isWorkspaceTrusted(wsDir.path()));

    // Create dummy executable scripts so even if clangd/fortls aren't on PATH we prove trust blocks spawn.
    const QString sentinel = wsDir.filePath(QStringLiteral("lsp_spawned.txt"));
    const QString fakeBin = wsDir.filePath(QStringLiteral("fake_lsp.sh"));
    {
      QFile s(fakeBin);
      QVERIFY(s.open(QIODevice::WriteOnly));
      s.write("#!/bin/sh\necho ran > \"" + sentinel.toUtf8() + "\"\nexit 0\n");
      s.close();
      QVERIFY(s.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    }

    // Test FortlsLspClient refuses untrusted workspace.
    {
      gridlock::core::FortlsLspClient fortls;
      fortls.setFortlsExecutableOverride(fakeBin);
      fortls.setWorkspaceRoot(wsDir.path());
      fortls.syncDocument(wsDir.filePath(QStringLiteral("main.f90")), QStringLiteral("program p\nend program\n"));
      QTest::qWait(150);
      QVERIFY(!fortls.isRunning());
      QVERIFY2(!QFileInfo::exists(sentinel), "FortlsLspClient must NOT spawn in untrusted workspace");
    }

    // Test ClangdLspClient refuses untrusted workspace.
    {
      const QString prevClangd = ConfigManager::instance().globalClangdPath();
      ConfigManager::instance().setGlobalClangdPath(fakeBin);
      gridlock::core::ClangdLspClient clangd;
      QSignalSpy warnSpy(&clangd, &gridlock::core::ClangdLspClient::serverStatusWarning);
      clangd.setWorkspaceRoot(wsDir.path());
      const bool started = clangd.start(wsDir.path());
      QTest::qWait(150);
      ConfigManager::instance().setGlobalClangdPath(prevClangd);
      QVERIFY(!started);
      QVERIFY(!clangd.isRunning());
      QVERIFY(warnSpy.count() >= 1);
      QVERIFY2(!QFileInfo::exists(sentinel), "ClangdLspClient must NOT spawn in untrusted workspace");
    }
  }

  void testPluginVerifierStaticOnlySkipsDlopenAndRecompileDoesNotAutoTrust() {
    if (QStandardPaths::findExecutable(QStringLiteral("cc")).isEmpty()) {
      QSKIP("cc compiler not installed");
    }
    const QString incDir = gridlock::core::plugins::PluginInstaller::resolveGridLockIncludeDir();
    if (incDir.isEmpty()) {
      QSKIP("gridlock/plugin_api.h include dir not found");
    }

    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString wsPluginsDir = wsDir.filePath(QStringLiteral(".gridlock/plugins"));
    QVERIFY(QDir().mkpath(wsPluginsDir));

    const QString ctorSentinel = wsDir.filePath(QStringLiteral("ctor_ran.txt"));
    qputenv("GRIDLOCK_TEST_STATIC_VERIFY_SENTINEL", ctorSentinel.toUtf8());
    auto clearEnv = qScopeGuard([]() { qunsetenv("GRIDLOCK_TEST_STATIC_VERIFY_SENTINEL"); });

    auto writeSrc = [&](int rev) -> QString {
      const QString cPath = QDir(wsPluginsDir).filePath(QStringLiteral("ws_demo.c"));
      QFile f(cPath);
      if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return {};
      const QString code = QStringLiteral(
          "#include <stdio.h>\n"
          "#include <stdlib.h>\n"
          "#include \"gridlock/plugin_api.h\"\n"
          "__attribute__((constructor)) static void ctor(void) {\n"
          "  const char* p = getenv(\"GRIDLOCK_TEST_STATIC_VERIFY_SENTINEL\");\n"
          "  if (p && p[0]) { FILE* fp = fopen(p, \"wb\"); if (fp) { fputs(\"ran\", fp); fclose(fp); } }\n"
          "}\n"
          "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
          "    const gridlock_host_api_t* h, gridlock_plugin_descriptor_t* d) {\n"
          "  (void)h;\n"
          "  d->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
          "  d->struct_size = sizeof(*d);\n"
          "  d->plugin_id_utf8 = \"org.gridlock.test.ws_demo\";\n"
          "  d->plugin_name_utf8 = \"WS Demo\";\n"
          "  d->plugin_version_utf8 = \"1.0.%1\";\n"
          "  return GRIDLOCK_OK;\n"
          "}\n").arg(rev);
      f.write(code.toUtf8());
      return cPath;
    };

    const QString cPath = writeSrc(1);
    QVERIFY(!cPath.isEmpty());
    const QString soPath = QDir(wsPluginsDir).filePath(QStringLiteral("libws_demo.so"));
    QProcess cc;
    cc.start(QStringLiteral("cc"),
             {QStringLiteral("-std=c99"), QStringLiteral("-shared"), QStringLiteral("-fPIC"),
              QStringLiteral("-I") + incDir, cPath, QStringLiteral("-o"), soPath});
    QVERIFY(cc.waitForFinished(15000) && cc.exitCode() == 0);

    // 1. Static-only PluginVerifier must succeed without executing ELF constructors (no dlopen).
    QFile::remove(ctorSentinel);
    gridlock::core::plugins::PluginVerifyReport rep;
    QVERIFY2(gridlock::core::plugins::PluginVerifier::verifyBinary(soPath, &rep, false),
             qPrintable(rep.formatSummary()));
    QVERIFY2(!QFileInfo::exists(ctorSentinel),
             "Static-only PluginVerifier must NEVER dlopen() or run ELF constructors");

    // 2. Trust workspace + rev1 binary hash, edit .c to rev2, recompile -> rev2 MUST NOT be auto-trusted.
    ConfigManager::instance().setWorkspace(wsDir.path());
    ConfigManager::instance().trustWorkspace(wsDir.path());
    const QString canonSo = QFileInfo(soPath).canonicalFilePath();
    const QString rev1Sha = gridlock::core::plugins::PluginManifest::computeFileSha256Hex(canonSo);
    QCOMPARE(rev1Sha.size(), 64);
    ConfigManager::instance().trustWorkspacePlugin(canonSo, rev1Sha);

    QVERIFY(!writeSrc(2).isEmpty());
    QFile::remove(ctorSentinel);
    gridlock::core::plugins::PluginManager mgr(nullptr);
    const auto sum = mgr.recompileAndReloadLocalPlugins();
    QCOMPARE(sum.failedCount, 0);
    QCOMPARE(sum.recompiledCount, 1);
    const QString rev2Sha = gridlock::core::plugins::PluginManifest::computeFileSha256Hex(canonSo);
    QVERIFY(!rev2Sha.isEmpty() && rev2Sha != rev1Sha);
    QVERIFY2(!ConfigManager::instance().isWorkspacePluginTrusted(canonSo, rev2Sha),
             "Recompiled workspace plugin SHA-256 must NOT be silently auto-trusted");
    QCOMPARE(sum.loadedCount, 0);
    QVERIFY2(!QFileInfo::exists(ctorSentinel),
             "Unapproved recompiled workspace plugin must NOT be loaded automatically");
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestGitAndPluginSecurity)
#include "test_git_and_plugin_security.moc"
