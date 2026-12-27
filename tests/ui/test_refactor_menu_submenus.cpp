/**
 * @file test_refactor_menu_submenus.cpp
 * @brief Headless UI tests verifying RefactorMenuBuilder category submenus,
 *        invariants across real language providers, LSP+AST dedup, custom plugin
 *        categories, and submenu shortcut activation before menu open.
 */

#include <QAction>
#include <QApplication>
#include <QKeySequence>
#include <QMenu>
#include <QShortcutEvent>
#include <QStringList>
#include <QTemporaryDir>
#include <QWidget>
#include <QtTest/QtTest>

#include <algorithm>
#include <memory>
#include <vector>

#include "core/managers/ConfigManager.hpp"
#include "core/refactor/ILanguageRefactorProvider.hpp"
#include "core/refactor/RefactorRegistry.hpp"
#include "core/refactor/languages/BuiltinRefactorProviders.hpp"
#include "core/refactor/languages/ScopedRefactorAction.hpp"
#include "ui/views/editor/EditorRefactorController.hpp"
#include "ui/views/editor/RefactorMenuBuilder.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::core::refactor;
using namespace gridlock::ui;

namespace {

int countDirectNonSeparatorItems(const QMenu& menu) {
  int count = 0;
  for (QAction* act : menu.actions()) {
    if (act && !act->isSeparator()) ++count;
  }
  return count;
}

void verifyMenuInvariants(const QMenu& menu, int maxTopLevel, bool allowFlat) {
  const int topCount = countDirectNonSeparatorItems(menu);
  QVERIFY2(topCount <= maxTopLevel,
           qPrintable(QStringLiteral("Top-level item count %1 exceeded cap %2")
                          .arg(topCount)
                          .arg(maxTopLevel)));
  const int depth = RefactorMenuBuilder::measureMaxNestingDepth(&menu);
  QVERIFY2(depth <= 1,
           qPrintable(QStringLiteral("Menu nesting depth %1 exceeded max 1").arg(depth)));
  if (!allowFlat) {
    QCOMPARE(depth, 1);
  }
  for (QAction* act : menu.actions()) {
    if (!act || act->isSeparator()) continue;
    if (QMenu* sub = act->menu()) {
      const int childCount = countDirectNonSeparatorItems(*sub);
      QVERIFY2(childCount >= 2,
               qPrintable(QStringLiteral("Submenu '%1' has invalid child count %2 (must be >= 2)")
                              .arg(sub->title())
                              .arg(childCount)));
      QVERIFY2(!sub->objectName().isEmpty(),
               qPrintable(QStringLiteral("Submenu '%1' missing objectName").arg(sub->title())));
    }
  }
}

QString serializeMenuStructure(const QMenu& menu) {
  QStringList parts;
  for (QAction* act : menu.actions()) {
    if (!act || act->isSeparator()) continue;
    if (QMenu* sub = act->menu()) {
      QStringList children;
      for (QAction* subAct : sub->actions()) {
        if (subAct && !subAct->isSeparator()) children.push_back(subAct->objectName());
      }
      parts.push_back(sub->objectName() + QLatin1Char('[') + children.join(QLatin1Char(',')) +
                      QLatin1Char(']'));
    } else {
      parts.push_back(act->objectName());
    }
  }
  return parts.join(QLatin1Char('|'));
}

class CustomPluginCategoryProvider final : public ILanguageRefactorProvider {
 public:
  CustomPluginCategoryProvider() {
    auto makeAction = [](QString id, QString title, QString cat) {
      ActionDescriptor desc;
      desc.id = std::move(id);
      desc.title = std::move(title);
      desc.category = std::move(cat);
      return std::make_shared<ScopedRefactorAction>(
          std::move(desc), QString(),
          [](const RefactorContext&) { return Availability{AvailabilityState::Available, {}}; },
          [](std::string_view, const RefactorContext&, const ActionArguments&, std::stop_token)
              -> PlanResult { return RefactorPlan{}; });
    };
    m_actions.push_back(makeAction(QStringLiteral("plug.vec_unroll"),
                                   QStringLiteral("Unroll Vector Loop"),
                                   QStringLiteral("Vectorize")));
    m_actions.push_back(makeAction(QStringLiteral("plug.vec_align"),
                                   QStringLiteral("Align SIMD Buffers"),
                                   QStringLiteral("Vectorize")));
    m_actions.push_back(makeAction(QStringLiteral("plug.ext_1"),
                                   QStringLiteral("Extract Kernel"),
                                   QStringLiteral("Extract")));
    m_actions.push_back(makeAction(QStringLiteral("plug.ext_2"),
                                   QStringLiteral("Extract Tile"),
                                   QStringLiteral("Extract")));
  }

