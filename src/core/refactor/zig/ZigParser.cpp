/**
 * @file ZigParser.cpp
 * @brief Top-level/container Zig declaration parser (imports, structs/enums/unions,
 *        functions/methods, tests), keyword/identifier validation, and `ZigParsedFile` queries.
 */

#include "ZigParserInternal.hpp"

#include <algorithm>

namespace gridlock::core::refactor::zig {

using namespace gridlock::core::refactor::ast;

namespace detail {

ZigParserImpl::ZigParserImpl(std::string_view src) : m_src(src) {
  m_out.arena = AstArena(std::string(src));
  m_out.tokens = tokenizeWithTrivia(src, SyntaxLexProfile::zig());
  m_out.moduleNode = m_out.arena.addNode(
      AstNodeKind::Module, m_out.tokens.spanFromBytes(0u, src.size()), kInvalidNodeId);
}

ZigParsedFile ZigParserImpl::run() {
  parseContainerMembers(0, codeTokenCount(), m_out.moduleNode, static_cast<std::size_t>(-1));
  m_out.scopeGraph = ScopeGraph::build(m_out.arena, m_out.moduleNode);
  return std::move(m_out);
}

void ZigParserImpl::parseContainerMembers(std::size_t start,
                                          std::size_t end,
                                          NodeId parentNode,
                                          std::size_t enclosingContainerIdx) {
  std::size_t i = start;
  while (i < end) {
    const std::size_t itemStartIdx = i;
    SyntaxSpan visSpan;
    if (isWord(i, end, "pub")) {
      visSpan = tok(i).span;
      ++i;
    }
    if (i >= end) break;

    bool isExport = false;
    bool isExtern = false;
    bool isInline = false;
    while (i < end) {
      if (isWord(i, end, "export")) {
        isExport = true;
        ++i;
      } else if (isWord(i, end, "extern")) {
        isExtern = true;
        ++i;
        if (i < end && tok(i).kind == TriviaTokenKind::String) ++i;
      } else if (isWord(i, end, "inline") || isWord(i, end, "noinline")) {
        isInline = isWord(i, end, "inline");
        ++i;
      } else if (isWord(i, end, "threadlocal")) {
        ++i;
      } else {
        break;
      }
    }
    if (i >= end) break;

    if (isWord(i, end, "const") || isWord(i, end, "var")) {
      i = parseConstOrVarDecl(itemStartIdx, visSpan, i, end, parentNode, enclosingContainerIdx);
    } else if (isWord(i, end, "fn")) {
      i = parseFnDecl(itemStartIdx, visSpan, i, end, parentNode, enclosingContainerIdx,
                      isExport, isExtern, isInline);
    } else if (isWord(i, end, "test") && enclosingContainerIdx == static_cast<std::size_t>(-1)) {
      i = parseTestDecl(i, end, parentNode);
    } else if (isWord(i, end, "comptime") && i + 1 < end && tok(i + 1).kind == TriviaTokenKind::LBrace) {
      const auto cl = findMatchingDelimiter(m_out.tokens, i + 1);
      i = (cl.has_value() && *cl < end) ? (*cl + 1) : (i + 1);
    } else {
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
}

std::size_t ZigParserImpl::parseConstOrVarDecl(std::size_t itemStartIdx,
                                               SyntaxSpan visSpan,
                                               std::size_t kwIdx,
                                               std::size_t end,
                                               NodeId parentNode,
                                               std::size_t enclosingContainerIdx) {
  const bool isVar = isWord(kwIdx, end, "var");
  std::size_t i = kwIdx + 1;
  if (i >= end || tok(i).kind != TriviaTokenKind::Identifier) return i;
  const SyntaxSpan nameSpan = tok(i).span;
  const std::string name(text(i));
  ++i;

  SyntaxSpan typeSpan;
  if (i < end && tok(i).kind == TriviaTokenKind::Colon) {
    ++i;
    const std::size_t tStart = i;
    while (i < end && !isOp(i, end, "=") && tok(i).kind != TriviaTokenKind::Semicolon) {
      if (tok(i).kind == TriviaTokenKind::LParen || tok(i).kind == TriviaTokenKind::LBracket) {
        if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
          i = *cl + 1;
          continue;
        }
      }
      ++i;
    }
    if (tStart < i) {
      typeSpan = m_out.tokens.spanFromBytes(tok(tStart).span.start, tok(i - 1).span.end);
    }
  }

  std::size_t initStart = end;
  if (isOp(i, end, "=")) {
    ++i;
    initStart = i;
  }

  // Advance to terminating `;`, skipping balanced blocks/groups.
  std::size_t containerKwIdx = end;
  std::size_t containerOpenBrace = end;
  std::size_t containerCloseBrace = end;
  if (initStart < end) {
    std::size_t probe = initStart;
    if (isWord(probe, end, "packed") || isWord(probe, end, "extern")) ++probe;
    if (isWord(probe, end, "struct") || isWord(probe, end, "enum") || isWord(probe, end, "union")) {
      containerKwIdx = probe;
      std::size_t scan = probe + 1;
      if (scan < end && tok(scan).kind == TriviaTokenKind::LParen) {
        if (const auto cl = findMatchingDelimiter(m_out.tokens, scan); cl.has_value() && *cl < end) {
          scan = *cl + 1;
        }
      }
      if (scan < end && tok(scan).kind == TriviaTokenKind::LBrace) {
        containerOpenBrace = scan;
        if (const auto cl = findMatchingDelimiter(m_out.tokens, scan); cl.has_value() && *cl < end) {
          containerCloseBrace = *cl;
        }
      }
    }
  }

  while (i < end && tok(i).kind != TriviaTokenKind::Semicolon) {
    if (tok(i).kind == TriviaTokenKind::LBrace || tok(i).kind == TriviaTokenKind::LParen ||
        tok(i).kind == TriviaTokenKind::LBracket) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
        i = *cl + 1;
        continue;
      }
    }
    ++i;
  }
  const std::size_t endTok = (i < end) ? i : (end - 1);
  const std::size_t nextIdx = (i < end) ? (i + 1) : end;
  const SyntaxSpan fullSpan =
      m_out.tokens.spanFromBytes(tok(itemStartIdx).span.start, tok(endTok).span.end);

