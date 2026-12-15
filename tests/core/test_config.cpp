/**
 * @file test_config.cpp
 * @brief Implementation of configuration management and persistence test cases.
 *
 * Exercises TOML serialization, deserialization, invalid syntax recovery,
 * validation boundary checks, SLURM templates, and terminal preferences.
 */

#include "test_config.hpp"
#include "../../src/RankState.hpp"
#include "../../src/core/hpc/system/LocalSlurmBackend.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/utils/GridlockLog.hpp"
#include "../../src/core/utils/SearchEverywhereEngine.hpp"

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextStream>
#include <fstream>
#include <iostream>
#include <sstream>
#include <toml++/toml.h>

/**
 * @brief Verifies serializing breakpoint sets into `.gridlock/workspace.toml`.
 */
void TestConfig::testSerialization() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    QString oldCwd = QDir::currentPath();
    QDir::setCurrent(tempDir.path());

    auto& manager = gridlock::core::ConfigManager::instance();
    manager.setWorkspace(QDir::currentPath());
    manager.loadConfig(); // Loads defaults into the new dir

    // Prepare test breakpoint mappings across multiple source files.
    QHash<QString, QSet<int>> breakpoints;
    breakpoints["/app/src/main.cpp"] = {10, 15, 20};
    breakpoints["/app/src/utils.cpp"] = {5, 10};
    breakpoints["/app/src/solver.cpp"] = {100};

    // Serialize breakpoints to disk.
    manager.saveBreakpoints(breakpoints);

    // Verify output TOML file contents.
    QFile file(".gridlock/workspace.toml");
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    QString content = file.readAll();
    file.close();

    // Assert that all serialized source file keys are present in file.
    QVERIFY(content.contains("/app/src/main.cpp"));
    QVERIFY(content.contains("/app/src/utils.cpp"));
    QVERIFY(content.contains("/app/src/solver.cpp"));

    // Verify full BreakpointConfig metadata (condition, rankFilter, ignoreCount, enabled) persists in .gridlock/workspace.toml.
    const QList<gridlock::core::BreakpointConfig> bpConfigs = {
        {QStringLiteral("/app/src/inspection_demo.cpp"), 23, 1, QStringLiteral("rank == 1"), 2, QString(), true, QString(), true, false, QString(), false},
        {QStringLiteral("/app/src/inspection_demo.cpp"), 16, -1, QString(), 0, QStringLiteral("hit {i}"), false, QString(), true, true, QStringLiteral("hit {i}"), true}};
    manager.saveBreakpointConfigs(bpConfigs);
    { QFile wf(".gridlock/workspace.toml"); QVERIFY(wf.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString wc = QString::fromUtf8(wf.readAll()); QVERIFY2(wc.contains(QStringLiteral("rank == 1")), "workspace.toml must persist breakpoint condition"); }

    // Verify programArgs are strictly scoped per target binary and workspace (never leaking globally via QSettings).
    const QString appA = tempDir.filePath(QStringLiteral("app_a"));
    const QString appB = tempDir.filePath(QStringLiteral("app_b"));
    manager.setProgramArgs(appA, QStringLiteral("--mesh coarse.msh --steps 10"));
    QCOMPARE(manager.programArgs(appA), QStringLiteral("--mesh coarse.msh --steps 10"));
    QVERIFY2(manager.programArgs(appB).isEmpty(), "programArgs configured for app_a must never leak to app_b");

    // Verify global QSettings does not store project/targetArguments and switching to a clean workspace starts empty.
    QSettings globalSettings(QStringLiteral("gridlock"), QStringLiteral("debugger"));
    QVERIFY2(!globalSettings.contains(QStringLiteral("project/targetArguments")),
             "programArgs must not be persisted globally in QSettings");
    QTemporaryDir otherWs;
    QVERIFY(otherWs.isValid());
    manager.setWorkspace(otherWs.path());
    QVERIFY2(manager.loadProjectSettings().targetArguments.isEmpty(),
             "Switching to a fresh workspace must not inherit previous workspace programArgs");
    QVERIFY2(manager.programArgs(otherWs.filePath(QStringLiteral("other_bin"))).isEmpty(),
             "Unconfigured target in another workspace must default to empty programArgs");

    // Switching back to original workspace preserves app_a's args and full breakpoint metadata while keeping otherWs isolated.
    QVERIFY2(manager.breakpointConfigs().isEmpty(), "Fresh workspace must not leak prior workspace breakpointConfigs");
    manager.setWorkspace(tempDir.path());
    const auto loadedBpCfgs = manager.breakpointConfigs();
    QCOMPARE(loadedBpCfgs.size(), 2);
    QVERIFY(loadedBpCfgs[0].line == 23 && loadedBpCfgs[0].rankFilter == 1 && loadedBpCfgs[0].condition == QStringLiteral("rank == 1") && loadedBpCfgs[0].ignoreCount == 2 && loadedBpCfgs[0].enabled);
    QVERIFY(loadedBpCfgs[1].line == 16 && loadedBpCfgs[1].rankFilter == -1 && !loadedBpCfgs[1].enabled);
    // Target binary switch / empty target entry must still fall back to persisted conditional breakpoints, and single-file mode (empty workspace) must persist breakpoints+conditions too.
    manager.saveBreakpointConfigs({}, appB);
    const auto fallbackBpCfgs = manager.breakpointConfigs(appB);
    QVERIFY2(fallbackBpCfgs.size() == 2 && fallbackBpCfgs[0].condition == QStringLiteral("rank == 1"), "Empty target slot must fall back to default workspace conditional breakpoints");
    manager.setWorkspace(QString());
    manager.saveBreakpoints({{QStringLiteral("/app/src/inspection_demo.cpp"), QSet<int>{23}}});
    manager.saveBreakpointConfigs({{QStringLiteral("/app/src/inspection_demo.cpp"), 23, -1, QStringLiteral("rank == 1"), 0, QString(), true, QString(), true, false, QString(), false}});
    QVERIFY2(manager.breakpoints().value(QStringLiteral("/app/src/inspection_demo.cpp")).contains(23), "Single-file mode must persist breakpoints");
    const auto noWsCfgs = manager.breakpointConfigs();
    QVERIFY2(noWsCfgs.size() == 1 && noWsCfgs[0].line == 23 && noWsCfgs[0].condition == QStringLiteral("rank == 1") && noWsCfgs[0].enabled, "Single-file mode must persist conditional breakpoint metadata");
    manager.setWorkspace(tempDir.path());
    QCOMPARE(manager.programArgs(appA), QStringLiteral("--mesh coarse.msh --steps 10"));
    QVERIFY(manager.programArgs(appB).isEmpty());

    // Standalone (no workspace) in-memory map also isolates targets cleanly.
    manager.setWorkspace(QString());
    const QString standaloneA = QStringLiteral("/tmp/gridlock_standalone_a");
    const QString standaloneB = QStringLiteral("/tmp/gridlock_standalone_b");
    manager.setProgramArgs(standaloneA, QStringLiteral("--tol 1e-8"));
    QCOMPARE(manager.programArgs(standaloneA), QStringLiteral("--tol 1e-8"));
    QVERIFY(manager.programArgs(standaloneB).isEmpty());
    manager.setProgramArgs(standaloneA, QString());

    QDir::setCurrent(oldCwd);
}