  QString languageId() const override { return QStringLiteral("toyvec"); }
  QStringList supportedExtensions() const override { return {QStringLiteral(".toyvec")}; }
  std::span<const std::shared_ptr<const IRefactorAction>> actions() const override {
    return m_actions;
  }

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace

class TestRefactorMenuSubmenus : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(m_cfgDir.path());
  }

  void testSmallMenuStaysFlat() {
    QVector<RefactorMenuItem> items;
    for (int i = 0; i < 6; ++i) {
      RefactorMenuItem it;
      it.id = QStringLiteral("act.%1").arg(i);
      it.title = QStringLiteral("Action %1").arg(i);
      it.category = (i < 3) ? QStringLiteral("Extract") : QStringLiteral("Convert");
      it.objectName = QStringLiteral("refactorAction_small_%1").arg(i);
      items.push_back(it);
    }

    QMenu menu;
    const RefactorMenuBuildStats stats = RefactorMenuBuilder::buildMenu(&menu, items);
    QVERIFY(stats.keptFlat);
    QCOMPARE(stats.submenuCount, 0);
    QCOMPARE(stats.maxNestingDepth, 0);
    QCOMPARE(stats.totalRenderedActions, 6);
    QCOMPARE(countDirectNonSeparatorItems(menu), 6);
  }

