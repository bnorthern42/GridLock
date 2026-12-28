/**
 * @file test_org_mode_actions.cpp
 * @brief Headless tests for Prompt 735 interactive Org-mode editing actions, UTF-8 table alignment,
 *        safe link activation, context menu gating, atomic undo, and command registration.
 */

#include <QAction>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/keybindings/KeyBindingManager.hpp"
#include "core/keybindings/KeyBindingTrie.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/org/OrgActions.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/input/KeySequenceDispatcher.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core::org;
using namespace gridlock::core::keybindings;
using gridlock::core::ConfigManager;
using gridlock::core::ShortcutManager;
using gridlock::ui::KeySequenceDispatcher;
using gridlock::ui::SourceCodeView;

class TestOrgModeActions : public QObject {
  Q_OBJECT

 private slots:
  void testTodoCyclingDefaultAndCustomWorkflow();
  void testCheckboxToggleAndProgressCookies();
  void testPipeTableAlignmentUtf8AndFormulasUntouched();
  void testLinkClassificationAndSecurityBlocks();
  void testEditorContextMenuAndAtomicSingleStepUndo();
  void testEditorSafeLinksAndHeadingNavigation();
  void testShortcutRegistryAndDispatcherIntegration();
};

void TestOrgModeActions::testTodoCyclingDefaultAndCustomWorkflow() {
  // Default workflow: none -> TODO -> DONE -> none, and backward none -> DONE -> TODO -> none.
  auto lines = splitOrgLines("* Plan release\nbody\n");
  auto plan = cycleTodoAtLine(lines, 0, true);
  QVERIFY(plan.changed);
  applyOrgEditPlanToLines(lines, plan);
  QCOMPARE(QString::fromStdString(lines[0]), QStringLiteral("* TODO Plan release"));

  plan = cycleTodoAtLine(lines, 0, true);
  QVERIFY(plan.changed);
  applyOrgEditPlanToLines(lines, plan);
  QCOMPARE(QString::fromStdString(lines[0]), QStringLiteral("* DONE Plan release"));

  plan = cycleTodoAtLine(lines, 0, true);
  QVERIFY(plan.changed);
  applyOrgEditPlanToLines(lines, plan);
  QCOMPARE(QString::fromStdString(lines[0]), QStringLiteral("* Plan release"));

  plan = cycleTodoAtLine(lines, 0, false);
  QVERIFY(plan.changed);
  applyOrgEditPlanToLines(lines, plan);
  QCOMPARE(QString::fromStdString(lines[0]), QStringLiteral("* DONE Plan release"));

  // Custom #+TODO workflow with (k) fast-access keys, priority [#A], and :tags:.
  auto custom = splitOrgLines(
      "#+TODO: BACKLOG(b) WIP(w) | DONE(d) CANCELLED(c)\n"
      "*** [#A] Optimize MPI halo :mpi:perf:\n"
      "#+begin_src org\n"
      "* Fake heading inside src block\n"
      "#+end_src\n");

  const QStringList expectedStates = {
      QStringLiteral("*** BACKLOG [#A] Optimize MPI halo :mpi:perf:"),
      QStringLiteral("*** WIP [#A] Optimize MPI halo :mpi:perf:"),
      QStringLiteral("*** DONE [#A] Optimize MPI halo :mpi:perf:"),
      QStringLiteral("*** CANCELLED [#A] Optimize MPI halo :mpi:perf:"),
      QStringLiteral("*** [#A] Optimize MPI halo :mpi:perf:"),
  };
  for (const QString& exp : expectedStates) {
    auto p = cycleTodoAtLine(custom, 1, true);
    QVERIFY(p.changed);
    applyOrgEditPlanToLines(custom, p);
    QCOMPARE(QString::fromStdString(custom[1]), exp);
  }

  // Heading-like line inside #+begin_src must not be mutated.
  const auto ignored = cycleTodoAtLine(custom, 3, true);
  QVERIFY(!ignored.changed);
}

