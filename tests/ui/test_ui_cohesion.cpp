/**
 * @file test_ui_cohesion.cpp
 * @brief Integration tests for end-to-end step debugging, Slurm batch parsing/attach,
 *        GDB/MI nested-brace parsing, and State_v9 perspective/splitter persistence.
 */

#include "test_ui.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/widgets/DocksAndPanelsGridWidget.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include "../../src/core/Version.hpp"
#include "../../src/core/execution_control/EventPointRegistry.hpp"
#include "../../src/core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../src/core/hpc/system/LocalSlurmBackend.hpp"
#include "../../src/core/managers/BreakpointManager.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/dialogs/preferences/HpcSettingsPages.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/widgets/OpenMpInspectorWidget.hpp"
#include "../../src/ui/widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiMessageQueueWidget.hpp"
#include "../../src/ui/widgets/openmp/OpenMpTaskWidget.hpp"

/** @brief Verifies toolbar target/rank controls, debugger actions, and synchronized Run/Step/Stop loop. */
void TestMainWindowUI::testEndToEndStepDebuggingWorkflowAndToolbarState() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900); mainWindow.loadPreviewFixture();
    if (!mainWindow.findChild<gridlock::ui::SourceCodeView*>()) {
        const QString demoPath = QFileInfo::exists(QStringLiteral("tutorial/inspection_demo.cpp")) ? QStringLiteral("tutorial/inspection_demo.cpp") : QStringLiteral("../tutorial/inspection_demo.cpp");
        mainWindow.loadSourceFile(demoPath);
    }
    mainWindow.show(); QVERIFY(QTest::qWaitForWindowExposed(&mainWindow)); QApplication::processEvents();

    auto* targetCombo = mainWindow.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector"));
    auto* rankSpin = mainWindow.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
    QVERIFY2(targetCombo != nullptr && rankSpin != nullptr && targetCombo->count() >= 1, "MainToolbar must contain populated #toolbarTargetSelector and #toolbarRankSpin");

    auto findToolbarAction = [&mainWindow](const QString& labelSubstr) -> QAction* {
        for (QToolBar* tb : mainWindow.findChildren<QToolBar*>()) {
            for (QAction* act : tb->actions()) {
                QString t = act->text();
                t.remove(QLatin1Char('&'));
                if (t.contains(labelSubstr, Qt::CaseInsensitive)) return act;
            }
        }
        return nullptr;
    };
    QAction* runAction = findToolbarAction(QStringLiteral("Run Target"));
    QAction* stepAction = findToolbarAction(QStringLiteral("Step Over"));
    QAction* stopAction = findToolbarAction(QStringLiteral("Stop"));
    QVERIFY2(runAction != nullptr && stepAction != nullptr && stopAction != nullptr && findToolbarAction(QStringLiteral("Terminate Session")) == nullptr, "Run Target, Step Over, and single Stop action must exist on MainToolbar");

    mainWindow.stopTargetWorkflow(); QApplication::processEvents();
    QVERIFY2(!mainWindow.isDebugSessionActive() && runAction->isEnabled() && !stopAction->isEnabled(), "Idle state must enable Run Target and disable Stop");

    if (auto* sv = mainWindow.findChild<gridlock::ui::SourceCodeView*>()) sv->setBreakpoints(QSet<int>());
    rankSpin->setValue(4);
    mainWindow.startTargetWorkflow(); QApplication::processEvents();
    QVERIFY2(mainWindow.isDebugSessionActive() && stepAction->isEnabled() && stopAction->isEnabled(), "Active session must enable Step Over and Stop");

    auto* serverRack = mainWindow.findChild<gridlock::ui::ServerRackView*>();
    auto* disasmView = mainWindow.findChild<gridlock::ui::DisassemblyView*>();
    auto* regView = mainWindow.findChild<gridlock::ui::RegisterView*>();
    auto* sourceView = mainWindow.findChild<gridlock::ui::SourceCodeView*>();
    QVERIFY(serverRack != nullptr && disasmView != nullptr && regView != nullptr && sourceView != nullptr);
    QCOMPARE(serverRack->rankNodeCount(), 4);
    QCOMPARE(disasmView->currentAddress(), 0x00401120ULL);
    QVERIFY2(sourceView->executionLine() > 0, "SourceCodeView::executionLine() must be valid on startTargetWorkflow()");

    QVERIFY2(mainWindow.stepInstructionWorkflow(), "First stepInstructionWorkflow() must succeed"); QApplication::processEvents();
    QCOMPARE(disasmView->currentAddress(), 0x00401124ULL);
    QCOMPARE(serverRack->rankPcAddress(serverRack->selectedRank()), 0x00401124ULL);

    QVERIFY2(mainWindow.stepInstructionWorkflow(), "Second stepInstructionWorkflow() must succeed"); QApplication::processEvents();
    QCOMPARE(disasmView->currentAddress(), 0x00401125ULL);
    QCOMPARE(serverRack->rankPcAddress(serverRack->selectedRank()), 0x00401125ULL);
    QVERIFY2(sourceView->executionLine() > 0, "SourceCodeView::executionLine() must remain active across steps");

    auto* regTable = regView->findChild<QTableWidget*>(QStringLiteral("cutterRegisterTable")); QVERIFY(regTable != nullptr);
    bool foundRipMatch = false;
    for (int r = 0; r < regTable->rowCount(); ++r) {
        if (regTable->item(r, 0) && regTable->item(r, 0)->text().compare(QStringLiteral("rip"), Qt::CaseInsensitive) == 0 &&
            regTable->item(r, 1) && regTable->item(r, 1)->text().contains(QStringLiteral("401125"), Qt::CaseInsensitive)) foundRipMatch = true;
    }
    QVERIFY2(foundRipMatch, "RegisterView 'rip' row must update to 0x00401125 after second step");

    mainWindow.stopTargetWorkflow(); QApplication::processEvents();
    auto* statusLabel = mainWindow.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry")); QVERIFY(statusLabel != nullptr);
    QVERIFY2(!mainWindow.isDebugSessionActive() && !stopAction->isEnabled() &&
                 statusLabel->text().contains(QStringLiteral("STATUS: IDLE"), Qt::CaseInsensitive),
             "stopTargetWorkflow() must return session to STATUS: IDLE");
}

