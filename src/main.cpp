/**
 * @file main.cpp
 * @brief Application entry point and platform initialization for the GridLock MPI Debugger.
 *
 * Configures Wayland/Mesa surface parameters, evaluates pre-GUI command-line flags
 * (--headless and --snapshot) to select the Qt offscreen platform plugin when
 * running non-interactively, initializes the global ThemeManager and font database,
 * synchronizes the configured live debugger coordinator (`gdb` or `lldb-dap`) on MainWindow,
 * and dispatches either snapshot capture, interactive tutorial mode, automated test mode,
 * or the standard GUI event loop.
 */

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <functional>
#include <memory>
#include <unistd.h>

#include <QApplication>
#include <QColor>
#include <QCommandLineParser>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QLoggingCategory>
#include <QPalette>
#include <QPixmap>
#include <QProcess>
#include <QScopeGuard>
#include <QSet>
#include <QSocketNotifier>
#include <QSplashScreen>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QSurfaceFormat>
#include <QThreadPool>
#include <QTimer>

#include "QtAdvancedStylesheet.h"
#include "automation/GridLockAutomationRunner.hpp"
#include "cli/BatchLuaRunner.hpp"
#include "cli/BatchReportExporter.hpp"
#include "cli/BatchRunner.hpp"
#include "core/Version.hpp"
#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/config/InitLuaLoader.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeImporter.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/mcp/McpServerHost.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "core/mpi/MpiLimits.hpp"
#include "core/plugins/PluginVerifier.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/lsp/LspClientRegistry.hpp"
#include "core/utils/CliParser.hpp"
#include "core/utils/GridlockLog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/dialogs/project/UiShowcaseDialog.hpp"
#include "ui/dialogs/tutorial/TutorialDialog.hpp"

namespace {
volatile sig_atomic_t g_signalPipeWriteFd = -1;

void handlePosixTerminationSignal(int sig) noexcept {
  const int savedErrno = errno;
  const int writeFd = static_cast<int>(g_signalPipeWriteFd);
  if (writeFd >= 0) {
    const char byte = static_cast<char>(sig);
    [[maybe_unused]] const ssize_t n = ::write(writeFd, &byte, 1);
  }
  errno = savedErrno;
}

bool hasElfMagicHeader(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray hdr = f.read(4);
  return hdr.size() == 4 && hdr[0] == '\x7f' && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F';
}
}  // namespace

// Global verbosity flag toggled via the --verbose command-line option.
bool g_isVerbose = false;

/**
 * @brief Custom Qt message handler that filters debug/info logs unless verbose mode is active.
 * @param type Severity category of the emitted Qt diagnostic message.
 * @param context Source file, line, and function metadata (unused in production output).
 * @param msg Formatted diagnostic message payload.
 */
void gridlockMessageHandler(QtMsgType type, const QMessageLogContext& /*context*/, const QString& msg) {
  // Suppress noisy debug and info messages during standard non-verbose execution.
  if (!g_isVerbose && (type == QtDebugMsg || type == QtInfoMsg)) {
    return;
  }
  // Suppress benign Wayland QPA subwindow grab warnings emitted during dock/splitter drags.
  if (type == QtWarningMsg && msg.contains(QLatin1String("This plugin supports grabbing the mouse only for popup windows"))) {
    return;
  }

  // Convert the UTF-16 QString into local 8-bit encoding for stderr stream output.
  const QByteArray localMsg = msg.toLocal8Bit();
  std::clog.flush();
  switch (type) {
    case QtDebugMsg:
      fprintf(stderr, "[DEBUG] %s\n", localMsg.constData());
      fflush(stderr);
      break;
    case QtInfoMsg:
      fprintf(stderr, "[INFO] %s\n", localMsg.constData());
      fflush(stderr);
      break;
    case QtWarningMsg:
      fprintf(stderr, "[WARNING] %s\n", localMsg.constData());
      fflush(stderr);
      break;
    case QtCriticalMsg:
      fprintf(stderr, "[CRITICAL] %s\n", localMsg.constData());
      fflush(stderr);
      break;
    case QtFatalMsg:
      fprintf(stderr, "[FATAL] %s\n", localMsg.constData());
      fflush(stderr);
      abort();
  }
}

