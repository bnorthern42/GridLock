/**
 * @file test_vim_repeat_macros_ex.cpp
 * @brief Unit & offscreen UI tests for Vim `.` dot-repeat, `q`/`@`/`@@` macros,
 *        `Ctrl+V` Visual Block edits (`I`, `A`, `d`, `c`), `:` Ex command bar
 *        (`:120`, `:w`, `:q`, `:wq`, `:noh`, `:set vim`/`novim`, `:s`, `:%s`),
 *        and Lua `gl.editor.vim_mode([enabled])`.
 */

#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QLineEdit>
#include <QObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/editor/VimRegisterBank.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/editor/VimExCommandBar.hpp"
#include "ui/widgets/explorer/InlineFindBar.hpp"

#ifndef GRIDLOCK_LUA_PLUGIN_SO
#define GRIDLOCK_LUA_PLUGIN_SO ""
#endif

namespace {

using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::VimMode;
using gridlock::ui::SourceCodeView;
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

void sendWidgetText(QWidget* target, const QString& seq) {
  for (QChar ch : seq) {
    Qt::KeyboardModifiers mods = Qt::NoModifier;
    if (ch.isUpper()) mods |= Qt::ShiftModifier;
    QKeyEvent ev(QEvent::KeyPress, ch.toUpper().unicode(), mods, QString(ch));
    QCoreApplication::sendEvent(target, &ev);
  }
}

}  // namespace

class TestVimRepeatMacrosEx : public QObject {
  Q_OBJECT

 private slots:
  void init() { VimRegisterBank::instance().clear(); }

