/**
 * @file test_editor_vim_correctness.cpp
 * @brief Regression tests for multi-cursor BufferEngine delta ordering, BufferExtensionStoreOps
 *        bounds clamping, virtual-line gutter projection, split-pane selection isolation,
 *        breadcrumb external paths, Vim VisualBlock/Ex visual range/:wq guards, and InlineFindBar
 *        RFC 3629 UTF-8 + context-aware regex replacement.
 */

#include <QKeyEvent>
#include <QSignalSpy>
#include <QToolButton>
#include <QtTest/QtTest>

#include "core/editor/AnchorStore.hpp"
#include "core/editor/BufferEngine.hpp"
#include "core/editor/PieceTable.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/buffers/BufferExtensionStore.hpp"
#include "gridlock/plugin_api.h"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/editor/VimRegisterBank.hpp"
#include "ui/views/editor/EditorBreadcrumbBar.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/explorer/InlineFindBar.hpp"

namespace {

void sendKey(gridlock::ui::SourceCodeView& view,
             int qtKey,
             const QString& text = {},
             Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QKeyEvent ev(QEvent::KeyPress, qtKey, mods, text);
  QVERIFY(view.editorController() != nullptr);
  (void)view.editorController()->dispatch_key_press(&ev);
}

}  // namespace

class EditorVimCorrectnessTest : public QObject {
  Q_OBJECT

 private slots:
  void testMultiCursorDeltasPreserveTextLayoutCache() {
    gridlock::core::editor::BufferEngine eng;
    eng.load_text("alpha\nbeta\ngamma\ndelta\nepsilon\n");

    gridlock::ui::editor::EditorViewport vp(&eng);
    vp.resize(640, 480);

    // Pre-populate TextLayoutCache for all original lines.
    for (size_t ln = 0; ln < eng.line_count(); ++ln) {
      auto layout = vp.layout_cache().layout_for_line(ln);
      QVERIFY(layout != nullptr);
    }

    // Place 3 cursors on lines 0, 2, and 4 and insert text containing newlines.
    std::vector<gridlock::core::editor::SelectionRange> carets = {
        gridlock::core::editor::SelectionRange::caret(eng.line_range(0).start_byte),
        gridlock::core::editor::SelectionRange::caret(eng.line_range(2).start_byte),
        gridlock::core::editor::SelectionRange::caret(eng.line_range(4).start_byte),
    };
    eng.set_selections(std::move(carets), 0);
    eng.insert_text("HDR\n>>");

    QVERIFY(eng.line_count() >= 8u);
    for (size_t ln = 0; ln < eng.line_count(); ++ln) {
      auto layout = vp.layout_cache().layout_for_line(ln);
      QVERIFY(layout != nullptr);
      const QString expected = QString::fromStdString(eng.line_text(ln));
      QCOMPARE(layout->text(), expected);
    }
  }

  void testBufferExtensionStoreNegativeEndClampsSafely() {
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 51u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.bufops");
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    gridlock::core::editor::BufferEngine eng;
    eng.load_text("L0\nL1\nL2\nL3\nL4");
    const uint64_t bufId = bridge.bufferStore()->registerOrUpdateFileBuffer(
        QStringLiteral("/tmp/test_neg_end.txt"), QStringLiteral("L0\nL1\nL2\nL3\nL4"));
    bridge.bufferStore()->bindBufferEngine(bufId, &eng);

    // endZeroBased = -10 resolves to n + (-10) + 1 = -4 < s = 3; must clamp to e = s = 3
    // rather than underflowing (endByte - startByte) and truncating lines 3..4!
    const char* rep[] = {"INSERTED"};
    QCOMPARE(api.buf->set_lines(api.host_ctx, bufId, 3, -10, rep, 1u), GRIDLOCK_OK);
    QCOMPARE(QString::fromStdString(eng.text()), QStringLiteral("L0\nL1\nL2\nINSERTED\nL3\nL4"));
    bridge.bufferStore()->unbindBufferEngine(bufId, &eng);
  }

