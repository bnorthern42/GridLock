/**
 * @file TreeSitterMakefileLexer.cpp
 * @brief Single-pass linear-time, block-state-aware syntax lexer for Makefiles / GNU Make.
 */

#include "TreeSitterLexer.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace gridlock::services::editor::detail {

namespace {

constexpr int kMaxExpansionDepth = 8;

inline bool isSpace(char c) noexcept { return c == ' ' || c == '\t'; }
inline bool isAsciiAlpha(char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
inline bool isAsciiDigit(char c) noexcept { return c >= '0' && c <= '9'; }
inline bool isIdentChar(char c) noexcept {
  return isAsciiAlpha(c) || isAsciiDigit(c) || c == '_' || c == '-';
}

template <size_t N>
bool inSortedArray(const std::array<std::string_view, N>& arr, std::string_view key) noexcept {
  return std::binary_search(arr.begin(), arr.end(), key);
}

// Sorted alphabetically for binary search.
constexpr std::array<std::string_view, 18> kMakeDirectives = {
    "-include", "define",   "else",     "endef",   "endif",   "export",
    "ifdef",    "ifeq",     "ifndef",   "ifneq",   "include", "load",
    "override", "private",  "sinclude", "undefine","unexport","vpath",
};

constexpr std::array<std::string_view, 17> kMakeSpecialTargets = {
    ".DEFAULT",           ".DELETE_ON_ERROR", ".EXPORT_ALL_VARIABLES",
    ".IGNORE",            ".INTERMEDIATE",    ".LOW_RESOLUTION_TIME",
    ".NOTINTERMEDIATE",   ".NOTPARALLEL",     ".ONESHELL",
    ".PHONY",             ".POSIX",           ".PRECIOUS",
    ".SECONDARY",         ".SECONDEXPANSION", ".SILENT",
    ".SUFFIXES",          ".WAIT",
};

constexpr std::array<std::string_view, 39> kMakeBuiltinFunctions = {
    "abspath",    "addprefix",  "addsuffix", "and",        "basename",  "call",
    "dir",        "error",      "eval",      "file",       "filter",    "filter-out",
    "findstring", "firstword",  "flavor",    "foreach",    "guile",     "if",
    "info",       "intcmp",     "join",      "lastword",   "let",       "notdir",
    "or",         "origin",     "patsubst",  "realpath",   "shell",     "sort",
    "strip",      "subst",      "suffix",    "value",      "warning",   "wildcard",
    "word",       "wordlist",   "words",
};

bool isAutoVarChar(char c) noexcept {
  return c == '@' || c == '<' || c == '^' || c == '+' || c == '?' || c == '*' || c == '|' ||
         c == '%';
}

bool isAutoVarDF(std::string_view inner) noexcept {
  if (inner.size() != 2) return false;
  return isAutoVarChar(inner[0]) && (inner[1] == 'D' || inner[1] == 'F');
}

bool isConditionalDirective(std::string_view w) noexcept {
  return w == "ifeq" || w == "ifneq" || w == "ifdef" || w == "ifndef" || w == "else" ||
         w == "endif";
}

bool isAssignModifier(std::string_view w) noexcept {
  return w == "export" || w == "override" || w == "private";
}

bool hasOddTrailingBackslashes(std::string_view s) noexcept {
  size_t count = 0;
  size_t i = s.size();
  while (i > 0 && s[i - 1] == '\\') {
    ++count;
    --i;
  }
  return (count % 2) == 1;
}

// Finds the first unescaped `#` on a Make (non-recipe) line, honoring `\#` vs `\\#`.
size_t findMakeCommentStart(std::string_view line) noexcept {
  size_t i = 0;
  while (i < line.size()) {
    if (line[i] == '#') {
      size_t bs = 0;
      size_t k = i;
      while (k > 0 && line[k - 1] == '\\') {
        ++bs;
        --k;
      }
      if ((bs % 2) == 0) return i;
    }
    ++i;
  }
  return line.size();
}

struct TopLevelOp {
  size_t pos = std::string_view::npos;
  size_t len = 0;
  bool isAssign = false;
};

// Scans `[start, end)` at paren/brace depth 0 for the first Make assignment or rule colon.
TopLevelOp findFirstTopLevelOp(std::string_view line, size_t start, size_t end) noexcept {
  int parenDepth = 0;
  int braceDepth = 0;
  size_t i = start;
  while (i < end) {
    const char c = line[i];
    if (c == '\\' && i + 1 < end) {
      i += 2;
      continue;
    }
    if (c == '$' && i + 1 < end) {
      if (line[i + 1] == '(') {
        ++parenDepth;
        i += 2;
        continue;
      }
      if (line[i + 1] == '{') {
        ++braceDepth;
        i += 2;
        continue;
      }
      i += 2;
      continue;
    }
    if (parenDepth > 0) {
      if (c == '(') ++parenDepth;
      else if (c == ')') --parenDepth;
      ++i;
      continue;
    }
    if (braceDepth > 0) {
      if (c == '{') ++braceDepth;
      else if (c == '}') --braceDepth;
      ++i;
      continue;
    }

    // At depth 0: check assignment operators first (longest match first).
    if (c == ':' && i + 3 < end && line[i + 1] == ':' && line[i + 2] == ':' && line[i + 3] == '=') {
      return TopLevelOp{i, 4, true};
    }
    if (c == ':' && i + 2 < end && line[i + 1] == ':' && line[i + 2] == '=') {
      return TopLevelOp{i, 3, true};
    }
    if ((c == ':' || c == '?' || c == '+' || c == '!') && i + 1 < end && line[i + 1] == '=') {
      return TopLevelOp{i, 2, true};
    }
    if (c == '=') {
      return TopLevelOp{i, 1, true};
    }
    // Grouped target `&:`
    if (c == '&' && i + 1 < end && line[i + 1] == ':') {
      return TopLevelOp{i, 2, false};
    }
    // Double-colon `::` or single-colon `:` rule (already ruled out `:=`, `::=`, `:::=`)
    if (c == ':') {
      if (i + 1 < end && line[i + 1] == ':') return TopLevelOp{i, 2, false};
      return TopLevelOp{i, 1, false};
    }
    ++i;
  }
  return {};
}

class MakefileLineScanner {
 public:
  MakefileLineScanner(std::string_view line, size_t lineIdx, LexerLineState& state,
                      std::vector<HighlightSpan>& out)
      : m_line(line), m_lineIdx(lineIdx), m_state(state), m_out(out) {}

  void run() {
    if (m_line.empty()) {
      m_state.makeContinuation = false;
      m_state.makeContinuationRecipe = false;
      return;
    }

    // 1. Line 0 shebang (`#!/usr/bin/make -f`, `#!/usr/bin/env -S make -f`)
    if (m_lineIdx == 0 && m_line.size() >= 2 && m_line[0] == '#' && m_line[1] == '!') {
      pushSpan(0, m_line.size(), TokenKind::Preprocessor);
      m_state.makeContinuation = false;
      m_state.makeContinuationRecipe = false;
      return;
    }

    // 2. Active `define` ... `endef` block
    if (m_state.makeInDefine) {
      scanDefineBodyLine();
      return;
    }

    // 3. Continuation of a non-recipe Make line (e.g. multi-line variable value or prerequisites)
    if (m_state.makeContinuation && !m_state.makeContinuationRecipe) {
      const size_t commentPos = findMakeCommentStart(m_line);
      scanValueRange(0, commentPos, 0);
      if (commentPos < m_line.size()) pushSpan(commentPos, m_line.size() - commentPos, TokenKind::Comment);
      const bool cont = (commentPos == m_line.size()) && hasOddTrailingBackslashes(m_line);
      m_state.makeContinuation = cont;
      m_state.makeContinuationRecipe = false;
      return;
    }

    // 4. Recipe line (literal leading TAB, or continued recipe via trailing `\`)
    if ((m_state.makeContinuation && m_state.makeContinuationRecipe) || m_line[0] == '\t') {
      const bool continued = (m_state.makeContinuation && m_state.makeContinuationRecipe);
      // Allow top-level `endef` or conditionals only if not continued; standard TAB lines are recipes.
      scanRecipeLine(0, m_line.size(), !continued);
      const bool cont = hasOddTrailingBackslashes(m_line);
      m_state.makeContinuation = cont;
      m_state.makeContinuationRecipe = cont;
      return;
    }

    // 5. Regular Make line: split unescaped comment first.
    const size_t commentPos = findMakeCommentStart(m_line);
    const size_t codeEnd = commentPos;
    size_t i = skipSpaces(0, codeEnd);

    if (i < codeEnd) {
      scanMakeStatement(i, codeEnd);
    }

    if (commentPos < m_line.size()) {
      pushSpan(commentPos, m_line.size() - commentPos, TokenKind::Comment);
      m_state.makeContinuation = false;
      m_state.makeContinuationRecipe = false;
    } else {
      const bool cont = hasOddTrailingBackslashes(m_line);
      if (cont && !m_line.empty()) pushSpan(m_line.size() - 1, 1, TokenKind::Operator);
      m_state.makeContinuation = cont;
      m_state.makeContinuationRecipe = false;
    }
  }

 private:
  void pushSpan(size_t start, size_t len, TokenKind kind) {
    if (len == 0 || start >= m_line.size()) return;
    if (start + len > m_line.size()) len = m_line.size() - start;
    if (kind == TokenKind::String && !m_out.empty() && m_out.back().kind == TokenKind::String &&
        m_out.back().style_flags == HighlightStyle::None &&
        m_out.back().byte_start + m_out.back().byte_len == start) {
      m_out.back().byte_len += len;
      return;
    }
    m_out.push_back(HighlightSpan{start, len, kind, HighlightStyle::None});
  }

  size_t skipSpaces(size_t i, size_t end) const noexcept {
    while (i < end && isSpace(m_line[i])) ++i;
    return i;
  }

  size_t readWordEnd(size_t i, size_t end) const noexcept {
    while (i < end && !isSpace(m_line[i]) && m_line[i] != ':' && m_line[i] != '=' &&
           m_line[i] != '(' && m_line[i] != ')' && m_line[i] != ';' && m_line[i] != '|') {
      ++i;
    }
    return i;
  }

  void scanDefineBodyLine() {
    const size_t commentPos = findMakeCommentStart(m_line);
    const size_t i = skipSpaces(0, commentPos);
    const size_t wEnd = readWordEnd(i, commentPos);
    const std::string_view firstWord = m_line.substr(i, wEnd - i);
    if (firstWord == "endef" && skipSpaces(wEnd, commentPos) == commentPos) {
      pushSpan(i, wEnd - i, TokenKind::Keyword);
      if (commentPos < m_line.size()) {
        pushSpan(commentPos, m_line.size() - commentPos, TokenKind::Comment);
      }
      m_state.makeInDefine = false;
      m_state.makeContinuation = false;
      m_state.makeContinuationRecipe = false;
      return;
    }
    // Highlight Make expansions and comments inside `define` body without classifying rules/assigns.
    scanValueRange(0, commentPos, 0);
    if (commentPos < m_line.size()) {
      pushSpan(commentPos, m_line.size() - commentPos, TokenKind::Comment);
    }
  }

  void scanMakeStatement(size_t start, size_t end) {
    // Check leading directives & conditionals.
    size_t i = start;
    const size_t wEnd = readWordEnd(i, end);
    const std::string_view firstWord = m_line.substr(i, wEnd - i);

    if (inSortedArray(kMakeDirectives, firstWord)) {
      if (isAssignModifier(firstWord)) {
        // Consume chained modifiers (`override export VAR := val` or `override define FOO`).
        size_t cur = i;
        while (cur < end) {
          const size_t we = readWordEnd(cur, end);
          const std::string_view w = m_line.substr(cur, we - cur);
          if (isAssignModifier(w)) {
            pushSpan(cur, we - cur, TokenKind::Keyword);
            cur = skipSpaces(we, end);
            continue;
          }
          if (w == "define") {
            pushSpan(cur, we - cur, TokenKind::Keyword);
            scanDefineHeader(skipSpaces(we, end), end);
            return;
          }
          break;
        }
        m_state.makeInRule = false;
        const TopLevelOp op = findFirstTopLevelOp(m_line, cur, end);
        if (op.pos != std::string_view::npos && op.isAssign) {
          scanAssignment(cur, op, end);
        } else {
          scanVariableNamesOrValues(cur, end);
        }
        return;
      }

      pushSpan(i, wEnd - i, TokenKind::Keyword);
      size_t rest = skipSpaces(wEnd, end);

      if (firstWord == "define") {
        scanDefineHeader(rest, end);
        return;
      }
      if (firstWord == "endef") {
        m_state.makeInDefine = false;
        return;
      }
      if (firstWord == "undefine" || firstWord == "unexport") {
        m_state.makeInRule = false;
        scanVariableNamesOrValues(rest, end);
        return;
      }
      if (firstWord == "else") {
        const size_t nextEnd = readWordEnd(rest, end);
        const std::string_view nextWord = m_line.substr(rest, nextEnd - rest);
        if (isConditionalDirective(nextWord) && nextWord != "else" && nextWord != "endif") {
          pushSpan(rest, nextEnd - rest, TokenKind::Keyword);
          rest = skipSpaces(nextEnd, end);
        }
        scanValueRange(rest, end, 0);
        return;
      }
      if (isConditionalDirective(firstWord)) {
        // Preserve `makeInRule` across conditionals that may bracket recipe lines.
        scanValueRange(rest, end, 0);
        return;
      }
      // `include`, `-include`, `sinclude`, `vpath`, `load`
      m_state.makeInRule = false;
      scanValueRange(rest, end, 0);
      return;
    }

    // Non-directive line: distinguish assignment vs rule at paren/brace depth 0.
    const TopLevelOp op = findFirstTopLevelOp(m_line, start, end);
    if (op.pos == std::string_view::npos) {
      scanValueRange(start, end, 0);
      return;
    }

    if (op.isAssign) {
      m_state.makeInRule = false;
      scanAssignment(start, op, end);
      return;
    }

    // Rule line (or target-specific variable assignment)
    scanRuleLine(start, op, end);
  }

  void scanDefineHeader(size_t start, size_t end) {
    m_state.makeInDefine = true;
    m_state.makeInRule = false;
    const TopLevelOp op = findFirstTopLevelOp(m_line, start, end);
    if (op.pos != std::string_view::npos && op.isAssign) {
      scanLhsVariableName(start, op.pos);
      pushSpan(op.pos, op.len, TokenKind::Operator);
      scanValueRange(op.pos + op.len, end, 0);
    } else {
      scanLhsVariableName(start, end);
    }
  }

  void scanLhsVariableName(size_t start, size_t end) {
    size_t s = skipSpaces(start, end);
    size_t e = end;
    while (e > s && isSpace(m_line[e - 1])) --e;
    if (s >= e) return;
    size_t i = s;
    size_t segStart = s;
    while (i < e) {
      if (m_line[i] == '$') {
        if (i > segStart) pushSpan(segStart, i - segStart, TokenKind::Register);
        i = scanDollar(i, e, 0);
        segStart = i;
        continue;
      }
      ++i;
    }
    if (e > segStart) pushSpan(segStart, e - segStart, TokenKind::Register);
  }

  void scanAssignment(size_t start, const TopLevelOp& op, size_t end) {
    scanLhsVariableName(start, op.pos);
    pushSpan(op.pos, op.len, TokenKind::Operator);
    scanValueRange(op.pos + op.len, end, 0);
  }

  void scanVariableNamesOrValues(size_t start, size_t end) {
    size_t i = start;
    while (i < end) {
      i = skipSpaces(i, end);
      if (i >= end) break;
      if (m_line[i] == '$') {
        i = scanDollar(i, end, 0);
        continue;
      }
      const size_t s = i;
      while (i < end && !isSpace(m_line[i]) && m_line[i] != '$') ++i;
      pushSpan(s, i - s, TokenKind::Register);
    }
  }

  void scanTargetSlice(size_t start, size_t end) {
    size_t i = start;
    while (i < end) {
      i = skipSpaces(i, end);
      if (i >= end) break;
      if (m_line[i] == '$') {
        i = scanDollar(i, end, 0);
        continue;
      }
      const size_t wordStart = i;
      while (i < end && !isSpace(m_line[i]) && m_line[i] != '$') ++i;
      const std::string_view tok = m_line.substr(wordStart, i - wordStart);
      if (inSortedArray(kMakeSpecialTargets, tok)) {
        pushSpan(wordStart, tok.size(), TokenKind::Preprocessor);
        continue;
      }
      // Split `%` pattern wildcard out as Operator while keeping stem as Function.
      size_t seg = wordStart;
      for (size_t k = wordStart; k < i; ++k) {
        if (m_line[k] == '%') {
          if (k > seg) pushSpan(seg, k - seg, TokenKind::Function);
          pushSpan(k, 1, TokenKind::Operator);
          seg = k + 1;
        }
      }
      if (i > seg) pushSpan(seg, i - seg, TokenKind::Function);
    }
  }

  void scanRuleLine(size_t start, const TopLevelOp& colonOp, size_t end) {
    scanTargetSlice(start, colonOp.pos);
    pushSpan(colonOp.pos, colonOp.len, TokenKind::Operator);

    size_t rhsStart = skipSpaces(colonOp.pos + colonOp.len, end);
    if (rhsStart >= end) {
      m_state.makeInRule = true;
      return;
    }

    // Check for inline recipe separator `;` at depth 0.
    size_t semiPos = findTopLevelSemicolon(rhsStart, end);
    const size_t prereqEnd = semiPos;

    // Check for target-specific variable assignment (`target: [export|override|private] VAR += val`)
    size_t probe = rhsStart;
    size_t firstModEnd = probe;
    while (probe < prereqEnd) {
      const size_t we = readWordEnd(probe, prereqEnd);
      const std::string_view w = m_line.substr(probe, we - probe);
      if (isAssignModifier(w)) {
        firstModEnd = skipSpaces(we, prereqEnd);
        probe = firstModEnd;
        continue;
      }
      break;
    }
    const TopLevelOp rhsOp = findFirstTopLevelOp(m_line, probe, prereqEnd);
    if (rhsOp.pos != std::string_view::npos && rhsOp.isAssign) {
      // Target-specific variable assignment: highlight modifiers, var, op, value.
      size_t cur = rhsStart;
      while (cur < firstModEnd) {
        const size_t we = readWordEnd(cur, firstModEnd);
        if (we > cur) pushSpan(cur, we - cur, TokenKind::Keyword);
        cur = skipSpaces(we, firstModEnd);
      }
      scanAssignment(probe, rhsOp, prereqEnd);
      m_state.makeInRule = false;
      return;
    }

    // Static pattern rule (`$(OBJS): %.o: %.c`)
    if (rhsOp.pos != std::string_view::npos && !rhsOp.isAssign) {
      scanTargetSlice(rhsStart, rhsOp.pos);
      pushSpan(rhsOp.pos, rhsOp.len, TokenKind::Operator);
      scanPrerequisites(rhsOp.pos + rhsOp.len, prereqEnd);
    } else {
      scanPrerequisites(rhsStart, prereqEnd);
    }

    if (semiPos < end) {
      pushSpan(semiPos, 1, TokenKind::Operator);
      scanRecipeLine(semiPos + 1, end, /*allowPrefixes=*/true);
    }
    m_state.makeInRule = true;
  }

  size_t findTopLevelSemicolon(size_t start, size_t end) const noexcept {
    int pDepth = 0;
    int bDepth = 0;
    for (size_t i = start; i < end; ++i) {
      const char c = m_line[i];
      if (c == '\\' && i + 1 < end) {
        ++i;
        continue;
      }
      if (c == '$' && i + 1 < end) {
        if (m_line[i + 1] == '(') { ++pDepth; ++i; continue; }
        if (m_line[i + 1] == '{') { ++bDepth; ++i; continue; }
        ++i;
        continue;
      }
      if (pDepth > 0) {
        if (c == '(') ++pDepth;
        else if (c == ')') --pDepth;
        continue;
      }
      if (bDepth > 0) {
        if (c == '{') ++bDepth;
        else if (c == '}') --bDepth;
        continue;
      }
      if (c == ';') return i;
    }
    return end;
  }

  void scanPrerequisites(size_t start, size_t end) {
    size_t i = start;
    while (i < end) {
      const char c = m_line[i];
      if (c == '\\' && i + 1 < end) {
        i += 2;
        continue;
      }
      if (c == '$') {
        i = scanDollar(i, end, 0);
        continue;
      }
      if (c == '|' || c == '%') {
        pushSpan(i, 1, TokenKind::Operator);
        ++i;
        continue;
      }
      ++i;
    }
  }

  void scanValueRange(size_t start, size_t end, int depth) {
    size_t i = start;
    while (i < end) {
      const char c = m_line[i];
      if (c == '\\' && i + 1 < end) {
        i += 2;
        continue;
      }
      if (c == '$') {
        i = scanDollar(i, end, depth);
        continue;
      }
      if (c == '"' || c == '\'') {
        i = scanQuotedString(i, end, c, depth);
        continue;
      }
      if (depth > 0 && c == ',') {
        pushSpan(i, 1, TokenKind::Operator);
        ++i;
        continue;
      }
      ++i;
    }
  }

  void scanRecipeLine(size_t start, size_t end, bool allowPrefixes) {
    size_t i = skipSpaces(start, end);
    if (allowPrefixes) {
      while (i < end && (m_line[i] == '@' || m_line[i] == '-' || m_line[i] == '+')) {
        pushSpan(i, 1, TokenKind::Preprocessor);
        ++i;
        i = skipSpaces(i, end);
      }
    }

    bool atWordStart = true;
    while (i < end) {
      const char c = m_line[i];
      if (isSpace(c)) {
        atWordStart = true;
        ++i;
        continue;
      }
      if (c == '\\' && i + 1 < end) {
        atWordStart = false;
        i += 2;
        continue;
      }
      if (c == '#' && atWordStart) {
        pushSpan(i, end - i, TokenKind::Comment);
        return;
      }
      if (c == '$') {
        atWordStart = false;
        i = scanDollar(i, end, 0);
        continue;
      }
      if (c == '"' || c == '\'') {
        atWordStart = false;
        i = scanQuotedString(i, end, c, 0);
        continue;
      }
      if (c == ';' || c == '|' || c == '&' || c == '(' || c == ')') {
        atWordStart = true;
        ++i;
        continue;
      }
      atWordStart = false;
      ++i;
    }
    if (hasOddTrailingBackslashes(m_line.substr(start, end - start)) && end > start) {
      pushSpan(end - 1, 1, TokenKind::Operator);
    }
  }

  size_t scanQuotedString(size_t start, size_t end, char quote, int depth) {
    pushSpan(start, 1, TokenKind::String);
    size_t i = start + 1;
    size_t segStart = i;
    while (i < end) {
      const char c = m_line[i];
      if (quote == '"' && c == '\\' && i + 1 < end) {
        i += 2;
        continue;
      }
      if (c == '$') {
        if (i > segStart) pushSpan(segStart, i - segStart, TokenKind::String);
        i = scanDollar(i, end, depth);
        segStart = i;
        continue;
      }
      if (c == quote) {
        if (i + 1 > segStart) pushSpan(segStart, (i + 1) - segStart, TokenKind::String);
        return i + 1;
      }
      ++i;
    }
    if (end > segStart) pushSpan(segStart, end - segStart, TokenKind::String);
    return end;
  }

  size_t scanDollar(size_t i, size_t end, int depth) {
    if (i + 1 >= end) return i + 1;
    const char next = m_line[i + 1];

    // Escaped literal `$$` -> Preprocessor (escape, NOT Register variable!)
    if (next == '$') {
      pushSpan(i, 2, TokenKind::Preprocessor);
      return i + 2;
    }

    // Parenthesized / braced expansion `$(...)` or `${...}`
    if ((next == '(' || next == '{') && depth < kMaxExpansionDepth) {
      const char openCh = next;
      const char closeCh = (openCh == '(') ? ')' : '}';
      size_t j = i + 2;
      int nest = 1;
      bool hasNestedDollar = false;
      while (j < end && nest > 0) {
        const char ch = m_line[j];
        if (ch == '$') hasNestedDollar = true;
        if (ch == openCh) ++nest;
        else if (ch == closeCh) {
          --nest;
          if (nest == 0) break;
        }
        ++j;
      }
      const size_t bodyStart = i + 2;
      const size_t bodyEnd = j;
      const size_t afterClose = (j < end) ? (j + 1) : end;
      const std::string_view body = m_line.substr(bodyStart, bodyEnd - bodyStart);

      // Automatic variable D/F form (`$(@D)`, `$(<F)`, etc.)
      if (isAutoVarDF(body)) {
        pushSpan(i, afterClose - i, TokenKind::Register);
        return afterClose;
      }

      // Built-in GNU Make function call (`$(wildcard *.c)`, `$(shell ...)`, etc.)
      size_t fnEnd = bodyStart;
      while (fnEnd < bodyEnd && isIdentChar(m_line[fnEnd])) ++fnEnd;
      const std::string_view fnName = m_line.substr(bodyStart, fnEnd - bodyStart);
      const bool fnTerminated = (fnEnd == bodyEnd) || isSpace(m_line[fnEnd]);
      if (!fnName.empty() && fnTerminated && inSortedArray(kMakeBuiltinFunctions, fnName)) {
        pushSpan(i, 2, TokenKind::Preprocessor);
        pushSpan(bodyStart, fnName.size(), TokenKind::Function);
        scanValueRange(fnEnd, bodyEnd, depth + 1);
        if (j < end) pushSpan(j, 1, TokenKind::Preprocessor);
        return afterClose;
      }

      // Variable reference `$(VAR)` or `${VAR}`
      if (!hasNestedDollar) {
        pushSpan(i, afterClose - i, TokenKind::Register);
      } else {
        pushSpan(i, 2, TokenKind::Register);
        size_t k = bodyStart;
        size_t seg = bodyStart;
        while (k < bodyEnd) {
          if (m_line[k] == '$') {
            if (k > seg) pushSpan(seg, k - seg, TokenKind::Register);
            k = scanDollar(k, bodyEnd, depth + 1);
            seg = k;
            continue;
          }
          ++k;
        }
        if (bodyEnd > seg) pushSpan(seg, bodyEnd - seg, TokenKind::Register);
        if (j < end) pushSpan(j, 1, TokenKind::Register);
      }
      return afterClose;
    }

    // Automatic single-character variables (`$@`, `$<`, `$^`, `$+`, `$?`, `$*`, `$|`, `$%`)
    if (isAutoVarChar(next)) {
      pushSpan(i, 2, TokenKind::Register);
      return i + 2;
    }

    // Single-character Make variable (`$V`)
    if (isAsciiAlpha(next) || isAsciiDigit(next) || next == '_') {
      pushSpan(i, 2, TokenKind::Register);
      return i + 2;
    }

    return i + 1;
  }

  std::string_view m_line;
  size_t m_lineIdx = 0;
  LexerLineState& m_state;
  std::vector<HighlightSpan>& m_out;
};

}  // namespace

void lex_makefile_line(std::string_view line,
                       size_t line_idx,
                       LexerLineState& state,
                       std::vector<HighlightSpan>& out) {
  MakefileLineScanner(line, line_idx, state, out).run();
}

}  // namespace gridlock::services::editor::detail
