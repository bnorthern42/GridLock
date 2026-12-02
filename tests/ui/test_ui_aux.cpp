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
#include "../../src/ui/dialogs/project/ProjectSettingsDialog.hpp"
#include "../../src/ui/docks/TerminalDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/widgets/explorer/FileIconProvider.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"

void TestMainWindowUI::testNavigationHistoryStringsAndBookmarks() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(); mainWindow.loadPreviewFixture();
    auto* disassemblyView = mainWindow.disassemblyView(); auto* projectExplorer = mainWindow.projectExplorerWidget();
    auto* memView = mainWindow.memView(); auto* regView = mainWindow.findChild<gridlock::ui::RegisterView*>();
    QVERIFY(disassemblyView != nullptr && projectExplorer != nullptr && memView != nullptr && regView != nullptr);
    regView->seedPreviewRegisters();
    auto* regTable = regView->findChild<QTableWidget*>(QStringLiteral("cutterRegisterTable")); auto* regSearch = regView->findChild<QLineEdit*>(QStringLiteral("registerSearchEdit"));
    QVERIFY2(regTable && regSearch && regTable->isSortingEnabled() && regTable->horizontalHeader()->sectionResizeMode(0) == QHeaderView::Interactive, "RegisterView must expose #registerSearchEdit, sorting, and Interactive header");
    const int totalRegs = regTable->rowCount(); QVERIFY(totalRegs >= 10);
    auto visRegRows = [&]() { QStringList r; for (int i = 0; i < regTable->rowCount(); ++i) if (!regTable->isRowHidden(i)) r << regTable->item(i, 0)->text(); return r; };
    regSearch->setText(QStringLiteral("rsp")); QApplication::processEvents();
    QVERIFY2(visRegRows().contains(QStringLiteral("rsp")) && visRegRows().size() == 1, qPrintable(visRegRows().join(',')));
    regSearch->clear(); QApplication::processEvents(); QCOMPARE(visRegRows().size(), totalRegs);
    regTable->sortByColumn(0, Qt::AscendingOrder); QApplication::processEvents(); const QString asc0 = regTable->item(0, 0)->text();
    regTable->sortByColumn(0, Qt::DescendingOrder); QApplication::processEvents(); const QString desc0 = regTable->item(0, 0)->text();
    QVERIFY2(asc0 != desc0 && asc0 < desc0, "Sorting RegisterView NAME asc/desc must invert row order");
    QVERIFY(mainWindow.seekToAddressOrExpression("0x00401120")); QCOMPARE(disassemblyView->currentAddress(), 0x00401120ULL);
    QVERIFY(mainWindow.seekToAddressOrExpression("0x00401149")); QCOMPARE(disassemblyView->currentAddress(), 0x00401149ULL);
    QVERIFY(mainWindow.seekToAddressOrExpression("0x00401178")); QCOMPARE(disassemblyView->currentAddress(), 0x00401178ULL);
    QVERIFY(mainWindow.canNavigateBack() && !mainWindow.canNavigateForward());
    QVERIFY(mainWindow.navigateBack()); QCOMPARE(disassemblyView->currentAddress(), 0x00401149ULL);
    QVERIFY(mainWindow.canNavigateBack() && mainWindow.canNavigateForward());
    QVERIFY(mainWindow.navigateForward()); QCOMPARE(disassemblyView->currentAddress(), 0x00401178ULL);
    QVERIFY(!mainWindow.canNavigateForward());
    projectExplorer->setStringsMode(true); QVERIFY(projectExplorer->isStringsMode() && projectExplorer->stringCount() >= 4);
    QSignalSpy spyStr(projectExplorer, &gridlock::ui::ProjectExplorerWidget::symbolAddressSelected);
    QVERIFY(projectExplorer->activateString("MPI_COMM_WORLD") && spyStr.count() == 1);
    QCOMPARE(spyStr.at(0).at(0).toULongLong(), 0x00402000ULL); QCOMPARE(memView->currentBaseAddress(), 0x00402000ULL);
    QVERIFY(mainWindow.canNavigateBack());
    disassemblyView->setSplitGraphDecompilerMode(true);
    QVERIFY(disassemblyView->seekToAddress(0x0040113dULL));
    const int initLine = disassemblyView->currentDecompilerLine();
    QVERIFY(initLine > 0 && disassemblyView->decompilerLineToAddress(initLine) == 0x0040113dULL);
    QCOMPARE(disassemblyView->addressToDecompilerLine(0x0040113dULL), initLine);
    const int loopLine = disassemblyView->addressToDecompilerLine(0x00401149ULL);
    QVERIFY(loopLine > 0 && disassemblyView->selectDecompilerLine(loopLine));
    QCOMPARE(disassemblyView->currentAddress(), 0x00401149ULL); QCOMPARE(memView->currentBaseAddress(), 0x00401149ULL);
    disassemblyView->highlightToken("argc"); QCOMPARE(disassemblyView->highlightedToken(), QStringLiteral("argc"));
    disassemblyView->setAddressComment(0x00401149ULL, " Outer loop rank check ");
    QCOMPARE(disassemblyView->addressComment(0x00401149ULL), QStringLiteral("Outer loop rank check"));
    QVERIFY(!disassemblyView->isBookmarked(0x00401149ULL) && disassemblyView->toggleBookmark(0x00401149ULL));
    QVERIFY(disassemblyView->isBookmarked(0x00401149ULL) && disassemblyView->bookmarkedAddresses().contains(0x00401149ULL));
    QVERIFY(!disassemblyView->toggleBookmark(0x00401149ULL) && !disassemblyView->isBookmarked(0x00401149ULL));
}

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
    auto* explorer = mainWindow.findChild<gridlock::ui::ProjectExplorerWidget*>();
    QVERIFY(explorer != nullptr && explorer->symbolCount() > 20 && explorer->stringCount() > 10 && mainWindow.seekToAddressOrExpression(QString("0x%1").arg(textVaddr, 0, 16)));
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
    auto* pe = mw.projectExplorerWidget(); auto* tree = pe ? pe->findChild<QTreeView*>() : nullptr; auto* targetCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector")); auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin")); auto* termDock = mw.findChild<gridlock::ui::TerminalDockWidget*>();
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
    QVERIFY2(pe->symbolCount() == 0 && pe->stringCount() == 0 && !pe->isSymbolsMode() && !pe->isStringsMode(), "Unbuilt workspace must have 0 symbols and 0 strings");
    QVERIFY2(disasm && disasm->basicBlockCount() == 0 && !disasm->decompiledPseudocode().contains(QStringLiteral("var_4h")) && !disasm->toPlainText().contains(QStringLiteral("0x00401120")), "Unbuilt workspace must clear DisassemblyView");
    for (QLabel* segLbl : navBar ? navBar->findChildren<QLabel*>() : QList<QLabel*>()) QVERIFY2(!segLbl->text().contains(QStringLiteral("0x401000")) && !segLbl->text().contains(QStringLiteral("0x401120")) && !segLbl->text().contains(QStringLiteral("0x402000")) && !segLbl->text().contains(QStringLiteral("0x404000")), qPrintable(segLbl->text()));
    cfg.saveDebuggerSettings(origDs); cfg.setWorkspace(savedRepoRoot);
}
