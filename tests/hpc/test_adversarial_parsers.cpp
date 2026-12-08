/**
 * @file test_adversarial_parsers.cpp
 * @brief Deterministic adversarial fuzz & concurrency QTest suite covering GDB/MI nesting limits,
 *        DAP JsonRpcFramer bounds, corrupted ELF/DWARF/Capstone inputs, catastrophic regex timeout,
 *        and 256-rank 100,000-message burst backpressure under concurrent cancellation.
 */

#include <atomic>
#include <cstdint>
#include <cstring>
#include <elf.h>
#include <random>
#include <thread>

#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/binary/CapstoneDecoder.hpp"
#include "../../src/core/binary/ElfBinaryInspector.hpp"
#include "../../src/core/hpc/dwarf/LibdwDwarfReader.hpp"
#include "../../src/core/hpc/gdb/GdbMiParser.hpp"
#include "../../src/core/utils/JsonRpcFramer.hpp"
#include "../../src/core/utils/RankOutputRingBuffer.hpp"
#include "../../src/core/utils/WorkspaceReplaceEngine.hpp"

using gridlock::core::CapstoneDecoder;
using gridlock::core::DisasmArchitecture;
using gridlock::core::ElfBinaryInspector;
using gridlock::core::JsonRpcFramer;
using gridlock::core::hpc::LibdwDwarfReader;
using gridlock::core::utils::RankOutputRingBuffer;
using gridlock::core::utils::WorkspaceReplaceEngine;
using gridlock::core::utils::WorkspaceReplaceRequest;

class TestAdversarialParsers : public QObject {
    Q_OBJECT

private slots:
    void testAdversarialGdbMiAndDapFraming() {
        // 1. Deeply nested MI tuples/lists (500 levels deep) must be rejected by kMaxMiNestingDepth (<= 64).
        QVERIFY(gridlock::mi::kMaxMiNestingDepth <= 64);
        const QString deepList = QStringLiteral("frames=") + QString(500, QLatin1Char('[')) + QString(500, QLatin1Char(']'));
        bool found = true;
        const QString body = gridlock::mi::extractMiListBody(deepList, QStringLiteral("frames=["), &found);
        QVERIFY(!found);
        QVERIFY(body.isEmpty());

        // 2. Deterministic 500-payload fuzz sweep over MI parser and DAP JsonRpcFramer (seed 0x47524944u).
        std::mt19937 rng(0x47524944u);
        JsonRpcFramer framer;
        static constexpr const char kAlphabet[] = "[]{}\"\\=,a0\n\r\t\x1b\xff\xfe:";
        for (int iter = 0; iter < 500; ++iter) {
            const int len = static_cast<int>(rng() % 180) + 1;
            QByteArray raw(len, '\0');
            for (int i = 0; i < len; ++i) {
                raw[i] = kAlphabet[rng() % (sizeof(kAlphabet) - 1)];
            }
            const QString miLine = QString::fromUtf8(raw);
            bool f1 = false;
            (void)gridlock::mi::extractMiTupleBody(miLine, QStringLiteral("frame={"), &f1);
            (void)gridlock::mi::extractTopLevelMiTuples(miLine);
            (void)gridlock::mi::parseMiTupleFields(miLine);

            // Feed mutated chunks into JsonRpcFramer.
            (void)framer.feed(raw);
            QVERIFY(framer.bufferedBytes() <= framer.maxBufferBytes());
        }
        framer.clear();

        // 3. Oversized and negative Content-Length headers must be rejected immediately without huge allocations.
        const auto hugeRes = framer.feed(QByteArrayLiteral("Content-Length: 999999999\r\n\r\n{}"));
        QVERIFY(!hugeRes.errors.isEmpty());
        QCOMPARE(framer.bufferedBytes(), 0);

        const auto negRes = framer.feed(QByteArrayLiteral("Content-Length: -1\r\n\r\n{}"));
        QVERIFY(!negRes.errors.isEmpty());

        // 4. Invalid UTF-8 JSON-RPC body + byte-by-byte fragmented stream recovery.
        const QByteArray badBody("{\"seq\":1,\"bad\":\"\xFF\xFE\"}", 22);
        const QByteArray framedBad = "Content-Length: " + QByteArray::number(badBody.size()) + "\r\n\r\n" + badBody;
        JsonRpcFramer::FeedResult fragOut;
        for (qsizetype i = 0; i < framedBad.size(); ++i) {
            const auto step = framer.feed(framedBad.mid(i, 1));
            fragOut.payloads.append(step.payloads);
        }
        QCOMPARE(fragOut.payloads.size(), 1);
        QCOMPARE(fragOut.payloads.first(), badBody);
    }

    void testCorruptedElfDwarfAndMachineBytes() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        // 1. Truncated ELF header.
        ElfBinaryInspector inspector;
        QVERIFY(!inspector.loadFromData(QByteArray("\x7f""ELF\x02\x01\x01", 7), QStringLiteral("trunc.elf")));

