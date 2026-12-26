/**
 * @file RustParser.cpp
 * @brief Top-level Rust item/declaration parser, keyword/identifier validators,
 *        and `RustParsedFile` query methods.
 */

#include "RustParserInternal.hpp"

#include <algorithm>

namespace gridlock::core::refactor::rust {

using namespace gridlock::core::refactor::ast;

namespace detail {

RustParserImpl::RustParserImpl(std::string_view src) : m_src(src) {
  m_out.arena = AstArena(std::string(src));
  m_out.tokens = tokenizeWithTrivia(src, rustLexProfile());
  m_out.moduleNode = m_out.arena.addNode(
      AstNodeKind::Module, m_out.tokens.spanFromBytes(0u, src.size()), kInvalidNodeId);
}

RustParsedFile RustParserImpl::run() {
  parseItemList(0, codeTokenCount(), m_out.moduleNode, static_cast<std::size_t>(-1));
  m_out.scopeGraph = ScopeGraph::build(m_out.arena, m_out.moduleNode);
  return std::move(m_out);
}

std::size_t RustParserImpl::skipAngleGroup(std::size_t start, std::size_t end) const noexcept {
  if (!isOp(start, end, "<")) return start;
  int depth = 0;
  for (std::size_t i = start; i < end; ++i) {
    if (tok(i).kind == TriviaTokenKind::LBrace || tok(i).kind == TriviaTokenKind::Semicolon) {
      return start;
    }
    if (tok(i).kind == TriviaTokenKind::Operator) {
      const std::string_view op = text(i);
      if (op == "<") {
        ++depth;
      } else if (op == ">") {
        --depth;
        if (depth == 0) return i + 1;
      } else if (op == ">>") {
        depth -= 2;
        if (depth <= 0) return i + 1;
      }
    }
  }
  return start;
}

std::pair<SyntaxSpan, std::size_t> RustParserImpl::skipOuterAttributes(std::size_t start,
                                                                       std::size_t end) {
  std::size_t i = start;
  std::uint64_t attrStart = 0;
  std::uint64_t attrEnd = 0;
  bool any = false;
  while (i + 1 < end && isOp(i, end, "#") && tok(i + 1).kind == TriviaTokenKind::LBracket) {
    const auto close = findMatchingDelimiter(m_out.tokens, i + 1);
    if (!close.has_value() || *close >= end) break;
    if (!any) attrStart = tok(i).span.start;
    attrEnd = tok(*close).span.end;
    any = true;
    i = *close + 1;
  }
  return {any ? m_out.tokens.spanFromBytes(attrStart, attrEnd) : SyntaxSpan{}, i};
}

std::pair<SyntaxSpan, std::size_t> RustParserImpl::skipVisibility(std::size_t start,
                                                                  std::size_t end) {
  if (!isWord(start, end, "pub")) return {{}, start};
  const std::uint64_t vs = tok(start).span.start;
  std::size_t i = start + 1;
  std::uint64_t ve = tok(start).span.end;
  if (i < end && tok(i).kind == TriviaTokenKind::LParen) {
    if (const auto close = findMatchingDelimiter(m_out.tokens, i); close.has_value() && *close < end) {
      ve = tok(*close).span.end;
      i = *close + 1;
    }
  }
  return {m_out.tokens.spanFromBytes(vs, ve), i};
}

void RustParserImpl::parseItemList(std::size_t start,
                                   std::size_t end,
                                   NodeId parentNode,
                                   std::size_t enclosingImplIdx) {
  std::size_t i = start;
  while (i < end) {
    if (i + 2 < end && isOp(i, end, "#") && isOp(i + 1, end, "!") &&
        tok(i + 2).kind == TriviaTokenKind::LBracket) {
      const auto close = findMatchingDelimiter(m_out.tokens, i + 2);
      i = (close.has_value() && *close < end) ? (*close + 1) : (i + 1);
      continue;
    }

    const std::size_t itemStartIdx = i;
    const auto [attrsSpan, afterAttrs] = skipOuterAttributes(i, end);
    i = afterAttrs;
    if (i >= end) break;

    const auto [visSpan, afterVis] = skipVisibility(i, end);
    i = afterVis;
    if (i >= end) break;

    const std::size_t qualStart = i;
    bool isConst = false;
    bool isAsync = false;
    bool isUnsafe = false;
    while (i < end) {
      if (isWord(i, end, "const") && i + 1 < end &&
          (isWord(i + 1, end, "fn") || isWord(i + 1, end, "unsafe") || isWord(i + 1, end, "extern"))) {
        isConst = true;
        ++i;
      } else if (isWord(i, end, "async") && i + 1 < end &&
                 (isWord(i + 1, end, "fn") || isWord(i + 1, end, "unsafe"))) {
        isAsync = true;
        ++i;
      } else if (isWord(i, end, "unsafe") && i + 1 < end &&
                 (isWord(i + 1, end, "fn") || isWord(i + 1, end, "trait") ||
                  isWord(i + 1, end, "impl") || isWord(i + 1, end, "extern"))) {
        isUnsafe = true;
        ++i;
      } else if (isWord(i, end, "extern")) {
        ++i;
        if (i < end && tok(i).kind == TriviaTokenKind::String) ++i;
      } else {
        break;
      }
    }
    if (i >= end) break;

    if (isWord(i, end, "use")) {
      i = parseUseItem(itemStartIdx, visSpan, i, end, parentNode);
    } else if (isWord(i, end, "fn")) {
      i = parseFnItem(itemStartIdx, attrsSpan, visSpan, i, end, parentNode, enclosingImplIdx,
                      isAsync, isUnsafe, isConst);
    } else if (isWord(i, end, "struct")) {
      i = parseStructItem(itemStartIdx, attrsSpan, visSpan, i, end, parentNode);
    } else if (isWord(i, end, "impl")) {
      i = parseImplItem(itemStartIdx, attrsSpan, i, end, parentNode);
    } else if (isWord(i, end, "enum") || isWord(i, end, "trait") || isWord(i, end, "mod") ||
               isWord(i, end, "const") || isWord(i, end, "static") || isWord(i, end, "type")) {
      i = parseGenericNamedItem(itemStartIdx, attrsSpan, visSpan, i, end, parentNode);
    } else {
      i = (qualStart < i) ? i : (i + 1);
      if (i < end && (tok(i).kind == TriviaTokenKind::LBrace ||
                      tok(i).kind == TriviaTokenKind::LParen ||
                      tok(i).kind == TriviaTokenKind::LBracket)) {
        if (const auto close = findMatchingDelimiter(m_out.tokens, i); close.has_value() && *close < end) {
          i = *close + 1;
        }
      }
    }
  }
}

std::size_t RustParserImpl::parseUseItem(std::size_t itemStartIdx,
                                         SyntaxSpan visSpan,
                                         std::size_t kwIdx,
                                         std::size_t end,
                                         NodeId parentNode) {
  std::size_t i = kwIdx + 1;
  const std::size_t pathStartIdx = i;
  while (i < end && tok(i).kind != TriviaTokenKind::Semicolon) {
    if (tok(i).kind == TriviaTokenKind::LBrace) {
      if (const auto close = findMatchingDelimiter(m_out.tokens, i); close.has_value() && *close < end) {
        i = *close + 1;
        continue;
      }
    }
    ++i;
  }
  const std::size_t endIdx = (i < end) ? i : (end - 1);
  const SyntaxSpan fullSpan =
      m_out.tokens.spanFromBytes(tok(itemStartIdx).span.start, tok(endIdx).span.end);
  const SyntaxSpan pathSpan =
      (pathStartIdx < i)
          ? m_out.tokens.spanFromBytes(tok(pathStartIdx).span.start, tok(i - 1).span.end)
          : SyntaxSpan{};

  const NodeId nid = m_out.arena.addNode(AstNodeKind::Import, fullSpan, parentNode);
  if (nid != kInvalidNodeId) {
    m_out.arena.nodeMut(nid).visibilitySpan = visSpan;
    if (!visSpan.isEmpty()) m_out.arena.nodeMut(nid).flags |= AstNodeFlags::IsPublic;
  }
  RustUseInfo info;
  info.nodeId = nid;
  info.span = fullSpan;
  info.visSpan = visSpan;
  info.pathSpan = pathSpan;
  info.rawPath = std::string(trimSv(pathSpan.slice(m_src)));
  info.isPub = !visSpan.isEmpty();
  m_out.uses.push_back(std::move(info));
  return (i < end) ? (i + 1) : end;
}

void RustParserImpl::parseParamList(std::size_t openParenIdx,
                                    std::size_t closeParenIdx,
                                    NodeId fnNode,
                                    RustFnInfo& fnInfo) {
  std::size_t i = openParenIdx + 1;
  while (i < closeParenIdx) {
    const std::size_t pStart = i;
    int paren = 0, brack = 0, brace = 0, angle = 0;
    while (i < closeParenIdx) {
      const auto k = tok(i).kind;
      if (k == TriviaTokenKind::LParen) ++paren;
      else if (k == TriviaTokenKind::RParen && paren > 0) --paren;
      else if (k == TriviaTokenKind::LBracket) ++brack;
      else if (k == TriviaTokenKind::RBracket && brack > 0) --brack;
      else if (k == TriviaTokenKind::LBrace) ++brace;
      else if (k == TriviaTokenKind::RBrace && brace > 0) --brace;
      else if (isOp(i, closeParenIdx, "<")) ++angle;
      else if (isOp(i, closeParenIdx, ">") && angle > 0) --angle;
      else if (k == TriviaTokenKind::Comma && paren == 0 && brack == 0 && brace == 0 && angle == 0) {
        break;
      }
      ++i;
    }
    const std::size_t pEnd = i;
    if (i < closeParenIdx && tok(i).kind == TriviaTokenKind::Comma) ++i;
    if (pStart >= pEnd) continue;

    const SyntaxSpan pSpan =
        m_out.tokens.spanFromBytes(tok(pStart).span.start, tok(pEnd - 1).span.end);
    const std::string_view rawParam = trimSv(pSpan.slice(m_src));

    bool sawSelf = false;
    std::size_t colonIdx = pEnd;
    for (std::size_t k = pStart; k < pEnd; ++k) {
      if (tok(k).kind == TriviaTokenKind::Colon && colonIdx == pEnd) colonIdx = k;
      if (isWord(k, pEnd, "self")) sawSelf = true;
    }

    RustParamInfo pi;
    pi.span = pSpan;
    if (sawSelf && colonIdx == pEnd) {
      pi.isSelf = true;
      pi.name = "self";
      pi.typeText = std::string(rawParam);
      pi.isMut = (rawParam.find("mut") != std::string_view::npos);
      for (std::size_t k = pStart; k < pEnd; ++k) {
        if (isWord(k, pEnd, "self")) {
          pi.nameSpan = tok(k).span;
          break;
        }
      }
      fnInfo.receiverText = std::string(rawParam);
    } else if (colonIdx < pEnd) {
      std::size_t nameTok = pStart;
      if (isWord(nameTok, colonIdx, "mut")) {
        pi.isMut = true;
        ++nameTok;
      }
      if (nameTok < colonIdx && tok(nameTok).kind == TriviaTokenKind::Identifier) {
        pi.name = std::string(text(nameTok));
        pi.nameSpan = tok(nameTok).span;
      }
      if (colonIdx + 1 < pEnd) {
        pi.typeSpan = m_out.tokens.spanFromBytes(tok(colonIdx + 1).span.start,
                                                 tok(pEnd - 1).span.end);
        pi.typeText = std::string(trimSv(pi.typeSpan.slice(m_src)));
      }
    }

    if (!pi.name.empty()) {
      const NodeId pNode = m_out.arena.addNode(AstNodeKind::Param, pSpan, fnNode);
      if (pNode != kInvalidNodeId) {
        m_out.arena.nodeMut(pNode).nameSpan = pi.nameSpan;
        m_out.arena.nodeMut(pNode).typeSpan = pi.typeSpan;
        if (pi.isMut) m_out.arena.nodeMut(pNode).flags |= AstNodeFlags::IsMutable;
      }
      fnInfo.params.push_back(std::move(pi));
    }
  }
}

std::size_t RustParserImpl::parseFnItem(std::size_t itemStartIdx,
                                        SyntaxSpan attrsSpan,
                                        SyntaxSpan visSpan,
                                        std::size_t fnKwIdx,
                                        std::size_t end,
                                        NodeId parentNode,
                                        std::size_t enclosingImplIdx,
                                        bool isAsync,
                                        bool isUnsafe,
                                        bool isConst) {
  std::size_t i = fnKwIdx + 1;
  if (i >= end || tok(i).kind != TriviaTokenKind::Identifier) return i;
  const SyntaxSpan nameSpan = tok(i).span;
  const std::string fnName(text(i));
  ++i;

  SyntaxSpan genericsSpan;
  if (isOp(i, end, "<")) {
    const std::size_t afterGen = skipAngleGroup(i, end);
    if (afterGen > i) {
      genericsSpan = m_out.tokens.spanFromBytes(tok(i).span.start, tok(afterGen - 1).span.end);
      i = afterGen;
    }
  }

  if (i >= end || tok(i).kind != TriviaTokenKind::LParen) return i;
  const auto closeParen = findMatchingDelimiter(m_out.tokens, i);
  if (!closeParen.has_value() || *closeParen >= end) return end;
  const std::size_t openParenIdx = i;
  const std::size_t closeParenIdx = *closeParen;
  const SyntaxSpan paramsSpan =
      m_out.tokens.spanFromBytes(tok(openParenIdx).span.start, tok(closeParenIdx).span.end);
  i = closeParenIdx + 1;

  SyntaxSpan retSpan;
  if (i < end && tok(i).kind == TriviaTokenKind::Arrow) {
    ++i;
    const std::size_t retStart = i;
    while (i < end && tok(i).kind != TriviaTokenKind::LBrace &&
           tok(i).kind != TriviaTokenKind::Semicolon && !isWord(i, end, "where")) {
      if (isOp(i, end, "<")) {
        const std::size_t after = skipAngleGroup(i, end);
        if (after > i) {
          i = after;
          continue;
        }
      }
      if (tok(i).kind == TriviaTokenKind::LParen || tok(i).kind == TriviaTokenKind::LBracket) {
        if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
          i = *cl + 1;
          continue;
        }
      }
      ++i;
    }
    if (retStart < i) {
      retSpan = m_out.tokens.spanFromBytes(tok(retStart).span.start, tok(i - 1).span.end);
    }
  }

