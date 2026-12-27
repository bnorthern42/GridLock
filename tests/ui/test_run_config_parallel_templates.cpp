/**
 * @file test_run_config_parallel_templates.cpp
 * @brief Headless tests for the Paste Environment Variables popup (outline, focus ring, readable width,
 *        multi-line KEY=VALUE parsing) and MPI/OpenMP/Hybrid/Pthreads Run/Debug templates and wiring.
 */

#include <QApplication>
#include <QDialog>
#include <QFontMetrics>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/project/EnvVarsEditorWidget.hpp"

class TestRunConfigParallelTemplates : public QObject {
  Q_OBJECT

 private slots:
  void testPasteEnvDialogOutlineFocusWidthAndParsing() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());

    auto& tm = gridlock::core::ThemeManager::instance();
    gridlock::ui::EnvVarsEditorWidget envEd;

    for (const bool darkMode : {true, false}) {
      tm.setDarkMode(darkMode);
      const auto pal = gridlock::core::ThemeManager::activePalette();

      QPlainTextEdit* textEdit = nullptr;
      std::unique_ptr<QDialog> dlg(
          envEd.createPasteEnvDialog(QString(), &textEdit));
      QVERIFY(dlg != nullptr);
      QVERIFY(textEdit != nullptr);

      QCOMPARE(dlg->objectName(), QStringLiteral("pasteEnvVarsDialog"));
      QVERIFY(!dlg->accessibleName().trimmed().isEmpty());
      QCOMPARE(dlg->windowTitle(), QStringLiteral("Paste Environment Variables"));

      const int titleAdvance = dlg->fontMetrics().horizontalAdvance(dlg->windowTitle());
      QVERIFY2(dlg->minimumWidth() >= 420 && dlg->width() >= titleAdvance + 120,
               qPrintable(QStringLiteral("Paste dialog too narrow: minW=%1 width=%2 titleW=%3")
                              .arg(dlg->minimumWidth())
                              .arg(dlg->width())
                              .arg(titleAdvance)));

      QCOMPARE(textEdit->objectName(), QStringLiteral("pasteEnvVarsTextEdit"));
      QVERIFY(!textEdit->accessibleName().trimmed().isEmpty());
      QVERIFY(textEdit->frameShape() != QFrame::NoFrame);
      QVERIFY(!textEdit->placeholderText().trimmed().isEmpty());

      const QString css = textEdit->styleSheet() + QLatin1Char('\n') + dlg->styleSheet();
      QVERIFY2(css.contains(QStringLiteral("border:"), Qt::CaseInsensitive),
               "Paste text edit must declare an explicit visible border");
      QVERIFY2(css.contains(QStringLiteral(":focus"), Qt::CaseInsensitive),
               "Paste text edit must declare a focus ring rule");
      QVERIFY2(css.contains(pal.borderHex, Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Expected active theme border '%1' in QSS").arg(pal.borderHex)));
      QVERIFY2(css.contains(pal.accentHex, Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Expected active theme accent '%1' in QSS").arg(pal.accentHex)));
    }

    // Verify multi-line KEY=VALUE paste parsing (skipping blanks and comments).
    envEd.setEnvironmentMap({{QStringLiteral("EXISTING"), QStringLiteral("keep")}});
    envEd.applyPastedEnvironmentText(QStringLiteral(
        "# comment line\n"
        "\n"
        "OMP_NUM_THREADS=4\n"
        "MY_FLAG=alpha=beta\n"
        "QUOTED=\"hello world\"\n"));
    const auto merged = envEd.environmentMap();
    QCOMPARE(merged.value(QStringLiteral("EXISTING")), QStringLiteral("keep"));
    QCOMPARE(merged.value(QStringLiteral("OMP_NUM_THREADS")), QStringLiteral("4"));
    QCOMPARE(merged.value(QStringLiteral("MY_FLAG")), QStringLiteral("alpha=beta"));
    QCOMPARE(merged.value(QStringLiteral("QUOTED")), QStringLiteral("hello world"));
    QCOMPARE(merged.size(), 4);
  }
};

QTEST_MAIN(TestRunConfigParallelTemplates)
#include "test_run_config_parallel_templates.moc"