  // Case 1: `@import("...")`.
  if (initStart + 3 < end && isBuiltin(initStart, end, "@import") &&
      tok(initStart + 1).kind == TriviaTokenKind::LParen &&
      tok(initStart + 2).kind == TriviaTokenKind::String &&
      tok(initStart + 3).kind == TriviaTokenKind::RParen) {
    const NodeId impNode = m_out.arena.addNode(AstNodeKind::Import, fullSpan, parentNode);
    if (impNode != kInvalidNodeId) {
      m_out.arena.nodeMut(impNode).nameSpan = nameSpan;
      m_out.arena.nodeMut(impNode).visibilitySpan = visSpan;
      if (!visSpan.isEmpty()) m_out.arena.nodeMut(impNode).flags |= AstNodeFlags::IsPublic;
    }
    std::string_view rawStr = text(initStart + 2);
    if (rawStr.size() >= 2 && rawStr.front() == '"' && rawStr.back() == '"') {
      rawStr = rawStr.substr(1, rawStr.size() - 2);
    }
    if (enclosingContainerIdx == static_cast<std::size_t>(-1)) {
      m_out.imports.push_back(ZigImportInfo{
          impNode, name, std::string(rawStr), fullSpan, visSpan, nameSpan, tok(initStart + 2).span,
          !visSpan.isEmpty()});
    }
    return nextIdx;
  }

