/**
 * @file OrgDocumentParser.cpp
 * @brief Linear-time, zero-regex Org-mode parser for headings, document-local TODO keywords,
 *        and heading/drawer/block fold spans.
 */

#include "OrgDocumentParser.hpp"

#include <algorithm>
#include <cctype>

namespace gridlock::core::org {

namespace {

constexpr size_t kMaxTodoKeywords = 64;
constexpr size_t kMaxHeadingLevel = 64;

[[nodiscard]] bool isSpaceOrTab(char c) noexcept {
  return c == ' ' || c == '\t';
}

[[nodiscard]] std::string_view trimRightWs(std::string_view s) noexcept {
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
    s.remove_suffix(1);
  }
  return s;
}

[[nodiscard]] std::string_view trimWs(std::string_view s) noexcept {
  while (!s.empty() && isSpaceOrTab(s.front())) s.remove_prefix(1);
  return trimRightWs(s);
}

[[nodiscard]] std::string toAsciiLower(std::string_view s) {
  std::string out(s);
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

[[nodiscard]] bool isValidTagChar(unsigned char c) noexcept {
  return std::isalnum(c) != 0 || c == '_' || c == '@' || c == '#' || c == '%';
}

[[nodiscard]] bool isValidDrawerChar(unsigned char c) noexcept {
  return std::isalnum(c) != 0 || c == '_' || c == '-';
}

void appendUniqueWord(std::vector<std::string>& vec, std::string_view word) {
  if (word.empty() || vec.size() >= kMaxTodoKeywords) return;
  for (const auto& existing : vec) {
    if (existing == word) return;
  }
  vec.emplace_back(word);
}

void parseHeadingLine(std::string_view line,
                      size_t lineIdx,
                      size_t lineStartByte,
                      const OrgTodoKeywords& todoKw,
                      OrgHeading& out) {
  const size_t n = line.size();
  size_t stars = 0;
  while (stars < n && line[stars] == '*' && stars < kMaxHeadingLevel) ++stars;
  out.level = stars;
  out.startLine = lineIdx;
  out.endLine = lineIdx;
  out.startByte = lineStartByte;
  out.endByte = lineStartByte + n;

  size_t pos = stars;
  while (pos < n && isSpaceOrTab(line[pos])) ++pos;
  std::string_view rest = trimRightWs(line.substr(pos));

  // Extract trailing :tag1:tag2: if preceded by whitespace and every tag segment is valid.
  if (rest.size() >= 3 && rest.back() == ':') {
    size_t tagStart = rest.size();
    size_t i = rest.size();
    while (i > 0 && !isSpaceOrTab(rest[i - 1])) --i;
    tagStart = i;
    const std::string_view cand = rest.substr(tagStart);
    const bool precededByWs = (tagStart == 0 || isSpaceOrTab(rest[tagStart - 1]));
    if (precededByWs && cand.size() >= 3 && cand.front() == ':' && cand.back() == ':') {
      std::vector<std::string> parsedTags;
      bool valid = true;
      size_t segStart = 1;
      for (size_t k = 1; k < cand.size(); ++k) {
        if (cand[k] == ':') {
          if (k == segStart) {
            valid = false;
            break;
          }
          parsedTags.emplace_back(cand.substr(segStart, k - segStart));
          segStart = k + 1;
        } else if (!isValidTagChar(static_cast<unsigned char>(cand[k]))) {
          valid = false;
          break;
        }
      }
      if (valid && !parsedTags.empty()) {
        out.tags = std::move(parsedTags);
        rest = trimRightWs(rest.substr(0, tagStart));
      }
    }
  }

  // Optional TODO keyword at start of heading text.
  if (!rest.empty()) {
    size_t wEnd = 0;
    while (wEnd < rest.size() && !isSpaceOrTab(rest[wEnd])) ++wEnd;
    const std::string_view firstWord = rest.substr(0, wEnd);
    const bool isAct = todoKw.isActive(firstWord);
    const bool isDn = !isAct && todoKw.isDone(firstWord);
    if (isAct || isDn) {
      out.todoKeyword = std::string(firstWord);
      out.isDone = isDn;
      rest.remove_prefix(wEnd);
      while (!rest.empty() && isSpaceOrTab(rest.front())) rest.remove_prefix(1);
    }
  }

  // Optional priority cookie [#A]..[#Z].
  if (rest.size() >= 4 && rest[0] == '[' && rest[1] == '#' &&
      std::isalpha(static_cast<unsigned char>(rest[2])) != 0 && rest[3] == ']' &&
      (rest.size() == 4 || isSpaceOrTab(rest[4]))) {
    out.priority = static_cast<char>(std::toupper(static_cast<unsigned char>(rest[2])));
    rest.remove_prefix(4);
    while (!rest.empty() && isSpaceOrTab(rest.front())) rest.remove_prefix(1);
  }

  out.title = std::string(rest);
}

}  // namespace

bool OrgTodoKeywords::isActive(std::string_view word) const noexcept {
  for (const auto& w : active) {
    if (w == word) return true;
  }
  return false;
}

bool OrgTodoKeywords::isDone(std::string_view word) const noexcept {
  for (const auto& w : done) {
    if (w == word) return true;
  }
  return false;
}

std::string OrgHeading::formattedOutlineLabel() const {
  std::string out;
  if (!todoKeyword.empty()) {
    out += '[';
    out += todoKeyword;
    out += "] ";
  }
  if (priority != '\0') {
    out += "[#";
    out += priority;
    out += "] ";
  }
  out += title.empty() ? "(untitled)" : title;
  return out;
}

std::string OrgHeading::formattedTags() const {
  if (tags.empty()) return {};
  std::string out = ":";
  for (const auto& t : tags) {
    out += t;
    out += ':';
  }
  return out;
}

OrgTodoKeywords defaultOrgTodoKeywords() {
  return OrgTodoKeywords{{"TODO"}, {"DONE"}};
}

bool parseOrgTodoKeywordLine(std::string_view line, OrgTodoKeywords& out) {
  const std::string_view trimmed = trimWs(line);
  size_t prefixLen = 0;
  if (asciiStartsWithIgnoreCase(trimmed, "#+todo:")) {
    prefixLen = 7;
  } else if (asciiStartsWithIgnoreCase(trimmed, "#+seq_todo:")) {
    prefixLen = 11;
  } else if (asciiStartsWithIgnoreCase(trimmed, "#+typ_todo:")) {
    prefixLen = 11;
  } else {
    return false;
  }

  std::string_view rest = trimWs(trimmed.substr(prefixLen));
  if (rest.empty()) return false;

  std::vector<std::string> leftWords;
  std::vector<std::string> rightWords;
  bool seenPipe = false;

  size_t i = 0;
  while (i < rest.size()) {
    while (i < rest.size() && isSpaceOrTab(rest[i])) ++i;
    if (i >= rest.size()) break;
    size_t j = i;
    while (j < rest.size() && !isSpaceOrTab(rest[j])) ++j;
    std::string_view tok = rest.substr(i, j - i);
    i = j;

    if (tok == "|") {
      seenPipe = true;
      continue;
    }

    // Strip optional fast-access/logging suffix like `TODO(t)` or `DONE(d@/!)`.
    const size_t paren = tok.find('(');
    if (paren != std::string_view::npos) {
      tok = tok.substr(0, paren);
    }
    if (tok.empty()) continue;

    bool validWord = true;
    for (char ch : tok) {
      const unsigned char uch = static_cast<unsigned char>(ch);
      if (std::isalnum(uch) == 0 && ch != '_' && ch != '-') {
        validWord = false;
        break;
      }
    }
    if (!validWord) continue;

    if (seenPipe) {
      appendUniqueWord(rightWords, tok);
    } else {
      appendUniqueWord(leftWords, tok);
    }
  }

  if (leftWords.empty() && rightWords.empty()) return false;
  if (!seenPipe && !leftWords.empty()) {
    // Org-mode rule: when no `|` separator is present, the last keyword is the DONE state.
    rightWords.push_back(std::move(leftWords.back()));
    leftWords.pop_back();
  }
  for (const auto& w : leftWords) appendUniqueWord(out.active, w);
  for (const auto& w : rightWords) appendUniqueWord(out.done, w);
  return true;
}

bool parseOrgBlockBegin(std::string_view line,
                        std::string* outBlockType,
                        std::string_view* outArgs) {
  const std::string_view trimmed = trimWs(line);
  if (!asciiStartsWithIgnoreCase(trimmed, "#+begin_")) return false;
  std::string_view rest = trimmed.substr(8);
  size_t typeEnd = 0;
  while (typeEnd < rest.size() && !isSpaceOrTab(rest[typeEnd])) ++typeEnd;
  if (typeEnd == 0) return false;
  const std::string_view rawType = rest.substr(0, typeEnd);
  for (char ch : rawType) {
    const unsigned char uch = static_cast<unsigned char>(ch);
    if (std::isalnum(uch) == 0 && ch != '_' && ch != '-') return false;
  }
  if (outBlockType) *outBlockType = toAsciiLower(rawType);
  if (outArgs) {
    std::string_view args = rest.substr(typeEnd);
    while (!args.empty() && isSpaceOrTab(args.front())) args.remove_prefix(1);
    *outArgs = trimRightWs(args);
  }
  return true;
}

bool parseOrgBlockEnd(std::string_view line, std::string* outBlockType) {
  const std::string_view trimmed = trimWs(line);
  if (!asciiStartsWithIgnoreCase(trimmed, "#+end_")) return false;
  std::string_view rest = trimmed.substr(6);
  size_t typeEnd = 0;
  while (typeEnd < rest.size() && !isSpaceOrTab(rest[typeEnd])) ++typeEnd;
  if (typeEnd == 0) return false;
  // Require only optional trailing whitespace after `#+end_<type>`.
  if (!trimWs(rest.substr(typeEnd)).empty()) return false;
  const std::string_view rawType = rest.substr(0, typeEnd);
  if (outBlockType) *outBlockType = toAsciiLower(rawType);
  return true;
}

bool parseOrgDrawerBegin(std::string_view line, std::string* outDrawerName) {
  const std::string_view trimmed = trimWs(line);
  if (trimmed.size() < 3 || trimmed.front() != ':' || trimmed.back() != ':') return false;
  const std::string_view inner = trimmed.substr(1, trimmed.size() - 2);
  if (inner.empty()) return false;
  for (char ch : inner) {
    if (!isValidDrawerChar(static_cast<unsigned char>(ch))) return false;
  }
  if (toAsciiLower(inner) == "end") return false;
  if (outDrawerName) *outDrawerName = std::string(inner);
  return true;
}

bool isOrgDrawerEnd(std::string_view line) noexcept {
  const std::string_view trimmed = trimWs(line);
  if (trimmed.size() != 5) return false;
  return asciiStartsWithIgnoreCase(trimmed, ":end:");
}

OrgDocument parseOrgDocument(std::string_view utf8Text) {
  OrgDocument doc;
  if (utf8Text.empty()) {
    doc.todoKeywords = defaultOrgTodoKeywords();
    return doc;
  }

  // Split line spans once (zero allocations for line text).
  struct LineSlice {
    size_t startByte = 0;
    size_t len = 0;
  };
  std::vector<LineSlice> lines;
  lines.reserve(utf8Text.size() / 32 + 16);
  size_t pos = 0;
  while (pos <= utf8Text.size()) {
    const size_t nl = utf8Text.find('\n', pos);
    const size_t rawLen = (nl == std::string_view::npos) ? (utf8Text.size() - pos) : (nl - pos);
    const size_t cleanLen =
        (rawLen > 0 && utf8Text[pos + rawLen - 1] == '\r') ? (rawLen - 1) : rawLen;
    lines.push_back(LineSlice{pos, cleanLen});
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }

  // Pass 1 (O(N), inspects only `#`-prefixed lines outside blocks): gather document-local #+TODO keywords.
  OrgTodoKeywords customTodo;
  {
    std::string activeBlock;
    for (const auto& ls : lines) {
      const std::string_view line = utf8Text.substr(ls.startByte, ls.len);
      if (!activeBlock.empty()) {
        std::string endType;
        if (parseOrgBlockEnd(line, &endType) && endType == activeBlock) {
          activeBlock.clear();
        }
        continue;
      }
      const std::string_view t = trimWs(line);
      if (t.size() >= 2 && t[0] == '#' && t[1] == '+') {
        std::string btype;
        if (parseOrgBlockBegin(t, &btype)) {
          activeBlock = std::move(btype);
        } else {
          (void)parseOrgTodoKeywordLine(t, customTodo);
        }
      }
    }
  }
  doc.todoKeywords = customTodo.isEmpty() ? defaultOrgTodoKeywords() : std::move(customTodo);

  // Pass 2 (O(N)): extract hierarchical headings, drawers, and blocks.
  std::string activeBlockType;
  size_t activeBlockStart = 0;
  bool inDrawer = false;
  size_t drawerStart = 0;
  std::string drawerName;

  std::vector<size_t> headingStack;  // Indices into doc.headings.
  const size_t totalLines = lines.size();
  const size_t lastLineIdx = (totalLines > 0) ? (totalLines - 1) : 0;
  const size_t totalBytes = utf8Text.size();

  for (size_t ln = 0; ln < totalLines; ++ln) {
    const std::string_view line = utf8Text.substr(lines[ln].startByte, lines[ln].len);

    if (!activeBlockType.empty()) {
      std::string endType;
      if (parseOrgBlockEnd(line, &endType) && endType == activeBlockType) {
        if (ln > activeBlockStart) {
          doc.foldRanges.push_back(OrgFoldRange{
              activeBlockStart, ln, headingStack.size(), OrgFoldKind::Block,
              "#+begin_" + activeBlockType});
        }
        activeBlockType.clear();
      }
      continue;
    }

    // Check for heading at column 0 (`*+` followed by space or tab).
    if (!line.empty() && line[0] == '*') {
      size_t stars = 0;
      while (stars < line.size() && line[stars] == '*' && stars < kMaxHeadingLevel) ++stars;
      if (stars > 0 && stars < line.size() && isSpaceOrTab(line[stars])) {
        // Any unclosed drawer ends silently before a new heading (do not emit bogus drawer fold).
        inDrawer = false;

        // Close open headings with level >= stars.
        while (!headingStack.empty() && doc.headings[headingStack.back()].level >= stars) {
          auto& closed = doc.headings[headingStack.back()];
          closed.endLine = (ln > 0) ? (ln - 1) : 0;
          closed.endByte = lines[ln].startByte;
          headingStack.pop_back();
        }

        OrgHeading h;
        parseHeadingLine(line, ln, lines[ln].startByte, doc.todoKeywords, h);
        h.parentIndex = headingStack.empty() ? -1 : static_cast<int>(headingStack.back());
        const size_t idx = doc.headings.size();
        doc.headings.push_back(std::move(h));
        headingStack.push_back(idx);
        continue;
      }
    }

    if (inDrawer) {
      if (isOrgDrawerEnd(line)) {
        if (ln > drawerStart) {
          doc.foldRanges.push_back(OrgFoldRange{
              drawerStart, ln, headingStack.size(), OrgFoldKind::Drawer,
              ":" + drawerName + ":"});
        }
        inDrawer = false;
      }
      continue;
    }

    // Check block opener (`#+begin_<type>`) or drawer opener (`:NAME:`).
    std::string btype;
    if (parseOrgBlockBegin(line, &btype)) {
      activeBlockType = std::move(btype);
      activeBlockStart = ln;
      continue;
    }

    std::string dname;
    if (parseOrgDrawerBegin(line, &dname)) {
      inDrawer = true;
      drawerStart = ln;
      drawerName = std::move(dname);
      continue;
    }
  }

  // Close remaining open headings at EOF.
  while (!headingStack.empty()) {
    auto& closed = doc.headings[headingStack.back()];
    closed.endLine = lastLineIdx;
    closed.endByte = totalBytes;
    headingStack.pop_back();
  }

  // Add multi-line heading fold ranges.
  for (const auto& h : doc.headings) {
    if (h.endLine > h.startLine) {
      doc.foldRanges.push_back(OrgFoldRange{
          h.startLine, h.endLine, (h.level > 0) ? (h.level - 1) : 0,
          OrgFoldKind::Heading, h.formattedOutlineLabel()});
    }
  }

  std::sort(doc.foldRanges.begin(), doc.foldRanges.end(),
            [](const OrgFoldRange& a, const OrgFoldRange& b) {
              if (a.startLine != b.startLine) return a.startLine < b.startLine;
              return a.endLine > b.endLine;
            });

  return doc;
}

}  // namespace gridlock::core::org
