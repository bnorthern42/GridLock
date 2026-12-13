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

  void testAttachToClearsPreviousBufferLogpointAndBreakpointAnchors() {
    BufferEngine engineA("l0\nl1\nl2\nl3\nl4\n");
    BufferEngine engineB("b0\nb1\nb2\nb3\nb4\n");
    EditorViewport vpA(&engineA);
    EditorViewport vpB(&engineB);
    EditorGutter gutter(&vpA, &engineA);

    QVERIFY(gutter.toggle_breakpoint(2));
    gutter.set_logpoint_lines({1, 3});
    gutter.set_rank_locations({RankLocation{0, 4, true}});
    QCOMPARE(gutter.breakpoint_lines().size(), size_t{1});
    QCOMPARE(gutter.logpoint_lines().size(), size_t{2});
    QVERIFY(engineA.anchors().size() >= 4);

    gutter.attach_to(&vpB, &engineB);
    QCOMPARE(engineA.anchors().size(), size_t{0});
    QVERIFY(gutter.breakpoint_lines().empty());
    QVERIFY(gutter.logpoint_lines().empty());
    QVERIFY(gutter.rank_locations().empty());
  }
};

}  // namespace

int run_editor_gutter(int argc, char** argv) {
  EditorGutterTests tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_editor_gutter.moc"
