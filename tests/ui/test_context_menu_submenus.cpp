/**
 * @file test_context_menu_submenus.cpp
 * @brief Red-Green TDD headless UI tests enforcing depth-1 submenu hygiene (`<= 12` direct items,
 *        max depth `1`, zero empty/singleton submenus, zero dropped actions) for `SourceCodeView`,
 *        `VariablesDockWidget`, and `EditorTabManager` context menus.
 */

#include <QAbstractProxyModel>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QObject>
#include <QPixmap>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTreeView>
#include <QtTest/QtTest>
#include <memory>

#include "core/FileColorHighlightService.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using gridlock::ui::SourceCodeView;

namespace {

int directClickableCount(const QMenu* menu) {
  if (!menu) return 0;
  int count = 0;
  for (const QAction* act : menu->actions()) {
    if (act && !act->isSeparator()) ++count;
  }
  return count;
}

int maxSubmenuDepth(const QMenu* menu, int depth = 0) {
  if (!menu) return depth;
  int best = depth;
  for (const QAction* act : menu->actions()) {
    if (!act || act->isSeparator()) continue;
    if (const QMenu* sub = act->menu()) {
      best = (std::max)(best, maxSubmenuDepth(sub, depth + 1));
    }
  }
  return best;
}

QStringList collectLeafActionTexts(const QMenu* menu) {
  QStringList out;
  if (!menu) return out;
  for (const QAction* act : menu->actions()) {
    if (!act || act->isSeparator()) continue;
    if (const QMenu* sub = act->menu()) {
      out.append(collectLeafActionTexts(sub));
    } else {
      QString txt = act->text();
      txt.remove(QLatin1Char('&'));
      out.append(txt);
    }
  }
  return out;
}

void assertMenuHygiene(const QMenu* menu, const char* label, int maxDirect = 12) {
  QVERIFY2(menu != nullptr, label);
  const int direct = directClickableCount(menu);
  QVERIFY2(direct <= maxDirect,
           qPrintable(QStringLiteral("%1 has %2 direct items (expected <= %3)")
                          .arg(QString::fromUtf8(label))
                          .arg(direct)
                          .arg(maxDirect)));
  const int depth = maxSubmenuDepth(menu);
  QVERIFY2(depth <= 1,
           qPrintable(QStringLiteral("%1 has submenu depth %2 (expected <= 1)")
                          .arg(QString::fromUtf8(label))
                          .arg(depth)));
  for (const QAction* act : menu->actions()) {
    if (!act || act->isSeparator()) continue;
    if (const QMenu* sub = act->menu()) {
      const int subCount = directClickableCount(sub);
      QVERIFY2(subCount >= 2,
               qPrintable(QStringLiteral("%1 submenu '%2' has %3 item(s) (must be >= 2)")
                              .arg(QString::fromUtf8(label), sub->title())
                              .arg(subCount)));
    }
  }
}

bool containsSubstring(const QStringList& list, const QString& needle) {
  for (const QString& s : list) {
    if (s.contains(needle, Qt::CaseInsensitive)) return true;
  }
  return false;
}

}  // namespace

class TestContextMenuSubmenus : public QObject {
  Q_OBJECT

 private slots:
  void testSourceCodeViewContextMenuGroupingAndRecursiveTrigger();
  void testVariablesDockContextMenuGrouping();
  void testEditorTabManagerContextMenuGrouping();
};

