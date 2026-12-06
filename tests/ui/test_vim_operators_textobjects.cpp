/**
 * @file test_vim_operators_textobjects.cpp
 * @brief Unit & offscreen UI tests for Vim composable operators (`[count1][op][count2][motion|textobj]`),
 *        registers (`""`, `"0`, `"a`–`"z`, `"A`–`"Z`, `"+`, `"*`), standard balanced text objects,
 *        and `TreeSitterService` AST-aware text objects (`if/af`, `ic/ac`, `il/al`).
 */

#include <QClipboard>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QObject>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/editor/VimTextObjectResolver.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/editor/VimRegisterBank.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

namespace {

using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::PieceTable;
using gridlock::core::editor::VimMode;
using gridlock::core::editor::VimTextObjectResolver;
using gridlock::services::editor::TreeSitterService;
using gridlock::ui::editor::EditorController;
using gridlock::ui::editor::EditorViewport;
using gridlock::ui::editor::VimRegisterBank;

void sendKey(EditorController& ctrl, int key, const QString& text = {},
             Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QKeyEvent ev(QEvent::KeyPress, key, mods, text);
  (void)ctrl.dispatch_key_press(&ev);
}

void sendSeq(EditorController& ctrl, const QString& seq) {
  for (QChar ch : seq) {
    Qt::KeyboardModifiers mods = Qt::NoModifier;
    if (ch.isUpper()) mods |= Qt::ShiftModifier;
    QKeyEvent ev(QEvent::KeyPress, ch.toUpper().unicode(), mods, QString(ch));
    (void)ctrl.dispatch_key_press(&ev);
  }
}

}  // namespace

class TestVimOperatorsTextObjects : public QObject {
  Q_OBJECT

 private slots:
  void init() { VimRegisterBank::instance().clear(); }

