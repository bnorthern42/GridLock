/**
 * @file test_theme_icon_search_path.cpp
 * @brief Offscreen Qt6 regression tests verifying `ThemeManager` registers the `"icon"`
 *        resource search path before applying cold or disk-cached QSS stylesheets.
 */

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"

#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QMainWindow>
#include <QPixmap>
#include <QScopeGuard>
#include <QSizeGrip>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStringList>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QTreeView>
#include <QtTest/QtTest>

namespace {

using gridlock::core::managers::ThemeManager;
using gridlock::core::managers::ThemePolarity;

QStringList* g_capturedWarnings = nullptr;

void captureWarningHandler(QtMsgType type, const QMessageLogContext& /*ctx*/, const QString& msg) {
  if (type == QtWarningMsg && g_capturedWarnings != nullptr) {
    g_capturedWarnings->append(msg);
  }
}

void exerciseStyledWidgets() {
  QMainWindow mw;
  mw.resize(960, 600);

  auto* toolbar = mw.addToolBar(QStringLiteral("Main"));
  toolbar->addAction(QStringLiteral("Run"));

  auto* splitter = new QSplitter(Qt::Horizontal, &mw);
  auto* tree = new QTreeView(splitter);
  auto* tabs = new QTabWidget(splitter);
  tabs->setTabsClosable(true);
  tabs->addTab(new QSpinBox(tabs), QStringLiteral("Tab 1"));
  tabs->addTab(new QWidget(tabs), QStringLiteral("Tab 2"));
  mw.setCentralWidget(splitter);

  auto* dock = new QDockWidget(QStringLiteral("Dock"), &mw);
  dock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetFloatable);
  dock->setWidget(new QSizeGrip(dock));
  mw.addDockWidget(Qt::BottomDockWidgetArea, dock);

  Q_UNUSED(tree);
  mw.show();
  QApplication::processEvents();
  const QPixmap rendered = mw.grab();
  QVERIFY(!rendered.isNull());
  mw.close();
}

QStringList findIconPathWarnings(const QStringList& warnings) {
  QStringList hits;
  for (const QString& w : warnings) {
    if (w.contains(QStringLiteral("icon:/")) || w.contains(QStringLiteral("Cannot open file"))) {
      hits.append(w);
    }
  }
  return hits;
}

class ThemeIconSearchPathTests : public QObject {
  Q_OBJECT

