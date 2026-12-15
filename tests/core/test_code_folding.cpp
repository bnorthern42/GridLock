/**
 * @file test_code_folding.cpp
 * @brief Behavioral tests for AST & preprocessor code folding, hierarchical `FoldTree`,
 *        visual-to-buffer line projection, `EditorGutter` fold chevrons, auto-unfold on
 *        debugger stop/jump, and Vim fold motions (`za`, `zo`, `zc`, `zO`, `zC`, `zM`, `zR`, `zj`, `zk`).
 */

#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QObject>
#include <QPixmap>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/editor/FoldTree.hpp"
#include "core/utils/SourceCodeFoldEngine.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/editor/EditorGutter.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/editor/VimInputHandler.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using gridlock::core::editor::AnchorCategory;
using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::FoldRangeEngine;
using gridlock::core::editor::FoldSourceLanguage;
using gridlock::core::editor::FoldSpan;
using gridlock::core::editor::Gravity;
using gridlock::core::editor::TextPoint;
using gridlock::core::utils::FoldLanguage;
using gridlock::core::utils::FoldRegion;
using gridlock::core::utils::FoldRegionKind;
using gridlock::core::utils::SourceCodeFoldEngine;
using gridlock::services::editor::EditorLanguage;
using gridlock::services::editor::TreeSitterService;
using gridlock::ui::SourceCodeView;
using gridlock::ui::editor::EditorGutter;
using gridlock::ui::editor::EditorViewport;
using gridlock::ui::editor::RankLocation;
using gridlock::ui::editor::VimInputHandler;

class TestCodeFolding : public QObject {
  Q_OBJECT

 private slots:
  void testCppFortranPreprocessorCommentAndLspFoldRanges();
  void testNestedFoldCollapseVisualProjectionIncrementalEditsAndGutterBadge();
  void testAutoUnfoldOnDebuggerStopAndUserJump();
  void testVimFoldMotionsZaZoZcZOMRZjZkAndExCommands();
};

namespace {

bool hasRegion(const QVector<FoldRegion>& regions, int startLine, int endLine) {
  for (const FoldRegion& r : regions) {
    if (r.startLine == startLine && r.endLine == endLine) return true;
  }
  return false;
}

bool hasSpan(const std::vector<FoldSpan>& spans, size_t start0, size_t end0) {
  for (const FoldSpan& s : spans) {
    if (s.start_line == start0 && s.end_line == end0) return true;
  }
  return false;
}

void sendVimChars(VimInputHandler& vim,
                  BufferEngine& engine,
                  EditorViewport& viewport,
                  std::string_view chars) {
  for (char c : chars) {
    const Qt::KeyboardModifiers mods =
        (c >= 'A' && c <= 'Z') ? Qt::ShiftModifier : Qt::NoModifier;
    const int key = (c >= 'a' && c <= 'z') ? (Qt::Key_A + (c - 'a'))
                    : (c >= 'A' && c <= 'Z') ? (Qt::Key_A + (c - 'A'))
                    : (c >= '0' && c <= '9') ? (Qt::Key_0 + (c - '0'))
                                             : static_cast<int>(c);
    QKeyEvent ev(QEvent::KeyPress, key, mods, QString(QLatin1Char(c)));
    (void)vim.handle_key_press(&ev, &engine, &viewport, false);
  }
}

}  // namespace

