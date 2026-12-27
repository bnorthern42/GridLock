/**
 * @file test_launch_config_style_and_a11y.cpp
 * @brief Headless UI style and accessibility regression tests for Run / Debug Configurations:
 *        keyboard focus rings, semantic footer error indicator, toggle/banner/config.status parity,
 *        font-scaled compact button and sidebar widths, and themed Edit Before Launch Step dialog.
 */

#include <QApplication>
#include <QDialog>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/project/BeforeLaunchStepsWidget.hpp"
#include "ui/dialogs/project/ContainerTargetSettingsWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/MakeAutotoolsProviderSettingsWidget.hpp"
#include "ui/dialogs/project/ProjectDialogStyle.hpp"
#include "ui/dialogs/project/RunConfigParallelSections.hpp"

class TestLaunchConfigStyleAndA11y : public QObject {
  Q_OBJECT

 private slots:
  void testFocusRulesAcrossDarkAndLightThemes() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    auto& tm = gridlock::core::ThemeManager::instance();
    for (const bool darkMode : {true, false}) {
      tm.setDarkMode(darkMode);
      const auto pal = gridlock::core::ThemeManager::activePalette();

      const QString sharedCss = gridlock::ui::workstationDialogStyleSheet();
      QVERIFY2(sharedCss.contains(QStringLiteral("QToolButton:focus")),
               "Shared dialog QSS must define QToolButton:focus");
      QVERIFY2(sharedCss.contains(QStringLiteral("QCheckBox:focus")),
               "Shared dialog QSS must define QCheckBox:focus");
      QVERIFY2(sharedCss.contains(QStringLiteral("QTableWidget:focus")),
               "Shared dialog QSS must define QTableWidget:focus");
      QVERIFY2(sharedCss.contains(pal.accentHex, Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Expected accent '%1' in shared dialog QSS").arg(pal.accentHex)));

      gridlock::ui::RunConfigParallelSections parallelSec;
      parallelSec.applyThemeStyle();
      auto* mpiToggle = parallelSec.findChild<QToolButton*>(QStringLiteral("launchConfigMpiToggle"));
      QVERIFY(mpiToggle != nullptr);
      QVERIFY2(mpiToggle->styleSheet().contains(QStringLiteral(":focus")),
               "Parallel section toggle must include :focus rule");
      QVERIFY2(mpiToggle->styleSheet().contains(pal.accentHex, Qt::CaseInsensitive),
               "Parallel section toggle :focus must use active theme accentHex");
    }
  }

  void testFooterErrorIndicatorPrefixAndPropertyReset() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    auto* statusLbl = dlg.findChild<QLabel*>(QStringLiteral("launchConfigStatusLabel"));
    QVERIFY(statusLbl != nullptr);

    const auto pal = gridlock::core::ThemeManager::activePalette();
    QVERIFY2(dlg.styleSheet().contains(QStringLiteral("[isError=\"true\"]")),
             "LaunchConfigDialog QSS must style [isError=\"true\"]");
    QVERIFY2(dlg.styleSheet().contains(pal.errorHex, Qt::CaseInsensitive),
             "LaunchConfigDialog QSS must use active theme errorHex for error status");

    dlg.showStatusMessage(QStringLiteral("Remote host cannot be empty."), true);
    QCOMPARE(statusLbl->property("isError").toBool(), true);
    QVERIFY2(statusLbl->text().startsWith(QStringLiteral("Error: ")),
             qPrintable(QStringLiteral("Expected 'Error: ' prefix, got: %1").arg(statusLbl->text())));

    // Must not double-prefix when message already begins with "Error:".
    dlg.showStatusMessage(QStringLiteral("Error: Connection refused"), true);
    QCOMPARE(statusLbl->property("isError").toBool(), true);
    QVERIFY(!statusLbl->text().startsWith(QStringLiteral("Error: Error:")));
    QCOMPARE(statusLbl->text(), QStringLiteral("Error: Connection refused"));

    // Resetting back to non-error clears isError and leaves plain text unprefixed.
    dlg.showStatusMessage(QStringLiteral("Ready"), false);
    QCOMPARE(statusLbl->property("isError").toBool(), false);
    QCOMPARE(statusLbl->text(), QStringLiteral("Ready"));
  }

  void testBannerToggleAndConfigStatusBorderParity() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    const auto pal = gridlock::core::ThemeManager::activePalette();
    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    const QString dlgCss = dlg.styleSheet();

    // Tab bar focus and secondary drawer toggles must share themed styling.
    QVERIFY2(dlgCss.contains(QStringLiteral("QTabBar::tab:focus")),
             "Section tabs must declare QTabBar::tab:focus ring");
    QVERIFY2(dlgCss.contains(QStringLiteral("QToolButton#launchConfigHpcToggle")),
             "launchConfigHpcToggle must share section toggle styling");
    QVERIFY2(dlgCss.contains(QStringLiteral("QToolButton#launchConfigBeforeLaunchToggle")),
             "launchConfigBeforeLaunchToggle must share section toggle styling");

    // Trust banner must use warningHex border (not accentHex) and show a non-color warning prefix.
    const QString expectedBannerRule =
        QStringLiteral("QFrame#launchConfigTrustBanner { background-color: %1; border: 1px solid %2;")
            .arg(pal.surfaceHex, pal.warningHex);
    QVERIFY2(dlgCss.contains(expectedBannerRule, Qt::CaseInsensitive),
             qPrintable(QStringLiteral("Expected trust banner warning border '%1'").arg(pal.warningHex)));
    auto* warnPrefix = dlg.findChild<QLabel*>(QStringLiteral("launchConfigTrustWarningPrefix"));
    QVERIFY2(warnPrefix != nullptr && !warnPrefix->text().trimmed().isEmpty(),
             "Trust banner must render an explicit non-color warning prefix label");

