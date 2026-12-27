#include <QApplication>
#include <QByteArray>
#include <QComboBox>
#include <QDockWidget>
#include <QFile>
#include <QInputDialog>
#include <QMainWindow>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <toml++/toml.hpp>

#include "core/managers/ConfigManager.hpp"
#include "core/utils/BufferRecoveryJournal.hpp"
#include "ui/dialogs/preferences/DocksPanelsSettingsPage.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"

using gridlock::core::ConfigManager;
using gridlock::core::utils::BufferRecoveryJournal;
using gridlock::ui::DocksPanelsSettingsPage;
using gridlock::ui::PreferencesDialog;

namespace {

struct ScopedIsolatedConfig {
  QTemporaryDir cfgDir;
  QTemporaryDir wsDir;

  ScopedIsolatedConfig() {
    QStandardPaths::setTestModeEnabled(true);
    if (cfgDir.isValid()) {
      ConfigManager::setConfigDirectoryOverride(cfgDir.path());
      ConfigManager::instance().loadConfig();
    }
  }

  ~ScopedIsolatedConfig() {
    ConfigManager::setConfigDirectoryOverride(QString());
  }
};

struct DockedTestWindow {
  QMainWindow mainWindow;
  QDockWidget* leftDock = nullptr;
  QDockWidget* rightDock = nullptr;

  DockedTestWindow() {
    mainWindow.setObjectName(QStringLiteral("TestLayoutMainWindow"));
    mainWindow.resize(1200, 800);
    mainWindow.setCentralWidget(new QWidget(&mainWindow));

    leftDock = new QDockWidget(QStringLiteral("LeftDock"), &mainWindow);
    leftDock->setObjectName(QStringLiteral("TestLeftDock"));
    leftDock->setWidget(new QWidget(leftDock));
    mainWindow.addDockWidget(Qt::LeftDockWidgetArea, leftDock);

    rightDock = new QDockWidget(QStringLiteral("RightDock"), &mainWindow);
    rightDock->setObjectName(QStringLiteral("TestRightDock"));
    rightDock->setWidget(new QWidget(rightDock));
    mainWindow.addDockWidget(Qt::RightDockWidgetArea, rightDock);
  }

  QString currentStateBase64() const {
    return QString::fromLatin1(mainWindow.saveState().toBase64());
  }
};

void clickButtonAndSubmitTextDialog(QPushButton* button, const QString& text) {
  QVERIFY(button != nullptr);
  QTimer::singleShot(0, button, [text]() {
    if (auto* input = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
      input->setTextValue(text);
      input->accept();
    }
  });
  button->click();
  QApplication::processEvents();
}

toml::table parseStateTomlFromDisk() {
  QFile f(ConfigManager::stateFilePath());
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return {};
  }
  const QByteArray raw = f.readAll();
  return toml::parse(std::string_view(raw.constData(), static_cast<size_t>(raw.size())));
}

bool selectComboByData(QComboBox* combo, const QString& id) {
  if (!combo) return false;
  const int idx = combo->findData(id);
  if (idx < 0) return false;
  combo->setCurrentIndex(idx);
  QApplication::processEvents();
  return true;
}

class TestLayoutProfileStatePersistence : public QObject {
  Q_OBJECT

 private slots:
  void testAddSaveAndReloadWritesLayoutProfileStatesToStateToml();
  void testEmptyUpdatePreservesStateAndExplicitSaveOverwritesState();
  void testSwitchProfileRestoresWindowState();
  void testCancelDiscardsPendingAndDeleteRemovesOnlyTargetState();
  void testNullParentNoCallbackSafety();
  void testInjectedCallbacksAndExplicitClear();
};

