/**
 * @file test_ui.cpp
 * @brief Primary UI integration test suite for GridLock Qt6 desktop environment.
 *
 * Implements test slots validating main window layout, source editor syntax
 * highlighting and gutter markers, differential memory grid views, GDB console
 * filtering, font loading, file icon providers, and memory zone seeking.
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGraphicsView>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMargins>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QString>
#include <QTabWidget>
#include <QTableWidgetItem>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextLayout>
#include <QToolBar>
#include <QTreeView>
#include <QtTest/QtTest>
#include <cmath>
#include <cstring>
#include <utime.h>
#include "../../src/RankState.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/core/models/VariableTreeModel.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/widgets/console/GdbConsoleWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "../../src/ui/dialogs/debugger/CheckpointDialog.hpp"
#include "../../src/ui/dialogs/graph/PointerGraphDialog.hpp"
#include "../../src/ui/docks/CallStackDockWidget.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/dialogs/tutorial/TutorialDialog.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/MemoryProfilerWidget.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"
#include "../../src/ui/widgets/ExpressionEvaluatorWidget.hpp"
#include "../../src/ui/widgets/explorer/FileIconProvider.hpp"
#include "../../src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiNetworkLogWidget.hpp"
#include "../../src/ui/widgets/ReferenceManualWidget.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"

/**
 * @brief Tests loading C++ source code files into MainWindow's SourceCodeView.
 */
void TestMainWindowUI::testSourceFileLoading() {
    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());
    tempFile.write("#include <iostream>\nint main(){}");
    tempFile.close();

    // Instantiate main window and load temporary file.
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow();
    mainWindow.loadSourceFile(tempFile.fileName());

    // Verify source code view exists and displays loaded file content.
    QVERIFY(mainWindow.getSourceCodeView() != nullptr);
    QCOMPARE(mainWindow.getSourceCodeView()->toPlainText().isEmpty(), false);
    QVERIFY(mainWindow.getSourceCodeView()->toPlainText().contains("int main"));
}

/**
 * @brief Tests SourceCodeView left gutter margin dimensions for line numbering.
 */
void TestMainWindowUI::testSourceCodeViewportMargins() {
    gridlock::ui::SourceCodeView view;
    // Query left gutter margin.
    QMargins margins = view.getViewportMargins();
    // Left margin must accommodate line numbers and breakpoint icons.
    QVERIFY(margins.left() > 0);
}

/**
 * @brief Tests updating rank state telemetry in ServerRackView.
 */
void TestMainWindowUI::testServerRackStateUpdate() {
    gridlock::ui::ServerRackView view;
    gridlock::RankState state;
    state.currentState = "stopped";
    // Update rank state for rank 0.
    view.updateRankState(0, state);
    QVERIFY(true);
}

/**
 * @brief Tests assembly syntax highlighting token classification and color formatting.
 */
void TestMainWindowUI::testAsmSyntaxHighlighter() {
    QTextDocument doc;
    doc.setPlainText("0x00555: movl $0x2, %eax");
    gridlock::ui::AsmSyntaxHighlighter highlighter(&doc);
    highlighter.rehighlight();

    // Inspect layout format ranges on first block.
    QTextBlock block = doc.findBlockByLineNumber(0);
    QVector<QTextLayout::FormatRange> formats = block.layout()->formats();
    QString opcodeColor = gridlock::core::ConfigManager::instance().assemblyOpcode();
    QString registerColor = gridlock::core::ConfigManager::instance().assemblyRegister();
    QString addressColor = gridlock::core::ConfigManager::instance().assemblyAddress();
    bool foundOpcode = false, foundRegister = false, foundAddress = false;

    // Verify opcode, register, and memory address colors match theme definitions.
    for (const auto& fmt : formats) {
        QString fmtColor = fmt.format.foreground().color().name(QColor::HexRgb);
        if (fmtColor == QColor(opcodeColor).name(QColor::HexRgb)) foundOpcode = true;
        if (fmtColor == QColor(registerColor).name(QColor::HexRgb)) foundRegister = true;
        if (fmtColor == QColor(addressColor).name(QColor::HexRgb)) foundAddress = true;
    }
    QVERIFY(foundOpcode && foundRegister && foundAddress);
}

/**
 * @brief Tests line highlighting bounds checking in SourceCodeView.
 */
