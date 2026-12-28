/**
 * @file OrgActions.cpp
 * @brief Implementation of pure-core Org-mode interactive editing actions and link classifier.
 */

#include "OrgActions.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>

namespace gridlock::core::org {

namespace {

[[nodiscard]] bool isSpaceOrTab(char c) noexcept {
  return c == ' ' || c == '\t';
}

[[nodiscard]] bool isAsciiDigit(char c) noexcept {
  return c >= '0' && c <= '9';
}

[[nodiscard]] std::string_view trimWs(std::string_view s) noexcept {
  while (!s.empty() && isSpaceOrTab(s.front())) s.remove_prefix(1);
  while (!s.empty() && (isSpaceOrTab(s.back()) || s.back() == '\r')) s.remove_suffix(1);
  return s;
}

[[nodiscard]] bool asciiStartsWithIgnoreCase(std::string_view text,
                                             std::string_view prefix) noexcept {
  if (text.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(text[i])) !=
        std::tolower(static_cast<unsigned char>(prefix[i]))) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] bool asciiEqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] bool hasControlChar(std::string_view s) noexcept {
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20u || u == 0x7Fu) return true;
  }
  return false;
}

// Marks lines that reside inside a `#+begin_*` ... `#+end_*` block (including delimiters).
[[nodiscard]] std::vector<bool> computeBlockLineMask(const std::vector<std::string>& lines) {
  std::vector<bool> mask(lines.size(), false);
  std::string activeBlock;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (!activeBlock.empty()) {
      mask[i] = true;
      std::string endType;
      if (parseOrgBlockEnd(lines[i], &endType) && endType == activeBlock) {
        activeBlock.clear();
      }
      continue;
    }
    std::string btype;
    if (parseOrgBlockBegin(lines[i], &btype)) {
      mask[i] = true;
      activeBlock = std::move(btype);
    }
  }
  return mask;
}

[[nodiscard]] size_t leadingIndentColumns(std::string_view line) noexcept {
  size_t cols = 0;
  for (char c : line) {
    if (c == ' ') ++cols;
    else if (c == '\t') cols += 4;
    else break;
  }
  return cols;
}

struct CheckboxMatch {
  bool valid = false;
  size_t indentCols = 0;
  size_t stateCharByte = 0;  ///< Index of `' '`, `'X'`, `'x'`, or `'-'` inside `[?]`.
  char state = ' ';
};

[[nodiscard]] CheckboxMatch matchCheckboxLine(std::string_view line) noexcept {
  CheckboxMatch m;
  const size_t n = line.size();
  size_t i = 0;
  while (i < n && isSpaceOrTab(line[i])) ++i;
  if (i >= n) return m;
  const size_t indentCols = leadingIndentColumns(line);

  // List bullet: `- `, `+ `, indented `* `, or ordered `1. ` / `1) `.
  size_t afterBullet = i;
  if ((line[i] == '-' || line[i] == '+' || (i > 0 && line[i] == '*')) &&
      i + 1 < n && isSpaceOrTab(line[i + 1])) {
    afterBullet = i + 1;
  } else if (isAsciiDigit(line[i])) {
    size_t d = i;
    while (d < n && isAsciiDigit(line[d])) ++d;
    if (d < n && (line[d] == '.' || line[d] == ')') && d + 1 < n && isSpaceOrTab(line[d + 1])) {
      afterBullet = d + 1;
    } else {
      return m;
    }
  } else {
    return m;
  }

  while (afterBullet < n && isSpaceOrTab(line[afterBullet])) ++afterBullet;
  if (afterBullet + 3 <= n && line[afterBullet] == '[' && line[afterBullet + 2] == ']' &&
      (afterBullet + 3 == n || isSpaceOrTab(line[afterBullet + 3]))) {
    const char st = line[afterBullet + 1];
    if (st == ' ' || st == 'X' || st == 'x' || st == '-') {
      m.valid = true;
      m.indentCols = indentCols;
      m.stateCharByte = afterBullet + 1;
      m.state = (st == 'x') ? 'X' : st;
    }
  }
  return m;
}

