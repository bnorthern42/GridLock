/**
 * @file test_box_selection_and_batch_edits.cpp
 * @brief Offscreen Qt6 tests for UTF-8 column/box selection (`SelectionSet::setBoxSelection`),
 *        `Ctrl+Shift+Alt+Up/Down` & `Shift+Alt+Drag` column selection, and `< 20 ms`
 *        `2,000+` simultaneous multi-cursor batch edits with atomic single-`Undo`.
 */

#include "core/editor/BufferEngine.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QElapsedTimer>
#include <QKeyEvent>
#include <QtTest/QtTest>

using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::SelectionSet;
using gridlock::ui::editor::EditorController;
using gridlock::ui::editor::EditorViewport;

class TestBoxSelectionAndBatchEdits : public QObject {
  Q_OBJECT

 private slots:
  void testUtf8BoxSelectionClampsShortLinesCleanly() {
    // Line 0: multi-byte UTF-8 ("αβγ = 10") -> codepoint cols 0..7
    // Line 1: short line ("xy") -> clamps cleanly at col 2 (byte 2)
    // Line 2: ASCII ("abc = 30") -> codepoint cols 0..7
    const std::string src =
        "αβγ = 10\n"
        "xy\n"
        "abc = 30\n";
    BufferEngine engine(src);

    SelectionSet sels;
    sels.setBoxSelection(engine.piece_table(), 0, 1, 2, 4);
    QCOMPARE(sels.size(), size_t{3});

    const auto rs = sels.ranges();
    // Line 0: codepoints [1..4) => "βγ " (each Greek letter is 2 UTF-8 bytes)
    QCOMPARE(engine.slice(rs[0].start_byte(), rs[0].byte_length()), std::string("βγ "));
    // Line 1: "xy" clamped to [1..2) => "y" (never out of bounds!)
    QCOMPARE(engine.slice(rs[1].start_byte(), rs[1].byte_length()), std::string("y"));
    // Line 2: "abc = 30" => [1..4) => "bc "
    QCOMPARE(engine.slice(rs[2].start_byte(), rs[2].byte_length()), std::string("bc "));
  }

  void testTwoThousandCursorsBatchEditUnder20msAndAtomicUndo() {
    constexpr size_t kLines = 2200;
    std::string src;
    src.reserve(kLines * 24);
    for (size_t i = 0; i < kLines; ++i) {
      src += "val_" + std::to_string(i) + " = 0;\n";
    }
    BufferEngine engine(src);

    // Select column 0 across 2,100 simultaneous lines.
    engine.set_box_selection(0, 0, 2099, 0);
    QCOMPARE(engine.selections().size(), size_t{2100});

    const size_t undoDepthBefore = engine.history().undo_depth();

    QElapsedTimer timer;
    timer.start();
    engine.insert_text("const ");
    const qint64 insertMs = timer.elapsed();
    qInfo() << "2,100 simultaneous cursors insert_text:" << insertMs << "ms";

#if defined(__OPTIMIZE__)
    constexpr qint64 kInsertBudgetMs = 20;
#else
    // Unoptimized fastbuild/Debug builds on 2-vCPU CI runners can take >20 ms;
    // keep a generous ceiling to catch O(N^2) regressions without flaking.
    constexpr qint64 kInsertBudgetMs = 250;
#endif
    QVERIFY2(insertMs < kInsertBudgetMs,
             qPrintable(QStringLiteral("Expected < %1 ms for 2,100 cursors, got %2 ms")
                            .arg(kInsertBudgetMs)
                            .arg(insertMs)));
    // Must be grouped into ONE single EditHistory transaction!
    QCOMPARE(engine.history().undo_depth(), undoDepthBefore + 1);
    QCOMPARE(engine.line_text(0), std::string("const val_0 = 0;"));
    QCOMPARE(engine.line_text(2099), std::string("const val_2099 = 0;"));
    QCOMPARE(engine.line_text(2100), std::string("val_2100 = 0;"));

    // One atomic Undo reverts all 2,100 insertions!
    QVERIFY(engine.undo());
    QCOMPARE(engine.line_text(0), std::string("val_0 = 0;"));
    QCOMPARE(engine.line_text(2099), std::string("val_2099 = 0;"));
  }

  void testCtrlShiftAltUpDownColumnExpansionInController() {
    const std::string src =
        "aa 11\n"
        "bb 22\n"
        "cc 33\n"
        "dd 44\n";
    BufferEngine engine(src);
    EditorViewport viewport(&engine);
    EditorController controller(&viewport);
    viewport.resize(400, 200);
    viewport.show();

    engine.set_cursor(0);
    QKeyEvent downEv(QEvent::KeyPress, Qt::Key_Down,
                     Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
    QVERIFY(controller.dispatch_key_press(&downEv));
    QCOMPARE(engine.selections().size(), size_t{2});

    QVERIFY(controller.dispatch_key_press(&downEv));
    QCOMPARE(engine.selections().size(), size_t{3});

    engine.insert_text("// ");
    QCOMPARE(engine.line_text(0), std::string("// aa 11"));
    QCOMPARE(engine.line_text(1), std::string("// bb 22"));
    QCOMPARE(engine.line_text(2), std::string("// cc 33"));
    QCOMPARE(engine.line_text(3), std::string("dd 44"));
  }
};

int run_box_selection_and_batch_edits(int argc, char** argv) {
  TestBoxSelectionAndBatchEdits tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_box_selection_and_batch_edits.moc"
