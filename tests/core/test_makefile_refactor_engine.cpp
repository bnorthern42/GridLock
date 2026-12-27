/**
 * @file test_makefile_refactor_engine.cpp
 * @brief Headless Red-Green TDD suite verifying the AST-backed Makefile refactoring engine
 *        (Rename variable/target/define, Extract Variable, Extract Function define/$(call),
 *        Extract Helper Target, Inline Variable, Inline Define/$(call), Convert = <-> :=,
 *        Invert Conditional, Sync .PHONY, Convert Explicit Rule to Pattern Rule, Organize
 *        .PHONY & Includes, safety refusals, and Makefile Outline/Folding).
 */

#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/refactor/RefactorRegistry.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/languages/BuiltinRefactorProviders.hpp"
#include "core/refactor/makefile/MakefileParser.hpp"
#include "core/refactor/makefile/MakefileRefactors.hpp"
#include "services/editor/TreeSitterService.hpp"

#include <string>
#include <string_view>

using namespace gridlock::core::refactor;
using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::makefile;
using gridlock::core::editor::BufferEngine;
using gridlock::services::editor::EditorLanguage;
using gridlock::services::editor::TreeSitterService;

namespace {

DocumentId mkDoc() { return DocumentId::fromBuffer(1u, QStringLiteral("/tmp/Makefile")); }
DocumentRevision mkRev() { return DocumentRevision{1u, {}}; }

SyntaxSpan spanOf(std::string_view src, std::string_view needle, std::size_t occurrence = 0) {
  std::size_t pos = 0;
  for (std::size_t i = 0; i <= occurrence; ++i) {
    pos = src.find(needle, pos);
    if (pos == std::string_view::npos) return {};
    if (i < occurrence) pos += needle.size();
  }
  return SyntaxSpan{pos, pos + needle.size(), 0, 0};
}

std::string applyPatch(std::string_view src, const std::expected<PatchSet, RefactorError>& res) {
  if (!res.has_value()) return {};
  const auto applied = res->applyToString(src, mkDoc(), mkRev());
  return applied.has_value() ? *applied : std::string();
}

}  // namespace

class TestMakefileRefactorEngine final : public QObject {
  Q_OBJECT

 private slots:
  void testProviderRegistrationAndActionInventory() {
    RefactorRegistry reg;
    registerBuiltinRefactorProviders(reg);
    const ILanguageRefactorProvider* prov = reg.providerForLanguage(u"makefile");
    QVERIFY(prov != nullptr);
    QCOMPARE(reg.providerForExtension(u".mk")->languageId(), QStringLiteral("makefile"));
    QCOMPARE(reg.providerForExtension(u".mak")->languageId(), QStringLiteral("makefile"));
    QCOMPARE(reg.providerForExtension(u".make")->languageId(), QStringLiteral("makefile"));
    QVERIFY(prov->actions().size() >= std::size_t{12});
  }

  void testRenameVariableTargetAndDefineMacro() {
    // 1. Rename variable across declaration, $(VAR), ${VAR}, export, leaving comments and $$ untouched.
    {
      const std::string src =
          "# CC is untouched in comments\n"
          "CC := gcc\n"
          "export CC\n"
          "all:\n"
          "\t$(CC) ${CC} $$CC -o app main.c\n";
      const auto res = planMakefileRename(src, mkDoc(), mkRev(), spanOf(src, "CC", 1), "COMPILER");
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      const std::string expected =
          "# CC is untouched in comments\n"
          "COMPILER := gcc\n"
          "export COMPILER\n"
          "all:\n"
          "\t$(COMPILER) ${COMPILER} $$CC -o app main.c\n";
      QCOMPARE(out, expected);
    }

    // 2. Rename rule target across rule LHS, prerequisites, and .PHONY.
    {
      const std::string src =
          ".PHONY: all build_app clean\n"
          "all: build_app\n"
          "build_app: main.o\n"
          "\t$(CC) -o app main.o\n";
      const auto res = planMakefileRename(src, mkDoc(), mkRev(), spanOf(src, "build_app", 2), "compile_app");
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      const std::string expected =
          ".PHONY: all compile_app clean\n"
          "all: compile_app\n"
          "compile_app: main.o\n"
          "\t$(CC) -o app main.o\n";
      QCOMPARE(out, expected);
    }

    // 3. Rename `define` macro updates both `define NAME` and `$(call NAME,...)`.
    {
      const std::string src =
          "define run_cmd\n"
          "\t@echo $(1)\n"
          "endef\n"
          "all:\n"
          "\t$(call run_cmd,hello)\n";
      const auto res = planMakefileRename(src, mkDoc(), mkRev(), spanOf(src, "run_cmd", 1), "exec_step");
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      QVERIFY(out.find("define exec_step\n") != std::string::npos);
      QVERIFY(out.find("$(call exec_step,hello)") != std::string::npos);
    }

    // 4. Refuse collision with existing variable or special target.
    {
      const std::string src = "A := 1\nB := 2\n";
      const auto col = planMakefileRename(src, mkDoc(), mkRev(), spanOf(src, "A"), "B");
      QVERIFY(!col.has_value());
    }
  }

