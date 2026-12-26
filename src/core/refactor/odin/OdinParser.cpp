/**
 * @file OdinParser.cpp
 * @brief Top-level Odin parser (package, imports, attributes, procedures with grouped/default/using
 *        parameters and named/multiple returns, structs/enums/unions) and query methods.
 */

#include "OdinParserInternal.hpp"

#include <algorithm>

namespace gridlock::core::refactor::odin {

using namespace gridlock::core::refactor::ast;

namespace detail {

namespace {

[[nodiscard]] bool isLineContinuationOp(std::string_view op) noexcept {
  return op == "+" || op == "-" || op == "*" || op == "/" || op == "%" || op == "=" ||
         op == ":=" || op == "::" || op == "&&" || op == "||" || op == "&" || op == "|" ||
         op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=" ||
         op == "+=" || op == "-=" || op == "*=" || op == "/=";
}

}  // namespace

OdinParserImpl::OdinParserImpl(std::string_view src) : m_src(src) {
  m_out.arena = AstArena(std::string(src));
  m_out.tokens = tokenizeWithTrivia(src, SyntaxLexProfile::odin());
  m_out.moduleNode = m_out.arena.addNode(
      AstNodeKind::Module, m_out.tokens.spanFromBytes(0u, src.size()), kInvalidNodeId);
}

OdinParsedFile OdinParserImpl::run() {
  parseTopLevel(0, codeTokenCount(), m_out.moduleNode);
  m_out.scopeGraph = ScopeGraph::build(m_out.arena, m_out.moduleNode);
  return std::move(m_out);
}

std::size_t OdinParserImpl::findStatementEnd(std::size_t start, std::size_t end) const noexcept {
  std::size_t i = start;
  while (i < end) {
    if (tok(i).kind == TriviaTokenKind::Semicolon) return i;
    if (tok(i).kind == TriviaTokenKind::LParen || tok(i).kind == TriviaTokenKind::LBracket ||
        tok(i).kind == TriviaTokenKind::LBrace) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
        i = *cl + 1;
        if (i < end && !sameLine(*cl, i)) return i;
        continue;
      }
    }
    const std::size_t cur = i;
    ++i;
    if (i < end && !sameLine(cur, i)) {
      const auto k = tok(cur).kind;
      if (k == TriviaTokenKind::Comma || k == TriviaTokenKind::Dot ||
          k == TriviaTokenKind::Arrow || k == TriviaTokenKind::Colon ||
          (k == TriviaTokenKind::Operator && isLineContinuationOp(text(cur)))) {
        continue;
      }
      return i;
    }
  }
  return end;
}

std::pair<SyntaxSpan, std::size_t> OdinParserImpl::skipAttributes(std::size_t start,
                                                                  std::size_t end,
                                                                  bool* outPrivate,
                                                                  bool* outPrivateFile,
                                                                  bool* outTest) {
  if (outPrivate) *outPrivate = false;
  if (outPrivateFile) *outPrivateFile = false;
  if (outTest) *outTest = false;
  std::size_t i = start;
  std::uint64_t aStart = 0;
  std::uint64_t aEnd = 0;
  bool any = false;
  while (i < end && isOp(i, end, "@")) {
    const std::uint64_t s = tok(i).span.start;
    std::size_t next = i + 1;
    if (next < end && tok(next).kind == TriviaTokenKind::LParen) {
      const auto cl = findMatchingDelimiter(m_out.tokens, next);
      if (!cl.has_value() || *cl >= end) break;
      const std::string_view attrText =
          m_out.tokens.spanFromBytes(tok(next).span.start, tok(*cl).span.end).slice(m_src);
      if (attrText.find("private=\"file\"") != std::string_view::npos ||
          attrText.find("private = \"file\"") != std::string_view::npos) {
        if (outPrivateFile) *outPrivateFile = true;
        if (outPrivate) *outPrivate = true;
      } else if (attrText.find("private") != std::string_view::npos) {
        if (outPrivate) *outPrivate = true;
      }
      if (attrText.find("test") != std::string_view::npos && outTest) *outTest = true;
      if (!any) aStart = s;
      aEnd = tok(*cl).span.end;
      any = true;
      i = *cl + 1;
    } else if (next < end && tok(next).kind == TriviaTokenKind::Identifier) {
      if (text(next) == "private" && outPrivate) *outPrivate = true;
      if (text(next) == "test" && outTest) *outTest = true;
      if (!any) aStart = s;
      aEnd = tok(next).span.end;
      any = true;
      i = next + 1;
    } else {
      break;
    }
  }
  return {any ? m_out.tokens.spanFromBytes(aStart, aEnd) : SyntaxSpan{}, i};
}

