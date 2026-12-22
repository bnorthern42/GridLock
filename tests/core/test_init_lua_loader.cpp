/// @file test_init_lua_loader.cpp
/// @brief Unit tests for global `<config_dir>/init.lua` loading, sandbox safety, watchdog, and `--no-init-lua`.

#include "core/config/InitLuaLoader.hpp"
#include "core/editor/SnippetRegistry.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/utils/CliParser.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using gridlock::core::ConfigManager;
using gridlock::core::config::InitLuaHostHooks;
using gridlock::core::config::InitLuaLoader;
using gridlock::core::editor::SnippetRegistry;
using gridlock::core::utils::CliParser;

namespace {

bool writeTextFile(const QString& path, const QString& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
  f.write(content.toUtf8());
  f.close();
  return true;
}

class ScopedConfigDir {
 public:
  explicit ScopedConfigDir(const QString& dir)
      : m_prev(ConfigManager::s_configDirOverride()),
        m_prevWorkspace(ConfigManager::instance().workspacePath()) {
    ConfigManager::setConfigDirectoryOverride(dir);
    ConfigManager::instance().setWorkspace(dir);
    ConfigManager::instance().loadConfig();
  }
  ~ScopedConfigDir() {
    SnippetRegistry::clearExtraSnippetPaths();
    ConfigManager::setConfigDirectoryOverride(m_prev);
    ConfigManager::instance().setWorkspace(m_prevWorkspace);
    ConfigManager::instance().loadConfig();
  }

 private:
  QString m_prev;
  QString m_prevWorkspace;
};

}  // namespace

class TestInitLuaLoader : public QObject {
  Q_OBJECT

 private slots:
  void testMissingInitLuaIsNoOp() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    ScopedConfigDir guard(tmp.path());

