/**
 * @file test_treesitter_service.cpp
 * @brief Offscreen Qt6 tests for `TreeSitterService` language detection, async C++ highlighting,
 *        and rapid multi-revision snapshot coalescing (Milestone 3A).
 */

#include "core/editor/BufferEngine.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QFontDatabase>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <string>

namespace {

using gridlock::core::editor::BufferEngine;
using gridlock::services::editor::EditorLanguage;
using gridlock::services::editor::TokenKind;
using gridlock::services::editor::TreeSitterService;
using gridlock::ui::editor::EditorViewport;

class TreeSitterServiceTests : public QObject {
  Q_OBJECT

 private slots:
  void testLanguageAutoDetection() {
    QCOMPARE(TreeSitterService::detect_from_filename("src/solver/kernel.cpp"), EditorLanguage::Cpp);
    QCOMPARE(TreeSitterService::detect_from_filename("include/api.h"), EditorLanguage::Cpp);
    QCOMPARE(TreeSitterService::detect_from_filename("src/legacy.c"), EditorLanguage::C);
    QCOMPARE(TreeSitterService::detect_from_filename("sim/stencil_omp.f90"),
             EditorLanguage::Fortran);
    QCOMPARE(TreeSitterService::detect_from_filename("scripts/init.lua"), EditorLanguage::Lua);
    QCOMPARE(TreeSitterService::detect_from_filename("arch/boot.s"), EditorLanguage::Assembly);
    QCOMPARE(TreeSitterService::detect_from_filename("arch/entry.S"), EditorLanguage::Assembly);
    QCOMPARE(TreeSitterService::detect_from_filename("docs/Roadmap.md"), EditorLanguage::Markdown);
    QCOMPARE(TreeSitterService::detect_from_filename("CHANGELOG.MD"), EditorLanguage::Markdown);
    QCOMPARE(TreeSitterService::detect_from_filename("guide.markdown"), EditorLanguage::Markdown);
    QCOMPARE(TreeSitterService::detect_from_filename("page.mdx"), EditorLanguage::Markdown);
    QCOMPARE(TreeSitterService::detect_from_filename("notes.mkd"), EditorLanguage::Markdown);
    QCOMPARE(TreeSitterService::language_display_name(EditorLanguage::Markdown),
             std::string_view("Markdown"));
    QCOMPARE(TreeSitterService::detect_from_filename("notes/README.txt"),
             EditorLanguage::PlainText);
  }

  void testAsyncCppHighlightingPopulatesTextLayoutCache() {
    const char* cpp_src =
        "#include <mpi.h>\n"
        "// rank entry point\n"
        "int launch_rank(size_t count) {\n"
        "  const char* tag = \"grid\";\n"
        "  return 42;\n"
        "}\n";
    BufferEngine engine(cpp_src);
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 320);
    viewport.show();

    TreeSitterService service;
    QSignalSpy spy(&service, &TreeSitterService::highlightBatchApplied);
    service.set_language(EditorLanguage::Cpp);
    service.attach(&engine, &viewport);

    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);
    QCOMPARE(service.last_applied_revision(), engine.revision());

    const auto has_kind = [&](size_t line, TokenKind target) {
      const auto spans = service.spans_for_line(line);
      return std::any_of(spans.begin(), spans.end(),
                         [target](const auto& sp) { return sp.kind == target; });
    };

    QVERIFY(has_kind(0, TokenKind::Preprocessor));
    QVERIFY(has_kind(1, TokenKind::Comment));
    QVERIFY(has_kind(2, TokenKind::Type));
    QVERIFY(has_kind(2, TokenKind::Function));
    QVERIFY(has_kind(3, TokenKind::Keyword));
    QVERIFY(has_kind(3, TokenKind::String));
    QVERIFY(has_kind(4, TokenKind::Keyword));
    QVERIFY(has_kind(4, TokenKind::Number));

