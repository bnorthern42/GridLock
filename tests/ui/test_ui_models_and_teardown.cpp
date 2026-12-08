/**
 * @file test_ui_models_and_teardown.cpp
 * @brief Headless Qt regression tests for tree model invariants (`D-001`, `D-002`, `D-003`),
 *        stale build process isolation (`D-009`), and `ArrayPlotDialog` teardown (`D-029`).
 */

#include <QColor>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include <cstring>
#include <limits>
#include <memory>

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "core/plugins/ui_surfaces/PluginPanelModel.hpp"
#include "ui/dialogs/calculator/CalculatorEngine.hpp"
#include "ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "ui/dialogs/plotter/TensorSliceTableModel.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"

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

    // Cancel build #1 and immediately start build #2; stale finished from #1 must not kill #2.
    dock.cancelBuild();
    QVERIFY(!dock.isBuildRunning());

    gridlock::core::BuildCommandSpec fastSpec;
    fastSpec.shellCommand = QStringLiteral("sleep 0.15; echo REPLACEMENT_BUILD_OK");
    dock.startBuildCommand(fastSpec, QStringLiteral("Fast Build"));
    QVERIFY(dock.isBuildRunning());

    QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 5000);
    QVERIFY2(finishedSpy.at(0).at(0).toBool(),
             "Replacement build must succeed unaffected by cancelled previous QProcess");
    QCOMPARE(finishedSpy.at(0).at(1).toInt(), 0);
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
};

QTEST_MAIN(TestUiModelsAndTeardown)
#include "test_ui_models_and_teardown.moc"
