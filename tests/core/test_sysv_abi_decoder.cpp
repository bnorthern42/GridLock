/**
 * @file test_sysv_abi_decoder.cpp
 * @brief Unit tests for System V AMD64 ABI argument decoding, pointer heuristics, and cast formatting.
 */

#include <QtTest>

#include "../../src/core/hpc/analysis/SysVAmd64AbiDecoder.hpp"

using gridlock::core::hpc::SysVAmd64AbiDecoder;

class TestSysVAmd64AbiDecoder : public QObject {
  Q_OBJECT

 private slots:
  void testSysVSlotMappingAndDecodes() {
    QHash<QString, QString> regs;
    regs.insert(QStringLiteral("rdi"), QStringLiteral("0x00007fff12345678"));
    regs.insert(QStringLiteral("rsi"), QStringLiteral("0x000000000000002a"));
    regs.insert(QStringLiteral("rdx"), QStringLiteral("0xffffffffffffffff"));
    regs.insert(QStringLiteral("rcx"), QStringLiteral("0x0000000000401200"));
    regs.insert(QStringLiteral("r8"), QStringLiteral("0x0000000000000008"));
    regs.insert(QStringLiteral("r9"), QStringLiteral("0x000055555556a000"));
    regs.insert(QStringLiteral("xmm0"), QStringLiteral("{v2_double = {3.25, 0.0}}"));
    regs.insert(QStringLiteral("xmm1"), QStringLiteral("0x3ff0000000000000"));  // 1.0 IEEE-754 double
    regs.insert(QStringLiteral("xmm2"), QStringLiteral("-2.5"));
    regs.insert(QStringLiteral("xmm3"), QStringLiteral("0x0"));

    const auto abiSlots = SysVAmd64AbiDecoder::decodeArguments(regs);
    QCOMPARE(abiSlots.size(), 10);

    // Integer / pointer slots: arg0/this -> rdi, arg1 -> rsi, arg2 -> rdx, arg3 -> rcx, arg4 -> r8, arg5 -> r9
    QCOMPARE(abiSlots[0].regName, QStringLiteral("rdi"));
    QVERIFY(abiSlots[0].roleLabel.contains(QStringLiteral("this")) && abiSlots[0].roleLabel.contains(QStringLiteral("arg0")));
    QVERIFY(abiSlots[0].looksLikePointer);
    QCOMPARE(abiSlots[0].uintVal, static_cast<uint64_t>(0x7fff12345678ULL));

    QCOMPARE(abiSlots[1].regName, QStringLiteral("rsi"));
    QCOMPARE(abiSlots[1].roleLabel, QStringLiteral("arg1"));
    QVERIFY(!abiSlots[1].looksLikePointer);
    QCOMPARE(abiSlots[1].uintVal, static_cast<uint64_t>(42ULL));

    QCOMPARE(abiSlots[2].regName, QStringLiteral("rdx"));
    QCOMPARE(abiSlots[2].roleLabel, QStringLiteral("arg2"));
    QCOMPARE(abiSlots[2].intVal, static_cast<int64_t>(-1LL));

    QCOMPARE(abiSlots[3].regName, QStringLiteral("rcx"));
    QCOMPARE(abiSlots[3].roleLabel, QStringLiteral("arg3"));
    QVERIFY(abiSlots[3].looksLikePointer);

    QCOMPARE(abiSlots[4].regName, QStringLiteral("r8"));
    QCOMPARE(abiSlots[4].roleLabel, QStringLiteral("arg4"));

    QCOMPARE(abiSlots[5].regName, QStringLiteral("r9"));
    QCOMPARE(abiSlots[5].roleLabel, QStringLiteral("arg5"));
    QVERIFY(abiSlots[5].looksLikePointer);

    // Floating-point slots: fp0..fp3 -> xmm0..xmm3
    QCOMPARE(abiSlots[6].regName, QStringLiteral("xmm0"));
    QCOMPARE(abiSlots[6].roleLabel, QStringLiteral("fp0"));
    QVERIFY(abiSlots[6].isFloat && abiSlots[6].validNumeric);
    QCOMPARE(abiSlots[6].doubleVal, 3.25);

    QCOMPARE(abiSlots[7].regName, QStringLiteral("xmm1"));
    QCOMPARE(abiSlots[7].roleLabel, QStringLiteral("fp1"));
    QVERIFY(abiSlots[7].isFloat && abiSlots[7].validNumeric);
    QCOMPARE(abiSlots[7].doubleVal, 1.0);

    QCOMPARE(abiSlots[8].regName, QStringLiteral("xmm2"));
    QCOMPARE(abiSlots[8].roleLabel, QStringLiteral("fp2"));
    QCOMPARE(abiSlots[8].doubleVal, -2.5);

    QCOMPARE(abiSlots[9].regName, QStringLiteral("xmm3"));
    QCOMPARE(abiSlots[9].roleLabel, QStringLiteral("fp3"));
    QCOMPARE(abiSlots[9].doubleVal, 0.0);
  }

  void testPointerHeuristicBounds() {
    QVERIFY(!SysVAmd64AbiDecoder::isLikelyPointer(0x0ULL));
    QVERIFY(!SysVAmd64AbiDecoder::isLikelyPointer(0x3fffffULL));
    QVERIFY(SysVAmd64AbiDecoder::isLikelyPointer(0x400000ULL));
    QVERIFY(SysVAmd64AbiDecoder::isLikelyPointer(0x7fffffffffffULL));
    QVERIFY(!SysVAmd64AbiDecoder::isLikelyPointer(0x800000000000ULL));
    QVERIFY(!SysVAmd64AbiDecoder::isLikelyPointer(0xffffffffffffffffULL));
  }

  void testCastExpressionFormattingAndStrippedFrameDetection() {
    QCOMPARE(SysVAmd64AbiDecoder::formatCastExpression(QStringLiteral("mfem::Vector"), QStringLiteral("rdi")),
             QStringLiteral("*(mfem::Vector*)$rdi"));
    QCOMPARE(SysVAmd64AbiDecoder::formatCastExpression(QStringLiteral("  mfem::GMRESSolver  "), QStringLiteral("$rsi")),
             QStringLiteral("*(mfem::GMRESSolver*)$rsi"));
    QCOMPARE(SysVAmd64AbiDecoder::formatCastExpression(QStringLiteral("double[16]"), QStringLiteral("RDX")),
             QStringLiteral("*(double[16]*)$rdx"));
    QVERIFY(SysVAmd64AbiDecoder::formatCastExpression(QString(), QStringLiteral("rdi")).isEmpty());
    QVERIFY(SysVAmd64AbiDecoder::formatCastExpression(QStringLiteral("int\n-exec-run"), QStringLiteral("rdi")).isEmpty());

    QVERIFY(SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QString(), 0));
    QVERIFY(SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QStringLiteral("??"), 0));
    QVERIFY(SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QStringLiteral("/tmp/foo.cpp"), 0));
    QVERIFY(!SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QStringLiteral("/tmp/foo.cpp"), 42));
  }
};

QTEST_GUILESS_MAIN(TestSysVAmd64AbiDecoder)
#include "test_sysv_abi_decoder.moc"
