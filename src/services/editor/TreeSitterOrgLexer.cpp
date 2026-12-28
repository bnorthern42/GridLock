/**
 * @file TreeSitterOrgLexer.cpp
 * @brief Linear-time, theme-aware Org-mode syntax tokenizer with embedded `#+begin_src <lang>`
 *        language injection delegating to GridLock's existing `LexerLanguageRegistry` lexers.
 *
 * Security invariant: static lexing only -- marks unsafe `shell:` / `elisp:` link schemes
 * visually as inert/disabled without ever executing code blocks, formulas, or links.
 */

#include "TreeSitterLexer.hpp"
#include "core/org/OrgDocumentParser.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::services::editor::detail {

namespace {

using core::org::OrgTodoKeywords;
using core::org::defaultOrgTodoKeywords;
using core::org::isOrgDrawerEnd;
using core::org::parseOrgBlockBegin;
using core::org::parseOrgBlockEnd;
using core::org::parseOrgDrawerBegin;
using core::org::parseOrgTodoKeywordLine;

constexpr size_t kMaxInlineScanLen = 4096;

[[nodiscard]] bool isSpaceOrTab(char c) noexcept {
  return c == ' ' || c == '\t';
}

[[nodiscard]] bool isAsciiDigit(char c) noexcept {
  return c >= '0' && c <= '9';
}

[[nodiscard]] std::string toAsciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

[[nodiscard]] bool asciiStartsWithIgnoreCase(std::string_view text,
                                             std::string_view prefix) noexcept {
  if (text.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    const unsigned char a = static_cast<unsigned char>(text[i]);
    const unsigned char b = static_cast<unsigned char>(prefix[i]);
    if (std::tolower(a) != std::tolower(b)) return false;
  }
  return true;
}

[[nodiscard]] bool isValidOrgPreChar(char c) noexcept {
  return c == ' ' || c == '\t' || c == '-' || c == '(' || c == '{' || c == '\'' || c == '"';
}

[[nodiscard]] bool isValidOrgPostChar(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\r' || c == '-' || c == '.' || c == ',' || c == ':' ||
         c == '!' || c == '?' || c == ';' || c == '\'' || c == '"' || c == ')' || c == '}' ||
         c == ']';
}

[[nodiscard]] bool isUnsafeLinkScheme(std::string_view target) noexcept {
  return asciiStartsWithIgnoreCase(target, "shell:") ||
         asciiStartsWithIgnoreCase(target, "elisp:");
}

[[nodiscard]] TokenKind headingTokenForLevel(size_t level) noexcept {
  switch (level) {
    case 1: return TokenKind::Keyword;
    case 2: return TokenKind::Function;
    case 3: return TokenKind::Type;
    default: return TokenKind::Preprocessor;
  }
}

[[nodiscard]] std::shared_ptr<const LexerLanguageSpec> resolveOrgSrcLanguageSpec(
    std::string_view rawLang) {
  if (rawLang.empty()) return nullptr;
  std::string alias = toAsciiLower(rawLang);
  // Never recurse into Org itself.
  if (alias == "org" || alias == "org-mode" || alias == "orgmode") return nullptr;
  // Normalize common Org-Babel language aliases to registered LexerLanguageRegistry IDs.
  if (alias == "shell-script" || alias == "sh-script") alias = "shell";
  else if (alias == "gnu-make" || alias == "gmake") alias = "makefile";
  else if (alias == "f90" || alias == "f95" || alias == "f03" || alias == "f08" || alias == "f77") {
    alias = "fortran";
  } else if (alias == "python3" || alias == "py3") {
    alias = "python";
  } else if (alias == "gas" || alias == "s" || alias == "x86asm" || alias == "aarch64") {
    alias = "assembly";
  }
  const QString qAlias = QString::fromStdString(alias);
  auto spec = LexerLanguageRegistry::instance().findByAlias(qAlias);
  if (spec && spec->editorLanguage == EditorLanguage::Org) return nullptr;
  return spec;
}

[[nodiscard]] bool matchTimestamp(std::string_view line, size_t start, size_t* outEnd) noexcept {
  // Active: `<YYYY-MM-DD...>`  Inactive: `[YYYY-MM-DD...]`
  const size_t n = line.size();
  if (start + 12 > n) return false;
  const char open = line[start];
  const char close = (open == '<') ? '>' : (open == '[' ? ']' : '\0');
  if (close == '\0') return false;
  if (!isAsciiDigit(line[start + 1]) || !isAsciiDigit(line[start + 2]) ||
      !isAsciiDigit(line[start + 3]) || !isAsciiDigit(line[start + 4]) ||
      line[start + 5] != '-' || !isAsciiDigit(line[start + 6]) || !isAsciiDigit(line[start + 7]) ||
      line[start + 8] != '-' || !isAsciiDigit(line[start + 9]) || !isAsciiDigit(line[start + 10])) {
    return false;
  }
  const size_t endPos = line.find(close, start + 11);
  if (endPos == std::string_view::npos || endPos - start > 64) return false;
  if (outEnd) *outEnd = endPos + 1;
  return true;
}

[[nodiscard]] bool matchProgressCookie(std::string_view line, size_t start, size_t* outEnd) noexcept {
  // `[1/3]` or `[33%]` or `[/]` or `[%]`
  const size_t n = line.size();
  if (start + 3 > n || line[start] != '[') return false;
  size_t i = start + 1;
  size_t digits1 = 0;
  while (i < n && isAsciiDigit(line[i]) && digits1 < 6) {
    ++i;
    ++digits1;
  }
  if (i < n && line[i] == '%') {
    ++i;
    if (i < n && line[i] == ']') {
      if (outEnd) *outEnd = i + 1;
      return true;
    }
    return false;
  }
  if (i < n && line[i] == '/') {
    ++i;
    size_t digits2 = 0;
    while (i < n && isAsciiDigit(line[i]) && digits2 < 6) {
      ++i;
      ++digits2;
    }
    if (i < n && line[i] == ']') {
      if (outEnd) *outEnd = i + 1;
      return true;
    }
  }
  return false;
}

void lexOrgInline(std::string_view line,
                  size_t startPos,
                  size_t endPos,
                  uint8_t baseStyleFlags,
                  std::vector<HighlightSpan>& out) {
  const size_t limit = (std::min)(endPos, startPos + kMaxInlineScanLen);
  auto push = [&](size_t s, size_t len, TokenKind k, uint8_t flags = HighlightStyle::None) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k, static_cast<uint8_t>(flags | baseStyleFlags)});
  };

  size_t i = startPos;
  while (i < limit) {
    const char c = line[i];

    // 1. Links: `[[target][description]]` or `[[target]]`
    if (c == '[' && i + 1 < limit && line[i + 1] == '[') {
      const size_t closeDouble = line.find("]]", i + 2);
      if (closeDouble != std::string_view::npos && closeDouble < limit) {
        const std::string_view inner = line.substr(i + 2, closeDouble - (i + 2));
        const size_t mid = inner.find("][");
        const std::string_view target = (mid == std::string_view::npos) ? inner : inner.substr(0, mid);
        const bool unsafe = isUnsafeLinkScheme(target);
        push(i, 2, TokenKind::Operator);
        if (mid == std::string_view::npos) {
          push(i + 2, target.size(), unsafe ? TokenKind::Register : TokenKind::Function,
               unsafe ? HighlightStyle::StrikeOut : HighlightStyle::Underline);
        } else {
          push(i + 2, mid, unsafe ? TokenKind::Register : TokenKind::Comment,
               unsafe ? HighlightStyle::StrikeOut : HighlightStyle::None);
          push(i + 2 + mid, 2, TokenKind::Operator);
          const size_t descStart = i + 2 + mid + 2;
          const size_t descLen = closeDouble - descStart;
          push(descStart, descLen, unsafe ? TokenKind::Register : TokenKind::Function,
               unsafe ? HighlightStyle::StrikeOut
                      : static_cast<uint8_t>(HighlightStyle::Underline | HighlightStyle::Bold));
        }
        push(closeDouble, 2, TokenKind::Operator);
        i = closeDouble + 2;
        continue;
      }
    }

    // 2. Footnotes: `[fn:name]` or `[fn:1]`
    if (c == '[' && i + 4 < limit && asciiStartsWithIgnoreCase(line.substr(i), "[fn:")) {
      const size_t close = line.find(']', i + 4);
      if (close != std::string_view::npos && close < limit && close - i <= 64) {
        push(i, close - i + 1, TokenKind::Preprocessor);
        i = close + 1;
        continue;
      }
    }

    // 3. Active `<YYYY-MM-DD...>` and inactive `[YYYY-MM-DD...]` timestamps
    if (c == '<' || c == '[') {
      size_t tsEnd = 0;
      if (matchTimestamp(line, i, &tsEnd) && tsEnd <= limit) {
        if (c == '<') {
          push(i, tsEnd - i, TokenKind::Type, HighlightStyle::Bold);
        } else {
          push(i, tsEnd - i, TokenKind::Comment, HighlightStyle::Italic);
        }
        i = tsEnd;
        continue;
      }
    }

    // 4. Progress cookies: `[1/3]`, `[33%]`
    if (c == '[') {
      size_t ckEnd = 0;
      if (matchProgressCookie(line, i, &ckEnd) && ckEnd <= limit) {
        push(i, ckEnd - i, TokenKind::Number, HighlightStyle::Bold);
        i = ckEnd;
        continue;
      }
    }

    // 5. Bare unsafe scheme links `shell:...` or `elisp:...`
    if ((c == 's' || c == 'S' || c == 'e' || c == 'E') &&
        (i == startPos || isValidOrgPreChar(line[i - 1])) &&
        isUnsafeLinkScheme(line.substr(i, limit - i))) {
      size_t endTok = i;
      while (endTok < limit && !isSpaceOrTab(line[endTok]) && line[endTok] != ']' &&
             line[endTok] != ')') {
        ++endTok;
      }
      push(i, endTok - i, TokenKind::Register, HighlightStyle::StrikeOut);
      i = endTok;
      continue;
    }

    // 6. Planning keywords anywhere in planning lines (`SCHEDULED:`, `DEADLINE:`, `CLOSED:`)
    if ((c == 'S' || c == 'D' || c == 'C') && (i == startPos || isSpaceOrTab(line[i - 1]))) {
      constexpr std::array<std::string_view, 3> kPlan = {"SCHEDULED:", "DEADLINE:", "CLOSED:"};
      bool matchedPlan = false;
      for (std::string_view kw : kPlan) {
        if (i + kw.size() <= limit && line.substr(i, kw.size()) == kw) {
          push(i, kw.size(), TokenKind::Keyword, HighlightStyle::Bold);
          i += kw.size();
          matchedPlan = true;
          break;
        }
      }
      if (matchedPlan) continue;
    }

    // 7. Inline emphasis & code: `*bold*`, `/italic/`, `_underline_`, `+strike+`, `=verbatim=`, `~code~`
    if ((c == '*' || c == '/' || c == '_' || c == '+' || c == '=' || c == '~') &&
        (i == startPos || isValidOrgPreChar(line[i - 1])) &&
        i + 2 < limit && !isSpaceOrTab(line[i + 1]) && line[i + 1] != c) {
      // Search forward up to 256 bytes for a valid closing delimiter (strictly O(1) bounded per marker).
      const size_t maxSearch = (std::min)(limit, i + 256);
      size_t close = std::string_view::npos;
      for (size_t j = i + 2; j < maxSearch; ++j) {
        if (line[j] == c && !isSpaceOrTab(line[j - 1]) &&
            (j + 1 >= limit || isValidOrgPostChar(line[j + 1]))) {
          close = j;
          break;
        }
      }
      if (close != std::string_view::npos) {
        TokenKind tk = TokenKind::Keyword;
        uint8_t fl = HighlightStyle::None;
        switch (c) {
          case '*': tk = TokenKind::Keyword; fl = HighlightStyle::Bold; break;
          case '/': tk = TokenKind::Type; fl = HighlightStyle::Italic; break;
          case '_': tk = TokenKind::Function; fl = HighlightStyle::Underline; break;
          case '+': tk = TokenKind::Comment; fl = HighlightStyle::StrikeOut; break;
          case '=':
          case '~': tk = TokenKind::String; fl = HighlightStyle::None; break;
          default: break;
        }
        push(i, close - i + 1, tk, fl);
        i = close + 1;
        continue;
      }
    }

    ++i;
  }
}

