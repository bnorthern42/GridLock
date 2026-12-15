/**
 * @file test_lsp_hierarchy.cpp
 * @brief Unit tests for LSP Call Hierarchy & Type Hierarchy JSON parsing, cycle detection,
 *        lazy tree expansion (`canFetchMore`/`fetchMore`), and explorer mode toggles.
 */

#include "../../src/core/lsp/LspHierarchyTypes.hpp"
#include "../../src/ui/docks/HierarchyExplorerWidget.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTreeView>
#include <QtTest/QtTest>

using namespace gridlock::core;
using namespace gridlock::ui;

class TestLspHierarchy : public QObject {
  Q_OBJECT

 private slots:
  void testCallHierarchyJsonParsingAndFromRanges();
  void testTypeHierarchyJsonParsing();
  void testLazyExpansionAndCycleDetection();
  void testExplorerModeToggleAndJumpSignals();
};

void TestLspHierarchy::testCallHierarchyJsonParsingAndFromRanges() {
  const QJsonObject rootItemObj{
      {QStringLiteral("name"), QStringLiteral("compute_flux")},
      {QStringLiteral("detail"), QStringLiteral("double compute_flux(int)")},
      {QStringLiteral("kind"), 12},
      {QStringLiteral("uri"), QStringLiteral("file:///tmp/solver.cpp")},
      {QStringLiteral("range"),
       QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 10}, {QStringLiteral("character"), 0}}},
                   {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 25}, {QStringLiteral("character"), 1}}}}},
      {QStringLiteral("selectionRange"),
       QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 10}, {QStringLiteral("character"), 7}}},
                   {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 10}, {QStringLiteral("character"), 19}}}}},
      {QStringLiteral("data"), QStringLiteral("clangd-usr-1")},
  };

  const QJsonArray prepArr{rootItemObj};
  const QVector<LspCallHierarchyItem> items = lsp_hierarchy::parseCallHierarchyItems(prepArr);
  QCOMPARE(items.size(), 1);
  QCOMPARE(items[0].name, QStringLiteral("compute_flux"));
  QCOMPARE(items[0].filePath, QStringLiteral("/tmp/solver.cpp"));
  QCOMPARE(items[0].selectionRange.start.line, 10);
  QCOMPARE(items[0].selectionRange.start.character, 7);

  const QJsonObject incomingEdgeObj{
      {QStringLiteral("from"),
       QJsonObject{
           {QStringLiteral("name"), QStringLiteral("step_time")},
           {QStringLiteral("kind"), 6},
           {QStringLiteral("uri"), QStringLiteral("file:///tmp/driver.cpp")},
           {QStringLiteral("range"),
            QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 40}, {QStringLiteral("character"), 0}}},
                        {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 55}, {QStringLiteral("character"), 1}}}}},
           {QStringLiteral("selectionRange"),
            QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 40}, {QStringLiteral("character"), 5}}},
                        {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 40}, {QStringLiteral("character"), 14}}}}},
       }},
      {QStringLiteral("fromRanges"),
       QJsonArray{
           QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 48}, {QStringLiteral("character"), 12}}},
                       {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 48}, {QStringLiteral("character"), 24}}}},
       }},
  };

  const QVector<LspCallHierarchyEdge> incoming =
      lsp_hierarchy::parseCallHierarchyIncomingCalls(QJsonArray{incomingEdgeObj});
  QCOMPARE(incoming.size(), 1);
  QCOMPARE(incoming[0].item.name, QStringLiteral("step_time"));
  QCOMPARE(incoming[0].fromRanges.size(), 1);
  QCOMPARE(incoming[0].fromRanges[0].start.line, 48);
  QCOMPARE(incoming[0].fromRanges[0].start.character, 12);
  const LspPosition jumpPos = incoming[0].preferredJumpPosition();
  QCOMPARE(jumpPos.line, 48);
  QCOMPARE(jumpPos.character, 12);

  const QJsonObject outgoingEdgeObj{
      {QStringLiteral("to"), rootItemObj},
      {QStringLiteral("fromRanges"), QJsonArray{}},
  };
  const QVector<LspCallHierarchyEdge> outgoing =
      lsp_hierarchy::parseCallHierarchyOutgoingCalls(QJsonArray{outgoingEdgeObj});
  QCOMPARE(outgoing.size(), 1);
  QCOMPARE(outgoing[0].item.name, QStringLiteral("compute_flux"));
  QCOMPARE(outgoing[0].preferredJumpPosition().line, 10);
  QCOMPARE(outgoing[0].preferredJumpPosition().character, 7);
}

