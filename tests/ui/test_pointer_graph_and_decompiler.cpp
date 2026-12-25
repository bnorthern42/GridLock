/**
 * @file test_pointer_graph_and_decompiler.cpp
 * @brief Offscreen hardening tests for PointerGraphEvaluator/Layout (Row #40)
 *        and DisassemblyDecompiler/XrefInspectorDialog (Row #41).
 */

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cmath>
#include <cstdint>

#include "core/hpc/IBackendCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/debugger/XrefInspectorDialog.hpp"
#include "ui/dialogs/graph/PointerGraphDialog.hpp"
#include "ui/dialogs/graph/PointerGraphLayout.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"

namespace {

class StubPointerCoordinator final : public IBackendCoordinator {
 public:
  explicit StubPointerCoordinator(QObject* parent = nullptr) : IBackendCoordinator(parent) {}
  QString activeEngineName() const override { return QStringLiteral("gdb"); }
  void launchParallelSession(const QString&, int) override {}
  bool attachToProcess(qint64) override { return false; }
  void stepInto(int) override {}
  void stepInstruction(int) override {}
  void stepOver(int) override {}
  void stepOut(int) override {}
  void continueExecution(int) override {}
  void pauseExecution(int) override {}
  void evaluateExpression(int, const QString&) override {}
  void readMemory(int, const QString&, int) override {}
  void terminateSession() override {}
  void setBreakpoint(const QString&, int, const QString&, int) override {}
  void removeBreakpoint(const QString&, int) override {}
  void clearBreakpoints() override {}
  QString currentBinaryPath() const override { return QString(); }
  qint64 pidForRank(int) const override { return 0; }
  int processCount() const override { return 1; }
  void requestVariableChildren(int rank, const QString& expression) override {
    requestedChildren.append(QStringLiteral("%1:%2").arg(rank).arg(expression));
  }
  QStringList requestedChildren;
};

}  // namespace