void TestMainWindowUI::testSlurmParserPersistenceAndLocalBackendWorkflow() {
    gridlock::tests::releaseSharedMainWindow(); auto& cfgInit = gridlock::core::ConfigManager::instance();
    const QString prevCfgPath = QString::fromUtf8(qgetenv("GRIDLOCK_TEST_CONFIG_DIR"));
    QTemporaryDir isolatedDir; QVERIFY(isolatedDir.isValid());
    struct ScopedIsolation {
        QString prev; gridlock::core::ConfigManager* cfg;
        ~ScopedIsolation() {
            if (qApp) qApp->setProperty("gridlock_non_interactive_slurm", QVariant());
            if (prev.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR"); else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prev.toUtf8());
            if (!prev.isEmpty()) { QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, prev); QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, prev); }
            if (cfg) cfg->loadConfig();
        }
    } isoGuard{prevCfgPath, &cfgInit};
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isolatedDir.path().toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, isolatedDir.path());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, isolatedDir.path());
    cfgInit.loadConfig(); qApp->setProperty("gridlock_non_interactive_slurm", true);

    // 1. Verify SlurmBatchParser round-trips -n vs --ntasks-per-node, quoted --job-name, --error, --mem-per-cpu, --chdir, --exclusive, and "{FILE}".
    {
        gridlock::ui::HpcIntegrationSettingsPage page;
        const QString scriptNtasks = QStringLiteral(
            "#!/bin/bash\n"
            "#SBATCH --job-name=\"my mpi job\"\n"
            "#SBATCH --nodes=2\n"
            "#SBATCH -n 8\n"
            "#SBATCH --cpus-per-task=2\n"
            "#SBATCH --mem-per-cpu=4G\n"
            "#SBATCH --exclusive\n"
            "#SBATCH --chdir=\"/scratch/my run\"\n"
            "#SBATCH -o out_%j.log\n"
            "#SBATCH -e err_%j.log\n"
            "module load gcc/13 openmpi/5\n"
            "srun \"{FILE}\"\n");
        QVERIFY(page.parseSlurmBatchScript(scriptNtasks));
        QCOMPARE(page.slurmFieldValue(QStringLiteral("job_name")), QStringLiteral("my mpi job"));
        QCOMPARE(page.slurmFieldValue(QStringLiteral("nodes")), QStringLiteral("2"));
        QCOMPARE(page.slurmFieldValue(QStringLiteral("ntasks_per_node")), QStringLiteral("4"));
        QCOMPARE(page.slurmFieldValue(QStringLiteral("ntasks")), QStringLiteral("8"));
        QCOMPARE(page.slurmFieldValue(QStringLiteral("mem_per_cpu")), QStringLiteral("4G"));
        QVERIFY(page.slurmFieldValue(QStringLiteral("mem")).isEmpty());
        QCOMPARE(page.slurmFieldValue(QStringLiteral("error")), QStringLiteral("err_%j.log"));
        QCOMPARE(page.slurmFieldValue(QStringLiteral("chdir")), QStringLiteral("/scratch/my run"));
        QCOMPARE(page.slurmFieldValue(QStringLiteral("exclusive")), QStringLiteral("true"));

        const QString regen = page.generateSlurmBatchScript();
        QVERIFY2(regen.contains(QStringLiteral("#SBATCH --job-name=\"my mpi job\"")), qPrintable(regen));
        QVERIFY2(regen.contains(QStringLiteral("#SBATCH --nodes=2")) && regen.contains(QStringLiteral("#SBATCH --ntasks=8")) &&
                 !regen.contains(QStringLiteral("--ntasks-per-node=8")), qPrintable(regen));
        QVERIFY2(regen.contains(QStringLiteral("#SBATCH --mem-per-cpu=4G")) && !regen.contains(QStringLiteral("#SBATCH --mem=")), qPrintable(regen));
        QVERIFY2(regen.contains(QStringLiteral("#SBATCH --error=err_%j.log")) &&
                 regen.contains(QStringLiteral("#SBATCH --chdir=\"/scratch/my run\"")) &&
                 regen.contains(QStringLiteral("#SBATCH --exclusive")) &&
                 regen.contains(QStringLiteral("srun \"{FILE}\"")), qPrintable(regen));

        gridlock::ui::HpcIntegrationSettingsPage reparsed;
        QVERIFY(reparsed.parseSlurmBatchScript(regen));
        QCOMPARE(reparsed.slurmFieldValue(QStringLiteral("job_name")), QStringLiteral("my mpi job"));
        QCOMPARE(reparsed.slurmFieldValue(QStringLiteral("ntasks")), QStringLiteral("8"));
        QCOMPARE(reparsed.slurmFieldValue(QStringLiteral("mem_per_cpu")), QStringLiteral("4G"));
        QCOMPARE(reparsed.slurmFieldValue(QStringLiteral("error")), QStringLiteral("err_%j.log"));

        const QString subbed = gridlock::ui::HpcIntegrationSettingsPage::substituteTargetBinary(
            regen, QStringLiteral("/work/space dir/build/solver"), QStringLiteral("--steps 5"));
        QVERIFY2(subbed.contains(QStringLiteral("srun \"/work/space dir/build/solver\" --steps 5")), qPrintable(subbed));
    }

    // 2. Verify all HPC Integration fields persist across PreferencesDialog Apply/OK without manual Sync click.
    const QList<QPair<QString, QString>> fieldPairs = {
        {QStringLiteral("ssh_host"), QStringLiteral("login.hpcc.ttu.edu")},
        {QStringLiteral("ssh_user"), QStringLiteral("raider42")},
        {QStringLiteral("ssh_key_path"), QStringLiteral("~/.ssh/id_ed25519_ttu")},
        {QStringLiteral("script_path"), QStringLiteral("/home/raider42/run.sbatch")},
        {QStringLiteral("job_name"), QStringLiteral("cfd_debug_run")},
        {QStringLiteral("account"), QStringLiteral("engr_alloc")},
        {QStringLiteral("partition"), QStringLiteral("nocona")},
        {QStringLiteral("qos"), QStringLiteral("debug")},
        {QStringLiteral("time"), QStringLiteral("00:30:00")},
        {QStringLiteral("nodes"), QStringLiteral("2")},
        {QStringLiteral("ntasks_per_node"), QStringLiteral("2")},
        {QStringLiteral("cpus_per_task"), QStringLiteral("4")},
        {QStringLiteral("mem"), QStringLiteral("32G")},
        {QStringLiteral("request_gpus"), QStringLiteral("true")},
        {QStringLiteral("gpu_type"), QStringLiteral("a100")},
        {QStringLiteral("gpus_per_node"), QStringLiteral("2")},
        {QStringLiteral("constraint"), QStringLiteral("rome")},
        {QStringLiteral("mpi_launcher"), QStringLiteral("srun --mpi=pmix")},
        {QStringLiteral("modules"), QStringLiteral("gcc/13.2 openmpi/5.0")},
        {QStringLiteral("output"), QStringLiteral("cfd_%j.out")},
        {QStringLiteral("error"), QStringLiteral("cfd_%j.err")},
        {QStringLiteral("mail_type"), QStringLiteral("FAIL")},
        {QStringLiteral("mail_user"), QStringLiteral("raider42@ttu.edu")},
        {QStringLiteral("sbatch_path"), QStringLiteral("/opt/slurm/bin/sbatch")},
        {QStringLiteral("squeue_path"), QStringLiteral("/opt/slurm/bin/squeue")},
        {QStringLiteral("scontrol_path"), QStringLiteral("/opt/slurm/bin/scontrol")},
        {QStringLiteral("spack_root"), QStringLiteral("/opt/ttu_spack")},
    };
    {
        gridlock::ui::PreferencesDialog prefs1;
        auto* hpcInt1 = prefs1.findChild<gridlock::ui::HpcIntegrationSettingsPage*>();
        QVERIFY(hpcInt1 != nullptr);
        for (const auto& [k, v] : fieldPairs) hpcInt1->setSlurmFieldValue(k, v);
        auto* btnBox = prefs1.findChild<QDialogButtonBox*>();
        QVERIFY(btnBox && btnBox->button(QDialogButtonBox::Ok));
        btnBox->button(QDialogButtonBox::Ok)->click();
        QApplication::processEvents();
    }
    {
        gridlock::ui::PreferencesDialog prefs2;
        auto* hpcInt2 = prefs2.findChild<gridlock::ui::HpcIntegrationSettingsPage*>();
        QVERIFY(hpcInt2 != nullptr);
        for (const auto& [k, v] : fieldPairs) {
            if (k == QStringLiteral("request_gpus") || k == QStringLiteral("gpu_type") || k == QStringLiteral("gpus_per_node")) continue;
            QCOMPARE(hpcInt2->slurmFieldValue(k), v);
        }
        QCOMPARE(hpcInt2->slurmFieldValue(QStringLiteral("gres_gpu")), QStringLiteral("a100:2"));
    }

    // 3. End-to-end MainWindow Slurm submission: never substitutes .cpp m_currentFile, maps node01:2345..node02:2348, attaches, and scancels on stop.
    const QString shimDir = isolatedDir.filePath(QStringLiteral("slurm_shims"));
    const QString projDir = isolatedDir.filePath(QStringLiteral("mpi project"));
    QVERIFY(QDir().mkpath(shimDir) && QDir().mkpath(projDir));
    auto writeExec = [](const QString& path, const QByteArray& body) {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        f.write(body);
        f.close();
        return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                                               QFileDevice::ReadGroup | QFileDevice::ExeGroup);
    };

    const QString cppFile = QDir(projDir).filePath(QStringLiteral("mini_mpi.cpp"));
    const QString binFile = QDir(projDir).filePath(QStringLiteral("mini_mpi"));
    {
        QFile sf(cppFile);
        QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
        sf.write("int main() { return 0; }\n");
        sf.close();
    }
    QProcess gxx;
    gxx.start(QStringLiteral("g++"), {QStringLiteral("-g"), QStringLiteral("-O0"), cppFile, QStringLiteral("-o"), binFile});
    QVERIFY(gxx.waitForFinished(15000) && gxx.exitCode() == 0 && QFileInfo(binFile).isExecutable());

    const QString capturedSbatch = QDir(shimDir).filePath(QStringLiteral("captured.sbatch"));
    const QString pollFile = QDir(shimDir).filePath(QStringLiteral("poll.cnt"));
    const QString scancelLog = QDir(shimDir).filePath(QStringLiteral("scancel.log"));
    const QString gdbCmdLog = QDir(shimDir).filePath(QStringLiteral("gdb_cmds.log"));
    const QString fakeGdb = QDir(shimDir).filePath(QStringLiteral("fake_gdb"));
    QVERIFY(writeExec(QDir(shimDir).filePath(QStringLiteral("sbatch")), QStringLiteral(
        "#!/bin/sh\ncp \"$2\" \"%1\"\necho \"77001\"\n").arg(capturedSbatch).toUtf8()));
    QVERIFY(writeExec(QDir(shimDir).filePath(QStringLiteral("squeue")), QStringLiteral(
        "#!/bin/sh\n"
        "for a in \"$@\"; do if [ \"$a\" = \"%N\" ]; then echo \"node[01-02]\"; exit 0; fi; done\n"
        "c=0; [ -f \"%1\" ] && c=$(cat \"%1\"); c=$((c+1)); echo \"$c\" > \"%1\"\n"
        "if [ \"$c\" -le 1 ]; then echo \"PENDING\"; else echo \"RUNNING\"; fi\n").arg(pollFile).toUtf8()));
    QVERIFY(writeExec(QDir(shimDir).filePath(QStringLiteral("scontrol")),
        "#!/bin/sh\nprintf 'node01\\nnode02\\n'\n"));
    QVERIFY(writeExec(QDir(shimDir).filePath(QStringLiteral("scancel")), QStringLiteral(
        "#!/bin/sh\necho \"$1\" >> \"%1\"\n").arg(scancelLog).toUtf8()));
    QVERIFY(writeExec(fakeGdb, QStringLiteral(
        "#!/bin/sh\n"
        "echo '=thread-group-added,id=\"i1\"'\n"
        "while IFS= read -r ln; do\n"
        "  echo \"$ln\" >> \"%1\"\n"
        "  case \"$ln\" in *-gdb-exit*) exit 0 ;; *-target-select*) echo '=thread-group-started,id=\"i1\",pid=\"42\"'; echo '*stopped,reason=\"signal-received\",signal-name=\"SIGTRAP\",frame={addr=\"0x00401120\",func=\"main\",args=[],file=\"%2\",fullname=\"%2\",line=\"1\"},thread-id=\"1\",stopped-threads=\"all\"'; echo '^connected' ;; *) echo '^done' ;; esac\n"
        "done\n").arg(gdbCmdLog, cppFile).toUtf8()));

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.saveSshSettings({});
    auto dbg = cfg.debuggerSettings(); dbg.gdbPath = fakeGdb; cfg.saveDebuggerSettings(dbg);
    auto ps = cfg.loadProjectSettings(); ps.customGdbPath = fakeGdb.toStdString(); cfg.saveProjectSettings(ps);
    auto sl = cfg.slurmSettings();
    sl.sbatchPath = QDir(shimDir).filePath(QStringLiteral("sbatch"));
    sl.squeuePath = QDir(shimDir).filePath(QStringLiteral("squeue"));
    sl.scontrolPath = QDir(shimDir).filePath(QStringLiteral("scontrol"));
    sl.nodes = 2; sl.tasksPerNode = 2;
    sl.scriptTemplate = QStringLiteral("#!/bin/bash\n#SBATCH --nodes=2\n#SBATCH --ntasks-per-node=2\nsrun \"{FILE}\"\n");
    cfg.saveSlurmSettings(sl);

    auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800); mw.show(); QApplication::processEvents();
    auto* slurmBackend = dynamic_cast<gridlock::core::LocalSlurmBackend*>(mw.hpcBackend());
    QVERIFY(slurmBackend != nullptr); slurmBackend->setPollInterval(std::chrono::milliseconds(20));

    // Open the .cpp source file so m_currentFile is a .cpp file, while loading the compiled binary target.
    QVERIFY(mw.loadBinaryTarget(binFile));
    QCOMPARE(mw.activeTargetBinaryPath(), QFileInfo(binFile).absoluteFilePath());
    mw.loadSourceFile(cppFile);
    QVERIFY(mw.onSubmitSlurmJob());

    QTRY_VERIFY_WITH_TIMEOUT(mw.isDebugSessionActive() && mw.serverRackView()->count() == 4, 6000);
    const QStringList expectedEndpoints{
        QStringLiteral("node01:2345"), QStringLiteral("node01:2346"),
        QStringLiteral("node02:2347"), QStringLiteral("node02:2348")};
    QCOMPARE(slurmBackend->resolvedComputeEndpoints(), expectedEndpoints);

    QFile cap(capturedSbatch);
    QVERIFY(cap.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString capBody = QString::fromUtf8(cap.readAll());
    QVERIFY2(capBody.contains(QStringLiteral("\"%1\"").arg(binFile)) && !capBody.contains(cppFile),
             "Staged sbatch script must launch the compiled binary and never substitute the .cpp source path");

    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QFile gf(gdbCmdLog);
        if (!gf.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
        const QString g = QString::fromUtf8(gf.readAll());
        return g.contains(QStringLiteral("extended-remote node01:2345")) && g.contains(QStringLiteral("extended-remote node01:2346")) &&
               g.contains(QStringLiteral("extended-remote node02:2347")) && g.contains(QStringLiteral("extended-remote node02:2348"));
    })(), 4000);

    mw.stopTargetWorkflow();
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QFile sf(scancelLog);
        return sf.open(QIODevice::ReadOnly | QIODevice::Text) && QString::fromUtf8(sf.readAll()).trimmed().contains(QStringLiteral("77001"));
    })(), 3000);
}