void TestLayoutProfileStatePersistence::testAddSaveAndReloadWritesLayoutProfileStatesToStateToml() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());

  auto& cfg = ConfigManager::instance();
  cfg.recordRecentSession(env.wsDir.path());
  cfg.setUserGutterWidthPx(126);

  DockedTestWindow host;
  const QByteArray expectedRaw = host.mainWindow.saveState();
  const QString expectedB64 = QString::fromLatin1(expectedRaw.toBase64());
  QVERIFY(BufferRecoveryJournal::isPlausibleQtStateBlob(expectedRaw));

  {
    PreferencesDialog dlg(&host.mainWindow, /*lazyPages=*/false, /*initialPage=*/11);
    auto* page = dlg.docksPanelsPage();
    QVERIFY(page != nullptr);

    auto* newBtn = page->findChild<QPushButton*>(QStringLiteral("newLayoutProfileBtn"));
    auto* saveBtn = page->findChild<QPushButton*>(QStringLiteral("saveLayoutProfileBtn"));
    QVERIFY(newBtn != nullptr && saveBtn != nullptr);

    clickButtonAndSubmitTextDialog(newBtn, QStringLiteral("E2E Custom Layout"));
    saveBtn->click();
    QApplication::processEvents();

    dlg.apply();
    QApplication::processEvents();
  }

  // Verify raw state.toml directly from disk preserves unrelated keys AND writes layout_profile_states.
  {
    QFile rawFile(ConfigManager::stateFilePath());
    QVERIFY(rawFile.open(QIODevice::ReadOnly | QIODevice::Text));
    qInfo().noquote() << "Persisted state.toml snapshot:\n" << QString::fromUtf8(rawFile.readAll()).trimmed();
  }
  const toml::table st = parseStateTomlFromDisk();
  QCOMPARE(QString::fromStdString(st["active_layout_profile"].value_or(std::string())),
           QStringLiteral("e2e_custom_layout"));
  QCOMPARE(st["user_gutter_width_px"].value_or<int64_t>(0), int64_t{126});
  const auto* recentArr = st["recent_sessions"].as_array();
  QVERIFY(recentArr != nullptr && !recentArr->empty());
  QCOMPARE(QString::fromStdString(recentArr->at(0).value_or(std::string())), env.wsDir.path());

  const auto* statesTbl = st["layout_profile_states"].as_table();
  QVERIFY2(statesTbl != nullptr, "Expected [layout_profile_states] table in state.toml");
  const QString persistedB64 =
      QString::fromStdString((*statesTbl)["e2e_custom_layout"].value_or(std::string()));
  QVERIFY(!persistedB64.isEmpty());
  QCOMPARE(persistedB64, expectedB64);

  const QByteArray decoded = QByteArray::fromBase64(persistedB64.toLatin1());
  QVERIFY(BufferRecoveryJournal::isPlausibleQtStateBlob(decoded));
  QCOMPARE(decoded, expectedRaw);
  QVERIFY(host.mainWindow.restoreState(decoded));

  // Verify full ConfigManager reload from disk preserves the saved window state.
  cfg.loadConfig();
  QCOMPARE(cfg.activeLayoutProfileId(), QStringLiteral("e2e_custom_layout"));
  bool found = false;
  for (const auto& p : cfg.layoutProfiles()) {
    if (p.id == QLatin1String("e2e_custom_layout")) {
      found = true;
      QCOMPARE(p.windowStateBase64, expectedB64);
    }
  }
  QVERIFY(found);
}

