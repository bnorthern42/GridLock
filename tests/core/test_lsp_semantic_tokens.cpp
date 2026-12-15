/**
 * @file test_lsp_semantic_tokens.cpp
 * @brief Unit tests for LSP 3.17 Semantic Tokens 5-tuple delta decoding, `SemanticTokensDelta`
 *        patch application, modifier bitmask mapping, layered `EditorViewport` styling, and
 *        `clangd` `textDocument/inactiveRegions` preprocessor dimming.
 */

#include "../../src/core/editor/BufferEngine.hpp"
#include "../../src/core/lsp/ClangdLspClient.hpp"
#include "../../src/core/lsp/LspSemanticTokenTypes.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/editor/EditorViewport.hpp"

#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTextCharFormat>
#include <QTextLayout>
#include <QtTest/QtTest>

using namespace gridlock::core;
using namespace gridlock::ui::editor;

class TestLspSemanticTokens : public QObject {
  Q_OBJECT

 private slots:
  void testFiveTupleDeltaDecodingAndMultilineSplit();
  void testSemanticTokensDeltaPatching();
  void testModifierBitmaskMappingAndCapabilities();
  void testLayeredViewportModifiersAndInactiveDimming();
};

void TestLspSemanticTokens::testFiveTupleDeltaDecodingAndMultilineSplit() {
  const QJsonObject serverCaps{
      {QStringLiteral("semanticTokensProvider"),
       QJsonObject{
           {QStringLiteral("legend"),
            QJsonObject{
                {QStringLiteral("tokenTypes"),
                 QJsonArray{QStringLiteral("keyword"), QStringLiteral("variable"),
                            QStringLiteral("method"), QStringLiteral("comment")}},
                {QStringLiteral("tokenModifiers"),
                 QJsonArray{QStringLiteral("readonly"), QStringLiteral("deduced"),
                            QStringLiteral("virtual"), QStringLiteral("deprecated"),
                            QStringLiteral("usedAsMutableReference")}},
            }},
       }},
  };
  const LspSemanticTokensLegend legend =
      LspSemanticTokensLegend::fromInitializeCapabilities(serverCaps);

  // Token 0: line 1, col 2, len 4 ("auto"), type 0 (keyword), mod bit 1 (deduced) -> 0b00010 = 2
  // Token 1: same line (deltaLine 0), deltaStart 5 -> col 7, len 3 ("val"), type 1 (variable), mod bit 0 (readonly) = 1
  // Token 2: deltaLine 2 -> line 3, col 4, len 6 ("stepIt"), type 2 (method), mod bits 2|3 (virtual|deprecated) = 12
  // Token 3: deltaLine 1 -> line 4, col 0, len 11 ("/* multi\n*/"), type 3 (comment), mod 0
  const QVector<uint32_t> raw = {
      1u, 2u, 4u,  0u, 2u,   // line 1, col 2..6
      0u, 5u, 3u,  1u, 1u,   // line 1, col 7..10
      2u, 4u, 6u,  2u, 12u,  // line 3, col 4..10
      1u, 0u, 11u, 3u, 0u,   // line 4..5 multiline comment ("/* multi" = 8 chars + '\n' + "*/" = 2 chars)
  };

  const QStringList lines = {
      QStringLiteral("// header"),
      QStringLiteral("  auto val = 42;"),
      QStringLiteral(""),
      QStringLiteral("    stepIt();"),
      QStringLiteral("/* multi"),
      QStringLiteral("*/"),
  };

  const QVector<LspSemanticToken> decoded =
      lsp_semantic_tokens::decodeSemanticTokens(raw, legend, &lines);
  QCOMPARE(decoded.size(), 5);

  QCOMPARE(decoded[0].line, 1);
  QCOMPARE(decoded[0].startCharUtf16, 2);
  QCOMPARE(decoded[0].lengthUtf16, 4);
  QCOMPARE(decoded[0].category, LspSemanticTokenCategory::Keyword);
  QCOMPARE(decoded[0].modifiers, LspSemanticModifier::Deduced);

  QCOMPARE(decoded[1].line, 1);
  QCOMPARE(decoded[1].startCharUtf16, 7);
  QCOMPARE(decoded[1].lengthUtf16, 3);
  QCOMPARE(decoded[1].category, LspSemanticTokenCategory::Variable);
  QCOMPARE(decoded[1].modifiers, LspSemanticModifier::Readonly);

  QCOMPARE(decoded[2].line, 3);
  QCOMPARE(decoded[2].startCharUtf16, 4);
  QCOMPARE(decoded[2].lengthUtf16, 6);
  QCOMPARE(decoded[2].category, LspSemanticTokenCategory::Method);
  QCOMPARE(decoded[2].modifiers,
           LspSemanticModifier::Virtual | LspSemanticModifier::Deprecated);

  // Multiline token split cleanly across line 4 (len 8) and line 5 (len 2):
  QCOMPARE(decoded[3].line, 4);
  QCOMPARE(decoded[3].startCharUtf16, 0);
  QCOMPARE(decoded[3].lengthUtf16, 8);
  QCOMPARE(decoded[3].category, LspSemanticTokenCategory::Comment);

  QCOMPARE(decoded[4].line, 5);
  QCOMPARE(decoded[4].startCharUtf16, 0);
  QCOMPARE(decoded[4].lengthUtf16, 2);
  QCOMPARE(decoded[4].category, LspSemanticTokenCategory::Comment);
}

