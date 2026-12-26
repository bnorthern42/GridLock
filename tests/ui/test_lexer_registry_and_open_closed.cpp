/**
 * @file test_lexer_registry_and_open_closed.cpp
 * @brief Offscreen Qt6 tests verifying `LexerLanguageRegistry` parity (including `.nasm`,
 *        `.rs`, `.zig`, `.odin`, `.cpp`, `.f90`, aliases, and ABI v2.2 plugin injection layering)
 *        plus an end-to-end Open/Closed `.toy` language proof spanning all 5 extensible registries
 *        (`RefactorRegistry`, `FileIconProvider`, `LexerLanguageRegistry`,
 *        `LanguageAstOutlineRegistry`, and `CodeFormatterService`) with zero core dispatcher edits.
 */

#include <QAction>
#include <QImage>
#include <QMenu>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/language/LanguageProviderRegistry.hpp"
#include "core/refactor/ILanguageRefactorProvider.hpp"
#include "core/refactor/RefactorRegistry.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/languages/ScopedRefactorAction.hpp"
#include "services/editor/CodeFormatterService.hpp"
#include "services/editor/LanguageAstOutlineProvider.hpp"
#include "services/editor/TreeSitterLexer.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/views/editor/EditorRefactorController.hpp"
#include "ui/views/editor/PluginLanguageHighlighter.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/explorer/FileIconProvider.hpp"
#include "ScopedEnvGuard.hpp"

#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace gridlock::core::editor;
using namespace gridlock::core::plugins;
using namespace gridlock::core::refactor;
using namespace gridlock::services::editor;
using namespace gridlock::ui;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

bool hasToken(std::string_view line,
              const std::vector<HighlightSpan>& spans,
              std::string_view expectedText,
              TokenKind expectedKind) {
  for (const HighlightSpan& sp : spans) {
    if (sp.kind != expectedKind) continue;
    if (sp.byte_start + sp.byte_len <= line.size() &&
        line.substr(sp.byte_start, sp.byte_len) == expectedText) {
      return true;
    }
  }
  return false;
}

// Synthetic ABI v2.2 `.foo` plugin highlight provider emitting a heading span + a `"cpp"` injection.
GridLockStatus GRIDLOCK_CALL syntheticFooHighlightCb(void*,
                                                     const gridlock_lang_doc_snapshot_t* snap,
                                                     const gridlock_lang_document_sink_t* sink) {
  if (!snap || !sink || !snap->utf8_text) return GRIDLOCK_ERR_INVALID_ARG;
  const std::string_view text(snap->utf8_text, snap->byte_len);
  const size_t nl = text.find('\n');
  if (nl != std::string_view::npos && nl > 0 && sink->emit_spans) {
    const gridlock_highlight_span_t hdr{0u, static_cast<uint32_t>(nl), GRIDLOCK_SEM_HEADING_1,
                                        GRIDLOCK_SPAN_FLAG_BOLD};
    const GridLockStatus rc = sink->emit_spans(sink->sink_ctx, &hdr, 1u);
    if (rc != GRIDLOCK_OK) return rc;
  }
  const size_t bodyStart = (nl == std::string_view::npos) ? 0u : (nl + 1u);
  if (bodyStart < text.size() && sink->emit_injections) {
    const gridlock_injection_span_t inj{static_cast<uint32_t>(bodyStart),
                                        static_cast<uint32_t>(text.size()), "cpp"};
    const GridLockStatus rc = sink->emit_injections(sink->sink_ctx, &inj, 1u);
    if (rc != GRIDLOCK_OK) return rc;
  }
  return GRIDLOCK_OK;
}

}  // namespace

class TestLexerRegistryAndOpenClosed final : public QObject {
  Q_OBJECT