void TestOrgModeActions::testCheckboxToggleAndProgressCookies() {
  auto lines = splitOrgLines(
      "* Sprint Checklist [1/3] [33%]\n"
      "- [X] Done item\n"
      "- [ ] Middle item\n"
      "- [ ] Last item\n"
      "#+begin_src markdown\n"
      "- [ ] Code block item\n"
      "#+end_src\n");

  // Toggle line 2 ("- [ ] Middle item") -> [X], heading becomes [2/3] [67%].
  auto plan = toggleCheckboxAtLine(lines, 2);
  QVERIFY(plan.changed);
  applyOrgEditPlanToLines(lines, plan);
  QCOMPARE(QString::fromStdString(lines[2]), QStringLiteral("- [X] Middle item"));
  QCOMPARE(QString::fromStdString(lines[0]), QStringLiteral("* Sprint Checklist [2/3] [67%]"));

  // Checkbox inside #+begin_src must be ignored.
  const auto blocked = toggleCheckboxAtLine(lines, 5);
  QVERIFY(!blocked.changed);

  // Nested checkbox hierarchy: parent transitions [-] -> [X] -> [-] and updates both parent & heading.
  auto nested = splitOrgLines(
      "* Build [0/1] [0%]\n"
      "- [-] Compiler setup [1/2] [50%]\n"
      "  - [X] Install GCC\n"
      "  - [ ] Install Clang\n");

  plan = toggleCheckboxAtLine(nested, 3);
  QVERIFY(plan.changed);
  applyOrgEditPlanToLines(nested, plan);
  QCOMPARE(QString::fromStdString(nested[3]), QStringLiteral("  - [X] Install Clang"));
  QCOMPARE(QString::fromStdString(nested[1]), QStringLiteral("- [X] Compiler setup [2/2] [100%]"));
  QCOMPARE(QString::fromStdString(nested[0]), QStringLiteral("* Build [1/1] [100%]"));

  // Toggle back: [X] -> [ ], parent returns to [-], [1/2] [50%], heading returns to [0/1] [0%].
  plan = toggleCheckboxAtLine(nested, 3);
  QVERIFY(plan.changed);
  applyOrgEditPlanToLines(nested, plan);
  QCOMPARE(QString::fromStdString(nested[3]), QStringLiteral("  - [ ] Install Clang"));
  QCOMPARE(QString::fromStdString(nested[1]), QStringLiteral("- [-] Compiler setup [1/2] [50%]"));
  QCOMPARE(QString::fromStdString(nested[0]), QStringLiteral("* Build [0/1] [0%]"));
}

void TestOrgModeActions::testPipeTableAlignmentUtf8AndFormulasUntouched() {
  QCOMPARE(utf8DisplayWidth("caf\xC3\xA9"), size_t{4});
  QCOMPARE(utf8DisplayWidth("a\\|b"), size_t{4});

  auto lines = splitOrgLines(
      "  | Name | Score | Note |\n"
      "  |---+---|\n"
      "  | caf\xC3\xA9 | 10 |\n"
      "  | Alpha\\|Beta | 100 | ok |\n"
      "  #+TBLFM: $2=$2*2\n"
      "#+begin_src text\n"
      "| not | a | table |\n"
      "#+end_src\n");

  const auto plan = alignPipeTableAtLine(lines, 2);
  QVERIFY(plan.changed);
  applyOrgEditPlanToLines(lines, plan);

  QCOMPARE(QString::fromStdString(lines[0]), QStringLiteral("  | Name        | Score | Note |"));
  QCOMPARE(QString::fromStdString(lines[1]), QStringLiteral("  |-------------+-------+------|"));
  QCOMPARE(QString::fromStdString(lines[2]), QStringLiteral("  | caf\u00e9        | 10    |      |"));
  QCOMPARE(QString::fromStdString(lines[3]), QStringLiteral("  | Alpha\\|Beta | 100   | ok   |"));
  // Formula line immediately below table must stay byte-for-byte untouched.
  QCOMPARE(QString::fromStdString(lines[4]), QStringLiteral("  #+TBLFM: $2=$2*2"));

  // Pipe line inside #+begin_src must not be aligned.
  const auto inBlock = alignPipeTableAtLine(lines, 6);
  QVERIFY(!inBlock.changed);
}

