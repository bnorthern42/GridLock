/**
 * @file test_ui_aux.cpp
 * @brief Companion UI integration tests for navigation/bookmarks, CFG rank divergence,
 *        ELF binary inspection, patched ELF export/deadlocks, and ProjectExplorer CRUD.
 */

#include "test_ui.hpp"

#include <memory>

#include <QtWidgets>
#include <QtTest/QtTest>

#include "../../src/core/binary/ElfBinaryInspector.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/SessionManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/dialogs/project/ProjectSettingsDialog.hpp"
#include "../../src/ui/docks/CallStackDockWidget.hpp"
#include "../../src/ui/docks/SymbolsDockWidget.hpp"
#include "../../src/ui/docks/TerminalDockWidget.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/core/analyzers/HybridMpiOmpAnalyzer.hpp"
#include "../../src/core/mpi/MpiDeterministicReplay.hpp"
#include "../../src/core/mpi/MpiLimits.hpp"
#include "../../src/ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../../src/ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"
#include "../../src/core/mpi/MpiRmaTracker.hpp"
#include "../../src/ui/dialogs/project/LaunchConfigDialog.hpp"
#include "../../src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiRmaAuditWidget.hpp"
#include "../../src/ui/widgets/OpenMpInspectorWidget.hpp"
#include "../../src/ui/widgets/openmp/OpenMpTaskWidget.hpp"
#include "../../src/ui/widgets/explorer/FileIconProvider.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"

void TestMainWindowUI::testCfgRankDivergenceMinimapAndRackSync() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900); mainWindow.loadPreviewFixture(); mainWindow.show();
    QVERIFY(QTest::qWaitForWindowExposed(&mainWindow));
    auto* disassemblyView = mainWindow.disassemblyView(); auto* serverRackView = mainWindow.serverRackView();
    auto* statusTelemetry = mainWindow.findChild<QLabel*>("cutterStatusTelemetry");
    QVERIFY(disassemblyView && serverRackView && statusTelemetry);

    disassemblyView->setSplitGraphDecompilerMode(true);
    disassemblyView->setRankAddresses({{0, 0x00401168ULL}, {1, 0x00401155ULL}, {2, 0x00401157ULL}, {3, 0x0040115fULL}});
    QCOMPARE(disassemblyView->ranksAtBlock(0x00401168ULL), QVector<int>{0});
    QCOMPARE(disassemblyView->ranksAtBlock(0x0040114fULL), QVector<int>{1});
    QCOMPARE(disassemblyView->ranksAtBlock(0x00401157ULL), (QVector<int>{2, 3}));

    QVERIFY(disassemblyView->isGraphMinimapVisible() && disassemblyView->minimapRect().width() >= 80 && disassemblyView->minimapRect().height() >= 60);
    disassemblyView->setGraphMinimapVisible(false);
    QVERIFY(!disassemblyView->isGraphMinimapVisible());
    disassemblyView->setGraphMinimapVisible(true);
    QVERIFY(disassemblyView->isGraphMinimapVisible());

    QVERIFY(serverRackView->selectRank(1) && serverRackView->selectedRank() == 1);
    QVERIFY(statusTelemetry->text().contains("MPI RANK: 1") && disassemblyView->currentAddress() == 0x00401155ULL && disassemblyView->currentDecompilerLine() > 0);
}

void TestMainWindowUI::testElfBinaryInspectorAndStaticTargetLoad() {
    const QString smallBin = QFileInfo(QCoreApplication::applicationFilePath()).dir().filePath(QStringLiteral("gridlock_cliparser_tests"));
    const QString appPath = QFileInfo::exists(smallBin) ? smallBin : QCoreApplication::applicationFilePath(); QVERIFY(!appPath.isEmpty() && QFile::exists(appPath));
    gridlock::core::ElfBinaryInspector inspector; QVERIFY(inspector.loadFile(appPath) && inspector.isValid() && inspector.entryPoint() != 0ULL);
    const auto sections = inspector.sections(); QVERIFY(!sections.isEmpty());
    bool hasTextSection = false; uint64_t textVaddr = 0;
    for (const auto& sec : sections) if (sec.name == QStringLiteral(".text")) { hasTextSection = true; textVaddr = sec.address; break; }
    QVERIFY(hasTextSection && textVaddr != 0ULL && inspector.symbols().size() > 20 && inspector.strings().size() > 10);
    const QByteArray textBytes = inspector.readVirtualMemory(textVaddr, 32);
    QVERIFY(textBytes.size() == 32 && textBytes != QByteArray(32, '\0') && !inspector.disassembleRange(textVaddr, 32, QStringLiteral("entry")).isEmpty());
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(); QVERIFY(mainWindow.loadBinaryTarget(appPath));
    auto* symbolsDock = mainWindow.symbolsDockWidget();
    QVERIFY(symbolsDock != nullptr && symbolsDock->symbolCount() > 20 && symbolsDock->stringCount() > 10 && mainWindow.seekToAddressOrExpression(QString("0x%1").arg(textVaddr, 0, 16)));
    auto* memView = mainWindow.findChild<gridlock::ui::MemView*>(); auto* disasmView = mainWindow.findChild<gridlock::ui::DisassemblyView*>();
    QVERIFY(memView != nullptr && memView->currentBaseAddress() == textVaddr && disasmView != nullptr && !disasmView->toPlainText().isEmpty());
}

void TestMainWindowUI::testPatchedElfExportWorkspaceSearchAndDeadlockPropagation() {
    const QString smallBin = QFileInfo(QCoreApplication::applicationFilePath()).dir().filePath(QStringLiteral("gridlock_cliparser_tests"));
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(); QVERIFY(mainWindow.loadBinaryTarget(QFileInfo::exists(smallBin) ? smallBin : QCoreApplication::applicationFilePath()));
    mainWindow.loadPreviewFixture();
    if (auto* terminalDock = mainWindow.findChild<gridlock::ui::TerminalDockWidget*>()) {
        terminalDock->setCustomFont("Cantarell", 11);
        QVERIFY(QFontInfo(terminalDock->activeTerminalFont()).fixedPitch());
    }
    auto* inspector = mainWindow.elfInspector(); QVERIFY(inspector != nullptr && inspector->isValid());
    uint64_t textAddr = 0;
    for (const auto& sec : inspector->sections()) if (sec.name == QStringLiteral(".text")) { textAddr = sec.address; break; }
    if (textAddr == 0) textAddr = inspector->entryPoint();
    QVERIFY(textAddr != 0);

    auto* memView = mainWindow.findChild<gridlock::ui::MemView*>();
    const QByteArray patchBytes = QByteArray::fromHex("9090");
    QSignalSpy patchSpy(memView, &gridlock::ui::MemView::bytesPatched);
    QVERIFY(memView != nullptr && memView->patchBytes(textAddr, patchBytes) && memView->patchedByteCount() == 2 && patchSpy.count() == 1);
    memView->revertAllPatches(); QCOMPARE(memView->patchedByteCount(), 0);
    QVERIFY(memView->patchBytes(textAddr, patchBytes));
    QTemporaryDir tempDir; const QString exportPath = tempDir.filePath(QStringLiteral("patched_gridlock_bin"));
    QVERIFY(tempDir.isValid() && mainWindow.exportPatchedBinary(exportPath) && QFile::exists(exportPath));
    gridlock::core::ElfBinaryInspector verifyInspector(exportPath);
    QVERIFY(verifyInspector.isValid() && verifyInspector.readVirtualMemory(textAddr, 2) == patchBytes && verifyInspector.writeVirtualMemory(textAddr, patchBytes));

    auto* disasm = mainWindow.findChild<gridlock::ui::DisassemblyView*>(); QVERIFY(disasm != nullptr);
    const int initialArcs = disasm->branchArcCount();
    QVERIFY(disasm->patchInstruction(0x00401155ULL, QStringLiteral("nop")) && disasm->patchedInstructionCount() == 1 && disasm->branchArcCount() == initialArcs - 1);
    const auto searchMatches = mainWindow.searchWorkspace(QStringLiteral("main"));
    bool foundValidAddress = false;
    for (const auto& match : searchMatches) {
        if (match.address != 0 && (match.label.contains(QStringLiteral("main"), Qt::CaseInsensitive) || match.contextSnippet.contains(QStringLiteral("main"), Qt::CaseInsensitive))) { foundValidAddress = true; break; }
    }
    QVERIFY(!searchMatches.isEmpty() && foundValidAddress);
    const QVector<int> detectedCycle = mainWindow.detectAndHighlightDeadlock({{0, 1}, {1, 0}});
    auto* telemetryLabel = mainWindow.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
    QVERIFY(detectedCycle.contains(0) && detectedCycle.contains(1) && disasm->deadlockCycleRanks().contains(0) && telemetryLabel && telemetryLabel->text().contains(QStringLiteral("DEADLOCK")));
}