/**
 * @brief Verifies deserializing `.gridlock/workspace.toml` breakpoint files.
 */
void TestConfig::testDeserialization() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    QString oldCwd = QDir::currentPath();
    QDir::setCurrent(tempDir.path());

    // Write mock workspace.toml with nested breakpoint tables.
    QDir dir(tempDir.path());
    dir.mkdir(".gridlock");
    QFile file(".gridlock/workspace.toml");
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    out << "[breakpoints]\n";
    out << "[breakpoints.\"\"]\n"; // Empty target executable since it's the fallback
    out << "\"/test/parser.c\" = [42, 84]\n";
    out << "\"/test/network.c\" = [12, 13, 14]\n";
    out << "\"/test/math.c\" = [99]\n";
    file.close();

    auto& manager = gridlock::core::ConfigManager::instance();
    manager.setWorkspace(QDir::currentPath());
    manager.loadConfig();

    // Verify deserialized breakpoint sets match written values.
    auto bps = manager.breakpoints();
    QCOMPARE(bps.size(), 3);
    
    QVERIFY(bps.contains("/test/parser.c"));
    QCOMPARE(bps["/test/parser.c"].size(), 2);
    QVERIFY(bps["/test/parser.c"].contains(42));
    QVERIFY(bps["/test/parser.c"].contains(84));

    QVERIFY(bps.contains("/test/network.c"));
    QCOMPARE(bps["/test/network.c"].size(), 3);
    QVERIFY(bps["/test/network.c"].contains(12));
    QVERIFY(bps["/test/network.c"].contains(13));
    QVERIFY(bps["/test/network.c"].contains(14));

    QVERIFY(bps.contains("/test/math.c"));
    QCOMPARE(bps["/test/math.c"].size(), 1);
    QVERIFY(bps["/test/math.c"].contains(99));

    QDir::setCurrent(oldCwd);
}

/**
 * @brief Verifies fallback values when configuration TOML is corrupted.
 */
void TestConfig::testFallbacks() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    QString oldCwd = QDir::currentPath();
    QDir::setCurrent(tempDir.path());

    // Sandbox the global TOML config directory while preserving any prior test isolation dir.
    const bool hadPrevTestCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevTestCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", tempDir.path().toUtf8());
    auto restoreCfgEnv = qScopeGuard([&]() {
        if (hadPrevTestCfg) {
            qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestCfg);
        } else {
            qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        }
        gridlock::core::ConfigManager::instance().loadConfig();
        QDir::setCurrent(oldCwd);
    });

    QSettings prod("gridlock", "debugger");
    prod.remove("debugger/default_ranks");
    prod.remove("debugger/gdb_path");
    prod.sync();

    // Write malformed TOML to test error resilience.
    QFile file(QDir(tempDir.path()).filePath("config.toml"));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("invalid = toml = syntax []\n[missing keys");
    file.close();

    auto& manager = gridlock::core::ConfigManager::instance();
    manager.loadConfig();

    // Verify fallback values are restored cleanly.
    QCOMPARE(manager.defaultRanks(), 2);
    QCOMPARE(manager.gdbPath(), QString("gdb"));
    QCOMPARE(manager.sourceBackground(), QString("#1e1e1e"));
    QCOMPARE(manager.sourceText(), QString("#f0f0f0"));
    QCOMPARE(manager.sourceActiveLine(), QString("#505000"));
    QCOMPARE(manager.assemblyOpcode(), QString("#00ff7f"));
    QCOMPARE(manager.assemblyRegister(), QString("#ff7f50"));
    QCOMPARE(manager.assemblyAddress(), QString("#555555"));
    QCOMPARE(manager.breakpoints().size(), 0);
}

/**
 * @brief Verifies round-trip persistence of MPI launcher settings.
 */
