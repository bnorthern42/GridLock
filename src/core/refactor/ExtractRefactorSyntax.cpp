/**
 * @file ExtractRefactorSyntax.cpp
 * @brief Implementation of C/C++ lexical, brace-scope, declaration, and enclosing-function helpers.
 */

#include "ExtractRefactorSyntax.hpp"

#include <QStringList>

#include <algorithm>

namespace gridlock::core::refactor::extract_detail {

namespace {

bool isIdentStart(unsigned char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch >= 0x80u;
}

bool isIdentCont(unsigned char ch) noexcept {
  return isIdentStart(ch) || (ch >= '0' && ch <= '9');
}

bool isControlKeyword(const QString& word) {
  return word == QLatin1String("if") || word == QLatin1String("for") ||
         word == QLatin1String("while") || word == QLatin1String("switch") ||
         word == QLatin1String("catch") || word == QLatin1String("else") ||
         word == QLatin1String("do") || word == QLatin1String("try");
}

std::optional<size_t> findMatchingOpenParen(const std::vector<Token>& toks, size_t closeParen) {
  int depth = 0;
  for (size_t i = closeParen + 1; i > 0; --i) {
    const size_t idx = i - 1;
    if (toks[idx].kind != TokKind::Symbol) continue;
    if (toks[idx].text == QLatin1String(")")) {
      ++depth;
    } else if (toks[idx].text == QLatin1String("(")) {
      --depth;
      if (depth == 0) return idx;
    }
  }
  return std::nullopt;
}

QString normalizeTypeString(const QString& raw) {
  QString s = raw.trimmed();
  QString out;
  bool prevSpace = false;
  for (const QChar ch : s) {
    if (ch.isSpace()) {
      if (!prevSpace && !out.isEmpty()) out += QLatin1Char(' ');
      prevSpace = true;
    } else {
      out += ch;
      prevSpace = false;
    }
  }
  out.replace(QStringLiteral(" :: "), QStringLiteral("::"));
  out.replace(QStringLiteral(" < "), QStringLiteral("<"));
  out.replace(QStringLiteral(" <"), QStringLiteral("<"));
  out.replace(QStringLiteral("< "), QStringLiteral("<"));
  out.replace(QStringLiteral(" >"), QStringLiteral(">"));
  out.replace(QStringLiteral(" ,"), QStringLiteral(","));
  out.replace(QStringLiteral(" *"), QStringLiteral("*"));
  out.replace(QStringLiteral(" &"), QStringLiteral("&"));
  return out.trimmed();
}

bool isTypeQualifierToken(const QString& t) {
  return t == QLatin1String("const") || t == QLatin1String("volatile") ||
         t == QLatin1String("restrict") || t == QLatin1String("__restrict") ||
         t == QLatin1String("__restrict__");
}

bool isIgnoredStorageSpecifier(const QString& t) {
  return t == QLatin1String("static") || t == QLatin1String("mutable") ||
         t == QLatin1String("register") || t == QLatin1String("constexpr") ||
         t == QLatin1String("inline") || t == QLatin1String("extern") ||
         t == QLatin1String("thread_local") || t == QLatin1String("_Thread_local");
}

bool isForbiddenDeclOperator(const QString& s, bool isCpp) {
  static const QSet<QString> kForbidden = {
      QStringLiteral("<="), QStringLiteral(">="), QStringLiteral("=="), QStringLiteral("!="),
      QStringLiteral("||"), QStringLiteral("++"), QStringLiteral("--"), QStringLiteral("+="),
      QStringLiteral("-="), QStringLiteral("*="), QStringLiteral("/="), QStringLiteral("%="),
      QStringLiteral("&="), QStringLiteral("|="), QStringLiteral("^="), QStringLiteral("<<="),
      QStringLiteral(">>="), QStringLiteral("<<"), QStringLiteral("."), QStringLiteral("->"),
      QStringLiteral("?"), QStringLiteral("+"), QStringLiteral("-"), QStringLiteral("/"),
      QStringLiteral("%"), QStringLiteral("!"), QStringLiteral("~"), QStringLiteral("<=>"),
  };
  if (kForbidden.contains(s)) return true;
  return !isCpp && (s == QLatin1String("<") || s == QLatin1String(">") ||
                    s == QLatin1String(">>") || s == QLatin1String("&&"));
}

bool isPreprocessorHashAt(QByteArrayView src, std::uint64_t offset) noexcept {
  if (offset >= static_cast<std::uint64_t>(src.size()) || src[static_cast<qsizetype>(offset)] != '#') return false;
  for (std::uint64_t p = lineStartOffset(src, offset); p < offset; ++p) {
    const char ch = src[static_cast<qsizetype>(p)];
    if (ch != ' ' && ch != '\t') return false;
  }
  return true;
}

std::uint64_t findPreprocessorDirectiveEnd(QByteArrayView src, std::uint64_t hashByte) noexcept {
  const std::uint64_t n = static_cast<std::uint64_t>(src.size());
  bool inBlockComment = false;
  for (std::uint64_t p = hashByte; p < n; ++p) {
    const char ch = src[static_cast<qsizetype>(p)];
    if (inBlockComment) {
      if (ch == '*' && p + 1 < n && src[static_cast<qsizetype>(p + 1)] == '/') { inBlockComment = false; ++p; }
      continue;
    }
    if (ch == '/' && p + 1 < n && src[static_cast<qsizetype>(p + 1)] == '*') { inBlockComment = true; ++p; continue; }
    if (ch == '\n') {
      std::uint64_t back = p;
      if (back > hashByte && src[static_cast<qsizetype>(back - 1)] == '\r') --back;
      if (back > hashByte && src[static_cast<qsizetype>(back - 1)] == '\\') continue;
      return p + 1;
    }
  }
  return n;
}

bool hasBlankLineBetween(QByteArrayView src, std::uint64_t beginByte, std::uint64_t endByte) noexcept {
  int newlines = 0;
  for (std::uint64_t p = beginByte; p < endByte && p < static_cast<std::uint64_t>(src.size()); ++p) {
    const char ch = src[static_cast<qsizetype>(p)];
    if (ch == '\n') { if (++newlines >= 2) return true; }
    else if (ch != ' ' && ch != '\t' && ch != '\r') return true;
  }
  return false;
}

bool parseDeclFragment(const std::vector<Token>& toks, size_t startTok, size_t endTok,
                       int scopeBlock, bool isEnclosingParam, bool isCpp,
                       std::vector<VarDecl>* outDecls) {
  if (startTok >= endTok) return false;
  size_t first = startTok;
  while (first < endTok && isNonCode(toks[first])) ++first;
  if (first >= endTok || toks[first].kind == TokKind::Number || toks[first].kind == TokKind::String) return false;
  if (toks[first].kind == TokKind::Symbol && !(isCpp && toks[first].text == QLatin1String("::"))) return false;
  if (toks[first].kind == TokKind::Ident) {
    static const QSet<QString> kNonDeclStart = {
        QStringLiteral("return"), QStringLiteral("delete"), QStringLiteral("throw"), QStringLiteral("using"),
        QStringLiteral("typedef"), QStringLiteral("public"), QStringLiteral("private"), QStringLiteral("protected"),
        QStringLiteral("case"), QStringLiteral("default"), QStringLiteral("goto"), QStringLiteral("break"),
        QStringLiteral("continue"), QStringLiteral("co_return"), QStringLiteral("co_yield"), QStringLiteral("static_assert"),
    };
    if (kNonDeclStart.contains(toks[first].text) || isControlKeyword(toks[first].text)) return false;
  }

  std::vector<std::pair<size_t, size_t>> items;
  if (isEnclosingParam) {
    items.emplace_back(first, endTok);
  } else {
    int angle = 0, paren = 0, bracket = 0, brace = 0;
    bool inInit = false;
    size_t itemStart = first;
    for (size_t i = first; i < endTok; ++i) {
      if (isNonCode(toks[i]) || toks[i].kind != TokKind::Symbol) continue;
      const QString& s = toks[i].text;
      if (s == QLatin1String("(")) { if (!inInit && !angle && !paren && !bracket && !brace) inInit = true; ++paren; }
      else if (s == QLatin1String(")") && paren > 0) --paren;
      else if (s == QLatin1String("[")) ++bracket;
      else if (s == QLatin1String("]") && bracket > 0) --bracket;
      else if (s == QLatin1String("{")) { if (!inInit && !angle && !paren && !bracket && !brace) inInit = true; ++brace; }
      else if (s == QLatin1String("}") && brace > 0) --brace;
      else if (!inInit && isCpp && !paren && !bracket && !brace) {
        if (s == QLatin1String("<")) ++angle;
        else if (s == QLatin1String(">") && angle > 0) --angle;
        else if (s == QLatin1String(">>") && angle >= 2) angle -= 2;
      }
      if (!paren && !bracket && !brace && (inInit || !angle)) {
        if (!inInit && s == QLatin1String("=")) inInit = true;
        else if (s == QLatin1String(",")) { items.emplace_back(itemStart, i); itemStart = i + 1; inInit = false; angle = 0; }
      }
    }
    items.emplace_back(itemStart, endTok);
  }

  auto findDeclaratorName = [&](size_t segStart, size_t segEnd, bool allowTypeTokens,
                                size_t* outDeclEnd, size_t* outNameIdx, int* outArrayDims) -> bool {
    int angle = 0, paren = 0, bracket = 0;
    size_t declEnd = segEnd;
    for (size_t i = segStart; i < segEnd; ++i) {
      if (isNonCode(toks[i]) || toks[i].kind != TokKind::Symbol) continue;
      const QString& s = toks[i].text;
      if (s == QLatin1String("(")) { if (!angle && !paren && !bracket) { declEnd = i; break; } ++paren; }
      else if (s == QLatin1String(")") && paren > 0) --paren;
      else if (s == QLatin1String("[")) ++bracket;
      else if (s == QLatin1String("]") && bracket > 0) --bracket;
      else if (!angle && !paren && !bracket && (s == QLatin1String("=") || s == QLatin1String("{"))) { declEnd = i; break; }
      else if (!paren && !bracket) {
        if (isCpp && allowTypeTokens && s == QLatin1String("<")) ++angle;
        else if (isCpp && allowTypeTokens && s == QLatin1String(">")) { if (angle == 0) return false; --angle; }
        else if (isCpp && allowTypeTokens && s == QLatin1String(">>")) { if (angle < 2) return false; angle -= 2; }
        else if (angle == 0 && isForbiddenDeclOperator(s, isCpp)) return false;
      }
    }
    if (angle != 0 || paren != 0 || bracket != 0) return false;
    if (!isEnclosingParam && declEnd < segEnd && toks[declEnd].text == QLatin1String("(")) {
      const auto nxt = nextCodeTok(toks, declEnd);
      if (nxt.has_value() && toks[*nxt].text == QLatin1String(")")) return false;
    }

    int arrayDims = 0;
    size_t scan = declEnd;
    while (scan > segStart) {
      --scan;
      if (isNonCode(toks[scan])) continue;
      if (toks[scan].kind == TokKind::Symbol && toks[scan].text == QLatin1String("]")) {
        int b = 1;
        while (scan > segStart && b > 0) {
          --scan;
          if (toks[scan].kind == TokKind::Symbol) {
            if (toks[scan].text == QLatin1String("]")) ++b;
            else if (toks[scan].text == QLatin1String("[")) --b;
          }
        }
        if (b != 0) return false;
        ++arrayDims;
        continue;
      }
      break;
    }
    if (scan >= declEnd || toks[scan].kind != TokKind::Ident) return false;
    if ((allowTypeTokens && scan <= segStart) || cppKeywords().contains(toks[scan].text)) return false;
    *outDeclEnd = declEnd; *outNameIdx = scan; *outArrayDims = arrayDims;
    return true;
  };

  size_t item0DeclEnd = 0, item0NameIdx = 0;
  int item0ArrayDims = 0;
  if (!findDeclaratorName(items[0].first, items[0].second, true, &item0DeclEnd, &item0NameIdx, &item0ArrayDims)) return false;

  QStringList baseSpecParts, item0PtrParts;
  bool seenDeclIndirection = false, baseHasTypeToken = false, baseHasConst = false;
  bool item0IsRef = false, item0IsPtr = false, item0TopConst = false;
  int angle = 0;
  for (size_t i = items[0].first; i < item0NameIdx; ++i) {
    if (isNonCode(toks[i])) continue;
    const QString& t = toks[i].text;
    if (isIgnoredStorageSpecifier(t)) continue;
    if (toks[i].kind == TokKind::Symbol && isCpp) {
      if (t == QLatin1String("<")) ++angle;
      else if (t == QLatin1String(">") && angle > 0) --angle;
      else if (t == QLatin1String(">>") && angle >= 2) angle -= 2;
    }
    if (angle == 0 && (t == QLatin1String("*") || t == QLatin1String("&") || (isCpp && t == QLatin1String("&&")))) {
      seenDeclIndirection = true;
      if (t == QLatin1String("*")) { item0IsPtr = true; item0TopConst = false; item0PtrParts.append(t); }
      else item0IsRef = true;
      continue;
    }
    if (!seenDeclIndirection) {
      if (t == QLatin1String("const")) baseHasConst = true;
      if (!isTypeQualifierToken(t)) baseHasTypeToken = true;
      baseSpecParts.append(t);
    } else {
      if (!isTypeQualifierToken(t)) return false;
      if (t == QLatin1String("const")) item0TopConst = true;
      item0PtrParts.append(t);
    }
  }
  if (!baseHasTypeToken || baseSpecParts.isEmpty()) return false;

  auto emitDecl = [&](size_t declOffsetTok, const QString& name, const QStringList& ptrParts,
                      bool isPtr, bool isRef, bool topConstAfterPtr, int arrayDims) {
    QStringList fullParts = baseSpecParts;
    fullParts.append(ptrParts);
    const bool effPtr = isPtr || (arrayDims == 1);
    if (arrayDims == 1) fullParts.append(QStringLiteral("*"));
    const QString fullType = normalizeTypeString(fullParts.join(QLatin1Char(' ')));
    if (fullType.isEmpty()) return;
    outDecls->push_back(VarDecl{
        .name = name,
        .baseType = fullType,
        .isDeclaredConst = effPtr ? topConstAfterPtr : (baseHasConst || topConstAfterPtr),
        .isPtr = effPtr,
        .isEnclosingRefParam = isEnclosingParam && isRef && !baseHasConst,
        .isEnclosingPtrParam = isEnclosingParam && effPtr && !topConstAfterPtr,
        .declOffset = toks[declOffsetTok].begin,
        .scopeBlock = scopeBlock,
    });
  };

  emitDecl(items[0].first, toks[item0NameIdx].text, item0PtrParts, item0IsPtr, item0IsRef, item0TopConst, item0ArrayDims);
  for (size_t idx = 1; idx < items.size(); ++idx) {
    size_t segStart = items[idx].first;
    const size_t segEnd = items[idx].second;
    while (segStart < segEnd && isNonCode(toks[segStart])) ++segStart;
    if (segStart >= segEnd) continue;
    size_t subDeclEnd = 0, subNameIdx = 0;
    int subArrayDims = 0;
    if (!findDeclaratorName(segStart, segEnd, false, &subDeclEnd, &subNameIdx, &subArrayDims)) continue;
    QStringList subPtrParts;
    bool subIsPtr = false, subIsRef = false, subTopConst = false, validPrefix = true;
    for (size_t i = segStart; i < subNameIdx; ++i) {
      if (isNonCode(toks[i])) continue;
      const QString& t = toks[i].text;
      if (t == QLatin1String("*")) { subIsPtr = true; subTopConst = false; subPtrParts.append(t); }
      else if (t == QLatin1String("&") || (isCpp && t == QLatin1String("&&"))) subIsRef = true;
      else if (isTypeQualifierToken(t)) { if (t == QLatin1String("const")) subTopConst = true; subPtrParts.append(t); }
      else { validPrefix = false; break; }
    }
    if (validPrefix) emitDecl(segStart, toks[subNameIdx].text, subPtrParts, subIsPtr, subIsRef, subTopConst, subArrayDims);
  }
  return true;
}

void parseClassMembers(const std::vector<Token>& toks,
                       const std::vector<BraceBlock>& blocks,
                       int classBlockIdx,
                       QSet<QString>* outMembers) {
  const BraceBlock& cb = blocks[static_cast<size_t>(classBlockIdx)];
  size_t stmtStart = cb.openTok + 1;
  int depth = 0;
  for (size_t i = cb.openTok + 1; i < cb.closeTok; ++i) {
    if (isNonCode(toks[i])) continue;
    if (toks[i].kind == TokKind::Symbol) {
      if (toks[i].text == QLatin1String("{")) {
        ++depth;
      } else if (toks[i].text == QLatin1String("}")) {
        if (depth > 0) --depth;
        if (depth == 0) stmtStart = i + 1;
      } else if (depth == 0 && toks[i].text == QLatin1String(":")) {
        stmtStart = i + 1;
      } else if (depth == 0 && toks[i].text == QLatin1String(";")) {
        bool looksLikeMethodProto = false;
        for (size_t k = stmtStart; k < i; ++k) {
          if (toks[k].kind == TokKind::Symbol && toks[k].text == QLatin1String("(")) {
            looksLikeMethodProto = true;
            break;
          }
        }
        if (!looksLikeMethodProto) {
          std::vector<VarDecl> decls;
          if (parseDeclFragment(toks, stmtStart, i, classBlockIdx, false, true, &decls)) {
            for (const auto& d : decls) outMembers->insert(d.name);
          }
        }
        stmtStart = i + 1;
      }
    }
  }
}

std::optional<EnclosingClassInfo> detectClassBlock(const std::vector<Token>& toks,
                                                   const std::vector<BraceBlock>& blocks,
                                                   int blockIdx) {
  if (blockIdx < 0) return std::nullopt;
  const BraceBlock& b = blocks[static_cast<size_t>(blockIdx)];
  size_t scan = b.openTok;
  size_t limit = (b.parent >= 0) ? blocks[static_cast<size_t>(b.parent)].openTok : 0;
  std::optional<size_t> kwPos;
  while (scan > limit) {
    --scan;
    if (isNonCode(toks[scan])) continue;
    if (toks[scan].kind == TokKind::Symbol &&
        (toks[scan].text == QLatin1String(";") || toks[scan].text == QLatin1String("}") ||
         toks[scan].text == QLatin1String("{"))) {
      break;
    }
    if (toks[scan].kind == TokKind::Ident &&
        (toks[scan].text == QLatin1String("class") || toks[scan].text == QLatin1String("struct"))) {
      kwPos = scan;
      break;
    }
  }
  if (!kwPos.has_value()) return std::nullopt;
  const auto nameTok = nextCodeTok(toks, *kwPos);
  if (!nameTok.has_value() || *nameTok >= b.openTok || toks[*nameTok].kind != TokKind::Ident) {
    return std::nullopt;
  }
  EnclosingClassInfo info;
  info.name = toks[*nameTok].text;
  info.blockIdx = blockIdx;
  info.closeBraceByte = (b.closeByte > 0) ? (b.closeByte - 1) : 0;
  info.afterSemicolonByte = b.closeByte;
  if (const auto semi = nextCodeTok(toks, b.closeTok);
      semi.has_value() && toks[*semi].text == QLatin1String(";")) {
    info.afterSemicolonByte = toks[*semi].end;
  }
  parseClassMembers(toks, blocks, blockIdx, &info.memberNames);
  return info;
}

std::optional<EnclosingClassInfo> findClassByName(const std::vector<Token>& toks,
                                                  const std::vector<BraceBlock>& blocks,
                                                  const QString& className) {
  for (int i = 0; i < static_cast<int>(blocks.size()); ++i) {
    if (auto ci = detectClassBlock(toks, blocks, i); ci.has_value() && ci->name == className) {
      return ci;
    }
  }
  return std::nullopt;
}

}  // namespace

const QSet<QString>& cppKeywords() {
  static const QSet<QString> kWords = {
      QStringLiteral("alignas"),      QStringLiteral("alignof"),     QStringLiteral("and"),
      QStringLiteral("asm"),          QStringLiteral("auto"),        QStringLiteral("bool"),
      QStringLiteral("break"),        QStringLiteral("case"),        QStringLiteral("catch"),
      QStringLiteral("char"),         QStringLiteral("char8_t"),     QStringLiteral("char16_t"),
      QStringLiteral("char32_t"),     QStringLiteral("class"),       QStringLiteral("co_await"),
      QStringLiteral("co_return"),    QStringLiteral("co_yield"),    QStringLiteral("concept"),
      QStringLiteral("const"),        QStringLiteral("consteval"),   QStringLiteral("constexpr"),
      QStringLiteral("constinit"),    QStringLiteral("const_cast"),  QStringLiteral("continue"),
      QStringLiteral("decltype"),     QStringLiteral("default"),     QStringLiteral("delete"),
      QStringLiteral("do"),           QStringLiteral("double"),      QStringLiteral("dynamic_cast"),
      QStringLiteral("else"),         QStringLiteral("enum"),        QStringLiteral("explicit"),
      QStringLiteral("export"),       QStringLiteral("extern"),      QStringLiteral("false"),
      QStringLiteral("float"),        QStringLiteral("for"),         QStringLiteral("friend"),
      QStringLiteral("goto"),         QStringLiteral("if"),          QStringLiteral("inline"),
      QStringLiteral("int"),          QStringLiteral("long"),        QStringLiteral("mutable"),
      QStringLiteral("namespace"),    QStringLiteral("new"),         QStringLiteral("noexcept"),
      QStringLiteral("not"),          QStringLiteral("nullptr"),     QStringLiteral("operator"),
      QStringLiteral("or"),           QStringLiteral("override"),    QStringLiteral("private"),
      QStringLiteral("protected"),    QStringLiteral("public"),      QStringLiteral("register"),
      QStringLiteral("reinterpret_cast"), QStringLiteral("requires"), QStringLiteral("return"),
      QStringLiteral("short"),        QStringLiteral("signed"),      QStringLiteral("sizeof"),
      QStringLiteral("static"),       QStringLiteral("static_assert"), QStringLiteral("static_cast"),
      QStringLiteral("struct"),       QStringLiteral("switch"),      QStringLiteral("template"),
      QStringLiteral("this"),         QStringLiteral("thread_local"), QStringLiteral("throw"),
      QStringLiteral("true"),         QStringLiteral("try"),         QStringLiteral("typedef"),
      QStringLiteral("typeid"),       QStringLiteral("typename"),    QStringLiteral("union"),
      QStringLiteral("unsigned"),     QStringLiteral("using"),       QStringLiteral("virtual"),
      QStringLiteral("void"),         QStringLiteral("volatile"),    QStringLiteral("wchar_t"),
      QStringLiteral("while"),        QStringLiteral("NULL"),        QStringLiteral("final"),
      QStringLiteral("size_t"),       QStringLiteral("ptrdiff_t"),   QStringLiteral("int8_t"),
      QStringLiteral("int16_t"),      QStringLiteral("int32_t"),     QStringLiteral("int64_t"),
      QStringLiteral("uint8_t"),      QStringLiteral("uint16_t"),    QStringLiteral("uint32_t"),
      QStringLiteral("uint64_t"),     QStringLiteral("std"),
  };
  return kWords;
}

bool isValidIdentifierName(const QString& name) {
  if (name.isEmpty() || cppKeywords().contains(name)) return false;
  const QByteArray utf8 = name.toUtf8();
  if (utf8.isEmpty() || !isIdentStart(static_cast<unsigned char>(utf8.at(0)))) return false;
  for (qsizetype i = 1; i < utf8.size(); ++i) {
    if (!isIdentCont(static_cast<unsigned char>(utf8.at(i)))) return false;
  }
  return true;
}

bool isTrivialValueType(const QString& rawType) {
  QString t = rawType.trimmed();
  int angle = 0;
  for (const QChar ch : t) {
    if (ch == QLatin1Char('<')) ++angle;
    else if (ch == QLatin1Char('>') && angle > 0) --angle;
    else if (angle == 0 && ch == QLatin1Char('*')) return true;
  }
  QStringList coreParts;
  for (const QString& part : t.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
    if (isTypeQualifierToken(part)) continue;
    coreParts.append(part);
  }
  t = coreParts.join(QLatin1Char(' '));
  if (t.startsWith(QStringLiteral("std::"))) t = t.mid(5);
  static const QSet<QString> kTrivial = {
      QStringLiteral("bool"),       QStringLiteral("char"),         QStringLiteral("signed char"),
      QStringLiteral("unsigned char"), QStringLiteral("short"),     QStringLiteral("unsigned short"),
      QStringLiteral("int"),        QStringLiteral("unsigned"),     QStringLiteral("unsigned int"),
      QStringLiteral("long"),       QStringLiteral("unsigned long"), QStringLiteral("long long"),
      QStringLiteral("unsigned long long"), QStringLiteral("float"), QStringLiteral("double"),
      QStringLiteral("long double"), QStringLiteral("size_t"),      QStringLiteral("ptrdiff_t"),
      QStringLiteral("intptr_t"),   QStringLiteral("uintptr_t"),    QStringLiteral("int8_t"),
      QStringLiteral("int16_t"),    QStringLiteral("int32_t"),      QStringLiteral("int64_t"),
      QStringLiteral("uint8_t"),    QStringLiteral("uint16_t"),     QStringLiteral("uint32_t"),
      QStringLiteral("uint64_t"),   QStringLiteral("char8_t"),      QStringLiteral("char16_t"),
      QStringLiteral("char32_t"),   QStringLiteral("wchar_t"),
  };
  return kTrivial.contains(t);
}

bool isNonCode(const Token& t) noexcept { return t.kind == TokKind::Comment; }

std::optional<size_t> prevCodeTok(const std::vector<Token>& toks, size_t idx) noexcept {
  while (idx > 0) {
    --idx;
    if (!isNonCode(toks[idx])) return idx;
  }
  return std::nullopt;
}

std::optional<size_t> nextCodeTok(const std::vector<Token>& toks, size_t idx) noexcept {
  for (size_t i = idx + 1; i < toks.size(); ++i) {
    if (!isNonCode(toks[i])) return i;
  }
  return std::nullopt;
}

std::vector<Token> tokenize(QByteArrayView src) {
  std::vector<Token> out;
  const std::uint64_t n = static_cast<std::uint64_t>(src.size());
  std::uint64_t i = 0;

  while (i < n) {
    const unsigned char c = static_cast<unsigned char>(src[static_cast<qsizetype>(i)]);
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      ++i;
      continue;
    }
    if (c == '/' && i + 1 < n && src[static_cast<qsizetype>(i + 1)] == '/') {
      const std::uint64_t start = i;
      i += 2;
      while (i < n && src[static_cast<qsizetype>(i)] != '\n') ++i;
      out.push_back(Token{TokKind::Comment, start, i, {}});
      continue;
    }
    if (c == '/' && i + 1 < n && src[static_cast<qsizetype>(i + 1)] == '*') {
      const std::uint64_t start = i;
      i += 2;
      while (i + 1 < n && !(src[static_cast<qsizetype>(i)] == '*' &&
                            src[static_cast<qsizetype>(i + 1)] == '/')) {
        ++i;
      }
      i = (i + 1 < n) ? (i + 2) : n;
      out.push_back(Token{TokKind::Comment, start, i, {}});
      continue;
    }
    if (c == '"' || c == '\'') {
      const std::uint64_t start = i;
      const char quote = static_cast<char>(c);
      ++i;
      while (i < n) {
        const char ch = src[static_cast<qsizetype>(i)];
        if (ch == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        ++i;
        if (ch == quote) break;
      }
      out.push_back(Token{TokKind::String, start, i, {}});
      continue;
    }
    if (isIdentStart(c)) {
      const std::uint64_t start = i;
      ++i;
      while (i < n && isIdentCont(static_cast<unsigned char>(src[static_cast<qsizetype>(i)]))) {
        ++i;
      }
      out.push_back(Token{
          TokKind::Ident, start, i,
          QString::fromUtf8(src.data() + start, static_cast<qsizetype>(i - start))});
      continue;
    }
    if (c >= '0' && c <= '9') {
      const std::uint64_t start = i;
      ++i;
      while (i < n && (isIdentCont(static_cast<unsigned char>(src[static_cast<qsizetype>(i)])) ||
                       src[static_cast<qsizetype>(i)] == '.')) {
        ++i;
      }
      out.push_back(Token{TokKind::Number, start, i, {}});
      continue;
    }

    const std::uint64_t start = i;
    if (i + 2 < n) {
      const QByteArrayView tri = src.sliced(static_cast<qsizetype>(i), 3);
      if (tri == "<<=" || tri == ">>=" || tri == "..." || tri == "<=>") {
        i += 3;
        out.push_back(Token{TokKind::Symbol, start, i, QString::fromLatin1(tri.data(), 3)});
        continue;
      }
    }
    if (i + 1 < n) {
      const QByteArrayView bi = src.sliced(static_cast<qsizetype>(i), 2);
      if (bi == "->" || bi == "::" || bi == "++" || bi == "--" || bi == "+=" || bi == "-=" ||
          bi == "*=" || bi == "/=" || bi == "%=" || bi == "&=" || bi == "|=" || bi == "^=" ||
          bi == "==" || bi == "!=" || bi == "<=" || bi == ">=" || bi == "&&" || bi == "||" ||
          bi == "<<" || bi == ">>") {
        i += 2;
        out.push_back(Token{TokKind::Symbol, start, i, QString::fromLatin1(bi.data(), 2)});
        continue;
      }
    }
    ++i;
    out.push_back(Token{TokKind::Symbol, start, i, QString(QChar::fromLatin1(static_cast<char>(c)))});
  }
  return out;
}

std::vector<BraceBlock> buildBraceTree(const std::vector<Token>& toks) {
  std::vector<BraceBlock> blocks;
  std::vector<int> stack;
  for (size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind != TokKind::Symbol) continue;
    if (toks[i].text == QLatin1String("{")) {
      const int parent = stack.empty() ? -1 : stack.back();
      const int idx = static_cast<int>(blocks.size());
      blocks.push_back(BraceBlock{toks[i].begin, 0, i, 0, parent});
      stack.push_back(idx);
    } else if (toks[i].text == QLatin1String("}")) {
      if (!stack.empty()) {
        const int idx = stack.back();
        stack.pop_back();
        blocks[static_cast<size_t>(idx)].closeByte = toks[i].end;
        blocks[static_cast<size_t>(idx)].closeTok = i;
      }
    }
  }
  return blocks;
}

