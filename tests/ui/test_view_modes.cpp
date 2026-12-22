/**
 * @file test_view_modes.cpp
 * @brief Offscreen Qt6 state-machine tests for `MainWindow::EditorViewMode` (`SourceOnly`,
 *        `SplitSourceAsm`, `AsmCfgOnly`, `DecompilerOnly`, `BinaryHex`), splitter ratio
 *        persistence, `Auto-Assembly Step Mode` pre-mode restoration, and mutually exclusive
 *        toolbar/menu/disassembly toggle synchronization.
 */

#include "core/binary/ElfBinaryInspector.hpp"
#include "core/hpc/analysis/RegisterCatalog.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/memory/RegisterView.hpp"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QFile>
#include <QMenuBar>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QtTest/QtTest>

using EditorViewMode = gridlock::ui::MainWindow::EditorViewMode;

class TestViewModes : public QObject {
  Q_OBJECT

 private slots:
  void testAllViewModesSplitterRatioPersistenceAndMutualExclusion() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setShowDecompilerWithSource(false);

    const QString srcPath = wsDir.filePath(QStringLiteral("solver.cpp"));
    {
      QFile f(srcPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int main() {\n  int x = 1;\n  return x;\n}\n");
    }

    gridlock::ui::MainWindow mw;
    mw.resize(1440, 900);
    mw.show();
    QApplication::processEvents();

    auto* tabMgr = mw.editorTabManager();
    auto* disasm = mw.disassemblyView();
    auto* masterSplitter = mw.findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
    auto* decompContainer = disasm ? disasm->findChild<QWidget*>(QStringLiteral("decompilerPageContainer")) : nullptr;
    auto* srcBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveSourceBtn"));
    auto* dbgBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveDebugBtn"));
    auto* binBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveBinaryBtn"));
    auto* dvSplitBtn = disasm ? disasm->findChild<QPushButton*>(QStringLiteral("cutterSplitViewBtn")) : nullptr;
    auto* dvCfgBtn = disasm ? disasm->findChild<QPushButton*>(QStringLiteral("cutterCfgToggleBtn")) : nullptr;
    auto* dvDecompBtn = disasm ? disasm->findChild<QPushButton*>(QStringLiteral("cutterDecompilerBtn")) : nullptr;
    QVERIFY(tabMgr && disasm && masterSplitter && decompContainer && srcBtn && dbgBtn && binBtn);
    QVERIFY(dvSplitBtn && dvCfgBtn && dvDecompBtn);

    QVERIFY(tabMgr->openFile(srcPath) != nullptr);
    disasm->updateDisassembly(
        QStringLiteral("0x00401120 <main+0>: push %rbp\n0x00401121 <main+1>: mov %rsp,%rbp\n0x00401124 <main+4>: ret\n"));

    auto countCheckedPersp = [&]() {
      return (srcBtn->isChecked() ? 1 : 0) + (dbgBtn->isChecked() ? 1 : 0) + (binBtn->isChecked() ? 1 : 0);
    };
    auto countCheckedDisasmBtns = [&]() {
      return (dvSplitBtn->isChecked() ? 1 : 0) + (dvCfgBtn->isChecked() ? 1 : 0) + (dvDecompBtn->isChecked() ? 1 : 0);
    };

    // 1. Even if Disassembly Split was pinned via Ctrl+Alt+D, clicking SOURCE collapses DisassemblyView 100%!
    mw.setDisassemblySplitVisible(true);
    QApplication::processEvents();
    QVERIFY(disasm->isVisible());

    srcBtn->click();
    QApplication::processEvents();
    QCOMPARE(mw.editorViewMode(), EditorViewMode::SourceOnly);
    QVERIFY(!mw.isDisassemblySplitPinned());
    QVERIFY(tabMgr->isVisible());
    QVERIFY(!disasm->isVisible());
    QCOMPARE(masterSplitter->sizes().value(1), 0);
    QCOMPARE(tabMgr->width(), masterSplitter->width());
    QCOMPARE(countCheckedPersp(), 1);
    QVERIFY(srcBtn->isChecked());

    // 2. Switching to SPLIT (SplitSourceAsm) shows both panes and persists custom splitter ratios across toggles.
    mw.setEditorViewMode(EditorViewMode::SplitSourceAsm);
    QApplication::processEvents();
    QCOMPARE(mw.editorViewMode(), EditorViewMode::SplitSourceAsm);
    QVERIFY(tabMgr->isVisible() && disasm->isVisible());
    QVERIFY(tabMgr->width() > 0 && disasm->width() > 0 &&
            tabMgr->width() >= masterSplitter->width() / 5 && disasm->width() >= masterSplitter->width() / 5);
    QCOMPARE(countCheckedPersp(), 1);
    QVERIFY(dbgBtn->isChecked());

    // Simulate user dragging MasterHorizontalSplitter to ~70% Source / 30% Assembly.
    const int totalW = std::max(800, masterSplitter->width());
    const int customLeft = (totalW * 70) / 100;
    const int customRight = totalW - customLeft;
    masterSplitter->setSizes({customLeft, customRight});
    mw.recordCurrentSplitRatio();
    QApplication::processEvents();

    // Toggle to SourceOnly -> back to SplitSourceAsm: ratio (~70/30) must be preserved!
    mw.setEditorViewMode(EditorViewMode::SourceOnly);
    QApplication::processEvents();
    QVERIFY(!disasm->isVisible());

    mw.setEditorViewMode(EditorViewMode::SplitSourceAsm);
    QApplication::processEvents();
    QVERIFY(tabMgr->isVisible() && disasm->isVisible());
    const double restoredRatio =
        static_cast<double>(tabMgr->width()) / static_cast<double>(std::max(1, tabMgr->width() + disasm->width()));
    QVERIFY2(restoredRatio > 0.60 && restoredRatio < 0.80,
             qPrintable(QStringLiteral("Expected ~0.70 split ratio, got %1").arg(restoredRatio)));

    // 3. AsmCfgOnly -> standalone CFG/Asm pane, decompiler collapsed, editor hidden, mutually exclusive toggles.
    mw.setEditorViewMode(EditorViewMode::AsmCfgOnly);
    QApplication::processEvents();
    QCOMPARE(mw.editorViewMode(), EditorViewMode::AsmCfgOnly);
    QVERIFY(!tabMgr->isVisible());
    QVERIFY(disasm->isVisible());
    QVERIFY(!decompContainer->isVisible());
    QCOMPARE(countCheckedDisasmBtns(), 1);
    QVERIFY(dvCfgBtn->isChecked());

    // 4. DecompilerOnly -> standalone pseudo-C decompiler, no orphaned empty splitters.
    mw.setEditorViewMode(EditorViewMode::DecompilerOnly);
    QApplication::processEvents();
    QCOMPARE(mw.editorViewMode(), EditorViewMode::DecompilerOnly);
    QVERIFY(!tabMgr->isVisible());
    QVERIFY(disasm->isVisible());
    QVERIFY(decompContainer->isVisible());
    QCOMPARE(countCheckedDisasmBtns(), 1);
    QVERIFY(dvDecompBtn->isChecked());

    // 5. BinaryHex -> side-by-side CFG + Decompiler split.
    mw.setEditorViewMode(EditorViewMode::BinaryHex);
    QApplication::processEvents();
    QCOMPARE(mw.editorViewMode(), EditorViewMode::BinaryHex);
    QVERIFY(!tabMgr->isVisible());
    QVERIFY(disasm->isVisible());
    QVERIFY(decompContainer->isVisible());
    QCOMPARE(countCheckedDisasmBtns(), 1);
    QVERIFY(dvSplitBtn->isChecked());
    QVERIFY(binBtn->isChecked());

    // 6. Menu checkmarks in View menu stay mutually exclusive with EditorViewMode.
    auto* actSrc = mw.findChild<QAction*>(QStringLiteral("actionViewModeSource"));
    auto* actSplit = mw.findChild<QAction*>(QStringLiteral("actionViewModeSplit"));
    auto* actAsm = mw.findChild<QAction*>(QStringLiteral("actionViewModeAsmCfg"));
    auto* actDecomp = mw.findChild<QAction*>(QStringLiteral("actionViewModeDecompiler"));
    auto* actBin = mw.findChild<QAction*>(QStringLiteral("actionViewModeBinary"));
    QVERIFY(actSrc && actSplit && actAsm && actDecomp && actBin);
    QVERIFY(actBin->isChecked() && !actSrc->isChecked());
    actSrc->trigger();
    QApplication::processEvents();
    QCOMPARE(mw.editorViewMode(), EditorViewMode::SourceOnly);
    QVERIFY(actSrc->isChecked() && !actBin->isChecked());
    QVERIFY(tabMgr->isVisible() && !disasm->isVisible());
  }