void TestLspSemanticTokens::testSemanticTokensDeltaPatching() {
  // Initial 3 tokens (15 uint32s):
  QVector<uint32_t> stream = {
      0u, 0u, 3u, 15u, 0u,
      0u, 4u, 3u, 8u,  0u,
      1u, 2u, 5u, 12u, 0u,
  };

  // Apply two simultaneous pre-edit-indexed edits:
  // 1) Replace element [6] (deltaStart 4 -> 6) and [7] (len 3 -> 5): start=6, deleteCount=2, data=[6, 5]
  // 2) Insert a new 5-tuple at start=10, deleteCount=0, data=[0, 12, 4, 8, 8]
  const QJsonObject deltaPayload{
      {QStringLiteral("resultId"), QStringLiteral("res-2")},
      {QStringLiteral("edits"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("start"), 10},
               {QStringLiteral("deleteCount"), 0},
               {QStringLiteral("data"), QJsonArray{0, 12, 4, 8, 8}},
           },
           QJsonObject{
               {QStringLiteral("start"), 6},
               {QStringLiteral("deleteCount"), 2},
               {QStringLiteral("data"), QJsonArray{6, 5}},
           },
       }},
  };

  QString resultId;
  QVERIFY(lsp_semantic_tokens::applySemanticTokensDelta(&stream, deltaPayload, &resultId));
  QCOMPARE(resultId, QStringLiteral("res-2"));
  const QVector<uint32_t> expected = {
      0u, 0u,  3u, 15u, 0u,
      0u, 6u,  5u, 8u,  0u,
      0u, 12u, 4u, 8u,  8u,
      1u, 2u,  5u, 12u, 0u,
  };
  QCOMPARE(stream, expected);

  // Out-of-bounds edit must fail safely without mutating `stream`:
  const QJsonObject badDelta{
      {QStringLiteral("edits"),
       QJsonArray{QJsonObject{{QStringLiteral("start"), 18}, {QStringLiteral("deleteCount"), 5}}}},
  };
  QVERIFY(!lsp_semantic_tokens::applySemanticTokensDelta(&stream, badDelta, nullptr));
  QCOMPARE(stream, expected);
}

