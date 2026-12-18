/**
 * @file test_emacs_mode.cpp
 * @brief Headless unit tests for Emacs editing mode: movement chords, mark/region,
 *        kill ring (C-k append, C-w, M-w, C-y, M-y), C-g cancellation, What-Key C-x chords,
 *        and mutual exclusivity with Vim mode.
 */

#include "core/editor/BufferEngine.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/dialogs/preferences/EditingBehaviorPages.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/input/KeyChordDispatcher.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QKeyEvent>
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
  void testMutualExclusivityWithVimMode();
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

}  // namespace

QTEST_MAIN(EmacsModeTests)
#include "test_emacs_mode.moc"
