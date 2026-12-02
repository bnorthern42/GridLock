/**
 * @file test_ui_workstation_polish.cpp
 * @brief Headless QTest coverage for two-tier UI/code typography, AppearanceSettingsPage INI persistence,
 *        and zero-clipping #MainToolbar layout across all perspectives.
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>

#include "core/binary/ElfBinaryInspector.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/preferences/AppearanceSettingsPage.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/docks/CallStackDockWidget.hpp"
#include "ui/docks/TerminalDockWidget.hpp"
#include "ui/docks/TerminalSessionContainer.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/memory/RegisterView.hpp"
#include "ui/widgets/console/GdbConsoleWidget.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "ui/widgets/mpi/MpiDiagnosticsWidget.hpp"

void TestMainWindowUI::testTwoTierTypographyAndUnclippedToolbarControls() {
  QTemporaryDir cfgDir;
  QTemporaryDir wsDir;
  QVERIFY(cfgDir.isValid() && wsDir.isValid());

  const QByteArray prevTestCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWorkspace = gridlock::core::ConfigManager::instance().workspacePath();
  const bool prevTestMode = QStandardPaths::isTestModeEnabled();

  struct EnvRestoreGuard {
    QByteArray testCfg;
    QString workspace;
    bool testMode;
    ~EnvRestoreGuard() {
      if (testCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", testCfg);
      QStandardPaths::setTestModeEnabled(testMode);
      gridlock::core::ConfigManager::instance().setWorkspace(workspace);
      gridlock::core::ThemeManager::instance().applyThemeAndFonts();
    }
  } envGuard{prevTestCfg, prevWorkspace, prevTestMode};

  QStandardPaths::setTestModeEnabled(true);
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
  gridlock::core::ThemeManager::instance().applyThemeAndFonts();

  const QString sampleSrc = wsDir.filePath(QStringLiteral("polish_probe.cpp"));
  {
    QFile f(sampleSrc);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("int main() { return 0; }\n");
  }

  gridlock::ui::MainWindow mw;
  mw.resize(1280, 800);
  QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
  mw.loadSourceFile(sampleSrc);
  mw.show();
  QApplication::processEvents();

  auto verifyProportionalUiChrome = [](QWidget* widget, const QString& label) {
    QVERIFY2(widget != nullptr, qPrintable(QStringLiteral("Missing UI chrome widget: %1").arg(label)));
    widget->ensurePolished();
    const QFont f = widget->font();
    const QFontInfo fi(f);
    QVERIFY2(!fi.fixedPitch(),
             qPrintable(QStringLiteral("%1 leaked monospace font '%2' (resolved '%3')")
                            .arg(label, f.family(), fi.family())));
    QVERIFY2(f.pointSizeF() >= 9.0,
             qPrintable(QStringLiteral("%1 font size %2pt < 9pt").arg(label).arg(f.pointSizeF())));
  };

  auto verifyMonospaceCodeView = [](QWidget* widget, const QString& label) {
    QVERIFY2(widget != nullptr, qPrintable(QStringLiteral("Missing code view widget: %1").arg(label)));
    widget->ensurePolished();
    const QFont f = widget->font();
    const QFontInfo fi(f);
    QVERIFY2(fi.fixedPitch(),
             qPrintable(QStringLiteral("%1 did not resolve to fixed-pitch code font (family='%2', resolved='%3')")
                            .arg(label, f.family(), fi.family())));
  };

  // 1. Two-tier font separation under default workstation settings.
  auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
  QVERIFY(bottomTabs && bottomTabs->tabBar());
  verifyProportionalUiChrome(bottomTabs->tabBar(), QStringLiteral("BottomConsoleTabs QTabBar"));

  auto* projectTree = mw.projectExplorerWidget() ? mw.projectExplorerWidget()->findChild<QTreeView*>() : nullptr;
  auto* variablesTree = mw.variablesDockWidget() ? mw.variablesDockWidget()->findChild<QTreeView*>() : nullptr;
  verifyProportionalUiChrome(projectTree, QStringLiteral("ProjectExplorer QTreeView"));
  verifyProportionalUiChrome(variablesTree, QStringLiteral("VariablesDock QTreeView"));

  auto* callStackTable = mw.callStackDockWidget()
                             ? mw.callStackDockWidget()->findChild<QTableWidget*>(QStringLiteral("callStackTable"))
                             : nullptr;
  auto* buildDiagTable = mw.buildDiagnosticsDock()
                             ? mw.buildDiagnosticsDock()->findChild<QTableWidget*>(QStringLiteral("buildDiagnosticsTable"))
                             : nullptr;
  auto* mpiWaitTable = mw.mpiDiagnosticsWidget()
                           ? mw.mpiDiagnosticsWidget()->findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"))
                           : nullptr;
  verifyProportionalUiChrome(callStackTable, QStringLiteral("CallStack QTableWidget"));
  verifyProportionalUiChrome(buildDiagTable, QStringLiteral("BuildDiagnostics QTableWidget"));
  verifyProportionalUiChrome(mpiWaitTable, QStringLiteral("MpiDiagnostics QTableWidget"));
  verifyProportionalUiChrome(mw.statusBar(), QStringLiteral("MainWindow QStatusBar"));

  auto* mainTb = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
  QVERIFY(mainTb != nullptr);
  for (QToolButton* btn : mainTb->findChildren<QToolButton*>()) {
    if (!btn || !btn->isVisible() || btn->objectName() == QLatin1String("qt_toolbar_ext_button")) continue;
    verifyProportionalUiChrome(btn, QStringLiteral("MainToolbar %1 (%2)").arg(btn->objectName(), btn->text()));
  }

  // Code, disassembly, hex memory, registers, terminal, GDB console, and VariableTreeModel data cells must be monospace.
  verifyMonospaceCodeView(mw.sourceCodeView(), QStringLiteral("SourceCodeView"));
  auto* disasmEdit = mw.disassemblyView() ? mw.disassemblyView()->findChild<QPlainTextEdit*>() : nullptr;
  verifyMonospaceCodeView(disasmEdit, QStringLiteral("DisassemblyView linear editor"));
  auto* hexDumpEdit = mw.memView() ? mw.memView()->findChild<QTextEdit*>(QStringLiteral("cutterHexDumpEdit")) : nullptr;
  verifyMonospaceCodeView(hexDumpEdit, QStringLiteral("MemView hex dump"));
  auto* regTable = mw.registerView() ? mw.registerView()->findChild<QTableWidget*>(QStringLiteral("cutterRegisterTable")) : nullptr;
  verifyMonospaceCodeView(regTable, QStringLiteral("RegisterView table"));
  QWidget* termTarget = mw.terminalSessionContainer() && mw.terminalSessionContainer()->activeTerminal()
                            ? static_cast<QWidget*>(mw.terminalSessionContainer()->activeTerminal())
                            : static_cast<QWidget*>(mw.terminalDock());
  verifyMonospaceCodeView(termTarget, QStringLiteral("TerminalDockWidget"));
  auto* gdbViewport = mw.gdbConsoleWidget()
                          ? mw.gdbConsoleWidget()->findChild<QPlainTextEdit*>(QStringLiteral("gdbConsoleViewport"))
                          : nullptr;
  verifyMonospaceCodeView(gdbViewport, QStringLiteral("GdbConsoleWidget viewport"));

  {
    gridlock::VariableTreeModel varModel(nullptr);
    QJsonArray locals;
    QJsonObject entry;
    entry.insert(QStringLiteral("name"), QStringLiteral("rank_count"));
    entry.insert(QStringLiteral("value"), QStringLiteral("8"));
    entry.insert(QStringLiteral("type"), QStringLiteral("int"));
    entry.insert(QStringLiteral("variablesReference"), 0);
    locals.append(entry);
    varModel.onLocalsUpdated(0, 0, locals);
    QCOMPARE(varModel.rowCount(), 1);

    const QVariant nameFontVar = varModel.data(varModel.index(0, 0), Qt::FontRole);
    QVERIFY2(!nameFontVar.isValid(), "VariableTreeModel Name column must inherit proportional UI font");
    for (int col : {1, 2}) {
      const QVariant fv = varModel.data(varModel.index(0, col), Qt::FontRole);
      QVERIFY2(fv.isValid() && fv.canConvert<QFont>(), "VariableTreeModel Value/Type must provide codeFont");
      const QFont cf = fv.value<QFont>();
      QVERIFY2(QFontInfo(cf).fixedPitch(),
               qPrintable(QStringLiteral("VariableTreeModel col %1 font '%2' is not fixed-pitch").arg(col).arg(cf.family())));
      QVERIFY2(cf.pointSize() >= 9,
               qPrintable(QStringLiteral("VariableTreeModel col %1 pointSize=%2 < 9").arg(col).arg(cf.pointSize())));
    }
  }

  // 2. AppearanceSettingsPage persistence round-trip via ConfigManager::debuggerSettingsPath() (IniFormat).
  QString chosenUiFamily;
  const int chosenUiSize = 12;
  {
    gridlock::ui::PreferencesDialog prefsDlg(&mw);
    auto* appPage = prefsDlg.findChild<gridlock::ui::AppearanceSettingsPage*>();
    QVERIFY(appPage != nullptr);
    QComboBox* uiFamCombo = nullptr;
    QSpinBox* uiSizeSpin = nullptr;
    for (QComboBox* cb : appPage->findChildren<QComboBox*>()) {
      if (cb->findText(QStringLiteral("Noto Sans"), Qt::MatchFixedString) >= 0 ||
          cb->findText(QStringLiteral("Cantarell"), Qt::MatchFixedString) >= 0 ||
          cb->findText(QStringLiteral("Inter"), Qt::MatchFixedString) >= 0) {
        uiFamCombo = cb;
        break;
      }
    }
    for (QSpinBox* sb : appPage->findChildren<QSpinBox*>()) {
      if (sb->maximum() == 32) {
        uiSizeSpin = sb;
        break;
      }
    }
    QVERIFY(uiFamCombo != nullptr && uiSizeSpin != nullptr);
    for (const QString& candidate : {QStringLiteral("Cantarell"), QStringLiteral("Noto Sans"), QStringLiteral("DejaVu Sans")}) {
      const int idx = uiFamCombo->findText(candidate, Qt::MatchFixedString);
      if (idx >= 0) {
        uiFamCombo->setCurrentIndex(idx);
        chosenUiFamily = candidate;
        break;
      }
    }
    QVERIFY2(!chosenUiFamily.isEmpty(), "Expected at least one proportional UI sans font in AppearanceSettingsPage");
    uiSizeSpin->setValue(chosenUiSize);

    auto* bb = prefsDlg.findChild<QDialogButtonBox*>();
    QVERIFY(bb && bb->button(QDialogButtonBox::Apply));
    bb->button(QDialogButtonBox::Apply)->click();
    QApplication::processEvents();
  }

  {
    QSettings ini(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    QCOMPARE(ini.value(QStringLiteral("appearance/ui_font_family")).toString(), chosenUiFamily);
    QCOMPARE(ini.value(QStringLiteral("appearance/ui_font_size")).toInt(), chosenUiSize);
  }
  {
    gridlock::ui::PreferencesDialog reopenDlg(&mw);
    auto* appPage = reopenDlg.findChild<gridlock::ui::AppearanceSettingsPage*>();
    QVERIFY(appPage != nullptr);
    QCOMPARE(appPage->uiFontFamily(), chosenUiFamily);
    QCOMPARE(appPage->uiFontSize(), chosenUiSize);
  }

  // Restore default 10pt UI typography before verifying default toolbar geometry budget.
  {
    QSettings ini(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    ini.remove(QStringLiteral("appearance/ui_font_family"));
    ini.remove(QStringLiteral("appearance/ui_font_size"));
    ini.sync();
    gridlock::core::ThemeManager::instance().applyThemeAndFonts();
    mw.propagateThemeToAllWidgets();
    QApplication::processEvents();
  }

  // 3. Zero toolbar control clipping across Source, Debug, Binary, and MPI (ranks=8) at 1280x800,
  //    plus #toolbarLaunchConfigSelector auto-hide when 0 configs exist and show when 1 config exists.
  auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
  auto* lcSelector = mw.findChild<QComboBox*>(QStringLiteral("toolbarLaunchConfigSelector"));
  auto* extBtn = mainTb->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button"));
  QVERIFY(rankSpin != nullptr && lcSelector != nullptr);

  // Zero workspace launch configs -> #toolbarLaunchConfigSelector must auto-hide.
  mw.refreshLaunchConfigSelector();
  QApplication::processEvents();
  QVERIFY2(!lcSelector->isVisible(), "#toolbarLaunchConfigSelector must auto-hide when zero workspace launch configs exist");

  auto checkVisibleToolbarButtons = [&](const QString& perspectiveName) {
    QVERIFY2(!extBtn || !extBtn->isVisible(),
             qPrintable(QStringLiteral("#qt_toolbar_ext_button overflowed in %1 perspective (sizeHint=%2)")
                            .arg(perspectiveName)
                            .arg(mainTb->sizeHint().width())));
    const QList<QToolButton*> buttons = mainTb->findChildren<QToolButton*>();
    for (QToolButton* btn : buttons) {
      if (!btn || !btn->isVisible() || btn->objectName() == QLatin1String("qt_toolbar_ext_button")) continue;
      const QString cleanLabel = btn->text().remove(QLatin1Char('&')).trimmed();
      if (cleanLabel.isEmpty()) continue;
      const int textAdv = btn->fontMetrics().horizontalAdvance(cleanLabel);
      const int minPad = (btn->popupMode() != QToolButton::DelayedPopup) ? 34 : 12;
      QVERIFY2(btn->width() >= textAdv + minPad,
               qPrintable(QStringLiteral("[%1] Clipped QToolButton %2 ('%3'): width=%4 < textAdv(%5)+%6 (sizeHint=%7)")
                              .arg(perspectiveName, btn->objectName(), cleanLabel)
                              .arg(btn->width())
                              .arg(textAdv)
                              .arg(minPad)
                              .arg(btn->sizeHint().width())));
    }
  };

  for (const QString& persp : {QStringLiteral("Source"), QStringLiteral("Debug"), QStringLiteral("Binary")}) {
    rankSpin->setValue(1);
    mw.setWorkspacePerspective(persp);
    QApplication::processEvents();
    checkVisibleToolbarButtons(persp);
    QVERIFY(mw.findChild<QToolButton*>(QStringLiteral("toolbarStepIntoBtn"))->isVisible());
    QVERIFY(mw.findChild<QToolButton*>(QStringLiteral("toolbarContinueBtn"))->isVisible());
    QVERIFY(mw.findChild<QToolButton*>(QStringLiteral("toolbarBuildSplitBtn"))->isVisible());
    QVERIFY(mw.findChild<QToolButton*>(QStringLiteral("toolbarLaunchOptionsBtn"))->isVisible());
  }

  rankSpin->setValue(8);
  mw.setWorkspacePerspective(QStringLiteral("MPI"));
  QApplication::processEvents();
  auto* pauseAllBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarPauseAllRanksBtn"));
  QVERIFY(pauseAllBtn != nullptr && pauseAllBtn->isVisible());
  checkVisibleToolbarButtons(QStringLiteral("MPI"));

  // Adding a workspace launch config must reveal #toolbarLaunchConfigSelector cleanly.
  gridlock::core::LaunchConfiguration cfgEntry;
  cfgEntry.id = QStringLiteral("cfg_polish_smoke");
  cfgEntry.name = QStringLiteral("MPI Smoke");
  cfgEntry.mpiRanks = 4;
  QVERIFY(gridlock::core::LaunchConfigManager::instance().saveForWorkspace(wsDir.path(), {cfgEntry}));
  mw.refreshLaunchConfigSelector();
  QApplication::processEvents();
  QVERIFY2(lcSelector->isVisible(), "#toolbarLaunchConfigSelector must become visible once a workspace launch config is added");
  QCOMPARE(lcSelector->currentText(), QStringLiteral("MPI Smoke"));

  mw.close();
}

void TestMainWindowUI::testRightSidebarTwoZoneTabsAndMinimapCornerOverlay() {
  // Isolate settings so legacy State_v9 persistence test never mutates user/global test settings.
  const QByteArray prevTestCfgDir = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  QTemporaryDir cfgDir;
  QVERIFY(cfgDir.isValid());
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  struct CfgEnvGuard {
    QByteArray prev;
    ~CfgEnvGuard() {
      if (prev.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prev);
    }
  } cfgGuard{prevTestCfgDir};

  gridlock::ui::MainWindow mw;
  mw.resize(1280, 800);
  mw.show();
  QApplication::processEvents();

  auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* regsDock = mw.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
  auto* watchDock = mw.findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
  auto* cstackDock = mw.findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* rackDock = mw.findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
  auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
  QVERIFY(varsDock && regsDock && watchDock && cstackDock && rackDock && rankSpin);

  // 1. Right-Sidebar 2-Zone Topology & Full Tab Labels in Debug and MPI (ranks=8) at 1280x800.
  rankSpin->setValue(8);
  for (const QString& persp : {QStringLiteral("Debug"), QStringLiteral("MPI")}) {
    mw.setWorkspacePerspective(persp);
    QApplication::processEvents();

    const QList<QDockWidget*> upperTabs = mw.tabifiedDockWidgets(varsDock);
    const QList<QDockWidget*> lowerTabs = mw.tabifiedDockWidgets(cstackDock);
    QVERIFY2(upperTabs.contains(regsDock) && upperTabs.contains(watchDock),
             qPrintable(QStringLiteral("[%1] VariablesDock must be tabified with Registers and Watch").arg(persp)));
    QVERIFY2(!upperTabs.contains(cstackDock) && !upperTabs.contains(rackDock),
             qPrintable(QStringLiteral("[%1] Call Stack and Server Rack must reside in the lower right zone").arg(persp)));
    QVERIFY2(lowerTabs.contains(rackDock),
             qPrintable(QStringLiteral("[%1] Call Stack must be tabified with Server Rack in the lower right zone").arg(persp)));

    QSet<QString> seenLabels;
    for (QTabBar* tb : mw.findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
      if (!tb || !tb->isVisible() || tb->count() == 0) continue;
      if (tb->mapTo(&mw, QPoint(0, 0)).x() < mw.width() / 2) continue;
      const QFontMetrics fm(tb->font());
      for (int i = 0; i < tb->count(); ++i) {
        const QString lbl = tb->tabText(i).trimmed();
        seenLabels.insert(lbl);
        const QRect tr = tb->tabRect(i);
        const int textAdv = fm.horizontalAdvance(lbl);
        QVERIFY2(!lbl.contains(QStringLiteral("...")),
                 qPrintable(QStringLiteral("[%1] Truncated right-dock tab label: '%2'").arg(persp, lbl)));
        QVERIFY2(tr.width() >= textAdv + 12,
                 qPrintable(QStringLiteral("[%1] Crushed tab '%2': width=%3 < advance(%4)+12")
                                .arg(persp, lbl)
                                .arg(tr.width())
                                .arg(textAdv)));
      }
    }
    for (const QString& expected : {QStringLiteral("Variables"), QStringLiteral("Registers"),
                                    QStringLiteral("Watch"), QStringLiteral("Call Stack"),
                                    QStringLiteral("Server Rack")}) {
      QVERIFY2(seenLabels.contains(expected),
               qPrintable(QStringLiteral("[%1] Missing full right-sidebar tab label '%2' (seen: %3)")
                              .arg(persp, expected, QStringList(seenLabels.cbegin(), seenLabels.cend()).join(QStringLiteral(", ")))));
    }
  }

  // 2. Legacy State_v9 Un-Jamming: merge >= 4 right-sidebar docks into one tab group, save State_v9, and verify restore un-jams.
  mw.tabifyDockWidget(varsDock, cstackDock);
  mw.tabifyDockWidget(cstackDock, rackDock);
  QApplication::processEvents();
  QVERIFY(mw.tabifiedDockWidgets(varsDock).size() >= 3);
  {
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    s.setValue(QStringLiteral("MainWindow/State_v9"), mw.saveState());
    s.setValue(QStringLiteral("MainWindow/Perspective_v9"), QStringLiteral("Debug"));
    s.sync();
  }
  {
    gridlock::ui::MainWindow mwRestored;
    mwRestored.resize(1280, 800);
    mwRestored.show();
    QApplication::processEvents();
    auto* v2 = mwRestored.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    auto* cs2 = mwRestored.findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
    auto* r2 = mwRestored.findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
    QVERIFY(v2 && cs2 && r2);
    QVERIFY2(!mwRestored.tabifiedDockWidgets(v2).contains(cs2) &&
                 !mwRestored.tabifiedDockWidgets(v2).contains(r2),
             "Startup State_v9 restoration must un-jam >= 4 merged right-sidebar docks into 2 zones");
    QVERIFY2(mwRestored.tabifiedDockWidgets(cs2).contains(r2),
             "Startup State_v9 restoration must keep Call Stack and Server Rack tabified in the lower right zone");
    mwRestored.close();
  }
  // Switching perspectives after a jammed state must also restore the 2-zone split.
  mw.setWorkspacePerspective(QStringLiteral("Debug"));
  QApplication::processEvents();
  QVERIFY(!mw.tabifiedDockWidgets(varsDock).contains(cstackDock));
  QVERIFY(mw.tabifiedDockWidgets(cstackDock).contains(rackDock));

  // 3. CFG Minimap Corner Overlay Placement.
  auto* disasm = mw.disassemblyView();
  QVERIFY(disasm != nullptr);
  mw.setWorkspacePerspective(QStringLiteral("Binary"));
  disasm->updateDisassembly(QStringLiteral(
      "0x00401120: push rbp\n"
      "0x00401121: mov rbp, rsp\n"
      "0x00401124: cmp edi, 0\n"
      "0x00401127: je 0x00401134\n"
      "0x00401129: call 0x00401040\n"
      "0x0040112e: jmp 0x00401138\n"
      "0x00401134: xor eax, eax\n"
      "0x00401138: pop rbp\n"
      "0x00401139: ret\n"));
  QApplication::processEvents();

  auto* mmBtn = disasm->findChild<QPushButton*>(QStringLiteral("cutterMinimapToggleBtn"));
  auto* disasmHdr = disasm->findChild<QWidget*>(QStringLiteral("cutterDisasmHeader"));
  auto* cfgView = disasm->findChild<QGraphicsView*>(QStringLiteral("cutterCfgGraphView"));
  QVERIFY(mmBtn && disasmHdr && cfgView && cfgView->viewport());

  QVERIFY2(mmBtn->parentWidget() == cfgView->viewport(),
           "#cutterMinimapToggleBtn must be parented inside m_cfgView->viewport()");
  QVERIFY2(mmBtn->parentWidget() != disasmHdr,
           "#cutterMinimapToggleBtn must not reside inside #cutterDisasmHeader");

  // Linear and standalone Decompiler modes must hide the minimap toggle pill.
  disasm->setGraphMode(false);
  QApplication::processEvents();
  QVERIFY2(!mmBtn->isVisible(), "#cutterMinimapToggleBtn must be hidden in Linear mode");
  disasm->setDecompilerMode(true);
  QApplication::processEvents();
  QVERIFY2(!mmBtn->isVisible(), "#cutterMinimapToggleBtn must be hidden in standalone Decompiler mode");

  // CFG and SPLIT (CFG+DECOMP) modes must show the pill anchored top-right directly above minimapRect().
  for (bool splitMode : {false, true}) {
    if (splitMode) disasm->setSplitGraphDecompilerMode(true);
    else disasm->setGraphMode(true);
    disasm->setGraphMinimapVisible(true);
    QApplication::processEvents();

    QVERIFY2(mmBtn->isVisible() && mmBtn->isChecked(),
             "#cutterMinimapToggleBtn must be visible and checked when CFG view is active");
    const QRect vp = cfgView->viewport()->rect();
    const QRect btnRect = mmBtn->geometry();
    const QRect mmRect = disasm->minimapRect();
    QVERIFY(!mmRect.isEmpty());
    QVERIFY2(btnRect.right() <= vp.right() - 4 && btnRect.top() <= vp.top() + 16,
             qPrintable(QStringLiteral("Minimap button rect (%1,%2 %3x%4) not anchored top-right of viewport (%5x%6)")
                            .arg(btnRect.x()).arg(btnRect.y()).arg(btnRect.width()).arg(btnRect.height())
                            .arg(vp.width()).arg(vp.height())));
    QVERIFY2(btnRect.bottom() <= mmRect.top(),
             qPrintable(QStringLiteral("Minimap button bottom (%1) overlaps minimapRect top (%2)")
                            .arg(btnRect.bottom()).arg(mmRect.top())));

    // Toggling the minimap off and on must not shift #cutterMinimapToggleBtn's geometry.
    mmBtn->click();
    QApplication::processEvents();
    QVERIFY(!disasm->isGraphMinimapVisible() && disasm->minimapRect().isEmpty());
    QCOMPARE(mmBtn->geometry(), btnRect);
    mmBtn->click();
    QApplication::processEvents();
    QVERIFY(disasm->isGraphMinimapVisible() && !disasm->minimapRect().isEmpty());
    QCOMPARE(mmBtn->geometry(), btnRect);
  }

  mw.close();
}

void TestMainWindowUI::testSimultaneousSourceAndDisassemblySplitSync() {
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

  gridlock::ui::MainWindow mw;
  mw.resize(1440, 900);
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

  mw.close();
}

void TestMainWindowUI::testEditMenuRevertPatchesAndUnclippedSplitHeaders() {
  QTemporaryDir cfgDir;
  QVERIFY(cfgDir.isValid());
  const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  struct EnvGuard { QByteArray prevCfg; ~EnvGuard() { if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR"); else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg); } } guard{prevCfg};

  gridlock::ui::MainWindow mw;
  mw.resize(1280, 800); mw.show(); QApplication::processEvents();
  auto* disasm = mw.disassemblyView(); QVERIFY(disasm != nullptr);
  auto* disasmHdr = disasm->findChild<QWidget*>(QStringLiteral("cutterDisasmHeader"));
  auto* editMenu = mw.findChild<QMenu*>(QStringLiteral("menuEdit"));
  QVERIFY2(disasmHdr && editMenu, "#cutterDisasmHeader and #menuEdit must exist");

  // 1. Edit Menu & Context Menu Placement (no permanent Revert All Patches button in #cutterDisasmHeader).
  for (QPushButton* btn : disasmHdr->findChildren<QPushButton*>()) {
    QVERIFY2(!btn->text().contains(QStringLiteral("Revert"), Qt::CaseInsensitive) &&
                 btn->objectName() != QLatin1String("disasmRevertPatchesBtn") &&
                 btn->objectName() != QLatin1String("cutterRevertPatchesBtn"),
             "#cutterDisasmHeader must not house a permanent Revert All Patches button");
  }
  QAction* revertAct = nullptr;
  for (QAction* act : editMenu->actions()) {
    if (act && act->objectName() == QLatin1String("edit.revert_all_patches")) { revertAct = act; break; }
  }
  QVERIFY2(revertAct != nullptr, "#menuEdit must contain edit.revert_all_patches action");
  QVERIFY(!disasm->hasActivePatches() && !revertAct->isEnabled());

  mw.loadPreviewFixture();
  QVERIFY(disasm->patchInstruction(0x00401155ULL, QStringLiteral("31 c0")));
  QVERIFY(disasm->hasActivePatches() && revertAct->isEnabled());
  revertAct->trigger(); QApplication::processEvents();
  QVERIFY(!disasm->hasActivePatches() && !revertAct->isEnabled());
  QVERIFY(disasm->contextActionNamesForAddress(0x00401155ULL).contains(QStringLiteral("Revert All Patches")));

  gridlock::ui::CommandPaletteDialog pal(&mw);
  pal.populateFromMainWindow(&mw);
  pal.setFilterText(QStringLiteral("> Revert All"));
  QVERIFY2(pal.resultCount() > 0, "Command Palette must expose Revert All Binary Patches");

  // 2. Unclipped #disasmModeBadge in 1280x800 side-by-side split view.
  mw.toggleDisassemblySplit(); QApplication::processEvents();
  auto* badge = disasmHdr->findChild<QLabel*>(QStringLiteral("disasmModeBadge"));
  QVERIFY2(badge != nullptr, "#disasmModeBadge must exist inside #cutterDisasmHeader");
  for (const QPair<int, QString>& modeCase : {QPair<int, QString>{0, QStringLiteral("DISASM")},
                                              QPair<int, QString>{1, QStringLiteral("CFG")},
                                              QPair<int, QString>{2, QStringLiteral("DECOMP")}}) {
    if (modeCase.first == 0) disasm->setGraphMode(false);
    else if (modeCase.first == 1) disasm->setGraphMode(true);
    else disasm->setDecompilerMode(true);
    QApplication::processEvents();
    const int minReq = badge->fontMetrics().horizontalAdvance(badge->text()) + 8;
    QVERIFY(badge->isVisible() && badge->text() == modeCase.second);
    QVERIFY2(badge->width() >= minReq, qPrintable(QStringLiteral("#disasmModeBadge '%1' clipped: %2 < %3").arg(badge->text()).arg(badge->width()).arg(minReq)));
  }

  // 3. Unclipped CallStackDockWidget controls at 280px right-dock width.
  mw.setWorkspacePerspective(QStringLiteral("Debug"));
  auto* cstackDock = mw.findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* cstackWidget = mw.findChild<gridlock::ui::CallStackDockWidget*>();
  QVERIFY(cstackDock && cstackWidget);
  mw.resizeDocks({cstackDock}, {280}, Qt::Horizontal); cstackWidget->resize(280, 320); QApplication::processEvents();
  auto* singleBtn = cstackWidget->findChild<QToolButton*>(QStringLiteral("callStackModeSingleBtn"));
  auto* mergedBtn = cstackWidget->findChild<QToolButton*>(QStringLiteral("callStackModeMergedBtn"));
  auto* ompCheck = cstackWidget->findChild<QCheckBox*>(QStringLiteral("callStackCollapseOmpCheck"));
  auto* hdrBar = cstackWidget->findChild<QWidget*>(QStringLiteral("callStackHeaderBar"));
  QVERIFY(singleBtn && mergedBtn && ompCheck && hdrBar);
  QVERIFY(singleBtn->text() == QLatin1String("Single") && mergedBtn->text() == QLatin1String("Merged") && ompCheck->text() == QLatin1String("Hide OMP"));
  for (QAbstractButton* btn : {static_cast<QAbstractButton*>(singleBtn), static_cast<QAbstractButton*>(mergedBtn), static_cast<QAbstractButton*>(ompCheck)}) {
    const int reqW = btn->fontMetrics().horizontalAdvance(btn->text()) + 8;
    QVERIFY2(btn->isVisible() && btn->width() >= reqW && btn->geometry().right() <= hdrBar->rect().right(),
             qPrintable(QStringLiteral("CallStack control '%1' clipped at 280px: w=%2 req=%3 right=%4 barRight=%5")
                            .arg(btn->text()).arg(btn->width()).arg(reqW).arg(btn->geometry().right()).arg(hdrBar->rect().right())));
  }
  mw.close();
}