void TestConfig::testMpiSettingsPersistence() {
    // Dedicated QSettings scope for test isolation.
    QSettings s("GridLock_Test", "Debugger_Test");
    s.clear();
    s.setValue("debugger/mpi_executable", QString("mpirun"));
    s.setValue("debugger/mpi_args",       QString("--hostfile hosts.txt"));
    s.setValue("debugger/default_ranks",  7);
    s.setValue("debugger/gdb_path",       QString("/usr/local/bin/gdb"));
    s.sync();

    // Reload via the same key space.
    QSettings r("GridLock_Test", "Debugger_Test");
    QCOMPARE(r.value("debugger/mpi_executable").toString(), QString("mpirun"));
    QCOMPARE(r.value("debugger/mpi_args").toString(),       QString("--hostfile hosts.txt"));
    QCOMPARE(r.value("debugger/default_ranks").toInt(),     7);
    QCOMPARE(r.value("debugger/gdb_path").toString(),       QString("/usr/local/bin/gdb"));

    // Verify ConfigManager::saveDebuggerSettings round-trip in temp environment.
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    QString oldCwd = QDir::currentPath();
    QDir::setCurrent(tempDir.path());

    auto &mgr = gridlock::core::ConfigManager::instance();
    mgr.loadConfig();

    gridlock::core::DebuggerSettings ds;
    ds.gdbPath       = "/custom/gdb";
    ds.mpiExecutable = "srun";
    ds.mpiArgs       = "--nodes=4";
    ds.defaultRanks  = 8;
    mgr.saveDebuggerSettings(ds);

    // Re-read through the accessor: must reflect what was saved.
    // Assert all debugger configurations match what was serialized into settings.
    const auto loaded = mgr.debuggerSettings();
    QCOMPARE(loaded.gdbPath,       QString("/custom/gdb"));
    QCOMPARE(loaded.mpiExecutable, QString("srun"));
    QCOMPARE(loaded.mpiArgs,       QString("--nodes=4"));
    QCOMPARE(loaded.defaultRanks,  8);

    // Clean up production QSettings written above.
    // Clear key paths to avoid leaking test state to user configuration files.
    QSettings prod("GridLock", "Debugger");
    prod.remove("debugger/gdb_path");
    prod.remove("debugger/mpi_executable");
    prod.remove("debugger/mpi_args");
    prod.remove("debugger/default_ranks");
    prod.sync();

    // Restore original current working directory.
    QDir::setCurrent(oldCwd);
    s.clear();
    s.sync();
}

/**
 * @brief Verifies rank count clamping validation (preventing <= 0 ranks).
 */
void TestConfig::testSettingValidation() {
    // Sandbox test execution in an isolated temporary directory.
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    QString oldCwd = QDir::currentPath();
    QDir::setCurrent(tempDir.path());

    // Load initial default configuration settings into manager.
    auto &mgr = gridlock::core::ConfigManager::instance();
    mgr.loadConfig();

    // Attempt to persist a negative rank count (simulates malformed input).
    gridlock::core::DebuggerSettings bad;
    bad.defaultRanks = -99;
    mgr.saveDebuggerSettings(bad);

    // ConfigManager must clamp to at least 1 so the backend never receives invalid rank count.
    // Assert recovered rank count is at least 1.
    const auto recovered = mgr.debuggerSettings();
    QVERIFY2(recovered.defaultRanks >= 1,
             "defaultRanks must be >= 1 after clamping an invalid value");

    // Try zero rank count: same expectation.
    bad.defaultRanks = 0;
    mgr.saveDebuggerSettings(bad);
    const auto recovered2 = mgr.debuggerSettings();
    QVERIFY2(recovered2.defaultRanks >= 1,
             "defaultRanks must be >= 1 even when zero is written");

    // A valid rank count must survive unchanged.
    gridlock::core::DebuggerSettings good;
    good.defaultRanks = 4;
    mgr.saveDebuggerSettings(good);
    QCOMPARE(mgr.debuggerSettings().defaultRanks, 4);

    // Clean up production QSettings.
    QSettings prod("GridLock", "Debugger");
    prod.remove("debugger/default_ranks");
    prod.sync();

    QDir::setCurrent(oldCwd);
}

#include "../../src/core/managers/SessionManager.hpp"

/**
 * @brief Tests MRU session queue capacity limiting, ordering, and re-insertion.
 */
void TestConfig::testMruLogic() {
    auto& manager = gridlock::core::managers::SessionManager::instance();
    for (int i = 1; i <= 6; ++i) {
        manager.addMruSession(QString("path%1").arg(i));
    }
    QStringList mru = manager.mruSessions();
    QCOMPARE(mru.size(), 5);
    QCOMPARE(mru.first(), QString("path6"));
    QVERIFY(!mru.contains("path1"));
    manager.addMruSession("path4");
    mru = manager.mruSessions();
    QCOMPARE(mru.size(), 5);
    QCOMPARE(mru.first(), QString("path4"));
    QCOMPARE(mru.at(1), QString("path6"));
}

