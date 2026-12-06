/**
 * @file test_vim_motions.cpp
 * @brief Unit & offscreen UI tests for Vim modal editing modes, counted UTF-8 motions,
 *        motion span descriptors, debugger F-key passthrough, block cursor, and preferences.
 */

#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/editor/VimMotionEngine.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/dialogs/preferences/EditingBehaviorPages.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/explorer/InlineFindBar.hpp"

namespace {

using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::PieceTable;
using gridlock::core::editor::VimCharFindKind;
using gridlock::core::editor::VimMode;
using gridlock::core::editor::VimMotionEngine;
using gridlock::ui::editor::EditorController;
using gridlock::ui::editor::EditorCursorStyle;
using gridlock::ui::editor::EditorViewport;

void sendKey(EditorController& ctrl, int key, const QString& text = {},
             Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QKeyEvent ev(QEvent::KeyPress, key, mods, text);
  (void)ctrl.dispatch_key_press(&ev);
}

void sendChars(EditorController& ctrl, const QString& seq) {
  for (QChar ch : seq) {
    int key = ch.toUpper().unicode();
    Qt::KeyboardModifiers mods = Qt::NoModifier;
    if (ch.isUpper()) mods |= Qt::ShiftModifier;
    QKeyEvent ev(QEvent::KeyPress, key, mods, QString(ch));
    (void)ctrl.dispatch_key_press(&ev);
  }
}

}  // namespace

class TestVimMotions : public QObject {
  Q_OBJECT

