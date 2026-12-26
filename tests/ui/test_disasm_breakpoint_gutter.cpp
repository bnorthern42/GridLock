/**
 * @file test_disasm_breakpoint_gutter.cpp
 * @brief Unit and offscreen UI regression tests verifying assembly/disassembly gutter
 *        breakpoint hit-testing, non-instruction header row filtering, GDB/MI resolved-bkpt
 *        reconciliation, and live `tutorial/x86_64_asm_demo.s` stop-address/line alignment.
 */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>

#include "core/binary/ElfBinaryInspector.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/disassembly/DisassemblyCfgBuilder.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using namespace gridlock::ui;

namespace {

class AddressBpSpyCoordinator final : public IBackendCoordinator {
  Q_OBJECT

 public:
  explicit AddressBpSpyCoordinator(QObject* parent = nullptr)
      : IBackendCoordinator(parent) {}

  void stepOver(int) override {}
  void stepInto(int) override {}
  void stepInstruction(int) override {}
  void continueExecution(int) override {}
  void pauseExecution(int) override {}
  void evaluateExpression(int, const QString&) override {}
  void terminateSession() override {}
  void readMemory(int, const QString&, int) override {}
  void launchParallelSession(const QString&, int) override {}
  void setBreakpoint(const QString&, int, const QString&, int) override {}
  void clearBreakpoints() override { addressCalls.clear(); }
  QString activeEngineName() const override { return QStringLiteral("gdb"); }
  qint64 pidForRank(int) const override { return 0; }
  bool attachToProcess(qint64) override { return false; }
  QString currentBinaryPath() const override { return {}; }
  int processCount() const override { return 1; }

  void setAddressBreakpoint(uint64_t address, bool enabled, int /*rankFilter*/) override {
    addressCalls.append(qMakePair(address, enabled));
  }

  QVector<QPair<uint64_t, bool>> addressCalls;
};

}  // namespace

class TestDisasmBreakpointGutter : public QObject {
  Q_OBJECT

 private slots:
  void testRowToAddressAndHeaderFiltering();
  void testDecodedCfgDoesNotCollideWithHeaderRows();
  void testResolvedBreakpointMiParsingAndRelocation();
  void testLazyMainWindowDisassemblyAddressBreakpointWiring();
  void testX86AsmDemoGutterClickMatchesStopAddressAndLine();
};

