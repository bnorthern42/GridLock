/**
 * @file test_makefile_syntax_highlighting.cpp
 * @brief Headless Red-Green TDD suite verifying Makefile / GNU Make syntax highlighting,
 *        filename/shebang matching (and negative rejections), assignments vs rules, expansions,
 *        built-in functions, recipe/continuation/define block state, comment escaping,
 *        literal-TAB indentation, comment toggling, file filters, and Search Everywhere.
 */

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/ThemeManager.hpp"
#include "core/utils/SearchEverywhereEngine.hpp"
#include "core/utils/SourceFileDialogFilters.hpp"
#include "services/editor/TreeSitterLexer.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <string>
#include <string_view>
#include <vector>

using namespace gridlock::services::editor;
using gridlock::core::utils::SearchEverywhereEngine;
using gridlock::core::utils::SourceFileDialogFilters;
using gridlock::ui::SourceCodeView;

namespace {

bool hasToken(std::string_view line,
              const std::vector<HighlightSpan>& spans,
              std::string_view expectedText,
              TokenKind expectedKind) {
  for (const HighlightSpan& sp : spans) {
    if (sp.kind != expectedKind) continue;
    if (sp.byte_start + sp.byte_len <= line.size() &&
        line.substr(sp.byte_start, sp.byte_len) == expectedText) {
      return true;
    }
  }
  return false;
}

bool hasSpanAt(std::string_view line,
               const std::vector<HighlightSpan>& spans,
               size_t start,
               std::string_view expectedText,
               TokenKind expectedKind) {
  for (const HighlightSpan& sp : spans) {
    if (sp.kind != expectedKind || sp.byte_start != start) continue;
    if (sp.byte_start + sp.byte_len <= line.size() &&
        line.substr(sp.byte_start, sp.byte_len) == expectedText) {
      return true;
    }
  }
  return false;
}

bool writeTextFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

}  // namespace

class TestMakefileSyntaxHighlighting : public QObject {
  Q_OBJECT

 private slots:
  void testFilenameAndShebangMatchingAndRejections() {
    const std::vector<std::string_view> matchedPaths = {
        "Makefile",
        "makefile",
        "GNUmakefile",
        "/proj/src/Makefile.am",
        "/proj/Makefile.in",
        "Makefile.inc",
        "Makefile.defs",
        "Makefile.rules",
        "cmake/rules.mk",
        "build.mak",
        "common.make",
    };
    for (std::string_view p : matchedPaths) {
      QCOMPARE(TreeSitterService::detect_from_filename(p), EditorLanguage::Makefile);
    }

    // Negative rejections: unrelated extensions must NOT match Makefile.
    QCOMPARE(TreeSitterService::detect_from_filename("Makefile.md"), EditorLanguage::Markdown);
    QCOMPARE(TreeSitterService::detect_from_filename("Makefile.txt"), EditorLanguage::PlainText);
    QCOMPARE(TreeSitterService::detect_from_filename("Makefile.bak"), EditorLanguage::PlainText);

    // Shebang detection (case-safe basename, including /usr/bin/env -S make -f).
    QCOMPARE(TreeSitterService::detect_from_shebang("#!/usr/bin/make -f"),
             EditorLanguage::Makefile);
    QCOMPARE(TreeSitterService::detect_from_shebang("#!/usr/bin/env -S make -f"),
             EditorLanguage::Makefile);
    QCOMPARE(TreeSitterService::detect_from_shebang("#!/usr/bin/env MAKE -f\r"),
             EditorLanguage::Makefile);
    QCOMPARE(TreeSitterService::detect_from_filename_and_shebang("/tmp/build_driver",
                                                                 "#!/usr/bin/make -f"),
             EditorLanguage::Makefile);
    QVERIFY(TreeSitterService::detect_from_shebang("#!/usr/bin/python3") !=
            EditorLanguage::Makefile);
  }

