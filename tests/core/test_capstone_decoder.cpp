/**
 * @file test_capstone_decoder.cpp
 * @brief Headless QTest suite for optional Capstone x86_64/AArch64 decoding, CFG partitioning, and objdump fallback.
 */

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/binary/CapstoneDecoder.hpp"
#include "core/binary/ElfBinaryInspector.hpp"
#include "ui/views/disassembly/DisassemblyCfgBuilder.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"

using gridlock::core::CapstoneDecoder;
using gridlock::core::DecodedInstruction;
using gridlock::core::DisasmArchitecture;
using gridlock::core::ElfBinaryInspector;

class TestCapstoneDecoder : public QObject {
    Q_OBJECT

private slots:
    void testX86AndArm64ByteDecodingBranchesAndRegisters();
};

void TestCapstoneDecoder::testX86AndArm64ByteDecodingBranchesAndRegisters() {
    QCOMPARE(CapstoneDecoder::architectureFromElfMachine(EM_X86_64), DisasmArchitecture::X86_64);
    QCOMPARE(CapstoneDecoder::architectureFromElfMachine(EM_AARCH64), DisasmArchitecture::AArch64);
    QCOMPARE(CapstoneDecoder::architectureFromElfMachine(EM_NONE), DisasmArchitecture::Unknown);
#if defined(__aarch64__)
    QCOMPARE(CapstoneDecoder::hostDefaultArchitecture(), DisasmArchitecture::AArch64);
#else
    QCOMPARE(CapstoneDecoder::hostDefaultArchitecture(), DisasmArchitecture::X86_64);
#endif

#if GRIDLOCK_HAS_CAPSTONE
    QVERIFY(CapstoneDecoder::isAvailable());

    // 1. x86_64 machine bytes:
    //    0x401000: endbr64                  (f3 0f 1e fa)        [4 B]
    //    0x401004: push rbp                 (55)                 [1 B]
    //    0x401005: mov rbp, rsp             (48 89 e5)           [3 B]
    //    0x401008: sub rsp, 0x20            (48 83 ec 20)        [4 B]
    //    0x40100c: cmp edi, 0               (83 ff 00)           [3 B]
    //    0x40100f: je +0x10 (-> 0x401021)   (74 10)              [2 B]
    //    0x401011: call +0x40 (-> 0x401056) (e8 40 00 00 00)     [5 B]
    //    0x401016: ret                      (c3)                 [1 B]
    const QByteArray x86Bytes = QByteArray::fromHex(
        "f30f1efa"
        "55"
        "4889e5"
        "4883ec20"
        "83ff00"
        "7410"
        "e840000000"
        "c3");

    CapstoneDecoder x86Dec(DisasmArchitecture::X86_64);
    QVERIFY(x86Dec.isValid());
    const QVector<DecodedInstruction> x86Insns = x86Dec.decode(x86Bytes, 0x401000ULL);
    QCOMPARE(x86Insns.size(), 8);

    QCOMPARE(x86Insns[0].address, 0x401000ULL);
    QCOMPARE(x86Insns[0].mnemonic, QStringLiteral("endbr64"));
    QCOMPARE(x86Insns[0].bytes.size(), 4);

    QCOMPARE(x86Insns[1].address, 0x401004ULL);
    QCOMPARE(x86Insns[1].mnemonic, QStringLiteral("push"));
    QVERIFY(x86Insns[1].operands.contains(QStringLiteral("rbp")));
    QVERIFY(x86Insns[1].regsRead.contains(QStringLiteral("rbp")));
    QVERIFY(x86Insns[1].regsRead.contains(QStringLiteral("rsp")));
    QVERIFY(x86Insns[1].regsWritten.contains(QStringLiteral("rsp")));

    QCOMPARE(x86Insns[2].address, 0x401005ULL);
    QCOMPARE(x86Insns[2].mnemonic, QStringLiteral("mov"));
    QCOMPARE(x86Insns[2].bytes.size(), 3);
    QVERIFY(x86Insns[2].regsRead.contains(QStringLiteral("rsp")));
    QVERIFY(x86Insns[2].regsWritten.contains(QStringLiteral("rbp")));

    QCOMPARE(x86Insns[3].address, 0x401008ULL);
    QCOMPARE(x86Insns[3].mnemonic, QStringLiteral("sub"));
    QCOMPARE(x86Insns[3].bytes.size(), 4);
    QVERIFY(x86Insns[3].regsRead.contains(QStringLiteral("rsp")));
    QVERIFY(x86Insns[3].regsWritten.contains(QStringLiteral("rsp")));

    QCOMPARE(x86Insns[4].address, 0x40100cULL);
    QCOMPARE(x86Insns[4].mnemonic, QStringLiteral("cmp"));
    QCOMPARE(x86Insns[4].bytes.size(), 3);
    QVERIFY(x86Insns[4].regsRead.contains(QStringLiteral("edi")));

    QCOMPARE(x86Insns[5].address, 0x40100fULL);
    QCOMPARE(x86Insns[5].mnemonic, QStringLiteral("je"));
    QCOMPARE(x86Insns[5].bytes.size(), 2);
    QCOMPARE(x86Insns[5].branchTarget, 0x401021ULL);
    QVERIFY(x86Insns[5].isJump && x86Insns[5].isConditionalJump);
    QVERIFY(!x86Insns[5].isCall && !x86Insns[5].isReturn);

    QCOMPARE(x86Insns[6].address, 0x401011ULL);
    QCOMPARE(x86Insns[6].mnemonic, QStringLiteral("call"));
    QCOMPARE(x86Insns[6].bytes.size(), 5);
    QCOMPARE(x86Insns[6].branchTarget, 0x401056ULL);
    QVERIFY(x86Insns[6].isCall && !x86Insns[6].isJump && !x86Insns[6].isConditionalJump && !x86Insns[6].isReturn);

    QCOMPARE(x86Insns[7].address, 0x401016ULL);
    QCOMPARE(x86Insns[7].mnemonic, QStringLiteral("ret"));
    QCOMPARE(x86Insns[7].bytes.size(), 1);
    QVERIFY(x86Insns[7].isReturn && !x86Insns[7].isJump && !x86Insns[7].isCall);

    // 2. AArch64 machine bytes (little-endian 32-bit encodings):
    //    0x402000: stp x29, x30, [sp, #-16]!  (fd 7b bf a9)
    //    0x402004: mov x29, sp                (fd 03 00 91)
    //    0x402008: cbz x0, #0x14 (-> 0x40201c)(a0 00 00 b4)
    //    0x40200c: bl #0x28      (-> 0x402034)(0a 00 00 94)
    //    0x402010: ret                        (c0 03 5f d6)
    const QByteArray arm64Bytes = QByteArray::fromHex(
        "fd7bbfa9"
        "fd030091"
        "a00000b4"
        "0a000094"
        "c0035fd6");

    CapstoneDecoder armDec(DisasmArchitecture::AArch64);
    QVERIFY(armDec.isValid());
    const QVector<DecodedInstruction> armInsns = armDec.decode(arm64Bytes, 0x402000ULL);
    QCOMPARE(armInsns.size(), 5);

    QCOMPARE(armInsns[0].address, 0x402000ULL);
    QCOMPARE(armInsns[0].mnemonic, QStringLiteral("stp"));
    QCOMPARE(armInsns[0].bytes.size(), 4);
    QVERIFY(armInsns[0].regsRead.contains(QStringLiteral("x29")));
    QVERIFY(armInsns[0].regsRead.contains(QStringLiteral("x30")));
    QVERIFY(armInsns[0].regsRead.contains(QStringLiteral("sp")));
    QVERIFY(armInsns[0].regsWritten.contains(QStringLiteral("sp")));

    QCOMPARE(armInsns[1].address, 0x402004ULL);
    QCOMPARE(armInsns[1].mnemonic, QStringLiteral("mov"));
    QCOMPARE(armInsns[1].bytes.size(), 4);
    QVERIFY(armInsns[1].regsRead.contains(QStringLiteral("sp")));
    QVERIFY(armInsns[1].regsWritten.contains(QStringLiteral("x29")));

    QCOMPARE(armInsns[2].address, 0x402008ULL);
    QCOMPARE(armInsns[2].mnemonic, QStringLiteral("cbz"));
    QCOMPARE(armInsns[2].bytes.size(), 4);
    QCOMPARE(armInsns[2].branchTarget, 0x40201cULL);
    QVERIFY(armInsns[2].isJump && armInsns[2].isConditionalJump && !armInsns[2].isCall);
    QVERIFY(armInsns[2].regsRead.contains(QStringLiteral("x0")));

    QCOMPARE(armInsns[3].address, 0x40200cULL);
    QCOMPARE(armInsns[3].mnemonic, QStringLiteral("bl"));
    QCOMPARE(armInsns[3].bytes.size(), 4);
    QCOMPARE(armInsns[3].branchTarget, 0x402034ULL);
    QVERIFY(armInsns[3].isCall && !armInsns[3].isJump && !armInsns[3].isConditionalJump);

    QCOMPARE(armInsns[4].address, 0x402010ULL);
    QCOMPARE(armInsns[4].mnemonic, QStringLiteral("ret"));
    QCOMPARE(armInsns[4].bytes.size(), 4);
    QVERIFY(armInsns[4].isReturn && !armInsns[4].isJump && !armInsns[4].isCall);

    // 3. Exact CFG Basic-Block Partitioning from structured DecodedInstruction sequences
    //    (both x86_64 and AArch64, with zero symbol+offset regex strings):
    const QByteArray x86CfgBytes = QByteArray::fromHex(
        "f30f1efa"      // 0x401000: endbr64
        "55"            // 0x401004: push rbp
        "4889e5"        // 0x401005: mov rbp, rsp
        "83ff00"        // 0x401008: cmp edi, 0
        "7406"          // 0x40100b: je +0x06 (-> 0x401013)
        "e840000000"    // 0x40100d: call +0x40 (-> 0x401052)
        "c3"            // 0x401012: ret
        "5d"            // 0x401013: pop rbp
        "c3");          // 0x401014: ret
    const auto x86CfgInsns = x86Dec.decode(x86CfgBytes, 0x401000ULL);
    const auto x86Cfg = gridlock::ui::buildDisassemblyCfg(x86CfgInsns, QStringLiteral("sym.x86_demo"));
    QVERIFY(x86Cfg.hasInstructions);
    QCOMPARE(x86Cfg.basicBlocks.size(), 3);
    QCOMPARE(x86Cfg.basicBlocks[0].startAddress, 0x401000ULL);
    QCOMPARE(x86Cfg.basicBlocks[0].endAddress, 0x40100bULL);
    QCOMPARE(x86Cfg.basicBlocks[0].trueTarget, 0x401013ULL);
    QCOMPARE(x86Cfg.basicBlocks[0].falseTarget, 0x40100dULL);
    QCOMPARE(x86Cfg.basicBlocks[1].startAddress, 0x40100dULL);
    QCOMPARE(x86Cfg.basicBlocks[1].endAddress, 0x401012ULL);
    QVERIFY(x86Cfg.basicBlocks[1].successors.isEmpty());
    QCOMPARE(x86Cfg.basicBlocks[2].startAddress, 0x401013ULL);
    QCOMPARE(x86Cfg.basicBlocks[2].endAddress, 0x401014ULL);
    QCOMPARE(x86Cfg.branchArcs.size(), 1);
    QCOMPARE(x86Cfg.branchArcs[0].fromAddr, 0x40100bULL);
    QCOMPARE(x86Cfg.branchArcs[0].toAddr, 0x401013ULL);
    QVERIFY(x86Cfg.branchArcs[0].isConditional);

    const QByteArray arm64CfgBytes = QByteArray::fromHex(
        "fd7bbfa9"      // 0x402000: stp x29, x30, [sp, #-16]!
        "fd030091"      // 0x402004: mov x29, sp
        "a00000b4"      // 0x402008: cbz x0, #0x14 (-> 0x40201c)
        "0a000094"      // 0x40200c: bl #0x28 (-> 0x402034)
        "c0035fd6"      // 0x402010: ret
        "1f2003d5"      // 0x402014: nop
        "1f2003d5"      // 0x402018: nop
        "c0035fd6");    // 0x40201c: ret
    const auto arm64CfgInsns = armDec.decode(arm64CfgBytes, 0x402000ULL);
    const auto arm64Cfg = gridlock::ui::buildDisassemblyCfg(arm64CfgInsns, QStringLiteral("sym.arm64_demo"));
    QVERIFY(arm64Cfg.hasInstructions);
    QVERIFY(arm64Cfg.basicBlocks.size() >= 3);
    QCOMPARE(arm64Cfg.basicBlocks[0].startAddress, 0x402000ULL);
    QCOMPARE(arm64Cfg.basicBlocks[0].endAddress, 0x402008ULL);
    QCOMPARE(arm64Cfg.basicBlocks[0].trueTarget, 0x40201cULL);
    QCOMPARE(arm64Cfg.basicBlocks[0].falseTarget, 0x40200cULL);
    QCOMPARE(arm64Cfg.branchArcs.size(), 1);
    QCOMPARE(arm64Cfg.branchArcs[0].toAddr, 0x40201cULL);
    QVERIFY(arm64Cfg.branchArcs[0].isConditional);

    // 3b. Verify Capstone AArch64 decoding of b, cbnz, tbz, tbnz, and b.ge + text CFG builder.
    //     0x403000: cbnz x1, #0x14 (-> 0x403014)   (a1 00 00 b5)
    //     0x403004: tbz  w0, #3, #0x10 (-> 0x403014)(80 00 18 36)
    //     0x403008: tbnz w0, #1, #0x0c (-> 0x403014)(60 00 08 37)
    //     0x40300c: b.ge #0x08 (-> 0x403014)        (4a 00 00 54)
    //     0x403010: b    #0x04 (-> 0x403014)        (01 00 00 14)
    //     0x403014: ret                             (c0 03 5f d6)
    const QByteArray arm64BranchBytes = QByteArray::fromHex(
        "a10000b5"
        "80001836"
        "60000837"
        "4a000054"
        "01000014"
        "c0035fd6");
    const auto armBranches = armDec.decode(arm64BranchBytes, 0x403000ULL);
    QCOMPARE(armBranches.size(), 6);
    QVERIFY(armBranches[0].isJump && armBranches[0].isConditionalJump && armBranches[0].branchTarget == 0x403014ULL);
    QVERIFY(armBranches[1].isJump && armBranches[1].isConditionalJump && armBranches[1].branchTarget == 0x403014ULL);
    QVERIFY(armBranches[2].isJump && armBranches[2].isConditionalJump && armBranches[2].branchTarget == 0x403014ULL);
    QVERIFY(armBranches[3].isJump && armBranches[3].isConditionalJump && armBranches[3].branchTarget == 0x403014ULL);
    QVERIFY(armBranches[4].isJump && !armBranches[4].isConditionalJump && armBranches[4].branchTarget == 0x403014ULL);
    QVERIFY(armBranches[5].isReturn);

    const QString armTextAsm = QStringLiteral(
        "0x404000 <arm_fn+0>: cbz x0, 0x404018\n"
        "0x404004 <arm_fn+4>: tbz w1, #0x3, 0x404018\n"
        "0x404008 <arm_fn+8>: bl 0x404100 <helper>\n"
        "0x40400c <arm_fn+12>: cmp x0, x1\n"
        "0x404010 <arm_fn+16>: b.ge 0x404018\n"
        "0x404014 <arm_fn+20>: b 0x404018\n"
        "0x404018 <arm_fn+24>: ret\n");
    const auto armTextCfg = gridlock::ui::buildDisassemblyCfg(armTextAsm, QStringLiteral("sym.arm_fn"));
    QVERIFY(armTextCfg.hasInstructions);
    QCOMPARE(armTextCfg.branchArcs.size(), 4);
    for (const auto& arc : armTextCfg.branchArcs) {
      QCOMPARE(arc.toAddr, 0x404018ULL);
    }
    bool sawBlCallXref = false;
    for (const auto& xr : armTextCfg.xrefs) {
      if (xr.type == QLatin1String("CALL") && xr.mnemonic == QLatin1String("bl") && xr.toAddress == 0x404100ULL) {
        sawBlCallXref = true;
      }
    }
    QVERIFY(sawBlCallXref);
#else
    QVERIFY(!CapstoneDecoder::isAvailable());
    CapstoneDecoder disabledDec(DisasmArchitecture::X86_64);
    QVERIFY(!disabledDec.isValid());
    QVERIFY(disabledDec.decode(QByteArray::fromHex("55c3"), 0x401000ULL).isEmpty());
#endif

    // 4. Graceful Fallback Parity on a real compiled ELF64 binary (Capstone vs objdump fallback).
    const QString cc = QStandardPaths::findExecutable(QStringLiteral("gcc"));
    if (!cc.isEmpty()) {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        const QString srcPath = tmpDir.filePath(QStringLiteral("parity_demo.c"));
        const QString binPath = tmpDir.filePath(QStringLiteral("parity_demo"));
        {
            QFile f(srcPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(
                "int helper(int x) { return x > 0 ? x + 1 : x - 1; }\n"
                "int main(int argc, char** argv) { (void)argv; return helper(argc); }\n");
        }
        QProcess compileProc;
        compileProc.start(cc, {QStringLiteral("-g"), QStringLiteral("-O0"), srcPath, QStringLiteral("-o"), binPath});
        QVERIFY(compileProc.waitForFinished(10000));
        QCOMPARE(compileProc.exitCode(), 0);

        ElfBinaryInspector inspector(binPath);
        QVERIFY(inspector.isValid());
#if defined(__aarch64__)
        QCOMPARE(inspector.elfMachine(), static_cast<uint16_t>(EM_AARCH64));
#elif defined(__x86_64__)
        QCOMPARE(inspector.elfMachine(), static_cast<uint16_t>(EM_X86_64));
#endif

        // Disassemble with default backend (Capstone if enabled, else objdump)
        std::map<int, uint64_t> lineToAddrDefault;
        std::map<uint64_t, int> addrToLineDefault;
        const QString disasmDefault = inspector.disassembleSymbol(
            QStringLiteral("main"), QStringLiteral("parity_demo.c"), &lineToAddrDefault, &addrToLineDefault);
        QVERIFY(!disasmDefault.isEmpty());
        QVERIFY(disasmDefault.contains(QStringLiteral("ret")));
        QVERIFY(!lineToAddrDefault.empty());
#if GRIDLOCK_HAS_CAPSTONE
        QVERIFY(!inspector.lastDecodedInstructions().isEmpty());
        gridlock::ui::DisassemblyView dv;
        dv.updateDisassembly(disasmDefault, inspector.lastDecodedInstructions());
        QVERIFY(dv.basicBlockCount() >= 1);
        const uint64_t sampleAddr = inspector.lastDecodedInstructions().first().address;
        QVERIFY(!dv.instructionTooltipText(sampleAddr).isEmpty());
        bool foundRegMeta = false;
        for (const auto& di : inspector.lastDecodedInstructions()) {
            if (!dv.instructionRegisterSummary(di.address).isEmpty()) {
                foundRegMeta = true;
                break;
            }
        }
        QVERIFY(foundRegMeta);
#endif

        // Bypass Capstone explicitly -> must fall back seamlessly to objdump without errors or crashes.
        inspector.setUseCapstone(false);
        std::map<int, uint64_t> lineToAddrObjdump;
        std::map<uint64_t, int> addrToLineObjdump;
        const QString disasmObjdump = inspector.disassembleSymbol(
            QStringLiteral("main"), QStringLiteral("parity_demo.c"), &lineToAddrObjdump, &addrToLineObjdump);
        QVERIFY(!disasmObjdump.isEmpty());
        QVERIFY(disasmObjdump.contains(QStringLiteral("ret")));
        QVERIFY(!disasmObjdump.contains(QStringLiteral("%10")));
        QVERIFY(!disasmObjdump.contains(QStringLiteral("xcall")));
        QVERIFY(!disasmObjdump.contains(QStringLiteral("xjmp")));
        QVERIFY(!lineToAddrObjdump.empty());
        QVERIFY(inspector.lastDecodedInstructions().isEmpty());
    }
}

QTEST_MAIN(TestCapstoneDecoder)
#include "test_capstone_decoder.moc"