void TestMainWindowUI::testGdbMiNestedBraceLocalsAndStoppedFrame() {
    gridlock::GdbRankCoordinator coord; coord.initializeMockSession(1);
    QJsonArray lastLocals; QString stoppedFile, stoppedFunc; int stoppedLine = -1; uint64_t stoppedPc = 0;
    connect(&coord, &gridlock::GdbRankCoordinator::localsUpdated, this, [&](int, const QJsonArray& locals) { lastLocals = locals; });
    connect(&coord, &IBackendCoordinator::rankStopped, this, [&](int, int, const QString&, const QString& file, int line, const QString& func, uint64_t pc) {
        stoppedFile = file; stoppedLine = line; stoppedFunc = func; stoppedPc = pc;
    });
    coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={args=[{name=\"v\",value=\"{1, 2, 3}\"},{name=\"s\",value=\"\\\"brace}here\\\"\"}],addr=\"0x401234\",func=\"solveStep\",file=\"solver.cpp\",fullname=\"/tmp/solver.cpp\",line=\"42\",arch=\"i386:x86-64\"},thread-id=\"1\"\n"));
    QVERIFY(stoppedFile == QStringLiteral("/tmp/solver.cpp") && stoppedLine == 42 && stoppedFunc == QStringLiteral("solveStep") && stoppedPc == uint64_t{0x401234});

    coord.processGdbOutput(0, QStringLiteral("201^done,variables=[{name=\"vec\",type=\"std::vector<int>\",value=\"std::vector of length 3, capacity 4 = {10, 20, 30}\"},{name=\"m\",type=\"std::map<int, Point>\",value=\"std::map with 2 elements = {[1] = {x = 2}, [3] = {x = 4}}\"},{name=\"msg\",type=\"const char *\",value=\"\\\"hello {world}\\\"\"},{name=\"grid\",type=\"Type grid_t\",value=\"( nx = 4, ny = 6, origin = ( 0.0, 0.0 ) )\"}]\n"));
    QCOMPARE(lastLocals.size(), 4);
    QCOMPARE(lastLocals[0].toObject().value(QStringLiteral("name")).toString(), QStringLiteral("vec"));
    QCOMPARE(lastLocals[0].toObject().value(QStringLiteral("value")).toString(), QStringLiteral("std::vector of length 3, capacity 4 = {10, 20, 30}"));
    QCOMPARE(lastLocals[1].toObject().value(QStringLiteral("value")).toString(), QStringLiteral("std::map with 2 elements = {[1] = {x = 2}, [3] = {x = 4}}"));
    QCOMPARE(lastLocals[2].toObject().value(QStringLiteral("value")).toString(), QStringLiteral("\"hello {world}\""));
    QCOMPARE(lastLocals[3].toObject().value(QStringLiteral("value")).toString(), QStringLiteral("( nx = 4, ny = 6, origin = ( 0.0, 0.0 ) )"));

    coord.processGdbOutput(0, QStringLiteral("201^done,variables=[{name=\"trunc\",value=\"unclosed {brace\n"));
    QCOMPARE(lastLocals.size(), 0);

    auto& mw = gridlock::tests::acquireSharedMainWindow(); mw.setWorkspacePerspective(QStringLiteral("Debug")); mw.setCoordinator(&coord);
    QApplication::processEvents(); QVERIFY(mw.disassemblyView() != nullptr);
    QStringList sentCmds;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, this, [&](int, const QString& cmd) { sentCmds.append(cmd); });
    coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",disp=\"keep\",bkptno=\"9\",frame={addr=\"0x4011a0\",func=\"??\",args=[],file=\"??\"},thread-id=\"1\"\n"));
    QApplication::processEvents();
    QVERIFY(coord.getRankState(0).isStopped() && coord.getRankState(0).currentFunction == QStringLiteral("??") && coord.getRankState(0).registers.value(16) == QStringLiteral("0x4011a0") && coord.getRankState(0).currentFile.isEmpty());
    QVERIFY(!sentCmds.contains(QStringLiteral("-exec-continue")) && !mw.disassemblyView()->isHidden() && mw.disassemblyView()->currentAddress() == uint64_t{0x4011a0});
    sentCmds.clear();
    coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"solib-event\",frame={addr=\"0x7ffff7fd1000\",func=\"_dl_debug_state\",file=\"??\"}\n"));
    QVERIFY(coord.getRankState(0).isRunning() && sentCmds.contains(QStringLiteral("-exec-continue")));
    mw.setCoordinator(nullptr);
}

