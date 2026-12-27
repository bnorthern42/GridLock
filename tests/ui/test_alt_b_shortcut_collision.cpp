/**
 * @file test_alt_b_shortcut_collision.cpp
 * @brief Headless Red-Green TDD tests verifying resolution of the Alt+B shortcut collision:
 *        debug.toggle_breakpoint -> F9, git.toggle_blame -> Alt+B (editor-scoped, no auto-repeat),
 *        single-fire F9 dispatch, non-editor QLineEdit isolation, and dynamic Git menu shortcut sync.
 */

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

namespace {

class ShortcutFilterHarness : public QObject {
 public:
  explicit ShortcutFilterHarness(QObject* parent = nullptr) : QObject(parent) {}

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event && event->type() == QEvent::KeyPress) {
      auto* ke = static_cast<QKeyEvent*>(event);
      if (gridlock::core::ShortcutManager::instance().handleKeyPress(watched, ke)) {
        return true;
      }
    }
    return QObject::eventFilter(watched, event);
  }
};

}  // namespace

class TestAltBShortcutCollision : public QObject {
  Q_OBJECT

 private slots:
  void testDefaultBindingsDistinctAndNoChordDuplicates() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    QObject host;
    gridlock::core::ShortcutManager::HostHooks hooks;
    hooks.hostObject = &host;
    auto& sm = gridlock::core::ShortcutManager::instance();
    sm.initialize(std::move(hooks));

    const QKeySequence bpSeq = sm.shortcutForAction(QStringLiteral("debug.toggle_breakpoint"));
    const QKeySequence blameSeq = sm.shortcutForAction(QStringLiteral("git.toggle_blame"));
    QCOMPARE(bpSeq, QKeySequence(Qt::Key_F9));
    QCOMPARE(blameSeq, QKeySequence(Qt::ALT | Qt::Key_B));
    QVERIFY(bpSeq != blameSeq);