  void testVariableAssignmentsVsRulesAndTargets() {
    const std::string mk =
        "CC = gcc\n"
        "CFLAGS := -O2\n"
        "FAST ::= 1\n"
        "IMM :::= 2\n"
        "OPT ?= 0\n"
        "LIBS += -lm\n"
        "VER != date\n"
        "export override SHARED := yes\n"
        ".PHONY: all clean\n"
        "all: foo bar | builddir\n"
        "%.o: %.c\n"
        "$(OBJS): %.o: %.c\n"
        "target: CFLAGS += -g\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(mk, EditorLanguage::Makefile, lines);
    QCOMPARE(lines.size(), size_t{14});

    // Variable assignments: LHS is Register (variable), operator is Operator (NOT rule target!).
    QVERIFY(hasToken("CC = gcc", lines[0], "CC", TokenKind::Register));
    QVERIFY(hasToken("CC = gcc", lines[0], "=", TokenKind::Operator));
    QVERIFY(!hasToken("CC = gcc", lines[0], "CC", TokenKind::Function));

    QVERIFY(hasToken("CFLAGS := -O2", lines[1], "CFLAGS", TokenKind::Register));
    QVERIFY(hasToken("CFLAGS := -O2", lines[1], ":=", TokenKind::Operator));
    QVERIFY(!hasToken("CFLAGS := -O2", lines[1], "CFLAGS", TokenKind::Function));

    QVERIFY(hasToken("FAST ::= 1", lines[2], "FAST", TokenKind::Register));
    QVERIFY(hasToken("FAST ::= 1", lines[2], "::=", TokenKind::Operator));

    QVERIFY(hasToken("IMM :::= 2", lines[3], "IMM", TokenKind::Register));
    QVERIFY(hasToken("IMM :::= 2", lines[3], ":::=", TokenKind::Operator));

    QVERIFY(hasToken("OPT ?= 0", lines[4], "OPT", TokenKind::Register));
    QVERIFY(hasToken("OPT ?= 0", lines[4], "?=", TokenKind::Operator));

    QVERIFY(hasToken("LIBS += -lm", lines[5], "LIBS", TokenKind::Register));
    QVERIFY(hasToken("LIBS += -lm", lines[5], "+=", TokenKind::Operator));

    QVERIFY(hasToken("VER != date", lines[6], "VER", TokenKind::Register));
    QVERIFY(hasToken("VER != date", lines[6], "!=", TokenKind::Operator));

    // export / override variable assignment
    const std::string_view l7 = "export override SHARED := yes";
    QVERIFY(hasToken(l7, lines[7], "export", TokenKind::Keyword));
    QVERIFY(hasToken(l7, lines[7], "override", TokenKind::Keyword));
    QVERIFY(hasToken(l7, lines[7], "SHARED", TokenKind::Register));
    QVERIFY(hasToken(l7, lines[7], ":=", TokenKind::Operator));

    // Special target `.PHONY`
    QVERIFY(hasToken(".PHONY: all clean", lines[8], ".PHONY", TokenKind::Preprocessor));
    QVERIFY(hasToken(".PHONY: all clean", lines[8], ":", TokenKind::Operator));

    // Rule with order-only prerequisite `|`
    const std::string_view l9 = "all: foo bar | builddir";
    QVERIFY(hasToken(l9, lines[9], "all", TokenKind::Function));
    QVERIFY(hasToken(l9, lines[9], ":", TokenKind::Operator));
    QVERIFY(hasToken(l9, lines[9], "|", TokenKind::Operator));

    // Pattern rule `%.o: %.c`
    const std::string_view l10 = "%.o: %.c";
    QVERIFY(hasToken(l10, lines[10], "%", TokenKind::Operator));
    QVERIFY(hasToken(l10, lines[10], ":", TokenKind::Operator));

    // Static pattern rule `$(OBJS): %.o: %.c`
    const std::string_view l11 = "$(OBJS): %.o: %.c";
    QVERIFY(hasToken(l11, lines[11], "$(OBJS)", TokenKind::Register));
    QVERIFY(hasToken(l11, lines[11], "%", TokenKind::Operator));

    // Target-specific variable assignment `target: CFLAGS += -g`
    const std::string_view l12 = "target: CFLAGS += -g";
    QVERIFY(hasToken(l12, lines[12], "target", TokenKind::Function));
    QVERIFY(hasToken(l12, lines[12], "CFLAGS", TokenKind::Register));
    QVERIFY(hasToken(l12, lines[12], "+=", TokenKind::Operator));
  }