  // Case 2: Container declaration (`struct`, `enum`, `union`).
  if (containerKwIdx < end && containerOpenBrace < end && containerCloseBrace < end) {
    const std::string_view cKw = text(containerKwIdx);
    const AstNodeKind cKind = (cKw == "enum") ? AstNodeKind::EnumDecl : AstNodeKind::StructDecl;
    const SyntaxSpan bodySpan = m_out.tokens.spanFromBytes(
        tok(containerOpenBrace).span.start, tok(containerCloseBrace).span.end);
    const NodeId cNode = m_out.arena.addNode(cKind, fullSpan, parentNode);
    if (cNode != kInvalidNodeId) {
      m_out.arena.nodeMut(cNode).nameSpan = nameSpan;
      m_out.arena.nodeMut(cNode).bodySpan = bodySpan;
      m_out.arena.nodeMut(cNode).visibilitySpan = visSpan;
      if (!visSpan.isEmpty()) m_out.arena.nodeMut(cNode).flags |= AstNodeFlags::IsPublic;
    }
    const std::size_t cIdx = m_out.containers.size();
    m_out.containers.push_back(ZigContainerInfo{
        cNode, cKind, name, std::string(cKw), fullSpan, visSpan, nameSpan, bodySpan,
        !visSpan.isEmpty(), {}, {}, {}});
    if (enclosingContainerIdx == static_cast<std::size_t>(-1)) {
      m_out.decls.push_back(ZigDeclInfo{
          cNode, cKind, name, fullSpan, visSpan, nameSpan, tok(kwIdx).span, !visSpan.isEmpty()});
    }
    parseContainerFieldsAndMethods(containerOpenBrace, containerCloseBrace, cNode, cIdx);
    return nextIdx;
  }