    const auto report = InitLuaLoader::instance().loadFromDirectory(tmp.path());
    QVERIFY(!report.found);
    QVERIFY(report.ok);
    QVERIFY(!report.skipped);
    QVERIFY(!report.timedOut);
    QVERIFY(report.warnings.isEmpty());
    QVERIFY(!QFileInfo::exists(QDir(tmp.path()).filePath(QStringLiteral("init.lua"))));
  }

  void testValidInitLuaDistributionApiAndRequire() {
#if !defined(GRIDLOCK_HAS_LUA) || !GRIDLOCK_HAS_LUA
    QSKIP("Lua runtime disabled in this build");
#endif
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    ScopedConfigDir guard(tmp.path());

    QVERIFY(writeTextFile(
        QDir(tmp.path()).filePath(QStringLiteral("lua/submod.lua")),
        QStringLiteral(
            "local M = {}\n"
            "M.edge = 108\n"
            "M.theme = 'tokyo_night'\n"
            "return M\n")));

    QVERIFY(writeTextFile(
        QDir(tmp.path()).filePath(QStringLiteral("snippets/distro.toml")),
        QStringLiteral(
            "[pack]\n"
            "slug = \"distro_hpc\"\n"
            "title = \"Distro HPC\"\n\n"
            "[[snippet]]\n"
            "prefix = \"distrompi\"\n"
            "name = \"Distro MPI Init\"\n"
            "language = \"cpp\"\n"
            "body = '''\nMPI_Init(&argc, &argv);\n'''\n")));

    QVERIFY(writeTextFile(
        QDir(tmp.path()).filePath(QStringLiteral("init.lua")),
        QStringLiteral(
            "local sub = require('submod')\n"
            "assert(type(gridlock.config_dir) == 'string' and #gridlock.config_dir > 0)\n"
            "assert(os == nil and io == nil and debug == nil and dofile == nil and loadfile == nil)\n"
            "local ro_ok = pcall(function() gridlock.config_dir = '/tmp/bad' end)\n"
            "assert(not ro_ok, 'gridlock.config_dir must be read-only')\n"
            "gridlock.set('editor.edge_column', sub.edge)\n"
            "gridlock.settings({\n"
            "  editor = {\n"
            "    show_edge_column_shadow = true,\n"
            "    edge_column_line_color = '#445566',\n"
            "    lsp_completion_min_chars = 4,\n"
            "  },\n"
            "  behavior = { confirm_quit = false },\n"
            "})\n"
            "gridlock.theme(sub.theme)\n"
            "gridlock.snippets('snippets/distro.toml')\n"
            "gridlock.keymap('leader', '<leader> r c', 'actionReloadInitLua')\n"
            "gridlock.keymap('leader', '<leader> r c', 'actionPreferences')\n"
            "gridlock.plugin('com.example.disabled_distro_plugin', { enabled = false })\n"
            "gridlock.plugin('plugins/missing_distro.so')\n"
            "gridlock.log('info', 'distro ready from ' .. gridlock.config_dir)\n")));

    QString appliedTheme;
    QStringList hookLogs;
    InitLuaHostHooks hooks;
    hooks.applyTheme = [&appliedTheme](const QString& name, QString*) {
      appliedTheme = name;
      return true;
    };
    hooks.logMessage = [&hookLogs](const QString& level, const QString& msg) {
      hookLogs.append(level + QLatin1Char(':') + msg);
    };

    const auto report = InitLuaLoader::instance().loadFromDirectory(tmp.path(), hooks);
    QVERIFY2(report.ok, qPrintable(report.errorMessage));
    QVERIFY(report.found);
    QCOMPARE(appliedTheme, QStringLiteral("tokyo_night"));
    QCOMPARE(report.requestedTheme, QStringLiteral("tokyo_night"));
    QCOMPARE(ConfigManager::instance().themeName(), QStringLiteral("tokyo_night"));
    QCOMPARE(ConfigManager::instance().edgeColumn(), 108);
    QCOMPARE(ConfigManager::instance().edgeColumnLineColor(), QStringLiteral("#445566"));
    QCOMPARE(ConfigManager::instance().lspCompletionMinChars(), 4);
    QCOMPARE(ConfigManager::instance().confirmQuitEnabled(), false);
    QCOMPARE(ConfigManager::instance().isPluginGloballyEnabled(
                 QStringLiteral("com.example.disabled_distro_plugin")),
             false);

    // Snippet file registered and resolvable via SnippetRegistry
    QCOMPARE(report.registeredSnippetPaths.size(), 1);
    const auto snippets = SnippetRegistry::allResolvedSnippets();
    bool foundDistroSnippet = false;
    for (const auto& sn : snippets) {
      if (sn.prefix == QLatin1String("distrompi")) {
        foundDistroSnippet = true;
        break;
      }
    }
    QVERIFY(foundDistroSnippet);

    // Keymaps recorded and conflict warning emitted
    QCOMPARE(report.keymapRequests.size(), 2);
    QVERIFY(report.warnings.join(QLatin1Char('\n')).contains(QStringLiteral("Keymap conflict")));
    // Missing plugin path produced a graceful warning
    QVERIFY(report.warnings.join(QLatin1Char('\n')).contains(QStringLiteral("missing_distro.so")));
    QVERIFY(!hookLogs.isEmpty());
  }

  void testSyntaxAndRuntimeErrorsLeaveLoaderHealthy() {
#if !defined(GRIDLOCK_HAS_LUA) || !GRIDLOCK_HAS_LUA
    QSKIP("Lua runtime disabled in this build");
#endif
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    ScopedConfigDir guard(tmp.path());

    const QString initPath = QDir(tmp.path()).filePath(QStringLiteral("init.lua"));
    QVERIFY(writeTextFile(initPath, QStringLiteral("function broken( end\n")));
    const auto syntaxRep = InitLuaLoader::instance().loadFromDirectory(tmp.path());
    QVERIFY(syntaxRep.found);
    QVERIFY(!syntaxRep.ok);
    QVERIFY(!syntaxRep.errorMessage.isEmpty());

    QVERIFY(writeTextFile(
        initPath,
        QStringLiteral("local function inner() error('boom_init_runtime') end\ninner()\n")));
    const auto runtimeRep = InitLuaLoader::instance().loadFromDirectory(tmp.path());
    QVERIFY(runtimeRep.found);
    QVERIFY(!runtimeRep.ok);
    QVERIFY(runtimeRep.errorMessage.contains(QStringLiteral("boom_init_runtime")));
    QVERIFY(runtimeRep.errorMessage.contains(QStringLiteral("stack traceback")));

    // Subsequent valid reload recovers cleanly
    QVERIFY(writeTextFile(initPath, QStringLiteral("gridlock.set('editor.edge_column', 96)\n")));
    const auto okRep = InitLuaLoader::instance().loadFromDirectory(tmp.path());
    QVERIFY2(okRep.ok, qPrintable(okRep.errorMessage));
    QCOMPARE(ConfigManager::instance().edgeColumn(), 96);
  }

  void testInfiniteLoopWatchdogAborts() {
#if !defined(GRIDLOCK_HAS_LUA) || !GRIDLOCK_HAS_LUA
    QSKIP("Lua runtime disabled in this build");
#endif
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    ScopedConfigDir guard(tmp.path());

    const QString initPath = QDir(tmp.path()).filePath(QStringLiteral("init.lua"));
    QVERIFY(writeTextFile(initPath, QStringLiteral("while true do end\n")));

    QElapsedTimer elapsed;
    elapsed.start();
    const auto report =
        InitLuaLoader::instance().loadFromDirectory(tmp.path(), {}, /*timeoutMs=*/300, /*maxInstructions=*/200'000);
    QVERIFY(elapsed.elapsed() < 3000);
    QVERIFY(report.found);
    QVERIFY(!report.ok);
    QVERIFY(report.timedOut);
    QVERIFY(report.errorMessage.contains(QStringLiteral("watchdog"), Qt::CaseInsensitive));
  }

  void testUnknownKeyAndBadTypeWarnWithoutCorruptingValidSettings() {
#if !defined(GRIDLOCK_HAS_LUA) || !GRIDLOCK_HAS_LUA
    QSKIP("Lua runtime disabled in this build");
#endif
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    ScopedConfigDir guard(tmp.path());

    const QString initPath = QDir(tmp.path()).filePath(QStringLiteral("init.lua"));
    QVERIFY(writeTextFile(
        initPath,
        QStringLiteral(
            "gridlock.set('editor.edge_column', 104)\n"
            "gridlock.set('editor.lsp_completion_min_chars', 5)\n"
            "gridlock.set('unknown.bogus_key', 999)\n"
            "gridlock.set('editor.edge_column', 'not_an_int')\n"
            "gridlock.set('editor.show_edge_column', 12345)\n")));

    const auto report = InitLuaLoader::instance().loadFromDirectory(tmp.path());
    QVERIFY2(report.ok, qPrintable(report.errorMessage));
    QVERIFY(report.warnings.size() >= 3);
    QCOMPARE(ConfigManager::instance().edgeColumn(), 104);
    QCOMPARE(ConfigManager::instance().lspCompletionMinChars(), 5);
  }

  void testNoInitLuaFlagSkipsLoading() {
    CliParser parser;
    QVERIFY(parser.parse({QStringLiteral("gridlock"), QStringLiteral("--no-init-lua")}));
    QVERIFY(parser.isNoInitLua());
    QVERIFY(parser.options().noInitLua);

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    ScopedConfigDir guard(tmp.path());

    ConfigManager::instance().setEdgeColumn(84);
    const QString initPath = QDir(tmp.path()).filePath(QStringLiteral("init.lua"));
    QVERIFY(writeTextFile(initPath, QStringLiteral("gridlock.set('editor.edge_column', 132)\n")));

    const auto report = InitLuaLoader::instance().markSkipped(tmp.path());
    QVERIFY(report.found);
    QVERIFY(report.skipped);
    QVERIFY(report.ok);
    QCOMPARE(ConfigManager::instance().edgeColumn(), 84);
  }
};

QTEST_MAIN(TestInitLuaLoader)
#include "test_init_lua_loader.moc"