void TestOrgModeActions::testLinkClassificationAndSecurityBlocks() {
  const auto hLink = classifyOrgLinkAtColumn("See [[*Target Heading][Jump]] now", 10);
  QCOMPARE(hLink.kind, OrgLinkKind::InternalHeading);
  QCOMPARE(QString::fromStdString(hLink.target), QStringLiteral("Target Heading"));

  const auto idLink = classifyOrgLinkAtColumn("Ref [[#sec-intro]] end", 8);
  QCOMPARE(idLink.kind, OrgLinkKind::CustomId);
  QCOMPARE(QString::fromStdString(idLink.target), QStringLiteral("sec-intro"));

  const auto fileLink = classifyOrgLinkAtColumn("Open [[file:notes.org::42][Notes]]", 12);
  QCOMPARE(fileLink.kind, OrgLinkKind::LocalFile);
  QCOMPARE(QString::fromStdString(fileLink.target), QStringLiteral("notes.org"));
  QCOMPARE(fileLink.optionalLineNumber, 42);

  const auto webLink = classifyOrgLinkAtColumn("Visit [[https://example.org/docs][Docs]]", 12);
  QCOMPARE(webLink.kind, OrgLinkKind::WebHttp);
  QCOMPARE(QString::fromStdString(webLink.target), QStringLiteral("https://example.org/docs"));

  const auto shellLink = classifyOrgLinkAtColumn("Bad [[shell:rm -rf /]]", 8);
  QCOMPARE(shellLink.kind, OrgLinkKind::BlockedShell);

  const auto elispLink = classifyOrgLinkAtColumn("Bad [[elisp:(shell-command \"id\")]]", 8);
  QCOMPARE(elispLink.kind, OrgLinkKind::BlockedElisp);

  const auto jsLink = classifyOrgLinkAtColumn("Bad [[javascript:alert(1)]]", 8);
  QCOMPARE(jsLink.kind, OrgLinkKind::BlockedUnsafe);

  const auto fileUri = classifyOrgLinkAtColumn("Bad [[file:///etc/passwd]]", 8);
  QCOMPARE(fileUri.kind, OrgLinkKind::BlockedUnsafe);
}

void TestOrgModeActions::testEditorContextMenuAndAtomicSingleStepUndo() {
  QTemporaryDir cfgDir;
  QVERIFY(cfgDir.isValid());
  gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

  SourceCodeView orgView;
  orgView.resize(640, 480);
  orgView.setLanguageMode(SourceCodeView::LanguageMode::Org);
  const QString initialDoc = QStringLiteral(
      "* Checklist [0/2] [0%]\n"
      "- [ ] First\n"
      "- [ ] Second\n"
      "\n"
      "| A | B |\n"
      "|---+---|\n"
      "| longcell | 1 |\n");
  orgView.setPlainText(initialDoc);
  QVERIFY(orgView.isOrgBuffer());

  // Context menu on Org buffer must expose editorContextOrgMenu with all 7 required actions.
  std::unique_ptr<QMenu> orgMenu(
      orgView.createEditorContextMenuAt(QPoint(orgView.lineNumberAreaWidth() + 24, 16)));
  QVERIFY(orgMenu != nullptr);
  QMenu* orgSub = orgMenu->findChild<QMenu*>(QStringLiteral("editorContextOrgMenu"));
  QVERIFY2(orgSub != nullptr, "Expected Org submenu in .org context menu");
  const QStringList expectedActionNames = {
      QStringLiteral("orgActionCycleTodo"),
      QStringLiteral("orgActionToggleCheckbox"),
      QStringLiteral("orgActionAlignTable"),
      QStringLiteral("orgActionOpenLink"),
      QStringLiteral("orgActionNextHeading"),
      QStringLiteral("orgActionPrevHeading"),
      QStringLiteral("orgActionToggleFold"),
  };
  for (const QString& objName : expectedActionNames) {
    QVERIFY2(orgSub->findChild<QAction*>(objName) != nullptr,
             qPrintable(QStringLiteral("Missing Org context menu action: ") + objName));
  }

  // Context menu on C++ buffer must NOT expose editorContextOrgMenu.
  SourceCodeView cppView;
  cppView.resize(640, 480);
  cppView.setLanguageMode(SourceCodeView::LanguageMode::Cpp);
  cppView.setPlainText(QStringLiteral("int main() { return 0; }\n"));
  QVERIFY(!cppView.isOrgBuffer());
  std::unique_ptr<QMenu> cppMenu(
      cppView.createEditorContextMenuAt(QPoint(cppView.lineNumberAreaWidth() + 24, 16)));
  QVERIFY(cppMenu != nullptr);
  QCOMPARE(cppMenu->findChild<QMenu*>(QStringLiteral("editorContextOrgMenu")), nullptr);

  // Checkbox toggle updates checkbox + heading cookies, and ONE single undo reverts everything!
  orgView.goToLine(2);
  QVERIFY(orgView.orgToggleCheckbox());
  QVERIFY(orgView.toPlainText().contains(QStringLiteral("* Checklist [1/2] [50%]\n- [X] First")));
  QVERIFY(orgView.bufferEngine().undo());
  QCOMPARE(orgView.toPlainText(), initialDoc);

  // Multi-row table alignment also reverts in ONE single undo step!
  orgView.goToLine(5);
  QVERIFY(orgView.orgAlignTable());
  QVERIFY(orgView.toPlainText().contains(QStringLiteral("| A        | B |")));
  QVERIFY(orgView.toPlainText().contains(QStringLiteral("|----------+---|")));
  QVERIFY(orgView.bufferEngine().undo());
  QCOMPARE(orgView.toPlainText(), initialDoc);
}

