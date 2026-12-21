/**
 * @file test_ui_models_and_teardown.cpp
 * @brief Headless Qt regression tests for tree model invariants (`D-001`, `D-002`, `D-003`),
 *        stale build process isolation (`D-009`), and `ArrayPlotDialog` teardown (`D-029`).
 */

#include <QCheckBox>
#include <QCloseEvent>
#include <QColor>
#include <QComboBox>
#include <QDockWidget>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <QtTest/QtTest>

#include <cstring>
#include <limits>
#include <memory>

#include "core/execution_control/EventPointRegistry.hpp"
#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/TimepointTracker.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "core/plugins/ui_surfaces/PluginPanelModel.hpp"
#include "core/Version.hpp"
#include "core/editor/BufferEngine.hpp"
#include "core/managers/DocsetManager.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/dialogs/calculator/CalculatorEngine.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/dialogs/graph/PointerGraphNodeItem.hpp"
#include "ui/dialogs/plotter/ArrayPlotCanvas.hpp"
#include "ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "ui/dialogs/plotter/TensorSliceTableModel.hpp"
#include "ui/dialogs/plotter/TimingPlotCanvasWidget.hpp"
#include "ui/dialogs/preferences/AppearanceSettingsPage.hpp"
#include "ui/dialogs/preferences/TerminalDocsetsPages.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/docks/ExecutionControlDock.hpp"
#include "ui/docks/PluginReportDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/EditorBreadcrumbBar.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/caliper/CaliperProfilerView.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "ui/widgets/mpi/DifferentialGrid.hpp"

class TestUiModelsAndTeardown : public QObject {
  Q_OBJECT

 private slots:
  void testVariableTreeModelColumnInvariantsAndRowWideDataChanged() {
    gridlock::GdbRankCoordinator coord;
    gridlock::VariableTreeModel model(&coord);
    model.loadLocals(0);

    model.onVariableObjectCreated(0, QStringLiteral("var_1_mesh"), QStringLiteral("mesh"),
                                  QStringLiteral("MeshStruct"), QStringLiteral("{...}"), 1);
    model.onVariableObjectCreated(0, QStringLiteral("var_1_count"), QStringLiteral("count"),
                                  QStringLiteral("int"), QStringLiteral("10"), 0);
    QCOMPARE(model.rowCount(), 2);

    const QModelIndex meshCol0 = model.index(0, 0);
    const QModelIndex meshCol1 = model.index(0, 1);
    const QModelIndex meshCol2 = model.index(0, 2);
    QVERIFY(model.hasChildren(meshCol0));
    QVERIFY(model.canFetchMore(meshCol0));
    QCOMPARE(model.rowCount(meshCol1), 0);
    QCOMPARE(model.rowCount(meshCol2), 0);
    QVERIFY(!model.hasChildren(meshCol1));
    QVERIFY(!model.hasChildren(meshCol2));
    QVERIFY(!model.canFetchMore(meshCol1));
    QVERIFY(!model.canFetchMore(meshCol2));
    model.fetchMore(meshCol1);
    model.fetchMore(meshCol2);

    // Populate child under col 0 and verify col > 0 still reports 0 rows / false hasChildren.
    QVariantList kids;
    kids.append(QVariantMap{
        {QStringLiteral("name"), QStringLiteral("var_1_mesh.nx")},
        {QStringLiteral("exp"), QStringLiteral("nx")},
        {QStringLiteral("type"), QStringLiteral("int")},
        {QStringLiteral("value"), QStringLiteral("64")},
        {QStringLiteral("numchild"), 0},
    });
    model.onVariableObjectChildrenListed(0, QStringLiteral("var_1_mesh"), kids);
    QCOMPARE(model.rowCount(meshCol0), 1);
    QCOMPARE(model.rowCount(meshCol1), 0);
    QVERIFY(!model.hasChildren(meshCol1));

    // Editing scalar value in column 1 must emit dataChanged spanning columns 0..2.
    QSignalSpy changedSpy(&model, &QAbstractItemModel::dataChanged);
    const QModelIndex countValIdx = model.index(1, 1);
    QVERIFY(model.setData(countValIdx, QStringLiteral("42"), Qt::EditRole));
    QCOMPARE(changedSpy.count(), 1);
    const QModelIndex topLeft = changedSpy.at(0).at(0).toModelIndex();
    const QModelIndex bottomRight = changedSpy.at(0).at(1).toModelIndex();
    QCOMPARE(topLeft.row(), 1);
    QCOMPARE(topLeft.column(), 0);
    QCOMPARE(bottomRight.row(), 1);
    QCOMPARE(bottomRight.column(), 2);
  }

  void testPluginPanelModelTreeColorResolverRecursiveDataChanged() {
    gridlock::core::plugins::PluginPanelModel model(
        GRIDLOCK_PANEL_TREE, {QStringLiteral("Node"), QStringLiteral("State")});
    QVector<gridlock::core::plugins::PluginPanelRowData> rows;
    rows.push_back({QStringLiteral("r1"), QString(), {QStringLiteral("Root"), QStringLiteral("ok")},
                    QStringLiteral("success"), QString()});
    rows.push_back({QStringLiteral("c1"), QStringLiteral("r1"), {QStringLiteral("Child"), QStringLiteral("warn")},
                    QStringLiteral("warning"), QString()});
    rows.push_back({QStringLiteral("g1"), QStringLiteral("c1"), {QStringLiteral("Grandchild"), QStringLiteral("err")},
                    QStringLiteral("error"), QString()});
    model.replaceRows(rows);

    const QModelIndex rootIdx = model.index(0, 0);
    const QModelIndex childIdx = model.index(0, 0, rootIdx);
    const QModelIndex grandIdx = model.index(0, 0, childIdx);
    QVERIFY(rootIdx.isValid() && childIdx.isValid() && grandIdx.isValid());

    QSignalSpy spy(&model, &QAbstractItemModel::dataChanged);
    model.setColorTokenResolver([](const QString& token) {
      if (token == QLatin1String("error")) return QColor(Qt::red);
      if (token == QLatin1String("warning")) return QColor(Qt::yellow);
      return QColor(Qt::green);
    });

    bool sawRootLevel = false;
    bool sawChildLevel = false;
    bool sawGrandchildLevel = false;
    for (int i = 0; i < spy.count(); ++i) {
      const QModelIndex tl = spy.at(i).at(0).toModelIndex();
      const QVector<int> roles = spy.at(i).at(2).value<QVector<int>>();
      QVERIFY(roles.contains(Qt::ForegroundRole));
      if (!tl.parent().isValid()) sawRootLevel = true;
      else if (tl.parent() == rootIdx) sawChildLevel = true;
      else if (tl.parent() == childIdx) sawGrandchildLevel = true;
    }
    QVERIFY2(sawRootLevel, "Expected dataChanged for top-level rows");
    QVERIFY2(sawChildLevel, "Expected recursive dataChanged for child rows");
    QVERIFY2(sawGrandchildLevel, "Expected recursive dataChanged for grandchild rows");
    QCOMPARE(model.data(grandIdx, Qt::ForegroundRole).value<QColor>(), QColor(Qt::red));
  }

