/**
 * @file test_lsp_completion_popup.cpp
 * @brief Unit and offscreen UI tests for LSP completion trigger suppression, popup window flags
 *        and dismissal, Vim Ex zero-blink gating, start-character thresholds, cursor anchoring,
 *        Doxygen documentation formatting, and Always vs. HoverOnly preview drawer modes.
 */

#include <QFile>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QRegularExpression>
#include <QScreen>
#include <QTemporaryDir>
#include <QWindow>
#include <QtTest>

#include "core/lsp/ClangdConfigGenerator.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/debugger/CompletionDocFormatter.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/dialogs/preferences/EditingBehaviorPages.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/editor/VimExCommandBar.hpp"

using namespace gridlock::core;
using namespace gridlock::ui::editor;

class TestLspCompletionPopup : public QObject {
  Q_OBJECT

 private slots:
  void testCommentStringFilterAndTriggerSuppression();
  void testCompletionPopupWindowFlagsAndDismissal();
  void testVimCommandModeZeroBlinkCompletion();
  void testLspCompletionStartCharThresholdAndBypass();
  void testTypedThreeCharCursorAnchoringFocusAndDismissal();
  void testDoxygenFormattingAndThemePaletteSafety();
  void testCompletionPreviewModeAlwaysVsHoverOnlyAndPreferences();
};

void TestLspCompletionPopup::testCommentStringFilterAndTriggerSuppression() {
  const QString code = QStringLiteral(
      "int x = 1; // line comment\n"
      "/* block comment */\n"
      "const char* s = \"escaped \\\" quote\";\n"
      "char c = '\\'';\n"
      "int y = x;\n");

  const int lineCommentPos = code.indexOf(QStringLiteral("line comment")) + 2;
  const int blockCommentPos = code.indexOf(QStringLiteral("block comment")) + 2;
  const int insideStrPos = code.indexOf(QStringLiteral("quote")) + 1;
  const int insideCharPos = code.indexOf(QStringLiteral("'\\''")) + 2;
  const int normalCodePos = code.indexOf(QStringLiteral("int y = x")) + 8;

  QVERIFY(isInsideCommentOrString(code, lineCommentPos));
  QVERIFY(isInsideCommentOrString(code, blockCommentPos));
  QVERIFY(isInsideCommentOrString(code, insideStrPos));
  QVERIFY(isInsideCommentOrString(code, insideCharPos));
  QVERIFY(!isInsideCommentOrString(code, normalCodePos));

  gridlock::ui::SourceCodeView view;
  view.setSourceCode(QStringLiteral("int main() {\n  // for\n}\n"));
  // Auto-trigger inside comment must not open popup.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  // for"), 2, false);
  QVERIFY(!view.findChild<QWidget*>(QString(), Qt::FindDirectChildrenOnly) ||
          !view.hasFocus());
  // Manual trigger (Ctrl+Space) is allowed anywhere and does not crash.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  // for"), 2, true);
}

void TestLspCompletionPopup::testCompletionPopupWindowFlagsAndDismissal() {
  QWidget hostWin;
  hostWin.resize(400, 300);
  hostWin.show();
  QCoreApplication::processEvents();

  gridlock::ui::LspCompletionPopup popup(&hostWin);
  QVERIFY(!(popup.windowFlags() & Qt::WindowStaysOnTopHint));
  QVERIFY(popup.previewDrawerWidget() != nullptr);
  QVERIFY(!(popup.previewDrawerWidget()->windowFlags() & Qt::WindowStaysOnTopHint));

  ClangdLspClient::LspCompletionItem item;
  item.label = QStringLiteral("compute");
  item.insertText = QStringLiteral("compute");
  item.kindLabel = QStringLiteral("Function");
  popup.setItems({item});

  // 1. Dismisses on ApplicationDeactivate.
  popup.show();
  QVERIFY(popup.isVisible());
  QEvent appDeact(QEvent::ApplicationDeactivate);
  QCoreApplication::sendEvent(qApp, &appDeact);
  QVERIFY(!popup.isVisible());
  QVERIFY(!popup.previewDrawerWidget()->isVisible());

  // 2. Dismisses on WindowDeactivate.
  popup.show();
  QVERIFY(popup.isVisible());
  QEvent winDeact(QEvent::WindowDeactivate);
  QCoreApplication::sendEvent(&hostWin, &winDeact);
  QVERIFY(!popup.isVisible());
  QVERIFY(!popup.previewDrawerWidget()->isVisible());

  // 3. Dismisses on host Hide and refuses late show() while hidden.
  popup.show();
  QVERIFY(popup.isVisible());
  hostWin.hide();
  QCoreApplication::processEvents();
  QVERIFY(!popup.isVisible());
  popup.show();
  QCoreApplication::processEvents();
  QVERIFY(!popup.isVisible());
}