 private slots:
  void testBuiltInLexerTokenParityAndAliases() {
    auto& reg = LexerLanguageRegistry::instance();
    LexerLanguageRegistry::registerBuiltInLexerLanguages();

    // 1. Alias resolution checks (`"c++"` -> `"cpp"`, `"rs"` -> `"rust"`, `"f90"` -> `"fortran"`).
    auto checkAlias = [&](QStringView alias, QStringView expectedId) {
      const auto spec = reg.findByAlias(alias);
      QVERIFY2(spec != nullptr, qPrintable(alias.toString()));
      QCOMPARE(spec->languageId, expectedId.toString());
    };
    checkAlias(u"c++", u"cpp");
    checkAlias(u"C++", u"cpp");
    checkAlias(u"rs", u"rust");
    checkAlias(u"f90", u"fortran");
    checkAlias(u"f95", u"fortran");
    checkAlias(u"nasm", u"nasm");
    checkAlias(u"md", u"markdown");
    checkAlias(u"yml", u"yaml");

    // 2. NASM token parity under built-in lexer (`GRIDLOCK_HAS_TREESITTER=0` safe).
    {
      const std::string nasm =
          "%define LIMIT 0x10\n"
          "msg db \"a;b\", 10h ; trailing comment\n"
          "mov rax, rdi\n";
      std::vector<std::vector<HighlightSpan>> lines;
      detail::lex_snippet_for_alias(nasm, "nasm", lines);
      QCOMPARE(lines.size(), size_t{4});
      QVERIFY(hasToken("%define LIMIT 0x10", lines[0], "%define", TokenKind::Preprocessor));
      QVERIFY(hasToken("%define LIMIT 0x10", lines[0], "0x10", TokenKind::Number));
      QVERIFY(hasToken("msg db \"a;b\", 10h ; trailing comment", lines[1], "\"a;b\"",
                       TokenKind::String));
      QVERIFY(hasToken("msg db \"a;b\", 10h ; trailing comment", lines[1], "10h",
                       TokenKind::Number));
      QVERIFY(hasToken("msg db \"a;b\", 10h ; trailing comment", lines[1], "; trailing comment",
                       TokenKind::Comment));
      QVERIFY(hasToken("mov rax, rdi", lines[2], "mov", TokenKind::Keyword));
      QVERIFY(hasToken("mov rax, rdi", lines[2], "rax", TokenKind::Register));
      QVERIFY(hasToken("mov rax, rdi", lines[2], "rdi", TokenKind::Register));
    }

    // 3. Rust, Zig, Odin comments, attributes/builtins, strings, keywords, types.
    {
      const std::string rs = "#[inline]\nfn calc(x: i32) -> String { let s = \"ok\"; /* c */ }\n";
      std::vector<std::vector<HighlightSpan>> lines;
      detail::lex_snippet_for_alias(rs, "rs", lines);
      QVERIFY(hasToken("#[inline]", lines[0], "#[inline]", TokenKind::Preprocessor));
      const std::string_view l1 = "fn calc(x: i32) -> String { let s = \"ok\"; /* c */ }";
      QVERIFY(hasToken(l1, lines[1], "fn", TokenKind::Keyword));
      QVERIFY(hasToken(l1, lines[1], "i32", TokenKind::Type));
      QVERIFY(hasToken(l1, lines[1], "String", TokenKind::Type));
      QVERIFY(hasToken(l1, lines[1], "\"ok\"", TokenKind::String));
      QVERIFY(hasToken(l1, lines[1], "/* c */", TokenKind::Comment));
    }
    {
      const std::string zig = "const std = @import(\"std\"); // note\npub fn run(n: u32) void {}\n";
      std::vector<std::vector<HighlightSpan>> lines;
      detail::lex_snippet_for_alias(zig, "zig", lines);
      const std::string_view l0 = "const std = @import(\"std\"); // note";
      QVERIFY(hasToken(l0, lines[0], "const", TokenKind::Keyword));
      QVERIFY(hasToken(l0, lines[0], "@import", TokenKind::Preprocessor));
      QVERIFY(hasToken(l0, lines[0], "\"std\"", TokenKind::String));
      QVERIFY(hasToken(l0, lines[0], "// note", TokenKind::Comment));
      QVERIFY(hasToken("pub fn run(n: u32) void {}", lines[1], "u32", TokenKind::Type));
    }
    {
      const std::string odin = "#partial switch x {} // comment\nproc(a: int) -> f64 { s := \"hi\" }\n";
      std::vector<std::vector<HighlightSpan>> lines;
      detail::lex_snippet_for_alias(odin, "odin", lines);
      QVERIFY(hasToken("#partial switch x {} // comment", lines[0], "#partial",
                       TokenKind::Preprocessor));
      QVERIFY(hasToken("#partial switch x {} // comment", lines[0], "// comment",
                       TokenKind::Comment));
      const std::string_view l1 = "proc(a: int) -> f64 { s := \"hi\" }";
      QVERIFY(hasToken(l1, lines[1], "proc", TokenKind::Keyword));
      QVERIFY(hasToken(l1, lines[1], "int", TokenKind::Type));
      QVERIFY(hasToken(l1, lines[1], "f64", TokenKind::Type));
      QVERIFY(hasToken(l1, lines[1], "\"hi\"", TokenKind::String));
    }

    // 4. C++ and Fortran parity.
    {
      const std::string cpp = "#include <vector>\nint main() { return 42; } // end\n";
      std::vector<std::vector<HighlightSpan>> lines;
      detail::lex_snippet_for_alias(cpp, "c++", lines);
      QVERIFY(hasToken("#include <vector>", lines[0], "#include", TokenKind::Preprocessor));
      QVERIFY(hasToken("#include <vector>", lines[0], "<vector>", TokenKind::String));
      const std::string_view l1 = "int main() { return 42; } // end";
      QVERIFY(hasToken(l1, lines[1], "int", TokenKind::Type));
      QVERIFY(hasToken(l1, lines[1], "return", TokenKind::Keyword));
      QVERIFY(hasToken(l1, lines[1], "42", TokenKind::Number));
      QVERIFY(hasToken(l1, lines[1], "// end", TokenKind::Comment));
    }
    {
      const std::string f90 = "SUBROUTINE step(n) ! comment\n  INTEGER :: n\nEND SUBROUTINE\n";
      std::vector<std::vector<HighlightSpan>> lines;
      detail::lex_snippet_for_alias(f90, "f90", lines);
      QVERIFY(hasToken("SUBROUTINE step(n) ! comment", lines[0], "SUBROUTINE", TokenKind::Keyword));
      QVERIFY(hasToken("SUBROUTINE step(n) ! comment", lines[0], "! comment", TokenKind::Comment));
      QVERIFY(hasToken("  INTEGER :: n", lines[1], "INTEGER", TokenKind::Type));
    }
  }

