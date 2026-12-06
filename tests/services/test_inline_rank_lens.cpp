/**
 * @file test_inline_rank_lens.cpp
 * @brief Offscreen Qt6 tests for `AnchorStore` virtual text, `EditorViewport` rendering,
 *        and `InlineRankLensService` multi-rank summary formatting.
 */

#include "core/editor/BufferEngine.hpp"
#include "services/editor/InlineRankLensService.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QFontDatabase>
#include <QPixmap>
#include <QtTest/QtTest>

using gridlock::core::editor::AnchorCategory;
using gridlock::core::editor::BufferEngine;
using gridlock::services::editor::InlineRankLensService;
using gridlock::services::editor::RankVarSample;
using gridlock::ui::editor::EditorViewport;

class TestInlineRankLens : public QObject {
  Q_OBJECT

 private slots:
  void testVirtualTextExtmarksShiftAndUndoWithoutMutatingPieceTable() {
    const std::string initial =
        "int main() {\n"
        "  int iter = 14;\n"
        "  double norm = 3.2e-9;\n"
        "  return 0;\n"
        "}\n";
    BufferEngine engine(initial);

    // Attach virtual text at 0-based line 2 ("  double norm = 3.2e-9;").
    const auto id = engine.set_virtual_text(2, "// r0: norm=3.2e-9 | r3: norm=3.4e-9", "#7aa2f7");
    QVERIFY(id != gridlock::core::editor::kInvalidAnchorId);

    // PieceTable bytes MUST remain completely unmodified.
    QCOMPARE(engine.text(), initial);
    const auto recBefore = engine.anchors().get(id);
    QVERIFY(recBefore.has_value());
    QCOMPARE(recBefore->category, AnchorCategory::Extmark);
    QCOMPARE(recBefore->virt_text, std::string("// r0: norm=3.2e-9 | r3: norm=3.4e-9"));
    QCOMPARE(recBefore->virt_text_hl, std::string("#7aa2f7"));
    QCOMPARE(engine.offset_to_point(recBefore->byte_offset).line, size_t{2});

    // Insert 2 lines at line 1 -> virtual text shifts to 0-based line 4.
    engine.set_cursor(engine.line_range(1).start_byte);
    engine.insert_text("  // a\n  // b\n");
    QCOMPARE(engine.offset_to_point(engine.anchor_offset(id).value()).line, size_t{4});

    // Undo restores virtual text to 0-based line 2 and exact original PieceTable bytes.
    QVERIFY(engine.undo());
    QCOMPARE(engine.offset_to_point(engine.anchor_offset(id).value()).line, size_t{2});
    QCOMPARE(engine.text(), initial);

    // EditorViewport renders end-of-line virtual text cleanly offscreen.
    EditorViewport viewport(&engine);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(11);
    viewport.set_editor_font(font);
    viewport.resize(760, 260);
    viewport.show();
    const QPixmap shot = viewport.grab();
    QVERIFY(!shot.isNull());
    QCOMPARE(shot.size(), viewport.size());
  }

  void testMultiRankSummaryCollapsesIdenticalAndExpandsDivergent() {
    // Identical values across ranks collapse to "all: ...".
    const std::vector<RankVarSample> uniform = {
        {0, "iter", "14"},
        {1, "iter", "14"},
        {2, "iter", "14"},
        {0, "norm", "3.2e-9"},
        {1, "norm", "3.2e-9"},
        {2, "norm", "3.2e-9"},
    };
    QCOMPARE(InlineRankLensService::formatMultiRankSummary(uniform),
             std::string("// all: iter=14, norm=3.2e-9"));

    // Divergent ranks expand concisely per rank.
    const std::vector<RankVarSample> divergent = {
        {0, "iter", "14"},
        {0, "norm", "3.2e-9"},
        {3, "iter", "14"},
        {3, "norm", "3.4e-9"},
    };
    QCOMPARE(InlineRankLensService::formatMultiRankSummary(divergent),
             std::string("// r0: iter=14, norm=3.2e-9 | r3: iter=14, norm=3.4e-9"));
  }

  void testIdentifierExtractionAndApplyLenses() {
    const auto vars = InlineRankLensService::extractLocalIdentifiers(
        "  for (int iter = 0; iter < max_iters; ++iter) { norm += residual; }");
    QVERIFY(std::find(vars.begin(), vars.end(), "iter") != vars.end());
    QVERIFY(std::find(vars.begin(), vars.end(), "max_iters") != vars.end());
    QVERIFY(std::find(vars.begin(), vars.end(), "norm") != vars.end());
    QVERIFY(std::find(vars.begin(), vars.end(), "for") == vars.end());
    QVERIFY(std::find(vars.begin(), vars.end(), "int") == vars.end());

    BufferEngine engine("int a = 1;\ndouble norm = 0.0;\n");
    InlineRankLensService svc;
    QVERIFY(svc.isEnabled());
    svc.applyLensesForStop(engine, 1, {{0, "norm", "1.0"}, {1, "norm", "2.0"}});
    const auto exts = engine.anchors().by_category(AnchorCategory::Extmark);
    QCOMPARE(exts.size(), size_t{1});
    QCOMPARE(exts.front().virt_text, std::string("// r0: norm=1.0 | r1: norm=2.0"));

    // Disabling clears rank-lens virtual text.
    svc.setEnabled(false);
    svc.applyLensesForStop(engine, 1, {{0, "norm", "1.0"}});
    QVERIFY(engine.anchors().by_category(AnchorCategory::Extmark).empty());
  }
};

int run_inline_rank_lens(int argc, char** argv) {
  TestInlineRankLens tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_inline_rank_lens.moc"