void ensureTodoDefaults(LexerLineState& state) {
  if (state.orgTodoActive.empty() && state.orgTodoDone.empty()) {
    const OrgTodoKeywords defs = defaultOrgTodoKeywords();
    state.orgTodoActive = defs.active;
    state.orgTodoDone = defs.done;
  }
}

void applyTodoDirectiveToState(std::string_view line, LexerLineState& state) {
  OrgTodoKeywords parsed;
  if (!parseOrgTodoKeywordLine(line, parsed)) return;
  if (!state.orgHasCustomTodo) {
    state.orgTodoActive.clear();
    state.orgTodoDone.clear();
    state.orgHasCustomTodo = true;
  }
  for (const auto& w : parsed.active) {
    if (std::find(state.orgTodoActive.begin(), state.orgTodoActive.end(), w) ==
        state.orgTodoActive.end()) {
      state.orgTodoActive.push_back(w);
    }
  }
  for (const auto& w : parsed.done) {
    if (std::find(state.orgTodoDone.begin(), state.orgTodoDone.end(), w) ==
        state.orgTodoDone.end()) {
      state.orgTodoDone.push_back(w);
    }
  }
}

bool isWordIn(const std::vector<std::string>& vec, std::string_view word) noexcept {
  for (const auto& w : vec) {
    if (w == word) return true;
  }
  return false;
}

