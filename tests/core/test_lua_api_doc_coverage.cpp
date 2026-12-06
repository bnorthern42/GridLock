/**
 * @file test_lua_api_doc_coverage.cpp
 * @brief Automated runtime Lua `gl.*` API introspection vs. `docs/Lua-API.md` coverage gate.
 *
 * Loads the real `libgridlock_lua.so` Tier-2 plugin host against `PluginHostBridge`
 * (C99 ABI v2.0), walks the global `gl` table recursively at runtime, and asserts
 * zero undocumented `gl.<namespace>.<symbol>` bindings and zero stale/non-existent
 * documented `gl.<namespace>.<symbol>` entries in `docs/Lua-API.md`.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"

#ifndef GRIDLOCK_LUA_PLUGIN_SO
#define GRIDLOCK_LUA_PLUGIN_SO ""
#endif
#ifndef GRIDLOCK_SOURCE_DIR
#define GRIDLOCK_SOURCE_DIR "."
#endif

namespace {

struct ScopedEnvGuard {
  QByteArray key;
  bool hadPrev = false;
  QByteArray prevVal;

  ScopedEnvGuard(const char* name, const QByteArray& value) : key(name) {
    hadPrev = qEnvironmentVariableIsSet(name);
    if (hadPrev) prevVal = qgetenv(name);
    qputenv(name, value);
  }
  ~ScopedEnvGuard() {
    if (hadPrev) {
      qputenv(key.constData(), prevVal);
    } else {
      qunsetenv(key.constData());
    }
  }
};

bool writeTextFile(const QString& path, const QByteArray& content) {
  const QFileInfo fi(path);
  QDir().mkpath(fi.absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

/**
 * @brief Lua chunk that recursively walks `gl` (`pairs(gl)` and nested subtables),
 *        ignoring standard Lua metatable keys while visiting alias sibling tables
 *        (`gl.api`/`gl.core`, `gl.dbg`/`gl.mpi`) and guarding ancestor cycles.
 */
QByteArray makeIntrospectionInitLua(const QByteArray& preHookLua = {}) {
  return preHookLua +
         "\n"
         "local ignore_meta = {\n"
         "  __index = true, __newindex = true, __metatable = true, __tostring = true,\n"
         "  __gc = true, __call = true, __len = true, __pairs = true, __ipairs = true,\n"
         "  __eq = true, __lt = true, __le = true, __mode = true, __name = true,\n"
         "}\n"
         "local out = {}\n"
         "local function walk(tbl, prefix, ancestors)\n"
         "  if ancestors[tbl] then return end\n"
         "  local next_ancestors = {}\n"
         "  for k_anc, v_anc in pairs(ancestors) do next_ancestors[k_anc] = v_anc end\n"
         "  next_ancestors[tbl] = true\n"
         "  for k, v in pairs(tbl) do\n"
         "    if type(k) == 'string' and not ignore_meta[k] then\n"
         "      local path = prefix .. '.' .. k\n"
         "      if type(v) == 'table' then\n"
         "        walk(v, path, next_ancestors)\n"
         "      else\n"
         "        out[#out + 1] = path\n"
         "      end\n"
         "    end\n"
         "  end\n"
         "end\n"
         "assert(type(gl) == 'table', 'global gl table must be registered')\n"
         "walk(gl, 'gl', {})\n"
         "table.sort(out)\n"
         "for _, sym in ipairs(out) do\n"
         "  gl.api.log('info', 'GL_DOC_SYM:' .. sym)\n"
         "end\n";
}

struct DocCoverageDiff {
  QStringList missingFromDocs;  ///< Present in runtime `gl.*`, absent from `docs/Lua-API.md`.
  QStringList staleInDocs;      ///< Present in `docs/Lua-API.md`, absent from runtime `gl.*`.
};

QSet<QString> introspectRuntimeGlSymbols(const QByteArray& preHookLua, bool* outLoadedOk) {
  if (outLoadedOk) *outLoadedOk = false;
  QTemporaryDir cfgDir;
  QTemporaryDir wsDir;
  if (!cfgDir.isValid() || !wsDir.isValid()) return {};

  ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
  gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
  auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

  if (!writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), makeIntrospectionInitLua(preHookLua))) {
    return {};
  }

  gridlock::GdbRankCoordinator coord;
  gridlock::core::plugins::PluginManager mgr(&coord);
  QSet<QString> symbols;
  QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                   &coord, [&](const QString&, int, const QString& msg) {
                     static const QString kPrefix = QStringLiteral("GL_DOC_SYM:");
                     if (msg.startsWith(kPrefix)) {
                       symbols.insert(msg.mid(kPrefix.size()).trimmed());
                     }
                   });

  if (!mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO))) {
    return {};
  }
  if (outLoadedOk) *outLoadedOk = true;
  return symbols;
}

QSet<QString> extractDocumentedGlSymbols(const QString& markdownText) {
  static const QRegularExpression kGlSymbolRe(
      QStringLiteral(R"(\b(gl\.[A-Za-z_][A-Za-z0-9_]*(?:\.[A-Za-z_][A-Za-z0-9_]*)+)\b)"));
  QSet<QString> documented;
  auto it = kGlSymbolRe.globalMatch(markdownText);
  while (it.hasNext()) {
    const QRegularExpressionMatch m = it.next();
    documented.insert(m.captured(1));
  }
  return documented;
}