  void testAutoAssemblyStepModeSavesAndRestoresPriorViewMode() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    const QString srcPath = wsDir.filePath(QStringLiteral("main.cpp"));
    {
      QFile f(srcPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int main() {\n  int a = 1;\n  int b = 2;\n  return a + b;\n}\n");
    }

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    auto* coord = dynamic_cast<gridlock::GdbRankCoordinator*>(mw.coordinator());
    QVERIFY(coord != nullptr);
    coord->initializeMockSession(1);
    QVERIFY(mw.editorTabManager()->openFile(srcPath) != nullptr);

    // Case A: Start in SourceOnly -> step into sourceless frame -> switches to AsmCfgOnly ->
    // step back to source frame -> restores SourceOnly (assembly pane collapses!).
    mw.setEditorViewMode(EditorViewMode::SourceOnly);
    QApplication::processEvents();
    QVERIFY(mw.editorTabManager()->isVisible() && !mw.disassemblyView()->isVisible());

    gridlock::RankState sourcelessStop;
    sourcelessStop.rankId = 0;
    sourcelessStop.setExecutionState(gridlock::RankExecutionState::Stopped);
    sourcelessStop.currentFile.clear();
    sourcelessStop.currentLine = 0;
    sourcelessStop.currentFunction = QStringLiteral("__GI___libc_write");
    sourcelessStop.registers.insert(16, QStringLiteral("0x00401180"));
    sourcelessStop.disassemblyText = QStringLiteral("0x00401180 <__GI___libc_write+0>: syscall\n");
    emit coord->rankStateChanged(0, sourcelessStop);
    QApplication::processEvents();

    QVERIFY(mw.isAssemblyStepMode());
    QCOMPARE(mw.editorViewMode(), EditorViewMode::AsmCfgOnly);
    QVERIFY(mw.disassemblyView()->isVisible());

    gridlock::RankState sourceStop;
    sourceStop.rankId = 0;
    sourceStop.setExecutionState(gridlock::RankExecutionState::Stopped);
    sourceStop.currentFile = srcPath;
    sourceStop.currentLine = 3;
    sourceStop.currentFunction = QStringLiteral("main");
    sourceStop.registers.insert(16, QStringLiteral("0x00401124"));
    emit coord->rankStateChanged(0, sourceStop);
    QApplication::processEvents();

    QVERIFY(!mw.isAssemblyStepMode());
    QCOMPARE(mw.editorViewMode(), EditorViewMode::SourceOnly);
    QVERIFY(mw.editorTabManager()->isVisible());
    QVERIFY(!mw.disassemblyView()->isVisible());

    // Case B: Start in SplitSourceAsm -> sourceless frame -> back to source -> restores SplitSourceAsm!
    mw.setEditorViewMode(EditorViewMode::SplitSourceAsm);
    QApplication::processEvents();
    QVERIFY(mw.editorTabManager()->isVisible() && mw.disassemblyView()->isVisible());

    emit coord->rankStateChanged(0, sourcelessStop);
    QApplication::processEvents();
    QVERIFY(mw.isAssemblyStepMode());

    emit coord->rankStateChanged(0, sourceStop);
    QApplication::processEvents();
    QVERIFY(!mw.isAssemblyStepMode());
    QCOMPARE(mw.editorViewMode(), EditorViewMode::SplitSourceAsm);
    QVERIFY(mw.editorTabManager()->isVisible() && mw.disassemblyView()->isVisible());
  }