void advanceOrgStateOnly(std::string_view line, LexerLineState& state) {
  if (state.orgBlockMode != OrgBlockMode::None && state.orgBlockMode != OrgBlockMode::Drawer) {
    std::string endType;
    if (parseOrgBlockEnd(line, &endType) && endType == state.orgBlockName) {
      state.orgBlockMode = OrgBlockMode::None;
      state.orgBlockName.clear();
      state.orgSrcSpec.reset();
      state.orgSrcState.reset();
    }
    return;
  }

  if (!line.empty() && line[0] == '*') {
    size_t stars = 0;
    while (stars < line.size() && line[stars] == '*') ++stars;
    if (stars > 0 && stars < line.size() && isSpaceOrTab(line[stars])) {
      if (state.orgBlockMode == OrgBlockMode::Drawer) {
        state.orgBlockMode = OrgBlockMode::None;
      }
      return;
    }
  }

  if (state.orgBlockMode == OrgBlockMode::Drawer) {
    if (isOrgDrawerEnd(line)) state.orgBlockMode = OrgBlockMode::None;
    return;
  }

  std::string btype;
  std::string_view args;
  if (parseOrgBlockBegin(line, &btype, &args)) {
    state.orgBlockName = btype;
    if (btype == "src") {
      state.orgBlockMode = OrgBlockMode::Src;
      size_t langEnd = 0;
      while (langEnd < args.size() && !isSpaceOrTab(args[langEnd])) ++langEnd;
      state.orgSrcSpec = resolveOrgSrcLanguageSpec(args.substr(0, langEnd));
      state.orgSrcState = std::make_shared<LexerLineState>();
    } else if (btype == "comment") {
      state.orgBlockMode = OrgBlockMode::Comment;
    } else if (btype == "example" || btype == "export") {
      state.orgBlockMode = OrgBlockMode::Example;
    } else if (btype == "quote" || btype == "verse") {
      state.orgBlockMode = OrgBlockMode::Quote;
    } else {
      state.orgBlockMode = OrgBlockMode::Example;
    }
    return;
  }

  if (parseOrgDrawerBegin(line)) {
    state.orgBlockMode = OrgBlockMode::Drawer;
    return;
  }

  applyTodoDirectiveToState(line, state);
}

}  // namespace