  void testExpansionsAutomaticVarsFunctionsAndEscapedDollar() {
    const std::string mk =
        "SRCS := $(wildcard *.c)\n"
        "PKGS := $(shell pkg-config --cflags foo)\n"
        "all: $(SRCS)\n"
        "\t$(CC) -o $@ $< $^ $+ $? $* $(@D) $(<F) $$HOME\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(mk, EditorLanguage::Makefile, lines);
    QCOMPARE(lines.size(), size_t{5});

    const std::string_view l0 = "SRCS := $(wildcard *.c)";
    QVERIFY(hasToken(l0, lines[0], "wildcard", TokenKind::Function));

    const std::string_view l1 = "PKGS := $(shell pkg-config --cflags foo)";
    QVERIFY(hasToken(l1, lines[1], "shell", TokenKind::Function));

    const std::string_view l3 = "\t$(CC) -o $@ $< $^ $+ $? $* $(@D) $(<F) $$HOME";
    QVERIFY(hasToken(l3, lines[3], "$(CC)", TokenKind::Register));
    QVERIFY(hasToken(l3, lines[3], "$@", TokenKind::Register));
    QVERIFY(hasToken(l3, lines[3], "$<", TokenKind::Register));
    QVERIFY(hasToken(l3, lines[3], "$^", TokenKind::Register));
    QVERIFY(hasToken(l3, lines[3], "$+", TokenKind::Register));
    QVERIFY(hasToken(l3, lines[3], "$?", TokenKind::Register));
    QVERIFY(hasToken(l3, lines[3], "$*", TokenKind::Register));
    QVERIFY(hasToken(l3, lines[3], "$(@D)", TokenKind::Register));
    QVERIFY(hasToken(l3, lines[3], "$(<F)", TokenKind::Register));
    // Literal `$$` must be highlighted as escape (Preprocessor), NOT as a Make variable (Register).
    QVERIFY(hasToken(l3, lines[3], "$$", TokenKind::Preprocessor));
    QVERIFY(!hasToken(l3, lines[3], "$$", TokenKind::Register));
    QVERIFY(!hasToken(l3, lines[3], "$H", TokenKind::Register));
  }

