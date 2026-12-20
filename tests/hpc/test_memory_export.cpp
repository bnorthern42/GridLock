/**
 * @file test_memory_export.cpp
 * @brief Implementation of MemoryExporter format conversion unit tests.
 *
 * Exercises direct binary disk serialization, CSV matrix reshaping with typed
 * endianness decoding (Int32, Float, Double), and underflow boundary validation.
 */

#include "test_memory_export.hpp"

#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#ifdef __linux__
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QtTest/QtTest>

#include "../../src/core/hpc/memory/MemoryExporter.hpp"

using namespace gridlock::core::hpc;

/**
 * @brief Tests raw binary buffer persistence and round-trip verification.
 */
void TestMemoryExport::testExportToBinary() {
    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());
    QString path = tempFile.fileName();
    tempFile.close();

    // Construct raw byte pattern.
    std::vector<uint8_t> buffer = {0x01, 0x02, 0x03, 0x04, 0xFF, 0xAA};
    QVERIFY(MemoryExporter::exportToBinary(path.toStdString(), buffer));

    // Read file contents back from disk.
    std::ifstream in(path.toStdString(), std::ios::binary);
    std::vector<uint8_t> readBack((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    // Verify written size and bytes match exactly.
    QCOMPARE(readBack.size(), buffer.size());
    for (size_t i = 0; i < buffer.size(); ++i) {
        QCOMPARE(readBack[i], buffer[i]);
    }
}

/**
 * @brief Tests exporting Int32, Float, and Double matrices into CSV format.
 */
void TestMemoryExport::testExportToCsvTypes() {
    auto exportAndRead = [](const std::vector<uint8_t>& buf, size_t r, size_t c, DataType dt) {
        QTemporaryFile f;
        if (!f.open()) return QStringList{};
        const std::string p = f.fileName().toStdString();
        f.close();
        QStringList lines;
        if (MemoryExporter::exportToCsv(p, buf, r, c, dt)) {
            std::ifstream in(p);
            for (std::string ln; std::getline(in, ln);) lines.append(QString::fromStdString(ln));
        }
        return lines;
    };

    const std::vector<int32_t> i32 = {1, 2, 3, 4, -5, 6};
    std::vector<uint8_t> b1(i32.size() * sizeof(int32_t));
    std::memcpy(b1.data(), i32.data(), b1.size());
    const QStringList l1 = exportAndRead(b1, 2, 3, DataType::Int32);
    QCOMPARE(l1, QStringList({QStringLiteral("1,2,3"), QStringLiteral("4,-5,6")}));

    const std::vector<float> f32 = {1.5f, 2.25f, -3.125f, 4.0f};
    std::vector<uint8_t> b2(f32.size() * sizeof(float));
    std::memcpy(b2.data(), f32.data(), b2.size());
    const QStringList l2 = exportAndRead(b2, 2, 2, DataType::Float);
    QCOMPARE(l2, QStringList({QStringLiteral("1.5,2.25"), QStringLiteral("-3.125,4")}));

    const std::vector<double> f64 = {1.123456789, 2.987654321};
    std::vector<uint8_t> b3(f64.size() * sizeof(double));
    std::memcpy(b3.data(), f64.data(), b3.size());
    const QStringList l3 = exportAndRead(b3, 1, 2, DataType::Double);
    QVERIFY(!l3.isEmpty() && l3.first().startsWith(QStringLiteral("1.12345679")));
}

/**
 * @brief Tests memory buffer bounds verification to prevent out-of-bounds reads.
 */
void TestMemoryExport::testExportBoundsCheck() {
    std::vector<uint8_t> buffer = {0x00, 0x01}; // 2 bytes
    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());
    QString path = tempFile.fileName();
    tempFile.close();

    // 1 Int32 requires 4 bytes, this should safely return false.
    QVERIFY(!MemoryExporter::exportToCsv(path.toStdString(), buffer, 1, 1, DataType::Int32));
    QVERIFY(!MemoryExporter::exportToCsv(path.toStdString(), buffer, 1, 1, DataType::Float));
    QVERIFY(!MemoryExporter::exportToCsv(path.toStdString(), buffer, 1, 1, DataType::Double));
}

void TestMemoryExport::testExportErrorsAlignmentAndTruncation() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const std::vector<uint8_t> oneInt = {0x01, 0x00, 0x00, 0x00};

    // 1. Unwritable paths: missing parent directory and directory path as target file.
    const std::string missingParent = tmpDir.filePath(QStringLiteral("no_such_subdir/out.csv")).toStdString();
    QVERIFY(!MemoryExporter::exportToCsv(missingParent, oneInt, 1, 1, DataType::Int32));
    QVERIFY(!MemoryExporter::exportToBinary(missingParent, oneInt));
    QVERIFY(!MemoryExporter::exportToCsv(tmpDir.path().toStdString(), oneInt, 1, 1, DataType::Int32));
    QVERIFY(!MemoryExporter::exportToBinary(tmpDir.path().toStdString(), oneInt));