void TestMainWindowUI::testSourceCodeHighlightBounds() {
    gridlock::ui::SourceCodeView view;
    QString code;
    for (int i = 1; i <= 100; ++i) code += QString("int line_%1 = 0;\n").arg(i);
    view.setSourceCode(code);

    // Highlight valid line 83.
    view.highlightCurrentLine(83);
    QTextBlock block = view.textCursor().block();
    QCOMPARE(block.blockNumber(), 82);

    // Out-of-bounds line numbers must not crash.
    view.highlightCurrentLine(200);
    view.highlightCurrentLine(0);
    view.highlightCurrentLine(-1);
    QVERIFY(true);
}

/**
 * @brief Tests dynamic table expansion and divergent rank cell highlighting in DifferentialGrid.
 */
void TestMainWindowUI::testDifferentialGridExpansion() {
    gridlock::ui::DifferentialGrid grid;
    // Populate variables across ranks.
    for (int rankId = 0; rankId < 6; ++rankId) {
        for (int v = 0; v < 15; ++v) {
            QString varName = QString("var_%1").arg(v);
            QString value = (rankId == 5 && v == 0) ? "divergent_value" : "100";
            grid.updateVariableDisplay(rankId, varName, value);
        }
    }
    // Verify grid dimension growth.
    QCOMPARE(grid.rowCount(), 7);
    QCOMPARE(grid.columnCount(), 16);

    // Locate column corresponding to var_0.
    int colVar0 = -1;
    for (int c = 1; c < grid.columnCount(); ++c) {
        if (grid.horizontalHeaderItem(c)->text() == "var_0") { colVar0 = c; break; }
    }
    QVERIFY(colVar0 != -1);

    // Verify standard item background.
    QTableWidgetItem* itemNormal = grid.item(1, colVar0);
    QVERIFY(itemNormal != nullptr);
    QCOMPARE(itemNormal->text(), QString("100"));
    QCOMPARE(itemNormal->background(), QBrush());

    // Verify divergent rank item is highlighted with soft reddish tint.
    QTableWidgetItem* itemDivergent = grid.item(6, colVar0);
    QVERIFY(itemDivergent != nullptr);
    QCOMPARE(itemDivergent->text(), QString("divergent_value"));
    QCOMPARE(itemDivergent->background().color(), QColor(255, 200, 200));
}

/**
 * @brief Tests watchVariableAdded signal emission from user interactions on DifferentialGrid.
 */
void TestMainWindowUI::testDifferentialGridEmits() {
    gridlock::ui::DifferentialGrid grid;
    int emitCount = 0;
    QObject::connect(&grid, &gridlock::ui::DifferentialGrid::watchVariableAdded, [&emitCount](const QString&) { emitCount++; });

    QHash<QString, QString> vars;
    vars["offset"] = "123";
    grid.setVariableData(0, vars);
    QCOMPARE(emitCount, 0);

    // Editing variable cell should emit watchVariableAdded signal.
    grid.item(0, 0)->setText("mtype");
    QCOMPARE(emitCount, 1);
}

/**
 * @brief Tests filtering GDB/MI output logs by MPI rank and search keywords.
 */
void TestMainWindowUI::testGdbConsoleFiltering() {
    gridlock::ui::GdbConsoleWidget console;
    console.resetRanks(4);

    // Append sample GDB/MI output across ranks 0 and 1.
    console.appendGdbOutput(0, "~\"Breakpoint hit at main\\n\"");
    console.appendGdbOutput(1, "~\"Segfault encountered\\n\"");
    console.appendGdbOutput(0, "~\"Variable x = 5\\n\"");

    QPlainTextEdit* consoleEdit = console.findChild<QPlainTextEdit*>();
    QComboBox* rankCombo = console.findChild<QComboBox*>();
    QLineEdit* filterEdit = console.findChild<QLineEdit*>();
    QVERIFY(consoleEdit && rankCombo && filterEdit);

    // Filter to rank 1.
    rankCombo->setCurrentIndex(2);
    QCOMPARE(consoleEdit->toPlainText(), QString("Segfault encountered"));

    // Filter back to all ranks with debounced text filter.
    rankCombo->setCurrentIndex(0);
    filterEdit->setText("Variable");
    QTRY_COMPARE_WITH_TIMEOUT(consoleEdit->toPlainText(), QString("Variable x = 5"), 500);
}

/**
 * @brief Tests clicking editor gutter margin to toggle line breakpoints.
 */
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