void TestLspHierarchy::testTypeHierarchyJsonParsing() {
  const QJsonObject typeObj{
      {QStringLiteral("name"), QStringLiteral("SolverBase")},
      {QStringLiteral("detail"), QStringLiteral("class SolverBase")},
      {QStringLiteral("kind"), 5},
      {QStringLiteral("uri"), QStringLiteral("file:///tmp/solver_base.hpp")},
      {QStringLiteral("range"),
       QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 4}, {QStringLiteral("character"), 0}}},
                   {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 20}, {QStringLiteral("character"), 2}}}}},
      {QStringLiteral("selectionRange"),
       QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 4}, {QStringLiteral("character"), 6}}},
                   {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 4}, {QStringLiteral("character"), 16}}}}},
  };

  const QVector<LspTypeHierarchyItem> parsed =
      lsp_hierarchy::parseTypeHierarchyItems(QJsonArray{typeObj});
  QCOMPARE(parsed.size(), 1);
  QCOMPARE(parsed[0].name, QStringLiteral("SolverBase"));
  QCOMPARE(parsed[0].kind, 5);
  QCOMPARE(parsed[0].filePath, QStringLiteral("/tmp/solver_base.hpp"));
}

void TestLspHierarchy::testLazyExpansionAndCycleDetection() {
  HierarchyTreeModel model;
  int fetchCalls = 0;
  uint64_t lastFetchedNodeId = 0;

  LspCallHierarchyItem rootA;
  rootA.name = QStringLiteral("recurse_a");
  rootA.filePath = QStringLiteral("/tmp/rec.cpp");
  rootA.selectionRange = LspRange{{5, 4}, {5, 13}};

  LspCallHierarchyItem childB;
  childB.name = QStringLiteral("helper_b");
  childB.filePath = QStringLiteral("/tmp/rec.cpp");
  childB.selectionRange = LspRange{{15, 4}, {15, 12}};

  model.setExpandFetchers(
      [&](uint64_t nodeId, HierarchyExplorerMode, const LspCallHierarchyItem& item) {
        ++fetchCalls;
        lastFetchedNodeId = nodeId;
        if (item.name == QStringLiteral("recurse_a")) {
          LspCallHierarchyEdge edgeB;
          edgeB.item = childB;
          edgeB.fromRanges.push_back(LspRange{{7, 2}, {7, 10}});
          LspCallHierarchyEdge selfEdge;
          selfEdge.item = rootA;
          selfEdge.fromRanges.push_back(LspRange{{8, 2}, {8, 11}});
          model.fulfillCallChildren(nodeId, {edgeB, selfEdge});
        } else {
          model.fulfillCallChildren(nodeId, {});
        }
      },
      nullptr);

  model.setMode(HierarchyExplorerMode::OutgoingCalls);
  model.setCallRoots({rootA});
  QCOMPARE(model.rowCount(), 1);

  const QModelIndex rootIdx = model.index(0, 0);
  QVERIFY(rootIdx.isValid());
  QVERIFY(model.canFetchMore(rootIdx));
  model.fetchMore(rootIdx);
  QCOMPARE(fetchCalls, 1);
  QVERIFY(lastFetchedNodeId != 0);
  QCOMPARE(model.rowCount(rootIdx), 2);

  const QModelIndex bIdx = model.index(0, 0, rootIdx);
  const QModelIndex cycleIdx = model.index(1, 0, rootIdx);
  QCOMPARE(model.data(bIdx, Qt::DisplayRole).toString(), QStringLiteral("helper_b"));
  QVERIFY(model.canFetchMore(bIdx));

  const auto* cycleNode = model.nodeForIndex(cycleIdx);
  QVERIFY(cycleNode != nullptr);
  QVERIFY(cycleNode->isCycle);
  QVERIFY(!model.canFetchMore(cycleIdx));
  const QModelIndex cycleDetailIdx = model.index(1, 1, rootIdx);
  QVERIFY(model.data(cycleDetailIdx, Qt::DisplayRole).toString().contains(QStringLiteral("recursive cycle")));
}

void TestLspHierarchy::testExplorerModeToggleAndJumpSignals() {
  HierarchyExplorerWidget explorer;
  QSignalSpy jumpSpy(&explorer, &HierarchyExplorerWidget::locationJumpRequested);
  QVERIFY(jumpSpy.isValid());

  auto* model = explorer.model();
  QVERIFY(model != nullptr);

  LspTypeHierarchyItem baseItem;
  baseItem.name = QStringLiteral("BaseMatrix");
  baseItem.filePath = QStringLiteral("/tmp/matrix.hpp");
  baseItem.selectionRange = LspRange{{12, 6}, {12, 16}};

  model->setMode(HierarchyExplorerMode::Supertypes);
  model->setTypeRoots({baseItem});
  QCOMPARE(model->rowCount(), 1);

  auto* tree = explorer.findChild<QTreeView*>();
  QVERIFY(tree != nullptr);
  const QModelIndex idx = model->index(0, 0);
  QMetaObject::invokeMethod(tree, "doubleClicked", Q_ARG(QModelIndex, idx));
  QCOMPARE(jumpSpy.count(), 1);
  QCOMPARE(jumpSpy.at(0).at(0).toString(), QStringLiteral("/tmp/matrix.hpp"));
  QCOMPARE(jumpSpy.at(0).at(1).toInt(), 13);
  QCOMPARE(jumpSpy.at(0).at(2).toInt(), 6);
}

QTEST_MAIN(TestLspHierarchy)
#include "test_lsp_hierarchy.moc"