void OdinParserImpl::parseTopLevel(std::size_t start, std::size_t end, NodeId parentNode) {
  std::size_t i = start;
  while (i < end) {
    if (tok(i).kind == TriviaTokenKind::Semicolon) {
      ++i;
      continue;
    }
    if (isWord(i, end, "package") && i + 1 < end && tok(i + 1).kind == TriviaTokenKind::Identifier) {
      m_out.packageName = std::string(text(i + 1));
      m_out.packageSpan = m_out.tokens.spanFromBytes(tok(i).span.start, tok(i + 1).span.end);
      i += 2;
      continue;
    }
    if (isWord(i, end, "import")) {
      i = parseImport(i, end, parentNode);
      continue;
    }

    const std::size_t itemStartIdx = i;
    bool isPrivate = false, isPrivateFile = false, isTest = false;
    const auto [attrsSpan, afterAttrs] =
        skipAttributes(i, end, &isPrivate, &isPrivateFile, &isTest);
    i = afterAttrs;
    if (i >= end) break;

    if (tok(i).kind == TriviaTokenKind::Identifier && i + 1 < end &&
        (isOp(i + 1, end, "::") || isOp(i + 1, end, ":=") ||
         tok(i + 1).kind == TriviaTokenKind::Colon)) {
      i = parseNamedDecl(itemStartIdx, attrsSpan, isPrivate, isPrivateFile, isTest, i, end, parentNode);
      continue;
    }

    if (tok(i).kind == TriviaTokenKind::LBrace || tok(i).kind == TriviaTokenKind::LParen ||
        tok(i).kind == TriviaTokenKind::LBracket) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
        i = *cl + 1;
        continue;
      }
    }
    ++i;
  }
}

std::size_t OdinParserImpl::parseImport(std::size_t kwIdx, std::size_t end, NodeId parentNode) {
  std::size_t i = kwIdx + 1;
  std::string alias;
  SyntaxSpan aliasSpan;
  if (i < end && tok(i).kind == TriviaTokenKind::Identifier && i + 1 < end &&
      tok(i + 1).kind == TriviaTokenKind::String && sameLine(kwIdx, i)) {
    alias = std::string(text(i));
    aliasSpan = tok(i).span;
    ++i;
  }
  if (i >= end || tok(i).kind != TriviaTokenKind::String) return i;
  const SyntaxSpan pathSpan = tok(i).span;
  std::string_view raw = text(i);
  if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') raw = raw.substr(1, raw.size() - 2);
  const std::string rawPath(raw);

  std::string collection;
  std::string_view tail = raw;
  if (const std::size_t colon = raw.find(':'); colon != std::string_view::npos) {
    collection = std::string(raw.substr(0, colon));
    tail = raw.substr(colon + 1);
  }
  if (const std::size_t slash = tail.rfind('/'); slash != std::string_view::npos) {
    tail = tail.substr(slash + 1);
  }
  const std::string effName = alias.empty() ? std::string(tail) : alias;
  const SyntaxSpan fullSpan = m_out.tokens.spanFromBytes(tok(kwIdx).span.start, tok(i).span.end);
  const NodeId nid = m_out.arena.addNode(AstNodeKind::Import, fullSpan, parentNode);
  if (nid != kInvalidNodeId) m_out.arena.nodeMut(nid).nameSpan = aliasSpan.isEmpty() ? pathSpan : aliasSpan;

  m_out.imports.push_back(OdinImportInfo{nid, alias, rawPath, effName, collection, fullSpan, aliasSpan, pathSpan});
  ++i;
  if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) ++i;
  return i;
}