  void testBuildDiagnosticsCancelThenImmediateRestart() {
    gridlock::ui::BuildDiagnosticsDockWidget dock;
    QSignalSpy finishedSpy(&dock, &gridlock::ui::BuildDiagnosticsDockWidget::buildFinished);

    gridlock::core::BuildCommandSpec slowSpec;
    slowSpec.program = QStringLiteral("/bin/sleep");
    slowSpec.arguments = {QStringLiteral("10")};
    dock.startBuildCommand(slowSpec, QStringLiteral("Slow Build"));
    QVERIFY(dock.isBuildRunning());

    // Cancel build #1 (which notifies waiters via buildFinished(false, ...)) and immediately start build #2;
    // stale finished from #1 must not kill #2.
    dock.cancelBuild();
    QVERIFY(!dock.isBuildRunning());
    QCOMPARE(finishedSpy.count(), 1);
    QVERIFY(!finishedSpy.at(0).at(0).toBool());

    gridlock::core::BuildCommandSpec fastSpec;
    fastSpec.shellCommand = QStringLiteral("sleep 0.15; echo REPLACEMENT_BUILD_OK");
    dock.startBuildCommand(fastSpec, QStringLiteral("Fast Build"));
    QVERIFY(dock.isBuildRunning());

    QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 2, 5000);
    QVERIFY2(finishedSpy.at(1).at(0).toBool(),
             "Replacement build must succeed unaffected by cancelled previous QProcess");
    QCOMPARE(finishedSpy.at(1).at(1).toInt(), 0);
    QVERIFY(!dock.isBuildRunning());
  }

  void testArrayPlotDialogDestructionWithPopulatedTensorModel() {
    auto dlg = std::make_unique<gridlock::ui::ArrayPlotDialog>();
    dlg->setSamples({1.0, 2.0, 3.0, 4.0, 5.0, 6.0}, 2, 3);
    auto* tm = dlg->tensorTableModel();
    QVERIFY(tm != nullptr);
    QCOMPARE(tm->rowCount(), 2);
    QCOMPARE(tm->columnCount(), 3);
    // Destroy with populated m_currentSamples / m_tensorModel; must not touch freed vectors.
    dlg.reset();
  }

  void testArrayPlotExportSanitization64BitBoundsAndCalcDoubleCast() {
    gridlock::ui::ArrayPlotDialog dlg;
    dlg.setExpression(QStringLiteral("arr\r\n!rm -rf /\t'quoted'"));
    const QString script = dlg.buildGnuplotScript(QStringLiteral("/tmp/data\n!evil\r.dat"));
    QVERIFY(!script.contains(QStringLiteral("!rm -rf /\n")));
    for (const QString& line : script.split(QLatin1Char('\n'))) {
      QVERIFY2(!line.trimmed().startsWith(QLatin1Char('!')), qPrintable(line));
    }
    QVERIFY(!script.contains(QLatin1Char('\r')));

    // Overflowing depth * rows * cols (int32 overflow) must clamp safely to available bytes without UB/crash.
    QByteArray raw(16 * static_cast<int>(sizeof(double)), '\0');
    double vals[16]{};
    for (int i = 0; i < 16; ++i) vals[i] = static_cast<double>(i + 1);
    std::memcpy(raw.data(), vals, sizeof(vals));
    QVERIFY(dlg.loadFromRawBytes(raw, gridlock::ui::ArrayPlotDialog::ElementType::Float64, 100000, 100000, 0, 1));
    QCOMPARE(dlg.currentSamples().size(), 16);

    // Range-checked double->uint64_t helper handles NaN, Inf, and 2^63 cleanly without UB.
    using gridlock::ui::calc_engine::doubleToMaskedUint64;
    QCOMPARE(doubleToMaskedUint64(std::numeric_limits<double>::quiet_NaN(), 64, true), 0ULL);
    QCOMPARE(doubleToMaskedUint64(std::numeric_limits<double>::infinity(), 64, true), 0ULL);
    QCOMPARE(doubleToMaskedUint64(9223372036854775808.0, 64, true), 0ULL);
    QCOMPARE(doubleToMaskedUint64(-42.0, 64, true), static_cast<uint64_t>(static_cast<int64_t>(-42)));
  }

  void testLaunchConfigDialogSelectionReentrancyAndBreadcrumbLazyCache() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    auto* list = dlg.findChild<QListWidget*>(QStringLiteral("launchConfigList"));
    auto* addBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigAddBtn"));
    auto* dupBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigDuplicateBtn"));
    auto* remBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigRemoveBtn"));
    auto* nameEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigNameEdit"));
    auto* argsEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigArgsEdit"));
    QVERIFY(list && addBtn && dupBtn && remBtn && nameEdit && argsEdit);

    // 1. Edit first config, add a second -> second must NOT inherit first's args via re-entrant signal.
    nameEdit->setText(QStringLiteral("Alpha"));
    argsEdit->setText(QStringLiteral("--alpha 1"));
    addBtn->click();
    QCOMPARE(list->count(), 2);
    QCOMPARE(argsEdit->text(), QString());
    nameEdit->setText(QStringLiteral("Beta"));
    argsEdit->setText(QStringLiteral("--beta 2"));

    // 2. Duplicate Beta -> copy gets --beta 2; switch to Alpha -> Alpha still has --alpha 1.
    dupBtn->click();
    QCOMPARE(list->count(), 3);
    QCOMPARE(argsEdit->text(), QStringLiteral("--beta 2"));
    list->setCurrentRow(0);
    QCOMPARE(argsEdit->text(), QStringLiteral("--alpha 1"));

    // 3. Remove Beta (row 1), add & duplicate again -> all IDs must remain strictly unique after save.
    list->setCurrentRow(1);
    remBtn->click();
    QCOMPARE(list->count(), 2);
    addBtn->click();
    nameEdit->setText(QStringLiteral("Gamma"));
    argsEdit->setText(QStringLiteral("--gamma 3"));
    dupBtn->click();
    dlg.accept();

    const auto saved = gridlock::core::LaunchConfigManager::instance().loadForWorkspace(wsDir.path());
    QCOMPARE(saved.size(), 4);
    QSet<QString> ids;
    bool foundAlpha = false;
    bool foundGamma = false;
    for (const auto& c : saved) {
      QVERIFY2(!ids.contains(c.id), qPrintable(QStringLiteral("Duplicate LaunchConfig ID: %1").arg(c.id)));
      ids.insert(c.id);
      if (c.name == QLatin1String("Alpha")) {
        QCOMPARE(c.programArgs, QStringLiteral("--alpha 1"));
        foundAlpha = true;
      }
      if (c.name == QLatin1String("Gamma")) {
        QCOMPARE(c.programArgs, QStringLiteral("--gamma 3"));
        foundGamma = true;
      }
    }
    QVERIFY(foundAlpha && foundGamma);

    // 4. EditorBreadcrumbBar lazy text provider is NOT invoked until symbol menu is opened.
    gridlock::ui::EditorBreadcrumbBar bar;
    int providerCalls = 0;
    bar.setContext(wsDir.path(), wsDir.filePath(QStringLiteral("solver.cpp")),
                   QStringLiteral("solver.cpp > solve"),
                   [&]() {
                     ++providerCalls;
                     return QStringLiteral("struct Solver {\n  int step;\n};\nvoid solve(int n) {\n  (void)n;\n}\n");
                   },
                   false);
    QCOMPARE(providerCalls, 0);
    std::unique_ptr<QMenu> symMenu(bar.createSymbolMenuForTesting());
    QCOMPARE(providerCalls, 1);
    QVERIFY(symMenu && !symMenu->actions().isEmpty());
  }

  void testPointerGraphNodeExpandedHorizontalWidthAndReadOnlyVarNodes() {
    // 1. Expanded horizontal PointerGraphNodeItem with >= 6 columns must not violate std::clamp (D-036).
    gridlock::ui::PointerGraphNodeItem node(
        QStringLiteral("mesh"), QStringLiteral("MeshState"), QStringLiteral("0x1000"), {});
    QVector<gridlock::ui::PointerGraphDialog::StructFieldEntry> fields;
    for (int i = 0; i < 8; ++i) {
      gridlock::ui::PointerGraphDialog::StructFieldEntry f;
      f.name = QStringLiteral("col_%1").arg(i);
      f.type = QStringLiteral("double");
      f.value = QStringLiteral("%1.0").arg(i);
      fields.append(f);
    }
    node.updateData(QStringLiteral("mesh"), QStringLiteral("MeshState"), QStringLiteral("0x1000"), fields);
    gridlock::ui::PointerGraphDialog::NodeDisplayOptions opts;
    opts.horizontal = true;
    opts.expandedWidth = true;
    node.setDisplayOptions(opts);
    const QRectF br = node.boundingRect();
    QVERIFY2(br.width() >= 8.0 * 152.0, "Expanded 8-column horizontal card must fit all columns without std::clamp UB");

    // 2. VariableTreeModel must reject editing on visualizer-synthesized children and access-specifier nodes (D-001).
    gridlock::GdbRankCoordinator coord;
    gridlock::VariableTreeModel model(&coord);
    model.setTypeVisualizerResolver(
        [](int, const QString&, const QString&, const QString& typeName, const QString&, uint64_t) {
          gridlock::VariableTreeModel::CustomVariableVisualization vis;
          if (typeName == QLatin1String("std::vector<int>")) {
            vis.matched = true;
            vis.summary = QStringLiteral("vec[1]");
            vis.children.append({QStringLiteral("[0]"), QStringLiteral("7"), QStringLiteral("int")});
          }
          return vis;
        });
    model.loadLocals(0);
    model.onVariableObjectCreated(0, QStringLiteral("var_acc"), QStringLiteral("public"),
                                  QString(), QString(), 0);
    model.onVariableObjectCreated(0, QStringLiteral("var_vec"), QStringLiteral("vec"),
                                  QStringLiteral("std::vector<int>"), QStringLiteral("size=1"), 0);

    const QModelIndex accValIdx = model.index(0, 1);
    QVERIFY(!model.flags(accValIdx).testFlag(Qt::ItemIsEditable));
    QVERIFY(!model.setData(accValIdx, QStringLiteral("42"), Qt::EditRole));

    const QModelIndex vecValIdx = model.index(1, 1);
    QVERIFY(!model.flags(vecValIdx).testFlag(Qt::ItemIsEditable));
    QVERIFY(!model.setData(vecValIdx, QStringLiteral("99"), Qt::EditRole));
    const QModelIndex synthChildVal = model.index(0, 1, model.index(1, 0));
    QVERIFY(synthChildVal.isValid());
    QVERIFY(!model.flags(synthChildVal).testFlag(Qt::ItemIsEditable));
    QVERIFY(!model.setData(synthChildVal, QStringLiteral("8"), Qt::EditRole));
  }

  void testExecutionControlDockLocalRegistryDoesNotDangleTimepointTracker() {
    auto& tracker = gridlock::core::execution::TimepointTracker::instance();
    auto* prevReg = tracker.registry();
    auto* prevHist = tracker.hitHistoryStore();
    tracker.setRegistry(nullptr);
    tracker.setHitHistoryStore(nullptr);
    auto restore = qScopeGuard([&]() {
      tracker.setRegistry(prevReg);
      tracker.setHitHistoryStore(prevHist);
    });

    {
      gridlock::core::execution::EventPointRegistry localReg;
      gridlock::core::execution::HitHistoryStore localHist;
      gridlock::ui::ExecutionControlDock dock(&localReg, &localHist);
      QVERIFY(tracker.registry() != &localReg);
      QVERIFY(tracker.hitHistoryStore() != &localHist);
    }
    QVERIFY(tracker.registry() == nullptr);
    QVERIFY(tracker.hitHistoryStore() == nullptr);
  }

  void testPluginReportDockWidgetIsolatesSamePanelIdAcrossPlugins() {
    gridlock::ui::PluginReportDockWidget dock;
    gridlock::core::plugins::PluginReportPanel p1;
    p1.pluginId = QStringLiteral("org.alpha");
    p1.panelId = QStringLiteral("summary");
    p1.title = QStringLiteral("Alpha Summary");
    p1.format = GRIDLOCK_REPORT_MARKDOWN;
    p1.content = QStringLiteral("# Alpha");

    gridlock::core::plugins::PluginReportPanel p2 = p1;
    p2.pluginId = QStringLiteral("org.beta");
    p2.title = QStringLiteral("Beta Summary");
    p2.content = QStringLiteral("# Beta");

    dock.upsertPanel(p1);
    dock.upsertPanel(p2);
    QCOMPARE(dock.panelCount(), 2);
    QVERIFY(dock.panelWidget(QStringLiteral("org.alpha"), QStringLiteral("summary")) != nullptr);
    QVERIFY(dock.panelWidget(QStringLiteral("org.beta"), QStringLiteral("summary")) != nullptr);
    QVERIFY(dock.panelWidget(QStringLiteral("org.alpha"), QStringLiteral("summary")) !=
            dock.panelWidget(QStringLiteral("org.beta"), QStringLiteral("summary")));

    dock.removePanel(QStringLiteral("org.alpha"), QStringLiteral("summary"));
    QCOMPARE(dock.panelCount(), 1);
    QVERIFY(dock.panelWidget(QStringLiteral("org.alpha"), QStringLiteral("summary")) == nullptr);
    QVERIFY(dock.panelWidget(QStringLiteral("org.beta"), QStringLiteral("summary")) != nullptr);
  }

  void testCommandPaletteDialogSurvivesMainWindowDestruction() {
    QPointer<gridlock::ui::CommandPaletteDialog> dlgGuard;
    auto dlg = std::make_unique<gridlock::ui::CommandPaletteDialog>();
    dlgGuard = dlg.get();
    QPointer<gridlock::ui::MainWindow> mwGuard;
    {
      auto mw = std::make_unique<gridlock::ui::MainWindow>();
      mwGuard = mw.get();
      dlg->populateFromMainWindow(mw.get());
      mw->close();
    }
    QVERIFY(mwGuard.isNull());
    QVERIFY(!dlgGuard.isNull());
    // Triggering theme items after MainWindow destruction must be safe (guarded by QPointer<MainWindow>).
    dlg->setFilterText(QStringLiteral("Theme:"));
    QCoreApplication::processEvents();
    const int themeMatches = dlg->resultCount();
    QVERIFY(themeMatches >= 0);
    if (themeMatches > 0) {
      dlg->setSelectedIndex(0);
      dlg->triggerSelected();
      QCoreApplication::processEvents();
    }
    QVERIFY(!dlgGuard.isNull());
    QCOMPARE(dlg->resultCount(), themeMatches);
    dlg->setFilterText(QStringLiteral(""));
    QCoreApplication::processEvents();
    QVERIFY(dlg->findChild<QLineEdit*>() != nullptr);
    QVERIFY(dlg->findChild<QListWidget*>() != nullptr);
    dlg.reset();
    QVERIFY(dlgGuard.isNull());
  }

  void testDisabledFeatureGatingInMenuAndCommandPalette() {
    auto mw = std::make_unique<gridlock::ui::MainWindow>();
    auto* reloadAct = mw->findChild<QAction*>(QStringLiteral("actionReloadInitLua"));
    auto* openAct = mw->findChild<QAction*>(QStringLiteral("actionOpenOrCreateInitLua"));
    QVERIFY(reloadAct != nullptr);
    QVERIFY(openAct != nullptr);

    gridlock::ui::CommandPaletteDialog palette;
    palette.populateFromMainWindow(mw.get());
    palette.openWithScope(gridlock::ui::CommandPaletteDialog::Scope::Actions,
                          QStringLiteral("init.lua"));
    QCoreApplication::processEvents();

#if !(defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA)
    QVERIFY(!reloadAct->isEnabled());
    QVERIFY(!reloadAct->isVisible());
    QVERIFY(!openAct->isEnabled());
    QVERIFY(!openAct->isVisible());
    QVERIFY(!reloadAct->toolTip().trimmed().isEmpty());
    QVERIFY(!openAct->toolTip().trimmed().isEmpty());
    QCOMPARE(palette.resultCount(), 0);
#else
    QVERIFY(reloadAct->isEnabled());
    QVERIFY(reloadAct->isVisible());
    QVERIFY(openAct->isEnabled());
    QVERIFY(openAct->isVisible());
    QVERIFY(palette.resultCount() >= 2);
#endif
    mw->close();

    gridlock::ui::DocsetSettingsPage docsetPage;
    auto* docDirEdit = docsetPage.findChild<QLineEdit*>(QStringLiteral("docsetDirectoryEdit"));
    auto* docBrowse = docsetPage.findChild<QPushButton*>(QStringLiteral("docsetBrowseBtn"));
    QVERIFY(docDirEdit != nullptr && docBrowse != nullptr);
    const bool sqlAvail = gridlock::core::DocsetManager::isSqlIndexingAvailable();
    QCOMPARE(docDirEdit->isEnabled(), sqlAvail);
    QCOMPARE(docBrowse->isEnabled(), sqlAvail);
    docsetPage.applySettings();

    gridlock::ui::CaliperProfilerView calView;
    auto* svgBtn = calView.findChild<QPushButton*>(QStringLiteral("caliperProfExportSvgBtn"));
    QVERIFY(svgBtn != nullptr);
    const bool svgAvail = gridlock::ui::TimingPlotCanvasWidget::isSvgExportAvailable();
    QCOMPARE(svgBtn->isEnabled(), svgAvail);
    QCOMPARE(!svgBtn->isHidden(), svgAvail);
    QVERIFY(!svgBtn->toolTip().trimmed().isEmpty());
  }

  void testProjectExplorerWidgetReloadStyleAndCleanTeardown() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    QPointer<gridlock::ui::ProjectExplorerWidget> explorerGuard;
    {
      gridlock::ui::ProjectExplorerWidget explorer;
      explorerGuard = &explorer;
      explorer.setRootPath(wsDir.path());
      const QString expectedRoot = QFileInfo(wsDir.path()).canonicalFilePath();
      QCOMPARE(QFileInfo(explorer.rootPath()).canonicalFilePath(), expectedRoot);
      explorer.reloadStyle();
      const QString firstStyle = explorer.styleSheet();
      explorer.reloadStyle();
      QCoreApplication::processEvents();
      QCOMPARE(explorer.styleSheet(), firstStyle);
      QCOMPARE(QFileInfo(explorer.rootPath()).canonicalFilePath(), expectedRoot);
      QVERIFY(!explorerGuard.isNull());
    }
    QCoreApplication::processEvents();
    QVERIFY(explorerGuard.isNull());
  }

  void testConditionalBreakpointCompletionPreservesEarlierMemberClauses() {
    gridlock::ui::ConditionalBreakpointDialog dlg(QStringLiteral("data[i].x > 0 && ran"));
    dlg.applyCompletionItem(QStringLiteral("rank"));
    QCOMPARE(dlg.condition(), QStringLiteral("data[i].x > 0 && rank"));

    gridlock::ui::ConditionalBreakpointDialog dlgArrow(QStringLiteral("ptr->val == 1 || ns::fo"));
    dlgArrow.applyCompletionItem(QStringLiteral("foo"));
    QCOMPARE(dlgArrow.condition(), QStringLiteral("ptr->val == 1 || ns::foo"));

    gridlock::ui::ConditionalBreakpointDialog dlgMember(QStringLiteral("data[i]."));
    dlgMember.applyCompletionItem(QStringLiteral("coords"));
    QCOMPARE(dlgMember.condition(), QStringLiteral("data[i].coords"));
  }

  void testDifferentialGridNegativeRankGuardAndDeterministicConsensus() {
    gridlock::ui::DifferentialGrid grid;
    grid.addVariableColumn(QStringLiteral("x"));
    const QString row0Col0Before = grid.item(0, 0) ? grid.item(0, 0)->text() : QString();

    // Negative rankId must be ignored without corrupting row 0 or leaking items.
    grid.updateVariableDisplay(-1, QStringLiteral("x"), QStringLiteral("BAD"));
    grid.updateVariableDisplay(-5, QStringLiteral("x"), QStringLiteral("BAD2"));
    grid.setVariableData(-1, {{QStringLiteral("x"), QStringLiteral("BAD3")}});
    QCOMPARE(grid.item(0, 0) ? grid.item(0, 0)->text() : QString(), row0Col0Before);
    QVERIFY(!grid.item(0, 1) || grid.item(0, 1)->text() != QStringLiteral("BAD"));

    // Equal 2-vs-2 split must break ties deterministically in favor of rank 0 ("10").
    grid.updateVariableDisplay(0, QStringLiteral("x"), QStringLiteral("10"));
    grid.updateVariableDisplay(1, QStringLiteral("x"), QStringLiteral("10"));
    grid.updateVariableDisplay(2, QStringLiteral("x"), QStringLiteral("20"));
    grid.updateVariableDisplay(3, QStringLiteral("x"), QStringLiteral("20"));
    const QString tipRank0Before = grid.item(1, 1)->toolTip();
    const QString tipRank2Before = grid.item(3, 1)->toolTip();
    QVERIFY(tipRank0Before.contains(QStringLiteral("Matches consensus (10)")));
    QVERIFY(tipRank2Before.contains(QStringLiteral("Consensus: 10 (DIVERGENT)")));

    grid.reloadStyle();
    QCOMPARE(grid.item(1, 1)->toolTip(), tipRank0Before);
    QCOMPARE(grid.item(3, 1)->toolTip(), tipRank2Before);
  }

  void testArrayPlotSliceInclusiveRangeOverflowClamping() {
    const auto clamped = gridlock::ui::parseArraySliceExpression(QStringLiteral("arr[0..2147483647]"));
    QVERIFY(clamped.hasSlice);
    QCOMPARE(clamped.baseExpression, QStringLiteral("arr"));
    QCOMPARE(clamped.offset, 0);
    QCOMPARE(clamped.stride, 1);
    QCOMPARE(clamped.count, (std::numeric_limits<int>::max)());

    const auto overflowInput = gridlock::ui::parseArraySliceExpression(QStringLiteral("arr[0..999999999999]"));
    QVERIFY(!overflowInput.hasSlice);
  }

  void testTreeSitterServiceDetachResetsLastAppliedRevision() {
    gridlock::core::editor::BufferEngine engine;
    engine.load_text("int main() { return 0; }\n");
    gridlock::services::editor::TreeSitterService svc;
    svc.set_language(gridlock::services::editor::EditorLanguage::Cpp);
    svc.attach(&engine, nullptr);
    QTRY_COMPARE_WITH_TIMEOUT(svc.last_applied_revision(), engine.revision(), 3000);
    svc.detach();
    QCOMPARE(svc.last_applied_revision(), UINT64_MAX);
  }

  void testAppearanceSettingsPageAndSourceCodeViewNullSafety() {
    gridlock::ui::AppearanceSettingsPage page;
    QVERIFY(!page.selectedTheme().isEmpty());
    const bool initialDark = page.isDarkMode();
    page.revertThemePreview();
    QCOMPARE(page.isDarkMode(), initialDark);

    gridlock::ui::SourceCodeView view;
    view.setPlainText(QStringLiteral("int a = 1;\nint b = 2;\n"));
    const QRect curRect = view.cursorRect();
    const QRect lineRect = view.lineCursorRect(2);
    QVERIFY(curRect.height() >= 0);
    QVERIFY(lineRect.height() >= 0);
    view.ensureCursorVisible();
    view.centerCursor();
  }

  void testWcagContrastHighContrastCatalogAndLiveChromeRefresh() {
    using TM = gridlock::core::managers::ThemeManager;
    using TP = TM::ThemePalette;
    auto& tm = TM::instance();
    const QString prevTheme = tm.activeThemeId().isEmpty() ? QStringLiteral("gridlock_slate") : tm.activeThemeId();
    struct ThemeRestoreGuard {
      QString saved;
      ~ThemeRestoreGuard() {
        TM::instance().applyTheme(saved, false);
      }
    } restoreGuard{prevTheme};

    const QStringList catalogIds = tm.availableThemeIds();
    QVERIFY(catalogIds.contains(QStringLiteral("high_contrast_dark")));
    QVERIFY(catalogIds.contains(QStringLiteral("high_contrast_light")));

    const TP slatePal = TM::paletteForTheme(QStringLiteral("gridlock_slate"));
    for (const char* accent : {"#fabd2f", "#ffb000", "#00d2b4", "#ffd866", "#528bff", "#5e81ac", "#0969da", "#005fb8"}) {
      const QString bgHex = QString::fromLatin1(accent);
      const QString fgHex = slatePal.contrastTextFor(bgHex);
      QVERIFY2(TP::wcagContrastRatio(QColor(bgHex), QColor(fgHex)) >= 4.5,
               qPrintable(QStringLiteral("Accent %1 -> %2 failed WCAG 4.5:1").arg(bgHex, fgHex)));
    }

    QStringList allAuditIds = catalogIds;
    for (const char* extra : {"gridlock_obsidian", "gridlock_cobalt", "monokai_pro", "solarized_dark", "terminal_amber", "github_light", "paper_nord"}) {
      const QString id = QString::fromLatin1(extra);
      if (!allAuditIds.contains(id)) allAuditIds.append(id);
    }
    for (const QString& tid : allAuditIds) {
      const TP p = TM::paletteForTheme(tid);
      QVERIFY2(TP::wcagContrastRatio(QColor(p.textHex), QColor(p.canvasHex)) >= 4.5, qPrintable(tid + QStringLiteral(" text/canvas")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.textHex), QColor(p.headerHex)) >= 4.5, qPrintable(tid + QStringLiteral(" text/header")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.mutedTextHex), QColor(p.canvasHex)) >= 4.5, qPrintable(tid + QStringLiteral(" muted/canvas")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.mutedTextHex), QColor(p.headerHex)) >= 4.5, qPrintable(tid + QStringLiteral(" muted/header")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.selectionTextHex), QColor(p.selectionBgHex)) >= 4.5, qPrintable(tid + QStringLiteral(" selection")));
      QVERIFY2(TP::wcagContrastRatio(QColor(p.accentTextHex), QColor(p.accentHex)) >= 4.5, qPrintable(tid + QStringLiteral(" accent")));
    }

    tm.applyTheme(QStringLiteral("gruvbox_dark"), false);
    const TP gruvboxPal = TM::paletteForTheme(QStringLiteral("gruvbox_dark"));
    QCOMPARE(qApp->palette().color(QPalette::HighlightedText), QColor(gruvboxPal.accentTextHex));
    QVERIFY(TP::wcagContrastRatio(QColor(gruvboxPal.accentHex), qApp->palette().color(QPalette::HighlightedText)) >= 4.5);

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    auto* debugRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Debug"));
    auto* launchPanel = mw.findChild<QWidget*>(QStringLiteral("toolbarLaunchOptionsPanel"));
    auto* restartBanner = mw.findChild<QFrame*>(QStringLiteral("mainWindowPluginRestartBanner"));
    auto* asmBadge = mw.findChild<QLabel*>(QStringLiteral("toolbarAsmStepBadge"));
    auto* hoverTip = mw.findChild<QLabel*>(QStringLiteral("plainJaneTooltip"));
    QVERIFY(debugRailBtn && launchPanel && restartBanner && asmBadge && hoverTip);

    const QImage darkRailImg = debugRailBtn->icon().pixmap(QSize(16, 16), 2.0).toImage();
    QCOMPARE(darkRailImg.size(), QSize(32, 32));

    tm.applyTheme(QStringLiteral("daylight_light"), false);
    QApplication::processEvents();
    const TP lightPal = TM::paletteForTheme(QStringLiteral("daylight_light"));
    const QImage lightRailImg = debugRailBtn->icon().pixmap(QSize(16, 16), 2.0).toImage();
    QCOMPARE(lightRailImg.size(), QSize(32, 32));
    QVERIFY(lightRailImg != darkRailImg);
    QVERIFY(launchPanel->styleSheet().contains(lightPal.headerHex, Qt::CaseInsensitive));
    QVERIFY(restartBanner->styleSheet().contains(lightPal.warningBgHex, Qt::CaseInsensitive));
    QVERIFY(asmBadge->styleSheet().contains(lightPal.surfaceHex, Qt::CaseInsensitive));

    gridlock::GdbRankCoordinator coord;
    mw.setCoordinator(&coord);
    emit coord.hoverEvaluationComplete(QStringLiteral("vec"), QString(220, QLatin1Char('x')), QPoint(120, 120));
    QVERIFY(hoverTip->wordWrap());
    QCOMPARE(hoverTip->maximumWidth(), 480);
    QVERIFY(hoverTip->width() <= 480);
    QVERIFY(hoverTip->styleSheet().contains(lightPal.surfaceHex, Qt::CaseInsensitive));
    hoverTip->hide();
    mw.setCoordinator(nullptr);
  }

  void testStatusBarMessageVisibilityAndFontScaledToolbarDockMetrics() {
    QSettings initSettings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int savedUiPt = initSettings.value(QStringLiteral("appearance/ui_font_size"), 10).toInt();
    const int savedCodePt = initSettings.value(QStringLiteral("appearance/code_font_size"), 10).toInt();

    gridlock::ui::MainWindow mw;
    struct FontRestoreGuard {
      gridlock::ui::MainWindow* win;
      int uiPt;
      int codePt;
      ~FontRestoreGuard() {
        if (win) win->applyTypographySettings(QString(), uiPt, QString(), codePt);
      }
    } fontGuard{&mw, savedUiPt, savedCodePt};

    mw.applyTypographySettings(QString(), 10, QString(), 10);
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    QStatusBar* bar = mw.statusBar();
    auto* telemetry = mw.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
    QVERIFY(bar && telemetry);
    QCOMPARE(telemetry->sizePolicy().horizontalPolicy(), QSizePolicy::Ignored);
    QCOMPARE(telemetry->minimumWidth(), 0);
    QVERIFY(telemetry->isVisible());
    QVERIFY(!telemetry->text().isEmpty());
    QCOMPARE(telemetry->toolTip(), telemetry->text());

    bar->showMessage(QStringLiteral("Workspace snapshot saved"), 5000);
    QApplication::processEvents();
    QCOMPARE(bar->currentMessage(), QStringLiteral("Workspace snapshot saved"));
    QVERIFY(!telemetry->isVisible());

    bar->clearMessage();
    QApplication::processEvents();
    QVERIFY(bar->currentMessage().isEmpty());
    QVERIFY(telemetry->isVisible());

    const QString fullBeforeNarrow = telemetry->text();
    const QFontMetrics telemetryFm(telemetry->font());
    const int fullTextW = telemetryFm.horizontalAdvance(fullBeforeNarrow);
    const int minVisibleW = (std::max)(24, telemetryFm.horizontalAdvance(QStringLiteral("ARCH...")));
    QVERIFY(fullTextW > minVisibleW);
    const int targetContentW = (std::clamp)(fullTextW / 3, minVisibleW, fullTextW - 1);
    const int overheadW = (std::max)(0, telemetry->width() - telemetry->contentsRect().width());
    const int narrowW = targetContentW + overheadW;
    telemetry->setMaximumWidth(narrowW);
    telemetry->resize(narrowW, telemetry->height());
    QApplication::processEvents();
    QCOMPARE(telemetry->text(), fullBeforeNarrow);
    QCOMPARE(telemetry->toolTip(), fullBeforeNarrow);
    const QString elidedProp = telemetry->property("gl_elided_text").toString();
    QVERIFY(!elidedProp.isEmpty() && elidedProp.size() < fullBeforeNarrow.size());
    telemetry->setMaximumWidth(QWIDGETSIZE_MAX);

    auto* mainTb = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
    auto* targetSel = mw.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector"));
    auto* launchCfgSel = mw.findChild<QComboBox*>(QStringLiteral("toolbarLaunchConfigSelector"));
    auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
    auto* scopeCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarExecutionScopeCombo"));
    auto* seekBar = mw.findChild<QLineEdit*>(QStringLiteral("cutterSeekBar"));
    QVERIFY(mainTb && targetSel && launchCfgSel && rankSpin && scopeCombo && seekBar);
    QCOMPARE(mainTb->maximumHeight(), QWIDGETSIZE_MAX);
    QVERIFY(seekBar->minimumWidth() >= 60 && seekBar->maximumWidth() >= 150);
    QVERIFY(launchCfgSel->width() >= 96);

    QDockWidget* sampleDock = nullptr;
    QToolButton* sampleFloatBtn = nullptr;
    for (auto* d : mw.findChildren<QDockWidget*>()) {
      if (d && d->titleBarWidget() && d->titleBarWidget()->objectName() == QLatin1String("customDockHeader")) {
        auto* lbl = d->titleBarWidget()->findChild<QLabel*>();
        auto* fb = d->titleBarWidget()->findChild<QToolButton*>(QStringLiteral("dockFloatBtn"));
        if (lbl && fb && lbl->text().size() >= 12) {
          sampleDock = d;
          sampleFloatBtn = fb;
          break;
        }
      }
    }
    QVERIFY(sampleDock && sampleFloatBtn);

    const int baseTbMinH = mainTb->minimumHeight();
    const int baseCtrlH = targetSel->height();
    const int baseTargetW = targetSel->width();
    const int baseLaunchW = launchCfgSel->width();
    const int baseRankW = rankSpin->width();
    const int baseScopeW = scopeCombo->width();
    const int baseSeekMinW = seekBar->minimumWidth();
    const int baseSeekMaxW = seekBar->maximumWidth();
    const int baseDockMinW = sampleDock->minimumWidth();
    sampleFloatBtn->ensurePolished();
    const int baseFloatBtnMinW = sampleFloatBtn->minimumWidth();

    mw.applyTypographySettings(QString(), 16, QString(), 10);
    QApplication::processEvents();
    sampleFloatBtn->ensurePolished();
    QCOMPARE(mainTb->maximumHeight(), QWIDGETSIZE_MAX);
    QVERIFY(mainTb->minimumHeight() > baseTbMinH);
    QVERIFY(targetSel->height() > baseCtrlH);
    QVERIFY(targetSel->width() > baseTargetW);
    QVERIFY(launchCfgSel->width() > baseLaunchW);
    QVERIFY(rankSpin->width() > baseRankW);
    QVERIFY(scopeCombo->width() > baseScopeW);
    QVERIFY(seekBar->minimumWidth() > baseSeekMinW);
    QVERIFY(seekBar->maximumWidth() > baseSeekMaxW);
    QVERIFY(sampleDock->minimumWidth() > baseDockMinW);
    QVERIFY(sampleFloatBtn->minimumWidth() > baseFloatBtnMinW);

    mw.applyTypographySettings(QString(), 10, QString(), 10);
    QApplication::processEvents();
    sampleFloatBtn->ensurePolished();
    QCOMPARE(mainTb->minimumHeight(), baseTbMinH);
    QCOMPARE(targetSel->height(), baseCtrlH);
    QCOMPARE(targetSel->width(), baseTargetW);
    QCOMPARE(launchCfgSel->width(), baseLaunchW);
    QCOMPARE(rankSpin->width(), baseRankW);
    QCOMPARE(scopeCombo->width(), baseScopeW);
    QCOMPARE(seekBar->minimumWidth(), baseSeekMinW);
    QCOMPARE(seekBar->maximumWidth(), baseSeekMaxW);
    QCOMPARE(sampleDock->minimumWidth(), baseDockMinW);
    QCOMPARE(sampleFloatBtn->minimumWidth(), baseFloatBtnMinW);

    QComboBox wideCombo(&mw);
    wideCombo.resize(140, 26);
    wideCombo.addItem(QString(420, QLatin1Char('M')));
    wideCombo.show();
    QEvent polishEv(QEvent::Polish);
    QCoreApplication::sendEvent(&wideCombo, &polishEv);
    QVERIFY(wideCombo.view() != nullptr);
    QCOMPARE(wideCombo.view()->textElideMode(), Qt::ElideMiddle);
    if (QScreen* scr = wideCombo.screen() ? wideCombo.screen() : QGuiApplication::primaryScreen()) {
      const int maxAllowed = (std::max)(wideCombo.width(), (scr->availableGeometry().width() * 60) / 100);
      QVERIFY2(wideCombo.view()->minimumWidth() <= maxAllowed,
               qPrintable(QStringLiteral("Combo popup minW=%1 exceeded 60%% screen cap=%2")
                              .arg(wideCombo.view()->minimumWidth())
                              .arg(maxAllowed)));
    }
    wideCombo.hide();
    mw.hide();
  }

  void testProjectExplorerInlineNewFileAndFolder() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    gridlock::ui::ProjectExplorerWidget explorer;
    explorer.setRootPath(tmp.path());
    explorer.resize(320, 420);
    explorer.show();
    QCoreApplication::processEvents();

    QMenu menu;
    explorer.populateTreeContextMenu(&menu, QModelIndex());
    auto* newFolderAct = menu.findChild<QAction*>(QStringLiteral("explorerNewFolderAction"));
    auto* newSourceAct = menu.findChild<QAction*>(QStringLiteral("explorerNewSourceFileAction"));
    QVERIFY(newFolderAct != nullptr);
    QVERIFY(newSourceAct != nullptr);

    newFolderAct->trigger();
    QCoreApplication::processEvents();
    QVERIFY(explorer.isInlineCreateActive());
    QVERIFY(QApplication::activeModalWidget() == nullptr);
    QLineEdit* edit = explorer.inlineCreateLineEdit();
    QVERIFY(edit != nullptr);
    edit->setText(QStringLiteral("inline_dir"));
    QTest::keyClick(edit, Qt::Key_Return);
    QCoreApplication::processEvents();
    QVERIFY(!explorer.isInlineCreateActive());
    QVERIFY(QFileInfo(tmp.filePath(QStringLiteral("inline_dir"))).isDir());

    newSourceAct->trigger();
    QCoreApplication::processEvents();
    QVERIFY(explorer.isInlineCreateActive());
    edit = explorer.inlineCreateLineEdit();
    QVERIFY(edit != nullptr);
    edit->setText(QStringLiteral("inline_src.cpp"));
    QTest::keyClick(edit, Qt::Key_Return);
    QCoreApplication::processEvents();
    QVERIFY(!explorer.isInlineCreateActive());
    QVERIFY(QFileInfo(tmp.filePath(QStringLiteral("inline_src.cpp"))).isFile());

    newSourceAct->trigger();
    QCoreApplication::processEvents();
    QVERIFY(explorer.isInlineCreateActive());
    edit = explorer.inlineCreateLineEdit();
    QVERIFY(edit != nullptr);
    edit->setText(QStringLiteral("cancelled_file.cpp"));
    QTest::keyClick(edit, Qt::Key_Escape);
    QCoreApplication::processEvents();
    QVERIFY(!explorer.isInlineCreateActive());
    QVERIFY(!QFileInfo::exists(tmp.filePath(QStringLiteral("cancelled_file.cpp"))));
  }

  void testExitConfirmationDontShowAgainPersistence() {
    QTemporaryDir tmpCfg;
    QVERIFY(tmpCfg.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", tmpCfg.path().toUtf8());

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setConfirmQuitEnabled(true);
    QVERIFY(cfg.confirmQuitEnabled());

    {
      gridlock::ui::MainWindow mw;
      mw.setProperty("gl_force_exit_confirm", true);
      mw.show();
      QCoreApplication::processEvents();

      // 1. Check "Do not show again" and click No: must cancel close and NOT suppress future prompts.
      bool sawDialog1 = false;
      QTimer::singleShot(30, &mw, [&]() {
        for (QWidget* w : QApplication::topLevelWidgets()) {
          auto* box = qobject_cast<QMessageBox*>(w);
          if (!box || box->objectName() != QStringLiteral("exitConfirmDialog")) continue;
          sawDialog1 = true;
          if (QCheckBox* chk = box->checkBox()) chk->setChecked(true);
          if (QAbstractButton* noBtn = box->button(QMessageBox::No)) noBtn->click();
          break;
        }
      });
      QCloseEvent ev1;
      QCoreApplication::sendEvent(&mw, &ev1);
      QVERIFY(sawDialog1);
      QVERIFY(!ev1.isAccepted());
      QVERIFY2(cfg.confirmQuitEnabled(), "Clicking No must not persist exit prompt suppression");

      // 2. Check "Do not show again" and click Yes: must persist suppression before close completes.
      bool sawDialog2 = false;
      QTimer::singleShot(30, &mw, [&]() {
        for (QWidget* w : QApplication::topLevelWidgets()) {
          auto* box = qobject_cast<QMessageBox*>(w);
          if (!box || box->objectName() != QStringLiteral("exitConfirmDialog")) continue;
          sawDialog2 = true;
          if (QCheckBox* chk = box->checkBox()) chk->setChecked(true);
          if (QAbstractButton* yesBtn = box->button(QMessageBox::Yes)) yesBtn->click();
          break;
        }
      });
      QCloseEvent ev2;
      QCoreApplication::sendEvent(&mw, &ev2);
      QVERIFY(sawDialog2);
      QVERIFY(ev2.isAccepted());
      QVERIFY2(!cfg.confirmQuitEnabled(), "Clicking Yes with Do not show again checked must persist suppression");
    }

    // 3. Subsequent close skips the dialog cleanly because confirmQuitEnabled() is now false.
    {
      gridlock::ui::MainWindow mw2;
      mw2.setProperty("gl_force_exit_confirm", true);
      mw2.show();
      QCoreApplication::processEvents();
      QCloseEvent ev3;
      QCoreApplication::sendEvent(&mw2, &ev3);
      QVERIFY(ev3.isAccepted());
    }

    cfg.setConfirmQuitEnabled(true);
    if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
  }
};

QTEST_MAIN(TestUiModelsAndTeardown)
#include "test_ui_models_and_teardown.moc"
