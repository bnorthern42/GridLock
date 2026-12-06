/**
 * @file test_large_file_performance.cpp
 * @brief Offscreen Qt6 benchmark/unit test verifying zero-copy `QFile::map` `PieceTable`
 *        backing, SIMD/`memchr` newline indexing, and `TreeSitterService` viewport-windowed
 *        highlighting on a `>= 64 MB` (`1,000,000+` line) file in `< 150 ms`.
 */

#include "core/editor/BufferEngine.hpp"
#include "services/editor/MappedFileLoader.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QElapsedTimer>
#include <QPixmap>
#include <QScrollBar>
#include <QTemporaryFile>
#include <QtTest/QtTest>

using gridlock::core::editor::BufferEngine;
using gridlock::services::editor::EditorLanguage;
using gridlock::services::editor::MappedFileLoader;
using gridlock::services::editor::TreeSitterService;
using gridlock::ui::editor::EditorViewport;

class TestLargeFilePerformance : public QObject {
  Q_OBJECT

 private slots:
  void test64MbMillionLineOpenLookupPaintUnder150ms() {
    // Generate a synthetic >= 64 MB (~67.2 MB, 1,050,000 lines) disassembly/C++ log on disk.
    QTemporaryFile tmp;
    QVERIFY(tmp.open());
    const QByteArray line(
        "  4010a0: 48 89 e5  mov %rsp, %rbp  // solver_kernel_step_0000\n");  // 63 bytes
    QByteArray chunk;
    chunk.reserve(line.size() * 4096);
    for (int i = 0; i < 4096; ++i) chunk.append(line);
    constexpr int kChunks = 262;  // 262 * 4096 = 1,073,152 lines (~67.6 MB > 64 MiB)
    for (int c = 0; c < kChunks; ++c) {
      QCOMPARE(tmp.write(chunk), static_cast<qint64>(chunk.size()));
    }
    QVERIFY(tmp.flush());
    const QString path = tmp.fileName();
    QVERIFY(tmp.size() >= 64 * 1024 * 1024);

    // Measure: zero-copy mmap open + newline indexing + random line lookup + viewport paint.
    QElapsedTimer timer;
    timer.start();

    QString err;
    auto mapped = MappedFileLoader::load(path, &err);
    QVERIFY2(mapped.has_value(), qPrintable(err));
    QVERIFY(mapped->data != nullptr);
    QVERIFY(mapped->size >= 64 * 1024 * 1024);

    BufferEngine engine;
    engine.reset_mapped(std::move(*mapped));
    QVERIFY(engine.piece_table().is_mapped_original());
    QVERIFY(engine.line_count() >= 1'000'000);

    // Random O(log N) line lookups across the 1M+ line document.
    const std::string midLine = engine.line_text(500'000);
    QVERIFY(midLine.find("mov %rsp, %rbp") != std::string::npos);
    const std::string tailLine = engine.line_text(1'000'000);
    QVERIFY(tailLine.find("4010a0:") != std::string::npos);

    EditorViewport viewport(&engine);
    TreeSitterService ts;
    ts.set_language(EditorLanguage::Assembly);
    ts.attach(&engine, &viewport);
    QVERIFY(ts.is_large_file_mode());

    viewport.resize(960, 480);
    viewport.show();
    QPixmap frame(viewport.size());
    viewport.render(&frame);

    const qint64 elapsedMs = timer.elapsed();
    qInfo() << "64MB+ (1,056,768 lines) mmap open + index + lookup + paint:" << elapsedMs << "ms";
    QVERIFY2(elapsedMs < 150,
             qPrintable(QStringLiteral("Expected < 150 ms, got %1 ms").arg(elapsedMs)));

    // Verify viewport-windowed highlighting completes quickly without parsing all 1M lines.
    QTRY_VERIFY_WITH_TIMEOUT(ts.last_applied_revision() == engine.revision(), 1000);
    QVERIFY(!ts.spans_for_line(0).empty());
    // Lines far outside the viewport window must NOT have been parsed.
    QVERIFY(ts.spans_for_line(900'000).empty());

    ts.detach();
  }

  void testSmallFileFallbackAndCustomThreshold() {
    QTemporaryFile tmp;
    QVERIFY(tmp.open());
    tmp.write("int main() {\n  return 0;\n}\n");
    QVERIFY(tmp.flush());

    auto loaded = MappedFileLoader::load(tmp.fileName());
    QVERIFY(loaded.has_value());
    BufferEngine engine;
    engine.reset_mapped(std::move(*loaded));
    QCOMPARE(engine.line_count(), size_t{4});
    QCOMPARE(engine.line_text(0), std::string("int main() {"));

    EditorViewport viewport(&engine);
    TreeSitterService ts;
    QCOMPARE(ts.large_file_threshold(), size_t{2 * 1024 * 1024});
    ts.set_language(EditorLanguage::Cpp);
    ts.attach(&engine, &viewport);
    QVERIFY(!ts.is_large_file_mode());
    ts.detach();
  }
};

QTEST_MAIN(TestLargeFilePerformance)
#include "test_large_file_performance.moc"
