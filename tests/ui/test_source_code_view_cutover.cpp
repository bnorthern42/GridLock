/**
 * @file test_source_code_view_cutover.cpp
 * @brief Offscreen Qt6 cutover tests verifying `SourceCodeView` runs on `BufferEngine`,
 *        `EditorViewport`, `EditorController`, `EditorGutter`, and `TreeSitterService`
 *        with zero `QPlainTextEdit` inheritance (Milestone 3B-1).
 */

#include "ui/views/editor/SourceCodeView.hpp"

#include <QFile>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextDocument>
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

  void testLargeBuffer50kLinesMultiCursorUndoRedoAndNoShadowDoc() {
    constexpr int kLines = 55000;
    QString bigBuf;
    bigBuf.reserve(kLines * 34);
    for (int i = 1; i <= kLines; ++i) {
      if (i == 25000 || i == 25001) {
        bigBuf += QStringLiteral("double target_sym = %1.0;\n").arg(i);
      } else {
        bigBuf += QStringLiteral("int row_%1 = %1;\n").arg(i);
      }
    }

    SourceCodeView view;
    view.resize(760, 440);
    view.setCurrentFile(QStringLiteral("/tmp/large_55k.cpp"));
    view.setSourceCode(bigBuf);
    view.show();

    // Native LineWrapMode enum (zero QPlainTextEdit dependency) and zero QTextDocument mirror.
    view.setLineWrapMode(SourceCodeView::NoWrap);
    QCOMPARE(view.lineWrapMode(), SourceCodeView::NoWrap);
    QVERIFY2(view.findChildren<QTextDocument*>().isEmpty(),
             "SourceCodeView must hold zero QTextDocument shadow mirrors");
    QVERIFY(view.lineCount() >= kLines);

    // Jump to line 25000, multi-cursor select both "target_sym" occurrences via Ctrl+D,
    // replace with "edited_sym", then verify Undo/Redo.
    view.goToLine(25000);
    QCOMPARE(view.getCurrentLineNumber(), 25000);
    QTest::keyClick(&view, Qt::Key_Right, Qt::ControlModifier);  // after "double"
    QTest::keyClick(&view, Qt::Key_Right);                       // on "target_sym"
    QTest::keyClick(&view, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClick(&view, Qt::Key_D, Qt::ControlModifier);
    QTest::keyClicks(&view, QStringLiteral("edited_sym"));

    QVERIFY(view.isModified());
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(24999)),
             QStringLiteral("double edited_sym = 25000.0;"));
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(25000)),
             QStringLiteral("double edited_sym = 25001.0;"));
    QVERIFY(view.findChildren<QTextDocument*>().isEmpty());

    QTest::keyClick(&view, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(24999)),
             QStringLiteral("double target_sym = 25000.0;"));
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(25000)),
             QStringLiteral("double target_sym = 25001.0;"));

    QTest::keyClick(&view, Qt::Key_Y, Qt::ControlModifier);
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(24999)),
             QStringLiteral("double edited_sym = 25000.0;"));
    QCOMPARE(QString::fromStdString(view.bufferEngine().line_text(25000)),
             QStringLiteral("double edited_sym = 25001.0;"));
  }

  void testUnifiedAnchorStoreShiftsDiagnosticsGitDiffBreakpointsAndRankPcOnEditAndUndo() {
    QString code;
    for (int i = 1; i <= 12; ++i) {
      code += QStringLiteral("int v%1 = %1;\n").arg(i);
    }
    SourceCodeView view;
    view.resize(720, 420);
    view.setCurrentFile(QStringLiteral("/tmp/unified_anchors.cpp"));
    view.setSourceCode(code);
    view.show();

    view.toggleBreakpoint(5);
    view.set_rank_locations({RankLocation{0, 5, true}});  // 0-based line 5 -> 1-based line 6
    gridlock::core::utils::LspDiagnostic diag;
    diag.line = 7;
    diag.column = 4;
    diag.endColumn = 6;
    diag.severity = 1;
    diag.message = QStringLiteral("unused v7");
    view.setDiagnostics({diag});
    view.setGitLineStates({{8, SourceCodeView::GitLineState::Modified}});

    // Insert 2 lines at line 2 -> all 4 SourceCodeView marker kinds shift by +2!
    const size_t pos = view.bufferEngine().line_range(1).start_byte;
    view.bufferEngine().set_cursor(pos);
    view.bufferEngine().insert_text("// a\n// b\n");

    QVERIFY(view.hasBreakpoint(7));
    QCOMPARE(view.rank_locations().front().line, size_t{7});
    QCOMPARE(view.diagnostics().front().line, 9);
    QCOMPARE(view.gitLineState(10), SourceCodeView::GitLineState::Modified);
    QCOMPARE(view.gitLineState(8), SourceCodeView::GitLineState::Unchanged);

    // Undo restores all 4 marker kinds to their exact original lines!
    QVERIFY(view.bufferEngine().undo());
    QVERIFY(view.hasBreakpoint(5));
    QCOMPARE(view.rank_locations().front().line, size_t{5});
    QCOMPARE(view.diagnostics().front().line, 7);
    QCOMPARE(view.gitLineState(8), SourceCodeView::GitLineState::Modified);
  }
};

}  // namespace

QTEST_MAIN(SourceCodeViewCutoverTests)
#include "test_source_code_view_cutover.moc"