void TestContextMenuSubmenus::testSourceCodeViewContextMenuGroupingAndRecursiveTrigger() {
  SourceCodeView view;
  view.resize(700, 420);
  view.setSourceCode(
      QStringLiteral("struct MeshCell {\n"
                     "  double flux;\n"
                     "};\n"
                     "int compute(MeshCell* cell) {\n"
                     "  return static_cast<int>(cell->flux);\n"
                     "}\n"));
  view.setCurrentFile(QStringLiteral("/tmp/mesh_cell.cpp"));
  view.setBreakpoints({4});

  QPoint pos = view.lineCursorRect(4).center();
  pos.setX((std::max)(pos.x(), view.lineNumberAreaWidth() + 24));
  pos.setY((std::max)(4, pos.y()));

  // 1. Base menu (0 plugin actions) -> <= 12 direct items, max depth 1, zero empty/singleton submenus.
  {
    std::unique_ptr<QMenu> menu(view.createEditorContextMenuAt(pos));
    assertMenuHygiene(menu.get(), "SourceCodeView(base)");
    QVERIFY(menu->findChild<QAction*>(QStringLiteral("editorContextFindReferences")) != nullptr);
    QVERIFY(menu->findChild<QMenu*>(QStringLiteral("editorGitSubmenu")) != nullptr);
    QVERIFY2(menu->findChild<QMenu*>(QStringLiteral("editorContextRefactorMenu")) == nullptr,
             "Depth-2 Refactor / Generate submenu must not be embedded in editor right-click menu");

    const QStringList leaves = collectLeafActionTexts(menu.get());
    QVERIFY(containsSubstring(leaves, QStringLiteral("Cut")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Copy")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Paste")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Undo")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Redo")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Delete")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Select")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Quick Fix / Code Action")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Refactor...")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Go to Definition")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Find References")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Show Call Hierarchy")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Show Type Hierarchy")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Run to Cursor")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Set Next Statement")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Disable Breakpoint")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Insert Temporary Breakpoint")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Set Breakpoint (All Ranks)")));
  }

  // 2. With 3 plugin actions -> grouped under single Plugin Actions submenu, peak <= 12.
  view.setEditorPluginMenuHook(
      [](QMenu* m, const QString&, int, int, const QString&, const QString&) {
        m->addAction(QStringLiteral("Plugin Probe A"));
        m->addAction(QStringLiteral("Plugin Probe B"));
        m->addAction(QStringLiteral("Plugin Probe C"));
      });
  {
    std::unique_ptr<QMenu> menu(view.createEditorContextMenuAt(pos));
    assertMenuHygiene(menu.get(), "SourceCodeView(3 plugin actions)");
    const QStringList leaves = collectLeafActionTexts(menu.get());
    QVERIFY(containsSubstring(leaves, QStringLiteral("Plugin Probe A")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Plugin Probe C")));

    const QString shotDir = QString::fromUtf8(qgetenv("GRIDLOCK_SAVE_CONTEXT_MENU_SCREENSHOTS")).trimmed();
    if (!shotDir.isEmpty()) {
      QDir().mkpath(shotDir);
      gridlock::core::ThemeManager::instance().applyTheme(QStringLiteral("nord_dark"), false);
      menu->adjustSize();
      QVERIFY(menu->grab().save(QDir(shotDir).filePath(QStringLiteral("ctx_menu_editor-dark.png"))));
    }
  }

  // 3. With 1 plugin action -> promoted to top level (no singleton submenu), still <= 12.
  view.setEditorPluginMenuHook(
      [](QMenu* m, const QString&, int, int, const QString&, const QString&) {
        m->addAction(QStringLiteral("Single Plugin Action"));
      });
  {
    std::unique_ptr<QMenu> menu(view.createEditorContextMenuAt(pos));
    assertMenuHygiene(menu.get(), "SourceCodeView(1 plugin action)");
    const QStringList leaves = collectLeafActionTexts(menu.get());
    QVERIFY(containsSubstring(leaves, QStringLiteral("Single Plugin Action")));
  }
  view.setEditorPluginMenuHook({});

  // 4. triggerContextActionAtLine() recurses into child submenus.
  QSignalSpy rtcSpy(&view, &SourceCodeView::runToCursorRequested);
  QVERIFY(view.triggerContextActionAtLine(4, QStringLiteral("Run to Cursor")));
  QCOMPARE(rtcSpy.count(), 1);

  QSignalSpy structSpy(&view, &SourceCodeView::graphStructTypeRequested);
  QVERIFY(view.triggerContextActionAtLine(1, QStringLiteral("Graph 'MeshCell' Struct Instances")));
  QCOMPARE(structSpy.count(), 1);
  QCOMPARE(structSpy.first().first().toString(), QStringLiteral("MeshCell"));
}

void TestContextMenuSubmenus::testVariablesDockContextMenuGrouping() {
  gridlock::VariablesDockWidget dock;
  auto* model = dock.variableModel();
  auto* tree = dock.findChild<QTreeView*>();
  QVERIFY(model != nullptr && tree != nullptr);
  auto* proxy = qobject_cast<QAbstractProxyModel*>(tree->model());
  QVERIFY(proxy != nullptr);

  QJsonArray locals;
  QJsonObject cellObj;
  cellObj.insert(QStringLiteral("name"), QStringLiteral("cell"));
  cellObj.insert(QStringLiteral("type"), QStringLiteral("MeshCell *"));
  cellObj.insert(QStringLiteral("value"), QStringLiteral("0x00408000"));
  locals.append(cellObj);
  QVERIFY(dock.applyLocalsForRank(0, locals));

  const QList<std::pair<QString, QString>> regs = {
      {QStringLiteral("rax"), QStringLiteral("0x0000000000404000")},
      {QStringLiteral("rsp"), QStringLiteral("0x00007fffffffdf00")},
  };
  dock.updateAssemblyInspectionContext(0, true, gridlock::core::hpc::CpuArch::X86_64, regs);

  const QModelIndex dwarfProxy = proxy->index(0, 0);
  const QModelIndex synthRoot = model->assemblyInspectionRootIndex();
  QVERIFY(dwarfProxy.isValid() && synthRoot.isValid());
  const QModelIndex regsIdx = model->index(0, 0, synthRoot);
  const QModelIndex synthProxy = proxy->mapFromSource(model->index(0, 0, regsIdx));
  QVERIFY(synthProxy.isValid());

  // 1. DWARF struct pointer (1 tracking action -> top level, no singleton submenu).
  {
    std::unique_ptr<QMenu> menu(dock.createContextMenuForIndex(dwarfProxy, &dock));
    assertMenuHygiene(menu.get(), "VariablesDock(dwarf)");
    const QStringList leaves = collectLeafActionTexts(menu.get());
    QVERIFY(containsSubstring(leaves, QStringLiteral("Set Value...")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Inspect Full Value...")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Copy Value")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Copy Expression")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Add to Watch Expressions")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Jump in MemView")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Plot 1D/2D Array...")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Graph Pointer / Struct...")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Inspect Struct Layout...")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Open Value in Programmer's Calculator")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Watch Memory Write")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Watch Memory Read/Write")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Track Across OpenMP Team Threads")));
  }

  // 2. Synthetic ELF symbol (3 tracking actions -> Track Across Ranks / Threads submenu).
  {
    std::unique_ptr<QMenu> menu(dock.createContextMenuForIndex(synthProxy, &dock));
    assertMenuHygiene(menu.get(), "VariablesDock(synth)");
    const QStringList leaves = collectLeafActionTexts(menu.get());
    QVERIFY(containsSubstring(leaves, QStringLiteral("Track Across OpenMP Team Threads")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Track Across Ranks in Differential Grid")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Add Typed Watch...")));

    const QString shotDir = QString::fromUtf8(qgetenv("GRIDLOCK_SAVE_CONTEXT_MENU_SCREENSHOTS")).trimmed();
    if (!shotDir.isEmpty()) {
      QDir().mkpath(shotDir);
      gridlock::core::ThemeManager::instance().applyTheme(QStringLiteral("nord_dark"), false);
      menu->adjustSize();
      QVERIFY(menu->grab().save(QDir(shotDir).filePath(QStringLiteral("ctx_menu_variables-dark.png"))));
    }
  }
}