void TestLayoutProfileStatePersistence::testEmptyUpdatePreservesStateAndExplicitSaveOverwritesState() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());
  auto& cfg = ConfigManager::instance();

  DockedTestWindow host;
  const QString stateA = host.currentStateBase64();
  QVERIFY(!stateA.isEmpty());

  const QString id = cfg.addLayoutProfile(QStringLiteral("E2E Custom Layout"), stateA,
                                          {QStringLiteral("Project / Files")});
  QCOMPARE(id, QStringLiteral("e2e_custom_layout"));
  QVERIFY(cfg.setActiveLayoutProfile(id));

  // Metadata-only update with empty windowStateBase64 must NOT wipe existing saved state.
  QVERIFY(cfg.updateLayoutProfileState(id, QString(), {QStringLiteral("Variables"), QStringLiteral("Watch")}));
  cfg.loadConfig();
  {
    const toml::table st = parseStateTomlFromDisk();
    const auto* statesTbl = st["layout_profile_states"].as_table();
    QVERIFY2(statesTbl != nullptr, "Empty state update must not remove [layout_profile_states]");
    QCOMPARE(QString::fromStdString((*statesTbl)["e2e_custom_layout"].value_or(std::string())), stateA);
  }

  // Renaming via Preferences UI must also preserve the existing saved window state.
  {
    PreferencesDialog dlg(&host.mainWindow, /*lazyPages=*/false, /*initialPage=*/11);
    auto* page = dlg.docksPanelsPage();
    QVERIFY(page != nullptr);
    auto* combo = page->findChild<QComboBox*>(QStringLiteral("layoutProfileCombo"));
    auto* renameBtn = page->findChild<QPushButton*>(QStringLiteral("renameLayoutProfileBtn"));
    QVERIFY(selectComboByData(combo, id));
    clickButtonAndSubmitTextDialog(renameBtn, QStringLiteral("E2E Renamed Layout"));
    dlg.apply();
    QApplication::processEvents();
  }
  {
    const toml::table st = parseStateTomlFromDisk();
    const auto* statesTbl = st["layout_profile_states"].as_table();
    QVERIFY(statesTbl != nullptr);
    QCOMPARE(QString::fromStdString((*statesTbl)["e2e_custom_layout"].value_or(std::string())), stateA);
  }

  // Mutate dock layout to produce distinct state B and click Save -> must overwrite with state B.
  host.leftDock->hide();
  host.mainWindow.addDockWidget(Qt::BottomDockWidgetArea, host.rightDock);
  QApplication::processEvents();
  const QString stateB = host.currentStateBase64();
  QVERIFY(!stateB.isEmpty());
  QVERIFY(stateB != stateA);

  {
    PreferencesDialog dlg(&host.mainWindow, /*lazyPages=*/false, /*initialPage=*/11);
    auto* page = dlg.docksPanelsPage();
    QVERIFY(page != nullptr);
    auto* combo = page->findChild<QComboBox*>(QStringLiteral("layoutProfileCombo"));
    auto* saveBtn = page->findChild<QPushButton*>(QStringLiteral("saveLayoutProfileBtn"));
    QVERIFY(selectComboByData(combo, id));
    saveBtn->click();
    QApplication::processEvents();
    dlg.apply();
    QApplication::processEvents();
  }

  const toml::table st = parseStateTomlFromDisk();
  const auto* statesTbl = st["layout_profile_states"].as_table();
  QVERIFY(statesTbl != nullptr);
  QCOMPARE(QString::fromStdString((*statesTbl)["e2e_custom_layout"].value_or(std::string())), stateB);
}