void TestMainWindowUI::testProjectExplorerFileCrudAndBuildRegistration() {
    QTemporaryDir tempDir; QVERIFY(tempDir.isValid());
    gridlock::ui::ProjectExplorerWidget explorer; explorer.setRootPath(tempDir.path());
    QVERIFY2(!explorer.isSymbolsMode() && !explorer.isStringsMode() && explorer.symbolCount() == 0 && explorer.stringCount() == 0, "ProjectExplorerWidget must start in FILES mode with 0 symbols and 0 strings");
    gridlock::ui::DisassemblyView idleDisasm;
    QVERIFY2(idleDisasm.basicBlockCount() == 0 && idleDisasm.decompiledPseudocode().isEmpty() && !idleDisasm.toPlainText().contains(QStringLiteral("0x00401120")) && !idleDisasm.decompiledPseudocode().contains(QStringLiteral("var_4h")), "DisassemblyView must start empty");
    int createdCount = 0, renamedCount = 0, deletedCount = 0;
    QObject::connect(&explorer, &gridlock::ui::ProjectExplorerWidget::fileCreated, [&](const QString&) { ++createdCount; }); QObject::connect(&explorer, &gridlock::ui::ProjectExplorerWidget::fileRenamed, [&](const QString&, const QString&) { ++renamedCount; }); QObject::connect(&explorer, &gridlock::ui::ProjectExplorerWidget::fileDeleted, [&](const QString&) { ++deletedCount; });
    const QString cppPath = tempDir.filePath(QStringLiteral("solver_kernel.cpp")), hppPath = tempDir.filePath(QStringLiteral("solver_kernel.hpp"));
    QVERIFY2(explorer.createNewFile(tempDir.path(), QStringLiteral("solver_kernel.cpp")) && QFileInfo::exists(cppPath) && createdCount == 1 && explorer.createNewFile(tempDir.path(), QStringLiteral("solver_kernel.hpp")) && QFileInfo::exists(hppPath) && createdCount == 2, "createNewFile(.cpp/.hpp)");
    QFile hppFile(hppPath); QVERIFY(hppFile.open(QIODevice::ReadOnly) && QString::fromUtf8(hppFile.readAll()).contains(QStringLiteral("#pragma once")));
    QVERIFY2(explorer.createNewFolder(tempDir.path(), QStringLiteral("kernels")) && QDir(tempDir.filePath(QStringLiteral("kernels"))).exists(), "createNewFolder");
    auto* expFilter = explorer.findChild<QLineEdit*>(QStringLiteral("explorerFilterEdit")); auto* fsTree = explorer.findChild<QTreeView*>();
    auto* symTable = explorer.findChild<QTableWidget*>(QStringLiteral("symbolsTable")); auto* strTable = explorer.findChild<QTableWidget*>(QStringLiteral("stringsTable"));
    QVERIFY2(expFilter && expFilter->isClearButtonEnabled() && symTable && strTable && fsTree && symTable->isSortingEnabled() && strTable->isSortingEnabled() && symTable->horizontalHeader()->sectionResizeMode(0) == QHeaderView::Interactive && strTable->horizontalHeader()->sectionResizeMode(0) == QHeaderView::Interactive, "ProjectExplorerWidget headers");
    explorer.setSymbols({{QStringLiteral("z_func"), 0x401200ULL, 32}, {QStringLiteral("MPI_Init"), 0x401050ULL, 16}, {QStringLiteral("MPI_Barrier"), 0x401100ULL, 24}, {QStringLiteral("a_func"), 0x401010ULL, 8}});
    explorer.setStrings({{0x402050ULL, QStringLiteral(".rodata"), QStringLiteral("zebra_msg")}, {0x402000ULL, QStringLiteral(".rodata"), QStringLiteral("MPI_COMM_WORLD")}, {0x402010ULL, QStringLiteral(".dynstr"), QStringLiteral("alpha_str")}});
    auto visibleTreeNames = [&]() { QStringList out; const QModelIndex r = fsTree->rootIndex(); for (int i = 0; i < fsTree->model()->rowCount(r); ++i) out << fsTree->model()->index(i, 0, r).data().toString(); return out; };
    QTRY_VERIFY_WITH_TIMEOUT(visibleTreeNames().contains(QStringLiteral("solver_kernel.cpp")) && visibleTreeNames().contains(QStringLiteral("solver_kernel.hpp")), 3000);
    expFilter->setText(QStringLiteral("solver_kernel.hpp")); QApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(visibleTreeNames().contains(QStringLiteral("solver_kernel.hpp")) && !visibleTreeNames().contains(QStringLiteral("solver_kernel.cpp")), 3000);
    expFilter->clear(); QApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(visibleTreeNames().contains(QStringLiteral("solver_kernel.cpp")), 3000);
    explorer.setSymbolsMode(true); QSignalSpy symClickSpy(&explorer, &gridlock::ui::ProjectExplorerWidget::symbolAddressSelected);
    expFilter->setText(QStringLiteral("MPI_")); QApplication::processEvents();
    QVERIFY2(symTable->rowCount() == 2 && symTable->item(0, 0)->text().startsWith(QStringLiteral("MPI_")) && symTable->item(1, 0)->text().startsWith(QStringLiteral("MPI_")), "SYMBOLS filter must keep only MPI_ rows");
    expFilter->clear(); QApplication::processEvents(); QCOMPARE(symTable->rowCount(), 4);
    symTable->sortByColumn(0, Qt::DescendingOrder); QApplication::processEvents(); QCOMPARE(symTable->item(0, 0)->text(), QStringLiteral("z_func"));
    emit symTable->cellActivated(0, 0); QCOMPARE(symClickSpy.count(), 1); QCOMPARE(symClickSpy.last().at(0).toULongLong(), 0x401200ULL);
    symTable->sortByColumn(1, Qt::AscendingOrder); QApplication::processEvents(); QCOMPARE(symTable->item(0, 0)->text(), QStringLiteral("a_func"));
    explorer.setStringsMode(true); expFilter->setText(QStringLiteral("MPI_COMM")); QApplication::processEvents();
    QVERIFY2(strTable->rowCount() == 1 && strTable->item(0, 2)->text() == QStringLiteral("MPI_COMM_WORLD"), "STRINGS filter must isolate MPI_COMM_WORLD");
    expFilter->clear(); QApplication::processEvents(); QCOMPARE(strTable->rowCount(), 3);
    strTable->sortByColumn(2, Qt::AscendingOrder); QApplication::processEvents(); QCOMPARE(strTable->item(0, 2)->text(), QStringLiteral("alpha_str"));
    explorer.setSymbolsMode(false);
    const QString renamedPath = tempDir.filePath(QStringLiteral("mpi_solver_kernel.cpp")), mesonBuildPath = tempDir.filePath(QStringLiteral("meson.build"));
    QVERIFY2(explorer.renameEntry(cppPath, QStringLiteral("mpi_solver_kernel.cpp")) && !QFileInfo::exists(cppPath) && QFileInfo::exists(renamedPath) && renamedCount == 1, "renameEntry");
    { QFile mf(mesonBuildPath); QVERIFY(mf.open(QIODevice::WriteOnly)); mf.write("executable('demo',\n  'src/main.cpp'\n)\n"); }
    QVERIFY2(explorer.registerSourceInBuildFile(mesonBuildPath, QStringLiteral("src/mpi_solver_kernel.cpp")), "registerSourceInBuildFile");
    QFile mfCheck(mesonBuildPath); QVERIFY(mfCheck.open(QIODevice::ReadOnly) && QString::fromUtf8(mfCheck.readAll()).contains(QStringLiteral("src/mpi_solver_kernel.cpp")));
    QVERIFY2(explorer.deleteEntry(renamedPath) && !QFileInfo::exists(renamedPath) && deletedCount == 1, "deleteEntry");

    const QString savedRepoRoot = QFileInfo::exists(QStringLiteral("meson.build")) ? QDir::currentPath() : QDir(QStringLiteral("..")).absolutePath();
    QTemporaryDir extDir, otherDir, unbuiltDir; QVERIFY(extDir.isValid() && otherDir.isValid() && unbuiltDir.isValid());
    for (const QString& sub : {QStringLiteral("SolverUtils"), QStringLiteral("ProblemSetup"), QStringLiteral("build_meson/meson-private"), QStringLiteral("src"), QStringLiteral(".gridlock")}) QVERIFY(QDir(extDir.path()).mkpath(sub));
    QVERIFY(QDir(otherDir.path()).mkpath(QStringLiteral("AMR_Electrode_Cut")) && QDir(unbuiltDir.path()).mkpath(QStringLiteral("src")));
    { QFile cm(extDir.filePath(QStringLiteral("CMakeLists.txt"))); QVERIFY(cm.open(QIODevice::WriteOnly)); cm.write("cmake_minimum_required(VERSION 3.20)\nproject(SolverDemo CXX)\n"); }
    const QString mainCpp = extDir.filePath(QStringLiteral("src/solver_main.cpp")), elfBin = extDir.filePath(QStringLiteral("build_meson/solver_demo"));
    { QFile sf(mainCpp); QVERIFY(sf.open(QIODevice::WriteOnly)); sf.write("#include <stdio.h>\nint main(int argc, char** argv) { (void)argc; (void)argv; puts(\"SOLVER_OUT_READY\"); fflush(stdout); return 0; }\n"); }
    { QFile uf1(unbuiltDir.filePath(QStringLiteral("CMakeLists.txt"))); QVERIFY(uf1.open(QIODevice::WriteOnly)); uf1.write("cmake_minimum_required(VERSION 3.20)\nproject(UnbuiltApp CXX)\n"); QFile uf2(unbuiltDir.filePath(QStringLiteral("src/main.cpp"))); QVERIFY(uf2.open(QIODevice::WriteOnly)); uf2.write("int main() { return 0; }\n"); }
    { QProcess cc; cc.start(QStringLiteral("g++"), {QStringLiteral("-g"), QStringLiteral("-O0"), mainCpp, QStringLiteral("-o"), elfBin}); QVERIFY2(cc.waitForFinished(10000) && cc.exitCode() == 0 && QFileInfo::exists(elfBin), "g++ must compile build_meson/solver_demo"); }
    QFile::copy(elfBin, extDir.filePath(QStringLiteral("build_meson/meson-private/sanitycheckcpp.exe")));
    auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900); mw.show(); QCoreApplication::processEvents();
    const bool switchedViaMw = mw.switchWorkspaceDirectory(extDir.path());
    auto* pe = mw.projectExplorerWidget(); auto* tree = pe ? pe->findChild<QTreeView*>() : nullptr; auto* targetCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector")); auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin")); auto* termDock = mw.terminalDock();
    QVERIFY(pe != nullptr && tree != nullptr && tree->model() != nullptr && targetCombo != nullptr && rankSpin != nullptr && termDock != nullptr);
    QVERIFY2(switchedViaMw && !pe->isSymbolsMode() && !pe->isStringsMode(), "Opening external workspace must switch ProjectExplorerWidget to FILES mode via switchWorkspaceDirectory");
    QCOMPARE(termDock->workingDirectory(), QFileInfo(extDir.path()).canonicalFilePath());
    QTRY_VERIFY_WITH_TIMEOUT(tree->model()->rowCount(tree->rootIndex()) >= 4, 3000);
    auto visibleEntries = [&]() { QStringList out; const QModelIndex r = tree->rootIndex(); for (int i = 0; i < tree->model()->rowCount(r); ++i) out << tree->model()->index(i, 0, r).data().toString(); return out; };
    const QStringList extEntries = visibleEntries();
    QVERIFY2(extEntries.contains(QStringLiteral("SolverUtils")) && extEntries.contains(QStringLiteral("ProblemSetup")) && extEntries.contains(QStringLiteral("build_meson")) && !extEntries.contains(QStringLiteral("agent.md")) && !extEntries.contains(QStringLiteral("sonar-project.properties")), qPrintable(extEntries.join(QLatin1Char(','))));
    QVERIFY2(targetCombo->currentText().contains(QStringLiteral("solver_demo")) && !targetCombo->currentText().contains(QStringLiteral("inspection_demo")) && targetCombo->findText(QStringLiteral("sanitycheckcpp"), Qt::MatchContains) < 0, qPrintable(targetCombo->currentText()));
    pe->setRootPath(otherDir.path()); QTRY_VERIFY_WITH_TIMEOUT(visibleEntries().contains(QStringLiteral("AMR_Electrode_Cut")), 3000);
    QVERIFY2(!visibleEntries().contains(QStringLiteral("SolverUtils")) && mw.windowTitle().contains(QFileInfo(otherDir.path()).fileName()), "ProjectExplorer setRootPath must sync MainWindow");
    const QString wsToml = extDir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    { QFile tf(wsToml); QVERIFY(tf.open(QIODevice::WriteOnly)); tf.write("[workspace]\nwatched_variables = []\nactive_breakpoints = []\nselected_ranks = [0]\n"); }
    QVERIFY(gridlock::core::managers::SessionManager::instance().loadSession(wsToml).has_value());
    auto* fsModel = qobject_cast<QFileSystemModel*>(tree->model());
    QTRY_VERIFY_WITH_TIMEOUT(fsModel && QFileInfo(fsModel->filePath(tree->rootIndex())).canonicalFilePath() == QFileInfo(extDir.path()).canonicalFilePath() && visibleEntries().contains(QStringLiteral("SolverUtils")), 3000);
    QVERIFY2(targetCombo->currentText().contains(QStringLiteral("solver_demo")), "SessionManager loadSession(.gridlock/workspace.toml) must restore workspace target");
    const QString extCanon = QFileInfo(extDir.path()).canonicalFilePath(), altBin = extDir.filePath(QStringLiteral("build_meson/alt_solver"));
    QFile::copy(elfBin, altBin); auto& cfg = gridlock::core::ConfigManager::instance(); const auto origDs = cfg.debuggerSettings();
    gridlock::ui::ProjectSettingsDialog psDlg(&mw);
    auto* tbCombo = psDlg.findChild<QComboBox*>(QStringLiteral("targetBinaryCombo")); auto* tbBrowse = psDlg.findChild<QPushButton*>(QStringLiteral("targetBrowseBtn")); auto* argsEd = psDlg.findChild<QLineEdit*>(QStringLiteral("targetArgsEdit")); auto* wdEd = psDlg.findChild<QLineEdit*>(QStringLiteral("workingDirEdit")); auto* wdBrowse = psDlg.findChild<QPushButton*>(QStringLiteral("workingDirBrowseBtn")); auto* ranksSp = psDlg.findChild<QSpinBox*>(QStringLiteral("mpiRanksSpin")); auto* mpiArgsEd = psDlg.findChild<QLineEdit*>(QStringLiteral("mpiArgsEdit"));
    QVERIFY2(tbCombo && tbCombo->isEditable() && tbBrowse && argsEd && wdEd && wdBrowse && ranksSp && mpiArgsEd, "ProjectSettingsDialog missing controls");
    QVERIFY2(tbCombo->currentText().contains(QStringLiteral("solver_demo")) && QFileInfo(wdEd->text()).canonicalFilePath() == extCanon, qPrintable(tbCombo->currentText() + QLatin1Char('|') + wdEd->text()));
    tbCombo->setCurrentText(altBin); argsEd->setText(QStringLiteral("config_28A.toml --verbose")); wdEd->setText(extCanon); ranksSp->setValue(6); mpiArgsEd->setText(QStringLiteral("--oversubscribe --bind-to core")); psDlg.accept(); QApplication::processEvents();
    const auto ps = cfg.projectSettings();
    const bool persistedOk = QFileInfo(QString::fromStdString(ps.targetBinary)).canonicalFilePath() == QFileInfo(altBin).canonicalFilePath() && ps.targetArguments == QStringLiteral("config_28A.toml --verbose") && QFileInfo(QString::fromStdString(ps.workingDirectory)).canonicalFilePath() == extCanon && ps.mpiRanks == 6 && ps.mpiArgs == QStringLiteral("--oversubscribe --bind-to core");
    QVERIFY2(persistedOk && targetCombo->currentText().contains(QStringLiteral("alt_solver")) && rankSpin->value() == 6, "Saving ProjectSettingsDialog must persist settings and sync MainWindow TARGET/RANKS");
    QFileDialog fd(&mw); fd.setOption(QFileDialog::DontUseNativeDialog, true); const QUrl ghostUrl = QUrl::fromLocalFile(QStringLiteral("/home/nonexistent_ghost_user_9999"));
    fd.setSidebarUrls({ghostUrl}); fd.open(); QApplication::processEvents(); fd.hide(); auto* fdTree = fd.findChild<QTreeView*>();
    QVERIFY2(QFileInfo(fd.directory().absolutePath()).canonicalFilePath() == extCanon && !fd.sidebarUrls().contains(ghostUrl) && fd.sidebarUrls().contains(QUrl::fromLocalFile(extCanon)) && fd.width() >= 880 && fdTree && fdTree->header() && fdTree->header()->sectionSize(0) >= 300, "QFileDialog must default to active workspace, prune ghost bookmarks, and prevent column clipping");
    const QString customWd = QFileInfo(extDir.filePath(QStringLiteral("build_meson"))).canonicalFilePath();
    gridlock::ui::ProjectSettingsDialog psDlg2(&mw);
    auto* wdEd2 = psDlg2.findChild<QLineEdit*>(QStringLiteral("workingDirEdit")); QVERIFY(wdEd2 != nullptr);
    psDlg2.show(); QApplication::processEvents(); wdEd2->setText(customWd); psDlg2.accept(); QApplication::processEvents();
    QCOMPARE(termDock->workingDirectory(), customWd); termDock->ensureShellStarted(); QTRY_VERIFY_WITH_TIMEOUT(termDock->shellPid() > 0, 1500);
    const QString pwdFile = QDir(customWd).filePath(QStringLiteral(".pwd_check")); termDock->sendCommand(QStringLiteral("pwd > .pwd_check"));
    for (int attempt = 0; attempt < 3 && !QTest::qWaitFor([&]() { return QFileInfo::exists(pwdFile); }, 350); ++attempt) termDock->sendCommand(QStringLiteral("pwd > .pwd_check"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pwdFile), 10000);
    { QFile pf(pwdFile); QVERIFY(pf.open(QIODevice::ReadOnly)); QCOMPARE(QString::fromUtf8(pf.readAll()).trimmed(), customWd); }
    auto* saveSessAct = mw.findChild<QAction*>(QStringLiteral("actionSaveSession")); QVERIFY2(saveSessAct != nullptr, "File menu must expose actionSaveSession");
    { auto ps = cfg.projectSettings(); ps.targetBinary = elfBin.toStdString(); ps.targetArguments = QStringLiteral("HEX"); ps.mpiRanks = 2; ps.workingDirectory = customWd.toStdString(); cfg.saveProjectSettings(ps); }
    QFile::remove(wsToml); saveSessAct->trigger(); QApplication::processEvents();
    QVERIFY2(QFileInfo::exists(wsToml) && QFileInfo::exists(extDir.filePath(QStringLiteral(".gridlock/settings.toml"))), "actionSaveSession must persist workspace.toml and settings.toml");
    auto* launchCmdEd = mw.findChild<QLineEdit*>(QStringLiteral("programLaunchCommandEdit")); auto* progOutView = mw.findChild<QPlainTextEdit*>(QStringLiteral("programOutputView"));
    QVERIFY2(launchCmdEd && launchCmdEd->isReadOnly() && progOutView && progOutView->isReadOnly(), "PROGRAM OUTPUT dock must expose read-only #programLaunchCommandEdit and #programOutputView");
    mw.syncCoordinatorWithConfig(); mw.startTargetWorkflow(); QApplication::processEvents();
    const QString launchTxt = launchCmdEd->text();
    QVERIFY2(launchTxt.contains(customWd) && (launchTxt.contains(QStringLiteral("mpirun")) || launchTxt.contains(QStringLiteral("mpiexec"))) && launchTxt.contains(QStringLiteral("-np")) && (launchTxt.contains(QStringLiteral("alt_solver")) || launchTxt.contains(QStringLiteral("solver_demo"))) && launchTxt.contains(QStringLiteral("HEX")), qPrintable(launchTxt));
    QTRY_VERIFY_WITH_TIMEOUT(progOutView->toPlainText().contains(QStringLiteral("SOLVER_OUT_READY")), 6000);
    QVERIFY2(!progOutView->toPlainText().contains(QStringLiteral("=thread-created")) && !progOutView->toPlainText().contains(QStringLiteral("*running,thread-id=")), qPrintable(progOutView->toPlainText()));
    mw.stopTargetWorkflow(); QApplication::processEvents();
    auto flushOut = [&]() { if (mw.metaObject()->indexOfMethod("flushProgramOutputBatch()") >= 0) QMetaObject::invokeMethod(&mw, "flushProgramOutputBatch"); else QCoreApplication::processEvents(); };
    QVERIFY2(!progOutView->isUndoRedoEnabled() && progOutView->wordWrapMode() == QTextOption::NoWrap, "#programOutputView undo/wrap policy");
    if (auto* clearOutBtn = progOutView->parentWidget() ? progOutView->parentWidget()->findChildren<QPushButton*>().value(1, nullptr) : nullptr) clearOutBtn->click();
    progOutView->resize(640, 180); progOutView->show(); QApplication::processEvents();
    auto* coord = mw.coordinator(); QVERIFY(coord != nullptr);
    QElapsedTimer burstTimer; burstTimer.start();
    for (int i = 0; i < 800; ++i) emit coord->programOutputReceived(i % 8, QStringLiteral("SolveSystem: GMRES iter %1 res=1e-6").arg(i), false);
    flushOut();
    const qint64 burstMs = burstTimer.elapsed();
    QVERIFY2(burstMs < 45 && progOutView->toPlainText().contains(QStringLiteral("GMRES iter 799")), qPrintable(QStringLiteral("800-line burst took %1ms").arg(burstMs)));
    QScrollBar* outSb = progOutView->verticalScrollBar(); QVERIFY(outSb != nullptr && outSb->maximum() > 0);
    outSb->setValue(0); QApplication::processEvents(); QCOMPARE(outSb->value(), 0);
    for (int i = 0; i < 20; ++i) emit coord->programOutputReceived(i % 8, QStringLiteral("TailLine %1").arg(i), false);
    flushOut(); QApplication::processEvents(); QCOMPARE(outSb->value(), 0);
    outSb->setValue(outSb->maximum()); QApplication::processEvents();
    for (int i = 0; i < 10; ++i) emit coord->programOutputReceived(i % 8, QStringLiteral("PinnedLine %1").arg(i), false);
    flushOut(); QApplication::processEvents(); QCOMPARE(outSb->value(), outSb->maximum());
    {
        QTemporaryDir xdgDir, wsA, wsB; QVERIFY(xdgDir.isValid() && wsA.isValid() && wsB.isValid());
        struct XdgGuard { QByteArray x = qgetenv("XDG_CONFIG_HOME"), t = qgetenv("GRIDLOCK_TEST_CONFIG_DIR"); gridlock::core::ConfigManager* c; bool tm = QStandardPaths::isTestModeEnabled();
            ~XdgGuard() { QStandardPaths::setTestModeEnabled(tm); if (x.isEmpty()) qunsetenv("XDG_CONFIG_HOME"); else qputenv("XDG_CONFIG_HOME", x); if (t.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR"); else qputenv("GRIDLOCK_TEST_CONFIG_DIR", t); c->loadConfig(); }
        } xdgGuard{qgetenv("XDG_CONFIG_HOME"), qgetenv("GRIDLOCK_TEST_CONFIG_DIR"), &cfg, QStandardPaths::isTestModeEnabled()};
        QStandardPaths::setTestModeEnabled(false); qunsetenv("GRIDLOCK_TEST_CONFIG_DIR"); qputenv("XDG_CONFIG_HOME", xdgDir.path().toUtf8());
        cfg.loadConfig(); cfg.setThemeName(QStringLiteral("gridlock_slate"));
        const QString expectedToml = QDir(xdgDir.path()).filePath(QStringLiteral("gridlock/config.toml"));
        QCOMPARE(QFileInfo(cfg.configFilePath()).absoluteFilePath(), QFileInfo(expectedToml).absoluteFilePath());
        QVERIFY2(QFileInfo::exists(expectedToml) && !QDir(xdgDir.path()).exists(QStringLiteral("GridLock")) && !QFileInfo::exists(QDir(xdgDir.path()).filePath(QStringLiteral("gridlock/gridlock/config.toml"))), "Config path check");
        QDir(wsA.path()).mkpath("src"); QDir(wsB.path()).mkpath("src");
        const QString cA = QFileInfo(wsA.path()).canonicalFilePath(), cB = QFileInfo(wsB.path()).canonicalFilePath();
        QVERIFY2(mw.switchWorkspaceDirectory(wsA.path()), "wsA switch failed"); saveSessAct->trigger(); QApplication::processEvents(); QVERIFY2(mw.switchWorkspaceDirectory(wsB.path()), "wsB switch failed");
        auto* rm = mw.findChild<QMenu*>(QStringLiteral("menuRecentSessions")); QVERIFY2(rm != nullptr, "#menuRecentSessions missing");
        emit rm->aboutToShow(); QApplication::processEvents(); QAction* actA = nullptr; int iA = -1, iB = -1; bool hasClr = false;
        for (int i = 0; i < rm->actions().size(); ++i) { QAction* a = rm->actions().at(i); const QString d = a->data().toString();
            if (d.contains(cB) && iB < 0) iB = i; else if (d.contains(cA) && !actA) { iA = i; actA = a; }
            if (a->text().contains(QStringLiteral("Clear Recent Sessions"))) hasClr = true; }
        QVERIFY2(iB >= 0 && iA > iB && hasClr && actA != nullptr, "Recent Sessions must order wsB then wsA with Clear action");
        cfg.loadConfig(); QVERIFY2(cfg.recentSessions().size() >= 2 && cfg.recentSessions().at(0) == cB && cfg.recentSessions().contains(cA), qPrintable(cfg.recentSessions().join(",")));
        actA->trigger(); QApplication::processEvents(); QCOMPARE(QFileInfo(pe->rootPath()).canonicalFilePath(), cA);
    }
    // Switch to unbuilt C++ workspace (no ELF binary) and verify symbols, strings, disassembly, and #addressNavBar are completely cleared.
    QVERIFY2(mw.switchWorkspaceDirectory(unbuiltDir.path()), "Switching to unbuilt workspace must succeed");
    auto* disasm = mw.findChild<gridlock::ui::DisassemblyView*>(); auto* navBar = mw.findChild<QWidget*>(QStringLiteral("addressNavBar"));
    auto* symDock = mw.symbolsDockWidget();
    QVERIFY2(symDock && symDock->symbolCount() == 0 && symDock->stringCount() == 0 && pe->symbolCount() == 0 && pe->stringCount() == 0 && !pe->isSymbolsMode() && !pe->isStringsMode(), "Unbuilt workspace must have 0 symbols and 0 strings");
    QVERIFY2(disasm && disasm->basicBlockCount() == 0 && !disasm->decompiledPseudocode().contains(QStringLiteral("var_4h")) && !disasm->toPlainText().contains(QStringLiteral("0x00401120")), "Unbuilt workspace must clear DisassemblyView");
    for (QLabel* segLbl : navBar ? navBar->findChildren<QLabel*>() : QList<QLabel*>()) QVERIFY2(!segLbl->text().contains(QStringLiteral("0x401000")) && !segLbl->text().contains(QStringLiteral("0x401120")) && !segLbl->text().contains(QStringLiteral("0x402000")) && !segLbl->text().contains(QStringLiteral("0x404000")), qPrintable(segLbl->text()));
    cfg.saveDebuggerSettings(origDs); cfg.setWorkspace(savedRepoRoot);
}

void TestMainWindowUI::testOpenMpNestedHierarchyAndIcvTable() {
    using namespace gridlock::core::hpc;

    const QByteArray nestedOmpdJson = R"({
      "api_version": 201811,
      "status": "libompd active",
      "icvs": [
        {"scope": "global", "name": "max-active-levels-var", "value": 3, "entity_label": "Global"},
        {"scope": "global", "name": "nest-var", "value": true, "entity_label": "Global"},
        {"scope": "global", "name": "place-partition-var", "value": "{0:4},{4:4}", "entity_label": "Global"}
      ],
      "regions": [{
        "id": 1, "name": "outer_domain._omp_fn.0", "location": "solver.cpp:40",
        "teams": [{
          "team_id": 10, "parallel_level": 1, "region_name": "outer_domain._omp_fn.0", "location": "solver.cpp:40",
          "icvs": [
            {"name": "nthreads-var", "value": "4,2"},
            {"name": "bind-var", "value": "spread"}
          ],
          "threads": [
            {"debugger_tid": 1, "os_tid": 6001, "omp_thread_num": 0, "is_master": true, "barrier": "", "function": "outer_domain._omp_fn.0", "file": "/src/solver.cpp", "line": 48, "address": "0x401100"}
          ],
          "nested_teams": [{
            "team_id": 20, "parallel_level": 2, "region_name": "inner_tile._omp_fn.1", "location": "solver.cpp:62",
            "icvs": [
              {"name": "nthreads-var", "value": "2"},
              {"name": "bind-var", "value": "close"}
            ],
            "threads": [
              {"debugger_tid": 2, "os_tid": 6002, "omp_thread_num": 0, "is_master": true, "barrier": "", "function": "inner_tile._omp_fn.1", "file": "/src/solver.cpp", "line": 70, "address": "0x401200",
               "icvs": [{"name": "place-partition-var", "value": "{0:2}"}]},
              {"debugger_tid": 3, "os_tid": 6003, "omp_thread_num": 1, "is_master": false, "barrier": "explicit barrier", "function": "inner_tile._omp_fn.1", "file": "/src/solver.cpp", "line": 74, "address": "0x401240"}
            ],
            "nested_teams": [{
              "team_id": 30, "parallel_level": 3, "region_name": "leaf_kernel._omp_fn.2", "location": "solver.cpp:90",
              "threads": [
                {"debugger_tid": 4, "os_tid": 6004, "omp_thread_num": 0, "is_master": true, "barrier": "", "function": "leaf_kernel._omp_fn.2", "file": "/src/solver.cpp", "line": 94, "address": "0x401300"}
              ]
            }]
          }]
        }]
      }],
      "tasks": [{
        "task_id": 71, "generating_task_id": 15, "scheduling_task_id": 22, "team_id": 20,
        "omp_thread_num": 0, "state": "executing", "label": "tile_compute_task",
        "icvs": [
          {"name": "dyn-var", "value": false},
          {"name": "run-sched-var", "value": "guided,8"}
        ],
        "creation_backtrace": [
          {"function": "dispatch_tile", "file": "/src/solver.cpp", "line": 68, "address": "0x4011d0"}
        ]
      }]
    })";

    const OmpdSnapshot snap = OmpdInspector::parseStructuredOmpdJson(nestedOmpdJson, true);
    gridlock::ui::OpenMpInspectorWidget ompUi;
    ompUi.resize(960, 480);
    ompUi.show();
    ompUi.displaySnapshot(snap);
    QApplication::processEvents();

    QTreeWidget* regTree = ompUi.regionTreeWidget();
    QTreeWidget* taskTree = ompUi.taskTreeWidget();
    QTableWidget* icvTable = ompUi.icvTableWidget();
    QComboBox* scopeCombo = ompUi.icvScopeFilterCombo();
    QVERIFY(regTree && taskTree && icvTable && scopeCombo);

    // 1. Verify indented nested team tree: Region -> Team #10 (L1) -> Nested Team #20 (L2) -> Nested Team #30 (L3).
    QCOMPARE(regTree->topLevelItemCount(), 1);
    QTreeWidgetItem* regItem = regTree->topLevelItem(0);
    QCOMPARE(regItem->childCount(), 1);
    QTreeWidgetItem* team10 = regItem->child(0);
    QVERIFY(team10->text(0).contains(QStringLiteral("Team #10 (Level 1)")));
    QCOMPARE(team10->childCount(), 2);  // 1 direct thread + 1 nested team (#20)

    QTreeWidgetItem* team20 = team10->child(1);
    QVERIFY2(team20->text(0).contains(QStringLiteral("Nested Team #20 (Level 2)")), qPrintable(team20->text(0)));
    QCOMPARE(team20->childCount(), 3);  // 2 direct threads + 1 nested team (#30)

    QTreeWidgetItem* team30 = team20->child(2);
    QVERIFY2(team30->text(0).contains(QStringLiteral("Nested Team #30 (Level 3)")), qPrintable(team30->text(0)));
    QCOMPARE(team30->childCount(), 1);

    // Verify Focus & Sync actions work directly on a nested team selection.
    QSignalSpy focusSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::focusThreadRequested);
    QSignalSpy syncSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::syncTeamThreadsRequested);
    auto* focusBtn = ompUi.findChild<QPushButton*>(QStringLiteral("openMpFocusThreadBtn"));
    auto* syncBtn = ompUi.findChild<QPushButton*>(QStringLiteral("openMpSyncTeamBtn"));
    QVERIFY(focusBtn && syncBtn);

    regTree->setCurrentItem(team20);
    focusBtn->click();
    QCOMPARE(focusSpy.size(), 1);
    QCOMPARE(focusSpy.takeFirst().at(0).toInt(), 2);

    syncBtn->click();
    QCOMPARE(syncSpy.size(), 1);
    const auto syncArgs = syncSpy.takeFirst();
    QCOMPARE(syncArgs.at(0).toULongLong(), 20ULL);
    const auto syncedTids = syncArgs.at(1).value<QVector<int>>();
    QVERIFY(syncedTids.contains(2) && syncedTids.contains(3) && syncedTids.contains(4));

    // 2. Verify task tree renders generating + scheduling lineage & team association.
    QCOMPARE(taskTree->topLevelItemCount(), 1);
    QTreeWidgetItem* taskItem = taskTree->topLevelItem(0);
    QVERIFY2(taskItem->text(0).contains(QStringLiteral("gen #15")), qPrintable(taskItem->text(0)));
    QVERIFY2(taskItem->text(0).contains(QStringLiteral("sched #22")), qPrintable(taskItem->text(0)));
    QVERIFY2(taskItem->text(1).contains(QStringLiteral("Team #20")), qPrintable(taskItem->text(1)));

    // 3. Verify ICV scope table shows all 4 scopes & all 7 tracked OpenMP ICVs, and scope filter works.
    QCOMPARE(icvTable->rowCount(), 10);
    QSet<QString> tableIcvs;
    for (int r = 0; r < icvTable->rowCount(); ++r) {
        tableIcvs.insert(icvTable->item(r, 1)->text());
    }
    for (const QString& req : OmpdInspector::trackedIcvNames()) {
        QVERIFY2(tableIcvs.contains(req), qPrintable(QStringLiteral("Missing ICV row: %1").arg(req)));
    }

    auto selectScope = [&](const QString& label) {
        const int idx = scopeCombo->findText(label);
        QVERIFY2(idx >= 0, qPrintable(label));
        scopeCombo->setCurrentIndex(idx);
        QApplication::processEvents();
    };

    selectScope(QStringLiteral("Global"));
    QCOMPARE(icvTable->rowCount(), 3);
    for (int r = 0; r < icvTable->rowCount(); ++r) QCOMPARE(icvTable->item(r, 0)->text(), QStringLiteral("Global"));

    selectScope(QStringLiteral("Parallel"));
    QCOMPARE(icvTable->rowCount(), 4);
    for (int r = 0; r < icvTable->rowCount(); ++r) QCOMPARE(icvTable->item(r, 0)->text(), QStringLiteral("Parallel"));

    selectScope(QStringLiteral("Task"));
    QCOMPARE(icvTable->rowCount(), 2);
    for (int r = 0; r < icvTable->rowCount(); ++r) QCOMPARE(icvTable->item(r, 0)->text(), QStringLiteral("Task"));

    selectScope(QStringLiteral("Thread"));
    QCOMPARE(icvTable->rowCount(), 1);
    QCOMPARE(icvTable->item(0, 0)->text(), QStringLiteral("Thread"));
    QCOMPARE(icvTable->item(0, 1)->text(), QStringLiteral("place-partition-var"));

    selectScope(QStringLiteral("All Scopes"));
    QCOMPARE(icvTable->rowCount(), 10);

    // 4. Verify theme reload & clearInspector() clean up ICV rows.
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString prevTheme = tm.activeThemeId();
    tm.applyTheme(QStringLiteral("daylight_light"), false);
    ompUi.reloadStyle();
    QCOMPARE(icvTable->rowCount(), 10);
    tm.applyTheme(prevTheme, false);
    ompUi.reloadStyle();

    ompUi.clearInspector();
    QCOMPARE(regTree->topLevelItemCount(), 0);
    QCOMPARE(taskTree->topLevelItemCount(), 0);
    QCOMPARE(icvTable->rowCount(), 0);
}