  void testExtractVariableAndExtractDefineFunction() {
    // 1. Extract variable from recipe flag expression.
    {
      const std::string src =
          "all: main.c\n"
          "\t$(CC) -O2 -Wall -Wextra -o app main.c\n";
      const auto res = planMakefileExtractVariable(
          src, mkDoc(), mkRev(), spanOf(src, "-O2 -Wall -Wextra"), "WARN_FLAGS");
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      QVERIFY(out.find("WARN_FLAGS := -O2 -Wall -Wextra\n") != std::string::npos);
      QVERIFY(out.find("\t$(CC) $(WARN_FLAGS) -o app main.c\n") != std::string::npos);
    }

    // 2. Extract recipe lines into a `define` function + `$(call ...)` preserving literal TAB!
    {
      const std::string src =
          "all: main.o\n"
          "\t@echo \"Building...\"\n"
          "\t$(CC) -o app main.o\n";
      const SyntaxSpan sel = spanOf(src, "\t@echo \"Building...\"\n\t$(CC) -o app main.o");
      const auto res = planMakefileExtractDefine(src, mkDoc(), mkRev(), sel, "link_app");
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      QVERIFY(out.find("define link_app\n") != std::string::npos);
      QVERIFY(out.find("endef\n") != std::string::npos);
      QVERIFY(out.find("\t$(call link_app)") != std::string::npos);
    }
  }

  void testExtractHelperTargetAndInlineVariableAndDefine() {
    // 1. Extract recipe lines to a new .PHONY helper target added as prerequisite.
    {
      const std::string src =
          "all: main.o\n"
          "\t@mkdir -p dist\n"
          "\t$(CC) -o dist/app main.o\n";
      const auto res = planMakefileExtractTarget(
          src, mkDoc(), mkRev(), spanOf(src, "\t@mkdir -p dist\n"), "prepare_dist");
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      QVERIFY(out.find(".PHONY: prepare_dist\n") != std::string::npos);
      QVERIFY(out.find("prepare_dist:\n\t@mkdir -p dist\n") != std::string::npos);
      QVERIFY(out.find("all: main.o prepare_dist\n") != std::string::npos);
    }

    // 2. Inline single-assignment variable removes declaration and substitutes all references.
    {
      const std::string src =
          "OUT := build/app\n"
          "all:\n"
          "\t$(CC) -o $(OUT) main.c\n"
          "clean:\n"
          "\trm -f ${OUT}\n";
      const auto res = planMakefileInlineVariable(src, mkDoc(), mkRev(), spanOf(src, "OUT"));
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      QVERIFY(out.find("OUT :=") == std::string::npos);
      QVERIFY(out.find("-o build/app main.c") != std::string::npos);
      QVERIFY(out.find("rm -f build/app") != std::string::npos);
    }

    // 3. Refuse inlining shell-assignment `!=` or multi-assigned `+=` variable.
    {
      const std::string shellVar = "REV != git rev-parse HEAD\nall:\n\techo $(REV)\n";
      QVERIFY(!planMakefileInlineVariable(shellVar, mkDoc(), mkRev(), spanOf(shellVar, "REV"))
                   .has_value());
      const std::string multiVar = "FLAGS := -O2\nFLAGS += -g\nall:\n\techo $(FLAGS)\n";
      QVERIFY(!planMakefileInlineVariable(multiVar, mkDoc(), mkRev(), spanOf(multiVar, "FLAGS"))
                   .has_value());
    }

    // 4. Inline `define` macro `$(call ...)` expands positional $(1), $(2) arguments!
    {
      const std::string src =
          "define compile_obj\n"
          "$(CC) -c $(1) -o $(2)\n"
          "endef\n"
          "all:\n"
          "\t$(call compile_obj,main.c,main.o)\n";
      const auto res =
          planMakefileInlineDefine(src, mkDoc(), mkRev(), spanOf(src, "$(call compile_obj,main.c,main.o)"));
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      QVERIFY(out.find("\t$(CC) -c main.c -o main.o\n") != std::string::npos);
    }
  }