/**
 * @brief Tests icon lookup for directory, C++ source, and Meson build files.
 */
void TestMainWindowUI::testFileIconProvider() {
    gridlock::ui::FileIconProvider provider;
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    // Directory icon.
    QVERIFY(!provider.icon(QFileInfo(tempDir.path())).isNull());

    // C++ source icon.
    QTemporaryFile tempCpp(tempDir.path() + "/test.cpp");
    QVERIFY(tempCpp.open()); tempCpp.close();
    QVERIFY(!provider.icon(QFileInfo(tempCpp.fileName())).isNull());

    // Meson build icon.
    QTemporaryFile tempMeson(tempDir.path() + "/meson.build");
    QVERIFY(tempMeson.open()); tempMeson.close();
    QVERIFY(!provider.icon(QFileInfo(tempMeson.fileName())).isNull());
}

/**
 * @brief Tests cutter dock styling density, dock features, and workspace snapshot export.
 */
void TestMainWindowUI::testCutterDockDensityAndSnapshot() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900);

    // 1. Verify dock nesting is enabled
    QVERIFY(mainWindow.isDockNestingEnabled());

    // 2. Verify all primary QDockWidget children have movable/floatable/closable features and zero inner contentsMargins
    const QList<QDockWidget*> docks = mainWindow.findChildren<QDockWidget*>();
    QVERIFY(!docks.isEmpty());
    const auto requiredFeatures = QDockWidget::DockWidgetMovable |
                                  QDockWidget::DockWidgetFloatable |
                                  QDockWidget::DockWidgetClosable;
    for (QDockWidget* dock : docks) {
        QVERIFY((dock->features() & requiredFeatures) == requiredFeatures);
        if (QWidget* inner = dock->widget()) {
            QCOMPARE(inner->contentsMargins(), QMargins(0, 0, 0, 0));
        }
    }

    // 3. Verify captureWorkspaceSnapshot returns true, writes non-empty PNG, and matches MainWindow size
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString snapshotPath = tempDir.path() + "/workspace_snapshot.png";

    QVERIFY(mainWindow.captureWorkspaceSnapshot(snapshotPath));
    QFileInfo snapshotInfo(snapshotPath);
    QVERIFY(snapshotInfo.exists());
    QVERIFY(snapshotInfo.size() > 0);

    QImage capturedImage(snapshotPath);
    QVERIFY(!capturedImage.isNull());
    QCOMPARE(capturedImage.size() / capturedImage.devicePixelRatio(), mainWindow.size());
}

/**
 * @brief Tests injecting interactive tutorial breakpoints into ConfigManager.
 */
void TestMainWindowUI::testTutorialBreakpointInjection() {
    const auto originalBps = gridlock::core::ConfigManager::instance().breakpoints();

    QString relativePath = "tutorial/inspection_demo.cpp";
    QSet<int> expectedLines = gridlock::ui::TutorialDialog::getBreakpointsForFile(relativePath);
    QCOMPARE(expectedLines.size(), 1);
    QVERIFY(expectedLines.contains(76));

    QString absPath = QFileInfo(relativePath).absoluteFilePath();

    // Clear breakpoints and inject tutorial breakpoint.
    QMap<QString, QSet<int>> emptyBps;
    gridlock::core::ConfigManager::instance().saveBreakpoints(emptyBps);

    gridlock::ui::TutorialDialog::injectBreakpoints(relativePath, absPath);

    // Verify injected breakpoint persisted.
    QMap<QString, QSet<int>> savedBps = gridlock::core::ConfigManager::instance().breakpoints();
    QVERIFY(savedBps.contains(absPath));
    QCOMPARE(savedBps[absPath], expectedLines);

    // Restore original breakpoints.
    gridlock::core::ConfigManager::instance().saveBreakpoints(originalBps);
}

/**
 * @brief Tests cutter zone grouping and address seek bar synchronization.
 */