void TestCodeFolding::testCppFortranPreprocessorCommentAndLspFoldRanges() {
  // 1. C/C++ brace blocks, #pragma region, #if/#else/#endif, block & consecutive-// comments.
  const QString cppSrc = QStringLiteral(
      "namespace solver {\n"                              // 1
      "// single line comment with fake brace {\n"        // 2
      "/* block comment\n"                                // 3
      "   with fake { and } braces */\n"                  // 4
      "#pragma region Halo Exchange\n"                    // 5
      "#ifdef USE_MPI\n"                                  // 6
      "/// Doxygen line 1\n"                              // 7
      "/// Doxygen line 2\n"                              // 8
      "class Grid {\n"                                    // 9
      "public:\n"                                         // 10
      "  void step(int n) {\n"                            // 11
      "    const char* s = \"not a brace { }\";\n"        // 12
      "    const char c = '{';\n"                         // 13
      "    const char* raw = R\"delim(\n"                 // 14
      "      } fake raw brace {\n"                        // 15
      "    )delim\";\n"                                   // 16
      "    for (int i = 0; i < n; ++i) {\n"               // 17
      "      if (i > 0) {\n"                              // 18
      "        ++n;\n"                                    // 19
      "      }\n"                                         // 20
      "    }\n"                                           // 21
      "  }\n"                                             // 22
      "};\n"                                              // 23
      "#else\n"                                           // 24
      "void fallback_step()\n"                            // 25
      "{\n"                                               // 26
      "  return;\n"                                       // 27
      "}\n"                                               // 28
      "#endif\n"                                          // 29
      "#pragma endregion\n"                               // 30
      "} // namespace solver\n");                         // 31

  const QVector<FoldRegion> cppRegions =
      SourceCodeFoldEngine::computeFoldRegions(cppSrc, FoldLanguage::Cpp);
  QVERIFY2(hasRegion(cppRegions, 1, 31), "Missing namespace fold [1, 31]");
  QVERIFY2(hasRegion(cppRegions, 3, 4), "Missing multi-line block comment fold [3, 4]");
  QVERIFY2(hasRegion(cppRegions, 5, 30), "Missing #pragma region fold [5, 30]");
  QVERIFY2(hasRegion(cppRegions, 6, 29), "Missing #ifdef..#endif fold [6, 29]");
  QVERIFY2(hasRegion(cppRegions, 7, 8), "Missing consecutive // comment fold [7, 8]");
  QVERIFY2(hasRegion(cppRegions, 9, 23), "Missing class fold [9, 23]");
  QVERIFY2(hasRegion(cppRegions, 11, 22), "Missing method fold [11, 22]");
  QVERIFY2(hasRegion(cppRegions, 17, 21), "Missing for-loop fold [17, 21]");
  QVERIFY2(hasRegion(cppRegions, 18, 20), "Missing if-block fold [18, 20]");
  QVERIFY2(hasRegion(cppRegions, 24, 29), "Missing #else..#endif fold [24, 29]");

  // Fake braces inside single-line comments, strings, char literals, and raw strings must not fold.
  for (const FoldRegion& r : cppRegions) {
    QVERIFY2(r.startLine != 2 && r.startLine != 4 && r.startLine != 12 &&
                 r.startLine != 13 && r.startLine != 15,
             qPrintable(QStringLiteral("Spurious fold at line %1").arg(r.startLine)));
  }

  // TreeSitterService + FoldRangeEngine unifies next-line brace (`void fallback_step()\n{`) onto AST line 25 (0-based 24).
  BufferEngine eng(cppSrc.toStdString());
  const auto astSpans = TreeSitterService::extractFoldSpans(eng.piece_table(), EditorLanguage::Cpp);
  QVERIFY2(hasSpan(astSpans, 24, 27), "AST signature on line 25 with next-line '{' must fold [24, 27]");

  // 2. Fortran block constructs, derived TYPE, INTERFACE, #if/#endif, and multi-line '!' comments.
  const QString fortranSrc = QStringLiteral(
      "MODULE stencil_mod\n"                              // 1
      "  ! Header comment line 1\n"                       // 2
      "  ! Header comment line 2\n"                       // 3
      "  type :: mesh_t\n"                                // 4
      "    integer :: nx\n"                               // 5
      "  end type mesh_t\n"                               // 6
      "CONTAINS\n"                                        // 7
      "  Subroutine relax(n, a)\n"                        // 8
      "    integer, intent(in) :: n\n"                    // 9
      "    type(mesh_t) :: local_mesh\n"                  // 10
      "    real, intent(inout) :: a(:)\n"                 // 11
      "    character(len=32) :: msg = 'if (x) then do'\n" // 12
      "    integer :: i\n"                                // 13
      "#ifdef _OPENMP\n"                                  // 14
      "    DO i = 1, n\n"                                 // 15
      "      If (a(i) > 0.0) Then\n"                      // 16
      "        a(i) = 1.0\n"                              // 17
      "      END IF\n"                                    // 18
      "    end do\n"                                      // 19
      "#endif\n"                                          // 20
      "  End Subroutine relax\n"                          // 21
      "end module stencil_mod\n");                        // 22

  const QVector<FoldRegion> fortRegions =
      SourceCodeFoldEngine::computeFoldRegions(fortranSrc, FoldLanguage::Fortran);
  QVERIFY2(hasRegion(fortRegions, 1, 22), "Missing Fortran MODULE fold [1, 22]");
  QVERIFY2(hasRegion(fortRegions, 2, 3), "Missing Fortran multi-line '!' comment fold [2, 3]");
  QVERIFY2(hasRegion(fortRegions, 4, 6), "Missing Fortran derived TYPE fold [4, 6]");
  QVERIFY2(hasRegion(fortRegions, 8, 21), "Missing Fortran Subroutine fold [8, 21]");
  QVERIFY2(hasRegion(fortRegions, 14, 20), "Missing Fortran #ifdef..#endif fold [14, 20]");
  QVERIFY2(hasRegion(fortRegions, 15, 19), "Missing Fortran DO fold [15, 19]");
  QVERIFY2(hasRegion(fortRegions, 16, 18), "Missing Fortran IF..THEN fold [16, 18]");
  for (const FoldRegion& r : fortRegions) {
    QVERIFY2(r.startLine != 10 && r.startLine != 12,
             qPrintable(QStringLiteral("type(mesh_t) or string literal produced spurious fold at %1").arg(r.startLine)));
  }

  // 3. LSP `textDocument/foldingRange` fallback merges uncovered ranges cleanly.
  QJsonArray lspArr;
  lspArr.append(QJsonObject{{QStringLiteral("startLine"), 9},
                            {QStringLiteral("endLine"), 11},
                            {QStringLiteral("kind"), QStringLiteral("imports")}});
  const QVector<FoldRegion> parsedLsp = SourceCodeFoldEngine::parseLspFoldingRangesJson(lspArr);
  QCOMPARE(parsedLsp.size(), 1);
  QCOMPARE(parsedLsp[0].startLine, 10);
  QCOMPARE(parsedLsp[0].endLine, 12);
  QCOMPARE(parsedLsp[0].kind, FoldRegionKind::Imports);
  const QVector<FoldRegion> merged = SourceCodeFoldEngine::mergeLspFoldingRanges(fortRegions, parsedLsp);
  QVERIFY(hasRegion(merged, 10, 12));
}

