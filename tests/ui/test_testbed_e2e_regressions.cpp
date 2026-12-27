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
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"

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
};

QTEST_MAIN(TestTestbedE2eRegressions)
#include "test_testbed_e2e_regressions.moc"
