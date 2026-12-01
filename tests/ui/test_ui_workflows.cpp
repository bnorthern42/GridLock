/**
 * @file test_ui_workflows.cpp
 * @brief Companion UI integration tests for build preflight, toolbar stepping, and perspectives.
 */

#include "test_ui.hpp"

#include <unistd.h>
#include <utime.h>
#include <algorithm>
#include <ctime>
#include <QtWidgets>
#include <QtTest/QtTest>

#include "../../src/core/Version.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "../../src/core/lsp/ClangdLspClient.hpp"
#include "../../src/core/utils/SearchEverywhereEngine.hpp"
#include "../../src/ui/dialogs/project/ProjectSettingsDialog.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/DocsetManager.hpp"
#include "../../src/core/managers/ShortcutManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/dialogs/debugger/AttachProcessDialog.hpp"
#include "../../src/ui/dialogs/debugger/CheckpointDialog.hpp"
#include "../../src/ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../../src/ui/dialogs/graph/PointerGraphDialog.hpp"
#include "../../src/ui/dialogs/plotter/ArrayPlotCanvas.hpp"
#include "../../src/ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "../../src/ui/dialogs/plotter/TensorSliceTableModel.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/docks/CallStackDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/memory/MemoryProfilerWidget.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"
#include "../../src/core/models/VariableTreeModel.hpp"

void TestMainWindowUI::testBuildPreflightValidatedPatchingAndSafetyGuards() {
    // 1. Fail-Loud Build: stale binary on disk MUST NOT launch when newer source fails compilation.
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString srcFile = wsDir.filePath(QStringLiteral("broken_solver.cpp"));
    const QString binFile = wsDir.filePath(QStringLiteral("broken_solver"));
    {
        QFile f(srcFile);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("int main() { return 0; }\n");
    }
    gridlock::ui::MainWindow mw;
    mw.resize(1366, 840);
    mw.show();
    QApplication::processEvents();
    auto* targetCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector"));
    auto* progOut = mw.findChild<QPlainTextEdit*>(QStringLiteral("programOutputView"));
    auto* runAct = mw.findChild<QAction*>(QStringLiteral("actionRunTarget"));
    QVERIFY(targetCombo && progOut && runAct);
    targetCombo->insertItem(0, QStringLiteral("broken_solver"), srcFile);
    QVERIFY(mw.selectTargetByName(QStringLiteral("broken_solver")) && mw.ensureTargetBinaryCompiled() && QFileInfo::exists(binFile));

    // Introduce syntax error with mtime newer than stale binary on disk, then trigger Run.
    {
        QFile f(srcFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("int main() { SYNTAX_ERROR_TOKEN_XYZ; return 0; }\n");
    }
    struct utimbuf futureTimes{QFileInfo(binFile).lastModified().toSecsSinceEpoch() + 10,
                               QFileInfo(binFile).lastModified().toSecsSinceEpoch() + 10};
    ::utime(srcFile.toUtf8().constData(), &futureTimes);
    runAct->trigger();
    QApplication::processEvents();
    QVERIFY2(!mw.isDebugSessionActive() && !mw.isRunButtonLatched(), "Failed compilation must abort launch and avoid latching Run");
    QVERIFY2(progOut->toPlainText().contains(QStringLiteral("Build Failed")) && progOut->toPlainText().contains(QStringLiteral("SYNTAX_ERROR_TOKEN_XYZ")),
             qPrintable(progOut->toPlainText()));

    // 2. Backend Pre-Flight & Untokenized ptrace_scope EPERM Attach Recovery.
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    cfg.setWorkspace(wsDir.path());
    auto ps = cfg.loadProjectSettings();
    ps.customGdbPath = "/nonexistent/missing_gdb_binary_999";
    cfg.saveProjectSettings(ps);
    gridlock::GdbRankCoordinator coord;
    QString preErr;
    QVERIFY(!coord.validateLaunchEnvironment(1, &preErr) && preErr.contains(QStringLiteral("missing_gdb_binary_999")));
    ps.customGdbPath = "gdb";
    cfg.saveProjectSettings(ps);
    cfg.setWorkspace(prevWs);

    coord.initializeMockSession(1, false);
    mw.setCoordinator(&coord);
    QVERIFY(mw.isDebugSessionActive());
    coord.processGdbOutput(0, QStringLiteral("^error,msg=\"ptrace: Operation not permitted.\"\n"));
    QApplication::processEvents();
    QVERIFY2(!mw.isDebugSessionActive() && !mw.isRunButtonLatched() && progOut->toPlainText().contains(QStringLiteral("ptrace: Operation not permitted")),
             "Untokenized ptrace EPERM attach error must revert phantom ATTACHED session cleanly");

    // 3. Validated Hex/NOP Patching & Revert All Patches.
    QByteArray patchBytes;
    QString patchDiag;
    QVERIFY(!gridlock::ui::DisassemblyView::validatePatchBytes(QStringLiteral("xor eax, eax"), &patchBytes, 0, &patchDiag));
    QVERIFY(gridlock::ui::DisassemblyView::validatePatchBytes(QStringLiteral("31 c0"), &patchBytes) && patchBytes == QByteArray::fromHex("31c0"));
    QVERIFY(gridlock::ui::DisassemblyView::validatePatchBytes(QStringLiteral("nop 2"), &patchBytes) && patchBytes == QByteArray("\x90\x90", 2));

    mw.loadPreviewFixture();
    coord.initializeMockSession(1, false);
    coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x00401155\",func=\"main\",fullname=\"/tmp/demo.cpp\",line=\"17\",args=[]}\n"));
    mw.setCoordinator(&coord);
    QStringList sentCmds;
    QObject::connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, [&](int, const QString& c) { sentCmds.append(c.trimmed()); });
    auto* disasm = mw.disassemblyView();
    auto* revertBtn = disasm ? disasm->findChild<QPushButton*>(QStringLiteral("disasmRevertPatchesBtn")) : nullptr;
    QVERIFY(disasm && revertBtn && !revertBtn->isEnabled());
    QVERIFY(!disasm->patchInstruction(0x00401155ULL, QStringLiteral("xor eax, eax")) && disasm->patchedInstructionCount() == 0);
    QVERIFY(disasm->patchInstruction(0x00401155ULL, QStringLiteral("31 c0")) && disasm->patchedInstructionCount() == 1 && revertBtn->isEnabled());
    QVERIFY(std::any_of(sentCmds.cbegin(), sentCmds.cend(), [](const QString& c) { return c.startsWith(QStringLiteral("-data-write-memory-bytes 0x401155")); }));
    revertBtn->click();
    QApplication::processEvents();
    QVERIFY(disasm->patchedInstructionCount() == 0 && !revertBtn->isEnabled());

    // 4. Confirmation Guardrails: Checkpoint Restore/Delete (naming Rank k), Active Target Switch, and CallStack Frame Early Return.
    coord.createCheckpoint(0, QStringLiteral("iter_snap"));
    coord.processGdbOutput(0, QStringLiteral("~\"checkpoint 1: fork returned pid 5151.\\n\"\n212^done\n"));
    gridlock::ui::CheckpointDialog cpDlg(&coord);
    cpDlg.show();
    QApplication::processEvents();
    sentCmds.clear();
    QString capturedPrompt;
    QTimer::singleShot(20, [&]() {
        if (auto* mb = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            capturedPrompt = mb->text();
            if (auto* btn = mb->button(QMessageBox::Cancel)) btn->click();
            else mb->reject();
        }
    });
    QVERIFY(!cpDlg.restoreCheckpointWithConfirm(0, 1, false));
    QVERIFY(capturedPrompt.contains(QStringLiteral("Rank 0")) && !sentCmds.contains(QStringLiteral("-interpreter-exec console \"restart 1\"")));

    QTimer::singleShot(20, [&]() {
        if (auto* mb = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            if (auto* btn = mb->button(QMessageBox::Yes)) btn->click();
        }
    });
    QVERIFY(cpDlg.restoreCheckpointWithConfirm(0, 1, false) && sentCmds.contains(QStringLiteral("-interpreter-exec console \"restart 1\"")));
    cpDlg.close();

    // Active-session target switch cancellation keeps active session intact.
    const int origIdx = targetCombo->currentIndex();
    const int altIdx = (origIdx + 1) % qMax(1, targetCombo->count() - 1);
    if (altIdx != origIdx) {
        QTimer::singleShot(20, [&]() {
            if (auto* mb = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                if (auto* btn = mb->button(QMessageBox::Cancel)) btn->click();
                else mb->reject();
            }
        });
        targetCombo->setCurrentIndex(altIdx);
        QApplication::processEvents();
        QVERIFY(mw.isDebugSessionActive() && targetCombo->currentIndex() == origIdx);
    }

    // CallStackDock frame selection before Force Early Return.
    if (auto* csDock = mw.callStackDockWidget()) {
        QVector<StackFrameEntry> frames{
            {0, 10, 0x401100ULL, QStringLiteral("innerKernel"), QStringLiteral("/tmp/demo.cpp"), 10},
            {1, 11, 0x401200ULL, QStringLiteral("outerSolver"), QStringLiteral("/tmp/demo.cpp"), 25}};
        csDock->setStackFrames(frames, 0);
        QVERIFY(csDock->selectFrameRow(1) && csDock->activeFrameLevel() == 1 && csDock->activeFrameFunction() == QStringLiteral("outerSolver"));
        sentCmds.clear();
        QVERIFY(mw.forceEarlyReturnWorkflow(QStringLiteral("42"), false));
        QVERIFY(sentCmds.contains(QStringLiteral("-stack-select-frame 1")) && sentCmds.contains(QStringLiteral("-exec-return 42")));
    }

    // 5. Single-Step Undo Clear in PointerGraphDialog and ArrayPlotDialog.
    gridlock::ui::PointerGraphDialog pgDlg;
    pgDlg.upsertStructNode(QStringLiteral("head"), QStringLiteral("Node"), QStringLiteral("0x7000"),
                           {{QStringLiteral("next"), QStringLiteral("0x7040"), QStringLiteral("Node*")}});
    pgDlg.upsertStructNode(QStringLiteral("head.next"), QStringLiteral("Node"), QStringLiteral("0x7040"),
                           {{QStringLiteral("val"), QStringLiteral("99"), QStringLiteral("int")}});
    QVERIFY(pgDlg.connectPointerField(QStringLiteral("head"), QStringLiteral("next"), QStringLiteral("0x7040")));
    QCOMPARE(pgDlg.nodeCount(), 2);
    QCOMPARE(pgDlg.edgeCount(), 1);
    auto* pgClearBtn = pgDlg.findChild<QPushButton*>(QStringLiteral("pointerGraphClearBtn"));
    auto* pgUndoBtn = pgDlg.findChild<QPushButton*>(QStringLiteral("pointerGraphUndoClearBtn"));
    QVERIFY(pgClearBtn && pgUndoBtn && !pgUndoBtn->isEnabled());
    pgClearBtn->click();
    QVERIFY(pgDlg.nodeCount() == 0 && pgDlg.edgeCount() == 0 && pgDlg.canUndoClear() && pgUndoBtn->isEnabled());
    pgUndoBtn->click();
    QVERIFY(pgDlg.nodeCount() == 2 && pgDlg.edgeCount() == 1 && !pgDlg.canUndoClear() && !pgUndoBtn->isEnabled());

    gridlock::ui::ArrayPlotDialog plotDlg;
    plotDlg.setPlotMode(gridlock::ui::ArrayPlotDialog::PlotMode::ScalarHistory);
    plotDlg.appendScalarSample(1.25, 0);
    plotDlg.appendScalarSample(0.50, 0);
    QCOMPARE(plotDlg.scalarHistory().size(), 2);
    auto* apClearBtn = plotDlg.findChild<QPushButton*>(QStringLiteral("arrayPlotClearHistoryBtn"));
    auto* apUndoBtn = plotDlg.findChild<QPushButton*>(QStringLiteral("arrayPlotUndoClearBtn"));
    QVERIFY(apClearBtn && apUndoBtn && !apUndoBtn->isEnabled());
    apClearBtn->click();
    QVERIFY(plotDlg.scalarHistory().isEmpty() && plotDlg.canUndoClear() && apUndoBtn->isEnabled());
    apUndoBtn->click();
    QVERIFY(plotDlg.scalarHistory().size() == 2 && qAbs(plotDlg.scalarHistory().at(0) - 1.25) < 1e-9 && !plotDlg.canUndoClear());

    mw.setCoordinator(nullptr);
    mw.close();
}