  void testBlockStateRecipesContinuationsAndDefineEndef() {
    const std::string mk =
        "all:\n"
        "\t@echo \"hi\" && test x=y && echo foo:bar\n"
        "\t-rm -f a \\\n"
        "  x=y foo:bar\n"
        "SRCS = a.c \\\\\n"
        "clean:\n"
        "define GEN_RULE\n"
        "foo:bar\n"
        "\t$(CC) $@\n"
        "endef\n"
        "ifeq ($(DEBUG),1)\n"
        "OPT := -g\n"
        "else\n"
        "OPT := -O2\n"
        "endif\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(mk, EditorLanguage::Makefile, lines);
    QCOMPARE(lines.size(), size_t{16});

    // Line 1: recipe line with `@`, string `"hi"`, and shell `x=y` / `foo:bar` NOT misclassified.
    const std::string_view l1 = "\t@echo \"hi\" && test x=y && echo foo:bar";
    QVERIFY(hasToken(l1, lines[1], "@", TokenKind::Preprocessor));
    QVERIFY(hasToken(l1, lines[1], "\"hi\"", TokenKind::String));
    QVERIFY(!hasToken(l1, lines[1], "x", TokenKind::Register));
    QVERIFY(!hasToken(l1, lines[1], "foo", TokenKind::Function));

    // Line 2-3: recipe continuation via single trailing `\` keeps line 3 in recipe context.
    QVERIFY(hasToken("\t-rm -f a \\", lines[2], "-", TokenKind::Preprocessor));
    QVERIFY(!hasToken("  x=y foo:bar", lines[3], "x", TokenKind::Register));
    QVERIFY(!hasToken("  x=y foo:bar", lines[3], "foo", TokenKind::Function));

    // Line 4-5: even trailing backslashes `\\` do NOT continue line 4, so line 5 is a real rule!
    QVERIFY(hasToken("SRCS = a.c \\\\", lines[4], "SRCS", TokenKind::Register));
    QVERIFY(hasToken("clean:", lines[5], "clean", TokenKind::Function));
    QVERIFY(hasToken("clean:", lines[5], ":", TokenKind::Operator));

    // Line 6-9: `define` ... `endef` block state.
    QVERIFY(hasToken("define GEN_RULE", lines[6], "define", TokenKind::Keyword));
    QVERIFY(hasToken("define GEN_RULE", lines[6], "GEN_RULE", TokenKind::Register));
    // Inside define, `foo:bar` is body text (not a top-level rule target), and `$(CC)` / `$@` still highlight.
    QVERIFY(!hasToken("foo:bar", lines[7], "foo", TokenKind::Function));
    QVERIFY(hasToken("\t$(CC) $@", lines[8], "$(CC)", TokenKind::Register));
    QVERIFY(hasToken("\t$(CC) $@", lines[8], "$@", TokenKind::Register));
    QVERIFY(hasToken("endef", lines[9], "endef", TokenKind::Keyword));

    // Line 10-14: after `endef`, conditionals & normal assignments resume cleanly.
    QVERIFY(hasToken("ifeq ($(DEBUG),1)", lines[10], "ifeq", TokenKind::Keyword));
    QVERIFY(hasToken("ifeq ($(DEBUG),1)", lines[10], "$(DEBUG)", TokenKind::Register));
    QVERIFY(hasToken("OPT := -g", lines[11], "OPT", TokenKind::Register));
    QVERIFY(hasToken("else", lines[12], "else", TokenKind::Keyword));
    QVERIFY(hasToken("endif", lines[14], "endif", TokenKind::Keyword));
  }

  void testCommentsAndBackslashEscaping() {
    const std::string mk =
        "# top comment\n"
        "A := literal \\# not comment\n"
        "B := escaped \\\\# real comment\n"
        "all:\n"
        "\t@echo \"# quoted\" # recipe comment\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(mk, EditorLanguage::Makefile, lines);
    QCOMPARE(lines.size(), size_t{6});

    QVERIFY(hasToken("# top comment", lines[0], "# top comment", TokenKind::Comment));

    // Line 1: `\#` must NOT start a comment.
    const std::string_view l1 = "A := literal \\# not comment";
    QVERIFY(hasToken(l1, lines[1], "A", TokenKind::Register));
    for (const auto& sp : lines[1]) {
      QVERIFY2(sp.kind != TokenKind::Comment, "Escaped \\# must not start a comment");
    }

    // Line 2: `\\#` (even backslashes) MUST start a comment at `#`.
    const std::string_view l2 = "B := escaped \\\\# real comment";
    const size_t hashPos = l2.find('#');
    QVERIFY(hasSpanAt(l2, lines[2], hashPos, "# real comment", TokenKind::Comment));

    // Line 4: recipe line quotes protect `#`, unquoted `#` starts a comment.
    const std::string_view l4 = "\t@echo \"# quoted\" # recipe comment";
    QVERIFY(hasToken(l4, lines[4], "\"# quoted\"", TokenKind::String));
    QVERIFY(hasToken(l4, lines[4], "# recipe comment", TokenKind::Comment));
  }

  void testLongLineLinearSafety() {
    std::string huge = "LONG_VAR := ";
    huge.append(20000, 'a');
    huge.append(" $(CC) # end");

    QElapsedTimer timer;
    timer.start();
    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(huge, EditorLanguage::Makefile, lines);
    QCOMPARE(lines.size(), size_t{1});
    QVERIFY(!lines[0].empty());
    QVERIFY(hasToken(huge, lines[0], "LONG_VAR", TokenKind::Register));
    QVERIFY(hasToken(huge, lines[0], "# end", TokenKind::Comment));
    QVERIFY2(timer.elapsed() < 2000,
             qPrintable(QStringLiteral("Makefile lexer took too long: %1 ms").arg(timer.elapsed())));
  }