 private slots:
  void testColdAndWarmThemeInitializeRegisterIconSearchPathWithoutWarnings() {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir cfgTmp;
    QVERIFY(cfgTmp.isValid());

    const QByteArray prevTestCfgEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    auto restoreGuard = qScopeGuard([prevTestCfgEnv]() {
      if (prevTestCfgEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestCfgEnv);
      ThemeManager::instance().clearInMemoryStyleCache();
    });

    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
    const QString expectedMaterialDir = cfgTmp.path() + QStringLiteral("/acss/qt_material");
    auto& tm = ThemeManager::instance();

    // 1. Cold initialize(): no prior disk cache, no prior "icon" search path.
    QDir::setSearchPaths(QStringLiteral("icon"), {});
    tm.clearInMemoryStyleCache();
    qApp->setStyleSheet(QString());

    QStringList coldWarnings;
    g_capturedWarnings = &coldWarnings;
    const QtMessageHandler prevHandlerCold = qInstallMessageHandler(captureWarningHandler);
    tm.initialize();
    exerciseStyledWidgets();
    qInstallMessageHandler(prevHandlerCold);
    g_capturedWarnings = nullptr;

    QVERIFY(!tm.lastThemeLoadedFromDiskCache());
    QCOMPARE(QDir::searchPaths(QStringLiteral("icon")), QStringList{expectedMaterialDir});
    QVERIFY(QFileInfo::exists(expectedMaterialDir + QStringLiteral("/primary/splitter-horizontal.svg")));
    QVERIFY(QFileInfo::exists(expectedMaterialDir + QStringLiteral("/disabled/tab_close.svg")));
    const QStringList coldIconWarnings = findIconPathWarnings(coldWarnings);
    QVERIFY2(coldIconWarnings.isEmpty(), qPrintable(coldIconWarnings.join(QStringLiteral("\n"))));

    // 2. Warm initialize(): clear in-memory QSS cache, qApp stylesheet, and "icon" search path
    //    to simulate a fresh process startup loading the precompiled .qss from disk cache.
    tm.clearInMemoryStyleCache();
    qApp->setStyleSheet(QString());
    QDir::setSearchPaths(QStringLiteral("icon"), {});

    QStringList warmWarnings;
    g_capturedWarnings = &warmWarnings;
    const QtMessageHandler prevHandlerWarm = qInstallMessageHandler(captureWarningHandler);
    tm.initialize();
    exerciseStyledWidgets();
    qInstallMessageHandler(prevHandlerWarm);
    g_capturedWarnings = nullptr;

    QVERIFY2(tm.lastThemeLoadedFromDiskCache(),
             "Warm ThemeManager::initialize() must hit the on-disk QSS cache");
    QCOMPARE(QDir::searchPaths(QStringLiteral("icon")), QStringList{expectedMaterialDir});
    const QStringList warmIconWarnings = findIconPathWarnings(warmWarnings);
    QVERIFY2(warmIconWarnings.isEmpty(), qPrintable(warmIconWarnings.join(QStringLiteral("\n"))));

    // 3. Warm setTheme() across light and dark polarities after clearing "icon" search paths.
    QStringList switchWarnings;
    g_capturedWarnings = &switchWarnings;
    const QtMessageHandler prevHandlerSwitch = qInstallMessageHandler(captureWarningHandler);
    tm.setTheme(QStringLiteral("daylight_light"), ThemePolarity::Light, ThemeManager::ThemePersistence::Transient);
    tm.clearInMemoryStyleCache();
    qApp->setStyleSheet(QString());
    QDir::setSearchPaths(QStringLiteral("icon"), {});
    tm.setTheme(QStringLiteral("daylight_light"), ThemePolarity::Light, ThemeManager::ThemePersistence::Transient);
    exerciseStyledWidgets();
    QVERIFY(tm.lastThemeLoadedFromDiskCache());
    QCOMPARE(QDir::searchPaths(QStringLiteral("icon")), QStringList{expectedMaterialDir});
    qInstallMessageHandler(prevHandlerSwitch);
    g_capturedWarnings = nullptr;

    const QStringList switchIconWarnings = findIconPathWarnings(switchWarnings);
    QVERIFY2(switchIconWarnings.isEmpty(), qPrintable(switchIconWarnings.join(QStringLiteral("\n"))));

    // 4. Missing SVG fallback: deleting referenced primary/disabled SVGs forces regeneration.
    const QString primarySplitter = expectedMaterialDir + QStringLiteral("/primary/splitter-horizontal.svg");
    const QString disabledTabClose = expectedMaterialDir + QStringLiteral("/disabled/tab_close.svg");
    QVERIFY(QFile::remove(primarySplitter));
    QVERIFY(QFile::remove(disabledTabClose));

    tm.clearInMemoryStyleCache();
    qApp->setStyleSheet(QString());
    QDir::setSearchPaths(QStringLiteral("icon"), {});

    QStringList regenWarnings;
    g_capturedWarnings = &regenWarnings;
    const QtMessageHandler prevHandlerRegen = qInstallMessageHandler(captureWarningHandler);
    tm.setTheme(QStringLiteral("gridlock_slate"), ThemePolarity::Dark, ThemeManager::ThemePersistence::Transient);
    exerciseStyledWidgets();
    qInstallMessageHandler(prevHandlerRegen);
    g_capturedWarnings = nullptr;

    QVERIFY2(!tm.lastThemeLoadedFromDiskCache(),
             "Missing referenced SVG must bypass disk QSS cache and regenerate icons");
    QVERIFY(QFileInfo::exists(primarySplitter));
    QVERIFY(QFileInfo::exists(disabledTabClose));
    QCOMPARE(QDir::searchPaths(QStringLiteral("icon")), QStringList{expectedMaterialDir});
    const QStringList regenIconWarnings = findIconPathWarnings(regenWarnings);
    QVERIFY2(regenIconWarnings.isEmpty(), qPrintable(regenIconWarnings.join(QStringLiteral("\n"))));
  }
};

}  // namespace

QTEST_MAIN(ThemeIconSearchPathTests)
#include "test_theme_icon_search_path.moc"