class TestPointerGraphAndDecompiler : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::s_configDirOverride().clear();
    gridlock::core::ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  }

  void testPointerGraphCyclesSelfLoopsAndDoublyLinkedList() {
    using namespace gridlock::ui;

    // 1. Pure layout + cycle analysis: self-loop and doubly linked list.
    {
      QVector<PointerLayoutNode> nodes = {
          {QStringLiteral("self"), QSizeF(290.0, 90.0), true, false, QPointF()},
      };
      QVector<PointerLayoutEdge> edges = {{0, 0, 0}};
      const auto layout = computeLayeredDagLayout(nodes, edges, false);
      QCOMPARE(layout.positions.size(), 1);
      QVERIFY(std::isfinite(layout.positions[0].x()) && std::isfinite(layout.positions[0].y()));
      const auto analysis = analyzeCyclesAndAliases(1, edges, layout.positions);
      QVERIFY(analysis.anyCycleOrAlias);
      QCOMPARE(analysis.edgeIsCycleOrAlias.size(), 1);
      QVERIFY(analysis.edgeIsCycleOrAlias[0]);
    }

    {
      QVector<PointerLayoutNode> nodes = {
          {QStringLiteral("A"), QSizeF(290.0, 90.0), true, false, QPointF()},
          {QStringLiteral("B"), QSizeF(290.0, 90.0), false, false, QPointF()},
          {QStringLiteral("C"), QSizeF(290.0, 90.0), false, false, QPointF()},
      };
      // Doubly linked list: A->B, B->C, B->A (back-edge), C->B (back-edge).
      QVector<PointerLayoutEdge> edges = {
          {0, 1, 0},
          {1, 2, 0},
          {1, 0, 1},
          {2, 1, 1},
      };
      const auto layout = computeLayeredDagLayout(nodes, edges, false);
      QCOMPARE(layout.layers, (QVector<int>{0, 1, 2}));
      for (const QPointF& pt : layout.positions) {
        QVERIFY(std::isfinite(pt.x()) && std::isfinite(pt.y()));
      }
      const auto analysis = analyzeCyclesAndAliases(3, edges, layout.positions);
      QVERIFY(analysis.anyCycleOrAlias);
      QVERIFY(!analysis.edgeIsCycleOrAlias[0]);  // A -> B forward
      QVERIFY(!analysis.edgeIsCycleOrAlias[1]);  // B -> C forward
      QVERIFY(analysis.edgeIsCycleOrAlias[2]);   // B -> A cycle back-edge
      QVERIFY(analysis.edgeIsCycleOrAlias[3]);   // C -> B cycle back-edge
    }

    // 2. End-to-end PointerGraphDialog with self-loop, doubly linked list, expandAllPointersOneHop, and undoClear.
    StubPointerCoordinator stub;
    PointerGraphDialog dlg(&stub);
    dlg.upsertStructNode(QStringLiteral("self_node"), QStringLiteral("Node"), QStringLiteral("0x5000"),
                         {{QStringLiteral("id"), QStringLiteral("1"), QStringLiteral("int")},
                          {QStringLiteral("self"), QStringLiteral("0x5000"), QStringLiteral("Node *")}});
    QVERIFY(dlg.connectPointerField(QStringLiteral("self_node"), QStringLiteral("self"), QStringLiteral("0x5000")));
    QCOMPARE(dlg.nodeCount(), 1);
    QCOMPARE(dlg.edgeCount(), 1);
    QVERIFY(dlg.hasCycleOrSharedAlias());
    QVERIFY(dlg.isEdgeCycleOrAlias(QStringLiteral("self_node"), QStringLiteral("self")));

    dlg.clearGraph();
    QCOMPARE(dlg.nodeCount(), 0);

    // Doubly linked list A <-> B <-> C with address deduplication during bulk one-hop expansion.
    dlg.upsertStructNode(QStringLiteral("head"), QStringLiteral("DNode"), QStringLiteral("0x6000"),
                         {{QStringLiteral("next"), QStringLiteral("0x6040"), QStringLiteral("DNode *")},
                          {QStringLiteral("prev"), QStringLiteral("0x0"), QStringLiteral("DNode *")}});
    dlg.upsertStructNode(QStringLiteral("head->next"), QStringLiteral("DNode"), QStringLiteral("0x6040"),
                         {{QStringLiteral("next"), QStringLiteral("0x6080"), QStringLiteral("DNode *")},
                          {QStringLiteral("prev"), QStringLiteral("0x6000"), QStringLiteral("DNode *")}},
                         QStringLiteral("head"), QStringLiteral("next"));
    dlg.upsertStructNode(QStringLiteral("head->next->next"), QStringLiteral("DNode"), QStringLiteral("0x6080"),
                         {{QStringLiteral("next"), QStringLiteral("0x0"), QStringLiteral("DNode *")},
                          {QStringLiteral("prev"), QStringLiteral("0x6040"), QStringLiteral("DNode *")}},
                         QStringLiteral("head->next"), QStringLiteral("next"));

    stub.requestedChildren.clear();
    dlg.expandAllPointersOneHop();
    // Existing addresses 0x6000/0x6040/0x6080 connect without spawning duplicate nodes or querying null pointers.
    QCOMPARE(dlg.nodeCount(), 3);
    QVERIFY(dlg.hasCycleOrSharedAlias());
    QVERIFY(dlg.isEdgeCycleOrAlias(QStringLiteral("head->next"), QStringLiteral("prev")));
    QVERIFY(dlg.isEdgeCycleOrAlias(QStringLiteral("head->next->next"), QStringLiteral("prev")));
    QVERIFY(stub.requestedChildren.isEmpty());

    // Clear and undoClearGraph restores cyclic doubly linked list intact.
    dlg.clearGraph();
    QCOMPARE(dlg.nodeCount(), 0);
    QVERIFY(dlg.canUndoClear());
    QVERIFY(dlg.undoClearGraph());
    QCOMPARE(dlg.nodeCount(), 3);
    QVERIFY(dlg.hasCycleOrSharedAlias());
  }

  void testPointerGraphNullDanglingAndMaxDepthCaps() {
    using namespace gridlock::ui;

    // 1. Helper classification edge cases.
    QVERIFY(isNullPointerValue(QStringLiteral("0x0")));
    QVERIFY(isNullPointerValue(QStringLiteral("0x0000000000000000")));
    QVERIFY(isNullPointerValue(QStringLiteral("nullptr")));
    QVERIFY(isNullPointerValue(QStringLiteral("NULL")));
    QVERIFY(!isNullPointerValue(QStringLiteral("0x1000")));
    QVERIFY(isVoidPointerType(QStringLiteral("void *")));
    QVERIFY(isVoidPointerType(QStringLiteral("const void *")));
    QVERIFY(!isVoidPointerType(QStringLiteral("int *")));
    QVERIFY(!isPointerTypeString(QStringLiteral("void (*)(int)")));
    QVERIFY(!isExpandableOrPointerField({QStringLiteral("next"), QStringLiteral("0x0"), QStringLiteral("Node *")}));
    QVERIFY(isExpandableOrPointerField({QStringLiteral("next"), QStringLiteral("0x7fff1000"), QStringLiteral("Node *")}));

    // 2. Null, opaque void*, and dangling pointers must not trigger runaway expansion.
    StubPointerCoordinator stub;
    PointerGraphDialog dlg(&stub);
    dlg.setFocusedRank(0);

    dlg.graphExpression(QStringLiteral("null_head"), QStringLiteral("Node *"), QStringLiteral("0x0"));
    QVERIFY(stub.requestedChildren.isEmpty());
    QVERIFY(!dlg.expandNode(QStringLiteral("null_head")));
    QVERIFY(dlg.nodePlaceholderText(QStringLiteral("null_head")).contains(QStringLiteral("null"), Qt::CaseInsensitive));

    dlg.graphExpression(QStringLiteral("opaque_buf"), QStringLiteral("const void *"), QStringLiteral("0x7fff1000"));
    QVERIFY(stub.requestedChildren.isEmpty());
    QVERIFY(!dlg.expandNode(QStringLiteral("opaque_buf")));

    dlg.graphExpression(QStringLiteral("dangling_ptr"), QStringLiteral("Node *"), QStringLiteral("0xdeadbeef"));
    QCOMPARE(stub.requestedChildren.size(), 1);
    // Backend returns empty child list for unreadable/dangling pointer -> NoFields placeholder, no crash.
    dlg.onVariableChildrenUpdated(0, QStringLiteral("*(dangling_ptr)"), QVariantList{});
    QVERIFY(!dlg.nodePlaceholderText(QStringLiteral("dangling_ptr")).isEmpty());

    // 3. Pinned-root cap enforcement (kMaxPinnedRoots = 256).
    PointerGraphDialog capDlg;
    for (int i = 0; i < 270; ++i) {
      capDlg.pinRootExpression(QStringLiteral("root_%1").arg(i));
    }
    QCOMPARE(capDlg.pinnedRootExpressions().size(), 256);

    // 4. Deep chain layout + pruning when root link is severed (nulling head->next).
    PointerGraphDialog chainDlg;
    chainDlg.setPruneUnreferencedEnabled(true);
    constexpr int kDepth = 48;
    for (int i = 0; i < kDepth; ++i) {
      const QString expr = QStringLiteral("c%1").arg(i);
      const QString addr = QStringLiteral("0x%1").arg(0x10000ULL + static_cast<uint64_t>(i) * 0x20ULL, 0, 16);
      const QString nextAddr = (i + 1 < kDepth)
                                   ? QStringLiteral("0x%1").arg(0x10000ULL + static_cast<uint64_t>(i + 1) * 0x20ULL, 0, 16)
                                   : QStringLiteral("0x0");
      const QString parentExpr = (i > 0) ? QStringLiteral("c%1").arg(i - 1) : QString();
      const QString parentField = (i > 0) ? QStringLiteral("next") : QString();
      chainDlg.upsertStructNode(expr, QStringLiteral("ChainNode"), addr,
                                {{QStringLiteral("next"), nextAddr, QStringLiteral("ChainNode *")}},
                                parentExpr, parentField);
    }
    QCOMPARE(chainDlg.nodeCount(), kDepth);
    QCOMPARE(chainDlg.nodeLayer(QStringLiteral("c0")), 0);
    QCOMPARE(chainDlg.nodeLayer(QStringLiteral("c47")), kDepth - 1);

    // Sever c0->next to 0x0; all 47 unreachable descendants must be pruned cleanly.
    chainDlg.upsertStructNode(QStringLiteral("c0"), QStringLiteral("ChainNode"), QStringLiteral("0x10000"),
                              {{QStringLiteral("next"), QStringLiteral("0x0"), QStringLiteral("ChainNode *")}});
    QCOMPARE(chainDlg.nodeCount(), 1);
    QCOMPARE(chainDlg.edgeCount(), 0);
  }

  void testDecompilerComplexCfgLoopsSwitchesAndIndirectJumps() {
    using namespace gridlock::ui;

    DisassemblyView view;
    view.resize(760, 480);

    const QString complexAsm = QStringLiteral(
        "0x00401100 <dispatch_loop+0>: endbr64\n"
        "0x00401104 <dispatch_loop+4>: push  rbp\n"
        "0x00401105 <dispatch_loop+5>: mov   rbp, rsp\n"
        "0x00401108 <dispatch_loop+8>: sub   rsp, 0x20\n"
        "0x0040110c <dispatch_loop+12>: call  0x00401040 <MPI_Init@plt>\n"
        "0x00401111 <dispatch_loop+17>: mov   dword ptr [rbp-0x4], 0x0\n"
        "0x00401118 <dispatch_loop+24>: cmp   dword ptr [rbp-0x4], 0x2\n"
        "0x0040111c <dispatch_loop+28>: jg    0x00401160 <dispatch_loop+96>\n"
        "0x0040111e <dispatch_loop+30>: mov   eax, dword ptr [rbp-0x4]\n"
        "0x00401121 <dispatch_loop+33>: cmp   eax, 0x0\n"
        "0x00401124 <dispatch_loop+36>: je    0x00401134 <dispatch_loop+52>\n"
        "0x00401126 <dispatch_loop+38>: cmp   eax, 0x1\n"
        "0x00401129 <dispatch_loop+41>: je    0x00401144 <dispatch_loop+68>\n"
        "0x0040112b <dispatch_loop+43>: jmp   qword ptr [rax*8+0x402000]\n"
        "0x00401134 <dispatch_loop+52>: add   dword ptr [rbp-0x8], 0x1\n"
        "0x00401138 <dispatch_loop+56>: jmp   0x00401150 <dispatch_loop+80>\n"
        "0x00401144 <dispatch_loop+68>: add   dword ptr [rbp-0x8], 0x2\n"
        "0x00401148 <dispatch_loop+72>: jmp   rbx\n"
        "0x00401150 <dispatch_loop+80>: add   dword ptr [rbp-0x4], 0x1\n"
        "0x00401154 <dispatch_loop+84>: jmp   0x00401118 <dispatch_loop+24>\n"
        "0x00401160 <dispatch_loop+96>: call  0x00401050 <MPI_Finalize@plt>\n"
        "0x00401165 <dispatch_loop+101>: ret\n");

    view.updateDisassembly(complexAsm);
    QVERIFY2(view.basicBlockCount() >= 5, qPrintable(QStringLiteral("blocks=%1").arg(view.basicBlockCount())));
    QVERIFY2(view.branchArcCount() >= 4, qPrintable(QStringLiteral("arcs=%1").arg(view.branchArcCount())));

    const QString cOut = view.decompileToLanguage(QStringLiteral("C"));
    QVERIFY(cOut.contains(QStringLiteral("Heuristic Pseudo-C")));
    QVERIFY(cOut.contains(QStringLiteral("/* unknown signature */ sym.dispatch_loop(...) {")));
    QVERIFY(!cOut.contains(QStringLiteral("int argc, char **argv")));
    QVERIFY(!cOut.contains(QStringLiteral("while (var_4h <= 2)")));
    QVERIFY(!cOut.contains(QStringLiteral("return 0;")));
    QVERIFY(cOut.contains(QStringLiteral("var_4h")));
    QVERIFY(cOut.contains(QStringLiteral("var_8h")));
    QVERIFY(cOut.contains(QStringLiteral("MPI_Init(...);")));
    QVERIFY(cOut.contains(QStringLiteral("if (var_4h > 0x2) goto loc_0x00401160;")));
    QVERIFY(cOut.contains(QStringLiteral("if (eax == 0x0) goto loc_0x00401134;")));
    QVERIFY(cOut.contains(QStringLiteral("if (eax == 0x1) goto loc_0x00401144;")));
    QVERIFY(cOut.contains(QStringLiteral("indirect branch")));
    QVERIFY(cOut.contains(QStringLiteral("MPI_Finalize(...);")));
    QVERIFY(cOut.contains(QStringLiteral("return eax;")));

    const QString cppOut = view.decompileToLanguage(QStringLiteral("C++"));
    QVERIFY(cppOut.contains(QStringLiteral("Heuristic Pseudo-C++")));
    QVERIFY(cppOut.contains(QStringLiteral("MPI_Init(...);")));
    QVERIFY(cppOut.contains(QStringLiteral("MPI_Finalize(...);")));
    QVERIFY(!cppOut.contains(QStringLiteral("#include <mpi.h>")));

    const QString pseudoOut = view.decompileToLanguage(QStringLiteral("Pseudocode"));
    QVERIFY(pseudoOut.contains(QStringLiteral("Heuristic Pseudocode")));
    QVERIFY(pseudoOut.contains(QStringLiteral("proc sym.dispatch_loop(...):")));
    QVERIFY(pseudoOut.contains(QStringLiteral("if (var_4h > 0x2) goto loc_0x00401160")));
    QVERIFY(pseudoOut.contains(QStringLiteral("call MPI_Init(...)")));
    QVERIFY(pseudoOut.contains(QStringLiteral("return eax")));
    QVERIFY(!pseudoOut.contains(QStringLiteral("while (var_4h <= 2) do:")));

    // Bidirectional address <-> decompiler line mapping and instruction patch rollback.
    view.setDecompilerTargetLanguage(QStringLiteral("C"));
    const int initLine = view.addressToDecompilerLine(0x0040110cULL);
    QVERIFY(initLine > 0);
    QCOMPARE(view.decompilerLineToAddress(initLine), 0x0040110cULL);
    QVERIFY(view.selectDecompilerLine(initLine));
    QCOMPARE(view.currentAddress(), 0x0040110cULL);

    QVERIFY(view.patchInstruction(0x00401134ULL, QStringLiteral("90 90")));
    QCOMPARE(view.patchedInstructionCount(), 1);
    QVERIFY(view.toPlainText().contains(QStringLiteral("[PATCHED]")));
    view.revertAllPatches();
    QCOMPARE(view.patchedInstructionCount(), 0);
    QVERIFY(!view.toPlainText().contains(QStringLiteral("[PATCHED]")));
  }

  void testDecompilerArm64PseudocodeAndXrefInspector() {
    using namespace gridlock::ui;

    // 1. ARM64 CFG & Pseudocode output sanity (stp, cbz, bl, b.eq, indirect br x8, loop b, ret).
    DisassemblyView armView;
    const QString arm64Asm = QStringLiteral(
        "0x00402000 <arm_stencil+0>: stp   x29, x30, [sp, #-16]!\n"
        "0x00402004 <arm_stencil+4>: cbz   x0, 0x00402020\n"
        "0x00402008 <arm_stencil+8>: bl    0x00401040 <MPI_Init>\n"
        "0x0040200c <arm_stencil+12>: cmp   w0, #0\n"
        "0x00402010 <arm_stencil+16>: b.eq  0x00402020\n"
        "0x00402014 <arm_stencil+20>: br    x8\n"
        "0x00402018 <arm_stencil+24>: b     0x00402004\n"
        "0x00402020 <arm_stencil+32>: ldp   x29, x30, [sp], #16\n"
        "0x00402024 <arm_stencil+36>: ret\n");

    armView.updateDisassembly(arm64Asm);
    QVERIFY2(armView.basicBlockCount() >= 3, qPrintable(QStringLiteral("armBlocks=%1").arg(armView.basicBlockCount())));
    QVERIFY2(armView.branchArcCount() >= 2, qPrintable(QStringLiteral("armArcs=%1").arg(armView.branchArcCount())));
    QVERIFY(!armView.incomingXrefs(0x00402020ULL).isEmpty());

    const QString armPseudo = armView.decompileToLanguage(QStringLiteral("Pseudocode"));
    QVERIFY(armPseudo.contains(QStringLiteral("Heuristic Pseudocode")));
    QVERIFY(armPseudo.contains(QStringLiteral("proc sym.arm_stencil(...):")));
    QVERIFY(!armPseudo.contains(QStringLiteral("argc, argv")));
    QVERIFY(armPseudo.contains(QStringLiteral("loc_0x00402000:")));
    QVERIFY(armPseudo.contains(QStringLiteral("loc_0x00402020:")));
    QVERIFY(armPseudo.contains(QStringLiteral("if (x0 == 0) goto loc_0x00402020")));
    QVERIFY(armPseudo.contains(QStringLiteral("call MPI_Init(...)")));
    QVERIFY(armPseudo.contains(QStringLiteral("if (w0 == #0) goto loc_0x00402020")));
    QVERIFY(armPseudo.contains(QStringLiteral("  return")));
    QVERIFY(!armPseudo.contains(QStringLiteral("return 0")));
    QVERIFY(armView.addressToDecompilerLine(0x00402024ULL) > 0);

    // 2. XrefInspectorDialog caller/callee filtering, activation, empty/missing-symbol handling, and theme reload.
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString savedTheme = tm.activeThemeId();
    const auto restoreTheme = qScopeGuard([&]() { tm.applyTheme(savedTheme, false); });

    XrefInspectorDialog xrefDlg;
    xrefDlg.setTargetAddress(0x00402000ULL);
    const QVector<XrefRecord> incoming = {
        {0x004010a0ULL, 0x00402000ULL, QStringLiteral("CALL"), QStringLiteral("call"),
         QStringLiteral("call 0x402000 <arm_stencil>"), QStringLiteral("arm_stencil")},
        {0x004010f0ULL, 0x00402000ULL, QStringLiteral("CJMP"), QStringLiteral("b.eq"),
         QStringLiteral("b.eq 0x402000"), QString()},
        {0x00401120ULL, 0x00402000ULL, QStringLiteral("JMP"), QStringLiteral("b"),
         QStringLiteral("b 0x402000"), QString()},
    };
    const QVector<XrefRecord> outgoing = {
        {0x00402008ULL, 0x00401040ULL, QStringLiteral("CALL"), QStringLiteral("bl"),
         QStringLiteral("bl 0x401040 <MPI_Allreduce>"), QStringLiteral("MPI_Allreduce")},
        {0x00402014ULL, 0x00408000ULL, QStringLiteral("DATA"), QStringLiteral("adrp"),
         QStringLiteral("adrp x8, 0x408000 <jump_table>"), QStringLiteral("jump_table")},
    };
    xrefDlg.setXrefs(incoming, outgoing, QStringLiteral("=> 0x00402000 <arm_stencil>: stp x29, x30"));
    QCOMPARE(xrefDlg.incomingRowCount(), 3);
    QCOMPARE(xrefDlg.outgoingRowCount(), 2);
    QVERIFY(xrefDlg.previewText().contains(QStringLiteral("arm_stencil")));

    // Filter by callee symbol, mnemonic, and origin hex address.
    xrefDlg.setFilterText(QStringLiteral("MPI_Allreduce"));
    QCOMPARE(xrefDlg.incomingRowCount(), 0);
    QCOMPARE(xrefDlg.outgoingRowCount(), 1);

    xrefDlg.setFilterText(QStringLiteral("CJMP"));
    QCOMPARE(xrefDlg.incomingRowCount(), 1);
    QCOMPARE(xrefDlg.outgoingRowCount(), 0);

    xrefDlg.setFilterText(QStringLiteral("0x4010a0"));
    QCOMPARE(xrefDlg.incomingRowCount(), 1);
    QCOMPARE(xrefDlg.outgoingRowCount(), 0);

    // Clear filter and verify incoming/outgoing activation signals + out-of-bounds guards.
    xrefDlg.setFilterText(QString());
    QCOMPARE(xrefDlg.incomingRowCount(), 3);
    QCOMPARE(xrefDlg.outgoingRowCount(), 2);

    QSignalSpy actSpy(&xrefDlg, &XrefInspectorDialog::addressActivated);
    QVERIFY(xrefDlg.activateIncomingXref(0));
    QCOMPARE(actSpy.count(), 1);
    QCOMPARE(actSpy.last().at(0).toULongLong(), 0x004010a0ULL);

    QVERIFY(xrefDlg.activateOutgoingXref(0));
    QCOMPARE(actSpy.count(), 2);
    QCOMPARE(actSpy.last().at(0).toULongLong(), 0x00401040ULL);

    QVERIFY(!xrefDlg.activateIncomingXref(-1));
    QVERIFY(!xrefDlg.activateIncomingXref(99));
    QVERIFY(!xrefDlg.activateOutgoingXref(-1));
    QVERIFY(!xrefDlg.activateOutgoingXref(99));
    QCOMPARE(actSpy.count(), 2);

    // Empty / missing-symbol state + light/dark reloadStyle sanity.
    xrefDlg.setTargetAddress(0ULL);
    xrefDlg.setXrefs({}, {}, QString());
    QCOMPARE(xrefDlg.incomingRowCount(), 0);
    QCOMPARE(xrefDlg.outgoingRowCount(), 0);
    QVERIFY(!xrefDlg.activateIncomingXref(0));
    QVERIFY(!xrefDlg.activateOutgoingXref(0));
    xrefDlg.setFilterText(QStringLiteral("missing_symbol_xyz"));
    QCOMPARE(xrefDlg.incomingRowCount(), 0);
    QCOMPARE(xrefDlg.outgoingRowCount(), 0);

    tm.applyTheme(QStringLiteral("daylight_light"), false);
    xrefDlg.reloadStyle();
    QVERIFY(xrefDlg.styleSheet().contains(tm.activePalette().canvasHex, Qt::CaseInsensitive));
  }

  void testDecompilerHonestLiftingTwoDistinctStreams() {
    using namespace gridlock::ui;

    // Stream A: simple leaf arithmetic function (add + ret) with no stack slots or calls.
    DisassemblyView leafView;
    const QString leafAsm = QStringLiteral(
        "0x00403000 <sum_two+0>: mov eax, edi\n"
        "0x00403002 <sum_two+2>: add eax, esi\n"
        "0x00403004 <sum_two+4>: ret\n");
    leafView.updateDisassembly(leafAsm);
    const QString leafC = leafView.decompileToLanguage(QStringLiteral("C"));
    QVERIFY(leafC.contains(QStringLiteral("Heuristic Pseudo-C")));
    QVERIFY(leafC.contains(QStringLiteral("/* unknown signature */ sym.sum_two(...) {")));
    QVERIFY(leafC.contains(QStringLiteral("eax = edi;")));
    QVERIFY(leafC.contains(QStringLiteral("eax += esi;")));
    QVERIFY(leafC.contains(QStringLiteral("return eax;")));
    QVERIFY(!leafC.contains(QStringLiteral("int argc")));
    QVERIFY(!leafC.contains(QStringLiteral("char **argv")));
    QVERIFY(!leafC.contains(QStringLiteral("var_4h")));
    QVERIFY(!leafC.contains(QStringLiteral("while (var_4h <= 2)")));
    QVERIFY(!leafC.contains(QStringLiteral("return 0;")));

    // Stream B: conditional branch + call + unrecognized opcodes (cpuid, vfmadd231pd) + ret.
    DisassemblyView probeView;
    const QString probeAsm = QStringLiteral(
        "0x00404000 <probe_cpu+0>: cmp edi, 0x5\n"
        "0x00404003 <probe_cpu+3>: jne 0x00404014 <probe_cpu+20>\n"
        "0x00404005 <probe_cpu+5>: cpuid\n"
        "0x00404007 <probe_cpu+7>: vfmadd231pd ymm0, ymm1, ymm2\n"
        "0x0040400c <probe_cpu+12>: call 0x00401800 <record_feature>\n"
        "0x00404011 <probe_cpu+17>: xor eax, eax\n"
        "0x00404013 <probe_cpu+19>: ret\n"
        "0x00404014 <probe_cpu+20>: mov eax, 0xffffffff\n"
        "0x00404019 <probe_cpu+25>: ret\n");
    probeView.updateDisassembly(probeAsm);
    const QString probeC = probeView.decompileToLanguage(QStringLiteral("C"));
    QVERIFY(probeC.contains(QStringLiteral("Heuristic Pseudo-C")));
    QVERIFY(probeC.contains(QStringLiteral("/* unknown signature */ sym.probe_cpu(...) {")));
    QVERIFY(probeC.contains(QStringLiteral("if (edi != 0x5) goto loc_0x00404014;")));
    QVERIFY(probeC.contains(QStringLiteral("/* 0x00404005: cpuid */")));
    QVERIFY(probeC.contains(QStringLiteral("/* 0x00404007: vfmadd231pd ymm0, ymm1, ymm2 */")));
    QVERIFY(probeC.contains(QStringLiteral("record_feature(...);")));
    QVERIFY(probeC.contains(QStringLiteral("eax = 0;")));
    QVERIFY(probeC.contains(QStringLiteral("eax = 0xffffffff;")));
    QVERIFY(probeC.contains(QStringLiteral("return eax;")));
    QVERIFY(!probeC.contains(QStringLiteral("int argc")));
    QVERIFY(!probeC.contains(QStringLiteral("while (var_4h <= 2)")));
    QVERIFY(!probeC.contains(QStringLiteral("return 0;")));

    // Unrecognized opcode comment remains bidirectionally mapped to its instruction address.
    const int cpuidLine = probeView.addressToDecompilerLine(0x00404005ULL);
    QVERIFY(cpuidLine > 0);
    QCOMPARE(probeView.decompilerLineToAddress(cpuidLine), 0x00404005ULL);
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestPointerGraphAndDecompiler)
#include "test_pointer_graph_and_decompiler.moc"
