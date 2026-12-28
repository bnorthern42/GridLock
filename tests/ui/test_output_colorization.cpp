#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QPlainTextEdit>
#include <QProcessEnvironment>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <QtTest/QtTest>

#include "ScopedEnvGuard.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "core/text/AnsiColorParser.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/widgets/console/GdbConsoleWidget.hpp"
#include "ui/widgets/console/GdbOutputColorizer.hpp"

using namespace gridlock;
using namespace gridlock::core;
using namespace gridlock::core::managers;
using namespace gridlock::core::text;
using namespace gridlock::ui;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

QVector<QTextCharFormat> collectCharFormats(QPlainTextEdit* edit) {
  QVector<QTextCharFormat> out;
  if (!edit) return out;
  QTextDocument* doc = edit->document();
  for (QTextBlock blk = doc->begin(); blk.isValid(); blk = blk.next()) {
    for (auto it = blk.begin(); !it.atEnd(); ++it) {
      const QTextFragment frag = it.fragment();
      if (frag.isValid() && !frag.text().trimmed().isEmpty()) {
        out.append(frag.charFormat());
      }
    }
  }
  return out;
}

bool hasForegroundColor(QPlainTextEdit* edit, const QColor& expected) {
  for (const QTextCharFormat& fmt : collectCharFormats(edit)) {
    if (fmt.foreground().color() == expected) return true;
  }
  return false;
}

bool hasAnyNonDefaultForeground(QPlainTextEdit* edit, const QColor& plainTextCol) {
  for (const QTextCharFormat& fmt : collectCharFormats(edit)) {
    const QColor c = fmt.foreground().color();
    if (c.isValid() && c != plainTextCol) return true;
  }
  return false;
}

bool allForegroundsEqual(QPlainTextEdit* edit, const QColor& expected) {
  const auto fmts = collectCharFormats(edit);
  if (fmts.isEmpty()) return false;
  for (const QTextCharFormat& fmt : fmts) {
    if (fmt.foreground().color() != expected) return false;
  }
  return true;
}

}  // namespace

class TestOutputColorization : public QObject {
  Q_OBJECT

 private:
  QTemporaryDir m_cfgDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgEnv;
  std::unique_ptr<ScopedEnvGuard> m_noColorEnv;

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    m_cfgEnv = std::make_unique<ScopedEnvGuard>("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    m_noColorEnv = std::make_unique<ScopedEnvGuard>("NO_COLOR");
    ConfigManager::s_configDirOverride() = m_cfgDir.path();
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  }

  void cleanupTestCase() {
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    ConfigManager::s_configDirOverride().clear();
    m_noColorEnv.reset();
    m_cfgEnv.reset();
  }