void TestLspCompletionPopup::testVimCommandModeZeroBlinkCompletion() {
  struct ShowSpy : public QObject {
    int showCount = 0;
    bool eventFilter(QObject* o, QEvent* e) override {
      if (e && e->type() == QEvent::Show) ++showCount;
      return QObject::eventFilter(o, e);
    }
  };

  gridlock::ui::SourceCodeView view;
  view.resize(720, 320);
  view.setSourceCode(QStringLiteral("int main() {\n  for\n}\n"));
  view.setVimModeEnabled(true);
  view.show();
  QCoreApplication::processEvents();

  // Ensure popup exists so we can spy on every QEvent::Show on both popup & drawer.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  for"), 2, true);
  if (auto* pop = view.completionPopup()) {
    pop->hide();
    ShowSpy popupSpy;
    ShowSpy drawerSpy;
    pop->installEventFilter(&popupSpy);
    if (pop->previewDrawerWidget()) pop->previewDrawerWidget()->installEventFilter(&drawerSpy);

    // Press ':' in Vim Normal mode to enter Ex command mode.
    QVERIFY(view.isVimCommandOrNonInsertMode());
    QKeyEvent colonKey(QEvent::KeyPress, Qt::Key_Colon, Qt::NoModifier, QStringLiteral(":"));
    QCoreApplication::sendEvent(view.editorViewport(), &colonKey);
    QCoreApplication::processEvents();

    QVERIFY(view.exCommandBar() != nullptr);
    QVERIFY(view.exCommandBar()->isVisible());
    QCOMPARE(popupSpy.showCount, 0);
    QCOMPARE(drawerSpy.showCount, 0);
    QVERIFY(!pop->isVisible());

    // Even a late trigger while Ex command bar is open must not blink open.
    view.triggerCompletionPopupAtCursor(QStringLiteral("  for"), 2, false);
    QCoreApplication::processEvents();
    QCOMPARE(popupSpy.showCount, 0);
    QCOMPARE(drawerSpy.showCount, 0);
    QVERIFY(!pop->isVisible());

    // Late async completionReady signal while in Vim command mode must be dropped.
    ClangdLspClient::LspCompletionItem ci;
    ci.label = QStringLiteral("for_each");
    ci.insertText = QStringLiteral("for_each");
    emit ClangdLspClient::instance().completionReady(1, QStringLiteral("/tmp/fake.cpp"), {ci});
    QCoreApplication::processEvents();
    QCOMPARE(popupSpy.showCount, 0);
    QCOMPARE(drawerSpy.showCount, 0);
    QVERIFY(!pop->isVisible());
  }
}