  void testLargeMenuGroupsDeterministicallyWithInvariants() {
    auto makeItem = [](QString id, QString title, QString cat, bool primary = false,
                       int pOrder = 100) {
      RefactorMenuItem it;
      it.id = std::move(id);
      it.title = std::move(title);
      it.category = std::move(cat);
      it.objectName = QStringLiteral("refactorAction_") + it.id;
      it.isPrimary = primary;
      it.primaryOrder = pOrder;
      return it;
    };

    QVector<RefactorMenuItem> items = {
        makeItem(QStringLiteral("p.rename"), QStringLiteral("Rename Symbol..."), QStringLiteral("Rename"), true, 1),
        makeItem(QStringLiteral("p.codeact"), QStringLiteral("Code Actions..."), QStringLiteral("LSP"), true, 2),
        makeItem(QStringLiteral("ext.fn"), QStringLiteral("Extract Function..."), QStringLiteral("Extract")),
        makeItem(QStringLiteral("ext.var"), QStringLiteral("Extract Variable..."), QStringLiteral("Extraction")),
        makeItem(QStringLiteral("ext.const"), QStringLiteral("Extract Constant..."), QStringLiteral("Extract")),
        makeItem(QStringLiteral("inl.var"), QStringLiteral("Inline Variable"), QStringLiteral("Inline")),
        makeItem(QStringLiteral("inl.fn"), QStringLiteral("Inline Function"), QStringLiteral("Inlining")),
        makeItem(QStringLiteral("conv.if"), QStringLiteral("Invert If"), QStringLiteral("Convert")),
        makeItem(QStringLiteral("conv.match"), QStringLiteral("Convert If to Match"), QStringLiteral("Transform")),
        makeItem(QStringLiteral("conv.ret"), QStringLiteral("Toggle Explicit Return"), QStringLiteral("Convert")),
        makeItem(QStringLiteral("gen.ctor"), QStringLiteral("Generate Constructor..."), QStringLiteral("Code Generation")),
        makeItem(QStringLiteral("gen.cmp"), QStringLiteral("Generate Comparison..."), QStringLiteral("Generate")),
        makeItem(QStringLiteral("imp.org"), QStringLiteral("Organize Imports"), QStringLiteral("Imports")),
        makeItem(QStringLiteral("imp.inc"), QStringLiteral("Sort Includes"), QStringLiteral("Includes")),
        makeItem(QStringLiteral("plug.a"), QStringLiteral("Plugin Transform A"), QStringLiteral("My Plugin Tools")),
        makeItem(QStringLiteral("plug.b"), QStringLiteral("Plugin Transform B"), QStringLiteral("My Plugin Tools")),
        makeItem(QStringLiteral("single.sig"), QStringLiteral("Change Signature..."), QStringLiteral("Signature")),
        makeItem(QStringLiteral("single.move"), QStringLiteral("Move to File..."), QStringLiteral("Move")),
        makeItem(QStringLiteral("single.src"), QStringLiteral("Toggle Comment"), QStringLiteral("Source")),
        makeItem(QStringLiteral("single.misc"), QStringLiteral("Miscellaneous Cleanup"), QStringLiteral("Other")),
    };

    QMenu menuA;
    const RefactorMenuBuildStats statsA = RefactorMenuBuilder::buildMenu(&menuA, items);
    QVERIFY(!statsA.keptFlat);
    QCOMPARE(statsA.totalRenderedActions, 20);
    verifyMenuInvariants(menuA, RefactorMenuOptions::kDefaultMaxTopLevelItems, false);
    QCOMPARE(RefactorMenuBuilder::collectLeafActions(&menuA).size(), 20);
    QVERIFY(menuA.findChild<QMenu*>(QStringLiteral("refactorSubmenuExtract")) != nullptr);
    QVERIFY(menuA.findChild<QMenu*>(QStringLiteral("refactorSubmenuInline")) != nullptr);
    QVERIFY(menuA.findChild<QMenu*>(QStringLiteral("refactorSubmenuConvert")) != nullptr);
    QVERIFY(menuA.findChild<QMenu*>(QStringLiteral("refactorSubmenuGenerate")) != nullptr);
    QVERIFY(menuA.findChild<QMenu*>(QStringLiteral("refactorSubmenuImportsOrganize")) != nullptr);
    QVERIFY(menuA.findChild<QMenu*>(QStringLiteral("refactorSubmenuCustom_My_Plugin_Tools")) != nullptr);

    // Scramble input order and verify output layout is 100% deterministic.
    QVector<RefactorMenuItem> scrambled = items;
    std::reverse(scrambled.begin(), scrambled.end());
    std::rotate(scrambled.begin(), scrambled.begin() + 7, scrambled.end());
    QMenu menuB;
    (void)RefactorMenuBuilder::buildMenu(&menuB, scrambled);
    QCOMPARE(serializeMenuStructure(menuB), serializeMenuStructure(menuA));
  }

