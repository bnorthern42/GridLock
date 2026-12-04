/**
 * @file test_editor_gutter.cpp
 * @brief Offscreen Qt6 unit tests for `EditorGutter` breakpoints, `AnchorStore` shifts,
 *        multi-rank execution badges, and dynamic digit-width scaling (Milestone 2C).
 */

#include "core/editor/BufferEngine.hpp"
#include "ui/editor/EditorGutter.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QFontDatabase>
#include <QPixmap>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include <string>
#include <vector>

namespace {

using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::TextPoint;
using gridlock::ui::editor::EditorGutter;
using gridlock::ui::editor::EditorViewport;
using gridlock::ui::editor::RankLocation;

class EditorGutterTests : public QObject {
  Q_OBJECT

 private slots:
  void testBreakpointToggleClickAndAnchorShiftAcrossEditsAndUndo() {
    std::string initial;
    for (int i = 0; i < 12; ++i) {
      initial += "step_line_" + std::to_string(i) + "();\n";
    }
    BufferEngine engine(initial);
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 360);

    EditorGutter gutter;
    gutter.attach_to(&viewport, &engine);
    viewport.show();

    QSignalSpy spy(&gutter, &EditorGutter::breakpointToggled);

    // Toggle breakpoint on line 5 via synthetic mouse click in breakpoint lane.
    QTest::mouseClick(&gutter, Qt::LeftButton, Qt::NoModifier, gutter.breakpoint_click_point(5));
    QCOMPARE(spy.count(), 1);
    QVERIFY(gutter.has_breakpoint(5));
    QCOMPARE(gutter.breakpoint_lines(), std::vector<size_t>({5}));

    // Insert 3 lines above line 5 (at line 2) -> AnchorStore shifts breakpoint from line 5 to line 8!
    engine.set_cursor_point(TextPoint{2, 0});
    engine.insert_text("inserted_a();\ninserted_b();\ninserted_c();\n");
    QVERIFY(!gutter.has_breakpoint(5));
    QVERIFY(gutter.has_breakpoint(8));
    QCOMPARE(gutter.breakpoint_lines(), std::vector<size_t>({8}));

    // Undo restores breakpoint back to line 5!
    QVERIFY(engine.undo());
    QVERIFY(gutter.has_breakpoint(5));
    QVERIFY(!gutter.has_breakpoint(8));
    QCOMPARE(gutter.breakpoint_lines(), std::vector<size_t>({5}));

    // API toggle removes breakpoint on line 5 cleanly.
    QVERIFY(!gutter.toggle_breakpoint(5));
    QVERIFY(!gutter.has_breakpoint(5));
    QCOMPARE(spy.count(), 2);
  }

  void testMultiRankBadgesAndOffscreenGrab() {
    std::string initial;
    for (int i = 0; i < 16; ++i) {
      initial += "MPI_Barrier(MPI_COMM_WORLD); // line " + std::to_string(i) + "\n";
    }
    BufferEngine engine(initial);
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(680, 400);

    EditorGutter gutter(&viewport, &engine);
    viewport.show();

    // Place R0 (active) on line 2, and R1 + R2 grouped on line 10.
    gutter.set_rank_locations({
        RankLocation{0, 2, true},
        RankLocation{1, 10, false},
        RankLocation{2, 10, false},
    });
    gutter.toggle_breakpoint(10);
    QCOMPARE(gutter.rank_locations().size(), size_t{3});

    const QPixmap gutter_shot = gutter.grab();
    const QPixmap full_shot = viewport.grab();
    QVERIFY(!gutter_shot.isNull());
    QVERIFY(!full_shot.isNull());
    QVERIFY(gutter.width() > 48);

    // Inserting 2 lines at top shifts R0 -> line 4 and R1/R2 -> line 12 via AnchorStore.
    engine.set_cursor(0);
    engine.insert_text("// header 1\n// header 2\n");
    const auto shifted_ranks = gutter.rank_locations();
    QCOMPARE(shifted_ranks.size(), size_t{3});
    QCOMPARE(shifted_ranks[0].line, size_t{4});
    QCOMPARE(shifted_ranks[1].line, size_t{12});
    QCOMPARE(shifted_ranks[2].line, size_t{12});

    gutter.clear_rank_locations();
    QVERIFY(gutter.rank_locations().empty());
  }

  void testDynamicGutterWidthExpansionFrom9To1000PlusLines() {
    // 9 lines (8 newlines -> line_count() == 9).
    std::string nine_lines;
    for (int i = 0; i < 9; ++i) {
      if (i > 0) nine_lines += '\n';
      nine_lines += "x = " + std::to_string(i) + ";";
    }
    BufferEngine engine(nine_lines);
    QCOMPARE(engine.line_count(), size_t{9});

    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 320);

    EditorGutter gutter(&viewport, &engine);
    viewport.show();

    const int width_for_9 = gutter.sizeHint().width();
    QCOMPARE(gutter.width(), width_for_9);

    // Grow buffer to 1,200+ lines and verify gutter width + viewport margin expand automatically.
    std::string extra;
    extra.reserve(1200 * 8);
    for (int i = 0; i < 1200; ++i) {
      extra += "\ny = 1;";
    }
    engine.set_cursor(engine.byte_length());
    engine.insert_text(extra);
    QVERIFY(engine.line_count() >= 1200);

    const int width_for_1200 = gutter.sizeHint().width();
    QVERIFY2(width_for_1200 > width_for_9,
             "Gutter width must expand when line count grows from 9 (1 digit) to 1200+ (4 digits)");
    QCOMPARE(gutter.width(), width_for_1200);
    QCOMPARE(viewport.viewport()->geometry().left() - viewport.contentsRect().left(), width_for_1200);
  }
};

}  // namespace

QTEST_MAIN(EditorGutterTests)
#include "test_editor_gutter.moc"
