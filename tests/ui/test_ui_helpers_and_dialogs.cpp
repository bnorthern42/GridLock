/**
 * @file test_ui_helpers_and_dialogs.cpp
 * @brief Headless offscreen UI tests for `FileDialogHelper`, `FileIconProvider`,
 *        `TutorialDialog`, `AboutDialog`, `GitGutterPopovers`, and `ProjectWizard`.
 */

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QIcon>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeView>
#include <QUrl>
#include <QtTest/QtTest>

#include "ScopedEnvGuard.hpp"
#include "core/binary/ElfBinaryInspector.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/dialogs/project/AboutDialog.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/dialogs/tutorial/TutorialDialog.hpp"
#include "ui/utils/FileDialogHelper.hpp"
#include "ui/views/editor/GitGutterPopovers.hpp"
#include "ui/widgets/explorer/FileIconProvider.hpp"

namespace {

using gridlock::ui_test::ScopedEnvGuard;

QColor dominantNonTransparentColor(const QImage& img) {
  qint64 sumR = 0;
  qint64 sumG = 0;
  qint64 sumB = 0;
  qint64 totalAlpha = 0;
  for (int y = 0; y < img.height(); ++y) {
    for (int x = 0; x < img.width(); ++x) {
      const QColor px = img.pixelColor(x, y);
      if (px.alpha() > 32) {
        sumR += static_cast<qint64>(px.red()) * px.alpha();
        sumG += static_cast<qint64>(px.green()) * px.alpha();
        sumB += static_cast<qint64>(px.blue()) * px.alpha();
        totalAlpha += px.alpha();
      }
    }
  }
  if (totalAlpha == 0) return QColor();
  return QColor(static_cast<int>(sumR / totalAlpha),
                static_cast<int>(sumG / totalAlpha),
                static_cast<int>(sumB / totalAlpha));
}

}  // namespace

class TestUiHelpersAndDialogs : public QObject {
  Q_OBJECT