  void testRealLanguagesGroupUnderTopLevelCapAndTrigger() {
    struct LangCase {
      QString filePath;
      QString source;
      bool expectGrouped;
      int minExpectedLeaves;
    };

    const QVector<LangCase> cases = {
        {QStringLiteral("/tmp/sample.f90"), QStringLiteral("program p\n  integer :: x\nend program p\n"), false, 7},
        {QStringLiteral("/tmp/sample.c"), QStringLiteral("int f(int a) {\n  return a + 1;\n}\n"), true, 9},
        {QStringLiteral("/tmp/sample.cpp"), QStringLiteral("struct S { int x; };\nint f() { return 1; }\n"), true, 12},
        {QStringLiteral("/tmp/sample.nasm"), QStringLiteral("section .text\nfoo:\n  mov rax, 1\n  ret\n"), true, 20},
        {QStringLiteral("/tmp/sample.zig"), QStringLiteral("pub fn main() void {\n  const x = 1;\n}\n"), true, 25},
        {QStringLiteral("/tmp/sample.odin"), QStringLiteral("package main\nmain :: proc() {\n  x := 1\n}\n"), true, 25},
        {QStringLiteral("/tmp/sample.rs"), QStringLiteral("fn main() {\n  let x = 1;\n}\n"), true, 28},
    };

    SourceCodeView view;
    view.resize(720, 320);

    for (const LangCase& c : cases) {
      view.setCurrentFile(c.filePath);
      view.setSourceCode(c.source);
      view.setSelectionRange(1, 0, 2, 10);

      QMenu menu;
      EditorRefactorController::populateRefactorMenu(&menu, &view);
      verifyMenuInvariants(menu, RefactorMenuOptions::kDefaultMaxTopLevelItems, !c.expectGrouped);
      const QVector<QAction*> leaves = RefactorMenuBuilder::collectLeafActions(&menu);
      QVERIFY2(leaves.size() >= c.minExpectedLeaves,
               qPrintable(QStringLiteral("%1 had only %2 leaf actions (expected >= %3)")
                              .arg(c.filePath)
                              .arg(leaves.size())
                              .arg(c.minExpectedLeaves)));
      QVERIFY2(RefactorMenuBuilder::findActionRecursive(&menu, u"refactorAction_lsp_rename") != nullptr,
               qPrintable(c.filePath + QStringLiteral(" missing Rename")));
      QVERIFY2(RefactorMenuBuilder::findActionRecursive(
                   &menu, u"refactorAction_refactor.toggle_line_comment") != nullptr,
               qPrintable(c.filePath + QStringLiteral(" missing Toggle Line Comment")));
    }

    // Trigger a grouped submenu action on Rust (Toggle Line Comment inside Source & Comments)
    // and confirm it executes cleanly and undoes cleanly.
    view.setCurrentFile(QStringLiteral("/tmp/trigger_test.rs"));
    view.setSourceCode(QStringLiteral("let a = 1;\nlet b = 2;\n"));
    view.setSelectionRange(1, 0, 2, 10);
    QMenu rustMenu;
    EditorRefactorController::populateRefactorMenu(&rustMenu, &view);
    QAction* toggleLine = RefactorMenuBuilder::findActionRecursive(
        &rustMenu, u"refactorAction_refactor.toggle_line_comment");
    QVERIFY(toggleLine != nullptr);
    QVERIFY(toggleLine->isEnabled());
    toggleLine->trigger();
    QCOMPARE(view.toPlainText(), QStringLiteral("// let a = 1;\n// let b = 2;\n"));
    view.undo();
    QCOMPARE(view.toPlainText(), QStringLiteral("let a = 1;\nlet b = 2;\n"));
  }

