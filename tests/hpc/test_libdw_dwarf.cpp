/**
 * @file test_libdw_dwarf.cpp
 * @brief Headless QTest suite for optional elfutils libdw DWARF 4/5 line lookup, inline chains, and struct layout.
 */

#include <limits>

#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/binary/ElfBinaryInspector.hpp"
#include "core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "core/hpc/dwarf/LibdwDwarfReader.hpp"

using gridlock::core::ElfBinaryInspector;
using gridlock::core::hpc::DwarfInlineFrame;
using gridlock::core::hpc::DwarfLineEntry;
using gridlock::core::hpc::DwarfStructLayoutAnalyzer;
using gridlock::core::hpc::LibdwDwarfReader;
using gridlock::core::hpc::StructFieldLayout;
using gridlock::core::hpc::StructLayoutReport;

class TestLibdwDwarf : public QObject {
    Q_OBJECT

private slots:
    void testDwarfLineLookupInlineChainAndStructLayout();
    void testTypeNameAllowlistAndBitfieldBounds();
};

void TestLibdwDwarf::testDwarfLineLookupInlineChainAndStructLayout() {
    const QString cxx = QStandardPaths::findExecutable(QStringLiteral("g++"));
    if (cxx.isEmpty()) QSKIP("g++ compiler not found in PATH");

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    // Fixture 1: -g -O0 binary with rich struct (mixed alignments, bitfields, nested struct,
    //            64-byte cache-line straddle, union, and virtual class with vptr).
    const QString structSrc = tmpDir.filePath(QStringLiteral("dwarf_struct_fixture.cpp"));
    const QString structBin = tmpDir.filePath(QStringLiteral("dwarf_struct_fixture"));
    {
        QFile f(structSrc);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(
            "#include <cstdint>\n"
            "struct InnerCell {\n"
            "    int32_t id;\n"
            "    double weight;\n"
            "};\n"
            "struct HaloParticle {\n"
            "    char tag;\n"
            "    double energy;\n"
            "    uint32_t a : 3;\n"
            "    uint32_t b : 5;\n"
            "    InnerCell inner;\n"
            "    char payload[22];\n"
            "    double velocity;\n"
            "};\n"
            "union ScalarUnion {\n"
            "    uint64_t bits;\n"
            "    double dbl;\n"
            "};\n"
            "struct BasePoly {\n"
            "    virtual ~BasePoly() = default;\n"
            "    int baseVal;\n"
            "};\n"
            "int computeSum(const HaloParticle& p) {\n"
            "    int acc = static_cast<int>(p.tag) + static_cast<int>(p.a + p.b);\n"
            "    acc += p.inner.id;\n"
            "    return acc;\n"
            "}\n"
            "int main() {\n"
            "    HaloParticle p{};\n"
            "    p.tag = 7;\n"
            "    p.energy = 3.5;\n"
            "    p.a = 5;\n"
            "    p.b = 17;\n"
            "    p.inner.id = 42;\n"
            "    p.inner.weight = 1.25;\n"
            "    p.velocity = 9.0;\n"
            "    ScalarUnion u{};\n"
            "    u.dbl = p.energy;\n"
            "    BasePoly bp{};\n"
            "    bp.baseVal = static_cast<int>(u.bits & 0xff);\n"
            "    return computeSum(p) + bp.baseVal;\n"
            "}\n");
    }
    {
        QProcess p;
        p.start(cxx, {QStringLiteral("-std=c++20"), QStringLiteral("-g"), QStringLiteral("-O0"),
                      structSrc, QStringLiteral("-o"), structBin});
        QVERIFY(p.waitForFinished(15000));
        QCOMPARE(p.exitCode(), 0);
    }

    // Fixture 2: -g -O2 binary with guaranteed always_inline call chain for DW_TAG_inlined_subroutine.
    const QString inlineSrc = tmpDir.filePath(QStringLiteral("dwarf_inline_fixture.cpp"));
    const QString inlineBin = tmpDir.filePath(QStringLiteral("dwarf_inline_fixture"));
    {
        QFile f(inlineSrc);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(
            "volatile int g_sink = 0;\n"
            "__attribute__((always_inline)) static inline int leafCompute(int v) {\n"
            "    int t = v * 3 + 7;\n"
            "    g_sink = t;\n"
            "    return t;\n"
            "}\n"
            "__attribute__((noinline)) int outerDriver(int x) {\n"
            "    int y = leafCompute(x + 1);\n"
            "    return y * 2;\n"
            "}\n"
            "int main(int argc, char**) {\n"
            "    return outerDriver(argc);\n"
            "}\n");
    }
    {
        QProcess p;
        p.start(cxx, {QStringLiteral("-std=c++20"), QStringLiteral("-g"), QStringLiteral("-O2"),
                      inlineSrc, QStringLiteral("-o"), inlineBin});
        QVERIFY(p.waitForFinished(15000));
        QCOMPARE(p.exitCode(), 0);
    }

#if GRIDLOCK_HAS_LIBDW
    QVERIFY(LibdwDwarfReader::isAvailable());

    // 1a. In-process .debug_line bidirectional resolution via LibdwDwarfReader & ElfBinaryInspector.
    LibdwDwarfReader reader(structBin);
    QVERIFY2(reader.isValid(), "LibdwDwarfReader must open unstripped DWARF binary");
    const uint64_t lineAddr = reader.lineToAddress(QStringLiteral("dwarf_struct_fixture.cpp"), 25);
    QVERIFY2(lineAddr != 0ULL, "lineToAddress must resolve computeSum body line");
    const DwarfLineEntry rev = reader.addressToLine(lineAddr);
    QVERIFY(rev.line > 0 && rev.filePath.endsWith(QStringLiteral("dwarf_struct_fixture.cpp")));
    QCOMPARE(rev.line, 25);

    ElfBinaryInspector inspector(structBin);
    QVERIFY(inspector.isValid() && inspector.useLibdw());
    const uint64_t elfLineAddr = inspector.sourceLocationToAddress(structSrc, 25);
    QVERIFY(elfLineAddr != 0ULL);
    const auto elfLoc = inspector.addressToSourceLocation(elfLineAddr);
    QVERIFY(elfLoc.isValid());
    QCOMPARE(elfLoc.line, 25);

    // 1b. Inlined call-site chain (DW_TAG_inlined_subroutine) at leafCompute's inlined instructions.
    LibdwDwarfReader inlineReader(inlineBin);
    QVERIFY(inlineReader.isValid());
    const uint64_t inlinedAddr = inlineReader.lineToAddress(QStringLiteral("dwarf_inline_fixture.cpp"), 4);
    QVERIFY2(inlinedAddr != 0ULL, "Must find inlined leafCompute address at line 4");
    const QVector<DwarfInlineFrame> chain = inlineReader.inlineChainAtAddress(inlinedAddr);
    QVERIFY2(chain.size() >= 2,
             qPrintable(QStringLiteral("Expected inlined + outer frames, got %1").arg(chain.size())));
    bool sawLeafInlined = false;
    bool sawOuter = false;
    for (const auto& fr : chain) {
        if (fr.isInlined && fr.functionName.contains(QStringLiteral("leafCompute")) && fr.callLine == 8) {
            sawLeafInlined = true;
        }
        if (!fr.isInlined && fr.functionName.contains(QStringLiteral("outerDriver"))) {
            sawOuter = true;
        }
    }
    QVERIFY2(sawLeafInlined, "Inline chain must contain DW_TAG_inlined_subroutine leafCompute called at line 8");
    QVERIFY2(sawOuter, "Inline chain must contain enclosing DW_TAG_subprogram outerDriver");

    // 2. In-process .debug_info struct layout, bitfields, nested struct, padding holes, and cache-line straddle.
    const StructLayoutReport rep =
        DwarfStructLayoutAnalyzer::analyzeStructFromBinary(structBin, QStringLiteral("HaloParticle"));
    QVERIFY2(rep.isValid(), qPrintable(rep.errorMessage));
    // Expected x86_64 layout of HaloParticle:
    //   tag (off 0, sz 1) + 7-byte hole -> energy (off 8, sz 8)
    //   a:3 (off 16:0, sz 4) + b:5 (off 16:3, sz 4) + 4-byte hole
    //   inner (off 24, sz 16) -> payload[22] (off 40, sz 22) + 2-byte hole -> velocity (off 64, sz 8) => sizeof 72
    QCOMPARE(rep.totalSize, static_cast<size_t>(72));
    QCOMPARE(rep.naturalAlignment, static_cast<size_t>(8));
    QVERIFY(rep.totalPaddingBytes >= 13);  // 7 + 4 + 2 bytes of internal holes
    QVERIFY(rep.cacheLineCount >= 2);

    auto findField = [&](const QString& name) -> const StructFieldLayout* {
        for (const auto& e : rep.entries) {
            if (!e.isPaddingHole && e.name == name) return &e;
        }
        return nullptr;
    };
    const auto* fTag = findField(QStringLiteral("tag"));
    const auto* fEnergy = findField(QStringLiteral("energy"));
    const auto* fA = findField(QStringLiteral("a"));
    const auto* fB = findField(QStringLiteral("b"));
    const auto* fInner = findField(QStringLiteral("inner"));
    const auto* fVel = findField(QStringLiteral("velocity"));
    QVERIFY(fTag && fEnergy && fA && fB && fInner && fVel);
    QCOMPARE(fTag->byteOffset, static_cast<size_t>(0));
    QCOMPARE(fTag->byteSize, static_cast<size_t>(1));
    QCOMPARE(fEnergy->byteOffset, static_cast<size_t>(8));
    QCOMPARE(fEnergy->byteSize, static_cast<size_t>(8));
    QVERIFY(fA->isBitfield && fA->byteOffset == 16 && fA->bitOffset == 0 && fA->bitWidth == 3);
    QVERIFY(fB->isBitfield && fB->byteOffset == 16 && fB->bitOffset == 3 && fB->bitWidth == 5);
    QCOMPARE(fInner->byteOffset, static_cast<size_t>(24));
    QCOMPARE(fInner->byteSize, static_cast<size_t>(16));
    QCOMPARE(fVel->byteOffset, static_cast<size_t>(64));

    bool saw7ByteHole = false;
    for (const auto& e : rep.entries) {
        if (e.isPaddingHole && e.byteOffset == 1 && e.byteSize == 7 &&
            e.name.contains(QStringLiteral("7-byte hole"))) {
            saw7ByteHole = true;
        }
    }
    QVERIFY2(saw7ByteHole, "Expected /* XXX 7-byte hole */ between tag and energy");

    // Union and polymorphic vptr detection via libdw.
    const StructLayoutReport unionRep =
        DwarfStructLayoutAnalyzer::analyzeStructFromBinary(structBin, QStringLiteral("ScalarUnion"));
    QVERIFY2(unionRep.isValid(), qPrintable(unionRep.errorMessage));
    QCOMPARE(unionRep.totalSize, static_cast<size_t>(8));

    const StructLayoutReport polyRep =
        DwarfStructLayoutAnalyzer::analyzeStructFromBinary(structBin, QStringLiteral("BasePoly"));
    QVERIFY2(polyRep.isValid(), qPrintable(polyRep.errorMessage));
    bool sawVptr = false;
    for (const auto& e : polyRep.entries) {
        if (e.isVptr && e.byteOffset == 0) sawVptr = true;
    }
    QVERIFY2(sawVptr, "Polymorphic BasePoly must detect vptr at offset 0");
#else
    QVERIFY(!LibdwDwarfReader::isAvailable());
    LibdwDwarfReader disabledReader(structBin);
    QVERIFY(!disabledReader.isValid());
#endif

    // 3. Graceful Fallback Parity: bypassing libdw and inspecting a stripped ELF degrade cleanly.
    ElfBinaryInspector fallbackInspector(structBin);
    QVERIFY(fallbackInspector.isValid());
    fallbackInspector.setUseLibdw(false);
    const uint64_t objdumpAddr = fallbackInspector.sourceLocationToAddress(structSrc, 25);
    QVERIFY2(objdumpAddr != 0ULL, "objdump --dwarf=decodedline fallback must resolve source line 25");

    const StructLayoutReport gdbFallbackRep =
        DwarfStructLayoutAnalyzer::analyzeStructFromBinary(structBin, QStringLiteral("HaloParticle"),
                                                           std::chrono::milliseconds(4000), false);
    if (!QStandardPaths::findExecutable(QStringLiteral("gdb")).isEmpty()) {
        QVERIFY2(gdbFallbackRep.isValid(), qPrintable(gdbFallbackRep.errorMessage));
        QCOMPARE(gdbFallbackRep.totalSize, static_cast<size_t>(72));
    }

    // Stripped binary (no .debug_info / .debug_line) must degrade gracefully with zero crashes.
    const QString stripBin = tmpDir.filePath(QStringLiteral("dwarf_stripped_fixture"));
    QVERIFY(QFile::copy(structBin, stripBin));
    const QString stripExe = QStandardPaths::findExecutable(QStringLiteral("strip"));
    if (!stripExe.isEmpty()) {
        QProcess sp;
        sp.start(stripExe, {QStringLiteral("--strip-debug"), stripBin});
        QVERIFY(sp.waitForFinished(5000));
        QCOMPARE(sp.exitCode(), 0);
        LibdwDwarfReader strippedReader(stripBin);
        QVERIFY(strippedReader.collectAllLineEntries().isEmpty());
        const StructLayoutReport strippedRep =
            DwarfStructLayoutAnalyzer::analyzeStructFromBinary(stripBin, QStringLiteral("HaloParticle"));
        QVERIFY(!strippedRep.isValid());
    }
}