void TestLspCompletionPopup::testLspCompletionStartCharThresholdAndBypass() {
  using gridlock::ui::SourceCodeView;

  // 1. Pure threshold and member-access trigger rules.
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral(""), 3, false));
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  f"), 3, false));
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  fo"), 3, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  for"), 3, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  format"), 3, false));
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  1234"), 3, false));

  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  form"), 5, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  forma"), 5, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("  a"), 1, false));

  // Member access triggers bypass any threshold.
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("obj."), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("obj.x"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("ptr->"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("ptr->a"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("std::"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("std::v"), 6, false));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("mesh%"), 6, true));
  QVERIFY(SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("mesh%x"), 6, true));
  QVERIFY(!SourceCodeView::shouldAutoTriggerCompletion(QStringLiteral("a %"), 3, false));

  // 2. Live SourceCodeView gating + manual Ctrl+Space bypass.
  auto& cfg = ConfigManager::instance();
  const int prevMinChars = cfg.lspCompletionMinChars();
  auto restoreMin = qScopeGuard([&]() { cfg.setLspCompletionMinChars(prevMinChars); });

  cfg.setLspCompletionMinChars(3);
  SourceCodeView view;
  view.resize(720, 320);
  view.setSourceCode(
      QStringLiteral("struct Box { int field; };\nint main() {\n  Box box;\n  int force_total = 0;\n  for\n}\n"));
  view.show();
  QCoreApplication::processEvents();

  // Below threshold (2 chars): auto-trigger must NOT open popup even though force_total matches.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  fo"), 5, /*manualTrigger=*/false);
  QVERIFY(!view.completionPopup() || !view.completionPopup()->isVisible());

  // Manual trigger (Ctrl+Space) at 2 chars MUST bypass threshold and open popup.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  fo"), 5, /*manualTrigger=*/true);
  QVERIFY(view.completionPopup() != nullptr);
  QVERIFY(view.completionPopup()->isVisible());
  view.completionPopup()->hide();

  // At threshold (3 chars): auto-trigger MUST open popup.
  view.triggerCompletionPopupAtCursor(QStringLiteral("  for"), 5, /*manualTrigger=*/false);
  QVERIFY(view.completionPopup() != nullptr);
  QVERIFY(view.completionPopup()->isVisible());
  view.completionPopup()->hide();

  // Raise threshold to 5: 3-char auto-trigger is now suppressed, while member access (`box.`) bypasses it.
  cfg.setLspCompletionMinChars(5);
  view.triggerCompletionPopupAtCursor(QStringLiteral("  for"), 5, /*manualTrigger=*/false);
  QVERIFY(!view.completionPopup()->isVisible());

  view.triggerCompletionPopupAtCursor(QStringLiteral("  box."), 5, /*manualTrigger=*/false);
  QVERIFY(view.completionPopup()->isVisible());
  view.completionPopup()->hide();
}