  void testOperatorMotionCompositionAndShorthands() {
    BufferEngine buf("one two three four five six seven eight\nalpha beta gamma\nline3\nline4\nline5\n");
    EditorViewport vp(&buf);
    vp.resize(640, 320);
    EditorController ctrl(&vp);
    ctrl.set_vim_mode_enabled(true);

    // `dw` deletes "one "
    sendSeq(ctrl, QStringLiteral("dw"));
    QVERIFY(buf.text().starts_with("two three four five six seven eight\n"));

    // `2d3w` multiplies counts (2 * 3 = 6 words: "two three four five six seven ") as ONE undo transaction!
    sendSeq(ctrl, QStringLiteral("2d3w"));
    QVERIFY(buf.text().starts_with("eight\n"));
    sendSeq(ctrl, QStringLiteral("u"));
    QVERIFY(buf.text().starts_with("two three four five six seven eight\n"));
    sendKey(ctrl, Qt::Key_R, QString(), Qt::ControlModifier);
    QVERIFY(buf.text().starts_with("eight\n"));

    // `cw` changes word without eating trailing space, and `u` reverts the entire change transaction!
    buf.load_text("alpha beta gamma\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("cwdelta"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("delta beta gamma\n"));
    sendSeq(ctrl, QStringLiteral("u"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("alpha beta gamma\n"));

    // `de`, `d$`, `c$`, `dd`, `3dd`, `cc`
    sendSeq(ctrl, QStringLiteral("de"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral(" beta gamma\n"));
    sendSeq(ctrl, QStringLiteral("wd$"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral(" \n"));

    buf.load_text("r0\nr1\nr2\nr3\nr4\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("dd"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("r1\nr2\nr3\nr4\n"));
    sendSeq(ctrl, QStringLiteral("3dd"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("r4\n"));

    buf.load_text("  old_stmt();\nnext();\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("ccnew_stmt();"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("  new_stmt();\nnext();\n"));

    // `>G` indents to EOF; `<i{` dedents strictly inner lines of `{ ... }` block!
    buf.load_text("if (ok) {\n        x = 1;\n        y = 2;\n}\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("j<i{"));
    QCOMPARE(QString::fromStdString(buf.text()),
             QStringLiteral("if (ok) {\n    x = 1;\n    y = 2;\n}\n"));
    buf.load_text("a = 1;\nb = 2;\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral(">G"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("    a = 1;\n    b = 2;\n"));

    // `~`, `gUw`, `guw`, plus `x`, `X`, `D`, `C`, `Y`, `J`, `r<ch>`
    buf.load_text("hello world\nsecond line\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("~"));
    QVERIFY(buf.text().starts_with("Hello world\n"));
    sendSeq(ctrl, QStringLiteral("0gUw"));
    QVERIFY(buf.text().starts_with("HELLO world\n"));
    sendSeq(ctrl, QStringLiteral("0guw"));
    QVERIFY(buf.text().starts_with("hello world\n"));

    sendSeq(ctrl, QStringLiteral("0x"));
    QVERIFY(buf.text().starts_with("ello world\n"));
    sendSeq(ctrl, QStringLiteral("llX"));
    QVERIFY(buf.text().starts_with("elo world\n"));
    sendSeq(ctrl, QStringLiteral("0rz"));
    QVERIFY(buf.text().starts_with("zlo world\n"));
    sendSeq(ctrl, QStringLiteral("J"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("zlo world second line\n"));
    sendSeq(ctrl, QStringLiteral("0wD"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("zlo \n"));
    sendSeq(ctrl, QStringLiteral("0Cdone"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("done\n"));

    // Visual mode + text object + operator (`vi"c`, `viwU`) & pending keys indicator (`"a2d`)
    buf.load_text("say \"old_msg\" now\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("vi\"cnew_msg"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("say \"new_msg\" now\n"));
    sendSeq(ctrl, QStringLiteral("0viwU"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("SAY \"new_msg\" now\n"));

    sendSeq(ctrl, QStringLiteral("\"a2d"));
    QCOMPARE(ctrl.vim_handler().pending_keys_text(), QStringLiteral("\"a2d"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(ctrl.vim_handler().pending_keys_text(), QString());
  }

  void testRegistersAndPasteCharacterwiseVsLinewise() {
    BufferEngine buf("first_tok second_tok\nline_two\n");
    EditorViewport vp(&buf);
    EditorController ctrl(&vp);
    ctrl.set_vim_mode_enabled(true);

    // `yw` populates both `""` and `"0`; subsequent `dw` overwrites `""` while `"0` keeps the yank!
    sendSeq(ctrl, QStringLiteral("ywwdw"));
    QCOMPARE(QString::fromStdString(VimRegisterBank::instance().load('0').text),
             QStringLiteral("first_tok "));
    QCOMPARE(QString::fromStdString(VimRegisterBank::instance().load('"').text),
             QStringLiteral("second_tok"));

    // Paste `"0P` characterwise before cursor.
    sendSeq(ctrl, QStringLiteral("0\"0P"));
    QVERIFY(buf.text().starts_with("first_tok first_tok"));

    // Named register `"ayw` + uppercase `"Ayw` append!
    buf.load_text("aa bb cc\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("\"ayiw"));
    sendSeq(ctrl, QStringLiteral("w\"Ayiw"));
    QCOMPARE(QString::fromStdString(VimRegisterBank::instance().load('a').text),
             QStringLiteral("aabb"));

    // Linewise `yy` / `Y` + `p` (below) and `P` (above).
    buf.load_text("L1\nL2\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("yyp"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("L1\nL1\nL2\n"));
    sendSeq(ctrl, QStringLiteral("G\"aY"));
    QVERIFY(VimRegisterBank::instance().load('a').linewise);
    sendSeq(ctrl, QStringLiteral("gg\"aP"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("L2\nL1\nL1\nL2\n"));

    // System clipboard `"+yiw` and `"*p` bridge.
    buf.load_text("clip_val target\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("\"+yiw"));
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("clip_val"));
    QGuiApplication::clipboard()->setText(QStringLiteral("_SYS"));
    buf.load_text(" X\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("l\"*p"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral(" X_SYS\n"));
  }

  void testStandardTextObjectsAndNestedDelimiters() {
    // Words `iw`/`aw`, `iW`/`aW`
    {
      PieceTable pt("  alpha_1->beta  gamma");
      const auto iw = VimTextObjectResolver::resolve(pt, 3, true, 'w');
      QVERIFY(iw.valid);
      QCOMPARE(QString::fromStdString(pt.slice(iw.start_byte, iw.end_byte - iw.start_byte)),
               QStringLiteral("alpha_1"));
      const auto iW = VimTextObjectResolver::resolve(pt, 3, true, 'W');
      QCOMPARE(QString::fromStdString(pt.slice(iW.start_byte, iW.end_byte - iW.start_byte)),
               QStringLiteral("alpha_1->beta"));
      const auto aW = VimTextObjectResolver::resolve(pt, 3, false, 'W');
      QCOMPARE(QString::fromStdString(pt.slice(aW.start_byte, aW.end_byte - aW.start_byte)),
               QStringLiteral("alpha_1->beta  "));
    }

    // Quotes `i"`/`a"`, `i'`/`a'`, `` i`/`a` ``
    {
      PieceTable pt("msg = \"hello \\\"mpi\\\"\" + 'x' + `code`;");
      const size_t inDbl = pt.text().find("hello");
      const auto iDbl = VimTextObjectResolver::resolve(pt, inDbl, true, '"');
      QCOMPARE(QString::fromStdString(pt.slice(iDbl.start_byte, iDbl.end_byte - iDbl.start_byte)),
               QStringLiteral("hello \\\"mpi\\\""));
      const auto aDbl = VimTextObjectResolver::resolve(pt, inDbl, false, '"');
      QCOMPARE(QString::fromStdString(pt.slice(aDbl.start_byte, aDbl.end_byte - aDbl.start_byte)),
               QStringLiteral("\"hello \\\"mpi\\\"\""));

      const size_t inSgl = pt.text().find("'x'") + 1;
      const auto iSgl = VimTextObjectResolver::resolve(pt, inSgl, true, '\'');
      QCOMPARE(QString::fromStdString(pt.slice(iSgl.start_byte, iSgl.end_byte - iSgl.start_byte)),
               QStringLiteral("x"));

      const size_t inTick = pt.text().find("code");
      const auto iTick = VimTextObjectResolver::resolve(pt, inTick, true, '`');
      QCOMPARE(QString::fromStdString(pt.slice(iTick.start_byte, iTick.end_byte - iTick.start_byte)),
               QStringLiteral("code"));
      const auto aTick = VimTextObjectResolver::resolve(pt, inTick, false, '`');
      QCOMPARE(QString::fromStdString(pt.slice(aTick.start_byte, aTick.end_byte - aTick.start_byte)),
               QStringLiteral("`code`"));
    }

    // Nested balanced delimiters `i(`/a(`, `i[`/`a[`, `i{`/`a{`, `i<`/`a<`
    {
      PieceTable pt("call(outer(inner + 1), arr[mat[i]]) + Vec<Pair<int, double>>{ {1, 2.0} };");
      const size_t outerPos = pt.text().find("outer");
      const auto iParen = VimTextObjectResolver::resolve(pt, outerPos, true, '(');
      QCOMPARE(QString::fromStdString(pt.slice(iParen.start_byte, iParen.end_byte - iParen.start_byte)),
               QStringLiteral("outer(inner + 1), arr[mat[i]]"));
      const auto aParen = VimTextObjectResolver::resolve(pt, outerPos, false, '(');
      QCOMPARE(QString::fromStdString(pt.slice(aParen.start_byte, aParen.end_byte - aParen.start_byte)),
               QStringLiteral("(outer(inner + 1), arr[mat[i]])"));

      const size_t arrPos = pt.text().find("mat");
      const auto iBrk = VimTextObjectResolver::resolve(pt, arrPos, true, '[');
      QCOMPARE(QString::fromStdString(pt.slice(iBrk.start_byte, iBrk.end_byte - iBrk.start_byte)),
               QStringLiteral("mat[i]"));

      const size_t tplPos = pt.text().find("Pair");
      const auto iAng = VimTextObjectResolver::resolve(pt, tplPos, true, '<');
      QCOMPARE(QString::fromStdString(pt.slice(iAng.start_byte, iAng.end_byte - iAng.start_byte)),
               QStringLiteral("Pair<int, double>"));
      const auto aAng = VimTextObjectResolver::resolve(pt, tplPos, false, '<');
      QCOMPARE(QString::fromStdString(pt.slice(aAng.start_byte, aAng.end_byte - aAng.start_byte)),
               QStringLiteral("<Pair<int, double>>"));

      const size_t brcPos = pt.text().find("1, 2.0");
      const auto iBrc = VimTextObjectResolver::resolve(pt, brcPos, true, '{');
      QCOMPARE(QString::fromStdString(pt.slice(iBrc.start_byte, iBrc.end_byte - iBrc.start_byte)),
               QStringLiteral("1, 2.0"));
    }
  }

  void testAstAwareTextObjectsViaTreeSitterService() {
    const QString cppSrc = QStringLiteral(
        "class Solver {\n"
        " public:\n"
        "  double step(int n) {\n"
        "    double sum = 0.0;\n"
        "    for (int i = 0; i < n; ++i) {\n"
        "      sum += i;\n"
        "    }\n"
        "    return sum;\n"
        "  }\n"
        "};\n");

    gridlock::ui::SourceCodeView view;
    view.setPlainText(cppSrc);
    view.setVimModeEnabled(true);
    auto* ctrl = view.editorController();
    auto& buf = view.bufferEngine();

    // Place cursor inside `sum += i;` (inside loop, inside function, inside class).
    const size_t loopBodyPos = buf.text().find("sum += i;");
    QVERIFY(loopBodyPos != std::string::npos);
    buf.set_cursor(loopBodyPos);

    // 1. `dil` deletes inner loop body (`sum += i;\n`), single `u` restores!
    sendSeq(*ctrl, QStringLiteral("dil"));
    QVERIFY(!buf.text().contains("sum += i;"));
    QVERIFY(buf.text().contains("for (int i = 0; i < n; ++i)"));
    sendSeq(*ctrl, QStringLiteral("u"));
    QCOMPARE(QString::fromStdString(buf.text()), cppSrc);

    // 2. `dal` deletes the entire `for (...) { ... }` loop!
    buf.set_cursor(loopBodyPos);
    sendSeq(*ctrl, QStringLiteral("dal"));
    QVERIFY(!buf.text().contains("for (int i = 0; i < n; ++i)"));
    QVERIFY(buf.text().contains("return sum;"));
    sendSeq(*ctrl, QStringLiteral("u"));
    QCOMPARE(QString::fromStdString(buf.text()), cppSrc);

    // 3. `dif` deletes inner function body while keeping `double step(int n) {\n  }`!
    buf.set_cursor(loopBodyPos);
    sendSeq(*ctrl, QStringLiteral("dif"));
    QVERIFY(!buf.text().contains("return sum;"));
    QVERIFY(buf.text().contains("double step(int n)"));
    sendSeq(*ctrl, QStringLiteral("u"));

    // 4. `daf` deletes the entire `step` function definition while keeping `class Solver`!
    buf.set_cursor(loopBodyPos);
    sendSeq(*ctrl, QStringLiteral("daf"));
    QVERIFY(!buf.text().contains("double step(int n)"));
    QVERIFY(buf.text().contains("class Solver"));
    sendSeq(*ctrl, QStringLiteral("u"));

    // 5. `dic` deletes inner class body; `dac` deletes the entire `class Solver { ... };`!
    buf.set_cursor(loopBodyPos);
    sendSeq(*ctrl, QStringLiteral("dic"));
    QVERIFY(!buf.text().contains("public:"));
    QVERIFY(buf.text().contains("class Solver"));
    sendSeq(*ctrl, QStringLiteral("u"));

    buf.set_cursor(loopBodyPos);
    sendSeq(*ctrl, QStringLiteral("dac"));
    QVERIFY(!buf.text().contains("class Solver"));
    sendSeq(*ctrl, QStringLiteral("u"));
    QCOMPARE(QString::fromStdString(buf.text()), cppSrc);
  }
};

int run_vim_operators_textobjects(int argc, char** argv) {
  TestVimOperatorsTextObjects tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_vim_operators_textobjects.moc"
