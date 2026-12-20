/**
 * @file HeaderSourceSyntax.cpp
 * @brief Implementation of C/C++ function/method declaration and scope parsing helpers.
 */

#include "HeaderSourceSyntax.hpp"

#include <algorithm>

namespace gridlock::core::refactor::header_source_detail {

using namespace extract_detail;

namespace {

bool isControlOrKeyword(const QString& w) {
  return w == QLatin1String("if") || w == QLatin1String("for") || w == QLatin1String("while") ||
         w == QLatin1String("switch") || w == QLatin1String("catch") || w == QLatin1String("else") ||
         w == QLatin1String("do") || w == QLatin1String("try") || w == QLatin1String("return") ||
         w == QLatin1String("sizeof") || w == QLatin1String("alignof") ||
         w == QLatin1String("decltype") || w == QLatin1String("static_assert") ||
         w == QLatin1String("requires");
}

int findBlockByOpenTok(const std::vector<BraceBlock>& blocks, size_t openTok) {
  for (int i = 0; i < static_cast<int>(blocks.size()); ++i) {
    if (blocks[static_cast<size_t>(i)].openTok == openTok) return i;
  }
  return -1;
}

size_t skipPreprocessorDirective(QByteArrayView src,
                                 const std::vector<Token>& toks,
                                 size_t hashIdx,
                                 size_t limitTok) {
  std::uint64_t pos = toks[hashIdx].end;
  const std::uint64_t n = static_cast<std::uint64_t>(src.size());
  while (pos < n) {
    if (src[static_cast<qsizetype>(pos)] == '\n') {
      // Handle line continuation backslash.
      std::uint64_t prev = pos;
      if (prev > 0 && src[static_cast<qsizetype>(prev - 1)] == '\r') --prev;
      if (prev > 0 && src[static_cast<qsizetype>(prev - 1)] == '\\') {
        ++pos;
        continue;
      }
      ++pos;
      break;
    }
    ++pos;
  }
  size_t i = hashIdx + 1;
  while (i < limitTok && toks[i].begin < pos) ++i;
  return i;
}

bool hasTemplateHeader(const std::vector<Token>& toks, size_t start, size_t end) {
  for (size_t i = start; i < end; ++i) {
    if (isNonCode(toks[i])) continue;
    if (toks[i].kind == TokKind::Ident && toks[i].text == QLatin1String("template")) {
      return true;
    }
    if (toks[i].kind == TokKind::Symbol && toks[i].text == QLatin1String("(")) break;
  }
  return false;
}

std::optional<std::pair<ScopeKind, QStringList>> detectScopeHeader(
    const std::vector<Token>& toks,
    size_t stmtStart,
    size_t braceTok,
    bool* outIsTemplate) {
  *outIsTemplate = hasTemplateHeader(toks, stmtStart, braceTok);
  for (size_t i = stmtStart; i < braceTok; ++i) {
    if (isNonCode(toks[i])) continue;
    if (toks[i].kind == TokKind::Ident && toks[i].text == QLatin1String("namespace")) {
      QStringList names;
      QString current;
      for (size_t k = i + 1; k < braceTok; ++k) {
        if (isNonCode(toks[k])) continue;
        if (toks[k].kind == TokKind::Ident) {
          current = toks[k].text;
        } else if (toks[k].kind == TokKind::Symbol && toks[k].text == QLatin1String("::")) {
          if (!current.isEmpty()) {
            names.append(current);
            current.clear();
          }
        }
      }
      if (!current.isEmpty()) names.append(current);
      return std::make_pair(ScopeKind::Namespace, names);
    }
    if (toks[i].kind == TokKind::Ident &&
        (toks[i].text == QLatin1String("class") || toks[i].text == QLatin1String("struct"))) {
      // Stop before `:` inheritance list; last identifier before `:` (or `{`) is the class name.
      QString className;
      for (size_t k = i + 1; k < braceTok; ++k) {
        if (isNonCode(toks[k])) continue;
        if (toks[k].kind == TokKind::Symbol &&
            (toks[k].text == QLatin1String(":") || toks[k].text == QLatin1String("<"))) {
          break;
        }
        if (toks[k].kind == TokKind::Ident && toks[k].text != QLatin1String("final")) {
          className = toks[k].text;
        }
      }
      if (!className.isEmpty()) {
        return std::make_pair(ScopeKind::ClassOrStruct, QStringList{className});
      }
      return std::nullopt;
    }
    if (toks[i].kind == TokKind::Ident &&
        (toks[i].text == QLatin1String("enum") || toks[i].text == QLatin1String("union"))) {
      return std::nullopt;
    }
    if (toks[i].kind == TokKind::Symbol && toks[i].text == QLatin1String("(")) {
      return std::nullopt;
    }
  }
  return std::nullopt;
}

std::vector<std::pair<size_t, size_t>> splitParamTokenRanges(const std::vector<Token>& toks,
                                                             size_t openParen,
                                                             size_t closeParen) {
  std::vector<std::pair<size_t, size_t>> ranges;
  int angle = 0;
  int paren = 0;
  int bracket = 0;
  int brace = 0;
  size_t start = openParen + 1;
  for (size_t i = openParen + 1; i <= closeParen; ++i) {
    const bool atEnd = (i == closeParen);
    if (!atEnd && !isNonCode(toks[i]) && toks[i].kind == TokKind::Symbol) {
      const QString& s = toks[i].text;
      if (s == QLatin1String("<")) ++angle;
      else if (s == QLatin1String(">") && angle > 0) --angle;
      else if (s == QLatin1String("(")) ++paren;
      else if (s == QLatin1String(")") && paren > 0) --paren;
      else if (s == QLatin1String("[")) ++bracket;
      else if (s == QLatin1String("]") && bracket > 0) --bracket;
      else if (s == QLatin1String("{")) ++brace;
      else if (s == QLatin1String("}") && brace > 0) --brace;
    }
    if (atEnd || (angle == 0 && paren == 0 && bracket == 0 && brace == 0 &&
                  toks[i].kind == TokKind::Symbol && toks[i].text == QLatin1String(","))) {
      size_t f = start;
      while (f < i && isNonCode(toks[f])) ++f;
      if (f < i) ranges.emplace_back(f, i);
      start = i + 1;
    }
  }
  return ranges;
}

QString normalizeParamType(const std::vector<Token>& toks, size_t pf, size_t pe) {
  // Strip default argument `= ...` first.
  int angle = 0;
  int paren = 0;
  int bracket = 0;
  int brace = 0;
  size_t end = pe;
  for (size_t k = pf; k < pe; ++k) {
    if (isNonCode(toks[k])) continue;
    if (toks[k].kind == TokKind::Symbol) {
      const QString& s = toks[k].text;
      if (s == QLatin1String("<")) ++angle;
      else if (s == QLatin1String(">") && angle > 0) --angle;
      else if (s == QLatin1String("(")) ++paren;
      else if (s == QLatin1String(")") && paren > 0) --paren;
      else if (s == QLatin1String("[")) ++bracket;
      else if (s == QLatin1String("]") && bracket > 0) --bracket;
      else if (s == QLatin1String("{")) ++brace;
      else if (s == QLatin1String("}") && brace > 0) --brace;
      else if (angle == 0 && paren == 0 && bracket == 0 && brace == 0 &&
               s == QLatin1String("=")) {
        end = k;
        break;
      }
    }
  }

  std::vector<size_t> codeIdx;
  for (size_t k = pf; k < end; ++k) {
    if (!isNonCode(toks[k])) codeIdx.push_back(k);
  }
  if (codeIdx.empty()) return {};
  if (codeIdx.size() == 1 && toks[codeIdx[0]].kind == TokKind::Ident &&
      toks[codeIdx[0]].text == QLatin1String("void")) {
    return {};
  }

  // Drop trailing parameter name identifier if preceded by a type token (and not a keyword/type).
  if (codeIdx.size() >= 2 && toks[codeIdx.back()].kind == TokKind::Ident &&
      !cppKeywords().contains(toks[codeIdx.back()].text)) {
    const Token& prev = toks[codeIdx[codeIdx.size() - 2]];
    const bool prevIsScope = (prev.kind == TokKind::Symbol && prev.text == QLatin1String("::"));
    if (!prevIsScope) codeIdx.pop_back();
  }

  QString out;
  for (size_t idx : codeIdx) {
    if (!out.isEmpty()) out += QLatin1Char(' ');
    out += toks[idx].text;
  }
  out.replace(QStringLiteral(" :: "), QStringLiteral("::"));
  out.replace(QStringLiteral(" < "), QStringLiteral("<"));
  out.replace(QStringLiteral(" <"), QStringLiteral("<"));
  out.replace(QStringLiteral("< "), QStringLiteral("<"));
  out.replace(QStringLiteral(" >"), QStringLiteral(">"));
  out.replace(QStringLiteral(" &"), QStringLiteral("&"));
  out.replace(QStringLiteral(" *"), QStringLiteral("*"));
  return out.trimmed();
}

bool paramsContainAuto(const std::vector<Token>& toks, size_t openParen, size_t closeParen) {
  for (size_t k = openParen + 1; k < closeParen; ++k) {
    if (!isNonCode(toks[k]) && toks[k].kind == TokKind::Ident &&
        toks[k].text == QLatin1String("auto")) {
      return true;
    }
  }
  return false;
}

std::optional<ParsedFunction> parseStatementAsFunction(const std::vector<Token>& toks,
                                                       const std::vector<BraceBlock>& blocks,
                                                       size_t stmtStart,
                                                       size_t stmtEndTok,
                                                       bool isDefinition,
                                                       std::optional<int> bodyBlockIdx,
                                                       const std::vector<ScopeEntry>& scopes) {
  while (stmtStart < stmtEndTok && isNonCode(toks[stmtStart])) ++stmtStart;
  if (stmtStart >= stmtEndTok) return std::nullopt;

  // Reject `using`, `typedef`, `static_assert`, `friend class`, etc.
  if (toks[stmtStart].kind == TokKind::Ident) {
    const QString& kw = toks[stmtStart].text;
    if (kw == QLatin1String("using") || kw == QLatin1String("typedef") ||
        kw == QLatin1String("static_assert") || kw == QLatin1String("enum") ||
        kw == QLatin1String("union") || isControlOrKeyword(kw)) {
      return std::nullopt;
    }
  }

  // Locate the main parameter list `(...)`, skipping attribute `[[...]]` and `template <...>`.
  size_t scan = stmtStart;
  bool isTemplate = false;
  if (toks[scan].kind == TokKind::Ident && toks[scan].text == QLatin1String("template")) {
    isTemplate = true;
    ++scan;
    while (scan < stmtEndTok && isNonCode(toks[scan])) ++scan;
    if (scan < stmtEndTok && toks[scan].kind == TokKind::Symbol &&
        toks[scan].text == QLatin1String("<")) {
      int angle = 1;
      ++scan;
      while (scan < stmtEndTok && angle > 0) {
        if (!isNonCode(toks[scan]) && toks[scan].kind == TokKind::Symbol) {
          if (toks[scan].text == QLatin1String("<")) ++angle;
          else if (toks[scan].text == QLatin1String(">")) --angle;
        }
        ++scan;
      }
    }
  }

  std::optional<size_t> openP, closeP;
  int angle = 0;
  int bracket = 0;
  for (size_t i = scan; i < stmtEndTok; ++i) {
    if (isNonCode(toks[i])) continue;
    if (toks[i].kind == TokKind::Symbol) {
      const QString& s = toks[i].text;
      if (s == QLatin1String("[")) {
        ++bracket;
      } else if (s == QLatin1String("]") && bracket > 0) {
        --bracket;
      } else if (bracket == 0 && s == QLatin1String("<")) {
        // Don't treat `operator<` / `operator<=` / `operator<<` / `operator<=>` as template angle.
        const auto prev = prevCodeTok(toks, i);
        if (!(prev.has_value() && toks[*prev].kind == TokKind::Ident &&
              toks[*prev].text == QLatin1String("operator"))) {
          ++angle;
        }
      } else if (bracket == 0 && s == QLatin1String(">") && angle > 0) {
        --angle;
      } else if (bracket == 0 && angle == 0 && s == QLatin1String("(")) {
        // Skip `operator()`'s operator symbol `()` and find the real parameter list `(` after it.
        const auto prev = prevCodeTok(toks, i);
        if (prev.has_value() && toks[*prev].kind == TokKind::Ident &&
            toks[*prev].text == QLatin1String("operator")) {
          const auto next = nextCodeTok(toks, i);
          if (next.has_value() && toks[*next].kind == TokKind::Symbol &&
              toks[*next].text == QLatin1String(")")) {
            i = *next;
            continue;
          }
        }
        openP = i;
        int pd = 1;
        for (size_t j = i + 1; j < stmtEndTok; ++j) {
          if (isNonCode(toks[j]) || toks[j].kind != TokKind::Symbol) continue;
          if (toks[j].text == QLatin1String("(")) ++pd;
          else if (toks[j].text == QLatin1String(")")) {
            --pd;
            if (pd == 0) {
              closeP = j;
              break;
            }
          }
        }
        break;
      } else if (bracket == 0 && angle == 0 && s == QLatin1String("=")) {
        // Variable initializer before any `(`, e.g. `int x = foo();`.
        return std::nullopt;
      }
    }
  }
  if (!openP.has_value() || !closeP.has_value()) return std::nullopt;

  // Identify function name and any explicit `A::B::` qualifiers immediately preceding `openP`.
  const auto lastNameTok = prevCodeTok(toks, *openP);
  if (!lastNameTok.has_value() || *lastNameTok < scan) return std::nullopt;

  size_t nameStart = *lastNameTok;
  QString unqualifiedName;
  bool isDestructor = false;

  // Check `operator ...` form.
  bool isOperator = false;
  for (size_t k = *lastNameTok + 1; k > scan; --k) {
    const size_t idx = k - 1;
    if (isNonCode(toks[idx])) continue;
    if (toks[idx].kind == TokKind::Ident && toks[idx].text == QLatin1String("operator")) {
      isOperator = true;
      nameStart = idx;
      unqualifiedName = QStringLiteral("operator");
      for (size_t m = idx + 1; m <= *lastNameTok; ++m) {
        if (!isNonCode(toks[m])) unqualifiedName += toks[m].text;
      }
      break;
    }
    if (toks[idx].kind == TokKind::Symbol && toks[idx].text == QLatin1String("::")) break;
    if (*lastNameTok - idx > 4) break;
  }

  if (!isOperator) {
    if (toks[*lastNameTok].kind != TokKind::Ident) return std::nullopt;
    unqualifiedName = toks[*lastNameTok].text;
    if (isControlOrKeyword(unqualifiedName)) return std::nullopt;
    const auto before = prevCodeTok(toks, *lastNameTok);
    if (before.has_value() && *before >= scan && toks[*before].kind == TokKind::Symbol &&
        toks[*before].text == QLatin1String("~")) {
      isDestructor = true;
      unqualifiedName = QStringLiteral("~") + unqualifiedName;
      nameStart = *before;
    }
  }

  // Walk backwards across `::` to gather explicit qualifiers (e.g. `ns::Widget::`).
  QStringList explicitQuals;
  while (true) {
    const auto sep = prevCodeTok(toks, nameStart);
    if (!sep.has_value() || *sep < scan || toks[*sep].kind != TokKind::Symbol ||
        toks[*sep].text != QLatin1String("::")) {
      break;
    }
    const auto qual = prevCodeTok(toks, *sep);
    if (!qual.has_value() || *qual < scan) break;
    // Handle `ClassName<T>::` as template definition!
    size_t qIdx = *qual;
    if (toks[qIdx].kind == TokKind::Symbol && toks[qIdx].text == QLatin1String(">")) {
      isTemplate = true;
      int ad = 1;
      while (qIdx > scan && ad > 0) {
        --qIdx;
        if (!isNonCode(toks[qIdx]) && toks[qIdx].kind == TokKind::Symbol) {
          if (toks[qIdx].text == QLatin1String(">")) ++ad;
          else if (toks[qIdx].text == QLatin1String("<")) --ad;
        }
      }
      const auto beforeAngle = prevCodeTok(toks, qIdx);
      if (!beforeAngle.has_value() || toks[*beforeAngle].kind != TokKind::Ident) break;
      qIdx = *beforeAngle;
    }
    if (toks[qIdx].kind != TokKind::Ident) break;
    explicitQuals.prepend(toks[qIdx].text);
    nameStart = qIdx;
  }

  ParsedFunction fn;
  fn.isDefinition = isDefinition;
  fn.isTemplate = isTemplate || paramsContainAuto(toks, *openP, *closeP);
  fn.isDestructor = isDestructor;
  fn.unqualifiedName = unqualifiedName;
  fn.explicitQualifiers = explicitQuals;
  fn.stmtStartTok = stmtStart;
  fn.nameStartTok = nameStart;
  fn.openParenTok = *openP;
  fn.closeParenTok = *closeP;
  fn.bodyBlockIdx = bodyBlockIdx;
  fn.declStartByte = toks[stmtStart].begin;

  for (const auto& sc : scopes) {
    if (sc.kind == ScopeKind::Namespace && !sc.name.isEmpty()) {
      fn.enclosingNamespaces.append(sc.name);
    } else if (sc.kind == ScopeKind::ClassOrStruct) {
      fn.enclosingClasses.append(sc.name);
      if (sc.isTemplate) fn.inClassTemplate = true;
    }
  }
  if (!fn.enclosingClasses.isEmpty() && fn.unqualifiedName == fn.enclosingClasses.last()) {
    fn.isConstructor = true;
  } else if (!fn.explicitQualifiers.isEmpty() &&
             fn.unqualifiedName == fn.explicitQualifiers.last()) {
    fn.isConstructor = true;
  }

  // Scan leading specifiers between `scan` and `nameStart`.
  for (size_t k = scan; k < nameStart; ++k) {
    if (isNonCode(toks[k]) || toks[k].kind != TokKind::Ident) continue;
    const QString& w = toks[k].text;
    if (w == QLatin1String("inline")) {
      fn.hasInlineSpecifier = true;
      fn.inlineSpecTok = k;
    } else if (w == QLatin1String("static")) {
      fn.hasStaticSpecifier = true;
    } else if (w == QLatin1String("constexpr")) {
      fn.hasConstexprSpecifier = true;
    } else if (w == QLatin1String("consteval")) {
      fn.isConsteval = true;
    }
  }

  // Scan trailing qualifiers, `= 0`/`= default`/`= delete`, and constructor member-init `:`.
  size_t declEnd = stmtEndTok;
  int paren = 0;
  for (size_t k = *closeP + 1; k < stmtEndTok; ++k) {
    if (isNonCode(toks[k])) continue;
    if (toks[k].kind == TokKind::Symbol) {
      const QString& s = toks[k].text;
      if (s == QLatin1String("(")) {
        ++paren;
      } else if (s == QLatin1String(")") && paren > 0) {
        --paren;
      } else if (paren == 0 && s == QLatin1String(":")) {
        fn.initColonTok = k;
        declEnd = k;
        break;
      } else if (paren == 0 && s == QLatin1String("=")) {
        fn.isPureOrDefaulted = true;
        break;
      } else if (paren == 0 && (s == QLatin1String("&") || s == QLatin1String("&&"))) {
        fn.refQualifier = s;
      }
    } else if (paren == 0 && toks[k].kind == TokKind::Ident &&
               toks[k].text == QLatin1String("const")) {
      fn.isConstMethod = true;
    }
  }
  fn.declEndTok = declEnd;

  // Collect normalized parameter types for overload matching.
  const auto pRanges = splitParamTokenRanges(toks, *openP, *closeP);
  for (const auto& [pf, pe] : pRanges) {
    const QString norm = normalizeParamType(toks, pf, pe);
    if (!norm.isEmpty()) fn.normalizedParamTypes.append(norm);
  }

  if (isDefinition && bodyBlockIdx.has_value()) {
    const BraceBlock& bb = blocks[static_cast<size_t>(*bodyBlockIdx)];
    fn.bodyOpenByte = bb.openByte;
    fn.defEndByte = bb.closeByte;
    // Consume optional trailing `;` directly after `}` (e.g. `void f() {};`).
    if (const auto after = nextCodeTok(toks, bb.closeTok);
        after.has_value() && toks[*after].kind == TokKind::Symbol &&
        toks[*after].text == QLatin1String(";")) {
      fn.defEndByte = toks[*after].end;
    }
  } else {
    fn.semiByte = toks[stmtEndTok].begin;
    fn.defEndByte = toks[stmtEndTok].end;
  }

  return fn;
}

}  // namespace

bool isDeclOnlyLeadingSpec(const QString& w) {
  return w == QLatin1String("virtual") || w == QLatin1String("static") ||
         w == QLatin1String("explicit") || w == QLatin1String("inline") ||
         w == QLatin1String("friend") || w == QLatin1String("extern");
}

bool isDeclOnlyTrailingSpec(const QString& w) {
  return w == QLatin1String("override") || w == QLatin1String("final");
}

bool isAtLineStart(QByteArrayView src, std::uint64_t offset) noexcept {
  const std::uint64_t ls = lineStartOffset(src, offset);
  for (std::uint64_t p = ls; p < offset; ++p) {
    const char c = src[static_cast<qsizetype>(p)];
    if (c != ' ' && c != '\t') return false;
  }
  return true;
}

QByteArray stripDefaultArgsFromParams(QByteArrayView src,
                                      const std::vector<Token>& toks,
                                      size_t openParen,
                                      size_t closeParen) {
  const auto ranges = splitParamTokenRanges(toks, openParen, closeParen);
  if (ranges.empty()) return {};
  QByteArray out;
  for (size_t idx = 0; idx < ranges.size(); ++idx) {
    const auto [pf, pe] = ranges[idx];
    int angle = 0;
    int paren = 0;
    int bracket = 0;
    int brace = 0;
    std::optional<size_t> eqTok;
    for (size_t k = pf; k < pe; ++k) {
      if (isNonCode(toks[k])) continue;
      if (toks[k].kind == TokKind::Symbol) {
        const QString& s = toks[k].text;
        if (s == QLatin1String("<")) ++angle;
        else if (s == QLatin1String(">") && angle > 0) --angle;
        else if (s == QLatin1String("(")) ++paren;
        else if (s == QLatin1String(")") && paren > 0) --paren;
        else if (s == QLatin1String("[")) ++bracket;
        else if (s == QLatin1String("]") && bracket > 0) --bracket;
        else if (s == QLatin1String("{")) ++brace;
        else if (s == QLatin1String("}") && brace > 0) --brace;
        else if (angle == 0 && paren == 0 && bracket == 0 && brace == 0 &&
                 s == QLatin1String("=")) {
          eqTok = k;
          break;
        }
      }
    }
    const std::uint64_t beginByte = toks[pf].begin;
    std::uint64_t endByte = eqTok.has_value() ? toks[*eqTok].begin : toks[pe - 1].end;
    if (eqTok.has_value()) {
      const auto prev = prevCodeTok(toks, *eqTok);
      if (prev.has_value() && *prev >= pf) endByte = toks[*prev].end;
    }
    QByteArray piece(src.data() + beginByte, static_cast<qsizetype>(endByte - beginByte));
    piece = piece.trimmed();
    if (idx > 0) out += QByteArrayLiteral(", ");
    out += piece;
  }
  return out;
}

void collectFunctionsInScope(QByteArrayView src,
                             const std::vector<Token>& toks,
                             const std::vector<BraceBlock>& blocks,
                             size_t rangeStartTok,
                             size_t rangeEndTok,
                             std::vector<ScopeEntry>& scopes,
                             std::vector<ParsedFunction>* outFns,
                             std::vector<std::pair<QStringList, int>>* outNamespaces) {
  size_t stmtStart = rangeStartTok;
  for (size_t i = rangeStartTok; i < rangeEndTok; ++i) {
    if (isNonCode(toks[i])) continue;

    // Skip preprocessor directives at line start.
    if (toks[i].kind == TokKind::Symbol && toks[i].text == QLatin1String("#") &&
        isAtLineStart(src, toks[i].begin)) {
      const size_t nextIdx = skipPreprocessorDirective(src, toks, i, rangeEndTok);
      stmtStart = nextIdx;
      i = (nextIdx > 0) ? (nextIdx - 1) : i;
      continue;
    }

    if (toks[i].kind != TokKind::Symbol) continue;
    const QString& s = toks[i].text;

    // Skip access specifiers inside classes (`public:`, `protected:`, `private:`).
    if (s == QLatin1String(":") && !scopes.empty() &&
        scopes.back().kind == ScopeKind::ClassOrStruct) {
      const auto prev = prevCodeTok(toks, i);
      if (prev.has_value() && toks[*prev].kind == TokKind::Ident &&
          (toks[*prev].text == QLatin1String("public") ||
           toks[*prev].text == QLatin1String("protected") ||
           toks[*prev].text == QLatin1String("private"))) {
        stmtStart = i + 1;
        continue;
      }
    }

    if (s == QLatin1String("{")) {
      const int blkIdx = findBlockByOpenTok(blocks, i);
      if (blkIdx < 0) continue;
      const BraceBlock& blk = blocks[static_cast<size_t>(blkIdx)];

      bool scopeIsTemplate = false;
      if (auto sc = detectScopeHeader(toks, stmtStart, i, &scopeIsTemplate); sc.has_value()) {
        const size_t pushed = static_cast<size_t>(sc->second.size());
        if (sc->first == ScopeKind::Namespace) {
          if (sc->second.isEmpty()) {
            scopes.push_back(ScopeEntry{ScopeKind::Namespace, {}, blkIdx, false});
          } else {
            for (const QString& nsPart : sc->second) {
              scopes.push_back(ScopeEntry{ScopeKind::Namespace, nsPart, blkIdx, false});
            }
          }
          if (outNamespaces) {
            QStringList fullNs;
            for (const auto& entry : scopes) {
              if (entry.kind == ScopeKind::Namespace && !entry.name.isEmpty()) {
                fullNs.append(entry.name);
              }
            }
            outNamespaces->emplace_back(fullNs, blkIdx);
          }
        } else {
          scopes.push_back(
              ScopeEntry{ScopeKind::ClassOrStruct, sc->second.front(), blkIdx, scopeIsTemplate});
        }

        collectFunctionsInScope(src, toks, blocks, blk.openTok + 1, blk.closeTok, scopes, outFns,
                                outNamespaces);

        const size_t popCount = (sc->first == ScopeKind::Namespace && sc->second.isEmpty())
                                    ? 1u
                                    : pushed;
        for (size_t p = 0; p < popCount && !scopes.empty(); ++p) scopes.pop_back();

        i = blk.closeTok;
        // Consume class trailing `;` if present.
        if (sc->first == ScopeKind::ClassOrStruct) {
          if (const auto semi = nextCodeTok(toks, i);
              semi.has_value() && *semi < rangeEndTok && toks[*semi].kind == TokKind::Symbol &&
              toks[*semi].text == QLatin1String(";")) {
            i = *semi;
          }
        }
        stmtStart = i + 1;
        continue;
      }

      // Check if this `{` is a member-initializer brace inside a constructor init list
      // (`Foo(int x) : m_x{x} { ... }`): look for `:` after `)` before this `{`.
      bool isInitListBrace = false;
      {
        int pd = 0;
        bool sawCloseParen = false;
        bool sawInitColon = false;
        for (size_t k = stmtStart; k < i; ++k) {
          if (isNonCode(toks[k]) || toks[k].kind != TokKind::Symbol) continue;
          if (toks[k].text == QLatin1String("(")) ++pd;
          else if (toks[k].text == QLatin1String(")") && pd > 0) {
            --pd;
            if (pd == 0) sawCloseParen = true;
          } else if (pd == 0 && sawCloseParen && toks[k].text == QLatin1String(":")) {
            sawInitColon = true;
          }
        }
        if (sawInitColon) {
          const auto beforeBrace = prevCodeTok(toks, i);
          if (beforeBrace.has_value() && toks[*beforeBrace].kind == TokKind::Ident) {
            isInitListBrace = true;
          }
        }
      }
      if (isInitListBrace) {
        i = blk.closeTok;
        continue;
      }

      // Otherwise treat as a potential function/method definition.
      if (auto fn = parseStatementAsFunction(toks, blocks, stmtStart, i, true, blkIdx, scopes);
          fn.has_value()) {
        outFns->push_back(std::move(*fn));
      }
      i = blk.closeTok;
      if (const auto after = nextCodeTok(toks, i);
          after.has_value() && *after < rangeEndTok && toks[*after].kind == TokKind::Symbol &&
          toks[*after].text == QLatin1String(";")) {
        i = *after;
      }
      stmtStart = i + 1;
    } else if (s == QLatin1String(";")) {
      if (auto fn = parseStatementAsFunction(toks, blocks, stmtStart, i, false, std::nullopt,
                                             scopes);
          fn.has_value()) {
        outFns->push_back(std::move(*fn));
      }
      stmtStart = i + 1;
    }
  }
}

}  // namespace gridlock::core::refactor::header_source_detail
