/**
 * @file test_ui_docks_and_terminal.cpp
 * @brief Headless offscreen UI tests for `SpackManager`, `TerminalDockWidget` /
 *        `TerminalSessionContainer` / `TerminalThemeBridge`, and `CallStackDockWidget` layout.
 */

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

#include <memory>

#ifdef __linux__
#include <csignal>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "ScopedEnvGuard.hpp"
#include "core/hpc/system/LocalSlurmBackend.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/docks/CallStackDockWidget.hpp"
#include "ui/docks/TerminalDockWidget.hpp"
#include "ui/docks/TerminalSessionContainer.hpp"
#include "ui/widgets/explorer/SpackManager.hpp"

namespace {

using gridlock::ui_test::ScopedEnvGuard;

#ifdef __linux__
bool isLiveNonZombiePid(int pid) {
  if (pid <= 0 || ::kill(pid, 0) != 0) return false;
  QFile statusFile(QStringLiteral("/proc/%1/status").arg(pid));
  if (!statusFile.open(QIODevice::ReadOnly)) return false;
  return !statusFile.readAll().contains("State:\tZ");
}
#endif

}  // namespace

class TestUiDocksAndTerminal : public QObject {
  Q_OBJECT

 private slots:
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
    const QString generatedScheme =
        gridlock::core::ConfigManager::cacheDirectory() + QStringLiteral("/terminal_themes/") +
        tab0->colorScheme() + QStringLiteral(".colorscheme");
    QVERIFY2(QFileInfo::exists(generatedScheme), qPrintable(generatedScheme));
    QVERIFY2(!QFileInfo::exists(cfgDir.filePath(QStringLiteral("terminal_themes/") +
                                                tab0->colorScheme() + QStringLiteral(".colorscheme"))),
             "terminal_themes must live under cacheDirectory(), not configDirectory()");
    {
      QFile sf(generatedScheme);
      QVERIFY(sf.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString text = QString::fromUtf8(sf.readAll());
      QVERIFY(text.contains(QStringLiteral("[Background]")));
      QVERIFY(text.contains(QStringLiteral("[Foreground]")));
      QVERIFY(text.contains(QStringLiteral("[Color7Intense]")));
    }
#endif
    {
      const QString pruneDir =
          gridlock::core::ConfigManager::cacheDirectory() + QStringLiteral("/terminal_themes");
      QVERIFY(QDir().mkpath(pruneDir));
      const QString staleHash = pruneDir + QStringLiteral("/GridLock_gridlock_slate_deadbeef.colorscheme");
      const QString keepHash = pruneDir + QStringLiteral("/GridLock_gridlock_slate_12345678.colorscheme");
      const QString otherTheme = pruneDir + QStringLiteral("/GridLock_nord_dark_abcdef01.colorscheme");
      for (const QString& p : {staleHash, keepHash, otherTheme}) {
        QFile f(p);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("[General]\nOpacity=1\n");
      }
      TerminalDockWidget::pruneStaleColorSchemes(
          pruneDir, QStringLiteral("gridlock_slate"),
          QStringLiteral("GridLock_gridlock_slate_12345678.colorscheme"));
      QVERIFY2(!QFileInfo::exists(staleHash), "Stale colorscheme hash for same theme must be pruned");
      QVERIFY2(QFileInfo::exists(keepHash), "Active colorscheme hash must be kept");
      QVERIFY2(QFileInfo::exists(otherTheme), "Other themes' colorschemes must not be pruned");
    }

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

  void testFallbackTerminalRendersPromptAndCommandOutput() {
#if !(defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6)
    QStringList shellsToTest;
    if (const QString zshPath = QStandardPaths::findExecutable(QStringLiteral("zsh")); !zshPath.isEmpty()) {
      shellsToTest.append(zshPath);
    }
    if (const QString shPath = QStandardPaths::findExecutable(QStringLiteral("sh")); !shPath.isEmpty()) {
      shellsToTest.append(shPath);
    }
    QVERIFY2(!shellsToTest.isEmpty(), "Expected at least one POSIX shell (zsh or sh) on PATH");

    for (const QString& shellExe : shellsToTest) {
      gridlock::ui::TerminalDockWidget term(QStringLiteral("Fallback"));
      term.setShellProgram(shellExe);
      term.resize(640, 240);
      term.show();
      term.ensureShellStarted();
      QApplication::processEvents();

      auto* view = term.findChild<QPlainTextEdit*>(QStringLiteral("fallbackTerminalView"));
      QVERIFY2(view != nullptr, "Fallback terminal QPlainTextEdit must exist when HAVE_QTERMWIDGET6 == 0");

      // Wait for an interactive prompt / startup text without tight unoptimized timing caps.
      QTRY_VERIFY_WITH_TIMEOUT(!view->toPlainText().trimmed().isEmpty(), 4000);

      // Verify sending a command produces visible output in the fallback view.
      term.sendCommand(QStringLiteral("echo GRIDLOCK_TERM_OK"));
      QTRY_VERIFY_WITH_TIMEOUT(view->toPlainText().contains(QStringLiteral("GRIDLOCK_TERM_OK")), 4000);

      // Verify typing into the fallback view and pressing Return executes and renders output.
      view->setFocus();
      QTextCursor cur = view->textCursor();
      cur.movePosition(QTextCursor::End);
      cur.insertText(QStringLiteral("echo GRIDLOCK_ENTER_OK"));
      view->setTextCursor(cur);
      QKeyEvent enterEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
      QApplication::sendEvent(view, &enterEv);
      QTRY_VERIFY_WITH_TIMEOUT(view->toPlainText().contains(QStringLiteral("GRIDLOCK_ENTER_OK")), 4000);

#ifdef __linux__
      const int pid = term.shellPid();
      QVERIFY2(pid > 0, qPrintable(QStringLiteral("Expected live shell PID for %1").arg(shellExe)));
      term.shutdownTerminalSession();
      QTRY_VERIFY_WITH_TIMEOUT(!isLiveNonZombiePid(pid), 3000);
#else
      term.shutdownTerminalSession();
#endif
    }
#else
    QSKIP("Fallback QProcess terminal path is disabled when HAVE_QTERMWIDGET6 == 1");
#endif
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
        QVERIFY(comboR.width() >= threadCombo->minimumSizeHint().width() && comboR.width() > 0);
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
        QVERIFY(singleR.width() > 0 && mergedR.width() > 0 && ompR.width() > 0);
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
};

QTEST_MAIN(TestUiDocksAndTerminal)
#include "test_ui_docks_and_terminal.moc"