        // 2. ELF64 header with out-of-bounds e_shoff > fileSize and bogus section count.
        QByteArray badElf(sizeof(Elf64_Ehdr) + 32, '\0');
        Elf64_Ehdr ehdr{};
        ehdr.e_ident[EI_MAG0] = ELFMAG0;
        ehdr.e_ident[EI_MAG1] = ELFMAG1;
        ehdr.e_ident[EI_MAG2] = ELFMAG2;
        ehdr.e_ident[EI_MAG3] = ELFMAG3;
        ehdr.e_ident[EI_CLASS] = ELFCLASS64;
        ehdr.e_ident[EI_DATA] = ELFDATA2LSB;
        ehdr.e_ident[EI_VERSION] = EV_CURRENT;
        ehdr.e_machine = EM_X86_64;
        ehdr.e_ehsize = sizeof(Elf64_Ehdr);
        ehdr.e_shoff = 0x7FFFFFFF0000ULL;
        ehdr.e_shentsize = sizeof(Elf64_Shdr);
        ehdr.e_shnum = 500;
        std::memcpy(badElf.data(), &ehdr, sizeof(Elf64_Ehdr));
        (void)inspector.loadFromData(badElf, QStringLiteral("oob_shoff.elf"));
        QVERIFY(inspector.sections().isEmpty());
        QVERIFY(inspector.symbols().isEmpty());

        // 3. LibdwDwarfReader on corrupted ELF file fails cleanly without crashing.
        const QString badPath = tmpDir.filePath(QStringLiteral("corrupt.elf"));
        {
            QFile f(badPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(badElf);
            f.close();
        }
        LibdwDwarfReader dw;
        (void)dw.open(badPath);
        QVERIFY(dw.addressToLine(0x401000).line < 0);

        // 4. CapstoneDecoder on invalid / random x86_64 & aarch64 bytes never crashes.
        std::mt19937 rng(0x47524944u);
        QByteArray garbage(256, '\0');
        for (int i = 0; i < garbage.size(); ++i) garbage[i] = static_cast<char>(rng() & 0xFFu);
        if (CapstoneDecoder::isAvailable()) {
            CapstoneDecoder decX64(DisasmArchitecture::X86_64);
            (void)decX64.decode(garbage, 0x401000, 64);
            CapstoneDecoder decArm(DisasmArchitecture::AArch64);
            (void)decArm.decode(garbage, 0x401000, 64);
        }
    }

    void testPathologicalRegexTimeoutAndCancellation() {
        QTemporaryDir wsDir;
        QVERIFY(wsDir.isValid());
        const QString victimPath = wsDir.filePath(QStringLiteral("backtrack.txt"));
        {
            QFile f(victimPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            // 32 'a's followed by '!' triggers exponential backtracking on `(a+)+$` without step limits.
            f.write(QByteArray(32, 'a') + "!\n");
            f.close();
        }

        WorkspaceReplaceRequest req;
        req.workspaceRoot = wsDir.path();
        req.query = QStringLiteral("(a+)+$");
        req.replacement = QStringLiteral("X");
        req.options.useRegex = true;
        req.regexTimeout = std::chrono::milliseconds(80);

        QElapsedTimer timer;
        timer.start();
        const auto res = WorkspaceReplaceEngine::preview(req);
        QVERIFY2(timer.elapsed() < 150, qPrintable(QStringLiteral("Regex took %1ms").arg(timer.elapsed())));
        QVERIFY(res.timedOut);
        QVERIFY(!res.errorString.isEmpty());
    }

    void test256RankOutputBurstAndConcurrentCancellation() {
        constexpr int kRanks = 256;
        constexpr int kTotalMessages = 100000;
        constexpr int kMaxLinesPerRank = 200;

        RankOutputRingBuffer buffer(kMaxLinesPerRank);
        std::atomic<bool> cancelFlag{false};

        QElapsedTimer timer;
        timer.start();

        // Pump 100,000 messages across 256 ranks from 4 producer threads while a canceller triggers mid-flight.
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; ++t) {
            workers.emplace_back([&, t]() {
                const int start = (kTotalMessages / 4) * t;
                const int end = start + (kTotalMessages / 4);
                for (int i = start; i < end; ++i) {
                    if (cancelFlag.load(std::memory_order_relaxed) && (i & 0x3FF) == 0) break;
                    buffer.append(i % kRanks, QStringLiteral("msg-%1").arg(i));
                }
            });
        }
        std::thread canceller([&]() {
            for (int spin = 0; spin < 50; ++spin) {
                if (buffer.totalAppended() > 25000) break;
                std::this_thread::yield();
            }
            cancelFlag.store(true, std::memory_order_relaxed);
            buffer.cancel();
        });

        for (auto& w : workers) w.join();
        canceller.join();

        QVERIFY2(timer.elapsed() < 250, qPrintable(QStringLiteral("256-rank burst took %1ms").arg(timer.elapsed())));
        for (int r = 0; r < kRanks; ++r) {
            QVERIFY(buffer.lineCountForRank(r) <= kMaxLinesPerRank);
        }
        QVERIFY(buffer.totalAppended() > 0);
    }
};

int run_adversarial_parsers(int argc, char** argv) {
  TestAdversarialParsers tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_adversarial_parsers.moc"