void TestLspSemanticTokens::testModifierBitmaskMappingAndCapabilities() {
  const QJsonObject caps = ClangdLspClient::buildInitializeCapabilitiesJson();
  const QJsonObject td = caps.value(QStringLiteral("textDocument")).toObject();
  const QJsonObject sem = td.value(QStringLiteral("semanticTokens")).toObject();
  QCOMPARE(sem.value(QStringLiteral("overlappingTokenSupport")).toBool(), false);
  QCOMPARE(sem.value(QStringLiteral("multilineTokenSupport")).toBool(), true);
  QVERIFY(sem.value(QStringLiteral("requests"))
              .toObject()
              .value(QStringLiteral("full"))
              .toObject()
              .value(QStringLiteral("delta"))
              .toBool());
  QVERIFY(sem.value(QStringLiteral("requests")).toObject().value(QStringLiteral("range")).toBool());
  QVERIFY(td.value(QStringLiteral("inactiveRegionsCapabilities"))
              .toObject()
              .value(QStringLiteral("inactiveRegions"))
              .toBool());

  const auto legend = LspSemanticTokensLegend::fromLegendStrings(
      {QStringLiteral("parameter")},
      {QStringLiteral("usedAsMutableReference"), QStringLiteral("readonly"),
       QStringLiteral("static")});
  QCOMPARE(legend.mapTokenType(0u), LspSemanticTokenCategory::Parameter);
  QCOMPARE(legend.mapModifierMask(0b101u),
           LspSemanticModifier::UsedAsMutableReference | LspSemanticModifier::Static);
}

