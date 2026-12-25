/**
 * @file test_emacs_mode.cpp
 * @brief Headless unit tests for Emacs editing mode: movement chords, mark/region,
 *        kill ring (C-k append, C-w, M-w, C-y, M-y), C-g cancellation, What-Key C-x chords,
 *        and mutual exclusivity with Vim mode.
 */

#include "core/editor/BufferEngine.hpp"
#include "core/managers/ConfigManager.hpp"
#include <QFontMetrics>
#include <QTabBar>
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/preferences/EditingBehaviorPages.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/input/KeyChordDispatcher.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

using gridlock::core::ConfigManager;
using gridlock::core::editor::BufferEngine;
using gridlock::ui::EditingSettingsPage;
using gridlock::ui::KeyChordDispatcher;
using gridlock::ui::SourceCodeView;
using gridlock::ui::editor::EditorController;
using gridlock::ui::editor::EditorViewport;

bool sendKey(EditorController& ctrl, int key, Qt::KeyboardModifiers mods = Qt::NoModifier,
             const QString& text = QString()) {
  QKeyEvent ev(QEvent::KeyPress, key, mods, text);
  return ctrl.dispatch_key_press(&ev);
}

class EmacsModeTests : public QObject {
  Q_OBJECT

 private slots:
  void testMovementChords();
  void testMarkRegionKillCopyYankAndCycle();
  void testCtrlGCancelsMarkAndPendingCxChord();
  void testEmacsShortcutRoutingAgainstMainWindowAndChords();
  void testMutualExclusivityWithVimMode();
  void testMultiByteUtf8EmojiAndCrlfKillRingMath();
  void testEditorViewportImeCompositionCancelAndCommit();
  void testEditorTabManagerSplitsRapidOpenCloseTeardown();
};

