/**
 * @file test_ui_code_folding.cpp
 * @brief Headless QTest coverage for SourceCodeView code folding, gutter chevron clicks, shortcuts, and auto-unfold.
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTextBlock>

#include "core/managers/ShortcutManager.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

void TestMainWindowUI::testCodeFoldingWorkflowAndAutoUnfold() {
  gridlock::ui::SourceCodeView view;
  view.resize(760, 480);
  view.setCurrentFile(QStringLiteral("/tmp/fold_test.cpp"));
  const QString sampleCpp = QStringLiteral(
      "void outer() {\n"        // 1 (outer start)
      "  int a = 1;\n"          // 2
      "  if (a > 0) {\n"        // 3 (inner start)
      "    int b = 2;\n"        // 4
      "    a += b;\n"           // 5
      "  }\n"                   // 6 (inner end)
      "  int c = a;\n"          // 7
      "}\n"                     // 8 (outer end)
      "int main() {\n"          // 9 (main start)
      "  outer();\n"            // 10
      "  return 0;\n"           // 11
      "}\n");                   // 12 (main end)
  view.setSourceCode(sampleCpp);
  view.show();
  QApplication::processEvents();

  auto isLineVisible = [&](int lineOneBased) {
    const QTextBlock b = view.document()->findBlockByNumber(lineOneBased - 1);
    return b.isValid() && b.isVisible();
  };

  QVERIFY(view.isFoldableLine(1));
  QVERIFY(view.isFoldableLine(3));
  QVERIFY(view.isFoldableLine(9));
  QVERIFY(!view.isFoldableLine(2));

  // 1. Fold inner block [3..6], then fold outer block [1..8]; unfolding outer must preserve folded inner block.
  QVERIFY(view.foldBlockAtLine(3));
  QVERIFY(view.isLineFolded(3));
  QVERIFY(isLineVisible(3));
  QVERIFY(!isLineVisible(4));
  QVERIFY(!isLineVisible(5));
  QVERIFY(!isLineVisible(6));
  QVERIFY(isLineVisible(7));

  QVERIFY(view.foldBlockAtLine(1));
  QVERIFY(view.isLineFolded(1));
  QVERIFY(isLineVisible(1));
  for (int ln = 2; ln <= 8; ++ln) QVERIFY(!isLineVisible(ln));
  QVERIFY(isLineVisible(9));

  QVERIFY(view.unfoldBlockAtLine(1));
  QVERIFY(!view.isLineFolded(1));
  QVERIFY(isLineVisible(2));
  QVERIFY(isLineVisible(3));
  QVERIFY2(view.isLineFolded(3) && !isLineVisible(4) && !isLineVisible(6),
           "Unfolding outer region must preserve independently folded inner block");
  QVERIFY(isLineVisible(7));
  QVERIFY(isLineVisible(8));

  // 2. foldAll() and unfoldAll().
  view.foldAll();
  QVERIFY(view.isLineFolded(1));
  QVERIFY(view.isLineFolded(9));
  QVERIFY(!isLineVisible(2));
  QVERIFY(!isLineVisible(10));

  view.unfoldAll();
  for (int ln = 1; ln <= 12; ++ln) QVERIFY(isLineVisible(ln));

  // 3. Auto-unfold on setExecutionLine() and goToLine().
  QVERIFY(view.foldBlockAtLine(3));
  QVERIFY(view.foldBlockAtLine(1));
  QVERIFY(!isLineVisible(5));
  view.setExecutionLine(5);
  QVERIFY2(isLineVisible(5), "Debugger stop inside folded block must auto-unfold enclosing regions");
  QVERIFY(!view.isLineFolded(1) && !view.isLineFolded(3));

  QVERIFY(view.foldBlockAtLine(9));
  QVERIFY(!isLineVisible(11));
  view.goToLine(11);
  QVERIFY2(isLineVisible(11), "goToLine() inside folded block must auto-unfold enclosing regions");
  QCOMPARE(view.getCurrentLineNumber(), 11);

  // 4. Clicking the fold-chevron lane in LineNumberArea toggles folding without toggling breakpoints.
  QWidget* gutter = nullptr;
  for (QWidget* w : view.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (w != view.viewport() && w->width() == view.lineNumberAreaWidth()) {
      gutter = w;
      break;
    }
  }
  QVERIFY(gutter != nullptr);
  const QTextBlock b9 = view.document()->findBlockByNumber(8);
  const int y9 = view.cursorRect(QTextCursor(b9)).center().y();
  const int foldX = view.lineNumberAreaWidth() - (view.gutterFoldLaneWidth() / 2) - 2;
  QVERIFY(!view.hasBreakpoint(9));
  QVERIFY(!view.isLineFolded(9));
  QTest::mouseClick(gutter, Qt::LeftButton, Qt::NoModifier, QPoint(foldX, y9));
  QApplication::processEvents();
  QVERIFY2(view.isLineFolded(9), "Left-clicking fold chevron lane must fold the line");
  QVERIFY2(!view.hasBreakpoint(9), "Left-clicking fold chevron lane must not toggle a breakpoint");

  QTest::mouseClick(gutter, Qt::LeftButton, Qt::NoModifier, QPoint(foldX, y9));
  QApplication::processEvents();
  QVERIFY2(!view.isLineFolded(9), "Second click in fold chevron lane must unfold the line");

  // 5. Keyboard shortcuts Ctrl+Shift+[ and Ctrl+Shift+] fold/unfold enclosing block.
  view.goToLine(10);
  QTest::keyClick(&view, Qt::Key_BracketLeft, Qt::ControlModifier | Qt::ShiftModifier);
  QApplication::processEvents();
  QVERIFY2(view.isLineFolded(9), "Ctrl+Shift+[ must fold enclosing block");

  QTest::keyClick(&view, Qt::Key_BracketRight, Qt::ControlModifier | Qt::ShiftModifier);
  QApplication::processEvents();
  QVERIFY2(!view.isLineFolded(9), "Ctrl+Shift+] must unfold enclosing block");

  // 6. Verify ShortcutManager and CommandPaletteDialog registration.
  auto& mw = gridlock::tests::acquireSharedMainWindow();
  auto& sm = gridlock::core::ShortcutManager::instance();
  QVERIFY(!sm.shortcutForAction(QStringLiteral("editor.fold_block")).isEmpty());
  QVERIFY(!sm.shortcutForAction(QStringLiteral("editor.unfold_block")).isEmpty());
  gridlock::ui::CommandPaletteDialog cp(&mw);
  cp.populateFromMainWindow(&mw);
  cp.openWithPrefix(QStringLiteral(">Fold All"));
  QVERIFY(cp.resultCount() > 0);
  cp.close();
}