void OdinParserImpl::parseParamList(std::size_t openParen,
                                    std::size_t closeParen,
                                    NodeId procNode,
                                    OdinProcInfo& procInfo) {
  struct PendingParam {
    std::string name;
    SyntaxSpan nameSpan;
    SyntaxSpan span;
    bool isUsing = false;
  };
  std::vector<PendingParam> pending;

  std::size_t i = openParen + 1;
  while (i < closeParen) {
    const std::size_t pStart = i;
    int p = 0, b = 0, br = 0;
    while (i < closeParen) {
      const auto k = tok(i).kind;
      if (k == TriviaTokenKind::LParen) ++p;
      else if (k == TriviaTokenKind::RParen && p > 0) --p;
      else if (k == TriviaTokenKind::LBracket) ++b;
      else if (k == TriviaTokenKind::RBracket && b > 0) --b;
      else if (k == TriviaTokenKind::LBrace) ++br;
      else if (k == TriviaTokenKind::RBrace && br > 0) --br;
      else if (k == TriviaTokenKind::Comma && p == 0 && b == 0 && br == 0) break;
      ++i;
    }
    const std::size_t pEnd = i;
    if (i < closeParen && tok(i).kind == TriviaTokenKind::Comma) ++i;
    if (pStart >= pEnd) continue;

    std::size_t cur = pStart;
    bool isUsing = false;
    while (cur < pEnd) {
      if (isWord(cur, pEnd, "using")) { isUsing = true; ++cur; }
      else if (isOp(cur, pEnd, "#") && cur + 1 < pEnd) { cur += 2; }
      else break;
    }
    if (cur >= pEnd) continue;

    // Look for `:` or `:=` separating name and type/default.
    std::size_t colonIdx = pEnd;
    std::size_t eqIdx = pEnd;
    int dp = 0, db = 0, dbr = 0;
    for (std::size_t k = cur; k < pEnd; ++k) {
      const auto tk = tok(k).kind;
      if (tk == TriviaTokenKind::LParen) ++dp;
      else if (tk == TriviaTokenKind::RParen && dp > 0) --dp;
      else if (tk == TriviaTokenKind::LBracket) ++db;
      else if (tk == TriviaTokenKind::RBracket && db > 0) --db;
      else if (tk == TriviaTokenKind::LBrace) ++dbr;
      else if (tk == TriviaTokenKind::RBrace && dbr > 0) --dbr;
      else if (dp == 0 && db == 0 && dbr == 0) {
        if (tk == TriviaTokenKind::Colon && colonIdx == pEnd) colonIdx = k;
        else if (isOp(k, pEnd, "=") && eqIdx == pEnd) eqIdx = k;
      }
    }

    if (colonIdx == pEnd && tok(cur).kind == TriviaTokenKind::Identifier) {
      // Grouped parameter name without type yet (e.g. `a` in `a, b: int`)!
      pending.push_back(PendingParam{
          std::string(text(cur)),
          tok(cur).span,
          m_out.tokens.spanFromBytes(tok(pStart).span.start, tok(pEnd - 1).span.end),
          isUsing,
      });
      continue;
    }

    if (colonIdx < pEnd && tok(cur).kind == TriviaTokenKind::Identifier) {
      pending.push_back(PendingParam{
          std::string(text(cur)),
          tok(cur).span,
          m_out.tokens.spanFromBytes(tok(pStart).span.start, tok(pEnd - 1).span.end),
          isUsing,
      });
      const std::size_t typeStart = colonIdx + 1;
      const std::size_t typeEnd = (eqIdx < pEnd) ? eqIdx : pEnd;
      SyntaxSpan typeSpan;
      std::string typeText;
      if (typeStart < typeEnd) {
        typeSpan = m_out.tokens.spanFromBytes(tok(typeStart).span.start, tok(typeEnd - 1).span.end);
        typeText = std::string(trimSv(typeSpan.slice(m_src)));
      }
      std::string defText;
      if (eqIdx + 1 < pEnd) {
        defText = std::string(trimSv(
            m_out.tokens.spanFromBytes(tok(eqIdx + 1).span.start, tok(pEnd - 1).span.end).slice(m_src)));
      }
      const bool isPoly = (typeText.find('$') != std::string::npos);
      const bool isVar = typeText.starts_with("..");
      for (const auto& pp : pending) {
        OdinParamInfo pi;
        pi.name = pp.name;
        pi.nameSpan = pp.nameSpan;
        pi.span = pp.span;
        pi.typeSpan = typeSpan;
        pi.typeText = typeText;
        pi.defaultValueText = defText;
        pi.isUsing = pp.isUsing || isUsing;
        pi.isPoly = isPoly;
        pi.isVariadic = isVar;
        const NodeId pNode = m_out.arena.addNode(AstNodeKind::Param, pi.span, procNode);
        if (pNode != kInvalidNodeId) {
          m_out.arena.nodeMut(pNode).nameSpan = pi.nameSpan;
          m_out.arena.nodeMut(pNode).typeSpan = pi.typeSpan;
        }
        procInfo.params.push_back(std::move(pi));
      }
      pending.clear();
    }
  }
}