 private slots:
  void testModeTransitionsAndCursorClamping() {
    BufferEngine buf("  alpha\nbeta\n");
    EditorViewport vp(&buf);
    vp.resize(640, 320);
    EditorController ctrl(&vp);
    ctrl.set_vim_mode_enabled(true);

    QCOMPARE(ctrl.vim_mode(), VimMode::Normal);
    QCOMPARE(ctrl.vim_handler().mode_indicator_text(), QStringLiteral("-- NORMAL --"));
    QCOMPARE(vp.cursor_style(), EditorCursorStyle::Block);

    // `I` jumps to first non-blank ('a' at byte 2) and enters Insert mode (Bar cursor).
    sendChars(ctrl, QStringLiteral("I"));
    QCOMPARE(ctrl.vim_mode(), VimMode::Insert);
    QCOMPARE(ctrl.vim_handler().mode_indicator_text(), QStringLiteral("-- INSERT --"));
    QCOMPARE(vp.cursor_style(), EditorCursorStyle::Bar);
    QCOMPARE(buf.selections().primary().active_byte, size_t(2));

    // `Esc` returns cleanly to Normal mode.
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(ctrl.vim_mode(), VimMode::Normal);
    QCOMPARE(vp.cursor_style(), EditorCursorStyle::Block);

    // `A` jumps to end of line ("  alpha" -> byte 7) in Insert mode; `Ctrl+[` returns to Normal
    // and clamps cursor back inside line bounds (byte 6, 'a').
    sendChars(ctrl, QStringLiteral("A"));
    QCOMPARE(ctrl.vim_mode(), VimMode::Insert);
    QCOMPARE(buf.selections().primary().active_byte, size_t(7));
    sendKey(ctrl, Qt::Key_BracketLeft, QStringLiteral("\x1b"), Qt::ControlModifier);
    QCOMPARE(ctrl.vim_mode(), VimMode::Normal);
    QCOMPARE(buf.selections().primary().active_byte, size_t(6));

    // `i` and `a` transitions.
    buf.set_cursor(2);
    sendChars(ctrl, QStringLiteral("a"));
    QCOMPARE(ctrl.vim_mode(), VimMode::Insert);
    QCOMPARE(buf.selections().primary().active_byte, size_t(3));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(ctrl.vim_mode(), VimMode::Normal);

    // `o` opens indented line below; `O` opens indented line above.
    buf.set_cursor(2);
    sendChars(ctrl, QStringLiteral("o"));
    QCOMPARE(ctrl.vim_mode(), VimMode::Insert);
    QCOMPARE(buf.line_count(), size_t(4));
    sendKey(ctrl, Qt::Key_Escape);
    sendChars(ctrl, QStringLiteral("O"));
    QCOMPARE(ctrl.vim_mode(), VimMode::Insert);
    QCOMPARE(buf.line_count(), size_t(5));
    sendKey(ctrl, Qt::Key_Escape);

    // `v` -> Visual, `V` -> VisualLine, `Ctrl+V` -> VisualBlock, `Esc` -> Normal.
    sendChars(ctrl, QStringLiteral("v"));
    QCOMPARE(ctrl.vim_mode(), VimMode::Visual);
    QCOMPARE(ctrl.vim_handler().mode_indicator_text(), QStringLiteral("-- VISUAL --"));
    sendChars(ctrl, QStringLiteral("V"));
    QCOMPARE(ctrl.vim_mode(), VimMode::VisualLine);
    QCOMPARE(ctrl.vim_handler().mode_indicator_text(), QStringLiteral("-- VISUAL LINE --"));
    sendKey(ctrl, Qt::Key_V, QString(), Qt::ControlModifier);
    QCOMPARE(ctrl.vim_mode(), VimMode::VisualBlock);
    QCOMPARE(ctrl.vim_handler().mode_indicator_text(), QStringLiteral("-- VISUAL BLOCK --"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(ctrl.vim_mode(), VimMode::Normal);
  }

  void testMotionSpanDescriptorsAndCountedUtf8Motions() {
    std::string doc;
    for (int i = 1; i <= 50; ++i) {
      doc += "  foo_bar(" + std::to_string(i) + ") + αβ_val[idx] { return 0; }\n";
    }
    doc += "\n  after_blank_para();\n";
    PieceTable pt(doc);

    // Verify motion span descriptors ({target_byte, inclusive, linewise}).
    const auto spH = VimMotionEngine::motion_h(pt, 5, 2);
    QVERIFY(spH.valid && !spH.inclusive && !spH.linewise);
    QCOMPARE(spH.target_byte, size_t(3));

    const auto spJ = VimMotionEngine::motion_j(pt, 2, 5);
    QVERIFY(spJ.valid && !spJ.inclusive && spJ.linewise);
    QCOMPARE(pt.offset_to_point(spJ.target_byte).line, size_t(5));

    const auto spW = VimMotionEngine::motion_w(pt, 2, 3, false);
    QVERIFY(spW.valid && !spW.inclusive && !spW.linewise);

    const auto spE = VimMotionEngine::motion_e(pt, 2, 1, false);
    QVERIFY(spE.valid && spE.inclusive && !spE.linewise);
    QCOMPARE(pt.byte_at(spE.target_byte), 'r');  // end of "foo_bar"

    const auto spZero = VimMotionEngine::motion_line_zero(pt, 8);
    QCOMPARE(spZero.target_byte, size_t(0));
    QVERIFY(!spZero.inclusive && !spZero.linewise);

    const auto spCaret = VimMotionEngine::motion_first_non_blank(pt, 8);
    QCOMPARE(spCaret.target_byte, size_t(2));
    QVERIFY(!spCaret.inclusive && !spCaret.linewise);

    const auto spDollar = VimMotionEngine::motion_line_end(pt, 2, 1);
    QVERIFY(spDollar.valid && spDollar.inclusive && !spDollar.linewise);
    QCOMPARE(pt.byte_at(spDollar.target_byte), '}');

    // `gg`, `G`, `42G`
    const auto spGg = VimMotionEngine::motion_gg(pt);
    QVERIFY(spGg.valid && spGg.linewise);
    QCOMPARE(pt.offset_to_point(spGg.target_byte).line, size_t(0));
    QCOMPARE(spGg.target_byte, size_t(2));

    const auto sp42G = VimMotionEngine::motion_G(pt, 42);
    QVERIFY(sp42G.valid && sp42G.linewise);
    QCOMPARE(pt.offset_to_point(sp42G.target_byte).line, size_t(41));

    const auto spG = VimMotionEngine::motion_G(pt, std::nullopt);
    QVERIFY(spG.valid && spG.linewise);
    QCOMPARE(pt.offset_to_point(spG.target_byte).line, pt.line_count() - 1);

    // Paragraph `{` and `}`
    const auto spNextPara = VimMotionEngine::motion_paragraph_next(pt, 2, 1);
    QVERIFY(spNextPara.valid && !spNextPara.linewise);
    QCOMPARE(pt.offset_to_point(spNextPara.target_byte).line, size_t(50));

    const auto spPrevPara = VimMotionEngine::motion_paragraph_prev(pt, pt.line_range(51).start_byte, 1);
    QVERIFY(spPrevPara.valid && !spPrevPara.linewise);
    QCOMPARE(pt.offset_to_point(spPrevPara.target_byte).line, size_t(50));

    // `%` bracket matching across `()`, `[]`, `{}`
    const size_t openParen = doc.find('(');
    const size_t closeParen = doc.find(')');
    const auto spMatch1 = VimMotionEngine::motion_match_bracket(pt, openParen);
    QVERIFY(spMatch1.valid && spMatch1.inclusive && !spMatch1.linewise);
    QCOMPARE(spMatch1.target_byte, closeParen);
    const auto spMatch2 = VimMotionEngine::motion_match_bracket(pt, closeParen);
    QCOMPARE(spMatch2.target_byte, openParen);

    // `f<ch>`, `F<ch>`, `t<ch>`, `T<ch>`
    const auto spFindF = VimMotionEngine::motion_find_char(pt, 2, VimCharFindKind::FindForward, '[', 1);
    QVERIFY(spFindF.valid && spFindF.inclusive);
    QCOMPARE(pt.byte_at(spFindF.target_byte), '[');

    const auto spTillF = VimMotionEngine::motion_find_char(pt, 2, VimCharFindKind::TillForward, '[', 1);
    QVERIFY(spTillF.valid && spTillF.inclusive);
    QCOMPARE(pt.next_codepoint_offset(spTillF.target_byte), spFindF.target_byte);

    const auto spFindB = VimMotionEngine::motion_find_char(pt, spFindF.target_byte, VimCharFindKind::FindBackward, '(', 1);
    QVERIFY(spFindB.valid && !spFindB.inclusive);
    QCOMPARE(spFindB.target_byte, openParen);

    const auto spTillB = VimMotionEngine::motion_find_char(pt, spFindF.target_byte, VimCharFindKind::TillBackward, '(', 1);
    QVERIFY(spTillB.valid && !spTillB.inclusive);
    QCOMPARE(spTillB.target_byte, openParen + 1);
  }

  void testInteractiveCountsRepeatsAndWordStarHash() {
    BufferEngine buf(
        "int solver_step = 1;\n"
        "int a = 0, b = 1, c = 2;\n"
        "int d = 3;\n"
        "int e = 4;\n"
        "int f = 5;\n"
        "solver_step += a;\n");
    EditorViewport vp(&buf);
    vp.resize(640, 320);
    EditorController ctrl(&vp);
    ctrl.set_vim_mode_enabled(true);

    // Pending count indicator: pressing '5' shows "5" until 'j' completes `5j`.
    sendChars(ctrl, QStringLiteral("5"));
    QCOMPARE(ctrl.vim_handler().pending_keys_text(), QStringLiteral("5"));
    sendChars(ctrl, QStringLiteral("j"));
    QCOMPARE(ctrl.vim_handler().pending_keys_text(), QString());
    QCOMPARE(buf.offset_to_point(buf.selections().primary().active_byte).line, size_t(5));

    // `gg` back to line 0, `4l` onto `solver_step`, `*` jumps to line 5 `solver_step`, `#` jumps back to line 0!
    sendChars(ctrl, QStringLiteral("gg"));
    QCOMPARE(buf.offset_to_point(buf.selections().primary().active_byte).line, size_t(0));
    sendChars(ctrl, QStringLiteral("w*"));
    QCOMPARE(buf.offset_to_point(buf.selections().primary().active_byte).line, size_t(5));
    sendChars(ctrl, QStringLiteral("#"));
    QCOMPARE(buf.offset_to_point(buf.selections().primary().active_byte).line, size_t(0));

    // `f=` then `;` and `,` on line 1 ("int a = 0, b = 1, c = 2;")
    sendChars(ctrl, QStringLiteral("j0f="));
    const size_t eq1 = buf.selections().primary().active_byte;
    QCOMPARE(buf.piece_table().byte_at(eq1), '=');
    sendChars(ctrl, QStringLiteral(";"));
    const size_t eq2 = buf.selections().primary().active_byte;
    QVERIFY(eq2 > eq1);
    QCOMPARE(buf.piece_table().byte_at(eq2), '=');
    sendChars(ctrl, QStringLiteral(","));
    QCOMPARE(buf.selections().primary().active_byte, eq1);
  }

  void testDebuggerShortcutPassthroughInNormalAndInsert() {
    BufferEngine buf("int rank = 0;\n");
    EditorViewport vp(&buf);
    EditorController ctrl(&vp);
    ctrl.set_vim_mode_enabled(true);

    for (VimMode m : {VimMode::Normal, VimMode::Insert}) {
      ctrl.vim_handler().set_mode(m, &buf, &vp);
      QKeyEvent f5(QEvent::KeyPress, Qt::Key_F5, Qt::NoModifier);
      QKeyEvent f10(QEvent::KeyPress, Qt::Key_F10, Qt::NoModifier);
      QKeyEvent f11(QEvent::KeyPress, Qt::Key_F11, Qt::NoModifier);
      QKeyEvent sf11(QEvent::KeyPress, Qt::Key_F11, Qt::ShiftModifier);

      QVERIFY2(!ctrl.dispatch_key_press(&f5), "F5 must pass through unimpeded");
      QVERIFY2(!ctrl.dispatch_key_press(&f10), "F10 must pass through unimpeded");
      QVERIFY2(!ctrl.dispatch_key_press(&f11), "F11 must pass through unimpeded");
      QVERIFY2(!ctrl.dispatch_key_press(&sf11), "Shift+F11 must pass through unimpeded");
    }
  }

  void testBlockCursorSlashFindBarAndPreferencesPersistence() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();
    const QString prevWs = cfg.workspacePath();
    cfg.setWorkspace(wsDir.path());
    auto restore = qScopeGuard([&]() {
      cfg.setWorkspace(prevWs);
      qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    });

    QVERIFY(!cfg.vimModeEnabled());
    cfg.setVimModeEnabled(true);
    QVERIFY(cfg.vimModeEnabled());

    // Verify `.gridlock.toml` workspace override (`[editor] vim_mode = false`).
    {
      QFile f(wsDir.filePath(QStringLiteral(".gridlock.toml")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("[editor]\nvim_mode = false\n");
    }
    QVERIFY(!cfg.vimModeEnabled());
    QFile::remove(wsDir.filePath(QStringLiteral(".gridlock.toml")));
    QVERIFY(cfg.vimModeEnabled());

    gridlock::ui::SourceCodeView view;
    view.resize(640, 360);
    view.setPlainText(QStringLiteral("double residual = 1e-6;\ndouble residual_max = 1.0;\n"));
    view.show();
    QVERIFY(view.editorController()->is_vim_mode_enabled());

    // Block cursor in Normal mode is wider than the 2px Insert bar cursor.
    const QRect normalRect = view.editorViewport()->byte_to_cursor_rect(0);
    QVERIFY2(normalRect.width() > 2, "Normal mode must use a character-cell block cursor");

    // Pressing `/` in Normal mode opens InlineFindBar; `n` / `N` jumps next/prev match.
    QKeyEvent slashEv(QEvent::KeyPress, Qt::Key_Slash, Qt::NoModifier, QStringLiteral("/"));
    QCoreApplication::sendEvent(view.editorViewport()->viewport(), &slashEv);
    auto* findBar = view.findChild<gridlock::ui::InlineFindBar*>();
    QVERIFY(findBar != nullptr);
    QVERIFY(findBar->isVisible());
    findBar->setSearchText(QStringLiteral("residual"));
    findBar->closeBar();

    QKeyEvent nEv(QEvent::KeyPress, Qt::Key_N, Qt::NoModifier, QStringLiteral("n"));
    QCoreApplication::sendEvent(view.editorViewport()->viewport(), &nEv);
    QCOMPARE(view.cursorLineZeroBased(), 1);
    QKeyEvent shiftNEv(QEvent::KeyPress, Qt::Key_N, Qt::ShiftModifier, QStringLiteral("N"));
    QCoreApplication::sendEvent(view.editorViewport()->viewport(), &shiftNEv);
    QCOMPARE(view.cursorLineZeroBased(), 0);

    // Verify `W`, `B`, `E` big-WORD motions over punctuated C++ tokens (`a->b.c()`).
    PieceTable wordPt("a->b.c() next_tok");
    const auto bigW = VimMotionEngine::motion_w(wordPt, 0, 1, true);
    QCOMPARE(bigW.target_byte, size_t(9));
    const auto bigB = VimMotionEngine::motion_b(wordPt, 9, 1, true);
    QCOMPARE(bigB.target_byte, size_t(0));
    const auto bigE = VimMotionEngine::motion_e(wordPt, 0, 1, true);
    QVERIFY(bigE.inclusive);
    QCOMPARE(bigE.target_byte, size_t(7));

    // Verify Preferences -> Editing `vimModeCheck` checkbox loads active `editor.vim_mode`.
    gridlock::ui::EditingSettingsPage editingPage;
    auto* vimChk = editingPage.findChild<QCheckBox*>(QStringLiteral("vimModeCheck"));
    QVERIFY(vimChk != nullptr);
    QVERIFY(vimChk->isChecked());
    QVERIFY(editingPage.vimMode());

    cfg.setVimModeEnabled(false);
  }
};

QTEST_MAIN(TestVimMotions)
#include "test_vim_motions.moc"