void TestMainWindowUI::testCutterZoneGroupingAndSeekBar() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900);

    // 1. Verify Registers and Watch Expressions docks are in RightDockWidgetArea
    QDockWidget* registersDock = nullptr;
    QDockWidget* watchDock = nullptr;
    int bottomDockCount = 0;

    const QList<QDockWidget*> docks = mainWindow.findChildren<QDockWidget*>();
    for (QDockWidget* dock : docks) {
        if (dock->windowTitle().contains("Registers", Qt::CaseInsensitive) ||
            dock->objectName().contains("Register", Qt::CaseInsensitive)) {
            registersDock = dock;
        }
        if (dock->windowTitle().contains("Watch Expressions", Qt::CaseInsensitive) ||
            dock->objectName().contains("Watch", Qt::CaseInsensitive)) {
            watchDock = dock;
        }
        if (mainWindow.dockWidgetArea(dock) == Qt::BottomDockWidgetArea) {
            bottomDockCount++;
        }
    }

    QVERIFY(registersDock != nullptr);
    QVERIFY(watchDock != nullptr);
    QCOMPARE(mainWindow.dockWidgetArea(registersDock), Qt::RightDockWidgetArea);
    QCOMPARE(mainWindow.dockWidgetArea(watchDock), Qt::RightDockWidgetArea);
    QVERIFY(bottomDockCount <= 7);

    for (QTabWidget* tabWidget : mainWindow.findChildren<QTabWidget*>()) {
        if (tabWidget->objectName() == "BottomConsoleTabs") {
            QVERIFY(tabWidget->count() <= 8);
        }
    }

    // 2. Verify Cutter-style seek bar and status telemetry label exist
    auto* seekBar = mainWindow.findChild<QLineEdit*>("cutterSeekBar");
    auto* statusTelemetry = mainWindow.findChild<QLabel*>("cutterStatusTelemetry");
    QVERIFY(seekBar != nullptr);
    QVERIFY(statusTelemetry != nullptr);

    // 3. Verify seekToAddressOrExpression updates telemetry and syncs with Memory View safely
    QVERIFY(!mainWindow.seekToAddressOrExpression("   "));
    QVERIFY(mainWindow.seekToAddressOrExpression("0x401000"));
    QCOMPARE(seekBar->text(), QString("0x401000"));
    QVERIFY(statusTelemetry->text().contains("0x401000"));

    if (mainWindow.memView()) {
        if (auto* memAddrEdit = mainWindow.memView()->findChild<QLineEdit*>()) {
            QCOMPARE(memAddrEdit->text(), QString("0x401000"));
        }
    }
}

/**
 * @brief Tests linear and CFG graph disassembly views, branch arcs, and basic block counts.
 */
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

    // Capture Linear and CFG Graph mode snapshots for visual verification
    QTemporaryDir cfgSnapDir;
    QVERIFY(cfgSnapDir.isValid());
    disassemblyView->loadSampleDisassembly();
    disassemblyView->seekToAddress(0x401120ULL);
    disassemblyView->setGraphMode(false);
    mainWindow.show();
    QVERIFY(mainWindow.captureWorkspaceSnapshot(cfgSnapDir.filePath(QStringLiteral("gridlock_cutter_v3_linear.png"))));
    disassemblyView->setGraphMode(true);
    QVERIFY(mainWindow.captureWorkspaceSnapshot(cfgSnapDir.filePath(QStringLiteral("gridlock_cutter_v3_cfg.png"))));
    disassemblyView->setGraphMode(false);
}

/**
 * @brief Tests register stepping diffs, hexdump byte diffs, and register seek synchronization.
 */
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

/**
 * @brief Tests symbol sidebar selection and address space navigation ribbon.
 */
void TestMainWindowUI::testSymbolSidebarAndNavRibbon() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900);
    mainWindow.loadPreviewFixture();
    QWidget* navBar = mainWindow.findChild<QWidget*>("addressNavBar");
    QVERIFY(navBar != nullptr);

    auto* projectExplorer = mainWindow.findChild<gridlock::ui::ProjectExplorerWidget*>();
    QVERIFY(projectExplorer != nullptr);
    projectExplorer->setSymbolsMode(true);
    QVERIFY(projectExplorer->isSymbolsMode() && projectExplorer->symbolCount() >= 4);

    // Activate sym.main.
    QVERIFY(projectExplorer->activateSymbol("sym.main"));
    QCOMPARE(mainWindow.disassemblyView()->currentAddress(), 0x00401120ULL);
    QCOMPARE(mainWindow.memView()->currentBaseAddress(), 0x00401120ULL);

    // Activate PLT stub.
    QVERIFY(projectExplorer->activateSymbol("MPI_Finalize@plt"));
    QCOMPARE(mainWindow.disassemblyView()->currentAddress(), 0x00401060ULL);
    QCOMPARE(mainWindow.memView()->currentBaseAddress(), 0x00401060ULL);

    // Server rack rank nodes check.
    auto* serverRackView = mainWindow.findChild<gridlock::ui::ServerRackView*>();
    QVERIFY(serverRackView != nullptr && serverRackView->rankNodeCount() >= 4);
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

