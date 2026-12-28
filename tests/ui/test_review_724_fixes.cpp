/**
 * @file test_review_724_fixes.cpp
 * @brief Regression tests and offscreen visual verification harness for Prompt 724
 *        qt-cpp-review & qt-ui-design fixes across Prompts 715-723.
 */

#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSignalSpy>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTest>
#include <QTextCharFormat>

#include "ScopedEnvGuard.hpp"
#include "core/docs/TldrProvider.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/project/ProjectScaffolder.hpp"
#include "core/text/AnsiColorParser.hpp"
#include "core/utils/BufferRecoveryJournal.hpp"
#include "ui/dialogs/preferences/KeyCaptureDialog.hpp"
#include "ui/dialogs/preferences/KeybindingsSettingsPage.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/project/OpenProjectWindowDialog.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/mainwindow/DockOwnershipGuard.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/widgets/ReferenceManualWidget.hpp"

using namespace gridlock;
using namespace gridlock::core;
using namespace gridlock::core::managers;
using namespace gridlock::ui;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

QString canonDir(const QString& p) {
  const QFileInfo fi(p);
  return !fi.canonicalFilePath().isEmpty() ? QDir::cleanPath(fi.canonicalFilePath())
                                           : QDir::cleanPath(fi.absoluteFilePath());
}

void maybeDumpWidget(QWidget* w, const QString& suffix) {
  const QString prefix = qEnvironmentVariable("GRIDLOCK_724_DUMP_PREFIX").trimmed();
  if (prefix.isEmpty() || !w) return;
  QApplication::processEvents();
  const QPixmap pm = w->grab();
  if (!pm.isNull()) {
    (void)pm.save(prefix + QLatin1Char('_') + suffix + QStringLiteral(".png"));
  }
}

}  // namespace

class TestReview724Fixes : public QObject {
  Q_OBJECT

 private:
  std::unique_ptr<QTemporaryDir> m_cfgDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgEnv;

 private slots:
  void initTestCase() {
    m_cfgDir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_cfgDir->isValid());
    m_cfgEnv = std::make_unique<ScopedEnvGuard>("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir->path().toUtf8());
    ConfigManager::instance().setOpenProjectWindowMode(ConfigManager::OpenProjectWindowMode::Ask);
    ThemeManager::instance().setDarkMode(true);
  }

  void cleanupTestCase() {
    ThemeManager::instance().setDarkMode(true);
    {
      QSettings s(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("appearance/ui_font_size"), 10);
      s.sync();
      ThemeManager::invalidateTypographyCache();
    }
    m_cfgEnv.reset();
    m_cfgDir.reset();
  }

  void testMiToken214RegisterNamesNoCollision() {
    GdbRankCoordinator coord;
    coord.initializeMockSession(1, false);
    QSignalSpy regSpy(&coord, &IBackendCoordinator::registersUpdated);
    QSignalSpy errSpy(&coord, &IBackendCoordinator::sessionErrorOccurred);

    // Token 214 carries -data-list-register-names and MUST NOT be dropped by style-toggle token 217.
    coord.processGdbOutput(0, QStringLiteral("214^done,register-names=[\"rax\",\"rbx\",\"rcx\"]\n"));
    coord.processGdbOutput(
        0, QStringLiteral("^done,register-values=[{number=\"0\",value=\"0x1234\"},{number=\"1\",value=\"0x5678\"}]\n"));
    QVERIFY(regSpy.count() >= 1);
    const QJsonArray regs = regSpy.last().at(1).toJsonArray();
    QVERIFY(regs.size() >= 2);
    QCOMPARE(regs.at(0).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("rax"));
    QCOMPARE(regs.at(1).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("rbx"));

    // Token 217 carries optional -gdb-set style enabled on/off and is quietly ignored on error.
    coord.processGdbOutput(0, QStringLiteral("217^error,msg=\"Undefined set style command\"\n"));
    QCOMPARE(errSpy.count(), 0);
  }