void EmacsModeTests::testMovementChords() {
  BufferEngine engine("alpha beta gamma\nsecond line here\nthird line");
  EditorViewport vp(&engine);
  EditorController ctrl(&vp);
  ctrl.set_emacs_mode_enabled(true);
  engine.set_cursor(0);

  // C-f / C-b (char forward/back)
  QVERIFY(sendKey(ctrl, Qt::Key_F, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{1});
  QVERIFY(sendKey(ctrl, Qt::Key_B, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{0});

  // C-e / C-a (end/beginning of line)
  QVERIFY(sendKey(ctrl, Qt::Key_E, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{16});
  QVERIFY(sendKey(ctrl, Qt::Key_A, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{0});

  // C-n / C-p (line down/up)
  QVERIFY(sendKey(ctrl, Qt::Key_N, Qt::ControlModifier));
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{1});
  QVERIFY(sendKey(ctrl, Qt::Key_P, Qt::ControlModifier));
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{0});

  // M-f / M-b (word forward/back)
  QVERIFY(sendKey(ctrl, Qt::Key_F, Qt::AltModifier));
  const size_t afterFirstWord = engine.selections().primary().active_byte;
  QVERIFY(afterFirstWord >= 5);
  QVERIFY(sendKey(ctrl, Qt::Key_B, Qt::AltModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{0});

  // M-> / M-< (end/start of buffer)
  QVERIFY(sendKey(ctrl, Qt::Key_Greater, Qt::AltModifier | Qt::ShiftModifier));
  QCOMPARE(engine.selections().primary().active_byte, engine.byte_length());
  QVERIFY(sendKey(ctrl, Qt::Key_Less, Qt::AltModifier | Qt::ShiftModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{0});
}

void EmacsModeTests::testMarkRegionKillCopyYankAndCycle() {
  BufferEngine engine("hello world\nline two\nline three");
  EditorViewport vp(&engine);
  EditorController ctrl(&vp);
  ctrl.set_emacs_mode_enabled(true);
  engine.set_cursor(0);

  // Set mark with C-Space, move forward 5 chars (C-f x5), M-w copies "hello" without deleting
  QVERIFY(sendKey(ctrl, Qt::Key_Space, Qt::ControlModifier));
  QVERIFY(ctrl.emacs_handler().is_mark_active());
  for (int i = 0; i < 5; ++i) QVERIFY(sendKey(ctrl, Qt::Key_F, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().start_byte(), size_t{0});
  QCOMPARE(engine.selections().primary().end_byte(), size_t{5});

  QVERIFY(sendKey(ctrl, Qt::Key_W, Qt::AltModifier));
  QVERIFY(!ctrl.emacs_handler().is_mark_active());
  QCOMPARE(QString::fromStdString(engine.text()),
           QStringLiteral("hello world\nline two\nline three"));
  QCOMPARE(ctrl.emacs_handler().kill_ring().front(), std::string("hello"));

  // C-Space + C-e + C-w kills " world"
  QVERIFY(sendKey(ctrl, Qt::Key_Space, Qt::ControlModifier));
  QVERIFY(sendKey(ctrl, Qt::Key_E, Qt::ControlModifier));
  QVERIFY(sendKey(ctrl, Qt::Key_W, Qt::ControlModifier));
  QCOMPARE(QString::fromStdString(engine.text()),
           QStringLiteral("hello\nline two\nline three"));
  QCOMPARE(ctrl.emacs_handler().kill_ring().front(), std::string(" world"));

  // C-y yanks " world", then M-y cycles to older kill-ring entry "hello"
  QVERIFY(sendKey(ctrl, Qt::Key_Y, Qt::ControlModifier));
  QCOMPARE(QString::fromStdString(engine.text()),
           QStringLiteral("hello world\nline two\nline three"));
  QVERIFY(sendKey(ctrl, Qt::Key_Y, Qt::AltModifier));
  QCOMPARE(QString::fromStdString(engine.text()),
           QStringLiteral("hellohello\nline two\nline three"));

  // Consecutive C-k appends killed text + newline into a single kill-ring entry
  engine.set_cursor(0);
  QVERIFY(sendKey(ctrl, Qt::Key_K, Qt::ControlModifier));  // kills "hellohello"
  QVERIFY(sendKey(ctrl, Qt::Key_K, Qt::ControlModifier));  // appends "\n"
  QCOMPARE(ctrl.emacs_handler().kill_ring().front(), std::string("hellohello\n"));
  QCOMPARE(QString::fromStdString(engine.text()), QStringLiteral("line two\nline three"));

  // C-/ undoes last edit
  QVERIFY(sendKey(ctrl, Qt::Key_Slash, Qt::ControlModifier));
  QCOMPARE(QString::fromStdString(engine.text()), QStringLiteral("\nline two\nline three"));
}

void EmacsModeTests::testCtrlGCancelsMarkAndPendingCxChord() {
  BufferEngine engine("alpha beta\ngamma delta");
  EditorViewport vp(&engine);
  EditorController ctrl(&vp);
  ctrl.set_emacs_mode_enabled(true);
  engine.set_cursor(0);

  // C-Space + C-f activates mark/region, C-g cancels mark and collapses selection
  QVERIFY(sendKey(ctrl, Qt::Key_Space, Qt::ControlModifier));
  QVERIFY(sendKey(ctrl, Qt::Key_F, Qt::ControlModifier));
  QVERIFY(ctrl.emacs_handler().is_mark_active());
  QVERIFY(!engine.selections().primary().is_caret());

  QVERIFY(sendKey(ctrl, Qt::Key_G, Qt::ControlModifier));
  QVERIFY(!ctrl.emacs_handler().is_mark_active());
  QVERIFY(engine.selections().primary().is_caret());

  // Standalone C-x prefix is cancelled cleanly by C-g
  QVERIFY(sendKey(ctrl, Qt::Key_X, Qt::ControlModifier));
  QVERIFY(ctrl.emacs_handler().has_pending_cx_prefix());
  QCOMPARE(ctrl.emacs_handler().pending_keys_text(), QStringLiteral("C-x-"));
  QVERIFY(sendKey(ctrl, Qt::Key_G, Qt::ControlModifier));
  QVERIFY(!ctrl.emacs_handler().has_pending_cx_prefix());

  // What-Key KeyChordDispatcher routes C-x in Emacs mode and cancels on C-g
  SourceCodeView view;
  view.setPlainText(QStringLiteral("one two three"));
  view.setEmacsModeEnabled(true);
  KeyChordDispatcher dispatcher(nullptr, &view);
  dispatcher.setStandaloneEditor(&view);
  dispatcher.setWhatKeyDelayMs(30);

  QKeyEvent cxEv(QEvent::KeyPress, Qt::Key_X, Qt::ControlModifier);
  QVERIFY(dispatcher.processKeyEvent(&cxEv, view.editorViewport()));
  QVERIFY(dispatcher.hasPendingPrefix());
  QTRY_VERIFY_WITH_TIMEOUT(dispatcher.whatKeyPopup()->isVisible(), 400);
  QCOMPARE(dispatcher.whatKeyPopup()->breadcrumb(), QStringLiteral("Ctrl+X -"));

  QKeyEvent cgEv(QEvent::KeyPress, Qt::Key_G, Qt::ControlModifier);
  QVERIFY(dispatcher.processKeyEvent(&cgEv, view.editorViewport()));
  QVERIFY(!dispatcher.hasPendingPrefix());
  QVERIFY(!dispatcher.whatKeyPopup()->isVisible());

  // C-x h selects entire buffer via What-Key dispatcher
  QKeyEvent cxEv2(QEvent::KeyPress, Qt::Key_X, Qt::ControlModifier);
  QKeyEvent hEv(QEvent::KeyPress, Qt::Key_H, Qt::NoModifier, QStringLiteral("h"));
  QVERIFY(dispatcher.processKeyEvent(&cxEv2, view.editorViewport()));
  QVERIFY(dispatcher.processKeyEvent(&hEv, view.editorViewport()));
  QCOMPARE(view.bufferEngine().selections().primary().start_byte(), size_t{0});
  QCOMPARE(view.bufferEngine().selections().primary().end_byte(), view.bufferEngine().byte_length());
}

void EmacsModeTests::testEmacsShortcutRoutingAgainstMainWindowAndChords() {
  QMainWindow hostWindow;
  auto* view = new SourceCodeView(&hostWindow);
  view->setPlainText(QStringLiteral("first line\nsecond line\n"));
  hostWindow.setCentralWidget(view);

  int selectAllTriggered = 0;
  int redoTriggered = 0;
  int saveTriggered = 0;
  int findTriggered = 0;
  int formatSelTriggered = 0;

  QMenu* fileMenu = hostWindow.menuBar()->addMenu(QStringLiteral("&File"));
  QAction* saveAct = fileMenu->addAction(QStringLiteral("&Save"));
  saveAct->setShortcut(QKeySequence::Save);
  QObject::connect(saveAct, &QAction::triggered, &hostWindow, [&]() { ++saveTriggered; });

  QMenu* editMenu = hostWindow.menuBar()->addMenu(QStringLiteral("&Edit"));
  QAction* selectAllAct = editMenu->addAction(QStringLiteral("Select &All"));
  selectAllAct->setShortcut(QKeySequence::SelectAll);
  QObject::connect(selectAllAct, &QAction::triggered, &hostWindow, [&]() {
    ++selectAllTriggered;
    view->bufferEngine().select_all();
  });
  QAction* redoAct = editMenu->addAction(QStringLiteral("&Redo"));
  redoAct->setShortcut(QKeySequence::Redo);
  QObject::connect(redoAct, &QAction::triggered, &hostWindow, [&]() { ++redoTriggered; });
  QAction* findAct = editMenu->addAction(QStringLiteral("&Find"));
  findAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
  QObject::connect(findAct, &QAction::triggered, &hostWindow, [&]() { ++findTriggered; });
  QAction* fmtSelAct = editMenu->addAction(QStringLiteral("Format Selection"));
  fmtSelAct->setShortcut(QKeySequence(QStringLiteral("Ctrl+K, Ctrl+F")));
  QObject::connect(fmtSelAct, &QAction::triggered, &hostWindow, [&]() { ++formatSelTriggered; });

  KeyChordDispatcher dispatcher(nullptr, &hostWindow);
  dispatcher.setStandaloneEditor(view);
  dispatcher.setWhatKeyDelayMs(30);

  hostWindow.resize(800, 500);
  hostWindow.show();
  hostWindow.activateWindow();
  QWidget* target = view->editorViewport();
  QVERIFY(target != nullptr);
  target->setFocus(Qt::ActiveWindowFocusReason);
  QApplication::processEvents();

  // 1. Emacs mode ON: Ctrl+E, Ctrl+A, Ctrl+K, Ctrl+Y, Ctrl+F, Ctrl+S must route to EmacsInputHandler.
  view->setEmacsModeEnabled(true);
  view->bufferEngine().set_cursor(0);

  QTest::keyClick(target, Qt::Key_E, Qt::ControlModifier);
  QCOMPARE(view->bufferEngine().selections().primary().active_byte, size_t{10});

  QTest::keyClick(target, Qt::Key_A, Qt::ControlModifier);
  QCOMPARE(selectAllTriggered, 0);
  QCOMPARE(view->bufferEngine().selections().primary().active_byte, size_t{0});
  QVERIFY(view->bufferEngine().selections().primary().is_caret());

  QTest::keyClick(target, Qt::Key_K, Qt::ControlModifier);
  QVERIFY2(!dispatcher.hasPendingPrefix(),
           "Ctrl+K must not enter global +Chord prefix when Emacs mode is active");
  QCOMPARE(formatSelTriggered, 0);
  QCOMPARE(view->toPlainText(), QStringLiteral("\nsecond line\n"));

  QTest::keyClick(target, Qt::Key_Y, Qt::ControlModifier);
  QCOMPARE(redoTriggered, 0);
  QCOMPARE(view->toPlainText(), QStringLiteral("first line\nsecond line\n"));

  // Ctrl+F moves forward 1 char (does not trigger Find QAction) and Ctrl+S does not trigger Save QAction.
  view->bufferEngine().set_cursor(0);
  QTest::keyClick(target, Qt::Key_F, Qt::ControlModifier);
  QCOMPARE(findTriggered, 0);
  QCOMPARE(view->bufferEngine().selections().primary().active_byte, size_t{1});

  QTest::keyClick(target, Qt::Key_S, Qt::ControlModifier);
  QCOMPARE(saveTriggered, 0);
  view->closeFindBar();
  target->setFocus(Qt::ActiveWindowFocusReason);
  QApplication::processEvents();

  // Ctrl+Space + Ctrl+E + Ctrl+W marks and kills region without triggering SourceCodeView Ctrl+W split prefix.
  view->bufferEngine().set_cursor(0);
  QTest::keyClick(target, Qt::Key_Space, Qt::ControlModifier);
  QTest::keyClick(target, Qt::Key_E, Qt::ControlModifier);
  QTest::keyClick(target, Qt::Key_W, Qt::ControlModifier);
  QCOMPARE(view->toPlainText(), QStringLiteral("\nsecond line\n"));
  QTest::keyClick(target, Qt::Key_Y, Qt::ControlModifier);
  QCOMPARE(view->toPlainText(), QStringLiteral("first line\nsecond line\n"));

  // Ctrl+X still enters +Emacs prefix in KeyChordDispatcher and cancels cleanly on Ctrl+G.
  QTest::keyClick(target, Qt::Key_X, Qt::ControlModifier);
  QVERIFY(dispatcher.hasPendingPrefix());
  QTest::keyClick(target, Qt::Key_G, Qt::ControlModifier);
  QVERIFY(!dispatcher.hasPendingPrefix());

  // 2. Non-Emacs mode: Ctrl+A triggers Select All QAction and Ctrl+K enters global +Chord prefix.
  view->setEmacsModeEnabled(false);
  view->bufferEngine().set_cursor(5);
  QTest::keyClick(target, Qt::Key_A, Qt::ControlModifier);
  QCOMPARE(selectAllTriggered, 1);
  QCOMPARE(view->bufferEngine().selections().primary().start_byte(), size_t{0});
  QCOMPARE(view->bufferEngine().selections().primary().end_byte(), view->bufferEngine().byte_length());

  QTest::keyClick(target, Qt::Key_K, Qt::ControlModifier);
  QVERIFY2(dispatcher.hasPendingPrefix(),
           "Ctrl+K must enter global +Chord prefix in non-Emacs mode");
  QTest::keyClick(target, Qt::Key_Escape, Qt::NoModifier);
  QVERIFY(!dispatcher.hasPendingPrefix());
}

void EmacsModeTests::testMutualExclusivityWithVimMode() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  // 1. ConfigManager mutual exclusivity
  ConfigManager::instance().setVimModeEnabled(true);
  QVERIFY(ConfigManager::instance().vimModeEnabled());
  QVERIFY(!ConfigManager::instance().emacsModeEnabled());

  ConfigManager::instance().setEmacsModeEnabled(true);
  QVERIFY(ConfigManager::instance().emacsModeEnabled());
  QVERIFY(!ConfigManager::instance().vimModeEnabled());

  // 2. EditorController mutual exclusivity
  BufferEngine engine;
  EditorViewport vp(&engine);
  EditorController ctrl(&vp);
  ctrl.set_vim_mode_enabled(true);
  QVERIFY(ctrl.is_vim_mode_enabled());
  QVERIFY(!ctrl.is_emacs_mode_enabled());
  ctrl.set_emacs_mode_enabled(true);
  QVERIFY(ctrl.is_emacs_mode_enabled());
  QVERIFY(!ctrl.is_vim_mode_enabled());
  ctrl.set_vim_mode_enabled(true);
  QVERIFY(ctrl.is_vim_mode_enabled());
  QVERIFY(!ctrl.is_emacs_mode_enabled());

  // 3. Preferences -> Editing Keymap / Editing Mode combo reflects Emacs mode
  EditingSettingsPage page;
  auto* modeCombo = page.findChild<QComboBox*>(QStringLiteral("editingModeCombo"));
  auto* vimChk = page.findChild<QCheckBox*>(QStringLiteral("vimModeCheck"));
  QVERIFY(modeCombo != nullptr);
  QVERIFY(vimChk != nullptr);
  QVERIFY(page.emacsMode());
  QVERIFY(!page.vimMode());
  QVERIFY(!vimChk->isChecked());
  QCOMPARE(modeCombo->currentData().toString(), QStringLiteral("emacs"));
}

void EmacsModeTests::testMultiByteUtf8EmojiAndCrlfKillRingMath() {
  // Multi-byte UTF-8: 'α'(2B), '日'(3B), '🚀'(4B), '🔥'(4B) with Windows CRLF line endings.
  const std::string crlfUtf8 =
      "\xCE\xB1\xF0\x9F\x9A\x80" "x\r\n"          // line 0: "α🚀x\r\n" (2 + 4 + 1 = 7 content bytes, +2 CRLF)
      "\xE6\x97\xA5\xE6\x9C\xAC\xF0\x9F\x94\xA5\r\n"  // line 1: "日本🔥\r\n" (3 + 3 + 4 = 10 content bytes, +2 CRLF)
      "end";
  BufferEngine engine(crlfUtf8);
  EditorViewport vp(&engine);
  EditorController ctrl(&vp);
  ctrl.set_emacs_mode_enabled(true);
  engine.set_cursor(0);

  // C-f steps by complete UTF-8 codepoints (2B -> 6B -> 7B), never landing mid-codepoint.
  QVERIFY(sendKey(ctrl, Qt::Key_F, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{2});
  QVERIFY(sendKey(ctrl, Qt::Key_F, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{6});
  QVERIFY(sendKey(ctrl, Qt::Key_F, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{7});
  QVERIFY(sendKey(ctrl, Qt::Key_B, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{6});
  QVERIFY(sendKey(ctrl, Qt::Key_B, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{2});

  // C-Space + C-f marks the 4-byte emoji '🚀', C-w kills exact 4 bytes, C-y restores it.
  QVERIFY(sendKey(ctrl, Qt::Key_Space, Qt::ControlModifier));
  QVERIFY(sendKey(ctrl, Qt::Key_F, Qt::ControlModifier));
  QVERIFY(sendKey(ctrl, Qt::Key_W, Qt::ControlModifier));
  QCOMPARE(ctrl.emacs_handler().kill_ring().front(), std::string("\xF0\x9F\x9A\x80"));
  QCOMPARE(engine.line_text(0), std::string("\xCE\xB1" "x"));
  QVERIFY(sendKey(ctrl, Qt::Key_Y, Qt::ControlModifier));
  QCOMPARE(engine.line_text(0), std::string("\xCE\xB1\xF0\x9F\x9A\x80" "x"));

  // C-a + C-k + C-k on CRLF line 0 kills content, then kills full CRLF newline without stranding '\r'.
  QVERIFY(sendKey(ctrl, Qt::Key_A, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{0});
  QVERIFY(sendKey(ctrl, Qt::Key_K, Qt::ControlModifier));
  QCOMPARE(ctrl.emacs_handler().kill_ring().front(), std::string("\xCE\xB1\xF0\x9F\x9A\x80" "x"));
  QVERIFY(sendKey(ctrl, Qt::Key_K, Qt::ControlModifier));
  QCOMPARE(ctrl.emacs_handler().kill_ring().front(), std::string("\xCE\xB1\xF0\x9F\x9A\x80" "x\r\n"));
  QCOMPARE(engine.line_text(0), std::string("\xE6\x97\xA5\xE6\x9C\xAC\xF0\x9F\x94\xA5"));

  // C-e lands at content_end_byte (10, before \r\n), C-n moves to "end", C-y yanks killed UTF-8 CRLF cleanly.
  QVERIFY(sendKey(ctrl, Qt::Key_E, Qt::ControlModifier));
  QCOMPARE(engine.selections().primary().active_byte, size_t{10});
  QVERIFY(sendKey(ctrl, Qt::Key_N, Qt::ControlModifier));
  QCOMPARE(engine.offset_to_point(engine.selections().primary().active_byte).line, size_t{1});
  QVERIFY(sendKey(ctrl, Qt::Key_Y, Qt::ControlModifier));
  QVERIFY(engine.text().find("\xCE\xB1\xF0\x9F\x9A\x80" "x\r\n") != std::string::npos);
}

void EmacsModeTests::testEditorViewportImeCompositionCancelAndCommit() {
  const std::string original = "int rank = 0;\nreturn rank;\n";
  BufferEngine engine(original);
  EditorViewport vp(&engine);
  vp.resize(640, 320);
  EditorController ctrl(&vp);
  engine.set_cursor(4);  // right before "rank"
  const size_t initialUndoDepth = engine.history().undo_depth();

  // 1. IME preedit start -> update -> cancellation (empty preedit & empty commit) must leave PieceTable untouched.
  {
    QInputMethodEvent preeditStart(QStringLiteral("か"), {});
    QCoreApplication::sendEvent(vp.viewport(), &preeditStart);
    QInputMethodEvent preeditUpdate(QStringLiteral("かん"), {});
    QCoreApplication::sendEvent(vp.viewport(), &preeditUpdate);
    QInputMethodEvent preeditCancel(QString(), {});
    QCoreApplication::sendEvent(vp.viewport(), &preeditCancel);
  }
  QCOMPARE(engine.text(), original);
  QCOMPARE(engine.history().undo_depth(), initialUndoDepth);
  QCOMPARE(engine.selections().primary().active_byte, size_t{4});

  // 2. IME commit inserts valid multi-byte UTF-8 cleanly and supports undo back to exact original text.
  {
    QInputMethodEvent commitEv;
    commitEv.setCommitString(QString::fromUtf8("\xE6\x97\xA5\xE6\x9C\xAC\xF0\x9F\x9A\x80_"));
    QCoreApplication::sendEvent(vp.viewport(), &commitEv);
  }
  QCOMPARE(engine.text(), std::string("int \xE6\x97\xA5\xE6\x9C\xAC\xF0\x9F\x9A\x80_rank = 0;\nreturn rank;\n"));
  QVERIFY(engine.undo());
  QCOMPARE(engine.text(), original);

  // 3. Read-only mode must ignore IME commit without mutating PieceTable.
  ctrl.set_read_only(true);
  {
    QInputMethodEvent roCommit;
    roCommit.setCommitString(QStringLiteral("BLOCKED"));
    QCoreApplication::sendEvent(vp.viewport(), &roCommit);
  }
  QCOMPARE(engine.text(), original);
}

void EmacsModeTests::testEditorTabManagerSplitsRapidOpenCloseTeardown() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  QStringList paths;
  for (int i = 0; i < 6; ++i) {
    const QString p = tmpDir.filePath(QStringLiteral("kernel_%1.cpp").arg(i));
    QFile f(p);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(QStringLiteral("int kernel_%1() { return %1; }\n").arg(i).toUtf8());
    paths.append(p);
  }

  gridlock::ui::EditorTabManager tabMgr;
  tabMgr.resize(1024, 600);
  tabMgr.setUnsavedPromptHandler([](const QString&) { return QMessageBox::Discard; });
  tabMgr.show();
  QApplication::processEvents();

  QVector<QPointer<SourceCodeView>> trackedViews;

  // Rapidly open tabs, open copies in horizontal & vertical splits, move tabs across panes, and close/re-split.
  for (int round = 0; round < 3; ++round) {
    for (const QString& p : paths) {
      if (SourceCodeView* v = tabMgr.openFile(p)) trackedViews.append(v);
    }
    QCOMPARE(tabMgr.primaryTabWidget()->count(), paths.size());

    // Slim font-metric editor tabs and positive top viewport inset above line 1.
    if (round == 0) {
      QApplication::processEvents();
      QTabBar* bar = tabMgr.primaryTabWidget()->tabBar();
      QVERIFY(bar != nullptr);
      const int uiFmH = QFontMetrics(gridlock::core::ThemeManager::uiFont()).height();
      const int tabH = bar->tabRect(0).height();
      QVERIFY2(tabH >= uiFmH + 4 && tabH <= uiFmH + 18,
               qPrintable(QStringLiteral("Expected slim font-metric tab height near %1+8, got %2")
                              .arg(uiFmH)
                              .arg(tabH)));
      auto* curView = tabMgr.currentSourceCodeView();
      QVERIFY(curView != nullptr && curView->editorViewport() != nullptr);
      QVERIFY2(curView->editorViewport()->top_padding_px() >= 6.0,
               "EditorViewport top inset must be positive for top-line breathing room");
    }

    SourceCodeView* splitV = tabMgr.openFileInSplit(paths[1], Qt::Horizontal);
    QVERIFY(splitV != nullptr);
    trackedViews.append(splitV);
    QVERIFY(tabMgr.isSplitActive());
    QCOMPARE(tabMgr.splitOrientation(), Qt::Horizontal);

    SourceCodeView* copyV = tabMgr.openTabCopyInSplit(tabMgr.primaryTabWidget(), 0, Qt::Vertical);
    QVERIFY(copyV != nullptr);
    trackedViews.append(copyV);
    QCOMPARE(tabMgr.splitOrientation(), Qt::Vertical);
    QVERIFY(tabMgr.secondaryTabWidget()->count() >= 2);

    QVERIFY(tabMgr.moveTabToOtherSplit(tabMgr.primaryTabWidget(), 0));
    QVERIFY(tabMgr.closeTabInPane(tabMgr.secondaryTabWidget(), 0));
    QVERIFY(tabMgr.closeTabInPane(tabMgr.primaryTabWidget(), 0));

    tabMgr.closeSplit();
    QVERIFY(!tabMgr.isSplitActive());
    QCOMPARE(tabMgr.secondaryTabWidget()->count(), 0);

    // Re-split via splitEditor() and clearAllTabs() cleanly.
    tabMgr.splitEditor(Qt::Horizontal);
    QVERIFY(tabMgr.isSplitActive());
    tabMgr.clearAllTabs();
    QApplication::processEvents();
    QVERIFY(!tabMgr.isSplitActive());
    QCOMPARE(tabMgr.primaryTabWidget()->count(), 0);
    QCOMPARE(tabMgr.secondaryTabWidget()->count(), 0);
    QVERIFY(tabMgr.currentSourceCodeView() == nullptr);
  }

  // Every previously created SourceCodeView must have been cleanly destroyed (no leaks or dangling pointers).
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QApplication::processEvents();
  for (const auto& ptr : trackedViews) {
    QVERIFY2(ptr.isNull(), "Leaked or uncollected SourceCodeView after rapid split teardown");
  }
}

}  // namespace

QTEST_MAIN(EmacsModeTests)
#include "test_emacs_mode.moc"