  void testThreeNonOverlappingPerspectivesAndMpiDockAccess() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    auto* srcBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveSourceBtn"));
    auto* dbgBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveDebugBtn"));
    auto* binBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveBinaryBtn"));
    auto* mpiBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveMpiBtn"));

    QVERIFY(srcBtn != nullptr);
    QVERIFY(dbgBtn != nullptr);
    QVERIFY(binBtn != nullptr);
    QVERIFY2(mpiBtn == nullptr, "Redundant #perspectiveMpiBtn must be removed from top perspective bar");

    srcBtn->click();
    QApplication::processEvents();
    QVERIFY(srcBtn->isChecked() && !dbgBtn->isChecked() && !binBtn->isChecked());

    dbgBtn->click();
    QApplication::processEvents();
    QVERIFY(!srcBtn->isChecked() && dbgBtn->isChecked() && !binBtn->isChecked());

    binBtn->click();
    QApplication::processEvents();
    QVERIFY(!srcBtn->isChecked() && !dbgBtn->isChecked() && binBtn->isChecked());

    // MPI docks remain directly accessible via dock tabs & View menu!
    QVERIFY(mw.findChild<QDockWidget*>(QStringLiteral("ServerRackDock")) != nullptr);
    QVERIFY(mw.mpiDiagnosticsWidget() != nullptr);
  }

  void testFreshStartupInSourceModeSuppressesRestoredDisassemblyBleedThrough() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setShowDecompilerWithSource(false);

    // Phase 1: Capture a persisted MainWindow state + MasterHorizontalSplitter where
    // DisassemblyView previously had non-zero width (~50/50 split), while Perspective_v9 = Source.
    {
      gridlock::ui::MainWindow seedMw;
      seedMw.resize(1440, 900);
      seedMw.show();
      QApplication::processEvents();
      seedMw.setEditorViewMode(EditorViewMode::SplitSourceAsm);
      QApplication::processEvents();

      auto* seedSplitter =
          seedMw.findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
      QVERIFY(seedSplitter != nullptr);
      seedSplitter->setSizes({720, 720});
      QApplication::processEvents();

      QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(),
                         QSettings::IniFormat);
      settings.setValue(QStringLiteral("MainWindow/Geometry_v9"), seedMw.saveGeometry());
      settings.setValue(QStringLiteral("MainWindow/State_v9"), seedMw.saveState());
      settings.setValue(QStringLiteral("MainWindow/Perspective_v9"), QStringLiteral("Source"));
      settings.setValue(QStringLiteral("MainWindow/DisassemblySplitPinned_v9"), false);
      settings.setValue(QStringLiteral("MainWindow/Splitter_v9_MasterHorizontalSplitter"),
                        seedSplitter->saveState());
      settings.sync();
    }

    // Phase 2: Fresh MainWindow startup defaulting to SOURCE must NOT bleed DisassemblyView!
    gridlock::ui::MainWindow freshMw;
    freshMw.show();
    QVERIFY(QTest::qWaitForWindowExposed(&freshMw));
    QApplication::processEvents();

    auto* tabMgr = freshMw.editorTabManager();
    auto* disasm = freshMw.disassemblyView();
    auto* masterSplitter =
        freshMw.findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
    auto* srcBtn = freshMw.findChild<QPushButton*>(QStringLiteral("perspectiveSourceBtn"));
    QVERIFY(tabMgr && disasm && masterSplitter && srcBtn);

    QCOMPARE(freshMw.editorViewMode(), EditorViewMode::SourceOnly);
    QVERIFY(srcBtn->isChecked());
    QVERIFY(tabMgr->isVisible());
    QVERIFY2(!disasm->isVisible(),
             "DisassemblyView must remain hidden on fresh startup in SOURCE (SourceOnly) mode");
    QCOMPARE(masterSplitter->sizes().value(1), 0);
    QCOMPARE(tabMgr->width(), masterSplitter->width());
  }

  void testAssemblyTargetAutoFocusRegistersMemViewAndCustomLayoutLock() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    // 1. TreeSitterService classifies .s, .S, and .asm files as Assembly.
    using gridlock::services::editor::EditorLanguage;
    using gridlock::services::editor::TreeSitterService;
    QCOMPARE(TreeSitterService::detect_from_filename("kernel.s"), EditorLanguage::Assembly);
    QCOMPARE(TreeSitterService::detect_from_filename("boot.S"), EditorLanguage::Assembly);
    QCOMPARE(TreeSitterService::detect_from_filename("vector.asm"), EditorLanguage::Assembly);

    const QString asmPath = wsDir.filePath(QStringLiteral("kernel.s"));
    {
      QFile f(asmPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(".globl main\nmain:\n  push %rbp\n  mov %rsp, %rbp\n  ret\n");
    }

    gridlock::ui::MainWindow mw;
    mw.resize(1440, 900);
    mw.show();
    QApplication::processEvents();

    auto* coord = dynamic_cast<gridlock::GdbRankCoordinator*>(mw.coordinator());
    QVERIFY(coord != nullptr);
    coord->initializeMockSession(1);

    auto* regsDock = mw.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(regsDock && bottomTabs);

    mw.setEditorViewMode(EditorViewMode::SourceOnly);
    QApplication::processEvents();
    QVERIFY(!mw.isDisassemblyMaterialized() || !mw.disassemblyView()->isVisible());

    // 2. Stopping in a `.s` assembly file opens SplitSourceAsm, surfaces Registers + MemView, and syncs MemView to $rsp.
    gridlock::RankState asmStop;
    asmStop.rankId = 0;
    asmStop.setExecutionState(gridlock::RankExecutionState::Stopped);
    asmStop.currentFile = asmPath;
    asmStop.currentLine = 3;
    asmStop.currentFunction = QStringLiteral("main");
    asmStop.registers.insert(0, QStringLiteral("0x000000000000002a"));
    asmStop.registers.insert(7, QStringLiteral("0x00007fffffffe100"));  // rsp
    asmStop.registers.insert(16, QStringLiteral("0x0000000000401120")); // rip
    asmStop.disassemblyText = QStringLiteral("0x00401120 <main+0>: push %rbp\n0x00401121 <main+1>: mov %rsp,%rbp\n");
    emit coord->rankStateChanged(0, asmStop);
    QApplication::processEvents();

    auto* regView = mw.findChild<gridlock::ui::RegisterView*>();
    auto* memView = mw.findChild<gridlock::ui::MemView*>();
    QVERIFY(regView && memView);

    QVERIFY(mw.isAssemblyStepMode());
    QCOMPARE(mw.editorViewMode(), EditorViewMode::SplitSourceAsm);
    QVERIFY(mw.editorTabManager()->isVisible());
    QVERIFY(mw.disassemblyView()->isVisible());
    QVERIFY(regsDock->isVisible());
    QVERIFY(regView->isGroupExpanded(gridlock::core::hpc::RegisterGroup::GeneralPurpose));
    QVERIFY(regView->isGroupExpanded(gridlock::core::hpc::RegisterGroup::PointerAndFrame));
    QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(memView));
    QCOMPARE(memView->currentBaseAddress(), static_cast<uint64_t>(0x00007fffffffe100ULL));

    // 3. Explicit user-pinned memory watch is never overwritten by subsequent assembly stops.
    memView->setPinnedWatchAddress(true);
    QVERIFY(memView->seekToAddress(0x0000000000404000ULL));
    asmStop.registers[7] = QStringLiteral("0x00007fffffffdf80");
    asmStop.registers[16] = QStringLiteral("0x0000000000401121");
    asmStop.currentLine = 4;
    emit coord->rankStateChanged(0, asmStop);
    QApplication::processEvents();
    QCOMPARE(memView->currentBaseAddress(), static_cast<uint64_t>(0x0000000000404000ULL));

    // 4. Locking custom layout suppresses automatic EditorViewMode switching on stripped/assembly stops.
    mw.setEditorViewMode(EditorViewMode::SourceOnly);
    mw.setCustomLayoutLocked(true);
    QApplication::processEvents();
    gridlock::RankState strippedStop;
    strippedStop.rankId = 0;
    strippedStop.setExecutionState(gridlock::RankExecutionState::Stopped);
    strippedStop.currentFile.clear();
    strippedStop.currentLine = 0;
    strippedStop.currentFunction = QStringLiteral("stripped_fn");
    strippedStop.registers.insert(16, QStringLiteral("0x0000000000402000"));
    emit coord->rankStateChanged(0, strippedStop);
    QApplication::processEvents();
    QCOMPARE(mw.editorViewMode(), EditorViewMode::SourceOnly);
    QVERIFY(!mw.disassemblyView()->isVisible());
    mw.setCustomLayoutLocked(false);

    // 5. Architecture classification & CPU register group expansion across x86_64, i386, AArch64, and ARM.
    using gridlock::core::hpc::CpuArch;
    using gridlock::core::hpc::RegisterCatalog;
    using gridlock::core::hpc::RegisterGroup;

    regView->setTargetElfMachine(183);  // EM_AARCH64
    QHash<QString, QString> aarch64Regs;
    aarch64Regs.insert(QStringLiteral("x0"), QStringLiteral("0x1"));
    aarch64Regs.insert(QStringLiteral("sp"), QStringLiteral("0x0000fffff0001200"));
    aarch64Regs.insert(QStringLiteral("pc"), QStringLiteral("0x0000000000400800"));
    aarch64Regs.insert(QStringLiteral("nzcv"), QStringLiteral("0x60000000"));
    regView->updateRegisters(aarch64Regs);
    regView->expandPrimaryCpuGroups();
    QCOMPARE(regView->effectiveArchitecture(), CpuArch::AArch64);
    QCOMPARE(RegisterCatalog::stackPointerRegisterName(CpuArch::AArch64), QStringLiteral("$sp"));
    bool spOk = false;
    QCOMPARE(regView->stackPointerValue(&spOk), static_cast<uint64_t>(0x0000fffff0001200ULL));
    QVERIFY(spOk);
    QVERIFY(regView->isGroupExpanded(RegisterGroup::GeneralPurpose));

    regView->setTargetElfMachine(3);  // EM_386
    QHash<QString, QString> x86Regs;
    x86Regs.insert(QStringLiteral("eax"), QStringLiteral("0x10"));
    x86Regs.insert(QStringLiteral("esp"), QStringLiteral("0xffffd200"));
    x86Regs.insert(QStringLiteral("eip"), QStringLiteral("0x08049000"));
    x86Regs.insert(QStringLiteral("eflags"), QStringLiteral("0x202"));
    regView->updateRegisters(x86Regs);
    QCOMPARE(regView->effectiveArchitecture(), CpuArch::X86_32);
    QCOMPARE(RegisterCatalog::stackPointerRegisterName(CpuArch::X86_32), QStringLiteral("$esp"));
    QCOMPARE(regView->stackPointerValue(&spOk), static_cast<uint64_t>(0xffffd200ULL));
    QVERIFY(spOk);

    regView->setTargetElfMachine(40);  // EM_ARM
    QHash<QString, QString> armRegs;
    armRegs.insert(QStringLiteral("r0"), QStringLiteral("0x5"));
    armRegs.insert(QStringLiteral("sp"), QStringLiteral("0xbefff100"));
    armRegs.insert(QStringLiteral("lr"), QStringLiteral("0x00010400"));
    armRegs.insert(QStringLiteral("pc"), QStringLiteral("0x00010410"));
    armRegs.insert(QStringLiteral("cpsr"), QStringLiteral("0x60000010"));
    regView->updateRegisters(armRegs);
    QCOMPARE(regView->effectiveArchitecture(), CpuArch::Arm32);
    QCOMPARE(RegisterCatalog::stackPointerRegisterName(CpuArch::Arm32), QStringLiteral("$sp"));
    QCOMPARE(regView->stackPointerValue(&spOk), static_cast<uint64_t>(0xbefff100ULL));
    QVERIFY(spOk);
  }

  void testZenEditingModeRoundTripAndEscapeRestore() {
    gridlock::ui::MainWindow mw;
    mw.resize(1600, 960);
    mw.show();
    QCoreApplication::processEvents();

    // Start from SplitSourceAsm with visible DISASM, bottom workspace/rail, and side docks.
    mw.setEditorViewMode(gridlock::ui::MainWindow::EditorViewMode::SplitSourceAsm);
    QCoreApplication::processEvents();
    QCOMPARE(mw.editorViewMode(), gridlock::ui::MainWindow::EditorViewMode::SplitSourceAsm);

    // Optional native ARM64 screenshot capture (when GRIDLOCK_CAPTURE_ARM64_SCREENSHOT is set).
    if (const QString outPng = qEnvironmentVariable("GRIDLOCK_CAPTURE_ARM64_SCREENSHOT").trimmed();
        !outPng.isEmpty()) {
      QDir().mkpath(QFileInfo(outPng).absolutePath());
      const QString asmSrc = QFileInfo(QStringLiteral("tutorial/armv8_asm_demo.s")).absoluteFilePath();
      if (QFileInfo::exists(asmSrc)) mw.loadSourceFile(asmSrc);
      mw.setEditorViewMode(gridlock::ui::MainWindow::EditorViewMode::SplitSourceAsm);
      if (auto* dv = mw.disassemblyView()) {
        gridlock::core::ElfBinaryInspector inspector;
        const QString armBin = QFileInfo(QStringLiteral("builddir/tutorial/armv8_asm_demo")).absoluteFilePath();
        if (QFileInfo::exists(armBin) && inspector.loadFile(armBin)) {
          const QString disasmText = inspector.disassembleSymbol(QStringLiteral("main"));
          if (!disasmText.trimmed().isEmpty()) {
            dv->setDisassembly(disasmText);
          }
        }
      }
      if (auto* regDock = mw.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"))) {
        regDock->show();
        regDock->raise();
      }
      if (auto* regView = mw.findChild<gridlock::ui::RegisterView*>()) {
        regView->setTargetElfMachine(183);  // EM_AARCH64
        const QJsonArray armRegs = {
            QJsonObject{{QStringLiteral("name"), QStringLiteral("x0")}, {QStringLiteral("value"), QStringLiteral("0x0000000000000001")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("x1")}, {QStringLiteral("value"), QStringLiteral("0x0000fffff7ff0810")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("x2")}, {QStringLiteral("value"), QStringLiteral("0x0000000000000004")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("x8")}, {QStringLiteral("value"), QStringLiteral("0x0000000000000000")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("x29")}, {QStringLiteral("value"), QStringLiteral("0x0000fffffffff2a0")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("x30")}, {QStringLiteral("value"), QStringLiteral("0x0000aaaaaaaa08dc")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("sp")}, {QStringLiteral("value"), QStringLiteral("0x0000fffffffff280")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("pc")}, {QStringLiteral("value"), QStringLiteral("0x0000aaaaaaaa0898")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("cpsr")}, {QStringLiteral("value"), QStringLiteral("0x60000000")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("fpcr")}, {QStringLiteral("value"), QStringLiteral("0x00000000")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("fpsr")}, {QStringLiteral("value"), QStringLiteral("0x00000000")}},
        };
        regView->updateRegisters(armRegs);
      }
      gridlock::core::managers::ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
      mw.propagateThemeToAllWidgets();
      QCoreApplication::processEvents();
      QVERIFY(mw.grab().save(outPng, "PNG"));
    }

    auto* zenAct = mw.findChild<QAction*>(QStringLiteral("view.toggle_zen_mode"));
    QVERIFY(zenAct != nullptr);
    QVERIFY(zenAct->isCheckable());
    QVERIFY(!zenAct->isChecked());
    QVERIFY(!mw.isZenModeActive());

    auto* bottomContainer = mw.findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    auto* bottomRail = mw.findChild<QWidget*>(QStringLiteral("bottomToolWindowRail"));
    auto* editorTabs = mw.findChild<QWidget*>(QStringLiteral("EditorTabManager"));
    QVERIFY(bottomContainer != nullptr);
    QVERIFY(bottomRail != nullptr);
    QVERIFY(bottomContainer->isVisible());
    QVERIFY(bottomRail->isVisible());

    // Capture baseline chrome & dock visibility.
    const bool origMenuVisible = mw.menuBar() && !mw.menuBar()->isHidden();
    const bool origStatusVisible = mw.statusBar() && !mw.statusBar()->isHidden();
    QHash<QDockWidget*, bool> origDockVis;
    for (QDockWidget* dock : mw.findChildren<QDockWidget*>()) {
      origDockVis.insert(dock, !dock->isHidden());
    }
    QHash<QToolBar*, bool> origToolbarVis;
    for (QToolBar* tb : mw.findChildren<QToolBar*>()) {
      origToolbarVis.insert(tb, !tb->isHidden());
    }

    // Enter ZEN Mode via View action trigger.
    zenAct->trigger();
    QCoreApplication::processEvents();
    QVERIFY(mw.isZenModeActive());
    QVERIFY(zenAct->isChecked());
    QCOMPARE(mw.editorViewMode(), gridlock::ui::MainWindow::EditorViewMode::SourceOnly);
    if (editorTabs) QVERIFY(editorTabs->isVisible());
    if (auto* dv = mw.disassemblyView()) QVERIFY(!dv->isVisible());
    QVERIFY(!bottomContainer->isVisible());
    QVERIFY(!bottomRail->isVisible());
    QVERIFY(mw.menuBar() && !mw.menuBar()->isVisible());
    QVERIFY(mw.statusBar() && !mw.statusBar()->isVisible());
    for (QDockWidget* dock : mw.findChildren<QDockWidget*>()) {
      QVERIFY2(!dock->isVisible(), qPrintable(QStringLiteral("Dock still visible in ZEN: ") + dock->objectName()));
    }
    for (QToolBar* tb : mw.findChildren<QToolBar*>()) {
      QVERIFY2(!tb->isVisible(), qPrintable(QStringLiteral("Toolbar still visible in ZEN: ") + tb->objectName()));
    }

    // Optional offscreen capture of zen-mode-dark.png & zen-mode-light.png when requested.
    if (const QString capDir = qEnvironmentVariable("GRIDLOCK_CAPTURE_ZEN_DIR").trimmed(); !capDir.isEmpty()) {
      QDir().mkpath(capDir);
      const QString demoSrc = QFileInfo(QStringLiteral("tutorial/deadlock_ring.cpp")).absoluteFilePath();
      if (QFileInfo::exists(demoSrc)) {
        mw.loadSourceFile(demoSrc);
      }
      gridlock::core::managers::ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
      mw.propagateThemeToAllWidgets();
      QCoreApplication::processEvents();
      QVERIFY(mw.grab().save(QDir(capDir).filePath(QStringLiteral("zen-mode-dark.png")), "PNG"));

      gridlock::core::managers::ThemeManager::instance().applyTheme(QStringLiteral("one_light"), false);
      mw.propagateThemeToAllWidgets();
      QCoreApplication::processEvents();
      QVERIFY(mw.grab().save(QDir(capDir).filePath(QStringLiteral("zen-mode-light.png")), "PNG"));

      gridlock::core::managers::ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
      mw.propagateThemeToAllWidgets();
      QCoreApplication::processEvents();
    }

    // Guard: background view-mode switches during ZEN must not re-open DISASM or bottom panels.
    mw.setEditorViewMode(gridlock::ui::MainWindow::EditorViewMode::SplitSourceAsm);
    QCoreApplication::processEvents();
    QCOMPARE(mw.editorViewMode(), gridlock::ui::MainWindow::EditorViewMode::SourceOnly);
    if (auto* dv = mw.disassemblyView()) QVERIFY(!dv->isVisible());
    QVERIFY(!bottomContainer->isVisible());

    // Escape must NOT exit ZEN Mode while Vim is in Insert sub-state.
    if (auto* sv = mw.sourceCodeView()) {
      sv->setVimModeEnabled(true);
      sv->setEditorMode(2);  // GRIDLOCK_KEYMAP_MODE_INSERT
      QKeyEvent escInsert(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
      QCoreApplication::sendEvent(sv, &escInsert);
      QCoreApplication::processEvents();
      QVERIFY(mw.isZenModeActive());

      // Returning to Vim Normal mode allows Escape to exit ZEN Mode cleanly.
      sv->setEditorMode(1);  // GRIDLOCK_KEYMAP_MODE_NORMAL
      QKeyEvent escNormal(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
      QCoreApplication::sendEvent(sv, &escNormal);
      QCoreApplication::processEvents();
      QVERIFY(!mw.isZenModeActive());
      sv->setVimModeEnabled(false);
    } else {
      mw.setZenMode(false);
      QCoreApplication::processEvents();
    }

    // Verify exact layout and SplitSourceAsm view-mode restoration.
    QVERIFY(!mw.isZenModeActive());
    QVERIFY(!zenAct->isChecked());
    QCOMPARE(mw.editorViewMode(), gridlock::ui::MainWindow::EditorViewMode::SplitSourceAsm);
    QVERIFY(bottomContainer->isVisible());
    QVERIFY(bottomRail->isVisible());
    QCOMPARE(mw.menuBar() && !mw.menuBar()->isHidden(), origMenuVisible);
    QCOMPARE(mw.statusBar() && !mw.statusBar()->isHidden(), origStatusVisible);
    for (auto it = origDockVis.cbegin(); it != origDockVis.cend(); ++it) {
      QCOMPARE(!it.key()->isHidden(), it.value());
    }
    for (auto it = origToolbarVis.cbegin(); it != origToolbarVis.cend(); ++it) {
      QCOMPARE(!it.key()->isHidden(), it.value());
    }
  }

  void testZenModeKeepsVimIndicatorAndExBarVisible() {
    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QCoreApplication::processEvents();

    auto* sv = mw.getSourceCodeView();
    QVERIFY(sv != nullptr);
    auto* vimPill = mw.findChild<QWidget*>(QStringLiteral("statusVimModePill"));
    QVERIFY(vimPill != nullptr);

    auto& cfg = gridlock::core::ConfigManager::instance();
    const bool origVim = cfg.vimModeEnabled();
    cfg.setVimModeEnabled(true);
    QCoreApplication::processEvents();
    QVERIFY(vimPill->isVisible());

    mw.setZenMode(true);
    QCoreApplication::processEvents();
    QVERIFY(mw.isZenModeActive());
    QVERIFY(mw.statusBar() != nullptr && mw.statusBar()->isVisible());
    QVERIFY(vimPill->isVisible());

    sv->openExCommandBar(QString());
    QCoreApplication::processEvents();
    auto* exBar = sv->findChild<QWidget*>(QStringLiteral("VimExCommandBar"));
    QVERIFY(exBar != nullptr && exBar->isVisible());
    sv->closeExCommandBar();
    QCoreApplication::processEvents();
    QVERIFY(!exBar->isVisible());

    cfg.setVimModeEnabled(false);
    QCoreApplication::processEvents();
    QVERIFY(!mw.statusBar()->isVisible());

    cfg.setVimModeEnabled(true);
    QCoreApplication::processEvents();
    QVERIFY(mw.statusBar()->isVisible());
    QVERIFY(vimPill->isVisible());

    mw.setZenMode(false);
    QCoreApplication::processEvents();
    QVERIFY(!mw.isZenModeActive());
    QVERIFY(mw.statusBar()->isVisible());

    cfg.setVimModeEnabled(origVim);
    QCoreApplication::processEvents();
  }
};

QTEST_MAIN(TestViewModes)
#include "test_view_modes.moc"
