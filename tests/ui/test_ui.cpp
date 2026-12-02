/**
 * @file test_ui.cpp
 * @brief Primary UI integration tests for breakpoint gutter, CFG/disassembly, hexdump/register sync,
 *        cross-view handoffs, GDB console ring-buffer caps, and mid-session split signal wiring.
 */

#include "test_ui.hpp"

#include <cstring>
#include <memory>

#include <QApplication>
#include <QClipboard>
#include <QDockWidget>
#include <QFile>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QTableWidgetItem>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextEdit>
#include <QTreeView>
#include <QtTest/QtTest>

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/models/VariableTreeModel.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "../../src/ui/docks/CallStackDockWidget.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/widgets/console/GdbConsoleWidget.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"

void TestMainWindowUI::testGutterBreakpointPropagation() {
    gridlock::ui::SourceCodeView view;
    QString code;
    for (int i = 1; i <= 10; ++i) code += QString("Line %1\n").arg(i);
    view.setSourceCode(code);
    view.setCurrentFile("/test/dummy.cpp");
    view.resize(800, 600);
    QApplication::processEvents();

    // Helper subclass to access internal line bounding box.
    struct ViewSpy : public gridlock::ui::SourceCodeView {
        int getY(int line) {
            QTextBlock b = document()->findBlockByLineNumber(line - 1);
            return qRound(blockBoundingGeometry(b).translated(contentOffset()).top()) + 2;
        }
    };
    int yPos = static_cast<ViewSpy*>(&view)->getY(5);
    int signalFired = 0, signaledLine = -1;
    QObject::connect(&view, &gridlock::ui::SourceCodeView::breakpointToggled, [&](const QString&, int line, bool, const QString&) {
        signalFired++; signaledLine = line;
    });

    // Simulate mouse press in line number area.
    QMouseEvent event(QEvent::MouseButtonPress, QPointF(15, yPos), QPointF(15, yPos), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    view.lineNumberAreaMousePressEvent(&event);

    // Verify breakpointToggled emitted for line 5.
    QCOMPARE(signalFired, 1);
    QCOMPARE(signaledLine, 5);
}

void TestMainWindowUI::testCutterDisassemblyCfgAndBranchFlow() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900);

    gridlock::ui::DisassemblyView* disassemblyView = mainWindow.disassemblyView();
    QVERIFY(disassemblyView != nullptr);

    const QString asmListing =
        "0x401120: cmp eax, 0x0\n"
        "0x401123: je 0x401130\n"
        "0x401125: mov eax, 0x1\n"
        "0x40112a: jmp 0x401135\n"
        "0x401130: xor eax, eax\n"
        "0x401135: ret";

    disassemblyView->updateDisassembly(asmListing);

    // 1. Verify branch edges and basic block partitioning
    QVERIFY(disassemblyView->branchArcCount() >= 2);
    QVERIFY(disassemblyView->basicBlockCount() >= 3);

    // 2. Verify Linear vs CFG Graph view mode toggling
    QVERIFY(!disassemblyView->isGraphMode());
    disassemblyView->toggleViewMode();
    QVERIFY(disassemblyView->isGraphMode());
    disassemblyView->toggleViewMode();
    QVERIFY(!disassemblyView->isGraphMode());
    disassemblyView->setGraphMode(true);
    QVERIFY(disassemblyView->isGraphMode());
    disassemblyView->setGraphMode(false);
    QVERIFY(!disassemblyView->isGraphMode());

    // 3. Verify seeking to address updates currentAddress in both DisassemblyView and MainWindow
    QVERIFY(disassemblyView->seekToAddress(0x401130ULL));
    QCOMPARE(disassemblyView->currentAddress(), 0x401130ULL);

    QVERIFY(mainWindow.seekToAddressOrExpression("0x401120"));
    QCOMPARE(disassemblyView->currentAddress(), 0x401120ULL);
    QVERIFY(mainWindow.seekToAddressOrExpression("0x401130"));
    QCOMPARE(disassemblyView->currentAddress(), 0x401130ULL);
}

