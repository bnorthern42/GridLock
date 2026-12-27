/**
 * @file test_dynamic_menu_caps.cpp
 * @brief Verifies bounded caps and depth-1 clamping for dynamic menus:
 *        EditorBreadcrumbBar popups, MainWindowPluginMenuBuilder / Tools -> Plugins,
 *        and File -> Session Snapshots.
 */
#include <memory>

#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QMenuBar>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/SessionManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/keymaps/CommandRegistry.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/EditorBreadcrumbBar.hpp"

namespace {

int countDirectClickable(const QMenu* menu) {
  int count = 0;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator() || !act->isVisible()) continue;
    ++count;
  }
  return count;
}

int maxSubmenuDepth(const QMenu* menu, int depth = 0) {
  int deepest = depth;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator() || !act->isVisible()) continue;
    if (QMenu* sub = act->menu()) {
      deepest = (std::max)(deepest, maxSubmenuDepth(sub, depth + 1));
    }
  }
  return deepest;
}

}  // namespace

class TestDynamicMenuCaps : public QObject {
  Q_OBJECT

 private slots:
  void testBreadcrumbPopupsCapAt20WithOverflowActions() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (int i = 1; i <= 50; ++i) {
      const QString name = QStringLiteral("file_%1.cpp").arg(i, 2, 10, QLatin1Char('0'));
      QFile f(dir.filePath(name));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("int x = 0;\n");
    }

    gridlock::ui::EditorBreadcrumbBar bar;
    const QString firstFile = dir.filePath(QStringLiteral("file_01.cpp"));
    QString manyFuncs;
    for (int i = 1; i <= 50; ++i) {
      manyFuncs += QStringLiteral("int func_%1(int v) {\n  return v + %1;\n}\n")
                       .arg(i, 2, 10, QLatin1Char('0'));
    }
    bar.setContext(dir.path(), firstFile, QStringLiteral("file_01.cpp > func_01"), manyFuncs, false);

    QSignalSpy quickOpenSpy(&bar, &gridlock::ui::EditorBreadcrumbBar::quickOpenRequested);
    QSignalSpy goToSymSpy(&bar, &gridlock::ui::EditorBreadcrumbBar::goToSymbolRequested);

    // 1. Sibling files popup caps direct file entries at 20 + separator + overflow action.
    std::unique_ptr<QMenu> filesMenu(bar.createSiblingFilesMenuForTesting(dir.path()));
    QVERIFY(filesMenu != nullptr);
    QAction* filesOverflow =
        filesMenu->findChild<QAction*>(QStringLiteral("actionBreadcrumbQuickOpenOverflow"));
    QVERIFY2(filesOverflow != nullptr,
             "Sibling-files popup with 50 files must include overflow Quick Open action");
    QVERIFY(filesOverflow->text().contains(QStringLiteral("Quick Open"), Qt::CaseInsensitive));
    QCOMPARE(countDirectClickable(filesMenu.get()), 21);  // 20 files + 1 overflow
    filesOverflow->trigger();
    QCOMPARE(quickOpenSpy.count(), 1);

    // Custom maxItems override works cleanly.
    std::unique_ptr<QMenu> smallFilesMenu(bar.createSiblingFilesMenuForTesting(dir.path(), nullptr, 5));
    QVERIFY(smallFilesMenu != nullptr);
    QCOMPARE(countDirectClickable(smallFilesMenu.get()), 6);  // 5 files + 1 overflow

    // 2. Symbol popup (buffer text) caps direct symbol entries at 20 + separator + overflow action.
    std::unique_ptr<QMenu> symMenu(bar.createSymbolMenuForTesting());
    QVERIFY(symMenu != nullptr);
    QAction* symOverflow =
        symMenu->findChild<QAction*>(QStringLiteral("actionBreadcrumbGoToSymbolOverflow"));
    QVERIFY2(symOverflow != nullptr,
             "Symbol popup with 50 symbols must include overflow Go to Symbol action");
    QVERIFY(symOverflow->text().contains(QStringLiteral("Go to Symbol"), Qt::CaseInsensitive));
    QCOMPARE(countDirectClickable(symMenu.get()), 21);  // 20 symbols + 1 overflow
    symOverflow->trigger();
    QCOMPARE(goToSymSpy.count(), 1);

