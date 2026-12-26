/**
 * @file test_fp_diagnostics.cpp
 * @brief Unit and offscreen UI tests for hardware FP exception trap controls,
 *        x86-64 MXCSR / ARMv8-A FPCR FTZ/DAZ audits, faulting SIMD lane detection,
 *        and mixed-precision / NaN / Inf / subnormal diagnostics.
 */

#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidgetItem>

#include "core/analyzers/FloatingPointDiagnostics.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/views/memory/RegisterView.hpp"
#include "ui/widgets/mpi/DifferentialGrid.hpp"

using namespace gridlock::core::analyzers;
using namespace gridlock::core::hpc;

class TestFpDiagnostics : public QObject {
  Q_OBJECT

 private slots:
  void testHardwareFpTrapMaskAndGdbCommands() {
    const uint32_t mask = kFpTrapInvalid | kFpTrapDivByZero | kFpTrapOverflow;
    QCOMPARE(FloatingPointDiagnostics::toGlibcFenvMask(mask, CpuArch::X86_64), 0x0DU);
    QCOMPARE(FloatingPointDiagnostics::toGlibcFenvMask(mask, CpuArch::AArch64), 0x07U);
    QCOMPARE(FloatingPointDiagnostics::toGlibcFenvMask(kFpTrapUnderflow, CpuArch::X86_64), 0x10U);
    QCOMPARE(FloatingPointDiagnostics::toGlibcFenvMask(kFpTrapUnderflow, CpuArch::AArch64), 0x08U);

    // 1. x86-64 / x86-32 INV | DIV0: direct register read-modify-write, zero inferior fe*except calls.
    const uint32_t invDiv0 = kFpTrapInvalid | kFpTrapDivByZero;
    const QStringList x86InvDiv0 =
        FloatingPointDiagnostics::buildGdbTrapCommands(invDiv0, CpuArch::X86_64);
    QCOMPARE(x86InvDiv0.size(), 2);
    for (const QString& c : x86InvDiv0) {
      QVERIFY(!c.contains(QLatin1String("feenableexcept")));
      QVERIFY(!c.contains(QLatin1String("fedisableexcept")));
    }
    QCOMPARE(x86InvDiv0[0], QStringLiteral("set $mxcsr = ($mxcsr | 0x1e80) & ~0x0280"));
    QCOMPARE(x86InvDiv0[1], QStringLiteral("set $fctrl = ($fctrl | 0x3d) & ~0x05"));
    QCOMPARE(FloatingPointDiagnostics::buildGdbTrapCommands(invDiv0, CpuArch::X86_32), x86InvDiv0);

    // Pure bitwise verification on default x86-64 MXCSR=0x1fa0 (all masks 0x1f80 + PE=0x20)
    // and FCTRL=0x037f (PC=0x0300, DM=0x02): unmasks IM/ZM while preserving DM, PE, RC, FZ, DAZ, PC.
    constexpr uint32_t kMxcsrBefore = 0x1fa0U;
    constexpr uint32_t kMxcsrArmed = (kMxcsrBefore | 0x1e80U) & ~0x0280U;
    static_assert(kMxcsrArmed == 0x1d20U);
    static_assert((kMxcsrArmed & 0x0280U) == 0U);
    static_assert((kMxcsrArmed & 0x0100U) == 0x0100U);  // DM preserved untouched
    static_assert((kMxcsrArmed & 0x0020U) == 0x0020U);  // PE sticky bit preserved
    static_assert((kMxcsrArmed | 0x1e80U) == 0x1fa0U);  // Clear restores 0x1fa0

    constexpr uint32_t kFctrlBefore = 0x037fU;
    constexpr uint32_t kFctrlArmed = (kFctrlBefore | 0x3dU) & ~0x05U;
    static_assert(kFctrlArmed == 0x037aU);
    static_assert((kFctrlArmed & 0x02U) == 0x02U);      // DM preserved untouched
    static_assert((kFctrlArmed & 0x0300U) == 0x0300U);  // PC preserved untouched

    // Verify decoded activeTrapMask agrees with the armed 0x1d20 MXCSR state.
    const FtzDazStatus armedStatus =
        FloatingPointDiagnostics::decodeFtzDazStatus(kMxcsrArmed, CpuArch::X86_64);
    QCOMPARE(armedStatus.activeTrapMask, invDiv0);

    // 2. x86-64 clearing (kFpTrapNone): re-masks managed bits without clobbering DM/RC/FZ/DAZ/sticky.
    const QStringList clearX86 =
        FloatingPointDiagnostics::buildGdbTrapCommands(kFpTrapNone, CpuArch::X86_64);
    QCOMPARE(clearX86, (QStringList{
                           QStringLiteral("set $mxcsr = ($mxcsr | 0x1e80)"),
                           QStringLiteral("set $fctrl = ($fctrl | 0x3d)"),
                       }));

    // 3. AArch64 active-high polarity ($fpcr IOE=0x0100, DZE=0x0200, managed=0x1f00, IDE=0x8000 untouched).
    const QStringList armInvDiv0 =
        FloatingPointDiagnostics::buildGdbTrapCommands(invDiv0, CpuArch::AArch64);
    QCOMPARE(armInvDiv0, (QStringList{
                             QStringLiteral("set $fpcr = ($fpcr & ~0x1f00) | 0x0300"),
                         }));
    const QStringList clearArm =
        FloatingPointDiagnostics::buildGdbTrapCommands(kFpTrapNone, CpuArch::AArch64);
    QCOMPARE(clearArm, (QStringList{
                           QStringLiteral("set $fpcr = ($fpcr & ~0x1f00)"),
                       }));

    // 4. Unknown / unsupported architectures emit zero fe*except calls and zero invalid register writes.
    QVERIFY(FloatingPointDiagnostics::buildGdbTrapCommands(invDiv0, CpuArch::Unknown).isEmpty());
    QVERIFY(FloatingPointDiagnostics::buildGdbTrapCommands(invDiv0, CpuArch::RiscV64).isEmpty());
    QVERIFY(FloatingPointDiagnostics::buildGdbTrapCommands(invDiv0, CpuArch::Arm32).isEmpty());

    QVERIFY(FloatingPointDiagnostics::formatTrapMaskSummary(mask).contains(QLatin1String("FE_INVALID")));
    QVERIFY(FloatingPointDiagnostics::formatTrapMaskSummary(mask).contains(QLatin1String("FE_OVERFLOW")));
  }