  void testTldrHtmlQuotingAndSinglePassArg() {
    docs::TldrPage page;
    page.title = QStringLiteral("printf");
    page.platform = QStringLiteral("common");
    page.descriptionLines << QStringLiteral("Format and print data.");

    docs::TldrExample ex;
    ex.description = QStringLiteral("Print positional args %1 %2 %5 %9 literally");
    ex.commandPlain = QStringLiteral("printf \"%s %d\\n\" hello 42");
    ex.segments = {
        {QStringLiteral("printf \"%s %d\\n\" "), false},
        {QStringLiteral("hello"), true},
        {QStringLiteral(" "), false},
        {QStringLiteral("42"), true},
    };
    page.examples.append(ex);
    page.seeAlsoLinks << QStringLiteral("https://example.org/docs?a=1'b=2");

    const auto pal = ThemeManager::activePalette();
    docs::TldrThemeColors colors;
    colors.isDark = pal.isDark;
    colors.canvasHex = pal.canvasHex;
    colors.surfaceHex = pal.surfaceHex;
    colors.borderHex = pal.borderHex;
    colors.textHex = pal.textHex;
    colors.mutedTextHex = pal.mutedTextHex;
    colors.accentHex = pal.accentHex;
    colors.altRowHex = pal.altRowHex;
    colors.warningHex = pal.warningHex;
    colors.uiFontCss = ThemeManager::uiFontCssStack();
    colors.codeFontCss = ThemeManager::codeFontCssStack();

    // Confirm real ThemeManager font stacks contain single quotes (the exact trigger for C-2).
    QVERIFY(colors.uiFontCss.contains(QLatin1Char('\'')));
    QVERIFY(colors.codeFontCss.contains(QLatin1Char('\'')));

    const QString html = docs::TldrProvider::renderTldrPageHtml(page, colors, true);
    // Double-quoted attributes keep single-quoted font stacks intact without premature closure.
    QVERIFY(html.contains(QStringLiteral("style=\"margin:0;padding:12px 16px;background:")));
    QVERIFY(html.contains(QStringLiteral("font-size:9.5pt;color:")));
    // Single-pass .arg() preserves literal %1 %2 %5 %9 in description AND keeps href="tldr-copy:0".
    QVERIFY(html.contains(QStringLiteral("Print positional args %1 %2 %5 %9 literally")));
    QVERIFY(html.contains(QStringLiteral("href=\"tldr-copy:0\"")));
    // Single quote in seeAlsoLinks is escaped cleanly inside double-quoted href.
    QVERIFY(html.contains(QStringLiteral("&#39;")));
    QVERIFY(!html.contains(QStringLiteral("href='")));
  }

  void testAnsiDimContrastOnExplicitLightBackground() {
    ThemeManager::instance().setDarkMode(true);
    const auto pal = ThemeManager::activePalette();
    text::AnsiStyle st;
    st.dim = true;
    st.fg = text::AnsiColorSpec{text::AnsiColorSpec::Kind::Indexed16, 7};   // light gray foreground
    st.bg = text::AnsiColorSpec{text::AnsiColorSpec::Kind::Indexed16, 15};  // explicit bright white background
    const QTextCharFormat fmt = text::buildTextCharFormat(st, pal, QTextCharFormat());
    const QColor fg = fmt.foreground().color();
    const QColor bg = fmt.background().color();
    QVERIFY(fg.isValid());
    QVERIFY(bg.isValid());
    const double ratio = ThemeManager::ThemePalette::wcagContrastRatio(fg, bg);
    QVERIFY2(ratio >= 3.5,
             qPrintable(QStringLiteral("Expected dim fg/bg contrast >= 3.5 on explicit light bg, got %1").arg(ratio)));
  }