  void testVirtualLinesGutterProjection() {
    gridlock::ui::SourceCodeView view;
    view.resize(800, 600);
    view.setPlainText(QStringLiteral("line1\nline2\nline3\nline4\nline5\nline6\n"));

    auto* vp = view.editorViewport();
    QVERIFY(vp != nullptr);
    const int baseLine3Top = view.lineTopY(3);

    // Attach 3 virtual lines below line 1 (0-based line 0 -> shifts buffer lines 1..5 down by 3 visual rows).
    std::vector<gridlock::core::editor::VirtualLine> vlines = {
        {{"// virt A", "Comment"}},
        {{"// virt B", "Comment"}},
        {{"// virt C", "Comment"}},
    };
    (void)view.bufferEngine().set_virtual_lines(0u, std::move(vlines));
    vp->refresh_virtual_layout();

    QCOMPARE(vp->buffer_line_to_visual_row(2), static_cast<size_t>(5u));
    const qreal lh = vp->layout_cache().line_height();
    const int shiftedLine3Top = view.lineTopY(3);
    QVERIFY(std::abs((shiftedLine3Top - baseLine3Top) - static_cast<int>(std::round(3.0 * lh))) <= 1);
  }

  void testSplitPaneIndependentSelections() {
    auto sharedEng = std::make_shared<gridlock::core::editor::BufferEngine>();
    sharedEng->load_text("alpha\nbeta\ngamma\ndelta\nepsilon\n");

    gridlock::ui::SourceCodeView paneA(sharedEng);
    gridlock::ui::SourceCodeView paneB(sharedEng);
    paneA.resize(600, 400);
    paneB.resize(600, 400);
    paneA.editorViewport()->set_independent_selections(true);
    paneB.editorViewport()->set_independent_selections(true);

    paneA.setCursorPosition(1, 0);
    paneB.setCursorPosition(4, 2);
    QCOMPARE(paneA.currentLineNumber(), 1);
    QCOMPARE(paneB.currentLineNumber(), 4);
    QCOMPARE(paneB.cursorColumnZeroBased(), 2);

    // Dispatch a key press and line navigation on pane A; pane B's cursor must stay isolated on line 4, col 2.
    sendKey(paneA, Qt::Key_X, QStringLiteral("X"));
    paneA.goToLine(2);

    QCOMPARE(paneA.currentLineNumber(), 2);
    QCOMPARE(paneB.currentLineNumber(), 4);
    QCOMPARE(paneB.cursorColumnZeroBased(), 2);
    QVERIFY(paneA.toPlainText().startsWith(QStringLiteral("Xalpha\n")));
  }

  void testBreadcrumbExternalAbsolutePath() {
    gridlock::ui::EditorBreadcrumbBar bar;
    bar.setContext(QStringLiteral("/home/user/workspace"),
                   QStringLiteral("/usr/include/stdio.h"),
                   QString(),
                   QString());

    const auto buttons = bar.findChildren<QToolButton*>();
    QVERIFY(buttons.size() >= 3);
    QString usrTarget;
    QString includeTarget;
    for (QToolButton* btn : buttons) {
      if (btn->text() == QStringLiteral("usr")) {
        usrTarget = btn->property("gl_breadcrumb_target").toString();
      } else if (btn->text() == QStringLiteral("include")) {
        includeTarget = btn->property("gl_breadcrumb_target").toString();
      }
    }
    QCOMPARE(usrTarget, QStringLiteral("/usr"));
    QCOMPARE(includeTarget, QStringLiteral("/usr/include"));
  }

  void testVimVisualBlockOperatorsAndRegisterPreservation() {
    gridlock::ui::SourceCodeView view;
    view.resize(640, 480);
    view.setPlainText(QStringLiteral("foo bar\nfoo bar\nfoo bar\n"));
    view.setVimModeEnabled(true);
    view.setCursorPosition(1, 0);

    gridlock::ui::editor::VimRegisterBank::instance().store(
        '\0', "SENTINEL_REG", gridlock::ui::editor::VimRegisterShape::Characterwise,
        gridlock::ui::editor::VimRegisterOp::Yank);

    // Ctrl+V -> select 3 rows (j, j) and 3 columns (l, l), then toggle case (~).
    sendKey(view, Qt::Key_V, QString(), Qt::ControlModifier);
    sendKey(view, Qt::Key_J, QStringLiteral("j"));
    sendKey(view, Qt::Key_J, QStringLiteral("j"));
    sendKey(view, Qt::Key_L, QStringLiteral("l"));
    sendKey(view, Qt::Key_L, QStringLiteral("l"));
    sendKey(view, Qt::Key_AsciiTilde, QStringLiteral("~"));

    QCOMPARE(view.toPlainText(), QStringLiteral("FOO bar\nFOO bar\nFOO bar\n"));
    QCOMPARE(QString::fromStdString(gridlock::ui::editor::VimRegisterBank::instance().load('\0').text),
             QStringLiteral("SENTINEL_REG"));
  }

