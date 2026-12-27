/**
 * @file MakefileParser.cpp
 * @brief Zero-regex structural AST parser for GNU Make / Makefile documents.
 */

#include "MakefileParser.hpp"

#include <algorithm>
#include <array>
#include <stack>

namespace gridlock::core::refactor::makefile {

namespace {

inline bool isSpace(char c) noexcept { return c == ' ' || c == '\t'; }
inline bool isAsciiAlpha(char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
inline bool isAsciiDigit(char c) noexcept { return c >= '0' && c <= '9'; }

constexpr std::array<std::string_view, 17> kSpecialTargets = {
    ".DEFAULT", ".DELETE_ON_ERROR", ".EXPORT_ALL_VARIABLES", ".IGNORE", ".INTERMEDIATE",
    ".LOW_RESOLUTION_TIME", ".NOTINTERMEDIATE", ".NOTPARALLEL", ".ONESHELL", ".PHONY", ".POSIX",
    ".PRECIOUS", ".SECONDARY", ".SECONDEXPANSION", ".SILENT", ".SUFFIXES", ".WAIT",
};

constexpr std::array<std::string_view, 39> kBuiltinFunctions = {
    "abspath", "addprefix", "addsuffix", "and", "basename", "call", "dir", "error", "eval", "file",
    "filter", "filter-out", "findstring", "firstword", "flavor", "foreach", "guile", "if", "info",
    "intcmp", "join", "lastword", "let", "notdir", "or", "origin", "patsubst", "realpath", "shell",
    "sort", "strip", "subst", "suffix", "value", "warning", "wildcard", "word", "wordlist", "words",
};

bool isBuiltinFunc(std::string_view w) noexcept {
  return std::binary_search(kBuiltinFunctions.begin(), kBuiltinFunctions.end(), w);
}

bool isAutoVar(std::string_view s) noexcept {
  if (s.size() == 1) {
    const char c = s[0];
    return c == '@' || c == '<' || c == '^' || c == '+' || c == '?' || c == '*' || c == '|' ||
           c == '%';
  }
  if (s.size() == 2 && (s[1] == 'D' || s[1] == 'F')) {
    return isAutoVar(s.substr(0, 1));
  }
  return false;
}

bool hasOddTrailingBackslashes(std::string_view s) noexcept {
  std::size_t n = 0;
  for (std::size_t i = s.size(); i > 0 && s[i - 1] == '\\'; --i) ++n;
  return (n % 2) == 1;
}

std::size_t findUnescapedHash(std::string_view line) noexcept {
  for (std::size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '#') {
      std::size_t bs = 0;
      for (std::size_t k = i; k > 0 && line[k - 1] == '\\'; --k) ++bs;
      if ((bs % 2) == 0) return i;
    }
  }
  return line.size();
}

struct LineSlice {
  std::size_t start = 0;
  std::size_t contentEnd = 0;  // Excluding \r / \n
  std::size_t fullEnd = 0;     // Including \r\n or \n
  std::size_t lineIndex = 0;
};

std::vector<LineSlice> splitLines(std::string_view src) {
  std::vector<LineSlice> lines;
  std::size_t pos = 0;
  std::size_t idx = 0;
  while (pos < src.size()) {
    const std::size_t nl = src.find('\n', pos);
    const std::size_t fullEnd = (nl == std::string_view::npos) ? src.size() : (nl + 1);
    std::size_t contentEnd = (nl == std::string_view::npos) ? src.size() : nl;
    if (contentEnd > pos && src[contentEnd - 1] == '\r') --contentEnd;
    lines.push_back(LineSlice{pos, contentEnd, fullEnd, idx++});
    pos = fullEnd;
  }
  return lines;
}

struct TopOp {
  std::size_t pos = std::string_view::npos;
  std::size_t len = 0;
  bool isAssign = false;
};

TopOp findFirstOp(std::string_view s, std::size_t start, std::size_t end) noexcept {
  int pDepth = 0;
  int bDepth = 0;
  for (std::size_t i = start; i < end; ++i) {
    const char c = s[i];
    if (c == '\\' && i + 1 < end) { ++i; continue; }
    if (c == '$' && i + 1 < end) {
      if (s[i + 1] == '(') { ++pDepth; ++i; continue; }
      if (s[i + 1] == '{') { ++bDepth; ++i; continue; }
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
    if (c == ':' && i + 3 < end && s[i + 1] == ':' && s[i + 2] == ':' && s[i + 3] == '=') {
      return TopOp{i, 4, true};
    }
    if (c == ':' && i + 2 < end && s[i + 1] == ':' && s[i + 2] == '=') return TopOp{i, 3, true};
    if ((c == ':' || c == '?' || c == '+' || c == '!') && i + 1 < end && s[i + 1] == '=') {
      return TopOp{i, 2, true};
    }
    if (c == '=') return TopOp{i, 1, true};
    if (c == '&' && i + 1 < end && s[i + 1] == ':') return TopOp{i, 2, false};
    if (c == ':') {
      return TopOp{i, (i + 1 < end && s[i + 1] == ':') ? 2u : 1u, false};
    }
  }
  return {};
}

std::size_t skipSpaces(std::string_view s, std::size_t i, std::size_t end) noexcept {
  while (i < end && isSpace(s[i])) ++i;
  return i;
}

std::size_t readWordEnd(std::string_view s, std::size_t i, std::size_t end) noexcept {
  while (i < end && !isSpace(s[i]) && s[i] != ':' && s[i] != '=' && s[i] != '(' && s[i] != ')' &&
         s[i] != ';' && s[i] != '|') {
    ++i;
  }
  return i;
}

void scanExpansionsInRange(std::string_view src,
                           std::size_t start,
                           std::size_t end,
                           bool inRecipe,
                           bool inDefine,
                           MakefileDocument& doc,
                           int depth = 0) {
  if (depth > 8) return;
  std::size_t i = start;
  while (i < end) {
    if (src[i] != '$') {
      ++i;
      continue;
    }
    if (i + 1 >= end) break;
    const char next = src[i + 1];
    if (next == '$') {
      i += 2;
      continue;
    }
    if (next == '(' || next == '{') {
      const char openCh = next;
      const char closeCh = (openCh == '(') ? ')' : '}';
      std::size_t j = i + 2;
      int nest = 1;
      while (j < end && nest > 0) {
        if (src[j] == openCh) ++nest;
        else if (src[j] == closeCh) {
          --nest;
          if (nest == 0) break;
        }
        ++j;
      }
      const std::size_t bodyStart = i + 2;
      const std::size_t bodyEnd = j;
      const std::size_t fullEnd = (j < end) ? (j + 1) : end;
      const std::string_view body = src.substr(bodyStart, bodyEnd - bodyStart);

      // Check for built-in function call (notably `$(call FUNC,arg1,arg2)`).
      std::size_t fnEnd = bodyStart;
      while (fnEnd < bodyEnd && !isSpace(src[fnEnd]) && src[fnEnd] != ',' && src[fnEnd] != ':') {
        ++fnEnd;
      }
      const std::string_view fnName = src.substr(bodyStart, fnEnd - bodyStart);
      if (fnEnd < bodyEnd && isSpace(src[fnEnd]) && isBuiltinFunc(fnName)) {
        if (fnName == "call") {
          const std::size_t argStart = skipSpaces(src, fnEnd, bodyEnd);
          // Split arguments by top-level `,` inside `$(call ...)`.
          std::vector<SyntaxSpan> parts;
          std::size_t seg = argStart;
          int pN = 0;
          int bN = 0;
          for (std::size_t k = argStart; k < bodyEnd; ++k) {
            const char ch = src[k];
            if (ch == '(') ++pN;
            else if (ch == ')' && pN > 0) --pN;
            else if (ch == '{') ++bN;
            else if (ch == '}' && bN > 0) --bN;
            else if (ch == ',' && pN == 0 && bN == 0) {
              parts.push_back(SyntaxSpan{seg, k, 0, 0});
              seg = k + 1;
            }
          }
          if (argStart < bodyEnd) parts.push_back(SyntaxSpan{seg, bodyEnd, 0, 0});
          if (!parts.empty()) {
            // Trim whitespace on the macro name part.
            std::size_t ns = parts[0].start;
            std::size_t ne = parts[0].end;
            while (ns < ne && isSpace(src[ns])) ++ns;
            while (ne > ns && isSpace(src[ne - 1])) --ne;
            const std::string_view macro = src.substr(ns, ne - ns);
            if (isValidMakeVarName(macro)) {
              MakeCallSite cs;
              cs.funcName = std::string(macro);
              cs.funcNameSpan = SyntaxSpan{ns, ne, 0, 0};
              cs.fullSpan = SyntaxSpan{i, fullEnd, 0, 0};
              cs.inRecipe = inRecipe;
              for (std::size_t a = 1; a < parts.size(); ++a) cs.argSpans.push_back(parts[a]);
              doc.callSites.push_back(std::move(cs));

              MakeVarRef ref;
              ref.name = std::string(macro);
              ref.nameSpan = SyntaxSpan{ns, ne, 0, 0};
              ref.fullSpan = SyntaxSpan{i, fullEnd, 0, 0};
              ref.isCallTarget = true;
              ref.inRecipe = inRecipe;
              ref.inDefine = inDefine;
              doc.varRefs.push_back(std::move(ref));
            }
          }
          scanExpansionsInRange(src, argStart, bodyEnd, inRecipe, inDefine, doc, depth + 1);
        } else {
          scanExpansionsInRange(src, fnEnd, bodyEnd, inRecipe, inDefine, doc, depth + 1);
        }
        i = fullEnd;
        continue;
      }

      // Substitution reference `$(VAR:a=b)` -> extract `VAR` before `:`.
      std::size_t nameEnd = bodyEnd;
      const std::size_t colonInBody = body.find(':');
      if (colonInBody != std::string_view::npos) nameEnd = bodyStart + colonInBody;
      const std::string_view varName = src.substr(bodyStart, nameEnd - bodyStart);
      if (varName.find('$') == std::string_view::npos && !isAutoVar(varName) &&
          isValidMakeVarName(varName)) {
        MakeVarRef ref;
        ref.name = std::string(varName);
        ref.nameSpan = SyntaxSpan{bodyStart, nameEnd, 0, 0};
        ref.fullSpan = SyntaxSpan{i, fullEnd, 0, 0};
        ref.inRecipe = inRecipe;
        ref.inDefine = inDefine;
        doc.varRefs.push_back(std::move(ref));
      } else {
        scanExpansionsInRange(src, bodyStart, bodyEnd, inRecipe, inDefine, doc, depth + 1);
      }
      i = fullEnd;
      continue;
    }

    // Single-character non-auto variable `$V`.
    const std::string_view single = src.substr(i + 1, 1);
    if (!isAutoVar(single) && (isAsciiAlpha(next) || next == '_')) {
      MakeVarRef ref;
      ref.name = std::string(single);
      ref.nameSpan = SyntaxSpan{i + 1, i + 2, 0, 0};
      ref.fullSpan = SyntaxSpan{i, i + 2, 0, 0};
      ref.inRecipe = inRecipe;
      ref.inDefine = inDefine;
      doc.varRefs.push_back(std::move(ref));
    }
    i += 2;
  }
}

void parseTargetWords(std::string_view src,
                      std::size_t start,
                      std::size_t end,
                      bool orderOnly,
                      std::vector<MakeTargetRef>& out) {
  std::size_t i = start;
  while (i < end) {
    i = skipSpaces(src, i, end);
    if (i >= end) break;
    if (src[i] == '|') {
      orderOnly = true;
      ++i;
      continue;
    }
    const std::size_t ws = i;
    int pN = 0;
    int bN = 0;
    while (i < end) {
      const char c = src[i];
      if (c == '(') ++pN;
      else if (c == ')' && pN > 0) --pN;
      else if (c == '{') ++bN;
      else if (c == '}' && bN > 0) --bN;
      else if (pN == 0 && bN == 0 && (isSpace(c) || c == '|')) break;
      ++i;
    }
    const std::string_view tok = src.substr(ws, i - ws);
    if (tok.empty()) continue;
    MakeTargetRef tr;
    tr.name = std::string(tok);
    tr.span = SyntaxSpan{ws, i, 0, 0};
    tr.isPattern = (tok.find('%') != std::string_view::npos);
    tr.isSpecial = isSpecialMakeTarget(tok);
    tr.isOrderOnly = orderOnly;
    out.push_back(std::move(tr));
  }
}

}  // namespace

bool isValidMakeVarName(std::string_view name) noexcept {
  if (name.empty()) return false;
  if (isAutoVar(name)) return false;
  for (char c : name) {
    if (isSpace(c) || c == ':' || c == '#' || c == '=' || c == '$' || c == '(' || c == ')' ||
        c == '{' || c == '}' || c == ',' || c == '\r' || c == '\n') {
      return false;
    }
  }
  return true;
}

bool isValidMakeTargetName(std::string_view name) noexcept {
  if (name.empty() || isSpecialMakeTarget(name)) return false;
  for (char c : name) {
    if (isSpace(c) || c == ':' || c == '#' || c == '=' || c == '$' || c == ';' || c == '|' ||
        c == '\r' || c == '\n') {
      return false;
    }
  }
  return true;
}

bool isSpecialMakeTarget(std::string_view name) noexcept {
  return std::binary_search(kSpecialTargets.begin(), kSpecialTargets.end(), name);
}

std::optional<std::size_t> MakefileDocument::enclosingRuleIndex(std::size_t byteOffset) const noexcept {
  for (std::size_t i = 0; i < rules.size(); ++i) {
    if (byteOffset >= rules[i].fullSpan.start && byteOffset < rules[i].fullSpan.end) return i;
  }
  return std::nullopt;
}

std::optional<std::size_t> MakefileDocument::variableAtOffset(std::size_t byteOffset) const noexcept {
  for (std::size_t i = 0; i < variables.size(); ++i) {
    if (byteOffset >= variables[i].fullSpan.start && byteOffset < variables[i].fullSpan.end) {
      return i;
    }
  }
  return std::nullopt;
}

std::optional<std::size_t> MakefileDocument::defineAtOffset(std::size_t byteOffset) const noexcept {
  for (std::size_t i = 0; i < variables.size(); ++i) {
    if (variables[i].isDefine && byteOffset >= variables[i].fullSpan.start &&
        byteOffset < variables[i].fullSpan.end) {
      return i;
    }
  }
  return std::nullopt;
}

std::optional<std::size_t> MakefileDocument::conditionalAtOffset(std::size_t byteOffset) const noexcept {
  std::optional<std::size_t> best;
  for (std::size_t i = 0; i < conditionals.size(); ++i) {
    const auto& c = conditionals[i];
    if (byteOffset >= c.fullSpan.start && byteOffset < c.fullSpan.end) {
      if (!best.has_value() ||
          (c.fullSpan.end - c.fullSpan.start) <
              (conditionals[*best].fullSpan.end - conditionals[*best].fullSpan.start)) {
        best = i;
      }
    }
  }
  return best;
}

MakefileDocument parseMakefile(std::string_view src) {
  MakefileDocument doc;
  const auto lines = splitLines(src);
  if (lines.empty()) return doc;

  std::optional<std::size_t> activeDefineIdx;
  std::optional<std::size_t> activeRuleIdx;
  bool inContinuation = false;
  bool contIsRecipe = false;
  std::stack<std::size_t> condStack;

  for (std::size_t li = 0; li < lines.size(); ++li) {
    const LineSlice& ls = lines[li];
    const std::string_view rawLine = src.substr(ls.start, ls.contentEnd - ls.start);

    // 1. Inside `define ... endef`
    if (activeDefineIdx.has_value()) {
      const std::size_t cPos = findUnescapedHash(rawLine);
      const std::size_t codeEnd = ls.start + cPos;
      const std::size_t i = skipSpaces(src, ls.start, codeEnd);
      const std::size_t we = readWordEnd(src, i, codeEnd);
      if (src.substr(i, we - i) == "endef" && skipSpaces(src, we, codeEnd) == codeEnd) {
        auto& v = doc.variables[*activeDefineIdx];
        v.defineBodySpan.end = ls.start;
        v.fullSpan.end = ls.fullEnd;
        v.endLine = li;
        activeDefineIdx.reset();
        continue;
      }
      scanExpansionsInRange(src, ls.start, codeEnd, false, true, doc);
      continue;
    }

    // 2. Non-recipe line continuation
    if (inContinuation && !contIsRecipe) {
      const std::size_t cPos = findUnescapedHash(rawLine);
      const std::size_t codeEnd = ls.start + cPos;
      scanExpansionsInRange(src, ls.start, codeEnd, false, false, doc);
      if (!doc.variables.empty() && !activeRuleIdx.has_value()) {
        doc.variables.back().valueSpan.end = codeEnd;
        doc.variables.back().fullSpan.end = ls.fullEnd;
        doc.variables.back().endLine = li;
      }
      inContinuation = (cPos == rawLine.size()) && hasOddTrailingBackslashes(rawLine);
      continue;
    }

    // 3. Recipe line (leading TAB or continued recipe)
    if ((inContinuation && contIsRecipe) || (!rawLine.empty() && rawLine[0] == '\t')) {
      scanExpansionsInRange(src, ls.start, ls.contentEnd, true, false, doc);
      if (activeRuleIdx.has_value()) {
        auto& rule = doc.rules[*activeRuleIdx];
        const std::size_t bodyStart =
            (!rawLine.empty() && rawLine[0] == '\t') ? (ls.start + 1) : ls.start;
        rule.recipes.push_back(MakeRecipeLine{SyntaxSpan{ls.start, ls.fullEnd, 0, 0},
                                              SyntaxSpan{bodyStart, ls.contentEnd, 0, 0}, li});
        rule.fullSpan.end = ls.fullEnd;
        rule.endLine = li;
      }
      const bool cont = hasOddTrailingBackslashes(rawLine);
      inContinuation = cont;
      contIsRecipe = cont;
      continue;
    }

    // Empty or pure-comment line
    const std::size_t cPos = findUnescapedHash(rawLine);
    const std::size_t codeEnd = ls.start + cPos;
    const std::size_t i = skipSpaces(src, ls.start, codeEnd);
    if (i >= codeEnd) {
      inContinuation = false;
      contIsRecipe = false;
      continue;
    }

    const std::size_t we = readWordEnd(src, i, codeEnd);
    const std::string_view firstWord = src.substr(i, we - i);

    // 4. Conditionals (`ifeq`/`ifneq`/`ifdef`/`ifndef`/`else`/`endif`)
    if (firstWord == "ifeq" || firstWord == "ifneq" || firstWord == "ifdef" ||
        firstWord == "ifndef") {
      MakeConditionalBlock cb;
      cb.op = std::string(firstWord);
      cb.opSpan = SyntaxSpan{i, we, 0, 0};
      cb.headerSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
      cb.thenBodySpan = SyntaxSpan{ls.fullEnd, ls.fullEnd, 0, 0};
      cb.fullSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
      cb.startLine = li;
      cb.endLine = li;
      doc.conditionals.push_back(std::move(cb));
      condStack.push(doc.conditionals.size() - 1);
      scanExpansionsInRange(src, we, codeEnd, false, false, doc);
      continue;
    }
    if (firstWord == "else" && !condStack.empty()) {
      auto& cb = doc.conditionals[condStack.top()];
      const std::size_t nextStart = skipSpaces(src, we, codeEnd);
      if (nextStart < codeEnd) cb.hasElseIf = true;
      if (!cb.elseLineSpan.has_value()) {
        cb.thenBodySpan.end = ls.start;
        cb.elseLineSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
        cb.elseBodySpan = SyntaxSpan{ls.fullEnd, ls.fullEnd, 0, 0};
      }
      scanExpansionsInRange(src, we, codeEnd, false, false, doc);
      continue;
    }
    if (firstWord == "endif" && !condStack.empty()) {
      auto& cb = doc.conditionals[condStack.top()];
      if (cb.elseBodySpan.has_value()) cb.elseBodySpan->end = ls.start;
      else cb.thenBodySpan.end = ls.start;
      cb.endifLineSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
      cb.fullSpan.end = ls.fullEnd;
      cb.endLine = li;
      condStack.pop();
      continue;
    }

    // 5. Includes
    if (firstWord == "include" || firstWord == "-include" || firstWord == "sinclude") {
      activeRuleIdx.reset();
      MakeIncludeLine inc;
      inc.directive = std::string(firstWord);
      inc.fullLineSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
      inc.trimmedText = std::string(src.substr(i, codeEnd - i));
      while (!inc.trimmedText.empty() && isSpace(inc.trimmedText.back())) inc.trimmedText.pop_back();
      inc.line = li;
      doc.includes.push_back(std::move(inc));
      scanExpansionsInRange(src, we, codeEnd, false, false, doc);
      continue;
    }

    // 6. Modifiers (`export`, `override`, `private`) + `define` / `undefine` / `unexport`
    std::size_t cur = i;
    bool sawModifier = false;
    while (cur < codeEnd) {
      const std::size_t mEnd = readWordEnd(src, cur, codeEnd);
      const std::string_view w = src.substr(cur, mEnd - cur);
      if (w == "export" || w == "override" || w == "private") {
        sawModifier = true;
        cur = skipSpaces(src, mEnd, codeEnd);
        continue;
      }
      break;
    }
    const std::size_t afterModEnd = readWordEnd(src, cur, codeEnd);
    const std::string_view afterMod = src.substr(cur, afterModEnd - cur);

    if (afterMod == "define") {
      activeRuleIdx.reset();
      const std::size_t nameStart = skipSpaces(src, afterModEnd, codeEnd);
      const TopOp defOp = findFirstOp(src, nameStart, codeEnd);
      std::size_t nameEnd = (defOp.pos != std::string_view::npos && defOp.isAssign) ? defOp.pos : codeEnd;
      while (nameEnd > nameStart && isSpace(src[nameEnd - 1])) --nameEnd;
      MakeVarDecl v;
      v.name = std::string(src.substr(nameStart, nameEnd - nameStart));
      v.nameSpan = SyntaxSpan{nameStart, nameEnd, 0, 0};
      if (defOp.pos != std::string_view::npos && defOp.isAssign) {
        v.op = std::string(src.substr(defOp.pos, defOp.len));
        v.opSpan = SyntaxSpan{defOp.pos, defOp.pos + defOp.len, 0, 0};
      }
      v.isDefine = true;
      v.fullSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
      v.defineBodySpan = SyntaxSpan{ls.fullEnd, ls.fullEnd, 0, 0};
      v.startLine = li;
      v.endLine = li;
      doc.variables.push_back(std::move(v));
      activeDefineIdx = doc.variables.size() - 1;
      continue;
    }

    if (firstWord == "undefine" || firstWord == "unexport" ||
        (sawModifier && findFirstOp(src, cur, codeEnd).pos == std::string_view::npos)) {
      activeRuleIdx.reset();
      std::size_t p = (firstWord == "undefine" || firstWord == "unexport") ? skipSpaces(src, we, codeEnd) : cur;
      while (p < codeEnd) {
        p = skipSpaces(src, p, codeEnd);
        if (p >= codeEnd) break;
        const std::size_t vs = p;
        while (p < codeEnd && !isSpace(src[p])) ++p;
        const std::string_view vn = src.substr(vs, p - vs);
        if (isValidMakeVarName(vn)) {
          doc.directiveVarRefs.push_back(SyntaxSpan{vs, p, 0, 0});
          doc.directiveVarNames.emplace_back(vn);
        }
      }
      continue;
    }

    // 7. Variable assignment vs rule
    const TopOp op = findFirstOp(src, cur, codeEnd);
    if (op.pos == std::string_view::npos) {
      scanExpansionsInRange(src, i, codeEnd, false, false, doc);
      continue;
    }

    if (op.isAssign) {
      activeRuleIdx.reset();
      std::size_t ns = cur;
      std::size_t ne = op.pos;
      while (ne > ns && isSpace(src[ne - 1])) --ne;
      MakeVarDecl v;
      v.name = std::string(src.substr(ns, ne - ns));
      v.nameSpan = SyntaxSpan{ns, ne, 0, 0};
      v.op = std::string(src.substr(op.pos, op.len));
      v.opSpan = SyntaxSpan{op.pos, op.pos + op.len, 0, 0};
      v.valueSpan = SyntaxSpan{op.pos + op.len, codeEnd, 0, 0};
      v.fullSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
      v.startLine = li;
      v.endLine = li;
      doc.variables.push_back(std::move(v));
      scanExpansionsInRange(src, op.pos + op.len, codeEnd, false, false, doc);
      inContinuation = (cPos == rawLine.size()) && hasOddTrailingBackslashes(rawLine);
      contIsRecipe = false;
      continue;
    }

    // Rule line (or `.PHONY:` or target-specific assignment)
    std::vector<MakeTargetRef> targets;
    parseTargetWords(src, i, op.pos, false, targets);
    scanExpansionsInRange(src, i, op.pos, false, false, doc);

    const std::size_t rhsStart = skipSpaces(src, op.pos + op.len, codeEnd);
    // Check target-specific variable assignment
    std::size_t probe = rhsStart;
    while (probe < codeEnd) {
      const std::size_t me = readWordEnd(src, probe, codeEnd);
      const std::string_view w = src.substr(probe, me - probe);
      if (w == "export" || w == "override" || w == "private") {
        probe = skipSpaces(src, me, codeEnd);
        continue;
      }
      break;
    }
    const TopOp rhsOp = findFirstOp(src, probe, codeEnd);
    if (rhsOp.pos != std::string_view::npos && rhsOp.isAssign) {
      activeRuleIdx.reset();
      std::size_t ns = probe;
      std::size_t ne = rhsOp.pos;
      while (ne > ns && isSpace(src[ne - 1])) --ne;
      MakeVarDecl v;
      v.name = std::string(src.substr(ns, ne - ns));
      v.nameSpan = SyntaxSpan{ns, ne, 0, 0};
      v.op = std::string(src.substr(rhsOp.pos, rhsOp.len));
      v.opSpan = SyntaxSpan{rhsOp.pos, rhsOp.pos + rhsOp.len, 0, 0};
      v.valueSpan = SyntaxSpan{rhsOp.pos + rhsOp.len, codeEnd, 0, 0};
      v.fullSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
      v.isTargetSpecific = true;
      v.startLine = li;
      v.endLine = li;
      doc.variables.push_back(std::move(v));
      scanExpansionsInRange(src, rhsOp.pos + rhsOp.len, codeEnd, false, false, doc);
      continue;
    }

    // Check `.PHONY:`
    if (targets.size() == 1 && targets[0].name == ".PHONY") {
      activeRuleIdx.reset();
      MakePhonyRule pr;
      pr.fullLineSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
      pr.listSpan = SyntaxSpan{op.pos + op.len, codeEnd, 0, 0};
      pr.line = li;
      parseTargetWords(src, rhsStart, codeEnd, false, pr.targets);
      doc.phonyRules.push_back(std::move(pr));
      scanExpansionsInRange(src, rhsStart, codeEnd, false, false, doc);
      continue;
    }

    MakeRuleDecl rule;
    rule.targets = std::move(targets);
    rule.colonSpan = SyntaxSpan{op.pos, op.pos + op.len, 0, 0};
    rule.headerSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
    rule.fullSpan = SyntaxSpan{ls.start, ls.fullEnd, 0, 0};
    rule.startLine = li;
    rule.endLine = li;

    std::size_t prereqStart = rhsStart;
    if (rhsOp.pos != std::string_view::npos && !rhsOp.isAssign) {
      rule.isStaticPattern = true;
      prereqStart = skipSpaces(src, rhsOp.pos + rhsOp.len, codeEnd);
    }
    parseTargetWords(src, prereqStart, codeEnd, false, rule.prereqs);
    scanExpansionsInRange(src, rhsStart, codeEnd, false, false, doc);

    doc.rules.push_back(std::move(rule));
    activeRuleIdx = doc.rules.size() - 1;
    inContinuation = (cPos == rawLine.size()) && hasOddTrailingBackslashes(rawLine);
    contIsRecipe = false;
  }

  return doc;
}

}  // namespace gridlock::core::refactor::makefile
