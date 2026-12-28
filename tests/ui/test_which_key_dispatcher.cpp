/**
 * @file test_which_key_dispatcher.cpp
 * @brief Headless UI runtime tests for KeySequenceDispatcher & WhichKeyPopup:
 *        single-instance unification, modifier-only leader release state machine,
 *        Emacs Ctrl+K/A/Y exemption & explicit override, deep drill-down, Backspace/Esc/Enter,
 *        fast-typist popup suppression, timeout & focus-loss policies, visual toggles,
 *        text-input safety, and dark/light screenshot verification.
 */

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QWidget>
#include <QtTest/QtTest>

#include "ScopedEnvGuard.hpp"
#include "core/keybindings/KeyBindingManager.hpp"
#include "core/keybindings/KeyStroke.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/input/KeySequenceDispatcher.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/WhichKeyPopup.hpp"

using namespace gridlock::core;
using namespace gridlock::core::keybindings;
using namespace gridlock::core::managers;
using namespace gridlock::ui;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

KeyBindingNode makeAction(const QString& actionId,
                          const QString& label,
                          const QString& desc = QString(),
                          const QString& ctx = QStringLiteral("Global")) {
  KeyBindingNode n;
  n.type = KeyBindingNodeType::Action;
  n.actionId = actionId;
  n.displayName = label;
  n.description = desc;
  n.context = ctx;
  n.enabled = true;
  return n;
}

KeyBindingTrie buildRichMainLeaderTrie() {
  KeyBindingTrie t;
  t.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt")), KeyBindingNodeType::Leader,
                 QStringLiteral("Main Leader"));
  t.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> f")), KeyBindingNodeType::Category,
                 QStringLiteral("File"));
  t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> f -> o")),
                   makeAction(QStringLiteral("file.open"), QStringLiteral("Open File"), QStringLiteral("Open source file")));
  t.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> d")), KeyBindingNodeType::Category,
                 QStringLiteral("Debugging"));
  t.ensurePrefix(parseKeySequence(QStringLiteral("Ctrl+Alt -> d -> b")), KeyBindingNodeType::Category,
                 QStringLiteral("Breakpoints"));
  t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> d -> b -> t")),
                   makeAction(QStringLiteral("debug.breakpoint.toggle"), QStringLiteral("Toggle Breakpoint"),
                              QStringLiteral("Toggle breakpoint at current line")));
  t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> d -> b -> c")),
                   makeAction(QStringLiteral("debug.breakpoint.clear"), QStringLiteral("Clear All")));
  t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> d -> r")),
                   makeAction(QStringLiteral("debug.run"), QStringLiteral("Run"), QStringLiteral("Launch target")));
  t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> q")),
                   makeAction(QStringLiteral("application.quit"), QStringLiteral("Quit"), QStringLiteral("Exit GridLock")));
  return t;
}