  void testAbiV22PluginPrecedenceAndInjectedCppLayering() {
    PluginHostBridge bridge;
    PluginBindingContext bindCtx;
    bindCtx.bridge = &bridge;
    bindCtx.numericPluginId = 77u;
    bindCtx.pluginId = QStringLiteral("test.foo");
    bindCtx.workspaceTrusted = true;
    gridlock_host_api_t api = bridge.makeHostApi(&bindCtx);
    QVERIFY(api.lang != nullptr);

    const char* exts[] = {".foo"};
    gridlock_lang_highlight_provider_desc_t desc{};
    desc.struct_size = static_cast<uint32_t>(sizeof(desc));
    desc.priority = 10;
    desc.provider_id_utf8 = "test.foo.highlight";
    desc.extensions_utf8 = exts;
    desc.extension_count = 1u;
    desc.provide_document_data = &syntheticFooHighlightCb;
    uint64_t handle = 0u;
    QCOMPARE(api.lang->register_highlight_provider(api.host_ctx, &desc, &handle), GRIDLOCK_OK);
    auto cleanup = qScopeGuard([&]() {
      if (handle != 0u) (void)api.lang->unregister_highlight_provider(api.host_ctx, handle);
    });

    auto* pluginReg = bridge.languageProviderRegistry();
    QVERIFY(pluginReg != nullptr);
    QVERIFY(pluginReg->hasHighlightProviderFor(QStringLiteral("/tmp/demo.foo"), QStringLiteral("foo")));

    const std::string doc = "# Foo Title\nint answer() { return 42; }\n";
    const PluginDocumentDataResult eval =
        pluginReg->evaluateDocument(QStringLiteral("/tmp/demo.foo"), QStringLiteral("foo"), doc, 1u);
    QVERIFY(eval.matched && eval.ok);
    QCOMPARE(eval.spans.size(), size_t{1});
    QCOMPARE(eval.injections.size(), size_t{1});
    QCOMPARE(eval.injections[0].langId, std::string("cpp"));

    const SyntaxPalette pal;
    const auto perLine = PluginLanguageHighlighter::buildLineFormats(
        doc, eval, pal, QColor(Qt::white), true);
    QVERIFY(perLine.size() >= size_t{2});
    QVERIFY(!perLine[0].isEmpty());  // Plugin heading span on line 0
    // Line 1 inside injected C++ range must carry layered TreeSitterLexer token formats (`int`, `return`, `42`).
    QVERIFY(perLine[1].size() >= 3);
    bool sawKeyword = false;
    bool sawNumber = false;
    bool sawType = false;
    for (const auto& r : perLine[1]) {
      if (r.format.foreground().color() == pal.keyword) sawKeyword = true;
      if (r.format.foreground().color() == pal.number) sawNumber = true;
      if (r.format.foreground().color() == pal.type) sawType = true;
    }
    QVERIFY(sawType);
    QVERIFY(sawKeyword);
    QVERIFY(sawNumber);
  }