    // Verify TextLayoutCache received non-empty FormatRange spans on highlighted lines!
    QVERIFY(!viewport.layout_cache().line_formats(0).isEmpty());
    QVERIFY(!viewport.layout_cache().line_formats(2).isEmpty());
    QVERIFY(!viewport.layout_cache().line_formats(3).isEmpty());
  }

  void testRapidMultiRevisionCoalescing() {
    BufferEngine engine("int v = 0;\n");
    EditorViewport viewport(&engine);
    TreeSitterService service;
    service.set_language(EditorLanguage::Cpp);

    QSignalSpy spy(&service, &TreeSitterService::highlightBatchApplied);
    service.attach(&engine, &viewport);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);
    const size_t initial_passes = service.completed_parse_count();

    // Pause worker briefly while firing 10 rapid edits on the UI thread, then resume:
    // all 10 rapid edits coalesce into ONE background parse pass for the latest revision!
    service.set_worker_paused(true);
    engine.set_cursor(engine.byte_length());
    for (int i = 0; i < 10; ++i) {
      engine.insert_text("int extra_" + std::to_string(i) + " = 1;\n");
    }
    const uint64_t target_rev = engine.revision();
    service.set_worker_paused(false);

    QTRY_COMPARE_WITH_TIMEOUT(service.last_applied_revision(), target_rev, 2000);
    QCOMPARE(service.completed_parse_count() - initial_passes, size_t{1});
    QVERIFY(!viewport.layout_cache().line_formats(10).isEmpty());
  }

  void testMarkdownHighlightingHeadingsFencesInlineCodeLinksEmphasisAndTasks() {
    namespace HighlightStyle = gridlock::services::editor::HighlightStyle;
    const char* md_src =
        "# Title Heading\n"
        "### Subsection\n"
        "```bash\n"
        "# not a markdown heading\n"
        "echo **not_bold**\n"
        "```\n"
        "Use `inline_code` with **bold**, *italic*, ~~strike~~, and my_var_name.\n"
        "See [GridLock](https://example.org/gridlock) for details.\n"
        "- [x] Completed task\n"
        "- [ ] Pending task\n"
        "> Quoted text\n";
    BufferEngine engine(md_src);
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 360);
    viewport.show();

    TreeSitterService service;
    QSignalSpy spy(&service, &TreeSitterService::highlightBatchApplied);
    service.set_language(EditorLanguage::Markdown);
    service.attach(&engine, &viewport);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);

    const auto has_span = [&](size_t line, TokenKind kind, uint8_t style = HighlightStyle::None) {
      const auto spans = service.spans_for_line(line);
      return std::any_of(spans.begin(), spans.end(), [kind, style](const auto& sp) {
        return sp.kind == kind && ((style == HighlightStyle::None) || ((sp.style_flags & style) == style));
      });
    };

    // Line 0: `# Title Heading` -> muted `#` + bold Keyword heading
    QVERIFY(has_span(0, TokenKind::Comment));
    QVERIFY(has_span(0, TokenKind::Keyword, HighlightStyle::Bold));
    // Line 1: `### Subsection` -> muted `###` + bold Function heading (distinct from H1/H2)
    QVERIFY(has_span(1, TokenKind::Function, HighlightStyle::Bold));
    // Line 2: ```bash -> Preprocessor fence + bold Type info string
    QVERIFY(has_span(2, TokenKind::Preprocessor));
    QVERIFY(has_span(2, TokenKind::Type, HighlightStyle::Bold));
    // Line 3: `# not a markdown heading` inside fence -> String only, never Keyword/Bold heading
    QVERIFY(has_span(3, TokenKind::String));
    QVERIFY(!has_span(3, TokenKind::Keyword, HighlightStyle::Bold));
    // Line 5: closing ``` -> Preprocessor fence
    QVERIFY(has_span(5, TokenKind::Preprocessor));
    // Line 6: inline code, bold, italic, strikethrough, and snake_case guard
    QVERIFY(has_span(6, TokenKind::String));
    QVERIFY(has_span(6, TokenKind::Type, HighlightStyle::Bold));
    QVERIFY(has_span(6, TokenKind::Preprocessor, HighlightStyle::Italic));
    QVERIFY(has_span(6, TokenKind::Comment, HighlightStyle::StrikeOut));
    // Confirm `my_var_name` was NOT highlighted as italic
    const std::string line6 = engine.line_text(6);
    const size_t snake_pos = line6.find("my_var_name");
    QVERIFY(snake_pos != std::string::npos);
    for (const auto& sp : service.spans_for_line(6)) {
      QVERIFY(sp.byte_start + sp.byte_len <= snake_pos || sp.byte_start >= snake_pos + 11);
    }
    // Line 7: [GridLock](https://example.org/gridlock)
    QVERIFY(has_span(7, TokenKind::Function));
    QVERIFY(has_span(7, TokenKind::String, HighlightStyle::Underline));
    // Line 8-9: task list markers `[x]` and `[ ]`
    QVERIFY(has_span(8, TokenKind::Operator, HighlightStyle::Bold));
    QVERIFY(has_span(8, TokenKind::String, HighlightStyle::Bold));
    QVERIFY(has_span(9, TokenKind::Keyword, HighlightStyle::Bold));
    // Line 10: blockquote `> Quoted text`
    QVERIFY(has_span(10, TokenKind::Operator, HighlightStyle::Bold));
    QVERIFY(has_span(10, TokenKind::Comment, HighlightStyle::Italic));

    // Verify QTextLayout::FormatRange received bold weight on heading line 0
    const auto fmts0 = viewport.layout_cache().line_formats(0);
    QVERIFY(std::any_of(fmts0.begin(), fmts0.end(), [](const QTextLayout::FormatRange& r) {
      return r.format.fontWeight() == QFont::Bold;
    }));
  }

  void testOdinZigRustDetectionLiveConfigTogglesAndSemanticPrecedence() {
    using gridlock::core::ConfigManager;
    using gridlock::core::TreeSitterConfig;
    using gridlock::core::TreeSitterHighlightMode;
    using gridlock::core::TreeSitterLanguageConfig;

    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restore = qScopeGuard([hadPrevCfg, prevCfg]() {
      if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg); else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      ConfigManager::instance().loadConfig();
    });
    ConfigManager::instance().loadConfig();

    // 1. Language detection for Odin, Zig (.zig, .zon), Rust (.rs), plus custom extension override.
    QCOMPARE(TreeSitterService::detect_from_filename("src/kernel.odin"), EditorLanguage::Odin);
    QCOMPARE(TreeSitterService::detect_from_filename("src/solver.zig"), EditorLanguage::Zig);
    QCOMPARE(TreeSitterService::detect_from_filename("build.zig.zon"), EditorLanguage::Zig);
    QCOMPARE(TreeSitterService::detect_from_filename("src/main.rs"), EditorLanguage::Rust);
    QCOMPARE(TreeSitterService::language_id(EditorLanguage::Odin), std::string_view("odin"));
    QCOMPARE(TreeSitterService::language_id(EditorLanguage::Zig), std::string_view("zig"));
    QCOMPARE(TreeSitterService::language_id(EditorLanguage::Rust), std::string_view("rust"));

    TreeSitterConfig extCfg;
    TreeSitterLanguageConfig customOdin = *TreeSitterConfig::builtInLanguage(QStringLiteral("odin"));
    customOdin.extensions.append(QStringLiteral(".myodin"));
    extCfg.languageOverrides.insert(QStringLiteral("odin"), customOdin);
    QCOMPARE(TreeSitterService::detect_from_filename("demo/test.myodin", &extCfg), EditorLanguage::Odin);

    // 2. Async lexical highlighting for Odin, Zig, and Rust + live ConfigManager toggle refresh.
    const char* odin_src =
        "package main\n"
        "// odin comment\n"
        "#force_inline\n"
        "compute :: proc(x: i32) -> i32 { return x + 1 }\n";
    BufferEngine engine(odin_src);
    EditorViewport viewport(&engine);
    TreeSitterService service;
    QSignalSpy spy(&service, &TreeSitterService::highlightBatchApplied);
    service.set_language(EditorLanguage::Odin);
    service.attach(&engine, &viewport);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);
    QVERIFY(!service.spans_for_line(0).empty());
    QVERIFY(!service.spans_for_line(2).empty());
    QVERIFY(!service.spans_for_line(3).empty());

    // Live per-language highlight toggle off immediately clears Odin highlights.
    const int beforeCount = spy.count();
    TreeSitterConfig tsCfg = ConfigManager::instance().treeSitterConfig();
    TreeSitterLanguageConfig odinOff = *TreeSitterConfig::builtInLanguage(QStringLiteral("odin"));
    odinOff.highlight = false;
    tsCfg.languageOverrides.insert(QStringLiteral("odin"), odinOff);
    ConfigManager::instance().saveTreeSitterConfig(tsCfg);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > beforeCount, 2000);
    QCOMPARE(service.last_highlight_mode(), TreeSitterHighlightMode::Plain);
    QVERIFY(service.spans_for_line(0).empty());
    QVERIFY(viewport.layout_cache().line_formats(0).isEmpty());

    // Re-enable Odin highlight and test on_missing_grammar = 'plain' vs 'fallback'.
    const int beforePlain = spy.count();
    TreeSitterConfig plainCfg;
    plainCfg.onMissingGrammar = QStringLiteral("plain");
    ConfigManager::instance().saveTreeSitterConfig(plainCfg);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > beforePlain, 2000);
    QCOMPARE(service.last_highlight_mode(), TreeSitterHighlightMode::Plain);
    QVERIFY(service.spans_for_line(3).empty());

    const int beforeFallback = spy.count();
    TreeSitterConfig fallbackCfg;
    fallbackCfg.onMissingGrammar = QStringLiteral("fallback");
    ConfigManager::instance().saveTreeSitterConfig(fallbackCfg);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > beforeFallback, 2000);
    QCOMPARE(service.last_highlight_mode(), TreeSitterHighlightMode::LexicalFallback);
    QVERIFY(!service.spans_for_line(3).empty());

    // Verify Zig and Rust lexing directly.
    const int beforeZig = spy.count();
    BufferEngine zigEngine("const std = @import(\"std\");\npub fn add(a: u32) u32 { return a; }\n");
    EditorViewport zigVp(&zigEngine);
    service.detach();
    service.set_language(EditorLanguage::Zig);
    service.attach(&zigEngine, &zigVp);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > beforeZig, 2000);
    QVERIFY(!service.spans_for_line(0).empty());
    QVERIFY(!service.spans_for_line(1).empty());

    const int beforeRust = spy.count();
    BufferEngine rustEngine("#[inline]\npub fn solve(n: usize) -> Result<i32, String> { Ok(n as i32) }\n");
    EditorViewport rustVp(&rustEngine);
    service.detach();
    service.set_language(EditorLanguage::Rust);
    service.attach(&rustEngine, &rustVp);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > beforeRust, 2000);
    QVERIFY(!service.spans_for_line(0).empty());
    QVERIFY(!service.spans_for_line(1).empty());

    // 3. prefer_lsp_semantic = true vs false overlay precedence in EditorViewport / TextLayoutCache.
    BufferEngine cppEngine("int compute(int x) { return x; }\n");
    EditorViewport cppVp(&cppEngine);
    service.detach();
    service.set_language(EditorLanguage::Cpp);
    const int beforeCpp = spy.count();
    service.attach(&cppEngine, &cppVp);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > beforeCpp, 2000);

    // Apply an LSP semantic token overlapping "compute" (col 4, len 7) with Macro category (distinct color).
    gridlock::core::LspSemanticToken semTok;
    semTok.line = 0;
    semTok.startCharUtf16 = 4;
    semTok.lengthUtf16 = 7;
    semTok.category = gridlock::core::LspSemanticTokenCategory::Macro;
    cppVp.set_semantic_highlighting_enabled(true);
    cppVp.apply_semantic_tokens({semTok});

    TreeSitterConfig semWinsCfg;
    semWinsCfg.preferLspSemantic = true;
    ConfigManager::instance().saveTreeSitterConfig(semWinsCfg);
    QVERIFY(cppVp.prefer_lsp_semantic());
    const QColor colWhenSemWins = cppVp.layout_cache().resolved_char_format_at(0, 5).foreground().color();

    TreeSitterConfig tsWinsCfg;
    tsWinsCfg.preferLspSemantic = false;
    ConfigManager::instance().saveTreeSitterConfig(tsWinsCfg);
    QVERIFY(!cppVp.prefer_lsp_semantic());
    const QColor colWhenTsWins = cppVp.layout_cache().resolved_char_format_at(0, 5).foreground().color();

    QCOMPARE(colWhenTsWins, service.syntax_palette().function);
    QVERIFY2(colWhenSemWins != colWhenTsWins,
             "prefer_lsp_semantic true vs false must flip overlapping token color precedence");
  }

  void testBackendReportingMaxFileSizeAndUntrustedWorkspaceGrammarGuard() {
    using gridlock::core::ConfigManager;
    using gridlock::core::TreeSitterConfig;
    using gridlock::core::TreeSitterHighlightMode;
    using gridlock::core::TreeSitterLanguageConfig;
    using gridlock::services::editor::TreeSitterBackend;

    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restore = qScopeGuard([hadPrevCfg, prevCfg]() {
      if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg); else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      ConfigManager::instance().loadConfig();
    });
    ConfigManager::instance().loadConfig();

    // 1. Honest backend reporting matches compile-time GRIDLOCK_HAS_TREESITTER state.