  void testAnsiParsingStrippingContrastAndHtmlSafety() {
    const auto darkPal = ThemeManager::paletteForTheme(QStringLiteral("gridlock_slate"));
    const auto lightPal = ThemeManager::paletteForTheme(QStringLiteral("daylight_light"));

    const QString payload =
        QStringLiteral("\x1b[1;31merror:\x1b[0m foo.cpp:12:5 \x1b]0;xterm-title\x07\x1b[2K<script>alert(1)</script>");

    // 1. Strip ANSI removes CSI, OSC, and leaves HTML-like payload literally intact.
    const QString stripped = stripAnsi(payload);
    QVERIFY(!stripped.contains(QChar(0x1Bu)));
    QVERIFY(!stripped.contains(QChar(0x07u)));
    QVERIFY(!stripped.contains(QStringLiteral("xterm-title")));
    QCOMPARE(stripped, QStringLiteral("error: foo.cpp:12:5 <script>alert(1)</script>"));

    // 2. Color ON renders error foreground + bold/demibold and literal HTML text.
    QPlainTextEdit onEdit;
    QTextCursor onCur(onEdit.document());
    QTextCharFormat baseFmt;
    baseFmt.setForeground(QColor(darkPal.textHex));
    appendAnsiFormattedText(onCur, payload, true, darkPal, baseFmt);
    QVERIFY(!onEdit.toPlainText().contains(QChar(0x1Bu)));
    QVERIFY(onEdit.toPlainText().contains(QStringLiteral("<script>alert(1)</script>")));
    const auto onFmts = collectCharFormats(&onEdit);
    QVERIFY(!onFmts.isEmpty());
    QVERIFY(onFmts.first().fontWeight() >= QFont::DemiBold);
    QVERIFY(onFmts.first().foreground().color() != QColor(darkPal.textHex));
    QVERIFY(ThemeManager::ThemePalette::wcagContrastRatio(onFmts.first().foreground().color(),
                                                          QColor(darkPal.canvasHex)) >= 4.5);

    // 3. Color OFF strips ANSI cleanly and renders strictly plain theme foreground.
    QPlainTextEdit offEdit;
    QTextCursor offCur(offEdit.document());
    appendAnsiFormattedText(offCur, payload, false, darkPal, baseFmt);
    QVERIFY(!offEdit.toPlainText().contains(QChar(0x1Bu)));
    QVERIFY(offEdit.toPlainText().contains(QStringLiteral("<script>alert(1)</script>")));
    QVERIFY(allForegroundsEqual(&offEdit, QColor(darkPal.textHex)));

    // 4. 256-color and 24-bit RGB contrast adjustment works on both dark and light themes.
    const AnsiColorSpec darkBlueRgb{AnsiColorSpec::Kind::Rgb, 0, 0x05, 0x05, 0x20};
    const QColor darkSafe = resolveAnsiColor(darkBlueRgb, darkPal, true);
    QVERIFY(ThemeManager::ThemePalette::wcagContrastRatio(darkSafe, QColor(darkPal.canvasHex)) >= 4.5);

    const AnsiColorSpec brightYellow256{AnsiColorSpec::Kind::Indexed256, 226, 0, 0, 0};
    const QColor lightSafe = resolveAnsiColor(brightYellow256, lightPal, true);
    QVERIFY(ThemeManager::ThemePalette::wcagContrastRatio(lightSafe, QColor(lightPal.canvasHex)) >= 4.5);
  }

  void testDiagnosticParserImmunityToAnsiColors() {
    const QString plainOut = QStringLiteral(
        "src/foo.cpp:12:5: error: use of undeclared identifier 'bar'\n"
        "src/foo.cpp:19:9: warning: unused variable 'tmp' [-Wunused-variable]\n");
    const QString coloredOut = QStringLiteral(
        "\x1b[01m\x1b[Ksrc/foo.cpp:12:5:\x1b[m\x1b[K \x1b[01;31m\x1b[Kerror:\x1b[m\x1b[K use of undeclared identifier 'bar'\n"
        "\x1b[01m\x1b[Ksrc/foo.cpp:19:9:\x1b[m\x1b[K \x1b[01;35m\x1b[Kwarning:\x1b[m\x1b[K unused variable 'tmp' [-Wunused-variable]\n");

    CompilerDiagnosticParser plainParser;
    plainParser.feedChunk(plainOut);
    plainParser.flush();

    CompilerDiagnosticParser coloredParser;
    coloredParser.feedChunk(coloredOut);
    coloredParser.flush();

    const auto plainDiags = plainParser.diagnostics();
    const auto coloredDiags = coloredParser.diagnostics();
    QCOMPARE(coloredDiags.size(), plainDiags.size());
    QCOMPARE(coloredDiags.size(), 2);
    for (int i = 0; i < plainDiags.size(); ++i) {
      const auto& p = plainDiags.at(i);
      const auto& c = coloredDiags.at(i);
      QCOMPARE(c.filePath, p.filePath);
      QCOMPARE(c.line, p.line);
      QCOMPARE(c.column, p.column);
      QCOMPARE(c.severity, p.severity);
      QCOMPARE(c.message, p.message);
    }
  }

