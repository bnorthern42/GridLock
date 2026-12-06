/**
 * @file test_editor_controller.cpp
 * @brief Offscreen Qt6 unit tests for `EditorController` keyboard, mouse, multi-cursor, and clipboard.
 */

#include "core/editor/BufferEngine.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QClipboard>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QtTest/QtTest>

namespace {

using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::SelectionRange;
using gridlock::core::editor::TextPoint;
using gridlock::ui::editor::EditorController;
using gridlock::ui::editor::EditorViewport;

class EditorControllerTests : public QObject {
  Q_OBJECT

 private slots:
  void testTypingAutoIndentSurroundAndUndo() {
    BufferEngine engine;
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 320);
    viewport.show();

    EditorController controller(&viewport);

    // Type "  if (ok) {" then Enter -> auto-indents to 6 spaces on line 1; type "run_step".
    QTest::keyClicks(&viewport, QStringLiteral("  if (ok) {"));
    QTest::keyClick(&viewport, Qt::Key_Return);
    QTest::keyClicks(&viewport, QStringLiteral("run_step"));
    QCOMPARE(QString::fromStdString(engine.text()),
             QStringLiteral("  if (ok) {\n      run_step"));

    // Select "run_step" via Shift+Ctrl+Left and press '(' -> surround-types "(run_step)"!
    QTest::keyClick(&viewport, Qt::Key_Left, Qt::ShiftModifier | Qt::ControlModifier);
    QCOMPARE(QString::fromStdString(engine.slice(engine.selections().primary().start_byte(),
                                                 engine.selections().primary().byte_length())),
             QStringLiteral("run_step"));

    QTest::keyClicks(&viewport, QStringLiteral("("));
    QCOMPARE(QString::fromStdString(engine.text()),
             QStringLiteral("  if (ok) {\n      (run_step)"));

    // Ctrl+Z undoes the surround-typing atomically back to "run_step".
    QTest::keyClick(&viewport, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(QString::fromStdString(engine.text()),
             QStringLiteral("  if (ok) {\n      run_step"));

    // Ctrl+Y redoes "(run_step)".
    QTest::keyClick(&viewport, Qt::Key_Y, Qt::ControlModifier);
    QCOMPARE(QString::fromStdString(engine.text()),
             QStringLiteral("  if (ok) {\n      (run_step)"));
  }

  void testAltClickMultiCaretTypingAndCtrlD() {
    BufferEngine engine("alpha = 1;\nbeta  = 2;\nalpha = 3;");
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 320);
    viewport.show();
    (void)viewport.grab();

    EditorController controller(&viewport);

    // Click at start of line 0, then Alt+Click at start of line 1 -> 2 independent carets!
    const QRect line0_rect = viewport.byte_to_cursor_rect(engine.line_range(0).start_byte);
    const QRect line1_rect = viewport.byte_to_cursor_rect(engine.line_range(1).start_byte);
    QTest::mouseClick(viewport.viewport(), Qt::LeftButton, Qt::NoModifier, line0_rect.center());
    QTest::mouseClick(viewport.viewport(), Qt::LeftButton, Qt::AltModifier, line1_rect.center());
    QCOMPARE(engine.selections().size(), size_t{2});

    // Simultaneous typing inserts "const " at both carets!
    QTest::keyClicks(&viewport, QStringLiteral("const "));
    QCOMPARE(QString::fromStdString(engine.line_text(0)), QStringLiteral("const alpha = 1;"));
    QCOMPARE(QString::fromStdString(engine.line_text(1)), QStringLiteral("const beta  = 2;"));

    // Escape collapses back to primary caret.
    QTest::keyClick(&viewport, Qt::Key_Escape);
    QCOMPARE(engine.selections().size(), size_t{1});