void TestMainWindowUI::testConsolidatedToolbarSourceSteppingAndTooltips() {
    static QStringList s_warnings; s_warnings.clear();
    const QtMessageHandler prevHandler = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext&, const QString& msg) {
        if (type == QtWarningMsg) s_warnings.append(msg);
    });
    struct WarnGuard { QtMessageHandler prev; ~WarnGuard() { qInstallMessageHandler(prev); } } guard{prevHandler};

    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString cppPath = dir.filePath(QStringLiteral("stepper.cpp")), hppPath = dir.filePath(QStringLiteral("stepper.hpp"));
    { QFile fc(cppPath); QVERIFY(fc.open(QIODevice::WriteOnly)); fc.write("#include \"stepper.hpp\"\nint helper(int v) { return v + 1; }\nint main() { return helper(4); }\n");
      QFile fh(hppPath); QVERIFY(fh.open(QIODevice::WriteOnly)); fh.write("#pragma once\nint helper(int v);\n"); }

    gridlock::ui::MainWindow mw; mw.resize(1280, 800); mw.show(); mw.activateWindow(); QApplication::processEvents();
    auto* mainTb = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
    auto* targetCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector"));
    auto* buildBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarBuildSplitBtn"));
    auto* intoBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarStepIntoBtn"));
    auto* recBtn = mw.findChild<QPushButton*>(QStringLiteral("toolbarRecordHistoryBtn"));
    auto* sbBtn = mw.findChild<QPushButton*>(QStringLiteral("toolbarStepBackBtn"));
    auto* rcBtn = mw.findChild<QPushButton*>(QStringLiteral("toolbarReverseContinueBtn"));
    QVERIFY(mainTb && targetCombo && buildBtn && buildBtn->menu() && intoBtn && intoBtn->menu() && recBtn && sbBtn && rcBtn);
    QVERIFY2(mainTb->sizeHint().width() <= 1040, qPrintable(QStringLiteral("MainToolbar sizeHint width: %1").arg(mainTb->sizeHint().width())));
    QVERIFY(targetCombo->maximumWidth() <= 190 && !targetCombo->toolTip().isEmpty() && !sbBtn->isVisible() && !rcBtn->isVisible());

    int stopCount = 0, terminateCount = 0;
    for (QAction* a : mainTb->actions()) {
        if (a->text().contains(QStringLiteral("Stop"), Qt::CaseInsensitive)) ++stopCount;
        if (a->text().contains(QStringLiteral("Terminate"), Qt::CaseInsensitive)) ++terminateCount;
        if (!a->isSeparator() && !a->text().isEmpty()) QVERIFY2(!a->toolTip().isEmpty(), qPrintable(a->text()));
    }
    QCOMPARE(stopCount, 1); QCOMPARE(terminateCount, 0);

    auto* stepOverAct = mw.findChild<QAction*>(QStringLiteral("debug.step_over"));
    auto* stepIntoAct = mw.findChild<QAction*>(QStringLiteral("debug.step_into"));
    auto* stepOutAct = mw.findChild<QAction*>(QStringLiteral("debug.step_out"));
    auto* stopAct = mw.findChild<QAction*>(QStringLiteral("debug.stop"));
    auto* switchHdrAct = mw.findChild<QAction*>(QStringLiteral("file.switch_header_source"));
    QVERIFY(stepOverAct && stepIntoAct && stepOutAct && stopAct && switchHdrAct);
    QCOMPARE(stepOverAct->shortcut(), QKeySequence(Qt::Key_F10));
    QCOMPARE(stepIntoAct->shortcut(), QKeySequence(Qt::Key_F11));
    QCOMPARE(stepOutAct->shortcut(), QKeySequence(Qt::SHIFT | Qt::Key_F11));
    QCOMPARE(stopAct->shortcut(), QKeySequence(Qt::SHIFT | Qt::Key_F5));
    QCOMPARE(switchHdrAct->shortcut(), QKeySequence(Qt::Key_F4));
    QVERIFY(stepOverAct->toolTip().contains(QStringLiteral("F10")) && stepOverAct->toolTip().contains(QStringLiteral("idle"), Qt::CaseInsensitive));
    QVERIFY(stepIntoAct->toolTip().contains(QStringLiteral("F11")) && stepOutAct->toolTip().contains(QStringLiteral("Shift+F11")));

    auto* tabMgr = mw.editorTabManager(); QVERIFY(tabMgr && tabMgr->openFile(cppPath));
    QTest::keyClick(&mw, Qt::Key_F4); QApplication::processEvents();
    QVERIFY(tabMgr->tabText(tabMgr->currentIndex()).contains(QStringLiteral("stepper.hpp")));

    gridlock::GdbRankCoordinator coord; coord.initializeMockSession(2);
    auto markStopped = [&]() {
        coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401120\",func=\"main\",fullname=\"/tmp/stepper.cpp\",line=\"3\",args=[]}\n"));
        coord.processGdbOutput(1, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401120\",func=\"main\",fullname=\"/tmp/stepper.cpp\",line=\"3\",args=[]}\n"));
    };
    QStringList sent;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, [&](int r, const QString& cmd) { if (r == 0) sent.append(cmd.trimmed()); });
    mw.setCoordinator(&coord); markStopped(); QApplication::processEvents();
    QVERIFY(recBtn->isEnabled() && !sbBtn->isVisible() && !rcBtn->isVisible());
    recBtn->click(); QApplication::processEvents(); QVERIFY(sbBtn->isVisible() && rcBtn->isVisible());
    mw.onRankSelected(1); QVERIFY(!sbBtn->isVisible() && !rcBtn->isVisible());
    mw.onRankSelected(0); QVERIFY(sbBtn->isVisible() && rcBtn->isVisible());
    recBtn->click(); QApplication::processEvents(); QVERIFY(!sbBtn->isVisible() && !rcBtn->isVisible());

    QTest::keyClick(&mw, Qt::Key_F10); QApplication::processEvents();
    QVERIFY(sent.contains(QStringLiteral("-exec-next")) && tabMgr->tabText(tabMgr->currentIndex()).contains(QStringLiteral("stepper.hpp")));
    markStopped(); sent.clear(); QTest::keyClick(&mw, Qt::Key_F11); QApplication::processEvents(); QVERIFY(sent.contains(QStringLiteral("-exec-step")));
    markStopped(); sent.clear(); QTest::keyClick(&mw, Qt::Key_F11, Qt::ShiftModifier); QApplication::processEvents(); QVERIFY(sent.contains(QStringLiteral("-exec-finish")));
    for (const QString& w : s_warnings) QVERIFY2(!w.contains(QStringLiteral("Ambiguous shortcut overload"), Qt::CaseInsensitive), qPrintable(w));
    mw.setCoordinator(nullptr); mw.close();
}