void prepare_org_lexer_state(const core::editor::PieceTable::Snapshot& snapshot,
                             size_t targetFirstLine,
                             LexerLineState& state) {
  const size_t total = snapshot.line_count();
  const size_t scanLimit = (std::min)(targetFirstLine, total);
  for (size_t ln = 0; ln < scanLimit; ++ln) {
    advanceOrgStateOnly(snapshot.line_text(ln), state);
  }
  ensureTodoDefaults(state);
}

void lex_org_line(std::string_view line,
                  size_t line_idx,
                  LexerLineState& state,
                  std::vector<HighlightSpan>& out) {
  out.clear();
  if (line.empty()) return;
  ensureTodoDefaults(state);

  const size_t n = line.size();
  auto push = [&](size_t s, size_t len, TokenKind k, uint8_t flags = HighlightStyle::None) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k, flags});
  };

  // 1. Inside a `#+begin_*` ... `#+end_*` block.
  if (state.orgBlockMode != OrgBlockMode::None && state.orgBlockMode != OrgBlockMode::Drawer) {
    std::string endType;
    if (parseOrgBlockEnd(line, &endType) && endType == state.orgBlockName) {
      size_t ind = 0;
      while (ind < n && isSpaceOrTab(line[ind])) ++ind;
      push(ind, n - ind, TokenKind::Preprocessor, HighlightStyle::Bold);
      state.orgBlockMode = OrgBlockMode::None;
      state.orgBlockName.clear();
      state.orgSrcSpec.reset();
      state.orgSrcState.reset();
      return;
    }

    switch (state.orgBlockMode) {
      case OrgBlockMode::Src:
        if (state.orgSrcSpec && state.orgSrcState) {
          lex_line_with_spec(line, line_idx, *state.orgSrcSpec, *state.orgSrcState, out);
        } else {
          push(0, n, TokenKind::String);
        }
        return;
      case OrgBlockMode::Comment:
        push(0, n, TokenKind::Comment, HighlightStyle::Italic);
        return;
      case OrgBlockMode::Quote:
        lexOrgInline(line, 0, n, HighlightStyle::Italic, out);
        if (out.empty()) push(0, n, TokenKind::Comment, HighlightStyle::Italic);
        return;
      case OrgBlockMode::Example:
      default:
        push(0, n, TokenKind::String);
        return;
    }
  }

  size_t indent = 0;
  while (indent < n && isSpaceOrTab(line[indent])) ++indent;
  if (indent >= n) return;

  // 2. Org heading at column 0 (`*+` followed by space/tab).
  if (indent == 0 && line[0] == '*') {
    size_t stars = 0;
    while (stars < n && line[stars] == '*' && stars < 64) ++stars;
    if (stars > 0 && stars < n && isSpaceOrTab(line[stars])) {
      if (state.orgBlockMode == OrgBlockMode::Drawer) {
        state.orgBlockMode = OrgBlockMode::None;
      }
      const TokenKind levelTk = headingTokenForLevel(stars);
      push(0, stars, levelTk, HighlightStyle::Bold);

      size_t pos = stars;
      while (pos < n && isSpaceOrTab(line[pos])) ++pos;

      // Locate trailing `:tag1:tag2:` span so we highlight it distinctly.
      size_t contentEnd = n;
      while (contentEnd > pos && (line[contentEnd - 1] == ' ' || line[contentEnd - 1] == '\t' ||
                                  line[contentEnd - 1] == '\r')) {
        --contentEnd;
      }
      size_t tagStart = contentEnd;
      if (contentEnd > pos + 2 && line[contentEnd - 1] == ':') {
        size_t t = contentEnd;
        while (t > pos && !isSpaceOrTab(line[t - 1])) --t;
        if (t > pos && line[t] == ':' && contentEnd - t >= 3) {
          bool okTag = true;
          for (size_t k = t + 1; k + 1 < contentEnd; ++k) {
            const unsigned char uch = static_cast<unsigned char>(line[k]);
            if (line[k] != ':' && std::isalnum(uch) == 0 && line[k] != '_' &&
                line[k] != '@' && line[k] != '#' && line[k] != '%') {
              okTag = false;
              break;
            }
          }
          if (okTag) {
            tagStart = t;
          }
        }
      }

      // Optional TODO / DONE keyword.
      if (pos < tagStart) {
        size_t wEnd = pos;
        while (wEnd < tagStart && !isSpaceOrTab(line[wEnd])) ++wEnd;
        const std::string_view word = line.substr(pos, wEnd - pos);
        if (isWordIn(state.orgTodoActive, word)) {
          push(pos, wEnd - pos, TokenKind::Register, HighlightStyle::Bold);
          pos = wEnd;
          while (pos < tagStart && isSpaceOrTab(line[pos])) ++pos;
        } else if (isWordIn(state.orgTodoDone, word)) {
          push(pos, wEnd - pos, TokenKind::String, HighlightStyle::Bold);
          pos = wEnd;
          while (pos < tagStart && isSpaceOrTab(line[pos])) ++pos;
        }
      }

      // Optional priority cookie `[#A]`.
      if (pos + 4 <= tagStart && line[pos] == '[' && line[pos + 1] == '#' &&
          std::isalpha(static_cast<unsigned char>(line[pos + 2])) != 0 && line[pos + 3] == ']' &&
          (pos + 4 == tagStart || isSpaceOrTab(line[pos + 4]))) {
        push(pos, 4, TokenKind::Number, HighlightStyle::Bold);
        pos += 4;
        while (pos < tagStart && isSpaceOrTab(line[pos])) ++pos;
      }

      // Heading title text (with progress cookies `[1/3]` / `[33%]` highlighted cleanly).
      size_t segStart = pos;
      size_t cur = pos;
      while (cur < tagStart) {
        size_t ckEnd = 0;
        if (line[cur] == '[' && matchProgressCookie(line, cur, &ckEnd) && ckEnd <= tagStart) {
          if (cur > segStart) push(segStart, cur - segStart, levelTk, HighlightStyle::Bold);
          push(cur, ckEnd - cur, TokenKind::Number, HighlightStyle::Bold);
          cur = ckEnd;
          segStart = cur;
          continue;
        }
        ++cur;
      }
      if (tagStart > segStart) {
        push(segStart, tagStart - segStart, levelTk, HighlightStyle::Bold);
      }

      if (tagStart < contentEnd) {
        push(tagStart, contentEnd - tagStart, TokenKind::Preprocessor, HighlightStyle::Italic);
      }
      return;
    }
  }

  // 3. Inside a drawer (`:PROPERTIES:` ... `:END:`, `:LOGBOOK:` ... `:END:`).
  if (state.orgBlockMode == OrgBlockMode::Drawer) {
    if (isOrgDrawerEnd(line)) {
      push(indent, n - indent, TokenKind::Preprocessor, HighlightStyle::Bold);
      state.orgBlockMode = OrgBlockMode::None;
      return;
    }
    if (line[indent] == ':') {
      const size_t closeColon = line.find(':', indent + 1);
      if (closeColon != std::string_view::npos && closeColon > indent + 1) {
        push(indent, closeColon - indent + 1, TokenKind::Type, HighlightStyle::Bold);
        size_t valPos = closeColon + 1;
        while (valPos < n && isSpaceOrTab(line[valPos])) ++valPos;
        if (valPos < n) {
          push(valPos, n - valPos, TokenKind::String);
        }
        return;
      }
    }
    lexOrgInline(line, indent, n, HighlightStyle::None, out);
    return;
  }

  // 4. Drawer opener (`:PROPERTIES:`, `:LOGBOOK:`, `:NAME:`)
  if (parseOrgDrawerBegin(line)) {
    push(indent, n - indent, TokenKind::Preprocessor, HighlightStyle::Bold);
    state.orgBlockMode = OrgBlockMode::Drawer;
    return;
  }

  // 5. Block opener (`#+begin_src <lang>`, `#+begin_quote`, `#+begin_example`, `#+begin_comment`, `#+begin_verse`)
  {
    std::string btype;
    std::string_view args;
    if (parseOrgBlockBegin(line, &btype, &args)) {
      const size_t headerLen = 8 + btype.size();  // "#+begin_" + type
      push(indent, headerLen, TokenKind::Preprocessor, HighlightStyle::Bold);
      state.orgBlockName = btype;
      if (btype == "src") {
        state.orgBlockMode = OrgBlockMode::Src;
        size_t argPos = indent + headerLen;
        while (argPos < n && isSpaceOrTab(line[argPos])) ++argPos;
        size_t langEnd = argPos;
        while (langEnd < n && !isSpaceOrTab(line[langEnd])) ++langEnd;
        if (langEnd > argPos) {
          push(argPos, langEnd - argPos, TokenKind::Type, HighlightStyle::Bold);
          state.orgSrcSpec = resolveOrgSrcLanguageSpec(line.substr(argPos, langEnd - argPos));
          if (langEnd < n) {
            push(langEnd, n - langEnd, TokenKind::Comment);
          }
        } else {
          state.orgSrcSpec.reset();
        }
        state.orgSrcState = std::make_shared<LexerLineState>();
      } else if (btype == "comment") {
        state.orgBlockMode = OrgBlockMode::Comment;
      } else if (btype == "quote" || btype == "verse") {
        state.orgBlockMode = OrgBlockMode::Quote;
      } else {
        state.orgBlockMode = OrgBlockMode::Example;
      }
      return;
    }
  }

  // 6. Document keywords (`#+TITLE:`, `#+TODO:`, `#+TBLFM:`, etc.) vs `#` line comments
  if (line[indent] == '#') {
    if (indent + 1 < n && line[indent + 1] == '+') {
      applyTodoDirectiveToState(line, state);
      const size_t colon = line.find(':', indent + 2);
      if (colon != std::string_view::npos) {
        push(indent, colon - indent + 1, TokenKind::Preprocessor, HighlightStyle::Bold);
        size_t valPos = colon + 1;
        while (valPos < n && isSpaceOrTab(line[valPos])) ++valPos;
        if (valPos < n) {
          push(valPos, n - valPos, TokenKind::String);
        }
      } else {
        push(indent, n - indent, TokenKind::Preprocessor, HighlightStyle::Bold);
      }
      return;
    }
    if (indent + 1 == n || isSpaceOrTab(line[indent + 1])) {
      push(indent, n - indent, TokenKind::Comment, HighlightStyle::Italic);
      return;
    }
  }

  // 7. Horizontal rule (`-----`, 5 or more `-` characters)
  if (line[indent] == '-') {
    size_t dashes = 0;
    bool onlyDashes = true;
    for (size_t k = indent; k < n; ++k) {
      if (line[k] == '-') {
        ++dashes;
      } else if (!isSpaceOrTab(line[k]) && line[k] != '\r') {
        onlyDashes = false;
        break;
      }
    }
    if (onlyDashes && dashes >= 5) {
      push(indent, n - indent, TokenKind::Operator);
      return;
    }
  }

  // 8. Pipe tables (`| ... |` and `|---+---|`)
  if (line[indent] == '|') {
    if (indent + 1 < n && line[indent + 1] == '-') {
      push(indent, n - indent, TokenKind::Operator);
      return;
    }
    size_t cellStart = indent;
    for (size_t k = indent; k < n; ++k) {
      if (line[k] == '|') {
        if (k > cellStart) {
          lexOrgInline(line, cellStart, k, HighlightStyle::None, out);
        }
        push(k, 1, TokenKind::Operator);
        cellStart = k + 1;
      }
    }
    if (cellStart < n) {
      lexOrgInline(line, cellStart, n, HighlightStyle::None, out);
    }
    return;
  }

  // 9. Lists (`- `, `+ `, indented `* `, `1. `, `1) `) and checkboxes (`[ ]`, `[X]`, `[-]`)
  size_t inlineStart = indent;
  if ((line[indent] == '-' || line[indent] == '+' || (indent > 0 && line[indent] == '*')) &&
      indent + 1 < n && isSpaceOrTab(line[indent + 1])) {
    push(indent, 1, TokenKind::Operator, HighlightStyle::Bold);
    inlineStart = indent + 1;
  } else if (isAsciiDigit(line[indent])) {
    size_t d = indent;
    while (d < n && isAsciiDigit(line[d])) ++d;
    if (d < n && (line[d] == '.' || line[d] == ')') && d + 1 < n && isSpaceOrTab(line[d + 1])) {
      push(indent, d - indent + 1, TokenKind::Operator, HighlightStyle::Bold);
      inlineStart = d + 1;
    }
  }

  while (inlineStart < n && isSpaceOrTab(line[inlineStart])) ++inlineStart;
  if (inlineStart + 3 <= n && line[inlineStart] == '[' && line[inlineStart + 2] == ']' &&
      (line[inlineStart + 1] == ' ' || line[inlineStart + 1] == 'X' ||
       line[inlineStart + 1] == 'x' || line[inlineStart + 1] == '-') &&
      (inlineStart + 3 == n || isSpaceOrTab(line[inlineStart + 3]))) {
    const bool checked = (line[inlineStart + 1] == 'X' || line[inlineStart + 1] == 'x');
    push(inlineStart, 3, checked ? TokenKind::String : TokenKind::Keyword, HighlightStyle::Bold);
    inlineStart += 3;
  }

  lexOrgInline(line, inlineStart, n, HighlightStyle::None, out);
}

}  // namespace gridlock::services::editor::detail