  SyntaxSpan whereSpan;
  if (isWord(i, end, "where")) {
    const std::size_t wStart = i;
    ++i;
    while (i < end && tok(i).kind != TriviaTokenKind::LBrace &&
           tok(i).kind != TriviaTokenKind::Semicolon) {
      ++i;
    }
    if (wStart < i) {
      whereSpan = m_out.tokens.spanFromBytes(tok(wStart).span.start, tok(i - 1).span.end);
    }
  }

  SyntaxSpan bodySpan;
  std::size_t bodyOpenIdx = end;
  std::size_t bodyCloseIdx = end;
  std::size_t nextIdx = i;
  if (i < end && tok(i).kind == TriviaTokenKind::LBrace) {
    bodyOpenIdx = i;
    const auto cl = findMatchingDelimiter(m_out.tokens, i);
    bodyCloseIdx = (cl.has_value() && *cl < end) ? *cl : (end - 1);
    bodySpan = m_out.tokens.spanFromBytes(tok(bodyOpenIdx).span.start, tok(bodyCloseIdx).span.end);
    nextIdx = (bodyCloseIdx + 1 <= end) ? (bodyCloseIdx + 1) : end;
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
    if (isAsync) n.flags |= AstNodeFlags::IsAsync;
    if (isUnsafe) n.flags |= AstNodeFlags::IsUnsafe;
    if (isConst) n.flags |= AstNodeFlags::IsComptime;
  }