void TestMainWindowUI::testProgressiveDisclosurePerspectivesAndSingleRank() {
    gridlock::ui::MainWindow mw; mw.resize(1280, 800);
    const QString demoPath = QFileInfo::exists(QStringLiteral("tutorial/inspection_demo.cpp")) ? QStringLiteral("tutorial/inspection_demo.cpp") : QStringLiteral("../tutorial/inspection_demo.cpp");
    mw.loadSourceFile(demoPath); mw.show(); mw.activateWindow(); QApplication::processEvents();

    auto* srcView = mw.sourceCodeView(); auto* disasm = mw.disassemblyView();
    auto* navTb = mw.findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
    auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    auto* cstackDock = mw.findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
    auto* regDock = mw.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
    auto* rackDock = mw.findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
    auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
    auto* diffGrid = mw.differentialGrid();
    QVERIFY(srcView && disasm && navTb && varsDock && cstackDock && regDock && rackDock && rankSpin && diffGrid);
    QVERIFY(mw.findChild<QPushButton*>(QStringLiteral("perspectiveSourceBtn")) && mw.findChild<QPushButton*>(QStringLiteral("perspectiveDebugBtn")) && mw.findChild<QPushButton*>(QStringLiteral("perspectiveBinaryBtn")) && mw.findChild<QPushButton*>(QStringLiteral("perspectiveMpiBtn")));

    // 1. Verify idle Source perspective gives SourceCodeView >= 60% of 1280px width and hides disassembly/nav/debug docks.
    QCOMPARE(mw.workspacePerspective(), QStringLiteral("Source"));
    QVERIFY2(srcView->width() >= static_cast<int>(mw.width() * 0.60), qPrintable(QStringLiteral("SourceCodeView width %1 < 60%% of %2").arg(srcView->width()).arg(mw.width())));
    QVERIFY(!disasm->isVisible() && !navTb->isVisible() && !varsDock->isVisible() && !rackDock->isVisible());

    // 2. Verify DifferentialGrid starts with 0 synthetic watch columns + placeholder, and idle-only controls are disabled.
    QVERIFY(diffGrid->getWatchExpressions().empty() && !diffGrid->emptyPlaceholderText().isEmpty());
    auto* recBtn = mw.findChild<QPushButton*>(QStringLiteral("toolbarRecordHistoryBtn"));
    auto* stepiBtn = mw.findChild<QPushButton*>(QStringLiteral("disasmStepiBtn"));
    auto* nextiBtn = mw.findChild<QPushButton*>(QStringLiteral("disasmNextiBtn"));
    auto* wpBtn = mw.findChild<QPushButton*>(QStringLiteral("addHardwareWatchpointBtn"));
    QVERIFY(recBtn && !recBtn->isEnabled() && stepiBtn && !stepiBtn->isEnabled() && nextiBtn && !nextiBtn->isEnabled() && wpBtn && !wpBtn->isEnabled());

    // 3. Verify ranks==1 hides ServerRackDock + single-rank selectors while ranks==4 reveals them.
    mw.setWorkspacePerspective(QStringLiteral("Debug"));
    rankSpin->setValue(1); QApplication::processEvents();
    auto* varRankCombo = mw.findChild<QComboBox*>(QStringLiteral("variablesRankSelector"));
    auto* evalRankCombo = mw.findChild<QComboBox*>(QStringLiteral("evaluatorRankCombo"));
    QVERIFY(varsDock->isVisible() && cstackDock->isVisible() && !rackDock->isVisible());
    QVERIFY(varRankCombo && varRankCombo->isHidden() && evalRankCombo && evalRankCombo->isHidden());
    rankSpin->setValue(4); QApplication::processEvents();
    QVERIFY(rackDock->isVisible() && !varRankCombo->isHidden() && !evalRankCombo->isHidden());

    // 4. Verify switching perspectives does NOT force-redock floating docks and Binary mode avoids 720px overflow.
    mw.toggleDockFloating(regDock); QVERIFY(mw.isDockFloating(regDock));
    mw.setWorkspacePerspective(QStringLiteral("Binary")); QApplication::processEvents();
    QVERIFY(mw.isDockFloating(regDock) && disasm->isVisible() && disasm->minimumWidth() < 720 && mw.width() <= 1280);
    mw.redockAllFloatingPanels();

    // 5. Verify Preferences -> Plugins staging, trust approval, GitHub tab, and VariablesDockWidget Plugin Actions.
    extern void gridlockVerifyPluginSubsystemUi(gridlock::ui::MainWindow& mw);
    gridlockVerifyPluginSubsystemUi(mw);
    mw.close();
}