void OdinParserImpl::parseReturnSpec(std::size_t retStart,
                                     std::size_t retEnd,
                                     NodeId procNode,
                                     OdinProcInfo& procInfo) {
  if (retStart >= retEnd) return;
  if (tok(retStart).kind == TriviaTokenKind::LParen) {
    const auto cl = findMatchingDelimiter(m_out.tokens, retStart);
    if (!cl.has_value() || *cl >= retEnd) return;
    std::size_t i = retStart + 1;
    std::vector<std::pair<std::string, SyntaxSpan>> pendingNames;
    while (i < *cl) {
      const std::size_t s = i;
      int p = 0, b = 0, br = 0;
      while (i < *cl) {
        const auto k = tok(i).kind;
        if (k == TriviaTokenKind::LParen) ++p;
        else if (k == TriviaTokenKind::RParen && p > 0) --p;
        else if (k == TriviaTokenKind::LBracket) ++b;
        else if (k == TriviaTokenKind::RBracket && b > 0) --b;
        else if (k == TriviaTokenKind::LBrace) ++br;
        else if (k == TriviaTokenKind::RBrace && br > 0) --br;
        else if (k == TriviaTokenKind::Comma && p == 0 && b == 0 && br == 0) break;
        ++i;
      }
      const std::size_t e = i;
      if (i < *cl && tok(i).kind == TriviaTokenKind::Comma) ++i;
      if (s >= e) continue;

      if (s + 1 < e && tok(s).kind == TriviaTokenKind::Identifier &&
          tok(s + 1).kind == TriviaTokenKind::Colon) {
        const std::string ty(trimSv(
            m_out.tokens.spanFromBytes(tok(s + 2).span.start, tok(e - 1).span.end).slice(m_src)));
        pendingNames.emplace_back(std::string(text(s)), tok(s).span);
        for (const auto& [rn, rSpan] : pendingNames) {
          procInfo.returns.push_back(OdinReturnInfo{rn, ty, rSpan});
          const NodeId rnNode = m_out.arena.addNode(AstNodeKind::Param, rSpan, procNode);
          if (rnNode != kInvalidNodeId) m_out.arena.nodeMut(rnNode).nameSpan = rSpan;
        }
        pendingNames.clear();
      } else {
        const std::string ty(trimSv(
            m_out.tokens.spanFromBytes(tok(s).span.start, tok(e - 1).span.end).slice(m_src)));
        procInfo.returns.push_back(OdinReturnInfo{"", ty, {}});
      }
    }
    return;
  }

  const std::string ty(trimSv(
      m_out.tokens.spanFromBytes(tok(retStart).span.start, tok(retEnd - 1).span.end).slice(m_src)));
  procInfo.returns.push_back(OdinReturnInfo{"", ty, {}});
}

