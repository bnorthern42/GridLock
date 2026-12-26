/**
 * @file AsmLexer.cpp
 * @brief Dialect-aware trivia-preserving Assembly lexer supporting NASM, GAS x86-64
 *        (AT&T and `.intel_syntax noprefix`), GAS AArch64, and GAS ARM32.
 */

#include "AsmDialectProfile.hpp"
#include "AsmTokens.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace gridlock::core::refactor::asm_engine {

namespace {

constexpr std::size_t kMaxTokens = 500000u;

[[nodiscard]] bool isAsciiAlpha(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

[[nodiscard]] bool isAsciiDigit(char c) noexcept { return c >= '0' && c <= '9'; }

[[nodiscard]] bool isAsciiHex(char c) noexcept {
  return isAsciiDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

[[nodiscard]] bool isAsciiAlnum(char c) noexcept { return isAsciiAlpha(c) || isAsciiDigit(c); }

[[nodiscard]] bool isIdentStart(char c) noexcept { return isAsciiAlpha(c) || c == '_'; }

[[nodiscard]] bool isIdentCont(char c, bool allowDot, bool allowDollar) noexcept {
  return isAsciiAlnum(c) || c == '_' || (allowDot && c == '.') || (allowDollar && c == '$');
}

[[nodiscard]] std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

[[nodiscard]] bool isCppPreprocessorDirective(std::string_view lineFromHash) noexcept {
  if (lineFromHash.empty() || lineFromHash[0] != '#') return false;
  std::size_t i = 1;
  while (i < lineFromHash.size() && (lineFromHash[i] == ' ' || lineFromHash[i] == '\t')) ++i;
  const std::size_t start = i;
  while (i < lineFromHash.size() && isAsciiAlpha(lineFromHash[i])) ++i;
  if (i == start) return false;
  const std::string word = asciiLower(lineFromHash.substr(start, i - start));
  static constexpr std::array<std::string_view, 13> kCppDirs = {
      "define", "elif", "else", "endif", "error", "if", "ifdef",
      "ifndef", "include", "line", "pragma", "undef", "warning",
  };
  return std::binary_search(kCppDirs.begin(), kCppDirs.end(), std::string_view(word));
}

[[nodiscard]] bool isNasmPreprocessorWord(std::string_view low) noexcept {
  static constexpr std::array<std::string_view, 28> kNasmPp = {
      "%assign",   "%define",  "%elif",     "%elifdef", "%elifndef", "%else",     "%endif",
      "%endmacro", "%endrep",  "%error",    "%fatal",   "%idefine",  "%if",       "%ifdef",
      "%ifidn",    "%ifidni",  "%ifndef",   "%include", "%line",     "%local",    "%macro",
      "%pop",      "%push",    "%rep",      "%rotate",  "%undef",    "%warning",  "%xdefine",
  };
  return std::binary_search(kNasmPp.begin(), kNasmPp.end(), low);
}

[[nodiscard]] bool isAArch64RelocName(std::string_view low) noexcept {
  return low == "lo12" || low == "got" || low == "got_lo12" || low == "pg_hi21" ||
         low == "abs_g0" || low == "abs_g0_nc" || low == "abs_g1" || low == "abs_g1_nc" ||
         low == "abs_g2" || low == "abs_g2_nc" || low == "abs_g3" || low == "tprel_lo12" ||
         low == "tprel_lo12_nc" || low == "tprel_hi12" || low == "tlsdesc_lo12" ||
         low == "dtprel_lo12" || low == "gotpage_lo15";
}

[[nodiscard]] bool isGasDirectiveOrDotLabel(std::string_view text) noexcept {
  if (text.size() >= 2 && text[0] == '.' && text[1] == 'L') return false;
  return text.size() >= 2 && text[0] == '.';
}

}  // namespace

AsmSyntaxMode defaultSyntaxModeForDialect(AsmDialect dialect) noexcept {
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  return profile ? profile->defaultSyntaxMode() : AsmSyntaxMode::GasAtt;
}

AsmSyntaxMode AsmTokenStream::initialSyntaxMode() const noexcept {
  return defaultSyntaxModeForDialect(dialect);
}

std::pair<std::uint32_t, std::uint32_t> AsmTokenStream::lineColAt(
    std::uint64_t byteOffset) const noexcept {
  if (lineStarts.empty()) return {0u, 0u};
  auto it = std::upper_bound(lineStarts.begin(), lineStarts.end(), byteOffset);
  if (it == lineStarts.begin()) return {0u, 0u};
  --it;
  const auto line = static_cast<std::uint32_t>(it - lineStarts.begin());
  const auto col = static_cast<std::uint32_t>(byteOffset - *it);
  return {line, col};
}

ast::SyntaxSpan AsmTokenStream::spanFromBytes(std::uint64_t start,
                                              std::uint64_t end) const noexcept {
  const auto [ln, col] = lineColAt(start);
  return ast::SyntaxSpan{start, end, ln, col};
}

AsmTokenStream lexAssembly(std::string_view source, AsmDialect dialect, bool isPreprocessed) {
  AsmTokenStream out;
  out.dialect = dialect;
  out.isPreprocessed = isPreprocessed;

  const std::size_t n = source.size();
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  const AsmLexerOptions opt = profile ? profile->lexerOptions() : AsmLexerOptions{};

  AsmSyntaxMode activeMode = defaultSyntaxModeForDialect(dialect);
  bool inBlockComment = false;
  int macroDepth = 0;

  std::size_t pos = 0;
  std::uint32_t lineIdx = 0;

  while (pos <= n) {
    out.lineStarts.push_back(static_cast<std::uint64_t>(pos));
    std::size_t lineEnd = pos;
    while (lineEnd < n && source[lineEnd] != '\n') ++lineEnd;
    std::size_t contentEnd = lineEnd;
    if (contentEnd > pos && source[contentEnd - 1] == '\r') --contentEnd;
    const std::size_t eolEnd = (lineEnd < n && source[lineEnd] == '\n') ? (lineEnd + 1) : lineEnd;

    AsmLineRecord rec;
    rec.lineIndex = lineIdx;
    rec.start = static_cast<std::uint64_t>(pos);
    rec.end = static_cast<std::uint64_t>(contentEnd);
    rec.eolEnd = static_cast<std::uint64_t>(eolEnd);
    rec.syntaxMode = activeMode;
    rec.tokenBegin = static_cast<std::uint32_t>(out.tokens.size());
    rec.inMacroDef = (macroDepth > 0);

    std::size_t i = pos;
    std::uint32_t pendingTriviaBegin = static_cast<std::uint32_t>(out.trivia.size());
    bool sawCodeOnLine = false;

    auto pushTrivia = [&](ast::TriviaKind kind, std::size_t s, std::size_t e) {
      out.trivia.push_back(ast::TriviaPiece{
          kind,
          ast::SyntaxSpan{static_cast<std::uint64_t>(s), static_cast<std::uint64_t>(e),
                          lineIdx, static_cast<std::uint32_t>(s - pos)},
      });
    };

    auto emitTok = [&](AsmTokenKind kind, std::size_t s, std::size_t e, bool opaque = false) {
      if (out.tokens.size() >= kMaxTokens) {
        out.tokenLimitHit = true;
        return;
      }
      AsmToken tok;
      tok.kind = kind;
      tok.span = ast::SyntaxSpan{static_cast<std::uint64_t>(s), static_cast<std::uint64_t>(e),
                                 lineIdx, static_cast<std::uint32_t>(s - pos)};
      tok.leadingTriviaBegin = pendingTriviaBegin;
      tok.leadingTriviaEnd = static_cast<std::uint32_t>(out.trivia.size());
      tok.trailingTriviaBegin = tok.leadingTriviaEnd;
      tok.trailingTriviaEnd = tok.leadingTriviaEnd;
      tok.syntaxMode = activeMode;
      tok.isOpaque = opaque;
      tok.inMacroDef = (macroDepth > 0);
      out.tokens.push_back(tok);
      pendingTriviaBegin = static_cast<std::uint32_t>(out.trivia.size());
      sawCodeOnLine = true;
    };

    while (i < contentEnd && !out.tokenLimitHit) {
      if (inBlockComment) {
        const std::size_t s = i;
        while (i < contentEnd) {
          if (source[i] == '*' && i + 1 < contentEnd && source[i + 1] == '/') {
            i += 2;
            inBlockComment = false;
            break;
          }
          ++i;
        }
        pushTrivia(ast::TriviaKind::BlockComment, s, i);
        continue;
      }

      const char c = source[i];
      if (c == ' ' || c == '\t') {
        const std::size_t s = i;
        while (i < contentEnd && (source[i] == ' ' || source[i] == '\t')) ++i;
        pushTrivia(ast::TriviaKind::Whitespace, s, i);
        continue;
      }

      // Block comments (controlled by dialect lexer options).
      if (opt.supportsBlockComments && c == '/' && i + 1 < contentEnd && source[i + 1] == '*') {
        const std::size_t s = i;
        i += 2;
        inBlockComment = true;
        while (i < contentEnd) {
          if (source[i] == '*' && i + 1 < contentEnd && source[i + 1] == '/') {
            i += 2;
            inBlockComment = false;
            break;
          }
          ++i;
        }
        pushTrivia(ast::TriviaKind::BlockComment, s, i);
        continue;
      }

      // Line comments and C-preprocessor directives.
      if (opt.semicolonLineComment && c == ';') {
        rec.trailingCommentSpan =
            ast::SyntaxSpan{static_cast<std::uint64_t>(i), static_cast<std::uint64_t>(contentEnd),
                            lineIdx, static_cast<std::uint32_t>(i - pos)};
        pushTrivia(ast::TriviaKind::LineComment, i, contentEnd);
        i = contentEnd;
        break;
      }

      if (opt.slashSlashLineComment && c == '/' && i + 1 < contentEnd && source[i + 1] == '/') {
        rec.trailingCommentSpan =
            ast::SyntaxSpan{static_cast<std::uint64_t>(i), static_cast<std::uint64_t>(contentEnd),
                            lineIdx, static_cast<std::uint32_t>(i - pos)};
        pushTrivia(ast::TriviaKind::LineComment, i, contentEnd);
        i = contentEnd;
        break;
      }

      if (opt.supportsCppPreprocessor && c == '#') {
        if (!sawCodeOnLine &&
            isCppPreprocessorDirective(source.substr(i, contentEnd - i))) {
          rec.isPreprocessor = true;
          rec.isOpaque = true;
          emitTok(AsmTokenKind::PreprocessorLine, i, contentEnd, true);
          i = contentEnd;
          break;
        }
        if (opt.hashLineCommentAnywhere || (!sawCodeOnLine && opt.hashLineCommentCol0)) {
          rec.trailingCommentSpan =
              ast::SyntaxSpan{static_cast<std::uint64_t>(i), static_cast<std::uint64_t>(contentEnd),
                              lineIdx, static_cast<std::uint32_t>(i - pos)};
          pushTrivia(ast::TriviaKind::LineComment, i, contentEnd);
          i = contentEnd;
          break;
        }
        // Immediate prefix `#` on AArch64 / ARM32.
        emitTok(AsmTokenKind::ImmediatePrefix, i, i + 1);
        ++i;
        continue;
      }

      // GAS dynamic macro counter `\@` (must precede ARM32 `@` line comment!).
      if (opt.supportsCppPreprocessor && c == '\\' && i + 1 < contentEnd && source[i + 1] == '@') {
        rec.isOpaque = true;
        emitTok(AsmTokenKind::OpaquePaste, i, i + 2, true);
        i += 2;
        continue;
      }

      if (opt.atLineComment && c == '@') {
        rec.trailingCommentSpan =
            ast::SyntaxSpan{static_cast<std::uint64_t>(i), static_cast<std::uint64_t>(contentEnd),
                            lineIdx, static_cast<std::uint32_t>(i - pos)};
        pushTrivia(ast::TriviaKind::LineComment, i, contentEnd);
        i = contentEnd;
        break;
      }

      // String and character literals.
      if (c == '"' || c == '\'' || (opt.backtickStrings && c == '`')) {
        const std::size_t s = i;
        const char q = c;
        ++i;
        bool closed = false;
        while (i < contentEnd) {
          if (source[i] == '\\' && i + 1 < contentEnd &&
              (q == '`' || !opt.backtickStrings || source[i + 1] == q || source[i + 1] == '\\')) {
            i += 2;
            continue;
          }
          if (source[i] == q) {
            ++i;
            closed = true;
            break;
          }
          ++i;
        }
        if (!closed) out.hasUnterminatedConstruct = true;
        emitTok((q == '\'' && !opt.backtickStrings && (i - s) <= 4) ? AsmTokenKind::Char
                                                                    : AsmTokenKind::String,
                s, i);
        continue;
      }

      // NASM `%` forms: `%+`, `%%local`, `%directive`, `%1`..`%9`.
      if (opt.nasmPercentForms && c == '%') {
        if (i + 1 < contentEnd && source[i + 1] == '+') {
          rec.isOpaque = true;
          emitTok(AsmTokenKind::OpaquePaste, i, i + 2, true);
          i += 2;
          continue;
        }
        if (i + 1 < contentEnd && source[i + 1] == '%') {
          const std::size_t s = i;
          i += 2;
          while (i < contentEnd && isIdentCont(source[i], false, true)) ++i;
          emitTok(AsmTokenKind::MacroLocal, s, i);
          continue;
        }
        if (i + 1 < contentEnd && isAsciiAlpha(source[i + 1])) {
          const std::size_t s = i;
          ++i;
          while (i < contentEnd && isAsciiAlnum(source[i])) ++i;
          const std::string low = asciiLower(source.substr(s, i - s));
          if (low == "%macro" || low == "%imacro") ++macroDepth;
          if (low == "%endmacro" && macroDepth > 0) --macroDepth;
          emitTok(isNasmPreprocessorWord(low) ? AsmTokenKind::Directive : AsmTokenKind::Identifier, s, i);
          continue;
        }
        if (i + 1 < contentEnd && isAsciiDigit(source[i + 1])) {
          const std::size_t s = i;
          i += 2;
          while (i < contentEnd && isAsciiDigit(source[i])) ++i;
          emitTok(AsmTokenKind::Identifier, s, i);
          continue;
        }
        emitTok(AsmTokenKind::Percent, i, i + 1);
        ++i;
        continue;
      }

      // GAS `@PLT`, `@GOTPCREL`, `@function`, etc.
      if (opt.atRelocation && c == '@') {
        const std::size_t s = i;
        ++i;
        while (i < contentEnd && (isAsciiAlnum(source[i]) || source[i] == '_')) ++i;
        emitTok(AsmTokenKind::Relocation, s, i);
        continue;
      }

      // AArch64 `:lo12:` / `:got:` / `:pg_hi21:` relocations.
      if (opt.colonRelocation && c == ':') {
        std::size_t j = i + 1;
        while (j < contentEnd && (isAsciiAlnum(source[j]) || source[j] == '_')) ++j;
        if (j > i + 1 && j < contentEnd && source[j] == ':') {
          const std::string low = asciiLower(source.substr(i + 1, j - (i + 1)));
          if (isAArch64RelocName(low)) {
            emitTok(AsmTokenKind::Relocation, i, j + 1);
            i = j + 1;
            continue;
          }
        }
      }

      // `$` forms: NASM location counter `$` / `$$`; GAS AT&T immediate prefix `$`.
      if (c == '$') {
        if (opt.dollarLocationCounter) {
          if (i + 1 < contentEnd && source[i + 1] == '$') {
            emitTok(AsmTokenKind::LocationCounter, i, i + 2);
            i += 2;
          } else {
            emitTok(AsmTokenKind::LocationCounter, i, i + 1);
            ++i;
          }
          continue;
        }
        if (opt.attDollarImmediate && activeMode == AsmSyntaxMode::GasAtt) {
          emitTok(AsmTokenKind::ImmediatePrefix, i, i + 1);
          ++i;
          continue;
        }
        emitTok(AsmTokenKind::Operator, i, i + 1);
        ++i;
        continue;
      }

      // Numbers and GAS numeric local branch references (`1f`, `1b`).
      if (isAsciiDigit(c)) {
        const std::size_t s = i;
        if (opt.gasNumericLabels && i + 1 < contentEnd &&
            (source[i + 1] == 'f' || source[i + 1] == 'b' ||
             source[i + 1] == 'F' || source[i + 1] == 'B') &&
            (i + 2 >= contentEnd || !isIdentCont(source[i + 2], false, false))) {
          i += 2;
          emitTok(AsmTokenKind::NumericLabelRef, s, i);
          continue;
        }
        if (c == '0' && i + 1 < contentEnd &&
            (source[i + 1] == 'x' || source[i + 1] == 'X' || source[i + 1] == 'b' ||
             source[i + 1] == 'B' || source[i + 1] == 'o' || source[i + 1] == 'O')) {
          i += 2;
          while (i < contentEnd && (isAsciiHex(source[i]) || source[i] == '_')) ++i;
        } else {
          while (i < contentEnd && (isAsciiHex(source[i]) || source[i] == '_')) ++i;
          if (i < contentEnd && (source[i] == 'h' || source[i] == 'H' ||
                                 source[i] == 'q' || source[i] == 'Q')) {
            ++i;
          }
        }
        emitTok(AsmTokenKind::Number, s, i);
        continue;
      }

      // Dot-prefixed identifiers: NASM `.local`, GAS `.L*` local labels, or GAS `.directive`.
      if (c == '.') {
        if (i + 1 < contentEnd && (isAsciiAlnum(source[i + 1]) || source[i + 1] == '_' ||
                                   source[i + 1] == '.')) {
          const std::size_t s = i++;
          while (i < contentEnd && isIdentCont(source[i], true, opt.allowDollarInIdent)) ++i;
          const std::string_view sv = source.substr(s, i - s);
          if (opt.dotStartsLocalLabel) {
            emitTok(AsmTokenKind::LocalLabel, s, i);
          } else if (sv.size() >= 2 && sv[1] == 'L') {
            emitTok(AsmTokenKind::LocalLabel, s, i);
          } else {
            const std::string low = asciiLower(sv);
            if (low == ".macro") ++macroDepth;
            if (low == ".endm" && macroDepth > 0) --macroDepth;
            emitTok(isGasDirectiveOrDotLabel(sv) ? AsmTokenKind::Directive : AsmTokenKind::Identifier, s, i);
          }
          continue;
        }
        emitTok(AsmTokenKind::LocationCounter, i, i + 1);
        ++i;
        continue;
      }

      // Identifiers (including AArch64 `b.eq` dotted condition mnemonics and NASM `parent.local`).
      if (isIdentStart(c)) {
        const std::size_t s = i++;
        while (i < contentEnd &&
               isIdentCont(source[i], opt.allowInternalDotInIdent, opt.allowDollarInIdent)) {
          ++i;
        }
        emitTok(AsmTokenKind::Identifier, s, i);
        continue;
      }

      // Single-character punctuation & operators.
      AsmTokenKind pKind = AsmTokenKind::Operator;
      switch (c) {
        case '%': pKind = AsmTokenKind::Percent; break;
        case '\\': pKind = AsmTokenKind::Backslash; break;
        case ':': pKind = AsmTokenKind::Colon; break;
        case ',': pKind = AsmTokenKind::Comma; break;
        case ';': pKind = AsmTokenKind::Semicolon; break;
        case '(': pKind = AsmTokenKind::LParen; break;
        case ')': pKind = AsmTokenKind::RParen; break;
        case '[': pKind = AsmTokenKind::LBracket; break;
        case ']': pKind = AsmTokenKind::RBracket; break;
        case '{': pKind = AsmTokenKind::LBrace; break;
        case '}': pKind = AsmTokenKind::RBrace; break;
        case '!': pKind = AsmTokenKind::Bang; break;
        case '=': pKind = AsmTokenKind::Equals; break;
        case '+': pKind = AsmTokenKind::Plus; break;
        case '-': pKind = AsmTokenKind::Minus; break;
        case '*': pKind = AsmTokenKind::Star; break;
        case '/': pKind = AsmTokenKind::Slash; break;
        default: pKind = AsmTokenKind::Operator; break;
      }
      emitTok(pKind, i, i + 1);
      ++i;
    }

    // Track GAS `.intel_syntax` / `.att_syntax` directive mode transitions at line boundary.
    if (opt.supportsSyntaxSwitch && rec.tokenBegin < out.tokens.size()) {
      const AsmToken& first = out.tokens[rec.tokenBegin];
      if (first.kind == AsmTokenKind::Directive) {
        const std::string low = asciiLower(first.text(source));
        if (low == ".intel_syntax") {
          activeMode = AsmSyntaxMode::GasIntelNoprefix;
        } else if (low == ".att_syntax") {
          activeMode = AsmSyntaxMode::GasAtt;
        }
      }
    }

    // Attach trailing line trivia + newline to last token on line (if any).
    if (eolEnd > contentEnd) {
      pushTrivia(ast::TriviaKind::Newline, contentEnd, eolEnd);
    }
    if (out.tokens.size() > rec.tokenBegin) {
      out.tokens.back().trailingTriviaEnd = static_cast<std::uint32_t>(out.trivia.size());
    }

    rec.tokenEnd = static_cast<std::uint32_t>(out.tokens.size());
    if (rec.isOpaque) ++out.opaqueLineCount;
    out.lines.push_back(rec);

    if (lineEnd >= n) break;
    pos = eolEnd;
    ++lineIdx;
  }

  if (inBlockComment || macroDepth > 0) {
    out.hasUnterminatedConstruct = true;
  }

  AsmToken eof;
  eof.kind = AsmTokenKind::Eof;
  eof.span = ast::SyntaxSpan{static_cast<std::uint64_t>(n), static_cast<std::uint64_t>(n), lineIdx, 0};
  eof.syntaxMode = activeMode;
  out.tokens.push_back(eof);
  return out;
}

}  // namespace gridlock::core::refactor::asm_engine
