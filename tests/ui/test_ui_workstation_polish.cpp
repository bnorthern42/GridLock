/**
 * @file test_ui_workstation_polish.cpp
 * @brief Headless QTest coverage for simultaneous split Source + Disassembly views and DWARF file-aware sync.
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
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
#include "ui/editor/EditorViewport.hpp"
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
  QAction* toggleDisasmAct = viewMenu->findChild<QAction*>(QStringLiteral("view.toggle_disassembly_split"));
  QVERIFY2(toggleDisasmAct != nullptr, "#menuView must contain view.toggle_disassembly_split action");
  QCOMPARE(gridlock::core::ShortcutManager::instance().shortcutForAction(QStringLiteral("view.toggle_disassembly_split")),
           QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_D));

  QTest::keyClick(&mw, Qt::Key_D, Qt::ControlModifier | Qt::AltModifier);
  QApplication::processEvents();
  QVERIFY2(tabMgr->isVisible() && disasm->isVisible(),
           "Ctrl+Alt+D must make both EditorTabManager and DisassemblyView visible simultaneously");
  QVERIFY(tabMgr->width() > 0 && disasm->width() > 0 &&
          tabMgr->width() >= masterSplit->width() / 5 && disasm->width() >= masterSplit->width() / 5);
  QVERIFY(tabMgr->height() > 0 && disasm->height() > 0 &&
          tabMgr->height() >= masterSplit->height() / 5 && disasm->height() >= masterSplit->height() / 5);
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
  QVERIFY(tabMgr->height() > 0 && disasm->height() > 0 &&
          tabMgr->height() >= masterSplit->height() / 5 && disasm->height() >= masterSplit->height() / 5);

  // Switch editor split to Vertical (Primary / Secondary): MasterHorizontalSplitter adapts to Horizontal.
  tabMgr->splitEditor(Qt::Vertical);
  QApplication::processEvents();
  QCOMPARE(tabMgr->splitOrientation(), Qt::Vertical);
  QCOMPARE(masterSplit->orientation(), Qt::Horizontal);
  QVERIFY(tabMgr->width() > 0 && disasm->width() > 0 &&
          tabMgr->width() >= masterSplit->width() / 5 && disasm->width() >= masterSplit->width() / 5);

  // Tab context menu exposes Open Disassembly Split Right / Down inside Split Editor submenu.
  QMenu tabCtx;
  tabMgr->populateTabBarContextMenu(&tabCtx, tabMgr->primaryTabWidget(), 0);
  QAction* openRightAct = tabCtx.findChild<QAction*>(QStringLiteral("tabActionOpenDisassemblySplitRight"));
  QAction* openDownAct = tabCtx.findChild<QAction*>(QStringLiteral("tabActionOpenDisassemblySplitDown"));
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

void TestMainWindowUI::testModalShortcutIsolationEditRoutingMnemonicsAndFocusRings() {
  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.show();
  QApplication::processEvents();

  // 1. UX-012: All 6 top-level menus expose '&' keyboard mnemonics.
  QVERIFY(mw.menuBar() != nullptr);
  QVERIFY(!mw.menuBar()->isNativeMenuBar());
  QStringList topMenuTitles;
  for (QAction* act : mw.menuBar()->actions()) {
    if (act && act->menu()) topMenuTitles.append(act->menu()->title());
  }
  for (const char* expected : {"&File", "&Edit", "&View", "&Debug", "&Tools", "&Help"}) {
    QVERIFY2(topMenuTitles.contains(QString::fromLatin1(expected)),
             qPrintable(QStringLiteral("Missing mnemonic menu '%1' in [%2]")
                            .arg(QString::fromLatin1(expected), topMenuTitles.join(QStringLiteral(", ")))));
  }

  // 2. UX-004: Zero Ctrl+Shift+R collision; Redock lives canonically in &Window without Ctrl+Shift+R.
  QVERIFY(mw.findChild<QAction*>(QStringLiteral("actionRedockAllFloatingPanels")) == nullptr);
  QVERIFY(mw.findChild<QAction*>(QStringLiteral("actionResetDefaultWindowLayout")) == nullptr);
  auto* windowMenu = mw.findChild<QMenu*>(QStringLiteral("menuWindow"));
  QVERIFY(windowMenu != nullptr);
  emit windowMenu->aboutToShow();
  auto* redockAct = windowMenu->findChild<QAction*>(QStringLiteral("actionWindowRedockAllFloating"));
  QVERIFY(redockAct != nullptr);
  QVERIFY(redockAct->shortcut() != QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
  if (auto* pgShort = mw.findChild<QShortcut*>(QStringLiteral("shortcutReloadPlaygroundPlugin"))) {
    QCOMPARE(pgShort->key(), QKeySequence(QStringLiteral("Ctrl+Alt+Shift+R")));
  }
#endif

  // 3. UX-005: MainWindow::eventFilter() ignores shortcuts when focus is in another window or modal dialog is active.
  if (auto* existingPal = mw.findChild<gridlock::ui::CommandPaletteDialog*>(QStringLiteral("CommandPaletteDialog"))) {
    existingPal->hide();
  }
  {
    QDialog externalDlg(&mw);
    auto* dlgEdit = new QLineEdit(&externalDlg);
    externalDlg.show();
    dlgEdit->setFocus();
    QApplication::processEvents();
    QTest::keyClick(dlgEdit, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    QApplication::processEvents();
    auto* palAfterExternal = mw.findChild<gridlock::ui::CommandPaletteDialog*>(QStringLiteral("CommandPaletteDialog"));
    QVERIFY(!palAfterExternal || !palAfterExternal->isVisible());
    externalDlg.close();
  }
  {
    QDialog modalDlg(&mw);
    modalDlg.setModal(true);
    modalDlg.open();
    QApplication::processEvents();
    QCOMPARE(QApplication::activeModalWidget(), &modalDlg);
    QTest::keyClick(&mw, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    QApplication::processEvents();
    auto* palAfterModal = mw.findChild<gridlock::ui::CommandPaletteDialog*>(QStringLiteral("CommandPaletteDialog"));
    QVERIFY(!palAfterModal || !palAfterModal->isVisible());
    modalDlg.close();
    QApplication::processEvents();
  }

  // 4. UX-006: Edit -> Copy/Paste routes to focused QLineEdit without mutating background SourceCodeView,
  //            and Edit -> Go to Line... prompts for a target line via QInputDialog.
  auto* sv = mw.sourceCodeView();
  QVERIFY(sv != nullptr);
  const QString originalCode = QStringLiteral("int l1 = 1;\nint l2 = 2;\nint l3 = 3;\nint l4 = 4;\nint l5 = 5;\n");
  sv->setPlainText(originalCode);
  sv->goToLine(1);

  QLineEdit childInput(&mw);
  childInput.show();
  mw.activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(&mw));
  childInput.setFocus();
  QApplication::processEvents();
  QCOMPARE(QApplication::focusWidget(), &childInput);
  childInput.setText(QStringLiteral("rank_payload"));
  childInput.selectAll();
  QVERIFY(mw.triggerEditMenuAction(QStringLiteral("Copy")));
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("rank_payload"));

  childInput.setText(QStringLiteral("prefix_"));
  childInput.setCursorPosition(childInput.text().size());
  QVERIFY(mw.triggerEditMenuAction(QStringLiteral("Paste")));
  QCOMPARE(childInput.text(), QStringLiteral("prefix_rank_payload"));
  QCOMPARE(sv->toPlainText(), originalCode);
  childInput.hide();

  bool sawInputDialog = false;
  QTimer::singleShot(0, [&sawInputDialog]() {
    if (auto* inputDlg = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
      sawInputDialog = true;
      inputDlg->setIntValue(4);
      inputDlg->accept();
    }
  });
  QVERIFY(mw.triggerEditMenuAction(QStringLiteral("Go to Line...")));
  QVERIFY(sawInputDialog);
  QCOMPARE(sv->currentLineNumber(), 4);

  // 5. UX-011: Widget-local chrome stylesheets preserve explicit :focus rings.
  auto* mainTb = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
  auto* seekBar = mw.findChild<QLineEdit*>(QStringLiteral("cutterSeekBar"));
  auto* rail = mw.findChild<QWidget*>(QStringLiteral("bottomToolWindowRail"));
  auto* closeBtn = mw.findChild<QToolButton*>(QStringLiteral("windowCloseBtn"));
  QWidget* customHdr = nullptr;
  for (auto* d : mw.findChildren<QDockWidget*>()) {
    if (d && d->titleBarWidget() && d->titleBarWidget()->objectName() == QLatin1String("customDockHeader")) {
      customHdr = d->titleBarWidget();
      break;
    }
  }
  QVERIFY(mainTb && seekBar && rail && closeBtn && customHdr);
  for (QWidget* w : {static_cast<QWidget*>(mainTb), static_cast<QWidget*>(seekBar),
                     rail, static_cast<QWidget*>(closeBtn), customHdr}) {
    QVERIFY2(w->styleSheet().contains(QStringLiteral(":focus")) &&
                 w->styleSheet().contains(QStringLiteral("1.5px solid")),
             qPrintable(QStringLiteral("Widget '%1' missing 1.5px :focus rule").arg(w->objectName())));
  }

  mw.hide();
}

void TestMainWindowUI::testAddressSpaceNavBarReducedMotionAndRunFeedback() {
  QTemporaryDir wsDir;
  QVERIFY(wsDir.isValid());
  auto& cfg = gridlock::core::ConfigManager::instance();
  auto& tm = gridlock::core::ThemeManager::instance();
  const QString prevWs = cfg.workspacePath();
  const bool prevReduced = cfg.reducedMotion();
  const int prevFlash = QApplication::cursorFlashTime();
  QSettings appSettings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  const int prevCodePt = appSettings.value(QStringLiteral("appearance/code_font_size"), 10).toInt();
  struct RestoreGuard {
    gridlock::core::ConfigManager& c;
    gridlock::core::ThemeManager& t;
    QString ws;
    bool rm;
    int flash;
    int codePt;
    ~RestoreGuard() {
      c.setReducedMotion(rm);
      QApplication::setCursorFlashTime(flash > 0 ? flash : 1000);
      QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("appearance/code_font_size"), codePt);
      s.sync();
      t.applyThemeAndFonts();
      c.setWorkspace(ws);
    }
  } restore{cfg, tm, prevWs, prevReduced, prevFlash, prevCodePt};

  const QString sampleSrc = wsDir.filePath(QStringLiteral("nav_sample.cpp"));
  const QString sampleBin = wsDir.filePath(QStringLiteral("nav_sample"));
  {
    QFile f(sampleSrc);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("#include <cstdio>\nint g_data = 42;\nconst char* g_msg = \"hello_gridlock_rodata\";\n"
            "int main() { std::puts(g_msg); return g_data; }\n");
  }
  {
    QProcess cc;
    cc.start(QStringLiteral("g++"), {QStringLiteral("-g"), QStringLiteral("-O0"), sampleSrc, QStringLiteral("-o"), sampleBin});
    QVERIFY(cc.waitForFinished(10000) && cc.exitCode() == 0 && QFileInfo(sampleBin).isExecutable());
  }

  auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 820);
  mw.loadSourceFile(sampleSrc);
  QVERIFY(mw.loadBinaryTarget(sampleBin));
  mw.setWorkspacePerspective(QStringLiteral("Binary"));
  mw.show();
  mw.activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(&mw));
  QApplication::processEvents();

  // 1. UX-009: AddressSpaceNavBar Qt::StrongFocus, font-scaled height, range tooltips, and Left/Right/Enter navigation.
  auto* navBar = mw.findChild<QWidget*>(QStringLiteral("addressNavBar"));
  QVERIFY(navBar != nullptr && navBar->isVisible());
  QCOMPARE(navBar->focusPolicy(), Qt::StrongFocus);
  const int baseNavH = navBar->height();
  QVERIFY(baseNavH >= 20);

  appSettings.setValue(QStringLiteral("appearance/code_font_size"), 18);
  appSettings.sync();
  tm.applyThemeAndFonts();
  mw.propagateThemeToAllWidgets();
  QApplication::processEvents();
  QVERIFY2(navBar->height() > baseNavH,
           qPrintable(QStringLiteral("Expected scaled height > %1, got %2").arg(baseNavH).arg(navBar->height())));
  appSettings.setValue(QStringLiteral("appearance/code_font_size"), prevCodePt);
  appSettings.sync();
  tm.applyThemeAndFonts();
  mw.propagateThemeToAllWidgets();

  navBar->setFocus();
  QApplication::processEvents();
  QVERIFY(navBar->hasFocus());
  const int startSeg = navBar->property("focusedSegmentIndex").toInt();
  const uint64_t startAddr = navBar->property("currentAddress").toULongLong();

  QTest::keyClick(navBar, Qt::Key_Right);
  QApplication::processEvents();
  const int nextSeg = navBar->property("focusedSegmentIndex").toInt();
  QVERIFY2(nextSeg != startSeg, "Right arrow must advance focused visible segment");
  QVERIFY2(navBar->toolTip().contains(QStringLiteral("[0x")) && navBar->toolTip().contains(QStringLiteral(" - 0x")),
           qPrintable(navBar->toolTip()));

  QTest::keyClick(navBar, Qt::Key_Left);
  QApplication::processEvents();
  QCOMPARE(navBar->property("focusedSegmentIndex").toInt(), startSeg);

  QTest::keyClick(navBar, Qt::Key_Right);
  QTest::keyClick(navBar, Qt::Key_Return);
  QApplication::processEvents();
  const uint64_t jumpedAddr = navBar->property("currentAddress").toULongLong();
  QVERIFY2(jumpedAddr != 0ULL && jumpedAddr != startAddr,
           qPrintable(QStringLiteral("Enter must seek to focused segment base (start=0x%1 jumped=0x%2)")
                          .arg(startAddr, 0, 16)
                          .arg(jumpedAddr, 0, 16)));

  // 2. UX-010: Live Reduced Motion propagation to EditorViewport and QApplication::cursorFlashTime().
  auto* sv = mw.sourceCodeView();
  QVERIFY(sv != nullptr && sv->editorViewport() != nullptr);
  auto* vp = sv->editorViewport();

  cfg.setReducedMotion(true);
  QApplication::processEvents();
  QVERIFY(vp->reduced_motion());
  QVERIFY(!vp->is_caret_blink_active());
  QCOMPARE(QApplication::cursorFlashTime(), 0);
  QVERIFY(!(mw.dockOptions() & QMainWindow::AnimatedDocks));

  cfg.setReducedMotion(false);
  QApplication::processEvents();
  QVERIFY(!vp->reduced_motion());
  QVERIFY(QApplication::cursorFlashTime() > 0);
  QVERIFY(bool(mw.dockOptions() & QMainWindow::AnimatedDocks));

  // 3. UX-016 & UX-017: Run disabled/relabeled while session active, Title Case buttons + tooltips, and TUTORIAL BUILD FAILED.
  auto* runAct = mw.findChild<QAction*>(QStringLiteral("actionRunTarget"));
  QVERIFY(runAct != nullptr && runAct->isEnabled());
  QCOMPARE(runAct->text(), QStringLiteral("Run Target"));

  gridlock::GdbRankCoordinator mockCoord;
  mockCoord.initializeMockSession(1, false);
  mw.setCoordinator(&mockCoord);
  QApplication::processEvents();
  QVERIFY(mw.isDebugSessionActive() && mw.isRunButtonLatched());
  QVERIFY(!runAct->isEnabled());
  QCOMPARE(runAct->text(), QStringLiteral("Running"));
  mw.stopTargetWorkflow();
  mw.setCoordinator(nullptr);
  QApplication::processEvents();
  QVERIFY(runAct->isEnabled());
  QCOMPARE(runAct->text(), QStringLiteral("Run Target"));

  auto* copyCmdBtn = mw.findChild<QPushButton*>(QStringLiteral("programOutputCopyCmdBtn"));
  auto* clearOutBtn = mw.findChild<QPushButton*>(QStringLiteral("programOutputClearBtn"));
  auto* wdBrowseBtn = mw.findChild<QPushButton*>(QStringLiteral("launchOptionsWorkDirBrowseBtn"));
  auto* watchIn = mw.findChild<QLineEdit*>(QStringLiteral("watchExpressionInput"));
  auto* addWatchBtn = mw.findChild<QPushButton*>(QStringLiteral("addWatchBtn"));
  QVERIFY(copyCmdBtn && clearOutBtn && wdBrowseBtn && watchIn && addWatchBtn);
  QCOMPARE(copyCmdBtn->text(), QStringLiteral("Copy Cmd"));
  QCOMPARE(clearOutBtn->text(), QStringLiteral("Clear"));
  QVERIFY(!copyCmdBtn->toolTip().isEmpty() && !clearOutBtn->toolTip().isEmpty() &&
          !wdBrowseBtn->toolTip().isEmpty() && !watchIn->toolTip().isEmpty() && !addWatchBtn->toolTip().isEmpty());

  const QString brokenTut = wsDir.filePath(QStringLiteral("broken_tutorial.cpp"));
  {
    QFile f(brokenTut);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("int main() { BROKEN_TUTORIAL_TOKEN_99; return 0; }\n");
  }
  auto* statusLbl = mw.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
  QVERIFY(statusLbl != nullptr);
  mw.onTutorialLaunchRequested(brokenTut);
  QTRY_VERIFY_WITH_TIMEOUT(statusLbl->text().contains(QStringLiteral("TUTORIAL BUILD FAILED")), 8000);

  mw.setWorkspacePerspective(QStringLiteral("Source"));
  mw.hide();
}

