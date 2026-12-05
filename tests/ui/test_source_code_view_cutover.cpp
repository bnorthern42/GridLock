/**
 * @file test_source_code_view_cutover.cpp
 * @brief Offscreen Qt6 cutover tests verifying `SourceCodeView` runs on `BufferEngine`,
 *        `EditorViewport`, `EditorController`, `EditorGutter`, and `TreeSitterService`
 *        with zero `QPlainTextEdit` inheritance (Milestone 3B-1).
 */

#include "ui/views/editor/SourceCodeView.hpp"

#include <QFile>
#include <QPixmap>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <type_traits>

namespace {

using gridlock::ui::SourceCodeView;
using gridlock::ui::editor::EditorViewport;
using gridlock::ui::editor::RankLocation;

class SourceCodeViewCutoverTests : public QObject {
  Q_OBJECT

 private slots:
  void testFileLoadMultiCursorCtrlDDirtyStateAndUndoRedo() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cppPath = tmpDir.filePath(QStringLiteral("kernel.cpp"));
    {
      QFile f(cppPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(
          "#include <cstddef>\n"
          "int step_val = 1;\n"
          "int next_val = step_val + 2;\n");
    }

    SourceCodeView view;
    view.resize(720, 420);
    view.show();

    // Verify QPlainTextEdit and QTextDocument mirror are retired from SourceCodeView!
    QVERIFY2(qobject_cast<QPlainTextEdit*>(&view) == nullptr,
             "SourceCodeView must no longer inherit QPlainTextEdit");
    QVERIFY2(view.findChildren<QTextDocument*>().isEmpty(),
             "SourceCodeView must not own a QTextDocument mirror");
    QVERIFY(view.findChild<EditorViewport*>() != nullptr);

    QFile rf(cppPath);
    QVERIFY(rf.open(QIODevice::ReadOnly | QIODevice::Text));
    view.setCurrentFile(cppPath);
    view.setSourceCode(QString::fromUtf8(rf.readAll()));
    QVERIFY(!view.isModified());

    QSignalSpy modSpy(&view, &SourceCodeView::modificationStateChanged);

    // Place cursor on first "step_val" (line 2), press Ctrl+D twice to select both occurrences,
    // and type "rank_id" simultaneously across both carets!
    view.goToLine(2);
    QTest::keyClick(&view, Qt::Key_Right, Qt::ControlModifier);  // after "int"
    QTest::keyClick(&view, Qt::Key_Right);                       // on "step_val"
    QTest::keyClick(&view, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClick(&view, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClicks(&view, QStringLiteral("rank_id"));

    QVERIFY(view.isModified());
    QVERIFY(modSpy.count() >= 1);
    QVERIFY(view.getPlainText().contains(QStringLiteral("int rank_id = 1;")));
    QVERIFY(view.getPlainText().contains(QStringLiteral("int next_val = rank_id + 2;")));

    // Undo restores "step_val" at both locations; Redo re-applies "rank_id"!
    QTest::keyClick(&view, Qt::Key_Z, Qt::ControlModifier);
    QVERIFY(view.getPlainText().contains(QStringLiteral("int step_val = 1;")));
    QVERIFY(view.getPlainText().contains(QStringLiteral("int next_val = step_val + 2;")));

    QTest::keyClick(&view, Qt::Key_Y, Qt::ControlModifier);
    QVERIFY(view.getPlainText().contains(QStringLiteral("int rank_id = 1;")));
    QVERIFY(view.getPlainText().contains(QStringLiteral("int next_val = rank_id + 2;")));
  }

  void testBreakpointToggleAndAnchorShiftAcrossLineInsertions() {
    QString code;
    for (int i = 1; i <= 10; ++i) {
      code += QStringLiteral("int line_%1 = %1;\n").arg(i);
    }

    SourceCodeView view;
    view.resize(720, 420);
    view.setCurrentFile(QStringLiteral("/tmp/bp_shift.cpp"));
    view.setSourceCode(code);
    view.show();

    view.toggleBreakpoint(5);
    QVERIFY(view.hasBreakpoint(5));

    // Insert 3 lines at line 2 -> AnchorStore shifts 1-based breakpoint from line 5 to line 8!
    view.goToLine(2);
    QTest::keyClicks(&view, QStringLiteral("// ins 1"));
    QTest::keyClick(&view, Qt::Key_Return);
    QTest::keyClicks(&view, QStringLiteral("// ins 2"));
    QTest::keyClick(&view, Qt::Key_Return);
    QTest::keyClicks(&view, QStringLiteral("// ins 3"));
    QTest::keyClick(&view, Qt::Key_Return);

    QVERIFY2(!view.hasBreakpoint(5), "Breakpoint on line 5 must shift when lines are inserted above");
    QVERIFY2(view.hasBreakpoint(8), "Breakpoint must shift from line 5 to line 8 via AnchorStore");
  }

  void testMultiRankExecutionMarkersAndOffscreenGrab() {
    QString code;
    for (int i = 1; i <= 14; ++i) {
      code += QStringLiteral("MPI_Send(&v, 1, MPI_INT, 0, 0, MPI_COMM_WORLD); // %1\n").arg(i);
    }

    SourceCodeView view;
    view.resize(760, 440);
    view.setCurrentFile(QStringLiteral("/tmp/mpi_ranks.cpp"));
    view.setSourceCode(code);
    view.show();

    // 0-based RankLocation{rank_id, zero_based_line, is_active_rank} + 1-based executionLine.
    view.set_rank_locations({
        RankLocation{0, 2, true},
        RankLocation{1, 9, false},
        RankLocation{2, 9, false},
    });
    view.highlightExecutionLine(3);
    QCOMPARE(view.executionLine(), 3);
    QCOMPARE(view.rank_locations().size(), size_t{3});

    const QPixmap shot = view.grab();
    QVERIFY(!shot.isNull());
    QCOMPARE(shot.size(), view.size());
  }
};

}  // namespace

QTEST_MAIN(SourceCodeViewCutoverTests)
#include "test_source_code_view_cutover.moc"