void TestMainWindowUI::testStartupStateV9PerspectiveAndSplitterPersistence() {
    auto cleanStateV9 = []() {
        QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
        for (const char* k : {"MainWindow/Geometry_v9", "MainWindow/State_v9", "MainWindow/Perspective_v9",
                              "MainWindow/BottomRailGroup_v9", "MainWindow/BottomActiveTab_v9",
                              "MainWindow/FloatingDocks_v9", "MainWindow/FloatingDockRect_v9_WatchExpressionsDock",
                              "MainWindow/Splitter_v9_MasterHorizontalSplitter", "MainWindow/Splitter_v9_MainVerticalSplitter"}) {
            s.remove(QLatin1String(k));
        }
        s.sync();
    };
    struct StateGuard { decltype(cleanStateV9) fn; ~StateGuard() { fn(); } } guard{cleanStateV9};
    cleanStateV9();
    gridlock::tests::releaseSharedMainWindow();

    QList<int> savedHorizSizes, savedVertSizes;
    {
        gridlock::ui::MainWindow mw1; mw1.resize(1440, 900);
        QCOMPARE(mw1.property("gl_toolbar_rebuild_count").toInt(), 1);
        mw1.setWorkspacePerspective(QStringLiteral("Debug"));
        auto* varsDock = mw1.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
        auto* pluginDock = mw1.findChild<QDockWidget*>(QStringLiteral("PluginReportDock"));
        auto* hSplit = mw1.findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
        auto* vSplit = mw1.findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
        QVERIFY(varsDock && pluginDock && hSplit && vSplit && mw1.disassemblyView());
        varsDock->setVisible(true); pluginDock->setVisible(true); mw1.disassemblyView()->setVisible(true);
        (void)mw1.gdbConsoleWidget();
        if (auto* gdbConsole = mw1.findChild<QWidget*>(QStringLiteral("GdbConsoleWidget"))) {
            mw1.activateBottomTab(gdbConsole);
        }
        hSplit->setSizes({540, 360}); vSplit->setSizes({480, 380});
        savedHorizSizes = hSplit->sizes(); savedVertSizes = vSplit->sizes();
        mw1.setProperty("gl_persist_window_state", true); QVERIFY(mw1.close());
    }
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    QVERIFY(s.value(QStringLiteral("MainWindow/Perspective_v9")).toString() == QStringLiteral("Debug") && s.contains(QStringLiteral("MainWindow/State_v9")));
    QVERIFY(s.value(QStringLiteral("MainWindow/BottomActiveTab_v9")).toString() == QStringLiteral("GdbConsoleWidget"));

    gridlock::ui::MainWindow mw2;
    QCOMPARE(mw2.property("gl_toolbar_rebuild_count").toInt(), 1);
    auto* dbgBtn = mw2.findChild<QPushButton*>(QStringLiteral("perspectiveDebugBtn"));
    auto* srcBtn = mw2.findChild<QPushButton*>(QStringLiteral("perspectiveSourceBtn"));
    auto* varsDock2 = mw2.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    auto* pluginDock2 = mw2.findChild<QDockWidget*>(QStringLiteral("PluginReportDock"));
    auto* watchDock2 = mw2.findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
    auto* bottomTabs2 = mw2.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    auto* hSplit2 = mw2.findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
    auto* vSplit2 = mw2.findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
    QVERIFY(dbgBtn && srcBtn && varsDock2 && pluginDock2 && watchDock2 && bottomTabs2 && hSplit2 && vSplit2 && mw2.disassemblyView());
    QVERIFY(dbgBtn->isChecked() && !srcBtn->isChecked() && !varsDock2->isHidden() && !pluginDock2->isHidden() && !mw2.disassemblyView()->isHidden());
    QVERIFY2(bottomTabs2->currentWidget() && bottomTabs2->currentWidget()->objectName() == QStringLiteral("GdbConsoleWidget"),
             "Active bottom console tab must persist across restart");
    QCOMPARE(hSplit2->sizes(), savedHorizSizes); QCOMPARE(vSplit2->sizes(), savedVertSizes);

    // Verify custom-floated dock state & geometry persist alongside State_v9 across restart (LAYOUT-019).
    {
        mw2.toggleDockFloating(watchDock2);
        QVERIFY(mw2.isDockFloating(watchDock2));
        mw2.setProperty("gl_persist_window_state", true);
        QVERIFY(mw2.close());
        QSettings sf(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
        QVERIFY(sf.value(QStringLiteral("MainWindow/FloatingDocks_v9")).toStringList().contains(QStringLiteral("WatchExpressionsDock")));
        gridlock::ui::MainWindow mwFloatRestored;
        auto* watchDock3 = mwFloatRestored.findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
        QVERIFY2(watchDock3 && mwFloatRestored.isDockFloating(watchDock3),
                 "Custom-floated WatchExpressionsDock must persist across restart");
        mwFloatRestored.redockAllFloatingPanels();
    }

    // Verify off-screen saved Geometry_v9 clamps cleanly onto primaryScreen()->availableGeometry().
    if (QScreen* primary = QGuiApplication::primaryScreen(); primary && primary->availableGeometry().isValid()) {
        QWidget offscreenProbe;
        offscreenProbe.setGeometry(6000, 4000, 1280, 800);
        s.setValue(QStringLiteral("MainWindow/Geometry_v9"), offscreenProbe.saveGeometry());
        s.sync();
        gridlock::ui::MainWindow mwClamped;
        const QRect avail = primary->availableGeometry();
        QVERIFY2(avail.contains(mwClamped.geometry()) || avail.intersects(mwClamped.geometry()),
                 qPrintable(QStringLiteral("Offscreen restored geometry not clamped: geom=(%1,%2 %3x%4) avail=(%5,%6 %7x%8)")
                                .arg(mwClamped.x()).arg(mwClamped.y()).arg(mwClamped.width()).arg(mwClamped.height())
                                .arg(avail.x()).arg(avail.y()).arg(avail.width()).arg(avail.height())));
        QVERIFY2(mwClamped.x() >= avail.left() - 32 && mwClamped.y() >= avail.top() - 32 &&
                 mwClamped.x() < avail.right() && mwClamped.y() < avail.bottom(),
                 qPrintable(QStringLiteral("Clamped position out of primary availableGeometry: (%1,%2)").arg(mwClamped.x()).arg(mwClamped.y())));
        mwClamped.move(6000, 4000);
        mwClamped.clampGeometryToAvailableScreens();
        QVERIFY2(avail.contains(mwClamped.geometry()),
                 qPrintable(QStringLiteral("Direct clampGeometryToAvailableScreens() failed: geom=(%1,%2 %3x%4) avail=(%5,%6 %7x%8)")
                                .arg(mwClamped.x()).arg(mwClamped.y()).arg(mwClamped.width()).arg(mwClamped.height())
                                .arg(avail.x()).arg(avail.y()).arg(avail.width()).arg(avail.height())));
    }

    auto* viewMenu = mw2.findChild<QMenu*>(QStringLiteral("menuView")); QVERIFY(viewMenu != nullptr);
    viewMenu->setTitle(QStringLiteral("View")); mw2.registerViewMenuToolbarAndDockActions();
    QVERIFY(viewMenu->findChild<QMenu*>(QStringLiteral("menuViewToolbars")) != nullptr && viewMenu->actions().size() >= 6);
    QVERIFY(viewMenu->findChild<QMenu*>(QStringLiteral("menuViewDocks")) == nullptr);
    QVERIFY(viewMenu->findChild<QMenu*>(QStringLiteral("menuViewBottomPanels")) == nullptr);
    auto* docksPanelsAct = mw2.findChild<QAction*>(QStringLiteral("actionViewDocksAndPanels"));
    QVERIFY2(docksPanelsAct != nullptr && docksPanelsAct->text().contains(QStringLiteral("Docks")),
             "View menu must expose Docks & Panels... action");
    QVERIFY2(mw2.findChild<QAction*>(QStringLiteral("actionDockToggle_BreakpointsDock")) != nullptr,
             "MainWindow must keep Breakpoints dock toggle action registered");
}

void TestMainWindowUI::testMpiDatatypePreviewAndCollectiveValidation() {
    using namespace gridlock::core;
    using namespace gridlock::core::mpi;
    using namespace gridlock::ui;

    MpiQueueAnalyzer analyzer;
    MpiQueueEntry send = MpiQueueEntry::makeActiveSend(0, 1, 5, 16, QStringLiteral("MPI_COMM_WORLD"), 0xA010,
                                                       QStringLiteral("halo.cpp"), 24);
    send.datatypeSignature = QStringLiteral("struct{i32,f64}");
    send.elementCount = 1;
    send.payloadPreview = QStringLiteral("[{i32=42, f64=3.125}]");

    MpiQueueEntry recv = MpiQueueEntry::makePostedReceive(1, 0, 5, 16, QStringLiteral("MPI_COMM_WORLD"), 0xA020,
                                                          QStringLiteral("halo.cpp"), 31);
    recv.datatypeSignature = QStringLiteral("f64");
    recv.elementCount = 2;

    analyzer.setRankQueueEntries(0, {}, {}, {send});
    analyzer.setRankQueueEntries(1, {recv}, {}, {});

    MpiCollectiveCallRecord c0;
    c0.rank = 0;
    c0.primitive = QStringLiteral("MPI_Allreduce");
    c0.opName = QStringLiteral("MPI_SUM");
    c0.datatypeSignature = QStringLiteral("f64");
    c0.elementCount = 4;
    c0.seqOrder = 0;
    c0.enterNs = 2'000'000'000ULL;

    MpiCollectiveCallRecord c3 = c0;
    c3.rank = 3;
    c3.opName = QStringLiteral("MPI_MAX");
    c3.enterNs = 2'035'000'000ULL;
    c3.callsiteFile = QStringLiteral("solver.cpp");
    c3.callsiteLine = 118;

    analyzer.recordCollectiveCall(c0);
    analyzer.recordCollectiveCall(c3);

    const MpiQueueSnapshot snap = analyzer.snapshot();

    MpiMessageQueueWidget queueWidget;
    queueWidget.updateSnapshot(snap);
    auto* qTable = queueWidget.findChild<QTableWidget*>(QStringLiteral("mpiMessageQueueTable"));
    QVERIFY(qTable != nullptr);
    QCOMPARE(qTable->columnCount(), 9);
    QCOMPARE(qTable->rowCount(), 2);

    bool sawDecodedPreview = false;
    bool sawDtypeMismatch = false;
    for (int r = 0; r < qTable->rowCount(); ++r) {
        const QString statusTxt = qTable->item(r, 7) ? qTable->item(r, 7)->text() : QString();
        const QString previewTxt = qTable->item(r, 8) ? qTable->item(r, 8)->text() : QString();
        if (previewTxt.contains(QStringLiteral("struct{i32,f64}: [{i32=42, f64=3.125}]"))) {
            sawDecodedPreview = true;
        }
        if (statusTxt.contains(QStringLiteral("DATATYPE MISMATCH"))) {
            sawDtypeMismatch = true;
        }
    }
    QVERIFY(sawDecodedPreview);
    QVERIFY(sawDtypeMismatch);

    CollectiveAlignmentWidget collWidget;
    collWidget.updateSemanticValidation(snap.collectiveFindings, snap.lateRank);
    QVERIFY(collWidget.semanticFindingCount() >= 2);
    QVERIFY(collWidget.jumpToLateRankButton() != nullptr);
    QVERIFY(collWidget.jumpToLateRankButton()->isEnabled());
    QCOMPARE(collWidget.lateRankId(), 3);
    QVERIFY(collWidget.summaryLabel()->text().contains(QStringLiteral("SEMANTIC ERROR")));

    QSignalSpy lateSpy(&collWidget, &CollectiveAlignmentWidget::jumpToLateRankRequested);
    QSignalSpy callerSpy(&collWidget, &CollectiveAlignmentWidget::jumpToCallerRequested);
    collWidget.jumpToLateRankButton()->click();
    QCOMPARE(lateSpy.size(), 1);
    QCOMPARE(lateSpy.first().at(0).toInt(), 3);
    QCOMPARE(lateSpy.first().at(1).toString(), QStringLiteral("solver.cpp"));
    QCOMPARE(lateSpy.first().at(2).toInt(), 118);
    QCOMPARE(callerSpy.size(), 1);

    // Also verify straggler fallback from CollectiveAlignmentGroup when no SHM timestamps exist.
    collWidget.clearMatrix();
    QVERIFY(!collWidget.jumpToLateRankButton()->isEnabled());
    CollectiveAlignmentGroup gBarrier;
    gBarrier.callerLocation = QStringLiteral("main.cpp:80");
    gBarrier.callerFile = QStringLiteral("main.cpp");
    gBarrier.callerLine = 80;
    gBarrier.collective = QStringLiteral("MPI_Barrier");
    gBarrier.ranks = {0, 1, 2};
    gBarrier.rankSetLabel = QStringLiteral("0-2");
    gBarrier.status = QStringLiteral("WAITING");
    CollectiveAlignmentGroup gStraggler;
    gStraggler.callerLocation = QStringLiteral("work.cpp:44");
    gStraggler.callerFile = QStringLiteral("work.cpp");
    gStraggler.callerLine = 44;
    gStraggler.collective = QString();
    gStraggler.ranks = {3};
    gStraggler.rankSetLabel = QStringLiteral("3");
    gStraggler.status = QStringLiteral("DIVERGED");
    gStraggler.isMismatch = true;
    collWidget.updateGroups({gBarrier, gStraggler}, true);
    QVERIFY(collWidget.jumpToLateRankButton()->isEnabled());
    QCOMPARE(collWidget.lateRankId(), 3);
}

void TestMainWindowUI::testViewDocksPanelsIconsAndOpenMpSubTabs() {
    using namespace gridlock::core::hpc;
    using namespace gridlock::ui;

    MainWindow& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
    mw.show();
    mw.resetDefaultWindowLayout();
    mw.setEditorViewMode(MainWindow::EditorViewMode::SourceOnly);
    QApplication::processEvents();

    QVERIFY2(mw.findChild<QMenu*>(QStringLiteral("menuViewDocks")) == nullptr,
             "3-column Docks & Panels popup submenu must be moved out of View menu into Preferences");
    QVERIFY2(mw.findChild<QMenu*>(QStringLiteral("menuViewBottomPanels")) == nullptr,
             "Redundant View -> Bottom Panels submenu must be removed");
    auto* docksPanelsAct = mw.findChild<QAction*>(QStringLiteral("actionViewDocksAndPanels"));
    QVERIFY(docksPanelsAct != nullptr);
    QVERIFY(docksPanelsAct->text().contains(QStringLiteral("Docks")));
    QVERIFY(docksPanelsAct->text().contains(QStringLiteral("Panels")));

    // Triggering View -> Docks & Panels... must open PreferencesDialog directly to the Docks & Panels tab.
    {
        bool openedToDocksTab = false;
        QTimer::singleShot(0, [&]() {
            if (auto* dlg = qobject_cast<PreferencesDialog*>(QApplication::activeModalWidget())) {
                auto* stack = dlg->findChild<QStackedWidget*>();
                auto* catTree = dlg->categoryTree();
                if (stack && catTree && catTree->currentItem() &&
                    catTree->currentItem()->text(0) == QStringLiteral("Docks & Panels") &&
                    dlg->docksPanelsPage() != nullptr &&
                    stack->currentWidget() &&
                    stack->currentWidget()->findChild<DocksPanelsSettingsPage*>(QStringLiteral("preferencesDocksPanelsPage")) == dlg->docksPanelsPage()) {
                    openedToDocksTab = true;
                }
                dlg->reject();
            }
        });
        docksPanelsAct->trigger();
        QApplication::processEvents();
        QVERIFY2(openedToDocksTab, "View -> Docks & Panels... must open PreferencesDialog directly to the Docks & Panels tab");
    }

    PreferencesDialog prefs(&mw);
    prefs.selectCategoryPage(11);
    prefs.show();
    QApplication::processEvents();
    QVERIFY(prefs.docksPanelsPage() != nullptr);
    auto* gridWidget = prefs.docksPanelsPage()->gridWidget();
    QVERIFY2(gridWidget != nullptr, "Preferences -> Docks & Panels must host multi-column DocksAndPanelsGridWidget");

    QSet<QString> seenLabels;
    for (QToolButton* btn : gridWidget->panelButtons()) {
        QVERIFY(btn != nullptr);
        QCOMPARE(btn->objectName(), QStringLiteral("DocksPanelToggleBtn"));
        QVERIFY(btn->isCheckable());
        QVERIFY2(!btn->text().trimmed().isEmpty(), "Panel toggle button must have non-empty text");
        QVERIFY2(!btn->icon().isNull(), qPrintable(QStringLiteral("Missing icon for panel button: %1").arg(btn->text())));
        QVERIFY2(!seenLabels.contains(btn->text()),
                 qPrintable(QStringLiteral("Duplicate panel label in Docks & Panels: %1").arg(btn->text())));
        seenLabels.insert(btn->text());
    }

    for (const QString& expected : {
             QStringLiteral("Project / Files"), QStringLiteral("Variables"), QStringLiteral("Watch"),
             QStringLiteral("Call Stack"), QStringLiteral("Breakpoints"), QStringLiteral("Symbols"),
             QStringLiteral("Server Rack"), QStringLiteral("Disassembly / CFG"), QStringLiteral("Registers & SIMD"),
             QStringLiteral("Memory View"), QStringLiteral("GDB / LLDB Console"), QStringLiteral("Evaluator"),
             QStringLiteral("Differential Grid"), QStringLiteral("MPI Diagnostics"),
             QStringLiteral("MPI Message Queue"), QStringLiteral("Collective Alignment"),
             QStringLiteral("OpenMP Inspector"), QStringLiteral("Package Manager"), QStringLiteral("Build Output"),
             QStringLiteral("Program Output"), QStringLiteral("Find in Files"), QStringLiteral("Terminal"),
             QStringLiteral("Reference Manual")}) {
        QVERIFY2(seenLabels.contains(expected),
                 qPrintable(QStringLiteral("Missing expected Docks & Panels entry: %1").arg(expected)));
    }
    auto* showActiveFooterBtn =
        gridWidget->footerButtonForActionName(QStringLiteral("actionShowActiveSessionPanels"));
    auto* resetLayoutFooterBtn =
        gridWidget->footerButtonForActionName(QStringLiteral("actionDocksResetDefaultLayout"));
    QVERIFY(showActiveFooterBtn != nullptr);
    QVERIFY(resetLayoutFooterBtn != nullptr);
    QCOMPARE(gridWidget->footerButtons().size(), 2);
    QCOMPARE(showActiveFooterBtn->objectName(), QStringLiteral("DocksPanelFooterBtn"));
    QCOMPARE(resetLayoutFooterBtn->objectName(), QStringLiteral("DocksPanelFooterBtn"));

    // Verify offscreen geometry, visibility, and theme-switch QSS refresh under both dark and light themes.
    {
        using gridlock::core::managers::ThemeManager;
        using gridlock::core::managers::ThemePolarity;
        auto& tm = ThemeManager::instance();
        const QString prevThemeId = tm.activeThemeId();
        const ThemePolarity prevPolarity = tm.isDarkMode() ? ThemePolarity::Dark : ThemePolarity::Light;
        auto restoreThemeGuard = qScopeGuard([&tm, prevThemeId, prevPolarity]() {
            if (!prevThemeId.isEmpty()) {
                tm.setTheme(prevThemeId, prevPolarity, ThemeManager::ThemePersistence::Transient);
            }
        });

        auto verifyGridButtonGeometry = [&](const char* themeLabel) {
            QApplication::processEvents();
            QVERIFY2(gridWidget->panelButtons().size() >= 23, themeLabel);
            for (QToolButton* btn : gridWidget->panelButtons()) {
                QVERIFY(btn != nullptr);
                QCOMPARE(btn->objectName(), QStringLiteral("DocksPanelToggleBtn"));
                QVERIFY2(btn->isVisible(),
                         qPrintable(QStringLiteral("[%1] Panel button not visible: %2").arg(QLatin1String(themeLabel), btn->text())));
                QVERIFY2(!btn->text().trimmed().isEmpty(),
                         qPrintable(QStringLiteral("[%1] Panel button has empty text").arg(QLatin1String(themeLabel))));
                QVERIFY2(btn->height() >= 26,
                         qPrintable(QStringLiteral("[%1] Panel button collapsed (%2px): %3")
                                        .arg(QLatin1String(themeLabel)).arg(btn->height()).arg(btn->text())));
                QVERIFY2(btn->width() >= 120,
                         qPrintable(QStringLiteral("[%1] Panel button too narrow (%2px): %3")
                                        .arg(QLatin1String(themeLabel)).arg(btn->width()).arg(btn->text())));
            }
            const QVector<QToolButton*> footerBtns = gridWidget->footerButtons();
            QCOMPARE(footerBtns.size(), 2);
            for (QToolButton* btn : footerBtns) {
                QVERIFY(btn != nullptr);
                QCOMPARE(btn->objectName(), QStringLiteral("DocksPanelFooterBtn"));
                QVERIFY2(btn->isVisible(),
                         qPrintable(QStringLiteral("[%1] Footer button not visible: %2").arg(QLatin1String(themeLabel), btn->text())));
                QVERIFY2(!btn->text().trimmed().isEmpty(),
                         qPrintable(QStringLiteral("[%1] Footer button has empty text").arg(QLatin1String(themeLabel))));
                QVERIFY2(btn->height() >= 26,
                         qPrintable(QStringLiteral("[%1] Footer button collapsed (%2px): %3")
                                        .arg(QLatin1String(themeLabel)).arg(btn->height()).arg(btn->text())));
                QVERIFY2(btn->width() >= 120,
                         qPrintable(QStringLiteral("[%1] Footer button too narrow (%2px): %3")
                                        .arg(QLatin1String(themeLabel)).arg(btn->width()).arg(btn->text())));
            }
        };

        tm.setTheme(QStringLiteral("gridlock_slate"), ThemePolarity::Dark, ThemeManager::ThemePersistence::Transient);
        QApplication::processEvents();
        const QString darkCss = gridWidget->styleSheet();
        QVERIFY(darkCss.contains(QStringLiteral("QToolButton#DocksPanelToggleBtn")));
        QVERIFY(darkCss.contains(QStringLiteral("QToolButton#DocksPanelFooterBtn")));
        verifyGridButtonGeometry("gridlock_slate");

        tm.setTheme(QStringLiteral("one_light"), ThemePolarity::Light, ThemeManager::ThemePersistence::Transient);
        QApplication::processEvents();
        const QString lightCss = gridWidget->styleSheet();
        QVERIFY(lightCss.contains(QStringLiteral("QToolButton#DocksPanelToggleBtn")));
        QVERIFY(lightCss.contains(QStringLiteral("QToolButton#DocksPanelFooterBtn")));
        QVERIFY2(lightCss != darkCss,
                 "Theme switch must re-apply scoped Docks & Panels QSS with new palette tokens");
        verifyGridButtonGeometry("one_light");
    }

    // Verify no secondary stacked OpenMpInspectorDock sits below the bottom dock;
    // instead, Threading / OpenMP sits directly below MPI on the bottom-left activity rail.
    QVERIFY2(mw.findChild<QDockWidget*>(QStringLiteral("OpenMpInspectorDock")) == nullptr,
             "OpenMP Inspector must be hosted in the bottom Threading rail category, not a stacked bottom dock");
    auto* bottomRail = mw.findChild<QWidget*>(QStringLiteral("bottomToolWindowRail"));
    auto* mpiRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_MPI"));
    auto* threadRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Threading"));
    auto* termRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Terminal"));
    QVERIFY(bottomRail && mpiRailBtn && threadRailBtn && termRailBtn);
    QVERIFY(!threadRailBtn->icon().isNull());
    for (const char* railName : {"bottomRailBtn_Build", "bottomRailBtn_Debug", "bottomRailBtn_MPI",
                                 "bottomRailBtn_Threading", "bottomRailBtn_Terminal", "bottomRailBtn_Docs"}) {
        auto* btn = mw.findChild<QToolButton*>(QLatin1String(railName));
        QVERIFY2(btn != nullptr && !btn->icon().isNull(), railName);
        QCOMPARE(btn->focusPolicy(), Qt::StrongFocus);
    }
    QCOMPARE(mw.bottomToolGroups(),
             (QStringList{QStringLiteral("Build"), QStringLiteral("Debug"), QStringLiteral("MPI"),
                          QStringLiteral("Threading"), QStringLiteral("Terminal"), QStringLiteral("Docs")}));
    QVERIFY2(threadRailBtn->y() > mpiRailBtn->y() && threadRailBtn->y() < termRailBtn->y(),
             "Threading/OpenMP rail icon must be positioned directly below MPI and above Terminal");

    // In Source Only with right-side docks closed: Project/Files & Terminal report true,
    // while Variables, Call Stack, Disassembly/CFG, and Server Rack report false.
    prefs.docksPanelsPage()->syncFromMainWindow();

    QToolButton* projBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_ProjectExplorerDock"));
    QToolButton* varsBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_VariablesDock"));
    QToolButton* watchBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_WatchExpressionsDock"));
    QToolButton* csBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_CallStackDock"));
    QToolButton* disBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleDisassemblyCfg"));
    QToolButton* buildBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleBuildOutput"));
    QToolButton* termBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleTerminal"));
    QToolButton* ompBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleOpenMpInspector"));
    QToolButton* mpiBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleMpiDiagnostics"));
    QToolButton* rackBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_ServerRackDock"));
    QVERIFY(projBtn && varsBtn && watchBtn && csBtn && disBtn && buildBtn && termBtn && ompBtn && mpiBtn && rackBtn);

    QVERIFY2(projBtn->isChecked() && projBtn->font().bold(),
             "Visible Project / Files dock must be checked & bold in Docks & Panels");
    QVERIFY2(termBtn->isChecked() && termBtn->font().bold(),
             "Enabled Terminal panel must be checked & bold in Docks & Panels");
    QVERIFY2(buildBtn->isChecked() && buildBtn->font().bold(),
             "Visible Build Output bottom tab must be checked & bold in Docks & Panels");
    QVERIFY2(!varsBtn->isChecked() && !varsBtn->font().bold(),
             "Closed Variables dock in Source Only must be unchecked & regular weight");
    QVERIFY2(!csBtn->isChecked() && !csBtn->font().bold(),
             "Closed Call Stack dock in Source Only must be unchecked & regular weight");
    QVERIFY2(!disBtn->isChecked() && !disBtn->font().bold(),
             "Disassembly / CFG in Source Only must be unchecked & regular weight");
    QVERIFY2(!rackBtn->isChecked() && !rackBtn->font().bold(),
             "Hidden Server Rack dock must be unchecked & regular weight");

    // In Debug perspective: active front tabs (Variables, Call Stack) report true while
    // inactive tabified tabs behind them (Watch) report false!
    mw.setWorkspacePerspective(MainWindow::WorkspacePerspective::Debug);
    QApplication::processEvents();
    prefs.docksPanelsPage()->syncFromMainWindow();
    QVERIFY2(varsBtn->isChecked(), "Active front Variables dock must report true");
    QVERIFY2(csBtn->isChecked(), "Active front Call Stack dock must report true");
    QVERIFY2(!watchBtn->isChecked(), "Inactive tabified Watch dock behind Variables must report false");

    // Live sync on PreferencesDialog::showEvent() and tab switch without manual syncFromMainWindow():
    // hide Project / Files dock + Build Output bottom tab in DEBUG mode, open a fresh PreferencesDialog,
    // and verify the 3-column grid matches live MainWindow visibility (no stale checked states).
    {
        auto* projDock = mw.findChild<QDockWidget*>(QStringLiteral("ProjectExplorerDock"));
        QVERIFY(projDock != nullptr);
        projDock->setVisible(false);
        mw.setBottomTabVisibleByName(QStringLiteral("BuildDiagnosticsDock"), QStringLiteral("Build"), false);
        QApplication::processEvents();

        PreferencesDialog livePrefs(&mw);
        livePrefs.show();
        QApplication::processEvents();
        livePrefs.selectCategoryPage(11);
        QApplication::processEvents();

        auto* liveGrid = livePrefs.docksPanelsPage() ? livePrefs.docksPanelsPage()->gridWidget() : nullptr;
        QVERIFY(liveGrid != nullptr);
        auto* liveProjBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_ProjectExplorerDock"));
        auto* liveVarsBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_VariablesDock"));
        auto* liveWatchBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_WatchExpressionsDock"));
        auto* liveCsBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_CallStackDock"));
        auto* liveBuildBtn = liveGrid->buttonForActionName(QStringLiteral("actionPanelToggleBuildOutput"));
        QVERIFY(liveProjBtn && liveVarsBtn && liveWatchBtn && liveCsBtn && liveBuildBtn);

        QVERIFY2(!liveProjBtn->isChecked() && !liveProjBtn->font().bold(),
                 "Hidden Project / Files dock in DEBUG mode must be unchecked in Docks & Panels");
        QVERIFY2(liveVarsBtn->isChecked(), "Visible front Variables dock in DEBUG mode must be checked");
        QVERIFY2(liveCsBtn->isChecked(), "Visible front Call Stack dock in DEBUG mode must be checked");
        QVERIFY2(!liveWatchBtn->isChecked(), "Obscured tabified Watch dock must be unchecked");
        QVERIFY2(!liveBuildBtn->isChecked(), "Hidden Build Output bottom tab must be unchecked");

        // Re-opening a hidden PreferencesDialog after perspective switch must auto-resync via showEvent().
        livePrefs.hide();
        mw.setWorkspacePerspective(MainWindow::WorkspacePerspective::Source);
        projDock->setVisible(true);
        QApplication::processEvents();
        livePrefs.show();
        QApplication::processEvents();
        QVERIFY2(liveProjBtn->isChecked(), "Re-shown Project / Files dock must sync on PreferencesDialog::showEvent()");
        QVERIFY2(!liveVarsBtn->isChecked(), "Idle Variables dock hidden in SOURCE perspective must sync unchecked on showEvent()");

        // Clicking footer 'Show Active Session Panels' and 'Reset Default Layout' must immediately update live grid buttons.
        auto* liveShowActive = liveGrid->footerButtonForActionName(QStringLiteral("actionShowActiveSessionPanels"));
        auto* liveResetBtn = liveGrid->footerButtonForActionName(QStringLiteral("actionDocksResetDefaultLayout"));
        QVERIFY(liveShowActive && liveResetBtn);
        liveShowActive->click();
        QApplication::processEvents();
        QVERIFY2(liveVarsBtn->isChecked() && liveCsBtn->isChecked() && liveBuildBtn->isChecked(),
                 "Show Active Session Panels must immediately update live grid buttons");
        liveResetBtn->click();
        QApplication::processEvents();
        QVERIFY2(liveProjBtn->isChecked() && !liveVarsBtn->isChecked() && !liveCsBtn->isChecked(),
                 "Reset Default Layout in SOURCE mode must immediately update live grid buttons");
    }

    mw.setEditorViewMode(MainWindow::EditorViewMode::SourceOnly);
    QApplication::processEvents();
    prefs.docksPanelsPage()->syncFromMainWindow();
    QVERIFY(!varsBtn->isChecked() && !csBtn->isChecked() && !disBtn->isChecked());

    // Unchecking OpenMP Inspector hides both its tab and its bottom-left rail icon button;
    // re-checking restores both.
    auto* bottomContainer = mw.findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    QVERIFY(bottomContainer != nullptr && !bottomContainer->isHidden());
    QVERIFY(ompBtn->isChecked() && !threadRailBtn->isHidden());
    ompBtn->click();
    QApplication::processEvents();
    QVERIFY2(!ompBtn->isChecked() && !ompBtn->font().bold(), "OpenMP Inspector must be unchecked after toggle off");
    QVERIFY2(threadRailBtn->isHidden(), "Threading rail icon must hide when OpenMP Inspector is unchecked");
    QVERIFY2(!bottomContainer->isHidden(), "Bottom workspace must stay visible while other categories remain enabled");

    ompBtn->click();
    QApplication::processEvents();
    QVERIFY2(!threadRailBtn->isHidden(), "Re-checking OpenMP Inspector must restore Threading rail icon");
    QVERIFY2(ompBtn->isChecked() && ompBtn->font().bold(), "Re-checking OpenMP Inspector must check & bold button");

    // Unchecking MPI Diagnostics hides MPI rail icon; re-checking restores it.
    QVERIFY(mpiBtn->isChecked() && !mpiRailBtn->isHidden());
    mpiBtn->click();
    QApplication::processEvents();
    QVERIFY2(!mpiBtn->isChecked(), "MPI Diagnostics must be unchecked after toggle off");
    QVERIFY2(mpiRailBtn->isHidden(), "MPI rail icon must hide when MPI Diagnostics is unchecked");
    mpiBtn->click();
    QApplication::processEvents();
    QVERIFY2(!mpiRailBtn->isHidden(), "Re-checking MPI Diagnostics must restore MPI rail icon");
    QVERIFY(mpiBtn->isChecked());

    // Verify per-tab bottom panel toggle: turning Terminal off hides Terminal rail icon while keeping
    // bottom workspace visible, and hiding the last remaining bottom tab hides the bottom workspace.
    termBtn->click();
    QApplication::processEvents();
    QVERIFY2(!termBtn->isChecked() && !termBtn->font().bold(), "Terminal tab must be hidden after toggle off");
    QVERIFY2(termRailBtn->isHidden(), "Terminal rail icon must hide when Terminal is unchecked");
    QVERIFY2(!bottomContainer->isHidden(),
             "Bottom workspace must stay visible when Build Output / other tabs remain open");

    // Hide all remaining bottom tabs -> bottom workspace container must hide.
    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(bottomTabs != nullptr);
    const QStringList allBottomObjNames = {
        QStringLiteral("BuildDiagnosticsDock"), QStringLiteral("CodeDiagnosticsDock"),
        QStringLiteral("ProgramOutputDock"),
        QStringLiteral("FindInFilesDock"),      QStringLiteral("GdbConsoleWidget"),
        QStringLiteral("MemViewDock"),          QStringLiteral("ExpressionEvaluatorDock"),
        QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("OpenMpInspectorWidget"),
        QStringLiteral("HpcConsoleDock"),       QStringLiteral("TerminalDock"),
        QStringLiteral("ReferenceManualWidget")};
    for (const QString& obj : allBottomObjNames) {
        mw.setBottomTabVisibleByName(obj, QString(), false);
    }
    QApplication::processEvents();
    QVERIFY2(bottomContainer->isHidden(), "Hiding the last remaining bottom tab must hide bottom workspace");

    // Toggling Terminal back on restores bottom workspace, Terminal rail icon, and Terminal tab.
    termBtn->click();
    QApplication::processEvents();
    QVERIFY2(!bottomContainer->isHidden(), "Toggling Terminal back on must restore bottom workspace");
    QVERIFY2(!termRailBtn->isHidden(), "Toggling Terminal back on must restore Terminal rail icon");
    QVERIFY(termBtn->isChecked() && termBtn->font().bold());

    // Re-checking OpenMP Inspector in Preferences -> Docks & Panels restores Threading rail icon and activates it.
    ompBtn->click();
    QApplication::processEvents();
    prefs.docksPanelsPage()->syncFromMainWindow();
    QVERIFY(!threadRailBtn->isHidden());
    QVERIFY(threadRailBtn->isChecked());
    QVERIFY(ompBtn->isChecked() && ompBtn->font().bold());

    OpenMpInspectorWidget* ompUi = mw.openMpInspectorWidget();
    QVERIFY(ompUi != nullptr);
    QVERIFY(bottomTabs->currentWidget() == ompUi);
    QTabWidget* tabs = ompUi->tabWidget();
    QVERIFY(tabs != nullptr);
    QCOMPARE(tabs->count(), 4);
    QVERIFY(tabs->tabText(0).contains(QStringLiteral("Teams")));
    QVERIFY(tabs->tabText(1).contains(QStringLiteral("Tasks")));
    QVERIFY(tabs->tabText(2).contains(QStringLiteral("ICV")));
    QVERIFY(tabs->tabText(3).contains(QStringLiteral("CPU")));

    const QByteArray mockJson = QByteArrayLiteral(R"JSON({
      "ompd_available": true,
      "regions": [{
        "region_id": 1, "name": "stencil_loop", "location": "stencil.cpp:42",
        "teams": [{
          "team_id": 7, "nesting_level": 1, "num_threads": 2,
          "threads": [
            {"omp_thread_num": 0, "debugger_thread_id": 1, "os_tid": 4001, "barrier_state": "none", "file": "stencil.cpp", "line": 48},
            {"omp_thread_num": 1, "debugger_thread_id": 2, "os_tid": 4002, "barrier_state": "explicit", "file": "stencil.cpp", "line": 55}
          ]
        }]
      }],
      "tasks": [
        {"task_id": 10, "omp_thread_num": 0, "team_id": 7, "state": "executing", "label": "produce_halo", "tied": true,
         "depends": [{"kind": "out", "address": "0x70010000", "expr": "halo[0]"}]},
        {"task_id": 11, "parent_task_id": 10, "omp_thread_num": 1, "team_id": 7, "state": "queued", "label": "consume_halo", "untied": true,
         "depends": [{"kind": "in", "address": "0x70010000", "expr": "halo[0]", "satisfied": false}]}
      ]
    })JSON");
    ompUi->displaySnapshot(OmpdInspector::parseStructuredOmpdJson(mockJson, true));

    OmpLockRecord lkA;
    lkA.lockId = QStringLiteral("0x100"); lkA.displayName = QStringLiteral("omp_lock_t lockA");
    lkA.kind = OmpLockKind::Lock; lkA.ownerThreadId = 1; lkA.waitingThreadIds = {2};
    OmpLockRecord lkB;
    lkB.lockId = QStringLiteral("0x200"); lkB.displayName = QStringLiteral("omp_lock_t lockB");
    lkB.kind = OmpLockKind::Lock; lkB.ownerThreadId = 2; lkB.waitingThreadIds = {1};
    ompUi->setOpenMpLocks({lkA, lkB});

    NumaTopology topo;
    topo.nodeCount = 2;
    topo.totalLogicalCpus = 4;
    topo.cpuToNode = {{0, 0}, {1, 0}, {2, 1}, {3, 1}};
    topo.onlineCpus = {0, 1, 2, 3};
    ThreadAffinityInfo a0; a0.debuggerThreadId = 1; a0.osTid = 4001; a0.ompThreadNum = 0; a0.activeCpu = 0; a0.allowedCpus = {0};
    ThreadAffinityInfo a1; a1.debuggerThreadId = 2; a1.osTid = 4002; a1.ompThreadNum = 1; a1.activeCpu = 0; a1.allowedCpus = {0, 1, 2, 3};
    ompUi->setAffinityReport(ThreadAffinityProbe::analyzeAffinity({a0, a1}, topo));
    if (auto* mainVertSplitter = mw.findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
        mainVertSplitter && mainVertSplitter->count() >= 2) {
        mainVertSplitter->setSizes({480, 360});
    }
    QApplication::processEvents();

    // Verify alert banner renders with wordWrap and zero vertical clipping.
    QVERIFY(ompUi->deadlockBannerFrame() != nullptr);
    QVERIFY(ompUi->deadlockBannerFrame()->isVisible());
    QVERIFY(ompUi->deadlockBannerLabel() != nullptr);
    QVERIFY(ompUi->deadlockBannerLabel()->wordWrap());
    const QFontMetrics uiFm(gridlock::core::ThemeManager::uiFont());
    QVERIFY2(ompUi->deadlockBannerLabel()->height() >= uiFm.height() + 10,
             qPrintable(QStringLiteral("Deadlock banner clipped: height=%1, fontH=%2")
                            .arg(ompUi->deadlockBannerLabel()->height())
                            .arg(uiFm.height())));

    // Switch across all 4 tabs and verify DAG node height + CPU/NUMA table rows.
    for (int i = 0; i < 4; ++i) {
        tabs->setCurrentIndex(i);
        QApplication::processEvents();
        QCOMPARE(tabs->currentIndex(), i);
    }

    tabs->setCurrentIndex(1);  // Tasks & DAG
    QApplication::processEvents();
    QVERIFY(ompUi->taskWidget() != nullptr);
    auto* graphView = ompUi->taskWidget()->graphView();
    QVERIFY(graphView != nullptr);
    graphView->refreshLayout();
    QCOMPARE(graphView->renderedNodeCount(), 2);
    QFont smallCodeF = gridlock::core::ThemeManager::codeFont();
    smallCodeF.setPointSizeF((std::max)(7.5, smallCodeF.pointSizeF() - 1.0));
    const QFontMetrics smallCodeFm(smallCodeF);
    QVERIFY2(graphView->minRenderedNodeHeight() >= static_cast<double>(smallCodeFm.height() * 2 + 12),
             qPrintable(QStringLiteral("DAG node height clipped: nodeH=%1, 2*fontH=%2")
                            .arg(graphView->minRenderedNodeHeight())
                            .arg(smallCodeFm.height() * 2)));

    tabs->setCurrentIndex(3);  // CPU & NUMA
    QApplication::processEvents();
    QVERIFY(ompUi->affinityTableWidget() != nullptr);
    QCOMPARE(ompUi->affinityTableWidget()->rowCount(), 2);
    QCOMPARE(ompUi->affinityTableWidget()->columnCount(), 6);
    QVERIFY(ompUi->affinitySummaryLabel()->text().contains(QStringLiteral("oversubscribed")));

    // Toggling OpenMP Inspector off hides only its tab & rail icon while keeping the bottom workspace visible
    // (since Terminal is still open); toggling Memory View / MPI Diagnostics reveals and checks each cleanly.
    QToolButton* memBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleMemoryView"));
    QVERIFY(memBtn != nullptr);
    QVERIFY(!bottomContainer->isHidden());

    ompBtn->click();
    QApplication::processEvents();
    QVERIFY(!ompBtn->isChecked() && !ompBtn->font().bold());
    QVERIFY(threadRailBtn->isHidden());
    QVERIFY(!bottomContainer->isHidden());

    if (!memBtn->isChecked()) memBtn->click();
    QApplication::processEvents();
    QVERIFY(!bottomContainer->isHidden());
    QVERIFY(memBtn->isChecked() && memBtn->font().bold());
    QVERIFY(!ompBtn->isChecked());

    if (!mpiBtn->isChecked()) mpiBtn->click();
    QApplication::processEvents();
    QVERIFY(mpiBtn->isChecked() && mpiBtn->font().bold());
    if (auto* mpiTable = mw.findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"))) {
        const QFontMetrics tblFm(mpiTable->font());
        QVERIFY2(mpiTable->columnWidth(1) >= tblFm.horizontalAdvance(QStringLiteral("DEADLOCK")) + 12,
                 "MPI Rank Wait STATE column must not truncate DEADLOCK");
        QVERIFY2(mpiTable->columnWidth(4) >= tblFm.horizontalAdvance(QStringLiteral("MPI_COMM_WORLD")) + 12,
                 "MPI Rank Wait COMMUNICATOR column must not truncate MPI_COMM_WORLD");
    }

    // Toggling a dock item reveals/checks and hides/unchecks cleanly.
    rackBtn->click();
    QApplication::processEvents();
    QVERIFY(rackBtn->isChecked() && rackBtn->font().bold());
    rackBtn->click();
    QApplication::processEvents();
    QVERIFY(!rackBtn->isChecked() && !rackBtn->font().bold());

    // Restore clean default layout for subsequent shared-window tests.
    prefs.close();
    mw.resetDefaultWindowLayout();
    QApplication::processEvents();
}

