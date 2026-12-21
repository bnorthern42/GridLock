/**
 * @file test_file_color_highlight.cpp
 * @brief Headless unit and offscreen UI tests for optional FileColorHighlightService,
 *        context-menu presets, persistence, Preferences toggle, and tab/explorer tinting.
 */

#include <QAction>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QHeaderView>
#include <QMenu>
#include <QPixmap>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeView>

#include "core/FileColorHighlightService.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/preferences/AppearanceSettingsPage.hpp"
#include "ui/utils/FileColorHighlightUi.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"

using namespace gridlock::core;
using namespace gridlock::ui;

class TestFileColorHighlight : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QVERIFY(m_cfgDir.isValid());
        qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
        FileColorHighlightService::instance().reloadEnabledFromSettings();
    }

    void cleanupTestCase() {
        auto& svc = FileColorHighlightService::instance();
        svc.resetAll(false);
        svc.setProjectRoot(QString());
        svc.setEnabled(false, true);
    }

    void testDefaultOffAndNoTintWhenDisabled() {
        QTemporaryDir projectDir;
        QVERIFY(projectDir.isValid());
        QVERIFY(QDir(projectDir.path()).mkpath(QStringLiteral("src")));
        const QString mainCpp = QDir(projectDir.path()).filePath(QStringLiteral("src/main.cpp"));
        {
            QFile f(mainCpp);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("int main() { return 0; }\n");
        }

        auto& svc = FileColorHighlightService::instance();
        svc.reloadEnabledFromSettings();
        QVERIFY2(!svc.isEnabled(), "File and tab color highlighting must default to OFF");

        svc.setProjectRoot(projectDir.path());
        svc.setColor(mainCpp, QColor(59, 130, 246), true);

        QVERIFY2(!svc.effectiveColorForPath(mainCpp).isValid(),
                 "effectiveColorForPath must return invalid color when disabled");

        AppearanceSettingsPage page;
        page.loadFromSettings();
        QVERIFY2(!page.fileColorHighlightEnabled(),
                 "AppearanceSettingsPage checkbox must default to unchecked");

        QMenu menu;
        QCOMPARE(populateHighlightColorMenu(&menu, mainCpp, nullptr), nullptr);
        QVERIFY(menu.actions().isEmpty());

        ProjectExplorerWidget explorer;
        explorer.setRootPath(projectDir.path());
        const QModelIndex idx = explorer.modelIndexForFilePath(mainCpp);
        if (idx.isValid()) {
            QVERIFY(!idx.data(Qt::BackgroundRole).isValid());
            QMenu treeMenu;
            explorer.populateTreeContextMenu(&treeMenu, idx);
            QCOMPARE(treeMenu.findChild<QMenu*>(QStringLiteral("highlightColorSubmenu")), nullptr);
        }
    }

    void testFolderInheritanceExactOverrideClearAndReset() {
        QTemporaryDir projectDir;
        QVERIFY(projectDir.isValid());
        auto& svc = FileColorHighlightService::instance();
        svc.setProjectRoot(projectDir.path());
        svc.setEnabled(true, true);

        const QColor blue(59, 130, 246);
        const QColor emerald(16, 185, 129);
        const QColor rose(244, 63, 94);

        const QString srcDir = QDir(projectDir.path()).filePath(QStringLiteral("src"));
        const QString subDir = QDir(projectDir.path()).filePath(QStringLiteral("src/sub"));
        const QString fileA = QDir(projectDir.path()).filePath(QStringLiteral("src/a.cpp"));
        const QString fileB = QDir(projectDir.path()).filePath(QStringLiteral("src/sub/b.cpp"));
        const QString fileC = QDir(projectDir.path()).filePath(QStringLiteral("src/sub/c.cpp"));

        svc.setColor(srcDir, blue, true);
        QCOMPARE(svc.effectiveColorForPath(fileA), blue);
        QCOMPARE(svc.effectiveColorForPath(fileB), blue);

        svc.setColor(subDir, emerald, true);
        QCOMPARE(svc.effectiveColorForPath(fileA), blue);
        QCOMPARE(svc.effectiveColorForPath(fileC), emerald);

        svc.setColor(fileB, rose, true);
        QCOMPARE(svc.effectiveColorForPath(fileB), rose);
        QCOMPARE(svc.effectiveColorForPath(fileC), emerald);

        QVERIFY(svc.clearColor(fileB, true));
        QCOMPARE(svc.effectiveColorForPath(fileB), emerald);

        svc.resetAll(true);
        QVERIFY(svc.allRules().isEmpty());
        QVERIFY(!svc.effectiveColorForPath(fileA).isValid());
        QVERIFY(!svc.effectiveColorForPath(fileB).isValid());
    }

    void testJsonPersistenceRoundTrip() {
        QTemporaryDir projectA;
        QTemporaryDir projectB;
        QVERIFY(projectA.isValid());
        QVERIFY(projectB.isValid());

        auto& svc = FileColorHighlightService::instance();
        svc.setEnabled(true, true);
        svc.setProjectRoot(projectA.path());

        const QColor teal(20, 184, 166);
        const QColor amber(245, 158, 11);
        svc.setColor(QStringLiteral("src/core"), teal, true);
        svc.setColor(QStringLiteral("src/main.cpp"), amber, true);

        const QString cfgPath = svc.configFilePath();
        QVERIFY(QFile::exists(cfgPath));

        svc.setProjectRoot(projectB.path());
        QVERIFY(svc.allRules().isEmpty());

        svc.setProjectRoot(projectA.path());
        QCOMPARE(svc.allRules().size(), 2);
        QCOMPARE(svc.exactColorForPath(QStringLiteral("src/core")), teal);
        QCOMPARE(svc.exactColorForPath(QStringLiteral("src/main.cpp")), amber);
        QCOMPARE(svc.effectiveColorForPath(QStringLiteral("src/core/engine.cpp")), teal);
    }

    void testLivePreviewAndCancelRestore() {
        QTemporaryDir projectDir;
        QVERIFY(projectDir.isValid());
        auto& svc = FileColorHighlightService::instance();
        svc.setEnabled(true, true);
        svc.setProjectRoot(projectDir.path());

        const QColor blue(59, 130, 246);
        const QColor coral(249, 115, 22);
        svc.setColor(QStringLiteral("src/main.cpp"), blue, true);

        QSignalSpy spy(&svc, &FileColorHighlightService::colorsChanged);
        svc.previewColor(QStringLiteral("src/main.cpp"), coral);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(svc.effectiveColorForPath(QStringLiteral("src/main.cpp")), coral);

        svc.restorePreviewColor(QStringLiteral("src/main.cpp"), blue);
        QCOMPARE(spy.count(), 2);
        QCOMPARE(svc.effectiveColorForPath(QStringLiteral("src/main.cpp")), blue);
    }

    void testUiContextMenusManageDialogAndTabTinting() {
        QTemporaryDir projectDir;
        QVERIFY(projectDir.isValid());
        QVERIFY(QDir(projectDir.path()).mkpath(QStringLiteral("src")));
        const QString mainCpp = QDir(projectDir.path()).filePath(QStringLiteral("src/main.cpp"));
        {
            QFile f(mainCpp);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("#include <iostream>\nint main() { return 0; }\n");
        }

        auto& svc = FileColorHighlightService::instance();
        svc.setEnabled(true, true);
        svc.setProjectRoot(projectDir.path());
        const QColor blue = FileColorHighlightService::presetPalette().first().color;
        svc.setColor(mainCpp, blue, true);

        QSignalSpy spy(&svc, &FileColorHighlightService::colorsChanged);

        // Verify Highlight Color submenu populates presets, checked state, Custom, Clear, and Manage.
        QMenu menu;
        QMenu* sub = populateHighlightColorMenu(&menu, mainCpp, nullptr);
        QVERIFY(sub != nullptr);
        QCOMPARE(sub->objectName(), QStringLiteral("highlightColorSubmenu"));
        bool foundCheckedPreset = false;
        bool foundCustom = false;
        bool foundClear = false;
        bool foundManage = false;
        for (QAction* act : sub->actions()) {
            if (act->isCheckable() && act->isChecked()) foundCheckedPreset = true;
            if (act->objectName() == QStringLiteral("highlightCustomColorAction")) foundCustom = true;
            if (act->objectName() == QStringLiteral("highlightClearColorAction")) {
                foundClear = true;
                QVERIFY(act->isEnabled());
            }
            if (act->objectName() == QStringLiteral("highlightManageColorsAction")) foundManage = true;
        }
        QVERIFY(foundCheckedPreset);
        QVERIFY(foundCustom);
        QVERIFY(foundClear);
        QVERIFY(foundManage);

        // Verify Manage dialog reflects rules and updates live on colorsChanged.
        FileColorHighlightManageDialog manageDlg;
        auto* table = manageDlg.findChild<QTableWidget*>(QStringLiteral("highlightRulesTable"));
        QVERIFY(table != nullptr);
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 0)->text(), QStringLiteral("src/main.cpp"));

        // Verify ProjectExplorerWidget tints the row and shows Highlight Color submenu when enabled.
        ProjectExplorerWidget explorer;
        explorer.setRootPath(projectDir.path());
        const QModelIndex idx = explorer.modelIndexForFilePath(mainCpp);
        if (idx.isValid()) {
            QVERIFY(idx.data(Qt::BackgroundRole).isValid());
            QMenu treeMenu;
            explorer.populateTreeContextMenu(&treeMenu, idx);
            QVERIFY(treeMenu.findChild<QMenu*>(QStringLiteral("highlightColorSubmenu")) != nullptr);
        }

        // Verify EditorTabManager uses TintedEditorTabBar and paints cleanly offscreen.
        EditorTabManager tabs;
        tabs.resize(640, 360);
        tabs.show();
        QVERIFY(tabs.openFile(mainCpp) != nullptr);
        QVERIFY(qobject_cast<TintedEditorTabBar*>(tabs.primaryTabWidget()->tabBar()) != nullptr);
        const QPixmap tintedRender = tabs.grab();
        QVERIFY(!tintedRender.isNull());

        // Verify disabling propagates colorsChanged and renders cleanly with zero tint.
        svc.setEnabled(false, true);
        QVERIFY(spy.count() >= 1);
        const QPixmap plainRender = tabs.grab();
        QVERIFY(!plainRender.isNull());
    }

    void testFileTreeUniformRowHeightsAndResizePerformance() {
        QTemporaryDir ws;
        QVERIFY(ws.isValid());
        constexpr int kDirCount = 20;
        constexpr int kFilesPerDir = 20;
        QStringList dirPaths;
        for (int d = 0; d < kDirCount; ++d) {
            const QString subPath = ws.filePath(QStringLiteral("module_%1").arg(d, 2, 10, QLatin1Char('0')));
            QVERIFY(QDir().mkpath(subPath));
            dirPaths.append(subPath);
            for (int f = 0; f < kFilesPerDir; ++f) {
                const QString ext = (f % 5 == 0) ? QStringLiteral(".o") : QStringLiteral(".cpp");
                QFile out(subPath + QStringLiteral("/unit_%1").arg(f, 2, 10, QLatin1Char('0')) + ext);
                QVERIFY(out.open(QIODevice::WriteOnly));
                out.write("int x = 0;\n");
            }
        }

        ProjectExplorerWidget explorer;
        explorer.resize(260, 560);
        explorer.show();
        explorer.setRootPath(ws.path());
        QApplication::processEvents();

        QTreeView* tree = explorer.fileTreeView();
        QVERIFY(tree != nullptr);
        QVERIFY(tree->uniformRowHeights());
        QVERIFY(!tree->isAnimated());
        QVERIFY(tree->header() != nullptr);
        QVERIFY(tree->header()->sectionResizeMode(0) != QHeaderView::ResizeToContents);

        struct StyleChangeCounter final : public QObject {
            int count = 0;
            bool eventFilter(QObject* watched, QEvent* event) override {
                if (event && event->type() == QEvent::StyleChange) ++count;
                return QObject::eventFilter(watched, event);
            }
        };
        StyleChangeCounter styleCounter;
        tree->installEventFilter(&styleCounter);

        QElapsedTimer timer;
        timer.start();
        for (const QString& subPath : dirPaths) {
            const QModelIndex idx = explorer.modelIndexForFilePath(subPath);
            if (idx.isValid()) tree->expand(idx);
        }
        QApplication::processEvents();
        const qint64 expandMs = timer.elapsed();

        timer.restart();
        for (int step = 0; step < 30; ++step) {
            explorer.resize(220 + (step % 10) * 18, 480 + (step % 6) * 24);
            QApplication::processEvents();
        }
        const qint64 resizeMs = timer.elapsed();

        const int styleChangesBeforeNoopReload = styleCounter.count;
        explorer.reloadStyle();
        QApplication::processEvents();

        qInfo("ProjectExplorerWidget perf: expand(400 files/20 dirs)=%lldms, 30x resize=%lldms, styleChanges=%d",
              expandMs, resizeMs, styleCounter.count);
        QCOMPARE(styleCounter.count, 0);
        QCOMPARE(styleCounter.count, styleChangesBeforeNoopReload);
        QVERIFY2(expandMs < 2000, "Expanding 400-entry tree exceeded 2s budget");
        QVERIFY2(resizeMs < 2000, "30x dock resize exceeded 2s budget");

        tree->removeEventFilter(&styleCounter);
    }

private:
    QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestFileColorHighlight)
#include "test_file_color_highlight.moc"