  void testGdbCoordinatorDispatchesDirectTrapCommandsAndRefreshesRegisters() {
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/a.c\",line=\"5\",args=[]}\n"));

    QStringList sentMi;
    QStringList errors;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, &coord,
            [&sentMi](int, const QString& cmd) { sentMi.append(cmd.trimmed()); });
    connect(&coord, &IBackendCoordinator::debuggerConsoleOutput, &coord,
            [&errors](int, const QString& text, bool isErr) {
              if (isErr) errors.append(text);
            });

    const QStringList allTrapCmds =
        FloatingPointDiagnostics::buildGdbTrapCommands(kFpTrapInvalid | kFpTrapDivByZero, CpuArch::X86_64) +
        FloatingPointDiagnostics::buildGdbTrapCommands(kFpTrapNone, CpuArch::X86_64) +
        FloatingPointDiagnostics::buildGdbTrapCommands(kFpTrapInvalid | kFpTrapDivByZero, CpuArch::AArch64) +
        FloatingPointDiagnostics::buildGdbTrapCommands(kFpTrapNone, CpuArch::AArch64);
    QCOMPARE(allTrapCmds.size(), 6);
    for (const QString& cmd : allTrapCmds) {
      coord.sendDebuggerCommand(0, cmd);
    }
    QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral(" | "))));
    QVERIFY(sentMi.contains(
        QStringLiteral("204-interpreter-exec console \"set $mxcsr = ($mxcsr | 0x1e80) & ~0x0280\"")));
    QVERIFY(sentMi.contains(
        QStringLiteral("204-interpreter-exec console \"set $fctrl = ($fctrl | 0x3d) & ~0x05\"")));
    QVERIFY(sentMi.contains(
        QStringLiteral("204-interpreter-exec console \"set $fpcr = ($fpcr & ~0x1f00) | 0x0300\"")));
    QVERIFY(sentMi.contains(QStringLiteral("-data-list-register-values r")));

    // Shell escapes and command chaining must remain strictly blocked.
    sentMi.clear();
    errors.clear();
    coord.sendDebuggerCommand(0, QStringLiteral("print rank; rm -rf /"));
    coord.sendDebuggerCommand(0, QStringLiteral("pipe print x | cat"));
    coord.sendDebuggerCommand(0, QStringLiteral("| id"));
    QVERIFY(sentMi.isEmpty());
    QCOMPARE(errors.size(), 3);
  }

  void testLiveGdbBatchMxcsrPersistenceAndSigfpeDelivery() {
#if !defined(__x86_64__)
    QSKIP("Live $mxcsr/$fctrl GDB batch verification requires an x86_64 host.");
#else
    const QString gcc = QStandardPaths::findExecutable(QStringLiteral("gcc"));
    const QString gdb = QStandardPaths::findExecutable(QStringLiteral("gdb"));
    if (gcc.isEmpty() || gdb.isEmpty()) {
      QSKIP("Skipping live GDB batch FP trap test: gcc or gdb unavailable.");
    }

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cPath = tmpDir.filePath(QStringLiteral("fp_trap_probe.c"));
    const QString binPath = tmpDir.filePath(QStringLiteral("fp_trap_probe"));
    {
      QFile f(cPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(
          "int main(void) {\n"
          "  volatile double x = 1.0;\n"
          "  volatile double y = 3.0;\n"
          "  volatile double z = x / y;\n"
          "  volatile double zero = 0.0;\n"
          "  volatile double boom = x / zero;\n"
          "  return (int)(z + boom);\n"
          "}\n");
    }
    {
      QProcess cc;
      cc.start(gcc, {QStringLiteral("-g"), QStringLiteral("-O0"), cPath, QStringLiteral("-o"), binPath});
      QVERIFY(cc.waitForFinished(15000));
      QCOMPARE(cc.exitCode(), 0);
    }

    const QStringList armCmds = FloatingPointDiagnostics::buildGdbTrapCommands(
        kFpTrapInvalid | kFpTrapDivByZero, CpuArch::X86_64);
    const QStringList clearCmds =
        FloatingPointDiagnostics::buildGdbTrapCommands(kFpTrapNone, CpuArch::X86_64);
    QCOMPARE(armCmds.size(), 2);
    QCOMPARE(clearCmds.size(), 2);

    QStringList gdbArgs = {
        QStringLiteral("--nx"),
        QStringLiteral("--batch"),
        QStringLiteral("-ex"), QStringLiteral("b 6"),
        QStringLiteral("-ex"), QStringLiteral("run"),
        QStringLiteral("-ex"), QStringLiteral("printf \"BEFORE=0x%x\\n\", $mxcsr"),
    };
    for (const QString& c : armCmds) gdbArgs << QStringLiteral("-ex") << c;
    gdbArgs << QStringLiteral("-ex") << QStringLiteral("printf \"ARMED=0x%x\\n\", $mxcsr");
    for (const QString& c : clearCmds) gdbArgs << QStringLiteral("-ex") << c;
    gdbArgs << QStringLiteral("-ex") << QStringLiteral("printf \"CLEARED=0x%x\\n\", $mxcsr");
    for (const QString& c : armCmds) gdbArgs << QStringLiteral("-ex") << c;
    gdbArgs << QStringLiteral("-ex") << QStringLiteral("continue")
            << QStringLiteral("-ex") << QStringLiteral("printf \"POST_SIGFPE=0x%x\\n\", $mxcsr")
            << binPath;

    QProcess dbg;
    dbg.setProcessChannelMode(QProcess::MergedChannels);
    dbg.start(gdb, gdbArgs);
    QVERIFY(dbg.waitForFinished(15000));
    const QString out = QString::fromUtf8(dbg.readAll());
    QVERIFY2(out.contains(QStringLiteral("BEFORE=0x1fa0")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("ARMED=0x1d20")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("CLEARED=0x1fa0")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("SIGFPE")), qPrintable(out));
#endif
  }

  void testFtzDazDecodeAndCrossRankAudit() {
    // x86-64 MXCSR: default masked (0x1f80) vs FTZ+DAZ enabled (0x9fc0) + IE sticky bit (0x1).
    const FtzDazStatus cleanX86 = FloatingPointDiagnostics::decodeFtzDazStatus(0x1f80ULL, CpuArch::X86_64);
    QVERIFY(cleanX86.valid);
    QVERIFY(!cleanX86.ftzEnabled);
    QVERIFY(!cleanX86.dazEnabled);
    QVERIFY(!cleanX86.anyFlushActive());
    QCOMPARE(cleanX86.activeTrapMask, kFpTrapNone);

    const FtzDazStatus flushX86 = FloatingPointDiagnostics::decodeFtzDazStatus(0x9f41ULL, CpuArch::X86_64);
    QVERIFY(flushX86.ftzEnabled);
    QVERIFY(flushX86.dazEnabled);
    QVERIFY(flushX86.invalidFlag);
    QVERIFY((flushX86.activeTrapMask & kFpTrapInvalid) != 0U);

    // ARMv8-A FPCR: FZ bit 24 + DN bit 25 + IOE bit 8.
    const uint64_t fpcrVal = (1ULL << 24) | (1ULL << 25) | (1ULL << 8);
    const FtzDazStatus armStatus = FloatingPointDiagnostics::decodeFtzDazStatus(fpcrVal, CpuArch::AArch64);
    QVERIFY(armStatus.valid);
    QVERIFY(armStatus.ftzEnabled);
    QVERIFY(armStatus.defaultNan);
    QVERIFY((armStatus.activeTrapMask & kFpTrapInvalid) != 0U);

    // Cross-rank inconsistency audit (Rank 0 clean, Rank 1 FTZ+DAZ active).
    const QVector<FtzDazContextSample> mixedSamples = {
        FtzDazContextSample{0, QStringLiteral("Rank 0"), cleanX86},
        FtzDazContextSample{1, QStringLiteral("Rank 1"), flushX86},
    };
    const FtzDazAuditReport mismatchReport =
        FloatingPointDiagnostics::auditFtzDazAcrossContexts(mixedSamples);
    QVERIFY(mismatchReport.silentFlushActive);
    QVERIFY(mismatchReport.inconsistentAcrossContexts);
    QCOMPARE(mismatchReport.flushEnabledCount, 1);
    QVERIFY(!mismatchReport.warnings.isEmpty());

    // Missing/unavailable register samples must be ignored gracefully without false mismatch.
    const FtzDazStatus invalidSample = FloatingPointDiagnostics::decodeFtzDazStatus(0ULL, CpuArch::RiscV64);
    QVERIFY(!invalidSample.valid);
    const QVector<FtzDazContextSample> sparseSamples = {
        FtzDazContextSample{0, QStringLiteral("Rank 0"), invalidSample},
        FtzDazContextSample{1, QStringLiteral("Rank 1"), cleanX86},
    };
    const FtzDazAuditReport sparseReport =
        FloatingPointDiagnostics::auditFtzDazAcrossContexts(sparseSamples);
    QCOMPARE(sparseReport.sampleCount, 1);
    QVERIFY(!sparseReport.inconsistentAcrossContexts);
    QVERIFY(!sparseReport.silentFlushActive);

    // Unavailable MXCSR/SIMD registers in SIGFPE stop must not crash or decode 0ULL as active traps.
    const QList<std::pair<QString, QString>> unavailRegs = {
        {QStringLiteral("xmm0"), QStringLiteral("<unavailable>")},
    };
    const SigfpeFaultReport unavailStop = FloatingPointDiagnostics::parseSigfpeStop(
        0, QStringLiteral("*stopped,reason=\"signal-received\",signal-name=\"SIGFPE\""),
        std::nullopt, CpuArch::X86_64, unavailRegs);
    QVERIFY(!unavailStop.status.valid);
    QVERIFY(!unavailStop.faultingLane.has_value());
    QCOMPARE(unavailStop.exceptionSummary, QStringLiteral("SIGFPE (Hardware FP Trap)"));
  }

  void testSigfpeStopParsingAndFaultingSimdLane() {
    // xmm0 with lane 0 = 1.0f (0x3f800000), lane 1 = qNaN (0x7fc00000), lanes 2..3 = 0.0f.
    const QList<std::pair<QString, QString>> regs = {
        {QStringLiteral("mxcsr"), QStringLiteral("0x1f01")},
        {QStringLiteral("xmm0"), QStringLiteral("0x00000000000000007fc000003f800000")},
    };
    const QString miStop = QStringLiteral(
        "*stopped,reason=\"signal-received\",signal-name=\"SIGFPE\","
        "frame={addr=\"0x4012a4\",func=\"compute_flux\",fullname=\"/tmp/solver.cpp\",line=\"87\"}");
    const SigfpeFaultReport report = FloatingPointDiagnostics::parseSigfpeStop(
        2, miStop, 0x1f01ULL, CpuArch::X86_64, regs, SimdLaneFormat::Float32);
    QCOMPARE(report.rankId, 2);
    QCOMPARE(report.filePath, QStringLiteral("/tmp/solver.cpp"));
    QCOMPARE(report.lineNumber, 87);
    QCOMPARE(report.functionName, QStringLiteral("compute_flux"));
    QVERIFY(report.exceptionSummary.contains(QLatin1String("FE_INVALID")));
    QVERIFY(report.faultingLane.has_value());
    QCOMPARE(report.faultingLane->registerName, QStringLiteral("xmm0"));
    QCOMPARE(report.faultingLane->laneIndex, 1);
    QCOMPARE(report.faultingLane->kind, FpValueKind::NaN);
  }

  void testMixedPrecisionAndSpecialValueDiagnostics() {
    QCOMPARE(FloatingPointDiagnostics::classifyFloatValue(QStringLiteral("double"), QStringLiteral("nan")),
             FpValueKind::NaN);
    QCOMPARE(FloatingPointDiagnostics::classifyFloatValue(QStringLiteral("float"), QStringLiteral("-inf")),
             FpValueKind::NegInf);
    QCOMPARE(FloatingPointDiagnostics::classifyFloatValue(QStringLiteral("float"), QStringLiteral("1.4e-45")),
             FpValueKind::Subnormal);
    QCOMPARE(FloatingPointDiagnostics::classifyFloatValue(QStringLiteral("double"), QStringLiteral("1.4e-45")),
             FpValueKind::Normal);
    QCOMPARE(FloatingPointDiagnostics::classifyFloatValue(QStringLiteral("_Float16"), QStringLiteral("1.0e-6")),
             FpValueKind::Subnormal);

    const auto nanProp = FloatingPointDiagnostics::analyzeVariableFpDiagnostic(
        QStringLiteral("residual"), QStringLiteral("double"), QStringLiteral("-nan"), QStringLiteral("0.25"));
    QVERIFY(nanProp.has_value());
    QCOMPARE(nanProp->severity, FpDiagSeverity::Critical);
    QVERIFY(nanProp->isPropagation);
    QCOMPARE(nanProp->badge, QStringLiteral("[NaN]"));

    const auto bf16Trunc = FloatingPointDiagnostics::analyzeVariableFpDiagnostic(
        QStringLiteral("weight"), QStringLiteral("__bf16"), QStringLiteral("1.23456"));
    QVERIFY(bf16Trunc.has_value());
    QCOMPARE(bf16Trunc->badge, QStringLiteral("[BF16-TRUNC]"));

    const auto castDiag = FloatingPointDiagnostics::analyzeSourceLineMixedPrecision(
        QStringLiteral("float y = static_cast<float>(accum_fp64);"), 42);
    QVERIFY(castDiag.has_value());
    QVERIFY(castDiag->isNarrowingCast);
    QCOMPARE(castDiag->lineNumber, 42);

    const auto implDiag = FloatingPointDiagnostics::analyzeSourceLineMixedPrecision(
        QStringLiteral("float pi_approx = 3.141592653589793;"), 43);
    QVERIFY(implDiag.has_value());
    QVERIFY(implDiag->isNarrowingCast);
  }

  void testRegisterViewFpControlsAndFtzDazBanner() {
    gridlock::ui::RegisterView view;
    view.setFocusedRank(0);
    QSignalSpy trapSpy(&view, &gridlock::ui::RegisterView::fpTrapMaskChanged);

    auto* invCheck = view.findChild<QCheckBox*>(QStringLiteral("fpTrapInvalidCheck"));
    auto* ovfCheck = view.findChild<QCheckBox*>(QStringLiteral("fpTrapOverflowCheck"));
    QVERIFY(invCheck != nullptr);
    QVERIFY(ovfCheck != nullptr);

    invCheck->setChecked(true);
    ovfCheck->setChecked(true);
    QCOMPARE(view.fpTrapMask(), kFpTrapInvalid | kFpTrapOverflow);
    QVERIFY(trapSpy.count() >= 2);

    // Feed x86-64 registers with MXCSR FTZ=1 and xmm0 lane 1 = qNaN.
    QHash<QString, QString> regs;
    regs.insert(QStringLiteral("rax"), QStringLiteral("0x1"));
    regs.insert(QStringLiteral("mxcsr"), QStringLiteral("0x9f80"));
    regs.insert(QStringLiteral("xmm0"), QStringLiteral("0x00000000000000007fc000003f800000"));
    view.updateRegisters(regs);

    QVERIFY(view.ftzDazBannerLabel() != nullptr);
    QVERIFY(view.ftzDazAuditReport().silentFlushActive);
    QVERIFY(!view.ftzDazAuditReport().inconsistentAcrossContexts);

    // Add Rank 1 sample with clean IEEE-754 MXCSR -> must flag cross-rank mismatch.
    view.recordFtzDazSample(1, QStringLiteral("Rank 1"), 0x1f80ULL, CpuArch::X86_64);
    QVERIFY(view.ftzDazAuditReport().inconsistentAcrossContexts);
    QVERIFY(view.ftzDazBannerLabel()->text().contains(QLatin1String("MISMATCH")));

    view.highlightFaultingSimdLane(QStringLiteral("xmm0"), 1, QStringLiteral("FE_INVALID"));
    bool foundFaultLane = false;
    QTreeWidget* tree = view.registerTree();
    QVERIFY(tree != nullptr);
    for (int g = 0; g < tree->topLevelItemCount(); ++g) {
      QTreeWidgetItem* grp = tree->topLevelItem(g);
      for (int r = 0; r < grp->childCount(); ++r) {
        QTreeWidgetItem* regItem = grp->child(r);
        for (int l = 0; l < regItem->childCount(); ++l) {
          if (regItem->child(l)->text(1).contains(QLatin1String("[FAULT LANE: FE_INVALID]"))) {
            foundFaultLane = true;
          }
        }
      }
    }
    QVERIFY(foundFaultLane);
  }

  void testVariablesAndDifferentialGridFpBadges() {
    gridlock::VariablesDockWidget varsDock;
    varsDock.setFocusedRank(0);
    QJsonArray locals;
    QJsonObject v1;
    v1.insert(QStringLiteral("name"), QStringLiteral("energy"));
    v1.insert(QStringLiteral("type"), QStringLiteral("double"));
    v1.insert(QStringLiteral("value"), QStringLiteral("nan"));
    locals.append(v1);

    QJsonObject v2;
    v2.insert(QStringLiteral("name"), QStringLiteral("tiny"));
    v2.insert(QStringLiteral("type"), QStringLiteral("float"));
    v2.insert(QStringLiteral("value"), QStringLiteral("1.4e-45"));
    locals.append(v2);

    QVERIFY(varsDock.applyLocalsForRank(0, locals));
    auto* model = varsDock.variableModel();
    QVERIFY(model != nullptr);
    QCOMPARE(model->rowCount(), 2);
    const QModelIndex val0 = model->index(0, 1);
    const QModelIndex val1 = model->index(1, 1);
    QVERIFY(model->data(val0, Qt::DisplayRole).toString().contains(QLatin1String("[NaN]")));
    QVERIFY(model->data(val0, Qt::ToolTipRole).toString().contains(QLatin1String("FP Diagnostic")));
    QVERIFY(model->data(val1, Qt::DisplayRole).toString().contains(QLatin1String("[SUBNORMAL]")));

    gridlock::ui::DifferentialGrid grid;
    grid.addVariableColumn(QStringLiteral("residual"));
    grid.updateVariableDisplay(0, QStringLiteral("residual"), QStringLiteral("0.125"));
    grid.updateVariableDisplay(1, QStringLiteral("residual"), QStringLiteral("nan"));
    QTableWidgetItem* nanCell = grid.item(2, 1);
    QVERIFY(nanCell != nullptr);
    QVERIFY(nanCell->toolTip().contains(QLatin1String("[NaN]")));
  }
};

QTEST_MAIN(TestFpDiagnostics)
#include "test_fp_diagnostics.moc"