 private slots:
  void testFileDialogHelperOptionsNormalizationAndElfRibbon() {
    using gridlock::ui::DynamicAddressRibbonFilter;
    using gridlock::ui::FileDialogHelper;

    QTemporaryDir wsDir;
    QTemporaryDir extDir;
    QVERIFY(wsDir.isValid() && extDir.isValid());
    const QString wsCanon = QFileInfo(wsDir.path()).canonicalFilePath();
    const QString extCanon = QFileInfo(extDir.path()).canonicalFilePath();

    // 1. Workspace directory normalization: empty, nonexistent, file -> parent, .gridlock -> root.
    QVERIFY(FileDialogHelper::normalizeWorkspaceDir(QString()).isEmpty());
    QVERIFY(FileDialogHelper::normalizeWorkspaceDir(wsDir.filePath(QStringLiteral("missing"))).isEmpty());
    const QString sampleFile = wsDir.filePath(QStringLiteral("main.cpp"));
    {
      QFile f(sampleFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int main() { return 0; }\n");
    }
    QCOMPARE(FileDialogHelper::normalizeWorkspaceDir(sampleFile), wsCanon);
    const QString dotGridlock = wsDir.filePath(QStringLiteral(".gridlock"));
    QVERIFY(QDir().mkpath(dotGridlock));
    QCOMPARE(FileDialogHelper::normalizeWorkspaceDir(dotGridlock), wsCanon);

    // 2. Default directory resolution prefers workspace over empty/CWD, preserves distinct requestedDir, falls back to home.
    QCOMPARE(FileDialogHelper::resolveDefaultDirectory(wsDir.path()), wsCanon);
    QCOMPARE(FileDialogHelper::resolveDefaultDirectory(wsDir.path(), QDir::currentPath()), wsCanon);
    QCOMPARE(FileDialogHelper::resolveDefaultDirectory(wsDir.path(), extDir.path()), extCanon);
    QCOMPARE(FileDialogHelper::resolveDefaultDirectory(QString(), QString()), QDir::homePath());

    // 3. configureFileDialog sets DontUseNativeDialog, prunes ghost sidebar URLs, sets min size & tree options.
    FileDialogHelper::configureFileDialog(nullptr, wsDir.path());  // null-safe no-op
    QFileDialog dlg;
    const QSize defaultMin = dlg.minimumSize();
    const QString ghostPath = wsDir.filePath(QStringLiteral("ghost_bookmark_does_not_exist"));
    dlg.setSidebarUrls({QUrl::fromLocalFile(ghostPath), QUrl::fromLocalFile(extCanon), QUrl::fromLocalFile(extCanon)});
    FileDialogHelper::configureFileDialog(&dlg, wsDir.path(), QStringLiteral("dump.csv"));
    QVERIFY(dlg.testOption(QFileDialog::DontUseNativeDialog));
    QCOMPARE(QFileInfo(dlg.directory().absolutePath()).canonicalFilePath(), wsCanon);
    QVERIFY(dlg.minimumWidth() > defaultMin.width() && dlg.minimumHeight() > defaultMin.height());
    QVERIFY(dlg.width() >= dlg.minimumWidth() && dlg.height() >= dlg.minimumHeight());

    QStringList sidebarPaths;
    for (const QUrl& u : dlg.sidebarUrls()) {
      sidebarPaths.append(u.toLocalFile());
    }
    QVERIFY(!sidebarPaths.contains(ghostPath));
    QVERIFY(sidebarPaths.contains(wsCanon));
    QCOMPARE(sidebarPaths.count(extCanon), 1);

    for (QTreeView* tv : dlg.findChildren<QTreeView*>()) {
      QCOMPARE(tv->textElideMode(), Qt::ElideNone);
      QVERIFY(tv->minimumWidth() >= dlg.minimumWidth() / 2);
    }

    // 4. ELF detection (valid ELF64 vs plain script vs truncated file) + DynamicAddressRibbonFilter.
    const QString scriptPath = wsDir.filePath(QStringLiteral("run.sh"));
    {
      QFile f(scriptPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("#!/bin/sh\necho hello\n");
    }
    const QString truncatedPath = wsDir.filePath(QStringLiteral("trunc_elf"));
    {
      QFile f(truncatedPath);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("\x7f""ELF\x02\x01", 6);
    }

    gridlock::core::ElfBinaryInspector scriptElf;
    QVERIFY(!scriptElf.loadFile(scriptPath) && !scriptElf.isValid());
    gridlock::core::ElfBinaryInspector truncElf;
    QVERIFY(!truncElf.loadFile(truncatedPath) && !truncElf.isValid());

    gridlock::core::ElfBinaryInspector realElf;
    QVERIFY(realElf.loadFile(QCoreApplication::applicationFilePath()) && realElf.isValid());

    QWidget navBar;
    navBar.resize(640, 26);
    uint64_t soughtAddr = 0ULL;
    auto* ribbon = new DynamicAddressRibbonFilter(&navBar, [&](uint64_t addr) { soughtAddr = addr; });
    QCOMPARE(DynamicAddressRibbonFilter::fromNavBar(&navBar), ribbon);

    // Idle state shows "No ELF loaded" and hides stack.
    ribbon->updateFromBinaryAndSession(&scriptElf, false);
    auto* textLbl = navBar.findChild<QLabel*>(QStringLiteral("ribbonSeg_text"));
    auto* stackLbl = navBar.findChild<QLabel*>(QStringLiteral("ribbonSeg_stack"));
    QVERIFY(textLbl != nullptr && stackLbl != nullptr);
    QCOMPARE(textLbl->text(), QStringLiteral("No ELF loaded"));
    QVERIFY(!stackLbl->isVisible());

    // Valid ELF + active session populates .text and stack pill, and keyboard Return seeks.
    ribbon->updateFromBinaryAndSession(&realElf, true, 0x7fffffffe100ULL);
    QVERIFY(textLbl->text().contains(QStringLiteral(".text")));
    QVERIFY(stackLbl->text().contains(QStringLiteral("stack 0x7fffffffe100")));
    QVERIFY(stackLbl->isVisibleTo(&navBar));

    QKeyEvent endEv(QEvent::KeyPress, Qt::Key_End, Qt::NoModifier);
    QApplication::sendEvent(&navBar, &endEv);
    QKeyEvent retEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(&navBar, &retEv);
    QCOMPARE(soughtAddr, static_cast<uint64_t>(0x7fffffffe100ULL));

    // Clearing back to invalid truncated ELF resets ribbon cleanly.
    ribbon->updateFromBinaryAndSession(&truncElf, false);
    QCOMPARE(textLbl->text(), QStringLiteral("No ELF loaded"));
    QVERIFY(!stackLbl->isVisibleTo(&navBar));
  }

  void testFileIconProviderClassificationAndThemeRetinting() {
    using gridlock::ui::FileIconProvider;

    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    // Prepare semantic directories, source/build files, executable ELF, executable script, and non-executable plain file.
    for (const QString& sub : {QStringLiteral("src"), QStringLiteral("tests"), QStringLiteral("scripts"),
                               QStringLiteral("docs"), QStringLiteral("builddir"), QStringLiteral("misc")}) {
      QVERIFY(QDir(wsDir.path()).mkpath(sub));
    }
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("src")))), QStringLiteral("dir_src"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("tests")))), QStringLiteral("dir_tests"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("scripts")))), QStringLiteral("dir_scripts"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("docs")))), QStringLiteral("dir_docs"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("builddir")))), QStringLiteral("dir_build"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("misc")))), QStringLiteral("dir"));

    // Executable extensionless ELF binary vs executable .sh script vs non-executable truncated file.
    const QString elfCopy = wsDir.filePath(QStringLiteral("app_bin"));
    QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), elfCopy));
    QVERIFY(QFile::setPermissions(elfCopy, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

    const QString execScript = wsDir.filePath(QStringLiteral("deploy.sh"));
    {
      QFile f(execScript);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("#!/bin/sh\nexit 0\n");
    }
    QVERIFY(QFile::setPermissions(execScript, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

    const QString plainNoExt = wsDir.filePath(QStringLiteral("README"));
    {
      QFile f(plainNoExt);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("plain text\n");
    }
    QVERIFY(QFile::setPermissions(plainNoExt, QFileDevice::ReadOwner | QFileDevice::WriteOwner));

    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(elfCopy)), QStringLiteral("artifact"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(execScript)), QStringLiteral("sh"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(plainNoExt)), QStringLiteral("file"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("meson.build")))), QStringLiteral("build"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("CMakeLists.txt")))), QStringLiteral("build"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("solver.cpp")))), QStringLiteral("cpp"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("solver.hpp")))), QStringLiteral("hpp"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("kernel.cu")))), QStringLiteral("cuda"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("entry.s")))), QStringLiteral("asm"));
    QCOMPARE(FileIconProvider::iconKeyForFile(QFileInfo(wsDir.filePath(QStringLiteral("stencil.f90")))), QStringLiteral("fortran"));
    QVERIFY(FileIconProvider::isBuildArtifactFile(QFileInfo(wsDir.filePath(QStringLiteral("obj.o")))));
    QVERIFY(!FileIconProvider::isBuildArtifactFile(QFileInfo(wsDir.filePath(QStringLiteral("src")))));
    QVERIFY(!FileIconProvider::isBuildArtifactFile(QFileInfo(wsDir.filePath(QStringLiteral("solver.cpp")))));

    // Theme re-tinting: monochrome icons (colorize_icons=false) dynamically follow ThemeManager Dark/Light switches.
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString prevTheme = tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&]() {
      tm.setTheme(prevTheme,
                  gridlock::core::ThemeManager::polarityForTheme(prevTheme),
                  gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    });
    tm.initialize();

    {
      QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("appearance/colorize_icons"), false);
      s.sync();
    }

    FileIconProvider provider;
    provider.refreshColorizeSetting();
    QVERIFY(!provider.isColorizeEnabledCached());

    tm.setTheme(QStringLiteral("gridlock_slate"),
                gridlock::core::managers::ThemePolarity::Dark,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    const QIcon cppIcon = provider.icon(QFileInfo(wsDir.filePath(QStringLiteral("solver.cpp"))));
    QVERIFY(!cppIcon.isNull());
    const QColor darkInk = dominantNonTransparentColor(cppIcon.pixmap(QSize(24, 24), 1.0).toImage());
    QVERIFY(darkInk.isValid());
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(darkInk) > 0.35);

    tm.setTheme(QStringLiteral("daylight_light"),
                gridlock::core::managers::ThemePolarity::Light,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    const QColor lightInk = dominantNonTransparentColor(cppIcon.pixmap(QSize(24, 24), 1.0).toImage());
    QVERIFY(lightInk.isValid());
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(lightInk) < 0.25);
    QVERIFY(darkInk != lightInk);

    // Enabling colorized icons switches cached preference and renders non-null icons for all types.
    {
      QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("appearance/colorize_icons"), true);
      s.sync();
    }
    provider.refreshColorizeSetting();
    QVERIFY(provider.isColorizeEnabledCached());
    QVERIFY(!provider.icon(QAbstractFileIconProvider::Folder).isNull());

    // Colorized icons are cached per polarity so Light themes receive darkened, higher-contrast hues.
    tm.setTheme(QStringLiteral("gridlock_slate"),
                gridlock::core::managers::ThemePolarity::Dark,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    const QIcon darkColorCpp = provider.icon(QFileInfo(wsDir.filePath(QStringLiteral("solver.cpp"))));
    const QColor darkColorInk = dominantNonTransparentColor(darkColorCpp.pixmap(QSize(24, 24), 1.0).toImage());
    QVERIFY(darkColorInk.isValid());

    tm.setTheme(QStringLiteral("daylight_light"),
                gridlock::core::managers::ThemePolarity::Light,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    const QIcon lightColorCpp = provider.icon(QFileInfo(wsDir.filePath(QStringLiteral("solver.cpp"))));
    const QColor lightColorInk = dominantNonTransparentColor(lightColorCpp.pixmap(QSize(24, 24), 1.0).toImage());
    QVERIFY(lightColorInk.isValid());
    QVERIFY(darkColorInk != lightColorInk);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(lightColorInk) <
            gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(darkColorInk));
    QVERIFY(!provider.icon(QAbstractFileIconProvider::File).isNull());
    QVERIFY(!provider.icon(QFileInfo(wsDir.filePath(QStringLiteral("kernel.cu")))).isNull());
    QVERIFY(!provider.icon(QFileInfo(wsDir.filePath(QStringLiteral("entry.s")))).isNull());
  }

  void testPolyglotRustZigNasmOdinFileTreeIcons() {
    using gridlock::ui::FileIconProvider;

    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    // 1. Semantic keys (case-insensitive) for Rust, Zig/ZON, NASM, Odin, ASM/INC, Lua, and Fortran 2008.
    QCOMPARE(FileIconProvider::iconKeyForName(u"main.rs", false), QStringLiteral("rust"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"MAIN.RS", false), QStringLiteral("rust"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"main.zig", false), QStringLiteral("zig"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"MAIN.ZIG", false), QStringLiteral("zig"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"build.zig.zon", false), QStringLiteral("zig"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"BUILD.ZIG.ZON", false), QStringLiteral("zig"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"kernel.nasm", false), QStringLiteral("nasm"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"KERNEL.NASM", false), QStringLiteral("nasm"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"kernel.odin", false), QStringLiteral("odin"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"KERNEL.ODIN", false), QStringLiteral("odin"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"entry.s", false), QStringLiteral("asm"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"entry.S", false), QStringLiteral("asm"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"vec.asm", false), QStringLiteral("asm"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"macros.inc", false), QStringLiteral("asm"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"init.lua", false), QStringLiteral("lua"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"solver.f08", false), QStringLiteral("fortran"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"mystery.xyzunknown", false), QStringLiteral("file"));

    auto& tm = gridlock::core::ThemeManager::instance();
    const QString prevTheme = tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&]() {
      tm.setTheme(prevTheme,
                  gridlock::core::ThemeManager::polarityForTheme(prevTheme),
                  gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    });
    tm.initialize();

    {
      QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("appearance/colorize_icons"), true);
      s.sync();
    }

    FileIconProvider provider;
    provider.refreshColorizeSetting();

    const QStringList polyglotNames = {
        QStringLiteral("main.rs"),      QStringLiteral("MAIN.RS"),
        QStringLiteral("main.zig"),     QStringLiteral("build.zig.zon"),
        QStringLiteral("kernel.nasm"),  QStringLiteral("KERNEL.NASM"),
        QStringLiteral("kernel.odin"),  QStringLiteral("macros.inc"),
        QStringLiteral("init.lua"),
    };

    // 2. Verify non-null, non-empty, and distinct-from-generic rendered pixmaps on dark and light themes.
    const std::array<std::pair<QString, gridlock::core::managers::ThemePolarity>, 2> themes = {{
        {QStringLiteral("solarized_dark"), gridlock::core::managers::ThemePolarity::Dark},
        {QStringLiteral("daylight_light"), gridlock::core::managers::ThemePolarity::Light},
    }};
    for (const auto& [themeId, polarity] : themes) {
      tm.setTheme(themeId, polarity, gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
      const QImage genericImg =
          provider.iconForName(QStringLiteral("mystery.xyzunknown"), false).pixmap(QSize(16, 16), 2.0).toImage();
      QVERIFY(!genericImg.isNull());
      for (const QString& fname : polyglotNames) {
        const QIcon ic = provider.iconForName(fname, false);
        QVERIFY2(!ic.isNull(), qPrintable(QStringLiteral("Null icon for ") + fname));
        const QImage img = ic.pixmap(QSize(16, 16), 2.0).toImage();
        QVERIFY2(!img.isNull(), qPrintable(QStringLiteral("Null pixmap for ") + fname));
        const QColor dom = dominantNonTransparentColor(img);
        QVERIFY2(dom.isValid(), qPrintable(QStringLiteral("Empty transparent icon for ") + fname));
        QVERIFY2(img != genericImg,
                 qPrintable(QStringLiteral("Polyglot icon fell back to generic file icon for ") + fname));
      }
      // Rust, Zig, and NASM badges must also be visually distinct from one another.
      const QImage rsImg = provider.iconForName(QStringLiteral("main.rs"), false).pixmap(QSize(16, 16), 2.0).toImage();
      const QImage zigImg = provider.iconForName(QStringLiteral("main.zig"), false).pixmap(QSize(16, 16), 2.0).toImage();
      const QImage nasmImg = provider.iconForName(QStringLiteral("kernel.nasm"), false).pixmap(QSize(16, 16), 2.0).toImage();
      QVERIFY(rsImg != zigImg);
      QVERIFY(rsImg != nasmImg);
      QVERIFY(zigImg != nasmImg);
    }
  }

  void testTutorialAndAboutDialogBoundsPersistenceAndPaletteRefresh() {
    using gridlock::ui::AboutDialog;
    using gridlock::ui::TutorialDialog;

    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    cfg.setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { cfg.setWorkspace(prevWs); });

    auto& tm = gridlock::core::ThemeManager::instance();
    const QString prevTheme = tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&]() {
      tm.setTheme(prevTheme,
                  gridlock::core::ThemeManager::polarityForTheme(prevTheme),
                  gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    });

    // 1. TutorialDialog catalog step navigation bounds (cannot go before 0 or past last step).
    tm.setTheme(QStringLiteral("gridlock_slate"),
                gridlock::core::managers::ThemePolarity::Dark,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    TutorialDialog td;
    QListWidget* list = td.tutorialList();
    auto* stack = td.findChild<QStackedWidget*>();
    QVERIFY(list != nullptr && stack != nullptr);
    QVERIFY(list->count() >= 6);
    QCOMPARE(stack->count(), list->count());
    QCOMPARE(list->currentRow(), 0);
    QCOMPARE(stack->currentIndex(), 0);

    // Step forward through every tutorial item, then backward to 0.
    for (int i = 0; i < list->count(); ++i) {
      list->setCurrentRow(i);
      QCOMPARE(stack->currentIndex(), i);
    }
    const int lastIdx = list->count() - 1;
    // Out-of-bounds rows must not push QStackedWidget outside [0, count-1].
    list->setCurrentRow(list->count() + 10);
    QVERIFY(stack->currentIndex() >= 0 && stack->currentIndex() <= lastIdx);
    list->setCurrentRow(-1);
    QVERIFY(stack->currentIndex() >= 0 && stack->currentIndex() <= lastIdx);
    for (int i = lastIdx; i >= 0; --i) {
      list->setCurrentRow(i);
      QCOMPARE(stack->currentIndex(), i);
    }

    // 2. Breakpoint lookup and ConfigManager persistence round-trip.
    QCOMPARE(TutorialDialog::getBreakpointsForFile(QStringLiteral("tutorial/deadlock_demo.c")),
             (QSet<int>{25, 28}));
    QCOMPARE(TutorialDialog::getBreakpointsForFile(QStringLiteral("tutorial/fortran_stencil_demo.f90")),
             (QSet<int>{34, 67}));
    QVERIFY(TutorialDialog::getBreakpointsForFile(QStringLiteral("unknown_file.cpp")).isEmpty());

    const QString fakeAbs = wsDir.filePath(QStringLiteral("deadlock_demo.c"));
    cfg.saveBreakpoints({{fakeAbs, QSet<int>{10}}});
    TutorialDialog::injectBreakpoints(QStringLiteral("tutorial/deadlock_demo.c"), fakeAbs);
    const auto persisted = cfg.breakpoints();
    QVERIFY(persisted.contains(fakeAbs));
    QCOMPARE(persisted.value(fakeAbs), (QSet<int>{10, 25, 28}));

    // 3. Light/Dark palette refresh sanity on TutorialDialog and AboutDialog.
    const QString darkCanvas = tm.activePalette().canvasHex;
    QVERIFY(td.styleSheet().contains(darkCanvas, Qt::CaseInsensitive));
    {
      AboutDialog darkAbout;
      QVERIFY(darkAbout.styleSheet().contains(darkCanvas, Qt::CaseInsensitive));
      const QString md = AboutDialog::buildSystemInfoMarkdown();
      const QString html = AboutDialog::buildSystemInfoHtml();
      QVERIFY(md.contains(QStringLiteral("C++23")));
      QVERIFY(html.contains(QStringLiteral("Compiled Features")));
      auto* copyBtn = darkAbout.findChild<QPushButton*>(QStringLiteral("aboutCopySystemInfoBtn"));
      QVERIFY(copyBtn != nullptr);
      copyBtn->click();
      QCOMPARE(copyBtn->text(), QStringLiteral("Copied!"));
      if (QClipboard* cb = QGuiApplication::clipboard()) {
        QCOMPARE(cb->text(), md);
      }
    }

    tm.setTheme(QStringLiteral("daylight_light"),
                gridlock::core::managers::ThemePolarity::Light,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    td.reloadStyle();
    const QString lightCanvas = tm.activePalette().canvasHex;
    QVERIFY(lightCanvas.compare(darkCanvas, Qt::CaseInsensitive) != 0);
    QVERIFY(td.styleSheet().contains(lightCanvas, Qt::CaseInsensitive));
    QVERIFY(list->styleSheet().contains(tm.activePalette().headerHex, Qt::CaseInsensitive));
    {
      AboutDialog lightAbout;
      QVERIFY(lightAbout.styleSheet().contains(lightCanvas, Qt::CaseInsensitive));
    }
  }

  void testGitGutterPopoversClampToScreenAndAboutDialogScrolls() {
    // 1. AboutDialog wraps its body in a QScrollArea so footer controls stay reachable on short screens.
    gridlock::ui::AboutDialog aboutDlg;
    auto* aboutScroll = aboutDlg.findChild<QScrollArea*>(QStringLiteral("aboutDialogScrollArea"));
    QVERIFY(aboutScroll != nullptr);
    QVERIFY(aboutScroll->widgetResizable());

    // 2. GitBlameCommitCard and GitHunkPopover clamp off-screen coordinates into availableGeometry().
    const QScreen* scr = QGuiApplication::primaryScreen();
    QVERIFY(scr != nullptr);
    const QRect avail = scr->availableGeometry();
    QVERIFY(avail.width() > 0 && avail.height() > 0);

    gridlock::ui::GitBlameCommitCard commitCard;
    gridlock::core::git::GitBlameLine blame;
    blame.shortHash = QStringLiteral("abc1234");
    blame.fullHash = QStringLiteral("abc1234567890");
    blame.author = QStringLiteral("Developer");
    blame.summary = QStringLiteral("Clamp popover to screen edges");
    commitCard.showCommit(blame, QPoint(avail.right() + 500, avail.bottom() + 500));
    QVERIFY(commitCard.x() >= avail.left());
    QVERIFY(commitCard.y() >= avail.top());
    QVERIFY(commitCard.x() + commitCard.width() <= avail.right() + 1);
    QVERIFY(commitCard.y() + commitCard.height() <= avail.bottom() + 1);
    commitCard.hide();

    gridlock::ui::GitHunkPopover hunkPopover;
    gridlock::core::git::GitDiffHunk hunk;
    hunk.kind = gridlock::core::git::GitDiffKind::Modified;
    hunk.startLine = 42;
    hunk.oldLines = {QStringLiteral("int old_val = 1;")};
    hunkPopover.showHunk(hunk, QPoint(avail.left() - 400, avail.top() - 400));
    QVERIFY(hunkPopover.x() >= avail.left());
    QVERIFY(hunkPopover.y() >= avail.top());
    QVERIFY(hunkPopover.x() + hunkPopover.width() <= avail.right() + 1);
    QVERIFY(hunkPopover.y() + hunkPopover.height() <= avail.bottom() + 1);
    hunkPopover.hide();
  }

  void testProjectWizardAssemblyAndGlobalTemplates() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    const QString tmplDir = gridlock::core::CustomProjectTemplateLoader::globalTemplatesDirectory();
    QVERIFY(QDir().mkpath(tmplDir));
    const QString customToml = QDir(tmplDir).filePath(QStringLiteral("01_wizard_custom.toml"));
    {
      QFile f(customToml);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("id = \"wizard_custom_demo\"\n"
              "name = \"Wizard Custom Demo\"\n"
              "category = \"Custom\"\n"
              "entry_file = \"src/hello.txt\"\n"
              "[[files]]\n"
              "path = \"src/hello.txt\"\n"
              "content = \"Hello {{project_name}}\\n\"\n");
    }

    gridlock::ui::dialogs::ProjectWizard wiz;
    auto* previewEdit = wiz.findChild<QPlainTextEdit*>(QStringLiteral("wizardFilesPreviewEdit"));
    QVERIFY(previewEdit != nullptr);

    wiz.setSelectedTemplate(gridlock::core::ProjectTemplateId::AsmX86_64);
    QCOMPARE(wiz.selectedTemplate(), gridlock::core::ProjectTemplateId::AsmX86_64);
    QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("src/main.s")));

    wiz.setSelectedTemplate(gridlock::core::ProjectTemplateId::AsmArm64);
    QCOMPARE(wiz.selectedTemplate(), gridlock::core::ProjectTemplateId::AsmArm64);
    QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("src/main.s")));

    wiz.setSelectedCustomTemplate(QStringLiteral("wizard_custom_demo"));
    QCOMPARE(wiz.selectedTemplate(), gridlock::core::ProjectTemplateId::Custom);
    QCOMPARE(wiz.selectedCustomTemplateId(), QStringLiteral("wizard_custom_demo"));
    QCOMPARE(wiz.scaffoldSpec().customTemplateId, QStringLiteral("wizard_custom_demo"));
    QVERIFY(previewEdit->toPlainText().contains(QStringLiteral("src/hello.txt")));
  }

  void testMakeAutotoolsDialogTrustGateAndStaticBrowse() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(cfgDir.path());
    auto resetCfg = qScopeGuard([]() {
      gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
      gridlock::core::ConfigManager::instance().loadConfig();
    });
    gridlock::core::ConfigManager::instance().loadConfig();

    {
      QFile f(QDir(wsDir.path()).filePath(QStringLiteral("Makefile")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(".PHONY: all clean\nall:\n\t@true\nclean:\n\t@true\n");
    }

    gridlock::ui::LaunchConfigDialog dlg(wsDir.path(), nullptr, QStringLiteral("make"));
    auto* modeBadge = dlg.findChild<QLabel*>(QStringLiteral("makeAutotoolsModeBadge"));
    auto* trustBanner = dlg.findChild<QFrame*>(QStringLiteral("launchConfigTrustBanner"));
    auto* trustBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigTrustBtn"));
    auto* introBtn = dlg.findChild<QPushButton*>(QStringLiteral("makeAutotoolsIntrospectBtn"));
    auto* buildBtn = dlg.findChild<QPushButton*>(QStringLiteral("makeAutotoolsBuildBtn"));
    auto* dbBtn = dlg.findChild<QPushButton*>(QStringLiteral("makeAutotoolsCompileDbBtn"));
    auto* table = dlg.findChild<QTableWidget*>(QStringLiteral("makeAutotoolsTargetTable"));
    QVERIFY(modeBadge && trustBanner && trustBtn && introBtn && buildBtn && dbBtn && table);

    // Untrusted: static targets visible, subprocess buttons disabled, trust banner visible.
    QVERIFY(modeBadge->text().contains(QStringLiteral("Plain Make")));
    QVERIFY(!dlg.isWorkspaceTrusted());
    QVERIFY(!trustBanner->isHidden());
    QVERIFY(!introBtn->isEnabled());
    QVERIFY(!buildBtn->isEnabled());
    QVERIFY(!dbBtn->isEnabled());
    QCOMPARE(table->rowCount(), 2);

    // Trusting workspace unlocks subprocess buttons and hides trust banner.
    trustBtn->click();
    QVERIFY(dlg.isWorkspaceTrusted());
    QVERIFY(trustBanner->isHidden());
    QVERIFY(introBtn->isEnabled());
    QVERIFY(buildBtn->isEnabled());
    QVERIFY(dbBtn->isEnabled());
  }

  void testRustOdinZigDialogTrustGateAndStaticManifests() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(cfgDir.path());
    auto resetCfg = qScopeGuard([]() {
      gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
      gridlock::core::ConfigManager::instance().loadConfig();
    });
    gridlock::core::ConfigManager::instance().loadConfig();

    auto writeFile = [](const QString& path, const QByteArray& body) {
      QDir().mkpath(QFileInfo(path).absolutePath());
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(body);
    };
    writeFile(QDir(wsDir.path()).filePath(QStringLiteral("rust/Cargo.toml")),
              "[package]\nname = \"solver_rs\"\nversion = \"0.1.0\"\n[features]\nmpi = []\n");
    writeFile(QDir(wsDir.path()).filePath(QStringLiteral("odin/ols.json")),
              "{\"collections\":[{\"name\":\"shared\",\"path\":\"libs/shared\"}]}\n");
    writeFile(QDir(wsDir.path()).filePath(QStringLiteral("zig/build.zig")),
              "const std = @import(\"std\");\n");
    writeFile(QDir(wsDir.path()).filePath(QStringLiteral("zig/build.zig.zon")),
              ".{ .name = .zig_demo, .minimum_zig_version = \"0.14.0\" }\n");

    // 1. Untrusted Rust subproject: static manifest readable, subprocess buttons disabled, trust banner visible.
    gridlock::ui::LaunchConfigDialog dlg(wsDir.path(), nullptr, QStringLiteral("cargo"),
                                         QDir(wsDir.path()).filePath(QStringLiteral("rust")));
    auto* modeBadge = dlg.findChild<QLabel*>(QStringLiteral("polyglotModeBadge"));
    auto* trustBanner = dlg.findChild<QFrame*>(QStringLiteral("launchConfigTrustBanner"));
    auto* trustBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigTrustBtn"));
    auto* rustRefreshBtn = dlg.findChild<QPushButton*>(QStringLiteral("rustRefreshMetadataBtn"));
    auto* rustBuildBtn = dlg.findChild<QPushButton*>(QStringLiteral("rustBuildBtn"));
    auto* rustSummary = dlg.findChild<QLabel*>(QStringLiteral("rustManifestSummaryLabel"));
    auto* subCombo = dlg.findChild<QComboBox*>(QStringLiteral("polyglotSubprojectCombo"));
    QVERIFY(modeBadge && trustBanner && trustBtn && rustRefreshBtn && rustBuildBtn && rustSummary && subCombo);
    QVERIFY(!modeBadge->accessibleName().isEmpty());
    QVERIFY(!trustBtn->accessibleName().isEmpty());
    QVERIFY(!rustBuildBtn->accessibleName().isEmpty());

    QVERIFY(modeBadge->text().contains(QStringLiteral("Cargo (Rust)")));
    QVERIFY(rustSummary->text().contains(QStringLiteral("solver_rs")));
    QVERIFY(!dlg.isWorkspaceTrusted());
    QVERIFY(!trustBanner->isHidden());
    QVERIFY(!rustRefreshBtn->isEnabled());
    QVERIFY(!rustBuildBtn->isEnabled());

    // 2. Switch to Odin subproject while untrusted -> static ols.json collections table populated.
    const int odinIdx = subCombo->findText(QStringLiteral("odin"));
    QVERIFY(odinIdx >= 0);
    subCombo->setCurrentIndex(odinIdx);
    auto* odinCols = dlg.findChild<QTableWidget*>(QStringLiteral("odinCollectionsTable"));
    auto* odinBuildBtn = dlg.findChild<QPushButton*>(QStringLiteral("odinBuildBtn"));
    QVERIFY(odinCols && odinBuildBtn);
    QVERIFY(modeBadge->text().contains(QStringLiteral("Odin")));
    QCOMPARE(odinCols->rowCount(), 1);
    QVERIFY(!odinBuildBtn->isEnabled());

    // 3. Switch to Zig subproject while untrusted -> static build.zig.zon summary readable, Refresh Steps disabled.
    const int zigIdx = subCombo->findText(QStringLiteral("zig"));
    QVERIFY(zigIdx >= 0);
    subCombo->setCurrentIndex(zigIdx);
    auto* zigStepsBtn = dlg.findChild<QPushButton*>(QStringLiteral("zigRefreshStepsBtn"));
    auto* zigBuildBtn = dlg.findChild<QPushButton*>(QStringLiteral("zigBuildBtn"));
    auto* zigSummary = dlg.findChild<QLabel*>(QStringLiteral("zigZonSummaryLabel"));
    QVERIFY(zigStepsBtn && zigBuildBtn && zigSummary);
    QVERIFY(modeBadge->text().contains(QStringLiteral("Zig (build.zig)")));
    QVERIFY(zigSummary->text().contains(QStringLiteral("zig_demo")));
    QVERIFY(!zigStepsBtn->isEnabled());
    QVERIFY(!zigBuildBtn->isEnabled());

    // 4. Trusting workspace hides trust banner and enables subprocess controls.
    trustBtn->click();
    QVERIFY(dlg.isWorkspaceTrusted());
    QVERIFY(trustBanner->isHidden());
    QVERIFY(zigStepsBtn->isEnabled());
    QVERIFY(zigBuildBtn->isEnabled());
    QVERIFY(rustBuildBtn->isEnabled());
    QVERIFY(odinBuildBtn->isEnabled());
  }

  void testConditionalBreakpointDialogFlagsA11yF9EscapeAndFocus() {
    QWidget parentWin;
    parentWin.resize(640, 480);
    parentWin.show();
    QApplication::processEvents();

    // 1. Must use Qt::Dialog (never Qt::Popup) so Qt6 AT-SPI2 exposes child widgets.
    gridlock::ui::ConditionalBreakpointDialog dlg(QStringLiteral("i == 0"), &parentWin);
    QVERIFY2((dlg.windowFlags() & Qt::WindowType_Mask) != Qt::Popup,
             "ConditionalBreakpointDialog must not use Qt::Popup");
    QCOMPARE(dlg.windowFlags() & Qt::WindowType_Mask, Qt::Dialog);

    // 2. Dialog and every interactive child control carry non-empty objectName and accessibleName.
    QVERIFY(!dlg.objectName().isEmpty());
    QVERIFY(!dlg.accessibleName().isEmpty());
    const QStringList requiredControls = {
        QStringLiteral("bpEnabledCheck"),
        QStringLiteral("bpTemporaryCheck"),
        QStringLiteral("bpSuspendCheck"),
        QStringLiteral("bpSuspendAllRadio"),
        QStringLiteral("bpSuspendRankRadio"),
        QStringLiteral("makeDefaultScopeBtn"),
        QStringLiteral("breakpointConditionEdit"),
        QStringLiteral("breakpointPresetCombo"),
        QStringLiteral("bpOmpTidCheck"),
        QStringLiteral("bpOmpTidSpin"),
        QStringLiteral("bpIgnoreCountSpin"),
        QStringLiteral("bpLogpointCheck"),
        QStringLiteral("bpLogMessageEdit"),
        QStringLiteral("bpCommandsEdit"),
        QStringLiteral("removeBreakpointBtn"),
        QStringLiteral("cancelBreakpointBtn"),
        QStringLiteral("doneBreakpointBtn"),
        QStringLiteral("openExecutionControlCenterBtn"),
    };
    for (const QString& objName : requiredControls) {
      QWidget* child = dlg.findChild<QWidget*>(objName);
      QVERIFY2(child != nullptr, qPrintable(QStringLiteral("Missing child control: %1").arg(objName)));
      QVERIFY2(!child->accessibleName().isEmpty(),
               qPrintable(QStringLiteral("Missing accessibleName on %1").arg(objName)));
    }

    // 3. Moving focus from m_conditionEdit to sibling controls keeps the dialog open.
    auto* condEdit = dlg.findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"));
    auto* ignoreSpin = dlg.findChild<QSpinBox*>(QStringLiteral("bpIgnoreCountSpin"));
    auto* presetCombo = dlg.findChild<QComboBox*>(QStringLiteral("breakpointPresetCombo"));
    QVERIFY(condEdit && ignoreSpin && presetCombo);

    dlg.show();
    QApplication::processEvents();
    condEdit->setFocus();
    QApplication::processEvents();
    QVERIFY(dlg.isVisible());
    ignoreSpin->setFocus();
    QApplication::processEvents();
    QVERIFY2(dlg.isVisible(), "Moving focus to sibling spinbox must not dismiss dialog");
    presetCombo->setFocus();
    QApplication::processEvents();
    QVERIFY2(dlg.isVisible(), "Moving focus to sibling combo must not dismiss dialog");

    // 4. Escape while m_conditionEdit has focus closes cleanly with zero mutations.
    QSignalSpy acceptSpy(&dlg, &QDialog::accepted);
    QSignalSpy removeEscSpy(&dlg, &gridlock::ui::ConditionalBreakpointDialog::removeBreakpointRequested);
    QSignalSpy enabledSpy(&dlg, &gridlock::ui::ConditionalBreakpointDialog::breakpointEnabledToggled);
    condEdit->setFocus();
    QApplication::processEvents();
    QTest::keyClick(condEdit, Qt::Key_Escape);
    QApplication::processEvents();
    QVERIFY(!dlg.isVisible());
    QCOMPARE(dlg.result(), static_cast<int>(QDialog::Rejected));
    QVERIFY(!dlg.isRemoveRequested());
    QCOMPARE(acceptSpy.count(), 0);
    QCOMPARE(removeEscSpy.count(), 0);
    QCOMPARE(enabledSpy.count(), 0);

    // 5. F9 while m_conditionEdit has focus triggers Remove Breakpoint and closes the dialog.
    gridlock::ui::ConditionalBreakpointDialog dlgF9(QStringLiteral("i == 5"), &parentWin);
    auto* condEditF9 = dlgF9.findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"));
    QVERIFY(condEditF9 != nullptr);
    QSignalSpy f9AcceptSpy(&dlgF9, &QDialog::accepted);
    QSignalSpy f9RemoveSpy(&dlgF9, &gridlock::ui::ConditionalBreakpointDialog::removeBreakpointRequested);
    dlgF9.show();
    QApplication::processEvents();
    condEditF9->setFocus();
    QApplication::processEvents();
    QTest::keyClick(condEditF9, Qt::Key_F9);
    QApplication::processEvents();
    QVERIFY2(dlgF9.isRemoveRequested(), "F9 inside m_conditionEdit must set isRemoveRequested()");
    QVERIFY2(!dlgF9.isVisible(), "F9 inside m_conditionEdit must close the dialog");
    QCOMPARE(f9RemoveSpy.count(), 1);
    QCOMPARE(f9AcceptSpy.count(), 1);
  }

  void testConditionalBreakpointDialogCompetingParentF9AndXcbModifiers() {
    auto sendOverrideAndPress = [](QWidget* target, Qt::Key key, Qt::KeyboardModifiers mods,
                                   const QString& text = QString()) {
      QKeyEvent ov(QEvent::ShortcutOverride, key, mods, text);
      ov.ignore();
      QApplication::sendEvent(target, &ov);
      QKeyEvent kp(QEvent::KeyPress, key, mods, text);
      QApplication::sendEvent(target, &kp);
      QKeyEvent kr(QEvent::KeyRelease, key, mods, text);
      QApplication::sendEvent(target, &kr);
      QApplication::processEvents();
    };

    for (const Qt::ShortcutContext ctx : {Qt::WindowShortcut, Qt::ApplicationShortcut}) {
      QWidget parentWin;
      parentWin.resize(640, 480);
      auto* parentF9Act = new QAction(QStringLiteral("ParentToggleBp"), &parentWin);
      parentF9Act->setShortcut(QKeySequence(Qt::Key_F9));
      parentF9Act->setShortcutContext(ctx);
      parentWin.addAction(parentF9Act);
      QSignalSpy parentF9Spy(parentF9Act, &QAction::triggered);
      parentWin.show();
      QApplication::processEvents();

      // 1. Typing 'Z' works and F9 with NoModifier, KeypadModifier, GroupSwitchModifier, or
      //    AltModifier (libxdo/xdotool key F9 XKB level-4 Mod1Mask) removes once without firing parent F9.
      for (const Qt::KeyboardModifiers mods :
           {Qt::KeyboardModifiers(Qt::NoModifier), Qt::KeyboardModifiers(Qt::KeypadModifier),
            Qt::KeyboardModifiers(Qt::GroupSwitchModifier), Qt::KeyboardModifiers(Qt::AltModifier)}) {
        gridlock::ui::ConditionalBreakpointDialog dlg(QString(), &parentWin);
        auto* condEdit = dlg.findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"));
        QVERIFY(condEdit != nullptr);
        QSignalSpy removeSpy(&dlg, &gridlock::ui::ConditionalBreakpointDialog::removeBreakpointRequested);

        dlg.show();
        QApplication::processEvents();
        condEdit->setFocus();
        QApplication::processEvents();

        QTest::keyClicks(condEdit, QStringLiteral("Z"));
        QApplication::processEvents();
        QCOMPARE(condEdit->text(), QStringLiteral("Z"));
        QVERIFY(dlg.isVisible());

        sendOverrideAndPress(condEdit, Qt::Key_F9, mods);
        QCOMPARE(removeSpy.count(), 1);
        QVERIFY(dlg.isRemoveRequested());
        QVERIFY(!dlg.isVisible());
        QCOMPARE(parentF9Spy.count(), 0);
      }

      // 2. Real QWindow QShortcutMap key delivery + non-editor child focus + Escape cancellation.
      {
        gridlock::ui::ConditionalBreakpointDialog dlg(QStringLiteral("rank == 0"), &parentWin);
        auto* enabledChk = dlg.findChild<QCheckBox*>(QStringLiteral("bpEnabledCheck"));
        QVERIFY(enabledChk != nullptr);
        QSignalSpy removeSpy(&dlg, &gridlock::ui::ConditionalBreakpointDialog::removeBreakpointRequested);
        dlg.show();
        QApplication::processEvents();
        enabledChk->setFocus();
        QApplication::processEvents();
        QVERIFY(dlg.windowHandle() != nullptr);

        QTest::keyClick(dlg.windowHandle(), Qt::Key_F9);
        QApplication::processEvents();
        QCOMPARE(removeSpy.count(), 1);
        QVERIFY(!dlg.isVisible());
        QCOMPARE(parentF9Spy.count(), 0);
      }
      {
        gridlock::ui::ConditionalBreakpointDialog dlgEsc(QStringLiteral("step == 2"), &parentWin);
        auto* condEdit = dlgEsc.findChild<QLineEdit*>(QStringLiteral("breakpointConditionEdit"));
        QVERIFY(condEdit != nullptr);
        QSignalSpy removeSpy(&dlgEsc, &gridlock::ui::ConditionalBreakpointDialog::removeBreakpointRequested);
        QSignalSpy acceptSpy(&dlgEsc, &QDialog::accepted);
        dlgEsc.show();
        QApplication::processEvents();
        condEdit->setFocus();
        QApplication::processEvents();

        QTest::keyClick(dlgEsc.windowHandle(), Qt::Key_Escape);
        QApplication::processEvents();
        QVERIFY(!dlgEsc.isVisible());
        QVERIFY(!dlgEsc.isRemoveRequested());
        QCOMPARE(removeSpy.count(), 0);
        QCOMPARE(acceptSpy.count(), 0);
        QCOMPARE(parentF9Spy.count(), 0);
      }
    }
  }
};

QTEST_MAIN(TestUiHelpersAndDialogs)
#include "test_ui_helpers_and_dialogs.moc"