void TestDisasmBreakpointGutter::testRowToAddressAndHeaderFiltering() {
  DisassemblyView view;
  view.setGraphMode(false);
  view.resize(760, 480);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  // Interleave non-instruction banner/label/blank rows with real instruction rows.
  const QString listing = QStringLiteral(
      "; === section .text ===\n"
      "0000000000401120 <weighted_accumulate>:\n"
      "\n"
      "0x00401120 <weighted_accumulate+0>: push rbp\n"
      "0x00401121 <weighted_accumulate+1>: mov rbp, rsp\n"
      ".Lloop_check:\n"
      "0x00401124 <weighted_accumulate+4>: cmp r8, rsi\n"
      "0x00401127 <weighted_accumulate+7>: jge 0x00401130\n"
      "0x00401130 <weighted_accumulate+16>: ret\n");
  view.updateDisassembly(listing);
  QCoreApplication::processEvents();

  // Verify exact 0-based QTextBlock row mapping skips header/label/blank rows.
  QCOMPARE(view.addressForLine(0), 0ULL);
  QCOMPARE(view.addressForLine(1), 0ULL);
  QCOMPARE(view.addressForLine(2), 0ULL);
  QCOMPARE(view.lineForAddress(0x00401120ULL), 3);
  QCOMPARE(view.lineForAddress(0x00401121ULL), 4);
  QCOMPARE(view.addressForLine(5), 0ULL);
  QCOMPARE(view.lineForAddress(0x00401124ULL), 6);
  QCOMPARE(view.lineForAddress(0x00401127ULL), 7);
  QCOMPARE(view.lineForAddress(0x00401130ULL), 8);

  BranchFlowGutter* gutter = view.gutterWidget();
  QVERIFY(gutter != nullptr);
  QSignalSpy spy(&view, &DisassemblyView::addressBreakpointToggled);

  // Clicking on the non-instruction header row 0 or label row 5 MUST be ignored.
  const QPoint firstInstPt = view.gutterClickPointForAddress(0x00401120ULL);
  QVERIFY(firstInstPt.y() > 0);
  QTest::mouseClick(gutter, Qt::LeftButton, Qt::NoModifier, QPoint(firstInstPt.x(), 4));
  QCOMPARE(spy.count(), 0);
  QVERIFY(view.breakpointAddresses().isEmpty());

  // Clicking directly on instruction 0x00401124 (row 6) toggles that exact address.
  const QPoint cmpPt = view.gutterClickPointForAddress(0x00401124ULL);
  QVERIFY(cmpPt.y() > firstInstPt.y());
  QCOMPARE(view.gutterRowAtY(cmpPt.y()), 6);
  QCOMPARE(view.addressAtGutterY(cmpPt.y()), 0x00401124ULL);

  QTest::mouseClick(gutter, Qt::LeftButton, Qt::NoModifier, cmpPt);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toULongLong(), 0x00401124ULL);
  QCOMPARE(spy.at(0).at(1).toBool(), true);
  QVERIFY(view.hasBreakpointAtAddress(0x00401124ULL));
  QVERIFY(!view.hasBreakpointAtAddress(0x00401120ULL));
  QVERIFY(!view.hasBreakpointAtAddress(0x00401127ULL));

  // Clicking the exact same gutter point again cleanly removes the breakpoint.
  QTest::mouseClick(gutter, Qt::LeftButton, Qt::NoModifier, cmpPt);
  QCOMPARE(spy.count(), 2);
  QCOMPARE(spy.at(1).at(0).toULongLong(), 0x00401124ULL);
  QCOMPARE(spy.at(1).at(1).toBool(), false);
  QVERIFY(!view.hasBreakpointAtAddress(0x00401124ULL));
}

void TestDisasmBreakpointGutter::testDecodedCfgDoesNotCollideWithHeaderRows() {
  QVector<gridlock::core::DecodedInstruction> decoded;
  gridlock::core::DecodedInstruction d0;
  d0.address = 0x401120ULL;
  d0.mnemonic = QStringLiteral("push");
  d0.operands = QStringLiteral("rbp");
  gridlock::core::DecodedInstruction d1;
  d1.address = 0x401121ULL;
  d1.mnemonic = QStringLiteral("mov");
  d1.operands = QStringLiteral("rbp, rsp");
  gridlock::core::DecodedInstruction dMissing;
  dMissing.address = 0x401199ULL;  // Not present in formattedLines.
  dMissing.mnemonic = QStringLiteral("nop");
  decoded << d0 << d1 << dMissing;

  const QStringList formattedLines = {
      QStringLiteral("; --- banner row 0 ---"),
      QStringLiteral("weighted_accumulate:"),
      QStringLiteral("0x00401120 <weighted_accumulate+0>: push rbp"),
      QStringLiteral("0x00401121 <weighted_accumulate+1>: mov rbp, rsp"),
  };
  const auto res = buildDisassemblyCfg(decoded, QStringLiteral("sym.weighted_accumulate"), formattedLines);
  QVERIFY(res.hasInstructions);
  // Header rows 0 and 1 must NOT be mapped to any address; instructions map strictly to rows 2 and 3.
  QVERIFY(!res.lineToAddr.contains(0));
  QVERIFY(!res.lineToAddr.contains(1));
  QCOMPARE(res.lineToAddr.at(2), 0x401120ULL);
  QCOMPARE(res.lineToAddr.at(3), 0x401121ULL);
  QVERIFY(!res.addrToLine.contains(0x401199ULL));
}

