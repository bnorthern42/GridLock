/**
 * @file test_plugin_language_pack_c99.cpp
 * @brief End-to-end Red-Green TDD tests for ABI v2.2 pure-C99 language metadata,
 *        compiler/tool diagnostic parser hooks, and the standalone pure-C99
 *        `lang_pack_template.c` language-pack starter plugin.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/lsp/PolyglotLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/PluginIdeBridgeStores.hpp"
#include "core/plugins/PluginLanguagePackStores.hpp"
#include "core/plugins/ide/PluginIdeProviderRegistry.hpp"
#include "core/plugins/language/LanguageProviderRegistry.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "core/plugins/loader/PluginManifestParser.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "core/project/providers/BuildSystemRegistry.hpp"
#include "core/refactor/RefactorRegistry.hpp"
#include "core/utils/SearchEverywhereEngine.hpp"
#include "gridlock/plugin_api.h"
#include "ui/widgets/explorer/FileIconProvider.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "ui/widgets/explorer/ProjectLanguageDetector.hpp"

#include <atomic>
#include <cstring>

using namespace gridlock::core;
using namespace gridlock::core::plugins;
using namespace gridlock::core::refactor;
using namespace gridlock::core::utils;
using namespace gridlock::ui;

namespace {

struct IsolatedConfigGuard {
  QTemporaryDir cfgDir;
  QByteArray prevEnv;
  bool hadPrevEnv = false;

  IsolatedConfigGuard() {
    hadPrevEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    if (hadPrevEnv) prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    ConfigManager::setConfigDirectoryOverride(cfgDir.path());
  }

  ~IsolatedConfigGuard() {
    ConfigManager::setConfigDirectoryOverride(QString());
    if (hadPrevEnv) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    } else {
      qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    }
  }
};

QString findCCompiler() {
  for (const char* name : {"cc", "gcc", "clang"}) {
    const QString found = QStandardPaths::findExecutable(QString::fromLatin1(name));
    if (!found.isEmpty()) return found;
  }
  return {};
}

QString resolvePathCandidate(const char* macroPath, const QStringList& fallbacks) {
  QStringList candidates;
  if (macroPath != nullptr && macroPath[0] != '\0') {
    candidates.append(QString::fromUtf8(macroPath));
  }
  candidates.append(fallbacks);
  for (const QString& cand : candidates) {
    const QFileInfo fi(cand);
    if (fi.exists()) return fi.absoluteFilePath();
  }
  return {};
}

QString resolveIncludeDir() {
#ifdef GRIDLOCK_TEST_INCLUDE_DIR
  const char* macro = GRIDLOCK_TEST_INCLUDE_DIR;
#else
  const char* macro = nullptr;
#endif
  return resolvePathCandidate(
      macro, {QStringLiteral("include"), QStringLiteral("../include"), QStringLiteral("../../include")});
}

QString resolveStarterSource() {
#ifdef GRIDLOCK_LANG_PACK_TEMPLATE_SRC
  const char* macro = GRIDLOCK_LANG_PACK_TEMPLATE_SRC;
#else
  const char* macro = nullptr;
#endif
  return resolvePathCandidate(
      macro,
      {QStringLiteral("plugins/examples/lang_pack_template/lang_pack_template.c"),
       QStringLiteral("../plugins/examples/lang_pack_template/lang_pack_template.c")});
}

QString resolvePrebuiltStarterSo() {
#ifdef GRIDLOCK_EXAMPLE_LANG_PACK_SO
  const char* macro = GRIDLOCK_EXAMPLE_LANG_PACK_SO;
#else
  const char* macro = nullptr;
#endif
  return resolvePathCandidate(
      macro,
      {QStringLiteral("./liblang_pack_template.so"),
       QStringLiteral("plugins/examples/liblang_pack_template.so")});
}

std::atomic<int> g_diagDestroyCount{0};

void GRIDLOCK_CALL testDiagDestroy(void* ud) {
  (void)ud;
  g_diagDestroyCount.fetch_add(1, std::memory_order_relaxed);
}

GridLockStatus GRIDLOCK_CALL testTraversalEmittingParser(
    void* userData,
    const char* lineUtf8,
    size_t byteLen,
    const char* workingDirUtf8,
    const gridlock_diag_parse_sink_t* diagSink,
    bool* outMatched) {
  (void)userData;
  (void)workingDirUtf8;
  if (!outMatched || !lineUtf8 || !diagSink || !diagSink->emit_diagnostic) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  *outMatched = false;
  const QString line = QString::fromUtf8(lineUtf8, static_cast<qsizetype>(byteLen));
  if (line == QLatin1String("../../etc/passwd:1:1: error: x")) {
    gridlock_parsed_diagnostic_t d = {};
    d.struct_size = static_cast<uint32_t>(sizeof(d));
    d.severity = GRIDLOCK_DIAG_PARSER_ERROR;
    d.line = 1;
    d.col = 1;
    d.file_path_utf8 = "../../etc/passwd";
    d.code_utf8 = "E99";
    d.message_utf8 = "x";
    *outMatched = true;
    (void)diagSink->emit_diagnostic(diagSink->sink_ctx, &d);
    return GRIDLOCK_OK;
  }
  if (line == QLatin1String("FLOOD_LINE")) {
    *outMatched = true;
    for (int i = 0; i < 32; ++i) {
      const QByteArray msg = QStringLiteral("msg %1").arg(i).toUtf8();
      gridlock_parsed_diagnostic_t d = {};
      d.struct_size = static_cast<uint32_t>(sizeof(d));
      d.severity = GRIDLOCK_DIAG_PARSER_WARNING;
      d.line = i + 1;
      d.col = 1;
      d.file_path_utf8 = "src/main.toy";
      d.code_utf8 = "W01";
      d.message_utf8 = msg.constData();
      if (diagSink->emit_diagnostic(diagSink->sink_ctx, &d) != GRIDLOCK_OK) break;
    }
    return GRIDLOCK_OK;
  }
  if (line == QLatin1String("NEWLINE_PATH")) {
    gridlock_parsed_diagnostic_t d = {};
    d.struct_size = static_cast<uint32_t>(sizeof(d));
    d.severity = GRIDLOCK_DIAG_PARSER_ERROR;
    d.line = 1;
    d.col = 1;
    d.file_path_utf8 = "src/bad\npath.toy";
    d.code_utf8 = "";
    d.message_utf8 = "bad path";
    *outMatched = true;
    (void)diagSink->emit_diagnostic(diagSink->sink_ctx, &d);
    return GRIDLOCK_OK;
  }
  return GRIDLOCK_OK;
}

void writeTextFile(const QString& path, const QByteArray& data) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
  f.write(data);
}

}  // namespace

class TestPluginLanguagePackC99 : public QObject {
  Q_OBJECT

 private slots:
  void cleanup();
  void testStarterCompilesStrictC99AndLoadsAllHooksViaPluginManager();
  void testLanguageMetadataExplorerSearchAndBuiltinHijackProtection();
  void testDiagnosticParserStructuredCodeTraversalRejectionAndBuiltinHijack();
  void testTrustGateDeniesUntrustedContextAndUnpinnedSo();
};

void TestPluginLanguagePackC99::cleanup() {
  PluginLanguageMetadataStore::instance().clear();
  PluginDiagnosticParserStore::instance().clear();
  PluginFormatterStore::instance().clear();
  PluginFileIconStore::instance().clear();
  (void)BuildSystemRegistry::instance().unregisterProvider(QStringLiteral("toybuild"));
  (void)RefactorRegistry::sharedInstance().unregisterProvider(QStringLiteral("toy"));
  (void)PolyglotLspClient::instance().unregisterServerProfile(QStringLiteral("toy-lsp"));
}

void TestPluginLanguagePackC99::testStarterCompilesStrictC99AndLoadsAllHooksViaPluginManager() {
  IsolatedConfigGuard cfg;
  QTemporaryDir workDir;
  QVERIFY(workDir.isValid());

  const QString ws = workDir.path() + QStringLiteral("/toy_ws");
  const QString wsPluginDir = ws + QStringLiteral("/.gridlock/plugins");
  QDir().mkpath(wsPluginDir);

  QString soPath;
  const QString cc = findCCompiler();
  const QString incDir = resolveIncludeDir();
  const QString srcFile = resolveStarterSource();

  if (!cc.isEmpty() && !incDir.isEmpty() && !srcFile.isEmpty()) {
    soPath = wsPluginDir + QStringLiteral("/liblang_pack_template_strict.so");
    QProcess proc;
    proc.start(cc,
               {QStringLiteral("-std=c99"), QStringLiteral("-Wall"), QStringLiteral("-Wextra"),
                QStringLiteral("-Wpedantic"), QStringLiteral("-Werror"), QStringLiteral("-shared"),
                QStringLiteral("-fPIC"), QStringLiteral("-I") + incDir, srcFile,
                QStringLiteral("-o"), soPath});
    QVERIFY(proc.waitForFinished(15000));
    QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
    QVERIFY2(proc.exitCode() == 0,
             qPrintable(QString::fromUtf8(proc.readAllStandardError())));
  } else {
    const QString prebuilt = resolvePrebuiltStarterSo();
    QVERIFY2(!prebuilt.isEmpty() && QFileInfo::exists(prebuilt),
             "Starter plugin .so could neither be compiled nor located");
    soPath = wsPluginDir + QStringLiteral("/liblang_pack_template.so");
    QVERIFY(QFile::copy(prebuilt, soPath));
  }
  QVERIFY2(QFileInfo::exists(soPath), "Starter plugin .so missing");

  // Pin SHA-256 and trust workspace in isolated config dir (zero writes to ~/.config).
  ConfigManager::instance().setWorkspace(ws);
  PluginManager mgr;

  // Unpinned workspace plugin must NOT load before trust pinning.
  QCOMPARE(mgr.discoverAndLoad(), 0);
  QCOMPARE(PluginLanguageMetadataStore::instance().count(), size_t{0u});
  QCOMPARE(PluginDiagnosticParserStore::instance().parserCount(), size_t{0u});

  const QString sha = PluginManifest::computeFileSha256Hex(soPath);
  QVERIFY2(sha.size() == 64, "Failed to compute SHA-256 of compiled starter .so");
  ConfigManager::instance().trustWorkspace(ws);
  ConfigManager::instance().trustWorkspacePlugin(soPath, sha);

  const int loadedCount = mgr.discoverAndLoad();
  QStringList diagMsgs;
  for (const auto& info : mgr.plugins()) {
    diagMsgs.append(QStringLiteral("%1 (enabled=%2, trusted=%3): %4")
                        .arg(info.id)
                        .arg(info.enabled)
                        .arg(info.trusted)
                        .arg(info.errorMessage));
  }
  QVERIFY2(loadedCount == 1, qPrintable(diagMsgs.join(QStringLiteral(" | "))));
  auto* langReg = mgr.hostBridge()->languageProviderRegistry();
  QVERIFY(langReg != nullptr);

  // Verify all 8 language-pack registries populated cleanly!
  // 1. Language metadata
  const auto meta = LanguageProviderRegistry::metadataForFile(QStringLiteral("src/main.toy"));
  QVERIFY(meta.has_value());
  QCOMPARE(meta->languageId, QStringLiteral("toy"));
  QCOMPARE(meta->displayName, QStringLiteral("ToyLang"));
  QCOMPARE(meta->lineCommentPrefix, QStringLiteral("//"));
  QCOMPARE(meta->blockCommentStart, QStringLiteral("/*"));
  QCOMPARE(meta->blockCommentEnd, QStringLiteral("*/"));
  QCOMPARE(meta->tabWidthHint, 2u);
  QCOMPARE(meta->useSpacesHint, static_cast<uint32_t>(GRIDLOCK_LANG_USE_SPACES_SPACES));
  QCOMPARE(meta->bracketPairs.size(), 3);
  QCOMPARE(LanguageProviderRegistry::displayNameForFile(QStringLiteral("Toyfile")),
           QStringLiteral("ToyLang"));

  // 2 & 3. Highlight, fold & outline (`host->lang`)
  const std::string toySrc = "// greet\nfn main() {\n  let msg = \"hi\";\n  return 0;\n}\n";
  const auto hlRes = langReg->evaluateDocument(
      QStringLiteral("src/main.toy"), QString(), toySrc, 1u);
  QVERIFY(hlRes.matched && hlRes.ok);
  QVERIFY(hlRes.spans.size() >= 4u);
  QCOMPARE(hlRes.folds.size(), size_t{1u});

  const auto olRes = langReg->evaluateOutline(
      QStringLiteral("src/main.toy"), QString(), toySrc, 1u);
  QVERIFY(olRes.matched && olRes.ok);
  QCOMPARE(olRes.entries.size(), size_t{1u});
  QCOMPARE(olRes.entries[0].label, QStringLiteral("main"));

  // 4. Refactor provider
  const auto* refProvider = RefactorRegistry::sharedInstance().providerForExtension(QStringLiteral("toy"));
  QVERIFY(refProvider != nullptr);
  QCOMPARE(refProvider->languageId(), QStringLiteral("toy"));
  QCOMPARE(refProvider->canonicalActionIntent(QStringLiteral("toy.insert_doc_header")),
           QStringLiteral("toy.document_symbol"));

  // 5. Declarative LSP server profile
  const auto lspProfile = PolyglotLspClient::instance().serverProfile(QStringLiteral("toy-lsp"));
  QVERIFY(lspProfile.has_value());
  QVERIFY(lspProfile->requiresTrust);
  QCOMPARE(lspProfile->executable, QStringLiteral("toy-lsp"));

  // 6. Code formatter
  const auto fmt = PluginFormatterStore::instance().findForFile(QStringLiteral("src/main.toy"));
  QVERIFY(fmt.has_value());
  QCOMPARE(fmt->id, QStringLiteral("toy-fmt"));
  const auto fmtOut = fmt->inProcessFormat(QStringLiteral("src/main.toy"),
                                           QStringLiteral("fn main() {   \n  return 0;  \n}"),
                                           ws);
  QVERIFY(fmtOut.ok);
  QCOMPARE(fmtOut.formattedText, QStringLiteral("fn main() {\n  return 0;\n}\n"));

  // 7. File-tree icon
  QVERIFY(PluginFileIconStore::instance().findById(QStringLiteral("toy-lang-icon")).has_value());
  FileIconProvider iconProvider;
  QVERIFY(!iconProvider.iconForName(QStringLiteral("main.toy"), false).isNull());
  QVERIFY(!iconProvider.iconForName(QStringLiteral("Toyfile"), false).isNull());

  // 8. Build-system provider
  const auto bp = BuildSystemRegistry::instance().providerById(QStringLiteral("toybuild"));
  QVERIFY(bp != nullptr);
  writeTextFile(ws + QStringLiteral("/Toyfile"), "target = main\n");
  const auto det = BuildSystemRegistry::instance().detectBest(ws, ws);
  QVERIFY(det.matched);
  QCOMPARE(det.providerId, QStringLiteral("toybuild"));

  BuildContext buildCtx;
  buildCtx.targetPath = ws;
  buildCtx.workspaceRoot = ws;
  buildCtx.projectRoot = ws;
  buildCtx.profile = BuildProfile::Debug;
  const auto steps = bp->buildSteps(buildCtx);
  QCOMPARE(steps.size(), 1);
  QCOMPARE(steps.first().program, QStringLiteral("toyc"));
  QCOMPARE(steps.first().arguments, QStringList{QStringLiteral("build")});

  // 9. Diagnostic parser
  QVERIFY(PluginDiagnosticParserStore::instance().hasParser(QStringLiteral("toyc-diag")));
  const auto diags = CompilerDiagnosticParser::parseOutput(
      QStringLiteral("src/main.toy:12:5: error[E01]: bad token\n"), ws);
  QCOMPARE(diags.size(), 1);
  QCOMPARE(diags[0].severity, DiagnosticSeverity::Error);
  QCOMPARE(diags[0].line, 12);
  QCOMPARE(diags[0].column, 5);
  QCOMPARE(diags[0].code, QStringLiteral("E01"));
  QCOMPARE(diags[0].message, QStringLiteral("bad token"));

  // Unload plugin -> deterministic pre-dlclose() teardown clears every registry!
  mgr.unloadAll();
  QVERIFY(!LanguageProviderRegistry::metadataForFile(QStringLiteral("src/main.toy")).has_value());
  QVERIFY(!langReg->hasHighlightProviderFor(QStringLiteral("src/main.toy")));
  QVERIFY(!langReg->hasOutlineProviderFor(QStringLiteral("src/main.toy")));
  QVERIFY(RefactorRegistry::sharedInstance().providerForExtension(QStringLiteral("toy")) == nullptr);
  QVERIFY(!PolyglotLspClient::instance().serverProfile(QStringLiteral("toy-lsp")).has_value());
  QVERIFY(!PluginFormatterStore::instance().findForFile(QStringLiteral("src/main.toy")).has_value());
  QVERIFY(!PluginFileIconStore::instance().findById(QStringLiteral("toy-lang-icon")).has_value());
  QVERIFY(BuildSystemRegistry::instance().providerById(QStringLiteral("toybuild")) == nullptr);
  QVERIFY(!PluginDiagnosticParserStore::instance().hasParser(QStringLiteral("toyc-diag")));

  // Subsequent lookups and parses after dlclose() must succeed cleanly with zero crash.
  const auto postUnloadDiags = CompilerDiagnosticParser::parseOutput(
      QStringLiteral("src/main.toy:12:5: error[E01]: bad token\n"
                     "src/app.c:4:1: error: undeclared\n"),
      ws);
  QCOMPARE(postUnloadDiags.size(), 1);
  QVERIFY(postUnloadDiags[0].filePath.endsWith(QStringLiteral("app.c")));
}