bool isBlockAncestor(const std::vector<BraceBlock>& blocks, int ancestor, int descendant) noexcept {
  for (int cur = descendant; cur >= 0; cur = blocks[static_cast<size_t>(cur)].parent) {
    if (cur == ancestor) return true;
  }
  return false;
}

int blockAtOffset(const std::vector<BraceBlock>& blocks, std::uint64_t offset) noexcept {
  int best = -1;
  for (int i = 0; i < static_cast<int>(blocks.size()); ++i) {
    const auto& b = blocks[static_cast<size_t>(i)];
    if (b.closeByte == 0) continue;
    if (b.openByte < offset && offset < b.closeByte) {
      if (best < 0 || (b.closeByte - b.openByte) <
                          (blocks[static_cast<size_t>(best)].closeByte -
                           blocks[static_cast<size_t>(best)].openByte)) {
        best = i;
      }
    }
  }
  return best;
}

std::uint64_t lineStartOffset(QByteArrayView src, std::uint64_t offset) noexcept {
  std::uint64_t pos = (std::min)(offset, static_cast<std::uint64_t>(src.size()));
  while (pos > 0 && src[static_cast<qsizetype>(pos - 1)] != '\n') --pos;
  return pos;
}

QByteArray leadingIndentAt(QByteArrayView src, std::uint64_t offset) {
  const std::uint64_t ls = lineStartOffset(src, offset);
  std::uint64_t p = ls;
  const std::uint64_t n = static_cast<std::uint64_t>(src.size());
  while (p < n && (src[static_cast<qsizetype>(p)] == ' ' || src[static_cast<qsizetype>(p)] == '\t')) {
    ++p;
  }
  return QByteArray(src.data() + ls, static_cast<qsizetype>(p - ls));
}