void TestDisasmBreakpointGutter::testResolvedBreakpointMiParsingAndRelocation() {
  // 1. GDB slides a breakpoint requested on label line 120 to instruction line 121.
  ResolvedBreakpointInfo slid;
  const QString slidMi = QStringLiteral(
      "^done,bkpt={number=\"3\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\","
      "addr=\"0x0000000000401148\",func=\"weighted_accumulate\","
      "file=\"tutorial/x86_64_asm_demo.s\",fullname=\"/tmp/x86_64_asm_demo.s\","
      "line=\"121\",original-location=\"/tmp/x86_64_asm_demo.s:120\"}");
  QVERIFY(gridlock::GdbRankCoordinator::parseBreakpointMiRecord(slidMi, &slid));
  QCOMPARE(slid.backendId, 3);
  QCOMPARE(slid.requestedLine, 120);
  QCOMPARE(slid.resolvedLine, 121);
  QCOMPARE(slid.resolvedAddress, 0x0000000000401148ULL);
  QCOMPARE(slid.isAddressBreakpoint, false);
  QCOMPARE(slid.isModified, false);

  // 2. Explicit `*0x...` address breakpoint parsed with both resolvedAddress and DWARF line.
  ResolvedBreakpointInfo addrBp;
  const QString addrMi = QStringLiteral(
      "=breakpoint-created,bkpt={number=\"4\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\","
      "addr=\"0x000000000040113d\",func=\"weighted_accumulate\","
      "fullname=\"/tmp/x86_64_asm_demo.s\",line=\"117\",original-location=\"*0x40113d\"}");
  QVERIFY(gridlock::GdbRankCoordinator::parseBreakpointMiRecord(addrMi, &addrBp));
  QCOMPARE(addrBp.backendId, 4);
  QCOMPARE(addrBp.isAddressBreakpoint, true);
  QCOMPARE(addrBp.resolvedAddress, 0x000000000040113dULL);
  QCOMPARE(addrBp.resolvedLine, 117);

  // 3. PIE / ASLR `=breakpoint-modified` updates resolved runtime address.
  ResolvedBreakpointInfo pieMod;
  const QString pieMi = QStringLiteral(
      "=breakpoint-modified,bkpt={number=\"4\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\","
      "addr=\"0x000055555555513d\",fullname=\"/tmp/x86_64_asm_demo.s\",line=\"117\","
      "original-location=\"/tmp/x86_64_asm_demo.s:116\"}");
  QVERIFY(gridlock::GdbRankCoordinator::parseBreakpointMiRecord(pieMi, &pieMod));
  QCOMPARE(pieMod.isModified, true);
  QCOMPARE(pieMod.requestedLine, 116);
  QCOMPARE(pieMod.resolvedLine, 117);
  QCOMPARE(pieMod.resolvedAddress, 0x000055555555513dULL);

  // 4. Verify SourceCodeView relocates a slid breakpoint cleanly onto the resolved 1-based line.
  SourceCodeView srcView;
  QStringList dummyLines;
  for (int i = 1; i <= 130; ++i) dummyLines.append(QStringLiteral("nop ; line %1").arg(i));
  srcView.setPlainText(dummyLines.join(QLatin1Char('\n')));
  srcView.setCurrentFile(QStringLiteral("/tmp/x86_64_asm_demo.s"));
  srcView.setBreakpointQuietly(120, true, false);
  QVERIFY(srcView.hasBreakpoint(120));
  QVERIFY(!srcView.hasBreakpoint(121));

  QVERIFY(srcView.relocateBreakpointQuietly(120, 121, false));
  QVERIFY(!srcView.hasBreakpoint(120));
  QVERIFY(srcView.hasBreakpoint(121));
  srcView.highlightExecutionLine(121);
  QCOMPARE(srcView.gutterMarkerStateForLine(121), toString(GutterMarkerState::BreakpointAndExecutionPc));
}