/**
 * @brief Main entry point for the GridLock MPI Debugger workstation.
 * @param argc Number of command-line arguments passed by the operating system.
 * @param argv Array of null-terminated command-line argument strings.
 * @return Process exit code (0 on clean shutdown or successful snapshot capture).
 */
int main(int argc, char* argv[]) {
  // Fast-path CLI version query before initializing any GUI/display platform plugin.
  // This ensures `./gridlock --version` succeeds in headless containers without X11/Wayland.
  for (int i = 1; i < argc; ++i) {
    const QString arg = QString::fromUtf8(argv[i]);
    if (arg == QLatin1String("--")) break;
    if (arg == QLatin1String("--version") || arg == QLatin1String("-v")) {
      // Print semantic version banner directly to stdout and exit with code 0.
      fprintf(stdout, "gridlock %s\n", gridlock::core::Version::string().toUtf8().constData());
      fflush(stdout);
      return 0;
    }
  }

  // Keep native Wayland/X11 window decorations active by default across GNOME, KDE, and tiling WMs.
  qputenv("vblank_mode", "3");

  // Route to the offscreen QPA platform when --headless/--snapshot is passed or when no display server exists.
  QSurfaceFormat format;
  format.setVersion(4, 1);
  format.setProfile(QSurfaceFormat::CoreProfile);
  format.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
  format.setSwapInterval(0);
  QSurfaceFormat::setDefaultFormat(format);

  if (gridlock::core::utils::CliParser::shouldUseOffscreenPlatform(argc, argv)) {
    if (qEnvironmentVariableIsEmpty("GRIDLOCK_LIVE_WAYLAND") &&
        qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
      qputenv("QT_QPA_PLATFORM", "offscreen");
    }
  } else if (qgetenv("QT_QPA_PLATFORM") == QByteArrayLiteral("offscreen") &&
             (!qEnvironmentVariableIsEmpty("DISPLAY") ||
              !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))) {
    // Restore interactive X11/Wayland platform plugin when a desktop display server is active.
    qunsetenv("QT_QPA_PLATFORM");
  } else if (qEnvironmentVariableIsEmpty("DISPLAY") &&
             qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") &&
             qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
    // Fallback to offscreen rendering when running inside a headless CI container.
    qputenv("QT_QPA_PLATFORM", "offscreen");
  }

  // Bind the Wayland/XDG desktop app ID before QApplication initializes platform portals.
  QGuiApplication::setDesktopFileName(QStringLiteral("gridlock"));

  QApplication app(argc, argv);

  // Register relative ../plugins directory so AppDir/usr/bin/gridlock locates bundled Qt plugins.
  const QString relPlugins = QCoreApplication::applicationDirPath() + QStringLiteral("/../plugins");
  if (QDir(relPlugins).exists()) {
    QCoreApplication::addLibraryPath(relPlugins);
  }

  // Register the bundled Nerd Font symbol glyphs for file tree and status badges.
  QFontDatabase::addApplicationFont(":/fonts/SymbolsNerdFont-Regular.ttf");

  // Configure organization and application metadata so QSettings paths remain deterministic.
  QApplication::setOrganizationName("gridlock");
  QApplication::setApplicationName("gridlock");
  QApplication::setApplicationVersion(gridlock::core::Version::string());

  // Isolate --test-mode runs from the user's real ~/.config/gridlock/ only when no explicit config sandbox is set.
  if (qEnvironmentVariableIsEmpty("XDG_CONFIG_HOME") &&
      qEnvironmentVariableIsEmpty("GRIDLOCK_CONFIG_DIR") &&
      qEnvironmentVariableIsEmpty("GRIDLOCK_TEST_CONFIG_DIR")) {
    bool hasCliCfgDir = false;
    bool hasTestMode = false;
    for (int i = 1; i < argc; ++i) {
      const QString a = QString::fromLocal8Bit(argv[i]);
      if (a == QLatin1String("--config-dir") || a.startsWith(QLatin1String("--config-dir="))) hasCliCfgDir = true;
      if (a == QLatin1String("--test-mode")) hasTestMode = true;
    }
    if (hasTestMode && !hasCliCfgDir) QStandardPaths::setTestModeEnabled(true);
  }

  // Load multi-resolution application icons.
  QIcon appIcon;
  for (int sz : {16, 32, 48, 64, 128, 256, 512}) {
    const QString resPath = QStringLiteral(":/icons/hicolor/%1x%1/apps/gridlock.png").arg(sz);
    if (QFile::exists(resPath)) appIcon.addFile(resPath, QSize(sz, sz));
  }
  if (appIcon.isNull()) appIcon.addFile(QStringLiteral(":/icon.png"));
  QApplication::setWindowIcon(appIcon);

  // Parse structured CLI flags (--config-dir, --headless, --snapshot, --verify-plugin, --tutorial-mode, --test-mode, --verbose) early.
  gridlock::core::utils::CliParser parser;
  parser.process(app);

  if (!parser.configDir().isEmpty()) {
    gridlock::core::ConfigManager::setConfigDirectoryOverride(parser.configDir());
    QDir().mkpath(gridlock::core::ConfigManager::configDirectory());
  }

  if (!parser.verifyPluginPath().trimmed().isEmpty()) {
    gridlock::core::plugins::PluginVerifyReport report;
    const bool ok = gridlock::core::plugins::PluginVerifier::verifyBinary(parser.verifyPluginPath().trimmed(), &report);
    fprintf(ok ? stdout : stderr, "%s\n", report.formatSummary().toUtf8().constData());
    fflush(ok ? stdout : stderr);
    return ok ? 0 : 1;
  }

  // Fail fast with non-zero exit code when an explicit positional target does not exist or is an invalid/non-exec binary.
  const QString rawCliTarget = parser.targetPath().trimmed();
  if (!rawCliTarget.isEmpty() && !parser.isBatchMode() && !parser.isBatchScriptMode()) {
    const QFileInfo tInfo(rawCliTarget);
    if (!tInfo.exists()) {
      fprintf(stderr, "gridlock: target does not exist: %s\n", rawCliTarget.toUtf8().constData());
      return 1;
    }
    if (tInfo.isFile() && !tInfo.isReadable()) {
      fprintf(stderr, "gridlock: target file is not readable: %s\n", rawCliTarget.toUtf8().constData());
      return 1;
    }
    if (tInfo.isFile() && hasElfMagicHeader(tInfo.absoluteFilePath()) && !tInfo.isExecutable()) {
      fprintf(stderr, "gridlock: ELF binary lacks execute permissions: %s\n", rawCliTarget.toUtf8().constData());
      return 1;
    }
  }

  g_isVerbose = parser.isVerbose();
  QLoggingCategory::defaultCategory()->setEnabled(QtWarningMsg, true);
  QLoggingCategory::defaultCategory()->setEnabled(QtCriticalMsg, true);
  qInstallMessageHandler(gridlockMessageHandler);

  if (!parser.logLevel().isEmpty()) {
    if (const auto parsed = gridlock::core::log::parseLogLevel(parser.logLevel())) {
      gridlock::core::log::setRuntimeLogLevelOverride(*parsed);
    }
  } else {
    const QString envLevel = qEnvironmentVariable("GRIDLOCK_LOG_LEVEL").trimmed();
    if (!envLevel.isEmpty()) {
      if (const auto parsed = gridlock::core::log::parseLogLevel(envLevel)) {
        gridlock::core::log::setRuntimeLogLevelOverride(*parsed);
      } else {
        fprintf(stderr, "gridlock: ignoring invalid GRIDLOCK_LOG_LEVEL='%s' (expected off, warn, info, trace)\n",
                envLevel.toUtf8().constData());
      }
    } else {
      (void)gridlock::core::log::setLogLevel(gridlock::core::ConfigManager::instance().terminalLogLevel());
    }
  }

  // Install async-signal-safe SIGTERM/SIGINT self-pipe before headless (--batch / --mcp-stdio) and GUI modes
  // so external shutdown always tears down child GDB/MPI sessions cleanly.
  std::function<void()> onTerminationSignal = [&app]() { app.quit(); };
  QSocketNotifier* sigNotifier = nullptr;
  int signalPipeReadFd = -1;
  int pipeFds[2] = {-1, -1};
  if (::pipe2(pipeFds, O_NONBLOCK | O_CLOEXEC) == 0) {
    signalPipeReadFd = pipeFds[0];
    g_signalPipeWriteFd = static_cast<sig_atomic_t>(pipeFds[1]);
    struct sigaction sa {};
    sa.sa_handler = handlePosixTerminationSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    ::sigaction(SIGTERM, &sa, nullptr);
    ::sigaction(SIGINT, &sa, nullptr);
    sigNotifier = new QSocketNotifier(signalPipeReadFd, QSocketNotifier::Read, &app);
    QObject::connect(sigNotifier, &QSocketNotifier::activated, &app,
                     [&onTerminationSignal, sigNotifier, &signalPipeReadFd]() {
                       sigNotifier->setEnabled(false);
                       char buf[16];
                       if (signalPipeReadFd >= 0) {
                         while (::read(signalPipeReadFd, buf, sizeof(buf)) > 0) {}
                       }
                       if (onTerminationSignal) onTerminationSignal();
                     });
  }

  const auto cleanupSignalPipe = [&signalPipeReadFd, &sigNotifier]() {
    struct sigaction saDfl {};
    saDfl.sa_handler = SIG_DFL;
    sigemptyset(&saDfl.sa_mask);
    ::sigaction(SIGTERM, &saDfl, nullptr);
    ::sigaction(SIGINT, &saDfl, nullptr);
    if (sigNotifier != nullptr) sigNotifier->setEnabled(false);
    const int writeFd = static_cast<int>(g_signalPipeWriteFd);
    g_signalPipeWriteFd = -1;
    const int readFd = signalPipeReadFd;
    signalPipeReadFd = -1;
    if (readFd >= 0) ::close(readFd);
    if (writeFd >= 0) ::close(writeFd);
  };
  auto signalPipeGuard = qScopeGuard([&cleanupSignalPipe]() { cleanupSignalPipe(); });

  if (parser.isBatchScriptMode()) {
    gridlock::cli::BatchLuaOptions opts;
    opts.scriptPath = parser.batchScriptPath();
    opts.scriptArgs = parser.programArgs();
    opts.defaultTimeoutMs = std::clamp(parser.batchTimeoutSeconds(), 1, 86400) * 1000;
    gridlock::cli::BatchLuaRunner runner;
    onTerminationSignal = [&runner]() { runner.requestCancel(); };
    const gridlock::cli::BatchLuaResult res = runner.run(opts);
    onTerminationSignal = nullptr;
    return res.exitCode;
  }

  if (parser.isBatchMode()) {
    const auto batchCfg = gridlock::cli::BatchRunner::configFromCliOptions(parser.options());
    gridlock::cli::BatchRunner runner;
    onTerminationSignal = [&runner]() { runner.requestCancel(); };
    const gridlock::cli::BatchReport report = runner.run(batchCfg);
    onTerminationSignal = nullptr;
    QString exportErr;
    if (!gridlock::cli::BatchReportExporter::writeToFileOrStdout(
            report, batchCfg.format, batchCfg.outputPath, &exportErr)) {
      fprintf(stderr, "gridlock: failed to write batch report: %s\n",
              exportErr.toUtf8().constData());
      return report.exitCode != 0 ? report.exitCode : 1;
    }
    return report.exitCode;
  }

  if (parser.isMcpStdio()) {
    gridlock::core::mcp::McpServerHost host;
    host.setAccessMode(parser.isMcpAllowWrite() ? gridlock::core::mcp::McpAccessMode::ReadWrite
                                                : gridlock::core::mcp::McpAccessMode::ReadOnly);
    std::unique_ptr<gridlock::GdbRankCoordinator> coord;
    std::unique_ptr<gridlock::core::DeadlockAnalyzer> deadlockAnalyzer;
    std::unique_ptr<gridlock::core::MpiCollectiveAnalyzer> collectiveAnalyzer;
    std::unique_ptr<gridlock::core::MpiQueueAnalyzer> queueAnalyzer;
    gridlock::core::plugins::PluginManager pluginManager(nullptr);
    host.setPluginManager(&pluginManager);
    QTimer pmpiPollTimer;

    if (!rawCliTarget.isEmpty()) {
      const int ranks = std::clamp(parser.ranks() > 0 ? parser.ranks() : 1,
                                   1, gridlock::core::mpi::kMaxMpiRanks);
      if (!gridlock::core::MpiQueueAnalyzer::resolvePmpiLibraryPath().isEmpty()) {
        qputenv("GRIDLOCK_ENABLE_PMPI_SIDECAR", "1");
      }
      coord = std::make_unique<gridlock::GdbRankCoordinator>();
      coord->setTargetExecutionContext(parser.programArgsString(), QDir::currentPath());
      pluginManager.setCoordinator(coord.get());
      deadlockAnalyzer = std::make_unique<gridlock::core::DeadlockAnalyzer>(coord.get());
      collectiveAnalyzer = std::make_unique<gridlock::core::MpiCollectiveAnalyzer>(coord.get());
      queueAnalyzer = std::make_unique<gridlock::core::MpiQueueAnalyzer>(coord.get());
      host.setCoordinator(coord.get());
      host.setAnalyzers(deadlockAnalyzer.get(), collectiveAnalyzer.get(), queueAnalyzer.get());
      pmpiPollTimer.setInterval(200);
      QObject::connect(&pmpiPollTimer, &QTimer::timeout, &host, [&coord, &queueAnalyzer, ranks]() {
        if (!coord || !queueAnalyzer) return;
        const QString prefix = coord->activePmpiShmPrefix();
        if (!prefix.isEmpty()) {
          (void)queueAnalyzer->ingestSharedMemorySession(prefix, ranks);
        }
      });
      pmpiPollTimer.start();
      coord->launchParallelSession(QFileInfo(rawCliTarget).absoluteFilePath(), ranks);
    }
    (void)pluginManager.discoverAndLoad();

    onTerminationSignal = [&host]() { host.requestStdioStop(); };
    const int rc = host.runStdioLoop();
    onTerminationSignal = nullptr;
    pmpiPollTimer.stop();
    host.setCoordinator(nullptr);
    host.setAnalyzers(nullptr, nullptr, nullptr);
    if (coord) coord->terminateSession();
    return rc;
  }

  // Load global <config_dir>/init.lua before ThemeManager initializes so theme/settings take effect immediately.
  if (parser.isNoInitLua()) {
    (void)gridlock::core::config::InitLuaLoader::instance().markSkipped();
  } else {
    gridlock::core::config::InitLuaHostHooks startupHooks;
    startupHooks.importTheme = [](const QString& filePath, QString* errOut) {
      const auto res = gridlock::core::managers::ThemeImporter::importFromFile(filePath);
      if (!res.ok && errOut) *errOut = res.error;
      return res.ok;
    };
    (void)gridlock::core::config::InitLuaLoader::instance().load(startupHooks);
  }

  // Initialize the global workstation stylesheet and dark slate palette via ThemeManager.
  gridlock::core::managers::ThemeManager::instance().initialize();

  // Construct and display the startup splash screen only during interactive desktop launches.
  QSplashScreen* splash = nullptr;
  if (!gridlock::core::utils::CliParser::shouldUseOffscreenPlatform(argc, argv) &&
      QGuiApplication::platformName() != QStringLiteral("offscreen")) {
    QPixmap splashPixmap(":/icon.png");
    splashPixmap = splashPixmap.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    splash = new QSplashScreen(splashPixmap);
    splash->show();
    splash->showMessage("Loading environment...", Qt::AlignBottom | Qt::AlignCenter, Qt::white);
    app.processEvents();
  }

  // Instantiate the primary workstation window (which synchronizes its live debugger coordinator internally).
  gridlock::ui::MainWindow window;
  window.applyInitLuaStartupReport();
  const QString cliExportMiTracePath = parser.exportMiTracePath().trimmed();
  bool cleanedUpOnExit = false;
  auto cleanupAppResources = [&window, cliExportMiTracePath, cleanupSignalPipe, &cleanedUpOnExit]() {
    if (cleanedUpOnExit) return;
    cleanedUpOnExit = true;
    if (!cliExportMiTracePath.isEmpty()) {
      (void)window.exportSanitizedMiTrace(cliExportMiTracePath);
    }
    gridlock::core::LspClientRegistry::instance().shutdownAll();
    gridlock::core::ClangdLspClient::instance().shutdown();
    QThreadPool::globalInstance()->waitForDone(500);
    cleanupSignalPipe();
  };
  auto exitCleanupGuard = qScopeGuard([&cleanupAppResources]() { cleanupAppResources(); });
  auto dismissSplashImmediate = [&splash]() {
    if (!splash) return;
    splash->close();
    splash->deleteLater();
    splash = nullptr;
  };
  onTerminationSignal = [&window, &app]() {
    for (QWidget* w : QApplication::topLevelWidgets()) {
      if (auto* dlg = qobject_cast<QDialog*>(w); dlg && dlg->isVisible()) {
        dlg->reject();
      }
    }
    window.close();
    app.quit();
  };

  // Ensure initial geometry has suitable workstation dimensions before showing.
  if (window.width() < 1440 || window.height() < 900) {
    window.resize(1440, 900);
  }

  // Apply standard CLI target / workspace / `-- <program_args...>` and automation flags before optional snapshot capture.
  const bool screenshotModeActive = !parser.snapshotFilePath().isEmpty();
  window.configurePerfHud(parser.isPerfHudEnabled(), parser.perfLogPath(), screenshotModeActive,
                          parser.isCapturePerfHudEnabled());
  if (!parser.isTestMode() && (!parser.targetPath().isEmpty() || !parser.programArgs().isEmpty())) {
    window.applyCliLaunchOptions(parser.targetPath(), parser.programArgs());
  }
  if (parser.ranks() > 0 || parser.attachPid() > 0 || !parser.remoteEndpoint().isEmpty() ||
      !parser.coreFilePath().isEmpty() || !parser.sessionName().isEmpty()) {
    QString cliAutoErr;
    if (!window.applyCliAutomationOptions(parser.ranks(), parser.attachPid(), parser.remoteEndpoint(),
                                          parser.coreFilePath(), parser.sessionName(), &cliAutoErr)) {
      std::fprintf(stderr, "Error: %s\n", cliAutoErr.toUtf8().constData());
      if (parser.isHeadless() && parser.snapshotFilePath().isEmpty()) {
        dismissSplashImmediate();
        window.close();
        return 1;
      }
    }
  }

  // If --ui-showcase was passed with --snapshot <file>, capture UiShowcaseDialog directly and exit.
  const QString snapshotPath = parser.snapshotFilePath();
  if (parser.isUiShowcase() && !snapshotPath.isEmpty()) {
    dismissSplashImmediate();
    gridlock::ui::UiShowcaseDialog showcase;
    showcase.resize(1200, 820);
    showcase.show();
    app.processEvents();
    QDir().mkpath(QFileInfo(snapshotPath).absolutePath());
    const bool ok = showcase.grab().save(snapshotPath);
    showcase.close();
    window.close();
    return ok ? 0 : 1;
  }

  // If --snapshot <file> was specified, render and save the workspace PNG immediately and exit cleanly.
  if (!snapshotPath.isEmpty()) {
    dismissSplashImmediate();
    window.show();
    app.processEvents();
    const bool ok = window.captureWorkspaceSnapshot(snapshotPath);
    window.close();
    return ok ? 0 : 1;
  }

  // Launch either the interactive tutorial modal or map the main workstation window visibly.
  if (parser.isTutorialMode()) {
    // Close splash without calling splash->finish(&window) on an unshown window, which would
    // force an unmapped native handle and stall/crash under Wayland/X11.
    dismissSplashImmediate();
    if (!window.execTutorialDialog()) {
      window.close();
      return 0;
    }
  }

  // Ensure normal interactive launches always map visibly on the desktop compositor.
  window.show();
  if (!parser.isHeadless() && QGuiApplication::platformName() != QStringLiteral("offscreen")) {
    window.raise();
    window.activateWindow();
  }

  if (splash) {
    splash->finish(&window);
    splash->deleteLater();
    splash = nullptr;
  }

  if (parser.isUiShowcase()) {
    window.openUiControlShowcase();
    if (parser.isHeadless() || QGuiApplication::platformName() == QStringLiteral("offscreen")) {
      app.processEvents();
      window.close();
      return 0;
    }
  }
  if (parser.isTestMode()) {
    if (!parser.programArgs().isEmpty()) {
      window.applyCliLaunchOptions(QString(), parser.programArgs());
    }
    const QString testFile = parser.targetPath();
    if (!testFile.isEmpty()) {
      const QFileInfo fi(testFile);
      QString launchBin;
      if (fi.isFile() && fi.isExecutable() && hasElfMagicHeader(fi.absoluteFilePath())) {
        launchBin = fi.absoluteFilePath();
      } else {
        const QString ext = fi.suffix().toLower();
        if (ext != QLatin1String("c") && ext != QLatin1String("cc") &&
            ext != QLatin1String("cpp") && ext != QLatin1String("cxx")) {
          fprintf(stderr, "gridlock: --test-mode target must be an executable ELF binary or C/C++ source: %s\n",
                  testFile.toUtf8().constData());
          window.close();
          return 1;
        }
        bool usesMpi = true;
        QFile srcReader(fi.absoluteFilePath());
        if (srcReader.open(QIODevice::ReadOnly | QIODevice::Text)) {
          const QByteArray srcBytes = srcReader.read(64 * 1024);
          usesMpi = srcBytes.contains("mpi.h");
        }
        const QString compiler = usesMpi ? (ext == QLatin1String("c") ? QStringLiteral("mpicc") : QStringLiteral("mpic++"))
                                         : (ext == QLatin1String("c") ? QStringLiteral("gcc") : QStringLiteral("g++"));
        launchBin = QDir::tempPath() + QLatin1Char('/') + fi.baseName() + QStringLiteral("_test_demo");
        QProcess proc;
        proc.start(compiler, {fi.absoluteFilePath(), QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-o"), launchBin});
        if (!proc.waitForFinished(15000)) {
          proc.kill();
          proc.waitForFinished(500);
          fprintf(stderr, "gridlock: timed out compiling %s\n", testFile.toUtf8().constData());
          window.close();
          return 1;
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
          fprintf(stderr, "gridlock: failed to compile %s\n", testFile.toUtf8().constData());
          window.close();
          return 1;
        }
      }

      window.applyCliLaunchOptions(launchBin, parser.programArgs());
      const int configuredRanks = (parser.ranks() > 0)
                                      ? parser.ranks()
                                      : (std::max)(1, gridlock::core::ConfigManager::instance().defaultRanks());
      if (parser.isHeadless() || QGuiApplication::platformName() == QStringLiteral("offscreen")) {
        auto* coord = window.coordinator();
        using CoordBase = std::remove_pointer_t<decltype(coord)>;
        auto resumedEntryStop = std::make_shared<bool>(false);
        auto finishedSession = std::make_shared<bool>(false);
        auto exitedRanks = std::make_shared<QSet<int>>();
        const auto triggerCleanExit = [&window, &app, finishedSession]() {
          if (*finishedSession) return;
          *finishedSession = true;
          QTimer::singleShot(150, &window, [&window, &app]() {
            window.close();
            app.quit();
          });
        };
        if (coord) {
          QObject::connect(coord, &CoordBase::programOutputReceived, &window,
                           [](int /*rank*/, const QString& text, bool /*isErr*/) {
                             fprintf(stdout, "%s", text.toUtf8().constData());
                             fflush(stdout);
                           });
          QObject::connect(coord, &CoordBase::targetOutputReceived, &window,
                           [](const QString& cat, const QString& text) {
                             if (cat == QLatin1String("stdout") || cat == QLatin1String("stderr")) {
                               fprintf(stdout, "%s", text.toUtf8().constData());
                               fflush(stdout);
                             }
                           });
          QObject::connect(coord, &CoordBase::temporaryBreakpointHit, &window,
                           [&window, resumedEntryStop](int /*rank*/, const QString& /*f*/, int /*ln*/) {
                             if (*resumedEntryStop) return;
                             *resumedEntryStop = true;
                             QTimer::singleShot(200, &window, [&window]() { window.continueExecutionWorkflow(); });
                           });
          QObject::connect(coord, &CoordBase::consoleOutputReceived, &window,
                           [exitedRanks, configuredRanks, triggerCleanExit, &window, resumedEntryStop](int rankId, const QString& line) {
                             if (line.contains(QLatin1String("*stopped")) &&
                                 (line.contains(QLatin1String("reason=\"exited")) || line.contains(QLatin1String("reason=\"signal-received\"")))) {
                               if (line.contains(QLatin1String("signal-name=\"SIGSEGV\"")) ||
                                   line.contains(QLatin1String("signal-name=\"SIGABRT\"")) ||
                                   line.contains(QLatin1String("signal-name=\"SIGFPE\"")) ||
                                   line.contains(QLatin1String("signal-name=\"SIGILL\"")) ||
                                   line.contains(QLatin1String("signal-name=\"SIGBUS\""))) {
                                 triggerCleanExit();
                                 return;
                               }
                               exitedRanks->insert(rankId);
                               if (exitedRanks->size() >= configuredRanks) triggerCleanExit();
                             } else if (!*resumedEntryStop && line.contains(QLatin1String("*stopped,reason=\"breakpoint-hit\""))) {
                               *resumedEntryStop = true;
                               QTimer::singleShot(200, &window, [&window]() { window.continueExecutionWorkflow(); });
                             }
                           });
        }
        const int dwellMs = qEnvironmentVariableIntValue("GRIDLOCK_TEST_DWELL_MS") > 0
                                ? qEnvironmentVariableIntValue("GRIDLOCK_TEST_DWELL_MS")
                                : 3500;
        QTimer::singleShot(dwellMs, &window, triggerCleanExit);
      }
      window.startDebuggingSession(launchBin, configuredRanks);
    } else {
      new gridlock::backend::GridLockAutomationRunner(&window, &window);
    }
  }

  // Guarantee clean background worker, pipe, and LSP teardown while QApplication is still alive.
  QObject::connect(&app, &QCoreApplication::aboutToQuit, [&cleanupAppResources]() { cleanupAppResources(); });

  const int rc = app.exec();
  return rc;
}