QByteArray detectEol(QByteArrayView src) {
  for (qsizetype i = 0; i + 1 < src.size(); ++i) {
    if (src[i] == '\r' && src[i + 1] == '\n') return QByteArrayLiteral("\r\n");
    if (src[i] == '\n') return QByteArrayLiteral("\n");
  }
  return QByteArrayLiteral("\n");
}

std::optional<EnclosingFuncInfo> findEnclosingFunction(QByteArrayView src,
                                                       const std::vector<Token>& toks,
                                                       const std::vector<BraceBlock>& blocks,
                                                       ByteRange selection) {
  int innermost = -1;
  for (int i = 0; i < static_cast<int>(blocks.size()); ++i) {
    const BraceBlock& b = blocks[static_cast<size_t>(i)];
    if (b.closeByte == 0) continue;
    if (b.openByte < selection.begin.value && selection.end.value < b.closeByte) {
      if (innermost < 0 ||
          (b.closeByte - b.openByte) <
              (blocks[static_cast<size_t>(innermost)].closeByte -
               blocks[static_cast<size_t>(innermost)].openByte)) {
        innermost = i;
      }
    }
  }

  for (int cur = innermost; cur >= 0; cur = blocks[static_cast<size_t>(cur)].parent) {
    const BraceBlock& b = blocks[static_cast<size_t>(cur)];
    std::optional<size_t> closeParen;
    bool isConst = false;
    size_t scan = b.openTok;
    while (scan > 0) {
      --scan;
      if (isNonCode(toks[scan])) continue;
      if (toks[scan].kind == TokKind::Symbol) {
        const QString& s = toks[scan].text;
        if (s == QLatin1String(";") || s == QLatin1String("{") || s == QLatin1String("}")) break;
        if (s == QLatin1String(")")) {
          closeParen = scan;
          break;
        }
      } else if (toks[scan].kind == TokKind::Ident && toks[scan].text == QLatin1String("const")) {
        isConst = true;
      }
    }
    if (!closeParen.has_value()) continue;
    const auto openParen = findMatchingOpenParen(toks, *closeParen);
    if (!openParen.has_value()) continue;
    const auto nameTok = prevCodeTok(toks, *openParen);
    if (!nameTok.has_value() || toks[*nameTok].kind != TokKind::Ident) continue;
    if (isControlKeyword(toks[*nameTok].text)) continue;

    size_t limit = (b.parent >= 0) ? (blocks[static_cast<size_t>(b.parent)].openTok + 1) : 0;
    std::uint64_t minBoundaryByte =
        (b.parent >= 0) ? (blocks[static_cast<size_t>(b.parent)].openByte + 1) : 0;
    // Never scan function signatures past preprocessor directives (#include, #define, #pragma, #if*).
    for (size_t k = limit; k < *nameTok; ++k) {
      if (toks[k].kind == TokKind::Symbol && toks[k].text == QLatin1String("#") &&
          isPreprocessorHashAt(src, toks[k].begin)) {
        const std::uint64_t dirEnd = findPreprocessorDirectiveEnd(src, toks[k].begin);
        minBoundaryByte = (std::max)(minBoundaryByte, dirEnd);
        while (k < *nameTok && toks[k].begin < dirEnd) ++k;
        limit = k;
        if (k > 0) --k;
      }
    }

    size_t sigStart = *nameTok;
    while (sigStart > limit) {
      --sigStart;
      if (isNonCode(toks[sigStart])) continue;
      if (toks[sigStart].kind == TokKind::Symbol &&
          (toks[sigStart].text == QLatin1String(";") || toks[sigStart].text == QLatin1String("{") ||
           toks[sigStart].text == QLatin1String("}") || toks[sigStart].text == QLatin1String(":"))) {
        minBoundaryByte = (std::max)(minBoundaryByte, toks[sigStart].end);
        ++sigStart;
        break;
      }
    }
    while (sigStart < *nameTok && isNonCode(toks[sigStart])) ++sigStart;

    std::uint64_t declStartByte = lineStartOffset(src, toks[sigStart].begin);
    for (size_t c = sigStart; c > limit; --c) {
      const Token& prevTok = toks[c - 1];
      if (!isNonCode(prevTok)) break;
      if (prevTok.begin < minBoundaryByte) break;
      if (hasBlankLineBetween(src, prevTok.end, declStartByte)) break;
      declStartByte = lineStartOffset(src, prevTok.begin);
    }

    QString qualClass;
    size_t retEnd = *nameTok;
    if (const auto maybeScope = prevCodeTok(toks, *nameTok);
        maybeScope.has_value() && toks[*maybeScope].text == QLatin1String("::")) {
      if (const auto clsTok = prevCodeTok(toks, *maybeScope);
          clsTok.has_value() && toks[*clsTok].kind == TokKind::Ident) {
        qualClass = toks[*clsTok].text;
        retEnd = *clsTok;
      }
    }

    QStringList retParts;
    for (size_t k = sigStart; k < retEnd; ++k) {
      if (isNonCode(toks[k])) continue;
      const QString& t = toks[k].text;
      if (t == QLatin1String("static") || t == QLatin1String("inline") ||
          t == QLatin1String("virtual") || t == QLatin1String("constexpr") ||
          t == QLatin1String("explicit") || t == QLatin1String("friend")) {
        continue;
      }
      retParts.append(t);
    }

    EnclosingFuncInfo fn;
    fn.blockIdx = cur;
    fn.declStartByte = declStartByte;
    fn.bodyOpenByte = b.openByte;
    fn.bodyCloseByte = b.closeByte;
    fn.paramOpenTok = *openParen;
    fn.paramCloseTok = *closeParen;
    fn.returnType = retParts.isEmpty() ? QStringLiteral("void")
                                       : normalizeTypeString(retParts.join(QLatin1Char(' ')));
    fn.qualifiedClassName = qualClass;
    fn.isConstMethod = isConst;

    if (b.parent >= 0) {
      if (auto ci = detectClassBlock(toks, blocks, b.parent); ci.has_value()) {
        fn.isInlineInClass = true;
        fn.classInfo = std::move(*ci);
      }
    }
    if (!fn.isInlineInClass && !qualClass.isEmpty()) {
      if (auto ci = findClassByName(toks, blocks, qualClass); ci.has_value()) {
        fn.classInfo = std::move(*ci);
      } else {
        fn.classInfo.name = qualClass;
      }
    }
    return fn;
  }
  return std::nullopt;
}

