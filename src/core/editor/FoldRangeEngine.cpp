/**
 * @file FoldTree.cpp
 * @brief Pure C++23 (Qt-free) implementation of `FoldRangeEngine` and hierarchical `FoldTree`.
 */

#include "FoldTree.hpp"

#include "StickyScopeResolver.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::editor {

namespace {

[[nodiscard]] bool is_space(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\r';
}

[[nodiscard]] bool is_ident_char(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalnum(u) != 0 || c == '_';
}

[[nodiscard]] std::string_view trim_sv(std::string_view sv) noexcept {
  while (!sv.empty() && is_space(sv.front())) sv.remove_prefix(1);
  while (!sv.empty() && is_space(sv.back())) sv.remove_suffix(1);
  return sv;
}

[[nodiscard]] char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool starts_with_ci(std::string_view s, std::string_view kw) noexcept {
  if (s.size() < kw.size()) return false;
  for (size_t i = 0; i < kw.size(); ++i) {
    if (ascii_lower(s[i]) != ascii_lower(kw[i])) return false;
  }
  return s.size() == kw.size() || !is_ident_char(s[kw.size()]);
}

[[nodiscard]] bool contains_word(std::string_view s, std::string_view kw) noexcept {
  size_t pos = 0;
  while ((pos = s.find(kw, pos)) != std::string_view::npos) {
    const bool okL = (pos == 0) || !is_ident_char(s[pos - 1]);
    const bool okR = (pos + kw.size() >= s.size()) || !is_ident_char(s[pos + kw.size()]);
    if (okL && okR) return true;
    pos += kw.size();
  }
  return false;
}

[[nodiscard]] std::vector<std::string_view> split_lines_sv(std::string_view text) {
  std::vector<std::string_view> lines;
  size_t start = 0;
  while (start <= text.size()) {
    const size_t nl = text.find('\n', start);
    if (nl == std::string_view::npos) {
      lines.push_back(text.substr(start));
      break;
    }
    lines.push_back(text.substr(start, nl - start));
    start = nl + 1;
  }
  return lines;
}

FoldSpanKind mapScopeKind(StickyScopeKind k) noexcept {
  switch (k) {
    case StickyScopeKind::Namespace:
      return FoldSpanKind::Namespace;
    case StickyScopeKind::Class:
    case StickyScopeKind::Struct:
      return FoldSpanKind::ClassOrStruct;
    case StickyScopeKind::Function:
      return FoldSpanKind::Function;
    case StickyScopeKind::ForLoop:
    case StickyScopeKind::WhileLoop:
      return FoldSpanKind::ControlFlow;
  }
  return FoldSpanKind::Block;
}

void normalizeAndComputeDepths(std::vector<FoldSpan>* spans) {
  if (!spans || spans->empty()) return;

  std::unordered_map<size_t, FoldSpan> byStart;
  byStart.reserve(spans->size());
  for (const FoldSpan& s : *spans) {
    if (s.end_line <= s.start_line) continue;
    auto it = byStart.find(s.start_line);
    if (it == byStart.end() || s.end_line > it->second.end_line) {
      if (it != byStart.end()) {
        FoldSpan merged = s;
        merged.collapsed = merged.collapsed || it->second.collapsed;
        it->second = merged;
      } else {
        byStart.emplace(s.start_line, s);
      }
    } else if (s.collapsed) {
      it->second.collapsed = true;
    }
  }

  spans->clear();
  spans->reserve(byStart.size());
  for (auto& [_, sp] : byStart) spans->push_back(sp);

  std::sort(spans->begin(), spans->end(), [](const FoldSpan& a, const FoldSpan& b) {
    if (a.start_line != b.start_line) return a.start_line < b.start_line;
    return a.end_line > b.end_line;
  });

  std::vector<size_t> activeEndStack;
  for (FoldSpan& s : *spans) {
    while (!activeEndStack.empty() && activeEndStack.back() < s.start_line) {
      activeEndStack.pop_back();
    }
    s.depth = activeEndStack.size();
    activeEndStack.push_back(s.end_line);
  }
}

enum class PpDirective : uint8_t {
  None,
  RegionOpen,
  RegionClose,
  IfOpen,
  Branch,
  Endif,
};

[[nodiscard]] PpDirective matchPreprocessorDirective(std::string_view line) noexcept {
  std::string_view t = trim_sv(line);
  if (t.empty() || t.front() != '#') return PpDirective::None;
  t.remove_prefix(1);
  t = trim_sv(t);
  if (starts_with_ci(t, "pragma")) {
    t = trim_sv(t.substr(6));
    if (starts_with_ci(t, "region")) return PpDirective::RegionOpen;
    if (starts_with_ci(t, "endregion")) return PpDirective::RegionClose;
    return PpDirective::None;
  }
  if (starts_with_ci(t, "region")) return PpDirective::RegionOpen;
  if (starts_with_ci(t, "endregion")) return PpDirective::RegionClose;
  if (starts_with_ci(t, "ifdef") || starts_with_ci(t, "ifndef") || starts_with_ci(t, "if")) {
    return PpDirective::IfOpen;
  }
  if (starts_with_ci(t, "elifdef") || starts_with_ci(t, "elifndef") ||
      starts_with_ci(t, "elif") || starts_with_ci(t, "else")) {
    return PpDirective::Branch;
  }
  if (starts_with_ci(t, "endif")) return PpDirective::Endif;
  return PpDirective::None;
}

FoldSpanKind classifyCppHeader(const std::vector<std::string_view>& lines, size_t startLn) noexcept {
  if (startLn >= lines.size()) return FoldSpanKind::Block;
  std::string probe(trim_sv(lines[startLn]));
  if (probe == "{" && startLn > 0) {
    probe = std::string(trim_sv(lines[startLn - 1])) + " {";
  }
  if (contains_word(probe, "namespace")) return FoldSpanKind::Namespace;
  if (contains_word(probe, "class") || contains_word(probe, "struct") ||
      contains_word(probe, "enum") || contains_word(probe, "union")) {
    return FoldSpanKind::ClassOrStruct;
  }
  const std::string_view pv = trim_sv(probe);
  if (starts_with_ci(pv, "if") || starts_with_ci(pv, "else") || starts_with_ci(pv, "for") ||
      starts_with_ci(pv, "while") || starts_with_ci(pv, "do") || starts_with_ci(pv, "switch") ||
      starts_with_ci(pv, "try") || starts_with_ci(pv, "catch")) {
    return FoldSpanKind::ControlFlow;
  }
  if (pv.find('(') != std::string_view::npos) return FoldSpanKind::Function;
  return FoldSpanKind::Block;
}

struct PpFrame {
  size_t open_line = 0;
  size_t branch_line = 0;
};

std::vector<FoldSpan> extractCppLexicalAndPreprocessor(const std::vector<std::string_view>& lines) {
  std::vector<FoldSpan> out;
  std::vector<size_t> braceStack;
  std::vector<size_t> regionStack;
  std::vector<PpFrame> ppStack;

  bool inBlockComment = false;
  size_t blockCommentStart = 0;
  bool hasLineCommentRun = false;
  size_t lineCommentStart = 0;
  size_t lineCommentEnd = 0;
  bool inRawString = false;
  std::string rawDelim;

  auto flushCommentRun = [&]() {
    if (hasLineCommentRun && lineCommentEnd > lineCommentStart) {
      out.push_back(FoldSpan{lineCommentStart, lineCommentEnd, 0, FoldSpanKind::Comment, false});
    }
    hasLineCommentRun = false;
  };

  for (size_t ln = 0; ln < lines.size(); ++ln) {
    const std::string_view line = lines[ln];
    const std::string_view trimmed = trim_sv(line);

    if (!inBlockComment && !inRawString) {
      if (trimmed.size() >= 2 && trimmed[0] == '/' && trimmed[1] == '/') {
        if (!hasLineCommentRun) {
          hasLineCommentRun = true;
          lineCommentStart = ln;
        }
        lineCommentEnd = ln;
        continue;
      }
      flushCommentRun();

      switch (matchPreprocessorDirective(trimmed)) {
        case PpDirective::RegionOpen:
          regionStack.push_back(ln);
          continue;
        case PpDirective::RegionClose:
          if (!regionStack.empty()) {
            const size_t s = regionStack.back();
            regionStack.pop_back();
            if (ln > s) out.push_back(FoldSpan{s, ln, 0, FoldSpanKind::Region, false});
          }
          continue;
        case PpDirective::IfOpen:
          ppStack.push_back(PpFrame{ln, ln});
          continue;
        case PpDirective::Branch:
          if (!ppStack.empty()) {
            PpFrame& top = ppStack.back();
            if (top.branch_line != top.open_line && ln > top.branch_line + 1) {
              out.push_back(FoldSpan{top.branch_line, ln - 1, 0, FoldSpanKind::Preprocessor, false});
            }
            top.branch_line = ln;
          }
          continue;
        case PpDirective::Endif:
          if (!ppStack.empty()) {
            const PpFrame fr = ppStack.back();
            ppStack.pop_back();
            if (ln > fr.open_line) {
              out.push_back(FoldSpan{fr.open_line, ln, 0, FoldSpanKind::Preprocessor, false});
            }
            if (fr.branch_line != fr.open_line && ln > fr.branch_line) {
              out.push_back(FoldSpan{fr.branch_line, ln, 0, FoldSpanKind::Preprocessor, false});
            }
          }
          continue;
        case PpDirective::None:
          break;
      }
    }

    bool inString = false;
    bool inChar = false;
    for (size_t i = 0; i < line.size(); ++i) {
      const char c = line[i];

      if (inRawString) {
        if (c == ')') {
          const std::string closeSeq = ")" + rawDelim + "\"";
          if (i + closeSeq.size() <= line.size() &&
              line.substr(i, closeSeq.size()) == closeSeq) {
            inRawString = false;
            rawDelim.clear();
            i += closeSeq.size() - 1;
          }
        }
        continue;
      }

      if (inBlockComment) {
        if (c == '*' && i + 1 < line.size() && line[i + 1] == '/') {
          inBlockComment = false;
          if (ln > blockCommentStart) {
            out.push_back(FoldSpan{blockCommentStart, ln, 0, FoldSpanKind::Comment, false});
          }
          ++i;
        }
        continue;
      }

      if (inString) {
        if (c == '\\') ++i;
        else if (c == '"') inString = false;
        continue;
      }
      if (inChar) {
        if (c == '\\') ++i;
        else if (c == '\'') inChar = false;
        continue;
      }

      if (c == '/' && i + 1 < line.size()) {
        if (line[i + 1] == '/') break;
        if (line[i + 1] == '*') {
          inBlockComment = true;
          blockCommentStart = ln;
          ++i;
          continue;
        }
      }

      if (c == 'R' && i + 1 < line.size() && line[i + 1] == '"') {
        const bool prevIdent = (i > 0) && is_ident_char(line[i - 1]);
        if (!prevIdent) {
          const size_t openParen = line.find('(', i + 2);
          if (openParen != std::string_view::npos && openParen - (i + 2) <= 16) {
            const std::string_view cand = line.substr(i + 2, openParen - (i + 2));
            bool ok = true;
            for (char dc : cand) {
              if (is_space(dc) || dc == '\\' || dc == '(' || dc == ')') {
                ok = false;
                break;
              }
            }
            if (ok) {
              inRawString = true;
              rawDelim.assign(cand);
              i = openParen;
              continue;
            }
          }
        }
      }

      if (c == '"') { inString = true; continue; }
      if (c == '\'') { inChar = true; continue; }

      if (c == '{') {
        braceStack.push_back(ln);
      } else if (c == '}') {
        if (!braceStack.empty()) {
          const size_t s = braceStack.back();
          braceStack.pop_back();
          if (ln > s) out.push_back(FoldSpan{s, ln, 0, classifyCppHeader(lines, s), false});
        }
      }
    }
  }
  flushCommentRun();
  return out;
}

std::string stripFortranLine(std::string_view line) {
  std::string out;
  out.reserve(line.size());
  char quote = '\0';
  for (size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (quote != '\0') {
      if (c == quote) {
        if (i + 1 < line.size() && line[i + 1] == quote) ++i;
        else quote = '\0';
      }
      out.push_back(' ');
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
      out.push_back(' ');
      continue;
    }
    if (c == '!') break;
    out.push_back(c);
  }
  return out;
}

std::string_view stripFortranLabelPrefix(std::string_view sv) noexcept {
  sv = trim_sv(sv);
  size_t i = 0;
  while (i < sv.size() && std::isdigit(static_cast<unsigned char>(sv[i])) != 0) ++i;
  if (i > 0 && i < sv.size() && is_space(sv[i])) sv = trim_sv(sv.substr(i));
  size_t idEnd = 0;
  if (!sv.empty() && (std::isalpha(static_cast<unsigned char>(sv[0])) != 0 || sv[0] == '_')) {
    while (idEnd < sv.size() && is_ident_char(sv[idEnd])) ++idEnd;
    size_t col = idEnd;
    while (col < sv.size() && is_space(sv[col])) ++col;
    if (col < sv.size() && sv[col] == ':' && (col + 1 >= sv.size() || sv[col + 1] != ':')) {
      sv = trim_sv(sv.substr(col + 1));
    }
  }
  return sv;
}

enum class FortKind : uint8_t {
  Any,
  Program,
  Module,
  Subroutine,
  Function,
  Type,
  Interface,
  Do,
  If,
  Select,
};

FoldSpanKind mapFortKind(FortKind k) noexcept {
  switch (k) {
    case FortKind::Program:
    case FortKind::Module:
      return FoldSpanKind::Namespace;
    case FortKind::Subroutine:
    case FortKind::Function:
    case FortKind::Interface:
      return FoldSpanKind::Function;
    case FortKind::Type:
      return FoldSpanKind::ClassOrStruct;
    case FortKind::Do:
    case FortKind::If:
    case FortKind::Select:
      return FoldSpanKind::ControlFlow;
    case FortKind::Any:
      return FoldSpanKind::Block;
  }
  return FoldSpanKind::Block;
}

std::vector<FoldSpan> extractFortranSpans(const std::vector<std::string_view>& lines) {
  std::vector<FoldSpan> out;
  std::vector<std::pair<size_t, FortKind>> stack;
  std::vector<PpFrame> ppStack;
  bool hasCommentRun = false;
  size_t commentStart = 0;
  size_t commentEnd = 0;

  auto flushCommentRun = [&]() {
    if (hasCommentRun && commentEnd > commentStart) {
      out.push_back(FoldSpan{commentStart, commentEnd, 0, FoldSpanKind::Comment, false});
    }
    hasCommentRun = false;
  };

  auto popMatching = [&](FortKind expected, size_t endLn) {
    if (stack.empty()) return;
    size_t idx = stack.size();
    if (expected == FortKind::Any) {
      idx = stack.size() - 1;
    } else {
      for (size_t i = stack.size(); i-- > 0;) {
        if (stack[i].second == expected) {
          idx = i;
          break;
        }
      }
    }
    if (idx >= stack.size()) return;
    const auto [startLn, fk] = stack[idx];
    stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(idx));
    if (endLn > startLn) out.push_back(FoldSpan{startLn, endLn, 0, mapFortKind(fk), false});
  };