  const std::size_t fnIdx = m_out.functions.size();
  RustFnInfo info;
  info.nodeId = fnNode;
  info.enclosingImplIndex = enclosingImplIdx;
  info.enclosingImplNode =
      (enclosingImplIdx < m_out.impls.size()) ? m_out.impls[enclosingImplIdx].nodeId : kInvalidNodeId;
  info.name = fnName;
  info.fullSpan = fullSpan;
  info.attrsSpan = attrsSpan;
  info.visSpan = visSpan;
  info.nameSpan = nameSpan;
  info.genericsSpan = genericsSpan;
  info.paramsSpan = paramsSpan;
  info.returnTypeSpan = retSpan;
  info.whereSpan = whereSpan;
  info.bodySpan = bodySpan;
  info.isAsync = isAsync;
  info.isUnsafe = isUnsafe;
  info.isConst = isConst;
  info.isMethod = (enclosingImplIdx < m_out.impls.size());

  parseParamList(openParenIdx, closeParenIdx, fnNode, info);

  if (bodyOpenIdx < end && bodyCloseIdx < end && fnNode != kInvalidNodeId) {
    const NodeId bodyNode = m_out.arena.addNode(AstNodeKind::Block, bodySpan, fnNode);
    info.bodyNodeId = bodyNode;
    if (bodyNode != kInvalidNodeId) {
      parseBlockStatements(bodyOpenIdx + 1, bodyCloseIdx, bodyNode, fnIdx, 0);
    }
  }