void TestMainWindowUI::testLibgompFallbackUnpackedVarsAndHideOmp() {
    using namespace gridlock::core::hpc;

    // 1. OpenMpInspectorWidget populated via GCC libgomp fallback (gomp_thread / gomp_team / gomp_icv).
    GompProbeSnapshot probe;
    QVERIFY(LibgompFallbackInspector::parseGompIcvText(
        QStringLiteral("{nthreads_var = 4, run_sched_var = GFS_STATIC, run_sched_chunk_size = 16, "
                       "dyn_var = false, bind_var = omp_proc_bind_close, place_partition_var = \"{0:4}\"}"),
        &probe.globalIcv, 2));
    probe.hasGlobalIcv = true;

    GompTeamStateRecord tOuter;
    QVERIFY(LibgompFallbackInspector::parseGompTeamText(
        QStringLiteral("{nthreads = 2, prev_ts = {team = 0x0, level = 0, active_level = 0}}"),
        0x7f100000ULL, &tOuter));
    tOuter.fnName = QStringLiteral("sweep._omp_fn.0");

    GompTeamStateRecord tInner;
    QVERIFY(LibgompFallbackInspector::parseGompTeamText(
        QStringLiteral("{nthreads = 2, prev_ts = {team = 0x7f100000, level = 1, active_level = 1}}"),
        0x7f200000ULL, &tInner));
    tInner.fnName = QStringLiteral("subtile._omp_fn.1");
    probe.teams = {tOuter, tInner};

    GompThreadRecord gth1;
    gth1.debuggerThreadId = 1; gth1.osTid = 8001;
    QVERIFY(LibgompFallbackInspector::parseGompThreadText(
        QStringLiteral("{fn = 0x401000, ts = {team = 0x7f100000, team_id = 0, level = 1, active_level = 1}, place = 0}"),
        &gth1));
    GompThreadRecord gth2;
    gth2.debuggerThreadId = 2; gth2.osTid = 8002;
    QVERIFY(LibgompFallbackInspector::parseGompThreadText(
        QStringLiteral("{fn = 0x401200, ts = {team = 0x7f200000, team_id = 0, level = 2, active_level = 2}, place = 1}"),
        &gth2));
    probe.threads = {gth1, gth2};

    gridlock::ui::OpenMpInspectorWidget ompUi;
    ompUi.updateFromLibgompFallback(probe);
    auto* badge = ompUi.findChild<QLabel*>(QStringLiteral("openMpStatusBadge"));
    QVERIFY(badge != nullptr);
    QVERIFY2(badge->text().contains(QStringLiteral("libgomp Fallback")), qPrintable(badge->text()));
    QCOMPARE(ompUi.regionTreeWidget()->topLevelItemCount(), 1);
    QTreeWidgetItem* outerItem = ompUi.regionTreeWidget()->topLevelItem(0)->child(0);
    QCOMPARE(outerItem->childCount(), 2);  // 1 direct thread + 1 nested libgomp team
    QVERIFY(outerItem->child(1)->text(0).contains(QStringLiteral("Nested Team")));
    QVERIFY(ompUi.icvTableWidget()->rowCount() >= 6);

    // 2. VariablesDockWidget unpacks .omp_data_i / .omp_data_s / .omp_data_o into top-level tagged rows.
    gridlock::VariablesDockWidget varsDock;
    varsDock.resize(560, 320);
    varsDock.show();
    QApplication::processEvents();

    QJsonArray ompLocals;
    ompLocals.append(QJsonObject{
        {QStringLiteral("name"), QStringLiteral(".omp_data_i")},
        {QStringLiteral("type"), QStringLiteral("struct .omp_data_s.0 *")},
        {QStringLiteral("children"), QJsonArray{
            QJsonObject{{QStringLiteral("name"), QStringLiteral("mesh")},
                        {QStringLiteral("type"), QStringLiteral("double *")},
                        {QStringLiteral("value"), QStringLiteral("0x55551000")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("dt")},
                        {QStringLiteral("type"), QStringLiteral("double")},
                        {QStringLiteral("value"), QStringLiteral("0.01")}}
        }}
    });
    ompLocals.append(QJsonObject{
        {QStringLiteral("name"), QStringLiteral(".omp_data_s")},
        {QStringLiteral("type"), QStringLiteral("struct .omp_data_s.1")},
        {QStringLiteral("value"), QStringLiteral("{steps = 100}")}
    });
    ompLocals.append(QJsonObject{
        {QStringLiteral("name"), QStringLiteral(".omp_data_o")},
        {QStringLiteral("type"), QStringLiteral("struct .omp_data_o.0")},
        {QStringLiteral("value"), QStringLiteral("{err_norm = 0.002}")}
    });
    ompLocals.append(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("k")},
        {QStringLiteral("type"), QStringLiteral("int")},
        {QStringLiteral("value"), QStringLiteral("4")}
    });
    ompLocals.append(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("tls_scratch")},
        {QStringLiteral("type"), QStringLiteral("thread_local float")},
        {QStringLiteral("value"), QStringLiteral("1.25")}
    });

    QVERIFY(varsDock.applyLocalsForRank(0, ompLocals));
    auto* vModel = varsDock.variableModel();
    QVERIFY(vModel != nullptr);
    QCOMPARE(vModel->rowCount(), 6);

    QHash<QString, QString> col2ByName;
    for (int r = 0; r < vModel->rowCount(); ++r) {
        const QString nm = vModel->data(vModel->index(r, 0), Qt::DisplayRole).toString();
        col2ByName.insert(nm, vModel->data(vModel->index(r, 2), Qt::DisplayRole).toString());
    }
    QVERIFY2(col2ByName.value(QStringLiteral("mesh")).contains(QStringLiteral("[shared]")), qPrintable(col2ByName.value(QStringLiteral("mesh"))));
    QVERIFY2(col2ByName.value(QStringLiteral("dt")).contains(QStringLiteral("[firstprivate]")), qPrintable(col2ByName.value(QStringLiteral("dt"))));
    QVERIFY2(col2ByName.value(QStringLiteral("steps")).contains(QStringLiteral("[firstprivate]")), qPrintable(col2ByName.value(QStringLiteral("steps"))));
    QVERIFY2(col2ByName.value(QStringLiteral("err_norm")).contains(QStringLiteral("[shared]")), qPrintable(col2ByName.value(QStringLiteral("err_norm"))));
    QVERIFY2(col2ByName.value(QStringLiteral("k")).contains(QStringLiteral("[private]")), qPrintable(col2ByName.value(QStringLiteral("k"))));
    QVERIFY2(col2ByName.value(QStringLiteral("tls_scratch")).contains(QStringLiteral("[threadprivate]")), qPrintable(col2ByName.value(QStringLiteral("tls_scratch"))));

    // Verify VariablesDockWidget search filter matches sharing tags cleanly.
    auto* searchEdit = varsDock.findChild<QLineEdit*>(QStringLiteral("variableSearchEdit"));
    auto* treeView = varsDock.findChild<QTreeView*>();
    QVERIFY(searchEdit && treeView && treeView->model());
    searchEdit->setText(QStringLiteral("threadprivate"));
    QApplication::processEvents();
    QCOMPARE(treeView->model()->rowCount(), 1);
    searchEdit->setText(QStringLiteral("firstprivate"));
    QApplication::processEvents();
    QCOMPARE(treeView->model()->rowCount(), 2);
    searchEdit->clear();
    QApplication::processEvents();
    QCOMPARE(treeView->model()->rowCount(), 6);

    // 3. CallStackDockWidget Hide OMP folds __kmpc_fork_call, GOMP_parallel, and gomp_thread_start.
    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
        return f;
    };
    const QVector<StackFrameEntry> frames = {
        mkFrame(0, QStringLiteral("subtile._omp_fn.1"), QStringLiteral("/src/tile.cpp"), 70, 0x401200ULL),
        mkFrame(1, QStringLiteral("gomp_thread_start (xdata=0x7fff10)"), QStringLiteral("team.c"), 129, 0x7f0100ULL),
        mkFrame(2, QStringLiteral("GOMP_parallel"), QStringLiteral("parallel.c"), 170, 0x7f0200ULL),
        mkFrame(3, QStringLiteral("__kmpc_fork_call"), QStringLiteral("kmp_csupport.cpp"), 312, 0x7f0300ULL),
        mkFrame(4, QStringLiteral("main"), QStringLiteral("/src/tile.cpp"), 18, 0x401000ULL),
    };

    gridlock::ui::CallStackDockWidget csDock;
    csDock.setStackFrames(frames, 0);
    csDock.updateParallelRankStack(0, frames);
    auto* tbl = csDock.findChild<QTableWidget*>(QStringLiteral("callStackTable"));
    auto* hideOmpCheck = csDock.findChild<QCheckBox*>(QStringLiteral("callStackCollapseOmpCheck"));
    QVERIFY(tbl && hideOmpCheck);
    QCOMPARE(tbl->rowCount(), 5);

    QSignalSpy frameSpy(&csDock, &gridlock::ui::CallStackDockWidget::frameActivated);
    hideOmpCheck->setChecked(true);
    QApplication::processEvents();
    QCOMPARE(tbl->rowCount(), 3);
    QVERIFY2(tbl->item(1, 1)->text().contains(QStringLiteral("3 OpenMP runtime frames collapsed")),
             qPrintable(tbl->item(1, 1)->text()));
    // Clicking the folded runtime summary row must not emit a bogus source jump.
    csDock.selectFrameRow(1);
    QCOMPARE(frameSpy.size(), 0);

    // Merged Parallel Stack mode also respects Hide OMP.
    csDock.setMergedMode(true);
    QVERIFY(csDock.mergedTreeWidget()->topLevelItemCount() == 1);
    QTreeWidgetItem* mergedRoot = csDock.mergedTreeWidget()->topLevelItem(0);
    QCOMPARE(mergedRoot->text(0), QStringLiteral("main"));
    QVERIFY2(mergedRoot->childCount() == 1 &&
                 mergedRoot->child(0)->text(0).contains(QStringLiteral("3 OpenMP runtime frames collapsed")),
             qPrintable(mergedRoot->childCount() > 0 ? mergedRoot->child(0)->text(0) : QStringLiteral("<none>")));

    hideOmpCheck->setChecked(false);
    QApplication::processEvents();
    QCOMPARE(tbl->rowCount(), 5);
    QCOMPARE(tbl->item(1, 1)->text(), QStringLiteral("gomp_thread_start (xdata=0x7fff10)"));
}