void TestDisasmBreakpointGutter::testLazyMainWindowDisassemblyAddressBreakpointWiring() {
  QTemporaryDir isoCfg;
  QVERIFY(isoCfg.isValid());
  auto& cfg = gridlock::core::ConfigManager::instance();
  const QString prevCfg = cfg.hasConfigDirectoryOverride() ? cfg.configDirectory() : QString();
  cfg.setConfigDirectoryOverride(isoCfg.path());
  const auto restoreCfg = qScopeGuard([&]() { cfg.setConfigDirectoryOverride(prevCfg); });

  AddressBpSpyCoordinator spy;
  MainWindow mw;
  mw.setCoordinator(&spy);

  // DisassemblyView must remain unconstructed until the lazy path is invoked.
  QCOMPARE(mw.findChild<DisassemblyView*>(), nullptr);

  mw.setDisassemblySplitVisible(true);
  DisassemblyView* disasm = mw.findChild<DisassemblyView*>();
  QVERIFY(disasm != nullptr);
  QVERIFY(disasm->property("gl_exec_wired").toBool());

  emit disasm->addressBreakpointToggled(0x00401000ULL, true);
  QCOMPARE(spy.addressCalls.size(), 1);
  QCOMPARE(spy.addressCalls.at(0), qMakePair(uint64_t{0x00401000ULL}, true));
  QVERIFY(disasm->hasBreakpointAtAddress(0x00401000ULL));

  // Re-invoking the lazy split path and rebuildDynamicSourceLineMap must NOT double-connect.
  mw.setDisassemblySplitVisible(false);
  mw.setDisassemblySplitVisible(true);
  mw.rebuildDynamicSourceLineMap();

  emit disasm->addressBreakpointToggled(0x00401004ULL, true);
  QCOMPARE(spy.addressCalls.size(), 2);
  QCOMPARE(spy.addressCalls.at(1), qMakePair(uint64_t{0x00401004ULL}, true));

  emit disasm->addressBreakpointToggled(0x00401000ULL, false);
  QCOMPARE(spy.addressCalls.size(), 3);
  QCOMPARE(spy.addressCalls.at(2), qMakePair(uint64_t{0x00401000ULL}, false));
  QVERIFY(!disasm->hasBreakpointAtAddress(0x00401000ULL));
}