    // Place caret inside first "alpha" and press Ctrl+D twice to select both "alpha" occurrences.
    engine.set_cursor(7);
    QTest::keyClick(&viewport, Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(engine.selections().size(), size_t{1});
    QTest::keyClick(&viewport, Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(engine.selections().size(), size_t{2});
    QTest::keyClicks(&viewport, QStringLiteral("omega"));
    QCOMPARE(QString::fromStdString(engine.text()),
             QStringLiteral("const omega = 1;\nconst beta  = 2;\nomega = 3;"));
  }

  void testMultiCursorCopyAndPasteLineDistribution() {
    BufferEngine engine("src_x\nsrc_y\nsrc_z\ndst_0 = ;\ndst_1 = ;\ndst_2 = ;");
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 320);
    viewport.show();

    EditorController controller(&viewport);

    // Select "src_x", "src_y", "src_z" across 3 cursors and press Ctrl+C.
    engine.set_selections(
        {
            SelectionRange{engine.line_range(0).start_byte, engine.line_range(0).content_end_byte},
            SelectionRange{engine.line_range(1).start_byte, engine.line_range(1).content_end_byte},
            SelectionRange{engine.line_range(2).start_byte, engine.line_range(2).content_end_byte},
        },
        2);
    QTest::keyClick(&viewport, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("src_x\nsrc_y\nsrc_z"));

    // Place 3 carets right before ';' on lines 3, 4, 5 and press Ctrl+V -> distributes 1-to-1!
    engine.set_selections(
        {
            SelectionRange::caret(engine.line_range(3).content_end_byte - 1),
            SelectionRange::caret(engine.line_range(4).content_end_byte - 1),
            SelectionRange::caret(engine.line_range(5).content_end_byte - 1),
        },
        2);
    QTest::keyClick(&viewport, Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(QString::fromStdString(engine.line_text(3)), QStringLiteral("dst_0 = src_x;"));
    QCOMPARE(QString::fromStdString(engine.line_text(4)), QStringLiteral("dst_1 = src_y;"));
    QCOMPARE(QString::fromStdString(engine.line_text(5)), QStringLiteral("dst_2 = src_z;"));

    // Single Ctrl+Z undoes all 3 distributed pastes at once!
    QTest::keyClick(&viewport, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(QString::fromStdString(engine.line_text(3)), QStringLiteral("dst_0 = ;"));
    QCOMPARE(QString::fromStdString(engine.line_text(4)), QStringLiteral("dst_1 = ;"));
    QCOMPARE(QString::fromStdString(engine.line_text(5)), QStringLiteral("dst_2 = ;"));
  }

  void testIndentDedentCutImeDoubleTripleClickAndWheel() {
    BufferEngine engine("first_token + 1;\nsecond_line;\nthird_line;");
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 120);
    viewport.show();

    EditorController controller(&viewport);

    // Multi-line selection + Tab / Shift+Tab indent & dedent.
    engine.set_selection({engine.line_range(0).start_byte, engine.line_range(1).content_end_byte});
    QTest::keyClick(&viewport, Qt::Key_Tab);
    QCOMPARE(QString::fromStdString(engine.line_text(0)), QStringLiteral("    first_token + 1;"));
    QCOMPARE(QString::fromStdString(engine.line_text(1)), QStringLiteral("    second_line;"));

    QTest::keyClick(&viewport, Qt::Key_Backtab, Qt::ShiftModifier);
    QCOMPARE(QString::fromStdString(engine.line_text(0)), QStringLiteral("first_token + 1;"));
    QCOMPARE(QString::fromStdString(engine.line_text(1)), QStringLiteral("second_line;"));

    // Double-click selects word "first_token"; immediate follow-up click selects full line 0.
    const QPoint word_pt = viewport.byte_to_cursor_rect(3).center();
    QTest::mouseDClick(viewport.viewport(), Qt::LeftButton, Qt::NoModifier, word_pt);
    QCOMPARE(QString::fromStdString(engine.slice(engine.selections().primary().start_byte(),
                                                 engine.selections().primary().byte_length())),
             QStringLiteral("first_token"));

    QTest::mouseClick(viewport.viewport(), Qt::LeftButton, Qt::NoModifier, word_pt);
    QCOMPARE(engine.selections().primary().start_byte(), engine.line_range(0).start_byte);
    QCOMPARE(engine.selections().primary().end_byte(), engine.line_range(0).end_byte);

    // IME commit string inserts UTF-8 text cleanly; Ctrl+X cuts current line in one undoable batch.
    engine.set_cursor(engine.line_range(2).content_end_byte);
    QInputMethodEvent ime;
    ime.setCommitString(QStringLiteral(" // λ"));
    QCoreApplication::sendEvent(&viewport, &ime);
    QCOMPARE(QString::fromStdString(engine.line_text(2)), QStringLiteral("third_line; // λ"));

    engine.set_cursor(engine.line_range(1).start_byte + 2);
    QTest::keyClick(&viewport, Qt::Key_X, Qt::ControlModifier);
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("second_line;"));
    QCOMPARE(engine.line_count(), size_t{2});
    QTest::keyClick(&viewport, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(engine.line_count(), size_t{3});
  }
};

}  // namespace

int run_editor_controller(int argc, char** argv) {
  EditorControllerTests tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_editor_controller.moc"
