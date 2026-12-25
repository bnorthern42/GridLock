/**
 * @file test_state_recovery.cpp
 * @brief Headless QTest suite verifying BufferRecoveryJournal crash recovery, corrupted/truncated
 *        config.toml resilience, malformed compile_commands.json fallback, and corrupt State_v9 validation.
 */

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/utils/BufferRecoveryJournal.hpp"
#include "../../src/core/utils/SafeFileLoader.hpp"

using gridlock::core::ConfigManager;
using gridlock::core::utils::BufferRecoveryEntry;
using gridlock::core::utils::BufferRecoveryJournal;

class TestStateRecovery : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
    }

    void testUnsavedBufferCrashRecoveryAndPurge() {
        QTemporaryDir journalDir;
        QTemporaryDir wsDir;
        QVERIFY(journalDir.isValid());
        QVERIFY(wsDir.isValid());

        const QString targetFile = wsDir.filePath(QStringLiteral("solver.cpp"));
        const QString unsavedText = QStringLiteral("int main() {\n  // unsaved crash edit\n  return 42;\n}\n");

        // Session 1: mark active, record dirty buffer snapshot, and simulate SIGKILL (no markCleanShutdown).
        {
            BufferRecoveryJournal session1(journalDir.path());
            QVERIFY(session1.markSessionActive());
            QVERIFY(session1.hasUncleanShutdownMarker());

            BufferRecoveryEntry entry;
            entry.workspaceRoot = wsDir.path();
            entry.originalPath = targetFile;
            entry.utf8Content = unsavedText;
            entry.cursorLine = 3;
            entry.cursorColumn = 9;
            QVERIFY(session1.recordSnapshot(entry));

            // Verify 0600 permissions on stored journal snapshot files.
            const QFileInfoList files = QDir(journalDir.path()).entryInfoList(
                {QStringLiteral("*.journal.json")}, QDir::Files);
            QCOMPARE(files.size(), 1);
            const QFileDevice::Permissions perms = files.first().permissions();
            QVERIFY((perms & QFileDevice::ReadGroup) == 0);
            QVERIFY((perms & QFileDevice::WriteGroup) == 0);
            QVERIFY((perms & QFileDevice::ReadOther) == 0);
            QVERIFY((perms & QFileDevice::WriteOther) == 0);
        }

        // Session 2: starts up after SIGKILL, detects unclean marker and recovers exact modified text & cursor.
        {
            BufferRecoveryJournal session2(journalDir.path());
            QVERIFY(session2.hasUncleanShutdownMarker());
            const auto recovered = session2.pendingSnapshots(wsDir.path());
            QCOMPARE(recovered.size(), 1);
            QCOMPARE(recovered.first().originalPath, targetFile);
            QCOMPARE(recovered.first().utf8Content, unsavedText);
            QCOMPARE(recovered.first().cursorLine, 3);
            QCOMPARE(recovered.first().cursorColumn, 9);
            QVERIFY(!recovered.first().utcTimestamp.isEmpty());

            // Clearing snapshot after user saves or discards removes the journal entry.
            QVERIFY(session2.clearSnapshot(wsDir.path(), targetFile));
            QVERIFY(session2.pendingSnapshots(wsDir.path()).isEmpty());

            // Clean shutdown removes the unclean session marker.
            session2.markCleanShutdown();
            QVERIFY(!session2.hasUncleanShutdownMarker());
        }
    }

    void testCorruptedAndTruncatedConfigTomlResilience() {
        QTemporaryDir cfgDir;
        QVERIFY(cfgDir.isValid());
        const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
        qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

        auto writeConfig = [&](const QByteArray& bytes) {
            QFile f(cfgDir.filePath(QStringLiteral("config.toml")));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(f.write(bytes), bytes.size());
            f.close();
        };

        // 1. Truncated / broken TOML syntax falls back cleanly to defaults without crashing.
        writeConfig(QByteArrayLiteral("[global]\nclangd_path = \"/unterminated\n[debugger\n"));
        ConfigManager::instance().loadConfig();
        QCOMPARE(ConfigManager::instance().globalClangdPath(), QStringLiteral("clangd"));
        QVERIFY(ConfigManager::instance().debuggerSettings().defaultRanks >= 1);

        // 2. Zero-byte config.toml falls back cleanly to defaults.
        writeConfig(QByteArray());
        ConfigManager::instance().loadConfig();
        QCOMPARE(ConfigManager::instance().globalGdbPath(), QStringLiteral("gdb"));
        QVERIFY(ConfigManager::instance().debuggerSettings().defaultRanks >= 1);

        // 3. NUL bytes inside config.toml are rejected cleanly without throwing.
        writeConfig(QByteArray("[global]\0gdb_path = \"bad\"\n", 26));
        ConfigManager::instance().loadConfig();
        QCOMPARE(ConfigManager::instance().globalGdbPath(), QStringLiteral("gdb"));

        // 4. Valid sibling keys survive while wrong-type / negative numeric values fall back to safe defaults.
        writeConfig(QByteArrayLiteral(
            "schema_version = 1\n"
            "[lsp]\n"
            "clangd_path = \"/opt/llvm/bin/clangd\"\n"
            "[debugger]\n"
            "default_ranks = -7\n"
            "[ui]\n"
            "ui_font_size = \"not_a_number\"\n"));
        ConfigManager::instance().loadConfig();
        QCOMPARE(ConfigManager::instance().globalClangdPath(), QStringLiteral("/opt/llvm/bin/clangd"));
        QVERIFY(ConfigManager::instance().debuggerSettings().defaultRanks >= 1);

        if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
        ConfigManager::instance().loadConfig();
    }

    void testCorruptedSessionStateAndCompileCommandsFallback() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        // 1. Corrupted / truncated State_v9 layout blobs are rejected cleanly by validator.
        QVERIFY(!BufferRecoveryJournal::isPlausibleQtStateBlob(QByteArray()));
        QVERIFY(!BufferRecoveryJournal::isPlausibleQtStateBlob(QByteArrayLiteral("truncated")));
        QVERIFY(!BufferRecoveryJournal::isPlausibleQtStateBlob(QByteArray("\xDE\xAD\xBE\xEF\x00\x01\x02\x03\x04\x05", 10)));
        QVERIFY(!BufferRecoveryJournal::isPlausibleQtStateBlob(QByteArray(2 * 1024 * 1024, 'A')));

        // 2. Malformed / truncated / non-array compile_commands.json falls back cleanly to empty list.
        auto writeJson = [&](const QString& name, const QByteArray& bytes) -> QString {
            const QString path = tmpDir.filePath(name);
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return {};
            if (f.write(bytes) != bytes.size()) return {};
            f.close();
            return path;
        };

        QString warn;
        const auto badJson = BufferRecoveryJournal::parseCompileCommandsJson(
            writeJson(QStringLiteral("truncated.json"), QByteArrayLiteral("[{\"directory\": \"/tmp\", \"file\":")),
            &warn);
        QVERIFY(badJson.isEmpty());
        QVERIFY(!warn.isEmpty());

        warn.clear();
        const auto nonArray = BufferRecoveryJournal::parseCompileCommandsJson(
            writeJson(QStringLiteral("obj.json"), QByteArrayLiteral("{\"directory\": \"/tmp\"}")),
            &warn);
        QVERIFY(nonArray.isEmpty());
        QVERIFY(!warn.isEmpty());

        // Entries missing required `directory` or `file` keys are filtered out while valid entries survive.
        warn.clear();
        const auto partial = BufferRecoveryJournal::parseCompileCommandsJson(
            writeJson(QStringLiteral("partial.json"),
                      QByteArrayLiteral("[{\"directory\":\"/tmp\"},{\"file\":\"a.cpp\"},"
                                        "{\"directory\":\"/ws\",\"file\":\"/ws/main.cpp\",\"command\":\"g++ -O2 main.cpp\"}]")),
            &warn);
        QCOMPARE(partial.size(), 1);
        QCOMPARE(partial.first().directory, QStringLiteral("/ws"));
        QCOMPARE(partial.first().file, QStringLiteral("/ws/main.cpp"));
    }

    void testJournalIdTraversalVersionAndSafeFileOverflowProbe() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        BufferRecoveryJournal journal(tmpDir.path());

        // 1. Traversal / path separator characters in journalId must be rejected cleanly.
        for (const QString& badId : {QStringLiteral("../escape"), QStringLiteral("sub/dir"),
                                     QStringLiteral("a\\b"), QStringLiteral("bad.id")}) {
            BufferRecoveryEntry badEntry;
            badEntry.journalId = badId;
            badEntry.originalPath = QStringLiteral("/ws/a.cpp");
            badEntry.utf8Content = QStringLiteral("hello");
            QString err;
            QVERIFY(!journal.recordSnapshot(badEntry, &err));
            QVERIFY(!err.isEmpty());
        }

        // 2. Mismatched format version or invalid journalId in on-disk JSON is ignored by pendingSnapshots().
        const QString wrongVerPath = QDir(tmpDir.path()).filePath(QStringLiteral("abc123.journal.json"));
        {
            QFile f(wrongVerPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({"version":999,"journalId":"abc123","originalPath":"/ws/a.cpp","utf8Content":"x"})");
            f.close();
        }
        const QString badIdJsonPath = QDir(tmpDir.path()).filePath(QStringLiteral("def456.journal.json"));
        {
            QFile f(badIdJsonPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({"version":1,"journalId":"../bad","originalPath":"/ws/b.cpp","utf8Content":"y"})");
            f.close();
        }
        QVERIFY(journal.pendingSnapshots().isEmpty());

        // 3. SafeFileLoader 1-byte overflow probe detects files exceeding maxBytes even when st_size == 0 (/proc/self/stat).
        if (QFileInfo::exists(QStringLiteral("/proc/self/stat"))) {
            gridlock::core::utils::SafeFileLoadOptions strictOpts;
            strictOpts.maxBytes = 4;
            strictOpts.allowTruncatedPreview = false;
            const auto strictRes =
                gridlock::core::utils::SafeFileLoader::inspectAndRead(QStringLiteral("/proc/self/stat"), strictOpts);
            QCOMPARE(strictRes.status, gridlock::core::utils::SafeFileStatus::FileTooLarge);

            gridlock::core::utils::SafeFileLoadOptions previewOpts;
            previewOpts.maxBytes = 4;
            previewOpts.allowTruncatedPreview = true;
            const auto previewRes =
                gridlock::core::utils::SafeFileLoader::inspectAndRead(QStringLiteral("/proc/self/stat"), previewOpts);
            QVERIFY(previewRes.isOk());
            QVERIFY(previewRes.truncated);
            QCOMPARE(previewRes.rawBytes.size(), 4);
        }
    }
};

QTEST_GUILESS_MAIN(TestStateRecovery)
#include "test_state_recovery.moc"