void TestMainWindowUI::testOpenMpStragglerJumpAndDeadlockDetection() {
    using namespace gridlock::core::hpc;

    gridlock::ui::OpenMpInspectorWidget ompUi;
    ompUi.resize(960, 480);
    ompUi.show();
    QApplication::processEvents();

    auto* stragglerBtn = ompUi.jumpStragglerButton();
    auto* banner = ompUi.findChild<QFrame*>(QStringLiteral("openMpDeadlockBanner"));
    auto* bannerLbl = ompUi.deadlockBannerLabel();
    auto* bannerJumpBtn = ompUi.findChild<QPushButton*>(QStringLiteral("openMpDeadlockJumpBtn"));
    QVERIFY(stragglerBtn && banner && bannerLbl && bannerJumpBtn);
    QVERIFY(!stragglerBtn->isEnabled());
    QVERIFY(banner->isHidden());

    // 1. Barrier straggler detection: 3 threads at GOMP_barrier / __kmpc_barrier vs. 1 straggler in user code.
    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
        StackFrameEntry f;
        f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
        return f;
    };
    ThreadEntry t1; t1.threadId = 1; t1.name = QStringLiteral("Thread 1 (LWP 7101)");
    ThreadEntry t2; t2.threadId = 2; t2.name = QStringLiteral("Thread 2 (LWP 7102)");
    ThreadEntry t3; t3.threadId = 3; t3.name = QStringLiteral("Thread 3 (LWP 7103)");
    ThreadEntry t4; t4.threadId = 4; t4.name = QStringLiteral("Thread 4 (LWP 7104)");

    QHash<int, QVector<StackFrameEntry>> stacks;
    stacks[1] = {
        mkFrame(0, QStringLiteral("GOMP_barrier"), QStringLiteral("barrier.c"), 41, 0x7f1000ULL),
        mkFrame(1, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("/src/stencil.cpp"), 64, 0x401200ULL),
    };
    stacks[2] = {
        mkFrame(0, QStringLiteral("__kmpc_barrier"), QStringLiteral("kmp_barrier.cpp"), 120, 0x7f1040ULL),
        mkFrame(1, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("/src/stencil.cpp"), 64, 0x401200ULL),
    };
    stacks[3] = {
        mkFrame(0, QStringLiteral("heavy_cell_solver"), QStringLiteral("/src/stencil.cpp"), 88, 0x402180ULL),
        mkFrame(1, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("/src/stencil.cpp"), 58, 0x401180ULL),
    };
    stacks[4] = {
        mkFrame(0, QStringLiteral("gomp_team_barrier_wait_end"), QStringLiteral("bar.c"), 92, 0x7f1080ULL),
        mkFrame(1, QStringLiteral("stencil_omp._omp_fn.0"), QStringLiteral("/src/stencil.cpp"), 64, 0x401200ULL),
    };

    ompUi.updateFromDebuggerThreads({t1, t2, t3, t4}, stacks, true);
    QApplication::processEvents();
    QVERIFY(stragglerBtn->isEnabled());
    QVERIFY(banner->isHidden());
    QCOMPARE(ompUi.concurrencyReport().stragglers.size(), 1);
    QTreeWidgetItem* teamItem = ompUi.regionTreeWidget()->topLevelItem(0)->child(0);
    QVERIFY2(teamItem->text(2).contains(QStringLiteral("STRAGGLER")), qPrintable(teamItem->text(2)));
    QVERIFY2(teamItem->child(2)->text(2).contains(QStringLiteral("STRAGGLER")), qPrintable(teamItem->child(2)->text(2)));

    QSignalSpy stragglerSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::jumpToStragglerRequested);
    QSignalSpy focusSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::focusThreadRequested);
    stragglerBtn->click();
    QCOMPARE(stragglerSpy.size(), 1);
    QCOMPARE(focusSpy.size(), 1);
    const QList<QVariant> jumpArgs = stragglerSpy.takeFirst();
    QCOMPARE(jumpArgs.at(0).toInt(), 3);
    QCOMPARE(jumpArgs.at(1).toString(), QStringLiteral("/src/stencil.cpp"));
    QCOMPARE(jumpArgs.at(2).toInt(), 88);
    QCOMPARE(jumpArgs.at(3).toULongLong(), 0x402180ULL);
    focusSpy.clear();

    // 2. AB-BA omp_lock_t + omp_nest_lock_t cycle banner & deadlock focus button.
    const QByteArray abbaJson = R"({
      "api_version": 201811,
      "regions": [{
        "id": 1, "name": "update._omp_fn.0", "location": "locks.cpp:30",
        "teams": [{
          "team_id": 12, "parallel_level": 1,
          "threads": [
            {"debugger_tid": 1, "os_tid": 8101, "omp_thread_num": 0, "is_master": true, "function": "swap_nodes", "file": "/src/locks.cpp", "line": 44, "address": "0x404100"},
            {"debugger_tid": 2, "os_tid": 8102, "omp_thread_num": 1, "is_master": false, "function": "swap_nodes", "file": "/src/locks.cpp", "line": 56, "address": "0x404160"}
          ]
        }]
      }],
      "locks": [
        {"id": "0x700100", "name": "omp_lock_t lockA", "kind": "lock", "owner_tid": 1, "waiting_tids": [2]},
        {"id": "0x700140", "name": "omp_nest_lock_t lockB", "kind": "nest_lock", "owner_tid": 2, "waiting_tids": [1]}
      ]
    })";
    QSignalSpy dlSpy(&ompUi, &gridlock::ui::OpenMpInspectorWidget::openMpDeadlockDetected);
    ompUi.displaySnapshot(OmpdInspector::parseStructuredOmpdJson(abbaJson, true));
    QApplication::processEvents();
    QVERIFY(!banner->isHidden());
    QVERIFY2(bannerLbl->text().contains(QStringLiteral("AB-BA")), qPrintable(bannerLbl->text()));
    QCOMPARE(dlSpy.size(), 1);
    bannerJumpBtn->click();
    QCOMPARE(focusSpy.size(), 1);
    QCOMPARE(focusSpy.takeFirst().at(0).toInt(), 1);

    // 3. Barrier inside #pragma omp critical stall banner.
    const QByteArray critJson = R"JSON({
      "api_version": 201811,
      "regions": [{
        "id": 1, "name": "accum._omp_fn.0", "location": "crit.cpp:15",
        "teams": [{
          "team_id": 14, "parallel_level": 1,
          "threads": [
            {"debugger_tid": 1, "os_tid": 8201, "omp_thread_num": 0, "is_master": true, "barrier": "explicit barrier", "function": "accum._omp_fn.0", "file": "/src/crit.cpp", "line": 22, "address": "0x405100"},
            {"debugger_tid": 2, "os_tid": 8202, "omp_thread_num": 1, "is_master": false, "barrier": "", "function": "accum._omp_fn.0", "file": "/src/crit.cpp", "line": 19, "address": "0x4050c0"}
          ]
        }]
      }],
      "locks": [
        {"id": "critical:sum", "name": "#pragma omp critical(sum)", "kind": "critical", "owner_tid": 1, "waiting_tids": [2]}
      ]
    })JSON";
    ompUi.displaySnapshot(OmpdInspector::parseStructuredOmpdJson(critJson, true));
    QApplication::processEvents();
    QVERIFY(!banner->isHidden());
    QVERIFY2(bannerLbl->text().contains(QStringLiteral("critical(sum)")), qPrintable(bannerLbl->text()));

    ompUi.clearInspector();
    QVERIFY(!stragglerBtn->isEnabled());
    QVERIFY(banner->isHidden());
}