  void testExWqUnnamedRefusalAndVisualRangeSubstitution() {
    gridlock::ui::SourceCodeView view;
    view.resize(640, 480);
    view.setPlainText(QStringLiteral("hit\nhit\nhit\nhit\nhit\n"));
    view.insertPlainText(QStringLiteral(""));
    view.setModified(true);

    QSignalSpy closeSpy(&view, &gridlock::ui::SourceCodeView::closeViewRequested);
    QVERIFY(!view.executeExCommand(QStringLiteral(":wq")));
    QVERIFY(!view.executeExCommand(QStringLiteral(":x")));
    QVERIFY(!view.executeExCommand(QStringLiteral(":wq!")));
    QCOMPARE(closeSpy.count(), 0);

    // VisualLine selection of lines 2..3 followed by `:` and `'<,'>s/hit/REPLACED/g`.
    view.setPlainText(QStringLiteral("hit\nhit\nhit\nhit\nhit\n"));
    view.setVimModeEnabled(true);
    view.setCursorPosition(2, 0);
    sendKey(view, Qt::Key_V, QStringLiteral("V"), Qt::ShiftModifier);
    sendKey(view, Qt::Key_J, QStringLiteral("j"));
    sendKey(view, Qt::Key_Colon, QStringLiteral(":"));
    QVERIFY(view.executeExCommand(QStringLiteral("'<,'>s/hit/REPLACED/g")));

    QCOMPARE(view.toPlainText(), QStringLiteral("hit\nREPLACED\nREPLACED\nhit\nhit\n"));
  }

  void testInlineFindBarLookaheadRegexAndInvalidUtf8() {
    // 1. RFC 3629 maximal-subpart decoding keeps u16ToByte aligned after malformed UTF-8 bytes.
    std::string malformed("\xFF\xE0\x80\x80" "caf\xC3\xA9 target end", 4 + 16);
    gridlock::core::editor::BufferEngine ptEng;
    ptEng.load_text(malformed);
    bool valid = false;
    const auto matches = gridlock::ui::InlineFindBar::findAll(
        ptEng.piece_table(), QStringLiteral("target"), /*caseSensitive=*/false, /*wholeWord=*/true, /*useRegex=*/false, &valid);
    QVERIFY(valid);
    QCOMPARE(matches.size(), static_cast<size_t>(1u));
    const size_t expectedStart = malformed.find("target");
    QCOMPARE(matches[0].first, expectedStart);
    QCOMPARE(matches[0].second, expectedStart + 6u);

    // 2. Lookahead regex in replaceCurrent() and replaceAll() expands capture groups in full context.
    gridlock::ui::SourceCodeView view;
    view.resize(640, 480);
    view.setPlainText(QStringLiteral("foo1 foo2 bar1"));
    auto* fb = view.findBar();
    QVERIFY(fb != nullptr);
    fb->setRegex(true);
    fb->setSearchText(QStringLiteral("(foo)(?=2)"));
    fb->setReplaceVisible(true);
    auto* repEdit = fb->findChild<QLineEdit*>(QStringLiteral("inlineReplaceLineEdit"));
    if (!repEdit) {
      const auto edits = fb->findChildren<QLineEdit*>();
      QVERIFY(edits.size() >= 2);
      repEdit = edits[1];
    }
    repEdit->setText(QStringLiteral("$1_HIT"));
    QVERIFY(fb->replaceCurrent());
    QCOMPARE(view.toPlainText(), QStringLiteral("foo1 foo_HIT2 bar1"));

    view.setPlainText(QStringLiteral("a1 a2 a1"));
    fb->setSearchText(QStringLiteral("(a)(?=1)"));
    repEdit->setText(QStringLiteral("$1_OK"));
    QCOMPARE(fb->replaceAll(), 2);
    QCOMPARE(view.toPlainText(), QStringLiteral("a_OK1 a2 a_OK1"));
  }

