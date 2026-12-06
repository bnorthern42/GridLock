/**
 * @file test_sticky_scope_headers.cpp
 * @brief Offscreen Qt6 tests for `StickyScopeResolver` (`TreeSitterService` scope extraction,
 *        `max_sticky_lines = 4` cap, visible-header exclusion, line-0 clearing) and
 *        `EditorViewport` sticky header rendering & click-to-jump navigation.
 */

#include "core/editor/BufferEngine.hpp"
#include "core/editor/StickyScopeResolver.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QScrollBar>
#include <QtTest/QtTest>

using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::StickyScopeKind;
using gridlock::core::editor::StickyScopeResolver;
using gridlock::services::editor::EditorLanguage;
using gridlock::services::editor::TreeSitterService;
using gridlock::ui::editor::EditorViewport;

class TestStickyScopeHeaders : public QObject {
  Q_OBJECT

 private slots:
  void testResolverEnclosingScopesCapAndLineZeroClear() {
    // 5 nested scopes: namespace(0) -> class(1) -> function(3) -> for(4) -> while(5)
    const std::string src =
        "namespace hpc {\n"                 // 0
        "class Solver {\n"                  // 1
        " public:\n"                        // 2
        "  void iterate(int n) {\n"         // 3
        "    for (int i = 0; i < n; ++i) {\n"  // 4
        "      while (active) {\n"          // 5
        "        double a = 1.0;\n"         // 6
        "        double b = 2.0;\n"         // 7
        "        double c = a + b;\n"       // 8
        "        double d = c * 2.0;\n"     // 9
        "        double e = d - 1.0;\n"     // 10
        "      }\n"                         // 11
        "    }\n"                           // 12
        "  }\n"                             // 13
        "};\n"                              // 14
        "}  // namespace hpc\n";            // 15

    BufferEngine engine(src);

    // TreeSitterService exposes the same scope ranges.
    const auto scopes = TreeSitterService::extractScopes(engine.piece_table(), EditorLanguage::Cpp);
    QVERIFY(scopes.size() >= 5);

    // Scrolled to line 0 -> clears cleanly (empty).
    QVERIFY(StickyScopeResolver::resolve(engine.piece_table(), 0).empty());

    // Scrolled to line 1 -> only line 0 (namespace) is above first_visible_line;
    // class on line 1 is already visible and MUST be excluded.
    const auto atLine1 = StickyScopeResolver::resolve(engine.piece_table(), 1);
    QCOMPARE(atLine1.size(), size_t{1});
    QCOMPARE(atLine1[0].line, size_t{0});
    QCOMPARE(atLine1[0].kind, StickyScopeKind::Namespace);

    // Scrolled inside the deepest while loop (line 8) -> 5 enclosing scopes exist,
    // capped strictly at max_sticky_lines = 4.
    const auto atLine8 = StickyScopeResolver::resolve(engine.piece_table(), 8, 4);
    QCOMPARE(atLine8.size(), size_t{4});
    for (const auto& hdr : atLine8) {
      QVERIFY(hdr.line < 8);
    }
    QCOMPARE(atLine8[0].line, size_t{0});
    QCOMPARE(atLine8[1].line, size_t{1});
    QCOMPARE(atLine8[2].line, size_t{3});
    QCOMPARE(atLine8[3].line, size_t{4});

    // Scrolled past the while/for loops (line 13, closing brace of iterate) ->
    // closed loops are excluded; only namespace(0) and class(1) remain.
    const auto atLine13 = StickyScopeResolver::resolve(engine.piece_table(), 13, 4);
    QCOMPARE(atLine13.size(), size_t{2});
    QCOMPARE(atLine13[0].line, size_t{0});
    QCOMPARE(atLine13[1].line, size_t{1});
  }

  void testViewportStickyHeaderRenderAndClickToJump() {
    std::string src =
        "namespace kernel {\n"
        "void saxpy(int n) {\n";
    for (int i = 0; i < 40; ++i) {
      src += "  y[" + std::to_string(i) + "] = a * x[" + std::to_string(i) + "];\n";
    }
    src += "}\n}\n";

    BufferEngine engine(src);
    EditorViewport viewport(&engine);
    viewport.set_sticky_scroll_enabled(true);
    viewport.resize(640, 180);
    viewport.show();

    // Scroll down to ~line 15 and force a repaint.
    const int scrollY = static_cast<int>(viewport.layout_cache().line_height() * 15.0);
    viewport.verticalScrollBar()->setValue(scrollY);
    viewport.viewport()->repaint();

    QVERIFY(viewport.first_visible_line() >= 10);
    QCOMPARE(viewport.active_sticky_headers().size(), size_t{2});
    QCOMPARE(viewport.active_sticky_headers()[0].line, size_t{0});
    QCOMPARE(viewport.active_sticky_headers()[1].line, size_t{1});
    QVERIFY(viewport.sticky_header_height_px() > 0);

    // Click on the second pinned header ("void saxpy(int n) {") -> jumps to line 1.
    const int secondRowY = static_cast<int>(viewport.layout_cache().line_height() * 1.5);
    QVERIFY(viewport.handle_sticky_header_click(QPoint(24, secondRowY)));
    QCOMPARE(viewport.first_visible_line(), size_t{1});

    // Disabling sticky scroll clears headers cleanly.
    viewport.set_sticky_scroll_enabled(false);
    viewport.viewport()->repaint();
    QVERIFY(viewport.active_sticky_headers().empty());
  }
};

int run_sticky_scope_headers(int argc, char** argv) {
  TestStickyScopeHeaders tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_sticky_scope_headers.moc"