void TestLayoutProfileStatePersistence::testSwitchProfileRestoresWindowState() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());

  DockedTestWindow host;
  host.leftDock->show();
  host.mainWindow.addDockWidget(Qt::RightDockWidgetArea, host.rightDock);
  QApplication::processEvents();
  const QString stateA = host.currentStateBase64();

  {
    PreferencesDialog dlg(&host.mainWindow, /*lazyPages=*/false, /*initialPage=*/11);
    auto* page = dlg.docksPanelsPage();
    QVERIFY(page != nullptr);
    auto* newBtn = page->findChild<QPushButton*>(QStringLiteral("newLayoutProfileBtn"));
    clickButtonAndSubmitTextDialog(newBtn, QStringLiteral("Layout A"));
    dlg.apply();
    QApplication::processEvents();
  }

  // Mutate window layout and create Layout B.
  host.leftDock->hide();
  host.mainWindow.addDockWidget(Qt::BottomDockWidgetArea, host.rightDock);
  QApplication::processEvents();
  const QString stateB = host.currentStateBase64();
  QVERIFY(stateB != stateA);

  {
    PreferencesDialog dlg(&host.mainWindow, /*lazyPages=*/false, /*initialPage=*/11);
    auto* page = dlg.docksPanelsPage();
    QVERIFY(page != nullptr);
    auto* newBtn = page->findChild<QPushButton*>(QStringLiteral("newLayoutProfileBtn"));
    clickButtonAndSubmitTextDialog(newBtn, QStringLiteral("Layout B"));
    dlg.apply();
    QApplication::processEvents();
  }
  QCOMPARE(host.mainWindow.dockWidgetArea(host.rightDock), Qt::BottomDockWidgetArea);
  QVERIFY(host.leftDock->isHidden());

  // Switch back to Layout A and apply -> must restore Layout A's dock arrangement.
  {
    PreferencesDialog dlg(&host.mainWindow, /*lazyPages=*/false, /*initialPage=*/11);
    auto* page = dlg.docksPanelsPage();
    QVERIFY(page != nullptr);
    auto* combo = page->findChild<QComboBox*>(QStringLiteral("layoutProfileCombo"));
    QVERIFY(selectComboByData(combo, QStringLiteral("layout_a")));
    dlg.apply();
    QApplication::processEvents();
  }

  QCOMPARE(ConfigManager::instance().activeLayoutProfileId(), QStringLiteral("layout_a"));
  QCOMPARE(host.mainWindow.dockWidgetArea(host.rightDock), Qt::RightDockWidgetArea);
  QVERIFY(!host.leftDock->isHidden());

  const toml::table st = parseStateTomlFromDisk();
  const auto* statesTbl = st["layout_profile_states"].as_table();
  QVERIFY(statesTbl != nullptr);
  QCOMPARE(QString::fromStdString((*statesTbl)["layout_a"].value_or(std::string())), stateA);
  QCOMPARE(QString::fromStdString((*statesTbl)["layout_b"].value_or(std::string())), stateB);
}

void TestLayoutProfileStatePersistence::testCancelDiscardsPendingAndDeleteRemovesOnlyTargetState() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());
  auto& cfg = ConfigManager::instance();

  DockedTestWindow host;
  const QString stateAlpha = host.currentStateBase64();
  host.leftDock->hide();
  QApplication::processEvents();
  const QString stateBeta = host.currentStateBase64();

  const QString alphaId = cfg.addLayoutProfile(QStringLiteral("Layout Alpha"), stateAlpha, {});
  const QString betaId = cfg.addLayoutProfile(QStringLiteral("Layout Beta"), stateBeta, {});
  QCOMPARE(alphaId, QStringLiteral("layout_alpha"));
  QCOMPARE(betaId, QStringLiteral("layout_beta"));

  // Stage adding a profile and click Cancel -> state.toml must remain unchanged.
  {
    PreferencesDialog dlg(&host.mainWindow, /*lazyPages=*/false, /*initialPage=*/11);
    auto* page = dlg.docksPanelsPage();
    QVERIFY(page != nullptr);
    auto* newBtn = page->findChild<QPushButton*>(QStringLiteral("newLayoutProfileBtn"));
    clickButtonAndSubmitTextDialog(newBtn, QStringLiteral("Canceled Layout"));
    dlg.reject();
    QApplication::processEvents();
  }
  {
    const toml::table st = parseStateTomlFromDisk();
    const auto* statesTbl = st["layout_profile_states"].as_table();
    QVERIFY(statesTbl != nullptr);
    QVERIFY(!statesTbl->contains("canceled_layout"));
    QCOMPARE(QString::fromStdString((*statesTbl)["layout_alpha"].value_or(std::string())), stateAlpha);
    QCOMPARE(QString::fromStdString((*statesTbl)["layout_beta"].value_or(std::string())), stateBeta);
  }

  // Delete Layout Alpha via UI -> removes layout_alpha only, keeping layout_beta intact.
  {
    PreferencesDialog dlg(&host.mainWindow, /*lazyPages=*/false, /*initialPage=*/11);
    auto* page = dlg.docksPanelsPage();
    QVERIFY(page != nullptr);
    auto* combo = page->findChild<QComboBox*>(QStringLiteral("layoutProfileCombo"));
    auto* delBtn = page->findChild<QPushButton*>(QStringLiteral("deleteLayoutProfileBtn"));
    QVERIFY(selectComboByData(combo, alphaId));
    QVERIFY(delBtn != nullptr && delBtn->isEnabled());
    delBtn->click();
    QApplication::processEvents();
    dlg.apply();
    QApplication::processEvents();
  }
  {
    const toml::table st = parseStateTomlFromDisk();
    const auto* statesTbl = st["layout_profile_states"].as_table();
    QVERIFY(statesTbl != nullptr);
    QVERIFY(!statesTbl->contains("layout_alpha"));
    QCOMPARE(QString::fromStdString((*statesTbl)["layout_beta"].value_or(std::string())), stateBeta);
  }
}

