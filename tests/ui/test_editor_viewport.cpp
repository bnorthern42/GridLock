/**
 * @file test_editor_viewport.cpp
 * @brief Offscreen Qt6 unit tests for `TextLayoutCache` and `EditorViewport` (Milestone 2A).
 */

#include "core/editor/BufferEngine.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/editor/TextLayoutCache.hpp"

#include <QFontDatabase>
#include <QFontMetricsF>
#include <QPixmap>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QtTest/QtTest>

#include <string>

namespace {

using gridlock::core::editor::BufferChangeEvent;
using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::SelectionRange;
using gridlock::core::editor::TextPoint;
using gridlock::ui::editor::EditorViewport;
using gridlock::ui::editor::TextLayoutCache;

class EditorViewportTests : public QObject {
  Q_OBJECT

 private slots:
  void testLayoutCacheSelectiveInvalidationAndFormats() {
    BufferEngine engine("line_zero\nline_one\nline_two\nline_three");
    TextLayoutCache cache(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    cache.set_font(font);

    const auto listener_id = engine.add_change_listener(
        [&](const BufferChangeEvent& ev) { cache.invalidate_for_change(ev); });

    const auto l0_before = cache.layout_for_line(0);
    const auto l1_before = cache.layout_for_line(1);
    const auto l2_before = cache.layout_for_line(2);
    const auto l3_before = cache.layout_for_line(3);
    QVERIFY(l0_before != nullptr);
    QVERIFY(l1_before != nullptr);
    QVERIFY(l2_before != nullptr);
    QVERIFY(l3_before != nullptr);
    QCOMPARE(cache.cached_line_count(), size_t{4});

    // Single-line edit on line 1: only line 1 is invalidated; lines 0, 2, 3 keep identical layouts!
    engine.set_cursor_point(TextPoint{1, 8});
    engine.insert_text("_edited");
    QVERIFY(cache.is_line_cached(0));
    QVERIFY(!cache.is_line_cached(1));
    QVERIFY(cache.is_line_cached(2));
    QVERIFY(cache.is_line_cached(3));
    QCOMPARE(cache.layout_for_line(0).get(), l0_before.get());
    QCOMPARE(cache.layout_for_line(2).get(), l2_before.get());
    QCOMPARE(cache.layout_for_line(3).get(), l3_before.get());

    const auto l1_rebuilt = cache.layout_for_line(1);
    QVERIFY(l1_rebuilt != nullptr);
    QCOMPARE(l1_rebuilt->text(), QStringLiteral("line_one_edited"));

    // Multi-line edit on line 1 (inserting 2 newlines): line 0 stays at 0, lines 2..3 shift to 4..5
    // without reallocating their existing QTextLayout instances!
    engine.set_cursor_point(TextPoint{1, 4});
    engine.insert_text("\nmid_a\nmid_b");
    QCOMPARE(engine.line_count(), size_t{6});
    QVERIFY(cache.is_line_cached(0));
    QVERIFY(!cache.is_line_cached(1));
    QVERIFY(!cache.is_line_cached(2));
    QVERIFY(!cache.is_line_cached(3));
    QVERIFY(cache.is_line_cached(4));
    QVERIFY(cache.is_line_cached(5));
    QCOMPARE(cache.layout_for_line(0).get(), l0_before.get());
    QCOMPARE(cache.layout_for_line(4).get(), l2_before.get());
    QCOMPARE(cache.layout_for_line(5).get(), l3_before.get());

    // Attaching syntax/diagnostic FormatRange spans to line 0 does not reallocate line 4 or 5.
    QTextCharFormat kw_fmt;
    kw_fmt.setForeground(QColor(0xE0, 0x6C, 0x75));
    QList<QTextLayout::FormatRange> spans;
    spans.push_back(QTextLayout::FormatRange{0, 4, kw_fmt});
    cache.set_line_formats(0, spans);
    QCOMPARE(cache.line_formats(0).size(), 1);
    QCOMPARE(cache.layout_for_line(4).get(), l2_before.get());
    QCOMPARE(cache.layout_for_line(5).get(), l3_before.get());

    QVERIFY(engine.remove_change_listener(listener_id));
  }

  void testLayoutCacheTabsAndUtf8BytePixelRoundTrip() {
    // Mix ASCII, '\t', 2-byte 'é', 3-byte '€', and 4-byte surrogate-pair '🚀'.
    BufferEngine engine("a\té€🚀z\nplain_second_line");
    TextLayoutCache cache(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(12);
    cache.set_font(font);
    cache.set_tab_width(4);

    // Valid UTF-8 codepoint boundary offsets on line 0 ("a\té€🚀z", 12 bytes):
    // 0:'a', 1:'\t', 2:"é"(2B), 4:"€"(3B), 7:"🚀"(4B), 11:'z', 12:EOL
    const size_t boundaries[] = {0, 1, 2, 4, 7, 11, 12};
    qreal prev_x = -1.0;
    for (size_t byte_col : boundaries) {
      const qreal x = cache.utf8_byte_to_x(0, byte_col);
      QVERIFY2(x > prev_x, "Horizontal x coordinate must strictly increase across codepoints/tabs");
      prev_x = x;
      const size_t roundtrip = cache.x_to_utf8_byte(0, x + 0.25);
      QCOMPARE(roundtrip, byte_col);
    }

    // Tab at index 1 must advance strictly more than one single space advance.
    const qreal tab_span = cache.utf8_byte_to_x(0, 2) - cache.utf8_byte_to_x(0, 1);
    QVERIFY(tab_span > cache.space_advance() * 1.5);
  }

  void testViewport10kLinePixelScrollGrabAndHitTest() {
    std::string big_doc;
    big_doc.reserve(10000 * 28);
    for (int i = 0; i < 10000; ++i) {
      big_doc += "int rank_val_";
      big_doc += std::to_string(i);
      big_doc += " = 42;\n";
    }
    BufferEngine engine(big_doc);
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 360);
    viewport.show();
    QVERIFY(!viewport.is_caret_blink_active());  // Disabled cleanly under offscreen platform

    const int max_vscroll = viewport.verticalScrollBar()->maximum();
    const qreal line_h = viewport.layout_cache().line_height();
    QVERIFY(line_h >= 8.0);
    // Pixel-granular scroll range: ~10,001 * line_h - viewport_h (strictly >> 10,000 integer steps!)
    QVERIFY2(max_vscroll > 50000, "Vertical scrollbar must use pixel units, not integer line steps");

    // Set multi-cursor selection + secondary caret and verify offscreen grab() renders cleanly
    // while shaping only visible lines (not all 10,000 lines!).
    const size_t line2_start = engine.line_range(2).start_byte;
    const size_t line4_end = engine.line_range(4).content_end_byte;
    engine.set_selections({SelectionRange{line2_start + 4, line4_end}, SelectionRange::caret(0)}, 0);

    const QPixmap frame = viewport.grab();
    QVERIFY(!frame.isNull());
    QCOMPARE(frame.size(), viewport.size());
    QVERIFY2(viewport.layout_cache().cached_line_count() < 150,
             "Viewport paintEvent must only shape visible lines, not all 10,000 lines");

    // Sub-line pixel scroll (7 pixels) shifts cursor rect smoothly by exact 7 pixels!
    // Intentional scroll-input contract: explicit scroll_y=7 must shift rendered top by 7px.
    const QRect rect_at_0 = viewport.byte_to_cursor_rect(line2_start + 6);
    viewport.verticalScrollBar()->setValue(7);
    const QRect rect_at_7 = viewport.byte_to_cursor_rect(line2_start + 6);
    QCOMPARE(rect_at_0.top() - rect_at_7.top(), 7);

    // point_to_byte hit-testing round-trips accurately on visible text!
    const size_t target_byte = engine.point_to_offset(TextPoint{5, 10});
    const QRect target_rect = viewport.byte_to_cursor_rect(target_byte);
    const size_t hit_byte =
        viewport.point_to_byte(QPoint(target_rect.left() + 1, target_rect.center().y()));
    QCOMPARE(hit_byte, target_byte);

    // ensure_primary_caret_visible scrolls down to line 8,500 on demand.
    engine.set_cursor_point(TextPoint{8500, 4});
    viewport.ensure_primary_caret_visible();
    QVERIFY(viewport.first_visible_line() <= 8500);
    QVERIFY(viewport.last_visible_line() >= 8500);
    const QPixmap scrolled_frame = viewport.grab();
    QVERIFY(!scrolled_frame.isNull());
  }

  void testEdgeColumnShadowLightAndDarkPalettes() {
    BufferEngine engine("int a = 1;\n\n\n");
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 220);
    viewport.show();

    const qreal char_w = QFontMetricsF(viewport.font()).horizontalAdvance(QLatin1Char('0'));
    QVERIFY(char_w > 0.0);
    constexpr int kEdgeCol = 20;
    const int sampleY = 140;  // Empty region below line 0 (no current-line highlight).
    const int expectedEdgeX = qRound(viewport.left_padding_px() + static_cast<qreal>(kEdgeCol) * char_w);
    const int leftX = (std::max)(2, expectedEdgeX - 24);
    const int rightX = expectedEdgeX + 24;
    QVERIFY(expectedEdgeX > kEdgeCol * 2);  // Character-column position, not raw N pixels.
    QVERIFY(leftX > 0 && rightX < viewport.width());

    // 1. Dark theme: disabled vs theme-default faint line vs custom line color (zero shadow band).
    gridlock::ui::editor::EditorViewportPalette darkPal;
    darkPal.background = QColor(0x1E, 0x24, 0x30);
    darkPal.current_line_bg = QColor(0x2A, 0x32, 0x42);  // Opaque active-line highlight.
    darkPal.foreground = QColor(0xDC, 0xE2, 0xF0);
    viewport.set_palette_colors(darkPal);

    const int activeLineY = qRound(viewport.top_padding_px() + viewport.layout_cache().line_height() * 0.5);

    viewport.set_edge_column_config(kEdgeCol, false);
    QCOMPARE(qRound(viewport.edge_column_x()), expectedEdgeX);
    const QImage darkOff = viewport.grab().toImage();
    QCOMPARE(darkOff.pixelColor(leftX, sampleY), darkPal.background);
    QCOMPARE(darkOff.pixelColor(expectedEdgeX, sampleY), darkPal.background);
    QCOMPARE(darkOff.pixelColor(rightX, sampleY), darkPal.background);

    viewport.set_edge_column_config(kEdgeCol, true);
    const QImage darkDef = viewport.grab().toImage();
    QCOMPARE(darkDef.pixelColor(leftX, sampleY), darkPal.background);
    QVERIFY2(darkDef.pixelColor(expectedEdgeX, sampleY) != darkPal.background,
             "Dark theme default edge column line must be painted at character column N");
    QCOMPARE(darkDef.pixelColor(rightX, sampleY), darkPal.background);
    QVERIFY2(darkDef.pixelColor(expectedEdgeX, activeLineY) != darkPal.current_line_bg,
             "Edge column line must stay visible across opaque current_line_bg on the active line");

    viewport.set_edge_column_config(kEdgeCol, true, QColor(0xE0, 0x30, 0x30, 0xCC));
    const QImage darkCustom = viewport.grab().toImage();
    QCOMPARE(darkCustom.pixelColor(leftX, sampleY), darkPal.background);
    QVERIFY(darkCustom.pixelColor(expectedEdgeX, sampleY).red() > darkPal.background.red() + 40);
    QCOMPARE(darkCustom.pixelColor(rightX, sampleY), darkPal.background);

    // Resetting custom color back to invalid QColor restores subtle theme default.
    viewport.set_edge_column_config(kEdgeCol, true, QColor());
    QCOMPARE(viewport.effective_edge_column_line_color().alpha(), 38);

    // Horizontal scroll shifts edge_column_x() by exact scroll offset.
    if (QScrollBar* hbar = viewport.horizontalScrollBar()) {
      hbar->setRange(0, 200);
      hbar->setValue(30);
      QCOMPARE(qRound(viewport.edge_column_x()), expectedEdgeX - 30);
      hbar->setValue(0);
    }

    // 2. Light theme: faint vertical line renders cleanly with no shaded region.
    gridlock::ui::editor::EditorViewportPalette lightPal;
    lightPal.background = QColor(0xF8, 0xFA, 0xFC);
    lightPal.foreground = QColor(0x1E, 0x29, 0x3B);
    viewport.set_palette_colors(lightPal);
    viewport.set_edge_column_config(kEdgeCol, true);
    const QImage lightDef = viewport.grab().toImage();
    QCOMPARE(lightDef.pixelColor(leftX, sampleY), lightPal.background);
    QVERIFY2(lightDef.pixelColor(expectedEdgeX, sampleY) != lightPal.background,
             "Light theme default edge column line must be painted at character column N");
    QCOMPARE(lightDef.pixelColor(rightX, sampleY), lightPal.background);
  }

