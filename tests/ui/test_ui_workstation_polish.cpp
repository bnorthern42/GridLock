/**
 * @file test_ui_workstation_polish.cpp
 * @brief Headless QTest coverage for two-tier UI/code typography, AppearanceSettingsPage INI persistence,
 *        and zero-clipping #MainToolbar layout across all perspectives.
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QJsonArray>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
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

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "ui/dialogs/preferences/AppearanceSettingsPage.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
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