void TestDisasmBreakpointGutter::testX86AsmDemoGutterClickMatchesStopAddressAndLine() {
#if !defined(__x86_64__)
  QSKIP("x86_64_asm_demo.s requires an x86_64 host.");
#endif
  const QString gcc = QStandardPaths::findExecutable(QStringLiteral("gcc"));
  const QString gdb = QStandardPaths::findExecutable(QStringLiteral("gdb"));
  if (gcc.isEmpty() || gdb.isEmpty()) {
    QSKIP("Skipping live x86_64_asm_demo.s gutter-to-stop alignment test: gcc or gdb unavailable.");
  }

  const QString srcPath = QDir(QStringLiteral(GRIDLOCK_SOURCE_DIR))
                              .filePath(QStringLiteral("tutorial/x86_64_asm_demo.s"));
  QVERIFY2(QFileInfo::exists(srcPath), qPrintable(srcPath));

  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  gridlock::core::ConfigManager::setConfigDirectoryOverride(tmpDir.filePath(QStringLiteral("cfg")));

  const QString binPath = tmpDir.filePath(QStringLiteral("x86_64_asm_demo_gutter_test"));
  {
    QProcess comp;
    comp.start(gcc, {QStringLiteral("-g"), QStringLiteral("-no-pie"), srcPath,
                     QStringLiteral("-o"), binPath});
    QVERIFY2(comp.waitForFinished(20000), "Failed to assemble tutorial/x86_64_asm_demo.s");
    QCOMPARE(comp.exitCode(), 0);
  }

  gridlock::core::ElfBinaryInspector elf(binPath);
  QVERIFY(elf.isValid());
  const QString disasmText = elf.disassembleSymbol(QStringLiteral("weighted_accumulate"),
                                                   QFileInfo(srcPath).fileName());
  QVERIFY(!disasmText.isEmpty());

  // Exact DWARF address for line 117 (`mov r8, 1`) in tutorial/x86_64_asm_demo.s.
  const uint64_t expectedLine117Addr = elf.sourceLocationToAddress(srcPath, 117);
  QVERIFY(expectedLine117Addr != 0ULL);

  DisassemblyView disasmView;
  disasmView.setGraphMode(false);
  disasmView.resize(760, 480);
  disasmView.show();
  QVERIFY(QTest::qWaitForWindowExposed(&disasmView));
  disasmView.updateDisassembly(disasmText, elf.lastDecodedInstructions());
  QCoreApplication::processEvents();

  const int expectedRow = disasmView.lineForAddress(expectedLine117Addr);
  QVERIFY2(expectedRow >= 0, "Expected line 117 instruction to appear in weighted_accumulate disassembly");

  // Click the disassembly gutter at exact row of line 117 and bind directly to live GdbRankCoordinator.
  gridlock::GdbRankCoordinator coord;
  QObject::connect(&disasmView, &DisassemblyView::addressBreakpointToggled, &coord,
                   [&coord](uint64_t addr, bool isSet) { coord.setAddressBreakpoint(addr, isSet); });

  const QPoint clickPt = disasmView.gutterClickPointForAddress(expectedLine117Addr);
  QVERIFY(clickPt.y() >= 0);
  QCOMPARE(disasmView.addressAtGutterY(clickPt.y()), expectedLine117Addr);
  QTest::mouseClick(disasmView.gutterWidget(), Qt::LeftButton, Qt::NoModifier, clickPt);
  QVERIFY(disasmView.hasBreakpointAtAddress(expectedLine117Addr));

  // Also test label-line slide reconciliation: place a SourceCodeView breakpoint on line 120 (`.Lloop_check:`)
  // and verify GDB resolves and relocates it onto line 121 (`cmp r8, rsi`).
  SourceCodeView srcView;
  QFile srcFile(srcPath);
  QVERIFY(srcFile.open(QIODevice::ReadOnly | QIODevice::Text));
  srcView.setPlainText(QTextStream(&srcFile).readAll());
  srcView.setCurrentFile(srcPath);
  srcView.setBreakpointQuietly(120, true, false);
  coord.setBreakpoint(srcPath, 120);

  int reconciledToLine = -1;
  QObject::connect(&coord, &IBackendCoordinator::breakpointResolved, &srcView,
                   [&](const ResolvedBreakpointInfo& info) {
                     if (info.requestedLine == 120 && info.resolvedLine > 0 && info.resolvedLine != 120) {
                       if (srcView.relocateBreakpointQuietly(120, info.resolvedLine, false)) {
                         reconciledToLine = info.resolvedLine;
                       }
                     }
                     if (info.resolvedAddress != 0ULL) {
                       disasmView.setBreakpointAddress(info.resolvedAddress, true);
                     }
                   });

  uint64_t stoppedAddr = 0ULL;
  int stoppedLine = -1;
  QObject::connect(&coord, &gridlock::GdbRankCoordinator::rankStateChanged, &disasmView,
                   [&](int /*rank*/, const gridlock::RankState& st) {
                     if (st.isStopped() && st.currentLine == 117) {
                       stoppedLine = st.currentLine;
                       bool ok = false;
                       const QString ripStr = st.registers.value(16).trimmed();
                       if (ripStr.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
                         const uint64_t pc = ripStr.mid(2).toULongLong(&ok, 16);
                         if (ok) stoppedAddr = pc;
                       }
                     }
                   });
  QObject::connect(&coord, &IBackendCoordinator::stackTraceUpdated, &disasmView,
                   [&](int /*rank*/, const QVector<StackFrameEntry>& frames) {
                     if (!frames.isEmpty() && frames.first().line == 117) {
                       stoppedLine = frames.first().line;
                       if (frames.first().address != 0ULL) stoppedAddr = frames.first().address;
                     }
                   });

  coord.launchParallelSession(binPath, 1);
  QTRY_VERIFY_WITH_TIMEOUT(stoppedLine == 117 && stoppedAddr != 0ULL, 10000);

  // Stop address and disassembly gutter row MUST match the exact clicked instruction row!
  QCOMPARE(stoppedAddr, expectedLine117Addr);
  disasmView.setCurrentAddress(stoppedAddr);
  QCOMPARE(disasmView.lineForAddress(disasmView.currentAddress()), expectedRow);
  QVERIFY(disasmView.hasBreakpointAtAddress(disasmView.currentAddress()));

  // Label line 120 breakpoint MUST have reconciled cleanly onto line 121 (`cmp r8, rsi`).
  QTRY_COMPARE_WITH_TIMEOUT(reconciledToLine, 121, 5000);
  QVERIFY(!srcView.hasBreakpoint(120));
  QVERIFY(srcView.hasBreakpoint(121));

  coord.stopAll(true);
}

QTEST_MAIN(TestDisasmBreakpointGutter)
#include "test_disasm_breakpoint_gutter.moc"