void TestConfig::testLocalSlurmBackendPipeline() {
    qRegisterMetaType<gridlock::core::HpcResult>("gridlock::core::HpcResult");
    qRegisterMetaType<gridlock::core::HpcResult>("HpcResult");
    qRegisterMetaType<QList<gridlock::RemoteTargetSpec>>("QList<gridlock::RemoteTargetSpec>");

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString prevCfgPath = QString::fromUtf8(qgetenv("GRIDLOCK_TEST_CONFIG_DIR"));
    struct SettingsGuard {
        QString prev;
        ~SettingsGuard() {
            if (!prev.isEmpty()) {
                QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, prev);
                QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, prev);
            }
        }
    } guard{prevCfgPath};
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tempDir.path());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, tempDir.path());

    const QString binDir = tempDir.filePath(QStringLiteral("shims"));
    const QString workDir = tempDir.filePath(QStringLiteral("shared work"));
    QVERIFY(QDir().mkpath(binDir) && QDir().mkpath(workDir));

    auto writeExec = [](const QString& path, const QByteArray& body) {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        f.write(body);
        f.close();
        return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                                               QFileDevice::ReadGroup | QFileDevice::ExeGroup);
    };

    const QString fakeTarget = QDir(workDir).filePath(QStringLiteral("mpi solver"));
    QVERIFY(writeExec(fakeTarget, "#!/bin/sh\nexit 0\n"));

    const QString sbatchShim = QDir(binDir).filePath(QStringLiteral("sbatch"));
    const QString squeueShim = QDir(binDir).filePath(QStringLiteral("squeue"));
    const QString scontrolShim = QDir(binDir).filePath(QStringLiteral("scontrol"));
    const QString scancelShim = QDir(binDir).filePath(QStringLiteral("scancel"));
    const QString failFlag = QDir(binDir).filePath(QStringLiteral("fail_sbatch"));
    const QString pollCounter = QDir(binDir).filePath(QStringLiteral("poll_count"));
    const QString scancelLog = QDir(binDir).filePath(QStringLiteral("scancel.log"));
    const QString capturedSbatch = QDir(binDir).filePath(QStringLiteral("captured.sbatch"));

    QVERIFY(writeExec(sbatchShim, QStringLiteral(
        "#!/bin/sh\n"
        "if [ -f \"%1\" ]; then\n"
        "  echo \"sbatch: error: Invalid partition specified\" >&2\n"
        "  exit 1\n"
        "fi\n"
        "cp \"$2\" \"%2\"\n"
        "echo \"48291;testcluster\"\n").arg(failFlag, capturedSbatch).toUtf8()));

    QVERIFY(writeExec(squeueShim, QStringLiteral(
        "#!/bin/sh\n"
        "for arg in \"$@\"; do\n"
        "  if [ \"$arg\" = \"%N\" ]; then echo \"node[01-02]\"; exit 0; fi\n"
        "done\n"
        "cnt=0\n"
        "if [ -f \"%1\" ]; then cnt=$(cat \"%1\"); fi\n"
        "cnt=$((cnt + 1))\n"
        "echo \"$cnt\" > \"%1\"\n"
        "if [ \"$cnt\" -eq 1 ]; then echo \"PENDING\"; elif [ \"$cnt\" -eq 2 ]; then echo \"CONFIGURING\"; else echo \"RUNNING\"; fi\n")
        .arg(pollCounter).toUtf8()));

    QVERIFY(writeExec(scontrolShim,
        "#!/bin/sh\n"
        "if [ \"$1\" = \"show\" ] && [ \"$2\" = \"hostnames\" ]; then\n"
        "  printf 'node01\\nnode02\\n'\n"
        "  exit 0\n"
        "fi\n"
        "exit 1\n"));

    QVERIFY(writeExec(scancelShim, QStringLiteral(
        "#!/bin/sh\n"
        "echo \"$1\" >> \"%1\"\n").arg(scancelLog).toUtf8()));

    auto& cfg = gridlock::core::ConfigManager::instance();
    gridlock::core::SshSettings emptySsh;
    cfg.saveSshSettings(emptySsh);

    // 1. Missing sbatch path emits clean actionable failure.
    gridlock::core::SlurmSettings slCfg = cfg.slurmSettings();
    slCfg.sbatchPath = QDir(binDir).filePath(QStringLiteral("nonexistent_sbatch"));
    cfg.saveSlurmSettings(slCfg);

    gridlock::core::LocalSlurmBackend backend;
    backend.setPollInterval(std::chrono::milliseconds(20));
    auto hpcPortTest = cfg.hpcSettings();
    hpcPortTest.baseGdbserverPort = 4120;
    hpcPortTest.attachRetryTimeout = std::chrono::seconds(22);
    cfg.saveHpcSettings(hpcPortTest);
    QCOMPARE(cfg.hpcSettings().baseGdbserverPort, 4120);
    QCOMPARE(cfg.hpcSettings().attachRetryTimeout, std::chrono::seconds(22));
    QCOMPARE(backend.basePort(), 4120);
    hpcPortTest.baseGdbserverPort = 2345;
    hpcPortTest.attachRetryTimeout = std::chrono::seconds(15);
    cfg.saveHpcSettings(hpcPortTest);
    QCOMPARE(backend.basePort(), 2345);
    QSignalSpy failSpy(&backend, &gridlock::core::LocalSlurmBackend::jobFailed);
    backend.submitDebugJob(QStringLiteral("#!/bin/bash\n#SBATCH --nodes=2\n#SBATCH --ntasks-per-node=2\nsrun \"{FILE}\"\n"),
                           fakeTarget, QString(), workDir);
    QCOMPARE(failSpy.count(), 1);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("not found"), Qt::CaseInsensitive));

    // 2. Non-zero sbatch exit surfaces stderr immediately.
    slCfg.sbatchPath = sbatchShim;
    slCfg.squeuePath = squeueShim;
    slCfg.scontrolPath = scontrolShim;
    cfg.saveSlurmSettings(slCfg);
    QVERIFY(writeExec(failFlag, "1\n"));

    QSignalSpy submitSpy(&backend, &gridlock::core::HpcBackend::slurmJobSubmitted);
    backend.submitDebugJob(QStringLiteral("#!/bin/bash\n#SBATCH --nodes=2\n#SBATCH --ntasks-per-node=2\nsrun \"{FILE}\"\n"),
                           fakeTarget, QStringLiteral("--tol 1e-6"), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 3000);
    QCOMPARE(submitSpy.count(), 1);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("Invalid partition specified")));
    QFile::remove(failFlag);

    // 3. Full PENDING -> CONFIGURING -> RUNNING polling, scontrol node expansion, wrapper generation, and scancel cleanup.
    QStringList observedStates;
    QObject::connect(&backend, &gridlock::core::LocalSlurmBackend::jobStateChanged,
                     [&](int, const QString& st) { observedStates.append(st); });
    QSignalSpy readySpy(&backend, &gridlock::core::LocalSlurmBackend::attachTargetsReady);

    backend.submitDebugJob(QStringLiteral("#!/bin/bash\n#SBATCH --nodes=2\n#SBATCH --ntasks-per-node=2\nsrun \"{FILE}\"\n"),
                           fakeTarget, QStringLiteral("--mesh fine"), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
    QVERIFY(observedStates.contains(QStringLiteral("PENDING")));
    QVERIFY(observedStates.contains(QStringLiteral("CONFIGURING")));
    QVERIFY(observedStates.contains(QStringLiteral("RUNNING")));
    QCOMPARE(backend.activeJobId(), 48291);

    const QStringList expectedEndpoints{
        QStringLiteral("node01:2345"), QStringLiteral("node01:2346"),
        QStringLiteral("node02:2347"), QStringLiteral("node02:2348")};
    QCOMPARE(backend.resolvedComputeEndpoints(), expectedEndpoints);

    const auto readyArgs = readySpy.takeFirst();
    QCOMPARE(readyArgs.at(0).toInt(), 48291);
    const auto specs = readyArgs.at(1).value<QList<gridlock::RemoteTargetSpec>>();
    QCOMPARE(specs.size(), 4);
    for (int r = 0; r < 4; ++r) {
        QCOMPARE(specs[r].endpoint, expectedEndpoints[r]);
        QCOMPARE(specs[r].localSymbolBinary, fakeTarget);
        QVERIFY(specs[r].extendedRemote);
        QCOMPARE(specs[r].mpiRank, r);
    }

    QFile capFile(capturedSbatch);
    QVERIFY(capFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString capText = QString::fromUtf8(capFile.readAll());
    QVERIFY(capText.contains(QStringLiteral("\"%1\"").arg(fakeTarget)));
    QVERIFY(capText.contains(QStringLiteral("gridlock_gdbserver_wrap.sh")));

    QFile wrapFile(backend.lastWrapperScriptPath());
    QVERIFY(wrapFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString wrapText = QString::fromUtf8(wrapFile.readAll());
    QVERIFY(wrapText.contains(QStringLiteral("SLURM_PROCID")) && wrapText.contains(QStringLiteral("PMI_RANK")) &&
            wrapText.contains(QStringLiteral("OMPI_COMM_WORLD_RANK")) && wrapText.contains(QStringLiteral("gdbserver --multi")));

    QSignalSpy cancelSpy(&backend, &gridlock::core::HpcBackend::commandFinished);
    backend.cancelActiveJob();
    QTRY_COMPARE_WITH_TIMEOUT(cancelSpy.count(), 1, 3000);
    QVERIFY(!backend.isJobActive());
    QFile scLog(scancelLog);
    QVERIFY(scLog.open(QIODevice::ReadOnly | QIODevice::Text));
    QCOMPARE(QString::fromUtf8(scLog.readAll()).trimmed(), QStringLiteral("48291"));
}

void TestConfig::testSessionMergeConfirmQuitAndSlurmHardening() {
    // 1. SessionManager::saveSession merges into existing workspace.toml without clobbering sibling sections.
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString wsToml = wsDir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    QVERIFY(QDir(wsDir.path()).mkpath(QStringLiteral(".gridlock")));
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("[appearance]\ntheme = \"nord_dark\"\n\n[debugger]\nengine = \"gdb\"\n\n[breakpoints]\nmain = [12, 24]\n\n[custom_user]\nflag = 42\n");
    }
    gridlock::core::managers::SessionState st;
    st.watchedVariables = {QStringLiteral("residual")};
    st.activeBreakpoints = {QStringLiteral("solver.cpp:15")};
    st.selectedRanks = {0, 2};
    QVERIFY(gridlock::core::managers::SessionManager::instance().saveSession(wsToml, st));
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString body = QString::fromUtf8(f.readAll());
        QVERIFY(body.contains(QStringLiteral("[appearance]")) && body.contains(QStringLiteral("nord_dark")));
        QVERIFY(body.contains(QStringLiteral("[debugger]")) && body.contains(QStringLiteral("engine")));
        QVERIFY(body.contains(QStringLiteral("[breakpoints]")));
        QVERIFY(body.contains(QStringLiteral("[custom_user]")) && body.contains(QStringLiteral("42")));
        QVERIFY(body.contains(QStringLiteral("residual")) && body.contains(QStringLiteral("solver.cpp:15")));
    }

    // 2. ConfigManager::confirmQuitEnabled() persists consistently in the unified INI store.
    auto& mgr = gridlock::core::ConfigManager::instance();
    const bool prevConfirm = mgr.confirmQuitEnabled();
    mgr.setConfirmQuitEnabled(false);
    QCOMPARE(mgr.confirmQuitEnabled(), false);
    {
        QSettings ini(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
        QCOMPARE(ini.value(QStringLiteral("behavior/confirm_quit"), true).toBool(), false);
    }
    mgr.setConfirmQuitEnabled(prevConfirm);

    // 3. LocalSlurmBackend::pruneOldStagingDirectories retains only the 10 newest staged dirs/scripts.
    QTemporaryDir stageDir;
    QVERIFY(stageDir.isValid());
    for (int i = 0; i < 15; ++i) {
        const QString sub = stageDir.filePath(QStringLiteral("job_%1").arg(i, 2, 10, QLatin1Char('0')));
        QVERIFY(QDir().mkpath(sub));
        QFile script(stageDir.filePath(QStringLiteral("gridlock_job_%1.sbatch").arg(i, 2, 10, QLatin1Char('0'))));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/bash\n");
    }
    const int pruned = gridlock::core::LocalSlurmBackend::pruneOldStagingDirectories(stageDir.path(), 10);
    QCOMPARE(pruned, 10);
    QCOMPARE(QDir(stageDir.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 10);
    QCOMPARE(QDir(stageDir.path()).entryList({QStringLiteral("gridlock_job_*.sbatch")}, QDir::Files).size(), 10);

    // 4. LocalSlurmBackend::allocateEphemeralLocalPorts returns distinct valid local TCP ports.
    const QVector<int> ports = gridlock::core::LocalSlurmBackend::allocateEphemeralLocalPorts(4);
    QCOMPARE(ports.size(), 4);
    QSet<int> uniquePorts;
    for (int p : ports) {
        QVERIFY(p > 0 && p <= 65535);
        uniquePorts.insert(p);
    }
    QCOMPARE(uniquePorts.size(), 4);

    // 5. Typed RankExecutionState round-trip.
    gridlock::RankState rs;
    rs.setExecutionState(gridlock::RankExecutionState::Stopped);
    QVERIFY(rs.isStopped() && !rs.isRunning() && rs.currentState == gridlock::RankExecutionState::Stopped &&
            rs.stateString() == QStringLiteral("stopped"));
    QCOMPARE(gridlock::toDisplayName(gridlock::RankExecutionState::Deadlock), QStringLiteral("DEADLOCK"));
    QVERIFY(gridlock::rankExecutionStateFromString(u"paused") == gridlock::RankExecutionState::Stopped);

    // 6. appearance/reduced_motion persistence round-trip.
    auto& cfg = gridlock::core::ConfigManager::instance();
    const bool origReduced = cfg.reducedMotion();
    cfg.setReducedMotion(true);
    QVERIFY(cfg.reducedMotion());
    cfg.loadConfig();
    QVERIFY(cfg.reducedMotion());
    cfg.setReducedMotion(false);
    QVERIFY(!cfg.reducedMotion());
    cfg.setReducedMotion(origReduced);

    // 7. Stale ephemeral ui_tests fake_gdb paths fall back cleanly to default "gdb".
    const auto origDbg = cfg.debuggerSettings();
    auto staleDbg = origDbg;
    staleDbg.gdbPath = QStringLiteral("/tmp/gridlock_ui_tests-nonexistent999/slurm_shims/fake_gdb");
    cfg.saveDebuggerSettings(staleDbg);
    QCOMPARE(cfg.debuggerSettings().gdbPath, QStringLiteral("gdb"));
    QCOMPARE(cfg.gdbPath(), QStringLiteral("gdb"));
    cfg.saveDebuggerSettings(origDbg);
}

void TestConfig::testSessionBreakpointsIniLogpointsTerminalRecoveryAndDeepPreview() {
    // 1. SessionManager stores rich breakpoints under [[session_breakpoints]] without clobbering [breakpoints] table.
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString wsToml = wsDir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    QVERIFY(QDir(wsDir.path()).mkpath(QStringLiteral(".gridlock")));
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("[breakpoints]\nsolver = [10, 20]\n");
    }
    gridlock::core::managers::SessionState st;
    gridlock::core::managers::SessionBreakpoint sbp;
    sbp.file = QStringLiteral("/tmp/solver.cpp");
    sbp.line = 42;
    sbp.condition = QStringLiteral("iter > 5");
    sbp.logMessage = QStringLiteral("iter={iter}");
    st.breakpoints.push_back(sbp);
    QVERIFY(gridlock::core::managers::SessionManager::instance().saveSession(wsToml, st));

    const auto parsedToml = toml::parse_file(wsToml.toStdString());
    QVERIFY(parsedToml["breakpoints"].is_table());
    QVERIFY(parsedToml["session_breakpoints"].is_array());
    const auto reloaded = gridlock::core::managers::SessionManager::instance().loadSession(wsToml);
    QVERIFY(reloaded.has_value());
    QCOMPARE(reloaded->breakpoints.size(), static_cast<size_t>(1));
    QCOMPARE(reloaded->breakpoints[0].line, 42);
    QCOMPARE(reloaded->breakpoints[0].condition, QStringLiteral("iter > 5"));

    // 2. No-workspace INI saveBreakpointConfigs round-trips logTemplate, isLogpoint, and autoContinue.
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setWorkspace(QString());
    gridlock::core::BreakpointConfig lp;
    lp.file = QStringLiteral("/tmp/halo.cpp");
    lp.line = 88;
    lp.isLogpoint = true;
    lp.logTemplate = QStringLiteral("rank={rank} step={step}");
    lp.autoContinue = true;
    cfg.saveBreakpointConfigs({lp}, QStringLiteral("ini_lp_target"));
    const auto restoredLps = cfg.breakpointConfigs(QStringLiteral("ini_lp_target"));
    QCOMPARE(restoredLps.size(), 1);
    QCOMPARE(restoredLps[0].logTemplate, QStringLiteral("rank={rank} step={step}"));
    QVERIFY(restoredLps[0].isLogpoint);
    QVERIFY(restoredLps[0].autoContinue);

    // 3. saveTerminalSettings recovers cleanly if `terminal` in config.toml was a non-table scalar.
    QTemporaryDir termIsoCfgDir;
    QVERIFY(termIsoCfgDir.isValid());
    const bool hadPrevTermCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevTermCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", termIsoCfgDir.path().toUtf8());
    auto restoreTermCfg = qScopeGuard([&]() {
        if (hadPrevTermCfg) {
            qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTermCfg);
        } else {
            qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        }
        cfg.loadConfig();
    });
    const QString cfgPath = QDir(gridlock::core::ConfigManager::configDirectory()).filePath(QStringLiteral("config.toml"));
    {
        QFile f(cfgPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("terminal = \"corrupt_scalar\"\n");
    }
    cfg.loadConfig();
    gridlock::core::TerminalSettings ts;
    ts.shellPath = QStringLiteral("/bin/sh");
    ts.fontFamily = QStringLiteral("Monospace");
    ts.fontSize = 11;
    cfg.saveTerminalSettings(ts);
    QCOMPARE(cfg.terminalSettings().shellPath, QStringLiteral("/bin/sh"));
    QCOMPARE(cfg.terminalSettings().fontSize, 11);

    // 4. SearchEverywhereEngine::loadFilePreviewSnippet returns non-empty snippets past line 300.
    const QString deepFile = wsDir.filePath(QStringLiteral("deep_source.cpp"));
    {
        QFile f(deepFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&f);
        for (int i = 1; i <= 400; ++i) {
            out << "int line_marker_" << i << " = " << i << "; // padding text to exceed 32KB over 400 lines ____________________\n";
        }
    }
    int startLine = 0;
    int highlightedBlock = -1;
    const QString snippet = gridlock::core::utils::SearchEverywhereEngine::loadFilePreviewSnippet(
        deepFile, 350, 15, &startLine, &highlightedBlock);
    QVERIFY(!snippet.isEmpty());
    QCOMPARE(startLine, 335);
    QCOMPARE(highlightedBlock, 15);
    QVERIFY(snippet.contains(QStringLiteral("> 350 | int line_marker_350")));
}

void TestConfig::testSaveBreakpointsPreservesSymbolicConfigs() {
    QTemporaryDir wsTmp;
    QVERIFY(wsTmp.isValid());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    cfg.setWorkspace(wsTmp.path());
    const QString target = QStringLiteral("sym_preserve_target");
    const QString srcFile = QDir(wsTmp.path()).filePath(QStringLiteral("main.cpp"));
    {
        QFile f(srcFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("int main() { return 0; }\n");
    }

    gridlock::core::BreakpointConfig lineBp;
    lineBp.file = srcFile;
    lineBp.line = 1;
    lineBp.condition = QStringLiteral("x == 1");
    gridlock::core::BreakpointConfig symBp;
    symBp.symbol = QStringLiteral("MPI_Barrier");
    symBp.condition = QStringLiteral("rank == 0");
    cfg.saveBreakpointConfigs({lineBp, symBp}, target);

    // Updating source-line breakpoints (even removing all file:line entries) must NOT prune symbolic rows.
    QHash<QString, QSet<int>> emptyLineBps;
    cfg.saveBreakpoints(emptyLineBps, target);
    const auto remaining = cfg.breakpointConfigs(target);
    QCOMPARE(remaining.size(), 1);
    QCOMPARE(remaining[0].symbol, QStringLiteral("MPI_Barrier"));
    QCOMPARE(remaining[0].condition, QStringLiteral("rank == 0"));

    cfg.setWorkspace(prevWs);
}

void TestConfig::testSaveSourceSubstitutionsPreservesTomlAndRejectsCorrupt() {
    QTemporaryDir wsTmp;
    QVERIFY(wsTmp.isValid());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    cfg.setWorkspace(wsTmp.path());

    const QString wsToml = wsTmp.filePath(QStringLiteral(".gridlock/workspace.toml"));
    QVERIFY(QDir(wsTmp.path()).mkpath(QStringLiteral(".gridlock")));
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("[appearance]\ntheme = \"nord_dark\"\n\n[breakpoints]\nmain = [12]\n");
    }

    cfg.saveSourceSubstitutions({{QStringLiteral("/build/src"), QStringLiteral("/local/src")}});
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString body = QString::fromUtf8(f.readAll());
        QVERIFY(body.contains(QStringLiteral("[appearance]")) && body.contains(QStringLiteral("nord_dark")));
        QVERIFY(body.contains(QStringLiteral("[breakpoints]")));
        QVERIFY(body.contains(QStringLiteral("/build/src")) && body.contains(QStringLiteral("/local/src")));
    }

    // Corrupt TOML must NOT be wiped by saveSourceSubstitutions(), and a .bak backup must be preserved.
    const QByteArray corruptBytes = "[appearance\ntheme = broken\n";
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(corruptBytes);
    }
    cfg.saveSourceSubstitutions({{QStringLiteral("/a"), QStringLiteral("/b")}});
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        QCOMPARE(f.readAll(), corruptBytes);
    }
    QVERIFY(QFileInfo::exists(wsToml + QStringLiteral(".bak")));

    cfg.setWorkspace(prevWs);
}