  void testBuildRawLogAndDiagnosticsTableTogglesAndEnvGating() {
    auto& cfg = ConfigManager::instance();
    cfg.setColorizeBuildRawLog(true);
    cfg.setColorizeBuildDiagnosticsTable(true);
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    const auto pal = ThemeManager::activePalette();

    BuildDiagnosticsDockWidget dock;
    dock.feedBuildOutput(QStringLiteral(
        "\x1b[1;31mmain.cpp:42:7: error:\x1b[0m expected ';' after expression <tag>\n"
        "\x1b[1;33mmain.cpp:45:3: warning:\x1b[0m unused variable 'k'\n"));

    // Raw log: zero raw ESC characters, colored spans present, HTML literal preserved.
    QVERIFY(!dock.rawLogText().contains(QChar(0x1Bu)));
    QVERIFY(dock.rawLogText().contains(QStringLiteral("<tag>")));
    QVERIFY(hasAnyNonDefaultForeground(dock.rawLogView(), QColor(pal.textHex)));

    // Toggle raw log colorization OFF live: preserves text and removes ANSI coloring.
    dock.setColorizeRawLog(false);
    QVERIFY(!dock.rawLogText().contains(QChar(0x1Bu)));
    QVERIFY(dock.rawLogText().contains(QStringLiteral("expected ';'")));
    QVERIFY(allForegroundsEqual(dock.rawLogView(), QColor(pal.textHex)));

    // Toggle back ON live: colors return.
    dock.setColorizeRawLog(true);
    QVERIFY(hasAnyNonDefaultForeground(dock.rawLogView(), QColor(pal.textHex)));

    // Diagnostics table: color ON tints Error/Warning distinctly while keeping icon + exact text.
    QTableWidget* table = dock.diagnosticsTable();
    QVERIFY(table != nullptr);
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(0, 0)->text(), QStringLiteral("Error"));
    QCOMPARE(table->item(1, 0)->text(), QStringLiteral("Warning"));
    QVERIFY(!table->item(0, 0)->icon().isNull());
    QVERIFY(!table->item(1, 0)->icon().isNull());
    QCOMPARE(table->item(0, 0)->foreground().color(), QColor(pal.errorHex));
    QCOMPARE(table->item(1, 0)->foreground().color(), QColor(pal.warningHex));
    QVERIFY(table->item(0, 0)->foreground().color() != QColor(pal.textHex));

    // Toggle diagnostics table colorization OFF live: plain theme text, icon + text retained.
    dock.setColorizeDiagnosticsTable(false);
    QCOMPARE(table->item(0, 0)->text(), QStringLiteral("Error"));
    QCOMPARE(table->item(1, 0)->text(), QStringLiteral("Warning"));
    QVERIFY(!table->item(0, 0)->icon().isNull());
    QVERIFY(!table->item(1, 0)->icon().isNull());
    QCOMPARE(table->item(0, 0)->foreground().color(), QColor(pal.textHex));
    QCOMPARE(table->item(1, 0)->foreground().color(), QColor(pal.textHex));

