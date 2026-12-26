/**
 * @file test_plugin_lang_providers.cpp
 * @brief Comprehensive TDD tests for ABI v2.2 (`0x00020002u`) language highlight, nested
 *        injection, fold, and outline provider hooks, v2.1 binary compatibility, bounds/cycle
 *        safety, theme live recoloring, and pre-`dlclose()` unload cleanup.
 */

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/language/LanguageProviderRegistry.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "gridlock/plugin_api.h"
#include "gridlock/plugin_cpp_helpers.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/views/editor/AstOutlineWidget.hpp"
#include "ui/views/editor/EditorBreadcrumbBar.hpp"
#include "ui/views/editor/PluginLanguageHighlighter.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

namespace {

QString resolveIncludeDir() {
#ifdef GRIDLOCK_TEST_INCLUDE_DIR
  const QString configured = QStringLiteral(GRIDLOCK_TEST_INCLUDE_DIR);
  if (QFileInfo::exists(QDir(configured).filePath(QStringLiteral("gridlock/plugin_api.h")))) {
    return QFileInfo(configured).absoluteFilePath();
  }
#endif
  for (const QString& cand : {QStringLiteral("include"), QStringLiteral("../include")}) {
    if (QFileInfo::exists(QDir(cand).filePath(QStringLiteral("gridlock/plugin_api.h")))) {
      return QFileInfo(cand).absoluteFilePath();
    }
  }
  return {};
}

bool compileC99SharedPlugin(const QString& srcCode,
                            const QString& outSoPath,
                            QString* errOut = nullptr,
                            bool pedanticWerror = false) {
  const QString incDir = resolveIncludeDir();
  if (incDir.isEmpty()) {
    if (errOut) *errOut = QStringLiteral("Could not locate include/gridlock/plugin_api.h");
    return false;
  }
  const QString srcPath = outSoPath + QStringLiteral(".c");
  {
    QFile f(srcPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
      if (errOut) *errOut = QStringLiteral("Failed to write temporary C source");
      return false;
    }
    f.write(srcCode.toUtf8());
  }
  QStringList args = {QStringLiteral("-std=c99"), QStringLiteral("-shared"),
                      QStringLiteral("-fPIC"), QStringLiteral("-Wall"), QStringLiteral("-Wextra")};
  if (pedanticWerror) {
    args << QStringLiteral("-Wpedantic") << QStringLiteral("-Werror");
  }
  args << (QStringLiteral("-I") + incDir) << srcPath << QStringLiteral("-o") << outSoPath;

  QProcess cc;
  cc.start(QStringLiteral("cc"), args);
  if (!cc.waitForFinished(20000)) {
    cc.kill();
    if (errOut) *errOut = QStringLiteral("cc timed out");
    return false;
  }
  if (cc.exitStatus() != QProcess::NormalExit || cc.exitCode() != 0) {
    if (errOut) *errOut = QString::fromUtf8(cc.readAllStandardError());
    return false;
  }
  return QFileInfo::exists(outSoPath);
}

struct MockProviderState {
  int callCount = 0;
  int destroyCount = 0;
  std::vector<gridlock_highlight_span_t> spans;
  std::vector<gridlock_injection_span_t> injections;
  std::vector<gridlock_fold_range_t> folds;
  std::vector<gridlock_outline_entry_t> outline;
  GridLockStatus returnStatus = GRIDLOCK_OK;
};

GridLockStatus GRIDLOCK_CALL mockHighlightCb(void* userData,
                                             const gridlock_lang_doc_snapshot_t* snap,
                                             const gridlock_lang_document_sink_t* sink) {
  auto* st = static_cast<MockProviderState*>(userData);
  if (!st || !snap || !sink) return GRIDLOCK_ERR_INVALID_ARG;
  ++st->callCount;
  if (st->returnStatus != GRIDLOCK_OK) return st->returnStatus;
  if (!st->spans.empty()) {
    const GridLockStatus rc = sink->emit_spans(sink->sink_ctx, st->spans.data(), st->spans.size());
    if (rc != GRIDLOCK_OK) return rc;
  }
  if (!st->injections.empty()) {
    const GridLockStatus rc =
        sink->emit_injections(sink->sink_ctx, st->injections.data(), st->injections.size());
    if (rc != GRIDLOCK_OK) return rc;
  }
  if (!st->folds.empty()) {
    const GridLockStatus rc = sink->emit_folds(sink->sink_ctx, st->folds.data(), st->folds.size());
    if (rc != GRIDLOCK_OK) return rc;
  }
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL mockOutlineCb(void* userData,
                                           const gridlock_lang_doc_snapshot_t* snap,
                                           const gridlock_lang_outline_sink_t* sink) {
  auto* st = static_cast<MockProviderState*>(userData);
  if (!st || !snap || !sink) return GRIDLOCK_ERR_INVALID_ARG;
  ++st->callCount;
  if (st->returnStatus != GRIDLOCK_OK) return st->returnStatus;
  if (!st->outline.empty()) {
    return sink->emit_entries(sink->sink_ctx, st->outline.data(), st->outline.size());
  }
  return GRIDLOCK_OK;
}

void GRIDLOCK_CALL mockDestroyCb(void* userData) {
  if (auto* st = static_cast<MockProviderState*>(userData)) {
    ++st->destroyCount;
  }
}

}  // namespace

class TestPluginLangProviders : public QObject {
  Q_OBJECT

 private:
  QTemporaryDir m_cfgDir;
  QByteArray m_prevCfgEnv;

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    m_prevCfgEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().loadConfig();
  }