void TestConfig::testExecutionToolbarSettingsTomlRoundTrip() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const QByteArray prevEnv = qgetenv("GRIDLOCK_CONFIG_DIR");
    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_CONFIG_DIR");
    qputenv("GRIDLOCK_CONFIG_DIR", isoCfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(isoCfgDir.path());
    auto restore = qScopeGuard([&]() {
        gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
        if (hadEnv) qputenv("GRIDLOCK_CONFIG_DIR", prevEnv);
        else qunsetenv("GRIDLOCK_CONFIG_DIR");
        gridlock::core::ConfigManager::instance().loadConfig();
    });

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();

    QCOMPARE(cfg.showExecutionButtonLabels(), false);
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("standard"));

    int notifyCount = 0;
    QObject listenerCtx;
    cfg.registerExecutionToolbarStyleListener(&listenerCtx, [&]() { ++notifyCount; });

    cfg.setShowExecutionButtonLabels(true);
    cfg.setExecutionButtonSize(QStringLiteral("Large"));
    QCOMPARE(notifyCount, 2);
    QCOMPARE(cfg.showExecutionButtonLabels(), true);
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("large"));

    const QString tomlPath = cfg.configFilePath();
    QFile f(tomlPath);
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString rawToml = QString::fromUtf8(f.readAll());
    QVERIFY(rawToml.contains(QStringLiteral("[toolbar]")));
    QVERIFY(rawToml.contains(QStringLiteral("show_execution_button_labels = true")));
    QVERIFY(rawToml.contains(QStringLiteral("execution_button_size = 'large'")) ||
            rawToml.contains(QStringLiteral("execution_button_size = \"large\"")));

    // Reload from disk to verify TOML deserialization round-trip.
    cfg.loadConfig();
    QCOMPARE(cfg.showExecutionButtonLabels(), true);
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("large"));

    // Verify Compact, Standard, and invalid fallback normalization.
    cfg.setExecutionButtonSize(QStringLiteral("Compact"));
    cfg.loadConfig();
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("compact"));

    cfg.setExecutionButtonSize(QStringLiteral("unexpected_size"));
    cfg.loadConfig();
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("standard"));

    cfg.setShowExecutionButtonLabels(false);
    cfg.loadConfig();
    QCOMPARE(cfg.showExecutionButtonLabels(), false);
}

