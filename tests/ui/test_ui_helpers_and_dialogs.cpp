/**
 * @file test_ui_helpers_and_dialogs.cpp
 * @brief Headless offscreen UI tests for FileDialogHelper, FileIconProvider,
 *        TutorialDialog, AboutDialog, SpackManager, and TerminalDockWidget/TerminalThemeBridge.
 */

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHeaderView>
#include <QIcon>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeView>
#include <QUrl>
#include <QtTest/QtTest>

#ifdef __linux__
#include <csignal>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "core/binary/ElfBinaryInspector.hpp"
#include "core/hpc/system/LocalSlurmBackend.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/docks/CallStackDockWidget.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/project/AboutDialog.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/views/editor/GitGutterPopovers.hpp"
#include "ui/dialogs/tutorial/TutorialDialog.hpp"
#include "ui/docks/TerminalDockWidget.hpp"
#include "ui/docks/TerminalSessionContainer.hpp"
#include "ui/utils/FileDialogHelper.hpp"
#include "ui/widgets/explorer/FileIconProvider.hpp"
#include "ui/widgets/explorer/SpackManager.hpp"

namespace {

class ScopedEnvGuard {
 public:
  ScopedEnvGuard(const char* name, const QByteArray& value)
      : m_name(name), m_hadPrev(qEnvironmentVariableIsSet(name)), m_prev(qgetenv(name)) {
    qputenv(name, value);
  }
  explicit ScopedEnvGuard(const char* name)
      : m_name(name), m_hadPrev(qEnvironmentVariableIsSet(name)), m_prev(qgetenv(name)) {
    qunsetenv(name);
  }
  ~ScopedEnvGuard() {
    if (m_hadPrev) qputenv(m_name, m_prev);
    else qunsetenv(m_name);
  }

 private:
  const char* m_name;
  bool m_hadPrev;
  QByteArray m_prev;
};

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

#ifdef __linux__
bool isLiveNonZombiePid(int pid) {
  if (pid <= 0 || ::kill(pid, 0) != 0) return false;
  QFile statusFile(QStringLiteral("/proc/%1/status").arg(pid));
  if (!statusFile.open(QIODevice::ReadOnly)) return false;
  return !statusFile.readAll().contains("State:\tZ");
}
#endif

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
    const QString ghostPath = wsDir.filePath(QStringLiteral("ghost_bookmark_does_not_exist"));
    dlg.setSidebarUrls({QUrl::fromLocalFile(ghostPath), QUrl::fromLocalFile(extCanon), QUrl::fromLocalFile(extCanon)});
    FileDialogHelper::configureFileDialog(&dlg, wsDir.path(), QStringLiteral("dump.csv"));
    QVERIFY(dlg.testOption(QFileDialog::DontUseNativeDialog));
    QCOMPARE(QFileInfo(dlg.directory().absolutePath()).canonicalFilePath(), wsCanon);
    QVERIFY(dlg.minimumWidth() >= 920 && dlg.minimumHeight() >= 560);

    QStringList sidebarPaths;
    for (const QUrl& u : dlg.sidebarUrls()) {
      sidebarPaths.append(u.toLocalFile());
    }
    QVERIFY(!sidebarPaths.contains(ghostPath));
    QVERIFY(sidebarPaths.contains(wsCanon));
    QCOMPARE(sidebarPaths.count(extCanon), 1);

