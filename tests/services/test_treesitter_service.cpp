/**
 * @file test_treesitter_service.cpp
 * @brief Offscreen Qt6 tests for `TreeSitterService` language detection, async C++ highlighting,
 *        and rapid multi-revision snapshot coalescing (Milestone 3A).
 */

#include "core/editor/BufferEngine.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QFontDatabase>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include <algorithm>
#include <string>

namespace {

using gridlock::core::editor::BufferEngine;
using gridlock::services::editor::EditorLanguage;
using gridlock::services::editor::TokenKind;
using gridlock::services::editor::TreeSitterService;
using gridlock::ui::editor::EditorViewport;

class TreeSitterServiceTests : public QObject {
  Q_OBJECT

 private slots:
  void testLanguageAutoDetection() {
    QCOMPARE(TreeSitterService::detect_from_filename("src/solver/kernel.cpp"), EditorLanguage::Cpp);
    QCOMPARE(TreeSitterService::detect_from_filename("include/api.h"), EditorLanguage::Cpp);
    QCOMPARE(TreeSitterService::detect_from_filename("src/legacy.c"), EditorLanguage::C);
    QCOMPARE(TreeSitterService::detect_from_filename("sim/stencil_omp.f90"),
             EditorLanguage::Fortran);
    QCOMPARE(TreeSitterService::detect_from_filename("scripts/init.lua"), EditorLanguage::Lua);
    QCOMPARE(TreeSitterService::detect_from_filename("arch/boot.s"), EditorLanguage::Assembly);
    QCOMPARE(TreeSitterService::detect_from_filename("arch/entry.S"), EditorLanguage::Assembly);
    QCOMPARE(TreeSitterService::detect_from_filename("notes/README.txt"),
             EditorLanguage::PlainText);
  }

  void testAsyncCppHighlightingPopulatesTextLayoutCache() {
    const char* cpp_src =
        "#include <mpi.h>\n"
        "// rank entry point\n"
        "int launch_rank(size_t count) {\n"
        "  const char* tag = \"grid\";\n"
        "  return 42;\n"
        "}\n";
    BufferEngine engine(cpp_src);
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(640, 320);
    viewport.show();

    TreeSitterService service;
    QSignalSpy spy(&service, &TreeSitterService::highlightBatchApplied);
    service.set_language(EditorLanguage::Cpp);
    service.attach(&engine, &viewport);

    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);
    QCOMPARE(service.last_applied_revision(), engine.revision());

    const auto has_kind = [&](size_t line, TokenKind target) {
      const auto spans = service.spans_for_line(line);
      return std::any_of(spans.begin(), spans.end(),
                         [target](const auto& sp) { return sp.kind == target; });
    };

    QVERIFY(has_kind(0, TokenKind::Preprocessor));
    QVERIFY(has_kind(1, TokenKind::Comment));
    QVERIFY(has_kind(2, TokenKind::Type));
    QVERIFY(has_kind(2, TokenKind::Function));
    QVERIFY(has_kind(3, TokenKind::Keyword));
    QVERIFY(has_kind(3, TokenKind::String));
    QVERIFY(has_kind(4, TokenKind::Keyword));
    QVERIFY(has_kind(4, TokenKind::Number));

    // Verify TextLayoutCache received non-empty FormatRange spans on highlighted lines!
    QVERIFY(!viewport.layout_cache().line_formats(0).isEmpty());
    QVERIFY(!viewport.layout_cache().line_formats(2).isEmpty());
    QVERIFY(!viewport.layout_cache().line_formats(3).isEmpty());
  }

  void testRapidMultiRevisionCoalescing() {
    BufferEngine engine("int v = 0;\n");
    EditorViewport viewport(&engine);
    TreeSitterService service;
    service.set_language(EditorLanguage::Cpp);

    QSignalSpy spy(&service, &TreeSitterService::highlightBatchApplied);
    service.attach(&engine, &viewport);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);
    const size_t initial_passes = service.completed_parse_count();

    // Pause worker briefly while firing 10 rapid edits on the UI thread, then resume:
    // all 10 rapid edits coalesce into ONE background parse pass for the latest revision!
    service.set_worker_paused(true);
    engine.set_cursor(engine.byte_length());
    for (int i = 0; i < 10; ++i) {
      engine.insert_text("int extra_" + std::to_string(i) + " = 1;\n");
    }
    const uint64_t target_rev = engine.revision();
    service.set_worker_paused(false);

    QTRY_COMPARE_WITH_TIMEOUT(service.last_applied_revision(), target_rev, 2000);
    QCOMPARE(service.completed_parse_count() - initial_passes, size_t{1});
    QVERIFY(!viewport.layout_cache().line_formats(10).isEmpty());
  }
};

}  // namespace

int run_treesitter_service(int argc, char** argv) {
  TreeSitterServiceTests tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_treesitter_service.moc"