void TestLspSemanticTokens::testLayeredViewportModifiersAndInactiveDimming() {
  editor::BufferEngine engine;
  // Line 0: "auto x = compute(buf);"
  // Line 1: "#if 0"
  // Line 2: "int dead_code = 1;"
  // Line 3: "#endif"
  engine.load_text("auto x = compute(buf);\n#if 0\nint dead_code = 1;\n#endif");

  EditorViewport vp(&engine);
  vp.resize(640, 240);

  // Seed Tree-sitter-style base syntax format on Line 0 ("auto" as DemiBold keyword purple)
  // and Line 2 ("int" as base type gold).
  QTextCharFormat kwBase;
  kwBase.setForeground(QColor(0xC6, 0x78, 0xDD));
  kwBase.setFontWeight(QFont::DemiBold);
  vp.layout_cache().set_line_formats(0, {QTextLayout::FormatRange{0, 4, kwBase}});

  QTextCharFormat typeBase;
  typeBase.setForeground(QColor(0xE5, 0xC0, 0x7B));
  vp.layout_cache().set_line_formats(2, {QTextLayout::FormatRange{0, 3, typeBase}});

  // Layer LSP semantic tokens on Line 0:
  // - [0..4) "auto": Deduced
  // - [5..6) "x": Readonly variable
  // - [9..16) "compute": Virtual + Deprecated method
  // - [17..20) "buf": UsedAsMutableReference parameter
  QVector<LspSemanticToken> tokens = {
      LspSemanticToken{.line = 0,
                       .startCharUtf16 = 0,
                       .lengthUtf16 = 4,
                       .modifiers = LspSemanticModifier::Deduced,
                       .category = LspSemanticTokenCategory::Keyword},
      LspSemanticToken{.line = 0,
                       .startCharUtf16 = 5,
                       .lengthUtf16 = 1,
                       .modifiers = LspSemanticModifier::Readonly,
                       .category = LspSemanticTokenCategory::Variable},
      LspSemanticToken{
          .line = 0,
          .startCharUtf16 = 9,
          .lengthUtf16 = 7,
          .modifiers = LspSemanticModifier::Virtual | LspSemanticModifier::Deprecated,
          .category = LspSemanticTokenCategory::Method},
      LspSemanticToken{.line = 0,
                       .startCharUtf16 = 17,
                       .lengthUtf16 = 3,
                       .modifiers = LspSemanticModifier::UsedAsMutableReference,
                       .category = LspSemanticTokenCategory::Parameter},
  };
  vp.apply_semantic_tokens(tokens);

  const auto darkPal = ThemeManager::semanticTokenPaletteForPolarity(true);

  const QTextCharFormat autoFmt = vp.layout_cache().resolved_char_format_at(0, 1);
  QCOMPARE(autoFmt.foreground().color(), darkPal.deducedType);
  QVERIFY(autoFmt.fontItalic());
  QCOMPARE(autoFmt.fontWeight(), static_cast<int>(QFont::DemiBold));  // Preserved from base!

  const QTextCharFormat readonlyFmt = vp.layout_cache().resolved_char_format_at(0, 5);
  QCOMPARE(readonlyFmt.foreground().color(), darkPal.readonlySymbol);

  const QTextCharFormat virtDepFmt = vp.layout_cache().resolved_char_format_at(0, 11);
  QCOMPARE(virtDepFmt.foreground().color(), darkPal.virtualMethod);
  QVERIFY(virtDepFmt.fontItalic());
  QVERIFY(virtDepFmt.fontStrikeOut());

  const QTextCharFormat mutRefFmt = vp.layout_cache().resolved_char_format_at(0, 18);
  QCOMPARE(mutRefFmt.underlineStyle(), QTextCharFormat::DashUnderline);
  QCOMPARE(mutRefFmt.underlineColor(), darkPal.mutableRefUnderline);

  // Parse a clangd `textDocument/inactiveRegions` notification dimming Line 2 (`[2:0, 3:0)` half-open):
  const QJsonObject inactiveParams{
      {QStringLiteral("textDocument"),
       QJsonObject{{QStringLiteral("uri"), QStringLiteral("file:///tmp/demo.cpp")}}},
      {QStringLiteral("regions"),
       QJsonArray{
           QJsonObject{
               {QStringLiteral("start"),
                QJsonObject{{QStringLiteral("line"), 2}, {QStringLiteral("character"), 0}}},
               {QStringLiteral("end"),
                QJsonObject{{QStringLiteral("line"), 3}, {QStringLiteral("character"), 0}}},
           },
       }},
  };
  QString parsedPath;
  const QVector<LspRange> inactiveRanges =
      lsp_semantic_tokens::parseInactiveRegionsNotification(inactiveParams, &parsedPath);
  QCOMPARE(parsedPath, QStringLiteral("/tmp/demo.cpp"));
  QCOMPARE(inactiveRanges.size(), 1);

  vp.set_inactive_ranges(inactiveRanges);
  QVERIFY(!vp.is_line_inactive(0));
  QVERIFY(!vp.is_line_inactive(1));
  QVERIFY(vp.is_line_inactive(2));
  QVERIFY(!vp.is_line_inactive(3));  // `#endif` line excluded by half-open `end.character == 0`!

  // Both colored keyword ("int" at col 1) and plain identifier ("dead_code" at col 5) on Line 2
  // are dimmed to ~45% alpha (115 / 255), while Line 0 remains opaque (255):
  QCOMPARE(vp.layout_cache().resolved_char_format_at(0, 1).foreground().color().alpha(), 255);
  QCOMPARE(vp.layout_cache().resolved_char_format_at(2, 1).foreground().color().alpha(), 115);
  QCOMPARE(vp.layout_cache().resolved_char_format_at(2, 5).foreground().color().alpha(), 115);

  // Switch viewport to Light theme polarity and verify live re-tinting + ~45% alpha preservation:
  EditorViewportPalette lightVpPal;
  lightVpPal.background = QColor(0xF5, 0xF6, 0xF8);
  lightVpPal.foreground = QColor(0x1E, 0x29, 0x3B);
  vp.set_palette_colors(lightVpPal);

  const auto lightPal = ThemeManager::semanticTokenPaletteForPolarity(false);
  QCOMPARE(vp.layout_cache().resolved_char_format_at(0, 1).foreground().color(),
           lightPal.deducedType);
  QCOMPARE(vp.layout_cache().resolved_char_format_at(2, 5).foreground().color().alpha(), 115);

  // Disabling the preference toggle restores pure base syntax formatting without dimming:
  vp.set_semantic_highlighting_enabled(false);
  QVERIFY(!vp.is_line_inactive(2));
  QCOMPARE(vp.layout_cache().resolved_char_format_at(0, 1).foreground().color(),
           QColor(0xC6, 0x78, 0xDD));
  QCOMPARE(vp.layout_cache().resolved_char_format_at(2, 1).foreground().color().alpha(), 255);

  // Also verify offline local `#if 0` fallback scanner handles nested `#if 0` / `#else` / `#endif`:
  const auto localInactive = lsp_semantic_tokens::scanLocalIfZeroInactiveLines(
      "int a = 1;\n#if 0\nint b = 2;\n#else\nint c = 3;\n#endif\n");
  QCOMPARE(localInactive, std::vector<size_t>({2u}));
}

QTEST_MAIN(TestLspSemanticTokens)
#include "test_lsp_semantic_tokens.moc"