    for (QTreeView* tv : dlg.findChildren<QTreeView*>()) {
      QCOMPARE(tv->textElideMode(), Qt::ElideNone);
      QVERIFY(tv->minimumWidth() >= 520);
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

  void testSpackManagerWithMockShimListingErrorsMalformedAndCancellation() {
#ifdef __linux__
    QTemporaryDir cfgDir;
    QTemporaryDir binDir;
    QVERIFY(cfgDir.isValid() && binDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    // Configure empty spackRoot so LocalSlurmBackend resolves `spack` from PATH.
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();
    auto slCfg = cfg.slurmSettings();
    slCfg.spackRoot.clear();
    cfg.saveSlurmSettings(slCfg);

    // Create hermetic mock `spack` shim controlled by GRIDLOCK_MOCK_SPACK_MODE.
    const QString mockSpack = binDir.filePath(QStringLiteral("spack"));
    {
      QFile f(mockSpack);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(
          "#!/bin/sh\n"
          "mode=\"${GRIDLOCK_MOCK_SPACK_MODE:-list}\"\n"
          "case \"$mode\" in\n"
          "  list)\n"
          "    printf '[+] /opt/spack/linux-x86_64\\n'\n"
          "    printf 'openmpi@5.0.3\\n'\n"
          "    printf 'hypre@2.31.0\\n'\n"
          "    printf 'mfem@4.9\\n'\n"
          "    printf 'caliper@2.11.0\\n'\n"
          "    exit 0\n"
          "    ;;\n"
          "  fail)\n"
          "    printf 'Error: environment hpc-env failed to load (exit 2)\\n' >&2\n"
          "    exit 2\n"
          "    ;;\n"
          "  malformed)\n"
          "    printf '{broken_json: [1, 2,\\n  yaml: : : invalid\\n'\n"
          "    exit 0\n"
          "    ;;\n"
          "  hang)\n"
          "    exec sleep 30\n"
          "    ;;\n"
          "esac\n");
    }
    QVERIFY(QFile::setPermissions(mockSpack,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

    const QByteArray origPath = qgetenv("PATH");
    ScopedEnvGuard pathEnv("PATH", binDir.path().toUtf8() + ":" + origPath);

    gridlock::core::LocalSlurmBackend backend;
    gridlock::ui::SpackManager spack(&backend);
    auto* filterEdit = spack.findChild<QLineEdit*>(QStringLiteral("spackFilterEdit"));
    auto* fetchBtn = spack.findChild<QPushButton*>(QStringLiteral("spackFetchButton"));
    auto* clearBtn = spack.findChild<QPushButton*>(QStringLiteral("spackClearButton"));
    auto* statusLbl = spack.findChild<QLabel*>(QStringLiteral("status"));
    auto* consoleEdit = spack.findChild<QPlainTextEdit*>(QStringLiteral("spackConsoleEdit"));
    QVERIFY(filterEdit && fetchBtn && clearBtn && statusLbl && consoleEdit);

    // 1. Successful environment/package listing + local substring filtering + clear.
    {
      ScopedEnvGuard modeEnv("GRIDLOCK_MOCK_SPACK_MODE", "list");
      QSignalSpy readySpy(&backend, &gridlock::core::HpcBackend::packagesReady);
      fetchBtn->click();
      QVERIFY(!fetchBtn->isEnabled());
      QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
      QVERIFY(fetchBtn->isEnabled());
      QCOMPARE(statusLbl->text(), QStringLiteral("4 packages"));
      QVERIFY(consoleEdit->toPlainText().contains(QStringLiteral("openmpi@5.0.3")));
      QVERIFY(consoleEdit->toPlainText().contains(QStringLiteral("caliper@2.11.0")));

      filterEdit->setText(QStringLiteral("mpi"));
      QApplication::processEvents();
      QVERIFY(consoleEdit->toPlainText().contains(QStringLiteral("openmpi@5.0.3")));
      QVERIFY(!consoleEdit->toPlainText().contains(QStringLiteral("caliper@2.11.0")));
      QVERIFY(consoleEdit->toPlainText().contains(QStringLiteral("matched 1 / 5")));

      clearBtn->click();
      QCOMPARE(statusLbl->text(), QStringLiteral("Idle"));
      QVERIFY(consoleEdit->toPlainText().isEmpty());
      filterEdit->clear();
    }

    // 2. Non-zero exit code error handling + jobSubmitted / commandFinished signal routing.
    {
      ScopedEnvGuard modeEnv("GRIDLOCK_MOCK_SPACK_MODE", "fail");
      QSignalSpy readySpy(&backend, &gridlock::core::HpcBackend::packagesReady);
      spack.onFetchPackages();
      QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
      QVERIFY(fetchBtn->isEnabled());
      QCOMPARE(statusLbl->text(), QStringLiteral("Error"));
      QVERIFY(consoleEdit->toPlainText().contains(QStringLiteral("[ERR] spack find failed:")));
      QVERIFY(consoleEdit->toPlainText().contains(QStringLiteral("failed to load")));

      QSignalSpy jobSpy(&spack, &gridlock::ui::SpackManager::jobSubmitted);
      emit backend.slurmJobSubmitted({true, QStringLiteral("Submitted batch job 123"), QString()});
      QCOMPARE(jobSpy.count(), 1);
      emit backend.slurmJobSubmitted({false, QString(), QStringLiteral("sbatch rejected")});
      QCOMPARE(jobSpy.count(), 1);
      emit backend.commandFinished(QStringLiteral("spack unload"),
                                   {false, QString(), QStringLiteral("module not loaded")});
      QVERIFY(consoleEdit->toPlainText().contains(QStringLiteral("[ERR] [spack unload] module not loaded")));
    }

    // 3. Malformed JSON/YAML output handled gracefully without crashing.
    {
      ScopedEnvGuard modeEnv("GRIDLOCK_MOCK_SPACK_MODE", "malformed");
      QSignalSpy readySpy(&backend, &gridlock::core::HpcBackend::packagesReady);
      spack.onFetchPackages();
      QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
      QVERIFY(fetchBtn->isEnabled());
      QVERIFY(consoleEdit->toPlainText().contains(QStringLiteral("broken_json")));
    }

    // 4. Missing `spack` executable on stripped PATH reports error cleanly.
    {
      QTemporaryDir emptyPathDir;
      QVERIFY(emptyPathDir.isValid());
      ScopedEnvGuard strippedPath("PATH", emptyPathDir.path().toUtf8());
      QSignalSpy readySpy(&backend, &gridlock::core::HpcBackend::packagesReady);
      spack.onFetchPackages();
      QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 5000);
      QVERIFY(fetchBtn->isEnabled());
      QCOMPARE(statusLbl->text(), QStringLiteral("Error"));
    }

    // 5. Subprocess cancellation / teardown safety while `spack` hangs in-flight.
    {
      ScopedEnvGuard modeEnv("GRIDLOCK_MOCK_SPACK_MODE", "hang");
      auto ephemeralBackend = std::make_unique<gridlock::core::LocalSlurmBackend>();
      auto ephemeralSpack = std::make_unique<gridlock::ui::SpackManager>(ephemeralBackend.get());
      ephemeralSpack->onFetchPackages();
      QApplication::processEvents();
      QElapsedTimer teardownTimer;
      teardownTimer.start();
      ephemeralSpack.reset();
      ephemeralBackend.reset();
      QApplication::processEvents();
      QVERIFY2(teardownTimer.elapsed() < 3000,
               "Destroying SpackManager + LocalSlurmBackend during hung spack must terminate quickly");
    }
#else
    QSKIP("Mock shell shim test requires Linux");
#endif
  }

  void testTerminalTeardownAnsiNonAsciiThemeBridgeAndFallbacks() {
    using gridlock::ui::TerminalDockWidget;
    using gridlock::ui::TerminalSessionContainer;

    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& tm = gridlock::core::ThemeManager::instance();
    const QString prevTheme = tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&]() {
      tm.setTheme(prevTheme,
                  gridlock::core::ThemeManager::polarityForTheme(prevTheme),
                  gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    });

    // 1. TerminalThemeBridge light/dark palette mapping and scheme overrides.
    TerminalSessionContainer container;
    TerminalDockWidget* tab0 = container.activeTerminal();
    QVERIFY(tab0 != nullptr);

    tm.setTheme(QStringLiteral("gridlock_slate"),
                gridlock::core::managers::ThemePolarity::Dark,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    container.reloadStyle();
    const QColor darkBg = tab0->activeBackgroundColor();
    const QColor darkFg = tab0->activeForegroundColor();
    const QVector<QColor> darkAnsi = tab0->activeAnsiPalette();
    QCOMPARE(darkAnsi.size(), 16);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(darkBg) < 0.20);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(darkFg) > 0.50);
    QVERIFY(tab0->colorScheme().startsWith(QStringLiteral("GridLock_")));

#if defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6
    const QString generatedScheme = cfgDir.filePath(
        QStringLiteral("terminal_themes/") + tab0->colorScheme() + QStringLiteral(".colorscheme"));
    QVERIFY2(QFileInfo::exists(generatedScheme), qPrintable(generatedScheme));
    {
      QFile sf(generatedScheme);
      QVERIFY(sf.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString text = QString::fromUtf8(sf.readAll());
      QVERIFY(text.contains(QStringLiteral("[Background]")));
      QVERIFY(text.contains(QStringLiteral("[Foreground]")));
      QVERIFY(text.contains(QStringLiteral("[Color7Intense]")));
    }
#endif

    tm.setTheme(QStringLiteral("daylight_light"),
                gridlock::core::managers::ThemePolarity::Light,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
    container.reloadStyle();
    const QColor lightBg = tab0->activeBackgroundColor();
    const QColor lightFg = tab0->activeForegroundColor();
    const QVector<QColor> lightAnsi = tab0->activeAnsiPalette();
    QCOMPARE(lightAnsi.size(), 16);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(lightBg) > 0.70);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(lightFg) < 0.25);
    QVERIFY(darkAnsi[0] != lightAnsi[0]);
    QVERIFY(darkAnsi[15] != lightAnsi[15]);

    // Explicit scheme override (including nonexistent fallback scheme) and "auto" reset.
    tab0->setColorSchemeOverride(QStringLiteral("NonExistentScheme_FallbackTest"));
    QCOMPARE(tab0->colorSchemeOverride(), QStringLiteral("NonExistentScheme_FallbackTest"));
    tab0->setColorSchemeOverride(QStringLiteral("auto"));
    QVERIFY(tab0->colorSchemeOverride().isEmpty());
    QVERIFY(tab0->colorScheme().startsWith(QStringLiteral("GridLock_")));

    // 2. Shell executable resolution fallback chain (invalid path, empty, stripped PATH + unset SHELL).
    QVERIFY(!TerminalDockWidget::resolveShellExecutable(QStringLiteral("/nonexistent/shell_xyz")).isEmpty());
    {
      QTemporaryDir emptyDir;
      QVERIFY(emptyDir.isValid());
      ScopedEnvGuard emptyPath("PATH", emptyDir.path().toUtf8());
      ScopedEnvGuard unsetShell("SHELL");
      const QString fallbackShell = TerminalDockWidget::resolveShellExecutable(QString());
      QVERIFY(fallbackShell.endsWith(QStringLiteral("/bash")) || fallbackShell.endsWith(QStringLiteral("/sh")));
    }

    // 3. ANSI color + UTF-8 non-ASCII command & clipboard handling + PTY teardown without zombies.
    TerminalDockWidget* tab1 = container.createSession(QStringLiteral("Build"));
    TerminalDockWidget* tab2 = container.createSession(QStringLiteral("Logs"));
    QVERIFY(tab1 != nullptr && tab2 != nullptr);
    tab0->ensureShellStarted();
    tab1->ensureShellStarted();
    tab2->ensureShellStarted();
    QApplication::processEvents();

    const QString ansiUtf8Cmd = QStringLiteral("printf '\\033[32mOK\\033[0m caf\\xc3\\xa9 \\xce\\xbb'");
    tab0->sendCommand(ansiUtf8Cmd);
    QCOMPARE(tab0->lastSentCommand(), ansiUtf8Cmd);
    if (QClipboard* cb = QGuiApplication::clipboard()) {
      const QString utf8Clip = QStringLiteral("echo \"café λ 漢字\"");
      cb->setText(utf8Clip);
      tab0->pasteFromClipboard();
      QCOMPARE(tab0->lastPastedText(), utf8Clip);
    }

#ifdef __linux__
    const int pid0 = tab0->shellPid();
    const int pid1 = tab1->shellPid();
    const int pid2 = tab2->shellPid();
    QVERIFY(pid0 > 0 && pid1 > 0 && pid2 > 0);
    QVERIFY(pid0 != pid1 && pid1 != pid2);

    // Close tab2 and verify widget destruction AND OS process reap (no zombie).
    QPointer<TerminalDockWidget> guard2(tab2);
    container.closeSession(2);
    QApplication::processEvents();
    QVERIFY(guard2.isNull());
    QTRY_VERIFY_WITH_TIMEOUT(!isLiveNonZombiePid(pid2), 3000);
    QVERIFY(isLiveNonZombiePid(pid0));
    QVERIFY(isLiveNonZombiePid(pid1));

    // Close other sessions keeping tab0 -> tab1 destroyed and reaped, tab0 stays alive.
    QPointer<TerminalDockWidget> guard1(tab1);
    container.closeOtherSessions(0);
    QApplication::processEvents();
    QVERIFY(guard1.isNull());
    QCOMPARE(container.sessionCount(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!isLiveNonZombiePid(pid1), 3000);
    QVERIFY(isLiveNonZombiePid(pid0));

    // Closing last tab reaps tab0 and spawns a fresh deferred "Terminal 1".
    QPointer<TerminalDockWidget> guard0(tab0);
    container.closeSession(0);
    QApplication::processEvents();
    QVERIFY(guard0.isNull());
    QTRY_VERIFY_WITH_TIMEOUT(!isLiveNonZombiePid(pid0), 3000);
    QCOMPARE(container.sessionCount(), 1);
    QVERIFY(container.activeTerminal() != nullptr && !container.activeTerminal()->isShellStarted());
#endif

    // 4. Graceful post-shutdown / null-backend degradation (idempotent shutdown + safe API calls).
    TerminalDockWidget standaloneTerm(QStringLiteral("Standalone"));
    standaloneTerm.ensureShellStarted();
    standaloneTerm.shutdownTerminalSession();
    standaloneTerm.shutdownTerminalSession();  // idempotent second call
    QCOMPARE(standaloneTerm.shellPid(), 0);
    QVERIFY(!standaloneTerm.hasSelection());
    standaloneTerm.sendCommand(QStringLiteral("echo after_shutdown"));
    standaloneTerm.clearTerminal();
    standaloneTerm.selectAllText();
    standaloneTerm.copySelection();
    standaloneTerm.reloadStyle();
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

  void testCallStackModeBarAndColumnLayoutAtStandardAndNarrowWidths() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme =
        tm.activeThemeId().isEmpty() ? QStringLiteral("gridlock_slate") : tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&tm, origTheme]() { tm.applyTheme(origTheme, false); });

    gridlock::ui::CallStackDockWidget csDock;
    auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, quint64 addr) {
      StackFrameEntry f;
      f.level = lvl;
      f.function = fn;
      f.file = file;
      f.line = line;
      f.address = addr;
      return f;
    };
    const QVector<StackFrameEntry> frames = {
        mkFrame(0, QStringLiteral("MPI_Send"), QStringLiteral("/usr/lib/libmpi.so.40"), 0, 0x00007ffff7b21410ULL),
        mkFrame(1, QStringLiteral("std::vector<double>::_M_realloc_insert"), QStringLiteral("/src/deadlock_ring.cpp"), 34, 0x0000000000401183ULL),
        mkFrame(2, QStringLiteral("__libc_start_main"), QStringLiteral("/lib64/libc.so.6"), 0, 0x00007ffff7829d90ULL),
    };
    ThreadEntry th;
    th.threadId = 1;
    th.name = QStringLiteral("very_long_openmp_worker_thread_name_001");
    th.state = QStringLiteral("stopped");
    th.isCurrent = true;
    csDock.setThreads({th});
    csDock.setStackFrames(frames, 1);