void TestMainWindowUI::testStartupBreakpointRestoreNoWriteStormAndThemeQssCache() {
    using namespace gridlock::core;
    using namespace gridlock::core::execution;
    using namespace gridlock::core::managers;
    using namespace gridlock::ui;

    // --- Part A: Breakpoint & EventPoint restore must perform ZERO writes to workspace.toml ---
    QTemporaryDir wsTmp;
    QVERIFY(wsTmp.isValid());
    const QString wsRoot = wsTmp.path();
    QVERIFY(QDir(wsRoot).mkpath(QStringLiteral(".gridlock")));
    const QString srcPath = QDir(wsRoot).filePath(QStringLiteral("demo.cpp"));
    {
        QFile sf(srcPath);
        QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
        sf.write("int main() {\n  int a = 1;\n  int b = 2;\n  int c = a + b;\n  return c;\n}\n");
    }

    const QString wsTomlPath = QDir(wsRoot).filePath(QStringLiteral(".gridlock/workspace.toml"));
    {
        QFile wf(wsTomlPath);
        QVERIFY(wf.open(QIODevice::WriteOnly | QIODevice::Text));
        const QString escapedSrc = QString(srcPath).replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        const QString tomlBody = QStringLiteral(
            "[appearance]\n"
            "theme_id = 'gridlock_slate'\n\n"
            "[[breakpoint_configs.'']]\n"
            "cond = 'a > 0'\n"
            "enabled = true\n"
            "file = '%1'\n"
            "ignore = 0\n"
            "line = 2\n"
            "log = ''\n"
            "rank = -1\n\n"
            "[[breakpoint_configs.'']]\n"
            "cond = ''\n"
            "enabled = false\n"
            "file = '%1'\n"
            "ignore = 2\n"
            "line = 4\n"
            "log = ''\n"
            "rank = -1\n\n"
            "[[breakpoint_configs.'']]\n"
            "cond = ''\n"
            "enabled = true\n"
            "file = ''\n"
            "ignore = 0\n"
            "line = 0\n"
            "log = ''\n"
            "pending = true\n"
            "rank = -1\n"
            "symbol = 'MPI_Barrier'\n\n"
            "[breakpoints.'']\n"
            "'%1' = [ 2, 4 ]\n\n"
            "[event_points]\n"
            "'' = '{\"event_points\":[],\"schema_version\":1}'\n").arg(escapedSrc);
        wf.write(tomlBody.toUtf8());
    }

    // Backdate workspace.toml mtime by 60 seconds so any stray QSaveFile::commit() is immediately detectable.
    const QDateTime pastTime = QDateTime::currentDateTimeUtc().addSecs(-60);
    {
        QFile wf(wsTomlPath);
        QVERIFY(wf.open(QIODevice::ReadWrite));
        QVERIFY(wf.setFileTime(pastTime, QFileDevice::FileModificationTime));
    }
    const qint64 mtimeBeforeRestore = QFileInfo(wsTomlPath).lastModified().toMSecsSinceEpoch();

    EventPointRegistry::instance().clear();
    MainWindow& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
    auto& cfg = ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    auto restoreWsGuard = qScopeGuard([&cfg, prevWs]() {
        cfg.setWorkspace(prevWs);
        EventPointRegistry::instance().clear();
    });

    cfg.setWorkspace(wsRoot);
    mw.loadSourceFile(srcPath);
    mw.loadBreakpointMetadataFromConfig();
    QApplication::processEvents();

    // Verify all breakpoints restored into SourceCodeView, BreakpointManager, and EventPointRegistry.
    SourceCodeView* sv = mw.sourceCodeView();
    QVERIFY(sv != nullptr);
    QVERIFY(sv->hasBreakpoint(2));
    QVERIFY(sv->hasBreakpoint(4));
    QVERIFY(!sv->isBreakpointEnabledForLine(4));
    QCOMPARE(sv->breakpointCondition(2), QStringLiteral("a > 0"));
    QCOMPARE(BreakpointManager::instance().symbolicBreakpoints().size(), 1);
    QCOMPARE(BreakpointManager::instance().symbolicBreakpoints().first().symbol, QStringLiteral("MPI_Barrier"));
    QVERIFY(EventPointRegistry::instance().allEventPoints().size() >= 3);

    // Zero writes to workspace.toml during startup/restore!
    const qint64 mtimeAfterRestore = QFileInfo(wsTomlPath).lastModified().toMSecsSinceEpoch();
    QCOMPARE(mtimeAfterRestore, mtimeBeforeRestore);

    // Subsequent user toggle MUST still persist to workspace.toml.
    sv->toggleBreakpoint(3);
    QApplication::processEvents();
    QVERIFY(sv->hasBreakpoint(3));
    const qint64 mtimeAfterUserToggle = QFileInfo(wsTomlPath).lastModified().toMSecsSinceEpoch();
    QVERIFY2(mtimeAfterUserToggle > mtimeBeforeRestore,
             "User breakpoint toggle after restore must persist to workspace.toml");

    // --- Part B: ThemeManager warm QSS disk cache hit on second initialize() / setTheme() ---
    QTemporaryDir cfgTmp;
    QVERIFY(cfgTmp.isValid());
    const QByteArray prevTestCfgEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    auto restoreCfgGuard = qScopeGuard([prevTestCfgEnv]() {
        if (prevTestCfgEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestCfgEnv);
        ThemeManager::instance().clearInMemoryStyleCache();
    });

    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
    auto& tm = ThemeManager::instance();
    tm.clearInMemoryStyleCache();
    tm.setTheme(QStringLiteral("gridlock_slate"), ThemePolarity::Dark, ThemeManager::ThemePersistence::Transient);
    QVERIFY(!tm.lastThemeLoadedFromDiskCache());

    const QString qssCachePath = cfgTmp.path() + QStringLiteral("/acss/gridlock_slate-") + Version::string() + QStringLiteral(".qss");
    QVERIFY(QFileInfo::exists(qssCachePath));
    QVERIFY(QFileInfo::exists(cfgTmp.path() + QStringLiteral("/acss/qt_material/primary/close.svg")));

    {
        QFile qf(qssCachePath);
        QVERIFY(qf.open(QIODevice::ReadWrite));
        QVERIFY(qf.setFileTime(pastTime, QFileDevice::FileModificationTime));
    }
    const qint64 qssMtimeBefore = QFileInfo(qssCachePath).lastModified().toMSecsSinceEpoch();

    // Simulate warm restart: clear in-memory QSS cache and re-apply theme.
    tm.clearInMemoryStyleCache();
    tm.setTheme(QStringLiteral("gridlock_slate"), ThemePolarity::Dark, ThemeManager::ThemePersistence::Transient);
    QVERIFY2(tm.lastThemeLoadedFromDiskCache(),
             "Second warm ThemeManager::setTheme() must hit the on-disk QSS cache");
    QVERIFY(tm.lastThemeLoadedFromCache());
    QCOMPARE(QFileInfo(qssCachePath).lastModified().toMSecsSinceEpoch(), qssMtimeBefore);
}
