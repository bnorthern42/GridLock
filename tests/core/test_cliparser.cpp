/**
 * @file test_cliparser.cpp
 * @brief Unit test fixture for command-line argument parser (CliParser).
 *
 * Verifies parsing of interactive, verbose, test-mode, tutorial-mode, and
 * headless CLI arguments, including early offscreen platform detection.
 */

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/SessionManager.hpp"
#include "../../src/core/plugins/PluginHostBridge.hpp"
#include "../../src/core/plugins/loader/PluginManager.hpp"
#include "../../src/core/utils/CliParser.hpp"
#include "../../src/core/utils/WorkspaceGitBranchProbe.hpp"
#include "../../src/core/Version.hpp"

/**
 * @class TestCliParser
 * @brief QtTest suite verifying CliParser command-line flag handling.
 */
class TestCliParser : public QObject {
    Q_OBJECT

private slots:
    /** @brief Verifies `--ranks`/`-np`, `--attach`, `--remote`, `--core`, `--session`, and `--args`. */
    void testAutomationFlagsAndValidation() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        const QString corePath = tmpDir.filePath(QStringLiteral("core.1234"));
        {
            QFile cf(corePath);
            QVERIFY(cf.open(QIODevice::WriteOnly));
            cf.write("ELF_CORE_STUB");
        }