void TestMainWindowUI::testLightThemeContrastAndConsoleReloadStyle() {
    auto relLum = [](const QColor& c) -> double {
        auto lin = [](double u) { return (u <= 0.03928) ? (u / 12.92) : std::pow((u + 0.055) / 1.055, 2.4); };
        return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
    };
    auto contrast = [&](const QColor& a, const QColor& b) -> double {
        const double l1 = relLum(a), l2 = relLum(b);
        return (std::max(l1, l2) + 0.05) / (std::min(l1, l2) + 0.05);
    };
    gridlock::tests::releaseSharedMainWindow();
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    gridlock::ui::MpiNetworkLogWidget netLog(QStringLiteral("MPI Log"));
    gridlock::ui::MpiDiagnosticsWidget mpiDiag;
    gridlock::ui::GdbConsoleWidget gdbConsole;
    gridlock::ui::ExpressionEvaluatorWidget exprEval;
    gridlock::ui::ReferenceManualWidget refMan;
    gridlock::ui::MemoryProfilerWidget memProf;
    // Verify Q_INVOKABLE reloadStyle() is exposed on all six widgets.
    for (QObject* obj : {static_cast<QObject*>(&netLog), static_cast<QObject*>(&mpiDiag), static_cast<QObject*>(&gdbConsole),
                         static_cast<QObject*>(&exprEval), static_cast<QObject*>(&refMan), static_cast<QObject*>(&memProf)}) {
        QVERIFY2(obj->metaObject()->indexOfMethod("reloadStyle()") >= 0, obj->metaObject()->className());
    }
    netLog.insertStructuredRow(QStringLiteral("00:00.001"), QStringLiteral("Rank 0"), QStringLiteral("Rank 1"),
                               QStringLiteral("MPI_Send"), QStringLiteral("Tag=0"), QStringLiteral("64 B"), false);
    netLog.insertStructuredRow(QStringLiteral("00:00.002"), QStringLiteral("Rank 1"), QStringLiteral("ALL"),
                               QStringLiteral("DEADLOCK"), QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("-"), true);
    for (const QString& themeId : {QStringLiteral("daylight_light"), QStringLiteral("catppuccin_latte")}) {
        tm.applyTheme(themeId, false);
        for (QObject* obj : {static_cast<QObject*>(&netLog), static_cast<QObject*>(&mpiDiag), static_cast<QObject*>(&gdbConsole),
                             static_cast<QObject*>(&exprEval), static_cast<QObject*>(&refMan), static_cast<QObject*>(&memProf)}) {
            QVERIFY(QMetaObject::invokeMethod(obj, "reloadStyle", Qt::DirectConnection));
        }
        const auto pal = tm.paletteForTheme(themeId);
        const QColor bg(pal.canvasHex);
        auto* tbl = netLog.findChild<QTableWidget*>(QStringLiteral("mpiNetworkLogTable"));
        QVERIFY(tbl && tbl->rowCount() >= 2);
        for (int r = 0; r < 2; ++r) {
            for (int c = 0; c < tbl->columnCount(); ++c) {
                const double ratio = contrast(tbl->item(r, c)->foreground().color(), bg);
                QVERIFY2(ratio >= 4.5, qPrintable(QStringLiteral("%1 r%2c%3 ratio=%4").arg(themeId).arg(r).arg(c).arg(ratio)));
            }
        }
        for (auto* w : {gdbConsole.findChild<QWidget*>(QStringLiteral("gdbConsoleHeaderBar")),
                        exprEval.findChild<QWidget*>(QStringLiteral("evaluatorHeaderBar")),
                        mpiDiag.findChild<QWidget*>(QStringLiteral("mpiDiagnosticsHeaderBar")),
                        refMan.findChild<QWidget*>(QStringLiteral("refManualHeaderBar"))}) {
            QVERIFY(w && !w->styleSheet().contains(QStringLiteral("#21252b"), Qt::CaseInsensitive) &&
                    !w->styleSheet().contains(QStringLiteral("#16181d"), Qt::CaseInsensitive));
        }
    }
    tm.applyTheme(origTheme.isEmpty() ? QStringLiteral("gridlock_slate") : origTheme, false);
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