DocCoverageDiff computeCoverageDiff(const QSet<QString>& runtimeSymbols,
                                    const QSet<QString>& documentedSymbols) {
  QSet<QString> runtimeSubtablePrefixes;
  for (const QString& sym : runtimeSymbols) {
    int dot = sym.indexOf(QLatin1Char('.'), 3);
    while (dot != -1) {
      runtimeSubtablePrefixes.insert(sym.left(dot));
      dot = sym.indexOf(QLatin1Char('.'), dot + 1);
    }
  }

  DocCoverageDiff diff;
  for (const QString& rtSym : runtimeSymbols) {
    if (!documentedSymbols.contains(rtSym)) {
      diff.missingFromDocs.append(rtSym);
    }
  }
  for (const QString& docSym : documentedSymbols) {
    if (!runtimeSymbols.contains(docSym) && !runtimeSubtablePrefixes.contains(docSym)) {
      diff.staleInDocs.append(docSym);
    }
  }
  diff.missingFromDocs.sort();
  diff.staleInDocs.sort();
  return diff;
}

QString resolveLuaApiDocPath() {
  const QByteArray envDir = qgetenv("GRIDLOCK_SOURCE_DIR");
  const QString root = !envDir.isEmpty() ? QString::fromUtf8(envDir) : QStringLiteral(GRIDLOCK_SOURCE_DIR);
  return QDir(root).filePath(QStringLiteral("docs/Lua-API.md"));
}

}  // namespace

class TestLuaApiDocCoverage : public QObject {
  Q_OBJECT

 private slots:
  void testNegativeSelfCheckCatchesUndocumentedProbeAndStaleDocEntry() {
    bool loadedOk = false;
    const QSet<QString> probedRuntime = introspectRuntimeGlSymbols(
        QByteArrayLiteral("gl.dbg.__undocumented_probe = function() end\n"), &loadedOk);
    QVERIFY2(loadedOk, "libgridlock_lua.so must load cleanly during negative self-test");
    QVERIFY2(probedRuntime.contains(QStringLiteral("gl.dbg.__undocumented_probe")),
             "Runtime Lua walker must capture synthetic gl.dbg.__undocumented_probe");

    // Baseline doc text mirrors the real runtime minus __undocumented_probe, plus a synthetic ghost symbol.
    QStringList syntheticDocLines;
    for (const QString& sym : probedRuntime) {
      if (sym != QStringLiteral("gl.dbg.__undocumented_probe")) {
        syntheticDocLines.append(QStringLiteral("- `%1`").arg(sym));
      }
    }
    syntheticDocLines.append(QStringLiteral("- `gl.dbg.removed_legacy_symbol`"));

    const QSet<QString> parsedDocs = extractDocumentedGlSymbols(syntheticDocLines.join(QLatin1Char('\n')));
    const DocCoverageDiff diff = computeCoverageDiff(probedRuntime, parsedDocs);

    QCOMPARE(diff.missingFromDocs, QStringList{QStringLiteral("gl.dbg.__undocumented_probe")});
    QCOMPARE(diff.staleInDocs, QStringList{QStringLiteral("gl.dbg.removed_legacy_symbol")});
  }

  void testRuntimeGlBindingsMatchLuaApiDocumentation() {
    bool loadedOk = false;
    const QSet<QString> runtimeSymbols = introspectRuntimeGlSymbols({}, &loadedOk);
    QVERIFY2(loadedOk, "libgridlock_lua.so must load cleanly via PluginManager");
    QVERIFY2(!runtimeSymbols.isEmpty(), "Runtime introspection must discover registered gl.* bindings");

    const QString docPath = resolveLuaApiDocPath();
    QFile docFile(docPath);
    QVERIFY2(docFile.open(QIODevice::ReadOnly | QIODevice::Text),
             qPrintable(QStringLiteral("Missing or unreadable Lua API reference at %1").arg(docPath)));
    const QString markdown = QString::fromUtf8(docFile.readAll());
    const QSet<QString> documentedSymbols = extractDocumentedGlSymbols(markdown);

    const DocCoverageDiff diff = computeCoverageDiff(runtimeSymbols, documentedSymbols);
    if (!diff.missingFromDocs.isEmpty() || !diff.staleInDocs.isEmpty()) {
      QString report = QStringLiteral("Lua API documentation drift detected against %1:\n").arg(docPath);
      if (!diff.missingFromDocs.isEmpty()) {
        report += QStringLiteral("  Undocumented runtime gl.* symbols (%1):\n    - %2\n")
                      .arg(diff.missingFromDocs.size())
                      .arg(diff.missingFromDocs.join(QStringLiteral("\n    - ")));
      }
      if (!diff.staleInDocs.isEmpty()) {
        report += QStringLiteral("  Stale/non-existent documented gl.* symbols (%1):\n    - %2\n")
                      .arg(diff.staleInDocs.size())
                      .arg(diff.staleInDocs.join(QStringLiteral("\n    - ")));
      }
      QFAIL(qPrintable(report));
    }
  }
};

QTEST_MAIN(TestLuaApiDocCoverage)
#include "test_lua_api_doc_coverage.moc"
