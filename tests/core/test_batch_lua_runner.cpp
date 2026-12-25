/// @file test_batch_lua_runner.cpp
/// @brief Unit and integration tests for `--batch-script` and `BatchLuaRunner`.

#include "cli/BatchLuaRunner.hpp"
#include "core/utils/CliParser.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cstdint>
#include <cstring>

using gridlock::cli::BatchLuaOptions;
using gridlock::cli::BatchLuaResult;
using gridlock::cli::BatchLuaRunner;
using gridlock::core::utils::CliParser;

namespace {

bool writeFile(const QString& path, const QString& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
  f.write(content.toUtf8());
  f.close();
  return true;
}

QString readFileText(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
  return QString::fromUtf8(f.readAll());
}

QString luaQuote(const QString& s) {
  QString out = s;
  out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
      .replace(QLatin1Char('"'), QStringLiteral("\\\""));
  return QLatin1Char('"') + out + QLatin1Char('"');
}

BatchLuaOptions makeCapturedOpts(const QString& scriptPath) {
  BatchLuaOptions opts;
  opts.scriptPath = scriptPath;
  opts.defaultTimeoutMs = 15000;
  opts.watchdogTimeoutMs = 3000;
  opts.stdoutSink = [](const QString&) {};
  opts.stderrSink = [](const QString&) {};
  return opts;
}

bool hasCompilerAndGdb(QString* outCompiler) {
  const QString gdb = QStandardPaths::findExecutable(QStringLiteral("gdb"));
  QString cc = QStandardPaths::findExecutable(QStringLiteral("gcc"));
  if (cc.isEmpty()) cc = QStandardPaths::findExecutable(QStringLiteral("clang"));
  if (outCompiler) *outCompiler = cc;
  return !gdb.isEmpty() && !cc.isEmpty();
}

}  // namespace

class TestBatchLuaRunner : public QObject {
  Q_OBJECT

 private slots:
  void testCliParserBatchScriptFlag() {
    CliParser parser;
    QVERIFY(parser.parse({QStringLiteral("gridlock"), QStringLiteral("--batch-script"),
                          QStringLiteral("script.lua"), QStringLiteral("--no-init-lua")}));
    QVERIFY(parser.isBatchScriptMode());
    QVERIFY(parser.isHeadless());
    QVERIFY(parser.isNoInitLua());
    QVERIFY(parser.batchScriptPath().endsWith(QStringLiteral("script.lua")));

    char arg0[] = "gridlock";
    char arg1[] = "--batch-script=demo.lua";
    char* argv[] = {arg0, arg1};
    QVERIFY(CliParser::shouldUseOffscreenPlatform(2, argv));

    CliParser badParser;
    QVERIFY(!badParser.parse({QStringLiteral("gridlock"), QStringLiteral("--batch-script"), QStringLiteral("   ")}));
  }