  m_out.functions.push_back(std::move(info));
  if (enclosingImplIdx < m_out.impls.size()) {
    m_out.impls[enclosingImplIdx].methodIndices.push_back(fnIdx);
  } else {
    m_out.items.push_back(RustItemInfo{fnNode, AstNodeKind::FnDecl, fnName, fullSpan, attrsSpan,
                                       visSpan, nameSpan, tok(fnKwIdx).span});
  }
  return nextIdx;
}

std::size_t RustParserImpl::parseStructItem(std::size_t itemStartIdx,
                                            SyntaxSpan attrsSpan,
                                            SyntaxSpan visSpan,
                                            std::size_t kwIdx,
                                            std::size_t end,
                                            NodeId parentNode) {
  std::size_t i = kwIdx + 1;
  if (i >= end || tok(i).kind != TriviaTokenKind::Identifier) return i;
  const SyntaxSpan nameSpan = tok(i).span;
  const std::string name(text(i));
  ++i;

  if (isOp(i, end, "<")) i = skipAngleGroup(i, end);
  while (i < end && tok(i).kind != TriviaTokenKind::LBrace &&
         tok(i).kind != TriviaTokenKind::Semicolon && tok(i).kind != TriviaTokenKind::LParen) {
    ++i;
  }

  SyntaxSpan bodySpan;
  std::size_t openBrace = end;
  std::size_t closeBrace = end;
  std::size_t nextIdx = i;
  if (i < end && tok(i).kind == TriviaTokenKind::LBrace) {
    openBrace = i;
    const auto cl = findMatchingDelimiter(m_out.tokens, i);
    closeBrace = (cl.has_value() && *cl < end) ? *cl : (end - 1);
    bodySpan = m_out.tokens.spanFromBytes(tok(openBrace).span.start, tok(closeBrace).span.end);
    nextIdx = closeBrace + 1;
  } else {
    while (i < end && tok(i).kind != TriviaTokenKind::Semicolon) ++i;
    nextIdx = (i < end) ? (i + 1) : end;
  }

  const std::size_t endTok = (nextIdx > itemStartIdx) ? (nextIdx - 1) : itemStartIdx;
  const SyntaxSpan fullSpan =
      m_out.tokens.spanFromBytes(tok(itemStartIdx).span.start, tok(endTok).span.end);
  const NodeId sNode = m_out.arena.addNode(AstNodeKind::StructDecl, fullSpan, parentNode);
  if (sNode != kInvalidNodeId) {
    m_out.arena.nodeMut(sNode).nameSpan = nameSpan;
    m_out.arena.nodeMut(sNode).bodySpan = bodySpan;
    m_out.arena.nodeMut(sNode).visibilitySpan = visSpan;
    if (!visSpan.isEmpty()) m_out.arena.nodeMut(sNode).flags |= AstNodeFlags::IsPublic;
  }

  RustStructInfo info;
  info.nodeId = sNode;
  info.name = name;
  info.fullSpan = fullSpan;
  info.attrsSpan = attrsSpan;
  info.visSpan = visSpan;
  info.nameSpan = nameSpan;
  info.bodySpan = bodySpan;

  if (openBrace < end && closeBrace < end) {
    std::size_t fi = openBrace + 1;
    while (fi < closeBrace) {
      const std::size_t fStart = fi;
      const auto [fa, afterFa] = skipOuterAttributes(fi, closeBrace);
      (void)fa;
      fi = afterFa;
      const auto [fv, afterFv] = skipVisibility(fi, closeBrace);
      fi = afterFv;
      if (fi >= closeBrace) break;
      if (tok(fi).kind == TriviaTokenKind::Identifier && fi + 1 < closeBrace &&
          tok(fi + 1).kind == TriviaTokenKind::Colon) {
        const SyntaxSpan fnSpan = tok(fi).span;
        const std::string fieldName(text(fi));
        fi += 2;
        const std::size_t typeStart = fi;
        int p = 0, b = 0, a = 0;
        while (fi < closeBrace) {
          const auto k = tok(fi).kind;
          if (k == TriviaTokenKind::LParen) ++p;
          else if (k == TriviaTokenKind::RParen && p > 0) --p;
          else if (k == TriviaTokenKind::LBracket) ++b;
          else if (k == TriviaTokenKind::RBracket && b > 0) --b;
          else if (isOp(fi, closeBrace, "<")) ++a;
          else if (isOp(fi, closeBrace, ">") && a > 0) --a;
          else if (k == TriviaTokenKind::Comma && p == 0 && b == 0 && a == 0) break;
          ++fi;
        }
        const std::size_t typeEnd = fi;
        const SyntaxSpan fSpan = m_out.tokens.spanFromBytes(
            tok(fStart).span.start, tok(typeEnd > fStart ? typeEnd - 1 : fStart).span.end);
        std::string tText;
        if (typeStart < typeEnd) {
          tText = std::string(trimSv(
              m_out.tokens.spanFromBytes(tok(typeStart).span.start, tok(typeEnd - 1).span.end).slice(m_src)));
        }
        info.fields.push_back(RustFieldInfo{fieldName, std::move(tText), fSpan, fnSpan, fv});
        if (fi < closeBrace && tok(fi).kind == TriviaTokenKind::Comma) ++fi;
      } else {
        ++fi;
      }
    }
  }

  m_out.structs.push_back(std::move(info));
  m_out.items.push_back(RustItemInfo{sNode, AstNodeKind::StructDecl, name, fullSpan, attrsSpan,
                                     visSpan, nameSpan, tok(kwIdx).span});
  return nextIdx;
}

std::size_t RustParserImpl::parseImplItem(std::size_t itemStartIdx,
                                          SyntaxSpan attrsSpan,
                                          std::size_t kwIdx,
                                          std::size_t end,
                                          NodeId parentNode) {
  std::size_t i = kwIdx + 1;
  SyntaxSpan genericsSpan;
  if (isOp(i, end, "<")) {
    const std::size_t after = skipAngleGroup(i, end);
    if (after > i) {
      genericsSpan = m_out.tokens.spanFromBytes(tok(i).span.start, tok(after - 1).span.end);
      i = after;
    }
  }
  const std::size_t headStart = i;
  std::size_t forIdx = end;
  while (i < end && tok(i).kind != TriviaTokenKind::LBrace) {
    if (isWord(i, end, "for") && forIdx == end) forIdx = i;
    if (isOp(i, end, "<")) {
      const std::size_t after = skipAngleGroup(i, end);
      if (after > i) {
        i = after;
        continue;
      }
    }
    ++i;
  }
  if (i >= end || tok(i).kind != TriviaTokenKind::LBrace) return end;
  const std::size_t openBrace = i;
  const auto cl = findMatchingDelimiter(m_out.tokens, openBrace);
  const std::size_t closeBrace = (cl.has_value() && *cl < end) ? *cl : (end - 1);
  const SyntaxSpan bodySpan =
      m_out.tokens.spanFromBytes(tok(openBrace).span.start, tok(closeBrace).span.end);
  const SyntaxSpan fullSpan =
      m_out.tokens.spanFromBytes(tok(itemStartIdx).span.start, tok(closeBrace).span.end);

  SyntaxSpan traitSpan;
  SyntaxSpan targetSpan;
  std::string targetName;
  std::string traitName;
  if (forIdx < openBrace) {
    if (headStart < forIdx) {
      traitSpan = m_out.tokens.spanFromBytes(tok(headStart).span.start, tok(forIdx - 1).span.end);
      traitName = std::string(trimSv(traitSpan.slice(m_src)));
    }
    if (forIdx + 1 < openBrace) {
      std::size_t tEnd = openBrace;
      for (std::size_t k = forIdx + 1; k < openBrace; ++k) {
        if (isWord(k, openBrace, "where")) {
          tEnd = k;
          break;
        }
      }
      if (forIdx + 1 < tEnd) {
        targetSpan = m_out.tokens.spanFromBytes(tok(forIdx + 1).span.start, tok(tEnd - 1).span.end);
        targetName = std::string(trimSv(targetSpan.slice(m_src)));
      }
    }
  } else if (headStart < openBrace) {
    std::size_t tEnd = openBrace;
    for (std::size_t k = headStart; k < openBrace; ++k) {
      if (isWord(k, openBrace, "where")) {
        tEnd = k;
        break;
      }
    }
    if (headStart < tEnd) {
      targetSpan = m_out.tokens.spanFromBytes(tok(headStart).span.start, tok(tEnd - 1).span.end);
      targetName = std::string(trimSv(targetSpan.slice(m_src)));
    }
  }

  const NodeId implNode = m_out.arena.addNode(AstNodeKind::ImplOrBlock, fullSpan, parentNode);
  const std::size_t implIdx = m_out.impls.size();
  m_out.impls.push_back(RustImplInfo{
      implNode, targetName, traitName, fullSpan, genericsSpan, traitSpan, targetSpan, bodySpan, {}});
  m_out.items.push_back(RustItemInfo{implNode, AstNodeKind::ImplOrBlock, targetName, fullSpan,
                                     attrsSpan, SyntaxSpan{}, targetSpan, tok(kwIdx).span});

  parseItemList(openBrace + 1, closeBrace, implNode, implIdx);
  return closeBrace + 1;
}

std::size_t RustParserImpl::parseGenericNamedItem(std::size_t itemStartIdx,
                                                  SyntaxSpan attrsSpan,
                                                  SyntaxSpan visSpan,
                                                  std::size_t kwIdx,
                                                  std::size_t end,
                                                  NodeId parentNode) {
  const std::string_view kw = text(kwIdx);
  AstNodeKind kind = AstNodeKind::Unknown;
  if (kw == "enum") kind = AstNodeKind::EnumDecl;
  else if (kw == "trait" || kw == "type") kind = AstNodeKind::StructDecl;
  else if (kw == "mod") kind = AstNodeKind::Module;
  else if (kw == "const" || kw == "static") kind = AstNodeKind::ConstDecl;

  std::size_t i = kwIdx + 1;
  if (kw == "static" && isWord(i, end, "mut")) ++i;
  SyntaxSpan nameSpan;
  std::string name;
  if (i < end && tok(i).kind == TriviaTokenKind::Identifier) {
    nameSpan = tok(i).span;
    name = std::string(text(i));
    ++i;
  }
  while (i < end && tok(i).kind != TriviaTokenKind::Semicolon &&
         tok(i).kind != TriviaTokenKind::LBrace) {
    ++i;
  }
  std::size_t nextIdx = i;
  std::size_t modOpenBrace = 0;
  std::size_t modCloseBrace = 0;
  if (i < end && tok(i).kind == TriviaTokenKind::LBrace) {
    const auto cl = findMatchingDelimiter(m_out.tokens, i);
    if (cl.has_value() && *cl < end) {
      modOpenBrace = i;
      modCloseBrace = *cl;
      nextIdx = *cl + 1;
    } else {
      nextIdx = end;
    }
  } else if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) {
    nextIdx = i + 1;
  }
  const std::size_t endTok = (nextIdx > itemStartIdx) ? (nextIdx - 1) : itemStartIdx;
  const SyntaxSpan fullSpan =
      m_out.tokens.spanFromBytes(tok(itemStartIdx).span.start, tok(endTok).span.end);
  const NodeId nid = m_out.arena.addNode(kind, fullSpan, parentNode);
  if (nid != kInvalidNodeId) {
    m_out.arena.nodeMut(nid).nameSpan = nameSpan;
    m_out.arena.nodeMut(nid).visibilitySpan = visSpan;
    if (!visSpan.isEmpty()) m_out.arena.nodeMut(nid).flags |= AstNodeFlags::IsPublic;
  }
  m_out.items.push_back(RustItemInfo{nid, kind, name, fullSpan, attrsSpan, visSpan, nameSpan,
                                     tok(kwIdx).span});
  if (kw == "mod" && nid != kInvalidNodeId && modCloseBrace > modOpenBrace) {
    parseItemList(modOpenBrace + 1, modCloseBrace, nid, static_cast<std::size_t>(-1));
  }
  return nextIdx;
}

}  // namespace detail