void collectFunctionParams(const std::vector<Token>& toks,
                           const EnclosingFuncInfo& fn,
                           std::vector<VarDecl>* outVars,
                           bool isCpp) {
  int angle = 0;
  int paren = 0;
  size_t paramStart = fn.paramOpenTok + 1;
  for (size_t i = fn.paramOpenTok + 1; i <= fn.paramCloseTok; ++i) {
    const bool atEnd = (i == fn.paramCloseTok);
    if (!atEnd && !isNonCode(toks[i]) && toks[i].kind == TokKind::Symbol) {
      if (isCpp && toks[i].text == QLatin1String("<")) ++angle;
      else if (isCpp && toks[i].text == QLatin1String(">") && angle > 0) --angle;
      else if (isCpp && toks[i].text == QLatin1String(">>") && angle >= 2) angle -= 2;
      else if (toks[i].text == QLatin1String("(")) ++paren;
      else if (toks[i].text == QLatin1String(")") && paren > 0) --paren;
    }
    if (atEnd || (angle == 0 && paren == 0 && toks[i].kind == TokKind::Symbol &&
                  toks[i].text == QLatin1String(","))) {
      (void)parseDeclFragment(toks, paramStart, i, fn.blockIdx, true, isCpp, outVars);
      paramStart = i + 1;
    }
  }
}

