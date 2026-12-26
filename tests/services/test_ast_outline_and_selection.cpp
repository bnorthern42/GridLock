/**
 * @file test_ast_outline_and_selection.cpp
 * @brief Offscreen Qt6 tests for `TreeSitterService::extractSymbols()`,
 *        `ancestorsAtByteOffset()`, and `EditorController` `Alt+Up` / `Alt+Down`
 *        incremental AST selection (`expandSelection` / `shrinkSelection`).
 */

#include "core/editor/BufferEngine.hpp"
#include "services/editor/LanguageAstOutlineProvider.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/editor/EditorController.hpp"
#include "ui/editor/EditorViewport.hpp"

#include <QKeyEvent>
#include <QScopeGuard>
#include <QtTest/QtTest>

#include <algorithm>
#include <memory>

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

  void testPolyglotOutlineScopesFoldsAndAncestorsAcrossRustZigOdinAndAsm() {
    auto hasSym = [](const auto& syms, std::string_view name) {
      return std::any_of(syms.begin(), syms.end(), [&](const auto& s) { return s.name == name; });
    };
    auto hasFoldStartingAt = [](const auto& folds, size_t line0) {
      return std::any_of(folds.begin(), folds.end(),
                         [&](const auto& f) { return f.start_line == line0 && f.end_line > f.start_line; });
    };
    auto verifyFoldsValid = [](const auto& folds, size_t lineCount) {
      for (size_t i = 0; i < folds.size(); ++i) {
        QVERIFY(folds[i].end_line > folds[i].start_line);
        QVERIFY(folds[i].end_line < lineCount);
        if (i > 0) QVERIFY(folds[i].start_line > folds[i - 1].start_line);
      }
    };

    // 1. Rust (.rs): fn, struct, enum, trait, impl, mod, const + folds + scopes + ancestors.
    {
      const std::string rs =
          "mod math {\n"
          "  pub const SCALE: i32 = 4;\n"
          "  pub enum Mode {\n"
          "    Fast,\n"
          "    Safe,\n"
          "  }\n"
          "  pub trait Solver {\n"
          "    fn solve(&self) -> i32;\n"
          "  }\n"
          "  pub struct Vec2 {\n"
          "    pub x: i32,\n"
          "    pub y: i32,\n"
          "  }\n"
          "  impl Vec2 {\n"
          "    pub fn norm(&self) -> i32 {\n"
          "      self.x + self.y\n"
          "    }\n"
          "  }\n"
          "}\n"
          "fn main() {\n"
          "  let v = 1;\n"
          "}\n";
      BufferEngine eng(rs);
      const auto syms = TreeSitterService::extractSymbols(eng.piece_table(), EditorLanguage::Rust);
      QVERIFY(hasSym(syms, "math"));
      QVERIFY(hasSym(syms, "SCALE"));
      QVERIFY(hasSym(syms, "Mode"));
      QVERIFY(hasSym(syms, "Solver"));
      QVERIFY(hasSym(syms, "Vec2"));
      QVERIFY(hasSym(syms, "impl Vec2"));
      QVERIFY(hasSym(syms, "norm"));
      QVERIFY(hasSym(syms, "main"));

      const auto folds = TreeSitterService::extractFoldSpans(eng.piece_table(), EditorLanguage::Rust);
      QVERIFY(!folds.empty());
      verifyFoldsValid(folds, eng.line_count());
      QVERIFY(hasFoldStartingAt(folds, 0));   // mod math
      QVERIFY(hasFoldStartingAt(folds, 13));  // impl Vec2
      QVERIFY(hasFoldStartingAt(folds, 14));  // pub fn norm
      QVERIFY(hasFoldStartingAt(folds, 19));  // fn main

      const auto scopes = TreeSitterService::extractScopes(eng.piece_table(), EditorLanguage::Rust);
      QVERIFY(!scopes.empty());

      const size_t pos = rs.find("self.x");
      const auto chain = TreeSitterService::ancestorsAtByteOffset(eng.piece_table(), pos, EditorLanguage::Rust);
      QVERIFY(chain.size() >= 2);
      for (size_t i = 1; i < chain.size(); ++i) {
        QVERIFY(chain[i].start_byte <= chain[i - 1].start_byte);
        QVERIFY(chain[i].end_byte >= chain[i - 1].end_byte);
        QVERIFY((chain[i].end_byte - chain[i].start_byte) >
                (chain[i - 1].end_byte - chain[i - 1].start_byte));
      }
    }

    // 2. Zig (.zig): fn, struct, enum, union, test, const + container/fn/test folds.
    {
      const std::string zig =
          "const LIMIT: usize = 64;\n"
          "const Point = struct {\n"
          "  x: i32,\n"
          "  pub fn sum(self: Point) i32 {\n"
          "    return self.x;\n"
          "  }\n"
          "};\n"
          "const Color = enum {\n"
          "  red,\n"
          "  blue,\n"
          "};\n"
          "const Payload = union {\n"
          "  int: i64,\n"
          "  float: f64,\n"
          "};\n"
          "pub fn add(a: i32, b: i32) i32 {\n"
          "  return a + b;\n"
          "}\n"
          "test \"basic add\" {\n"
          "  _ = add(1, 2);\n"
          "}\n";
      BufferEngine eng(zig);
      const auto syms = TreeSitterService::extractSymbols(eng.piece_table(), EditorLanguage::Zig);
      QVERIFY(hasSym(syms, "LIMIT"));
      QVERIFY(hasSym(syms, "Point"));
      QVERIFY(hasSym(syms, "sum"));
      QVERIFY(hasSym(syms, "Color"));
      QVERIFY(hasSym(syms, "Payload"));
      QVERIFY(hasSym(syms, "add"));
      QVERIFY(hasSym(syms, "test \"basic add\""));

      const auto folds = TreeSitterService::extractFoldSpans(eng.piece_table(), EditorLanguage::Zig);
      QVERIFY(!folds.empty());
      verifyFoldsValid(folds, eng.line_count());
      QVERIFY(hasFoldStartingAt(folds, 1));   // Point struct
      QVERIFY(hasFoldStartingAt(folds, 15));  // add fn
      QVERIFY(hasFoldStartingAt(folds, 18));  // test block

      const auto scopes = TreeSitterService::extractScopes(eng.piece_table(), EditorLanguage::Zig);
      QVERIFY(!scopes.empty());
    }

    // 3. Odin (.odin): proc, struct, enum, union, @(test) + folds.
    {
      const std::string odin =
          "package solver\n"
          "Vec2 :: struct {\n"
          "  x: f64,\n"
          "  y: f64,\n"
          "}\n"
          "Axis :: enum {\n"
          "  X,\n"
          "  Y,\n"
          "}\n"
          "Value :: union {\n"
          "  int,\n"
          "  f64,\n"
          "}\n"
          "step :: proc(v: Vec2) -> f64 {\n"
          "  return v.x + v.y\n"
          "}\n"
          "@(test)\n"
          "test_step :: proc(t: ^int) {\n"
          "  _ = t\n"
          "}\n";
      BufferEngine eng(odin);
      const auto syms = TreeSitterService::extractSymbols(eng.piece_table(), EditorLanguage::Odin);
      QVERIFY(hasSym(syms, "solver"));
      QVERIFY(hasSym(syms, "Vec2"));
      QVERIFY(hasSym(syms, "Axis"));
      QVERIFY(hasSym(syms, "Value"));
      QVERIFY(hasSym(syms, "step"));
      QVERIFY(hasSym(syms, "test_step"));

      const auto folds = TreeSitterService::extractFoldSpans(eng.piece_table(), EditorLanguage::Odin);
      QVERIFY(!folds.empty());
      verifyFoldsValid(folds, eng.line_count());
      QVERIFY(hasFoldStartingAt(folds, 1));   // Vec2 struct
      QVERIFY(hasFoldStartingAt(folds, 13));  // step proc

      const auto scopes = TreeSitterService::extractScopes(eng.piece_table(), EditorLanguage::Odin);
      QVERIFY(!scopes.empty());
    }

    // 4. NASM (.nasm) & GAS (.s): sections, global labels, %macro/.macro + routine/macro folds.
    {
      const std::string nasm =
          "section .text\n"
          "%macro ZERO_REG 1\n"
          "  xor %1, %1\n"
          "%endmacro\n"
          "global kernel_nasm\n"
          "kernel_nasm:\n"
          "  mov rax, rdi\n"
          "  add rax, rsi\n"
          "  ret\n";
      BufferEngine eng(nasm);
      const auto syms = TreeSitterService::extractSymbols(eng.piece_table(), EditorLanguage::Nasm);
      QVERIFY(hasSym(syms, ".text"));
      QVERIFY(hasSym(syms, "ZERO_REG"));
      QVERIFY(hasSym(syms, "kernel_nasm"));

      const auto folds = TreeSitterService::extractFoldSpans(eng.piece_table(), EditorLanguage::Nasm);
      QVERIFY(!folds.empty());
      verifyFoldsValid(folds, eng.line_count());
      QVERIFY(hasFoldStartingAt(folds, 1));  // %macro ZERO_REG
      QVERIFY(hasFoldStartingAt(folds, 5));  // kernel_nasm routine
    }
    {
      const std::string gas =
          ".text\n"
          ".macro PUSH2 a, b\n"
          "  pushq \\a\n"
          "  pushq \\b\n"
          ".endm\n"
          ".globl dot_gas\n"
          "dot_gas:\n"
          "  movq %rdi, %rax\n"
          "  addq %rsi, %rax\n"
          "  ret\n";
      BufferEngine eng(gas);
      const auto syms = TreeSitterService::extractSymbols(eng.piece_table(), EditorLanguage::Assembly);
      QVERIFY(hasSym(syms, ".text"));
      QVERIFY(hasSym(syms, "PUSH2"));
      QVERIFY(hasSym(syms, "dot_gas"));

      const auto folds = TreeSitterService::extractFoldSpans(eng.piece_table(), EditorLanguage::Assembly);
      QVERIFY(!folds.empty());
      verifyFoldsValid(folds, eng.line_count());
      QVERIFY(hasFoldStartingAt(folds, 1));  // .macro PUSH2
      QVERIFY(hasFoldStartingAt(folds, 6));  // dot_gas routine
    }

    // 5. Existing Fortran (.f90) folds & symbols stay intact.
    {
      const std::string f90 =
          "module stencil_mod\n"
          "contains\n"
          "  subroutine update(n)\n"
          "    integer, intent(in) :: n\n"
          "  end subroutine update\n"
          "end module stencil_mod\n";
      BufferEngine eng(f90);
      const auto folds = TreeSitterService::extractFoldSpans(eng.piece_table(), EditorLanguage::Fortran);
      QVERIFY(!folds.empty());
      verifyFoldsValid(folds, eng.line_count());
    }

    // 6. Malformed EOF inputs never crash and return safe partial/empty output.
    for (const auto lang : {EditorLanguage::Rust, EditorLanguage::Zig, EditorLanguage::Odin,
                            EditorLanguage::Nasm, EditorLanguage::Assembly}) {
      BufferEngine bad("fn broken(struct { %macro unclosed /* unterminated");
      const auto syms = TreeSitterService::extractSymbols(bad.piece_table(), lang);
      const auto folds = TreeSitterService::extractFoldSpans(bad.piece_table(), lang);
      const auto scopes = TreeSitterService::extractScopes(bad.piece_table(), lang);
      const auto anc = TreeSitterService::ancestorsAtByteOffset(bad.piece_table(), 9999, lang);
      (void)syms;
      (void)scopes;
      (void)anc;
      verifyFoldsValid(folds, bad.line_count());
    }
  }

  void testCustomExtensionOutlineAndFoldProviderPrecedence() {
    class MockFooOutlineProvider final : public gridlock::services::editor::ILanguageAstOutlineProvider {
     public:
      std::vector<std::string_view> languageIds() const override { return {}; }
      bool matches(std::string_view filePath, std::string_view) const override {
        return filePath.size() >= 4 && filePath.substr(filePath.size() - 4) == ".foo";
      }
      std::vector<gridlock::core::editor::AstSymbol> extractSymbols(
          const gridlock::core::editor::PieceTable& table,
          std::string_view,
          std::string_view,
          std::string_view) const override {
        return {
            {"FooChapter", AstSymbolKind::Namespace, 0u, table.line_range(0).start_byte,
             table.line_range(2).end_byte},
            {"foo_action", AstSymbolKind::Function, 1u, table.line_range(1).start_byte,
             table.line_range(2).end_byte},
        };
      }
      std::vector<gridlock::core::editor::FoldSpan> extractFoldSpans(
          const gridlock::core::editor::PieceTable&,
          std::string_view,
          std::string_view,
          std::string_view) const override {
        return {gridlock::core::editor::FoldSpan{0u, 2u, 0u, gridlock::core::editor::FoldSpanKind::Region, false}};
      }
    };

    auto fooProv = std::make_shared<MockFooOutlineProvider>();
    auto& reg = gridlock::services::editor::LanguageAstOutlineRegistry::instance();
    reg.registerProvider(fooProv);
    const auto cleanup = qScopeGuard([&]() { reg.unregisterProvider(fooProv.get()); });

    BufferEngine eng("* FooChapter\n  def foo_action\n  end\n");
    const auto syms = TreeSitterService::extractSymbols(
        eng.piece_table(), EditorLanguage::PlainText, "/tmp/demo.foo");
    QCOMPARE(syms.size(), size_t{2});
    QCOMPARE(syms[0].name, std::string("FooChapter"));
    QCOMPARE(syms[0].kind, AstSymbolKind::Namespace);
    QCOMPARE(syms[1].name, std::string("foo_action"));
    QCOMPARE(syms[1].kind, AstSymbolKind::Function);
    QCOMPARE(syms[1].line, size_t{1});

    const auto folds = TreeSitterService::extractFoldSpans(
        eng.piece_table(), EditorLanguage::PlainText, "/tmp/demo.foo");
    QCOMPARE(folds.size(), size_t{1});
    QCOMPARE(folds[0].start_line, size_t{0});
    QCOMPARE(folds[0].end_line, size_t{2});

    // Built-in .cpp remains unaffected by .foo provider.
    BufferEngine cppEng("int alpha() { return 1; }\n");
    const auto cppSyms = TreeSitterService::extractSymbols(
        cppEng.piece_table(), EditorLanguage::Cpp, "/tmp/demo.cpp");
    QCOMPARE(cppSyms.size(), size_t{1});
    QCOMPARE(cppSyms[0].name, std::string("alpha"));
  }
};

int run_ast_outline_and_selection(int argc, char** argv) {
  TestAstOutlineAndSelection tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_ast_outline_and_selection.moc"