  void testCanonicalDedupAndPluginCategoryLifecycle() {
    // 1. Enabled LSP action supersedes AST action sharing the same canonicalIntent.
    QVector<RefactorMenuItem> dedupItems;
    RefactorMenuItem astRename;
    astRename.id = QStringLiteral("refactor.rename_local");
    astRename.title = QStringLiteral("Rename Symbol (AST)...");
    astRename.category = QStringLiteral("Rename");
    astRename.canonicalIntent = QStringLiteral("rename");
    astRename.objectName = QStringLiteral("refactorAction_ast_rename");
    astRename.enabled = true;
    astRename.isLsp = false;
    dedupItems.push_back(astRename);

    RefactorMenuItem lspRename;
    lspRename.id = QStringLiteral("lsp.rename");
    lspRename.title = QStringLiteral("[LSP] Rename Symbol...");
    lspRename.category = QStringLiteral("Rename");
    lspRename.canonicalIntent = QStringLiteral("rename");
    lspRename.objectName = QStringLiteral("refactorAction_lsp_rename");
    lspRename.enabled = true;
    lspRename.isLsp = true;
    dedupItems.push_back(lspRename);

    QMenu onlineMenu;
    (void)RefactorMenuBuilder::buildMenu(&onlineMenu, dedupItems);
    QVERIFY(RefactorMenuBuilder::findActionRecursive(&onlineMenu, u"refactorAction_lsp_rename") != nullptr);
    QVERIFY(RefactorMenuBuilder::findActionRecursive(&onlineMenu, u"refactorAction_ast_rename") == nullptr);

    // When LSP is offline (disabled), the AST action remains visible and usable.
    dedupItems[1].enabled = false;
    QMenu offlineMenu;
    (void)RefactorMenuBuilder::buildMenu(&offlineMenu, dedupItems);
    QVERIFY(RefactorMenuBuilder::findActionRecursive(&offlineMenu, u"refactorAction_lsp_rename") != nullptr);
    QVERIFY(RefactorMenuBuilder::findActionRecursive(&offlineMenu, u"refactorAction_ast_rename") != nullptr);

    // 2. Custom plugin category appears as its own submenu and vanishes on unregister.
    RefactorRegistry reg;
    QVERIFY(reg.registerProvider(std::make_unique<CustomPluginCategoryProvider>()));

    SourceCodeView view;
    view.setCurrentFile(QStringLiteral("/tmp/kernel.toyvec"));
    view.setSourceCode(QStringLiteral("vec4 a = b + c;\n"));
    QMenu withPlugin;
    EditorRefactorController::populateRefactorMenu(&withPlugin, &view, nullptr, nullptr, &reg);
    QVERIFY(withPlugin.findChild<QMenu*>(QStringLiteral("refactorSubmenuCustom_Vectorize")) != nullptr);
    QVERIFY(RefactorMenuBuilder::findActionRecursive(&withPlugin, u"refactorAction_plug.vec_unroll") != nullptr);

    QVERIFY(reg.unregisterProvider(QStringLiteral("toyvec")));
    QMenu withoutPlugin;
    EditorRefactorController::populateRefactorMenu(&withoutPlugin, &view, nullptr, nullptr, &reg);
    QVERIFY(withoutPlugin.findChild<QMenu*>(QStringLiteral("refactorSubmenuCustom_Vectorize")) == nullptr);
  }

  void testSubmenuShortcutTriggersBeforeOpeningSubmenu() {
    QWidget host;
    host.resize(300, 200);

    bool triggered = false;
    const QKeySequence testSeq(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_E);

    QVector<RefactorMenuItem> items;
    for (int i = 0; i < 10; ++i) {
      RefactorMenuItem it;
      it.id = QStringLiteral("ext.%1").arg(i);
      it.title = QStringLiteral("Extract Variant %1").arg(i);
      it.category = (i < 5) ? QStringLiteral("Extract") : QStringLiteral("Convert");
      it.objectName = QStringLiteral("refactorAction_ext_%1").arg(i);
      if (i == 2) {
        it.shortcut = testSeq;
        it.onTrigger = [&triggered]() { triggered = true; };
      }
      items.push_back(it);
    }

    QMenu menu(&host);
    RefactorMenuOptions opts;
    opts.shortcutHost = &host;
    const RefactorMenuBuildStats stats = RefactorMenuBuilder::buildMenu(&menu, items, opts);
    QCOMPARE(stats.maxNestingDepth, 1);

    QAction* targetAct = RefactorMenuBuilder::findActionRecursive(&menu, u"refactorAction_ext_2");
    QVERIFY(targetAct != nullptr);
    // Confirm the action is registered on host so its shortcut activates without opening the submenu.
    QVERIFY(host.actions().contains(targetAct));

    QShortcutEvent ev(testSeq, 0);
    QApplication::sendEvent(targetAct, &ev);
    QVERIFY2(triggered, "Submenu action shortcut failed to trigger before opening submenu");
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestRefactorMenuSubmenus)
#include "test_refactor_menu_submenus.moc"