void TestOrgModeActions::testEditorSafeLinksAndHeadingNavigation() {
  QTemporaryDir rootDir;
  QVERIFY(rootDir.isValid());
  const QString wsPath = rootDir.filePath(QStringLiteral("ws"));
  QVERIFY(QDir().mkpath(wsPath));
  const QString outsidePath = rootDir.filePath(QStringLiteral("secret.txt"));
  {
    QFile outF(outsidePath);
    QVERIFY(outF.open(QIODevice::WriteOnly));
    outF.write("outside workspace\n");
  }
  const QString insidePath = QDir(wsPath).filePath(QStringLiteral("notes.org"));
  {
    QFile inF(insidePath);
    QVERIFY(inF.open(QIODevice::WriteOnly));
    inF.write("* Linked File\nhello\n");
  }
  const QString mainOrg = QDir(wsPath).filePath(QStringLiteral("index.org"));

  const QString prevWs = ConfigManager::instance().workspacePath();
  ConfigManager::instance().setWorkspace(wsPath);

  SourceCodeView view;
  view.setCurrentFile(mainOrg);
  view.setPlainText(QStringLiteral(
      "* Intro\n"
      "Jump [[*Target Section]] or [[#custom-id-1]]\n"
      "Local [[file:notes.org]] Escape [[file:../secret.txt]]\n"
      "Unsafe [[shell:echo nope]] and [[elisp:(message \"no\")]]\n"
      "* Target Section\n"
      "Body\n"
      "** Anchored\n"
      ":PROPERTIES:\n"
      ":CUSTOM_ID: custom-id-1\n"
      ":END:\n"
      "Details\n"));

  QSignalSpy statusSpy(&view, &SourceCodeView::timepointStatusMessage);
  QSignalSpy jumpSpy(&view, &SourceCodeView::definitionJumpRequested);

  // Internal heading jump.
  QVERIFY(view.orgOpenLinkAtPosition(2, 8));
  QCOMPARE(view.currentLineNumber(), 5);

  // Custom ID jump.
  QVERIFY(view.orgOpenLinkAtPosition(2, 32));
  QCOMPARE(view.currentLineNumber(), 7);

  // Safe local file link inside workspace emits definitionJumpRequested.
  QVERIFY(view.orgOpenLinkAtPosition(3, 10));
  QCOMPARE(jumpSpy.count(), 1);
  QCOMPARE(jumpSpy.first().at(0).toString(), QFileInfo(insidePath).canonicalFilePath());

  // Path traversal outside workspace must be blocked.
  QVERIFY(!view.orgOpenLinkAtPosition(3, 36));
  QCOMPARE(jumpSpy.count(), 1);
  QVERIFY(!statusSpy.isEmpty());
  QVERIFY(statusSpy.last().at(0).toString().contains(QStringLiteral("outside workspace")));

  // shell: and elisp: links must be strictly refused with the security notice.
  statusSpy.clear();
  QVERIFY(!view.orgOpenLinkAtPosition(4, 10));
  QCOMPARE(statusSpy.count(), 1);
  QCOMPARE(statusSpy.last().at(0).toString(), QString::fromUtf8(kOrgExecutionBlockedNotice));

  statusSpy.clear();
  QVERIFY(!view.orgOpenLinkAtPosition(4, 34));
  QCOMPARE(statusSpy.count(), 1);
  QCOMPARE(statusSpy.last().at(0).toString(), QString::fromUtf8(kOrgExecutionBlockedNotice));

  // Heading navigation & fold toggle.
  view.goToLine(1);
  QVERIFY(view.orgJumpHeading(true));
  QCOMPARE(view.currentLineNumber(), 5);
  QVERIFY(view.orgJumpHeading(true));
  QCOMPARE(view.currentLineNumber(), 7);
  QVERIFY(view.orgJumpHeading(false));
  QCOMPARE(view.currentLineNumber(), 5);

  view.refreshFoldRegions();
  QVERIFY(view.orgToggleFoldAtCursor());
  QVERIFY(view.isLineFolded(5));
  QVERIFY(view.orgToggleFoldAtCursor());
  QVERIFY(!view.isLineFolded(5));

  ConfigManager::instance().setWorkspace(prevWs);
}