void TestPluginLanguagePackC99::testLanguageMetadataExplorerSearchAndBuiltinHijackProtection() {
  PluginHostBridge bridge;
  PluginBindingContext trustedCtx;
  trustedCtx.bridge = &bridge;
  trustedCtx.numericPluginId = 42u;
  trustedCtx.pluginId = QStringLiteral("org.example.toy");
  trustedCtx.workspaceTrusted = true;
  const gridlock_host_api_t api = bridge.makeHostApi(&trustedCtx);

  // Built-in hijack protection: `cpp`, `fortran`, `rust`, `c` must be rejected!
  const char* const cppExt[] = {"cpp"};
  for (const char* reserved : {"cpp", "fortran", "c", "rust", "odin", "zig", "asm"}) {
    gridlock_lang_metadata_desc_t bad = {};
    bad.struct_size = static_cast<uint32_t>(sizeof(bad));
    bad.language_id_utf8 = reserved;
    bad.display_name_utf8 = "Hijack";
    bad.extensions_utf8 = cppExt;
    bad.extension_count = 1u;
    uint64_t handle = 0u;
    QCOMPARE(api.ide->register_language_metadata(api.host_ctx, &bad, &handle),
             GRIDLOCK_ERR_PERMISSION_DENIED);
    QCOMPARE(handle, GRIDLOCK_IDE_INVALID_HANDLE);
  }
  QCOMPARE(PluginLanguageMetadataStore::instance().count(), size_t{0u});

  // Register valid `.toy` metadata
  const char* const toyExts[] = {"toy"};
  const char* const toyNames[] = {"Toyfile"};
  gridlock_lang_metadata_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.language_id_utf8 = "toy";
  desc.display_name_utf8 = "ToyLang";
  desc.extensions_utf8 = toyExts;
  desc.extension_count = 1u;
  desc.exact_filenames_utf8 = toyNames;
  desc.exact_filename_count = 1u;
  desc.line_comment_prefix_utf8 = "//";
  desc.tab_width_hint = 2u;
  desc.use_spaces_hint = GRIDLOCK_LANG_USE_SPACES_SPACES;

  uint64_t metaHandle = 0u;
  QCOMPARE(api.ide->register_language_metadata(api.host_ctx, &desc, &metaHandle), GRIDLOCK_OK);
  QVERIFY(metaHandle != GRIDLOCK_IDE_INVALID_HANDLE);

  // 1. LanguageProviderRegistry queries
  QCOMPARE(LanguageProviderRegistry::displayNameForFile(QStringLiteral("src/hello.TOY")),
           QStringLiteral("ToyLang"));
  QCOMPARE(LanguageProviderRegistry::lineCommentPrefixForFile(QStringLiteral("src/hello.toy")),
           QStringLiteral("//"));

  // 2. ProjectLanguageDetector + starter template
  QTemporaryDir ws;
  QVERIFY(ws.isValid());
  writeTextFile(ws.path() + QStringLiteral("/src/main.toy"), "fn main() {}\n");
  writeTextFile(ws.path() + QStringLiteral("/Toyfile"), "target = main\n");

  const DetectedProjectLanguage detected =
      detectDirectoryLanguageInfo(ws.path() + QStringLiteral("/src"), ws.path());
  QVERIFY(detected.isKnown());
  QCOMPARE(detected.languageId, QStringLiteral("toy"));
  QCOMPARE(detected.displayName, QStringLiteral("ToyLang"));
  QCOMPARE(detected.primaryExtension, QStringLiteral("toy"));
  QCOMPARE(starterTemplateForFile(QFileInfo(ws.path() + QStringLiteral("/src/new_mod.toy"))),
           QByteArray("// new_mod.toy\n"));

  // 3. ProjectExplorerFiltering source recognition
  QVERIFY(ProjectExplorerWidget::isRecognizedSourceFile(QStringLiteral("src/main.toy")));
  QVERIFY(ProjectExplorerWidget::isRecognizedSourceFile(QStringLiteral("Toyfile")));

  // 4. SearchEverywhereEngine file indexing & display badge
  const QStringList scanned = SearchEverywhereEngine::scanWorkspaceFiles(ws.path());
  QVERIFY(scanned.contains(QStringLiteral("src/main.toy")));
  QVERIFY(scanned.contains(QStringLiteral("Toyfile")));

  SearchEverywhereEngine engine;
  const auto prioritized = engine.discoverPrioritizedFiles(ws.path());
  bool foundToyBadge = false;
  for (const auto& f : prioritized) {
    if (f.relPath == QLatin1String("src/main.toy")) {
      QCOMPARE(f.badge, QStringLiteral("ToyLang"));
      foundToyBadge = true;
    }
  }
  QVERIFY(foundToyBadge);

  // Unregister & confirm immediate disappearance across all consumers
  QCOMPARE(api.ide->unregister_language_metadata(api.host_ctx, metaHandle), GRIDLOCK_OK);
  QVERIFY(!LanguageProviderRegistry::metadataForFile(QStringLiteral("src/main.toy")).has_value());
  QVERIFY(!ProjectExplorerWidget::isRecognizedSourceFile(QStringLiteral("src/main.toy")));
  QVERIFY(!SearchEverywhereEngine::scanWorkspaceFiles(ws.path())
               .contains(QStringLiteral("src/main.toy")));
}

