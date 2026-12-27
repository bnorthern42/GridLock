/**
 * @file test_shell_syntax_highlighting.cpp
 * @brief Headless Red-Green TDD suite verifying 3-dialect Unix shell syntax highlighting
 *        (POSIX/Bash/Zsh/Ksh/Dash, Fish, Csh/Tcsh), shebang/dotfile detection, heredoc &
 *        quoting state machines, comment toggling, file-open filters, and Search Everywhere.
 */

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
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

bool hasAnySpanOfKind(const std::vector<HighlightSpan>& spans, TokenKind kind) {
  for (const HighlightSpan& sp : spans) {
    if (sp.kind == kind && sp.byte_len > 0) return true;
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

class TestShellSyntaxHighlighting : public QObject {
  Q_OBJECT

 private slots:
  void testExtensionDotfileAndShebangDetection() {
    // 1. POSIX / Bash / Zsh / Ksh / Dash extensions & exact dotfiles.
    const std::vector<std::string_view> posixPaths = {
        "deploy.sh",       "build.bash",     "prompt.zsh",     "init.ksh",
        "setup.dash",      "rc.ash",         "env.mksh",       "pkg-1.0.ebuild",
        "pkg.install",     "/home/u/.bashrc", ".bash_profile", ".bash_login",
        ".bash_logout",    ".bash_aliases",  ".profile",       ".zshrc",
        ".zshenv",         ".zprofile",      ".zlogin",        ".zlogout",
        ".kshrc",          "/pkg/PKGBUILD",
    };
    for (std::string_view p : posixPaths) {
      QCOMPARE(TreeSitterService::detect_from_filename(p), EditorLanguage::ShellPosix);
    }

    // 2. Fish extensions & exact filenames.
    for (std::string_view p : {"funcs.fish", "/home/u/.config/fish/config.fish", "fish_variables"}) {
      QCOMPARE(TreeSitterService::detect_from_filename(p), EditorLanguage::Fish);
    }

    // 3. Csh / Tcsh extensions & exact dotfiles.
    for (std::string_view p : {"job.csh", "env.tcsh", ".cshrc", ".tcshrc", ".login",
                               ".logout", "/etc/csh.cshrc", "/etc/csh.login"}) {
      QCOMPARE(TreeSitterService::detect_from_filename(p), EditorLanguage::Csh);
    }

    // 4. First-line shebang detection (including /usr/bin/env -S and trailing CR).
    const std::vector<std::pair<std::string_view, EditorLanguage>> shebangs = {
        {"#!/bin/sh", EditorLanguage::ShellPosix},
        {"#!/bin/bash -euo pipefail", EditorLanguage::ShellPosix},
        {"#!/usr/bin/env bash", EditorLanguage::ShellPosix},
        {"#!/usr/bin/env zsh\r", EditorLanguage::ShellPosix},
        {"#!/usr/bin/env -S bash -euo pipefail", EditorLanguage::ShellPosix},
        {"#!/bin/dash", EditorLanguage::ShellPosix},
        {"#!/usr/bin/ksh", EditorLanguage::ShellPosix},
        {"#!/usr/bin/env mksh", EditorLanguage::ShellPosix},
        {"#!/usr/bin/env fish", EditorLanguage::Fish},
        {"#!/usr/bin/fish", EditorLanguage::Fish},
        {"#!/usr/bin/env -S fish --no-config", EditorLanguage::Fish},
        {"#!/bin/csh -f", EditorLanguage::Csh},
        {"#!/bin/tcsh", EditorLanguage::Csh},
        {"#!/usr/bin/env tcsh", EditorLanguage::Csh},
        // Non-shell shebangs must NOT be misclassified as shell.
        {"#!/usr/bin/python3", EditorLanguage::PlainText},
        {"#!/usr/bin/env python3", EditorLanguage::PlainText},
        {"#!/usr/bin/env node", EditorLanguage::PlainText},
        {"# not a shebang", EditorLanguage::PlainText},
    };
    for (const auto& [line, expected] : shebangs) {
      QCOMPARE(TreeSitterService::detect_from_shebang(line), expected);
      QCOMPARE(TreeSitterService::detect_from_filename_and_shebang("/tmp/run_script", line),
               expected);
    }
  }

  void testPosixCommentsStringsVariablesExpansionsAndFunctions() {
    const std::string script =
        "#!/usr/bin/env bash\n"
        "# leading comment\n"
        "echo $# ${#arr[@]} foo#bar \"not # comment\" # real comment\n"
        "s1='it\\'s s2=$'line1\\n\\'' s3=$\"hello $USER\"\n"
        "deploy() {\n"
        "  local n=$((1 + 2))\n"
        "  if [[ -n \"$USER\" ]]; then\n"
        "    printf '%s' \"$(echo ok)\" `date` 2>&1 || return 1\n"
        "  fi\n"
        "}\n"
        "function helper {\n"
        "  export FOO=bar\n"
        "  cat <<< \"here-string\"\n"
        "}\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(script, EditorLanguage::ShellPosix, lines);
    QCOMPARE(lines.size(), size_t{15});

    // Line 0: shebang
    QVERIFY(hasToken("#!/usr/bin/env bash", lines[0], "#!/usr/bin/env bash",
                     TokenKind::Preprocessor));
    // Line 1: comment
    QVERIFY(hasToken("# leading comment", lines[1], "# leading comment", TokenKind::Comment));

    // Line 2: comment boundary rules
    const std::string_view l2 =
        "echo $# ${#arr[@]} foo#bar \"not # comment\" # real comment";
    QVERIFY(hasToken(l2, lines[2], "echo", TokenKind::Function));
    QVERIFY(hasToken(l2, lines[2], "$#", TokenKind::Register));
    QVERIFY(hasToken(l2, lines[2], "${#arr[@]}", TokenKind::Register));
    QVERIFY(hasToken(l2, lines[2], "\"not # comment\"", TokenKind::String));
    QVERIFY(hasToken(l2, lines[2], "# real comment", TokenKind::Comment));
    // Verify `foo#bar` did NOT trigger a comment before `# real comment`.
    for (const auto& sp : lines[2]) {
      if (sp.kind == TokenKind::Comment) {
        QCOMPARE(l2.substr(sp.byte_start, sp.byte_len), std::string_view("# real comment"));
      }
    }

    // Line 3: POSIX single-quote rule ('it\' closes at the second `'`, leaving `s` unquoted), $'...', $"..."
    const std::string_view l3 = "s1='it\\'s s2=$'line1\\n\\'' s3=$\"hello $USER\"";
    QVERIFY(hasSpanAt(l3, lines[3], 3, "'it\\'", TokenKind::String));
    QVERIFY(hasToken(l3, lines[3], "$'line1\\n\\''", TokenKind::String));
    QVERIFY(hasToken(l3, lines[3], "$USER", TokenKind::Register));

    // Line 4: POSIX function definition `deploy() {`
    const std::string_view l4 = "deploy() {";
    QVERIFY(hasToken(l4, lines[4], "deploy", TokenKind::Function));

    // Line 5: builtin `local`, arithmetic `$((1 + 2))`
    const std::string_view l5 = "  local n=$((1 + 2))";
    QVERIFY(hasToken(l5, lines[5], "local", TokenKind::Function));
    QVERIFY(hasToken(l5, lines[5], "$((", TokenKind::Preprocessor));
    QVERIFY(hasToken(l5, lines[5], "1", TokenKind::Number));
    QVERIFY(hasToken(l5, lines[5], "2", TokenKind::Number));
    QVERIFY(hasToken(l5, lines[5], "))", TokenKind::Preprocessor));

    // Line 6: keywords `if`, `[[`, `]]`, `then`
    const std::string_view l6 = "  if [[ -n \"$USER\" ]]; then";
    QVERIFY(hasToken(l6, lines[6], "if", TokenKind::Keyword));
    QVERIFY(hasToken(l6, lines[6], "[[", TokenKind::Keyword));
    QVERIFY(hasToken(l6, lines[6], "$USER", TokenKind::Register));
    QVERIFY(hasToken(l6, lines[6], "]]", TokenKind::Keyword));
    QVERIFY(hasToken(l6, lines[6], "then", TokenKind::Keyword));

    // Line 7: command substitution `$(echo ok)`, backtick `` `date` ``, redirection `2>&1`, `||`, `return`
    const std::string_view l7 = "    printf '%s' \"$(echo ok)\" `date` 2>&1 || return 1";
    QVERIFY(hasToken(l7, lines[7], "printf", TokenKind::Function));
    QVERIFY(hasToken(l7, lines[7], "$(", TokenKind::Preprocessor));
    QVERIFY(hasToken(l7, lines[7], "echo", TokenKind::Function));
    QVERIFY(hasToken(l7, lines[7], "`", TokenKind::Preprocessor));
    QVERIFY(hasToken(l7, lines[7], "2>&1", TokenKind::Operator));
    QVERIFY(hasToken(l7, lines[7], "||", TokenKind::Operator));
    QVERIFY(hasToken(l7, lines[7], "return", TokenKind::Function));

    // Line 8: `fi`
    QVERIFY(hasToken("  fi", lines[8], "fi", TokenKind::Keyword));

    // Line 10-12: `function helper`, `export`, here-string `<<<`
    QVERIFY(hasToken("function helper {", lines[10], "function", TokenKind::Keyword));
    QVERIFY(hasToken("function helper {", lines[10], "helper", TokenKind::Function));
    QVERIFY(hasToken("  export FOO=bar", lines[11], "export", TokenKind::Function));
    QVERIFY(hasToken("  cat <<< \"here-string\"", lines[12], "<<<", TokenKind::Operator));
    QVERIFY(hasToken("  cat <<< \"here-string\"", lines[12], "\"here-string\"", TokenKind::String));
  }

  void testPosixHeredocsExpandingQuotedAndTabStripped() {
    const std::string script =
        "cat <<EOF\n"
        "hello $USER\n"
        "EOF\n"
        "if true; then echo after1; fi\n"
        "cat <<'LIT'\n"
        "literal $USER\n"
        "LIT\n"
        "echo after2\n"
        "cat <<-END\n"
        "\tindented $HOME\n"
        "\t\tEND\n"
        "export DONE=1\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(script, EditorLanguage::ShellPosix, lines);
    QCOMPARE(lines.size(), size_t{13});

    // Expanding heredoc: line 1 has String + Register ($USER), line 2 closes, line 3 is code again.
    QVERIFY(hasToken("cat <<EOF", lines[0], "<<", TokenKind::Operator));
    QVERIFY(hasToken("hello $USER", lines[1], "$USER", TokenKind::Register));
    QVERIFY(hasAnySpanOfKind(lines[1], TokenKind::String));
    QVERIFY(hasToken("EOF", lines[2], "EOF", TokenKind::Preprocessor));
    QVERIFY(hasToken("if true; then echo after1; fi", lines[3], "if", TokenKind::Keyword));
    QVERIFY(hasToken("if true; then echo after1; fi", lines[3], "fi", TokenKind::Keyword));

    // Quoted heredoc: line 5 is pure String (NO Register for $USER), line 6 closes, line 7 is code.
    QVERIFY(hasToken("literal $USER", lines[5], "literal $USER", TokenKind::String));
    QVERIFY(!hasAnySpanOfKind(lines[5], TokenKind::Register));
    QVERIFY(hasToken("LIT", lines[6], "LIT", TokenKind::Preprocessor));
    QVERIFY(hasToken("echo after2", lines[7], "echo", TokenKind::Function));

    // Tab-stripped heredoc `<<-END`: line 10 `\t\tEND` closes it, line 11 is normal code.
    QVERIFY(hasToken("cat <<-END", lines[8], "<<-", TokenKind::Operator));
    QVERIFY(hasToken("\tindented $HOME", lines[9], "$HOME", TokenKind::Register));
    QVERIFY(hasToken("\t\tEND", lines[10], "END", TokenKind::Preprocessor));
    QVERIFY(hasToken("export DONE=1", lines[11], "export", TokenKind::Function));
  }

  void testFishDialectSyntax() {
    const std::string script =
        "#!/usr/bin/env fish\n"
        "function greet --description 'it\\'s ok'\n"
        "  set -gx PATH /opt/bin $argv\n"
        "  if test (count $argv) -gt 0\n"
        "    echo \"hi $(string upper $argv[1])\"\n"
        "  end\n"
        "  echo fi done esac\n"
        "end\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(script, EditorLanguage::Fish, lines);
    QCOMPARE(lines.size(), size_t{9});

    QVERIFY(hasToken("#!/usr/bin/env fish", lines[0], "#!/usr/bin/env fish",
                     TokenKind::Preprocessor));
    // Line 1: `function`, `greet`, single-quoted string with escaped `\'`
    const std::string_view l1 = "function greet --description 'it\\'s ok'";
    QVERIFY(hasToken(l1, lines[1], "function", TokenKind::Keyword));
    QVERIFY(hasToken(l1, lines[1], "greet", TokenKind::Function));
    QVERIFY(hasToken(l1, lines[1], "'it\\'s ok'", TokenKind::String));

    // Line 2: `set`, `$argv`
    const std::string_view l2 = "  set -gx PATH /opt/bin $argv";
    QVERIFY(hasToken(l2, lines[2], "set", TokenKind::Function));
    QVERIFY(hasToken(l2, lines[2], "$argv", TokenKind::Register));

    // Line 3: `if`, `test`, bare Fish command substitution `(count $argv)`
    const std::string_view l3 = "  if test (count $argv) -gt 0";
    QVERIFY(hasToken(l3, lines[3], "if", TokenKind::Keyword));
    QVERIFY(hasToken(l3, lines[3], "test", TokenKind::Function));
    QVERIFY(hasToken(l3, lines[3], "(", TokenKind::Preprocessor));
    QVERIFY(hasToken(l3, lines[3], "count", TokenKind::Function));
    QVERIFY(hasToken(l3, lines[3], "$argv", TokenKind::Register));
    QVERIFY(hasToken(l3, lines[3], ")", TokenKind::Preprocessor));

    // Line 4: Fish 3.4+ `$(...)` inside double quotes
    const std::string_view l4 = "    echo \"hi $(string upper $argv[1])\"";
    QVERIFY(hasToken(l4, lines[4], "echo", TokenKind::Function));
    QVERIFY(hasToken(l4, lines[4], "$(", TokenKind::Preprocessor));
    QVERIFY(hasToken(l4, lines[4], "string", TokenKind::Function));
    QVERIFY(hasToken(l4, lines[4], "$argv", TokenKind::Register));

    // Line 5 & 7: `end` is a Fish keyword
    QVERIFY(hasToken("  end", lines[5], "end", TokenKind::Keyword));
    QVERIFY(hasToken("end", lines[7], "end", TokenKind::Keyword));

    // Line 6: POSIX `fi`, `done`, `esac` must NOT be highlighted as Fish keywords!
    const std::string_view l6 = "  echo fi done esac";
    QVERIFY(!hasToken(l6, lines[6], "fi", TokenKind::Keyword));
    QVERIFY(!hasToken(l6, lines[6], "done", TokenKind::Keyword));
    QVERIFY(!hasToken(l6, lines[6], "esac", TokenKind::Keyword));
  }

  void testCshTcshDialectSyntax() {
    const std::string script =
        "#!/bin/tcsh\n"
        "# csh startup\n"
        "setenv PATH /usr/local/bin\n"
        "@ count = 1\n"
        "foreach f ($argv)\n"
        "  if ($?f) then\n"
        "    echo $argv[1]\n"
        "  endif\n"
        "end\n"
        "switch ($count)\n"
        "  case 1:\n"
        "    breaksw\n"
        "endsw\n"
        "cat <<EOF\n"
        "value $count\n"
        "EOF\n"
        "setenv AFTER 2\n";

    std::vector<std::vector<HighlightSpan>> lines;
    detail::lex_snippet_for_language(script, EditorLanguage::Csh, lines);
    QCOMPARE(lines.size(), size_t{18});

    QVERIFY(hasToken("#!/bin/tcsh", lines[0], "#!/bin/tcsh", TokenKind::Preprocessor));
    QVERIFY(hasToken("# csh startup", lines[1], "# csh startup", TokenKind::Comment));
    QVERIFY(hasToken("setenv PATH /usr/local/bin", lines[2], "setenv", TokenKind::Function));
    QVERIFY(hasToken("@ count = 1", lines[3], "@", TokenKind::Operator));
    QVERIFY(hasToken("@ count = 1", lines[3], "1", TokenKind::Number));
    QVERIFY(hasToken("foreach f ($argv)", lines[4], "foreach", TokenKind::Keyword));
    QVERIFY(hasToken("foreach f ($argv)", lines[4], "$argv", TokenKind::Register));
    QVERIFY(hasToken("  if ($?f) then", lines[5], "if", TokenKind::Keyword));
    QVERIFY(hasToken("  if ($?f) then", lines[5], "$?f", TokenKind::Register));
    QVERIFY(hasToken("  if ($?f) then", lines[5], "then", TokenKind::Keyword));
    QVERIFY(hasToken("    echo $argv[1]", lines[6], "$argv", TokenKind::Register));
    QVERIFY(hasToken("  endif", lines[7], "endif", TokenKind::Keyword));
    QVERIFY(hasToken("end", lines[8], "end", TokenKind::Keyword));
    QVERIFY(hasToken("switch ($count)", lines[9], "switch", TokenKind::Keyword));
    QVERIFY(hasToken("switch ($count)", lines[9], "$count", TokenKind::Register));
    QVERIFY(hasToken("  case 1:", lines[10], "case", TokenKind::Keyword));
    QVERIFY(hasToken("    breaksw", lines[11], "breaksw", TokenKind::Keyword));
    QVERIFY(hasToken("endsw", lines[12], "endsw", TokenKind::Keyword));
    // Heredoc inside Csh
    QVERIFY(hasToken("value $count", lines[14], "$count", TokenKind::Register));
    QVERIFY(hasToken("EOF", lines[15], "EOF", TokenKind::Preprocessor));
    QVERIFY(hasToken("setenv AFTER 2", lines[16], "setenv", TokenKind::Function));
  }

  void testLongLineLinearSafety() {
    std::string huge = "echo \"";
    huge.append(20000, 'a');
    huge.append(" $VAR");

    QElapsedTimer timer;
    timer.start();
    for (EditorLanguage lang : {EditorLanguage::ShellPosix, EditorLanguage::Fish, EditorLanguage::Csh}) {
      std::vector<std::vector<HighlightSpan>> lines;
      detail::lex_snippet_for_language(huge, lang, lines);
      QCOMPARE(lines.size(), size_t{1});
      QVERIFY(!lines[0].empty());
    }
    QVERIFY2(timer.elapsed() < 2000,
             qPrintable(QStringLiteral("Shell lexer took too long: %1 ms").arg(timer.elapsed())));
  }

  void testSourceCodeViewShebangToggleCommentAndFilters() {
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

    // 1. Extensionless script with bash shebang opened in SourceCodeView -> detects ShellPosix + `#` comment toggle.
    {
      SourceCodeView view;
      view.setCurrentFile(wsDir.filePath(QStringLiteral("deploy_job")));
      view.setPlainText(QStringLiteral("#!/usr/bin/env bash\necho hello\n"));
      QCOMPARE(view.languageMode(), EditorLanguage::ShellPosix);

      // Move cursor to line 2 (`echo hello`) and toggle line comment.
      view.goToLine(2);
      view.toggleLineComment();
      QCOMPARE(view.toPlainText(), QStringLiteral("#!/usr/bin/env bash\n# echo hello\n"));
      view.toggleLineComment();
      QCOMPARE(view.toPlainText(), QStringLiteral("#!/usr/bin/env bash\necho hello\n"));
    }

    // 2. Fish, Csh, and dotfile `.bashrc` all support `#` comment toggle.
    for (const QString& name : {QStringLiteral("init.fish"), QStringLiteral("env.tcsh"),
                                QStringLiteral("job.ksh"), QStringLiteral(".bashrc")}) {
      SourceCodeView view;
      view.setCurrentFile(wsDir.filePath(name));
      view.setPlainText(QStringLiteral("echo hi\n"));
      view.goToLine(1);
      view.toggleLineComment();
      QCOMPARE(view.toPlainText(), QStringLiteral("# echo hi\n"));
      view.toggleLineComment();
      QCOMPARE(view.toPlainText(), QStringLiteral("echo hi\n"));
    }

    // 3. Dark and light SyntaxPalette produce distinct non-empty colors for shell tokens.
    const auto darkTheme = gridlock::core::ThemeManager::paletteForTheme(QStringLiteral("dark"));
    const auto lightTheme = gridlock::core::ThemeManager::paletteForTheme(QStringLiteral("light"));
    const SyntaxPalette darkPal = SyntaxPalette::forTheme(
        QStringLiteral("dark"), darkTheme.isDark, QColor(darkTheme.canvasHex),
        QColor(darkTheme.textHex), QColor(darkTheme.accentHex), QColor(darkTheme.mutedTextHex));
    const SyntaxPalette lightPal = SyntaxPalette::forTheme(
        QStringLiteral("light"), lightTheme.isDark, QColor(lightTheme.canvasHex),
        QColor(lightTheme.textHex), QColor(lightTheme.accentHex), QColor(lightTheme.mutedTextHex));
    QVERIFY(darkPal.keyword.isValid() && darkPal.comment.isValid() && darkPal.reg.isValid());
    QVERIFY(lightPal.keyword.isValid() && lightPal.comment.isValid() && lightPal.reg.isValid());
    QVERIFY(darkPal.keyword != lightPal.keyword);

    // 4. Open-file dialog filter & SearchEverywhereEngine include all 3 shell families.
    const QString openFilter = SourceFileDialogFilters::buildOpenSourceFileFilter();
    for (const QString& pat : {QStringLiteral("*.sh"), QStringLiteral("*.bash"),
                               QStringLiteral("*.zsh"), QStringLiteral("*.ksh"),
                               QStringLiteral("*.dash"), QStringLiteral("*.fish"),
                               QStringLiteral("*.csh"), QStringLiteral("*.tcsh"),
                               QStringLiteral("PKGBUILD"), QStringLiteral("config.fish"),
                               QStringLiteral(".bashrc"), QStringLiteral(".cshrc")}) {
      QVERIFY2(openFilter.contains(pat),
               qPrintable(QStringLiteral("Missing '%1' in open file filter").arg(pat)));
    }

    const QStringList shellFiles = {
        QStringLiteral("scripts/run.sh"),
        QStringLiteral("scripts/run.bash"),
        QStringLiteral("scripts/run.zsh"),
        QStringLiteral("scripts/run.ksh"),
        QStringLiteral("scripts/run.dash"),
        QStringLiteral("scripts/run.fish"),
        QStringLiteral("scripts/run.csh"),
        QStringLiteral("scripts/run.tcsh"),
        QStringLiteral("PKGBUILD"),
        QStringLiteral("config.fish"),
        QStringLiteral("csh.cshrc"),
    };
    for (const QString& rel : shellFiles) {
      QVERIFY(writeTextFile(wsDir.filePath(rel), "#!/bin/sh\necho ok\n"));
    }
    const QStringList scanned = SearchEverywhereEngine::scanWorkspaceFiles(wsDir.path());
    for (const QString& rel : shellFiles) {
      QVERIFY2(scanned.contains(rel),
               qPrintable(QStringLiteral("SearchEverywhereEngine missed: %1").arg(rel)));
    }
  }
};

QTEST_MAIN(TestShellSyntaxHighlighting)
#include "test_shell_syntax_highlighting.moc"