[[nodiscard]] bool isHeadingLine(std::string_view line, size_t* outStars = nullptr) noexcept {
  if (line.empty() || line[0] != '*') return false;
  size_t stars = 0;
  while (stars < line.size() && line[stars] == '*' && stars < 64) ++stars;
  if (stars > 0 && stars < line.size() && isSpaceOrTab(line[stars])) {
    if (outStars) *outStars = stars;
    return true;
  }
  return false;
}

[[nodiscard]] bool isPlainListItemLine(std::string_view line, size_t* outIndentCols = nullptr) noexcept {
  const size_t n = line.size();
  size_t i = 0;
  while (i < n && isSpaceOrTab(line[i])) ++i;
  if (i >= n) return false;
  const bool ok =
      ((line[i] == '-' || line[i] == '+' || (i > 0 && line[i] == '*')) && i + 1 < n &&
       isSpaceOrTab(line[i + 1])) ||
      ([&]() {
        if (!isAsciiDigit(line[i])) return false;
        size_t d = i;
        while (d < n && isAsciiDigit(line[d])) ++d;
        return d < n && (line[d] == '.' || line[d] == ')') && d + 1 < n && isSpaceOrTab(line[d + 1]);
      }());
  if (ok && outIndentCols) *outIndentCols = leadingIndentColumns(line);
  return ok;
}

// Rewrites all `[n/m]` and `[n%]` progress cookies on `line` with `(done, total)`.
[[nodiscard]] std::string rewriteProgressCookiesOnLine(std::string_view line,
                                                       size_t done,
                                                       size_t total,
                                                       bool* outChanged) {
  std::string out;
  out.reserve(line.size() + 8);
  bool changed = false;
  const size_t n = line.size();
  size_t i = 0;
  while (i < n) {
    if (line[i] == '[') {
      size_t j = i + 1;
      size_t d1 = 0;
      while (j < n && isAsciiDigit(line[j]) && d1 < 6) {
        ++j;
        ++d1;
      }
      if (j < n && line[j] == '%' && j + 1 < n && line[j + 1] == ']') {
        const int pct = (total == 0) ? 0
                                     : static_cast<int>(std::floor(
                                           100.0 * static_cast<double>(done) /
                                               static_cast<double>(total) +
                                           0.5));
        const std::string repl = "[" + std::to_string(pct) + "%]";
        if (line.substr(i, (j + 2) - i) != repl) changed = true;
        out += repl;
        i = j + 2;
        continue;
      }
      if (j < n && line[j] == '/') {
        ++j;
        size_t d2 = 0;
        while (j < n && isAsciiDigit(line[j]) && d2 < 6) {
          ++j;
          ++d2;
        }
        if (j < n && line[j] == ']') {
          const std::string repl = "[" + std::to_string(done) + "/" + std::to_string(total) + "]";
          if (line.substr(i, (j + 1) - i) != repl) changed = true;
          out += repl;
          i = j + 1;
          continue;
        }
      }
    }
    out.push_back(line[i]);
    ++i;
  }
  if (outChanged) *outChanged = changed;
  return out;
}

[[nodiscard]] bool isPipeTableLine(std::string_view line) noexcept {
  const std::string_view t = trimWs(line);
  return !t.empty() && t.front() == '|';
}

[[nodiscard]] bool isPipeSeparatorRow(std::string_view line) noexcept {
  const std::string_view t = trimWs(line);
  if (t.size() < 2 || t.front() != '|' || t[1] != '-') return false;
  for (char c : t) {
    if (c != '|' && c != '-' && c != '+' && !isSpaceOrTab(c)) return false;
  }
  return true;
}

// Splits a pipe table row into trimmed cells, preserving escaped `\|` inside cells.
[[nodiscard]] std::vector<std::string> splitPipeRowCells(std::string_view line) {
  const std::string_view t = trimWs(line);
  std::vector<std::string> cells;
  if (t.empty() || t.front() != '|') return cells;

  size_t i = 1;  // skip leading '|'
  const size_t n = t.size();
  std::string current;
  while (i < n) {
    if (t[i] == '\\' && i + 1 < n && t[i + 1] == '|') {
      current += "\\|";
      i += 2;
      continue;
    }
    if (t[i] == '|') {
      cells.emplace_back(trimWs(current));
      current.clear();
      ++i;
      continue;
    }
    current.push_back(t[i]);
    ++i;
  }
  const std::string_view trailing = trimWs(current);
  if (!trailing.empty()) {
    cells.emplace_back(trailing);
  }
  return cells;
}