void TestMainWindowUI::testOpenMpTaskDependGraphAndCpuNumaAffinity() {
    using namespace gridlock::core::hpc;

    const QByteArray depTaskJson = R"JSON({
      "api_version": 201811,
      "status": "libompd active",
      "regions": [{
        "id": 1, "name": "dag_wavefront._omp_fn.0", "location": "wavefront.cpp:42",
        "teams": [{
          "team_id": 21, "parallel_level": 1,
          "threads": [
            {"debugger_tid": 1, "os_tid": 9101, "omp_thread_num": 0, "is_master": true, "barrier": "", "function": "dag_wavefront._omp_fn.0", "file": "/src/wavefront.cpp", "line": 48, "address": "0x406100"},
            {"debugger_tid": 2, "os_tid": 9102, "omp_thread_num": 1, "is_master": false, "barrier": "", "function": "dag_wavefront._omp_fn.0", "file": "/src/wavefront.cpp", "line": 52, "address": "0x406140"},
            {"debugger_tid": 3, "os_tid": 9103, "omp_thread_num": 2, "is_master": false, "barrier": "", "function": "dag_wavefront._omp_fn.0", "file": "/src/wavefront.cpp", "line": 54, "address": "0x406180"},
            {"debugger_tid": 4, "os_tid": 9104, "omp_thread_num": 3, "is_master": false, "barrier": "", "function": "dag_wavefront._omp_fn.0", "file": "/src/wavefront.cpp", "line": 56, "address": "0x4061c0"}
          ]
        }]
      }],
      "tasks": [
        {
          "task_id": 10, "omp_thread_num": 0, "team_id": 21, "state": "executing", "label": "produce_A",
          "tied": true, "final": false,
          "depends": [{"kind": "out", "address": "0x70010000", "expr": "A[0]"}]
        },
        {
          "task_id": 11, "parent_task_id": 10, "omp_thread_num": 1, "team_id": 21, "state": "suspended", "label": "transform_AB",
          "untied": true, "final": false,
          "depends": [
            {"kind": "in", "address": "0x70010000", "expr": "A[0]", "satisfied": false},
            {"kind": "out", "address": "0x70020000", "expr": "B[0]", "satisfied": false}
          ]
        },
        {
          "task_id": 12, "parent_task_id": 10, "omp_thread_num": -1, "team_id": 21, "state": "queued", "label": "finalize_B",
          "tied": true, "final": true,
          "depends": [
            {"kind": "inout", "address": "0x70020000", "expr": "B[0]", "satisfied": false}
          ]
        },
        {
          "task_id": 13, "omp_thread_num": -1, "team_id": 21, "state": "queued", "label": "audit_A",
          "untied": true, "final": false,
          "depends": [
            {"kind": "in", "address": "0x70010000", "expr": "A[0]", "satisfied": true}
          ]
        }
      ]
    })JSON";

    gridlock::ui::OpenMpInspectorWidget ompUi;
    ompUi.resize(1024, 540);
    ompUi.show();
    ompUi.displaySnapshot(OmpdInspector::parseStructuredOmpdJson(depTaskJson, true));
    QApplication::processEvents();

    auto* taskWidget = ompUi.taskWidget();
    QVERIFY(taskWidget != nullptr);
    auto* taskTree = taskWidget->taskTreeWidget();
    auto* stateFilter = taskWidget->stateFilterCombo();
    auto* graphView = taskWidget->graphView();
    auto* graphToggle = taskWidget->graphToggleButton();
    auto* summaryLbl = taskWidget->summaryLabel();
    QVERIFY(taskTree && stateFilter && graphView && graphToggle && summaryLbl);

    // 1. Verify summary counts, parent-child hierarchy, flags, and unmet depend() blockers.
    const auto& gSum = taskWidget->graphSummary();
    QCOMPARE(gSum.activeCount, 1);
    QCOMPARE(gSum.suspendedCount, 1);
    QCOMPARE(gSum.queuedCount, 2);
    QCOMPARE(gSum.parentEdges.size(), 2);
    QCOMPARE(gSum.blockedTaskCount, 2);
    QCOMPARE(gSum.unmetBlockerEdgeCount, 2);
    QVERIFY2(summaryLbl->text().contains(QStringLiteral("1 active | 1 suspended | 2 queued | 2 unmet dep(s)")),
             qPrintable(summaryLbl->text()));

    // Parent task #10 has child tasks #11 and #12 nested underneath; sibling #13 is top-level.
    QCOMPARE(taskTree->topLevelItemCount(), 2);
    QTreeWidgetItem* t10 = taskTree->topLevelItem(0);
    QVERIFY2(t10->text(0).contains(QStringLiteral("Task #10")) && t10->text(0).contains(QStringLiteral("[tied]")),
             qPrintable(t10->text(0)));
    QCOMPARE(t10->childCount(), 2);
    QTreeWidgetItem* t11 = t10->child(0);
    QTreeWidgetItem* t12 = t10->child(1);
    QVERIFY2(t11->text(0).contains(QStringLiteral("[untied]")), qPrintable(t11->text(0)));
    QVERIFY2(t11->text(2).contains(QStringLiteral("BLOCKED by #10")), qPrintable(t11->text(2)));
    QVERIFY2(t12->text(0).contains(QStringLiteral("[tied, final]")), qPrintable(t12->text(0)));
    QVERIFY2(t12->text(2).contains(QStringLiteral("depend(inout:B[0])")) &&
                 t12->text(2).contains(QStringLiteral("BLOCKED by #11")),
             qPrintable(t12->text(2)));

    // 2. Verify state filter (`Blocked`, `Queued`, `All Tasks`) and compact DAG graph rendering/toggle.
    stateFilter->setCurrentIndex(stateFilter->findText(QStringLiteral("Blocked")));
    QApplication::processEvents();
    QCOMPARE(taskTree->topLevelItemCount(), 2);  // #11 and #12 promoted to top-level while #10 is filtered out

    stateFilter->setCurrentIndex(stateFilter->findText(QStringLiteral("All Tasks")));
    QApplication::processEvents();
    QCOMPARE(taskTree->topLevelItemCount(), 2);

    QVERIFY(!graphView->isHidden());
    const QPixmap dagPix = graphView->grab();
    QVERIFY(!dagPix.isNull() && graphView->renderedNodeCount() == 4);
    graphToggle->setChecked(false);
    QApplication::processEvents();
    QVERIFY(graphView->isHidden());
    graphToggle->setChecked(true);
    QApplication::processEvents();
    QVERIFY(!graphView->isHidden());

    // 3. Verify CPU / NUMA pinning column highlights pinned, oversubscribed, and cross-NUMA migrated threads.
    NumaTopology topo;
    topo.nodeCount = 2;
    topo.totalLogicalCpus = 8;
    for (int c = 0; c < 4; ++c) { topo.cpuToNode.insert(c, 0); topo.onlineCpus.append(c); }
    for (int c = 4; c < 8; ++c) { topo.cpuToNode.insert(c, 1); topo.onlineCpus.append(c); }

    auto mkSample = [](int dbgTid, qint64 osTid, int ompNum, int cpu, const QVector<int>& allowed) {
        ThreadAffinityInfo info;
        info.debuggerThreadId = dbgTid;
        info.osTid = osTid;
        info.ompThreadNum = ompNum;
        info.activeCpu = cpu;
        info.allowedCpus = allowed;
        return info;
    };
    QHash<qint64, int> prevCpu;
    prevCpu.insert(9104, 1);  // NUMA 0 -> NUMA 1 migration
    const AffinityReport affReport = ThreadAffinityProbe::analyzeAffinity(
        {
            mkSample(1, 9101, 0, 0, {0}),
            mkSample(2, 9102, 1, 2, {2}),
            mkSample(3, 9103, 2, 2, {2}),
            mkSample(4, 9104, 3, 5, {0, 1, 2, 3, 4, 5, 6, 7}),
        },
        topo, prevCpu);
    ompUi.setAffinityReport(affReport);
    QApplication::processEvents();

    QTreeWidget* regTree = ompUi.regionTreeWidget();
    QVERIFY(regTree && regTree->columnCount() == 5);
    QTreeWidgetItem* teamItem = regTree->topLevelItem(0)->child(0);
    QVERIFY2(teamItem->text(4).contains(QStringLiteral("2 OVERSUBSCRIBED")), qPrintable(teamItem->text(4)));
    QVERIFY2(teamItem->child(0)->text(4).contains(QStringLiteral("CPU 0 / NUMA 0 (pinned)")),
             qPrintable(teamItem->child(0)->text(4)));
    QVERIFY2(teamItem->child(1)->text(4).contains(QStringLiteral("OVERSUBSCRIBED x2")),
             qPrintable(teamItem->child(1)->text(4)));
    QVERIFY2(teamItem->child(3)->text(4).contains(QStringLiteral("CROSS-NUMA MIGRATED 1->5")),
             qPrintable(teamItem->child(3)->text(4)));

    ompUi.clearInspector();
    QCOMPARE(taskTree->topLevelItemCount(), 0);
    QVERIFY(graphView->isHidden());
    QVERIFY(!ompUi.affinityReport().hasAffinityData);
}