std::size_t OdinParserImpl::parseNamedDecl(std::size_t itemStartIdx,
                                           SyntaxSpan attrsSpan,
                                           bool isPrivate,
                                           bool isPrivateFile,
                                           bool isTest,
                                           std::size_t nameIdx,
                                           std::size_t end,
                                           NodeId parentNode) {
  const SyntaxSpan nameSpan = tok(nameIdx).span;
  const std::string declName(text(nameIdx));
  std::size_t i = nameIdx + 1;

  if (isOp(i, end, "::")) {
    ++i;
    // Skip optional `#force_inline` / `#optional_ok` directive before `proc`.
    while (isOp(i, end, "#") && i + 1 < end && tok(i + 1).kind == TriviaTokenKind::Identifier) {
      i += 2;
    }

    // 1. Procedure declaration `name :: proc ["cc"] (...) [-> ...] { ... }`.
    if (isWord(i, end, "proc")) {
      ++i;
      std::string cc;
      if (i < end && tok(i).kind == TriviaTokenKind::String) {
        std::string_view s = text(i);
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
        cc = std::string(s);
        ++i;
      }
      if (i >= end || tok(i).kind != TriviaTokenKind::LParen) return i;
      const auto closeParen = findMatchingDelimiter(m_out.tokens, i);
      if (!closeParen.has_value() || *closeParen >= end) return end;
      const std::size_t openParen = i;
      const std::size_t closeParenIdx = *closeParen;
      const SyntaxSpan paramsSpan =
          m_out.tokens.spanFromBytes(tok(openParen).span.start, tok(closeParenIdx).span.end);
      i = closeParenIdx + 1;

      SyntaxSpan retSpan;
      std::size_t retStart = end, retEnd = end;
      if (i < end && tok(i).kind == TriviaTokenKind::Arrow) {
        ++i;
        retStart = i;
        while (i < end && tok(i).kind != TriviaTokenKind::LBrace &&
               tok(i).kind != TriviaTokenKind::Semicolon && !isWord(i, end, "where")) {
          if (tok(i).kind == TriviaTokenKind::LParen || tok(i).kind == TriviaTokenKind::LBracket) {
            if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
              i = *cl + 1;
              continue;
            }
          }
          ++i;
        }
        retEnd = i;
        if (retStart < retEnd) {
          retSpan = m_out.tokens.spanFromBytes(tok(retStart).span.start, tok(retEnd - 1).span.end);
        }
      }

      while (i < end && tok(i).kind != TriviaTokenKind::LBrace &&
             tok(i).kind != TriviaTokenKind::Semicolon && !isOp(i, end, "---")) {
        ++i;
      }

      SyntaxSpan bodySpan;
      std::size_t bodyOpen = end, bodyClose = end, nextIdx = i;
      if (i < end && tok(i).kind == TriviaTokenKind::LBrace) {
        bodyOpen = i;
        const auto cl = findMatchingDelimiter(m_out.tokens, i);
        bodyClose = (cl.has_value() && *cl < end) ? *cl : (end - 1);
        bodySpan = m_out.tokens.spanFromBytes(tok(bodyOpen).span.start, tok(bodyClose).span.end);
        nextIdx = bodyClose + 1;
      } else if (i < end) {
        nextIdx = i + 1;
      }

      const std::size_t endTok = (nextIdx > itemStartIdx) ? (nextIdx - 1) : itemStartIdx;
      const SyntaxSpan fullSpan =
          m_out.tokens.spanFromBytes(tok(itemStartIdx).span.start, tok(endTok).span.end);
      const NodeId procNode = m_out.arena.addNode(AstNodeKind::FnDecl, fullSpan, parentNode);
      if (procNode != kInvalidNodeId) {
        auto& n = m_out.arena.nodeMut(procNode);
        n.nameSpan = nameSpan;
        n.typeSpan = retSpan;
        n.bodySpan = bodySpan;
        if (!isPrivate) n.flags |= AstNodeFlags::IsPublic;
      }

      const std::size_t procIdx = m_out.procs.size();
      OdinProcInfo info;
      info.nodeId = procNode;
      info.name = declName;
      info.callingConv = std::move(cc);
      info.fullSpan = fullSpan;
      info.attrsSpan = attrsSpan;
      info.nameSpan = nameSpan;
      info.paramsSpan = paramsSpan;
      info.returnSpan = retSpan;
      info.bodySpan = bodySpan;
      info.isPrivate = isPrivate;
      info.isPrivateFile = isPrivateFile;
      info.isTest = isTest;

      parseParamList(openParen, closeParenIdx, procNode, info);
      if (retStart < retEnd) parseReturnSpec(retStart, retEnd, procNode, info);
      if (bodyOpen < end && bodyClose < end && procNode != kInvalidNodeId) {
        const NodeId bodyNode = m_out.arena.addNode(AstNodeKind::Block, bodySpan, procNode);
        info.bodyNodeId = bodyNode;
        if (bodyNode != kInvalidNodeId) {
          parseBlockStatements(bodyOpen + 1, bodyClose, bodyNode, procIdx, 0);
        }
      }

      m_out.procs.push_back(std::move(info));
      m_out.decls.push_back(OdinDeclInfo{
          procNode, AstNodeKind::FnDecl, declName, fullSpan, attrsSpan, nameSpan, isPrivate, isPrivateFile});
      return nextIdx;
    }

    // 2. Type declaration (`struct`, `enum`, `union`).
    if (isWord(i, end, "struct") || isWord(i, end, "enum") || isWord(i, end, "union")) {
      const std::string kw(text(i));
      const AstNodeKind kind = (kw == "enum") ? AstNodeKind::EnumDecl : AstNodeKind::StructDecl;
      ++i;
      while (i < end && tok(i).kind != TriviaTokenKind::LBrace) {
        if (tok(i).kind == TriviaTokenKind::LParen) {
          if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
            i = *cl + 1;
            continue;
          }
        }
        ++i;
      }
      if (i >= end || tok(i).kind != TriviaTokenKind::LBrace) return end;
      const std::size_t openB = i;
      const auto cl = findMatchingDelimiter(m_out.tokens, openB);
      const std::size_t closeB = (cl.has_value() && *cl < end) ? *cl : (end - 1);
      const SyntaxSpan bodySpan = m_out.tokens.spanFromBytes(tok(openB).span.start, tok(closeB).span.end);
      const SyntaxSpan fullSpan =
          m_out.tokens.spanFromBytes(tok(itemStartIdx).span.start, tok(closeB).span.end);

      const NodeId tNode = m_out.arena.addNode(kind, fullSpan, parentNode);
      if (tNode != kInvalidNodeId) {
        m_out.arena.nodeMut(tNode).nameSpan = nameSpan;
        m_out.arena.nodeMut(tNode).bodySpan = bodySpan;
      }
      OdinTypeDeclInfo tInfo{tNode, kind, declName, kw, fullSpan, attrsSpan, nameSpan, bodySpan, {}, {}};

      std::size_t fi = openB + 1;
      while (fi < closeB) {
        if (kw == "enum") {
          if (tok(fi).kind == TriviaTokenKind::Identifier) {
            tInfo.enumVariants.emplace_back(text(fi));
            ++fi;
            while (fi < closeB && tok(fi).kind != TriviaTokenKind::Comma && sameLine(fi - 1, fi)) ++fi;
            if (fi < closeB && tok(fi).kind == TriviaTokenKind::Comma) ++fi;
            continue;
          }
        } else {
          const std::size_t fStart = fi;
          bool fUsing = false;
          if (isWord(fi, closeB, "using")) { fUsing = true; ++fi; }
          if (fi + 1 < closeB && tok(fi).kind == TriviaTokenKind::Identifier &&
              tok(fi + 1).kind == TriviaTokenKind::Colon) {
            const SyntaxSpan fnSpan = tok(fi).span;
            const std::string fName(text(fi));
            fi += 2;
            const std::size_t tStart = fi;
            while (fi < closeB && tok(fi).kind != TriviaTokenKind::Comma) {
              if (fi > tStart && !sameLine(fi - 1, fi)) break;
              ++fi;
            }
            const std::string fType =
                (tStart < fi)
                    ? std::string(trimSv(
                          m_out.tokens.spanFromBytes(tok(tStart).span.start, tok(fi - 1).span.end)
                              .slice(m_src)))
                    : std::string();
            const SyntaxSpan fSpan = m_out.tokens.spanFromBytes(
                tok(fStart).span.start, tok(fi > fStart ? fi - 1 : fStart).span.end);
            tInfo.fields.push_back(OdinFieldInfo{fName, fType, fSpan, fnSpan, fUsing});
            if (fi < closeB && tok(fi).kind == TriviaTokenKind::Comma) ++fi;
            continue;
          }
        }
        ++fi;
      }
      m_out.structs.push_back(std::move(tInfo));
      m_out.decls.push_back(OdinDeclInfo{
          tNode, kind, declName, fullSpan, attrsSpan, nameSpan, isPrivate, isPrivateFile});
      return closeB + 1;
    }
  }

  // 3. General top-level constant or variable declaration.
  const std::size_t stmtEnd = findStatementEnd(itemStartIdx, end);
  const std::size_t lastTok = (stmtEnd > itemStartIdx) ? (stmtEnd - 1) : itemStartIdx;
  const SyntaxSpan fullSpan =
      m_out.tokens.spanFromBytes(tok(itemStartIdx).span.start, tok(lastTok).span.end);
  const NodeId dNode = m_out.arena.addNode(AstNodeKind::ConstDecl, fullSpan, parentNode);
  if (dNode != kInvalidNodeId) m_out.arena.nodeMut(dNode).nameSpan = nameSpan;
  m_out.decls.push_back(OdinDeclInfo{
      dNode, AstNodeKind::ConstDecl, declName, fullSpan, attrsSpan, nameSpan, isPrivate, isPrivateFile});
  return (stmtEnd < end && tok(stmtEnd).kind == TriviaTokenKind::Semicolon) ? (stmtEnd + 1) : stmtEnd;
}

}  // namespace detail