  void cleanupTestCase() {
    if (m_prevCfgEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_prevCfgEnv);
  }

  void testPureC99HeaderCompileAndAbiCompat() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    // 1. Strict C99 pedantic compile against plugin_api.h (v2.2).
    const QString c99Consumer = QStringLiteral(
        "#include \"gridlock/plugin_api.h\"\n"
        "#include <stddef.h>\n"
        "typedef char check_ver[(GRIDLOCK_PLUGIN_API_VERSION == 0x00020002u) ? 1 : -1];\n"
        "typedef char check_host_sz[(sizeof(gridlock_host_api_t) == 184u) ? 1 : -1];\n"
        "typedef char check_lang_off[(offsetof(gridlock_host_api_t, lang) == 88u) ? 1 : -1];\n"
        "static GridLockStatus GRIDLOCK_CALL prov_doc(void* u, const gridlock_lang_doc_snapshot_t* s,\n"
        "                                             const gridlock_lang_document_sink_t* sink) {\n"
        "  (void)u; (void)s;\n"
        "  gridlock_highlight_span_t sp = { 0u, 3u, GRIDLOCK_SEM_HEADING_1, GRIDLOCK_SPAN_FLAG_BOLD };\n"
        "  return sink->emit_spans(sink->sink_ctx, &sp, 1u);\n"
        "}\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
        "    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {\n"
        "  (void)prov_doc;\n"
        "  if (!host || !out_desc || GRIDLOCK_API_VERSION_MAJOR(host->api_version) != 2u) return GRIDLOCK_ERR_ABI_MISMATCH;\n"
        "  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
        "  out_desc->struct_size = (uint32_t)sizeof(*out_desc);\n"
        "  out_desc->plugin_id_utf8 = \"test.c99.pedantic\";\n"
        "  out_desc->plugin_name_utf8 = \"C99 Pedantic\";\n"
        "  out_desc->plugin_version_utf8 = \"1.0.0\";\n"
        "  return GRIDLOCK_OK;\n"
        "}\n");
    QString err;
    const QString c99So = tmp.filePath(QStringLiteral("libpedantic_c99.so"));
    QVERIFY2(compileC99SharedPlugin(c99Consumer, c99So, &err, true), qPrintable(err));

    // 2. ABI v2.1 plugin (compiled against 0x00020001u, zero v2.2 usage) loads and fires hooks cleanly.
    const QString v21Plugin = QStringLiteral(
        "#include \"gridlock/plugin_api.h\"\n"
        "static int g_session_started = 0;\n"
        "static GridLockStatus GRIDLOCK_CALL on_start(void* ctx, const gridlock_host_api_t* host, int32_t ranks) {\n"
        "  (void)ctx;\n"
        "  g_session_started += ranks;\n"
        "  if (host && host->core && host->core->log_message) {\n"
        "    host->core->log_message(host->host_ctx, GRIDLOCK_LOG_INFO, \"v21_session_cb_ok\");\n"
        "  }\n"
        "  return GRIDLOCK_OK;\n"
        "}\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
        "    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {\n"
        "  if (!host || !out_desc || GRIDLOCK_API_VERSION_MAJOR(host->api_version) != 2u ||\n"
        "      host->struct_size < 184u) return GRIDLOCK_ERR_ABI_MISMATCH;\n"
        "  out_desc->api_version = GRIDLOCK_MAKE_API_VERSION(2u, 1u);\n"
        "  out_desc->struct_size = (uint32_t)sizeof(*out_desc);\n"
        "  out_desc->plugin_id_utf8 = \"test.compat.v21\";\n"
        "  out_desc->plugin_name_utf8 = \"Compat v2.1\";\n"
        "  out_desc->plugin_version_utf8 = \"1.0.0\";\n"
        "  out_desc->on_session_start = on_start;\n"
        "  return GRIDLOCK_OK;\n"
        "}\n");
    const QString v21So = tmp.filePath(QStringLiteral("libcompat_v21.so"));
    QVERIFY2(compileC99SharedPlugin(v21Plugin, v21So, &err, true), qPrintable(err));

    // 3. Legacy v1.0 plugin is still rejected.
    const QString v10Plugin = QStringLiteral(
        "#include \"gridlock/plugin_api.h\"\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
        "    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {\n"
        "  (void)host;\n"
        "  out_desc->api_version = GRIDLOCK_MAKE_API_VERSION(1u, 0u);\n"
        "  out_desc->struct_size = (uint32_t)sizeof(*out_desc);\n"
        "  out_desc->plugin_id_utf8 = \"test.legacy.v10\";\n"
        "  out_desc->plugin_name_utf8 = \"Legacy v1.0\";\n"
        "  out_desc->plugin_version_utf8 = \"1.0.0\";\n"
        "  return GRIDLOCK_OK;\n"
        "}\n");
    const QString v10So = tmp.filePath(QStringLiteral("liblegacy_v10.so"));
    QVERIFY2(compileC99SharedPlugin(v10Plugin, v10So, &err), qPrintable(err));

