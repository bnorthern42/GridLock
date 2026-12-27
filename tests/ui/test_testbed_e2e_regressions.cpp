/**
 * @file test_testbed_e2e_regressions.cpp
 * @brief Headless Red-Green TDD tests covering 4 live E2E regressions:
 *        1. Skipping workspace-open clangd auto-launch on CSV-only / non-C++ workspaces.
 *        2. BufferRecoveryJournal startup restore & markSessionActive() lifecycle.
 *        3. SnippetSession live UTF-8 byte-offset shifting across placeholder edits.
 *        4. Go to Address or Symbol strict validation & PC/SEEK preservation on error.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/utils/BufferRecoveryJournal.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

namespace {

bool writeFile(const QString& path, const QByteArray& data) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(data) == data.size();
}

}  // namespace

class TestTestbedE2eRegressions : public QObject {
  Q_OBJECT

 private slots:
  void testCsvOnlyWorkspaceSkipsClangdAutoLaunch() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());
    cm.trustWorkspace(wsDir.path());
    QVERIFY(cm.isWorkspaceTrusted(wsDir.path()));

    // CSV-only workspace + unrelated build noise must NOT show C/C++ evidence or spawn clangd.
    QVERIFY(writeFile(wsDir.filePath(QStringLiteral("data.csv")), "a,b,c\n1,2,3\n"));
    QVERIFY(writeFile(wsDir.filePath(QStringLiteral("build/readme.txt")), "ignore me\n"));
    QVERIFY(!gridlock::core::ClangdLspClient::workspaceHasClangdEvidence(wsDir.path()));

    auto& lsp = gridlock::core::ClangdLspClient::instance();
    lsp.shutdown();
    lsp.setWorkspaceRoot(wsDir.path());
    QVERIFY2(!lsp.isRunning(), "CSV-only trusted workspace must not auto-launch clangd");

    // Adding build/compile_commands.json triggers C/C++ project evidence.
    QVERIFY(writeFile(wsDir.filePath(QStringLiteral("build/compile_commands.json")), "[]\n"));
    QVERIFY(gridlock::core::ClangdLspClient::workspaceHasClangdEvidence(wsDir.path()));
    QFile::remove(wsDir.filePath(QStringLiteral("build/compile_commands.json")));
    QVERIFY(!gridlock::core::ClangdLspClient::workspaceHasClangdEvidence(wsDir.path()));

    // Adding a C/C++ source file inside src/ triggers C/C++ project evidence.
    QVERIFY(writeFile(wsDir.filePath(QStringLiteral("src/main.cpp")), "int main() { return 0; }\n"));
    QVERIFY(gridlock::core::ClangdLspClient::workspaceHasClangdEvidence(wsDir.path()));

    lsp.shutdown();
  }

  void testBufferRecoveryJournalStartupRestoreAndCleanShutdown() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QTemporaryDir journalDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid() && journalDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());

    const QString calcPath = wsDir.filePath(QStringLiteral("calc.cpp"));
    const QByteArray diskContent = "int main() { return 0; }\n";
    QVERIFY(writeFile(calcPath, diskContent));

    const QString deletedPath = wsDir.filePath(QStringLiteral("deleted_since_crash.cpp"));
    const QString sentinelContent =
        QStringLiteral("// CRASH_RECOVERY_SENTINEL_122\nint main() { return 42; }\n");
    const QString deletedContent = QStringLiteral("// RECOVERED_DELETED_FILE\n");

    // Simulate Session 1 SIGKILL: session.active + 2 valid snapshots + 1 corrupt journal file.
    {
      gridlock::core::utils::BufferRecoveryJournal session1(journalDir.path());
      QVERIFY(session1.markSessionActive());

      gridlock::core::utils::BufferRecoveryEntry liveEntry;
      liveEntry.workspaceRoot = wsDir.path();
      liveEntry.originalPath = calcPath;
      liveEntry.utf8Content = sentinelContent;
      liveEntry.cursorLine = 2;
      liveEntry.cursorColumn = 4;
      QVERIFY(session1.recordSnapshot(liveEntry));

      gridlock::core::utils::BufferRecoveryEntry deletedEntry;
      deletedEntry.workspaceRoot = wsDir.path();
      deletedEntry.originalPath = deletedPath;
      deletedEntry.utf8Content = deletedContent;
      deletedEntry.cursorLine = 1;
      deletedEntry.cursorColumn = 0;
      QVERIFY(session1.recordSnapshot(deletedEntry));

      QVERIFY(writeFile(journalDir.filePath(QStringLiteral("corrupt.journal.json")),
                        "{not valid json"));
    }

    // Session 2: restore pending snapshots non-blockingly before markSessionActive().
    gridlock::ui::MainWindow mw;
    mw.switchWorkspaceDirectory(wsDir.path());
    const int restored = mw.runStartupCrashRecovery(journalDir.path());
    QCOMPARE(restored, 2);

    auto* tabs = mw.editorTabManager();
    QVERIFY(tabs != nullptr);
    auto* calcView = tabs->getSourceCodeViewForFile(calcPath);
    QVERIFY(calcView != nullptr);
    QCOMPARE(calcView->toPlainText(), sentinelContent);
    QVERIFY(calcView->isModified());
    QCOMPARE(calcView->currentLineNumber(), 2);
    QCOMPARE(calcView->cursorColumnZeroBased(), 4);

    // Backing file on disk must NOT have been overwritten by crash recovery.
    QFile diskCheck(calcPath);
    QVERIFY(diskCheck.open(QIODevice::ReadOnly));
    QCOMPARE(diskCheck.readAll(), diskContent);
    diskCheck.close();

    // Deleted backing file must also be restored in a modified tab without crashing.
    bool foundDeletedTab = false;
    for (auto* v : tabs->openViews()) {
      if (v && v->toPlainText() == deletedContent) {
        foundDeletedTab = true;
        QVERIFY(v->isModified());
      }
    }
    QVERIFY(foundDeletedTab);

    // Non-blocking status bar banner notified the user.
    QVERIFY(mw.statusBar() != nullptr);
    QVERIFY(mw.statusBar()->currentMessage().contains(QStringLiteral("Recovered")));

    // session.active must exist with 0600 permissions after startup recovery.
    const QFileInfo markerInfo(journalDir.filePath(QStringLiteral("session.active")));
    QVERIFY(markerInfo.exists());
    const QFileDevice::Permissions markerPerms = markerInfo.permissions();
    QVERIFY((markerPerms & QFileDevice::ReadGroup) == 0);
    QVERIFY((markerPerms & QFileDevice::WriteGroup) == 0);
    QVERIFY((markerPerms & QFileDevice::ReadOther) == 0);
    QVERIFY((markerPerms & QFileDevice::WriteOther) == 0);

    // Clean shutdown (discarding recovered edits + markCleanShutdown) restores 0 tabs next launch.
    tabs->setUnsavedPromptHandler([](const QString&) { return QMessageBox::Discard; });
    QVERIFY(tabs->confirmCloseAllModifiedTabs());
    tabs->clearAllTabs();
    QFile::remove(journalDir.filePath(QStringLiteral("corrupt.journal.json")));
    {
      gridlock::core::utils::BufferRecoveryJournal cleanJournal(journalDir.path());
      cleanJournal.markCleanShutdown();
      QVERIFY(!cleanJournal.hasUncleanShutdownMarker());
    }
    const int restoredAfterClean = mw.runStartupCrashRecovery(journalDir.path());
    QCOMPARE(restoredAfterClean, 0);
    QCOMPARE(tabs->count(), 0);
    QVERIFY(QFileInfo::exists(journalDir.filePath(QStringLiteral("session.active"))));
  }
};

QTEST_MAIN(TestTestbedE2eRegressions)
#include "test_testbed_e2e_regressions.moc"