  void testEndToEndOpenClosedToyLanguageAcrossAllRegistries() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& lexerReg = LexerLanguageRegistry::instance();
    auto& outlineReg = LanguageAstOutlineRegistry::instance();

    // 1. Synthetic `.toy` outline provider (for TreeSitterService via Prompt 668 registry).
    class ToyOutlineProvider final : public ILanguageAstOutlineProvider {
     public:
      [[nodiscard]] std::vector<std::string_view> languageIds() const override {
        return {"toy", "toylang"};
      }
      [[nodiscard]] bool matches(std::string_view filePath,
                                 std::string_view languageId) const override {
        return filePath.ends_with(".toy") ||
               ILanguageAstOutlineProvider::matches(filePath, languageId);
      }
      [[nodiscard]] std::vector<AstSymbol> extractSymbols(const PieceTable&,
                                                          std::string_view utf8Text,
                                                          std::string_view,
                                                          std::string_view) const override {
        std::vector<AstSymbol> out;
        const size_t pos = utf8Text.find("toyfn ");
        if (pos != std::string_view::npos) {
          AstSymbol sym;
          sym.name = "compute";
          sym.kind = AstSymbolKind::Function;
          sym.line = 0;
          sym.start_byte = pos;
          sym.end_byte = utf8Text.size();
          out.push_back(std::move(sym));
        }
        return out;
      }
      [[nodiscard]] std::vector<FoldSpan> extractFoldSpans(const PieceTable&,
                                                           std::string_view utf8Text,
                                                           std::string_view,
                                                           std::string_view) const override {
        if (utf8Text.find("toyfn ") == std::string_view::npos) return {};
        return {FoldSpan{0u, 2u, 0u, FoldSpanKind::Function, false}};
      }
    };