    // 3. Symbol popup (custom outline provider) also caps at 20 + overflow action.
    QVector<gridlock::ui::EditorBreadcrumbBar::CustomOutlineSymbol> customSyms;
    for (int i = 1; i <= 50; ++i) {
      customSyms.push_back({QStringLiteral("sym_%1").arg(i), QStringLiteral("Function"), i});
    }
    bar.setCustomOutlineSymbols(customSyms);
    std::unique_ptr<QMenu> customSymMenu(bar.createSymbolMenuForTesting());
    QVERIFY(customSymMenu != nullptr);
    QVERIFY(customSymMenu->findChild<QAction*>(QStringLiteral("actionBreadcrumbGoToSymbolOverflow")) != nullptr);
    QCOMPARE(countDirectClickable(customSymMenu.get()), 21);
  }

  void testPluginMenuPathClampedToDepth1AndToolsPluginsCapped() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();
    (void)mw.switchWorkspaceDirectory(wsDir.path());

    auto* pm = mw.pluginManager();
    QVERIFY(pm != nullptr && pm->hostBridge() != nullptr);
    auto* bridge = pm->hostBridge();
    auto* cmdReg = bridge->commandRegistry();
    QVERIFY(cmdReg != nullptr);

    auto cleanup = qScopeGuard([&]() {
      bridge->notifyPluginUnloading(9001u, QStringLiteral("org.test.deeppath"));
      for (uint32_t i = 0; i < 15u; ++i) {
        bridge->notifyPluginUnloading(9100u + i, QStringLiteral("org.test.bulk.%1").arg(i));
      }
      mw.rebuildToolsPluginsMenu();
    });

    auto noopCb = [](void*, const char*, const char*) -> GridLockStatus { return GRIDLOCK_OK; };

    // 1. Register a deeply nested menuPath "Tools/MyPlugin/Sub/Deep" -> must clamp to depth 1.
    gridlock_command_desc_t deepDesc{};
    deepDesc.struct_size = sizeof(deepDesc);
    deepDesc.command_id_utf8 = "deep.inspect";
    deepDesc.title_utf8 = "Inspect";
    deepDesc.description_utf8 = "__gl_menu__:Tools/MyPlugin/Sub/Deep\nInspect deep target";
    deepDesc.callback = noopCb;
    QCOMPARE(cmdReg->registerCommand(9001u, QStringLiteral("org.test.deeppath"), &deepDesc),
             GRIDLOCK_OK);

    // 2. Register 15 direct Tools/Plugins commands -> must cap visible plugin entries at 8 + overflow.
    QVector<QByteArray> ids;
    QVector<QByteArray> titles;
    ids.reserve(15);
    titles.reserve(15);
    for (int i = 0; i < 15; ++i) {
      ids.append(QStringLiteral("bulk.cmd_%1").arg(i, 2, 10, QLatin1Char('0')).toUtf8());
      titles.append(QStringLiteral("Bulk Command %1").arg(i + 1).toUtf8());
      gridlock_command_desc_t c{};
      c.struct_size = sizeof(c);
      c.command_id_utf8 = ids.last().constData();
      c.title_utf8 = titles.last().constData();
      c.description_utf8 = "__gl_menu__:Tools/Plugins";
      c.callback = noopCb;
      QCOMPARE(cmdReg->registerCommand(9100u + static_cast<uint32_t>(i),
                                       QStringLiteral("org.test.bulk.%1").arg(i), &c),
               GRIDLOCK_OK);
    }

    mw.rebuildToolsPluginsMenu();

    QMenu* toolsMenu = mw.findChild<QMenu*>(QStringLiteral("menuTools"));
    QVERIFY(toolsMenu != nullptr);
    QVERIFY2(maxSubmenuDepth(toolsMenu) <= 1,
             qPrintable(QStringLiteral("Tools menu exceeded depth 1 (depth=%1)")
                            .arg(maxSubmenuDepth(toolsMenu))));

    QMenu* myPluginSub = nullptr;
    for (QAction* a : toolsMenu->actions()) {
      if (a && a->menu() && a->text().remove(QLatin1Char('&')) == QLatin1String("MyPlugin")) {
        myPluginSub = a->menu();
        break;
      }
    }
    QVERIFY2(myPluginSub != nullptr, "Tools must contain depth-1 submenu 'MyPlugin'");
    QCOMPARE(maxSubmenuDepth(myPluginSub), 0);
    QAction* deepAct = myPluginSub->findChild<QAction*>(QStringLiteral("pluginCmd_deep.inspect"));
    QVERIFY2(deepAct != nullptr, "Flattened command action must exist directly inside 'MyPlugin'");
    QVERIFY2(deepAct->text().contains(QStringLiteral("Sub: Deep")),
             qPrintable(QStringLiteral("Expected flattened 'Sub: Deep' label, got '%1'").arg(deepAct->text())));

    QMenu* toolsPluginsMenu = mw.findChild<QMenu*>(QStringLiteral("menuToolsPlugins"));
    QVERIFY(toolsPluginsMenu != nullptr);
    QVERIFY(toolsPluginsMenu->findChild<QAction*>(QStringLiteral("actionManagePlugins")) != nullptr);
    QVERIFY(toolsPluginsMenu->findChild<QAction*>(QStringLiteral("actionReloadPlugins")) != nullptr);
    QVERIFY(toolsPluginsMenu->findChild<QAction*>(QStringLiteral("actionOpenPluginPlayground")) != nullptr);
    QAction* overflowAct =
        toolsPluginsMenu->findChild<QAction*>(QStringLiteral("actionPluginsOverflowCommandPalette"));
    QVERIFY2(overflowAct != nullptr,
             "Tools -> Plugins with 15 registered commands must expose an overflow action");

    int activePluginEntries = 0;
    for (QAction* a : toolsPluginsMenu->actions()) {
      if (!a || a->isSeparator() || !a->isVisible()) continue;
      if (a->objectName().startsWith(QLatin1String("pluginCmd_")) ||
          a->objectName().startsWith(QLatin1String("pluginMenuAct_")) ||
          (a->menu() != nullptr &&
           (a->menu()->objectName().startsWith(QLatin1String("pluginCmdGroup_")) ||
            a->menu()->objectName().startsWith(QLatin1String("pluginSubMenu_"))))) {
        ++activePluginEntries;
      }
    }
    QCOMPARE(activePluginEntries, 8);
    QVERIFY2(countDirectClickable(toolsPluginsMenu) <= 12,
             qPrintable(QStringLiteral("Tools -> Plugins has %1 direct items (limit <= 12)")
                            .arg(countDirectClickable(toolsPluginsMenu))));

    mw.close();
  }

  void testSessionSnapshotsMenuCapsAt10MostRecentWithOverflow() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());

    auto& sm = gridlock::core::managers::SessionManager::instance();
    const QDateTime baseTime = QDateTime::currentDateTimeUtc().addSecs(-3600);
    for (int i = 1; i <= 15; ++i) {
      const QString snapName = QStringLiteral("snap_%1").arg(i, 2, 10, QLatin1Char('0'));
      gridlock::core::managers::SessionState st;
      st.workingDirectory = wsDir.path();
      QVERIFY(sm.saveNamedSnapshot(wsDir.path(), snapName, st));
      const QString snapPath = sm.namedSnapshotPath(wsDir.path(), snapName);
      QFile f(snapPath);
      QVERIFY(f.open(QIODevice::ReadWrite));
      QVERIFY(f.setFileTime(baseTime.addSecs(i * 60), QFileDevice::FileModificationTime));
      f.close();
    }

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();
    (void)mw.switchWorkspaceDirectory(wsDir.path());

    QMenu* snapsMenu = mw.findChild<QMenu*>(QStringLiteral("menuSessionSnapshots"));
    QVERIFY(snapsMenu != nullptr);
    emit snapsMenu->aboutToShow();
    QApplication::processEvents();

    QAction* overflowAct =
        snapsMenu->findChild<QAction*>(QStringLiteral("actionManageLoadSessionSnapshot"));
    QVERIFY2(overflowAct != nullptr,
             "Session Snapshots with 15 snapshots must include Manage / Load Snapshot... overflow");

    QStringList listedSnapshots;
    for (QAction* a : snapsMenu->actions()) {
      if (!a || a->isSeparator() || !a->isVisible()) continue;
      if (a->text().startsWith(QStringLiteral("snap_"))) {
        listedSnapshots.append(a->text());
      }
    }
    QCOMPARE(listedSnapshots.size(), 10);
    QCOMPARE(listedSnapshots.first(), QStringLiteral("snap_15"));
    QCOMPARE(listedSnapshots.last(), QStringLiteral("snap_06"));
    QVERIFY(!listedSnapshots.contains(QStringLiteral("snap_01")));
    QVERIFY2(countDirectClickable(snapsMenu) <= 12,
             qPrintable(QStringLiteral("Session Snapshots has %1 direct items (limit <= 12)")
                            .arg(countDirectClickable(snapsMenu))));

    mw.close();
  }
};

QTEST_MAIN(TestDynamicMenuCaps)
#include "test_dynamic_menu_caps.moc"
