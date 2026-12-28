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
#include "../../src/ui/docks/SymbolsDockWidget.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"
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
    auto& mw = gridlock::tests::acquireSharedMainWindow(1366, 840);
    gridlock::core::ConfigManager::instance().trustWorkspace(QDir::currentPath());
    gridlock::core::ConfigManager::instance().trustWorkspace(wsDir.path());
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
}

void TestMainWindowUI::testProgressiveDisclosurePerspectivesAndSingleRank() {
    auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800);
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
    QVERIFY(mw.findChild<QPushButton*>(QStringLiteral("perspectiveSourceBtn")) && mw.findChild<QPushButton*>(QStringLiteral("perspectiveDebugBtn")) && mw.findChild<QPushButton*>(QStringLiteral("perspectiveBinaryBtn")) && !mw.findChild<QPushButton*>(QStringLiteral("perspectiveMpiBtn")));

    // 1. Verify idle Source perspective gives SourceCodeView >= 60% of 1280px width, hides disassembly/nav/debug docks,
    //    defaults the bottom console to Build (not Memory View), and hides SYMBOLS/STRINGS binary tabs on the left PROJECT pane.
    QCOMPARE(mw.workspacePerspective(), QStringLiteral("Source"));
    if (auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) {
      QVERIFY2(bottomTabs->currentWidget() && bottomTabs->currentWidget()->objectName() == QStringLiteral("BuildDiagnosticsDock"),
               qPrintable(QStringLiteral("Startup SOURCE bottom tab must default to BuildDiagnosticsDock, got: %1")
                              .arg(bottomTabs->currentWidget() ? bottomTabs->currentWidget()->objectName() : QStringLiteral("<null>"))));
    }
    QVERIFY2(srcView->width() >= static_cast<int>(mw.width() * 0.60), qPrintable(QStringLiteral("SourceCodeView width %1 < 60%% of %2").arg(srcView->width()).arg(mw.width())));
    QVERIFY(!disasm->isVisible() && !navTb->isVisible() && !varsDock->isVisible() && !rackDock->isVisible());
    auto* explorer = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
    QVERIFY(explorer != nullptr);
    auto* symsBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerSymbolsModeBtn"));
    auto* strsBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerStringsModeBtn"));
    QVERIFY(symsBtn && strsBtn && symsBtn->isHidden() && strsBtn->isHidden());
    if (QWidget* hdr = explorer->titleBarWidget(); auto* lbl = hdr ? hdr->findChild<QLabel*>() : nullptr) {
      QCOMPARE(lbl->text(), QStringLiteral("PROJECT / FILES"));
    }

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
    (void)mw.expressionEvaluatorWidget();
    auto* evalRankCombo = mw.findChild<QComboBox*>(QStringLiteral("evaluatorRankCombo"));
    QVERIFY(varsDock->isVisible() && cstackDock->isVisible() && !rackDock->isVisible());
    QVERIFY(varRankCombo && varRankCombo->isHidden() && evalRankCombo && evalRankCombo->isHidden());
    rankSpin->setValue(4); QApplication::processEvents();
    QVERIFY(rackDock->isVisible() && !varRankCombo->isHidden() && !evalRankCombo->isHidden());

    // Verify SOURCE -> DEBUG keeps CallStackDock raised over ServerRackDock and lower-right tab order is Call Stack | Breakpoints | Server Rack.
    mw.setWorkspacePerspective(QStringLiteral("Source")); QApplication::processEvents();
    mw.setWorkspacePerspective(QStringLiteral("Debug")); QApplication::processEvents();
    auto findTabBarContaining = [&](const QString& label) -> QTabBar* {
      for (QTabBar* tb : mw.findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (!tb || tb->isHidden()) continue;
        for (int i = 0; i < tb->count(); ++i) {
          if (tb->tabText(i) == label) return tb;
        }
      }
      return nullptr;
    };
    QTabBar* lowerRightBar = findTabBarContaining(QStringLiteral("Call Stack"));
    QVERIFY2(lowerRightBar != nullptr, "Lower-right QTabBar containing Call Stack must exist");
    QStringList lowerOrder;
    for (int i = 0; i < lowerRightBar->count(); ++i) lowerOrder << lowerRightBar->tabText(i);
    const int idxCstack = lowerOrder.indexOf(QStringLiteral("Call Stack"));
    const int idxBp = lowerOrder.indexOf(QStringLiteral("Breakpoints"));
    const int idxRack = lowerOrder.indexOf(QStringLiteral("Server Rack"));
    QVERIFY2(idxCstack >= 0 && idxBp > idxCstack && idxRack > idxBp,
             qPrintable(QStringLiteral("Expected Call Stack | Breakpoints | Server Rack order, got: %1").arg(lowerOrder.join(QStringLiteral(" | ")))));
    QCOMPARE(lowerRightBar->tabText(lowerRightBar->currentIndex()), QStringLiteral("Call Stack"));

    // Verify MainVerticalSplitter bottom height is preserved across SOURCE / DEBUG perspective switches.
    if (auto* vSplit = mw.findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"))) {
      vSplit->setSizes({420, 320});
      QApplication::processEvents();
      const int savedBottomH = vSplit->sizes().value(1);
      mw.setWorkspacePerspective(QStringLiteral("Source")); QApplication::processEvents();
      mw.setWorkspacePerspective(QStringLiteral("Debug")); QApplication::processEvents();
      const int splitTol = (std::max)(4, savedBottomH / 50);
      QVERIFY2(std::abs(vSplit->sizes().value(1) - savedBottomH) <= splitTol,
               qPrintable(QStringLiteral("Expected preserved bottom height ~%1 (+/-%2), got %3").arg(savedBottomH).arg(splitTol).arg(vSplit->sizes().value(1))));
    }

    // 4. Verify SymbolsDock resides in Qt::RightDockWidgetArea tabified right after Variables | Registers | Watch,
    //    keeps Variables as the active front tab, supports Symbols/Strings filtering and activation,
    //    does NOT force-redock floating docks across perspectives, and expands central editor when left dock closes.
    auto* watchDock = mw.findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
    auto* symbolsDock = mw.findChild<QDockWidget*>(QStringLiteral("SymbolsDock"));
    auto* symbolsWidget = mw.symbolsDockWidget();
    QVERIFY(watchDock && symbolsDock && symbolsWidget);
    QCOMPARE(mw.dockWidgetArea(symbolsDock), Qt::RightDockWidgetArea);
    QVERIFY2(symbolsDock->isVisible(), "SymbolsDock must be visible in Debug perspective");
    const QList<QDockWidget*> upperRightTabs = mw.tabifiedDockWidgets(varsDock);
    QVERIFY2(upperRightTabs.contains(regDock) && upperRightTabs.contains(watchDock) && upperRightTabs.contains(symbolsDock),
             "Variables, Registers, Watch, and Symbols must be tabified together in Qt::RightDockWidgetArea");
    QTabBar* upperRightTabBar = nullptr;
    for (QTabBar* tb : mw.findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
      if (!tb) continue;
      QStringList labels;
      for (int i = 0; i < tb->count(); ++i) labels << tb->tabText(i);
      if (labels.contains(QStringLiteral("Variables")) && labels.contains(QStringLiteral("Symbols"))) {
        upperRightTabBar = tb;
        break;
      }
    }
    QVERIFY2(upperRightTabBar != nullptr, "Upper-right QTabBar containing Variables and Symbols must exist");
    QStringList tabOrder;
    for (int i = 0; i < upperRightTabBar->count(); ++i) tabOrder << upperRightTabBar->tabText(i);
    const int idxVars = tabOrder.indexOf(QStringLiteral("Variables"));
    const int idxRegs = tabOrder.indexOf(QStringLiteral("Registers"));
    const int idxWatch = tabOrder.indexOf(QStringLiteral("Watch"));
    const int idxSyms = tabOrder.indexOf(QStringLiteral("Symbols"));
    QVERIFY2(idxVars >= 0 && idxRegs > idxVars && idxWatch > idxRegs && idxSyms > idxWatch,
             qPrintable(QStringLiteral("Expected Variables | Registers | Watch | Symbols order, got: %1").arg(tabOrder.join(QStringLiteral(" | ")))));
    QCOMPARE(upperRightTabBar->tabText(upperRightTabBar->currentIndex()), QStringLiteral("Variables"));

    QVERIFY2(symsBtn->isHidden() && strsBtn->isHidden(),
             "Left ProjectExplorerDock must stay focused on Files without duplicate Symbols/Strings buttons");
    symbolsWidget->seedDefaultSymbols();
    symbolsWidget->seedDefaultStrings();
    QVERIFY(symbolsWidget->isSymbolsMode() && symbolsWidget->symbolCount() >= 6);
    QSignalSpy symSelSpy(symbolsWidget, &gridlock::ui::SymbolsDockWidget::symbolAddressSelected);
    QVERIFY(symbolsWidget->activateSymbol(QStringLiteral("sym.main")));
    QCOMPARE(symSelSpy.count(), 1);
    symbolsWidget->setStringsMode(true);
    QVERIFY(symbolsWidget->isStringsMode() && symbolsWidget->stringCount() >= 5);
    symbolsWidget->setStringsMode(false);

    const int mwWidthBeforeFloat = mw.width();
    mw.toggleDockFloating(regDock); QVERIFY(mw.isDockFloating(regDock));
    mw.setWorkspacePerspective(QStringLiteral("Binary")); QApplication::processEvents();
    QVERIFY(mw.isDockFloating(regDock) && disasm->isVisible() && disasm->minimumWidth() < mw.width() / 2 && mw.width() <= mwWidthBeforeFloat);
    QVERIFY(symbolsDock->isVisible());
    mw.setWorkspacePerspective(QStringLiteral("Source")); QApplication::processEvents();
    QVERIFY2(!symbolsDock->isVisible() && symsBtn->isHidden() && strsBtn->isHidden(),
             "Returning to SOURCE perspective must hide right-side SymbolsDock alongside debug docks");

    // Verify hiding the left ProjectExplorerDock expands the central workspace cleanly with zero dead left sliver.
    QWidget* central = mw.centralWidget();
    QVERIFY(central != nullptr && explorer->isVisible());
    const int widthWithLeft = central->width();
    explorer->hide();
    QApplication::processEvents();
    const int styleMargin = (std::max)(mw.contentsMargins().left(),
                                       mw.style()->pixelMetric(QStyle::PM_LayoutLeftMargin, nullptr, &mw));
    QVERIFY2(central->x() <= styleMargin && central->width() > widthWithLeft,
             qPrintable(QStringLiteral("Hiding left dock must expand central editor (x=%1 margin=%2, w=%3 vs %4)")
                            .arg(central->x()).arg(styleMargin).arg(central->width()).arg(widthWithLeft)));

    // Verify switching from idle SOURCE into binary-centric AsmCfgOnly unhides right inspection docks and activates Memory View.
    mw.setWorkspacePerspective(QStringLiteral("Source")); QApplication::processEvents();
    mw.setEditorViewMode(gridlock::ui::MainWindow::EditorViewMode::AsmCfgOnly); QApplication::processEvents();
    QVERIFY2(varsDock->isVisible() && cstackDock->isVisible() && symbolsDock->isVisible(),
             "Switching from idle SOURCE to AsmCfgOnly must unhide right inspection docks");
    if (auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) {
      QVERIFY2(bottomTabs->currentWidget() && bottomTabs->currentWidget()->objectName() == QStringLiteral("MemViewDock"),
               "Binary-centric mode must activate Memory View in BottomConsoleTabs");
    }

    // Verify redocking VariablesDock preserves Variables | Registers | Watch | Symbols tab order.
    mw.setWorkspacePerspective(QStringLiteral("Debug")); QApplication::processEvents();
    mw.toggleDockFloating(varsDock); QApplication::processEvents();
    QVERIFY(mw.isDockFloating(varsDock));
    mw.redockWidget(varsDock); QApplication::processEvents();
    QTabBar* varsRedockBar = findTabBarContaining(QStringLiteral("Variables"));
    QVERIFY(varsRedockBar != nullptr);
    QStringList varsRedockOrder;
    for (int i = 0; i < varsRedockBar->count(); ++i) varsRedockOrder << varsRedockBar->tabText(i);
    QVERIFY2(varsRedockOrder.indexOf(QStringLiteral("Variables")) == 0 &&
             varsRedockOrder.indexOf(QStringLiteral("Symbols")) > varsRedockOrder.indexOf(QStringLiteral("Watch")),
             qPrintable(QStringLiteral("Redocking VariablesDock broke order: %1").arg(varsRedockOrder.join(QStringLiteral(" | ")))));

    // Verify Reset Default Window Layout keeps hidden ExecutionControlDock hidden, restores left Files dock,
    // and preserves Variables | Registers | Watch | Symbols + Call Stack | Breakpoints | Server Rack.
    auto* execCtrlDock = mw.findChild<QDockWidget*>(QStringLiteral("ExecutionControlDock"));
    QVERIFY(execCtrlDock && execCtrlDock->isHidden());
    mw.resetDefaultWindowLayout(); QApplication::processEvents();
    QVERIFY2(execCtrlDock->isHidden(), "resetDefaultWindowLayout() must not force hidden ExecutionControlDock visible");
    QVERIFY(explorer->isVisible() && mw.dockWidgetArea(explorer) == Qt::LeftDockWidgetArea);
    QVERIFY(!mw.isDockFloating(regDock) && mw.dockWidgetArea(symbolsDock) == Qt::RightDockWidgetArea);
    QVERIFY(mw.tabifiedDockWidgets(varsDock).contains(symbolsDock));
    QTabBar* resetTabBar = findTabBarContaining(QStringLiteral("Symbols"));
    QVERIFY(resetTabBar != nullptr);
    QStringList resetUpperOrder;
    for (int i = 0; i < resetTabBar->count(); ++i) resetUpperOrder << resetTabBar->tabText(i);
    QVERIFY2(resetUpperOrder.indexOf(QStringLiteral("Variables")) == 0 &&
             resetUpperOrder.indexOf(QStringLiteral("Registers")) == 1 &&
             resetUpperOrder.indexOf(QStringLiteral("Watch")) == 2 &&
             resetUpperOrder.indexOf(QStringLiteral("Symbols")) == 3,
             qPrintable(QStringLiteral("Reset upper-right order mismatch: %1").arg(resetUpperOrder.join(QStringLiteral(" | ")))));
    QCOMPARE(resetTabBar->tabText(resetTabBar->currentIndex()), QStringLiteral("Variables"));
    QTabBar* resetLowerBar = findTabBarContaining(QStringLiteral("Call Stack"));
    QVERIFY(resetLowerBar != nullptr);
    QStringList resetLowerOrder;
    for (int i = 0; i < resetLowerBar->count(); ++i) resetLowerOrder << resetLowerBar->tabText(i);
    QVERIFY2(resetLowerOrder.indexOf(QStringLiteral("Call Stack")) == 0 &&
             resetLowerOrder.indexOf(QStringLiteral("Breakpoints")) == 1 &&
             resetLowerOrder.indexOf(QStringLiteral("Server Rack")) == 2,
             qPrintable(QStringLiteral("Reset lower-right order mismatch: %1").arg(resetLowerOrder.join(QStringLiteral(" | ")))));
    QCOMPARE(resetLowerBar->tabText(resetLowerBar->currentIndex()), QStringLiteral("Call Stack"));

    // 5. Verify Preferences -> Plugins staging, trust approval, GitHub tab, and VariablesDockWidget Plugin Actions.
    extern void gridlockVerifyPluginSubsystemUi(gridlock::ui::MainWindow& mw);
    gridlockVerifyPluginSubsystemUi(mw);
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

    auto& mw = gridlock::tests::acquireSharedMainWindow();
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
    QVERIFY(hdrView->isModified());
    tabMgr->setCurrentWidget(srcView);
    tabMgr->splitEditor(Qt::Horizontal);
    QVERIFY(tabMgr->isSplitActive() && tabMgr->secondaryEditorView() != nullptr);
    QVERIFY(tabMgr->secondaryEditorView()->toPlainText().contains(QStringLiteral("// unsaved header edit")));
    QVERIFY(tabMgr->secondaryEditorView()->isModified());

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
    QVERIFY(srcView->isModified());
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
    for (auto* v : tabMgr->openViews()) if (v) v->setModified(false);

    // 5. Bottom status bar #cutterStatusGitBranch visibility across Git vs non-Git workspaces and live HEAD switches.
    mw.show();
    QApplication::processEvents();
    auto* telemetryLabel = mw.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
    auto* gitBranchLabel = mw.findChild<QLabel*>(QStringLiteral("cutterStatusGitBranch"));
    QVERIFY(telemetryLabel != nullptr);
    QVERIFY2(gitBranchLabel != nullptr, "Status bar must host #cutterStatusGitBranch alongside #cutterStatusTelemetry");
    QVERIFY(!gitBranchLabel->isVisible());

    const QString wsBGitDir = QDir(wsB.path()).filePath(QStringLiteral(".git"));
    QVERIFY(QDir().mkpath(wsBGitDir));
    const QString wsBHead = QDir(wsBGitDir).filePath(QStringLiteral("HEAD"));
    {
        QFile hf(wsBHead);
        QVERIFY(hf.open(QIODevice::WriteOnly | QIODevice::Text));
        hf.write("ref: refs/heads/feature/git-pill\n");
    }
    QVERIFY(mw.switchWorkspaceDirectory(wsB.path()));
    QApplication::processEvents();
    QVERIFY2(gitBranchLabel->isVisible(), "#cutterStatusGitBranch must be visible inside a Git repository");
    QVERIFY2(gitBranchLabel->text().startsWith(QStringLiteral("GIT: feature/git-pill")),
             qPrintable(QStringLiteral("Unexpected git status badge text: %1").arg(gitBranchLabel->text())));

    {
        QFile hf(wsBHead);
        QVERIFY(hf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        hf.write("ref: refs/heads/hotfix/mpi\n");
    }
    QTRY_VERIFY_WITH_TIMEOUT(gitBranchLabel->text().startsWith(QStringLiteral("GIT: hotfix/mpi")), 3000);

    // PreferencesDialog allows disabling the status-bar VCS badge and configuring an explicit VCS CLI path.
    {
        auto& cfg = gridlock::core::ConfigManager::instance();
        const bool prevShow = cfg.showVcsStatusBadge();
        const QString prevPath = cfg.vcsExecutablePath();
        gridlock::ui::PreferencesDialog prefs(&mw);
        QObject::connect(&prefs, &gridlock::ui::PreferencesDialog::preferencesChanged, &mw, [&mw]() {
            mw.switchWorkspaceDirectory(mw.activeWorkspaceDirectory());
        });
        auto* vcsCheck = prefs.findChild<QCheckBox*>(QStringLiteral("vcsShowStatusBadgeCheck"));
        auto* vcsPathEdit = prefs.findChild<QLineEdit*>(QStringLiteral("vcsExecutablePathEdit"));
        QVERIFY(vcsCheck != nullptr && vcsPathEdit != nullptr);
        QVERIFY(vcsCheck->isChecked());
        vcsCheck->setChecked(false);
        vcsPathEdit->setText(QStringLiteral("/usr/bin/git"));
        prefs.apply();
        QApplication::processEvents();
        QVERIFY(!cfg.showVcsStatusBadge());
        QCOMPARE(cfg.vcsExecutablePath(), QStringLiteral("/usr/bin/git"));
        QVERIFY2(!gitBranchLabel->isVisible(), "Disabling VCS status badge in Preferences must hide #cutterStatusGitBranch");
        vcsCheck->setChecked(prevShow);
        vcsPathEdit->setText(prevPath);
        prefs.apply();
        QApplication::processEvents();
    }

    QVERIFY(mw.switchWorkspaceDirectory(wsA.path()));
    QApplication::processEvents();
    QVERIFY2(!gitBranchLabel->isVisible(), "#cutterStatusGitBranch must hide cleanly in a non-Git workspace");

    // 6. ProjectExplorerWidget: Show Hidden Files context menu toggle & ConfigManager persistence.
    {
        QStandardPaths::setTestModeEnabled(true);
        QTemporaryDir cfgDir;
        QTemporaryDir hiddenWs;
        QVERIFY(cfgDir.isValid() && hiddenWs.isValid());
        const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
        qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
        struct CfgGuard {
            QByteArray prev;
            ~CfgGuard() {
                if (prev.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
                else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prev);
            }
        } cfgGuard{prevCfg};

        QVERIFY(QDir().mkpath(hiddenWs.filePath(QStringLiteral("src"))));
        QVERIFY(QDir().mkpath(hiddenWs.filePath(QStringLiteral(".github"))));
        {
            QFile f1(hiddenWs.filePath(QStringLiteral("main.cpp")));
            QVERIFY(f1.open(QIODevice::WriteOnly | QIODevice::Text));
            f1.write("int main() { return 0; }\n");
            QFile f2(hiddenWs.filePath(QStringLiteral(".gitignore")));
            QVERIFY(f2.open(QIODevice::WriteOnly | QIODevice::Text));
            f2.write("builddir/\n");
        }
        auto* explorer = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
        QVERIFY(explorer != nullptr);
        QVERIFY(mw.switchWorkspaceDirectory(hiddenWs.path()));
        QApplication::processEvents();

        auto& cfg = gridlock::core::ConfigManager::instance();
        QVERIFY(!cfg.showHiddenFiles());
        QVERIFY(!explorer->showHiddenFiles());
        QTRY_VERIFY_WITH_TIMEOUT(explorer->modelIndexForFilePath(hiddenWs.filePath(QStringLiteral("main.cpp"))).isValid(), 3000);
        QVERIFY2(!explorer->modelIndexForFilePath(hiddenWs.filePath(QStringLiteral(".gitignore"))).isValid(),
                 "Hidden .gitignore must be excluded by default");
        QVERIFY2(!explorer->modelIndexForFilePath(hiddenWs.filePath(QStringLiteral(".github"))).isValid(),
                 "Hidden .github/ must be excluded by default");

        // Context menu on empty viewport space must expose checkable #projectExplorerShowHiddenAction.
        QMenu ctxMenu;
        explorer->populateTreeContextMenu(&ctxMenu, QModelIndex());
        QAction* showHiddenAct = nullptr;
        for (QAction* act : ctxMenu.actions()) {
            if (act && act->objectName() == QLatin1String("projectExplorerShowHiddenAction")) {
                showHiddenAct = act;
                break;
            }
        }
        QVERIFY2(showHiddenAct != nullptr && showHiddenAct->isCheckable() && !showHiddenAct->isChecked(),
                 "Context menu must expose unchecked checkable #projectExplorerShowHiddenAction");

        showHiddenAct->trigger();
        QApplication::processEvents();
        QVERIFY(explorer->showHiddenFiles());
        QVERIFY(cfg.showHiddenFiles());
        QTRY_VERIFY_WITH_TIMEOUT(explorer->modelIndexForFilePath(hiddenWs.filePath(QStringLiteral(".gitignore"))).isValid(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(explorer->modelIndexForFilePath(hiddenWs.filePath(QStringLiteral(".github"))).isValid(), 3000);

        showHiddenAct->trigger();
        QApplication::processEvents();
        QVERIFY(!explorer->showHiddenFiles());
        QVERIFY(!cfg.showHiddenFiles());
        QTRY_VERIFY_WITH_TIMEOUT(!explorer->modelIndexForFilePath(hiddenWs.filePath(QStringLiteral(".gitignore"))).isValid(), 3000);
    }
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
    QSettings qset(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const QString origWorkspace = cfg.workspacePath();
    const QVariant origQsetTheme = qset.value(QStringLiteral("appearance/theme"));
    const QVariant origDefaultScope = qset.value(QStringLiteral("debugger/default_bp_suspend_scope"));
    struct StateRestoreGuard {
        QString theme, docDir, workspace; QVariant qTheme, qScope;
        ~StateRestoreGuard() {
            gridlock::core::ConfigManager::instance().setWorkspace(workspace);
            gridlock::core::managers::ThemeManager::instance().applyTheme(theme, true);
            gridlock::core::DocsetManager::instance().setDocsetDirectory(docDir);
            gridlock::core::ShortcutManager::instance().resetAllToDefaults(true);
            QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
            if (qTheme.isValid()) s.setValue(QStringLiteral("appearance/theme"), qTheme);
            if (qScope.isValid()) s.setValue(QStringLiteral("debugger/default_bp_suspend_scope"), qScope);
            else s.remove(QStringLiteral("debugger/default_bp_suspend_scope"));
            s.remove(QStringLiteral("RemoteTarget")); s.sync();
        }
    } restoreGuard{origTheme, origDocDir, origWorkspace, origQsetTheme, origDefaultScope};

    // Seed ShortcutManager bindings once if absent, then release shared MainWindow so standalone PreferencesDialog theme switches stay fast.
    if (sm.shortcutForAction(QStringLiteral("actionArrayPlotter")).isEmpty()) {
        (void)gridlock::tests::acquireSharedMainWindow(1280, 800);
    }
    gridlock::tests::releaseSharedMainWindow();
    QTemporaryDir wsTmpDir; QVERIFY(wsTmpDir.isValid());
    cfg.setWorkspace(wsTmpDir.path());
    const QString altThemeA = (origTheme == QStringLiteral("gruvbox_dark")) ? QStringLiteral("nord_dark") : QStringLiteral("gruvbox_dark");
    const QString altThemeB = (origTheme == QStringLiteral("dracula_dark")) ? QStringLiteral("one_dark") : QStringLiteral("dracula_dark");
    const QKeySequence origPlotSeq = sm.shortcutForAction(QStringLiteral("actionArrayPlotter"));
    QTemporaryDir docTmpDir; QVERIFY(docTmpDir.isValid());
    auto findPlotItem = [](QTreeWidget* tree) -> QTreeWidgetItem* {
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* cat = tree->topLevelItem(i);
            for (int c = 0; c < cat->childCount(); ++c) {
                if (cat->child(c)->data(0, Qt::UserRole).toString() == QStringLiteral("actionArrayPlotter")) {
                    return cat->child(c);
                }
            }
        }
        return nullptr;
    };

    // 1. PreferencesDialog: preview Theme, edit Keybinding, stage Docset dir, then Cancel -> zero persistence.
    {
        gridlock::ui::PreferencesDialog prefs;
        auto* themeCombo = prefs.findChild<QComboBox*>(QStringLiteral("themeSelectorCombo"));
        auto* kbTree = prefs.findChild<QTreeWidget*>(QStringLiteral("keybindingsTree"));
        auto* clearBtn = prefs.findChild<QPushButton*>(QStringLiteral("keybindingsClearShortcutBtn"));
        auto* docDirEdit = prefs.findChild<QLineEdit*>(QStringLiteral("docsetDirectoryEdit"));
        auto* detectZealBtn = prefs.findChild<QPushButton*>(QStringLiteral("docsetDetectZealBtn"));
        QVERIFY(themeCombo && kbTree && clearBtn && docDirEdit && detectZealBtn);
        themeCombo->setCurrentIndex(themeCombo->findData(altThemeA)); QApplication::processEvents();
        QCOMPARE(tm.activeThemeId(), origTheme);
        QTreeWidgetItem* plotItem = findPlotItem(kbTree); QVERIFY(plotItem != nullptr);
        kbTree->setCurrentItem(plotItem); clearBtn->click(); QApplication::processEvents();
        QCOMPARE(sm.shortcutForAction(QStringLiteral("actionArrayPlotter")), origPlotSeq);
        docDirEdit->setText(docTmpDir.path()); detectZealBtn->click(); QApplication::processEvents();
        QCOMPARE(dm.docsetDirectory(), origDocDir);
        prefs.reject(); QApplication::processEvents();
        QCOMPARE(tm.activeThemeId(), origTheme);
        QCOMPARE(sm.shortcutForAction(QStringLiteral("actionArrayPlotter")), origPlotSeq);
        QCOMPARE(dm.docsetDirectory(), origDocDir);
        QVERIFY(!cfg.customShortcuts().contains(QStringLiteral("actionArrayPlotter")));

        // 2. PreferencesDialog: Apply commits Theme/Keybindings/Docsets and updates snapshot for subsequent Cancel.
        prefs.show();
        auto* btnBox = prefs.findChild<QDialogButtonBox*>();
        auto* applyBtn = btnBox ? btnBox->button(QDialogButtonBox::Apply) : nullptr;
        QVERIFY(applyBtn != nullptr);
        themeCombo->setCurrentIndex(themeCombo->findData(altThemeA));
        plotItem = findPlotItem(kbTree); QVERIFY(plotItem != nullptr);
        kbTree->setCurrentItem(plotItem); clearBtn->click(); docDirEdit->setText(docTmpDir.path());
        applyBtn->click(); QApplication::processEvents();
        QCOMPARE(tm.activeThemeId(), altThemeA);
        QVERIFY(sm.shortcutForAction(QStringLiteral("actionArrayPlotter")).isEmpty());
        QCOMPARE(dm.docsetDirectory(), docTmpDir.path());
        themeCombo->setCurrentIndex(themeCombo->findData(altThemeB)); QCOMPARE(tm.activeThemeId(), altThemeA);
        prefs.reject(); QCOMPARE(tm.activeThemeId(), altThemeA);
    }

    // 3. ConditionalBreakpointDialog: toggle Enabled + Make Default + Cancel emits nothing; Accept commits.
    {
        qset.remove(QStringLiteral("debugger/default_bp_suspend_scope")); qset.sync();
        gridlock::ui::ConditionalBreakpointDialog bpDlg;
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
        tm.applyTheme(origTheme, true);
        auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800); mw.show(); QApplication::processEvents();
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

        // 5. Auto-focus next stopped rank when active rank is Running/Finalizing/Exited + TOML-persisted preference toggle.
        auto& cfg = gridlock::core::ConfigManager::instance();
        const bool savedAutoFocus = cfg.autoFocusStoppedRank();
        struct AutoFocusGuard { bool prev; ~AutoFocusGuard() { gridlock::core::ConfigManager::instance().setAutoFocusStoppedRank(prev); } } afGuard{savedAutoFocus};
        QVERIFY2(cfg.autoFocusStoppedRank(), "auto_focus_stopped_rank must default to true");
        {
            gridlock::ui::PreferencesDialog prefsDlg(&mw);
            auto* afChk = prefsDlg.findChild<QCheckBox*>(QStringLiteral("autoFocusStoppedRankCheck"));
            QVERIFY2(afChk && afChk->isChecked(), "PreferencesDialog must expose #autoFocusStoppedRankCheck checked by default");
            afChk->setChecked(false);
            auto* okBtn = prefsDlg.findChild<QDialogButtonBox*>() ? prefsDlg.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok) : nullptr;
            QVERIFY(okBtn != nullptr);
            okBtn->click();
            cfg.loadConfig();
            QVERIFY2(!cfg.autoFocusStoppedRank(), "Toggling #autoFocusStoppedRankCheck off must persist to config.toml");
            cfg.setAutoFocusStoppedRank(true);
            cfg.loadConfig();
            QVERIFY(cfg.autoFocusStoppedRank());
        }
        gridlock::GdbRankCoordinator afCoord; afCoord.initializeMockSession(6); mw.setCoordinator(&afCoord);
        auto* rackView = mw.serverRackView();
        auto* varsDock = mw.findChild<gridlock::VariablesDockWidget*>();
        auto* varsTree = varsDock ? varsDock->findChild<QTreeView*>() : nullptr;
        QVERIFY(rackView && varsDock && varsTree && varsTree->model());
        mw.setFocusedRank(0); QApplication::processEvents();
        for (int r = 0; r < 6; ++r) afCoord.processGdbOutput(r, QStringLiteral("*running,thread-id=\"all\"\n"));
        afCoord.processGdbOutput(1, QStringLiteral("*stopped,reason=\"breakpoint-hit\",disp=\"keep\",bkptno=\"1\",frame={addr=\"0x000000000040065a\",func=\"main\",file=\"inspection_demo.cpp\",fullname=\"/tmp/inspection_demo.cpp\",line=\"23\"},thread-id=\"1\",stopped-threads=\"all\"\n"));
        QApplication::processEvents();
        afCoord.processGdbOutput(1, QStringLiteral("201^done,variables=[{name=\"r1_local\",type=\"int\",value=\"7\"}]\n"));
        QApplication::processEvents();
        QCOMPARE(rackView->selectedRank(), 1);
        QCOMPARE(varsDock->currentRankId(), 1);
        QVERIFY2(varsTree->model()->rowCount() >= 1 && varsTree->model()->index(0, 0).data().toString() == QStringLiteral("r1_local"), "Variables must populate Rank 1 locals after auto-focus");
        // Another rank stopping must NOT steal focus from already-stopped Rank 1.
        afCoord.processGdbOutput(3, QStringLiteral("*stopped,reason=\"breakpoint-hit\",disp=\"keep\",bkptno=\"1\",frame={addr=\"0x000000000040065a\",func=\"main\",file=\"inspection_demo.cpp\",fullname=\"/tmp/inspection_demo.cpp\",line=\"23\"},thread-id=\"1\",stopped-threads=\"all\"\n"));
        QApplication::processEvents();
        QCOMPARE(rackView->selectedRank(), 1);
        // Explicitly select stopped Rank 3, then resume Rank 3 -> auto-focus switches back to lowest stopped rank (Rank 1).
        mw.setFocusedRank(3); QApplication::processEvents(); QCOMPARE(rackView->selectedRank(), 3);
        afCoord.processGdbOutput(3, QStringLiteral("*running,thread-id=\"all\"\n")); QApplication::processEvents();
        QCOMPARE(rackView->selectedRank(), 1);
        // Disable auto-focus -> keep user's selected Rank 0 even when Rank 0 is running and Rank 2 stops.
        cfg.setAutoFocusStoppedRank(false);
        mw.setFocusedRank(0); QApplication::processEvents();
        afCoord.processGdbOutput(2, QStringLiteral("*stopped,reason=\"breakpoint-hit\",disp=\"keep\",bkptno=\"1\",frame={addr=\"0x000000000040065a\",func=\"main\",file=\"inspection_demo.cpp\",fullname=\"/tmp/inspection_demo.cpp\",line=\"23\"},thread-id=\"1\",stopped-threads=\"all\"\n"));
        QApplication::processEvents();
        QCOMPARE(rackView->selectedRank(), 0);
        QCOMPARE(varsDock->currentRankId(), 0);
        mw.setCoordinator(nullptr);
    }
}