void TestOrgModeActions::testShortcutRegistryAndDispatcherIntegration() {
  ShortcutManager::instance().initialize({});
  const auto allBindings = ShortcutManager::instance().registeredBindings();

  const QStringList requiredIds = {
      QStringLiteral("org.cycle_todo"),
      QStringLiteral("org.cycle_todo_backward"),
      QStringLiteral("org.toggle_checkbox"),
      QStringLiteral("org.align_table"),
      QStringLiteral("org.open_link"),
      QStringLiteral("org.next_heading"),
      QStringLiteral("org.prev_heading"),
      QStringLiteral("org.toggle_fold"),
  };

  for (const QString& id : requiredIds) {
    QVERIFY2(ShortcutManager::instance().hasAction(id), qPrintable(id));
    QVERIFY2(KeySequenceDispatcher::isBuiltinCommandHandled(id), qPrintable(id));
    bool found = false;
    for (const auto& b : allBindings) {
      if (b.id == id) {
        found = true;
        QCOMPARE(b.category, QStringLiteral("Org"));
        QCOMPARE(b.scope, QStringLiteral("Editor Org"));
        QVERIFY2(b.defaultShortcut.isEmpty(), "Org commands must not claim conflicting default keys");
        break;
      }
    }
    QVERIFY(found);
  }

  // Verify Editor Org context normalization & overlap semantics.
  QCOMPARE(KeyBindingTrie::normalizeContext(QStringLiteral("org")), QStringLiteral("Editor Org"));
  QVERIFY(KeyBindingTrie::contextsOverlap(QStringLiteral("Editor"), QStringLiteral("Editor Org")));
  QVERIFY(!KeyBindingTrie::contextsOverlap(QStringLiteral("Editor Emacs"), QStringLiteral("Editor Org")));
  QVERIFY(!KeyBindingTrie::contextsOverlap(QStringLiteral("Editor Normal"), QStringLiteral("Editor Org")));

  // Verify no shortcut conflicts exist in the default ShortcutManager table.
  for (const auto& b : allBindings) {
    if (b.currentShortcut.isEmpty()) continue;
    const auto matches = ShortcutManager::instance().bindingsForSequence(b.currentShortcut);
    int overlapping = 0;
    for (const auto& m : matches) {
      if (m.id != b.id && ShortcutManager::scopesOverlap(b.scope, m.scope)) ++overlapping;
    }
    QVERIFY2(overlapping == 0,
             qPrintable(QStringLiteral("Unexpected conflict for ") + b.id));
  }

  // Verify KeySequenceDispatcher dispatches org.cycle_todo on Org view only.
  KeyBindingManager mgr;
  KeyBindingTrie trie;
  KeyBindingNode node;
  node.type = KeyBindingNodeType::Action;
  node.displayName = QStringLiteral("Cycle TODO");
  node.actionId = QStringLiteral("org.cycle_todo");
  node.context = QStringLiteral("Editor Org");
  node.enabled = true;
  const KeySequence seq = parseKeySequence(QStringLiteral("Ctrl+Alt+T"));
  QVERIFY(!seq.empty());
  QVERIFY(trie.insertSequence(seq, node) != nullptr);
  mgr.setTrie(std::move(trie), false);

  SourceCodeView orgView;
  orgView.resize(640, 480);
  orgView.setLanguageMode(SourceCodeView::LanguageMode::Org);
  orgView.setPlainText(QStringLiteral("* Alpha\n"));
  orgView.goToLine(1);

  KeySequenceDispatcher dispatcher(nullptr, nullptr, &mgr);
  dispatcher.setStandaloneHost(&orgView);
  QKeyEvent press(QEvent::KeyPress, Qt::Key_T, Qt::ControlModifier | Qt::AltModifier);
  QVERIFY(dispatcher.processKeyEvent(&press, &orgView));
  QCOMPARE(orgView.toPlainText(), QStringLiteral("* TODO Alpha\n"));
}

QTEST_MAIN(TestOrgModeActions)
#include "test_org_mode_actions.moc"
