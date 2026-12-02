/**
 * @file test_ui_workstation_polish.cpp
 * @brief Headless QTest coverage for simultaneous split Source + Disassembly views and DWARF file-aware sync.
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>

#include "core/binary/ElfBinaryInspector.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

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