void TestMainWindowUI::testCutterHexdumpDiffAndRegisterSeekSync() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900);

    gridlock::ui::RegisterView* registerView = mainWindow.registerView();
    gridlock::ui::MemView* memView = mainWindow.memView();
    gridlock::ui::DisassemblyView* disassemblyView = mainWindow.disassemblyView();
    QVERIFY(registerView != nullptr && memView != nullptr && disassemblyView != nullptr);

    // Initial register state.
    QMap<QString, QString> initialRegs = {{"rip", "0x00401120"}, {"rax", "0x0"}, {"rsp", "0x7fffffffe480"}};
    registerView->updateRegisters(initialRegs);
    QCOMPARE(registerView->changedRegisterCount(), 0);
    QVERIFY(!registerView->isRegisterModified("rip"));

    // Stepped register state with rip and rax changed.
    QMap<QString, QString> steppedRegs = {{"rip", "0x0040113d"}, {"rax", "0x1"}, {"rsp", "0x7fffffffe480"}};
    registerView->updateRegisters(steppedRegs);
    QCOMPARE(registerView->changedRegisterCount(), 2);
    QVERIFY(registerView->isRegisterModified("rip") && registerView->isRegisterModified("rax") && !registerView->isRegisterModified("rsp"));

    // Initial memory buffer.
    QByteArray bufA(16, '\x00');
    bufA[0] = '\x55'; bufA[1] = '\x48'; bufA[2] = '\x89'; bufA[3] = '\xe5';
    memView->setMemoryData("0x00401120", bufA);
    QCOMPARE(memView->changedByteCount(), 0);

    // Modified memory buffer with 3 changed bytes.
    QByteArray bufB = bufA;
    bufB[4] = '\x90'; bufB[8] = '\x01'; bufB[15] = '\xff';
    memView->setMemoryData("0x00401120", bufB);
    QCOMPARE(memView->changedByteCount(), 3);
    QVERIFY(memView->seekToAddress(0x0040113dULL));
    QCOMPARE(memView->currentBaseAddress(), 0x0040113dULL);

    // Seek to address.
    QVERIFY(mainWindow.seekToAddressOrExpression("0x00401120"));
    QCOMPARE(disassemblyView->currentAddress(), 0x00401120ULL);
    QCOMPARE(memView->currentBaseAddress(), 0x00401120ULL);

    // Double-click or activate register in RegisterView to seek.
    QVERIFY(registerView->activateRegister("rip"));
    auto* seekBar = mainWindow.findChild<QLineEdit*>("cutterSeekBar");
    auto* statusTelemetry = mainWindow.findChild<QLabel*>("cutterStatusTelemetry");
    QVERIFY(seekBar != nullptr && statusTelemetry != nullptr);
    QVERIFY(seekBar->text().contains("40113d", Qt::CaseInsensitive));
    QVERIFY(statusTelemetry->text().contains("40113d", Qt::CaseInsensitive));
    QCOMPARE(disassemblyView->currentAddress(), 0x0040113dULL);
    QCOMPARE(memView->currentBaseAddress(), 0x0040113dULL);
}