const std::vector<std::string_view>& rustKeywords() {
  static const std::vector<std::string_view> kKeywords = {
      "as",       "async",    "await",   "break",    "const",   "continue", "crate",
      "dyn",      "else",     "enum",    "extern",   "false",   "fn",       "for",
      "if",       "impl",     "in",      "let",      "loop",    "match",    "mod",
      "move",     "mut",      "pub",     "ref",      "return",  "self",     "Self",
      "static",   "struct",   "super",   "trait",    "true",    "type",     "unsafe",
      "use",      "where",    "while",   "abstract", "become",  "box",      "do",
      "final",    "macro",    "override","priv",     "try",     "typeof",   "unsized",
      "virtual",  "yield",
  };
  return kKeywords;
}

bool isRustKeyword(std::string_view word) noexcept {
  if (word.starts_with("r#")) return false;
  const auto& kws = rustKeywords();
  return std::find(kws.begin(), kws.end(), word) != kws.end();
}

bool isValidRustIdentifier(std::string_view name) noexcept {
  if (name.empty()) return false;
  std::string_view body = name;
  if (body.starts_with("r#")) {
    body.remove_prefix(2);
    if (body.empty() || body == "crate" || body == "self" || body == "Self" || body == "super") {
      return false;
    }
  } else if (isRustKeyword(body)) {
    return false;
  }
  const auto first = static_cast<unsigned char>(body[0]);
  if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_')) {
    return false;
  }
  for (std::size_t i = 1; i < body.size(); ++i) {
    const auto c = static_cast<unsigned char>(body[i]);
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
      return false;
    }
  }
  return true;
}