void TestCodeFolding::testNestedFoldCollapseVisualProjectionIncrementalEditsAndGutterBadge() {
  // 0-based lines:
  // 0: namespace n {
  // 1:   void outer() {
  // 2:     if (cond) {
  // 3:       work_a();
  // 4:       work_b();
  // 5:     }
  // 6:     tail();
  // 7:   }
  // 8: }
  // 9: int after = 0;
  const std::string src =
      "namespace n {\n"
      "  void outer() {\n"
      "    if (cond) {\n"
      "      work_a();\n"
      "      work_b();\n"
      "    }\n"
      "    tail();\n"
      "  }\n"
      "}\n"
      "int after = 0;";

  BufferEngine engine(src);
  engine.fold_tree().set_spans(FoldRangeEngine::extract(engine.piece_table(), FoldSourceLanguage::Cpp));
  QCOMPARE(engine.line_count(), size_t{10});
  QCOMPARE(engine.total_visual_rows(), size_t{10});

  EditorViewport viewport(&engine);
  QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  font.setPointSize(11);
  viewport.set_editor_font(font);
  viewport.resize(680, 420);

  EditorGutter gutter(&viewport, &engine);
  gutter.refresh_folds();
  viewport.show();

  // Anchor a breakpoint on inner line 3 (`work_a();`) and line 9 (`int after = 0;`).
  QVERIFY(gutter.toggle_breakpoint(3));
  QVERIFY(gutter.toggle_breakpoint(9));

  // Collapse inner `if` fold [2, 5] (hides 3 lines: 3, 4, 5).
  QVERIFY(engine.fold_tree().close_fold_at(2, false).has_value());
  viewport.refresh_virtual_layout();
  QCOMPARE(engine.total_visual_rows(), size_t{7});
  QCOMPARE(viewport.collapsed_fold_badge_text(2), QStringLiteral("... (3 lines)"));
  QVERIFY(engine.is_line_hidden(3));
  QVERIFY(engine.is_line_hidden(5));
  QVERIFY(!engine.is_line_hidden(6));

  // Verify exact visual <-> buffer row mapping across collapsed inner block:
  QCOMPARE(engine.buffer_line_to_visual_row(0), size_t{0});
  QCOMPARE(engine.buffer_line_to_visual_row(2), size_t{2});
  QCOMPARE(engine.buffer_line_to_visual_row(6), size_t{3});
  QCOMPARE(engine.buffer_line_to_visual_row(9), size_t{6});
  QCOMPARE(engine.visual_row_to_buffer_line(2), size_t{2});
  QCOMPARE(engine.visual_row_to_buffer_line(3), size_t{6});
  QCOMPARE(engine.visual_row_to_buffer_line(6), size_t{9});

  // Now collapse outer function [1, 7] via synthetic click on EditorGutter's QtAwesome fold chevron!
  QSignalSpy foldSpy(&gutter, &EditorGutter::foldToggled);
  QTest::mouseClick(&gutter, Qt::LeftButton, Qt::NoModifier, gutter.fold_click_point(1));
  QCOMPARE(foldSpy.count(), 1);
  QVERIFY(engine.fold_tree().is_collapsed(1));
  // Hides lines 2..7 (6 lines total); 10 - 6 = 4 visual rows (lines 0, 1, 8, 9).
  QCOMPARE(engine.total_visual_rows(), size_t{4});
  QCOMPARE(viewport.collapsed_fold_badge_text(1), QStringLiteral("... (6 lines)"));
  QCOMPARE(engine.visual_row_to_buffer_line(0), size_t{0});
  QCOMPARE(engine.visual_row_to_buffer_line(1), size_t{1});
  QCOMPARE(engine.visual_row_to_buffer_line(2), size_t{8});
  QCOMPARE(engine.visual_row_to_buffer_line(3), size_t{9});

  // Offscreen render grab verifies QtAwesome chevron & summary pill painting executes cleanly.
  QVERIFY(!viewport.grab().isNull());
  QVERIFY(!gutter.grab().isNull());

  // Re-opening outer function [1, 7] via gutter click MUST preserve inner `if` [2, 5] collapsed!
  QTest::mouseClick(&gutter, Qt::LeftButton, Qt::NoModifier, gutter.fold_click_point(1));
  QCOMPARE(foldSpy.count(), 2);
  QVERIFY(!engine.fold_tree().is_collapsed(1));
  QVERIFY(engine.fold_tree().is_collapsed(2));
  QCOMPARE(engine.total_visual_rows(), size_t{7});

  // Incremental PieceTable edit above the collapsed fold shifts both FoldTree spans AND AnchorStore breakpoints!
  engine.set_cursor_point(TextPoint{0, 0});
  engine.insert_text("// header A\n// header B\n");
  // Inner `if` [2, 5] shifted by +2 -> [4, 7] and stays collapsed!
  QVERIFY(engine.fold_tree().is_collapsed(4));
  QCOMPARE(engine.fold_tree().collapsed_line_count(4), size_t{3});
  // Breakpoints at 3 & 9 shifted to 5 & 11 intact!
  QCOMPARE(gutter.breakpoint_lines(), (std::vector<size_t>{5, 11}));

  // Undo restores FoldTree collapsed span back to [2, 5] and breakpoints back to {3, 9}!
  QVERIFY(engine.undo());
  QVERIFY(engine.fold_tree().is_collapsed(2));
  QCOMPARE(gutter.breakpoint_lines(), (std::vector<size_t>{3, 9}));
}