void TestMainWindowUI::testCrossViewHandoffsWatchLifecycleAndMemCursor() {
    auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800);
    mw.setWorkspacePerspective(QStringLiteral("Binary"));
    mw.show();
    QApplication::processEvents();

    // 1. DisassemblyView: single context-menu popup on Linear, plus CFG and Decompiler context menus.
    auto* dv = mw.disassemblyView();
    QVERIFY(dv != nullptr);
    dv->loadSampleDisassembly();
    dv->setProperty("gl_suppress_modal_exec", true);
    auto* linEdit = dv->findChild<QPlainTextEdit*>(QStringLiteral("cutterLinearDisasm"));
    auto* cfgView = dv->findChild<QGraphicsView*>(QStringLiteral("cutterCfgGraphView"));
    auto* decompPage = dv->findChild<QWidget*>(QStringLiteral("decompilerPageContainer"));
    auto* decompEdit = decompPage ? decompPage->findChild<QPlainTextEdit*>() : nullptr;
    QVERIFY(linEdit && cfgView && decompEdit);

    dv->setGraphMode(false);
    QApplication::processEvents();
    const int beforeCnt = dv->contextMenuPopupCount();
    emit linEdit->customContextMenuRequested(QPoint(20, 8));
    QCOMPARE(dv->contextMenuPopupCount(), beforeCnt + 1);
    QVERIFY(dv->lastContextMenuAddress() != 0ULL);

    dv->setSplitGraphDecompilerMode(true);
    QApplication::processEvents();
    QString calcPayload;
    connect(dv, &gridlock::ui::DisassemblyView::sendToCalculatorRequested, [&](const QString& s) { calcPayload = s; });
    dv->setProperty("gl_auto_trigger_context_action", QStringLiteral("Calculator"));
    emit cfgView->customContextMenuRequested(QPoint(20, 20));
    QCOMPARE(dv->contextMenuPopupCount(), beforeCnt + 2);
    QVERIFY(calcPayload.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive));
    calcPayload.clear();
    emit decompEdit->customContextMenuRequested(QPoint(20, 20));
    QCOMPARE(dv->contextMenuPopupCount(), beforeCnt + 3);
    QVERIFY(calcPayload.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive));

    // 2. DifferentialGrid (Watch): coordinator registration via addPromotedWatch, contrast/tooltips, and Del removal.
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(2);
    coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401120\",func=\"main\",fullname=\"/tmp/a.cpp\",line=\"3\",args=[]}\n"));
    QStringList gdbCmds;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, [&](int, const QString& c) { gdbCmds.append(c.trimmed()); });
    mw.setCoordinator(&coord);
    auto* varsWidget = mw.variablesDockWidget();
    auto* diffGrid = mw.differentialGrid();
    QVERIFY(varsWidget && diffGrid);
    QVERIFY(varsWidget->promoteVariableToWatch(QStringLiteral("residual_norm")));
    QApplication::processEvents();
    QCOMPARE(static_cast<int>(diffGrid->getWatchExpressions().size()), 1);
    QCOMPARE(static_cast<int>(coord.registeredWatchVariables().size()), 1);
    QVERIFY(gdbCmds.join(QLatin1Char('\n')).contains(QStringLiteral("-var-create - * \"residual_norm\"")));

    diffGrid->updateVariableDisplay(0, QStringLiteral("residual_norm"), QStringLiteral("1.0"));
    diffGrid->updateVariableDisplay(1, QStringLiteral("residual_norm"), QStringLiteral("1.0"));
    diffGrid->updateVariableDisplay(2, QStringLiteral("residual_norm"), QStringLiteral("4.5"));
    QTableWidgetItem* divCell = diffGrid->item(3, 1);
    QVERIFY(divCell != nullptr);
    QVERIFY(divCell->foreground().color().lightness() < 90);
    QVERIFY(divCell->toolTip().contains(QStringLiteral("residual_norm")) && divCell->toolTip().contains(QStringLiteral("+3.5")) && divCell->toolTip().contains(QStringLiteral("DIVERGENT")));

    diffGrid->setCurrentCell(1, 1);
    QTest::keyClick(diffGrid, Qt::Key_Delete);
    QApplication::processEvents();
    QVERIFY(diffGrid->getWatchExpressions().empty() && coord.registeredWatchVariables().empty());

    // 3. MemView: non-zero cursor byte offset extraction for 64-bit word handoff.
    auto* mem = mw.memView();
    QVERIFY(mem != nullptr);
    QByteArray raw(32, '\0');
    const uint64_t w0 = 0x1111111111111111ULL, w8 = 0x0102030405060708ULL, w16 = 0xCAFEBABEDEADBEEFULL;
    std::memcpy(raw.data() + 0, &w0, 8); std::memcpy(raw.data() + 8, &w8, 8); std::memcpy(raw.data() + 16, &w16, 8);
    mem->setMemoryData(QStringLiteral("0x00402000"), raw);
    auto* dumpEdit = mem->findChild<QTextEdit*>(QStringLiteral("cutterHexDumpEdit"));
    QVERIFY(dumpEdit != nullptr);
    const QString plain = dumpEdit->toPlainText();
    const int row1Idx = plain.indexOf(QStringLiteral("0x0000000000402010"));
    QVERIFY(row1Idx > 0);
    QTextCursor cur16(dumpEdit->document()); cur16.setPosition(row1Idx + 20);
    QCOMPARE(mem->byteOffsetAtCursor(cur16), 16);
    int bits = 0;
    QCOMPARE(mem->wordHexAtByteOffset(16, &bits), QStringLiteral("0xCAFEBABEDEADBEEF")); QCOMPARE(bits, 64);
    const int row0Idx = plain.indexOf(QStringLiteral("0x0000000000402000"));
    QVERIFY(row0Idx >= 0);
    QTextCursor cur8(dumpEdit->document()); cur8.setPosition(row0Idx + 19 + 25);
    QCOMPARE(mem->byteOffsetAtCursor(cur8), 8);
    QCOMPARE(mem->wordHexAtByteOffset(8, &bits), QStringLiteral("0x102030405060708"));

    // 4. VariableTreeModel Qt::ToolTipRole, VariablesDockWidget Ctrl+C copy, and floating signal routing.
    auto* varModel = mw.findChild<gridlock::VariableTreeModel*>();
    auto* varTree = varsWidget->findChild<QTreeView*>();
    QVERIFY(varModel && varTree);
    varModel->onLocalsUpdated(0, 0, QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("mesh_ptr")}, {QStringLiteral("value"), QStringLiteral("0x7fff00001000")}, {QStringLiteral("type"), QStringLiteral("MeshDomain *")}}});
    varModel->loadLocals(0);
    varModel->onLocalsUpdated(0, 0, QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("mesh_ptr")}, {QStringLiteral("value"), QStringLiteral("0x7fff00002000")}, {QStringLiteral("type"), QStringLiteral("MeshDomain *")}}});
    const QString varTip = varModel->data(varModel->index(0, 1), Qt::ToolTipRole).toString();
    QVERIFY(varTip.contains(QStringLiteral("mesh_ptr")) && varTip.contains(QStringLiteral("MeshDomain *")) && varTip.contains(QStringLiteral("0x7fff00002000")) && varTip.contains(QStringLiteral("Previous: 0x7fff00001000")));
    varTree->setCurrentIndex(varTree->model()->index(0, 0));
    QVERIFY(varsWidget->copySelectedVariableValue());
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("0x7fff00002000"));
    auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    QVERIFY(varsDock != nullptr);
    mw.toggleDockFloating(varsDock); QVERIFY(mw.isDockFloating(varsDock));
    emit varsWidget->plotArrayRequested(QStringLiteral("u_field"), QStringLiteral("double[64]"));
    QApplication::processEvents();
    auto* plotDlg = mw.findChild<gridlock::ui::ArrayPlotDialog*>();
    QVERIFY(plotDlg && plotDlg->isVisible());
    plotDlg->close(); mw.redockAllFloatingPanels(); mw.setCoordinator(nullptr);
}