// Approximate terminal/monospace codepoint width (handles combining marks = 0, CJK wide = 2, others = 1).
[[nodiscard]] size_t codepointDisplayWidth(uint32_t cp) noexcept {
  if (cp == 0) return 0;
  if ((cp >= 0x0300u && cp <= 0x036Fu) || (cp >= 0x1AB0u && cp <= 0x1AFFu) ||
      (cp >= 0x200Bu && cp <= 0x200Fu) || (cp >= 0xFE00u && cp <= 0xFE0Fu)) {
    return 0;
  }
  if ((cp >= 0x1100u && cp <= 0x115Fu) || (cp >= 0x2E80u && cp <= 0xA4CFu) ||
      (cp >= 0xAC00u && cp <= 0xD7A3u) || (cp >= 0xF900u && cp <= 0xFAFFu) ||
      (cp >= 0xFE10u && cp <= 0xFE6Fu) || (cp >= 0xFF00u && cp <= 0xFF60u) ||
      (cp >= 0x20000u && cp <= 0x3FFFDu)) {
    return 2;
  }
  return 1;
}

[[nodiscard]] OrgLinkKind classifySchemeAndTarget(std::string_view rawTarget,
                                                  std::string* outCleanTarget,
                                                  int* outLineNum) {
  const std::string_view t = trimWs(rawTarget);
  if (t.empty() || hasControlChar(t)) return OrgLinkKind::BlockedUnsafe;

  if (asciiStartsWithIgnoreCase(t, "shell:")) {
    if (outCleanTarget) *outCleanTarget = std::string(t.substr(6));
    return OrgLinkKind::BlockedShell;
  }
  if (asciiStartsWithIgnoreCase(t, "elisp:")) {
    if (outCleanTarget) *outCleanTarget = std::string(t.substr(6));
    return OrgLinkKind::BlockedElisp;
  }
  if (asciiStartsWithIgnoreCase(t, "javascript:") || asciiStartsWithIgnoreCase(t, "data:") ||
      asciiStartsWithIgnoreCase(t, "vbscript:")) {
    if (outCleanTarget) *outCleanTarget = std::string(t);
    return OrgLinkKind::BlockedUnsafe;
  }
  if (asciiStartsWithIgnoreCase(t, "http://") || asciiStartsWithIgnoreCase(t, "https://")) {
    if (outCleanTarget) *outCleanTarget = std::string(t);
    return OrgLinkKind::WebHttp;
  }
  if (t.front() == '*') {
    const std::string_view title = trimWs(t.substr(1));
    if (title.empty()) return OrgLinkKind::None;
    if (outCleanTarget) *outCleanTarget = std::string(title);
    return OrgLinkKind::InternalHeading;
  }
  if (t.front() == '#') {
    const std::string_view id = trimWs(t.substr(1));
    if (id.empty()) return OrgLinkKind::None;
    if (outCleanTarget) *outCleanTarget = std::string(id);
    return OrgLinkKind::CustomId;
  }
  if (asciiStartsWithIgnoreCase(t, "file:")) {
    std::string_view pathPart = t.substr(5);
    // Reject file:// authority/exec URI tricks (only plain `file:relative` or `file:/abs`).
    if (pathPart.starts_with("//")) return OrgLinkKind::BlockedUnsafe;
    int lineNum = 0;
    const size_t sep = pathPart.find("::");
    if (sep != std::string_view::npos) {
      const std::string_view suffix = trimWs(pathPart.substr(sep + 2));
      pathPart = pathPart.substr(0, sep);
      if (!suffix.empty() && isAsciiDigit(suffix.front())) {
        int val = 0;
        bool allDigits = true;
        for (char c : suffix) {
          if (!isAsciiDigit(c)) {
            allDigits = false;
            break;
          }
          val = val * 10 + (c - '0');
          if (val > 10000000) break;
        }
        if (allDigits && val > 0) lineNum = val;
      }
    }
    pathPart = trimWs(pathPart);
    if (pathPart.empty()) return OrgLinkKind::BlockedUnsafe;
    if (outCleanTarget) *outCleanTarget = std::string(pathPart);
    if (outLineNum) *outLineNum = lineNum;
    return OrgLinkKind::LocalFile;
  }

  return OrgLinkKind::None;
}

}  // namespace

