/**
 * @file test_lua_file_color_highlight.cpp
 * @brief Headless tests for Lua `gl.colors.*` bindings exposing FileColorHighlightService
 *        (is_enabled, get, set, clear, reset_all, list, on_changed, off_changed, validation,
 *        no-project safety, and clean callback teardown on plugin unload).
 */

#include "core/FileColorHighlightService.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#ifndef GRIDLOCK_LUA_PLUGIN_SO
#define GRIDLOCK_LUA_PLUGIN_SO ""
#endif

namespace {

struct ScopedEnvGuard {
  QByteArray key;
  QByteArray prev;
  bool hadPrev = false;

  ScopedEnvGuard(const char* k, const QByteArray& val) : key(k) {
    hadPrev = qEnvironmentVariableIsSet(k);
    if (hadPrev) prev = qgetenv(k);
    qputenv(k, val);
  }
  ~ScopedEnvGuard() {
    if (hadPrev) qputenv(key.constData(), prev);
    else qunsetenv(key.constData());
  }
};

bool writeTextFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

}  // namespace

class TestLuaFileColorHighlight final : public QObject {
  Q_OBJECT

 private slots:
  void testRoundTripInheritanceValidationAndToggle() {
    if (QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty()) QSKIP("libgridlock_lua.so not built");

    QTemporaryDir cfgDir;
    QTemporaryDir projectDir;
    QVERIFY(cfgDir.isValid() && projectDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& svc = gridlock::core::FileColorHighlightService::instance();
    svc.reloadEnabledFromSettings();
    svc.setEnabled(false, true);
    svc.setProjectRoot(projectDir.path());
    auto cleanupSvc = qScopeGuard([&]() {
      svc.resetAll(false);
      svc.setProjectRoot(QString());
      svc.setEnabled(false, true);
    });

    const QByteArray script =
        "assert(type(gl.colors) == 'table', 'gl.colors table must exist')\n"
        "assert(gl.colors.is_enabled() == false, 'is_enabled must default to false')\n"
        "assert(not pcall(function() gl.colors.set() end), 'missing args must error')\n"
        "assert(not pcall(function() gl.colors.set('', '#abcdef') end), 'empty path must error')\n"
        "assert(not pcall(function() gl.colors.set('../escape.cpp', '#abcdef') end), 'parent traversal must error')\n"
        "assert(not pcall(function() gl.colors.set('src/main.cpp', 'not-a-color') end), 'invalid color must error')\n"
        "assert(not pcall(function() gl.colors.set('src/main.cpp', '') end), 'empty color must error')\n"
        "assert(not pcall(function() gl.colors.get('') end), 'empty get path must error')\n"
        "assert(not pcall(function() gl.colors.clear('') end), 'empty clear path must error')\n"
        "assert(not pcall(function() gl.colors.on_changed('bad') end), 'non-function callback must error')\n"
        "assert(gl.colors.get('src/main.cpp') == nil, 'unhighlighted path must return nil')\n"
        "assert(gl.colors.set('src', '#abcdef') == true, 'folder set must succeed')\n"
        "assert(gl.colors.get('src/sub/a.cpp') == '#abcdef', 'child must inherit folder color')\n"
        "assert(gl.colors.set('src/sub/a.cpp', '#ef4444') == true, 'file set must succeed')\n"
        "assert(gl.colors.get('src/sub/a.cpp') == '#ef4444', 'exact file must override folder')\n"
        "local listed = gl.colors.list()\n"
        "assert(type(listed) == 'table', 'list must return table')\n"
        "assert(listed['src'] == '#abcdef', 'list must contain folder rule')\n"
        "assert(listed['src/sub/a.cpp'] == '#ef4444', 'list must contain file rule')\n"
        "assert(gl.colors.clear('src/sub/a.cpp') == true, 'clear must remove exact rule')\n"
        "assert(gl.colors.get('src/sub/a.cpp') == '#abcdef', 'clearing file must fall back to parent folder')\n"
        "assert(gl.colors.reset_all() == true, 'reset_all must succeed')\n"
        "assert(gl.colors.get('src') == nil, 'reset_all must clear folder rule')\n"
        "assert(next(gl.colors.list()) == nil, 'list must be empty after reset_all')\n"
        "gl.ui.set_status_segment('lua_colors_crud', 'PASS')\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), script));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));

    auto* uiReg = mgr.hostBridge()->uiRegistry();
    QVERIFY(uiReg->statusSegment(QStringLiteral("lua_colors_crud")).has_value());
    QCOMPARE(uiReg->statusSegment(QStringLiteral("lua_colors_crud"))->text, QStringLiteral("PASS"));
    mgr.unloadAll();

    // Verify is_enabled() reflects master toggle when enabled in Preferences/service.
    svc.setEnabled(true, true);
    const QByteArray enabledScript =
        "assert(gl.colors.is_enabled() == true, 'is_enabled must reflect enabled service state')\n"
        "gl.ui.set_status_segment('lua_colors_enabled', 'TRUE')\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), enabledScript));
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    QVERIFY(uiReg->statusSegment(QStringLiteral("lua_colors_enabled")).has_value());
    QCOMPARE(uiReg->statusSegment(QStringLiteral("lua_colors_enabled"))->text, QStringLiteral("TRUE"));
    mgr.unloadAll();
  }

  void testNoProjectOpenReturnsCleanErrorsWithoutCrashing() {
    if (QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty()) QSKIP("libgridlock_lua.so not built");

    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& svc = gridlock::core::FileColorHighlightService::instance();
    svc.setProjectRoot(QString());

    const QByteArray script =
        "local c, err1 = gl.colors.get('src/main.cpp')\n"
        "assert(c == nil and type(err1) == 'string' and #err1 > 0, 'get without project must return nil, err')\n"
        "local ok2, err2 = gl.colors.set('src/main.cpp', '#abcdef')\n"
        "assert(ok2 == false and type(err2) == 'string' and #err2 > 0, 'set without project must return false, err')\n"
        "local ok3, err3 = gl.colors.clear('src/main.cpp')\n"
        "assert(ok3 == false and type(err3) == 'string' and #err3 > 0, 'clear without project must return false, err')\n"
        "local ok4, err4 = gl.colors.reset_all()\n"
        "assert(ok4 == false and type(err4) == 'string' and #err4 > 0, 'reset_all without project must return false, err')\n"
        "local tbl, err5 = gl.colors.list()\n"
        "assert(tbl == nil and type(err5) == 'string' and #err5 > 0, 'list without project must return nil, err')\n"
        "gl.ui.set_status_segment('lua_colors_noproject', 'SAFE')\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), script));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));

    auto* uiReg = mgr.hostBridge()->uiRegistry();
    QVERIFY(uiReg->statusSegment(QStringLiteral("lua_colors_noproject")).has_value());
    QCOMPARE(uiReg->statusSegment(QStringLiteral("lua_colors_noproject"))->text, QStringLiteral("SAFE"));
    mgr.unloadAll();
  }

  void testOnChangedCallbackAndSafeUnloadCleanup() {
    if (QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty()) QSKIP("libgridlock_lua.so not built");

    QTemporaryDir cfgDir;
    QTemporaryDir projectDir;
    QVERIFY(cfgDir.isValid() && projectDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& svc = gridlock::core::FileColorHighlightService::instance();
    svc.setEnabled(true, true);
    svc.setProjectRoot(projectDir.path());
    auto cleanupSvc = qScopeGuard([&]() {
      svc.resetAll(false);
      svc.setProjectRoot(QString());
      svc.setEnabled(false, true);
    });

    const QByteArray script =
        "local count = 0\n"
        "local tok = gl.colors.on_changed(function()\n"
        "  count = count + 1\n"
        "  gl.ui.set_status_segment('lua_colors_cb_count', tostring(count))\n"
        "end)\n"
        "assert(type(tok) == 'number' and tok > 0, 'on_changed must return a positive token')\n"
        "assert(gl.colors.set('src/kernel.cpp', '#abcdef') == true)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), script));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));

    auto* uiReg = mgr.hostBridge()->uiRegistry();
    QVERIFY(uiReg->statusSegment(QStringLiteral("lua_colors_cb_count")).has_value());
    QCOMPARE(uiReg->statusSegment(QStringLiteral("lua_colors_cb_count"))->text, QStringLiteral("1"));

    // Mutate from C++ and verify the Lua callback fires cleanly.
    svc.setColor(QStringLiteral("src/host.cpp"), QColor(16, 185, 129), true);
    QCOMPARE(uiReg->statusSegment(QStringLiteral("lua_colors_cb_count"))->text, QStringLiteral("2"));

    // Unload plugin and mutate colors from C++; must not crash or touch any freed Lua state.
    mgr.unloadAll();
    svc.setColor(QStringLiteral("src/after_unload.cpp"), QColor(244, 63, 94), true);
    svc.resetAll(true);
    QVERIFY(!uiReg->statusSegment(QStringLiteral("lua_colors_cb_count")).has_value());
  }
};

QTEST_MAIN(TestLuaFileColorHighlight)
#include "test_lua_file_color_highlight.moc"