        // Valid combined flags + `--args` passthrough (must not collide with GridLock `--verbose`).
        {
            gridlock::core::utils::CliParser parser;
            QVERIFY(parser.parse({"gridlock", "-np", "16", "--attach", "4242", "--remote", "localhost:1234",
                                  "--core", corePath, "--session", "ring_debug-01",
                                  "--args", "--verbose", "--grid", "256"}));
            QCOMPARE(parser.ranks(), 16);
            QCOMPARE(parser.attachPid(), qint64(4242));
            QCOMPARE(parser.remoteEndpoint(), QStringLiteral("localhost:1234"));
            QCOMPARE(parser.coreFilePath(), corePath);
            QCOMPARE(parser.sessionName(), QStringLiteral("ring_debug-01"));
            QVERIFY(!parser.isVerbose());
            QCOMPARE(parser.programArgs(), (QStringList{"--verbose", "--grid", "256"}));
        }
        // IPv6 remote endpoint and `--ranks` long form.
        {
            gridlock::core::utils::CliParser parser;
            QVERIFY(parser.parse({"gridlock", "--ranks", "4096", "--remote", "[::1]:5555"}));
            QCOMPARE(parser.ranks(), 4096);
            QCOMPARE(parser.remoteEndpoint(), QStringLiteral("[::1]:5555"));
        }
        // Reject out-of-bounds ranks, non-positive PID, bad remote endpoints, missing core, and session traversal.
        for (const QStringList& badArgs : {
                 QStringList{"gridlock", "--ranks", "0"},
                 QStringList{"gridlock", "--ranks", "4097"},
                 QStringList{"gridlock", "-np", "abc"},
                 QStringList{"gridlock", "--attach", "0"},
                 QStringList{"gridlock", "--attach", "-9"},
                 QStringList{"gridlock", "--remote", ":1234"},
                 QStringList{"gridlock", "--remote", "host:0"},
                 QStringList{"gridlock", "--remote", "host:70000"},
                 QStringList{"gridlock", "--core", tmpDir.filePath(QStringLiteral("missing.core"))},
                 QStringList{"gridlock", "--session", "../escape"},
                 QStringList{"gridlock", "--session", "a/b"},
                 QStringList{"gridlock", "--session", ".."}}) {
            gridlock::core::utils::CliParser parser;
            QVERIFY2(!parser.parse(badArgs), qPrintable(badArgs.join(QLatin1Char(' '))));
            QVERIFY(!parser.errorMessage().isEmpty());
        }
    }

    /** @brief Verifies rich named session snapshot round-trip persistence and path-traversal guards. */
    void testRichNamedSessionSnapshotRoundTrip() {
        QTemporaryDir wsDir;
        QVERIFY(wsDir.isValid());
        auto& sm = gridlock::core::managers::SessionManager::instance();

        // Path traversal and invalid snapshot names must be rejected.
        QVERIFY(!sm.isValidSnapshotName(QString()));
        QVERIFY(!sm.isValidSnapshotName(QStringLiteral("..")));
        QVERIFY(!sm.isValidSnapshotName(QStringLiteral("../evil")));
        QVERIFY(!sm.isValidSnapshotName(QStringLiteral("sub/name")));
        QVERIFY(sm.namedSnapshotPath(wsDir.path(), QStringLiteral("../evil")).isEmpty());

        gridlock::core::managers::SessionState out;
        out.watchedVariables = {QStringLiteral("rank"), QStringLiteral("halo[0:4]")};
        out.activeBreakpoints = {QStringLiteral("src/solver.cpp:42")};
        out.selectedRanks = {0, 3};
        out.pinnedGraphRoots = {QStringLiteral("mesh_root"), QStringLiteral("0x00404010")};
        out.targetEnvironment.insert(QStringLiteral("OMP_NUM_THREADS"), QStringLiteral("4"));
        out.targetEnvironment.insert(QStringLiteral("UCX_TLS"), QStringLiteral("sm,self"));
        out.workingDirectory = wsDir.path();
        out.targetBinary = wsDir.filePath(QStringLiteral("builddir/solver"));
        out.rankCount = 8;

        gridlock::core::managers::SessionBreakpoint bp1;
        bp1.file = QStringLiteral("src/solver.cpp");
        bp1.line = 42;
        bp1.enabled = false;
        bp1.condition = QStringLiteral("rank == 3 && iter > 10");
        bp1.ignoreCount = 5;
        bp1.rankFilter = {1, 3};
        bp1.logMessage = QStringLiteral("iter={iter} residual={res}");
        out.breakpoints.push_back(bp1);

        QVERIFY(sm.saveNamedSnapshot(wsDir.path(), QStringLiteral("halo_triage"), out));
        QCOMPARE(sm.listNamedSnapshots(wsDir.path()), QStringList{QStringLiteral("halo_triage")});

        const auto loadedOpt = sm.loadNamedSnapshot(wsDir.path(), QStringLiteral("halo_triage"));
        QVERIFY(loadedOpt.has_value());
        const auto& in = *loadedOpt;
        QCOMPARE(in.watchedVariables, out.watchedVariables);
        QCOMPARE(in.selectedRanks, out.selectedRanks);
        QCOMPARE(in.pinnedGraphRoots, out.pinnedGraphRoots);
        QCOMPARE(in.targetEnvironment, out.targetEnvironment);
        QCOMPARE(in.workingDirectory, out.workingDirectory);
        QCOMPARE(in.targetBinary, out.targetBinary);
        QCOMPARE(in.rankCount, 8);
        QCOMPARE(in.breakpoints.size(), size_t(1));
        QCOMPARE(in.breakpoints[0].file, bp1.file);
        QCOMPARE(in.breakpoints[0].line, 42);
        QCOMPARE(in.breakpoints[0].enabled, false);
        QCOMPARE(in.breakpoints[0].condition, bp1.condition);
        QCOMPARE(in.breakpoints[0].ignoreCount, 5);
        QCOMPARE(in.breakpoints[0].rankFilter, bp1.rankFilter);
        QCOMPARE(in.breakpoints[0].logMessage, bp1.logMessage);

        QVERIFY(sm.deleteNamedSnapshot(wsDir.path(), QStringLiteral("halo_triage")));
        QVERIFY(sm.listNamedSnapshots(wsDir.path()).isEmpty());
    }

    /** @brief Verifies WorkspaceGitBranchProbe resolves standard repos, worktrees, detached HEADs, live HEAD switches, and non-Git folders. */
    void testWorkspaceGitBranchProbeResolution() {
        using gridlock::core::utils::WorkspaceGitBranchProbe;

        QTemporaryDir rootTmp;
        QVERIFY(rootTmp.isValid());

        // 1. Plain non-Git directory returns empty without errors.
        const QString plainDir = rootTmp.filePath(QStringLiteral("plain_ws"));
        QVERIFY(QDir().mkpath(plainDir));
        const auto plainSnap = WorkspaceGitBranchProbe::inspectDirectory(plainDir);
        QVERIFY(!plainSnap.inGitRepo);
        QVERIFY(plainSnap.branchName.isEmpty());

        // 2. Standard .git/ directory with nested subdirectory walk-up and branch name.
        const QString repoDir = rootTmp.filePath(QStringLiteral("repo_ws"));
        const QString nestedDir = QDir(repoDir).filePath(QStringLiteral("src/core"));
        const QString gitDir = QDir(repoDir).filePath(QStringLiteral(".git"));
        QVERIFY(QDir().mkpath(nestedDir));
        QVERIFY(QDir().mkpath(QDir(gitDir).filePath(QStringLiteral("refs/heads/feature"))));
        const QString headFile = QDir(gitDir).filePath(QStringLiteral("HEAD"));
        {
            QFile f(headFile);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("ref: refs/heads/feature/status-badge\n");
        }
        const auto branchSnap = WorkspaceGitBranchProbe::inspectDirectory(nestedDir);
        QVERIFY(branchSnap.inGitRepo);
        QVERIFY(!branchSnap.detachedHead);
        QCOMPARE(branchSnap.branchName, QStringLiteral("feature/status-badge"));

        // 3. Detached HEAD 40-hex commit SHA -> "@<7-char-sha>".
        {
            QFile f(headFile);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
            f.write("a1b2c3d4e5f60718293a4b5c6d7e8f9012345678\n");
        }
        const auto detachedSnap = WorkspaceGitBranchProbe::inspectDirectory(repoDir);
        QVERIFY(detachedSnap.inGitRepo);
        QVERIFY(detachedSnap.detachedHead);
        QCOMPARE(detachedSnap.branchName, QStringLiteral("@a1b2c3d"));

        // 4. Worktree / submodule `.git` file with relative `gitdir:` pointer.
        const QString wtDir = rootTmp.filePath(QStringLiteral("wt_ws"));
        const QString wtGitDir = rootTmp.filePath(QStringLiteral("wt_gitdir"));
        QVERIFY(QDir().mkpath(wtDir));
        QVERIFY(QDir().mkpath(wtGitDir));
        {
            QFile pf(QDir(wtDir).filePath(QStringLiteral(".git")));
            QVERIFY(pf.open(QIODevice::WriteOnly | QIODevice::Text));
            pf.write("gitdir: ../wt_gitdir\n");
            QFile hf(QDir(wtGitDir).filePath(QStringLiteral("HEAD")));
            QVERIFY(hf.open(QIODevice::WriteOnly | QIODevice::Text));
            hf.write("ref: refs/heads/worktree-branch\n");
        }
        const auto wtSnap = WorkspaceGitBranchProbe::inspectDirectory(wtDir);
        QVERIFY(wtSnap.inGitRepo);
        QCOMPARE(wtSnap.branchName, QStringLiteral("worktree-branch"));

        // 5. Live QFileSystemWatcher updates on .git/HEAD changes and clears cleanly on non-Git switch.
        {
            QFile f(headFile);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
            f.write("ref: refs/heads/main\n");
        }
        WorkspaceGitBranchProbe probe;
        QSignalSpy spy(&probe, &WorkspaceGitBranchProbe::branchChanged);
        probe.setWorkspaceRoot(repoDir);
        QVERIFY(probe.isInGitRepo());
        QVERIFY(probe.currentBranchDisplay().startsWith(QStringLiteral("main")));

        {
            QFile f(headFile);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
            f.write("ref: refs/heads/release/0.12\n");
        }
        QTRY_VERIFY_WITH_TIMEOUT(probe.currentBranchDisplay().startsWith(QStringLiteral("release/0.12")), 3000);
        QVERIFY(spy.count() >= 1);

        probe.setWorkspaceRoot(plainDir);
        QVERIFY(!probe.isInGitRepo());
        QVERIFY(probe.currentBranchDisplay().isEmpty());

        // 6. Multi-VCS zero-fork detection (jj, hg, sl, svn, fossil, pijul, plastic, p4, darcs) + Preferences disable/path.
        auto checkVcsDir = [&](const QString& name, const QString& markerRel, bool isFile,
                               const QByteArray& content, const QString& expectedKind, const QString& expectedBranch) {
            const QString d = rootTmp.filePath(name);
            QVERIFY(QDir().mkpath(d));
            const QString marker = QDir(d).filePath(markerRel);
            if (isFile) {
                QVERIFY(QDir().mkpath(QFileInfo(marker).absolutePath()));
                QFile f(marker);
                QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
                if (!content.isEmpty()) f.write(content);
            } else {
                QVERIFY(QDir().mkpath(marker));
            }
            const auto snap = WorkspaceGitBranchProbe::inspectDirectory(d);
            QVERIFY2(snap.inGitRepo, qPrintable(QStringLiteral("Expected %1 detected").arg(expectedKind)));
            QCOMPARE(snap.vcsKind, expectedKind);
            if (!expectedBranch.isEmpty()) QCOMPARE(snap.branchName, expectedBranch);
        };
        checkVcsDir(QStringLiteral("jj_ws"), QStringLiteral(".jj"), false, {}, QStringLiteral("JJ"), QString());
        checkVcsDir(QStringLiteral("hg_ws"), QStringLiteral(".hg/branch"), true, "stable\n", QStringLiteral("HG"), QStringLiteral("stable"));
        checkVcsDir(QStringLiteral("sl_ws"), QStringLiteral(".sl/bookmarks.current"), true, "stack-top\n", QStringLiteral("SL"), QStringLiteral("stack-top"));
        checkVcsDir(QStringLiteral("svn_ws"), QStringLiteral(".svn"), false, {}, QStringLiteral("SVN"), QString());
        checkVcsDir(QStringLiteral("fossil_ws"), QStringLiteral(".fslckout"), true, "sqlite", QStringLiteral("FOSSIL"), QString());
        checkVcsDir(QStringLiteral("pijul_ws"), QStringLiteral(".pijul"), false, {}, QStringLiteral("PIJUL"), QString());
        checkVcsDir(QStringLiteral("plastic_ws"), QStringLiteral(".plastic"), false, {}, QStringLiteral("PLASTIC"), QString());
        checkVcsDir(QStringLiteral("p4_ws"), QStringLiteral(".p4config"), true, "P4CLIENT=hpc_ws\n", QStringLiteral("P4"), QStringLiteral("hpc_ws"));
        checkVcsDir(QStringLiteral("darcs_ws"), QStringLiteral("_darcs"), false, {}, QStringLiteral("DARCS"), QString());

        probe.setWorkspaceRoot(repoDir);
        QVERIFY(probe.isInGitRepo());
        probe.setEnabled(false);
        QVERIFY(!probe.isInGitRepo());
        QVERIFY(probe.currentStatusBadgeText().isEmpty());
        probe.setVcsExecutablePath(QStringLiteral("/custom/bin/git"));
        QCOMPARE(probe.vcsExecutablePath(), QStringLiteral("/custom/bin/git"));
        probe.setEnabled(true);
        QVERIFY(probe.isInGitRepo());
        QVERIFY(probe.currentStatusBadgeText().startsWith(QStringLiteral("GIT: ")));
    }

    void testIsolatedConfigDirFlagAndEnvPrecedence() {
        using gridlock::core::ConfigManager;
        using gridlock::core::utils::CliParser;

        QTemporaryDir cliDir;
        QTemporaryDir envDir;
        QVERIFY(cliDir.isValid() && envDir.isValid());

        const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_CONFIG_DIR");
        const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_CONFIG_DIR");
        const bool hadTestEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
        const QByteArray prevTestEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");

        auto restore = qScopeGuard([&]() {
            ConfigManager::setConfigDirectoryOverride(QString());
            if (hadCfgEnv) qputenv("GRIDLOCK_CONFIG_DIR", prevCfgEnv);
            else qunsetenv("GRIDLOCK_CONFIG_DIR");
            if (hadTestEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestEnv);
            else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
            ConfigManager::instance().loadConfig();
        });

        // 1. CLI parsing for `--config-dir <path>` and empty rejection.
        CliParser parser;
        QVERIFY(parser.parse({QStringLiteral("gridlock"), QStringLiteral("--config-dir"), cliDir.path()}));
        QCOMPARE(parser.configDir(), cliDir.path());
        QCOMPARE(parser.options().configDir, cliDir.path());
        QVERIFY(!parser.parse({QStringLiteral("gridlock"), QStringLiteral("--config-dir"), QStringLiteral("   ")}));
        QVERIFY(!parser.errorMessage().isEmpty());

        // 2. GRIDLOCK_CONFIG_DIR redirects ConfigManager, PluginManager, and CoreApiSubSystem.
        qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        ConfigManager::setConfigDirectoryOverride(QString());
        qputenv("GRIDLOCK_CONFIG_DIR", envDir.path().toUtf8());
        QCOMPARE(ConfigManager::configDirectory(), QDir::cleanPath(envDir.path()));
        QVERIFY(ConfigManager::hasConfigDirectoryOverride());

        // 3. Explicit CLI `--config-dir` override takes precedence over GRIDLOCK_CONFIG_DIR.
        ConfigManager::setConfigDirectoryOverride(cliDir.path());
        QCOMPARE(ConfigManager::configDirectory(), QDir::cleanPath(cliDir.path()));
        ConfigManager::instance().loadConfig();
        QCOMPARE(ConfigManager::instance().configFilePath(),
                 QDir(cliDir.path()).filePath(QStringLiteral("config.toml")));
        QVERIFY(QFileInfo::exists(QDir(cliDir.path()).filePath(QStringLiteral("config.toml"))));

        gridlock::core::plugins::PluginManager pm;
        const QStringList searchDirs = pm.searchDirectories();
        QVERIFY(!searchDirs.isEmpty());
        QCOMPARE(searchDirs.first(), QDir::cleanPath(cliDir.path() + QStringLiteral("/plugins")));

        gridlock::core::plugins::PluginHostBridge bridge;
        gridlock::core::plugins::PluginBindingContext ctx;
        ctx.bridge = &bridge;
        ctx.numericPluginId = 1u;
        ctx.pluginId = QStringLiteral("org.test.cfg");
        const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
        char buf[512]{};
        size_t len = 0u;
        QCOMPARE(api.core->get_config_dir(api.host_ctx, buf, sizeof(buf), &len), GRIDLOCK_OK);
        QCOMPARE(QString::fromUtf8(buf, static_cast<int>(len)), QDir::cleanPath(cliDir.path()));
        QCOMPARE(api.core->get_data_dir(api.host_ctx, buf, sizeof(buf), &len), GRIDLOCK_OK);
        QCOMPARE(QString::fromUtf8(buf, static_cast<int>(len)),
                 QDir::cleanPath(cliDir.path() + QStringLiteral("/data")));
    }

    /** @brief Verifies `--batch` mode flags, single-host rank cap (`<= 256`), `--args` splitting, and offscreen detection. */
    void testBatchModeFlagsAndValidation() {
        {
            const char* argv[] = {"gridlock", "--batch", "--target", "/tmp/app", "--ranks", "4"};
            QVERIFY(gridlock::core::utils::CliParser::shouldUseOffscreenPlatform(6, const_cast<char**>(argv)));
        }
        {
            gridlock::core::utils::CliParser parser;
            QVERIFY(parser.parse({"gridlock", "--batch", "--target", "/tmp/solver",
                                  "--args", "--size 1024 --tag \"a b\"", "--ranks", "256",
                                  "--timeout", "45", "--pipeline", "/tmp/eventpoints.toml",
                                  "--checks", "deadlock,mpi,fp", "--format", "sarif",
                                  "--output", "/tmp/out.sarif"}));
            QVERIFY(parser.isBatchMode());
            QVERIFY(parser.isHeadless());
            QCOMPARE(parser.targetPath(), QStringLiteral("/tmp/solver"));
            QCOMPARE(parser.programArgs(), (QStringList{"--size", "1024", "--tag", "a b"}));
            QCOMPARE(parser.ranks(), 256);
            QCOMPARE(parser.batchTimeoutSeconds(), 45);
            QCOMPARE(parser.pipelinePath(), QStringLiteral("/tmp/eventpoints.toml"));
            QCOMPARE(parser.batchChecks(), (QStringList{"deadlock", "mpi", "fp"}));
            QCOMPARE(parser.reportFormat(), QStringLiteral("sarif"));
            QCOMPARE(parser.outputPath(), QStringLiteral("/tmp/out.sarif"));
        }
        {
            gridlock::core::utils::CliParser parser;
            QVERIFY(parser.parse({"gridlock", "--batch", "--target", "/tmp/solver", "--checks", "all", "--format", "junit"}));
            QCOMPARE(parser.ranks(), 1);
            QCOMPARE(parser.batchTimeoutSeconds(), 30);
            QCOMPARE(parser.reportFormat(), QStringLiteral("junit"));
            QCOMPARE(parser.batchChecks().size(), 5);
        }
        for (const QStringList& bad : {
                 QStringList{"gridlock", "--batch", "--ranks", "257"},
                 QStringList{"gridlock", "--batch", "--ranks", "0"},
                 QStringList{"gridlock", "--batch", "--timeout", "0"},
                 QStringList{"gridlock", "--batch", "--timeout", "-5"},
                 QStringList{"gridlock", "--batch", "--format", "xml"},
                 QStringList{"gridlock", "--batch", "--checks", "deadlock,bogus"},
                 QStringList{"gridlock", "--batch", "--target", "/tmp/a", "/tmp/b"}}) {
            gridlock::core::utils::CliParser parser;
            QVERIFY2(!parser.parse(bad), qPrintable(bad.join(QLatin1Char(' '))));
            QVERIFY(!parser.errorMessage().isEmpty());
        }
    }

    /** @brief Subprocess integration tests for src/main.cpp CLI dispatch branches in an isolated config dir. */
    void testMainBinaryCliDispatchBranches() {
#ifndef GRIDLOCK_BIN_PATH
        QSKIP("GRIDLOCK_BIN_PATH not defined");
#else
        const QString binPath = QStringLiteral(GRIDLOCK_BIN_PATH);
        if (!QFileInfo::exists(binPath)) {
            QSKIP("gridlock binary not built");
        }

        QTemporaryDir isoCfg;
        QVERIFY(isoCfg.isValid());

        auto runCli = [&](const QStringList& args, bool closeStdinImmediately = true,
                          int* outCode = nullptr, QString* outStdOut = nullptr,
                          QString* outStdErr = nullptr) -> bool {
            QProcess proc;
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
            env.insert(QStringLiteral("GRIDLOCK_TEST_CONFIG_DIR"), isoCfg.path());
            proc.setProcessEnvironment(env);
            proc.start(binPath, args);
            if (!proc.waitForStarted(5000)) return false;
            if (closeStdinImmediately) proc.closeWriteChannel();
            if (!proc.waitForFinished(10000)) {
                proc.kill();
                proc.waitForFinished(2000);
                return false;
            }
            if (outCode) *outCode = proc.exitCode();
            if (outStdOut) *outStdOut = QString::fromUtf8(proc.readAllStandardOutput());
            if (outStdErr) *outStdErr = QString::fromUtf8(proc.readAllStandardError());
            return proc.exitStatus() == QProcess::NormalExit;
        };

        int code = -1;
        QString outStr, errStr;

        // 1. --version and -v fast path.
        QVERIFY(runCli({QStringLiteral("--version")}, true, &code, &outStr, &errStr));
        QCOMPARE(code, 0);
        QVERIFY2(outStr.trimmed().startsWith(QStringLiteral("gridlock ") + gridlock::core::Version::string()),
                 qPrintable(outStr));

        QVERIFY(runCli({QStringLiteral("-v")}, true, &code, &outStr, &errStr));
        QCOMPARE(code, 0);
        QVERIFY(outStr.trimmed().startsWith(QStringLiteral("gridlock ")));

        // 2. --help documents core CLI dispatch modes.
        QVERIFY(runCli({QStringLiteral("--help")}, true, &code, &outStr, &errStr));
        QCOMPARE(code, 0);
        QVERIFY(outStr.contains(QStringLiteral("--config-dir")));
        QVERIFY(outStr.contains(QStringLiteral("--verify-plugin")));
        QVERIFY(outStr.contains(QStringLiteral("--mcp-stdio")));
        QVERIFY(outStr.contains(QStringLiteral("--batch")));

        // 3. --verify-plugin pass, bad ABI fail, and missing binary fail.
#ifdef GRIDLOCK_TEST_DUMMY_PLUGIN_SO
        if (QFileInfo::exists(QStringLiteral(GRIDLOCK_TEST_DUMMY_PLUGIN_SO))) {
            QVERIFY(runCli({QStringLiteral("--config-dir"), isoCfg.path(),
                            QStringLiteral("--verify-plugin"), QStringLiteral(GRIDLOCK_TEST_DUMMY_PLUGIN_SO)},
                           true, &code, &outStr, &errStr));
            QCOMPARE(code, 0);
            QVERIFY2(outStr.contains(QStringLiteral("[PASS]")), qPrintable(outStr + errStr));
        }
#endif
#ifdef GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO
        if (QFileInfo::exists(QStringLiteral(GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO))) {
            QVERIFY(runCli({QStringLiteral("--config-dir"), isoCfg.path(),
                            QStringLiteral("--verify-plugin"), QStringLiteral(GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO)},
                           true, &code, &outStr, &errStr));
            QCOMPARE(code, 1);
            QVERIFY2(errStr.contains(QStringLiteral("[FAIL]")), qPrintable(outStr + errStr));
        }
#endif
        QVERIFY(runCli({QStringLiteral("--config-dir"), isoCfg.path(),
                        QStringLiteral("--verify-plugin"), isoCfg.filePath(QStringLiteral("missing.so"))},
                       true, &code, &outStr, &errStr));
        QCOMPARE(code, 1);

        // 4. --mcp-stdio exits cleanly with code 0 on stdin EOF.
        QVERIFY(runCli({QStringLiteral("--config-dir"), isoCfg.path(), QStringLiteral("--mcp-stdio")},
                       /*closeStdinImmediately=*/true, &code, &outStr, &errStr));
        QCOMPARE(code, 0);

        // 5. Invalid flags, missing target, and non-executable ELF target return non-zero exit codes.
        QVERIFY(runCli({QStringLiteral("--definitely-invalid-flag-xyz")}, true, &code, &outStr, &errStr));
        QVERIFY(code != 0);
        QVERIFY(!errStr.trimmed().isEmpty());

        QVERIFY(runCli({QStringLiteral("--config-dir"), isoCfg.path(),
                        isoCfg.filePath(QStringLiteral("no_such_target_bin"))},
                       true, &code, &outStr, &errStr));
        QCOMPARE(code, 1);
        QVERIFY(errStr.contains(QStringLiteral("does not exist")));

        const QString nonExecElf = isoCfg.filePath(QStringLiteral("nonexec_elf"));
        {
            QFile f(nonExecElf);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("\x7f""ELF\x02\x01\x01\x00", 8);
            QVERIFY(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        }
        QVERIFY(runCli({QStringLiteral("--config-dir"), isoCfg.path(), nonExecElf},
                       true, &code, &outStr, &errStr));
        QCOMPARE(code, 1);
        QVERIFY(errStr.contains(QStringLiteral("execute permissions")));
#endif
    }
};

QTEST_MAIN(TestCliParser)
#include "test_cliparser.moc"
