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
#include <string>
#include <vector>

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

int run_memory_export(int argc, char** argv) {
  TestMemoryExport tc;
  return QTest::qExec(&tc, argc, argv);
}