    QSet<QString> seenChordSeqs;
    for (const auto& b : sm.registeredBindings()) {
      if (b.isMenuAction || b.defaultShortcut.isEmpty()) continue;
      const QString norm = b.defaultShortcut.toString(QKeySequence::PortableText);
      QVERIFY2(!seenChordSeqs.contains(norm),
               qPrintable(QStringLiteral("Duplicate default chord shortcut '%1' on action '%2'")
                              .arg(norm, b.id)));
      seenChordSeqs.insert(norm);
    }
  }

  void testAltBTogglesGitBlameOnceAndF9TogglesBreakpointOnce() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    gridlock::ui::SourceCodeView view;
    view.setPlainText(QStringLiteral("int main() {\n  return 0;\n}\n"));
    view.show();
    QApplication::processEvents();

    QWidget* focusTarget = view.editorViewport() && view.editorViewport()->viewport()
                               ? view.editorViewport()->viewport()
                               : static_cast<QWidget*>(&view);
    focusTarget->setFocus();
    QApplication::processEvents();

    int bpCalls = 0;
    int blameCalls = 0;

    gridlock::core::ShortcutManager::HostHooks hooks;
    hooks.hostObject = &view;
    hooks.toggleBreakpoint = [&]() { ++bpCalls; };
    hooks.editorToggleBreakpoint = hooks.toggleBreakpoint;
    hooks.toggleGitBlame = [&]() {
      ++blameCalls;
      view.toggleGitBlameGutter();
    };
    auto& sm = gridlock::core::ShortcutManager::instance();
    sm.initialize(std::move(hooks));

    ShortcutFilterHarness harness(&view);
    focusTarget->installEventFilter(&harness);
    view.installEventFilter(&harness);

    QVERIFY(!view.isGitBlameGutterVisible());

    // 1. Alt+B toggles Git Blame ON exactly once; breakpoint hook fires 0 times.
    {
      QKeyEvent altB(QEvent::KeyPress, Qt::Key_B, Qt::AltModifier);
      QApplication::sendEvent(focusTarget, &altB);
    }
    QVERIFY(view.isGitBlameGutterVisible());
    QCOMPARE(blameCalls, 1);
    QCOMPARE(bpCalls, 0);

    // 2. Auto-repeat Alt+B does not flicker Git Blame state.
    {
      QKeyEvent altBRepeat(QEvent::KeyPress, Qt::Key_B, Qt::AltModifier, QString(), true);
      QApplication::sendEvent(focusTarget, &altBRepeat);
    }
    QVERIFY(view.isGitBlameGutterVisible());
    QCOMPARE(blameCalls, 1);
    QCOMPARE(bpCalls, 0);

    // 3. Second Alt+B toggles Git Blame OFF cleanly.
    {
      QKeyEvent altB2(QEvent::KeyPress, Qt::Key_B, Qt::AltModifier);
      QApplication::sendEvent(focusTarget, &altB2);
    }
    QVERIFY(!view.isGitBlameGutterVisible());
    QCOMPARE(blameCalls, 2);
    QCOMPARE(bpCalls, 0);

    // 4. F9 (ShortcutOverride + KeyPress) toggles breakpoint exactly once; Git Blame unchanged.
    {
      QKeyEvent overrideEv(QEvent::ShortcutOverride, Qt::Key_F9, Qt::NoModifier);
      QApplication::sendEvent(focusTarget, &overrideEv);
      QKeyEvent f9Press(QEvent::KeyPress, Qt::Key_F9, Qt::NoModifier);
      QApplication::sendEvent(focusTarget, &f9Press);
    }
    QCOMPARE(bpCalls, 1);
    QCOMPARE(blameCalls, 2);
    QVERIFY(!view.isGitBlameGutterVisible());

    // 5. Auto-repeat F9 does not double-toggle breakpoint.
    {
      QKeyEvent f9Repeat(QEvent::KeyPress, Qt::Key_F9, Qt::NoModifier, QString(), true);
      QApplication::sendEvent(focusTarget, &f9Repeat);
    }
    QCOMPARE(bpCalls, 1);

    // 6. Alt+B directed at a non-editor QLineEdit (or modal/child dialog input) does not trigger
    //    Git Blame or breakpoint toggle.
    QDialog unrelatedDlg;
    QLineEdit lineEdit(&unrelatedDlg);
    lineEdit.installEventFilter(&harness);
    {
      QKeyEvent lineEditAltB(QEvent::KeyPress, Qt::Key_B, Qt::AltModifier);
      QVERIFY(!sm.handleKeyPress(&lineEdit, &lineEditAltB));
    }
    QCOMPARE(blameCalls, 2);
    QCOMPARE(bpCalls, 1);
  }

  void testGitMenuBlameShortcutSyncsDynamicallyWithShortcutManager() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    gridlock::ui::SourceCodeView view;
    view.resize(640, 400);
    view.setPlainText(QStringLiteral("int x = 1;\n"));
    view.show();
    QApplication::processEvents();

    gridlock::core::ShortcutManager::HostHooks hooks;
    hooks.hostObject = &view;
    auto& sm = gridlock::core::ShortcutManager::instance();
    sm.initialize(std::move(hooks));

    auto fetchBlameShortcut = [&]() -> QKeySequence {
      std::unique_ptr<QMenu> menu(view.createEditorContextMenuAt(QPoint(view.width() / 2, 24)));
      if (!menu) return QKeySequence(QStringLiteral("ERROR_NO_MENU"));
      if (auto* blameAct = menu->findChild<QAction*>(QStringLiteral("actionGitShowBlame"))) {
        return blameAct->shortcut();
      }
      return QKeySequence(QStringLiteral("ERROR_NO_ACTION"));
    };

    // Default: Alt+B
    QCOMPARE(fetchBlameShortcut(), QKeySequence(Qt::ALT | Qt::Key_B));

    // Remapped: Ctrl+Alt+B
    QVERIFY(sm.setShortcutForAction(QStringLiteral("git.toggle_blame"),
                                    QKeySequence(QStringLiteral("Ctrl+Alt+B")), false));
    QCOMPARE(fetchBlameShortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+B")));

    // Unbound: empty shortcut (omitted cleanly)
    QVERIFY(sm.setShortcutForAction(QStringLiteral("git.toggle_blame"), QKeySequence(), false));
    QVERIFY(fetchBlameShortcut().isEmpty());

    sm.resetAllToDefaults(false);
    QCOMPARE(fetchBlameShortcut(), QKeySequence(Qt::ALT | Qt::Key_B));
  }
};

QTEST_MAIN(TestAltBShortcutCollision)
#include "test_alt_b_shortcut_collision.moc"
