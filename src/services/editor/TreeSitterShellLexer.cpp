/**
 * @file TreeSitterShellLexer.cpp
 * @brief Single-pass linear-time syntax lexers for POSIX/Bash/Zsh/Ksh/Dash, Fish, and Csh/Tcsh.
 */

#include "TreeSitterLexer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>

namespace gridlock::services::editor::detail {

namespace {

enum class ShellDialect : uint8_t { Posix = 0, Fish = 1, Csh = 2 };

constexpr size_t kMaxHeredocDelimLen = 64;
constexpr int kMaxSubshellDepth = 8;

inline bool isAsciiAlpha(char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
inline bool isAsciiDigit(char c) noexcept { return c >= '0' && c <= '9'; }
inline bool isHexDigit(char c) noexcept {
  return isAsciiDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
inline bool isIdentStart(char c) noexcept { return isAsciiAlpha(c) || c == '_'; }
inline bool isIdentChar(char c) noexcept { return isAsciiAlpha(c) || isAsciiDigit(c) || c == '_'; }
inline bool isWordBreakChar(char c) noexcept {
  return std::string_view(" \t\r\n;&|(){}<>'\"`$").find(c) != std::string_view::npos;
}

template <size_t N>
bool inSortedArray(const std::array<std::string_view, N>& arr, std::string_view key) noexcept {
  return std::binary_search(arr.begin(), arr.end(), key);
}

constexpr std::array<std::string_view, 19> kPosixKeywords = {
    "[[", "]]", "case", "coproc", "do", "done", "elif", "else", "esac", "fi",
    "for", "function", "if", "in", "select", "then", "time", "until", "while",
};

constexpr std::array<std::string_view, 66> kPosixBuiltins = {
    "alias", "autoload", "bg", "bind", "break", "builtin", "caller", "cd", "command", "compgen",
    "complete", "compopt", "continue", "declare", "dirs", "disown", "echo", "emulate", "enable",
    "eval", "exec", "exit", "export", "false", "fc", "fg", "getopts", "hash", "help", "history",
    "jobs", "kill", "let", "local", "logout", "mapfile", "popd", "print", "printf", "pushd", "pwd",
    "read", "readarray", "readonly", "return", "set", "setopt", "shift", "shopt", "source",
    "suspend", "test", "times", "trap", "true", "type", "typeset", "ulimit", "umask", "unalias",
    "unset", "unsetopt", "wait", "whence", "zmodload", "zstyle",
};

constexpr std::array<std::string_view, 16> kFishKeywords = {
    "and", "begin", "break", "case", "continue", "else", "end", "for",
    "function", "if", "in", "not", "or", "return", "switch", "while",
};

constexpr std::array<std::string_view, 46> kFishBuiltins = {
    "abbr", "alias", "argparse", "bg", "bind", "block", "breakpoint", "builtin", "cd", "command",
    "commandline", "complete", "contains", "count", "disown", "echo", "emit", "eval", "exec",
    "exit", "false", "fg", "fish_add_path", "fish_config", "functions", "history", "jobs", "math",
    "path", "printf", "pwd", "random", "read", "realpath", "set", "set_color", "source", "status",
    "string", "test", "time", "true", "type", "ulimit", "umask", "wait",
};

constexpr std::array<std::string_view, 18> kCshKeywords = {
    "break", "breaksw", "case", "continue", "default", "else", "end", "endif", "endsw",
    "foreach", "goto", "if", "onintr", "repeat", "shift", "switch", "then", "while",
};

constexpr std::array<std::string_view, 56> kCshBuiltins = {
    "alias", "alloc", "bg", "bindkey", "builtins", "bye", "cd", "chdir", "complete", "dirs",
    "echo", "echotc", "eval", "exec", "exit", "fg", "filetest", "glob", "hashstat", "history",
    "hup", "jobs", "kill", "limit", "log", "login", "logout", "ls-F", "nice", "nohup", "notify",
    "popd", "printenv", "pushd", "rehash", "sched", "set", "setenv", "settc", "setty", "source",
    "stop", "suspend", "telltc", "time", "umask", "unalias", "uncomplete", "unhash", "unlimit",
    "unset", "unsetenv", "wait", "watchlog", "where", "which",
};

bool isKeyword(ShellDialect dialect, std::string_view w) noexcept {
  if (dialect == ShellDialect::Posix) return inSortedArray(kPosixKeywords, w);
  if (dialect == ShellDialect::Fish) return inSortedArray(kFishKeywords, w);
  return inSortedArray(kCshKeywords, w);
}

bool isBuiltin(ShellDialect dialect, std::string_view w) noexcept {
  if (dialect == ShellDialect::Posix) return inSortedArray(kPosixBuiltins, w);
  if (dialect == ShellDialect::Fish) return inSortedArray(kFishBuiltins, w);
  return inSortedArray(kCshBuiltins, w);
}

class ShellLineScanner {
 public:
  ShellLineScanner(ShellDialect dialect, std::string_view line, size_t lineIdx,
                   LexerLineState& state, std::vector<HighlightSpan>& out)
      : m_dialect(dialect), m_line(line), m_lineIdx(lineIdx), m_state(state), m_out(out) {}

  void run() {
    if (m_line.empty()) return;

    // 1. Line 0 shebang (`#!...`)
    if (m_lineIdx == 0 && m_line.size() >= 2 && m_line[0] == '#' && m_line[1] == '!') {
      pushSpan(0, m_line.size(), TokenKind::Preprocessor);
      return;
    }

    // 2. Active heredoc body continuation (POSIX and Csh only)
    if (m_state.shellInHeredoc) {
      scanHeredocLine();
      return;
    }

    // 3. Active multi-line quote continuation
    size_t i = 0;
    if (m_state.shellQuote != ShellQuoteMode::None) {
      i = continueMultilineQuote();
      if (i >= m_line.size()) return;
    }

    // 4. Normal single-pass scan of the line
    scanRange(i, m_line.size(), 0, /*allowHeredoc=*/true);

    // 5. Activate pending heredoc for subsequent lines
    if (m_pendingHeredoc) {
      m_state.shellInHeredoc = true;
      m_state.shellHeredocStripTabs = m_pendingStripTabs;
      m_state.shellHeredocExpand = m_pendingExpand;
      m_state.shellHeredocDelim = std::move(m_pendingDelim);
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

  void scanHeredocLine() {
    size_t start = 0;
    if (m_state.shellHeredocStripTabs) {
      while (start < m_line.size() && m_line[start] == '\t') ++start;
    }
    const std::string_view trimmed = m_line.substr(start);
    if (trimmed == m_state.shellHeredocDelim) {
      pushSpan(start, trimmed.size(), TokenKind::Preprocessor);
      m_state.shellInHeredoc = false;
      m_state.shellHeredocStripTabs = false;
      m_state.shellHeredocExpand = false;
      m_state.shellHeredocDelim.clear();
      return;
    }

    if (!m_state.shellHeredocExpand) {
      pushSpan(0, m_line.size(), TokenKind::String);
      return;
    }

    // Expanding heredoc body: emit literal segments as String, highlight `$` and backticks.
    scanInterpolatedRegion(0, m_line.size(), /*stopQuote=*/'\0', 0);
  }

  size_t continueMultilineQuote() {
    const ShellQuoteMode mode = m_state.shellQuote;
    if (mode == ShellQuoteMode::Single) {
      return scanSingleQuoteBody(0, m_line.size(), /*allowEscapes=*/(m_dialect == ShellDialect::Fish),
                                 /*updateState=*/true);
    }
    if (mode == ShellQuoteMode::AnsiC) {
      return scanSingleQuoteBody(0, m_line.size(), /*allowEscapes=*/true, /*updateState=*/true);
    }
    // Double or LocaleDouble
    return scanDoubleQuoteBody(0, m_line.size(), 0, /*updateState=*/true);
  }

  size_t scanSingleQuoteBody(size_t start, size_t end, bool allowEscapes, bool updateState) {
    size_t i = start;
    while (i < end) {
      const char c = m_line[i];
      if (allowEscapes && c == '\\' && i + 1 < end) {
        i += 2;
        continue;
      }
      if (c == '\'') {
        pushSpan(start, (i + 1) - start, TokenKind::String);
        if (updateState) m_state.shellQuote = ShellQuoteMode::None;
        return i + 1;
      }
      ++i;
    }
    pushSpan(start, end - start, TokenKind::String);
    return end;
  }

  size_t scanDoubleQuoteBody(size_t start, size_t end, int depth, bool updateState) {
    const size_t pos = scanInterpolatedRegion(start, end, '"', depth);
    if (pos < end && m_line[pos] == '"') {
      pushSpan(pos, 1, TokenKind::String);
      if (updateState) m_state.shellQuote = ShellQuoteMode::None;
      return pos + 1;
    }
    return end;
  }

  // Scans inside `"..."` (stopQuote == '"') or an expanding heredoc line (stopQuote == '\0').
  // Returns index of closing stopQuote (if found) or end.
  size_t scanInterpolatedRegion(size_t start, size_t end, char stopQuote, int depth) {
    size_t i = start;
    size_t segStart = start;

    auto flushSeg = [&](size_t segEnd) {
      if (segEnd > segStart) pushSpan(segStart, segEnd - segStart, TokenKind::String);
    };

    while (i < end) {
      const char c = m_line[i];
      if (c == '\\' && i + 1 < end) {
        i += 2;
        continue;
      }
      if (stopQuote != '\0' && c == stopQuote) {
        flushSeg(i);
        return i;
      }
      if (c == '$') {
        if (const size_t next = tryScanDollar(i, end, depth, flushSeg); next > i) {
          i = next;
          segStart = i;
          continue;
        }
      }
      if (c == '`' && m_dialect != ShellDialect::Fish && depth < kMaxSubshellDepth) {
        flushSeg(i);
        i = scanBacktick(i, end, depth + 1);
        segStart = i;
        continue;
      }
      ++i;
    }
    flushSeg(end);
    return end;
  }

  template <typename FlushFn>
  size_t tryScanDollar(size_t i, size_t end, int depth, FlushFn&& flushBefore) {
    if (i + 1 >= end) return i;
    const char next = m_line[i + 1];

    // POSIX arithmetic `$((...))`
    if (m_dialect == ShellDialect::Posix && next == '(' && i + 2 < end && m_line[i + 2] == '(') {
      flushBefore(i);
      return scanArithmeticExpansion(i, end, depth);
    }

    // Command substitution `$(...)` (POSIX and Fish 3.4+)
    if ((m_dialect == ShellDialect::Posix || m_dialect == ShellDialect::Fish) && next == '(' &&
        depth < kMaxSubshellDepth) {
      flushBefore(i);
      return scanDollarParen(i, end, depth + 1);
    }

    // Parameter expansion `${...}` (POSIX and Csh)
    if (m_dialect != ShellDialect::Fish && next == '{') {
      flushBefore(i);
      return scanBracedVar(i, end);
    }

    // Fish `$$var` dereference
    if (m_dialect == ShellDialect::Fish && next == '$' && i + 2 < end &&
        isIdentStart(m_line[i + 2])) {
      flushBefore(i);
      size_t j = i + 2;
      while (j < end && isIdentChar(m_line[j])) ++j;
      pushSpan(i, j - i, TokenKind::Register);
      return j;
    }

    // Csh `$?var`, `$#var`, `$%var`, `$?0`, `$#argv`, `$<`
    if (m_dialect == ShellDialect::Csh &&
        (next == '?' || next == '#' || next == '%' || next == '<')) {
      flushBefore(i);
      size_t j = i + 2;
      if (next != '<') {
        if (j < end && isIdentStart(m_line[j])) {
          while (j < end && isIdentChar(m_line[j])) ++j;
        } else if (j < end && isAsciiDigit(m_line[j])) {
          ++j;
        }
      }
      pushSpan(i, j - i, TokenKind::Register);
      return j;
    }

    // Standard `$IDENT`
    if (isIdentStart(next)) {
      flushBefore(i);
      size_t j = i + 2;
      while (j < end && isIdentChar(m_line[j])) ++j;
      pushSpan(i, j - i, TokenKind::Register);
      return j;
    }

    // Special single-char vars (`$?`, `$!`, `$$`, `$#`, `$@`, `$*`, `$-`, `$_`, `$0..$9`)
    const bool specialPosix =
        (next == '?' || next == '!' || next == '$' || next == '#' || next == '@' ||
         next == '*' || next == '-' || next == '_' || isAsciiDigit(next));
    const bool specialCsh = (next == '$' || next == '*' || isAsciiDigit(next));
    const bool isSpecial = (m_dialect == ShellDialect::Posix) ? specialPosix
                           : (m_dialect == ShellDialect::Csh) ? specialCsh
                                                              : false;
    if (isSpecial) {
      flushBefore(i);
      pushSpan(i, 2, TokenKind::Register);
      return i + 2;
    }

    return i;
  }

  size_t scanBracedVar(size_t i, size_t end) {
    // Starts at `${`
    size_t j = i + 2;
    int braceDepth = 1;
    bool inSq = false;
    bool inDq = false;
    while (j < end && braceDepth > 0) {
      const char c = m_line[j];
      if (!inSq && c == '\\' && j + 1 < end) {
        j += 2;
        continue;
      }
      if (!inDq && c == '\'') {
        inSq = !inSq;
      } else if (!inSq && c == '"') {
        inDq = !inDq;
      } else if (!inSq && !inDq) {
        if (c == '{') ++braceDepth;
        else if (c == '}') --braceDepth;
      }
      ++j;
    }
    pushSpan(i, j - i, TokenKind::Register);
    return j;
  }

  size_t scanArithmeticExpansion(size_t i, size_t end, int depth) {
    // Starts at `$((`
    pushSpan(i, 3, TokenKind::Preprocessor);
    size_t j = i + 3;
    int parenDepth = 0;
    size_t closePos = end;
    while (j < end) {
      const char c = m_line[j];
      if (c == '(') {
        ++parenDepth;
      } else if (c == ')') {
        if (parenDepth == 0 && j + 1 < end && m_line[j + 1] == ')') {
          closePos = j;
          break;
        }
        if (parenDepth > 0) --parenDepth;
      }
      ++j;
    }

    // Highlight tokens inside `$(( ... ))`
    size_t k = i + 3;
    while (k < closePos) {
      const char c = m_line[k];
      if (c == ' ' || c == '\t') {
        ++k;
        continue;
      }
      if (c == '$') {
        const size_t next = tryScanDollar(k, closePos, depth, [](size_t) {});
        if (next > k) {
          k = next;
          continue;
        }
      }
      if (isAsciiDigit(c)) {
        const size_t s = k;
        if (c == '0' && k + 1 < closePos && (m_line[k + 1] == 'x' || m_line[k + 1] == 'X')) {
          k += 2;
          while (k < closePos && isHexDigit(m_line[k])) ++k;
        } else {
          while (k < closePos && (isAsciiDigit(m_line[k]) || m_line[k] == '_')) ++k;
        }
        pushSpan(s, k - s, TokenKind::Number);
        continue;
      }
      if (isIdentStart(c)) {
        const size_t s = k;
        while (k < closePos && isIdentChar(m_line[k])) ++k;
        pushSpan(s, k - s, TokenKind::Register);
        continue;
      }
      if (std::string_view("+-*/%<>=!&|^~?:").find(c) != std::string_view::npos) {
        pushSpan(k, 1, TokenKind::Operator);
      }
      ++k;
    }

    if (closePos < end) {
      pushSpan(closePos, 2, TokenKind::Preprocessor);
      return closePos + 2;
    }
    return end;
  }

  size_t findMatchingParen(size_t openBodyStart, size_t end) const {
    size_t j = openBodyStart;
    int depth = 1;
    bool inSq = false;
    bool inDq = false;
    while (j < end && depth > 0) {
      const char c = m_line[j];
      if (!inSq && c == '\\' && j + 1 < end) {
        j += 2;
        continue;
      }
      if (inSq && m_dialect == ShellDialect::Fish && c == '\\' && j + 1 < end) {
        j += 2;
        continue;
      }
      if (!inDq && c == '\'') {
        inSq = !inSq;
      } else if (!inSq && c == '"') {
        inDq = !inDq;
      } else if (!inSq && !inDq) {
        if (c == '(') ++depth;
        else if (c == ')') {
          --depth;
          if (depth == 0) return j;
        }
      }
      ++j;
    }
    return end;
  }

  size_t scanDollarParen(size_t i, size_t end, int depth) {
    // Starts at `$(`
    pushSpan(i, 2, TokenKind::Preprocessor);
    const size_t closePos = findMatchingParen(i + 2, end);
    scanRange(i + 2, closePos, depth, /*allowHeredoc=*/false);
    if (closePos < end) {
      pushSpan(closePos, 1, TokenKind::Preprocessor);
      return closePos + 1;
    }
    return end;
  }

  size_t scanBacktick(size_t i, size_t end, int depth) {
    pushSpan(i, 1, TokenKind::Preprocessor);
    size_t j = i + 1;
    size_t closePos = end;
    while (j < end) {
      if (m_line[j] == '\\' && j + 1 < end) {
        j += 2;
        continue;
      }
      if (m_line[j] == '`') {
        closePos = j;
        break;
      }
      ++j;
    }
    scanRange(i + 1, closePos, depth, /*allowHeredoc=*/false);
    if (closePos < end) {
      pushSpan(closePos, 1, TokenKind::Preprocessor);
      return closePos + 1;
    }
    return end;
  }

  size_t scanHeredocStart(size_t i, size_t end) {
    // Called when m_line[i..i+2) == "<<" and not "<<<" / "<<=".
    bool stripTabs = false;
    size_t opLen = 2;
    if (m_dialect == ShellDialect::Posix && i + 2 < end && m_line[i + 2] == '-') {
      stripTabs = true;
      opLen = 3;
    }
    pushSpan(i, opLen, TokenKind::Operator);
    size_t j = i + opLen;
    while (j < end && (m_line[j] == ' ' || m_line[j] == '\t')) ++j;
    if (j >= end) return j;

    std::string delim;
    bool quoted = false;
    const size_t delimStart = j;

    if (m_line[j] == '\'' || m_line[j] == '"') {
      const char q = m_line[j];
      quoted = true;
      ++j;
      while (j < end && m_line[j] != q) {
        if (delim.size() < kMaxHeredocDelimLen + 1) delim.push_back(m_line[j]);
        ++j;
      }
      if (j < end && m_line[j] == q) ++j;
      pushSpan(delimStart, j - delimStart, TokenKind::String);
    } else {
      while (j < end && !isWordBreakChar(m_line[j])) {
        if (m_line[j] == '\\' && j + 1 < end) {
          quoted = true;
          ++j;
          if (delim.size() < kMaxHeredocDelimLen + 1) delim.push_back(m_line[j]);
          ++j;
          continue;
        }
        if (delim.size() < kMaxHeredocDelimLen + 1) delim.push_back(m_line[j]);
        ++j;
      }
      pushSpan(delimStart, j - delimStart, TokenKind::Preprocessor);
    }

    if (!m_pendingHeredoc && !delim.empty() && delim.size() <= kMaxHeredocDelimLen) {
      m_pendingHeredoc = true;
      m_pendingStripTabs = stripTabs;
      m_pendingExpand = !quoted;
      m_pendingDelim = std::move(delim);
    }
    return j;
  }

  void scanRange(size_t start, size_t end, int depth, bool allowHeredoc) {
    size_t i = start;
    bool atWordStart = true;
    bool expectFuncName = false;
    bool skipNextArgForFishFunc = false;

    while (i < end) {
      const char c = m_line[i];

      if (c == ' ' || c == '\t' || c == '\r') {
        atWordStart = true;
        ++i;
        continue;
      }

      // Escaped character outside quotes
      if (c == '\\' && i + 1 < end) {
        atWordStart = false;
        i += 2;
        continue;
      }

      // Comments (`#`) only at word start (never `foo#bar`, `$#`, or `${#arr[@]}`)
      if (c == '#' && atWordStart) {
        pushSpan(i, end - i, TokenKind::Comment);
        return;
      }

      // POSIX `$'...'` ANSI-C string and `$"..."` locale string
      if (m_dialect == ShellDialect::Posix && c == '$' && i + 1 < end &&
          (m_line[i + 1] == '\'' || m_line[i + 1] == '"')) {
        atWordStart = false;
        const bool isAnsiC = (m_line[i + 1] == '\'');
        pushSpan(i, 2, TokenKind::String);
        if (isAnsiC) {
          if (depth == 0) m_state.shellQuote = ShellQuoteMode::AnsiC;
          i = scanSingleQuoteBody(i + 2, end, /*allowEscapes=*/true, /*updateState=*/(depth == 0));
        } else {
          if (depth == 0) m_state.shellQuote = ShellQuoteMode::LocaleDouble;
          i = scanDoubleQuoteBody(i + 2, end, depth, /*updateState=*/(depth == 0));
        }
        continue;
      }

      // Single-quoted string `'...'`
      if (c == '\'') {
        atWordStart = false;
        pushSpan(i, 1, TokenKind::String);
        if (depth == 0) m_state.shellQuote = ShellQuoteMode::Single;
        i = scanSingleQuoteBody(i + 1, end, /*allowEscapes=*/(m_dialect == ShellDialect::Fish),
                                /*updateState=*/(depth == 0));
        continue;
      }

      // Double-quoted string `"..."`
      if (c == '"') {
        atWordStart = false;
        pushSpan(i, 1, TokenKind::String);
        if (depth == 0) m_state.shellQuote = ShellQuoteMode::Double;
        i = scanDoubleQuoteBody(i + 1, end, depth, /*updateState=*/(depth == 0));
        continue;
      }

      // Backtick command substitution (POSIX and Csh)
      if (c == '`' && m_dialect != ShellDialect::Fish && depth < kMaxSubshellDepth) {
        atWordStart = false;
        i = scanBacktick(i, end, depth + 1);
        continue;
      }

      // Fish bare `(...)` command substitution
      if (m_dialect == ShellDialect::Fish && c == '(' && depth < kMaxSubshellDepth) {
        atWordStart = false;
        pushSpan(i, 1, TokenKind::Preprocessor);
        const size_t closePos = findMatchingParen(i + 1, end);
        scanRange(i + 1, closePos, depth + 1, /*allowHeredoc=*/false);
        if (closePos < end) {
          pushSpan(closePos, 1, TokenKind::Preprocessor);
          i = closePos + 1;
        } else {
          i = end;
        }
        continue;
      }

      // `$` variables, parameter expansions, command substitution, arithmetic
      if (c == '$') {
        atWordStart = false;
        const size_t next = tryScanDollar(i, end, depth, [](size_t) {});
        i = (next > i) ? next : (i + 1);
        continue;
      }

      // POSIX `[[` and `]]` test keywords
      if (m_dialect == ShellDialect::Posix && atWordStart && i + 1 < end &&
          ((m_line[i] == '[' && m_line[i + 1] == '[') ||
           (m_line[i] == ']' && m_line[i + 1] == ']'))) {
        const bool endsWord = (i + 2 == end) || isWordBreakChar(m_line[i + 2]);
        if (endsWord) {
          pushSpan(i, 2, TokenKind::Keyword);
          atWordStart = false;
          i += 2;
          continue;
        }
      }

      // File-descriptor prefixed redirections (e.g., `2>&1`, `1>&2`, `2>>`, `2>`, `0<`)
      if (atWordStart && isAsciiDigit(c)) {
        size_t d = i;
        while (d < end && isAsciiDigit(m_line[d])) ++d;
        if (d < end && (m_line[d] == '>' || m_line[d] == '<')) {
          size_t r = d + 1;
          if (r < end && (m_line[r] == '>' || m_line[r] == '&' || m_line[r] == '|')) {
            const bool isDup = (m_line[r] == '&');
            ++r;
            if (isDup) {
              if (r < end && m_line[r] == '-') {
                ++r;
              } else {
                while (r < end && isAsciiDigit(m_line[r])) ++r;
              }
            }
          }
          pushSpan(i, r - i, TokenKind::Operator);
          atWordStart = true;
          i = r;
          continue;
        }
      }

      // Heredoc `<<` / `<<-` vs here-string `<<<` vs redirection/operators
      if (c == '<' && i + 1 < end && m_line[i + 1] == '<') {
        if (i + 2 < end && m_line[i + 2] == '<') {
          pushSpan(i, 3, TokenKind::Operator);
          atWordStart = true;
          i += 3;
          continue;
        }
        if (allowHeredoc && depth == 0 && m_dialect != ShellDialect::Fish &&
            !(i + 2 < end && m_line[i + 2] == '=')) {
          i = scanHeredocStart(i, end);
          atWordStart = true;
          continue;
        }
        pushSpan(i, 2, TokenKind::Operator);
        atWordStart = true;
        i += 2;
        continue;
      }

      // Multi-char and single-char shell operators
      if (c == '|' || c == '&' || c == ';' || c == '>' || c == '<') {
        size_t len = 1;
        if (c == ';' && i + 2 < end && m_line[i + 1] == ';' && m_line[i + 2] == '&') {
          len = 3;
        } else if (c == '&' && i + 2 < end && m_line[i + 1] == '>' && m_line[i + 2] == '>') {
          len = 3;
        } else if (i + 1 < end) {
          const char n = m_line[i + 1];
          if ((c == '|' && (n == '|' || n == '&')) ||
              (c == '&' && (n == '&' || n == '>')) ||
              (c == ';' && (n == ';' || n == '&')) ||
              (c == '>' && (n == '>' || n == '&' || n == '|')) ||
              (c == '<' && (n == '&' || n == '>'))) {
            len = 2;
          }
        }
        pushSpan(i, len, TokenKind::Operator);
        if (c == ';' || c == '|' || c == '&') expectFuncName = false;
        atWordStart = true;
        i += len;
        continue;
      }

      if (c == '(' || c == ')' || c == '{' || c == '}') {
        if (c == '{') expectFuncName = false;
        atWordStart = true;
        ++i;
        continue;
      }

      // Csh `@` arithmetic assignment operator
      if (m_dialect == ShellDialect::Csh && c == '@' && atWordStart) {
        pushSpan(i, 1, TokenKind::Operator);
        atWordStart = false;
        ++i;
        continue;
      }

      // Comparison / assignment operators (`==`, `!=`, `=~`, `+=`, `=`)
      if ((c == '=' || c == '!' || c == '+') && i + 1 < end &&
          (m_line[i + 1] == '=' || (c == '=' && m_line[i + 1] == '~'))) {
        pushSpan(i, 2, TokenKind::Operator);
        atWordStart = false;
        i += 2;
        continue;
      }
      if (c == '=') {
        pushSpan(i, 1, TokenKind::Operator);
        atWordStart = false;
        ++i;
        continue;
      }

      // Standalone numeric literal (at word start or after `=`)
      if (isAsciiDigit(c) && (atWordStart || (i > start && m_line[i - 1] == '='))) {
        size_t j = i;
        if (c == '0' && j + 1 < end && (m_line[j + 1] == 'x' || m_line[j + 1] == 'X')) {
          j += 2;
          while (j < end && isHexDigit(m_line[j])) ++j;
        } else {
          while (j < end && (isAsciiDigit(m_line[j]) || m_line[j] == '.')) ++j;
        }
        const bool cleanEnd = (j == end) || isWordBreakChar(m_line[j]) || m_line[j] == ':' ||
                              m_line[j] == ',' || m_line[j] == ']';
        if (cleanEnd) {
          pushSpan(i, j - i, TokenKind::Number);
          atWordStart = false;
          i = j;
          continue;
        }
      }

      // Words (keywords, builtins, function names, assignments, flags, identifiers)
      if (atWordStart && c == '-' && expectFuncName && m_dialect == ShellDialect::Fish) {
        size_t j = i;
        while (j < end && !isWordBreakChar(m_line[j])) ++j;
        const std::string_view flag = m_line.substr(i, j - i);
        if (flag == "-d" || flag == "--description" || flag == "-w" || flag == "--wraps" ||
            flag == "-e" || flag == "--on-event" || flag == "-v" || flag == "--on-variable") {
          skipNextArgForFishFunc = true;
        }
        atWordStart = false;
        i = j;
        continue;
      }

      if (isIdentStart(c) && atWordStart) {
        size_t j = i;
        while (j < end && (isIdentChar(m_line[j]) || m_line[j] == '-')) ++j;
        const std::string_view word = m_line.substr(i, j - i);

        // Check if followed by bare word characters like `foo#bar` or `foo/bar` (not a keyword!).
        const bool gluedWord = (j < end && !isWordBreakChar(m_line[j]) && m_line[j] != '=' &&
                                m_line[j] != ':' && m_line[j] != '+');
        if (gluedWord) {
          while (j < end && !isWordBreakChar(m_line[j])) ++j;
          atWordStart = false;
          i = j;
          continue;
        }

        // POSIX `VAR=val` / `VAR+=val` assignment
        if (m_dialect == ShellDialect::Posix && j < end &&
            (m_line[j] == '=' || (m_line[j] == '+' && j + 1 < end && m_line[j + 1] == '=')) &&
            word.find('-') == std::string_view::npos) {
          pushSpan(i, word.size(), TokenKind::Register);
          atWordStart = false;
          i = j;
          continue;
        }

        // Function name immediately after `function` keyword
        if (expectFuncName) {
          if (skipNextArgForFishFunc) {
            skipNextArgForFishFunc = false;
          } else {
            pushSpan(i, word.size(), TokenKind::Function);
            expectFuncName = false;
          }
          atWordStart = false;
          i = j;
          continue;
        }

        // POSIX `name() {` function definition
        if (m_dialect == ShellDialect::Posix) {
          size_t look = j;
          while (look < end && (m_line[look] == ' ' || m_line[look] == '\t')) ++look;
          if (look < end && m_line[look] == '(') {
            size_t look2 = look + 1;
            while (look2 < end && (m_line[look2] == ' ' || m_line[look2] == '\t')) ++look2;
            if (look2 < end && m_line[look2] == ')') {
              pushSpan(i, word.size(), TokenKind::Function);
              atWordStart = false;
              i = j;
              continue;
            }
          }
        }

        if (isKeyword(m_dialect, word)) {
          pushSpan(i, word.size(), TokenKind::Keyword);
          if (word == "function") expectFuncName = true;
        } else if (isBuiltin(m_dialect, word)) {
          pushSpan(i, word.size(), TokenKind::Function);
        }

        atWordStart = false;
        i = j;
        continue;
      }

      atWordStart = false;
      ++i;
    }
  }

  ShellDialect m_dialect;
  std::string_view m_line;
  size_t m_lineIdx = 0;
  LexerLineState& m_state;
  std::vector<HighlightSpan>& m_out;

  bool m_pendingHeredoc = false;
  bool m_pendingStripTabs = false;
  bool m_pendingExpand = false;
  std::string m_pendingDelim;
};

}  // namespace

void lex_shell_posix_line(std::string_view line,
                          size_t line_idx,
                          LexerLineState& state,
                          std::vector<HighlightSpan>& out) {
  ShellLineScanner(ShellDialect::Posix, line, line_idx, state, out).run();
}

void lex_shell_fish_line(std::string_view line,
                         size_t line_idx,
                         LexerLineState& state,
                         std::vector<HighlightSpan>& out) {
  ShellLineScanner(ShellDialect::Fish, line, line_idx, state, out).run();
}

void lex_shell_csh_line(std::string_view line,
                        size_t line_idx,
                        LexerLineState& state,
                        std::vector<HighlightSpan>& out) {
  ShellLineScanner(ShellDialect::Csh, line, line_idx, state, out).run();
}

}  // namespace gridlock::services::editor::detail