void TestMainWindowUI::testUnsavedBufferGuardsAcrossWorkspaceSplitAndRestart() {
    QTemporaryDir wsA;
    QTemporaryDir wsB;
    QVERIFY(wsA.isValid() && wsB.isValid());
    const QString hppPath = wsA.filePath(QStringLiteral("pair.hpp"));
    const QString cppPath = wsA.filePath(QStringLiteral("pair.cpp"));
    const QString wsBFile = wsB.filePath(QStringLiteral("other.cpp"));
    {
        QFile fh(hppPath); QVERIFY(fh.open(QIODevice::WriteOnly | QIODevice::Text)); fh.write("// disk header\n");
        QFile fc(cppPath); QVERIFY(fc.open(QIODevice::WriteOnly | QIODevice::Text)); fc.write("// disk source\n");
        QFile fo(wsBFile); QVERIFY(fo.open(QIODevice::WriteOnly | QIODevice::Text)); fo.write("int main() { return 0; }\n");
    }

    gridlock::ui::MainWindow mw;
    auto* tabMgr = mw.editorTabManager();
    QVERIFY(tabMgr != nullptr);
    QVERIFY(mw.switchWorkspaceDirectory(wsA.path()));
    const QString canonWsA = mw.activeWorkspaceDirectory();
    QVERIFY(!canonWsA.isEmpty());

    // 1. Companion-file split seeds from open primary tab's in-memory text instead of stale disk bytes.
    auto* hdrView = tabMgr->openFile(hppPath);
    auto* srcView = tabMgr->openFile(cppPath);
    QVERIFY(hdrView != nullptr && srcView != nullptr);
    hdrView->appendPlainText(QStringLiteral("// unsaved header edit"));
    QVERIFY(hdrView->document()->isModified());
    tabMgr->setCurrentWidget(srcView);
    tabMgr->splitEditor(Qt::Horizontal);
    QVERIFY(tabMgr->isSplitActive() && tabMgr->secondaryEditorView() != nullptr);
    QVERIFY(tabMgr->secondaryEditorView()->toPlainText().contains(QStringLiteral("// unsaved header edit")));
    QVERIFY(tabMgr->secondaryEditorView()->document()->isModified());

    // 2. Cancelling unsaved prompt aborts split re-orientation and preserves secondary buffer edits.
    int promptCount = 0;
    tabMgr->secondaryEditorView()->appendPlainText(QStringLiteral("// secondary edit"));
    tabMgr->setUnsavedPromptHandler([&](const QString&) { ++promptCount; return QMessageBox::Cancel; });
    tabMgr->splitEditor(Qt::Vertical);
    QCOMPARE(promptCount, 1);
    QCOMPARE(tabMgr->splitOrientation(), Qt::Horizontal);
    QVERIFY(tabMgr->secondaryEditorView()->toPlainText().contains(QStringLiteral("// secondary edit")));

    // Saving on split re-orientation flushes edits to disk and completes the orientation switch.
    tabMgr->setUnsavedPromptHandler([&](const QString&) { ++promptCount; return QMessageBox::Save; });
    tabMgr->splitEditor(Qt::Vertical);
    QCOMPARE(promptCount, 2);
    QCOMPARE(tabMgr->splitOrientation(), Qt::Vertical);
    {
        QFile fh(hppPath); QVERIFY(fh.open(QIODevice::ReadOnly | QIODevice::Text));
        QVERIFY(QString::fromUtf8(fh.readAll()).contains(QStringLiteral("// secondary edit")));
    }

    // 3. Cancelling unsaved prompt aborts switchWorkspaceDirectory() without losing buffer or workspace.
    srcView->appendPlainText(QStringLiteral("// dirty workspace edit"));
    QVERIFY(srcView->document()->isModified());
    promptCount = 0;
    tabMgr->setUnsavedPromptHandler([&](const QString&) { ++promptCount; return QMessageBox::Cancel; });
    QVERIFY(!mw.switchWorkspaceDirectory(wsB.path()));
    QCOMPARE(promptCount, 1);
    QCOMPARE(mw.activeWorkspaceDirectory(), canonWsA);
    QVERIFY(srcView->toPlainText().contains(QStringLiteral("// dirty workspace edit")));

    // 4. Cancelling unsaved prompt aborts plugin self-restart; Discarding allows dry-run self-restart.
    auto* restartBtn = mw.findChild<QPushButton*>(QStringLiteral("mainWindowRestartGridLockBtn"));
    QVERIFY(restartBtn != nullptr);
    qputenv("GRIDLOCK_DRY_RUN_SELF_RESTART", "1");
    qApp->setProperty("gridlock_restart_triggered", false);
    promptCount = 0;
    restartBtn->click();
    QCOMPARE(promptCount, 1);
    QVERIFY(!qApp->property("gridlock_restart_triggered").toBool());

    tabMgr->setUnsavedPromptHandler([&](const QString&) { ++promptCount; return QMessageBox::Discard; });
    restartBtn->click();
    QVERIFY(promptCount >= 2);
    QVERIFY(qApp->property("gridlock_restart_triggered").toBool());
    qunsetenv("GRIDLOCK_DRY_RUN_SELF_RESTART");

    tabMgr->setUnsavedPromptHandler({});
    mw.close();
}