  // Case 3: General module/container `const` or `var`.
  const AstNodeKind dKind = isVar ? AstNodeKind::VarDecl : AstNodeKind::ConstDecl;
  const NodeId dNode = m_out.arena.addNode(dKind, fullSpan, parentNode);
  if (dNode != kInvalidNodeId) {
    m_out.arena.nodeMut(dNode).nameSpan = nameSpan;
    m_out.arena.nodeMut(dNode).typeSpan = typeSpan;
    m_out.arena.nodeMut(dNode).visibilitySpan = visSpan;
    if (!visSpan.isEmpty()) m_out.arena.nodeMut(dNode).flags |= AstNodeFlags::IsPublic;
    if (isVar) m_out.arena.nodeMut(dNode).flags |= AstNodeFlags::IsMutable;
  }
  if (enclosingContainerIdx == static_cast<std::size_t>(-1)) {
    m_out.decls.push_back(ZigDeclInfo{
        dNode, dKind, name, fullSpan, visSpan, nameSpan, tok(kwIdx).span, !visSpan.isEmpty()});
  }
  return nextIdx;
}

void ZigParserImpl::parseContainerFieldsAndMethods(std::size_t openBrace,
                                                   std::size_t closeBrace,
                                                   NodeId containerNode,
                                                   std::size_t containerIdx) {
  const bool isEnum = (m_out.containers[containerIdx].containerKeyword == "enum");
  std::size_t i = openBrace + 1;
  while (i < closeBrace) {
    if (isWord(i, closeBrace, "pub") || isWord(i, closeBrace, "fn") ||
        isWord(i, closeBrace, "const") || isWord(i, closeBrace, "var") ||
        isWord(i, closeBrace, "export") || isWord(i, closeBrace, "extern") ||
        isWord(i, closeBrace, "inline") || isWord(i, closeBrace, "noinline") ||
        isWord(i, closeBrace, "comptime") || isWord(i, closeBrace, "test")) {
      // Parse remaining declarations/methods inside container!
      const std::size_t declStart = i;
      SyntaxSpan visSpan;
      if (isWord(i, closeBrace, "pub")) {
        visSpan = tok(i).span;
        ++i;
      }
      bool isExport = false, isExtern = false, isInline = false;
      while (i < closeBrace) {
        if (isWord(i, closeBrace, "export")) { isExport = true; ++i; }
        else if (isWord(i, closeBrace, "extern")) {
          isExtern = true;
          ++i;
          if (i < closeBrace && tok(i).kind == TriviaTokenKind::String) ++i;
        } else if (isWord(i, closeBrace, "inline") || isWord(i, closeBrace, "noinline")) {
          isInline = isWord(i, closeBrace, "inline");
          ++i;
        } else {
          break;
        }
      }
      if (isWord(i, closeBrace, "fn")) {
        i = parseFnDecl(declStart, visSpan, i, closeBrace, containerNode, containerIdx,
                        isExport, isExtern, isInline);
      } else if (isWord(i, closeBrace, "const") || isWord(i, closeBrace, "var")) {
        i = parseConstOrVarDecl(declStart, visSpan, i, closeBrace, containerNode, containerIdx);
      } else {
        ++i;
      }
      continue;
    }

    // Struct / union field `name: Type [= default],` or enum variant `name [= val],`.
    if (tok(i).kind == TriviaTokenKind::Identifier) {
      const std::size_t fStart = i;
      const SyntaxSpan fnSpan = tok(i).span;
      const std::string fName(text(i));
      if (i + 1 < closeBrace && tok(i + 1).kind == TriviaTokenKind::Colon) {
        i += 2;
        const std::size_t tStart = i;
        std::size_t eqIdx = closeBrace;
        int p = 0, b = 0, br = 0;
        while (i < closeBrace) {
          const auto k = tok(i).kind;
          if (k == TriviaTokenKind::LParen) ++p;
          else if (k == TriviaTokenKind::RParen && p > 0) --p;
          else if (k == TriviaTokenKind::LBracket) ++b;
          else if (k == TriviaTokenKind::RBracket && b > 0) --b;
          else if (k == TriviaTokenKind::LBrace) ++br;
          else if (k == TriviaTokenKind::RBrace && br > 0) --br;
          else if (p == 0 && b == 0 && br == 0 && isOp(i, closeBrace, "=") && eqIdx == closeBrace) {
            eqIdx = i;
          } else if (p == 0 && b == 0 && br == 0 && k == TriviaTokenKind::Comma) {
            break;
          }
          ++i;
        }
        const std::size_t typeEnd = (eqIdx < i) ? eqIdx : i;
        std::string tText;
        if (tStart < typeEnd) {
          tText = std::string(trimSv(
              m_out.tokens.spanFromBytes(tok(tStart).span.start, tok(typeEnd - 1).span.end).slice(m_src)));
        }
        const SyntaxSpan fSpan = m_out.tokens.spanFromBytes(
            tok(fStart).span.start, tok(i > fStart ? i - 1 : fStart).span.end);
        m_out.containers[containerIdx].fields.push_back(
            ZigFieldInfo{fName, std::move(tText), fSpan, fnSpan, eqIdx < i});
        if (i < closeBrace && tok(i).kind == TriviaTokenKind::Comma) ++i;
        continue;
      }
      if (isEnum) {
        m_out.containers[containerIdx].enumVariants.push_back(fName);
        ++i;
        while (i < closeBrace && tok(i).kind != TriviaTokenKind::Comma) ++i;
        if (i < closeBrace && tok(i).kind == TriviaTokenKind::Comma) ++i;
        continue;
      }
    }
    ++i;
  }
}

void ZigParserImpl::parseParamList(std::size_t openParen,
                                   std::size_t closeParen,
                                   NodeId fnNode,
                                   ZigFnInfo& fnInfo) {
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
    ZigParamInfo pi;
    pi.span = m_out.tokens.spanFromBytes(tok(pStart).span.start, tok(pEnd - 1).span.end);
    while (cur < pEnd) {
      if (isWord(cur, pEnd, "comptime")) { pi.isComptime = true; ++cur; }
      else if (isWord(cur, pEnd, "noalias")) { pi.isNoalias = true; ++cur; }
      else break;
    }
    if (cur + 1 < pEnd && tok(cur).kind == TriviaTokenKind::Identifier &&
        tok(cur + 1).kind == TriviaTokenKind::Colon) {
      pi.name = std::string(text(cur));
      pi.nameSpan = tok(cur).span;
      pi.isSelf = (pi.name == "self");
      if (cur + 2 < pEnd) {
        pi.typeSpan = m_out.tokens.spanFromBytes(tok(cur + 2).span.start, tok(pEnd - 1).span.end);
        pi.typeText = std::string(trimSv(pi.typeSpan.slice(m_src)));
        pi.isAnytype = (pi.typeText == "anytype");
      }
      const NodeId pNode = m_out.arena.addNode(AstNodeKind::Param, pi.span, fnNode);
      if (pNode != kInvalidNodeId) {
        m_out.arena.nodeMut(pNode).nameSpan = pi.nameSpan;
        m_out.arena.nodeMut(pNode).typeSpan = pi.typeSpan;
        if (pi.isComptime) m_out.arena.nodeMut(pNode).flags |= AstNodeFlags::IsComptime;
      }
      fnInfo.params.push_back(std::move(pi));
    }
  }
}