void triggerCtrlAltCleanRelease(KeySequenceDispatcher& disp, QWidget* target) {
  QKeyEvent pressCtrl(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
  QKeyEvent pressAlt(QEvent::KeyPress, Qt::Key_Alt, Qt::ControlModifier | Qt::AltModifier);
  QKeyEvent relAlt(QEvent::KeyRelease, Qt::Key_Alt, Qt::ControlModifier);
  QKeyEvent relCtrl(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
  disp.processKeyEvent(&pressCtrl, target);
  disp.processKeyEvent(&pressAlt, target);
  disp.processKeyEvent(&relAlt, target);
  disp.processKeyEvent(&relCtrl, target);
}

}  // namespace

class TestWhichKeyDispatcher : public QObject {
  Q_OBJECT

 private:
  QTemporaryDir m_cfgDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgEnv;

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    m_cfgEnv = std::make_unique<ScopedEnvGuard>("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    ConfigManager::s_configDirOverride() = m_cfgDir.path();
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  }

  void cleanupTestCase() {
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    ConfigManager::s_configDirOverride().clear();
    m_cfgEnv.reset();
  }

  void testSingleDispatcherAndSinglePopupOnMainWindow() {
    MainWindow mw;
    auto dispatchers = mw.findChildren<KeySequenceDispatcher*>();
    QCOMPARE(dispatchers.size(), 1);
    QVERIFY(mw.keySequenceDispatcher() == dispatchers.first());
    QVERIFY(mw.keyChordDispatcher() == mw.keySequenceDispatcher());

    auto popups = mw.findChildren<WhichKeyPopup*>();
    QCOMPARE(popups.size(), 1);
    QCOMPARE(popups.first()->objectName(), QStringLiteral("whichKeyPopup"));
    QVERIFY(!popups.first()->accessibleName().isEmpty());
    QVERIFY(popups.first()->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));
  }

  void testModifierOnlyLeaderPrecisionAndDisableToggle() {
    QWidget host;
    host.resize(800, 600);
    host.show();

    KeyBindingManager mgr;
    mgr.setTrie(buildRichMainLeaderTrie());
    WhichKeyPreferences prefs = mgr.preferences();
    prefs.popupDelayMs = 40;
    mgr.setPreferences(prefs);

    KeySequenceDispatcher disp(nullptr, &host, &mgr);
    disp.setStandaloneHost(&host);

    // 1. Clean Ctrl + Alt press/release arms Ctrl+Alt leader mode and opens popup after delay
    triggerCtrlAltCleanRelease(disp, &host);
    QVERIFY(disp.hasPendingPrefix());
    QCOMPARE(formatKeySequencePortable(disp.pendingSequence()), QStringLiteral("Ctrl+Alt"));
    QTRY_VERIFY_WITH_TIMEOUT(disp.whichKeyPopup()->isVisible(), 400);
    disp.resetSequenceState(false);

    // 2. Ctrl + Alt + X cancels modifier-only candidate and lets Ctrl+Alt+X pass through!
    {
      QKeyEvent pCtrl(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
      QKeyEvent pAlt(QEvent::KeyPress, Qt::Key_Alt, Qt::ControlModifier | Qt::AltModifier);
      QKeyEvent pX(QEvent::KeyPress, Qt::Key_X, Qt::ControlModifier | Qt::AltModifier, QStringLiteral("x"));
      QKeyEvent rX(QEvent::KeyRelease, Qt::Key_X, Qt::ControlModifier | Qt::AltModifier);
      QKeyEvent rAlt(QEvent::KeyRelease, Qt::Key_Alt, Qt::ControlModifier);
      QKeyEvent rCtrl(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
      QVERIFY(!disp.processKeyEvent(&pCtrl, &host));
      QVERIFY(!disp.processKeyEvent(&pAlt, &host));
      QVERIFY(!disp.processKeyEvent(&pX, &host));  // Not bound -> passed through!
      QVERIFY(!disp.processKeyEvent(&rX, &host));
      QVERIFY(!disp.processKeyEvent(&rAlt, &host));
      QVERIFY(!disp.processKeyEvent(&rCtrl, &host));
      QVERIFY(!disp.hasPendingPrefix());
      QVERIFY(!disp.whichKeyPopup()->isVisible());
    }

    // 3. With allow_modifier_only_leaders = false, clean release does nothing
    prefs.allowModifierOnlyLeaders = false;
    mgr.setPreferences(prefs);
    triggerCtrlAltCleanRelease(disp, &host);
    QVERIFY(!disp.hasPendingPrefix());
    QVERIFY(!disp.whichKeyPopup()->isVisible());
  }

  void testEmacsCtrlKCtrlACtrlYExemptionAndExplicitOverride() {
    SourceCodeView editor;
    editor.resize(640, 400);
    editor.setSourceCode(QStringLiteral("hello world\nsecond line\n"));
    editor.setCursorByteOffset(5);  // right after "hello"
    editor.setEmacsModeEnabled(true);
    editor.show();

    KeyBindingManager mgr;
    KeyBindingTrie t;
    t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+K -> Ctrl+C")),
                     makeAction(QStringLiteral("code.comment_selection"), QStringLiteral("Comment Selection")));
    t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+A -> b")),
                     makeAction(QStringLiteral("global.ab"), QStringLiteral("Global AB")));
    t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Y")),
                     makeAction(QStringLiteral("global.redo"), QStringLiteral("Global Redo")));
    mgr.setTrie(t);

    QStringList executed;
    KeySequenceDispatcher disp(nullptr, &editor, &mgr);
    disp.setStandaloneEditor(&editor);
    disp.setActionExecutor([&](const QString& id, const QString&) {
      executed << id;
      return true;
    });

    // 1. In Emacs mode, global Ctrl+K, Ctrl+A, and Ctrl+Y are NOT swallowed by dispatcher!
    QKeyEvent ctrlK(QEvent::KeyPress, Qt::Key_K, Qt::ControlModifier);
    QKeyEvent ctrlA(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier);
    QKeyEvent ctrlY(QEvent::KeyPress, Qt::Key_Y, Qt::ControlModifier);
    QVERIFY(!disp.processKeyEvent(&ctrlK, editor.editorViewport()));
    QVERIFY(!disp.hasPendingPrefix());
    QVERIFY(!disp.whichKeyPopup()->isVisible());
    QVERIFY(!disp.processKeyEvent(&ctrlA, editor.editorViewport()));
    QVERIFY(!disp.hasPendingPrefix());
    QVERIFY(!disp.processKeyEvent(&ctrlY, editor.editorViewport()));
    QVERIFY(executed.isEmpty());

    // Confirm EmacsInputHandler actually executes Ctrl+K (kill-to-end-of-line) cleanly on the editor
    QApplication::sendEvent(editor.editorViewport(), &ctrlK);
    QCOMPARE(editor.toPlainText(), QStringLiteral("hello\nsecond line\n"));

    // 2. Outside Emacs mode, global Ctrl+K -> Ctrl+C fires normally!
    editor.setEmacsModeEnabled(false);
    QKeyEvent ctrlK2(QEvent::KeyPress, Qt::Key_K, Qt::ControlModifier);
    QKeyEvent ctrlC2(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
    QVERIFY(disp.processKeyEvent(&ctrlK2, editor.editorViewport()));
    QVERIFY(disp.hasPendingPrefix());
    QVERIFY(disp.processKeyEvent(&ctrlC2, editor.editorViewport()));
    QVERIFY(!disp.hasPendingPrefix());
    QCOMPARE(executed, QStringList({QStringLiteral("code.comment_selection")}));

    // 3. Explicit Editor Emacs-scoped user override for Ctrl+K wins over the default exemption!
    editor.setEmacsModeEnabled(true);
    executed.clear();
    t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+K -> e")),
                     makeAction(QStringLiteral("user.emacs_k_override"), QStringLiteral("Emacs K Override"),
                                {}, QStringLiteral("Editor Emacs")));
    mgr.setTrie(t);

    QKeyEvent ctrlK3(QEvent::KeyPress, Qt::Key_K, Qt::ControlModifier);
    QKeyEvent keyE(QEvent::KeyPress, Qt::Key_E, Qt::NoModifier, QStringLiteral("e"));
    QVERIFY(disp.processKeyEvent(&ctrlK3, editor.editorViewport()));
    QVERIFY(disp.hasPendingPrefix());
    QVERIFY(disp.processKeyEvent(&keyE, editor.editorViewport()));
    QCOMPARE(executed, QStringList({QStringLiteral("user.emacs_k_override")}));
  }

  void testDeepDrillDownBackspaceEscAndInPlacePopupUpdate() {
    QWidget host;
    host.resize(1280, 720);
    host.show();

    KeyBindingManager mgr;
    mgr.setTrie(buildRichMainLeaderTrie());
    WhichKeyPreferences prefs = mgr.preferences();
    prefs.popupDelayMs = 30;
    mgr.setPreferences(prefs);

    QStringList executed;
    KeySequenceDispatcher disp(nullptr, &host, &mgr);
    disp.setStandaloneHost(&host);
    disp.setActionExecutor([&](const QString& id, const QString&) {
      executed << id;
      return true;
    });

    WhichKeyPopup* const popupPtr = disp.whichKeyPopup();
    QVERIFY(popupPtr != nullptr);

    // 1. Trigger Ctrl+Alt -> popup reveals Main Leader children
    triggerCtrlAltCleanRelease(disp, &host);
    QTRY_VERIFY_WITH_TIMEOUT(popupPtr->isVisible(), 400);
    QCOMPARE(popupPtr->currentSequenceText(), QStringLiteral("Ctrl+Alt"));
    QCOMPARE(popupPtr->breadcrumbText(), QStringLiteral("Main Leader"));
    bool sawDebugCat = false;
    bool sawQuitAct = false;
    for (const auto& e : popupPtr->displayedEntries()) {
      if (e.isCategory && e.label == QStringLiteral("+ Debugging")) sawDebugCat = true;
      if (!e.isCategory && e.label == QStringLiteral("Quit")) sawQuitAct = true;
    }
    QVERIFY(sawDebugCat && sawQuitAct);

    // 2. Press 'd' -> SAME popup instance updates in-place to Debugging
    QKeyEvent keyD(QEvent::KeyPress, Qt::Key_D, Qt::NoModifier, QStringLiteral("d"));
    QVERIFY(disp.processKeyEvent(&keyD, &host));
    QVERIFY(disp.whichKeyPopup() == popupPtr);
    QVERIFY(popupPtr->isVisible());
    QCOMPARE(popupPtr->currentSequenceText(), QStringLiteral("Ctrl+Alt -> d"));
    QCOMPARE(popupPtr->breadcrumbText(), QStringLiteral("Main Leader -> Debugging"));

    // 3. Press Backspace -> steps up cleanly to Main Leader
    QKeyEvent keyBksp(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
    QVERIFY(disp.processKeyEvent(&keyBksp, &host));
    QVERIFY(popupPtr->isVisible());
    QCOMPARE(popupPtr->currentSequenceText(), QStringLiteral("Ctrl+Alt"));
    QCOMPARE(popupPtr->breadcrumbText(), QStringLiteral("Main Leader"));

    // 4. Drill into d -> b -> t -> executes debug.breakpoint.toggle ONCE and hides popup!
    QKeyEvent keyD2(QEvent::KeyPress, Qt::Key_D, Qt::NoModifier, QStringLiteral("d"));
    QKeyEvent keyB(QEvent::KeyPress, Qt::Key_B, Qt::NoModifier, QStringLiteral("b"));
    QKeyEvent keyT(QEvent::KeyPress, Qt::Key_T, Qt::NoModifier, QStringLiteral("t"));
    QVERIFY(disp.processKeyEvent(&keyD2, &host));
    QVERIFY(disp.processKeyEvent(&keyB, &host));
    QVERIFY(disp.processKeyEvent(&keyT, &host));
    QCOMPARE(executed, QStringList({QStringLiteral("debug.breakpoint.toggle")}));
    QVERIFY(!disp.hasPendingPrefix());
    QVERIFY(!popupPtr->isVisible());

    // 5. Esc cancels cleanly and hides popup
    triggerCtrlAltCleanRelease(disp, &host);
    QTRY_VERIFY_WITH_TIMEOUT(popupPtr->isVisible(), 400);
    QKeyEvent keyEsc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QVERIFY(disp.processKeyEvent(&keyEsc, &host));
    QVERIFY(!disp.hasPendingPrefix());
    QVERIFY(!popupPtr->isVisible());
  }

  void testFastTypistTimeoutAmbiguousPoliciesAndFocusLoss() {
    QWidget host;
    host.resize(800, 600);
    host.show();

    KeyBindingManager mgr;
    KeyBindingTrie t = buildRichMainLeaderTrie();
    // Create an Ambiguous node at Ctrl+Alt -> a (both executable AND has child Ctrl+Alt -> a -> z)
    t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> a")),
                     makeAction(QStringLiteral("ambig.parent"), QStringLiteral("Ambig Parent")));
    t.insertSequence(parseKeySequence(QStringLiteral("Ctrl+Alt -> a -> z")),
                     makeAction(QStringLiteral("ambig.child"), QStringLiteral("Ambig Child")));
    mgr.setTrie(t);

    WhichKeyPreferences prefs = mgr.preferences();
    prefs.popupDelayMs = 400;
    prefs.sequenceTimeoutMs = 120;
    prefs.allowInfiniteTimeout = false;
    mgr.setPreferences(prefs);

    QStringList executed;
    int shownCount = 0;
    KeySequenceDispatcher disp(nullptr, &host, &mgr);
    disp.setStandaloneHost(&host);
    disp.setActionExecutor([&](const QString& id, const QString&) {
      executed << id;
      return true;
    });
    connect(&disp, &KeySequenceDispatcher::whichKeyShown, this, [&]() { ++shownCount; });

    // 1. Fast typist completes Ctrl+Alt -> q well before 400ms popupDelayMs -> popup NEVER flashes!
    triggerCtrlAltCleanRelease(disp, &host);
    QKeyEvent keyQ(QEvent::KeyPress, Qt::Key_Q, Qt::NoModifier, QStringLiteral("q"));
    QVERIFY(disp.processKeyEvent(&keyQ, &host));
    QCOMPARE(executed, QStringList({QStringLiteral("application.quit")}));
    QCOMPARE(shownCount, 0);
    QVERIFY(!disp.whichKeyPopup()->isVisible());

    // 2. Timeout cancels when allowInfiniteTimeout == false
    triggerCtrlAltCleanRelease(disp, &host);
    QVERIFY(disp.hasPendingPrefix());
    QTRY_VERIFY_WITH_TIMEOUT(!disp.hasPendingPrefix(), 400);

    // 3. Infinite timeout keeps sequence alive past sequenceTimeoutMs
    prefs.allowInfiniteTimeout = true;
    mgr.setPreferences(prefs);
    triggerCtrlAltCleanRelease(disp, &host);
    QTest::qWait(180);
    QVERIFY(disp.hasPendingPrefix());
    disp.resetSequenceState(false);

    // 4. Ambiguous ExecuteOnTimeout fires ambig.parent on timeout
    executed.clear();
    prefs.allowInfiniteTimeout = false;
    prefs.sequenceTimeoutMs = 100;
    prefs.ambiguousPrefixPolicy = AmbiguousPrefixPolicy::ExecuteOnTimeout;
    mgr.setPreferences(prefs);
    triggerCtrlAltCleanRelease(disp, &host);
    QKeyEvent keyA(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
    QVERIFY(disp.processKeyEvent(&keyA, &host));
    QTRY_COMPARE_WITH_TIMEOUT(executed, QStringList({QStringLiteral("ambig.parent")}), 400);

    // 5. Ambiguous ExecuteOnEnter fires ambig.parent immediately on Enter
    executed.clear();
    prefs.sequenceTimeoutMs = 2000;
    prefs.ambiguousPrefixPolicy = AmbiguousPrefixPolicy::ExecuteOnEnter;
    mgr.setPreferences(prefs);
    triggerCtrlAltCleanRelease(disp, &host);
    QVERIFY(disp.processKeyEvent(&keyA, &host));
    QKeyEvent keyEnter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QVERIFY(disp.processKeyEvent(&keyEnter, &host));
    QCOMPARE(executed, QStringList({QStringLiteral("ambig.parent")}));

    // 6. Focus loss cancels when cancelOnFocusLoss == true, keeps alive when false
    prefs.cancelOnFocusLoss = true;
    mgr.setPreferences(prefs);
    triggerCtrlAltCleanRelease(disp, &host);
    QVERIFY(disp.hasPendingPrefix());
    QEvent deact(QEvent::WindowDeactivate);
    QApplication::sendEvent(&host, &deact);
    QVERIFY(!disp.hasPendingPrefix());

    prefs.cancelOnFocusLoss = false;
    mgr.setPreferences(prefs);
    triggerCtrlAltCleanRelease(disp, &host);
    QApplication::sendEvent(&host, &deact);
    QVERIFY(disp.hasPendingPrefix());
    disp.resetSequenceState(false);
  }

  void testVisualTogglesTextInputSafetyAndPauseGuard() {
    QWidget host;
    host.resize(1280, 720);
    auto* lineEdit = new QLineEdit(&host);
    lineEdit->setGeometry(20, 20, 300, 32);
    host.show();

    KeyBindingManager mgr;
    KeyBindingTrie t = buildRichMainLeaderTrie();
    t.insertSequence(parseKeySequence(QStringLiteral("g -> g")),
                     makeAction(QStringLiteral("nav.top"), QStringLiteral("Go Top")));
    t.insertSequence(parseKeySequence(QStringLiteral("Space -> Space -> f")),
                     makeAction(QStringLiteral("file.quick_open"), QStringLiteral("Quick Open")));
    mgr.setTrie(t);

    WhichKeyPreferences prefs = mgr.preferences();
    prefs.popupDelayMs = 0;
    prefs.showCategoryIndicators = false;
    prefs.showActionDescriptions = false;
    prefs.showCurrentKeySequence = false;
    prefs.showBreadcrumbs = false;
    mgr.setPreferences(prefs);

    KeySequenceDispatcher disp(nullptr, &host, &mgr);
    disp.setStandaloneHost(&host);

    // 1. Visual toggles reflected live in WhichKeyPopup
    triggerCtrlAltCleanRelease(disp, &host);
    QVERIFY(disp.whichKeyPopup()->isVisible());
    QVERIFY(disp.whichKeyPopup()->currentSequenceText().isEmpty());
    QVERIFY(disp.whichKeyPopup()->breadcrumbText().isEmpty());
    for (const auto& e : disp.whichKeyPopup()->displayedEntries()) {
      QVERIFY(!e.label.startsWith(QStringLiteral("+ ")));
      QVERIFY(e.description.isEmpty());
    }
    disp.resetSequenceState(false);

    // enable_which_key = false -> sequence works invisibly without ever showing popup
    prefs.enableWhichKey = false;
    mgr.setPreferences(prefs);
    triggerCtrlAltCleanRelease(disp, &host);
    QVERIFY(disp.hasPendingPrefix());
    QVERIFY(!disp.whichKeyPopup()->isVisible());
    disp.resetSequenceState(false);

    // 2. Typing "gg" or "  f" in QLineEdit NEVER triggers G -> G or Space -> Space -> F!
    prefs.enableWhichKey = true;
    mgr.setPreferences(prefs);
    lineEdit->setFocus();
    QTest::keyClicks(lineEdit, QStringLiteral("gg"));
    QCOMPARE(lineEdit->text(), QStringLiteral("gg"));
    QVERIFY(!disp.hasPendingPrefix());
    lineEdit->clear();
    QTest::keyClicks(lineEdit, QStringLiteral("  f"));
    QCOMPARE(lineEdit->text(), QStringLiteral("  f"));
    QVERIFY(!disp.hasPendingPrefix());

    // 3. Paused dispatcher lets keys pass through untouched
    disp.setPaused(true);
    triggerCtrlAltCleanRelease(disp, &host);
    QVERIFY(!disp.hasPendingPrefix());
    disp.setPaused(false);

    // 4. Optional offscreen dark/light screenshot verification of WhichKeyPopup
    const QString capDir = qEnvironmentVariable("GRIDLOCK_CAPTURE_732_DIR").trimmed();
    if (!capDir.isEmpty()) {
      QDir().mkpath(capDir);
      prefs.showCategoryIndicators = true;
      prefs.showActionDescriptions = true;
      prefs.showCurrentKeySequence = true;
      prefs.showBreadcrumbs = true;
      prefs.popupDelayMs = 0;
      mgr.setPreferences(prefs);
      for (const auto& pair : QList<QPair<QString, QString>>{
               {QStringLiteral("gridlock_slate"), QStringLiteral("dark")},
               {QStringLiteral("one_light"), QStringLiteral("light")}}) {
        ThemeManager::instance().applyTheme(pair.first, false);
        triggerCtrlAltCleanRelease(disp, &host);
        QApplication::processEvents();
        QVERIFY(disp.whichKeyPopup()->isVisible());
        QVERIFY(disp.whichKeyPopup()->grab().save(
            QDir(capDir).filePath(QStringLiteral("gl_732_whichkey_%1.png").arg(pair.second))));
        disp.resetSequenceState(false);
      }
      ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    }
  }
};

QTEST_MAIN(TestWhichKeyDispatcher)
#include "test_which_key_dispatcher.moc"