  void testDotRepeatAndCountOverrideAtomicUndo() {
    BufferEngine buf;
    EditorViewport vp(&buf);
    vp.resize(640, 320);
    EditorController ctrl(&vp);

    // 1. Repeat `cw<text><Esc>` via `.` as one atomic undo transaction!
    buf.load_text("old1 old2 old3\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("cwnew_tok"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("new_tok old2 old3\n"));
    sendSeq(ctrl, QStringLiteral("w."));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("new_tok new_tok old3\n"));
    sendSeq(ctrl, QStringLiteral("u"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("new_tok old2 old3\n"));

    // 2. Repeat `dd` and count-overridden `3.`!
    buf.load_text("L0\nL1\nL2\nL3\nL4\nL5\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("dd"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("L1\nL2\nL3\nL4\nL5\n"));
    sendSeq(ctrl, QStringLiteral("."));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("L2\nL3\nL4\nL5\n"));
    sendSeq(ctrl, QStringLiteral("3."));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("L5\n"));
    sendSeq(ctrl, QStringLiteral("u"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("L2\nL3\nL4\nL5\n"));

    // 3. Repeat `di"` and `>i{` and `r_` (plus `3.`)!
    buf.load_text("a = \"drop1\"; b = \"drop2\";\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("di\""));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("a = \"\"; b = \"drop2\";\n"));
    sendSeq(ctrl, QStringLiteral("fb."));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("a = \"\"; b = \"\";\n"));

    buf.load_text("{\nx = 1;\n}\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("j>i{"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("{\n    x = 1;\n}\n"));
    sendSeq(ctrl, QStringLiteral("."));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("{\n        x = 1;\n}\n"));

    buf.load_text("abcdef\n");
    ctrl.set_vim_mode_enabled(true);
    sendSeq(ctrl, QStringLiteral("r_"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("_bcdef\n"));
    sendSeq(ctrl, QStringLiteral("l3."));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("____ef\n"));
  }

  void testMacroRecordingPlaybackCountedAndStatusIndicator() {
    BufferEngine buf("r0\nr1\nr2\nr3\nr4\n");
    EditorViewport vp(&buf);
    EditorController ctrl(&vp);
    ctrl.set_vim_mode_enabled(true);

    // Start recording `qa`: status indicator must display `recording @a`.
    sendSeq(ctrl, QStringLiteral("qa"));
    QVERIFY2(ctrl.vim_handler().mode_indicator_text().contains(QStringLiteral("recording @a")),
             "Status indicator must display 'recording @a' while recording macro 'a'");

    // Macro body: prepend `rank_` and append `;`, then move down (`Irank_<Esc>A;<Esc>jq`).
    sendSeq(ctrl, QStringLiteral("Irank_"));
    sendKey(ctrl, Qt::Key_Escape);
    sendSeq(ctrl, QStringLiteral("A;"));
    sendKey(ctrl, Qt::Key_Escape);
    sendSeq(ctrl, QStringLiteral("jq"));

    QVERIFY(!ctrl.vim_handler().mode_indicator_text().contains(QStringLiteral("recording")));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("rank_r0;\nr1\nr2\nr3\nr4\n"));

    // Replay `@a`, then `2@a`, then `@@`!
    sendSeq(ctrl, QStringLiteral("@a"));
    QCOMPARE(QString::fromStdString(buf.text()), QStringLiteral("rank_r0;\nrank_r1;\nr2\nr3\nr4\n"));
    sendSeq(ctrl, QStringLiteral("2@a"));
    QCOMPARE(QString::fromStdString(buf.text()),
             QStringLiteral("rank_r0;\nrank_r1;\nrank_r2;\nrank_r3;\nr4\n"));
    sendSeq(ctrl, QStringLiteral("@@"));
    QCOMPARE(QString::fromStdString(buf.text()),
             QStringLiteral("rank_r0;\nrank_r1;\nrank_r2;\nrank_r3;\nrank_r4;\n"));
  }

  void testVisualBlockInsertAppendDeleteAndChange() {
    BufferEngine buf("aa11\nbb22\ncc33\n");
    EditorViewport vp(&buf);
    EditorController ctrl(&vp);
    ctrl.set_vim_mode_enabled(true);

    // 1. `Ctrl+V` + `jj` + `Ipre_<Esc>` prepends `pre_` on all 3 lines!
    sendKey(ctrl, Qt::Key_V, QString(), Qt::ControlModifier);
    QCOMPARE(ctrl.vim_mode(), VimMode::VisualBlock);
    sendSeq(ctrl, QStringLiteral("jjIpre_"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(ctrl.vim_mode(), VimMode::Normal);
    QCOMPARE(QString::fromStdString(buf.text()),
             QStringLiteral("pre_aa11\npre_bb22\npre_cc33\n"));

    // 2. `Ctrl+V` + `jjlll` + `A_mid<Esc>` appends `_mid` right after `pre_` on all 3 lines!
    sendSeq(ctrl, QStringLiteral("gg0"));
    sendKey(ctrl, Qt::Key_V, QString(), Qt::ControlModifier);
    sendSeq(ctrl, QStringLiteral("jjlllA_mid"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(QString::fromStdString(buf.text()),
             QStringLiteral("pre__midaa11\npre__midbb22\npre__midcc33\n"));

    // 3. `Ctrl+V` + `d` deletes rectangular column block!
    sendSeq(ctrl, QStringLiteral("gg0"));
    sendKey(ctrl, Qt::Key_V, QString(), Qt::ControlModifier);
    sendSeq(ctrl, QStringLiteral("jjllllllld"));
    QCOMPARE(QString::fromStdString(buf.text()),
             QStringLiteral("aa11\nbb22\ncc33\n"));

    // 4. `Ctrl+V` + `jjl` + `cXX<Esc>` replaces `aa`/`bb`/`cc` with `XX` across all 3 lines!
    sendSeq(ctrl, QStringLiteral("gg0"));
    sendKey(ctrl, Qt::Key_V, QString(), Qt::ControlModifier);
    sendSeq(ctrl, QStringLiteral("jjlcXX"));
    sendKey(ctrl, Qt::Key_Escape);
    QCOMPARE(QString::fromStdString(buf.text()),
             QStringLiteral("XX11\nXX22\nXX33\n"));
  }

  void testExCommandLineAndLuaEditorVimMode() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", tmpDir.path().toUtf8());
    auto cleanupEnv = qScopeGuard([hadPrevCfg, prevCfg]() {
      if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::instance().loadConfig();
    });
    gridlock::core::ConfigManager::instance().loadConfig();

    const QString srcPath = tmpDir.filePath(QStringLiteral("solver.cpp"));
    QStringList lines;
    for (int i = 1; i <= 150; ++i) {
      lines.append(QStringLiteral("int foo_%1 = foo;").arg(i));
    }
    const QString initialDoc = lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
    {
      QFile f(srcPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(initialDoc.toUtf8());
    }

    SourceCodeView view;
    view.resize(720, 420);
    view.setCurrentFile(srcPath);
    view.setPlainText(initialDoc);
    view.setVimModeEnabled(true);
    view.show();

    // 1. Pressing `:` in Normal mode opens `VimExCommandBar`; `:120<Enter>` jumps to line 120!
    QKeyEvent colonEv(QEvent::KeyPress, Qt::Key_Colon, Qt::ShiftModifier, QStringLiteral(":"));
    QCoreApplication::sendEvent(view.editorViewport()->viewport(), &colonEv);
    QVERIFY(view.exCommandBar() != nullptr);
    QVERIFY(view.exCommandBar()->isVisible());
    sendWidgetText(view.exCommandBar()->lineEdit(), QStringLiteral("120"));
    QKeyEvent enterEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
    QCoreApplication::sendEvent(view.exCommandBar()->lineEdit(), &enterEv);
    QVERIFY(!view.exCommandBar()->isVisible());
    QCOMPARE(view.currentLineNumber(), 120);

    // 2. `:s/foo/bar/g` substitutes only on line 120; `:%s/foo/bar/g` substitutes across whole buffer as one undo!
    QVERIFY(view.executeExCommand(QStringLiteral("s/foo/bar/g")));
    QCOMPARE(view.lineText(120), QStringLiteral("int bar_120 = bar;"));
    QCOMPARE(view.lineText(1), QStringLiteral("int foo_1 = foo;"));

    QVERIFY(view.executeExCommand(QStringLiteral("%s/foo/bar/g")));
    QCOMPARE(view.lineText(1), QStringLiteral("int bar_1 = bar;"));
    QCOMPARE(view.lineText(150), QStringLiteral("int bar_150 = bar;"));
    view.undo();
    QCOMPARE(view.lineText(1), QStringLiteral("int foo_1 = foo;"));
    QCOMPARE(view.lineText(120), QStringLiteral("int bar_120 = bar;"));

    // 3. `:noh` clears search match highlights.
    view.openFindBar();
    view.findBar()->setSearchText(QStringLiteral("foo"));
    QVERIFY(!view.findBar()->matchByteRanges().empty());
    QVERIFY(view.executeExCommand(QStringLiteral("noh")));
    QVERIFY(view.findBar()->matchByteRanges().empty());

    // 4. `:w` writes modified buffer to disk; `:q` and `:wq` emit `closeViewRequested`.
    QVERIFY(view.isModified());
    QVERIFY(view.executeExCommand(QStringLiteral("w")));
    QVERIFY(!view.isModified());
    {
      QFile checkFile(srcPath);
      QVERIFY(checkFile.open(QIODevice::ReadOnly | QIODevice::Text));
      QVERIFY(QString::fromUtf8(checkFile.readAll()).contains(QStringLiteral("int bar_120 = bar;")));
    }

    QSignalSpy closeSpy(&view, &SourceCodeView::closeViewRequested);
    QVERIFY(view.executeExCommand(QStringLiteral("q")));
    QCOMPARE(closeSpy.count(), 1);
    view.show();
    QVERIFY(view.executeExCommand(QStringLiteral("120")));
    QVERIFY(view.executeExCommand(QStringLiteral("s/bar_120/baz_120/g")));
    QVERIFY(view.executeExCommand(QStringLiteral("%s/baz_([0-9]+)/rank_\\1/g")));
    QCOMPARE(view.lineText(120), QStringLiteral("int rank_120 = bar;"));
    QVERIFY(view.executeExCommand(QStringLiteral("wq")));
    QCOMPARE(closeSpy.count(), 2);

    // Verify `Up`/`Down` command history navigation on `VimExCommandBar`.
    view.show();
    view.openExCommandBar();
    QKeyEvent upEv(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
    QCoreApplication::sendEvent(view.exCommandBar()->lineEdit(), &upEv);
    QCOMPARE(view.exCommandBar()->commandText(), QStringLiteral("120"));
    QKeyEvent downEv(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QCoreApplication::sendEvent(view.exCommandBar()->lineEdit(), &downEv);
    QCOMPARE(view.exCommandBar()->commandText(), QString());
    view.closeExCommandBar();

    // 5. `:set novim` / `:set vim` toggles Vim mode & ConfigManager preference!
    QVERIFY(view.executeExCommand(QStringLiteral("set novim")));
    QVERIFY(!view.isVimModeEnabled());
    QVERIFY(!gridlock::core::ConfigManager::instance().vimModeEnabled());
    QVERIFY(view.executeExCommand(QStringLiteral("set vim")));
    QVERIFY(view.isVimModeEnabled());
    QVERIFY(gridlock::core::ConfigManager::instance().vimModeEnabled());

    // 6. Lua `gl.editor.vim_mode([enabled])` queries and toggles Vim mode!
    if (!QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty() &&
        QFile::exists(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO))) {
      QFile initLua(tmpDir.filePath(QStringLiteral("init.lua")));
      QVERIFY(initLua.open(QIODevice::WriteOnly | QIODevice::Text));
      initLua.write(
          "assert(type(gl.editor) == 'table', 'gl.editor table must exist')\n"
          "assert(gl.editor.vim_mode() == true)\n"
          "assert(gl.editor.vim_mode(false) == false)\n"
          "assert(gl.editor.vim_mode() == false)\n"
          "assert(gl.editor.vim_mode(true) == true)\n");
      initLua.close();

      gridlock::GdbRankCoordinator coord;
      gridlock::core::plugins::PluginManager mgr(&coord);
      QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
      QVERIFY(gridlock::core::ConfigManager::instance().vimModeEnabled());
    }
    gridlock::core::ConfigManager::instance().setVimModeEnabled(false);
  }
};

int run_vim_repeat_macros_ex(int argc, char** argv) {
  TestVimRepeatMacrosEx tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_vim_repeat_macros_ex.moc"