const std::vector<std::string_view>& odinKeywords() {
  static const std::vector<std::string_view> kKeywords = {
      "asm",         "auto_cast", "bit_field", "bit_set",     "break",     "case",
      "cast",        "context",   "continue",  "defer",       "distinct",  "do",
      "dynamic",     "else",      "enum",      "fallthrough", "false",     "for",
      "foreign",     "if",        "import",    "in",          "map",       "matrix",
      "nil",         "not_in",    "or_break",  "or_continue", "or_else",   "or_return",
      "package",     "proc",      "return",    "struct",      "switch",    "transmute",
      "true",        "typeid",    "union",     "using",       "when",      "where",
  };
  return kKeywords;
}

bool isOdinKeyword(std::string_view word) noexcept {
  const auto& kws = odinKeywords();
  return std::find(kws.begin(), kws.end(), word) != kws.end();
}

bool isValidOdinIdentifier(std::string_view name) noexcept {
  if (name.empty() || isOdinKeyword(name)) return false;
  const auto first = static_cast<unsigned char>(name[0]);
  if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_')) {
    return false;
  }
  for (std::size_t i = 1; i < name.size(); ++i) {
    const auto c = static_cast<unsigned char>(name[i]);
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
      return false;
    }
  }
  return true;
}

std::optional<std::size_t> OdinParsedFile::enclosingProcIndex(
    std::uint64_t byteOffset) const noexcept {
  std::optional<std::size_t> best;
  std::uint64_t bestLen = 0;
  for (std::size_t i = 0; i < procs.size(); ++i) {
    if (procs[i].fullSpan.contains(byteOffset)) {
      const std::uint64_t len = procs[i].fullSpan.length();
      if (!best.has_value() || len < bestLen) {
        best = i;
        bestLen = len;
      }
    }
  }
  return best;
}

std::optional<std::size_t> OdinParsedFile::declIndexAtOffset(
    std::uint64_t byteOffset) const noexcept {
  for (std::size_t i = 0; i < decls.size(); ++i) {
    if (decls[i].fullSpan.contains(byteOffset)) return i;
  }
  return std::nullopt;
}

std::uint64_t OdinParsedFile::packageItemInsertionOffset() const noexcept {
  const std::string_view src = arena.source();
  std::uint64_t insAt = packageSpan.end;
  for (const auto& imp : imports) {
    insAt = (std::max)(insAt, imp.fullSpan.end);
  }
  while (insAt < src.size() && (src[insAt] == ' ' || src[insAt] == '\t' ||
                                src[insAt] == '\r' || src[insAt] == '\n')) {
    ++insAt;
  }
  return insAt;
}

OdinParsedFile parseOdinFile(std::string_view sourceUtf8) {
  detail::OdinParserImpl parser(sourceUtf8);
  return parser.run();
}

}  // namespace gridlock::core::refactor::odin