bool isValidRustLifetime(std::string_view name) noexcept {
  if (name.size() < 2 || name[0] != '\'') return false;
  return isValidRustIdentifier(name.substr(1));
}

std::optional<std::size_t> RustParsedFile::enclosingFunctionIndex(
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

std::optional<std::size_t> RustParsedFile::enclosingImplIndex(
    std::uint64_t byteOffset) const noexcept {
  for (std::size_t i = 0; i < impls.size(); ++i) {
    if (impls[i].fullSpan.contains(byteOffset)) return i;
  }
  return std::nullopt;
}

std::optional<std::size_t> RustParsedFile::itemIndexAtOffset(
    std::uint64_t byteOffset) const noexcept {
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (items[i].fullSpan.contains(byteOffset)) return i;
  }
  return std::nullopt;
}

std::uint64_t RustParsedFile::moduleItemInsertionOffset() const noexcept {
  const std::string_view src = arena.source();
  std::uint64_t insertAt = 0;
  for (std::size_t i = 0; i + 2 < tokens.tokens.size(); ++i) {
    const auto& t = tokens.tokens[i];
    if (t.kind == TriviaTokenKind::Operator && t.text(src) == "#" &&
        tokens.tokens[i + 1].kind == TriviaTokenKind::Operator &&
        tokens.tokens[i + 1].text(src) == "!" &&
        tokens.tokens[i + 2].kind == TriviaTokenKind::LBracket) {
      if (const auto cl = findMatchingDelimiter(tokens, i + 2)) {
        insertAt = (std::max)(insertAt, tokens.tokens[*cl].span.end);
        i = *cl;
        continue;
      }
    }
    break;
  }
  for (const auto& u : uses) {
    insertAt = (std::max)(insertAt, u.span.end);
  }
  while (insertAt < src.size() && (src[insertAt] == ' ' || src[insertAt] == '\t' ||
                                   src[insertAt] == '\r' || src[insertAt] == '\n')) {
    ++insertAt;
  }
  return insertAt;
}

RustParsedFile parseRustFile(std::string_view sourceUtf8) {
  detail::RustParserImpl parser(sourceUtf8);
  return parser.run();
}

}  // namespace gridlock::core::refactor::rust