std::size_t ZigParserImpl::parseFnDecl(std::size_t itemStartIdx,
                                       SyntaxSpan visSpan,
                                       std::size_t fnKwIdx,
                                       std::size_t end,
                                       NodeId parentNode,
                                       std::size_t enclosingContainerIdx,
                                       bool isExport,
                                       bool isExtern,
                                       bool isInline) {
  std::size_t i = fnKwIdx + 1;
  if (i >= end || tok(i).kind != TriviaTokenKind::Identifier) return i;
  const SyntaxSpan nameSpan = tok(i).span;
  const std::string fnName(text(i));
  ++i;

  if (i >= end || tok(i).kind != TriviaTokenKind::LParen) return i;
  const auto closeParen = findMatchingDelimiter(m_out.tokens, i);
  if (!closeParen.has_value() || *closeParen >= end) return end;
  const std::size_t openParen = i;
  const std::size_t closeParenIdx = *closeParen;
  const SyntaxSpan paramsSpan =
      m_out.tokens.spanFromBytes(tok(openParen).span.start, tok(closeParenIdx).span.end);
  i = closeParenIdx + 1;

  // Skip optional qualifiers (`align(...)`, `addrspace(...)`, `linksection(...)`, `callconv(...)`)
  // and collect return type up to `{` or `;`.
  const std::size_t retStart = i;
  while (i < end && tok(i).kind != TriviaTokenKind::LBrace &&
         tok(i).kind != TriviaTokenKind::Semicolon) {
    if (tok(i).kind == TriviaTokenKind::LParen || tok(i).kind == TriviaTokenKind::LBracket) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
        i = *cl + 1;
        continue;
      }
    }
    ++i;
  }
  SyntaxSpan retSpan;
  if (retStart < i) {
    retSpan = m_out.tokens.spanFromBytes(tok(retStart).span.start, tok(i - 1).span.end);
  }
  const std::string_view retStr = trimSv(retSpan.slice(m_src));

  SyntaxSpan bodySpan;
  std::size_t bodyOpen = end;
  std::size_t bodyClose = end;
  std::size_t nextIdx = i;
  if (i < end && tok(i).kind == TriviaTokenKind::LBrace) {
    bodyOpen = i;
    const auto cl = findMatchingDelimiter(m_out.tokens, i);
    bodyClose = (cl.has_value() && *cl < end) ? *cl : (end - 1);
    bodySpan = m_out.tokens.spanFromBytes(tok(bodyOpen).span.start, tok(bodyClose).span.end);
    nextIdx = (bodyClose + 1 <= end) ? (bodyClose + 1) : end;
  } else if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) {
    nextIdx = i + 1;
  }

  const std::size_t endTok = (nextIdx > itemStartIdx) ? (nextIdx - 1) : itemStartIdx;
  const SyntaxSpan fullSpan =
      m_out.tokens.spanFromBytes(tok(itemStartIdx).span.start, tok(endTok).span.end);

  const NodeId fnNode = m_out.arena.addNode(AstNodeKind::FnDecl, fullSpan, parentNode);
  if (fnNode != kInvalidNodeId) {
    auto& n = m_out.arena.nodeMut(fnNode);
    n.nameSpan = nameSpan;
    n.typeSpan = retSpan;
    n.bodySpan = bodySpan;
    n.visibilitySpan = visSpan;
    if (!visSpan.isEmpty()) n.flags |= AstNodeFlags::IsPublic;
  }

  const std::size_t fnIdx = m_out.functions.size();
  ZigFnInfo info;
  info.nodeId = fnNode;
  info.enclosingContainerIndex = enclosingContainerIdx;
  info.enclosingContainerNode = (enclosingContainerIdx < m_out.containers.size())
                                    ? m_out.containers[enclosingContainerIdx].nodeId
                                    : kInvalidNodeId;
  info.name = fnName;
  info.fullSpan = fullSpan;
  info.visSpan = visSpan;
  info.fnKwSpan = tok(fnKwIdx).span;
  info.nameSpan = nameSpan;
  info.paramsSpan = paramsSpan;
  info.returnTypeSpan = retSpan;
  info.bodySpan = bodySpan;
  info.isPub = !visSpan.isEmpty();
  info.isExport = isExport;
  info.isExtern = isExtern;
  info.isInline = isInline;
  info.isMethod = (enclosingContainerIdx < m_out.containers.size());
  info.returnsErrorUnion = (retStr.find('!') != std::string_view::npos);
  info.returnsOptional = retStr.starts_with('?');

  parseParamList(openParen, closeParenIdx, fnNode, info);

  if (bodyOpen < end && bodyClose < end && fnNode != kInvalidNodeId) {
    const NodeId bodyNode = m_out.arena.addNode(AstNodeKind::Block, bodySpan, fnNode);
    info.bodyNodeId = bodyNode;
    if (bodyNode != kInvalidNodeId) {
      parseBlockStatements(bodyOpen + 1, bodyClose, bodyNode, fnIdx, 0);
    }
  }

  m_out.functions.push_back(std::move(info));
  if (enclosingContainerIdx < m_out.containers.size()) {
    m_out.containers[enclosingContainerIdx].methodIndices.push_back(fnIdx);
  } else {
    m_out.decls.push_back(ZigDeclInfo{
        fnNode, AstNodeKind::FnDecl, fnName, fullSpan, visSpan, nameSpan, tok(fnKwIdx).span,
        !visSpan.isEmpty()});
  }
  return nextIdx;
}

