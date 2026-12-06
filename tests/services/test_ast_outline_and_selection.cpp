/**
 * @file test_ast_outline_and_selection.cpp
 * @brief Offscreen Qt6 tests for `TreeSitterService::extractSymbols()`,
 *        `ancestorsAtByteOffset()`, and `EditorController` `Alt+Up` / `Alt+Down`
 *        incremental AST selection (`expandSelection` / `shrinkSelection`).
 */

#include "core/editor/BufferEngine.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QKeyEvent>
#include <QtTest/QtTest>

using gridlock::core::editor::BufferEngine;
using gridlock::services::editor::AstSymbolKind;
using gridlock::services::editor::EditorLanguage;
using gridlock::services::editor::TreeSitterService;
using gridlock::ui::editor::EditorController;
using gridlock::ui::editor::EditorViewport;

class TestAstOutlineAndSelection : public QObject {
  Q_OBJECT

 private slots:
  void testExtractSymbolsExactLinesAndByteSpans() {
    const std::string src =
        "namespace hpc {\n"
        "struct Vec3 {\n"
        "  double x;\n"
        "};\n"
        "class Solver {\n"
        " public:\n"
        "  void step(int iter) {\n"
        "    int next = compute(iter + 1);\n"
        "  }\n"
        "};\n"
        "int main() {\n"
        "  return 0;\n"
        "}\n"
        "}  // namespace hpc\n";
    BufferEngine engine(src);

    const auto syms = TreeSitterService::extractSymbols(engine.piece_table(), EditorLanguage::Cpp);
    auto findSym = [&](std::string_view name) {
      return std::find_if(syms.begin(), syms.end(),
                          [&](const auto& s) { return s.name == name; });
    };

    const auto nsIt = findSym("hpc");
    QVERIFY(nsIt != syms.end());
    QCOMPARE(nsIt->kind, AstSymbolKind::Namespace);
    QCOMPARE(nsIt->line, size_t{0});

    const auto stIt = findSym("Vec3");
    QVERIFY(stIt != syms.end());
    QCOMPARE(stIt->kind, AstSymbolKind::Struct);
    QCOMPARE(stIt->line, size_t{1});

    const auto clIt = findSym("Solver");
    QVERIFY(clIt != syms.end());
    QCOMPARE(clIt->kind, AstSymbolKind::Class);
    QCOMPARE(clIt->line, size_t{4});

    const auto methIt = findSym("step");
    QVERIFY(methIt != syms.end());
    QCOMPARE(methIt->kind, AstSymbolKind::Method);
    QCOMPARE(methIt->line, size_t{6});
    QVERIFY(methIt->end_byte > methIt->start_byte);

    const auto fnIt = findSym("main");
    QVERIFY(fnIt != syms.end());
    QCOMPARE(fnIt->kind, AstSymbolKind::Function);
    QCOMPARE(fnIt->line, size_t{10});
  }

  void testIncrementalExpandAndShrinkSelectionViaAltUpDown() {
    const std::string src =
        "void solve(int n) {\n"
        "  int val = compute(iter + 1);\n"
        "}\n";
    BufferEngine engine(src);
    EditorViewport viewport(&engine);
    EditorController controller(&viewport);
    viewport.resize(640, 240);
    viewport.show();

    // Place cursor inside "iter" on line 1.
    const size_t iterPos = src.find("iter");
    QVERIFY(iterPos != std::string::npos);
    engine.set_cursor(iterPos + 1);

    // Ancestor chain must be strictly monotonically expanding.
    const auto chain = TreeSitterService::ancestorsAtByteOffset(
        engine.piece_table(), iterPos + 1, EditorLanguage::Cpp);
    QVERIFY(chain.size() >= 4);
    for (size_t i = 1; i < chain.size(); ++i) {
      QVERIFY(chain[i].start_byte <= chain[i - 1].start_byte);
      QVERIFY(chain[i].end_byte >= chain[i - 1].end_byte);
      QVERIFY((chain[i].end_byte - chain[i].start_byte) >
              (chain[i - 1].end_byte - chain[i - 1].start_byte));
    }

    // Press Alt+Up repeatedly -> expands monotonically:
    // "iter" -> "(iter + 1)" / "compute(iter + 1)" -> "int val = compute(iter + 1);" -> "{ ... }" -> "void solve(...) { ... }"
    QVERIFY(controller.expandSelection());
    const auto r1 = engine.selections().primary();
    QCOMPARE(engine.slice(r1.start_byte(), r1.byte_length()), std::string("iter"));

    QVERIFY(controller.expandSelection());
    const auto r2 = engine.selections().primary();
    QVERIFY(r2.byte_length() > r1.byte_length());
    QVERIFY(engine.slice(r2.start_byte(), r2.byte_length()).find("iter + 1") != std::string::npos);

    QVERIFY(controller.expandSelection());
    const auto r3 = engine.selections().primary();
    QVERIFY(r3.byte_length() > r2.byte_length());

    // Shrink via Alt+Down restores exact prior ranges in reverse order!
    QKeyEvent shrinkEv(QEvent::KeyPress, Qt::Key_Down, Qt::AltModifier);
    QVERIFY(controller.dispatch_key_press(&shrinkEv));
    QCOMPARE(engine.selections().primary(), r2);

    QVERIFY(controller.shrinkSelection());
    QCOMPARE(engine.selections().primary(), r1);
  }
};

int run_ast_outline_and_selection(int argc, char** argv) {
  TestAstOutlineAndSelection tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_ast_outline_and_selection.moc"