void TestConfig::testTerminalShellPersistenceRoundTrip() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restore = qScopeGuard([hadPrevCfg, prevCfg]() {
        if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
        else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        gridlock::core::ConfigManager::instance().loadConfig();
    });

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();

    // 1. Bare shell name "zsh" persists verbatim across full disk reload (never resets to /bin/sh).
    cfg.saveTerminalSettings({QStringLiteral("zsh"), QStringLiteral("JetBrains Mono"), 13});
    cfg.loadConfig();
    auto loaded = cfg.terminalSettings();
    QCOMPARE(loaded.shellPath, QStringLiteral("zsh"));
    QCOMPARE(loaded.fontFamily, QStringLiteral("JetBrains Mono"));
    QCOMPARE(loaded.fontSize, 13);

    // 2. Absolute shell path "/usr/bin/zsh" persists verbatim across full disk reload.
    cfg.saveTerminalSettings({QStringLiteral("/usr/bin/zsh"), QStringLiteral("FiraCode Nerd Font"), 12});
    cfg.loadConfig();
    loaded = cfg.terminalSettings();
    QCOMPARE(loaded.shellPath, QStringLiteral("/usr/bin/zsh"));
    QCOMPARE(loaded.fontFamily, QStringLiteral("FiraCode Nerd Font"));
    QCOMPARE(loaded.fontSize, 12);

    // 3. Clearing shell_path falls back cleanly to $SHELL or /bin/bash (never empty string).
    cfg.saveTerminalSettings({QString(), QStringLiteral("Monospace"), 11});
    cfg.loadConfig();
    loaded = cfg.terminalSettings();
    QVERIFY2(!loaded.shellPath.trimmed().isEmpty(),
             "Empty shell_path must fall back to $SHELL or /bin/bash");
}