void TestMainWindowUI::testMpiRmaEpochsAndPersistentRequestAudit() {
    using namespace gridlock::core::mpi;
    using namespace gridlock::ui;

    MpiDiagnosticsWidget diag;
    diag.resize(920, 320);
    diag.show();
    QApplication::processEvents();

    auto* rmaBtn = diag.findChild<QPushButton*>(QStringLiteral("mpiModeRmaBtn"));
    QVERIFY(rmaBtn != nullptr);
    QVERIFY(rmaBtn->focusPolicy() != Qt::NoFocus);
    rmaBtn->click();
    QApplication::processEvents();
    QCOMPARE(diag.activeSubView(), MpiDiagnosticsWidget::DiagnosticsSubView::RmaAndRequests);

    MpiRmaTracker tracker;
    constexpr uint64_t kWin = 0x66001000ULL;
    tracker.recordWindowCreate(0, kWin, MpiWinCreateKind::Allocate, 4096, 8,
                               QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("win#halo"));
    tracker.recordWindowCreate(1, kWin, MpiWinCreateKind::Allocate, 4096, 8,
                               QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("win#halo"));
    tracker.recordWindowEpoch(0, kWin, MpiRmaEpochKind::Lock, true, 2, false);
    tracker.recordWindowEpoch(1, kWin, MpiRmaEpochKind::Lock, true, 2, false);
    tracker.recordRmaOp(0, kWin, MpiRmaOpKind::Put, 2, 0, 64, QStringLiteral("put_a"));
    tracker.recordRmaOp(1, kWin, MpiRmaOpKind::Put, 2, 16, 64, QStringLiteral("put_b"));

    constexpr uint64_t kPsend = 0x7fff9000ULL;
    tracker.recordPersistentInit(0, kPsend, MpiPersistentKind::PartitionedSend, 1, 77, 2048, 4);
    tracker.recordPersistentStart(0, kPsend);
    tracker.recordPersistentStart(0, kPsend);  // Double-start!

    const MpiRmaAuditReport report = tracker.buildReport();
    diag.updateRmaReport(report);
    QApplication::processEvents();

    MpiRmaAuditWidget* rmaUi = diag.rmaAuditWidget();
    QVERIFY(rmaUi != nullptr);
    QCOMPARE(rmaUi->windowRowCount(), 2);
    QCOMPARE(rmaUi->persistentRowCount(), 1);
    QVERIFY2(rmaUi->findingRowCount() >= 3,
             qPrintable(QStringLiteral("Expected MissingWinFlush + ConflictingConcurrentPut + PersistentDoubleStart, got %1")
                            .arg(rmaUi->findingRowCount())));

    int jumpedRank = -1;
    QObject::connect(&diag, &MpiDiagnosticsWidget::jumpToFrameRequested, &diag,
                     [&](int r) { jumpedRank = r; });
    emit rmaUi->findingsTable()->cellActivated(0, 0);
    QCOMPARE(jumpedRank, 0);

    // Filter narrows tables cleanly.
    rmaUi->setFilterText(QStringLiteral("Double-Start"));
    int visibleFindings = 0;
    for (int r = 0; r < rmaUi->findingsTable()->rowCount(); ++r) {
        if (!rmaUi->findingsTable()->isRowHidden(r)) ++visibleFindings;
    }
    QCOMPARE(visibleFindings, 1);

    diag.clear();
    QCOMPARE(rmaUi->windowRowCount(), 0);
    QCOMPARE(rmaUi->persistentRowCount(), 0);
    QCOMPARE(rmaUi->findingRowCount(), 0);
}