void TestMainWindowUI::testGdbConsoleRingBufferCapAndDebouncedFilter() {
    gridlock::ui::GdbConsoleWidget console;
    console.resetRanks(2);
    auto* edit = console.findChild<QPlainTextEdit*>(QStringLiteral("gdbConsoleViewport"));
    auto* filterEdit = console.findChild<QLineEdit*>(QStringLiteral("gdbConsoleFilterEdit"));
    QVERIFY(edit && filterEdit);
    // Ingest an oversized 64 KiB MI payload plus 25,000 MI console lines.
    const QString hugePayload = QStringLiteral("~\"") + QString(65536, QLatin1Char('A')) + QStringLiteral("\"");
    console.appendGdbOutput(0, hugePayload);
    QVERIFY(console.retainedLogBytes() <= gridlock::ui::GdbConsoleWidget::kMaxLogBytes);
    QVERIFY(console.retainedLogBytes() < 20000);
    for (int i = 0; i < 25000; ++i) {
        console.appendGdbOutput(i % 2, QStringLiteral("~\"trace_line_%1\\n\"").arg(i));
    }
    QVERIFY(console.retainedLogCount() <= gridlock::ui::GdbConsoleWidget::kMaxLogEntries);
    QCOMPARE(console.retainedLogCount(), gridlock::ui::GdbConsoleWidget::kMaxLogEntries);
    QVERIFY(console.retainedLogBytes() <= gridlock::ui::GdbConsoleWidget::kMaxLogBytes);
    // Oversized line injected at the tail is truncated cleanly to <= 8 KiB + suffix.
    console.appendGdbOutput(0, hugePayload);
    filterEdit->setText(QStringLiteral("[truncated]"));
    QTRY_VERIFY_WITH_TIMEOUT(edit->toPlainText().contains(QStringLiteral("... [truncated]")), 600);
    // Broad filter matching 20,000 entries renders at most 5,000 newest matching lines.
    filterEdit->setText(QStringLiteral("trace_line_"));
    QTRY_VERIFY_WITH_TIMEOUT(edit->document()->blockCount() > 0 &&
                             edit->toPlainText().contains(QStringLiteral("trace_line_24999")), 600);
    QVERIFY(edit->document()->blockCount() <= gridlock::ui::GdbConsoleWidget::kMaxRenderedFilterLines);
    QCOMPARE(edit->document()->blockCount(), gridlock::ui::GdbConsoleWidget::kMaxRenderedFilterLines);
}