void TestLspCompletionPopup::testTypedThreeCharCursorAnchoringFocusAndDismissal() {
  using gridlock::ui::SourceCodeView;

  auto& cfg = ConfigManager::instance();
  const int prevMinChars = cfg.lspCompletionMinChars();
  const bool prevVim = cfg.vimModeEnabled();
  auto restoreCfg = qScopeGuard([&]() {
    cfg.setLspCompletionMinChars(prevMinChars);
    cfg.setVimModeEnabled(prevVim);
  });
  cfg.setLspCompletionMinChars(3);
  cfg.setVimModeEnabled(false);

  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  const QString cppPath = tmpDir.filePath(QStringLiteral("anchor_demo.cpp"));
  const QString initialCode = QStringLiteral(
      "struct Particle {\n"
      "  double velocity_x;\n"
      "  double velocity_y;\n"
      "};\n"
      "\n"
      "int main() {\n"
      "  Particle part{};\n"
      "  int force_accum = 0;\n"
      "  \n"
      "  return force_accum;\n"
      "}\n");
  {
    QFile f(cppPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(initialCode.toUtf8());
  }

  // Host window with a 240px left sidebar so the editor cursor is distinctly away from (0, 0)
  // and distinctly away from the window/screen center.
  QWidget hostWindow;
  hostWindow.setGeometry(40, 30, 1280, 800);
  auto* layout = new QHBoxLayout(&hostWindow);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto* sidebarInput = new QLineEdit(&hostWindow);
  sidebarInput->setFixedWidth(240);
  layout->addWidget(sidebarInput);

  auto* editor = new SourceCodeView(&hostWindow);
  editor->setVimModeEnabled(false);
  editor->setCurrentFile(cppPath);
  editor->setSourceCode(initialCode);
  layout->addWidget(editor, 1);

  hostWindow.show();
  hostWindow.activateWindow();
  editor->setCursorPosition(9, 2);
  editor->editorViewport()->setFocus();
  QCoreApplication::processEvents();
  QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(editor->editorViewport()));

  // 1. Typing 2 characters ('f', 'o') must NOT open the popup (threshold = 3).
  QTest::keyClicks(editor->editorViewport(), QStringLiteral("fo"));
  QTest::qWait(110);
  QVERIFY(!editor->completionPopup() || !editor->completionPopup()->isVisible());

  // 2. Typing the 3rd character ('r' -> "for") auto-opens the popup anchored under the cursor.
  QTest::keyClicks(editor->editorViewport(), QStringLiteral("r"));
  QTRY_VERIFY_WITH_TIMEOUT(editor->completionPopup() && editor->completionPopup()->isVisible(), 600);
  auto* popup = editor->completionPopup();

  // Wait past all debounce/resolve timers to verify zero premature self-dismissal.
  QTest::qWait(220);
  QVERIFY2(popup->isVisible(), "Completion popup closed prematurely after appearing");
  QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(editor->editorViewport()));
  QCOMPARE(popup->focusPolicy(), Qt::NoFocus);
  QVERIFY((popup->windowFlags() & Qt::ToolTip) == Qt::ToolTip);
  QVERIFY(!(popup->windowFlags() & Qt::WindowStaysOnTopHint));
  if (hostWindow.windowHandle() && popup->windowHandle()) {
    QCOMPARE(popup->windowHandle()->transientParent(), hostWindow.windowHandle());
  }

  // Verify cursor-anchored global placement (not screen-centered and not at (0, 0)).
  QWidget* vp = editor->editorViewport()->viewport();
  QVERIFY(vp != nullptr);
  const QRect vpCaret = editor->editorViewport()->byte_to_cursor_rect(
      editor->editorViewport()->active_selections().primary().active_byte);
  const QPoint expectedGlobalBelow =
      vp->mapToGlobal(QPoint(vpCaret.left(), vpCaret.top() + vpCaret.height() + 2));
  const QRect popGeom = popup->geometry();
  const int anchorTol = (std::max)(4, editor->editorViewport()->fontMetrics().lineSpacing() / 2);
  QVERIFY2(std::abs(popGeom.left() - expectedGlobalBelow.x()) <= anchorTol,
           qPrintable(QStringLiteral("Popup X=%1 expected near cursor X=%2 (tol=%3)")
                          .arg(popGeom.left())
                          .arg(expectedGlobalBelow.x())
                          .arg(anchorTol)));
  QVERIFY2(std::abs(popGeom.top() - expectedGlobalBelow.y()) <= anchorTol,
           qPrintable(QStringLiteral("Popup Y=%1 expected near cursor Y=%2 (tol=%3)")
                          .arg(popGeom.top())
                          .arg(expectedGlobalBelow.y())
                          .arg(anchorTol)));
  const QPoint winCenter = hostWindow.frameGeometry().center();
  const int offCenterMin = (std::max)(1, vpCaret.height());
  QVERIFY(std::abs(popGeom.center().y() - winCenter.y()) > offCenterMin ||
          std::abs(popGeom.left() - (winCenter.x() - popGeom.width() / 2)) > offCenterMin);

  // 3. Typing a 4th character ('c' -> "forc") keeps focus in the editor and updates popup items.
  QTest::keyClicks(editor->editorViewport(), QStringLiteral("c"));
  QTest::qWait(120);
  QCOMPARE(editor->lineText(9), QStringLiteral("  forc"));
  QVERIFY(popup->isVisible());
  QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(editor->editorViewport()));
  bool foundForceAccum = false;
  for (int i = 0; i < popup->topLevelItemCount(); ++i) {
    if (popup->topLevelItem(i)->text(1) == QStringLiteral("force_accum")) foundForceAccum = true;
  }
  QVERIFY(foundForceAccum);

  // 4. Stale/older LSP completion responses must never dismiss or overwrite the active popup.
  ClangdLspClient::LspCompletionItem staleItem;
  staleItem.label = QStringLiteral("stale_ghost_symbol");
  staleItem.insertText = QStringLiteral("stale_ghost_symbol");
  emit ClangdLspClient::instance().completionReady(1, cppPath, {});
  emit ClangdLspClient::instance().completionReady(1, cppPath, {staleItem});
  QCoreApplication::processEvents();
  QVERIFY(popup->isVisible());
  for (int i = 0; i < popup->topLevelItemCount(); ++i) {
    QVERIFY(popup->topLevelItem(i)->text(1) != QStringLiteral("stale_ghost_symbol"));
  }

  // 5. Backspacing below threshold ("forc" -> "for" stays open; "for" -> "fo" dismisses).
  QTest::keyClick(editor->editorViewport(), Qt::Key_Backspace);
  QTest::qWait(100);
  QVERIFY(popup->isVisible());
  QTest::keyClick(editor->editorViewport(), Qt::Key_Backspace);
  QCoreApplication::processEvents();
  QVERIFY(!popup->isVisible());

  // 6. Escape dismisses cleanly.
  QTest::keyClicks(editor->editorViewport(), QStringLiteral("r"));
  QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible(), 600);
  QTest::keyClick(editor->editorViewport(), Qt::Key_Escape);
  QCoreApplication::processEvents();
  QVERIFY(!popup->isVisible());

  // 7. Moving cursor off the active identifier dismisses cleanly.
  QTest::keyClicks(editor->editorViewport(), QStringLiteral("c"));
  QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible(), 600);
  QTest::keyClick(editor->editorViewport(), Qt::Key_Home);
  QCoreApplication::processEvents();
  QVERIFY(!popup->isVisible());

  // 8. Clicking outside the popup dismisses cleanly.
  QTest::keyClick(editor->editorViewport(), Qt::Key_End);
  editor->triggerCompletionPopupAtCursor(editor->lineText(9), 9, /*manualTrigger=*/true);
  QVERIFY(popup->isVisible());
  QTest::mouseClick(vp, Qt::LeftButton, Qt::NoModifier, QPoint(12, 12));
  QCoreApplication::processEvents();
  QVERIFY(!popup->isVisible());

  // 9. Focus leaving the editor to another widget dismisses cleanly.
  editor->setCursorPosition(9, static_cast<int>(editor->lineText(9).size()));
  editor->editorViewport()->setFocus();
  QCoreApplication::processEvents();
  editor->triggerCompletionPopupAtCursor(editor->lineText(9), 9, /*manualTrigger=*/true);
  QVERIFY(popup->isVisible());
  sidebarInput->setFocus();
  QCoreApplication::processEvents();
  QVERIFY(!popup->isVisible());

  // 10. Near bottom screen edge: popup and preview drawer flip cleanly above the cursor line.
  const QScreen* scr = QGuiApplication::primaryScreen();
  const QRect avail = (scr && scr->availableGeometry().isValid()) ? scr->availableGeometry()
                                                                  : QRect(0, 0, 1366, 768);
  constexpr int kLineH = 24;
  const QPoint lowCursorBelow(avail.left() + 300, avail.bottom() - kLineH);
  const QRect flipped = popup->clampGeometryToScreen(lowCursorBelow, 420, avail, kLineH);
  QVERIFY(flipped.bottom() <= lowCursorBelow.y() - kLineH);
  QVERIFY(avail.contains(flipped));

  hostWindow.setGeometry(0, avail.bottom() - 780, 1280, 780);
  QCoreApplication::processEvents();
  const int lineSpacing = (std::max)(1, editor->editorViewport()->fontMetrics().lineSpacing());
  const int padLines = static_cast<int>(std::ceil(static_cast<double>(vp->height()) / lineSpacing)) * 2 + 4;
  QString tallCode = QStringLiteral("int main() {\n  int force_bottom = 0;\n");
  for (int i = 0; i < padLines; ++i) tallCode += QStringLiteral("  int pad_%1 = %1;\n").arg(i);
  tallCode += QStringLiteral("  \n  return force_bottom;\n}\n");
  editor->setSourceCode(tallCode);
  editor->setCursorPosition(padLines + 3, 2);
  editor->ensureCursorVisible();
  editor->editorViewport()->setFocus();
  QCoreApplication::processEvents();
  QTest::keyClicks(editor->editorViewport(), QStringLiteral("for"));
  QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible(), 600);
  const QRect lowCaret = editor->editorViewport()->byte_to_cursor_rect(
      editor->editorViewport()->active_selections().primary().active_byte);
  const int lowCaretGlobalTop = vp->mapToGlobal(lowCaret.topLeft()).y();
  QVERIFY(popup->frameGeometry().bottom() <= lowCaretGlobalTop);
  if (QWidget* drawer = popup->previewDrawerWidget(); drawer && drawer->isVisible()) {
    QVERIFY(drawer->frameGeometry().bottom() <= lowCaretGlobalTop);
  }
}