  for (size_t ln = 0; ln < lines.size(); ++ln) {
    const std::string_view rawTrim = trim_sv(lines[ln]);
    if (!rawTrim.empty() && rawTrim.front() == '!') {
      if (!hasCommentRun) {
        hasCommentRun = true;
        commentStart = ln;
      }
      commentEnd = ln;
      continue;
    }
    flushCommentRun();

    switch (matchPreprocessorDirective(rawTrim)) {
      case PpDirective::IfOpen:
        ppStack.push_back(PpFrame{ln, ln});
        continue;
      case PpDirective::Branch:
        if (!ppStack.empty()) {
          PpFrame& top = ppStack.back();
          if (top.branch_line != top.open_line && ln > top.branch_line + 1) {
            out.push_back(FoldSpan{top.branch_line, ln - 1, 0, FoldSpanKind::Preprocessor, false});
          }
          top.branch_line = ln;
        }
        continue;
      case PpDirective::Endif:
        if (!ppStack.empty()) {
          const PpFrame fr = ppStack.back();
          ppStack.pop_back();
          if (ln > fr.open_line) {
            out.push_back(FoldSpan{fr.open_line, ln, 0, FoldSpanKind::Preprocessor, false});
          }
          if (fr.branch_line != fr.open_line && ln > fr.branch_line) {
            out.push_back(FoldSpan{fr.branch_line, ln, 0, FoldSpanKind::Preprocessor, false});
          }
        }
        continue;
      default:
        break;
    }

    const std::string stripped = stripFortranLine(lines[ln]);
    std::string_view clean = stripFortranLabelPrefix(stripped);
    if (clean.empty()) continue;

    if (starts_with_ci(clean, "end")) {
      std::string_view rest = trim_sv(clean.substr(3));
      FortKind fk = FortKind::Any;
      if (starts_with_ci(rest, "program")) fk = FortKind::Program;
      else if (starts_with_ci(rest, "module")) fk = FortKind::Module;
      else if (starts_with_ci(rest, "subroutine")) fk = FortKind::Subroutine;
      else if (starts_with_ci(rest, "function")) fk = FortKind::Function;
      else if (starts_with_ci(rest, "type")) fk = FortKind::Type;
      else if (starts_with_ci(rest, "interface")) fk = FortKind::Interface;
      else if (starts_with_ci(rest, "do")) fk = FortKind::Do;
      else if (starts_with_ci(rest, "if")) fk = FortKind::If;
      else if (starts_with_ci(rest, "select")) fk = FortKind::Select;
      else if (!rest.empty()) fk = FortKind::Any;
      if (rest.empty() || fk != FortKind::Any) {
        popMatching(fk, ln);
        continue;
      }
    }

    if (starts_with_ci(clean, "program")) {
      stack.emplace_back(ln, FortKind::Program);
    } else if (starts_with_ci(clean, "module")) {
      const std::string_view afterMod = trim_sv(clean.substr(6));
      if (!afterMod.empty() && !starts_with_ci(afterMod, "procedure")) {
        stack.emplace_back(ln, FortKind::Module);
      }
    } else if (starts_with_ci(clean, "subroutine") ||
               contains_word(clean, "subroutine") || contains_word(clean, "SUBROUTINE") ||
               ([&]() {
                 std::string low(clean);
                 for (char& ch : low) ch = ascii_lower(ch);
                 return contains_word(low, "subroutine");
               })()) {
      stack.emplace_back(ln, FortKind::Subroutine);
    } else if (([&]() {
                 std::string low(clean);
                 for (char& ch : low) ch = ascii_lower(ch);
                 return contains_word(low, "function");
               })()) {
      stack.emplace_back(ln, FortKind::Function);
    } else if (starts_with_ci(clean, "type")) {
      const std::string_view afterType = trim_sv(clean.substr(4));
      if (afterType.empty() || afterType.front() != '(') {
        stack.emplace_back(ln, FortKind::Type);
      }
    } else if (starts_with_ci(clean, "interface") ||
               (starts_with_ci(clean, "abstract") &&
                starts_with_ci(trim_sv(clean.substr(8)), "interface"))) {
      stack.emplace_back(ln, FortKind::Interface);
    } else if (starts_with_ci(clean, "do")) {
      stack.emplace_back(ln, FortKind::Do);
    } else if (starts_with_ci(clean, "if")) {
      std::string low(clean);
      for (char& ch : low) ch = ascii_lower(ch);
      if (low.size() >= 4 && contains_word(low, "then")) {
        stack.emplace_back(ln, FortKind::If);
      }
    } else if (starts_with_ci(clean, "select")) {
      const std::string_view afterSel = trim_sv(clean.substr(6));
      if (starts_with_ci(afterSel, "case") || starts_with_ci(afterSel, "type") ||
          starts_with_ci(afterSel, "rank")) {
        stack.emplace_back(ln, FortKind::Select);
      }
    }
  }
  flushCommentRun();
  return out;
}

}  // namespace