  void testNonMemberCompletionPreservesLinePrefix() {
    gridlock::ui::SourceCodeView view;
    view.resize(640, 480);
    view.setCurrentFile(QStringLiteral("/tmp/completion_test.cpp"));
    view.setPlainText(QStringLiteral("void demo() {\n  int printf = 0;\n  int x = pri\n}\n"));
    view.setCursorPosition(3, 13);

    // Trigger completion popup for non-member identifier ("pri" -> "printf").
    view.triggerCompletionPopupAtCursor(QStringLiteral("pri"), 3);
    auto* popup = view.findChild<gridlock::ui::LspCompletionPopup*>();
    QVERIFY(popup != nullptr);
    gridlock::core::ClangdLspClient::LspCompletionItem printfItem;
    printfItem.label = QStringLiteral("printf");
    printfItem.insertText = QStringLiteral("printf");
    emit popup->completionAccepted(printfItem);
    QCOMPARE(view.toPlainText(), QStringLiteral("void demo() {\n  int printf = 0;\n  int x = printf\n}\n"));

    // Earlier member operator (`.`) on the same line must not swallow the expression before trailing identifier.
    view.setPlainText(QStringLiteral("data[i].x > 0 && ran"));
    view.setCursorPosition(1, 20);
    gridlock::core::ClangdLspClient::LspCompletionItem rankItem;
    rankItem.label = QStringLiteral("rank");
    rankItem.insertText = QStringLiteral("rank");
    emit popup->completionAccepted(rankItem);
    QCOMPARE(view.toPlainText(), QStringLiteral("data[i].x > 0 && rank"));
  }

  void testVisualBlockDeleteRaggedLinesAndMultiCursorAnchorUndo() {
    // 1. VisualBlock `d` across a blank middle line must preserve blank lines and newlines (D-037).
    gridlock::ui::SourceCodeView view;
    view.resize(640, 480);
    view.setPlainText(QStringLiteral("abcd\n\nefgh\n"));
    view.setVimModeEnabled(true);
    view.setCursorPosition(1, 1);  // 'b' on line 1
    sendKey(view, Qt::Key_V, QString(), Qt::ControlModifier);
    sendKey(view, Qt::Key_J, QStringLiteral("j"));
    sendKey(view, Qt::Key_J, QStringLiteral("j"));
    sendKey(view, Qt::Key_L, QStringLiteral("l"));  // cols 1..2 ("bc", empty, "fg")
    sendKey(view, Qt::Key_D, QStringLiteral("d"));
    QCOMPARE(view.toPlainText(), QStringLiteral("ad\n\neh\n"));

    // 2. Multi-cursor insert + undo() must restore persistent AnchorStore offsets accurately (D-040).
    gridlock::core::editor::BufferEngine eng;
    eng.load_text("0123456789");
    const auto leftAnchor = eng.create_anchor(6, gridlock::core::editor::Gravity::Left,
                                              gridlock::core::editor::AnchorCategory::Breakpoint);
    const auto rightAnchor = eng.create_anchor(6, gridlock::core::editor::Gravity::Right,
                                               gridlock::core::editor::AnchorCategory::Breakpoint);
    eng.set_selections({gridlock::core::editor::SelectionRange::caret(2),
                        gridlock::core::editor::SelectionRange::caret(6)},
                       0);
    eng.insert_text("XX");
    QCOMPARE(QString::fromStdString(eng.text()), QStringLiteral("01XX2345XX6789"));
    QCOMPARE(eng.anchor_offset(leftAnchor), std::optional<size_t>(8));
    QCOMPARE(eng.anchor_offset(rightAnchor), std::optional<size_t>(10));

    QVERIFY(eng.undo());
    QCOMPARE(QString::fromStdString(eng.text()), QStringLiteral("0123456789"));
    QCOMPARE(eng.anchor_offset(leftAnchor), std::optional<size_t>(6));
    QCOMPARE(eng.anchor_offset(rightAnchor), std::optional<size_t>(6));

    // 3. replace_range() starting mid-UTF-8 codepoint must not drop trailing bytes (D-049).
    gridlock::core::editor::BufferEngine utf8Eng;
    utf8Eng.load_text("\xC3\xA9" "a");  // "éa" (3 bytes)
    utf8Eng.replace_range(1, 2, "");
    QCOMPARE(QString::fromStdString(utf8Eng.text()), QString());
  }
};

QTEST_MAIN(EditorVimCorrectnessTest)
#include "test_editor_vim_correctness.moc"