    // Make/Autotools config.status QPlainTextEdit must carry a visible 1px solid border rule.
    auto* cfgView = dlg.findChild<QPlainTextEdit*>(QStringLiteral("makeAutotoolsConfigStatusView"));
    QVERIFY(cfgView != nullptr);
    QVERIFY(cfgView->frameShape() != QFrame::NoFrame);
    QVERIFY2(cfgView->styleSheet().contains(QStringLiteral("1px solid"), Qt::CaseInsensitive),
             "makeAutotoolsConfigStatusView must have a visible 1px solid border");
    QVERIFY2(cfgView->styleSheet().contains(pal.borderHex, Qt::CaseInsensitive),
             "makeAutotoolsConfigStatusView border must use active theme borderHex");
  }

  void testFontScaledCompactButtonAndSidebarWidths() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    dlg.addConfigurationFromTemplate(QStringLiteral("hybrid_mpi_openmp"));

    // Left sidebar must not lock a cramped 290px maximum width.
    auto* leftPane = dlg.findChild<QWidget*>(QStringLiteral("launchConfigLeftPane"));
    QVERIFY(leftPane != nullptr);
    QVERIFY2(leftPane->maximumWidth() > 290,
             qPrintable(QStringLiteral("Expected uncapped/relaxed leftPane maxWidth > 290, got %1")
                            .arg(leftPane->maximumWidth())));

    // Compact buttons must have uncapped maximumWidth and accommodate enlarged 14pt fonts.
    const QStringList buttonNames = {
        QStringLiteral("launchConfigAddBtn"),
        QStringLiteral("launchConfigRemoveBtn"),
        QStringLiteral("beforeLaunchAddBtn"),
        QStringLiteral("beforeLaunchRemoveBtn"),
        QStringLiteral("containerTargetRemoveMountBtn"),
        QStringLiteral("launchConfigMpiPreset16Btn"),
        QStringLiteral("launchConfigOmpPresetAutoBtn"),
    };
    const QFont bigFont = gridlock::core::ThemeManager::uiFont(14.0);
    for (const QString& name : buttonNames) {
      auto* btn = dlg.findChild<QPushButton*>(name);
      QVERIFY2(btn != nullptr, qPrintable(QStringLiteral("Missing button: %1").arg(name)));
      QCOMPARE(btn->maximumWidth(), QWIDGETSIZE_MAX);
      const int baseMinW = btn->minimumWidth();
      const int baseTextW = btn->fontMetrics().horizontalAdvance(btn->text());
      QVERIFY2(baseMinW >= baseTextW + 8,
               qPrintable(QStringLiteral("Button '%1' ('%2') too narrow at default font: minW=%3 textW=%4")
                              .arg(name, btn->text())
                              .arg(baseMinW)
                              .arg(baseTextW)));
      btn->setStyleSheet(QStringLiteral("font-size: 14pt;"));
      btn->setFont(bigFont);
      gridlock::ui::configureFontScaledCompactButton(btn);
      const int bigTextW = QFontMetrics(bigFont).horizontalAdvance(btn->text());
      QVERIFY2(btn->minimumWidth() >= bigTextW + 8,
               qPrintable(QStringLiteral("Button '%1' ('%2') too narrow at 14pt: minW=%3 textW=%4")
                              .arg(name, btn->text())
                              .arg(btn->minimumWidth())
                              .arg(bigTextW)));
    }
  }

  void testEditBeforeLaunchStepDialogWidthAndRoundTrip() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());

    gridlock::ui::BeforeLaunchStepsWidget widget;
    QLineEdit* edit = nullptr;
    std::unique_ptr<QDialog> dlg(
        widget.createEditStepDialog(QStringLiteral("Build"), QStringLiteral("-j8"), &edit));
    QVERIFY(dlg != nullptr);
    QVERIFY(edit != nullptr);

    QCOMPARE(dlg->objectName(), QStringLiteral("beforeLaunchEditStepDialog"));
    QVERIFY(!dlg->accessibleName().trimmed().isEmpty());
    QCOMPARE(dlg->windowTitle(), QStringLiteral("Edit Before Launch Step"));
    QCOMPARE(edit->objectName(), QStringLiteral("beforeLaunchEditStepEdit"));
    QVERIFY(!edit->accessibleName().trimmed().isEmpty());
    QCOMPARE(edit->text(), QStringLiteral("-j8"));

    const int titleW = dlg->fontMetrics().horizontalAdvance(dlg->windowTitle());
    QVERIFY2(dlg->minimumWidth() >= 420 && dlg->width() >= titleW + 120,
             qPrintable(QStringLiteral("Edit step dialog too narrow: minW=%1 width=%2 titleW=%3")
                            .arg(dlg->minimumWidth())
                            .arg(dlg->width())
                            .arg(titleW)));

    edit->setText(QStringLiteral("  --target solver  "));
    QCOMPARE(edit->text().trimmed(), QStringLiteral("--target solver"));
  }
};

QTEST_MAIN(TestLaunchConfigStyleAndA11y)
#include "test_launch_config_style_and_a11y.moc"