std::vector<std::string> splitOrgLines(std::string_view utf8Text) {
  std::vector<std::string> lines;
  size_t pos = 0;
  while (pos <= utf8Text.size()) {
    const size_t nl = utf8Text.find('\n', pos);
    std::string_view sv = (nl == std::string_view::npos)
                              ? utf8Text.substr(pos)
                              : utf8Text.substr(pos, nl - pos);
    if (!sv.empty() && sv.back() == '\r') sv.remove_suffix(1);
    lines.emplace_back(sv);
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }
  return lines;
}

void applyOrgEditPlanToLines(std::vector<std::string>& lines, const OrgEditPlan& plan) {
  if (!plan.changed || plan.edits.empty()) return;
  // Apply from bottom to top so earlier line indices remain valid.
  std::vector<OrgLineEdit> sorted = plan.edits;
  std::sort(sorted.begin(), sorted.end(), [](const OrgLineEdit& a, const OrgLineEdit& b) {
    return a.startLine > b.startLine;
  });
  for (const auto& ed : sorted) {
    if (ed.startLine > ed.endLine || ed.endLine >= lines.size()) continue;
    auto firstIt = lines.begin() + static_cast<std::ptrdiff_t>(ed.startLine);
    auto lastIt = lines.begin() + static_cast<std::ptrdiff_t>(ed.endLine + 1);
    lines.erase(firstIt, lastIt);
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(ed.startLine),
                 ed.replacementLines.begin(), ed.replacementLines.end());
  }
}

size_t utf8DisplayWidth(std::string_view utf8) noexcept {
  size_t width = 0;
  const size_t n = utf8.size();
  size_t i = 0;
  while (i < n) {
    const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
    uint32_t cp = 0;
    if (b0 < 0x80u) {
      cp = b0;
      ++i;
    } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < n) {
      cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
      i += 2;
    } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < n) {
      cp = ((b0 & 0x0Fu) << 12) |
           ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 6) |
           (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu);
      i += 3;
    } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < n) {
      cp = ((b0 & 0x07u) << 18) |
           ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 12) |
           ((static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu) << 6) |
           (static_cast<unsigned char>(utf8[i + 3]) & 0x3Fu);
      i += 4;
    } else {
      cp = 0xFFFDu;
      ++i;
    }
    width += codepointDisplayWidth(cp);
  }
  return width;
}