  void testLiteralTabIndentCommentToggleFiltersAndSearchEverywhere() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const QByteArray prevCfgDir = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const bool hadPrevCfgDir = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const auto restoreCfgDir = qScopeGuard([&]() {
      if (hadPrevCfgDir) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfgDir);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    });

    // 1. Makefile switches BufferEngine to literal TAB indentation (`indent_with_spaces() == false`)
    //    and supports `#` line comment toggling.
    {
      SourceCodeView view;
      view.setCurrentFile(wsDir.filePath(QStringLiteral("Makefile")));
      view.setPlainText(QStringLiteral("all:\n\techo hi\n"));
      QCOMPARE(view.languageMode(), EditorLanguage::Makefile);
      QCOMPARE(view.bufferEngine().indent_with_spaces(), false);

      view.goToLine(1);
      view.toggleLineComment();
      QCOMPARE(view.toPlainText(), QStringLiteral("# all:\n\techo hi\n"));
      view.toggleLineComment();
      QCOMPARE(view.toPlainText(), QStringLiteral("all:\n\techo hi\n"));

      // Switching back to a C++ file restores space indentation.
      view.setCurrentFile(wsDir.filePath(QStringLiteral("main.cpp")));
      QCOMPARE(view.bufferEngine().indent_with_spaces(), true);
    }

    // 2. Dark and light themes both produce valid distinct palettes.
    const auto darkTheme = gridlock::core::ThemeManager::paletteForTheme(QStringLiteral("dark"));
    const auto lightTheme = gridlock::core::ThemeManager::paletteForTheme(QStringLiteral("light"));
    const SyntaxPalette darkPal = SyntaxPalette::forTheme(
        QStringLiteral("dark"), darkTheme.isDark, QColor(darkTheme.canvasHex),
        QColor(darkTheme.textHex), QColor(darkTheme.accentHex), QColor(darkTheme.mutedTextHex));
    const SyntaxPalette lightPal = SyntaxPalette::forTheme(
        QStringLiteral("light"), lightTheme.isDark, QColor(lightTheme.canvasHex),
        QColor(lightTheme.textHex), QColor(lightTheme.accentHex), QColor(lightTheme.mutedTextHex));
    QVERIFY(darkPal.keyword.isValid() && lightPal.keyword.isValid());
    QVERIFY(darkPal.keyword != lightPal.keyword);

    // 3. Open-file filter and SearchEverywhereEngine include Makefile variants & .mk/.mak/.make.
    const QString openFilter = SourceFileDialogFilters::buildOpenSourceFileFilter();
    for (const QString& pat : {QStringLiteral("Makefile"), QStringLiteral("makefile"),
                               QStringLiteral("GNUmakefile"), QStringLiteral("Makefile.am"),
                               QStringLiteral("Makefile.in"), QStringLiteral("*.mk"),
                               QStringLiteral("*.mak"), QStringLiteral("*.make")}) {
      QVERIFY2(openFilter.contains(pat),
               qPrintable(QStringLiteral("Missing '%1' in open file filter").arg(pat)));
    }

    const QStringList makeFiles = {
        QStringLiteral("Makefile"),
        QStringLiteral("GNUmakefile"),
        QStringLiteral("sub/Makefile.am"),
        QStringLiteral("sub/Makefile.in"),
        QStringLiteral("mk/rules.mk"),
        QStringLiteral("mk/defs.mak"),
        QStringLiteral("mk/common.make"),
    };
    for (const QString& rel : makeFiles) {
      QVERIFY(writeTextFile(wsDir.filePath(rel), "all:\n\t@true\n"));
    }
    const QStringList scanned = SearchEverywhereEngine::scanWorkspaceFiles(wsDir.path());
    for (const QString& rel : makeFiles) {
      QVERIFY2(scanned.contains(rel),
               qPrintable(QStringLiteral("SearchEverywhereEngine missed: %1").arg(rel)));
    }
  }
};

QTEST_MAIN(TestMakefileSyntaxHighlighting)
#include "test_makefile_syntax_highlighting.moc"