void TestCodeFolding::testAutoUnfoldOnDebuggerStopAndUserJump() {
  const QString src = QStringLiteral(
      "namespace hpc {\n"         // 1 (0-based 0)
      "  void kernel() {\n"       // 2 (0-based 1)
      "    for (int i=0;i<4;++i){\n" // 3 (0-based 2)
      "      compute(i);\n"       // 4 (0-based 3)
      "    }\n"                   // 5 (0-based 4)
      "  }\n"                     // 6 (0-based 5)
      "}\n");                     // 7 (0-based 6)

  // 1. Standalone EditorViewport + EditorGutter: active MPI rank stop & jump_to_line auto-unfold enclosing folds.
  {
    BufferEngine engine(src.toStdString());
    engine.fold_tree().set_spans(FoldRangeEngine::extract(engine.piece_table(), FoldSourceLanguage::Cpp));
    EditorViewport viewport(&engine);
    EditorGutter gutter(&viewport, &engine);
    viewport.resize(640, 360);

    QVERIFY(engine.fold_tree().close_all());
    viewport.refresh_virtual_layout();
    QVERIFY(engine.is_line_hidden(3));
    QCOMPARE(engine.total_visual_rows(), size_t{2});  // Line 0 (`namespace hpc {`) + trailing newline line 7 visible.

    // Debugger stops Rank 0 (active) on 0-based line 3 (`compute(i);`) -> all enclosing folds [0,6], [1,5], [2,4] unfold!
    gutter.set_rank_locations({RankLocation{0, 3, true}});
    QVERIFY(!engine.is_line_hidden(3));
    QCOMPARE(engine.total_visual_rows(), engine.line_count());

    // Collapse all again and jump_to_line(3) -> auto-unfolds!
    QVERIFY(engine.fold_tree().close_all());
    viewport.refresh_virtual_layout();
    QVERIFY(engine.is_line_hidden(3));
    viewport.jump_to_line(3);
    QVERIFY(!engine.is_line_hidden(3));
    QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{3});
  }

  // 2. SourceCodeView: foldAll() -> setExecutionLine(4) & goToLine(4) auto-unfold cleanly.
  {
    SourceCodeView view;
    view.resize(700, 400);
    view.setCurrentFile(QStringLiteral("/tmp/fold_stop_test.cpp"));
    view.setPlainText(src);
    view.refreshFoldRegions();
    view.foldAll();
    QVERIFY(!view.isLineVisible(4));

    view.setExecutionLine(4);
    QVERIFY(view.isLineVisible(4));

    view.foldAll();
    QVERIFY(!view.isLineVisible(4));
    view.goToLine(4);
    QVERIFY(view.isLineVisible(4));
    QCOMPARE(view.currentLineNumber(), 4);
  }
}

