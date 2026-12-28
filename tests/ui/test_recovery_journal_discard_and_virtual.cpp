/**
 * @file test_recovery_journal_discard_and_virtual.cpp
 * @brief Regression tests for BufferRecoveryJournal discard/shutdown deletion, debounced timer
 *        race guards, virtual/plugin buffer exclusion, duplicate key deduplication, and SIGKILL recovery.
 */

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/plugins/PluginHostBridge.hpp"
#include "../../src/core/utils/BufferRecoveryJournal.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "ScopedEnvGuard.hpp"

namespace {

using gridlock::core::utils::BufferRecoveryEntry;
using gridlock::core::utils::BufferRecoveryJournal;

bool writeFile(const QString& path, const QByteArray& bytes) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(bytes) == bytes.size();
}

int countJournalFiles(const QString& dirPath) {
  return QDir(dirPath).entryList({QStringLiteral("*.journal.json")}, QDir::Files).size();
}

bool writeRawJournalJson(const QString& journalDir,
                         const QString& journalId,
                         const QString& workspaceRoot,
                         const QString& originalPath,
                         const QString& content,
                         const QString& utcTimestamp) {
  QJsonObject obj;
  obj.insert(QStringLiteral("version"), 1);
  obj.insert(QStringLiteral("journalId"), journalId);
  obj.insert(QStringLiteral("workspaceRoot"), workspaceRoot);
  obj.insert(QStringLiteral("originalPath"), originalPath);
  obj.insert(QStringLiteral("tempUntitledId"), QString());
  obj.insert(QStringLiteral("utf8Content"), content);
  obj.insert(QStringLiteral("cursorLine"), 1);
  obj.insert(QStringLiteral("cursorColumn"), 0);
  obj.insert(QStringLiteral("utcTimestamp"), utcTimestamp);
  return writeFile(QDir(journalDir).filePath(journalId + QStringLiteral(".journal.json")),
                   QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

}  // namespace

class TestRecoveryJournalDiscardAndVirtual : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
  }

  void testDiscardOnCloseDeletesSnapshotAndPreventsRespawn() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QTemporaryDir journalDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid() && journalDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    const QString mainPath = wsDir.filePath(QStringLiteral("main.cpp"));
    QVERIFY(writeFile(mainPath, "int main() { return 0; }\n"));

    // Seed an unclean recovery snapshot with a custom journalId (simulating mismatched hash/cwd).
    {
      BufferRecoveryJournal j(journalDir.path());
      QVERIFY(j.markSessionActive());
      QVERIFY(writeRawJournalJson(journalDir.path(),
                                  QStringLiteral("aabbccdd11223344"),
                                  wsDir.path(),
                                  mainPath,
                                  QStringLiteral("// UNSAVED_SENTINEL\nint main() { return 7; }\n"),
                                  QStringLiteral("2026-12-28T09:00:00Z")));
      QCOMPARE(countJournalFiles(journalDir.path()), 1);
    }

    // Restore on startup -> 1 modified recovered tab opens.
    gridlock::ui::EditorTabManager tabs;
    const int restored = tabs.restoreRecoverySnapshots(wsDir.path(), journalDir.path());
    QCOMPARE(restored, 1);
    QCOMPARE(tabs.count(), 1);
    auto* view = tabs.getSourceCodeViewForFile(mainPath);
    QVERIFY(view != nullptr);
    QVERIFY(view->isModified());
    QVERIFY(view->toPlainText().contains(QStringLiteral("UNSAVED_SENTINEL")));

    // User closes & discards the recovered tab -> snapshot file must be deleted on disk!
    tabs.setUnsavedPromptHandler([](const QString&) { return QMessageBox::Discard; });
    QVERIFY(tabs.closeTabInPane(tabs.primaryTabWidget(), 0));
    QCOMPARE(tabs.count(), 0);
    QCOMPARE(countJournalFiles(journalDir.path()), 0);

    // Clean shutdown + relaunch -> 0 recovered tabs open!
    BufferRecoveryJournal cleanJournal(journalDir.path());
    cleanJournal.markCleanShutdown();
    QVERIFY(!cleanJournal.hasUncleanShutdownMarker());
    QCOMPARE(tabs.restoreRecoverySnapshots(wsDir.path(), journalDir.path()), 0);
    QCOMPARE(tabs.count(), 0);
  }

  void testShutdownTimerRaceDoesNotRewriteSnapshotAfterDiscard() {
    QTemporaryDir cfgDir;
    QTemporaryDir xdgDataDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && xdgDataDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgGuard("XDG_DATA_HOME", xdgDataDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    const QString srcPath = wsDir.filePath(QStringLiteral("race.cpp"));
    QVERIFY(writeFile(srcPath, "int x = 1;\n"));

    gridlock::ui::MainWindow mw;
    mw.switchWorkspaceDirectory(wsDir.path());
    auto* tabs = mw.editorTabManager();
    QVERIFY(tabs != nullptr);
    auto* view = tabs->openFile(srcPath);
    QVERIFY(view != nullptr);

    // Dirty edit schedules the 800ms debounced recovery timer.
    view->bufferEngine().replace_range(0, view->bufferEngine().byte_length(), "int x = 999;\n");
    view->setModified(true);

    // Trigger MainWindow close with Discard, pausing past the 800ms debounce window while prompting!
    tabs->setUnsavedPromptHandler([](const QString&) {
      QTest::qWait(950);
      QApplication::processEvents();
      return QMessageBox::Discard;
    });
    mw.close();
    QApplication::processEvents();

    // Wait past the 800ms debounce window and flush events: 0 snapshots may remain on disk!
    QTest::qWait(950);
    QApplication::processEvents();

    BufferRecoveryJournal defaultJournal;
    QVERIFY2(!defaultJournal.hasUncleanShutdownMarker(),
             "Shutdown timer must not re-write snapshot after discard and markCleanShutdown()");
    QCOMPARE(countJournalFiles(defaultJournal.journalDirectory()), 0);
  }

  void testVirtualPluginBuffersNeverSnapshotAndLegacyVirtualsArePruned() {
    QTemporaryDir cfgDir;
    QTemporaryDir xdgDataDir;
    QTemporaryDir wsDir;
    QTemporaryDir journalDir;
    QVERIFY(cfgDir.isValid() && xdgDataDir.isValid() && wsDir.isValid() && journalDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgGuard("XDG_DATA_HOME", xdgDataDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    // 1. Direct BufferRecoveryJournal must reject virtual URI paths.
    {
      BufferRecoveryJournal j(journalDir.path());
      BufferRecoveryEntry virt;
      virt.workspaceRoot = wsDir.path();
      virt.originalPath = QStringLiteral("gridlock://mpi-overview");
      virt.utf8Content = QStringLiteral("GridLock MPI Workflow Overview\n");
      QString err;
      QVERIFY(!j.recordSnapshot(virt, &err));
      QVERIFY(!err.isEmpty());
      QCOMPARE(countJournalFiles(journalDir.path()), 0);
    }

    // 2. Virtual plugin buffer opened via PluginHostBridge must never snapshot on edit/timer.
    {
      gridlock::core::plugins::PluginHostBridge bridge;
      gridlock::core::plugins::PluginBindingContext ctx;
      ctx.bridge = &bridge;
      ctx.numericPluginId = 99u;
      ctx.pluginId = QStringLiteral("org.gridlock.test.virtual");
      const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
      ctx.boundApi = &api;

      gridlock::ui::EditorTabManager tabs;
      tabs.setPluginHostBridge(&bridge);

      gridlock_buf_id_t bufId = GRIDLOCK_INVALID_BUF_ID;
      QCOMPARE(api.buf->open_virtual(api.host_ctx, "gridlock://virtual-telemetry-test",
                                     "Virtual Telemetry", GRIDLOCK_BUF_FLAG_SCRATCH, &bufId),
               GRIDLOCK_OK);
      QVERIFY(bufId != GRIDLOCK_INVALID_BUF_ID);
      QApplication::processEvents();

      auto* virtView = tabs.viewForBufferId(bufId);
      QVERIFY(virtView != nullptr);
      QVERIFY(virtView->property("isVirtualPluginBuffer").toBool());

      // Simulate plugin/user modifying the virtual buffer text and marking modified.
      virtView->bufferEngine().replace_range(0, virtView->bufferEngine().byte_length(), "Updated telemetry\n");
      virtView->setModified(true);
      QTest::qWait(950);
      QApplication::processEvents();

      BufferRecoveryJournal defaultJournal;
      QCOMPARE(countJournalFiles(defaultJournal.journalDirectory()), 0);

      // Closing all tabs must NOT prompt to save a virtual plugin buffer.
      int promptCount = 0;
      tabs.setUnsavedPromptHandler([&promptCount](const QString&) {
        ++promptCount;
        return QMessageBox::Cancel;
      });
      QVERIFY(tabs.confirmCloseAllModifiedTabs());
      QCOMPARE(promptCount, 0);
    }

    // 3. Legacy stale virtual-buffer snapshots already on disk are skipped and pruned on startup restore.
    {
      BufferRecoveryJournal j(journalDir.path());
      QVERIFY(j.markSessionActive());
      QVERIFY(writeRawJournalJson(journalDir.path(),
                                  QStringLiteral("11111111aaaaaaaa"),
                                  wsDir.path(),
                                  QStringLiteral("gridlock://matrix-summary"),
                                  QStringLiteral("Matrix summary legacy\n"),
                                  QStringLiteral("2026-12-28T08:00:00Z")));
      QVERIFY(writeRawJournalJson(journalDir.path(),
                                  QStringLiteral("22222222bbbbbbbb"),
                                  wsDir.path(),
                                  QStringLiteral("gridlock://mpi-overview"),
                                  QStringLiteral("MPI overview legacy\n"),
                                  QStringLiteral("2026-12-28T08:01:00Z")));
      QVERIFY(writeRawJournalJson(journalDir.path(),
                                  QStringLiteral("33333333cccccccc"),
                                  wsDir.path(),
                                  QStringLiteral("gridlock://e2e-c99-probe"),
                                  QStringLiteral("Probe legacy\n"),
                                  QStringLiteral("2026-12-28T08:02:00Z")));

      gridlock::ui::EditorTabManager tabs;
      const int restored = tabs.restoreRecoverySnapshots(wsDir.path(), journalDir.path());
      QCOMPARE(restored, 0);
      QCOMPARE(tabs.count(), 0);
      QCOMPARE(countJournalFiles(journalDir.path()), 0);
    }
  }

  void testNoDuplicateRecoveredTabsAndCanonicalKeyPreserved() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QTemporaryDir journalDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid() && journalDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    const QString missingPath = wsDir.filePath(QStringLiteral("ephemeral_solver.cpp"));
    {
      BufferRecoveryJournal j(journalDir.path());
      QVERIFY(j.markSessionActive());
      // Seed two snapshots for the same canonical path with different journal IDs and timestamps.
      QVERIFY(writeRawJournalJson(journalDir.path(),
                                  QStringLiteral("aaaa1111aaaa1111"),
                                  QStringLiteral("/old/ws"),
                                  missingPath,
                                  QStringLiteral("// OLD_VERSION\n"),
                                  QStringLiteral("2026-12-28T08:00:00Z")));
      QVERIFY(writeRawJournalJson(journalDir.path(),
                                  QStringLiteral("bbbb2222bbbb2222"),
                                  wsDir.path(),
                                  missingPath,
                                  QStringLiteral("// NEWEST_VERSION\n"),
                                  QStringLiteral("2026-12-28T09:30:00Z")));
    }

    // Pending snapshots must deduplicate by canonical key and keep the newest version.
    gridlock::ui::EditorTabManager tabs;
    const int restored = tabs.restoreRecoverySnapshots(wsDir.path(), journalDir.path());
    QCOMPARE(restored, 1);
    QCOMPARE(tabs.count(), 1);
    auto* recoveredView = qobject_cast<gridlock::ui::SourceCodeView*>(tabs.widget(0));
    QVERIFY(recoveredView != nullptr);
    QCOMPARE(recoveredView->toPlainText(), QStringLiteral("// NEWEST_VERSION\n"));
    QVERIFY(!tabs.tabText(0).contains(QStringLiteral("(Recovered) (Recovered)")));

    // Edit recovered tab -> wait for snapshot write -> simulate SIGKILL (no markCleanShutdown) -> relaunch.
    recoveredView->bufferEngine().replace_range(
        0, recoveredView->bufferEngine().byte_length(), "// SECOND_EDIT_AFTER_RECOVER\n");
    recoveredView->setModified(true);
    QTest::qWait(950);
    QApplication::processEvents();

    // Still only 1 snapshot file on disk (canonical key reused, no duplicate snapshot created).
    QCOMPARE(countJournalFiles(journalDir.path()), 1);

    // Relaunch restores exactly 1 tab with the newest edit and no doubled suffix.
    gridlock::ui::EditorTabManager tabs2;
    const int restored2 = tabs2.restoreRecoverySnapshots(wsDir.path(), journalDir.path());
    QCOMPARE(restored2, 1);
    QCOMPARE(tabs2.count(), 1);
    auto* recoveredView2 = qobject_cast<gridlock::ui::SourceCodeView*>(tabs2.widget(0));
    QVERIFY(recoveredView2 != nullptr);
    QCOMPARE(recoveredView2->toPlainText(), QStringLiteral("// SECOND_EDIT_AFTER_RECOVER\n"));
    QVERIFY(!tabs2.tabText(0).contains(QStringLiteral("(Recovered) (Recovered)")));
  }

  void testRealSigkillCrashRecoveryStillRestoresWithoutOverwritingDisk() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QTemporaryDir journalDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid() && journalDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    const QString filePath = wsDir.filePath(QStringLiteral("kernel.cpp"));
    const QByteArray origDisk = "int compute() { return 1; }\n";
    QVERIFY(writeFile(filePath, origDisk));

    {
      BufferRecoveryJournal j(journalDir.path());
      QVERIFY(j.markSessionActive());
      BufferRecoveryEntry entry;
      entry.workspaceRoot = wsDir.path();
      entry.originalPath = filePath;
      entry.utf8Content = QStringLiteral("int compute() { return 42; }\n");
      entry.cursorLine = 1;
      entry.cursorColumn = 18;
      QVERIFY(j.recordSnapshot(entry));
      // Simulate SIGKILL: skip markCleanShutdown().
    }

    gridlock::ui::EditorTabManager tabs;
    const int restored = tabs.restoreRecoverySnapshots(wsDir.path(), journalDir.path());
    QCOMPARE(restored, 1);
    QCOMPARE(tabs.count(), 1);
    auto* view = tabs.getSourceCodeViewForFile(filePath);
    QVERIFY(view != nullptr);
    QVERIFY(view->isModified());
    QCOMPARE(view->toPlainText(), QStringLiteral("int compute() { return 42; }\n"));

    // Disk file untouched!
    QFile diskCheck(filePath);
    QVERIFY(diskCheck.open(QIODevice::ReadOnly));
    QCOMPARE(diskCheck.readAll(), origDisk);
  }
};

QTEST_MAIN(TestRecoveryJournalDiscardAndVirtual)
#include "test_recovery_journal_discard_and_virtual.moc"