OrgEditPlan cycleTodoAtLine(const std::vector<std::string>& lines,
                            size_t cursorLine,
                            bool forward) {
  OrgEditPlan plan;
  if (cursorLine >= lines.size()) return plan;

  const std::vector<bool> inBlock = computeBlockLineMask(lines);
  if (inBlock[cursorLine]) return plan;

  const std::string& line = lines[cursorLine];
  size_t stars = 0;
  if (!isHeadingLine(line, &stars)) return plan;

  // Gather document-local TODO sequences outside blocks (supports multiple #+TODO lines).
  std::vector<std::vector<std::string>> workflows;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (inBlock[i]) continue;
    OrgTodoKeywords kw;
    if (parseOrgTodoKeywordLine(lines[i], kw)) {
      std::vector<std::string> seq;
      seq.reserve(kw.active.size() + kw.done.size());
      for (const auto& w : kw.active) seq.push_back(w);
      for (const auto& w : kw.done) seq.push_back(w);
      if (!seq.empty()) workflows.push_back(std::move(seq));
    }
  }
  if (workflows.empty()) {
    workflows.push_back({"TODO", "DONE"});
  }

  // Locate start of text after `*+` and whitespace.
  size_t textStart = stars;
  while (textStart < line.size() && isSpaceOrTab(line[textStart])) ++textStart;
  size_t firstWordEnd = textStart;
  while (firstWordEnd < line.size() && !isSpaceOrTab(line[firstWordEnd])) ++firstWordEnd;
  const std::string_view firstWord =
      std::string_view(line).substr(textStart, firstWordEnd - textStart);

  // Determine which workflow contains `firstWord`, or default to workflows[0].
  size_t wfIdx = 0;
  int stateIdx = -1;  // -1 = no TODO keyword currently present
  for (size_t w = 0; w < workflows.size() && stateIdx < 0; ++w) {
    for (size_t s = 0; s < workflows[w].size(); ++s) {
      if (workflows[w][s] == firstWord) {
        wfIdx = w;
        stateIdx = static_cast<int>(s);
        break;
      }
    }
  }

  const auto& wf = workflows[wfIdx];
  const int count = static_cast<int>(wf.size());
  if (count == 0) return plan;

  int nextStateIdx = -1;
  if (forward) {
    if (stateIdx < 0) nextStateIdx = 0;
    else if (stateIdx + 1 < count) nextStateIdx = stateIdx + 1;
    else nextStateIdx = -1;
  } else {
    if (stateIdx < 0) nextStateIdx = count - 1;
    else if (stateIdx > 0) nextStateIdx = stateIdx - 1;
    else nextStateIdx = -1;
  }

  std::string updated;
  if (stateIdx < 0 && nextStateIdx >= 0) {
    // Insert new TODO keyword right at textStart.
    updated = line.substr(0, textStart) + wf[static_cast<size_t>(nextStateIdx)];
    if (textStart < line.size()) {
      updated += ' ';
      updated += line.substr(textStart);
    }
  } else if (stateIdx >= 0 && nextStateIdx >= 0) {
    // Replace existing TODO keyword in place, preserving all trailing spacing, priority, title, and tags.
    updated = line.substr(0, textStart) + wf[static_cast<size_t>(nextStateIdx)] +
              line.substr(firstWordEnd);
  } else if (stateIdx >= 0 && nextStateIdx < 0) {
    // Remove existing TODO keyword and one following space if present.
    size_t afterSpace = firstWordEnd;
    if (afterSpace < line.size() && isSpaceOrTab(line[afterSpace])) ++afterSpace;
    updated = line.substr(0, textStart) + line.substr(afterSpace);
  } else {
    return plan;
  }

  plan.changed = (updated != line);
  if (plan.changed) {
    plan.edits.push_back(OrgLineEdit{cursorLine, cursorLine, {std::move(updated)}});
    plan.newCursorLine = cursorLine;
    plan.newCursorCol = textStart;
  }
  return plan;
}

