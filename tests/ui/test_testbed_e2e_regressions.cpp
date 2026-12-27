/**
 * @file test_testbed_e2e_regressions.cpp
 * @brief Headless Red-Green TDD tests covering 4 live E2E regressions:
 *        1. Skipping workspace-open clangd auto-launch on CSV-only / non-C++ workspaces.
 *        2. BufferRecoveryJournal startup restore & markSessionActive() lifecycle.
 *        3. SnippetSession live UTF-8 byte-offset shifting across placeholder edits.
 *        4. Go to Address or Symbol strict validation & PC/SEEK preservation on error.
 */

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/editor/SnippetEngine.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/utils/BufferRecoveryJournal.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"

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

  void testSnippetSessionShiftsTabStopsOnLiveEdits() {
    const std::string kSnippet = "def_type ${1:var_name} = ${2:};\n$0";

    // 1. Shortening active placeholder via live typing (8 bytes -> 6 bytes) + Tab + "777".
    {
      gridlock::ui::SourceCodeView view;
      view.setSourceCode(QString());
      auto& eng = view.bufferEngine();
      QVERIFY(view.snippetSession().start(eng, 0, 0, kSnippet));
      QVERIFY(view.snippetSession().isActive());
      QCOMPARE(view.snippetSession().activeTabStopIndex(), 1);

      // Type "my_val" char-by-char replacing selected "var_name" (exact live keyboard path).
      for (const char ch : std::string_view("my_val")) {
        eng.insert_text(std::string_view(&ch, 1));
      }
      QVERIFY(view.snippetSession().advanceTabStop(eng));
      QCOMPARE(view.snippetSession().activeTabStopIndex(), 2);
      eng.insert_text("777");
      QVERIFY(view.snippetSession().advanceTabStop(eng));
      QVERIFY(!view.snippetSession().isActive());
      QCOMPARE(view.toPlainText(), QStringLiteral("def_type my_val = 777;\n"));
    }

    // 2. Lengthening active placeholder (8 bytes -> 23 bytes) + Tab + "42".
    {
      gridlock::ui::SourceCodeView view;
      view.setSourceCode(QString());
      auto& eng = view.bufferEngine();
      QVERIFY(view.snippetSession().start(eng, 0, 0, kSnippet));
      eng.insert_text("very_long_variable_name");
      QVERIFY(view.snippetSession().advanceTabStop(eng));
      eng.insert_text("42");
      QCOMPARE(view.toPlainText(), QStringLiteral("def_type very_long_variable_name = 42;\n"));
    }

    // 3. Backspace inside placeholder + retype + Tab + "9".
    {
      gridlock::ui::SourceCodeView view;
      view.setSourceCode(QString());
      auto& eng = view.bufferEngine();
      QVERIFY(view.snippetSession().start(eng, 0, 0, kSnippet));
      // Collapse selection to end of "var_name" (offset 17), backspace 4 bytes ("name"), type "x".
      eng.set_selection(gridlock::core::editor::SelectionRange{17, 17});
      for (int i = 0; i < 4; ++i) eng.backspace();
      eng.insert_text("x");
      QVERIFY(view.snippetSession().advanceTabStop(eng));
      eng.insert_text("9");
      QCOMPARE(view.toPlainText(), QStringLiteral("def_type var_x = 9;\n"));
    }

    // 4. Multi-byte UTF-8 replacement ("caf\xC3\xA9" = 5 UTF-8 bytes) + Tab + "777".
    {
      gridlock::ui::SourceCodeView view;
      view.setSourceCode(QString());
      auto& eng = view.bufferEngine();
      QVERIFY(view.snippetSession().start(eng, 0, 0, kSnippet));
      eng.insert_text("caf\xC3\xA9");
      QVERIFY(view.snippetSession().advanceTabStop(eng));
      eng.insert_text("777");
      QCOMPARE(view.toPlainText(), QString::fromUtf8("def_type caf\xC3\xA9 = 777;\n"));
    }

    // 5. No double-shifting when using editActivePlaceholder() with live handleEngineChange wired.
    {
      gridlock::ui::SourceCodeView view;
      view.setSourceCode(QString());
      auto& eng = view.bufferEngine();
      const std::string mirrored = "for (size_t ${1:i} = 0; $1 < ${2:n}; ++$1) {\n  $0\n}";
      QVERIFY(view.snippetSession().start(eng, 0, 0, mirrored));
      QVERIFY(view.snippetSession().editActivePlaceholder(eng, "idx"));
      QVERIFY(view.snippetSession().advanceTabStop(eng));
      QCOMPARE(view.snippetSession().activeTabStopIndex(), 2);
      QVERIFY(view.snippetSession().editActivePlaceholder(eng, "count"));
      QCOMPARE(view.toPlainText(),
               QStringLiteral("for (size_t idx = 0; idx < count; ++idx) {\n  \n}"));
    }

    // 6. Undo inside placeholder keeps spans synchronized; undoing snippet start cancels cleanly.
    {
      gridlock::ui::SourceCodeView view;
      view.setSourceCode(QStringLiteral("pref"));
      auto& eng = view.bufferEngine();
      QVERIFY(view.snippetSession().start(eng, 0, 4, kSnippet));
      eng.insert_text("my_val");
      QVERIFY(eng.undo());  // Restores "var_name".
      QVERIFY(view.snippetSession().isActive());
      QVERIFY(view.snippetSession().advanceTabStop(eng));
      eng.insert_text("123");
      QCOMPARE(view.toPlainText(), QStringLiteral("def_type var_name = 123;\n"));

      // Undo back through snippet expansion must not crash or leave stale active session.
      QVERIFY(view.snippetSession().start(eng, 0, eng.byte_length(), kSnippet));
      QVERIFY(view.snippetSession().isActive());
      QVERIFY(eng.undo());
      QVERIFY(!view.snippetSession().isActive());
    }
  }

  void testGoToAddressRejectsInvalidAndPreservesSeekState() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    gridlock::ui::MainWindow mw;
    auto* seekBar = mw.findChild<QLineEdit*>(QStringLiteral("cutterSeekBar"));
    QVERIFY(seekBar != nullptr);
    QLabel* telemetryLabel = nullptr;
    for (auto* lbl : mw.findChildren<QLabel*>()) {
      if (lbl && lbl->text().contains(QStringLiteral("PC/SEEK:"))) {
        telemetryLabel = lbl;
        break;
      }
    }
    QVERIFY(telemetryLabel != nullptr);

    // Seed a valid previous address.
    QVERIFY(mw.seekToAddressOrExpression(QStringLiteral("0x00401120")));
    QCOMPARE(seekBar->text(), QStringLiteral("0x00401120"));
    QVERIFY(telemetryLabel->text().contains(QStringLiteral("PC/SEEK: 0x00401120")));

    // Reject malformed hex, overflow, empty/whitespace, and unknown symbols without corrupting state.
    const QStringList invalidInputs = {
        QStringLiteral("0xdeadbeef_invalid"),
        QStringLiteral("0x"),
        QStringLiteral("0x1234g"),
        QStringLiteral("0x12345678901234567"),
        QStringLiteral("0x-1"),
        QStringLiteral("nonexistent_sym_xyz"),
        QStringLiteral(""),
        QStringLiteral("   "),
    };
    for (const QString& bad : invalidInputs) {
      seekBar->setText(bad);
      QVERIFY2(!mw.seekToAddressOrExpression(bad),
               qPrintable(QStringLiteral("Expected rejection for: %1").arg(bad)));
      QCOMPARE(seekBar->text(), QStringLiteral("0x00401120"));
      QVERIFY2(telemetryLabel->text().contains(QStringLiteral("PC/SEEK: 0x00401120")),
               qPrintable(telemetryLabel->text()));
      if (!bad.trimmed().isEmpty()) {
        if (bad.trimmed() != QStringLiteral("0x")) {
          QVERIFY(!telemetryLabel->text().contains(bad.trimmed()));
        }
        QVERIFY(mw.statusBar() != nullptr);
        QVERIFY2(mw.statusBar()->currentMessage().startsWith(QStringLiteral("Error:")),
                 qPrintable(mw.statusBar()->currentMessage()));
      }
    }

    // Valid symbols (including C++ namespace names) still resolve cleanly.
    auto* pe = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
    QVERIFY(pe != nullptr);
    pe->setSymbols({
        {QStringLiteral("main"), 0x00401200ULL, 32},
        {QStringLiteral("ns::foo"), 0x00401240ULL, 16},
    });
    QVERIFY(mw.seekToAddressOrExpression(QStringLiteral("main")));
    QVERIFY(mw.seekToAddressOrExpression(QStringLiteral("ns::foo")));

    // Valid bare hex (>= 4 hex digits) and prefixed hex still work.
    QVERIFY(mw.seekToAddressOrExpression(QStringLiteral("401140")));
    QCOMPARE(seekBar->text(), QStringLiteral("0x401140"));
    QVERIFY(telemetryLabel->text().contains(QStringLiteral("PC/SEEK: 0x401140")));

    // Real ELF section lookup (e.g., .rodata) resolves to a valid virtual address.
    // Pick a small system ELF binary so static debug test builds do not parse 100+ MB of symbols.
    QString probeElf;
    for (const QString& cand : {QStringLiteral("/usr/bin/true"), QStringLiteral("/bin/true"),
                                QCoreApplication::applicationFilePath()}) {
      const QFileInfo fi(cand);
      if (fi.exists() && fi.isFile() && fi.size() > 0 && fi.size() < 2 * 1024 * 1024) {
        probeElf = cand;
        break;
      }
    }
    if (!probeElf.isEmpty() && mw.loadBinaryTarget(probeElf)) {
      QVERIFY(mw.seekToAddressOrExpression(QStringLiteral(".rodata")));
      QVERIFY(seekBar->text().startsWith(QStringLiteral("0x")));
      QVERIFY(telemetryLabel->text().contains(QStringLiteral("PC/SEEK: 0x")));
    }
  }
};

QTEST_MAIN(TestTestbedE2eRegressions)
#include "test_testbed_e2e_regressions.moc"
