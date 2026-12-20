/**
 * @file test_lua_git_patch_email.cpp
 * @brief Headless tests for the Lua `gl.git.*` patch/email bindings
 *        (send_email_available, format_patch, apply_patch, am, send_email dry-run safety,
 *        argument validation, and safe plugin unload before async callback completion).
 */

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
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

bool runGitSync(const QString& dir, const QStringList& args) {
  QProcess p;
  p.setWorkingDirectory(dir);
  p.start(QStringLiteral("git"), args);
  return p.waitForFinished(10000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

bool initTwoCommitRepo(const QString& dir) {
  if (!runGitSync(dir, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")})) {
    if (!runGitSync(dir, {QStringLiteral("init")})) return false;
    (void)runGitSync(dir, {QStringLiteral("checkout"), QStringLiteral("-b"), QStringLiteral("main")});
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("lua@gridlock.local")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Lua Patch Tester")})) {
    return false;
  }
  if (!runGitSync(dir, {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")})) {
    return false;
  }
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral("item.txt")), "line1\n")) return false;
  if (!runGitSync(dir, {QStringLiteral("add"), QStringLiteral("item.txt")})) return false;
  if (!runGitSync(dir, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("base")})) return false;
  if (!writeTextFile(QDir(dir).filePath(QStringLiteral("item.txt")), "line1\nlua patch line\n")) return false;
  return runGitSync(dir, {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("add lua patch line")});
}

QString luaEscape(const QString& s) {
  QString out = s;
  out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
  out.replace(QLatin1Char('\''), QStringLiteral("\\'"));
  return out;
}

}  // namespace

class TestLuaGitPatchEmail final : public QObject {
  Q_OBJECT

 private slots:
  void testAvailabilityFormatApplyDryRunAndValidation() {
    if (QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty()) QSKIP("libgridlock_lua.so not built");
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) QSKIP("git not available");