OrgEditPlan toggleCheckboxAtLine(const std::vector<std::string>& lines, size_t cursorLine) {
  OrgEditPlan plan;
  if (cursorLine >= lines.size()) return plan;

  const std::vector<bool> inBlock = computeBlockLineMask(lines);
  if (inBlock[cursorLine]) return plan;

  const CheckboxMatch curMatch = matchCheckboxLine(lines[cursorLine]);
  if (!curMatch.valid) return plan;

  std::vector<std::string> working = lines;
  std::map<size_t, std::string> modified;

  // Toggle `[ ]` / `[-]` -> `[X]`, `[X]` -> `[ ]`.
  const char nextState = (curMatch.state == 'X') ? ' ' : 'X';
  working[cursorLine][curMatch.stateCharByte] = nextState;
  modified[cursorLine] = working[cursorLine];

  // Locate enclosing heading (if any) and section boundaries [sectionStart, sectionEnd].
  size_t headingLine = lines.size();
  for (size_t i = cursorLine; i > 0; --i) {
    const size_t ln = i - 1;
    if (!inBlock[ln] && isHeadingLine(working[ln])) {
      headingLine = ln;
      break;
    }
  }
  const size_t sectionBodyStart = (headingLine < lines.size()) ? (headingLine + 1) : 0;
  size_t sectionBodyEnd = lines.size();
  for (size_t ln = cursorLine + 1; ln < lines.size(); ++ln) {
    if (!inBlock[ln] && isHeadingLine(working[ln])) {
      sectionBodyEnd = ln;
      break;
    }
  }

  // Collect ancestor list items strictly containing `cursorLine` (from deepest to shallowest).
  std::vector<size_t> ancestorLines;
  size_t curIndent = curMatch.indentCols;
  for (size_t i = cursorLine; i > sectionBodyStart; --i) {
    const size_t ln = i - 1;
    if (inBlock[ln]) continue;
    if (trimWs(working[ln]).empty()) continue;
    size_t ind = 0;
    if (isPlainListItemLine(working[ln], &ind) && ind < curIndent) {
      ancestorLines.push_back(ln);
      curIndent = ind;
    }
  }

  // Recompute each ancestor list item bottom-up: direct child checkboxes -> state + progress cookies.
  for (size_t ancLine : ancestorLines) {
    size_t ancIndent = 0;
    (void)isPlainListItemLine(working[ancLine], &ancIndent);

    size_t totalKids = 0;
    size_t doneKids = 0;
    size_t partialKids = 0;
    std::optional<size_t> directChildIndent;

    for (size_t ln = ancLine + 1; ln < sectionBodyEnd; ++ln) {
      if (inBlock[ln]) continue;
      if (trimWs(working[ln]).empty()) continue;
      size_t itemInd = 0;
      if (!isPlainListItemLine(working[ln], &itemInd)) continue;
      if (itemInd <= ancIndent) break;  // exited ancestor's subtree
      if (!directChildIndent.has_value() || itemInd < *directChildIndent) {
        directChildIndent = itemInd;
      }
      if (itemInd == *directChildIndent) {
        const CheckboxMatch km = matchCheckboxLine(working[ln]);
        if (km.valid) {
          ++totalKids;
          if (km.state == 'X') ++doneKids;
          else if (km.state == '-') ++partialKids;
        }
      }
    }

    if (totalKids > 0) {
      std::string nextLine = working[ancLine];
      const CheckboxMatch ancCb = matchCheckboxLine(nextLine);
      if (ancCb.valid) {
        const char ancState = (doneKids == totalKids)
                                  ? 'X'
                                  : ((doneKids == 0 && partialKids == 0) ? ' ' : '-');
        nextLine[ancCb.stateCharByte] = ancState;
      }
      bool cookieChanged = false;
      nextLine = rewriteProgressCookiesOnLine(nextLine, doneKids, totalKids, &cookieChanged);
      if (nextLine != working[ancLine]) {
        working[ancLine] = nextLine;
        modified[ancLine] = nextLine;
      }
    }
  }

  // Recompute progress cookies on the enclosing heading using top-level checkboxes in its body.
  if (headingLine < lines.size()) {
    size_t totalTop = 0;
    size_t doneTop = 0;
    std::optional<size_t> minIndent;
    for (size_t ln = sectionBodyStart; ln < sectionBodyEnd; ++ln) {
      if (inBlock[ln]) continue;
      const CheckboxMatch cm = matchCheckboxLine(working[ln]);
      if (cm.valid) {
        if (!minIndent.has_value() || cm.indentCols < *minIndent) {
          minIndent = cm.indentCols;
        }
      }
    }
    if (minIndent.has_value()) {
      for (size_t ln = sectionBodyStart; ln < sectionBodyEnd; ++ln) {
        if (inBlock[ln]) continue;
        const CheckboxMatch cm = matchCheckboxLine(working[ln]);
        if (cm.valid && cm.indentCols == *minIndent) {
          ++totalTop;
          if (cm.state == 'X') ++doneTop;
        }
      }
      bool cookieChanged = false;
      const std::string updatedHeading =
          rewriteProgressCookiesOnLine(working[headingLine], doneTop, totalTop, &cookieChanged);
      if (cookieChanged && updatedHeading != working[headingLine]) {
        working[headingLine] = updatedHeading;
        modified[headingLine] = updatedHeading;
      }
    }
  }

  plan.changed = !modified.empty();
  for (const auto& [ln, text] : modified) {
    plan.edits.push_back(OrgLineEdit{ln, ln, {text}});
  }
  plan.newCursorLine = cursorLine;
  plan.newCursorCol = curMatch.stateCharByte;
  return plan;
}