    auto* threadCombo = csDock.findChild<QComboBox*>(QStringLiteral("threadSelectorCombo"));
    auto* singleBtn = csDock.findChild<QToolButton*>(QStringLiteral("callStackModeSingleBtn"));
    auto* mergedBtn = csDock.findChild<QToolButton*>(QStringLiteral("callStackModeMergedBtn"));
    auto* hideOmpCheck = csDock.findChild<QCheckBox*>(QStringLiteral("callStackCollapseOmpCheck"));
    auto* table = csDock.findChild<QTableWidget*>(QStringLiteral("callStackTable"));
    QVERIFY(threadCombo && singleBtn && mergedBtn && hideOmpCheck && table);

    for (const QString& themeId : {QStringLiteral("gridlock_slate"), QStringLiteral("one_light")}) {
      tm.applyTheme(themeId, false);
      csDock.reloadStyle();
      for (const int dockW : {320, 235, 195}) {
        csDock.resize(dockW, 360);
        csDock.show();
        QApplication::processEvents();
        QTest::qWait(20);

        const QRect dockRect = csDock.rect();
        auto mapRect = [&](QWidget* w) {
          return QRect(w->mapTo(&csDock, QPoint(0, 0)), w->size());
        };

        // 1. Thread combo right edge stays unclipped inside dock bounds.
        const QRect comboR = mapRect(threadCombo);
        QVERIFY(threadCombo->isVisible());
        QVERIFY(comboR.width() >= 40);
        QVERIFY2(comboR.right() <= dockRect.right(),
                 qPrintable(QStringLiteral("Thread combo clipped at w=%1: right=%2 > %3")
                                .arg(dockW).arg(comboR.right()).arg(dockRect.right())));

        // 2. Single, Merged, and Hide OMP are all visible, non-overlapping, and inside bounds.
        QVERIFY(singleBtn->isVisible());
        QVERIFY(mergedBtn->isVisible());
        QVERIFY(hideOmpCheck->isVisible());
        const QRect singleR = mapRect(singleBtn);
        const QRect mergedR = mapRect(mergedBtn);
        const QRect ompR = mapRect(hideOmpCheck);
        QVERIFY(singleR.width() > 20 && mergedR.width() > 20 && ompR.width() > 20);
        QVERIFY2(singleR.right() <= dockRect.right() && mergedR.right() <= dockRect.right() &&
                     ompR.right() <= dockRect.right(),
                 qPrintable(QStringLiteral("Mode control clipped at w=%1").arg(dockW)));
        QVERIFY(!singleR.intersects(mergedR));
        QVERIFY(!singleR.intersects(ompR));
        QVERIFY(!mergedR.intersects(ompR));

        // 3. All 4 columns (#, Function, Location, Address) stay visible inside viewport width.
        QHeaderView* hdr = table->horizontalHeader();
        QVERIFY(hdr != nullptr);
        const int vw = table->viewport()->width();
        int totalColW = 0;
        for (int c = 0; c < 4; ++c) {
          QVERIFY(!hdr->isSectionHidden(c));
          const int cw = hdr->sectionSize(c);
          QVERIFY2(cw >= 20, qPrintable(QStringLiteral("Column %1 collapsed to %2 at w=%3")
                                            .arg(c).arg(cw).arg(dockW)));
          totalColW += cw;
        }
        QVERIFY2(totalColW <= vw + 2,
                 qPrintable(QStringLiteral("Columns overflow viewport at w=%1: total=%2 vw=%3")
                                .arg(dockW).arg(totalColW).arg(vw)));
      }
    }
    csDock.hide();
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
};

QTEST_MAIN(TestUiHelpersAndDialogs)
#include "test_ui_helpers_and_dialogs.moc"