void TestConfig::testKitppLoggerLevelFiltering() {
    using namespace gridlock::core::log;
    const LogLevel prevLevel = currentLogLevel();
    std::ostringstream capture;
    std::streambuf* prevClogBuf = std::clog.rdbuf(capture.rdbuf());
    auto restore = qScopeGuard([prevLevel, prevClogBuf]() { std::clog.rdbuf(prevClogBuf); setLogLevel(prevLevel); });
    auto emitAll = [&]() {
        capture.str(""); capture.clear();
        int evalCount = 0;
        auto mk = [&](const char* label) -> QString { ++evalCount; return QString::fromLatin1(label); };
        glLogError("test", mk("err_msg"));
        glLogWarn("test", mk("warn_msg"));
        glLogInfo("test", mk("info_msg"));
        glLogTrace("test", mk("trace_msg"));
        return std::pair<QString, int>(QString::fromStdString(capture.str()), evalCount);
    };

    setLogLevel(LogLevel::Off);
    const auto [offOut, offEval] = emitAll();
    QVERIFY(offOut.isEmpty());
    QCOMPARE(offEval, 0);

    setLogLevel(LogLevel::Warn);
    const auto [warnOut, warnEval] = emitAll();
    QCOMPARE(warnEval, 2);
    QVERIFY(warnOut.contains(QStringLiteral("[ERROR]")) && warnOut.contains(QStringLiteral("err_msg")));
    QVERIFY(warnOut.contains(QStringLiteral("[WARNING]")) && warnOut.contains(QStringLiteral("warn_msg")));
    QVERIFY(!warnOut.contains(QStringLiteral("info_msg")) && !warnOut.contains(QStringLiteral("trace_msg")));

    setLogLevel(LogLevel::Info);
    const auto [infoOut, infoEval] = emitAll();
    QCOMPARE(infoEval, 3);
    QVERIFY(infoOut.contains(QStringLiteral("[INFO]")) && infoOut.contains(QStringLiteral("info_msg")));
    QVERIFY(infoOut.contains(QStringLiteral("[WARNING]")) && !infoOut.contains(QStringLiteral("trace_msg")));

    setLogLevel(LogLevel::Trace);
    const auto [traceOut, traceEval] = emitAll();
    QCOMPARE(traceEval, 4);
    QVERIFY(traceOut.contains(QStringLiteral("[TRACE]")) && traceOut.contains(QStringLiteral("trace_msg")));
    QVERIFY(traceOut.contains(QStringLiteral("[gridlock][test]")));
}

void TestConfig::testTerminalLogLevelPersistenceAndRuntimeSync() {
    using namespace gridlock::core::log;
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const LogLevel prevLevel = currentLogLevel();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restore = qScopeGuard([hadPrevCfg, prevCfg, prevLevel]() {
        if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg); else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        gridlock::core::ConfigManager::instance().loadConfig();
        setLogLevel(prevLevel);
    });
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();
    QCOMPARE(cfg.terminalLogLevel(), QStringLiteral("warn"));
    for (const QString& lvl : {QStringLiteral("off"), QStringLiteral("info"), QStringLiteral("trace"), QStringLiteral("warn")}) {
        cfg.setTerminalLogLevel(lvl);
        QCOMPARE(logLevelToString(currentLogLevel()), lvl);
        cfg.loadConfig();
        QCOMPARE(cfg.terminalLogLevel(), lvl);
    }
}

QTEST_MAIN(TestConfig)