OrgEditPlan alignPipeTableAtLine(const std::vector<std::string>& lines, size_t cursorLine) {
  OrgEditPlan plan;
  if (cursorLine >= lines.size()) return plan;

  const std::vector<bool> inBlock = computeBlockLineMask(lines);
  if (inBlock[cursorLine] || !isPipeTableLine(lines[cursorLine])) return plan;

  size_t tableStart = cursorLine;
  while (tableStart > 0 && !inBlock[tableStart - 1] && isPipeTableLine(lines[tableStart - 1])) {
    --tableStart;
  }
  size_t tableEnd = cursorLine;
  while (tableEnd + 1 < lines.size() && !inBlock[tableEnd + 1] &&
         isPipeTableLine(lines[tableEnd + 1])) {
    ++tableEnd;
  }

  // Preserve leading indentation of the first table line.
  std::string indent;
  for (char c : lines[tableStart]) {
    if (isSpaceOrTab(c)) indent.push_back(c);
    else break;
  }

  struct ParsedRow {
    bool isSeparator = false;
    std::vector<std::string> cells;
  };
  std::vector<ParsedRow> rows;
  rows.reserve(tableEnd - tableStart + 1);
  size_t maxCols = 0;

  for (size_t ln = tableStart; ln <= tableEnd; ++ln) {
    ParsedRow r;
    if (isPipeSeparatorRow(lines[ln])) {
      r.isSeparator = true;
    } else {
      r.cells = splitPipeRowCells(lines[ln]);
      maxCols = (std::max)(maxCols, r.cells.size());
    }
    rows.push_back(std::move(r));
  }
  if (maxCols == 0) return plan;

  std::vector<size_t> colWidths(maxCols, 1);
  for (const auto& r : rows) {
    if (r.isSeparator) continue;
    for (size_t c = 0; c < r.cells.size(); ++c) {
      colWidths[c] = (std::max)(colWidths[c], utf8DisplayWidth(r.cells[c]));
    }
  }

  std::vector<std::string> formatted;
  formatted.reserve(rows.size());
  bool anyDiff = false;
  for (size_t idx = 0; idx < rows.size(); ++idx) {
    const auto& r = rows[idx];
    std::string out = indent;
    if (r.isSeparator) {
      out.push_back('|');
      for (size_t c = 0; c < maxCols; ++c) {
        if (c > 0) out.push_back('+');
        out.append(colWidths[c] + 2, '-');
      }
      out.push_back('|');
    } else {
      out.push_back('|');
      for (size_t c = 0; c < maxCols; ++c) {
        const std::string& cell = (c < r.cells.size()) ? r.cells[c] : std::string();
        const size_t w = utf8DisplayWidth(cell);
        out.push_back(' ');
        out += cell;
        if (colWidths[c] > w) out.append(colWidths[c] - w, ' ');
        out += " |";
      }
    }
    if (out != lines[tableStart + idx]) anyDiff = true;
    formatted.push_back(std::move(out));
  }

  if (!anyDiff) return plan;
  plan.changed = true;
  plan.edits.push_back(OrgLineEdit{tableStart, tableEnd, std::move(formatted)});
  plan.newCursorLine = cursorLine;
  plan.newCursorCol = indent.size();
  return plan;
}