void TestMainWindowUI::testAutoSaveModifiedTabsBeforeCompilation() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString srcFile = wsDir.filePath(QStringLiteral("autosave_demo.cpp"));
    const QString binFile = wsDir.filePath(QStringLiteral("autosave_demo"));
    {
        QFile f(srcFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("int main() { return 7; }\n");
    }

    gridlock::ui::MainWindow mw;
    auto* tabMgr = mw.editorTabManager();
    QVERIFY(tabMgr != nullptr);
    QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
    QVERIFY(mw.selectTargetByName(QStringLiteral("autosave_demo")) && mw.ensureTargetBinaryCompiled());
    QVERIFY(QFileInfo::exists(binFile));

    // Backdate source and binary mtimes so binInfo.lastModified() > srcInfo.lastModified() prior to edit.
    const time_t now = std::time(nullptr);
    utimbuf srcOld{now - 20, now - 20};
    utimbuf binOld{now - 10, now - 10};
    QCOMPARE(::utime(srcFile.toLocal8Bit().constData(), &srcOld), 0);
    QCOMPARE(::utime(binFile.toLocal8Bit().constData(), &binOld), 0);
    const QDateTime oldBinMtime = QFileInfo(binFile).lastModified();

    // 1. Modify open editor buffer in memory without Ctrl+S; ensureTargetBinaryCompiled() must flush & recompile.
    auto* ed = tabMgr->openFile(srcFile);
    QVERIFY(ed != nullptr);
    ed->setPlainText(QStringLiteral("int main() { return 42; }\n"));
    ed->document()->setModified(true);
    QVERIFY(tabMgr->hasModifiedTabs());
    QVERIFY(mw.ensureTargetBinaryCompiled());
    QVERIFY(!tabMgr->hasModifiedTabs());
    QVERIFY(QFileInfo(srcFile).lastModified() > oldBinMtime);
    {
        QFile f(srcFile);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        QVERIFY(QString::fromUtf8(f.readAll()).contains(QStringLiteral("return 42;")));
    }
    {
        QProcess runProc;
        runProc.start(binFile, {});
        QVERIFY(runProc.waitForFinished(5000));
        QCOMPARE(runProc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(runProc.exitCode(), 42);
    }

    // 2. Verify buildTargetWorkflow() and rebuildTargetWorkflow() also flush dirty tabs prior to build dispatch.
    ed->setPlainText(QStringLiteral("int main() { return 19; }\n"));
    ed->document()->setModified(true);
    QVERIFY(mw.buildTargetWorkflow());
    QVERIFY(!tabMgr->hasModifiedTabs());
    {
        QFile f(srcFile);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        QVERIFY(QString::fromUtf8(f.readAll()).contains(QStringLiteral("return 19;")));
    }

    ed->setPlainText(QStringLiteral("int main() { return 23; }\n"));
    ed->document()->setModified(true);
    QVERIFY(mw.rebuildTargetWorkflow());
    QVERIFY(!tabMgr->hasModifiedTabs());
    {
        QFile f(srcFile);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        QVERIFY(QString::fromUtf8(f.readAll()).contains(QStringLiteral("return 23;")));
    }

    // 3. Verify read-only save failure aborts compilation cleanly rather than building stale disk bytes.
    const auto origPerms = QFile::permissions(srcFile);
    QVERIFY(QFile::setPermissions(srcFile, QFileDevice::ReadOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther));
    ed->setPlainText(QStringLiteral("int main() { return 99; }\n"));
    ed->document()->setModified(true);
    const bool builtWhileReadOnly = mw.ensureTargetBinaryCompiled();
    QVERIFY(QFile::setPermissions(srcFile, origPerms));
    if (::geteuid() != 0) {
        QVERIFY(!builtWhileReadOnly);
        QVERIFY(tabMgr->hasModifiedTabs());
    }
    ed->document()->setModified(false);
    mw.close();
}

void TestMainWindowUI::testAsyncBuildAboutDialogAndLauncherProbeCache() {
    using namespace gridlock::core;

    // 1. Timed-out and non-zero `mpirun --version` probes must NOT poison MpiLauncherCommandBuilder's cache.
    QTemporaryDir shimDir;
    QVERIFY(shimDir.isValid());
    auto writeShim = [&](const QString& name, const QString& body) {
        const QString p = shimDir.filePath(name);
        QFile f(p);
        const bool ok = f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate) && f.write(body.toUtf8()) >= 0;
        f.close();
        return (ok && QFile::setPermissions(p, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) ? p : QString();
    };

    const QString flakyShim = writeShim(QStringLiteral("mpirun_flaky"), QStringLiteral("#!/bin/sh\nsleep 2\necho 'HYDRA MPICH'\n"));
    const QString failShim = writeShim(QStringLiteral("mpirun_fail"), QStringLiteral("#!/bin/sh\necho 'error' >&2\nexit 1\n"));
    const QString asyncShim = writeShim(QStringLiteral("mpirun_async_hydra"), QStringLiteral("#!/bin/sh\necho 'HYDRA build details: MPICH 4.2'\n"));
    QVERIFY(!flakyShim.isEmpty() && !failShim.isEmpty() && !asyncShim.isEmpty());

    MpiLauncherCommandBuilder::clearCacheForTesting();
    QCOMPARE(MpiLauncherCommandBuilder::detectFamilyForBinary(flakyShim, 150), MpiLauncherFamily::OpenMpi);
    QVERIFY(!MpiLauncherCommandBuilder::cachedFamilyForBinary(flakyShim).has_value());

    QCOMPARE(MpiLauncherCommandBuilder::detectFamilyForBinary(failShim, 1500), MpiLauncherFamily::OpenMpi);
    QVERIFY(!MpiLauncherCommandBuilder::cachedFamilyForBinary(failShim).has_value());

    // Once the slow path recovers, subsequent probe succeeds and populates the cache cleanly.
    QVERIFY(!writeShim(QStringLiteral("mpirun_flaky"), QStringLiteral("#!/bin/sh\necho 'HYDRA build details: MPICH 4.2'\n")).isEmpty());
    QCOMPARE(MpiLauncherCommandBuilder::detectFamilyForBinary(flakyShim, 1500), MpiLauncherFamily::MpichOrIntel);
    QVERIFY(MpiLauncherCommandBuilder::cachedFamilyForBinary(flakyShim).has_value());
    QCOMPARE(MpiLauncherCommandBuilder::cachedFamilyForBinary(flakyShim).value(), MpiLauncherFamily::MpichOrIntel);

    // 2. warmCacheAsync() probes off the GUI thread and delivers a queued callback.
    gridlock::ui::MainWindow mw;
    bool warmDone = false;
    MpiLauncherFamily warmFamily = MpiLauncherFamily::Auto;
    MpiLauncherCommandBuilder::warmCacheAsync(asyncShim, &mw, [&](MpiLauncherFamily fam) {
        warmFamily = fam;
        warmDone = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(warmDone, 3000);
    QCOMPARE(warmFamily, MpiLauncherFamily::MpichOrIntel);
    QCOMPARE(MpiLauncherCommandBuilder::cachedFamilyForBinary(asyncShim).value_or(MpiLauncherFamily::Auto),
             MpiLauncherFamily::MpichOrIntel);

    // 3. Help -> About GridLock renders compiled Version::string() immediately without network git ls-remote freeze.
    auto* aboutAct = mw.findChild<QAction*>(QStringLiteral("actionAboutGridLock"));
    QVERIFY(aboutAct != nullptr);
    bool sawAboutBox = false;
    QString aboutText;
    QElapsedTimer aboutTimer;
    aboutTimer.start();
    QTimer::singleShot(0, &mw, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) box = mw.findChild<QMessageBox*>();
        if (!box) return;
        sawAboutBox = true;
        aboutText = box->text();
        if (auto* copyBtn = box->findChild<QPushButton*>(QStringLiteral("aboutCopySystemInfoBtn"))) copyBtn->click();
        box->accept();
    });
    aboutAct->trigger();
    QVERIFY(sawAboutBox && aboutText.contains(gridlock::core::Version::string()) && aboutText.contains(QString::fromLatin1(qVersion())) && aboutText.contains(QStringLiteral(QT_VERSION_STR)) && aboutText.contains(QStringLiteral("C++")) && aboutText.contains(QGuiApplication::platformName()));
    const QString clip = QGuiApplication::clipboard() ? QGuiApplication::clipboard()->text() : QString();
    QVERIFY(clip.contains(gridlock::core::Version::string()) && clip.contains(QString::fromLatin1(qVersion())) && clip.contains(QStringLiteral(QT_VERSION_STR)) && clip.contains(QStringLiteral("C++")) && clip.contains(QGuiApplication::platformName()));
    QVERIFY2(aboutTimer.elapsed() < 1500, qPrintable(QStringLiteral("About dialog took %1 ms").arg(aboutTimer.elapsed())));

    // 4. ensureTargetBinaryCompiledAsync() compiles via async QProcess and invokes completion callback.
    QTemporaryDir buildDir;
    QVERIFY(buildDir.isValid());
    const QString srcPath = buildDir.filePath(QStringLiteral("async_ok.cpp"));
    const QString binPath = buildDir.filePath(QStringLiteral("async_ok"));
    {
        QFile f(srcPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("int main() { return 0; }\n");
    }
    QVERIFY(mw.switchWorkspaceDirectory(buildDir.path()));
    QVERIFY(mw.selectTargetByName(QStringLiteral("async_ok")));
    QFile::remove(binPath);
    bool compileDone = false;
    bool compileOk = false;
    mw.ensureTargetBinaryCompiledAsync([&](bool ok) {
        compileOk = ok;
        compileDone = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(compileDone, 10000);
    QVERIFY(compileOk);
    QVERIFY(QFileInfo(binPath).exists() && QFileInfo(binPath).isExecutable());
    mw.close();
}

void TestMainWindowUI::testAsyncSearchCancellationLspCancelAndProjectBinaries() {
    using namespace gridlock::core;
    using namespace gridlock::core::utils;

    // 1. SearchEverywhereEngine generation cancellation immediately aborts file scan and text grep.
    QTemporaryDir scanDir;
    QVERIFY(scanDir.isValid());
    for (int i = 0; i < 6; ++i) {
        QFile f(scanDir.filePath(QStringLiteral("unit_%1.cpp").arg(i)));
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("int needle_token_42 = 42;\n");
    }
    std::atomic<uint64_t> gen{1};
    const QStringList allFiles = SearchEverywhereEngine::scanWorkspaceFiles(scanDir.path(), &gen, 1);
    QCOMPARE(allFiles.size(), 6);
    const auto allHits = SearchEverywhereEngine::searchWorkspaceTextStateless(scanDir.path(), allFiles, QStringLiteral("needle_token_42"), 50, &gen, 1);
    QCOMPARE(allHits.size(), 6);

    gen.store(2, std::memory_order_release);
    QVERIFY(SearchEverywhereEngine::scanWorkspaceFiles(scanDir.path(), &gen, 1).isEmpty());
    QVERIFY(SearchEverywhereEngine::searchWorkspaceTextStateless(scanDir.path(), allFiles, QStringLiteral("needle_token_42"), 50, &gen, 1).isEmpty());

    // 2. ClangdLspClient::cancelRequest() / cancelCompletionSeq() clears pending state cleanly.
    ClangdLspClient lspClient;
    QVERIFY(!lspClient.cancelRequest(0));
    QVERIFY(!lspClient.cancelRequest(-1));
    QVERIFY(lspClient.cancelRequest(42));
    QCOMPARE(lspClient.activePendingCompletionRequestId(), -1);
    QVERIFY(!lspClient.hasPendingCompletion(42));

    // 3. ProjectSettingsDialog discovers workspace ELF binaries asynchronously via QFutureWatcher without blocking constructor.
    QTemporaryDir projDir;
    QVERIFY(projDir.isValid());
    QVERIFY(QDir(projDir.path()).mkpath(QStringLiteral("build")));
    const QString fakeElf = projDir.filePath(QStringLiteral("build/async_target_bin"));
    {
        QFile ef(fakeElf);
        QVERIFY(ef.open(QIODevice::WriteOnly));
        ef.write("\x7f""ELF\x02\x01\x01\x00", 8);
    }
    QVERIFY(QFile::setPermissions(fakeElf, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    cfg.setWorkspace(projDir.path());
    {
        gridlock::ui::ProjectSettingsDialog dlg;
        auto* combo = dlg.findChild<QComboBox*>(QStringLiteral("targetBinaryCombo"));
        QVERIFY(combo != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(combo->findData(QFileInfo(fakeElf).absoluteFilePath()) >= 0, 3000);
    }
    cfg.setWorkspace(prevWs);
}

void TestMainWindowUI::testDialogCancelRollbackAndApplyStaging() {
    auto& tm = gridlock::core::managers::ThemeManager::instance();
    auto& sm = gridlock::core::ShortcutManager::instance();
    auto& dm = gridlock::core::DocsetManager::instance();
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString origTheme = tm.activeThemeId(), origDocDir = dm.docsetDirectory();
    QSettings qset(QStringLiteral("gridlock"), QStringLiteral("debugger"));
    const QVariant origQsetTheme = qset.value(QStringLiteral("appearance/theme"));
    const QVariant origDefaultScope = qset.value(QStringLiteral("debugger/default_bp_suspend_scope"));
    struct StateRestoreGuard {
        QString theme, docDir; QVariant qTheme, qScope;
        ~StateRestoreGuard() {
            gridlock::core::managers::ThemeManager::instance().applyTheme(theme, true);
            gridlock::core::DocsetManager::instance().setDocsetDirectory(docDir);
            gridlock::core::ShortcutManager::instance().resetAllToDefaults(true);
            QSettings s(QStringLiteral("gridlock"), QStringLiteral("debugger"));
            if (qTheme.isValid()) s.setValue(QStringLiteral("appearance/theme"), qTheme);
            if (qScope.isValid()) s.setValue(QStringLiteral("debugger/default_bp_suspend_scope"), qScope);
            else s.remove(QStringLiteral("debugger/default_bp_suspend_scope"));
            s.remove(QStringLiteral("RemoteTarget")); s.sync();
        }
    } restoreGuard{origTheme, origDocDir, origQsetTheme, origDefaultScope};

    gridlock::ui::MainWindow mw; mw.resize(1280, 800); mw.show(); QApplication::processEvents();
    const QString altThemeA = (origTheme == QStringLiteral("gruvbox_dark")) ? QStringLiteral("nord_dark") : QStringLiteral("gruvbox_dark");
    const QString altThemeB = (origTheme == QStringLiteral("dracula_dark")) ? QStringLiteral("one_dark") : QStringLiteral("dracula_dark");
    const QKeySequence origPlotSeq = sm.shortcutForAction(QStringLiteral("actionArrayPlotter"));
    QTemporaryDir docTmpDir; QVERIFY(docTmpDir.isValid());
    auto findPlotRow = [](QTableWidget* tbl) {
        for (int r = 0; r < tbl->rowCount(); ++r)
            if (tbl->item(r, 1) && tbl->item(r, 1)->data(Qt::UserRole).toString() == QStringLiteral("actionArrayPlotter")) return r;
        return -1;
    };

    // 1. PreferencesDialog: preview Theme, edit Keybinding, stage Docset dir, then Cancel -> zero persistence.
    {
        gridlock::ui::PreferencesDialog prefs(&mw);
        auto* themeCombo = prefs.findChild<QComboBox*>(QStringLiteral("themeSelectorCombo"));
        auto* kbTbl = prefs.findChild<QTableWidget*>(QStringLiteral("keybindingsTable"));
        auto* clearBtn = prefs.findChild<QPushButton*>(QStringLiteral("keybindingsClearShortcutBtn"));
        auto* docDirEdit = prefs.findChild<QLineEdit*>(QStringLiteral("docsetDirectoryEdit"));
        auto* detectZealBtn = prefs.findChild<QPushButton*>(QStringLiteral("docsetDetectZealBtn"));
        QVERIFY(themeCombo && kbTbl && clearBtn && docDirEdit && detectZealBtn);
        themeCombo->setCurrentIndex(themeCombo->findData(altThemeA)); QApplication::processEvents();
        QCOMPARE(tm.activeThemeId(), altThemeA);
        const int plotRow = findPlotRow(kbTbl); QVERIFY(plotRow >= 0);
        kbTbl->setCurrentCell(plotRow, 0); clearBtn->click(); QApplication::processEvents();
        QCOMPARE(sm.shortcutForAction(QStringLiteral("actionArrayPlotter")), origPlotSeq);
        docDirEdit->setText(docTmpDir.path()); detectZealBtn->click(); QApplication::processEvents();
        QCOMPARE(dm.docsetDirectory(), origDocDir);
        prefs.reject(); QApplication::processEvents();
        QCOMPARE(tm.activeThemeId(), origTheme);
        QCOMPARE(sm.shortcutForAction(QStringLiteral("actionArrayPlotter")), origPlotSeq);
        QCOMPARE(dm.docsetDirectory(), origDocDir);
        QVERIFY(!cfg.customShortcuts().contains(QStringLiteral("actionArrayPlotter")));
    }

    // 2. PreferencesDialog: Apply commits Theme/Keybindings/Docsets and updates snapshot for subsequent Cancel.
    {
        gridlock::ui::PreferencesDialog prefs(&mw);
        auto* themeCombo = prefs.findChild<QComboBox*>(QStringLiteral("themeSelectorCombo"));
        auto* kbTbl = prefs.findChild<QTableWidget*>(QStringLiteral("keybindingsTable"));
        auto* clearBtn = prefs.findChild<QPushButton*>(QStringLiteral("keybindingsClearShortcutBtn"));
        auto* docDirEdit = prefs.findChild<QLineEdit*>(QStringLiteral("docsetDirectoryEdit"));
        auto* btnBox = prefs.findChild<QDialogButtonBox*>();
        auto* applyBtn = btnBox ? btnBox->button(QDialogButtonBox::Apply) : nullptr;
        QVERIFY(themeCombo && kbTbl && clearBtn && docDirEdit && applyBtn);
        themeCombo->setCurrentIndex(themeCombo->findData(altThemeA));
        const int plotRow = findPlotRow(kbTbl); QVERIFY(plotRow >= 0);
        kbTbl->setCurrentCell(plotRow, 0); clearBtn->click(); docDirEdit->setText(docTmpDir.path());
        applyBtn->click(); QApplication::processEvents();
        QCOMPARE(tm.activeThemeId(), altThemeA);
        QVERIFY(sm.shortcutForAction(QStringLiteral("actionArrayPlotter")).isEmpty());
        QCOMPARE(dm.docsetDirectory(), docTmpDir.path());
        themeCombo->setCurrentIndex(themeCombo->findData(altThemeB)); QCOMPARE(tm.activeThemeId(), altThemeB);
        prefs.reject(); QCOMPARE(tm.activeThemeId(), altThemeA);
    }

    // 3. ConditionalBreakpointDialog: toggle Enabled + Make Default + Cancel emits nothing; Accept commits.
    {
        qset.remove(QStringLiteral("debugger/default_bp_suspend_scope")); qset.sync();
        gridlock::ui::ConditionalBreakpointDialog bpDlg(QString(), &mw);
        bpDlg.setSourceDocumentContext(QStringLiteral("/tmp/cancel_bp.cpp"), QStringLiteral("int x = 1;\n"), 1);
        bpDlg.setTargetLineContext(1, QStringLiteral("int x = 1;")); bpDlg.setBreakpointEnabled(true);
        QSignalSpy toggleSpy(&bpDlg, &gridlock::ui::ConditionalBreakpointDialog::breakpointEnabledToggled);
        auto* enChk = bpDlg.findChild<QCheckBox*>(QStringLiteral("bpEnabledCheck"));
        auto* makeDefBtn = bpDlg.findChild<QPushButton*>(QStringLiteral("makeDefaultScopeBtn"));
        QVERIFY(enChk && makeDefBtn);
        bpDlg.setSuspendScope(QStringLiteral("Rank")); makeDefBtn->click(); enChk->setChecked(false);
        QCOMPARE(toggleSpy.count(), 0); bpDlg.reject(); QCOMPARE(toggleSpy.count(), 0);
        qset.sync(); QVERIFY(!qset.contains(QStringLiteral("debugger/default_bp_suspend_scope")));
        bpDlg.setSuspendScope(QStringLiteral("Rank")); makeDefBtn->click(); enChk->setChecked(false); bpDlg.accept();
        QCOMPARE(toggleSpy.count(), 1); QVERIFY(!toggleSpy.first().at(2).toBool());
        qset.sync(); QCOMPARE(qset.value(QStringLiteral("debugger/default_bp_suspend_scope")).toString(), QStringLiteral("Rank"));
    }

    // 4. AttachProcessDialog: editing Remote Target fields + Cancel leaves state untouched; Accept persists.
    {
        qset.remove(QStringLiteral("RemoteTarget")); qset.sync();
        mw.setRemoteTargetDialogState(gridlock::RemoteTargetDialogState{});
        gridlock::ui::AttachProcessDialog cancelDlg(&mw); cancelDlg.setRemoteTargetTabActive(true);
        cancelDlg.setRemoteTargetFields(QStringLiteral("node9:5555..5558"), QStringLiteral("/tmp/cancelled_elf"), QStringLiteral("gdb-multiarch"), true);
        cancelDlg.reject();
        QVERIFY(!mw.remoteTargetDialogState().initialized);
        qset.sync(); QVERIFY(!qset.contains(QStringLiteral("RemoteTarget/endpoints")));
        gridlock::ui::AttachProcessDialog acceptDlg(&mw); acceptDlg.setRemoteTargetTabActive(true);
        acceptDlg.setRemoteTargetFields(QStringLiteral("node9:5555..5558"), QStringLiteral("/tmp/accepted_elf"), QStringLiteral("gdb-multiarch"), true);
        acceptDlg.accept();
        QVERIFY(mw.remoteTargetDialogState().initialized && mw.remoteTargetDialogState().endpoints == QStringLiteral("node9:5555..5558"));
        qset.sync(); QCOMPARE(qset.value(QStringLiteral("RemoteTarget/endpoints")).toString(), QStringLiteral("node9:5555..5558"));
    }
    mw.close();
}

void TestMainWindowUI::testAsyncProfilerFortranHoverAndVariableTreePathKeys() {
    // 1. Async MemoryProfilerWidget::refreshAllRanks() aggregates multi-rank smaps off the GUI thread.
    gridlock::ui::MemoryProfilerWidget prof; const qint64 selfPid = QCoreApplication::applicationPid();
    prof.setAvailableRanks(4, 0, [selfPid](int) { return selfPid; });
    QSignalSpy profSpy(&prof, &gridlock::ui::MemoryProfilerWidget::allRanksRefreshCompleted);
    prof.refreshAllRanks();
    QTRY_COMPARE_WITH_TIMEOUT(profSpy.count(), 1, 5000);
    QCOMPARE(profSpy.first().at(0).toInt(), 4);
    QVERIFY(!prof.isAsyncRefreshInFlight() && prof.treemapRectCount() >= 1);

    // 2. ArrayPlotCanvas caps rank legend to 8 ranks + "+N more" and uses computeLinearIndex for Fortran Z>0 hover.
    gridlock::ui::ArrayPlotDialog plotDlg;
    for (int r = 0; r < 32; ++r) plotDlg.setRankOverlaySamples(r, {1.0, 2.0, 3.0});
    QVERIFY(plotDlg.canvas() != nullptr);
    const QStringList legend = plotDlg.canvas()->activeLegendLabels();
    QCOMPARE(legend.size(), 9); QCOMPARE(legend.last(), QStringLiteral("+24 more"));
    QVector<double> tensor(24); for (int i = 0; i < 24; ++i) tensor[i] = 100.0 + i;
    plotDlg.setSamples(tensor, 4, 3); plotDlg.setPlotMode(gridlock::ui::ArrayPlotDialog::PlotMode::Heatmap2D);
    plotDlg.setTensorDimensions(3, 4, 2); plotDlg.setZSlice(1); plotDlg.setSourceLanguage(gridlock::SourceLanguage::Fortran);
    plotDlg.resize(720, 480); plotDlg.show(); QApplication::processEvents();
    const QRect pr = plotDlg.canvas()->plotAreaRect();
    const QPoint cellPt(pr.left() + (pr.width() * 3) / 6, pr.top() + (pr.height() * 5) / 8); // col=1, row=2
    QMouseEvent moveEv(QEvent::MouseMove, QPointF(cellPt), QPointF(cellPt), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(plotDlg.canvas(), &moveEv);
    QVERIFY2(plotDlg.statusText().contains(QStringLiteral("(idx 18) = 118")), qPrintable(plotDlg.statusText()));
    plotDlg.close();

    // 3. VariableTreeModel parses nested {...} children and keys m_previousValues by full expression path (a.x vs b.x).
    gridlock::GdbRankCoordinator coord; coord.initializeMockSession(1, true);
    gridlock::VariableTreeModel model(&coord);
    model.loadLocals(0);
    model.handleGdbOutput(0, QStringLiteral("^done,name=\"var_1_a\",numchild=\"2\",value=\"{...}\",type=\"Pair\""));
    model.handleGdbOutput(0, QStringLiteral("^done,name=\"var_1_b\",numchild=\"1\",value=\"{...}\",type=\"Pair\""));
    model.handleGdbOutput(0, QStringLiteral("^done,numchild=\"2\",children=[child={name=\"var_1_a.x\",exp=\"x\",numchild=\"0\",value=\"10\",type=\"int\"},child={name=\"var_1_a.nest\",exp=\"nest\",numchild=\"1\",value=\"{inner = {k = 42}, tag = \\\"ok\\\"}\",type=\"Inner\"}]"));
    model.handleGdbOutput(0, QStringLiteral("^done,numchild=\"1\",children=[child={name=\"var_1_b.x\",exp=\"x\",numchild=\"0\",value=\"20\",type=\"int\"}]"));
    const QModelIndex aIdx = model.index(0, 0), bIdx = model.index(1, 0);
    QCOMPARE(model.data(model.index(1, 1, aIdx), Qt::DisplayRole).toString(), QStringLiteral("{inner = {k = 42}, tag = \"ok\"}"));
    QVERIFY(model.setData(model.index(0, 1, aIdx), QStringLiteral("99"), Qt::EditRole));
    QCOMPARE(model.data(model.index(0, 1, aIdx), Qt::BackgroundRole).value<QColor>(), QColor("#f38ba8"));
    QVERIFY(!model.data(model.index(0, 1, bIdx), Qt::BackgroundRole).isValid());
}