void TestPluginLanguagePackC99::testDiagnosticParserStructuredCodeTraversalRejectionAndBuiltinHijack() {
  PluginHostBridge bridge;
  PluginBindingContext trustedCtx;
  trustedCtx.bridge = &bridge;
  trustedCtx.numericPluginId = 77u;
  trustedCtx.pluginId = QStringLiteral("org.example.diag");
  trustedCtx.workspaceTrusted = true;
  const gridlock_host_api_t api = bridge.makeHostApi(&trustedCtx);

  // 1. Built-in diagnostic parser ID hijack rejected
  for (const char* reserved : {"gcc", "clang", "gfortran", "rustc", "zig", "odin", "cmake", "ld"}) {
    gridlock_diag_parser_desc_t bad = {};
    bad.struct_size = static_cast<uint32_t>(sizeof(bad));
    bad.parser_id_utf8 = reserved;
    bad.parse_line = &testTraversalEmittingParser;
    uint64_t handle = 0u;
    QCOMPARE(api.ide->register_diagnostic_parser(api.host_ctx, &bad, &handle),
             GRIDLOCK_ERR_PERMISSION_DENIED);
    QCOMPARE(handle, GRIDLOCK_IDE_INVALID_HANDLE);
  }
  QCOMPARE(PluginDiagnosticParserStore::instance().parserCount(), size_t{0u});

  // 2. Register traversal/cap/control-char test parser
  g_diagDestroyCount.store(0, std::memory_order_relaxed);
  gridlock_diag_parser_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.priority = 100;
  desc.parser_id_utf8 = "test-toy-diag";
  desc.language_id_utf8 = "toy";
  desc.user_data = reinterpret_cast<void*>(0x1234);
  desc.parse_line = &testTraversalEmittingParser;
  desc.destroy_user_data = &testDiagDestroy;

  uint64_t handle = 0u;
  QCOMPARE(api.ide->register_diagnostic_parser(api.host_ctx, &desc, &handle), GRIDLOCK_OK);
  QVERIFY(handle != GRIDLOCK_IDE_INVALID_HANDLE);

  QTemporaryDir ws;
  QVERIFY(ws.isValid());
  writeTextFile(ws.path() + QStringLiteral("/src/main.toy"), "fn main() {}\n");

  // Traversal path `../../etc/passwd:1:1: error: x` must be rejected (0 diagnostics, no GCC fallback).
  const auto travDiags = CompilerDiagnosticParser::parseOutput(
      QStringLiteral("../../etc/passwd:1:1: error: x\n"), ws.path());
  QCOMPARE(travDiags.size(), 0);

  // Embedded newline path rejected.
  const auto nlDiags = CompilerDiagnosticParser::parseOutput(
      QStringLiteral("NEWLINE_PATH\n"), ws.path());
  QCOMPARE(nlDiags.size(), 0);

  // Per-line cap enforced (`GRIDLOCK_IDE_MAX_DIAGNOSTICS_PER_LINE == 16`).
  const auto floodDiags = CompilerDiagnosticParser::parseOutput(
      QStringLiteral("FLOOD_LINE\n"), ws.path());
  QCOMPARE(static_cast<size_t>(floodDiags.size()), size_t{GRIDLOCK_IDE_MAX_DIAGNOSTICS_PER_LINE});

  // Non-matching lines fall through cleanly to built-in GCC parser.
  const auto mixedDiags = CompilerDiagnosticParser::parseOutput(
      QStringLiteral("Building project...\nsrc/app.c:10:2: error: undeclared identifier\n"),
      ws.path());
  QCOMPARE(mixedDiags.size(), 1);
  QCOMPARE(mixedDiags[0].line, 10);
  QCOMPARE(mixedDiags[0].column, 2);
  QCOMPARE(mixedDiags[0].severity, DiagnosticSeverity::Error);

  // Deterministic pre-dlclose() teardown invokes destroy_user_data exactly once and drops parser.
  bridge.notifyPluginUnloading(trustedCtx.numericPluginId, trustedCtx.pluginId);
  QCOMPARE(g_diagDestroyCount.load(std::memory_order_relaxed), 1);
  QCOMPARE(PluginDiagnosticParserStore::instance().parserCount(), size_t{0u});
}