void TestContextMenuSubmenus::testEditorTabManagerContextMenuGrouping() {
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString fileA = tmp.filePath(QStringLiteral("solver.cpp"));
  {
    QFile f(fileA);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("int main() { return 0; }\n");
  }

  auto& fch = gridlock::core::FileColorHighlightService::instance();
  const bool prevHighlight = fch.isEnabled();
  fch.setEnabled(true, false);
  auto restoreHighlight = qScopeGuard([&fch, prevHighlight]() { fch.setEnabled(prevHighlight, false); });

  gridlock::ui::EditorTabManager tabMgr;
  auto* view = tabMgr.openFile(fileA);
  QVERIFY(view != nullptr);

  // 1. Standard tab with Highlight Color enabled -> <= 8 direct items, Split Editor submenu, depth 1.
  {
    QMenu menu;
    tabMgr.populateTabBarContextMenu(&menu, tabMgr.primaryTabWidget(), 0);
    assertMenuHygiene(&menu, "EditorTabManager(normal)", 8);
    QVERIFY(menu.findChild<QMenu*>(QStringLiteral("tabMenuSplitEditor")) != nullptr);
    const QStringList leaves = collectLeafActionTexts(&menu);
    QVERIFY(containsSubstring(leaves, QStringLiteral("Close Tab")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Close Other Tabs")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Move to Other Split")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Open in Split Right")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Split Editor Right")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Split Editor Down")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Close Split")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Open Disassembly Split Right")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Open Disassembly Split Down")));
    QVERIFY(containsSubstring(leaves, QStringLiteral("Switch to Header/Source")));
  }

  // 2. Playground tab -> <= 12 direct items, Playground items grouped under Plugin Playground submenu.
  view->setProperty("isPlaygroundTab", true);
  {
    QMenu menu;
    tabMgr.populateTabBarContextMenu(&menu, tabMgr.primaryTabWidget(), 0);
    assertMenuHygiene(&menu, "EditorTabManager(playground)");
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
    QVERIFY(menu.findChild<QMenu*>(QStringLiteral("tabMenuPluginPlayground")) != nullptr);
    QVERIFY(menu.findChild<QAction*>(QStringLiteral("tabActionReloadPlaygroundPlugin")) != nullptr);
    QVERIFY(menu.findChild<QAction*>(QStringLiteral("tabActionUnloadPlaygroundPlugin")) != nullptr);
    QVERIFY(menu.findChild<QAction*>(QStringLiteral("tabActionSavePlaygroundAs")) != nullptr);
#endif

    const QString shotDir = QString::fromUtf8(qgetenv("GRIDLOCK_SAVE_CONTEXT_MENU_SCREENSHOTS")).trimmed();
    if (!shotDir.isEmpty()) {
      QDir().mkpath(shotDir);
      gridlock::core::ThemeManager::instance().applyTheme(QStringLiteral("nord_dark"), false);
      menu.adjustSize();
      QVERIFY(menu.grab().save(QDir(shotDir).filePath(QStringLiteral("ctx_menu_tabs-dark.png"))));
    }
  }
}

QTEST_MAIN(TestContextMenuSubmenus)
#include "test_context_menu_submenus.moc"