void TestLibdwDwarf::testTypeNameAllowlistAndBitfieldBounds() {
    // 1. Type names containing newlines, shell metacharacters, or leading '-' are rejected before spawning gdb.
    for (const QString& badType : {QStringLiteral("Foo\nshell id"),
                                   QStringLiteral("Foo; shell id"),
                                   QStringLiteral("Foo`id`"),
                                   QStringLiteral("-ex shell id")}) {
        const StructLayoutReport rep =
            DwarfStructLayoutAnalyzer::analyzeStructFromBinary(QStringLiteral("/bin/sh"), badType,
                                                               std::chrono::milliseconds(1000), false);
        QVERIFY(!rep.isValid());
        QVERIFY(rep.errorMessage.contains(QStringLiteral("Invalid C/C++ type identifier")));
    }

    // 2. Out-of-range bitfield offsets (< 0 or >= 64) and offset overflows return "<out of range>" without UB.
    const QByteArray bytes(8, '\xFF');
    StructFieldLayout bfHigh;
    bfHigh.name = QStringLiteral("bad_high");
    bfHigh.typeName = QStringLiteral("unsigned int");
    bfHigh.byteOffset = 0;
    bfHigh.byteSize = 4;
    bfHigh.isBitfield = true;
    bfHigh.bitOffset = 64;
    bfHigh.bitWidth = 3;
    QCOMPARE(DwarfStructLayoutAnalyzer::decodeFieldValue(bfHigh, bytes, 0), QStringLiteral("<out of range>"));

    StructFieldLayout bfNeg = bfHigh;
    bfNeg.bitOffset = -1;
    QCOMPARE(DwarfStructLayoutAnalyzer::decodeFieldValue(bfNeg, bytes, 0), QStringLiteral("<out of range>"));

    StructFieldLayout overflowOff;
    overflowOff.name = QStringLiteral("overflow");
    overflowOff.typeName = QStringLiteral("uint32_t");
    overflowOff.byteOffset = std::numeric_limits<size_t>::max() - 2;
    overflowOff.byteSize = 4;
    QCOMPARE(DwarfStructLayoutAnalyzer::decodeFieldValue(overflowOff, bytes, 8), QStringLiteral("<out of range>"));
}

QTEST_MAIN(TestLibdwDwarf)
#include "test_libdw_dwarf.moc"