  void testSoftWordWrapLayoutCaretHitTestScrollAndGutter() {
    const std::string longLine =
        "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu nu xi omicron pi rho sigma tau upsilon phi chi psi omega";
    gridlock::core::editor::BufferEngine engine(longLine + "\nsecond_line\n");

    gridlock::ui::editor::EditorViewport viewport;
    viewport.set_editor_font(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    viewport.set_buffer(&engine);
    viewport.resize(240, 200);
    viewport.show();
    QCoreApplication::processEvents();

    // Unwrapped baseline: 1 visual line for line 0, horizontal scrollbar active.
    QVERIFY(!viewport.wordWrapEnabled());
    QCOMPARE(viewport.visual_line_count_for_line(0), static_cast<size_t>(1));
    QCOMPARE(viewport.buffer_line_to_visual_row(1), static_cast<size_t>(1));
    QVERIFY(viewport.horizontalScrollBar()->maximum() > 0);

    // Enable soft word wrap: line 0 wraps into > 1 sub-lines, horizontal scrollbar disabled.
    viewport.setWordWrapEnabled(true);
    QCoreApplication::processEvents();
    QVERIFY(viewport.wordWrapEnabled());
    const size_t wrappedCount = viewport.visual_line_count_for_line(0);
    QVERIFY2(wrappedCount > 1, "Long line must wrap into multiple visual sub-lines on a narrow viewport");
    QCOMPARE(viewport.horizontalScrollBar()->maximum(), 0);
    QCOMPARE(viewport.horizontalScrollBar()->value(), 0);
    QCOMPARE(viewport.buffer_line_to_visual_row(1), wrappedCount);
    QCOMPARE(viewport.total_visual_rows(), wrappedCount + 2);

    // Caret rect and hit-testing align on wrapped continuation sub-line.
    const QRect startRect = viewport.byte_to_cursor_rect(0);
    const size_t midOffset = longLine.size() / 2;
    const QRect midRect = viewport.byte_to_cursor_rect(midOffset);
    QVERIFY2(midRect.y() > startRect.y(), "Wrapped continuation offset must have a larger Y coordinate");
    const size_t hitByte = viewport.point_to_byte(midRect.center());
    QVERIFY2(hitByte >= midOffset - 2 && hitByte <= midOffset + 2,
             qPrintable(QStringLiteral("Expected hitByte near %1, got %2").arg(midOffset).arg(hitByte)));

    // Visual Down movement steps to wrapped sub-line 1 within logical line 0.
    engine.set_cursor(0);
    QVERIFY(viewport.move_caret_visually(1, false));
    const size_t movedByte = viewport.active_selections().primary().active_byte;
    QVERIFY(movedByte > 0 && movedByte < longLine.size());
    QVERIFY(viewport.byte_to_cursor_rect(movedByte).y() > startRect.y());

    // Disabling word wrap restores single-line layout and horizontal scroll range.
    viewport.setWordWrapEnabled(false);
    QCoreApplication::processEvents();
    QCOMPARE(viewport.visual_line_count_for_line(0), static_cast<size_t>(1));
    QCOMPARE(viewport.buffer_line_to_visual_row(1), static_cast<size_t>(1));
    QVERIFY(viewport.horizontalScrollBar()->maximum() > 0);
  }

  void testTopInsetBreathingRoomAboveLineOne() {
    gridlock::core::editor::BufferEngine engine("#include <iostream>\nint main() { return 0; }\n");
    gridlock::ui::editor::EditorViewport viewport;
    viewport.set_editor_font(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    viewport.set_buffer(&engine);
    viewport.resize(400, 200);
    viewport.show();
    QCoreApplication::processEvents();

    QVERIFY2(viewport.top_padding_px() >= 6.0,
             "EditorViewport top inset must provide clear vertical breathing room above line 1");
    const int expectedTopPad = qRound(viewport.top_padding_px());
    const QRect line1Caret = viewport.byte_to_cursor_rect(0);
    QVERIFY2(line1Caret.top() >= expectedTopPad,
             qPrintable(QStringLiteral("Expected line 1 caret top >= %1px, got %2")
                            .arg(expectedTopPad).arg(line1Caret.top())));
  }

  void testRainbowBracketsDepthSkippingStringsCommentsAndUnmatched() {
    using gridlock::ui::editor::EditorViewport;
    using gridlock::ui::editor::EditorViewportPalette;

    const std::vector<std::string> lines = {
        "void f(int a[2]) { // ignored ( [ {",
        "  const char* s = \"([{}])\"; /* ignored ( */",
        "  return (a[0]); ]",
        "}",
    };
    const auto spans = EditorViewport::classify_rainbow_brackets(lines);
    // Line 0: '(' d0, '[' d1, ']' d1, ')' d0, '{' d0  (5 brackets)
    // Line 1: 0 brackets (all inside string/comment)
    // Line 2: '(' d1, '[' d2, ']' d2, ')' d1, ']' unmatched  (5 brackets)
    // Line 3: '}' d0  (1 bracket)
    QCOMPARE(spans.size(), static_cast<size_t>(11u));
    QCOMPARE(spans[0].line, static_cast<size_t>(0));
    QCOMPARE(spans[0].depth, 0);
    QVERIFY(!spans[0].unmatched);
    QCOMPARE(spans[1].depth, 1);
    QCOMPARE(spans[2].depth, 1);
    QCOMPARE(spans[3].depth, 0);
    QCOMPARE(spans[4].depth, 0);
    QCOMPARE(spans[5].line, static_cast<size_t>(2));
    QCOMPARE(spans[5].depth, 1);
    QCOMPARE(spans[6].depth, 2);
    QCOMPARE(spans[7].depth, 2);
    QCOMPARE(spans[8].depth, 1);
    QVERIFY(spans[9].unmatched);
    QCOMPARE(spans[10].line, static_cast<size_t>(3));
    QCOMPARE(spans[10].depth, 0);
    QVERIFY(!spans[10].unmatched);

    EditorViewportPalette darkPal;
    darkPal.background = QColor(QStringLiteral("#16181d"));
    EditorViewportPalette lightPal;
    lightPal.background = QColor(QStringLiteral("#f5f6f8"));
    QVERIFY(EditorViewport::rainbow_bracket_color(0, false, darkPal) !=
            EditorViewport::rainbow_bracket_color(1, false, darkPal));
    QVERIFY(EditorViewport::rainbow_bracket_color(0, false, darkPal) !=
            EditorViewport::rainbow_bracket_color(0, false, lightPal));
    QVERIFY(EditorViewport::rainbow_bracket_color(0, true, darkPal) !=
            EditorViewport::rainbow_bracket_color(0, false, darkPal));

    gridlock::core::editor::BufferEngine engine("int v = (a[0]);\n");
    EditorViewport vp;
    vp.set_editor_font(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    vp.set_buffer(&engine);
    QVERIFY(!vp.rainbow_brackets_enabled());
    QVERIFY(vp.layout_cache().line_rainbow_formats(0).isEmpty());

    vp.set_rainbow_brackets_enabled(true);
    QCOMPARE(vp.layout_cache().line_rainbow_formats(0).size(), 4);
    QVERIFY(!vp.layout_cache().effective_line_formats(0).isEmpty());

    vp.set_rainbow_brackets_enabled(false);
    QVERIFY(vp.layout_cache().line_rainbow_formats(0).isEmpty());
    QVERIFY(vp.layout_cache().effective_line_formats(0).isEmpty());
  }

  void testShowWhitespaceClassificationAndViewportRender() {
    using gridlock::ui::editor::EditorViewport;
    using gridlock::ui::editor::EditorViewportPalette;

    const auto markers = EditorViewport::classify_line_whitespace("\t int a = 1;  \t");
    QCOMPARE(markers.size(), static_cast<size_t>(8u));
    QCOMPARE(markers[0].kind, EditorViewport::WhitespaceKind::Tab);
    QVERIFY(!markers[0].trailing);
    QCOMPARE(markers[1].kind, EditorViewport::WhitespaceKind::Space);
    QVERIFY(!markers[1].trailing);
    QVERIFY(!markers[2].trailing);
    QVERIFY(!markers[3].trailing);
    QVERIFY(!markers[4].trailing);
    QVERIFY(markers[5].trailing);
    QCOMPARE(markers[5].kind, EditorViewport::WhitespaceKind::Space);
    QVERIFY(markers[6].trailing);
    QVERIFY(markers[7].trailing);
    QCOMPARE(markers[7].kind, EditorViewport::WhitespaceKind::Tab);

    gridlock::core::editor::BufferEngine engine("    \tx\n");
    EditorViewport vp;
    EditorViewportPalette pal;
    pal.background = QColor(QStringLiteral("#16181d"));
    pal.foreground = QColor(QStringLiteral("#e2e8f0"));
    pal.current_line_bg = pal.background;
    pal.virtual_text_fg = QColor(QStringLiteral("#94a3b8"));
    vp.set_palette_colors(pal);
    vp.set_editor_font(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    vp.set_buffer(&engine);
    vp.resize(300, 100);
    vp.show();
    QCoreApplication::processEvents();

    const QImage offImg = vp.viewport()->grab().toImage();
    vp.set_show_whitespace(true);
    QCoreApplication::processEvents();
    const QImage onImg = vp.viewport()->grab().toImage();
    QVERIFY2(offImg != onImg, "Enabling show_whitespace must paint visible space/tab markers");
    QCOMPARE(QString::fromStdString(engine.line_text(0)), QStringLiteral("    \tx"));

    vp.set_show_whitespace(false);
    QCoreApplication::processEvents();
    QCOMPARE(vp.viewport()->grab().toImage(), offImg);
  }
};

}  // namespace

int run_editor_viewport(int argc, char** argv) {
  EditorViewportTests tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_editor_viewport.moc"