void TestLayoutProfileStatePersistence::testNullParentNoCallbackSafety() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());
  auto& cfg = ConfigManager::instance();

  DockedTestWindow host;
  const QString existingState = host.currentStateBase64();
  const QString existingId = cfg.addLayoutProfile(QStringLiteral("Existing Layout"), existingState, {});
  QCOMPARE(existingId, QStringLiteral("existing_layout"));

  // Standalone page with no MainWindow and no callback must not crash or erase other profile states.
  DocksPanelsSettingsPage page(nullptr);
  auto* newBtn = page.findChild<QPushButton*>(QStringLiteral("newLayoutProfileBtn"));
  clickButtonAndSubmitTextDialog(newBtn, QStringLiteral("Headless Layout"));
  page.applySettings();

  const toml::table st = parseStateTomlFromDisk();
  const auto* statesTbl = st["layout_profile_states"].as_table();
  QVERIFY(statesTbl != nullptr);
  QCOMPARE(QString::fromStdString((*statesTbl)["existing_layout"].value_or(std::string())), existingState);
}

void TestLayoutProfileStatePersistence::testInjectedCallbacksAndExplicitClear() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid() && env.wsDir.isValid());
  auto& cfg = ConfigManager::instance();

  DockedTestWindow host;
  const QByteArray rawA = host.mainWindow.saveState();
  const QString b64A = QString::fromLatin1(rawA.toBase64());
  QByteArray restoredBytes;
  int captureCalls = 0;

  DocksPanelsSettingsPage page(nullptr);
  page.setWindowStateCaptureCallback([&]() {
    ++captureCalls;
    return b64A;
  });
  page.setWindowStateRestoreCallback([&](const QByteArray& raw) {
    restoredBytes = raw;
    return host.mainWindow.restoreState(raw);
  });

  auto* newBtn = page.findChild<QPushButton*>(QStringLiteral("newLayoutProfileBtn"));
  clickButtonAndSubmitTextDialog(newBtn, QStringLiteral("Callback Layout"));
  page.applySettings();

  QVERIFY(captureCalls >= 1);
  QCOMPARE(restoredBytes, rawA);

  const toml::table stBefore = parseStateTomlFromDisk();
  const auto* tblBefore = stBefore["layout_profile_states"].as_table();
  QVERIFY(tblBefore != nullptr);
  QCOMPARE(QString::fromStdString((*tblBefore)["callback_layout"].value_or(std::string())), b64A);

  // Explicit clear removes only the requested profile state and erases empty table when zero remain.
  QVERIFY(cfg.clearLayoutProfileWindowState(QStringLiteral("callback_layout")));
  const toml::table stAfter = parseStateTomlFromDisk();
  QVERIFY(stAfter["layout_profile_states"].as_table() == nullptr);
}

}  // namespace

QTEST_MAIN(TestLayoutProfileStatePersistence)
#include "test_layout_profile_state_persistence.moc"