std::vector<FoldSpan> FoldRangeEngine::extract_from_text(std::string_view text,
                                                         FoldSourceLanguage language) {
  if (text.empty() || language == FoldSourceLanguage::PlainText) return {};
  const std::vector<std::string_view> lines = split_lines_sv(text);
  std::vector<FoldSpan> spans = (language == FoldSourceLanguage::Fortran)
                                    ? extractFortranSpans(lines)
                                    : extractCppLexicalAndPreprocessor(lines);
  normalizeAndComputeDepths(&spans);
  return spans;
}

std::vector<FoldSpan> FoldRangeEngine::extract(const PieceTable& table,
                                               FoldSourceLanguage language) {
  if (table.empty() || language == FoldSourceLanguage::PlainText) return {};
  const std::string utf8 = table.text();
  const FoldSourceLanguage effectiveLang =
      (language == FoldSourceLanguage::Auto) ? FoldSourceLanguage::Cpp : language;

  std::vector<FoldSpan> spans = extract_from_text(utf8, effectiveLang);

  // Enrich C/C++ spans with AST scope nodes (`StickyScopeResolver`) so multi-line signatures
  // whose `{` sits on the following line fold from their AST header line.
  if (effectiveLang == FoldSourceLanguage::Cpp) {
    std::unordered_map<size_t, size_t> indexByStart;
    indexByStart.reserve(spans.size());
    for (size_t i = 0; i < spans.size(); ++i) {
      indexByStart.emplace(spans[i].start_line, i);
    }
    const auto astScopes = StickyScopeResolver::extract_scopes(table);
    for (const StickyScopeRange& sc : astScopes) {
      if (sc.end_line <= sc.start_line) continue;
      const auto it = indexByStart.find(sc.start_line);
      if (it != indexByStart.end()) {
        spans[it->second].kind = mapScopeKind(sc.kind);
        if (sc.end_line > spans[it->second].end_line) {
          spans[it->second].end_line = sc.end_line;
        }
      } else {
        const auto braceLineIt = indexByStart.find(sc.start_line + 1);
        if (braceLineIt != indexByStart.end() &&
            spans[braceLineIt->second].end_line == sc.end_line) {
          spans[braceLineIt->second].start_line = sc.start_line;
          spans[braceLineIt->second].kind = mapScopeKind(sc.kind);
        } else {
          spans.push_back(FoldSpan{
              .start_line = sc.start_line,
              .end_line = sc.end_line,
              .depth = 0,
              .kind = mapScopeKind(sc.kind),
              .collapsed = false,
          });
        }
      }
    }
    normalizeAndComputeDepths(&spans);
  }
  return spans;
}

std::vector<FoldSpan> FoldRangeEngine::merge_lsp_fallback(
    std::vector<FoldSpan> primary,
    const std::vector<FoldSpan>& lsp_spans) {
  if (lsp_spans.empty()) return primary;
  std::unordered_set<size_t> existing;
  existing.reserve(primary.size());
  for (const auto& s : primary) existing.insert(s.start_line);
  for (const auto& ls : lsp_spans) {
    if (ls.end_line > ls.start_line && !existing.contains(ls.start_line)) {
      primary.push_back(ls);
      existing.insert(ls.start_line);
    }
  }
  normalizeAndComputeDepths(&primary);
  return primary;
}

}  // namespace gridlock::core::editor