    // 4. Future minor v2.3 plugin is rejected cleanly.
    const QString v23Plugin = QStringLiteral(
        "#include \"gridlock/plugin_api.h\"\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
        "    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {\n"
        "  (void)host;\n"
        "  out_desc->api_version = GRIDLOCK_MAKE_API_VERSION(2u, 3u);\n"
        "  out_desc->struct_size = (uint32_t)sizeof(*out_desc);\n"
        "  out_desc->plugin_id_utf8 = \"test.future.v23\";\n"
        "  out_desc->plugin_name_utf8 = \"Future v2.3\";\n"
        "  out_desc->plugin_version_utf8 = \"1.0.0\";\n"
        "  return GRIDLOCK_OK;\n"
        "}\n");
    const QString v23So = tmp.filePath(QStringLiteral("libfuture_v23.so"));
    QVERIFY2(compileC99SharedPlugin(v23Plugin, v23So, &err), qPrintable(err));

    gridlock::core::plugins::PluginManager pm;
    QSignalSpy logSpy(pm.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived);
    QVERIFY2(pm.loadPluginFromPath(v21So), "ABI v2.1 plugin must load unmodified on v2.2 host");
    pm.notifySessionStarted(4);
    bool sawV21Log = false;
    for (int i = 0; i < logSpy.count(); ++i) {
      if (logSpy.at(i).at(2).toString() == QLatin1String("v21_session_cb_ok")) sawV21Log = true;
    }
    QVERIFY2(sawV21Log, "ABI v2.1 session callback must fire on v2.2 host");