void collectLocalDeclsInRange(const std::vector<Token>& toks,
                              const std::vector<BraceBlock>& blocks,
                              std::uint64_t rangeBegin,
                              std::uint64_t rangeEnd,
                              int requiredVisibleAtBlock,
                              std::vector<VarDecl>* outVars,
                              bool isCpp) {
  size_t stmtStart = 0;
  while (stmtStart < toks.size() && toks[stmtStart].begin < rangeBegin) ++stmtStart;
  size_t i = stmtStart;
  int parenDepth = 0, bracketDepth = 0;
  while (i < toks.size() && toks[i].end <= rangeEnd) {
    if (isNonCode(toks[i])) { ++i; continue; }
    if (parenDepth == 0 && bracketDepth == 0 && toks[i].kind == TokKind::Ident &&
        toks[i].text == QLatin1String("for")) {
      const auto lp = nextCodeTok(toks, i);
      if (lp.has_value() && toks[*lp].end <= rangeEnd && toks[*lp].text == QLatin1String("(")) {
        int relParen = 0, relBracket = 0, relBrace = 0;
        std::optional<size_t> firstSep, closeParen;
        for (size_t k = *lp + 1; k < toks.size() && toks[k].end <= rangeEnd; ++k) {
          if (isNonCode(toks[k]) || toks[k].kind != TokKind::Symbol) continue;
          const QString& s = toks[k].text;
          if (s == QLatin1String("(")) ++relParen;
          else if (s == QLatin1String(")")) { if (relParen == 0) { closeParen = k; break; } --relParen; }
          else if (s == QLatin1String("[")) ++relBracket;
          else if (s == QLatin1String("]") && relBracket > 0) --relBracket;
          else if (s == QLatin1String("{")) ++relBrace;
          else if (s == QLatin1String("}") && relBrace > 0) --relBrace;
          else if (!firstSep.has_value() && !relParen && !relBracket && !relBrace &&
                   (s == QLatin1String(";") || s == QLatin1String(":"))) {
            firstSep = k;
          }
        }
        if (firstSep.has_value() && (*lp + 1) < *firstSep) {
          const int blk = blockAtOffset(blocks, toks[*lp + 1].begin);
          if (requiredVisibleAtBlock < 0 || isBlockAncestor(blocks, blk, requiredVisibleAtBlock)) {
            (void)parseDeclFragment(toks, *lp + 1, *firstSep, blk, false, isCpp, outVars);
          }
        }
        if (!closeParen.has_value()) break;
        i = *closeParen + 1;
        stmtStart = i;
        continue;
      }
    }
    if (toks[i].kind == TokKind::Symbol) {
      const QString& s = toks[i].text;
      if (s == QLatin1String("(")) ++parenDepth;
      else if (s == QLatin1String(")") && parenDepth > 0) --parenDepth;
      else if (s == QLatin1String("[")) ++bracketDepth;
      else if (s == QLatin1String("]") && bracketDepth > 0) --bracketDepth;
      else if (parenDepth == 0 && bracketDepth == 0) {
        if (s == QLatin1String(";")) {
          const int blk = (stmtStart < toks.size()) ? blockAtOffset(blocks, toks[stmtStart].begin) : -1;
          if (requiredVisibleAtBlock < 0 || isBlockAncestor(blocks, blk, requiredVisibleAtBlock)) {
            (void)parseDeclFragment(toks, stmtStart, i, blk, false, isCpp, outVars);
          }
          stmtStart = i + 1;
        } else if (s == QLatin1String("{") || s == QLatin1String("}")) {
          stmtStart = i + 1;
        }
      }
    }
    ++i;
  }
}

}  // namespace gridlock::core::refactor::extract_detail