void TestMainWindowUI::testMpiDeterministicReplayControlsAndPersistence() {
    using namespace gridlock::core;
    using namespace gridlock::core::mpi;
    using namespace gridlock::ui;

    // 1. MpiDiagnosticsWidget replay mode selector updates and emits replayModeChanged.
    MpiDiagnosticsWidget diag;
    diag.resize(920, 320);
    diag.show();
    QApplication::processEvents();

    auto* diagCombo = diag.findChild<QComboBox*>(QStringLiteral("mpiReplayModeCombo"));
    QVERIFY(diagCombo != nullptr);
    QCOMPARE(diag.replayMode(), MpiReplayMode::Off);

    MpiReplayMode observed = MpiReplayMode::Off;
    QObject::connect(&diag, &MpiDiagnosticsWidget::replayModeChanged, &diag,
                     [&](MpiReplayMode m) { observed = m; });
    diagCombo->setCurrentIndex(1);  // Record
    QCOMPARE(diag.replayMode(), MpiReplayMode::Record);
    QCOMPARE(observed, MpiReplayMode::Record);
    diagCombo->setCurrentIndex(2);  // Replay
    QCOMPARE(diag.replayMode(), MpiReplayMode::Replay);
    QCOMPARE(observed, MpiReplayMode::Replay);

    // 2. LaunchConfigDialog wildcard replay selector auto-enables PMPI sidecar and persists.
    QTemporaryDir wsTmp;
    QVERIFY(wsTmp.isValid());
    {
        LaunchConfigDialog dlg(wsTmp.path());
        auto* replayCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigReplayModeCombo"));
        auto* pmpiCheck = dlg.findChild<QCheckBox*>(QStringLiteral("launchConfigPmpiSidecarCheck"));
        QVERIFY(replayCombo != nullptr && pmpiCheck != nullptr);
        replayCombo->setCurrentIndex(2);  // Deterministic Replay
        QApplication::processEvents();
        QVERIFY2(pmpiCheck->isChecked(), "Selecting Replay must auto-enable PMPI sidecar");
        dlg.accept();
    }
    const LaunchConfiguration persisted = LaunchConfigManager::instance().activeConfig(wsTmp.path());
    QCOMPARE(persisted.mpiReplayMode, QStringLiteral("replay"));
    QVERIFY(persisted.enablePmpiQueueSidecar);
}