void TestMainWindowUI::testMidSessionTabSplitSignalBindingAndCallStackMenu() {
    QTemporaryDir tmp; QVERIFY(tmp.isValid());
    const QString f1 = tmp.filePath(QStringLiteral("main.cpp")), f2 = tmp.filePath(QStringLiteral("helper.cpp"));
    for (const QString& p : {f1, f2}) {
        QFile f(p); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("int main() {\n  return 0;\n}\n"); f.close();
    }
    auto& mw = gridlock::tests::acquireSharedMainWindow();
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(2, true); mw.setCoordinator(&coord);
    auto* tabMgr = mw.editorTabManager(); QVERIFY(tabMgr != nullptr);
    tabMgr->openFile(f1);
    gridlock::ui::SourceCodeView* v2 = tabMgr->openFile(f2);
    QVERIFY(v2 && v2->property("gl_exec_wired").toBool());
    emit v2->breakpointOptionsChanged(f2, 2, 7, QStringLiteral("mid_tab_log"));
    QCOMPARE(coord.breakpointExtraOptions(f2, 2).ignoreCount, 7);
    QCOMPARE(coord.breakpointExtraOptions(f2, 2).logMessage, QStringLiteral("mid_tab_log"));
    tabMgr->splitEditor(Qt::Horizontal);
    gridlock::ui::SourceCodeView* splitView = tabMgr->secondaryEditorView();
    QVERIFY(splitView && splitView->property("gl_exec_wired").toBool());
    emit splitView->breakpointOptionsChanged(f2, 3, 4, QStringLiteral("split_log"));
    QCOMPARE(coord.breakpointExtraOptions(f2, 3).ignoreCount, 4);
    QCOMPARE(coord.breakpointExtraOptions(f2, 3).logMessage, QStringLiteral("split_log"));
    emit splitView->temporaryBreakpointInserted(f2, 1, QString(), -1);
    QVERIFY(coord.breakpointExtraOptions(f2, 1).temporary);
    mw.setCoordinator(nullptr);
    auto* csDock = mw.findChild<gridlock::ui::CallStackDockWidget*>(); QVERIFY(csDock != nullptr);
    csDock->setStackFrames({{0, 0, 0x401000ULL, QStringLiteral("solver_step"), QStringLiteral("main.cpp"), 2}});
    std::unique_ptr<QMenu> menu(csDock->createContextMenuForRow(0));
    QVERIFY(menu && menu->findChild<QAction*>(QStringLiteral("callStackCopyFrameAction")) && menu->findChild<QAction*>(QStringLiteral("callStackForceEarlyReturnAction")));
    int forcedLevel = -1;
    QObject::connect(csDock, &gridlock::ui::CallStackDockWidget::forceEarlyReturnRequested, [&forcedLevel](int lvl) { forcedLevel = lvl; });
    menu->findChild<QAction*>(QStringLiteral("callStackForceEarlyReturnAction"))->trigger();
    QCOMPARE(forcedLevel, 0);
}