OrgLinkInfo classifyOrgLinkAtColumn(std::string_view lineText, size_t byteCol) {
  OrgLinkInfo info;
  if (lineText.empty()) return info;
  const size_t col = (std::min)(byteCol, lineText.size());

  // 1. Check bracketed Org links `[[target][description]]` or `[[target]]` covering `col`.
  size_t searchPos = 0;
  while (searchPos < lineText.size()) {
    const size_t openPos = lineText.find("[[", searchPos);
    if (openPos == std::string_view::npos) break;
    const size_t closePos = lineText.find("]]", openPos + 2);
    if (closePos == std::string_view::npos) break;
    const size_t linkEnd = closePos + 2;
    if (col >= openPos && col <= linkEnd) {
      const std::string_view inner = lineText.substr(openPos + 2, closePos - (openPos + 2));
      const size_t mid = inner.find("][");
      const std::string_view rawTarget =
          (mid == std::string_view::npos) ? inner : inner.substr(0, mid);
      const std::string_view desc =
          (mid == std::string_view::npos) ? rawTarget : inner.substr(mid + 2);
      info.startByte = openPos;
      info.endByte = linkEnd;
      info.displayText = std::string(desc);
      info.kind = classifySchemeAndTarget(rawTarget, &info.target, &info.optionalLineNumber);
      return info;
    }
    searchPos = linkEnd;
  }

  // 2. Check bare scheme token (`http://`, `https://`, `shell:`, `elisp:`, `javascript:`, `file:`) under `col`.
  size_t tokStart = col;
  while (tokStart > 0 && !isSpaceOrTab(lineText[tokStart - 1]) &&
         lineText[tokStart - 1] != '(' && lineText[tokStart - 1] != '<' &&
         lineText[tokStart - 1] != '[') {
    --tokStart;
  }
  size_t tokEnd = col;
  while (tokEnd < lineText.size() && !isSpaceOrTab(lineText[tokEnd]) &&
         lineText[tokEnd] != ')' && lineText[tokEnd] != '>' && lineText[tokEnd] != ']') {
    ++tokEnd;
  }
  if (tokEnd > tokStart) {
    const std::string_view token = lineText.substr(tokStart, tokEnd - tokStart);
    const OrgLinkKind k = classifySchemeAndTarget(token, &info.target, &info.optionalLineNumber);
    if (k == OrgLinkKind::WebHttp || k == OrgLinkKind::BlockedShell ||
        k == OrgLinkKind::BlockedElisp || k == OrgLinkKind::BlockedUnsafe ||
        k == OrgLinkKind::LocalFile) {
      info.kind = k;
      info.displayText = std::string(token);
      info.startByte = tokStart;
      info.endByte = tokEnd;
    }
  }
  return info;
}

std::optional<size_t> findNextHeadingLine(const OrgDocument& doc,
                                          size_t cursorLine,
                                          bool forward) {
  if (doc.headings.empty()) return std::nullopt;
  if (forward) {
    for (const auto& h : doc.headings) {
      if (h.startLine > cursorLine) return h.startLine;
    }
    return std::nullopt;
  }
  for (size_t i = doc.headings.size(); i > 0; --i) {
    if (doc.headings[i - 1].startLine < cursorLine) return doc.headings[i - 1].startLine;
  }
  return std::nullopt;
}

std::optional<size_t> findHeadingLineByTitle(const OrgDocument& doc,
                                             std::string_view headingTitle) {
  const std::string_view wanted = trimWs(headingTitle);
  if (wanted.empty()) return std::nullopt;
  for (const auto& h : doc.headings) {
    if (asciiEqualsIgnoreCase(trimWs(h.title), wanted)) {
      return h.startLine;
    }
  }
  return std::nullopt;
}

std::optional<size_t> findCustomIdLine(const std::vector<std::string>& lines,
                                       std::string_view customId) {
  const std::string_view wanted = trimWs(customId);
  if (wanted.empty()) return std::nullopt;

  const std::vector<bool> inBlock = computeBlockLineMask(lines);
  std::optional<size_t> currentHeading;
  bool inProperties = false;

  for (size_t ln = 0; ln < lines.size(); ++ln) {
    if (inBlock[ln]) continue;
    const std::string_view line = lines[ln];
    if (isHeadingLine(line)) {
      currentHeading = ln;
      inProperties = false;
      continue;
    }
    if (inProperties) {
      if (isOrgDrawerEnd(line)) {
        inProperties = false;
        continue;
      }
      const std::string_view t = trimWs(line);
      if (asciiStartsWithIgnoreCase(t, ":custom_id:")) {
        const std::string_view val = trimWs(t.substr(11));
        if (val == wanted) {
          return currentHeading.has_value() ? *currentHeading : ln;
        }
      }
      continue;
    }
    std::string dname;
    if (parseOrgDrawerBegin(line, &dname) && asciiEqualsIgnoreCase(dname, "properties")) {
      inProperties = true;
    }
  }
  return std::nullopt;
}

}  // namespace gridlock::core::org