#ifdef __linux__
    // Permission errors on read-only directory and read-only existing file (skip when running as root).
    if (geteuid() != 0) {
        const QString roDir = tmpDir.filePath(QStringLiteral("readonly_dir"));
        QVERIFY(QDir().mkpath(roDir));
        const QString roFile = roDir + QStringLiteral("/locked.csv");
        {
            std::ofstream seed(roFile.toStdString());
            QVERIFY(seed.is_open());
            seed << "orig";
        }
        QCOMPARE(::chmod(roFile.toUtf8().constData(), 0444), 0);
        QCOMPARE(::chmod(roDir.toUtf8().constData(), 0555), 0);
        auto restorePerms = qScopeGuard([&]() {
            (void)::chmod(roDir.toUtf8().constData(), 0755);
            (void)::chmod(roFile.toUtf8().constData(), 0644);
        });

        QVERIFY(!MemoryExporter::exportToCsv((roDir + QStringLiteral("/new.csv")).toStdString(),
                                             oneInt, 1, 1, DataType::Int32));
        QVERIFY(!MemoryExporter::exportToBinary((roDir + QStringLiteral("/new.bin")).toStdString(), oneInt));
        QVERIFY(!MemoryExporter::exportToCsv(roFile.toStdString(), oneInt, 1, 1, DataType::Int32));
        QVERIFY(!MemoryExporter::exportToBinary(roFile.toStdString(), oneInt));
    }
#endif

    // 2. Zero / negative dimensions and empty buffers.
    const std::string dimPath = tmpDir.filePath(QStringLiteral("dim.csv")).toStdString();
    QVERIFY(!MemoryExporter::exportToCsv(dimPath, oneInt, 0, 1, DataType::Int32));
    QVERIFY(!MemoryExporter::exportToCsv(dimPath, oneInt, 1, 0, DataType::Int32));
    QVERIFY(!MemoryExporter::exportToCsv(dimPath, oneInt, -2, 2, DataType::Int32));
    QVERIFY(!MemoryExporter::exportToCsv(dimPath, oneInt, 2, -2, DataType::Int32));
    QVERIFY(!MemoryExporter::exportToCsv(dimPath, {}, 1, 1, DataType::Int32));

    const std::string emptyBinPath = tmpDir.filePath(QStringLiteral("empty.bin")).toStdString();
    QVERIFY(MemoryExporter::exportToBinary(emptyBinPath, {}));
    QCOMPARE(QFileInfo(QString::fromStdString(emptyBinPath)).size(), qint64{0});

    // 3. Truncation cap: oversized buffer writes strictly rows * cols elements, ignoring extra tail bytes.
    const std::vector<int32_t> values = {
        std::numeric_limits<int32_t>::min(),
        0,
        std::numeric_limits<int32_t>::max(),
        42,
        999,
    };
    std::vector<uint8_t> paddedBuf(values.size() * sizeof(int32_t) + 3u, 0xCC);
    std::memcpy(paddedBuf.data(), values.data(), values.size() * sizeof(int32_t));

    const std::string truncCsv = tmpDir.filePath(QStringLiteral("trunc.csv")).toStdString();
    QVERIFY(MemoryExporter::exportToCsv(truncCsv, paddedBuf, 2, 2, DataType::Int32));
    {
        std::ifstream in(truncCsv);
        QStringList lines;
        for (std::string ln; std::getline(in, ln);) lines.append(QString::fromStdString(ln));
        QCOMPARE(lines.size(), 2);
        QCOMPARE(lines[0], QStringLiteral("%1,0").arg(std::numeric_limits<int32_t>::min()));
        QCOMPARE(lines[1], QStringLiteral("%1,42").arg(std::numeric_limits<int32_t>::max()));
    }

    // 4. Unaligned / 1-byte-short boundary check: 2x2 Int32 needs 16 bytes; 15 bytes must fail.
    std::vector<uint8_t> shortByOne(15u, 0x01);
    QVERIFY(!MemoryExporter::exportToCsv(tmpDir.filePath(QStringLiteral("short15.csv")).toStdString(),
                                         shortByOne, 2, 2, DataType::Int32));
    // 1x2 Double needs 16 bytes; 15 bytes must fail, while 19 bytes (odd trailing pad) succeeds.
    std::vector<uint8_t> unalignedDoubleBuf(19u, 0xEE);
    const double dpair[2] = {-123.5, 456.25};
    std::memcpy(unalignedDoubleBuf.data(), dpair, sizeof(dpair));
    const std::string dblCsv = tmpDir.filePath(QStringLiteral("dbl_pad.csv")).toStdString();
    QVERIFY(!MemoryExporter::exportToCsv(dblCsv, shortByOne, 1, 2, DataType::Double));
    QVERIFY(MemoryExporter::exportToCsv(dblCsv, unalignedDoubleBuf, 1, 2, DataType::Double));
    {
        std::ifstream in(dblCsv);
        std::string line;
        QVERIFY(static_cast<bool>(std::getline(in, line)));
        QCOMPARE(QString::fromStdString(line), QStringLiteral("-123.5,456.25"));
    }
}

int run_memory_export(int argc, char** argv) {
  TestMemoryExport tc;
  return QTest::qExec(&tc, argc, argv);
}