    QTemporaryDir cfgDir;
    QTemporaryDir srcRepo;
    QTemporaryDir dstRepo;
    QTemporaryDir patchOut;
    QVERIFY(cfgDir.isValid() && srcRepo.isValid() && dstRepo.isValid() && patchOut.isValid());
    QVERIFY(initTwoCommitRepo(srcRepo.path()));
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("clone"), srcRepo.path(), QStringLiteral(".")}));
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("dst@gridlock.local")}));
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Dst")}));
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));
    QVERIFY(runGitSync(dstRepo.path(), {QStringLiteral("reset"), QStringLiteral("--hard"), QStringLiteral("HEAD~1")}));

    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(srcRepo.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QString script = QStringLiteral(
        "assert(type(gl.git) == 'table', 'gl.git table must exist')\n"
        "assert(type(gl.git.send_email_available()) == 'boolean', 'send_email_available must return boolean')\n"
        "assert(gl.git.gc == nil and gl.git.fsck == nil, 'unrelated git admin services must not be exposed')\n"
        "-- Invalid arguments must raise clear Lua errors.\n"
        "local bad1 = pcall(function() gl.git.format_patch('not-a-table', function() end) end)\n"
        "local bad2 = pcall(function() gl.git.format_patch({ repo_root = '%1' }, function() end) end)\n"
        "local bad3 = pcall(function() gl.git.apply_patch({ repo_root = '%1' }, 'not-a-fn') end)\n"
        "local bad4 = pcall(function() gl.git.am({ repo_root = '%1', action = 'bogus' }, function() end) end)\n"
        "local bad5 = pcall(function() gl.git.send_email({ repo_root = '%1' }, function() end) end)\n"
        "assert(not bad1 and not bad2 and not bad3 and not bad4 and not bad5, 'invalid args must fail')\n"
        "gl.ui.set_status_segment('lua_git_validation', 'PASS')\n"
        "\n"
        "gl.git.format_patch({\n"
        "  repo_root = '%1',\n"
        "  range = '-1',\n"
        "  out_dir = '%2',\n"
        "  subject_prefix = 'LUA PATCH',\n"
        "}, function(ok, res)\n"
        "  if not ok or type(res.files) ~= 'table' or #res.files < 1 then\n"
        "    gl.ui.set_status_segment('lua_git_flow', 'FORMAT_FAIL:' .. tostring(res.error))\n"
        "    return\n"
        "  end\n"
        "  local patchPath = res.files[1]\n"
        "  gl.git.apply_patch({\n"
        "    repo_root = '%3',\n"
        "    patch_path = patchPath,\n"
        "    check_only = true,\n"
        "  }, function(aok, ares)\n"
        "    if not aok then\n"
        "      gl.ui.set_status_segment('lua_git_flow', 'APPLY_FAIL:' .. tostring(ares.error))\n"
        "      return\n"
        "    end\n"
        "    -- Omitted dry_run MUST default to dry_run = true.\n"
        "    gl.git.send_email({\n"
        "      repo_root = '%1',\n"
        "      patches = { patchPath },\n"
        "      to = { 'reviewer@example.org' },\n"
        "    }, function(_, dryRes)\n"
        "      if dryRes.dry_run ~= true then\n"
        "        gl.ui.set_status_segment('lua_git_flow', 'DRYRUN_DEFAULT_FAIL')\n"
        "        return\n"
        "      end\n"
        "      -- Explicit dry_run = false in headless mode MUST be refused cleanly.\n"
        "      gl.git.send_email({\n"
        "        repo_root = '%1',\n"
        "        patches = { patchPath },\n"
        "        to = { 'reviewer@example.org' },\n"
        "        dry_run = false,\n"
        "      }, function(liveOk, liveRes)\n"
        "        if liveOk or liveRes.dry_run ~= false or type(liveRes.error) ~= 'string' then\n"
        "          gl.ui.set_status_segment('lua_git_flow', 'LIVE_REFUSE_FAIL')\n"
        "          return\n"
        "        end\n"
        "        -- Apply mailbox with git am.\n"
        "        gl.git.am({\n"
        "          repo_root = '%3',\n"
        "          patch_paths = { patchPath },\n"
        "          three_way = true,\n"
        "          sign_off = true,\n"
        "        }, function(amOk, amRes)\n"
        "          if amOk then\n"
        "            gl.ui.set_status_segment('lua_git_flow', 'ALL_OK')\n"
        "          else\n"
        "            gl.ui.set_status_segment('lua_git_flow', 'AM_FAIL:' .. tostring(amRes.error))\n"
        "          end\n"
        "        end)\n"
        "      end)\n"
        "    end)\n"
        "  end)\n"
        "end)\n")
                               .arg(luaEscape(srcRepo.path()), luaEscape(patchOut.path()),
                                    luaEscape(dstRepo.path()));

    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), script.toUtf8()));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));

    auto* uiReg = mgr.hostBridge()->uiRegistry();
    QVERIFY(uiReg->statusSegment(QStringLiteral("lua_git_validation")).has_value());
    QCOMPARE(uiReg->statusSegment(QStringLiteral("lua_git_validation"))->text, QStringLiteral("PASS"));

    QTRY_VERIFY_WITH_TIMEOUT(uiReg->statusSegment(QStringLiteral("lua_git_flow")).has_value(), 10000);
    QCOMPARE(uiReg->statusSegment(QStringLiteral("lua_git_flow"))->text, QStringLiteral("ALL_OK"));
    mgr.unloadAll();
  }

  void testUnloadBeforeAsyncCallbackDoesNotCrash() {
    if (QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty()) QSKIP("libgridlock_lua.so not built");
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) QSKIP("git not available");

    QTemporaryDir cfgDir;
    QTemporaryDir srcRepo;
    QTemporaryDir patchOut;
    QVERIFY(cfgDir.isValid() && srcRepo.isValid() && patchOut.isValid());
    QVERIFY(initTwoCommitRepo(srcRepo.path()));

    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(srcRepo.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QString script = QStringLiteral(
        "gl.git.format_patch({\n"
        "  repo_root = '%1',\n"
        "  range = '-1',\n"
        "  out_dir = '%2',\n"
        "}, function()\n"
        "  gl.ui.set_status_segment('dangling_cb', 'MUST_NOT_FIRE')\n"
        "end)\n")
                               .arg(luaEscape(srcRepo.path()), luaEscape(patchOut.path()));
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), script.toUtf8()));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    // Unload immediately while the async git format-patch QProcess is still in flight.
    mgr.unloadAll();
    QTest::qWait(150);
    QVERIFY(!mgr.hostBridge()->uiRegistry()->statusSegment(QStringLiteral("dangling_cb")).has_value());
  }
};

QTEST_GUILESS_MAIN(TestLuaGitPatchEmail)
#include "test_lua_git_patch_email.moc"