std::size_t ZigParserImpl::parseTestDecl(std::size_t kwIdx, std::size_t end, NodeId parentNode) {
  std::size_t i = kwIdx + 1;
  std::string tName;
  if (i < end && (tok(i).kind == TriviaTokenKind::String || tok(i).kind == TriviaTokenKind::Identifier)) {
    tName = std::string(text(i));
    ++i;
  }
  if (i >= end || tok(i).kind != TriviaTokenKind::LBrace) return i;
  const auto cl = findMatchingDelimiter(m_out.tokens, i);
  const std::size_t closeBrace = (cl.has_value() && *cl < end) ? *cl : (end - 1);
  const SyntaxSpan bodySpan = m_out.tokens.spanFromBytes(tok(i).span.start, tok(closeBrace).span.end);
  const SyntaxSpan fullSpan = m_out.tokens.spanFromBytes(tok(kwIdx).span.start, tok(closeBrace).span.end);
  const NodeId tNode = m_out.arena.addNode(AstNodeKind::Block, fullSpan, parentNode);
  if (tNode != kInvalidNodeId) {
    parseBlockStatements(i + 1, closeBrace, tNode, static_cast<std::size_t>(-1), 0);
  }
  m_out.tests.push_back(ZigTestInfo{tNode, std::move(tName), fullSpan, bodySpan});
  return closeBrace + 1;
}

}  // namespace detail