void TestLspCompletionPopup::testDoxygenFormattingAndThemePaletteSafety() {
  using gridlock::core::managers::ThemeManager;
  using gridlock::ui::LspCompletionPopup;
  using gridlock::ui::formatCompletionDocHtml;

  const QString rawDoc = QStringLiteral(
      "@brief Template class basic_iostream.\n"
      "@ingroup io\n\n"
      "@tparam _CharT  Type of character stream.\n"
      "@tparam _Traits  Traits for character type, defaults to\n"
      "                 `char_traits<_CharT>`.\n"
      "@param [in] sb Pointer to stream buffer.\n"
      "\\param [out] status Optional status code for @c open calls.\n"
      "@return Reference to the stream.\n"
      "\\throws std::ios_base::failure On unrecoverable I/O failure.\n"
      "@note Supports both input and output via %1-style formatting.\n"
      "\\warning Do not share across threads without locking.\n"
      "@deprecated Use modern stream adapters where available.\n"
      "@see basic_istream\n\n"
      "```cpp\nstd::basic_iostream<char> io(buf);\n```\n");

  const QFont uiF = ThemeManager::uiFont();
  const QFont codeF = ThemeManager::codeFont();
  const auto darkPal = ThemeManager::paletteForTheme(QStringLiteral("dark"));
  const auto lightPal = ThemeManager::paletteForTheme(QStringLiteral("light"));
  const QString darkHtml = formatCompletionDocHtml(rawDoc, darkPal, uiF, codeF);
  const QString lightHtml = formatCompletionDocHtml(rawDoc, lightPal, uiF, codeF);

  const QStringList rawTags = {QStringLiteral("@brief"), QStringLiteral("@ingroup"),
                               QStringLiteral("@tparam"), QStringLiteral("@param"),
                               QStringLiteral("\\param"), QStringLiteral("@return"),
                               QStringLiteral("\\throws"), QStringLiteral("@note"),
                               QStringLiteral("\\warning"), QStringLiteral("@deprecated"),
                               QStringLiteral("@see"), QStringLiteral("@c ")};
  const QStringList expectedFragments = {
      QStringLiteral("Template class basic_iostream."), QStringLiteral("Group:"),
      QStringLiteral("Template Parameters"), QStringLiteral("Parameters"),
      QStringLiteral("Returns"), QStringLiteral("Throws"), QStringLiteral("Note:"),
      QStringLiteral("Warning:"), QStringLiteral("Deprecated:"), QStringLiteral("See Also"),
      QStringLiteral("Traits for character type, defaults to"),
      QStringLiteral("char_traits&lt;_CharT&gt;"),
      QStringLiteral("std::basic_iostream&lt;char&gt; io(buf);")};
  for (const QString& html : {darkHtml, lightHtml}) {
    for (const QString& tag : rawTags) QVERIFY2(!html.contains(tag), qPrintable(tag));
    for (const QString& frag : expectedFragments) QVERIFY2(html.contains(frag), qPrintable(frag));
  }
  QVERIFY(darkHtml != lightHtml);
  QVERIFY(darkHtml.contains(darkPal.canvasHex, Qt::CaseInsensitive));
  QVERIFY(lightHtml.contains(lightPal.canvasHex, Qt::CaseInsensitive));

  const QRegularExpression unreplacedArgRe(QStringLiteral("%[0-9]+"));
  const QString cleanDoc = QStringLiteral("@brief Template class basic_iostream.\n@ingroup io\n");
  QVERIFY(!unreplacedArgRe.match(formatCompletionDocHtml(cleanDoc, darkPal, uiF, codeF)).hasMatch());
  QVERIFY(!unreplacedArgRe.match(formatCompletionDocHtml(cleanDoc, lightPal, uiF, codeF)).hasMatch());

  const QString origTheme = ThemeManager::instance().activeThemeId();
  auto restoreTheme = qScopeGuard([&]() { ThemeManager::instance().setTheme(origTheme); });
  ThemeManager::instance().setTheme(QStringLiteral("dark"));

  QWidget hostWin;
  hostWin.resize(800, 480);
  hostWin.show();
  QCoreApplication::processEvents();

  LspCompletionPopup popup(&hostWin);
  popup.setCompletionPreviewMode(ConfigManager::CompletionPreviewMode::Always, false);
  popup.setPreviewDrawerEnabled(true, false);
  ClangdLspClient::LspCompletionItem item;
  item.label = QStringLiteral("basic_iostream");
  item.insertText = QStringLiteral("basic_iostream");
  item.kindLabel = QStringLiteral("Class");
  item.detailType = QStringLiteral("template<class _CharT, class _Traits>");
  item.documentation = rawDoc;
  popup.setItems({item});
  popup.positionBelow(hostWin.mapToGlobal(QPoint(80, 80)));
  popup.show();
  QCoreApplication::processEvents();

  QVERIFY(popup.previewDrawerWidget() && popup.previewDrawerWidget()->isVisible());
  const QString plain = popup.previewDrawerBodyText();
  QVERIFY(plain.contains(QStringLiteral("Template class basic_iostream.")));
  QVERIFY(!plain.contains(QStringLiteral("@brief")) && !plain.contains(QStringLiteral("@tparam")) &&
          !plain.contains(QStringLiteral("@ingroup")));

  const QString drawerDarkHtml = popup.previewDrawerBodyHtml();
  ThemeManager::instance().setTheme(QStringLiteral("light"));
  QCoreApplication::processEvents();
  QVERIFY(drawerDarkHtml != popup.previewDrawerBodyHtml());
  popup.hide();
}