void TestPluginLanguagePackC99::testTrustGateDeniesUntrustedContextAndUnpinnedSo() {
  IsolatedConfigGuard cfg;
  PluginHostBridge bridge;

  // 1. Untrusted PluginBindingContext cannot register metadata or diagnostic parser
  PluginBindingContext untrustedCtx;
  untrustedCtx.bridge = &bridge;
  untrustedCtx.numericPluginId = 99u;
  untrustedCtx.pluginId = QStringLiteral("org.example.untrusted");
  untrustedCtx.workspaceTrusted = false;
  const gridlock_host_api_t api = bridge.makeHostApi(&untrustedCtx);

  const char* const exts[] = {"toy"};
  gridlock_lang_metadata_desc_t meta = {};
  meta.struct_size = static_cast<uint32_t>(sizeof(meta));
  meta.language_id_utf8 = "toy";
  meta.display_name_utf8 = "ToyLang";
  meta.extensions_utf8 = exts;
  meta.extension_count = 1u;
  uint64_t metaHandle = 0u;
  QCOMPARE(api.ide->register_language_metadata(api.host_ctx, &meta, &metaHandle),
           GRIDLOCK_ERR_PERMISSION_DENIED);
  QCOMPARE(metaHandle, GRIDLOCK_IDE_INVALID_HANDLE);

  gridlock_diag_parser_desc_t dp = {};
  dp.struct_size = static_cast<uint32_t>(sizeof(dp));
  dp.parser_id_utf8 = "untrusted-diag";
  dp.parse_line = &testTraversalEmittingParser;
  uint64_t dpHandle = 0u;
  QCOMPARE(api.ide->register_diagnostic_parser(api.host_ctx, &dp, &dpHandle),
           GRIDLOCK_ERR_PERMISSION_DENIED);
  QCOMPARE(dpHandle, GRIDLOCK_IDE_INVALID_HANDLE);

  // 2. Unpinned workspace .so is rejected by PluginManager and registers zero hooks
  const QString prebuiltSo = resolvePrebuiltStarterSo();
  if (!prebuiltSo.isEmpty() && QFileInfo::exists(prebuiltSo)) {
    QTemporaryDir untrustedWs;
    QVERIFY(untrustedWs.isValid());
    const QString wsPluginDir = untrustedWs.path() + QStringLiteral("/.gridlock/plugins");
    QDir().mkpath(wsPluginDir);
    const QString copiedSo = wsPluginDir + QStringLiteral("/liblang_pack_template.so");
    QVERIFY(QFile::copy(prebuiltSo, copiedSo));

    ConfigManager::instance().setWorkspace(untrustedWs.path());
    PluginManager mgr;
    QCOMPARE(mgr.discoverAndLoad(), 0);
    QCOMPARE(PluginLanguageMetadataStore::instance().count(), size_t{0u});
    QCOMPARE(PluginDiagnosticParserStore::instance().parserCount(), size_t{0u});
  }
}

QTEST_MAIN(TestPluginLanguagePackC99)
#include "test_plugin_language_pack_c99.moc"