const std::vector<std::string_view>& zigKeywords() {
  static const std::vector<std::string_view> kKeywords = {
      "addrspace", "align",     "allowzero", "and",       "anyframe",  "anytype",  "asm",
      "async",     "await",     "break",     "callconv",  "catch",     "comptime", "const",
      "continue",  "defer",     "else",      "enum",      "errdefer",  "error",    "export",
      "extern",    "false",     "fn",        "for",       "if",        "inline",   "linksection",
      "noalias",   "noinline",  "nosuspend", "null",      "opaque",    "or",       "orelse",
      "packed",    "pub",       "resume",    "return",    "struct",    "suspend",  "switch",
      "test",      "threadlocal","true",     "try",       "undefined", "union",    "unreachable",
      "var",       "volatile",  "while",
  };
  return kKeywords;
}

bool isZigKeyword(std::string_view word) noexcept {
  if (word.starts_with("@\"")) return false;
  const auto& kws = zigKeywords();
  return std::find(kws.begin(), kws.end(), word) != kws.end();
}

bool isValidZigIdentifier(std::string_view name) noexcept {
  if (name.empty()) return false;
  if (name.starts_with("@\"") && name.ends_with('"') && name.size() >= 4) return true;
  if (isZigKeyword(name)) return false;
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

std::optional<std::size_t> ZigParsedFile::enclosingFunctionIndex(
    std::uint64_t byteOffset) const noexcept {
  std::optional<std::size_t> best;
  std::uint64_t bestLen = 0;
  for (std::size_t i = 0; i < functions.size(); ++i) {
    if (functions[i].fullSpan.contains(byteOffset)) {
      const std::uint64_t len = functions[i].fullSpan.length();
      if (!best.has_value() || len < bestLen) {
        best = i;
        bestLen = len;
      }
    }
  }
  return best;
}

std::optional<std::size_t> ZigParsedFile::enclosingContainerIndex(
    std::uint64_t byteOffset) const noexcept {
  std::optional<std::size_t> best;
  std::uint64_t bestLen = 0;
  for (std::size_t i = 0; i < containers.size(); ++i) {
    if (containers[i].fullSpan.contains(byteOffset)) {
      const std::uint64_t len = containers[i].fullSpan.length();
      if (!best.has_value() || len < bestLen) {
        best = i;
        bestLen = len;
      }
    }
  }
  return best;
}

std::optional<std::size_t> ZigParsedFile::declIndexAtOffset(
    std::uint64_t byteOffset) const noexcept {
  for (std::size_t i = 0; i < decls.size(); ++i) {
    if (decls[i].fullSpan.contains(byteOffset)) return i;
  }
  return std::nullopt;
}

std::uint64_t ZigParsedFile::containerItemInsertionOffset() const noexcept {
  const std::string_view src = arena.source();
  std::uint64_t insertAt = 0;
  // Advance past leading `//!` container doc comments.
  if (!tokens.tokens.empty()) {
    const auto& firstTok = tokens.tokens.front();
    for (std::uint32_t ti = firstTok.leadingTriviaBegin; ti < firstTok.leadingTriviaEnd; ++ti) {
      const auto& piece = tokens.trivia[ti];
      if (piece.kind == TriviaKind::DocComment && piece.span.slice(src).starts_with("//!")) {
        insertAt = (std::max)(insertAt, piece.span.end);
      }
    }
  }
  // Advance past top-level `@import` declarations.
  for (const auto& imp : imports) {
    insertAt = (std::max)(insertAt, imp.fullSpan.end);
  }
  while (insertAt < src.size() && (src[insertAt] == ' ' || src[insertAt] == '\t' ||
                                   src[insertAt] == '\r' || src[insertAt] == '\n')) {
    ++insertAt;
  }
  return insertAt;
}

ZigParsedFile parseZigFile(std::string_view sourceUtf8) {
  detail::ZigParserImpl parser(sourceUtf8);
  return parser.run();
}

}  // namespace gridlock::core::refactor::zig