void TestMainWindowUI::testHybridMpiOmpTeamDiffAndBreakpointFilters() {
    using namespace gridlock::core::analyzers;
    using namespace gridlock::core::execution;
    using namespace gridlock::ui;

    // 1. DifferentialGrid OpenMP Team Thread comparison mode (`R0 / T0..T3`).
    DifferentialGrid grid;
    grid.setOpenMpTeamThreadMode(2, 7, 4);
    QVERIFY(grid.isOpenMpTeamThreadMode());
    grid.updateOpenMpThreadVariable(0, QStringLiteral("local_sum"), QStringLiteral("10.0"));
    grid.updateOpenMpThreadVariable(1, QStringLiteral("local_sum"), QStringLiteral("10.0"));
    grid.updateOpenMpThreadVariable(2, QStringLiteral("local_sum"), QStringLiteral("99.5"));
    grid.updateOpenMpThreadVariable(3, QStringLiteral("local_sum"), QStringLiteral("10.0"));
    QCOMPARE(grid.item(1, 0)->text(), QStringLiteral("R2 / T0"));
    QCOMPARE(grid.item(3, 0)->text(), QStringLiteral("R2 / T2"));
    grid.clearOpenMpTeamThreadMode();
    QVERIFY(!grid.isOpenMpTeamThreadMode());

    // 2. Hybrid correlation badges & violation banner in OpenMpInspectorWidget / Variables / CallStack.
    OpenMpInspectorWidget ompUi;
    ompUi.setHybridMpiContext(1, MpiThreadLevel::Funneled);
    HybridRankCorrelation rc;
    rc.mpiRank = 1;
    rc.providedThreadLevel = MpiThreadLevel::Funneled;
    rc.threads = {{1, 7, 1, 2, 3, 4, 10, QStringLiteral("MPI_Send"), QStringLiteral("halo.cpp:42")}};
    const auto hybridRep = HybridMpiOmpAnalyzer::analyze({rc});
    QCOMPARE(hybridRep.violations.size(), 1);
    ompUi.setHybridViolations(hybridRep.violations);
    QCOMPARE(ompUi.hybridViolations().size(), 1);
    QVERIFY(ompUi.deadlockBannerLabel()->text().contains(QStringLiteral("MPI_THREAD_FUNNELED")));

    const QString badge = HybridMpiOmpAnalyzer::formatCorrelationBadge(1, 7, 2, 10);
    gridlock::VariablesDockWidget varsDock;
    varsDock.setHybridContextBadge(badge);
    QCOMPARE(varsDock.hybridContextBadge(), badge);
    gridlock::ui::CallStackDockWidget stackDock;
    stackDock.setHybridContextLabel(badge);
    QCOMPARE(stackDock.hybridContextLabel(), badge);

    // 3. ConditionalBreakpointDialog OpenMP thread predicate (`tid == K`).
    ConditionalBreakpointDialog bpDlg(QStringLiteral("iter > 5"));
    QCOMPARE(bpDlg.ompThreadFilter(), -1);
    bpDlg.setOmpThreadFilter(3);
    QCOMPARE(bpDlg.ompThreadFilter(), 3);
    QCOMPARE(bpDlg.effectiveCondition(), QStringLiteral("(iter > 5) && (omp_get_thread_num() == 3)"));

    // 4. EventPointEditorDialog OpenMP trigger options.
    EventPointEditorDialog epDlg;
    auto* kindCombo = epDlg.findChild<QComboBox*>(QStringLiteral("eventPointMpiKindCombo"));
    QVERIFY(kindCombo != nullptr);
    QVERIFY(kindCombo->findData(static_cast<int>(MpiEventKind::OpenMpParallelEnter)) >= 0);
    QVERIFY(kindCombo->findData(static_cast<int>(MpiEventKind::OpenMpParallelExit)) >= 0);
    QVERIFY(kindCombo->findData(static_cast<int>(MpiEventKind::OpenMpBarrierStall)) >= 0);
    QVERIFY(kindCombo->findData(static_cast<int>(MpiEventKind::OpenMpLockContention)) >= 0);

    // 5. Unified 256-rank single-host cap enforced across toolbar spinbox, LaunchConfigDialog, and ServerRackView.
    QCOMPARE(gridlock::core::mpi::kMaxMpiRanks, 256);
    QCOMPARE(static_cast<int>(GRIDLOCK_PMPI_MAX_WORLD_RANKS), 256);
    auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800);
    if (auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"))) {
        QCOMPARE(rankSpin->minimum(), 1);
        QCOMPARE(rankSpin->maximum(), 256);
    }
    QTemporaryDir wsCapTmp;
    QVERIFY(wsCapTmp.isValid());
    LaunchConfigDialog capDlg(wsCapTmp.path());
    auto* cfgRanksSpin = capDlg.findChild<QSpinBox*>(QStringLiteral("launchConfigRanksSpin"));
    QVERIFY(cfgRanksSpin != nullptr);
    QCOMPARE(cfgRanksSpin->minimum(), 1);
    QCOMPARE(cfgRanksSpin->maximum(), 256);

    ServerRackView rack;
    rack.setSessionIdle(999);
    QCOMPARE(rack.count(), 256);
}