    // Env/flag gating checks: trusted+enabled, untrusted, disabled, NO_COLOR, non-compiler script.
    {
      QProcessEnvironment env;
      QStringList args = {QStringLiteral("-O2"), QStringLiteral("main.cpp")};
      BuildDiagnosticsDockWidget::applyBuildColorEnvironment(env, args, QStringLiteral("g++"), true, true);
      QCOMPARE(env.value(QStringLiteral("CLICOLOR_FORCE")), QStringLiteral("1"));
      QCOMPARE(env.value(QStringLiteral("CARGO_TERM_COLOR")), QStringLiteral("always"));
      QVERIFY(args.contains(QStringLiteral("-fdiagnostics-color=always")));
    }
    {
      QProcessEnvironment env;
      QStringList args = {QStringLiteral("script.sh")};
      BuildDiagnosticsDockWidget::applyBuildColorEnvironment(env, args, QStringLiteral("/bin/sh"), true, true);
      QCOMPARE(env.value(QStringLiteral("CLICOLOR_FORCE")), QStringLiteral("1"));
      QVERIFY(!args.contains(QStringLiteral("-fdiagnostics-color=always")));
    }
    {
      QProcessEnvironment env;
      QStringList args = {QStringLiteral("main.cpp")};
      BuildDiagnosticsDockWidget::applyBuildColorEnvironment(env, args, QStringLiteral("g++"), true, false);
      QVERIFY(!env.contains(QStringLiteral("CLICOLOR_FORCE")));
      QVERIFY(!args.contains(QStringLiteral("-fdiagnostics-color=always")));
    }
    {
      QProcessEnvironment env;
      env.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
      QStringList args = {QStringLiteral("main.cpp")};
      BuildDiagnosticsDockWidget::applyBuildColorEnvironment(env, args, QStringLiteral("g++"), true, true);
      QVERIFY(!env.contains(QStringLiteral("CLICOLOR_FORCE")));
      QVERIFY(!args.contains(QStringLiteral("-fdiagnostics-color=always")));
    }
  }

  void testGdbOutputColorizationDarkLightAndSafeStyleProbe() {
    auto& cfg = ConfigManager::instance();
    cfg.setColorizeGdbOutput(true);

    for (const QString& themeId : {QStringLiteral("gridlock_slate"), QStringLiteral("daylight_light")}) {
      ThemeManager::instance().applyTheme(themeId, false);
      const auto pal = ThemeManager::activePalette();

      GdbConsoleWidget console;
      console.setColorizeOutput(true);
      console.appendGdbOutput(0, QStringLiteral("~\"#0  main (argc=1) at main.cpp:10\\n\""));
      console.appendGdbOutput(0, QStringLiteral("~\"Breakpoint 1 at 0x401200: file main.cpp, line 10.\\n\""));
      console.appendGdbOutput(0, QStringLiteral("~\"\\033[31mError:\\033[0m <img src=x onerror=alert(1)>\\n\""));
      console.appendDebuggerConsoleOutput(0, QStringLiteral("Fatal: cannot access 0x0"), true);
      console.flushPendingOutputNow();

      const QString rendered = console.consoleViewport()->toPlainText();
      QVERIFY(!rendered.contains(QChar(0x1Bu)));
      QVERIFY(rendered.contains(QStringLiteral("<img src=x onerror=alert(1)>")));
      QVERIFY(hasAnyNonDefaultForeground(console.consoleViewport(), QColor(pal.textHex)));
      const QColor expectedInfo =
          ensureContrastOnBackground(QColor(pal.infoHex), QColor(pal.canvasHex), pal.isDark, 4.5);
      QVERIFY(hasForegroundColor(console.consoleViewport(), expectedInfo));

      // Color OFF strips ANSI and switches every span to plain theme foreground.
      console.setColorizeOutput(false);
      QVERIFY(!console.consoleViewport()->toPlainText().contains(QChar(0x1Bu)));
      QVERIFY(console.consoleViewport()->toPlainText().contains(QStringLiteral("<img src=x onerror=alert(1)>")));
      QVERIFY(allForegroundsEqual(console.consoleViewport(), QColor(pal.textHex)));
    }

    // Quiet MI token 214 (`set style enabled`) never interrupts a running rank, sends cleanly when stopped,
    // and never emits sessionErrorOccurred or error console output on older GDBs.
    GdbRankCoordinator coord;
    coord.initializeMockSession(1, false);
    QSignalSpy errSpy(&coord, &IBackendCoordinator::sessionErrorOccurred);
    QSignalSpy consoleErrSpy(&coord, &IBackendCoordinator::debuggerConsoleOutput);
    QSignalSpy cmdSpy(&coord, &IBackendCoordinator::consoleCommandSent);
    // While rank 0 is Running, setConsoleStyleEnabled should not interrupt the inferior.
    coord.setConsoleStyleEnabled(true);
    QCOMPARE(cmdSpy.count(), 0);
    // Transition mock rank 0 to Stopped via MI async stop record.
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401200\",func=\"main\",file=\"main.cpp\",line=\"10\"}\n"));
    cmdSpy.clear();
    coord.setConsoleStyleEnabled(true);
    QVERIFY(cmdSpy.count() >= 1);
    QVERIFY(cmdSpy.last().at(1).toString().contains(QStringLiteral("214-gdb-set style enabled on")));
    coord.setConsoleStyleEnabled(false);
    QVERIFY(cmdSpy.last().at(1).toString().contains(QStringLiteral("214-gdb-set style enabled off")));
    coord.processGdbOutput(0, QStringLiteral("214^error,msg=\"Undefined set style command\"\n"));
    QCOMPARE(errSpy.count(), 0);
    QCOMPARE(consoleErrSpy.count(), 0);
  }

  void testConfigPersistenceAndPreferencesUiRoundTrip() {
    auto& cfg = ConfigManager::instance();
    cfg.setColorizeBuildRawLog(false);
    cfg.setColorizeBuildDiagnosticsTable(false);
    cfg.setColorizeGdbOutput(false);
    QCOMPARE(cfg.colorizeBuildRawLog(), false);
    QCOMPARE(cfg.colorizeBuildDiagnosticsTable(), false);
    QCOMPARE(cfg.colorizeGdbOutput(), false);

    // Reload staged global config.toml and verify persistence.
    const auto reloadRes = cfg.reloadGlobalConfigStaged();
    QVERIFY(reloadRes.ok);
    QCOMPARE(cfg.colorizeBuildRawLog(), false);
    QCOMPARE(cfg.colorizeBuildDiagnosticsTable(), false);
    QCOMPARE(cfg.colorizeGdbOutput(), false);

    // Verify PreferencesDialog checkboxes, accessibleNames, Apply, and Cancel behavior.
    PreferencesDialog dlg(nullptr, false, 0);
    auto* rawCheck = dlg.findChild<QCheckBox*>(QStringLiteral("prefsColorizeBuildRawCheck"));
    auto* tableCheck = dlg.findChild<QCheckBox*>(QStringLiteral("prefsColorizeBuildTableCheck"));
    auto* gdbCheck = dlg.findChild<QCheckBox*>(QStringLiteral("prefsColorizeGdbOutputCheck"));
    QVERIFY(rawCheck != nullptr);
    QVERIFY(tableCheck != nullptr);
    QVERIFY(gdbCheck != nullptr);
    QVERIFY(!rawCheck->accessibleName().isEmpty());
    QVERIFY(!tableCheck->accessibleName().isEmpty());
    QVERIFY(!gdbCheck->accessibleName().isEmpty());
    QCOMPARE(rawCheck->isChecked(), false);
    QCOMPARE(tableCheck->isChecked(), false);
    QCOMPARE(gdbCheck->isChecked(), false);

    // Unapplied toggle + reject does NOT mutate ConfigManager.
    rawCheck->setChecked(true);
    dlg.reject();
    QCOMPARE(cfg.colorizeBuildRawLog(), false);

    // Apply persists all 3 toggles cleanly.
    rawCheck->setChecked(true);
    tableCheck->setChecked(true);
    gdbCheck->setChecked(true);
    dlg.apply();
    QCOMPARE(cfg.colorizeBuildRawLog(), true);
    QCOMPARE(cfg.colorizeBuildDiagnosticsTable(), true);
    QCOMPARE(cfg.colorizeGdbOutput(), true);
  }
};

QTEST_MAIN(TestOutputColorization)
#include "test_output_colorization.moc"