  void testConvertFlavorInvertConditionalSyncPhonyPatternRuleAndOrganize() {
    // 1. Convert `=` <-> `:=` assignment flavor.
    {
      const std::string src = "CFLAGS = -O2 -Wall\n";
      const auto res = planMakefileConvertAssignmentFlavor(src, mkDoc(), mkRev(), spanOf(src, "CFLAGS"));
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      QCOMPARE(out, std::string("CFLAGS := -O2 -Wall\n"));
      const auto back = planMakefileConvertAssignmentFlavor(out, mkDoc(), mkRev(), spanOf(out, "CFLAGS"));
      QVERIFY(back.has_value());
      QCOMPARE(applyPatch(out, back), src);
    }

    // 2. Invert `ifeq` ... `else` ... `endif` conditional.
    {
      const std::string src =
          "ifeq ($(DEBUG),1)\n"
          "OPT := -g\n"
          "else\n"
          "OPT := -O2\n"
          "endif\n";
      const auto res = planMakefileInvertConditional(src, mkDoc(), mkRev(), spanOf(src, "ifeq"));
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      const std::string expected =
          "ifneq ($(DEBUG),1)\n"
          "OPT := -O2\n"
          "else\n"
          "OPT := -g\n"
          "endif\n";
      QCOMPARE(out, expected);
    }

    // 3. Sync `.PHONY` adds target without duplicates.
    {
      const std::string src =
          ".PHONY: all\n"
          "all:\n"
          "\t@true\n"
          "clean:\n"
          "\trm -rf build\n";
      const auto res = planMakefileSyncPhony(src, mkDoc(), mkRev(), spanOf(src, "clean"));
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      QVERIFY(out.find(".PHONY: all clean\n") != std::string::npos);
    }

    // 4. Convert explicit single-stem rule `foo.o: foo.c` to pattern rule `%.o: %.c` with $@/$<.
    {
      const std::string src =
          "foo.o: foo.c\n"
          "\t$(CC) -c foo.c -o foo.o\n";
      const auto res = planMakefileConvertToPatternRule(src, mkDoc(), mkRev(), spanOf(src, "foo.o"));
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      const std::string expected =
          "%.o: %.c\n"
          "\t$(CC) -c $< -o $@\n";
      QCOMPARE(out, expected);
    }

    // 5. Organize `.PHONY` (dedup + sort) and contiguous `include` block.
    {
      const std::string src =
          "include z.mk\n"
          "include a.mk\n"
          "include z.mk\n"
          ".PHONY: clean all test all\n";
      const auto res = planMakefileOrganize(src, mkDoc(), mkRev());
      QVERIFY2(res.has_value(), res.has_value() ? "" : qPrintable(res.error().message));
      const std::string out = applyPatch(src, res);
      const std::string expected =
          "include a.mk\n"
          "include z.mk\n"
          ".PHONY: all clean test\n";
      QCOMPARE(out, expected);
    }
  }

  void testMakefileOutlineSymbolsAndFoldSpans() {
    const std::string src =
        "CC := gcc\n"
        "define helper\n"
        "\t@echo $(1)\n"
        "endef\n"
        "ifeq ($(DEBUG),1)\n"
        "OPT := -g\n"
        "endif\n"
        "all: main.o\n"
        "\t$(CC) -o app main.o\n";
    BufferEngine eng;
    eng.load_text(src);
    const auto syms = TreeSitterService::extractSymbols(eng.piece_table(), EditorLanguage::Makefile);
    QVERIFY(syms.size() >= std::size_t{3});
    bool sawCC = false;
    bool sawHelper = false;
    bool sawAll = false;
    for (const auto& s : syms) {
      if (s.name == "CC") sawCC = true;
      if (s.name == "helper") sawHelper = true;
      if (s.name == "all") sawAll = true;
    }
    QVERIFY(sawCC);
    QVERIFY(sawHelper);
    QVERIFY(sawAll);

    const auto folds = TreeSitterService::extractFoldSpans(eng.piece_table(), EditorLanguage::Makefile);
    // Expect fold spans for `define helper..endef`, `ifeq..endif`, and multi-line rule `all:`.
    QVERIFY(folds.size() >= std::size_t{3});
  }
};

QTEST_GUILESS_MAIN(TestMakefileRefactorEngine)
#include "test_makefile_refactor_engine.moc"
