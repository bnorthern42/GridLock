/**
 * @file test_ui_main.cpp
 * @brief Entry point, shared MainWindow fixture lifecycle, and screenshot-gating helpers for `gridlock_ui_tests`.
 */

#include "test_ui.hpp"

#include <memory>

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/ShortcutManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/core/plugins/loader/PluginManager.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/docks/CallStackDockWidget.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"
#include "../../src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiNetworkLogWidget.hpp"

namespace gridlock::tests {

namespace {
std::unique_ptr<gridlock::ui::MainWindow> g_sharedMainWindow;
QtMessageHandler g_prevQtMsgHandler = nullptr;

void offscreenUiTestMessageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
  if (type == QtWarningMsg &&
      qEnvironmentVariable("QT_QPA_PLATFORM") == QLatin1String("offscreen") &&
      (msg == QLatin1String("This plugin does not support raise()") ||
       msg == QLatin1String("This plugin does not support propagateSizeHints()") ||
       msg == QLatin1String("This plugin does not support grabbing the keyboard"))) {
    return;
  }
  if (g_prevQtMsgHandler) {
    g_prevQtMsgHandler(type, ctx, msg);
  }
}
}  // namespace

bool shouldUpdateTrackedScreenshots() {
  const auto isTruthyEnv = [](const char* name) {
    if (!qEnvironmentVariableIsSet(name)) return false;
    const QByteArray val = qgetenv(name).trimmed();
    return !val.isEmpty() && val != "0" && val.compare("false", Qt::CaseInsensitive) != 0;
  };
  return isTruthyEnv("GRIDLOCK_UPDATE_SCREENSHOTS") ||
         isTruthyEnv("GRIDLOCK_CAPTURE_SCREENSHOTS");
}

bool saveScreenshotOrVerifyInTemp(const QImage& image,
                                  const QString& trackedScreenshotsDir,
                                  const QString& fileName,
                                  const QString& tempDirPath,
                                  qint64 minBytes) {
  if (image.isNull() || fileName.trimmed().isEmpty()) return false;

  const bool updateTracked =
      qEnvironmentVariableIsSet("GRIDLOCK_UPDATE_SCREENSHOTS") &&
      qgetenv("GRIDLOCK_UPDATE_SCREENSHOTS").trimmed() != "0" &&
      qgetenv("GRIDLOCK_UPDATE_SCREENSHOTS").trimmed().compare("false", Qt::CaseInsensitive) != 0;

  if (updateTracked) {
    if (!QDir().mkpath(trackedScreenshotsDir)) return false;
    const QString outPath = QDir(trackedScreenshotsDir).filePath(fileName);
    if (!image.save(outPath, "PNG", 90)) return false;
    return QFileInfo(outPath).size() > minBytes;
  }

  if (tempDirPath.trimmed().isEmpty() || !QDir().mkpath(tempDirPath)) return false;
  const QString tmpPath = QDir(tempDirPath).filePath(fileName);
  // Quality 100 selects fast minimal zlib compression for temporary verification writes.
  if (!image.save(tmpPath, "PNG", 100)) return false;
  return QFileInfo(tmpPath).size() > minBytes;
}

gridlock::ui::MainWindow& acquireSharedMainWindow(int width, int height) {
  if (!g_sharedMainWindow || g_sharedMainWindow->isShuttingDown()) {
    g_sharedMainWindow.reset();
    g_sharedMainWindow = std::make_unique<gridlock::ui::MainWindow>();
    g_sharedMainWindow->resize(width, height);
    return *g_sharedMainWindow;
  }

  g_sharedMainWindow->resetForTestReuse(width, height);
  return *g_sharedMainWindow;
}

void releaseSharedMainWindow() {
  if (g_sharedMainWindow) {
    g_sharedMainWindow->stopNonDebugRunProcess();
    g_sharedMainWindow->stopTargetWorkflow();
    g_sharedMainWindow.reset();
    QApplication::processEvents();
  }
}

}  // namespace gridlock::tests

void TestMainWindowUI::initTestCase() {
  gridlock::tests::g_prevQtMsgHandler =
      qInstallMessageHandler(gridlock::tests::offscreenUiTestMessageHandler);
}

void TestMainWindowUI::cleanup() {
  for (QWidget* top : QApplication::topLevelWidgets()) {
    if (top && top != gridlock::tests::g_sharedMainWindow.get() && top->isVisible()) {
      top->hide();
    }
  }
  if (gridlock::tests::g_sharedMainWindow && !gridlock::tests::g_sharedMainWindow->isShuttingDown()) {
    gridlock::tests::g_sharedMainWindow->stopNonDebugRunProcess();
    gridlock::tests::g_sharedMainWindow->stopTargetWorkflow();
    gridlock::tests::g_sharedMainWindow->hide();
  }
  QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  if (settings.contains(QStringLiteral("MainWindow/State_v9")) ||
      settings.contains(QStringLiteral("MainWindow/Geometry_v9"))) {
    settings.remove(QStringLiteral("MainWindow"));
    settings.sync();
  }
  gridlock::core::ThemeManager::instance().ensureIconSearchPath();
}

void TestMainWindowUI::cleanupTestCase() {
  gridlock::tests::releaseSharedMainWindow();
  qInstallMessageHandler(gridlock::tests::g_prevQtMsgHandler);
  gridlock::tests::g_prevQtMsgHandler = nullptr;
}

int main(int argc, char* argv[]) {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir uiTestConfigDir;
  if (uiTestConfigDir.isValid()) {
    if (qEnvironmentVariableIsEmpty("GRIDLOCK_TEST_CONFIG_DIR")) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", uiTestConfigDir.path().toUtf8());
    }
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, uiTestConfigDir.path());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, uiTestConfigDir.path());
  }
  QApplication app(argc, argv);
  app.setAttribute(Qt::AA_Use96Dpi, true);
  gridlock::core::ThemeManager::instance().initialize();
  TestMainWindowUI tc;
  QTEST_SET_MAIN_SOURCE_PATH
  return QTest::qExec(&tc, argc, argv);
}
