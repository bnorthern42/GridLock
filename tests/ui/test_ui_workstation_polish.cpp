/**
 * @file test_ui_workstation_polish.cpp
 * @brief Headless QTest coverage for simultaneous split Source + Disassembly views and DWARF file-aware sync.
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <cmath>

#include "RankState.hpp"
#include "core/binary/ElfBinaryInspector.hpp"
#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/views/mpi/ServerRackView.hpp"
#include "ui/widgets/mpi/MpiDiagnosticsWidget.hpp"

void TestMainWindowUI::testSimultaneousSourceAndDisassemblySplitSync() {
  gridlock::tests::releaseSharedMainWindow();
  QTemporaryDir cfgDir;
  QTemporaryDir wsDir;
  QVERIFY(cfgDir.isValid() && wsDir.isValid());
  const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  const bool prevDecompWithSrc = gridlock::core::ConfigManager::instance().showDecompilerWithSource();
  gridlock::core::ConfigManager::instance().setShowDecompilerWithSource(false);
  struct EnvGuard {
    QByteArray prevCfg;
    bool prevDecomp;
    ~EnvGuard() {
      gridlock::core::ConfigManager::instance().setShowDecompilerWithSource(prevDecomp);
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    }
  } guard{prevCfg, prevDecompWithSrc};

  // Prepare a two-file C++ target (main.cpp + helper.hpp) with real DWARF line info.
  const QString helperPath = wsDir.filePath(QStringLiteral("helper.hpp"));
  const QString mainPath = wsDir.filePath(QStringLiteral("main.cpp"));
  const QString binPath = wsDir.filePath(QStringLiteral("split_sync_demo"));
  {
    QFile hf(helperPath);
    QVERIFY(hf.open(QIODevice::WriteOnly | QIODevice::Text));
    hf.write(
        "#pragma once\n"
        "__attribute__((noinline)) inline int helper_compute(int x) {\n"
        "    int y = x * 3;\n"
        "    y += 17;\n"
        "    return y;\n"
        "}\n");
    hf.close();
  }
  {
    QFile mf(mainPath);
    QVERIFY(mf.open(QIODevice::WriteOnly | QIODevice::Text));
    mf.write(
        "#include \"helper.hpp\"\n"
        "int main() {\n"
        "    volatile int a = 5;\n"
        "    int b = helper_compute(a);\n"
        "    int c = b + 42;\n"
        "    return c;\n"
        "}\n");
    mf.close();
  }
  const QString cxx = QStandardPaths::findExecutable(QStringLiteral("g++"));
  QVERIFY2(!cxx.isEmpty(), "g++ required to build DWARF test binary");
  QProcess cc;
  cc.start(cxx, {QStringLiteral("-g"), QStringLiteral("-O0"), mainPath, QStringLiteral("-o"), binPath});
  QVERIFY(cc.waitForFinished(15000) && cc.exitStatus() == QProcess::NormalExit && cc.exitCode() == 0);

  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.show();
  QApplication::processEvents();

  auto* tabMgr = mw.editorTabManager();
  auto* disasm = mw.disassemblyView();
  auto* masterSplit = mw.findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
  auto* decompContainer = disasm ? disasm->findChild<QWidget*>(QStringLiteral("decompilerPageContainer")) : nullptr;
  auto* closeBtn = disasm ? disasm->findChild<QPushButton*>(QStringLiteral("cutterDisasmCloseBtn")) : nullptr;
  QVERIFY(tabMgr && disasm && masterSplit && decompContainer);
  QVERIFY2(closeBtn != nullptr, "#cutterDisasmCloseBtn must exist on #cutterDisasmHeader");

  // Default Source perspective keeps DisassemblyView hidden.
  QVERIFY(tabMgr->isVisible());
  QVERIFY(!disasm->isVisible());

  // 1. Simultaneous Source + Disassembly Coexistence via Ctrl+Alt+D & #menuView.
  auto* viewMenu = mw.findChild<QMenu*>(QStringLiteral("menuView"));
  QVERIFY(viewMenu != nullptr);
  QAction* toggleDisasmAct = nullptr;
  for (QAction* act : viewMenu->actions()) {
    if (act && act->objectName() == QLatin1String("view.toggle_disassembly_split")) {
      toggleDisasmAct = act;
      break;
    }
  }
  QVERIFY2(toggleDisasmAct != nullptr, "#menuView must contain view.toggle_disassembly_split action");
  QCOMPARE(gridlock::core::ShortcutManager::instance().shortcutForAction(QStringLiteral("view.toggle_disassembly_split")),
           QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_D));

  QTest::keyClick(&mw, Qt::Key_D, Qt::ControlModifier | Qt::AltModifier);
  QApplication::processEvents();
  QVERIFY2(tabMgr->isVisible() && disasm->isVisible(),
           "Ctrl+Alt+D must make both EditorTabManager and DisassemblyView visible simultaneously");
  QVERIFY(tabMgr->width() > 120 && disasm->width() > 120);
  QVERIFY(tabMgr->height() > 120 && disasm->height() > 120);
  QVERIFY2(!decompContainer->isVisible(),
           "#decompilerPageContainer must remain collapsed when showDecompilerWithSource() is false");

  // Switching across Source, Debug, MPI, and Binary perspectives while pinned preserves simultaneous visibility.
  for (const QString& persp : {QStringLiteral("Debug"), QStringLiteral("MPI"),
                               QStringLiteral("Binary"), QStringLiteral("Source")}) {
    mw.setWorkspacePerspective(persp);
    QApplication::processEvents();
    QVERIFY2(tabMgr->isVisible() && disasm->isVisible(),
             qPrintable(QStringLiteral("Pinned Disassembly Split lost simultaneous visibility in %1 perspective").arg(persp)));
    QVERIFY2(!decompContainer->isVisible(),
             qPrintable(QStringLiteral("#decompilerPageContainer must stay collapsed in %1 while pinned with showDecompilerWithSource()==false").arg(persp)));
  }

  // Command Palette (>) must expose the Disassembly Split toggle action.
  gridlock::ui::CommandPaletteDialog pal(&mw);
  pal.populateFromMainWindow(&mw);
  pal.setFilterText(QStringLiteral("> Disassembly Split"));
  QVERIFY2(pal.resultCount() > 0, "Command Palette must expose Toggle Disassembly Split action");

  // Close button unpins and restores default unpinned Source perspective.
  closeBtn->click();
  QApplication::processEvents();
  QVERIFY(tabMgr->isVisible() && !disasm->isVisible());

  // 2. Split-Aware Orientation Adaptation.
  QVERIFY(mw.loadBinaryTarget(binPath));
  auto* mainView = tabMgr->openFile(mainPath);
  QVERIFY(mainView != nullptr);
  auto* helperView = tabMgr->openFileInSplit(helperPath, Qt::Horizontal);
  QVERIFY(helperView != nullptr);
  QVERIFY(tabMgr->isSplitActive() && tabMgr->splitOrientation() == Qt::Horizontal);

  mw.resize(1180, 820);
  QApplication::processEvents();
  QTest::keyClick(&mw, Qt::Key_D, Qt::ControlModifier | Qt::AltModifier);
  QApplication::processEvents();
  QVERIFY2(tabMgr->isVisible() && disasm->isVisible(),
           "Disassembly Split must be visible with active horizontal editor split");
  QCOMPARE(masterSplit->orientation(), Qt::Vertical);
  QVERIFY(tabMgr->height() > 100 && disasm->height() > 100);

  // Switch editor split to Vertical (Primary / Secondary): MasterHorizontalSplitter adapts to Horizontal.
  tabMgr->splitEditor(Qt::Vertical);
  QApplication::processEvents();
  QCOMPARE(tabMgr->splitOrientation(), Qt::Vertical);
  QCOMPARE(masterSplit->orientation(), Qt::Horizontal);
  QVERIFY(tabMgr->width() > 120 && disasm->width() > 120);

  // Tab context menu exposes Open Disassembly Split Right / Down with explicit orientation overrides.
  QMenu tabCtx;
  tabMgr->populateTabBarContextMenu(&tabCtx, tabMgr->primaryTabWidget(), 0);
  QAction* openRightAct = nullptr;
  QAction* openDownAct = nullptr;
  for (QAction* act : tabCtx.actions()) {
    if (!act) continue;
    if (act->text().contains(QStringLiteral("Open Disassembly Split Right"))) openRightAct = act;
    if (act->text().contains(QStringLiteral("Open Disassembly Split Down"))) openDownAct = act;
  }
  QVERIFY2(openRightAct && openDownAct, "Tab context menu must offer Open Disassembly Split Right and Down");
  openDownAct->trigger();
  QApplication::processEvents();
  QCOMPARE(masterSplit->orientation(), Qt::Vertical);
  openRightAct->trigger();
  QApplication::processEvents();
  QCOMPARE(masterSplit->orientation(), Qt::Horizontal);

  // 3. File-Aware Bidirectional Synchronization Across Splits.
  tabMgr->openFileInSplit(helperPath, Qt::Horizontal);
  QApplication::processEvents();
  auto* priTabs = tabMgr->primaryTabWidget();
  auto* secTabs = tabMgr->secondaryTabWidget();
  QVERIFY(priTabs && secTabs);
  QCOMPARE(QFileInfo(secTabs->currentWidget()->property("absolutePath").toString()).fileName(),
           QStringLiteral("helper.hpp"));

  auto* elf = mw.elfInspector();
  QVERIFY(elf && elf->isValid());
  const uint64_t addrMain = elf->sourceLocationToAddress(mainPath, 5);
  const uint64_t addrHelper = elf->sourceLocationToAddress(helperPath, 4);
  QVERIFY2(addrMain != 0ULL && addrHelper != 0ULL && addrMain != addrHelper,
           qPrintable(QStringLiteral("Expected distinct DWARF addresses for main.cpp:5 (0x%1) and helper.hpp:4 (0x%2)")
                          .arg(addrMain, 0, 16).arg(addrHelper, 0, 16)));
  const auto locMain = elf->addressToSourceLocation(addrMain);
  QCOMPARE(QFileInfo(locMain.filePath).fileName(), QStringLiteral("main.cpp"));
  QCOMPARE(locMain.line, 5);

  // Selecting addrMain in DisassemblyView highlights main.cpp:5 in #PrimaryEditorTabs without overwriting #SecondaryEditorTabs.
  emit disasm->addressSelected(addrMain);
  QApplication::processEvents();
  QCOMPARE(mainView->executionLine(), 5);
  QCOMPARE(QFileInfo(secTabs->currentWidget()->property("absolutePath").toString()).fileName(),
           QStringLiteral("helper.hpp"));

  // Selecting line 4 in helper.hpp seeks DisassemblyView to addrHelper, then line 5 in main.cpp seeks back to addrMain.
  helperView->selectSourceLine(4);
  QApplication::processEvents();
  QCOMPARE(disasm->currentAddress(), addrHelper);

  mainView->selectSourceLine(5);
  QApplication::processEvents();
  QCOMPARE(disasm->currentAddress(), addrMain);

  mw.hide();
}

void TestMainWindowUI::testMpiFinalizeBadgeAndDiagnosticsTable() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgDir;
  QVERIFY(cfgDir.isValid());
  const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  const QString prevTheme = gridlock::core::ThemeManager::instance().activeThemeId();
  struct Guard {
    QByteArray prevCfg;
    QString prevTheme;
    ~Guard() {
      gridlock::core::ThemeManager::instance().applyTheme(prevTheme);
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    }
  } guard{prevCfg, prevTheme};

  auto wcagContrast = [](const QColor& fg, const QColor& bg) -> double {
    auto lin = [](double c) {
      return (c <= 0.03928) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
    };
    auto lum = [&](const QColor& col) {
      return 0.2126 * lin(col.redF()) + 0.7152 * lin(col.greenF()) + 0.0722 * lin(col.blueF());
    };
    const double l1 = lum(fg);
    const double l2 = lum(bg);
    return (std::max(l1, l2) + 0.05) / (std::min(l1, l2) + 0.05);
  };

  // 1. ServerRackView: FINALIZING pill badge, WCAG >= 4.5:1 contrast across dark & light themes, and filter scopes.
  QCOMPARE(gridlock::ui::ServerRackView::badgeTextForState(QStringLiteral("finalizing")),
           QStringLiteral("FINALIZING"));
  QCOMPARE(gridlock::ui::ServerRackView::badgeTextForState(QStringLiteral("stopped")),
           QStringLiteral("BRK"));
  QVERIFY(gridlock::ui::ServerRackView::stateMatchesFilter(QStringLiteral("finalizing"), QStringLiteral("all")));
  QVERIFY(gridlock::ui::ServerRackView::stateMatchesFilter(QStringLiteral("finalizing"), QStringLiteral("running")));
  QVERIFY(!gridlock::ui::ServerRackView::stateMatchesFilter(QStringLiteral("finalizing"), QStringLiteral("deadlock")));
  QVERIFY(!gridlock::ui::ServerRackView::stateMatchesFilter(QStringLiteral("finalizing"), QStringLiteral("exited")));

  for (const QString& themeId : {QStringLiteral("gridlock_slate"), QStringLiteral("daylight_light")}) {
    gridlock::core::ThemeManager::instance().applyTheme(themeId);
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QColor finCol = gridlock::ui::ServerRackView::badgeColorForState(QStringLiteral("finalizing"));
    QVERIFY(finCol != gridlock::ui::ServerRackView::badgeColorForState(QStringLiteral("running")));
    QVERIFY(finCol != gridlock::ui::ServerRackView::badgeColorForState(QStringLiteral("stopped")));
    QVERIFY(finCol != gridlock::ui::ServerRackView::badgeColorForState(QStringLiteral("deadlock")));
    QVERIFY(finCol != gridlock::ui::ServerRackView::badgeColorForState(QStringLiteral("exited")));
    const QColor cardBg = pal.isDark ? QColor(QStringLiteral("#181b20")) : QColor(pal.headerHex);
    const double cr = wcagContrast(finCol, cardBg);
    QVERIFY2(cr >= 4.5, qPrintable(QStringLiteral("FINALIZING badge contrast on %1 was %2 (< 4.5)")
                                       .arg(themeId)
                                       .arg(cr, 0, 'f', 2)));
  }

  gridlock::ui::ServerRackView rack;
  rack.resize(420, 220);
  QList<gridlock::RankState> states;
  for (int r = 0; r < 5; ++r) {
    gridlock::RankState st;
    st.rankId = r;
    if (r == 2) {
      st.setExecutionState(gridlock::RankExecutionState::Stopped);
      st.currentFunction = QStringLiteral("computeStep");
      st.registers[16] = QStringLiteral("0x00401120");
    } else {
      st.setExecutionState(gridlock::RankExecutionState::Finalizing);
      st.currentFunction = QStringLiteral("MPI_Finalize");
      st.registers[16] = QStringLiteral("0x00401188");
    }
    states.append(st);
  }
  rack.updateRanks(states);
  rack.show();
  QApplication::processEvents();
  QCOMPARE(rack.rankNodeCount(), 5);
  QCOMPARE(rack.visibleRankCount(), 5);
  QVERIFY(!rack.grab().isNull());

  rack.setStateFilter(QStringLiteral("running"));
  QCOMPARE(rack.visibleRankCount(), 4);
  rack.setStateFilter(QStringLiteral("stopped"));
  QCOMPARE(rack.visibleRankCount(), 1);
  rack.setStateFilter(QStringLiteral("all"));
  QCOMPARE(rack.visibleRankCount(), 5);

  // 2. MpiDiagnosticsWidget + DeadlockAnalyzer: FINALIZING rows with MPI_Finalize and zero DEADLOCK alerts.
  gridlock::ui::MpiDiagnosticsWidget diag;
  diag.resize(760, 260);
  diag.beginLiveSession(5);

  gridlock::core::DeadlockAnalyzer analyzer(static_cast<::IBackendCoordinator*>(nullptr));
  QObject::connect(&analyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected,
                   &diag, &gridlock::ui::MpiDiagnosticsWidget::onDeadlockDetected);
  QObject::connect(&analyzer, &gridlock::core::DeadlockAnalyzer::rankCleared,
                   &diag, &gridlock::ui::MpiDiagnosticsWidget::onRankCleared);
  QObject::connect(&analyzer, &gridlock::core::DeadlockAnalyzer::rankFinalizingDetected,
                   &diag, &gridlock::ui::MpiDiagnosticsWidget::onRankFinalizing);

  diag.updateLiveRankRow(2, 2002, QStringLiteral("PAUSED"), QStringLiteral("computeStep"),
                         QStringLiteral("LIVE"), QStringLiteral("solver.cpp:42 (0x00401120)"), 5);

  auto makeFrame = [](int lvl, const QString& fn, const QString& file, int line) {
    StackFrameEntry f;
    f.level = lvl;
    f.function = fn;
    f.file = file;
    f.line = line;
    return f;
  };
  analyzer.updateRankBacktrace(2, {makeFrame(0, QStringLiteral("computeStep"), QStringLiteral("solver.cpp"), 42)});
  analyzer.updateRankBacktrace(0, {makeFrame(0, QStringLiteral("MPI_Finalize"), QString(), 0),
                                   makeFrame(1, QStringLiteral("main"), QStringLiteral("solver.cpp"), 95)});
  analyzer.updateRankBacktrace(1, {makeFrame(0, QStringLiteral("PMPI_Finalize"), QString(), 0),
                                   makeFrame(1, QStringLiteral("main"), QStringLiteral("solver.cpp"), 95)});
  analyzer.updateRankBacktrace(3, {makeFrame(0, QStringLiteral("ompi_mpi_finalize"), QString(), 0),
                                   makeFrame(1, QStringLiteral("main"), QStringLiteral("solver.cpp"), 95)});
  analyzer.updateRankBacktrace(4, {makeFrame(0, QStringLiteral("MPIR_Finalize"), QString(), 0),
                                   makeFrame(1, QStringLiteral("main"), QStringLiteral("solver.cpp"), 95)});

  auto* tbl = diag.findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"));
  auto* badge = diag.findChild<QLabel*>(QStringLiteral("mpiDeadlockStatusBadge"));
  auto* dList = diag.findChild<QListWidget*>(QStringLiteral("mpiDeadlockList"));
  QVERIFY(tbl && badge && dList);
  QCOMPARE(tbl->rowCount(), 5);
  for (int r : {0, 1, 3, 4}) {
    QVERIFY(tbl->item(r, 1) && tbl->item(r, 2));
    QCOMPARE(tbl->item(r, 1)->text(), QStringLiteral("FINALIZING"));
    QCOMPARE(tbl->item(r, 2)->text(), QStringLiteral("MPI_Finalize"));
  }
  QCOMPARE(tbl->item(2, 1)->text(), QStringLiteral("PAUSED"));
  QCOMPARE(badge->text(), QStringLiteral("STATUS: NO CYCLE"));
  QCOMPARE(dList->count(), 0);

  // 3. MainWindow integration: Rank 1 stops at line 24 while Rank 0 is deep inside libc/libmpi MPI_Finalize.
  //    Selecting Rank 0 must update ServerRackView from RUN to FINALIZING and anchor source + disassembly
  //    on the user's MPI_Finalize() call site (line 25 / 0x4012a8) instead of 0x7ffff7b01234.
  QTemporaryDir demoDir;
  QVERIFY(demoDir.isValid());
  const QString demoSrc = demoDir.filePath(QStringLiteral("inspection_demo.cpp"));
  {
    QFile f(demoSrc);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QString lines;
    for (int ln = 1; ln <= 23; ++ln) lines += QStringLiteral("// line %1\n").arg(ln);
    lines += QStringLiteral("printf(\"rank 1 before finalize\\n\");\n");
    lines += QStringLiteral("MPI_Finalize();\n");
    f.write(lines.toUtf8());
    f.close();
  }
  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.show();
  QApplication::processEvents();
  auto* coord = dynamic_cast<gridlock::GdbRankCoordinator*>(mw.coordinator());
  QVERIFY(coord != nullptr);
  coord->initializeMockSession(8);
  for (int r = 0; r < 8; ++r) {
    gridlock::RankState running;
    running.rankId = r;
    running.setExecutionState(gridlock::RankExecutionState::Running);
    running.registers.insert(16, QStringLiteral("0x7ffff7b01234"));
    emit coord->rankStateChanged(r, running);
  }
  if (mw.disassemblyView()) {
    mw.disassemblyView()->updateDisassembly(QStringLiteral(
        "0x00401290: call printf\n"
        "0x004012a8: call MPI_Finalize@plt\n"));
  }
  auto makeAddrFrame = [](int lvl, const QString& fn, const QString& file, int line, quint64 addr) {
    StackFrameEntry f;
    f.level = lvl; f.function = fn; f.file = file; f.line = line; f.address = addr;
    return f;
  };
  emit coord->stackTraceUpdated(0, {
      makeAddrFrame(0, QStringLiteral("__poll"), QStringLiteral("/lib64/libc.so.6"), 0, 0x7ffff7b01234ULL),
      makeAddrFrame(1, QStringLiteral("opal_progress"), QStringLiteral("/usr/lib64/openmpi/lib/libopen-pal.so"), 112, 0x7ffff7904500ULL),
      makeAddrFrame(2, QStringLiteral("ompi_mpi_finalize"), QStringLiteral("/usr/lib64/openmpi/lib/libmpi.so"), 240, 0x7ffff7c08800ULL),
      makeAddrFrame(3, QStringLiteral("PMPI_Finalize"), QStringLiteral("/usr/lib64/openmpi/lib/libmpi.so"), 65, 0x7ffff7c08900ULL),
      makeAddrFrame(4, QStringLiteral("main"), demoSrc, 25, 0x004012a8ULL),
  });
  QApplication::processEvents();
  QVERIFY(mw.serverRackView() != nullptr);
  QCOMPARE(mw.serverRackView()->rankStateForRank(0), QStringLiteral("finalizing"));

  mw.setFocusedRank(0);
  QApplication::processEvents();
  QVERIFY(mw.sourceCodeView() != nullptr);
  QCOMPARE(mw.sourceCodeView()->executionLine(), 25);
  if (mw.disassemblyView()) {
    QCOMPARE(mw.disassemblyView()->currentAddress(), static_cast<uint64_t>(0x004012a8ULL));
  }
  mw.hide();
}

void TestMainWindowUI::testDebugPerspectiveRestoresSourceAndAssemblySplit() {
  gridlock::tests::releaseSharedMainWindow();
  QTemporaryDir cfgDir;
  QTemporaryDir wsDir;
  QVERIFY(cfgDir.isValid() && wsDir.isValid());
  const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  const bool prevDecompWithSrc = gridlock::core::ConfigManager::instance().showDecompilerWithSource();
  gridlock::core::ConfigManager::instance().setShowDecompilerWithSource(false);
  struct EnvGuard {
    QByteArray prevCfg;
    bool prevDecomp;
    ~EnvGuard() {
      gridlock::core::ConfigManager::instance().setShowDecompilerWithSource(prevDecomp);
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    }
  } guard{prevCfg, prevDecompWithSrc};

  const QString srcPath = wsDir.filePath(QStringLiteral("inspection_demo.cpp"));
  const QString binPath = wsDir.filePath(QStringLiteral("inspection_demo"));
  {
    QFile sf(srcPath);
    QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
    sf.write(
        "int main() {\n"
        "    volatile int x = 1;\n"
        "    volatile int y = x + 2;\n"
        "    return y;\n"
        "}\n");
    sf.close();
  }
  const QString cxx = QStandardPaths::findExecutable(QStringLiteral("g++"));
  QVERIFY2(!cxx.isEmpty(), "g++ required to build DWARF test binary");
  QProcess cc;
  cc.start(cxx, {QStringLiteral("-g"), QStringLiteral("-O0"), srcPath, QStringLiteral("-o"), binPath});
  QVERIFY(cc.waitForFinished(15000) && cc.exitStatus() == QProcess::NormalExit && cc.exitCode() == 0);

  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.show();
  QApplication::processEvents();

  auto* tabMgr = mw.editorTabManager();
  auto* disasm = mw.disassemblyView();
  auto* decompContainer = disasm ? disasm->findChild<QWidget*>(QStringLiteral("decompilerPageContainer")) : nullptr;
  auto* debugBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveDebugBtn"));
  auto* sourceBtn = mw.findChild<QPushButton*>(QStringLiteral("perspectiveSourceBtn"));
  QVERIFY(tabMgr && disasm && decompContainer && debugBtn && sourceBtn);

  QVERIFY(mw.loadBinaryTarget(binPath));
  auto* view = tabMgr->openFile(srcPath);
  QVERIFY(view != nullptr);
  mw.setWorkspacePerspective(QStringLiteral("Source"));
  QApplication::processEvents();
  QVERIFY(tabMgr->isVisible() && !disasm->isVisible());

  auto* elf = mw.elfInspector();
  QVERIFY(elf && elf->isValid());
  const uint64_t pc1 = elf->sourceLocationToAddress(srcPath, 2);
  const uint64_t pc2 = elf->sourceLocationToAddress(srcPath, 3);
  QVERIFY2(pc1 != 0ULL && pc2 != 0ULL && pc1 != pc2, "Expected distinct valid PCs for lines 2 and 3");

  auto* coord = dynamic_cast<gridlock::GdbRankCoordinator*>(mw.coordinator());
  QVERIFY(coord != nullptr);
  coord->initializeMockSession(1);
  disasm->clear();

  gridlock::RankState stopped1;
  stopped1.rankId = 0;
  stopped1.setExecutionState(gridlock::RankExecutionState::Stopped);
  stopped1.currentFile = srcPath;
  stopped1.currentLine = 2;
  stopped1.currentFunction = QStringLiteral("main");
  stopped1.registers.insert(16, QStringLiteral("0x%1").arg(pc1, 0, 16));
  emit coord->rankStateChanged(0, stopped1);
  emit coord->rankStopped(0, 0, QStringLiteral("breakpoint-hit"), srcPath, 2, QStringLiteral("main"), pc1);
  QApplication::processEvents();

  // Switch to DEBUG perspective: must show Source + Assembly side-by-side populated around pc1.
  debugBtn->click();
  QApplication::processEvents();
  QVERIFY2(tabMgr->isVisible() && disasm->isVisible(),
           "DEBUG perspective must show both Source editor and Assembly/Disassembly split");
  QVERIFY(tabMgr->width() > 120 && disasm->width() > 120);
  QVERIFY2(!decompContainer->isVisible(),
           "DEBUG perspective must keep decompiler collapsed when showDecompilerWithSource() is false");
  QVERIFY2(!disasm->toPlainText().trimmed().isEmpty() && disasm->lineForAddress(pc1) >= 0,
           "DEBUG perspective must populate DisassemblyView with instructions around paused PC");
  QCOMPARE(disasm->currentAddress(), pc1);

  // Stepping in DEBUG keeps the split visible and updates instruction highlight to pc2.
  emit coord->rankStopped(0, 0, QStringLiteral("end-stepping-range"), srcPath, 3, QStringLiteral("main"), pc2);
  QApplication::processEvents();
  QVERIFY(tabMgr->isVisible() && disasm->isVisible());
  QCOMPARE(disasm->currentAddress(), pc2);

  // Switching back to SOURCE collapses the split cleanly.
  sourceBtn->click();
  QApplication::processEvents();
  QVERIFY2(tabMgr->isVisible() && !disasm->isVisible(),
           "Switching back to SOURCE perspective must collapse the disassembly split");
  mw.hide();
}