    // 2. Synthetic `.toy` refactor provider with declarative ActionInputSpec.
    class ToyRefactorProvider final : public ILanguageRefactorProvider {
     public:
      ToyRefactorProvider() {
        ActionDescriptor desc;
        desc.id = QStringLiteral("toy.replace_token");
        desc.title = QStringLiteral("Toy Replace Token...");
        desc.category = QStringLiteral("Convert");
        desc.requirement = AnalysisRequirement::SyntaxTree;
        desc.inputSpec = ActionInputSpec{ActionInputKind::CustomIdentifier,
                                         QStringLiteral("Toy Replace"),
                                         QStringLiteral("New token:"),
                                         QStringLiteral("spark"),
                                         QStringLiteral("toyReplacePrompt")};
        desc.accessibleName = QStringLiteral("Toy Replace Token");
        m_actions.push_back(std::make_shared<ScopedRefactorAction>(
            std::move(desc), QStringLiteral("toy"),
            [](const RefactorContext& ctx) {
              return ScopedRefactorAction::requireNonEmptySelection(ctx);
            },
            [](std::string_view, const RefactorContext& ctx, const ActionArguments& args,
               std::stop_token) -> PlanResult {
              const auto* c = std::get_if<CustomActionArgs>(&args);
              if (!c || c->payload.isEmpty()) {
                return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                                     QStringLiteral("Missing payload.")});
              }
              RefactorPlan plan;
              plan.title = QStringLiteral("Toy Replace");
              plan.requiresPreview = false;
              plan.documents.push_back(
                  DocumentEdit{ctx.document.id, ctx.document.revision,
                               {TextEdit{ctx.selection, c->payload.toUtf8()}}});
              return plan;
            }));
      }
      [[nodiscard]] QString languageId() const override { return QStringLiteral("toy"); }
      [[nodiscard]] QStringList supportedExtensions() const override {
        return {QStringLiteral(".toy")};
      }
      [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override {
        return m_actions;
      }

     private:
      std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
    };

    auto toyOutline = std::make_shared<ToyOutlineProvider>();
    outlineReg.registerProvider(toyOutline);

    FileIconDescriptor toyIcon;
    toyIcon.id = QStringLiteral("toy");
    toyIcon.extensions = {QStringLiteral(".toy")};
    toyIcon.kind = FileIconKind::Badge;
    toyIcon.badgeLabel = QStringLiteral("TOY");
    toyIcon.badgeFontPixelSize = 5;
    toyIcon.darkHex = QStringLiteral("#ec4899");
    toyIcon.lightHex = QStringLiteral("#db2777");
    QVERIFY(FileIconProvider::registerIcon(toyIcon));

    LexerLanguageSpec toyLex;
    toyLex.languageId = QStringLiteral("toy");
    toyLex.displayName = QStringLiteral("Toy");
    toyLex.aliases = {QStringLiteral("toylang")};
    toyLex.extensions = {QStringLiteral(".toy")};
    toyLex.lineCommentPrefixes = {QStringLiteral("%%")};
    toyLex.keywords = {"toyfn", "give"};
    toyLex.types = {"num"};
    QVERIFY(lexerReg.registerLanguage(toyLex));

    FormatterDescriptor toyFmt;
    toyFmt.id = QStringLiteral("toy-fmt");
    toyFmt.extensions = {QStringLiteral("toy")};
    toyFmt.executable = QStringLiteral("toyfmt");
    CodeFormatterService::registerFormatter(toyFmt);

    auto cleanup = qScopeGuard([&]() {
      outlineReg.unregisterProvider(toyOutline.get());
      (void)FileIconProvider::unregisterIcon(u"toy");
      (void)lexerReg.unregisterLanguage(u"toy");
      (void)CodeFormatterService::unregisterFormatter(QStringLiteral("toy-fmt"));
    });

    // A. RefactorRegistry + EditorRefactorController menu discovery + declarative ActionInputSpec + undo.
    RefactorRegistry toyRefactorReg;
    QVERIFY(toyRefactorReg.registerProvider(std::make_unique<ToyRefactorProvider>()));

    const QString toyCode =
        QStringLiteral("toyfn compute(a: num) %% header\n  give \"ok\"\nend\n");
    SourceCodeView view;
    view.resize(640, 260);
    view.setCurrentFile(QStringLiteral("/tmp/demo.toy"));
    view.setSourceCode(toyCode);
    view.setSelectionRange(1, 6, 1, 13);  // `compute`

    QMenu menu;
    EditorRefactorController::populateRefactorMenu(&menu, &view, nullptr, nullptr, &toyRefactorReg);
    QAction* toyAct = nullptr;
    for (QAction* a : menu.actions()) {
      if (a && a->objectName() == QLatin1String("refactorAction_toy.replace_token")) {
        toyAct = a;
        break;
      }
    }
    QVERIFY(toyAct != nullptr);
    QVERIFY(toyAct->isEnabled());
    QCOMPARE(toyAct->property("accessibleName").toString(), QStringLiteral("Toy Replace Token"));

    const auto* toyProv = toyRefactorReg.providerForExtension(u".toy");
    QVERIFY(toyProv != nullptr);
    const auto args = EditorRefactorController::buildArgumentsFromInput(
        toyProv->actions().front()->descriptor().inputSpec, QStringLiteral("solve"));
    QVERIFY(args.has_value());
    QVERIFY(EditorRefactorController::executeServiceAction(
        &view, u"toy.replace_token", *args, nullptr, nullptr, &toyRefactorReg));
    QVERIFY(view.toPlainText().startsWith(QStringLiteral("toyfn solve(")));
    view.undo();
    QCOMPARE(view.toPlainText(), toyCode);

    // B. FileIconProvider resolves `.toy` to distinct non-null badge icon.
    FileIconProvider iconProvider;
    QCOMPARE(FileIconProvider::iconKeyForName(u"demo.toy", false), QStringLiteral("toy"));
    const QImage toyImg =
        iconProvider.iconForName(QStringLiteral("demo.toy"), false).pixmap(QSize(16, 16), 2.0).toImage();
    const QImage fallbackImg =
        iconProvider.iconForName(QStringLiteral("demo.xyzunknown"), false)
            .pixmap(QSize(16, 16), 2.0)
            .toImage();
    QVERIFY(!toyImg.isNull() && toyImg != fallbackImg);

    // C. LexerLanguageRegistry detects `.toy`, resolves alias `"toylang"`, and tokenizes comments/strings/keywords.
    const auto detected = lexerReg.detectLanguage(u"/tmp/demo.toy");
    QVERIFY(detected != nullptr && detected->languageId == QLatin1String("toy"));
    const auto byAlias = lexerReg.findByAlias(u"toylang");
    QVERIFY(byAlias != nullptr && byAlias->languageId == QLatin1String("toy"));

    const auto embedded = PluginLanguageHighlighter::lexEmbeddedSnippet(
        toyCode.toStdString(), "toylang");
    QCOMPARE(embedded.size(), size_t{4});
    QVERIFY(hasToken("toyfn compute(a: num) %% header", embedded[0], "toyfn", TokenKind::Keyword));
    QVERIFY(hasToken("toyfn compute(a: num) %% header", embedded[0], "num", TokenKind::Type));
    QVERIFY(hasToken("toyfn compute(a: num) %% header", embedded[0], "%% header",
                     TokenKind::Comment));
    QVERIFY(hasToken("  give \"ok\"", embedded[1], "give", TokenKind::Keyword));
    QVERIFY(hasToken("  give \"ok\"", embedded[1], "\"ok\"", TokenKind::String));

    // D. TreeSitterService outline & folds + CodeFormatterService registry resolve `.toy` cleanly.
    BufferEngine eng;
    eng.load_text(toyCode.toStdString());
    const auto syms = TreeSitterService::extractSymbols(
        eng.piece_table(), EditorLanguage::PlainText, "/tmp/demo.toy");
    QCOMPARE(syms.size(), size_t{1});
    QCOMPARE(syms[0].name, std::string("compute"));
    const auto folds = TreeSitterService::extractFoldSpans(
        eng.piece_table(), EditorLanguage::PlainText, "/tmp/demo.toy");
    QCOMPARE(folds.size(), size_t{1});

    QVERIFY(CodeFormatterService::supportsFile(QStringLiteral("/tmp/demo.toy")));
    const auto fmt = CodeFormatterService::findFormatterForFile(QStringLiteral("/tmp/demo.toy"));
    QVERIFY(fmt != nullptr && fmt->descriptor().id == QLatin1String("toy-fmt"));

    // E. Verify clean unregister restores pre-test state.
    cleanup.dismiss();
    outlineReg.unregisterProvider(toyOutline.get());
    QVERIFY(FileIconProvider::unregisterIcon(u"toy"));
    QVERIFY(lexerReg.unregisterLanguage(u"toy"));
    QVERIFY(CodeFormatterService::unregisterFormatter(QStringLiteral("toy-fmt")));

    QCOMPARE(FileIconProvider::iconKeyForName(u"demo.toy", false), QStringLiteral("file"));
    QCOMPARE(lexerReg.detectLanguage(u"/tmp/demo.toy"), nullptr);
    QCOMPARE(lexerReg.findByAlias(u"toylang"), nullptr);
    QVERIFY(!CodeFormatterService::supportsFile(QStringLiteral("/tmp/demo.toy")));
  }
};

QTEST_MAIN(TestLexerRegistryAndOpenClosed)
#include "test_lexer_registry_and_open_closed.moc"
