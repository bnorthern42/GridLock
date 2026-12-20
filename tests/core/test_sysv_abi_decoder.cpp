/**
 * @file test_sysv_abi_decoder.cpp
 * @brief Unit tests for System V AMD64 ABI argument decoding, pointer heuristics, and cast formatting.
 */

#include <cmath>
#include <limits>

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

  void testStackSpillExtraRegsStructPairsAndXmmEdgeCases() {
    // 1. > 6 integer arguments (stack spill context): map contains all 6 SysV integer registers
    //    plus rsp/rbp/r10/r11/rax and extra xmm4..xmm7. Decoder must preserve the 10 canonical
    //    entry-register slots cleanly without shifting or misclassifying stack/scratch registers.
    QHash<QString, QString> regs;
    regs.insert(QStringLiteral("rdi"), QStringLiteral("0x000000010000000a"));  // struct pair lo (field a=10, b=1)
    regs.insert(QStringLiteral("rsi"), QStringLiteral("0xdeadbeef00000002"));  // struct pair hi (signed negative)
    regs.insert(QStringLiteral("rdx"), QStringLiteral("0x0000555555555140 <main+16>"));
    regs.insert(QStringLiteral("rcx"), QStringLiteral("12345"));  // decimal value
    regs.insert(QStringLiteral("r8"), QStringLiteral("0x0000000000000005"));
    regs.insert(QStringLiteral("r9"), QStringLiteral("0x0000000000000006"));
    // Stack spill pointer and non-ABI scratch registers
    regs.insert(QStringLiteral("rsp"), QStringLiteral("0x00007fffffffdf00"));
    regs.insert(QStringLiteral("rbp"), QStringLiteral("0x00007fffffffdf40"));
    regs.insert(QStringLiteral("r10"), QStringLiteral("0x0000000000000007"));
    regs.insert(QStringLiteral("r11"), QStringLiteral("0x0000000000000008"));
    regs.insert(QStringLiteral("rax"), QStringLiteral("0x0000000000000000"));
    // Struct-by-value SSE pair (e.g., complex<double> real/imag in xmm0, xmm1) + IEEE-754 specials
    regs.insert(QStringLiteral("xmm0"), QStringLiteral("{v2_double = {1.25e-10, -9.5}}"));
    regs.insert(QStringLiteral("xmm1"), QStringLiteral("0x7ff0000000000000"));  // +inf
    regs.insert(QStringLiteral("xmm2"), QStringLiteral("0xfff0000000000000"));  // -inf
    regs.insert(QStringLiteral("xmm3"), QStringLiteral("0x7ff8000000000000"));  // qNaN
    regs.insert(QStringLiteral("xmm4"), QStringLiteral("99.5"));

    const auto abiSlots = SysVAmd64AbiDecoder::decodeArguments(regs);
    QCOMPARE(abiSlots.size(), 10);

    // Struct-by-value integer register pair (rdi, rsi) preserves full 64-bit bit patterns.
    QVERIFY(abiSlots[0].validNumeric);
    QCOMPARE(abiSlots[0].uintVal, static_cast<uint64_t>(0x000000010000000aULL));
    QVERIFY(abiSlots[1].validNumeric);
    QCOMPARE(abiSlots[1].uintVal, static_cast<uint64_t>(0xdeadbeef00000002ULL));
    QVERIFY(abiSlots[1].intVal < 0);
    QVERIFY(!abiSlots[1].looksLikePointer);
    QVERIFY(abiSlots[1].decodedSummary.contains(QStringLiteral("u)")));

    // Symbol suffix stripped cleanly from rdx; decimal rcx parsed cleanly.
    QVERIFY(abiSlots[2].validNumeric && abiSlots[2].looksLikePointer);
    QCOMPARE(abiSlots[2].uintVal, static_cast<uint64_t>(0x0000555555555140ULL));
    QVERIFY(abiSlots[2].decodedSummary.contains(QStringLiteral("[ptr]")));
    QVERIFY(abiSlots[3].validNumeric && !abiSlots[3].looksLikePointer);
    QCOMPARE(abiSlots[3].uintVal, static_cast<uint64_t>(12345ULL));
    QCOMPARE(abiSlots[4].uintVal, static_cast<uint64_t>(5ULL));
    QCOMPARE(abiSlots[5].uintVal, static_cast<uint64_t>(6ULL));

    // Floating-point slots decode scientific notation and IEEE-754 +/-Inf and qNaN.
    QVERIFY(abiSlots[6].isFloat && abiSlots[6].validNumeric);
    QCOMPARE(abiSlots[6].doubleVal, 1.25e-10);
    QVERIFY(abiSlots[7].isFloat && abiSlots[7].validNumeric);
    QVERIFY(std::isinf(abiSlots[7].doubleVal) && abiSlots[7].doubleVal > 0.0);
    QVERIFY(abiSlots[8].isFloat && abiSlots[8].validNumeric);
    QVERIFY(std::isinf(abiSlots[8].doubleVal) && abiSlots[8].doubleVal < 0.0);
    QVERIFY(abiSlots[9].isFloat && abiSlots[9].validNumeric);
    QVERIFY(std::isnan(abiSlots[9].doubleVal));
  }

  void testMissingIncompleteMapsPointerBoundsAndCastFormatting() {
    // 1. Completely empty register map yields 10 unavailable slots.
    const auto emptySlots = SysVAmd64AbiDecoder::decodeArguments({});
    QCOMPARE(emptySlots.size(), 10);
    for (const auto& s : emptySlots) {
      QVERIFY(s.rawHex.isEmpty());
      QVERIFY(!s.validNumeric);
      QVERIFY(!s.looksLikePointer);
      QCOMPARE(s.decodedSummary, QStringLiteral("<unavailable>"));
    }

    // 2. Partial / uppercase / malformed register map exercises case-insensitive lookup and fallbacks.
    QHash<QString, QString> partial;
    partial.insert(QStringLiteral("RDI"), QStringLiteral("0x0000000000400000"));
    partial.insert(QStringLiteral("RSI"), QStringLiteral("<optimized out>"));
    partial.insert(QStringLiteral("RDX"), QStringLiteral("0xZZZZ"));
    partial.insert(QStringLiteral("XMM1"), QStringLiteral("{v4_float = {bad}}"));
    partial.insert(QStringLiteral("XMM2"), QStringLiteral("0x8000000000000000"));  // -0.0

    const auto pSlots = SysVAmd64AbiDecoder::decodeArguments(partial);
    QCOMPARE(pSlots.size(), 10);
    QVERIFY(pSlots[0].validNumeric && pSlots[0].looksLikePointer);
    QCOMPARE(pSlots[0].uintVal, static_cast<uint64_t>(0x400000ULL));

    QVERIFY(!pSlots[1].validNumeric);
    QCOMPARE(pSlots[1].decodedSummary, QStringLiteral("<optimized out>"));
    QVERIFY(!pSlots[2].validNumeric);
    QCOMPARE(pSlots[2].decodedSummary, QStringLiteral("0xZZZZ"));
    QCOMPARE(pSlots[3].decodedSummary, QStringLiteral("<unavailable>"));

    QVERIFY(!pSlots[7].validNumeric);
    QCOMPARE(pSlots[7].decodedSummary, QStringLiteral("{v4_float = {bad}}"));
    QVERIFY(pSlots[8].validNumeric);
    QCOMPARE(pSlots[8].doubleVal, 0.0);
    QVERIFY(std::signbit(pSlots[8].doubleVal));

    // 3. Pointer heuristic exact boundaries.
    QVERIFY(!SysVAmd64AbiDecoder::isLikelyPointer(0x0ULL));
    QVERIFY(!SysVAmd64AbiDecoder::isLikelyPointer(0x3fffffULL));
    QVERIFY(SysVAmd64AbiDecoder::isLikelyPointer(0x400000ULL));
    QVERIFY(SysVAmd64AbiDecoder::isLikelyPointer(0x7fffffffffffULL));
    QVERIFY(!SysVAmd64AbiDecoder::isLikelyPointer(0x800000000000ULL));
    QVERIFY(!SysVAmd64AbiDecoder::isLikelyPointer(std::numeric_limits<uint64_t>::max()));

    // 4. Cast expression formatting (including stack-spilled / $ prefixed regs and injection guards).
    QCOMPARE(SysVAmd64AbiDecoder::formatCastExpression(QStringLiteral("MyStruct"), QStringLiteral("$RDI")),
             QStringLiteral("*(MyStruct*)$rdi"));
    QCOMPARE(SysVAmd64AbiDecoder::formatCastExpression(QStringLiteral("  const double  "), QStringLiteral(" rsp ")),
             QStringLiteral("*(const double*)$rsp"));
    QVERIFY(SysVAmd64AbiDecoder::formatCastExpression(QString(), QStringLiteral("rdi")).isEmpty());
    QVERIFY(SysVAmd64AbiDecoder::formatCastExpression(QStringLiteral("int"), QStringLiteral("$")).isEmpty());
    QVERIFY(SysVAmd64AbiDecoder::formatCastExpression(QStringLiteral("int\n-gdb-exit"), QStringLiteral("rdi")).isEmpty());
    QVERIFY(SysVAmd64AbiDecoder::formatCastExpression(QStringLiteral("int"), QStringLiteral("rdi\r-exec-run")).isEmpty());
    QVERIFY(SysVAmd64AbiDecoder::formatCastExpression(QString::fromUtf8("int\0x", 5), QStringLiteral("rdi")).isEmpty());

    // 5. Stripped / sourceless frame detection.
    QVERIFY(SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QString(), 10));
    QVERIFY(SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QStringLiteral("   "), 10));
    QVERIFY(SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QStringLiteral(" ?? "), 42));
    QVERIFY(SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QStringLiteral("solver.cpp"), 0));
    QVERIFY(SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QStringLiteral("solver.cpp"), -5));
    QVERIFY(!SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(QStringLiteral("solver.cpp"), 1));
  }
};

int run_sysv_abi_decoder(int argc, char** argv) {
  TestSysVAmd64AbiDecoder tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_sysv_abi_decoder.moc"