  void testConfigReloadBroadcastsMinimapScrollbarMode() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::Both);
    QObject listenerCtx;
    int calls = 0;
    ConfigManager::MinimapScrollbarMode lastMode = ConfigManager::MinimapScrollbarMode::Both;
    cfg.registerMinimapScrollbarModeListener(
        &listenerCtx, [&](ConfigManager::MinimapScrollbarMode mode) {
          ++calls;
          lastMode = mode;
        });

    const QString globalToml = cfg.configFilePath();
    QVERIFY(!globalToml.isEmpty());
    QVERIFY(QDir().mkpath(QFileInfo(globalToml).absolutePath()));
    QFile f(globalToml);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    f.write("[editor]\nminimap_scrollbar_mode = \"replace_scrollbar\"\n");
    f.close();

    const auto reloadRes = cfg.reloadGlobalConfigStaged(globalToml);
    QVERIFY2(reloadRes.ok, qPrintable(reloadRes.errorMessage));
    QVERIFY(calls >= 1);
    QCOMPARE(lastMode, ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);
    QCOMPARE(cfg.minimapScrollbarMode(), ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);
    cfg.setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::Both);
  }

  void testProjectScaffolderStandardSafetyAndFortran() {
    // C target containing "c17" must NEVER have its target name mangled when changing C standard to c11.
    ProjectScaffoldSpec cSpec;
    cSpec.projectName = QStringLiteral("hpc_c17_app");
    cSpec.projectRootDir = m_cfgDir->filePath(QStringLiteral("hpc_c17_app"));
    cSpec.templateId = ProjectTemplateId::CApp;
    cSpec.buildSystem = BuildSystemKind::CMake;
    cSpec.languageStandard = QStringLiteral("c11");
    const auto cFiles = ProjectScaffolder::generatedFilePreview(cSpec);
    QVERIFY(!cFiles.isEmpty());
    bool checkedCMake = false;
    for (const auto& f : cFiles) {
      if (f.relativePath == QLatin1String("CMakeLists.txt")) {
        checkedCMake = true;
        QVERIFY(f.content.contains(QStringLiteral("project(hpc_c17_app")));
        QVERIFY(f.content.contains(QStringLiteral("add_executable(hpc_c17_app")));
        QVERIFY(f.content.contains(QStringLiteral("CMAKE_C_STANDARD 11")));
        QVERIFY(!f.content.contains(QStringLiteral("hpc_c11_app")));
      }
    }
    QVERIFY(checkedCMake);

    // Fortran language standard (e.g. f2008) must be emitted into CMakeLists.txt, Makefile, and meson.build.
    for (const BuildSystemKind bs : {BuildSystemKind::CMake, BuildSystemKind::Make, BuildSystemKind::Meson}) {
      ProjectScaffoldSpec fSpec;
      fSpec.projectName = QStringLiteral("wave_solver");
      fSpec.projectRootDir = m_cfgDir->filePath(QStringLiteral("wave_solver"));
      fSpec.templateId = ProjectTemplateId::MpiFortran;
      fSpec.buildSystem = bs;
      fSpec.languageStandard = QStringLiteral("f2008");
      const auto fFiles = ProjectScaffolder::generatedFilePreview(fSpec);
      QVERIFY(!fFiles.isEmpty());
      bool foundStd = false;
      for (const auto& f : fFiles) {
        if (f.relativePath == QLatin1String("CMakeLists.txt") ||
            f.relativePath == QLatin1String("Makefile") ||
            f.relativePath == QLatin1String("meson.build")) {
          if (f.content.contains(QStringLiteral("-std=f2008"))) foundStd = true;
        }
      }
      QVERIFY2(foundStd, "Expected -std=f2008 in generated Fortran build file");
    }
  }

  void testBufferRecoveryUntitledWorkspaceIsolation() {
    QTemporaryDir journalDir;
    QVERIFY(journalDir.isValid());
    const QString wsA = m_cfgDir->filePath(QStringLiteral("ws_rec_a"));
    const QString wsB = m_cfgDir->filePath(QStringLiteral("ws_rec_b"));
    QVERIFY(QDir().mkpath(wsA));
    QVERIFY(QDir().mkpath(wsB));

    utils::BufferRecoveryJournal journal(journalDir.path());
    utils::BufferRecoveryEntry entryA;
    entryA.workspaceRoot = wsA;
    entryA.tempUntitledId = QStringLiteral("untitled-1");
    entryA.utf8Content = QStringLiteral("draft A");
    QVERIFY(journal.recordSnapshot(entryA));

    utils::BufferRecoveryEntry entryB;
    entryB.workspaceRoot = wsB;
    entryB.tempUntitledId = QStringLiteral("untitled-1");
    entryB.utf8Content = QStringLiteral("draft B");
    QVERIFY(journal.recordSnapshot(entryB));

    // Pruning duplicates and clearing wsA's untitled-1 MUST NOT delete wsB's untitled-1.
    QCOMPARE(journal.pruneVirtualAndDuplicateSnapshots(), 0);
    QVERIFY(journal.clearSnapshot(wsA, QString(), QStringLiteral("untitled-1")));
    const auto remaining = journal.pendingSnapshots();
    QCOMPARE(remaining.size(), 1);
    QCOMPARE(remaining.first().utf8Content, QStringLiteral("draft B"));
  }

  void testBuildDiagnosticsPreservesFailureLinesAcrossRetheme() {
    BuildDiagnosticsDockWidget dock;
    dock.setColorizeRawLog(true);

    core::BuildCommandSpec emptyProgSpec;
    emptyProgSpec.displayLabel = QStringLiteral("Test Empty Program");
    emptyProgSpec.workspaceRoot = m_cfgDir->path();
    dock.startBuildCommand(emptyProgSpec);
    QApplication::processEvents();
    QVERIFY(dock.rawLogView());
    QVERIFY(dock.rawLogView()->toPlainText().contains(QStringLiteral("[Build Failed]")));

    // Toggling colorization / reloading style rebuilds from m_rawLogChunks and MUST preserve [Build Failed].
    dock.setColorizeRawLog(false);
    QVERIFY(dock.rawLogView()->toPlainText().contains(QStringLiteral("[Build Failed]")));
    dock.setColorizeRawLog(true);
    QVERIFY(dock.rawLogView()->toPlainText().contains(QStringLiteral("[Build Failed]")));
  }

  void testKeyCaptureSuspendLifecycleAndTabTraversal() {
    auto& sm = ShortcutManager::instance();
    const bool wasSuspended = sm.isCaptureSuspended();
    QVERIFY(!wasSuspended);

    {
      KeyCaptureDialog dlg(QStringLiteral("Save"), QStringLiteral("Global"), QKeySequence(QStringLiteral("Ctrl+S")),
                           {}, nullptr);
      QVERIFY(sm.isCaptureSuspended());

      // Unmodified Tab inside capture box must NOT be captured as a shortcut binding (WCAG 2.1.2).
      auto* captureBox = dlg.findChild<QWidget*>(QStringLiteral("keyCaptureBox"));
      QVERIFY(captureBox);
      QKeyEvent tabEv(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
      QApplication::sendEvent(captureBox, &tabEv);
      QCOMPARE(dlg.capturedSequence(), QKeySequence(QStringLiteral("Ctrl+S")));

      // Rejecting the dialog releases capture suspension immediately (before destruction).
      dlg.reject();
      QVERIFY(!sm.isCaptureSuspended());
    }
    QVERIFY(!sm.isCaptureSuspended());

    // What-Key capture must stop cleanly when PreferencesDialog::reject() runs.
    PreferencesDialog prefs;
    auto* kbPage = prefs.findChild<KeybindingsSettingsPage*>();
    QVERIFY(kbPage);
    kbPage->startWhatKeyCapture();
    QVERIFY(kbPage->isWhatKeyCaptureActive());
    prefs.reject();
    QVERIFY(!kbPage->isWhatKeyCaptureActive());
  }

  void testOpenWorkspaceSessionsPathCancelAndScaffoldRoot() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString wsA = root.filePath(QStringLiteral("proj_alpha"));
    const QString wsB = root.filePath(QStringLiteral("proj_beta"));
    QVERIFY(QDir().mkpath(wsA));
    QVERIFY(QDir().mkpath(wsB + QStringLiteral("/.gridlock/sessions")));
    QVERIFY(QDir().mkpath(wsB + QStringLiteral("/src")));

    const QString snapToml = wsB + QStringLiteral("/.gridlock/sessions/snap.toml");
    {
      QFile f(snapToml);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("[session]\n");
    }
    const QString srcMain = wsB + QStringLiteral("/src/main.cpp");
    {
      QFile f(srcMain);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int main() { return 0; }\n");
    }
    const QString cmakeFile = wsB + QStringLiteral("/CMakeLists.txt");
    {
      QFile f(cmakeFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("cmake_minimum_required(VERSION 3.20)\nproject(proj_beta)\n");
    }

    MainWindow mw;
    mw.resize(1280, 720);
    QVERIFY(mw.openWorkspaceWithWindowChoice(wsA));
    QCOMPARE(mw.activeWorkspaceDirectory(), canonDir(wsA));

    QStringList launched;
    mw.setNewWindowLauncherForTesting([&](const QString& target) {
      launched.append(target);
      return true;
    });

    OpenProjectWindowDialog::Choice nextChoice = OpenProjectWindowDialog::Choice::Cancel;
    mw.setOpenProjectWindowPromptForTesting([&](const QString&) {
      return std::make_pair(static_cast<int>(nextChoice), false);
    });

    // Cancel from openProjectFromBuildFile sets canceledOut and leaves errorOut empty (no false error popup).
    QString errOut = QStringLiteral("sentinel");
    QVERIFY(!mw.openProjectFromBuildFile(cmakeFile, &errOut));
    QVERIFY2(errOut.isEmpty(), qPrintable(QStringLiteral("Expected empty error on Cancel, got: ") + errOut));

    // New Window with nested src/main.cpp passes project root (wsB), never wsB/src/main.cpp!
    nextChoice = OpenProjectWindowDialog::Choice::NewWindow;
    bool openedNew = false;
    QVERIFY(mw.openWorkspaceWithWindowChoice(wsB, srcMain, &openedNew));
    QVERIFY(openedNew);
    QCOMPARE(launched, QStringList{canonDir(wsB)});

    // New Window with a known build file passes the build file so child resolves wsB and opens CMakeLists.txt.
    launched.clear();
    QVERIFY(mw.openWorkspaceWithWindowChoice(wsB, cmakeFile, &openedNew));
    QVERIFY(openedNew);
    QCOMPARE(launched, QStringList{cmakeFile});

    // Opening a .gridlock/sessions/*.toml path strips both sessions/ and .gridlock/ to resolve wsB.
    nextChoice = OpenProjectWindowDialog::Choice::ThisWindow;
    QVERIFY(mw.openWorkspaceWithWindowChoice(snapToml));
    QCOMPARE(mw.activeWorkspaceDirectory(), canonDir(wsB));
  }

  void testDockOwnershipSplitterProtectionAndGuardCleanup() {
    auto win = std::make_unique<QMainWindow>();
    auto* splitter = new QSplitter(win.get());
    win->setCentralWidget(splitter);
    auto* splitDock = new QDockWidget(QStringLiteral("Split Hosted Dock"), splitter);
    splitter->addWidget(splitDock);

    {
      auto guard = std::make_unique<DockOwnershipGuard>(win.get());
      QCOMPARE(DockOwnershipGuard::forWindow(win.get()), guard.get());
      guard->registerDock(splitDock);
      // Simulated topLevelChanged(false) on a splitter-hosted dock must NOT rip it into addDockWidget.
      emit splitDock->topLevelChanged(false);
      QApplication::processEvents();
      QCOMPARE(splitDock->parentWidget(), static_cast<QWidget*>(splitter));
    }
    // Destroying the guard clears kGuardInstanceProp on the owner window.
    QCOMPARE(DockOwnershipGuard::forWindow(win.get()), nullptr);
  }

  void testVisualReviewScreenshots() {
    // Capture dark & light visual verification screenshots when GRIDLOCK_724_DUMP_PREFIX is set,
    // and assert basic layout invariants on every run.
    QTemporaryDir tldrRoot;
    QVERIFY(tldrRoot.isValid());
    QVERIFY(QDir().mkpath(tldrRoot.filePath(QStringLiteral("pages/common"))));
    {
      QFile f(tldrRoot.filePath(QStringLiteral("pages/common/mpirun.md")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("# mpirun\n\n> Execute parallel MPI jobs across multiple ranks.\n"
              "> More information: <https://www.open-mpi.org/doc/>.\n\n"
              "- Run 4 ranks with format %1 %2:\n\n"
              "`mpirun -np {{4}} {{./solver}}`\n\n"
              "- Bind ranks to cores and map by socket:\n\n"
              "`mpirun --map-by {{socket}} --bind-to {{core}} -np {{8}} {{./solver}}`\n");
    }

    auto setUiFontPt = [](int pt) {
      QSettings s(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("appearance/ui_font_size"), pt);
      s.sync();
      ThemeManager::invalidateTypographyCache();
    };

    for (const bool dark : {true, false}) {
      ThemeManager::instance().setDarkMode(dark);
      setUiFontPt(10);
      const QString themeTag = dark ? QStringLiteral("dark") : QStringLiteral("light");

      // 1. Tldr Viewer (verifying C-2 double-quoted CSS + font stacks + contrast).
      ConfigManager::instance().setDocsManualProvider(docs::DocsManualProvider::TldrOnly);
      ConfigManager::instance().setTldrCacheDirectory(tldrRoot.filePath(QStringLiteral("pages")));
      ManPageViewerWidget manViewer;
      manViewer.setSkipStandardTldrCachesForTesting(true);
      manViewer.resize(780, 520);
      manViewer.show();
      manViewer.lookupTldrPage(QStringLiteral("mpirun"));
      QApplication::processEvents();
      QVERIFY(manViewer.width() >= 780);
      maybeDumpWidget(&manViewer, QStringLiteral("tldr_") + themeTag);

      // 2. OpenProjectWindowDialog.
      OpenProjectWindowDialog openDlg(QStringLiteral("/home/user/projects/cfd_solver"));
      openDlg.show();
      QApplication::processEvents();
      QVERIFY(openDlg.width() >= 420);
      maybeDumpWidget(&openDlg, QStringLiteral("open_project_") + themeTag);

      // 3. ProjectWizard at 860x560.
      ui::dialogs::ProjectWizard wizard;
      wizard.resize(860, 560);
      wizard.show();
      QApplication::processEvents();
      maybeDumpWidget(&wizard, QStringLiteral("wizard_step1_") + themeTag);
    }

    // 4. KeybindingsSettingsPage at 14pt + KeyCaptureDialog in dark theme.
    ThemeManager::instance().setDarkMode(true);
    setUiFontPt(14);
    {
      KeybindingsSettingsPage kbPage;
      kbPage.resize(900, 620);
      kbPage.show();
      QApplication::processEvents();
      maybeDumpWidget(&kbPage, QStringLiteral("keybindings_dark_14pt"));
    }
    setUiFontPt(10);
    {
      KeyCaptureDialog capDlg(QStringLiteral("Toggle Line Breakpoint"), QStringLiteral("Editor"),
                              QKeySequence(QStringLiteral("F9")), {}, nullptr);
      capDlg.show();
      QApplication::processEvents();
      maybeDumpWidget(&capDlg, QStringLiteral("keycapture_dark"));
    }

    // 5. MainWindow at 1280x720 (dark & light) showing perspective tabs, Build dock, MemView.
    for (const bool dark : {true, false}) {
      ThemeManager::instance().setDarkMode(dark);
      const QString themeTag = dark ? QStringLiteral("dark") : QStringLiteral("light");
      MainWindow mw;
      mw.resize(1280, 720);
      mw.show();
      QApplication::processEvents();
      maybeDumpWidget(&mw, QStringLiteral("mainwindow_1280x720_") + themeTag);
    }
  }
};

QTEST_MAIN(TestReview724Fixes)
#include "test_review_724_fixes.moc"