void TestCodeFolding::testVimFoldMotionsZaZoZcZOMRZjZkAndExCommands() {
  // 0-based lines:
  // 0: namespace pkg {
  // 1:   void alpha() {
  // 2:     if (flag) {
  // 3:       step1();
  // 4:     }
  // 5:   }
  // 6:   void beta() {
  // 7:     step2();
  // 8:   }
  // 9: }
  const std::string src =
      "namespace pkg {\n"
      "  void alpha() {\n"
      "    if (flag) {\n"
      "      step1();\n"
      "    }\n"
      "  }\n"
      "  void beta() {\n"
      "    step2();\n"
      "  }\n"
      "}";

  BufferEngine engine(src);
  engine.fold_tree().set_spans(FoldRangeEngine::extract(engine.piece_table(), FoldSourceLanguage::Cpp));
  EditorViewport viewport(&engine);
  viewport.resize(640, 360);

  VimInputHandler vim;
  vim.set_enabled(true, &engine, &viewport);

  // Start on line 3 (`step1();`) inside inner `if` [2, 4].
  engine.set_cursor_point(TextPoint{3, 6});

  // `zc` closes innermost enclosing fold [2, 4] and clamps cursor onto header line 2!
  sendVimChars(vim, engine, viewport, "zc");
  QVERIFY(engine.fold_tree().is_collapsed(2));
  QVERIFY(!engine.fold_tree().is_collapsed(1));
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{2});

  // `j` from collapsed header line 2 skips hidden lines 3..4 and lands directly on line 5 (`  }`)!
  sendVimChars(vim, engine, viewport, "j");
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{5});
  // `k` from line 5 steps back onto collapsed header line 2!
  sendVimChars(vim, engine, viewport, "k");
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{2});

  // `za` toggles line 2 open; second `za` toggles line 2 closed again!
  sendVimChars(vim, engine, viewport, "za");
  QVERIFY(!engine.fold_tree().is_collapsed(2));
  sendVimChars(vim, engine, viewport, "za");
  QVERIFY(engine.fold_tree().is_collapsed(2));

  // `zo` opens line 2.
  sendVimChars(vim, engine, viewport, "zo");
  QVERIFY(!engine.fold_tree().is_collapsed(2));

  // `zC` on line 3 recursively closes outermost enclosing fold [0, 9] AND nested [1, 5], [2, 4]!
  engine.set_cursor_point(TextPoint{3, 6});
  sendVimChars(vim, engine, viewport, "zC");
  QVERIFY(engine.fold_tree().is_collapsed(0));
  QVERIFY(engine.fold_tree().is_collapsed(1));
  QVERIFY(engine.fold_tree().is_collapsed(2));
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{0});

  // `zo` on line 0 opens ONLY outer [0, 9], leaving [1, 5] and [2, 4] collapsed!
  sendVimChars(vim, engine, viewport, "zo");
  QVERIFY(!engine.fold_tree().is_collapsed(0));
  QVERIFY(engine.fold_tree().is_collapsed(1));
  QVERIFY(engine.fold_tree().is_collapsed(2));

  // `zO` on line 1 recursively opens [1, 5] AND [2, 4]!
  engine.set_cursor_point(TextPoint{1, 2});
  sendVimChars(vim, engine, viewport, "zO");
  QVERIFY(!engine.fold_tree().is_collapsed(1));
  QVERIFY(!engine.fold_tree().is_collapsed(2));

  // `zM` closes all folds; `zR` opens all folds!
  sendVimChars(vim, engine, viewport, "zM");
  QCOMPARE(engine.total_visual_rows(), size_t{1});
  sendVimChars(vim, engine, viewport, "zR");
  QCOMPARE(engine.total_visual_rows(), size_t{10});

  // `zj` / `zk` jump across visible fold start lines (0 -> 1 -> 2 -> 6 and back 6 -> 2 -> 1 -> 0)!
  engine.set_cursor_point(TextPoint{0, 0});
  sendVimChars(vim, engine, viewport, "zj");
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{1});
  sendVimChars(vim, engine, viewport, "zj");
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{2});
  sendVimChars(vim, engine, viewport, "zj");
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{6});
  sendVimChars(vim, engine, viewport, "2zk");
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{1});

  // Collapse `alpha()` [1, 5] (`zc`): now inner fold start 2 is hidden, so `zj` jumps directly 1 -> 6 (`beta()`)!
  sendVimChars(vim, engine, viewport, "zc");
  QVERIFY(engine.fold_tree().is_collapsed(1));
  sendVimChars(vim, engine, viewport, "zj");
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{6});

  // Direct line jump `4G` (1-based line 4 = 0-based line 3 inside collapsed `alpha()`) auto-unfolds!
  sendVimChars(vim, engine, viewport, "4G");
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{3});
  QVERIFY(!engine.is_line_hidden(3));
}

QTEST_MAIN(TestCodeFolding)
#include "test_code_folding.moc"