#if defined(GRIDLOCK_HAS_TREESITTER) && GRIDLOCK_HAS_TREESITTER
    QVERIFY(TreeSitterService::compiled_with_treesitter());
#else
    QVERIFY(!TreeSitterService::compiled_with_treesitter());
#endif

    // 2. Fallback vs plain backend reporting and max_file_size_kb Tree-sitter cutoff.
    std::string mediumCpp;
    for (int i = 0; i < 80; ++i) {
      mediumCpp += "int compute_row_" + std::to_string(i) + "(int x) {\n  return x + " + std::to_string(i) + ";\n}\n";
    }
    QVERIFY(mediumCpp.size() > 2048);

    BufferEngine engine(mediumCpp);
    EditorViewport viewport(&engine);
    TreeSitterService service;
    QSignalSpy spy(&service, &TreeSitterService::highlightBatchApplied);
    service.set_language(EditorLanguage::Cpp);
    service.attach(&engine, &viewport);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);

    if (!TreeSitterService::compiled_with_treesitter()) {
      QCOMPARE(service.active_backend(), TreeSitterBackend::BuiltInLexer);
      QCOMPARE(service.active_backend_name(), std::string_view("BuiltInLexer"));
      QCOMPARE(service.last_highlight_mode(), TreeSitterHighlightMode::LexicalFallback);
    }
    QVERIFY(!service.spans_for_line(0).empty());
    QVERIFY(!service.extractFoldSpans().empty());

    // max_file_size_kb = 1 KB disables Tree-sitter parsing/folds for the >2 KB buffer
    // (falling back to LexicalFallback under "fallback", or Plain under "plain").
    TreeSitterConfig smallCapCfg;
    smallCapCfg.maxFileSizeKb = 1;
    smallCapCfg.onMissingGrammar = QStringLiteral("fallback");
    QCOMPARE(smallCapCfg.resolveHighlightMode(QStringLiteral("cpp"), mediumCpp.size(), true),
             TreeSitterHighlightMode::LexicalFallback);
    QCOMPARE(smallCapCfg.resolveHighlightMode(QStringLiteral("cpp"), 256, true),
             TreeSitterHighlightMode::TreeSitter);

    const int beforeSizeCut = spy.count();
    smallCapCfg.onMissingGrammar = QStringLiteral("plain");
    ConfigManager::instance().saveTreeSitterConfig(smallCapCfg);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > beforeSizeCut, 2000);
    QCOMPARE(service.last_highlight_mode(), TreeSitterHighlightMode::Plain);
    QCOMPARE(service.active_backend(), TreeSitterBackend::Plain);
    QCOMPARE(service.active_backend_name(), std::string_view("Plain"));
    QVERIFY(service.spans_for_line(0).empty());
    QVERIFY(service.extractFoldSpans().empty());

    // Raising max_file_size_kb and setting "fallback" restores BuiltInLexer highlighting and folds.
    const int beforeRestore = spy.count();
    TreeSitterConfig restoredCfg;
    restoredCfg.maxFileSizeKb = 64;
    restoredCfg.onMissingGrammar = QStringLiteral("fallback");
    ConfigManager::instance().saveTreeSitterConfig(restoredCfg);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > beforeRestore, 2000);
    if (!TreeSitterService::compiled_with_treesitter()) {
      QCOMPARE(service.active_backend(), TreeSitterBackend::BuiltInLexer);
    }
    QVERIFY(!service.spans_for_line(0).empty());
    QVERIFY(!service.extractFoldSpans().empty());

    const int beforePlain = spy.count();
    TreeSitterConfig plainCfg;
    plainCfg.maxFileSizeKb = 64;
    plainCfg.onMissingGrammar = QStringLiteral("plain");
    ConfigManager::instance().saveTreeSitterConfig(plainCfg);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > beforePlain, 2000);
    if (!TreeSitterService::compiled_with_treesitter()) {
      QCOMPARE(service.active_backend(), TreeSitterBackend::Plain);
      QVERIFY(service.spans_for_line(0).empty());
    }

    // 3. Workspace trust guard: never resolve/dlopen a grammar .so inside an untrusted workspace.
    QTemporaryDir untrustedWs;
    QTemporaryDir externalGrammarDir;
    QVERIFY(untrustedWs.isValid());
    QVERIFY(externalGrammarDir.isValid());

    const QString wsSoPath = QDir(untrustedWs.path()).filePath(QStringLiteral("libtree-sitter-cpp.so"));
    {
      QFile f(wsSoPath);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("not-a-real-elf");
    }
    const QString extSoPath = QDir(externalGrammarDir.path()).filePath(QStringLiteral("libtree-sitter-cpp.so"));
    {
      QFile f(extSoPath);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("not-a-real-elf");
    }

    QVERIFY(!TreeSitterService::is_grammar_path_trusted(wsSoPath, untrustedWs.path(), false));
    QVERIFY(TreeSitterService::is_grammar_path_trusted(wsSoPath, untrustedWs.path(), true));
    QVERIFY(TreeSitterService::is_grammar_path_trusted(extSoPath, untrustedWs.path(), false));

    TreeSitterConfig wsGrammarCfg;
    TreeSitterLanguageConfig cppWs = *TreeSitterConfig::builtInLanguage(QStringLiteral("cpp"));
    cppWs.grammarPath = wsSoPath;
    wsGrammarCfg.languageOverrides.insert(QStringLiteral("cpp"), cppWs);

    QVERIFY(TreeSitterService::resolve_grammar_path(EditorLanguage::Cpp, wsGrammarCfg, untrustedWs.path(), false).isEmpty());
    QVERIFY(!TreeSitterService::resolve_grammar_path(EditorLanguage::Cpp, wsGrammarCfg, untrustedWs.path(), true).isEmpty());

    TreeSitterConfig dirScanCfg;
    dirScanCfg.grammarDirs = {untrustedWs.path(), externalGrammarDir.path()};
    const QString resolvedWhenUntrusted =
        TreeSitterService::resolve_grammar_path(EditorLanguage::Cpp, dirScanCfg, untrustedWs.path(), false);
    QCOMPARE(QFileInfo(resolvedWhenUntrusted).canonicalFilePath(), QFileInfo(extSoPath).canonicalFilePath());

    // Symlink placed inside untrusted workspace pointing outside must still be rejected.
    const QString wsSymlinkPath = QDir(untrustedWs.path()).filePath(QStringLiteral("link_cpp.so"));
    if (QFile::link(extSoPath, wsSymlinkPath)) {
      QVERIFY(!TreeSitterService::is_grammar_path_trusted(wsSymlinkPath, untrustedWs.path(), false));
    }
  }
};

}  // namespace

int run_treesitter_service(int argc, char** argv) {
  TreeSitterServiceTests tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_treesitter_service.moc"