    QVERIFY2(!pm.loadPluginFromPath(v10So), "ABI v1.0 plugin must be rejected");
    QVERIFY2(!pm.loadPluginFromPath(v23So), "ABI v2.3 plugin must be rejected on v2.2 host");
    QVERIFY(pm.plugins().last().errorMessage.contains(QStringLiteral("ABI minor too new")));
    pm.unloadAll();
  }

  void testProviderPriorityTrustAndCppNonInterference() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext untrustedCtx;
    untrustedCtx.bridge = &bridge;
    untrustedCtx.numericPluginId = 1u;
    untrustedCtx.pluginId = QStringLiteral("untrusted.plug");
    untrustedCtx.workspaceTrusted = false;
    const gridlock_host_api_t untrustedApi = bridge.makeHostApi(&untrustedCtx);

    MockProviderState stLow;
    MockProviderState stHigh;
    const char* exts[] = {".foo"};
    gridlock_lang_highlight_provider_desc_t desc = {};
    desc.struct_size = static_cast<uint32_t>(sizeof(desc));
    desc.priority = 10;
    desc.provider_id_utf8 = "foo.low";
    desc.extensions_utf8 = exts;
    desc.extension_count = 1u;
    desc.user_data = &stLow;
    desc.provide_document_data = &mockHighlightCb;
    desc.destroy_user_data = &mockDestroyCb;

    uint64_t handle = 0u;
    QCOMPARE(untrustedApi.lang->register_highlight_provider(untrustedApi.host_ctx, &desc, &handle),
             GRIDLOCK_ERR_PERMISSION_DENIED);
    QCOMPARE(handle, GRIDLOCK_LANG_INVALID_PROVIDER_ID);

    // Trusted plugin registers low & high priority providers via C++23 helpers + raw C API.
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 7u;
    ctx.pluginId = QStringLiteral("trusted.foo");
    ctx.workspaceTrusted = true;
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);

    QVERIFY(gridlock::plugin::hasLangApi(&api));
    const std::string_view extViews[] = {".foo"};
    const auto lowRes = gridlock::plugin::registerHighlightProvider(
        &api, "foo.low", 10, extViews, {}, &mockHighlightCb, &stLow, &mockDestroyCb);
    QVERIFY(lowRes.has_value());
    const auto highRes = gridlock::plugin::registerHighlightProvider(
        &api, "foo.high", 50, extViews, {}, &mockHighlightCb, &stHigh, &mockDestroyCb);
    QVERIFY(highRes.has_value());

    auto* reg = bridge.languageProviderRegistry();
    QCOMPARE(reg->activeHighlightProviderId(QStringLiteral("/tmp/demo.foo")), QStringLiteral("foo.high"));
    QVERIFY(!reg->hasHighlightProviderFor(QStringLiteral("/tmp/demo.cpp")));

    // Unregistering high priority restores low priority fallback and calls destroy_user_data.
    QCOMPARE(gridlock::plugin::unregisterHighlightProvider(&api, *highRes), GRIDLOCK_OK);
    QCOMPARE(stHigh.destroyCount, 1);
    QCOMPARE(reg->activeHighlightProviderId(QStringLiteral("/tmp/demo.foo")), QStringLiteral("foo.low"));

    // Non-matching `.cpp` buffer remains untouched by `.foo` provider.
    gridlock::ui::SourceCodeView cppView;
    cppView.setPluginHostBridge(&bridge);
    cppView.setCurrentFile(QStringLiteral("/tmp/demo.cpp"));
    cppView.setPlainText(QStringLiteral("int main() {\n  return 0;\n}\n"));
    cppView.refreshPluginLanguageProvidersNow();
    QVERIFY(!cppView.hasPluginHighlightProviderActive());
    QVERIFY(cppView.treeSitterService() != nullptr);
    QVERIFY(!cppView.treeSitterService()->is_external_provider_active());
    QCOMPARE(stLow.callCount, 0);

    QCOMPARE(gridlock::plugin::unregisterHighlightProvider(&api, *lowRes), GRIDLOCK_OK);
    QCOMPARE(stLow.destroyCount, 1);
  }

  void testSpansBoundsClampingCapsAndThemeRecolor() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 9u;
    ctx.pluginId = QStringLiteral("test.spans");
    ctx.workspaceTrusted = true;
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);

    // UTF-8 sample with a 3-byte symbol `€` (bytes 2..5) so mid-codepoint split is tested.
    const std::string doc = "A \xE2\x82\xAC Title\nbody line\n";
    MockProviderState st;
    st.spans = {
        {0u, 11u, GRIDLOCK_SEM_HEADING_1, GRIDLOCK_SPAN_FLAG_BOLD},    // valid line 0 heading
        {3u, 4u, GRIDLOCK_SEM_KEYWORD, GRIDLOCK_SPAN_FLAG_NONE},       // mid-UTF-8 -> aligns to [2,5)
        {5u, 5u, GRIDLOCK_SEM_STRING, GRIDLOCK_SPAN_FLAG_NONE},        // empty -> dropped
        {9u, 4u, GRIDLOCK_SEM_NUMBER, GRIDLOCK_SPAN_FLAG_NONE},        // reversed -> dropped
        {12u, 9999u, GRIDLOCK_SEM_LINK, GRIDLOCK_SPAN_FLAG_UNDERLINE}, // past EOF -> clamped to byte_len
        {999u, 1020u, GRIDLOCK_SEM_TYPE, GRIDLOCK_SPAN_FLAG_NONE},     // past EOF start -> dropped
        {0u, 1u, 9999u, GRIDLOCK_SPAN_FLAG_ITALIC},                    // unknown kind -> clamped to PLAIN
    };

    const char* exts[] = {".span"};
    gridlock_lang_highlight_provider_desc_t desc = {};
    desc.struct_size = static_cast<uint32_t>(sizeof(desc));
    desc.priority = 20;
    desc.provider_id_utf8 = "span.test";
    desc.extensions_utf8 = exts;
    desc.extension_count = 1u;
    desc.user_data = &st;
    desc.provide_document_data = &mockHighlightCb;

    uint64_t h = 0u;
    QCOMPARE(api.lang->register_highlight_provider(api.host_ctx, &desc, &h), GRIDLOCK_OK);

    const auto res = bridge.languageProviderRegistry()->evaluateDocument(
        QStringLiteral("/tmp/a.span"), QStringLiteral("plaintext"), doc, 1u);
    QVERIFY(res.matched && res.ok);
    QCOMPARE(res.spans.size(), size_t{4u});
    QCOMPARE(res.spans[1].startByte, 2u);
    QCOMPARE(res.spans[1].endByte, 5u);
    QCOMPARE(res.spans[2].endByte, static_cast<uint32_t>(doc.size()));
    QCOMPARE(res.spans[3].tokenKind, static_cast<uint16_t>(GRIDLOCK_SEM_PLAIN));

    // Cap truncation test (> GRIDLOCK_LANG_MAX_SPANS_PER_DOC).
    st.spans.assign(GRIDLOCK_LANG_MAX_SPANS_PER_DOC + 128u,
                    gridlock_highlight_span_t{0u, 1u, GRIDLOCK_SEM_KEYWORD, GRIDLOCK_SPAN_FLAG_NONE});
    const auto capped = bridge.languageProviderRegistry()->evaluateDocument(
        QStringLiteral("/tmp/a.span"), QStringLiteral("plaintext"), doc, 2u);
    QVERIFY(capped.ok && capped.spansTruncated);
    QCOMPARE(capped.spans.size(), static_cast<size_t>(GRIDLOCK_LANG_MAX_SPANS_PER_DOC));

    // Theme live recolor: dark (`solarized_dark`) <-> light (`solarized_light`) remaps semantic colors.
    st.spans = {
        {0u, 11u, GRIDLOCK_SEM_HEADING_1, GRIDLOCK_SPAN_FLAG_BOLD},
        {12u, 21u, GRIDLOCK_SEM_KEYWORD, GRIDLOCK_SPAN_FLAG_NONE},
    };
    gridlock::ui::SourceCodeView view;
    view.setPluginHostBridge(&bridge);
    view.setCurrentFile(QStringLiteral("/tmp/a.span"));
    view.setPlainText(QString::fromUtf8(doc.data(), static_cast<qsizetype>(doc.size())));
    view.refreshPluginLanguageProvidersNow();
    QVERIFY(view.hasPluginHighlightProviderActive());

    auto& tm = gridlock::core::ThemeManager::instance();
    tm.applyTheme(QStringLiteral("solarized_dark"));
    view.reloadStyle();
    const QColor darkKwColor =
        view.editorViewport()->layout_cache().resolved_char_format_at(1u, 0).foreground().color();
    const QTextCharFormat darkHdrFmt =
        view.editorViewport()->layout_cache().resolved_char_format_at(0u, 0);
    QCOMPARE(darkHdrFmt.fontWeight(), QFont::Bold);

    tm.applyTheme(QStringLiteral("solarized_light"));
    view.reloadStyle();
    const QColor lightKwColor =
        view.editorViewport()->layout_cache().resolved_char_format_at(1u, 0).foreground().color();

    QVERIFY(darkKwColor.isValid() && lightKwColor.isValid());
    QVERIFY2(darkKwColor != lightKwColor,
             "Switching dark <-> light theme must remap semantic span colors dynamically");

    // Verify WCAG AA contrast on solarized_light & solarized_dark canvas for mapped colors.
    const QColor lightCanvas(tm.paletteForTheme(QStringLiteral("solarized_light")).canvasHex);
    QVERIFY(gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(lightKwColor, lightCanvas) >= 4.5);
  }

  void testNestedLanguageInjectionWithoutTreeSitterRuntime() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 11u;
    ctx.pluginId = QStringLiteral("test.inject");
    ctx.workspaceTrusted = true;
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);

    const std::string doc =
        "HEADER\n"
        "int compute(int n) { return n + 42; }\n"
        "FOOTER\n";
    const uint32_t injStart = static_cast<uint32_t>(doc.find("int compute"));
    const uint32_t injEnd = static_cast<uint32_t>(doc.find("\nFOOTER"));

    MockProviderState st;
    st.spans = {
        {0u, 6u, GRIDLOCK_SEM_HEADING_1, GRIDLOCK_SPAN_FLAG_BOLD},
        {injEnd + 1u, static_cast<uint32_t>(doc.size() - 1u), GRIDLOCK_SEM_COMMENT, GRIDLOCK_SPAN_FLAG_NONE},
    };
    st.injections = {
        {injStart, injEnd, "cpp"},
    };

    const char* exts[] = {".inj"};
    gridlock_lang_highlight_provider_desc_t desc = {};
    desc.struct_size = static_cast<uint32_t>(sizeof(desc));
    desc.priority = 10;
    desc.provider_id_utf8 = "inj.provider";
    desc.extensions_utf8 = exts;
    desc.extension_count = 1u;
    desc.user_data = &st;
    desc.provide_document_data = &mockHighlightCb;
    uint64_t h = 0u;
    QCOMPARE(api.lang->register_highlight_provider(api.host_ctx, &desc, &h), GRIDLOCK_OK);

    gridlock::ui::SourceCodeView view;
    view.setPluginHostBridge(&bridge);
    view.setCurrentFile(QStringLiteral("/tmp/snippet.inj"));
    view.setPlainText(QString::fromUtf8(doc.data(), static_cast<qsizetype>(doc.size())));
    view.refreshPluginLanguageProvidersNow();
    QVERIFY(view.hasPluginHighlightProviderActive());

    const auto syn = view.treeSitterService()->syntax_palette();
    const auto& cache = view.editorViewport()->layout_cache();

    // Line 1 inside injected C++ range must have TreeSitterLexer tokens (`int` -> Type, `return` -> Keyword, `42` -> Number).
    const QColor intCol = cache.resolved_char_format_at(1u, 0).foreground().color();
    const int retOff = static_cast<int>(std::string("int compute(int n) { ").size());
    const QColor retCol = cache.resolved_char_format_at(1u, retOff).foreground().color();
    const int numOff = static_cast<int>(std::string("int compute(int n) { return n + ").size());
    const QColor numCol = cache.resolved_char_format_at(1u, numOff).foreground().color();
    QCOMPARE(intCol, syn.type);
    QCOMPARE(retCol, syn.keyword);
    QCOMPARE(numCol, syn.number);

    // Line 0 ("HEADER") and line 2 ("FOOTER") outside injection keep provider semantic colors, not C++ tokens.
    QCOMPARE(cache.resolved_char_format_at(0u, 0).foreground().color(), syn.function);
    QCOMPARE(cache.resolved_char_format_at(2u, 0).foreground().color(), syn.comment);

    // Also verify Python embedded injection works when GRIDLOCK_HAS_TREESITTER=0.
    const auto pySpans =
        gridlock::services::editor::PluginLanguageHighlighter::lexEmbeddedSnippet(
            "def solve(x):\n  return x + 1", "python");
    QCOMPARE(pySpans.size(), size_t{2u});
    QVERIFY(!pySpans[0].empty() && pySpans[0][0].kind == gridlock::services::editor::TokenKind::Keyword);
    QVERIFY(!pySpans[1].empty() && pySpans[1][0].kind == gridlock::services::editor::TokenKind::Keyword);
  }

  void testFoldsAndOutlineHierarchyValidationAndJump() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 15u;
    ctx.pluginId = QStringLiteral("test.fold.outline");
    ctx.workspaceTrusted = true;
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);

    const QString doc = QStringLiteral(
        "Section 1\n"   // line 0
        "  detail a\n"  // line 1
        "  Sub 1.1\n"   // line 2
        "    body\n"    // line 3
        "Section 2\n"   // line 4
        "  tail\n");    // line 5

    MockProviderState hlState;
    hlState.folds = {
        {0u, 3u, GRIDLOCK_FOLD_HEADING, GRIDLOCK_FOLD_FLAG_NONE},  // valid
        {4u, 5u, GRIDLOCK_FOLD_BLOCK, GRIDLOCK_FOLD_FLAG_NONE},    // valid
        {3u, 1u, GRIDLOCK_FOLD_BLOCK, GRIDLOCK_FOLD_FLAG_NONE},    // reversed -> dropped
        {2u, 2u, GRIDLOCK_FOLD_BLOCK, GRIDLOCK_FOLD_FLAG_NONE},    // empty -> dropped
        {0u, 99u, GRIDLOCK_FOLD_REGION, GRIDLOCK_FOLD_FLAG_NONE},  // past EOF -> dropped
    };

    MockProviderState outState;
    outState.outline = {
        {-1, 1u, GRIDLOCK_OUTLINE_HEADING, 0u, 3u, 0u, 0u, "Section 1", "top"},     // valid root (idx 0)
        {0, 2u, GRIDLOCK_OUTLINE_SECTION, 2u, 3u, 3u, 0u, "Sub 1.1", "nested"},     // valid child (idx 1, sel line 3)
        {2, 2u, GRIDLOCK_OUTLINE_SECTION, 1u, 2u, 1u, 0u, "SelfCycle", nullptr},    // self-cycle (parent == idx) -> rejected
        {99, 2u, GRIDLOCK_OUTLINE_SECTION, 1u, 2u, 1u, 0u, "BadParent", nullptr},   // forward/OOB parent -> rejected
        {2, 3u, GRIDLOCK_OUTLINE_SECTION, 1u, 2u, 1u, 0u, "OrphanChild", nullptr},  // child of rejected -> rejected
        {-1, 1u, GRIDLOCK_OUTLINE_HEADING, 4u, 5u, 99u, 0u, "Section 2", nullptr},  // valid root; OOB sel -> falls back to 4
        {-1, 1u, GRIDLOCK_OUTLINE_HEADING, 80u, 85u, 80u, 0u, "PastEof", nullptr},  // past EOF -> rejected
    };

    const char* exts[] = {".doc"};
    gridlock_lang_highlight_provider_desc_t hDesc = {};
    hDesc.struct_size = static_cast<uint32_t>(sizeof(hDesc));
    hDesc.priority = 10;
    hDesc.provider_id_utf8 = "doc.hl";
    hDesc.extensions_utf8 = exts;
    hDesc.extension_count = 1u;
    hDesc.user_data = &hlState;
    hDesc.provide_document_data = &mockHighlightCb;

    gridlock_lang_outline_provider_desc_t oDesc = {};
    oDesc.struct_size = static_cast<uint32_t>(sizeof(oDesc));
    oDesc.priority = 10;
    oDesc.provider_id_utf8 = "doc.outline";
    oDesc.extensions_utf8 = exts;
    oDesc.extension_count = 1u;
    oDesc.user_data = &outState;
    oDesc.provide_outline = &mockOutlineCb;

    uint64_t hh = 0u, oh = 0u;
    QCOMPARE(api.lang->register_highlight_provider(api.host_ctx, &hDesc, &hh), GRIDLOCK_OK);
    QCOMPARE(api.lang->register_outline_provider(api.host_ctx, &oDesc, &oh), GRIDLOCK_OK);

    gridlock::ui::SourceCodeView view;
    view.setPluginHostBridge(&bridge);
    view.setCurrentFile(QStringLiteral("/tmp/spec.doc"));
    view.setPlainText(doc);
    view.refreshPluginLanguageProvidersNow();

    // Folds: only 2 valid folds survived (`0..3` -> line 1 and `4..5` -> line 5).
    QVERIFY(view.isFoldableLine(1));
    QVERIFY(view.isFoldableLine(5));
    QVERIFY(!view.isFoldableLine(2));
    QVERIFY(!view.isFoldableLine(3));
    QVERIFY(view.foldBlockAtLine(1));
    QVERIFY(view.isLineFolded(1));

    // AST Outline panel & hierarchy + click-to-jump verification.
    gridlock::ui::AstOutlinePanel panel;
    QSignalSpy jumpSpy(&panel, &gridlock::ui::AstOutlinePanel::jumpToLineRequested);
    panel.attachToSourceCodeView(&view);

    QCOMPARE(panel.model()->rowCount(), 2);  // Section 1 + Section 2 (all invalid/cyclic entries dropped)
    const QModelIndex sec1Idx = panel.model()->index(0, 0);
    QCOMPARE(panel.model()->rowCount(sec1Idx), 1);  // Sub 1.1 nested under Section 1
    const QModelIndex sub11Idx = panel.model()->index(0, 0, sec1Idx);
    const QModelIndex sec2Idx = panel.model()->index(1, 0);

    // Sub 1.1 has selection_line = 3 (0-based) -> jumps to 1-based line 4.
    QVERIFY(panel.activateIndex(sub11Idx));
    QCOMPARE(jumpSpy.count(), 1);
    QCOMPARE(jumpSpy.at(0).at(0).toInt(), 4);
    QCOMPARE(view.currentLineNumber(), 4);

    // Section 2 had out-of-range selection_line = 99 -> fell back to start_line 4 -> jumps to 1-based line 5.
    QVERIFY(panel.activateIndex(sec2Idx));
    QCOMPARE(jumpSpy.count(), 2);
    QCOMPARE(jumpSpy.at(1).at(0).toInt(), 5);
    QCOMPARE(view.currentLineNumber(), 5);

    // EditorBreadcrumbBar custom outline symbols also surface provider outline entries and emit jump.
    gridlock::ui::EditorBreadcrumbBar crumb;
    crumb.setContext(QStringLiteral("/tmp"), view.currentFile(), QString(), doc, false);
    QVector<gridlock::ui::EditorBreadcrumbBar::CustomOutlineSymbol> crumbSyms;
    for (const auto& e : view.pluginOutlineEntries()) {
      crumbSyms.push_back({e.label,
                           gridlock::core::plugins::LanguageProviderRegistry::outlineKindLabel(e.kind),
                           static_cast<int>(e.selectionLine) + 1});
    }
    crumb.setCustomOutlineSymbols(crumbSyms);
    QSignalSpy crumbJumpSpy(&crumb, &gridlock::ui::EditorBreadcrumbBar::jumpToLineRequested);
    std::unique_ptr<QMenu> symMenu(crumb.createSymbolMenuForTesting());
    QCOMPARE(symMenu->actions().size(), 3);
    symMenu->actions().at(1)->trigger();
    QCOMPARE(crumbJumpSpy.count(), 1);
    QCOMPARE(crumbJumpSpy.at(0).at(0).toInt(), 4);

    // Stale revision rejection in both SourceCodeView and AstOutlineTreeModel.
    gridlock::core::plugins::PluginOutlineResult stale;
    stale.matched = true;
    stale.ok = true;
    stale.revision = (view.bufferEngine().revision() > 0u) ? (view.bufferEngine().revision() - 1u) : 999999u;
    QVERIFY(!view.applyPluginOutlineResult(stale));
    if (view.bufferEngine().revision() > 0u) {
      QVERIFY(!panel.model()->setPluginEntries(
          view.currentFile(), view.bufferEngine().revision() - 1u, {}));
    }
    QCOMPARE(panel.model()->rowCount(), 2);
  }

  void testRealSharedLibraryUnloadBeforeDlcloseSafety() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString v22Plugin = QStringLiteral(
        "#include \"gridlock/plugin_api.h\"\n"
        "#include <stdlib.h>\n"
        "typedef struct { int tag; } PlugState;\n"
        "static void GRIDLOCK_CALL destroy_state(void* u) { free(u); }\n"
        "static GridLockStatus GRIDLOCK_CALL provide_doc(\n"
        "    void* u, const gridlock_lang_doc_snapshot_t* s, const gridlock_lang_document_sink_t* sink) {\n"
        "  (void)u;\n"
        "  if (s->byte_len >= 5u) {\n"
        "    gridlock_highlight_span_t sp = { 0u, 5u, GRIDLOCK_SEM_HEADING_1, GRIDLOCK_SPAN_FLAG_BOLD };\n"
        "    sink->emit_spans(sink->sink_ctx, &sp, 1u);\n"
        "  }\n"
        "  gridlock_fold_range_t f = { 0u, 2u, GRIDLOCK_FOLD_HEADING, GRIDLOCK_FOLD_FLAG_NONE };\n"
        "  sink->emit_folds(sink->sink_ctx, &f, 1u);\n"
        "  return GRIDLOCK_OK;\n"
        "}\n"
        "static GridLockStatus GRIDLOCK_CALL provide_outline(\n"
        "    void* u, const gridlock_lang_doc_snapshot_t* s, const gridlock_lang_outline_sink_t* sink) {\n"
        "  (void)u; (void)s;\n"
        "  gridlock_outline_entry_t e = { -1, 1u, GRIDLOCK_OUTLINE_HEADING, 0u, 2u, 0u, 0u, \"Root\", \"v22\" };\n"
        "  return sink->emit_entries(sink->sink_ctx, &e, 1u);\n"
        "}\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
        "    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {\n"
        "  if (!host || !out_desc || GRIDLOCK_API_VERSION_MAJOR(host->api_version) != 2u ||\n"
        "      GRIDLOCK_API_VERSION_MINOR(host->api_version) < 2u || !host->lang) {\n"
        "    return GRIDLOCK_ERR_ABI_MISMATCH;\n"
        "  }\n"
        "  const char* exts[] = { \".v22\" };\n"
        "  PlugState* s1 = (PlugState*)calloc(1, sizeof(PlugState));\n"
        "  PlugState* s2 = (PlugState*)calloc(1, sizeof(PlugState));\n"
        "  gridlock_lang_highlight_provider_desc_t hd = { 0 };\n"
        "  hd.struct_size = (uint32_t)sizeof(hd);\n"
        "  hd.priority = 100;\n"
        "  hd.provider_id_utf8 = \"v22.so.hl\";\n"
        "  hd.extensions_utf8 = exts;\n"
        "  hd.extension_count = 1u;\n"
        "  hd.user_data = s1;\n"
        "  hd.provide_document_data = provide_doc;\n"
        "  hd.destroy_user_data = destroy_state;\n"
        "  uint64_t hh = 0u, oh = 0u;\n"
        "  if (host->lang->register_highlight_provider(host->host_ctx, &hd, &hh) != GRIDLOCK_OK) {\n"
        "    free(s1); free(s2); return GRIDLOCK_ERR_UNSUPPORTED;\n"
        "  }\n"
        "  gridlock_lang_outline_provider_desc_t od = { 0 };\n"
        "  od.struct_size = (uint32_t)sizeof(od);\n"
        "  od.priority = 100;\n"
        "  od.provider_id_utf8 = \"v22.so.out\";\n"
        "  od.extensions_utf8 = exts;\n"
        "  od.extension_count = 1u;\n"
        "  od.user_data = s2;\n"
        "  od.provide_outline = provide_outline;\n"
        "  od.destroy_user_data = destroy_state;\n"
        "  if (host->lang->register_outline_provider(host->host_ctx, &od, &oh) != GRIDLOCK_OK) {\n"
        "    free(s2); return GRIDLOCK_ERR_UNSUPPORTED;\n"
        "  }\n"
        "  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
        "  out_desc->struct_size = (uint32_t)sizeof(*out_desc);\n"
        "  out_desc->plugin_id_utf8 = \"test.v22.live_unload\";\n"
        "  out_desc->plugin_name_utf8 = \"Live Unload v2.2\";\n"
        "  out_desc->plugin_version_utf8 = \"1.0.0\";\n"
        "  return GRIDLOCK_OK;\n"
        "}\n");
    QString err;
    const QString soPath = tmp.filePath(QStringLiteral("libv22_live_unload.so"));
    QVERIFY2(compileC99SharedPlugin(v22Plugin, soPath, &err, true), qPrintable(err));

    gridlock::core::plugins::PluginManager pm;
    QVERIFY2(pm.loadPluginFromPath(soPath), "v2.2 shared library plugin must load cleanly");
    auto* reg = pm.hostBridge()->languageProviderRegistry();
    QCOMPARE(reg->highlightProviderCount(), size_t{1u});
    QCOMPARE(reg->outlineProviderCount(), size_t{1u});

    gridlock::ui::SourceCodeView view;
    view.resize(640, 320);
    view.setPluginHostBridge(pm.hostBridge());
    view.setCurrentFile(QStringLiteral("/tmp/live.v22"));
    view.setPlainText(QStringLiteral("Title\nLine 1\nLine 2\n"));
    view.refreshPluginLanguageProvidersNow();

    gridlock::ui::AstOutlinePanel panel;
    panel.attachToSourceCodeView(&view);

    QVERIFY(view.hasPluginHighlightProviderActive());
    QVERIFY(view.isFoldableLine(1));
    QCOMPARE(panel.model()->rowCount(), 1);

    // Unload plugin -> must purge providers and clear cached spans/folds/outline BEFORE dlclose().
    pm.unloadAll();
    QCOMPARE(reg->highlightProviderCount(), size_t{0u});
    QCOMPARE(reg->outlineProviderCount(), size_t{0u});
    QVERIFY(!view.hasPluginHighlightProviderActive());
    QVERIFY(!view.hasPluginOutlineEntries());
    QCOMPARE(panel.model()->rowCount(), 0);

    // Subsequent edits and repaints after dlclose() must execute with zero crash.
    view.appendPlainText(QStringLiteral("after unload edit"));
    view.refreshPluginLanguageProvidersNow();
    view.repaint();
    QApplication::processEvents();
    QVERIFY(!view.hasPluginHighlightProviderActive());
  }

  void testTreeSitterServiceHonorsAbiV22PluginAdapterForFooExtension() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 55u;
    ctx.pluginId = QStringLiteral("test.foo.outline");
    ctx.workspaceTrusted = true;
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);

    MockProviderState st;
    st.folds = {{0u, 2u, GRIDLOCK_FOLD_HEADING, GRIDLOCK_FOLD_FLAG_NONE}};
    st.outline = {
        {-1, 1u, GRIDLOCK_OUTLINE_HEADING, 0u, 2u, 0u, 0u, "FooRoot", "v22"},
        {0, 2u, GRIDLOCK_OUTLINE_FUNCTION, 1u, 2u, 1u, 0u, "foo_fn", nullptr},
    };

    const char* exts[] = {".foo"};
    gridlock_lang_highlight_provider_desc_t hd{};
    hd.struct_size = static_cast<uint32_t>(sizeof(hd));
    hd.priority = 10;
    hd.provider_id_utf8 = "foo.hl";
    hd.extensions_utf8 = exts;
    hd.extension_count = 1u;
    hd.user_data = &st;
    hd.provide_document_data = &mockHighlightCb;

    gridlock_lang_outline_provider_desc_t od{};
    od.struct_size = static_cast<uint32_t>(sizeof(od));
    od.priority = 10;
    od.provider_id_utf8 = "foo.out";
    od.extensions_utf8 = exts;
    od.extension_count = 1u;
    od.user_data = &st;
    od.provide_outline = &mockOutlineCb;

    uint64_t hh = 0u, oh = 0u;
    QCOMPARE(api.lang->register_highlight_provider(api.host_ctx, &hd, &hh), GRIDLOCK_OK);
    QCOMPARE(api.lang->register_outline_provider(api.host_ctx, &od, &oh), GRIDLOCK_OK);

    auto adapter = std::make_shared<gridlock::services::editor::PluginLanguageAstOutlineAdapter>(
        bridge.languageProviderRegistry());
    auto& tsReg = gridlock::services::editor::LanguageAstOutlineRegistry::instance();
    tsReg.registerProvider(adapter);
    const auto unreg = qScopeGuard([&]() { tsReg.unregisterProvider(adapter.get()); });

    gridlock::core::editor::BufferEngine fooEng("* FooRoot\n  fn foo_fn\n  end\n");
    const auto fooSyms = gridlock::services::editor::TreeSitterService::extractSymbols(
        fooEng.piece_table(), gridlock::services::editor::EditorLanguage::PlainText, "/tmp/a.foo");
    QCOMPARE(fooSyms.size(), size_t{2u});
    QCOMPARE(fooSyms[0].name, std::string("FooRoot"));
    QCOMPARE(fooSyms[1].name, std::string("foo_fn"));
    QCOMPARE(fooSyms[1].line, size_t{1u});

    const auto fooFolds = gridlock::services::editor::TreeSitterService::extractFoldSpans(
        fooEng.piece_table(), gridlock::services::editor::EditorLanguage::PlainText, "/tmp/a.foo");
    QCOMPARE(fooFolds.size(), size_t{1u});
    QCOMPARE(fooFolds[0].start_line, size_t{0u});
    QCOMPARE(fooFolds[0].end_line, size_t{2u});

    // Built-in .cpp remains completely unaffected.
    gridlock::core::editor::BufferEngine cppEng("int alpha() {\n  return 1;\n}\n");
    const auto cppSyms = gridlock::services::editor::TreeSitterService::extractSymbols(
        cppEng.piece_table(), gridlock::services::editor::EditorLanguage::Cpp, "/tmp/a.cpp");
    QCOMPARE(cppSyms.size(), size_t{1u});
    QCOMPARE(cppSyms[0].name, std::string("alpha"));
  }
};

QTEST_MAIN(TestPluginLangProviders)
#include "test_plugin_lang_providers.moc"