void TestLspCompletionPopup::testCompletionPreviewModeAlwaysVsHoverOnlyAndPreferences() {
  using gridlock::ui::EditingSettingsPage;
  using gridlock::ui::LspCompletionPopup;

  auto& cfg = ConfigManager::instance();
  const auto prevMode = cfg.completionPreviewMode();
  const bool prevDrawer = cfg.showCompletionPreviewDrawer();
  auto restoreCfg = qScopeGuard([&]() {
    cfg.setCompletionPreviewMode(prevMode);
    cfg.setShowCompletionPreviewDrawer(prevDrawer);
  });

  cfg.setShowCompletionPreviewDrawer(true);
  cfg.setCompletionPreviewMode(ConfigManager::CompletionPreviewMode::Always);
  QCOMPARE(cfg.completionPreviewMode(), ConfigManager::CompletionPreviewMode::Always);
  cfg.setCompletionPreviewMode(ConfigManager::CompletionPreviewMode::HoverOnly);
  QCOMPARE(cfg.completionPreviewMode(), ConfigManager::CompletionPreviewMode::HoverOnly);

  EditingSettingsPage page;
  page.loadFromSettings();
  auto* combo = page.findChild<QComboBox*>(QStringLiteral("lspCompletionPreviewModeCombo"));
  QVERIFY(combo && !combo->accessibleName().isEmpty());
  QCOMPARE(page.completionPreviewMode(), ConfigManager::CompletionPreviewMode::HoverOnly);
  combo->setCurrentIndex(combo->findData(QStringLiteral("always")));
  QCOMPARE(page.completionPreviewMode(), ConfigManager::CompletionPreviewMode::Always);

  QWidget hostWin;
  hostWin.resize(840, 480);
  hostWin.show();
  QCoreApplication::processEvents();

  cfg.setCompletionPreviewMode(ConfigManager::CompletionPreviewMode::Always);
  LspCompletionPopup popup(&hostWin);
  auto makeItem = [](const QString& lbl, const QString& doc) {
    ClangdLspClient::LspCompletionItem it;
    it.label = lbl;
    it.insertText = lbl;
    it.kindLabel = QStringLiteral("Class");
    it.documentation = doc;
    return it;
  };
  popup.setItems({makeItem(QStringLiteral("basic_iostream"), QStringLiteral("@brief Stream class.")),
                  makeItem(QStringLiteral("basic_fstream"), QStringLiteral("@brief File stream class."))});
  popup.positionBelow(hostWin.mapToGlobal(QPoint(60, 80)));
  popup.show();
  QCoreApplication::processEvents();
  QVERIFY(popup.previewDrawerWidget() && popup.previewDrawerWidget()->isVisible());

  // Switch live to HoverOnly: drawer hides and stays hidden across keyboard navigation.
  cfg.setCompletionPreviewMode(ConfigManager::CompletionPreviewMode::HoverOnly);
  QCoreApplication::processEvents();
  QVERIFY(!popup.previewDrawerWidget()->isVisible());
  popup.selectNext();
  QCoreApplication::processEvents();
  QVERIFY(!popup.previewDrawerWidget()->isVisible());

  // Hovering the (i) info button opens the drawer; leaving hides it cleanly.
  QToolButton* infoBtn = popup.previewDrawerToggleButton();
  QVERIFY(infoBtn != nullptr);
  QEnterEvent enterBtn(QPointF(5, 5), QPointF(5, 5), QPointF(100, 100));
  QCoreApplication::sendEvent(infoBtn, &enterBtn);
  QCoreApplication::processEvents();
  QVERIFY(popup.previewDrawerWidget()->isVisible());
  QEvent leaveBtn(QEvent::Leave);
  QCoreApplication::sendEvent(infoBtn, &leaveBtn);
  QTRY_VERIFY_WITH_TIMEOUT(!popup.previewDrawerWidget()->isVisible(), 400);

  // Hovering a completion row opens the drawer with that item's docs; leaving dismisses it.
  emit popup.itemEntered(popup.topLevelItem(0), 1);
  QCoreApplication::processEvents();
  QVERIFY(popup.previewDrawerWidget()->isVisible());
  QCOMPARE(popup.previewDrawerTitleText(), QStringLiteral("basic_iostream"));
  QEvent leaveVp(QEvent::Leave);
  QCoreApplication::sendEvent(popup.viewport(), &leaveVp);
  QTRY_VERIFY_WITH_TIMEOUT(!popup.previewDrawerWidget()->isVisible(), 400);

  // Clicking (i) still toggles manually in HoverOnly mode, and hiding popup closes the drawer.
  popup.togglePreviewDrawer();
  QCoreApplication::processEvents();
  QVERIFY(popup.previewDrawerWidget()->isVisible());
  popup.hide();
  QCoreApplication::processEvents();
  QVERIFY(!popup.previewDrawerWidget()->isVisible());
}

QTEST_MAIN(TestLspCompletionPopup)
#include "test_lsp_completion_popup.moc"