  void testMissingScriptAndSyntaxError() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    BatchLuaRunner runner;
    const auto missingRes = runner.run(makeCapturedOpts(QDir(tmp.path()).filePath(QStringLiteral("nope.lua"))));
    QVERIFY(!missingRes.ok);
    QVERIFY(missingRes.exitCode != 0);
    QVERIFY(missingRes.stderrText.contains(QStringLiteral("does not exist")));

#if !defined(GRIDLOCK_HAS_LUA) || !GRIDLOCK_HAS_LUA
    QSKIP("Lua runtime disabled in this build");
#endif
    const QString badPath = QDir(tmp.path()).filePath(QStringLiteral("syntax_err.lua"));
    QVERIFY(writeFile(badPath, QStringLiteral("local function broken( end\n")));
    const auto synRes = runner.run(makeCapturedOpts(badPath));
    QVERIFY(!synRes.ok);
    QVERIFY(synRes.exitCode != 0);
    QVERIFY(!synRes.stderrText.isEmpty());
  }

  void testBuildAndOutputHelpers() {
#if !defined(GRIDLOCK_HAS_LUA) || !GRIDLOCK_HAS_LUA
    QSKIP("Lua runtime disabled in this build");
#endif
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString outTxt = QDir(tmp.path()).filePath(QStringLiteral("out/log.txt"));
    const QString outJson = QDir(tmp.path()).filePath(QStringLiteral("out/data.json"));
    const QString outHtml = QDir(tmp.path()).filePath(QStringLiteral("out/report.html"));
    const QString scriptPath = QDir(tmp.path()).filePath(QStringLiteral("build_and_io.lua"));

    const QString script = QStringLiteral(
        "local ok_b = batch.build({\n"
        "  dir = %1,\n"
        "  command = 'echo hello_$TEST_BUILD_TAG && echo warn_msg >&2',\n"
        "  env = { TEST_BUILD_TAG = 'gridlock_ok' },\n"
        "})\n"
        "assert(ok_b.ok and ok_b.exit_code == 0, 'expected successful build')\n"
        "assert(ok_b.stdout:find('hello_gridlock_ok', 1, true), 'missing stdout')\n"
        "assert(ok_b.stderr:find('warn_msg', 1, true), 'missing stderr')\n"
        "\n"
        "local fail_b = batch.build({\n"
        "  dir = %1,\n"
        "  command = 'echo err_detail >&2; exit 7',\n"
        "})\n"
        "assert((not fail_b.ok) and fail_b.exit_code == 7, 'expected exit 7 failure')\n"
        "assert(fail_b.stderr:find('err_detail', 1, true), 'missing fail stderr')\n"
        "\n"
        "batch.print('line1', 123)\n"
        "batch.eprint('stderr_note')\n"
        "assert(batch.write_file(%2, 'first\\n'))\n"
        "assert(batch.append_file(%2, 'second\\n'))\n"
        "assert(batch.write_json(%3, { ok = true, count = 2, items = { 'a', 'b' } }))\n"
        "assert(batch.export_report(%4, 'html'))\n")
                               .arg(luaQuote(tmp.path()), luaQuote(outTxt),
                                    luaQuote(outJson), luaQuote(outHtml));
    QVERIFY(writeFile(scriptPath, script));

    BatchLuaRunner runner;
    const auto res = runner.run(makeCapturedOpts(scriptPath));
    QVERIFY2(res.ok, qPrintable(res.errorMessage + QLatin1Char('\n') + res.stderrText));
    QCOMPARE(res.exitCode, 0);
    QVERIFY(res.stdoutText.contains(QStringLiteral("line1\t123")));
    QVERIFY(res.stderrText.contains(QStringLiteral("stderr_note")));
    QCOMPARE(readFileText(outTxt), QStringLiteral("first\nsecond\n"));

    const QJsonDocument doc = QJsonDocument::fromJson(readFileText(outJson).toUtf8());
    QVERIFY(doc.isObject());
    QCOMPARE(doc.object().value(QStringLiteral("ok")).toBool(), true);
    QCOMPARE(doc.object().value(QStringLiteral("count")).toInt(), 2);
    QCOMPARE(doc.object().value(QStringLiteral("items")).toArray().size(), 2);
    QVERIFY(readFileText(outHtml).contains(QStringLiteral("GridLock Batch Report")));
  }

  void testWatchdogAbortsInfiniteLoop() {
#if !defined(GRIDLOCK_HAS_LUA) || !GRIDLOCK_HAS_LUA
    QSKIP("Lua runtime disabled in this build");
#endif
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString scriptPath = QDir(tmp.path()).filePath(QStringLiteral("spin.lua"));
    QVERIFY(writeFile(scriptPath, QStringLiteral("while true do end\n")));

    BatchLuaOptions opts = makeCapturedOpts(scriptPath);
    opts.watchdogTimeoutMs = 300;
    opts.maxInstructionsPerTurn = 200'000;

    QElapsedTimer timer;
    timer.start();
    BatchLuaRunner runner;
    const auto res = runner.run(opts);
    QVERIFY(timer.elapsed() < 3000);
    QVERIFY(!res.ok);
    QVERIFY(res.timedOut);
    QVERIFY(res.exitCode != 0);
    QVERIFY(res.errorMessage.contains(QStringLiteral("watchdog"), Qt::CaseInsensitive));
  }

  void testRestrictedStdlibBytecodeRejectionAndNestedPcallWatchdog() {
#if !defined(GRIDLOCK_HAS_LUA) || !GRIDLOCK_HAS_LUA
    QSKIP("Lua runtime disabled in this build");
#endif
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    // 1. Unsafe stdlib globals are nil, string.dump is stripped, and safe stdlib + batch.* work.
    const QString stdlibScript = QDir(tmp.path()).filePath(QStringLiteral("stdlib_check.lua"));
    QVERIFY(writeFile(
        stdlibScript,
        QStringLiteral(
            "for _, name in ipairs({'os','io','package','debug','require','dofile','loadfile',\n"
            "                       'load','loadstring','collectgarbage','getfenv','setfenv','jit','ffi'}) do\n"
            "  assert(_G[name] == nil, 'blocked global exposed in BatchLuaRunner: ' .. name)\n"
            "end\n"
            "assert(string.dump == nil and ('').dump == nil, 'string.dump must be blocked')\n"
            "assert(getmetatable('') == false, 'string metatable must be sealed')\n"
            "local t = { 'alpha', 'beta' }\n"
            "local joined = table.concat(t, ':')\n"
            "local val = math.floor(math.sqrt(81) + 0.5)\n"
            "batch.print(string.format('%s=%d', joined, val))\n")));

    BatchLuaRunner runner;
    const auto okRes = runner.run(makeCapturedOpts(stdlibScript));
    QVERIFY2(okRes.ok, qPrintable(okRes.errorMessage + QLatin1Char('\n') + okRes.stderrText));
    QCOMPARE(okRes.exitCode, 0);
    QVERIFY(okRes.stdoutText.contains(QStringLiteral("alpha:beta=9")));

    // 2. Binary bytecode chunks (\x1bLua / \x1bLJ) are rejected cleanly.
    const QString bcPath = QDir(tmp.path()).filePath(QStringLiteral("binary.luac"));
    {
      QFile f(bcPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("\x1bLua\x51\x00\x01\x04", 8);
    }
    const auto bcRes = runner.run(makeCapturedOpts(bcPath));
    QVERIFY(!bcRes.ok);
    QVERIFY(bcRes.exitCode != 0);
    QVERIFY(bcRes.errorMessage.contains(QStringLiteral("bytecode"), Qt::CaseInsensitive));

    // 3. Watchdog cannot be defeated by trapping errors inside nested pcall().
    const QString trappedSpinPath = QDir(tmp.path()).filePath(QStringLiteral("trapped_spin.lua"));
    QVERIFY(writeFile(trappedSpinPath, QStringLiteral("while true do pcall(function() while true do end end) end\n")));
    BatchLuaOptions spinOpts = makeCapturedOpts(trappedSpinPath);
    spinOpts.watchdogTimeoutMs = 300;
    spinOpts.maxInstructionsPerTurn = 150'000;
    const auto spinRes = runner.run(spinOpts);
    QVERIFY(!spinRes.ok);
    QVERIFY(spinRes.timedOut);
    QVERIFY(spinRes.errorMessage.contains(QStringLiteral("watchdog"), Qt::CaseInsensitive));
  }

  void testBreakpointInspectionStopExitAndCallbackError() {
#if !defined(GRIDLOCK_HAS_LUA) || !GRIDLOCK_HAS_LUA
    QSKIP("Lua runtime disabled in this build");
#endif
    QString cc;
    if (!hasCompilerAndGdb(&cc)) {
      QSKIP("gcc/clang or gdb not installed in test environment");
    }

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString srcPath = QDir(tmp.path()).filePath(QStringLiteral("target.c"));
    const QString binPath = QDir(tmp.path()).filePath(QStringLiteral("target_bin"));
    QVERIFY(writeFile(
        srcPath,
        QStringLiteral(
            "#include <stdio.h>\n"
            "int compute(int x) {\n"
            "  int doubled = x * 2;\n"
            "  return doubled + 7;\n"
            "}\n"
            "int main(void) {\n"
            "  int sum = 0;\n"
            "  for (int i = 1; i <= 4; ++i) {\n"
            "    sum += compute(i * 10);\n"
            "  }\n"
            "  printf(\"sum=%d\\n\", sum);\n"
            "  return 0;\n"
            "}\n")));

    // 1. Full build + breakpoint callback inspecting eval/locals/backtrace/registers/read_mem + JSON output
    const QString inspectJson = QDir(tmp.path()).filePath(QStringLiteral("inspect.json"));
    const QString inspectScript = QDir(tmp.path()).filePath(QStringLiteral("inspect.lua"));
    QVERIFY(writeFile(
        inspectScript,
        QStringLiteral(
            "local b = batch.build({\n"
            "  dir = %1,\n"
            "  command = %2,\n"
            "  args = { '-g', '-O0', %3, '-o', %4 },\n"
            "})\n"
            "assert(b.ok, 'compile failed: ' .. (b.stderr or ''))\n"
            "\n"
            "local captured = {}\n"
            "local l = batch.launch({ program = %4, ranks = 1, timeout_ms = 15000 })\n"
            "assert(l.ok, l.error)\n"
            "\n"
            "batch.on_break('compute', function(ctx)\n"
            "  local x_val, err = ctx:eval('x')\n"
            "  assert(x_val ~= nil, 'eval failed: ' .. tostring(err))\n"
            "  local locs = ctx:locals()\n"
            "  local bt = ctx:backtrace(8)\n"
            "  local regs = ctx:registers()\n"
            "  local reg_count = 0\n"
            "  for _ in pairs(regs) do reg_count = reg_count + 1 end\n"
            "  local addr_str = ctx:eval('&x')\n"
            "  local hex_addr = addr_str and addr_str:match('0x[0-9a-fA-F]+') or nil\n"
            "  local mem_len = 0\n"
            "  if hex_addr then\n"
            "    local bytes = ctx:read_mem(hex_addr, 4)\n"
            "    if bytes then mem_len = #bytes end\n"
            "  end\n"
            "  captured[#captured + 1] = {\n"
            "    rank = ctx.rank,\n"
            "    fn = ctx['function'],\n"
            "    x = x_val,\n"
            "    has_local_x = (locs['x'] ~= nil),\n"
            "    bt_len = #bt,\n"
            "    bt_top = bt[1] and bt[1]['function'] or '',\n"
            "    reg_count = reg_count,\n"
            "    mem_len = mem_len,\n"
            "  }\n"
            "  batch.print('hit', x_val)\n"
            "  return 'continue'\n"
            "end, { rank = 0 })\n"
            "\n"
            "local st = batch.run()\n"
            "assert(st.ok and st.exited, 'run failed: ' .. tostring(st.error))\n"
            "assert(batch.write_json(%5, { hits = captured }))\n")
            .arg(luaQuote(tmp.path()), luaQuote(cc), luaQuote(srcPath),
                 luaQuote(binPath), luaQuote(inspectJson))));

    BatchLuaRunner runner;
    const auto inspectRes = runner.run(makeCapturedOpts(inspectScript));
    QVERIFY2(inspectRes.ok, qPrintable(inspectRes.errorMessage + QLatin1Char('\n') + inspectRes.stderrText));
    QCOMPARE(inspectRes.exitCode, 0);

    const QJsonDocument doc = QJsonDocument::fromJson(readFileText(inspectJson).toUtf8());
    QVERIFY(doc.isObject());
    const QJsonArray hits = doc.object().value(QStringLiteral("hits")).toArray();
    QCOMPARE(hits.size(), 4);
    const QJsonObject firstHit = hits.at(0).toObject();
    QCOMPARE(firstHit.value(QStringLiteral("rank")).toInt(), 0);
    QCOMPARE(firstHit.value(QStringLiteral("x")).toString(), QStringLiteral("10"));
    QCOMPARE(firstHit.value(QStringLiteral("has_local_x")).toBool(), true);
    QVERIFY(firstHit.value(QStringLiteral("bt_len")).toInt() >= 2);
    QVERIFY(firstHit.value(QStringLiteral("bt_top")).toString().contains(QStringLiteral("compute")));
    QVERIFY(firstHit.value(QStringLiteral("reg_count")).toInt() > 0);
    QCOMPARE(firstHit.value(QStringLiteral("mem_len")).toInt(), 4);

    // 2. Returning "stop" halts cleanly after 2nd hit and tears down via batch.stop()
    const QString stopScript = QDir(tmp.path()).filePath(QStringLiteral("stop_early.lua"));
    QVERIFY(writeFile(
        stopScript,
        QStringLiteral(
            "local hits = 0\n"
            "assert(batch.launch({ program = %1, ranks = 1, timeout_ms = 15000 }).ok)\n"
            "batch.on_break('compute', function(ctx)\n"
            "  hits = hits + 1\n"
            "  if hits == 2 then return 'stop' end\n"
            "  return 'continue'\n"
            "end)\n"
            "local st = batch.run()\n"
            "assert(st.ok and st.stopped and hits == 2, 'expected clean stop at hit 2')\n"
            "batch.stop()\n")
            .arg(luaQuote(binPath))));
    const auto stopRes = runner.run(makeCapturedOpts(stopScript));
    QVERIFY2(stopRes.ok, qPrintable(stopRes.errorMessage + QLatin1Char('\n') + stopRes.stderrText));
    QCOMPARE(stopRes.exitCode, 0);

    // 3. batch.exit(42) inside callback tears down cleanly and returns exit code 42
    const QString exitScript = QDir(tmp.path()).filePath(QStringLiteral("custom_exit.lua"));
    QVERIFY(writeFile(
        exitScript,
        QStringLiteral(
            "assert(batch.launch({ program = %1, ranks = 1, timeout_ms = 15000 }).ok)\n"
            "batch.on_break('compute', function(ctx)\n"
            "  batch.print('exiting_42')\n"
            "  batch.exit(42)\n"
            "end)\n"
            "batch.run()\n")
            .arg(luaQuote(binPath))));
    const auto exitRes = runner.run(makeCapturedOpts(exitScript));
    QVERIFY(exitRes.exitedExplicitly);
    QCOMPARE(exitRes.exitCode, 42);
    QVERIFY(exitRes.stdoutText.contains(QStringLiteral("exiting_42")));

    // 4. Runtime error inside breakpoint callback prints traceback and cleans up
    const QString cbErrScript = QDir(tmp.path()).filePath(QStringLiteral("cb_err.lua"));
    QVERIFY(writeFile(
        cbErrScript,
        QStringLiteral(
            "assert(batch.launch({ program = %1, ranks = 1, timeout_ms = 15000 }).ok)\n"
            "batch.on_break('compute', function(ctx)\n"
            "  error('callback_exploded_marker')\n"
            "end)\n"
            "batch.run()\n")
            .arg(luaQuote(binPath))));
    const auto cbErrRes = runner.run(makeCapturedOpts(cbErrScript));
    QVERIFY(!cbErrRes.ok);
    QCOMPARE(cbErrRes.exitCode, 1);
    QVERIFY(cbErrRes.stderrText.contains(QStringLiteral("callback_exploded_marker")));
    QVERIFY(cbErrRes.stderrText.contains(QStringLiteral("stack traceback")));

#ifdef GRIDLOCK_BIN_PATH
    // 5. Subprocess CLI dispatch: `gridlock --batch-script <script> --no-init-lua`
    const QString binExe = QString::fromUtf8(GRIDLOCK_BIN_PATH);
    if (QFileInfo::exists(binExe)) {
      QProcess cliProc;
      QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
      env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
      env.insert(QStringLiteral("GRIDLOCK_TEST_CONFIG_DIR"), tmp.path());
      cliProc.setProcessEnvironment(env);
      cliProc.start(binExe, {QStringLiteral("--batch-script"), exitScript, QStringLiteral("--no-init-lua")});
      QVERIFY(cliProc.waitForFinished(20000));
      QCOMPARE(cliProc.exitStatus(), QProcess::NormalExit);
      QCOMPARE(cliProc.exitCode(), 42);
    }
#endif
  }
};

QTEST_MAIN(TestBatchLuaRunner)
#include "test_batch_lua_runner.moc"
