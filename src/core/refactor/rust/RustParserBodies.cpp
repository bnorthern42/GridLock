/**
 * @file RustParserBodies.cpp
 * @brief Statement-block and expression structural parsing for `RustParserImpl`.
 */

#include "RustParserInternal.hpp"

namespace gridlock::core::refactor::rust::detail {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] bool isAssignOp(std::string_view op) noexcept {
  return op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=" ||
         op == "&=" || op == "|=" || op == "^=" || op == "<<=" || op == ">>=";
}

[[nodiscard]] bool isCompoundAssignOp(std::string_view op) noexcept {
  return op.size() >= 2 && op.back() == '=' && op != "==" && op != "!=" && op != "<=" && op != ">=";
}

}  // namespace

void RustParserImpl::parseBlockStatements(std::size_t start,
                                          std::size_t end,
                                          NodeId parentBlock,
                                          std::size_t fnIdx,
                                          int depth) {
  if (depth > 64 || start >= end) return;
  std::size_t i = start;
  while (i < end) {
    if (tok(i).kind == TriviaTokenKind::Semicolon) {
      ++i;
      continue;
    }

    // `let [mut] <pat>[: Type] = <expr> [else { ... }];`
    if (isWord(i, end, "let")) {
      const std::size_t stmtStart = i;
      ++i;
      bool isMut = false;
      if (isWord(i, end, "mut")) {
        isMut = true;
        ++i;
      }
      SyntaxSpan nameSpan;
      std::string varName;
      if (i < end && tok(i).kind == TriviaTokenKind::Identifier) {
        nameSpan = tok(i).span;
        varName = std::string(text(i));
        ++i;
      }
      SyntaxSpan typeSpan;
      if (i < end && tok(i).kind == TriviaTokenKind::Colon) {
        ++i;
        const std::size_t tStart = i;
        while (i < end && !isOp(i, end, "=") && tok(i).kind != TriviaTokenKind::Semicolon) {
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
        if (tStart < i) {
          typeSpan = m_out.tokens.spanFromBytes(tok(tStart).span.start, tok(i - 1).span.end);
        }
      }

      std::size_t initStart = end;
      std::size_t initEnd = end;
      bool isLetElse = false;
      if (isOp(i, end, "=")) {
        ++i;
        initStart = i;
        while (i < end && tok(i).kind != TriviaTokenKind::Semicolon) {
          if (tok(i).kind == TriviaTokenKind::LBrace ||
              tok(i).kind == TriviaTokenKind::LParen ||
              tok(i).kind == TriviaTokenKind::LBracket) {
            if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
              i = *cl + 1;
              continue;
            }
          }
          if (isWord(i, end, "else") && initEnd == end) {
            initEnd = i;
            isLetElse = true;
          }
          ++i;
        }
        if (initEnd == end) initEnd = i;
      } else {
        while (i < end && tok(i).kind != TriviaTokenKind::Semicolon) ++i;
      }

      const std::size_t endTok = (i < end) ? i : (end - 1);
      const SyntaxSpan stmtSpan =
          m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(endTok).span.end);
      const SyntaxSpan initSpan =
          (initStart < initEnd)
              ? m_out.tokens.spanFromBytes(tok(initStart).span.start, tok(initEnd - 1).span.end)
              : SyntaxSpan{};

      const NodeId varNode = m_out.arena.addNode(AstNodeKind::VarDecl, stmtSpan, parentBlock);
      if (varNode != kInvalidNodeId) {
        m_out.arena.nodeMut(varNode).nameSpan = nameSpan;
        m_out.arena.nodeMut(varNode).typeSpan = typeSpan;
        if (isMut) m_out.arena.nodeMut(varNode).flags |= AstNodeFlags::IsMutable;
        if (initStart < initEnd) {
          parseExpressionTokens(initStart, initEnd, varNode, fnIdx, depth + 1);
        }
      }
      if (!varName.empty()) {
        m_out.lets.push_back(RustLetInfo{
            varNode, fnIdx, varName, stmtSpan, nameSpan, typeSpan, initSpan, isMut, isLetElse});
      }
      if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) ++i;
      continue;
    }

    // Control-flow statements (`if`, `match`, `for`, `while`, `loop`).
    if (isWord(i, end, "if") || isWord(i, end, "match") || isWord(i, end, "for") ||
        isWord(i, end, "while") || isWord(i, end, "loop")) {
      const std::size_t stmtStart = i;
      const std::string_view kw = text(i);
      AstNodeKind cfKind = AstNodeKind::IfStmt;
      if (kw == "match") cfKind = AstNodeKind::SwitchMatchStmt;
      else if (kw == "for") cfKind = AstNodeKind::ForStmt;
      else if (kw == "while" || kw == "loop") cfKind = AstNodeKind::WhileStmt;
      ++i;

      const std::size_t hdrStart = i;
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
      std::size_t closeIdx = (i < end) ? i : (end - 1);
      std::size_t openBrace = end;
      if (i < end && tok(i).kind == TriviaTokenKind::LBrace) {
        openBrace = i;
        const auto cl = findMatchingDelimiter(m_out.tokens, i);
        closeIdx = (cl.has_value() && *cl < end) ? *cl : (end - 1);
        i = closeIdx + 1;
      } else if (i < end) {
        ++i;
      }

      std::size_t elseOpen = end;
      std::size_t elseClose = end;
      if (kw == "if" && isWord(i, end, "else") && i + 1 < end &&
          tok(i + 1).kind == TriviaTokenKind::LBrace) {
        elseOpen = i + 1;
        if (const auto cl = findMatchingDelimiter(m_out.tokens, elseOpen);
            cl.has_value() && *cl < end) {
          elseClose = *cl;
          closeIdx = elseClose;
          i = elseClose + 1;
        }
      }

      const SyntaxSpan cfSpan =
          m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(closeIdx).span.end);
      const NodeId cfNode = m_out.arena.addNode(cfKind, cfSpan, parentBlock);
      if (cfNode != kInvalidNodeId) {
        if (kw == "for" && hdrStart < openBrace && tok(hdrStart).kind == TriviaTokenKind::Identifier) {
          const NodeId pat = m_out.arena.addNode(AstNodeKind::VarDecl, tok(hdrStart).span, cfNode);
          if (pat != kInvalidNodeId) {
            m_out.arena.nodeMut(pat).nameSpan = tok(hdrStart).span;
            m_out.arena.nodeMut(pat).flags |= AstNodeFlags::IsPatternBinding;
          }
          parseExpressionTokens(hdrStart + 1, openBrace, cfNode, fnIdx, depth + 1);
        } else if (hdrStart < openBrace) {
          parseExpressionTokens(hdrStart, openBrace, cfNode, fnIdx, depth + 1);
        }
        if (openBrace < end && closeIdx < end) {
          const std::size_t mainBodyEnd = (elseOpen < end) ? (elseOpen - 2) : closeIdx;
          if (openBrace < mainBodyEnd) {
            parseBlockStatements(openBrace + 1, mainBodyEnd, cfNode, fnIdx, depth + 1);
          }
        }
        if (elseOpen < end && elseClose < end) {
          parseBlockStatements(elseOpen + 1, elseClose, cfNode, fnIdx, depth + 1);
        }
      }
      continue;
    }

    // `return`, `break`, `continue` statements.
    if (isWord(i, end, "return") || isWord(i, end, "break") || isWord(i, end, "continue")) {
      const std::size_t stmtStart = i;
      const std::string_view kw = text(i);
      AstNodeKind k = AstNodeKind::ReturnStmt;
      if (kw == "break") k = AstNodeKind::BreakStmt;
      else if (kw == "continue") k = AstNodeKind::ContinueStmt;
      ++i;
      const std::size_t exprStart = i;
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
      const NodeId n = m_out.arena.addNode(
          k, m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(endTok).span.end),
          parentBlock);
      if (n != kInvalidNodeId && exprStart < i) {
        parseExpressionTokens(exprStart, i, n, fnIdx, depth + 1);
      }
      if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) ++i;
      continue;
    }

    // Generic expression statement or tail expression.
    const std::size_t exprStart = i;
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
    const std::size_t exprEnd = i;
    if (exprStart < exprEnd) {
      parseExpressionTokens(exprStart, exprEnd, parentBlock, fnIdx, depth + 1);
    }
    if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) ++i;
  }
}

void RustParserImpl::parseExpressionTokens(std::size_t start,
                                           std::size_t end,
                                           NodeId parentNode,
                                           std::size_t fnIdx,
                                           int depth) {
  if (depth > 64 || start >= end) return;

  // Top-level assignment `lhs = rhs` or compound assignment `lhs += rhs`.
  int p = 0, b = 0, br = 0;
  for (std::size_t i = start; i < end; ++i) {
    const auto k = tok(i).kind;
    if (k == TriviaTokenKind::LParen) ++p;
    else if (k == TriviaTokenKind::RParen && p > 0) --p;
    else if (k == TriviaTokenKind::LBracket) ++b;
    else if (k == TriviaTokenKind::RBracket && b > 0) --b;
    else if (k == TriviaTokenKind::LBrace) ++br;
    else if (k == TriviaTokenKind::RBrace && br > 0) --br;
    else if (p == 0 && b == 0 && br == 0 && k == TriviaTokenKind::Operator && isAssignOp(text(i))) {
      const NodeId assignNode = m_out.arena.addNode(
          AstNodeKind::AssignExpr,
          m_out.tokens.spanFromBytes(tok(start).span.start, tok(end - 1).span.end), parentNode);
      if (assignNode != kInvalidNodeId) {
        m_out.arena.nodeMut(assignNode).operatorSpan = tok(i).span;
        if (isCompoundAssignOp(text(i))) {
          m_out.arena.nodeMut(assignNode).flags |= AstNodeFlags::IsCompoundAssign;
        }
        parseExpressionTokens(start, i, assignNode, fnIdx, depth + 1);
        parseExpressionTokens(i + 1, end, assignNode, fnIdx, depth + 1);
      }
      return;
    }
  }

  std::size_t i = start;
  while (i < end) {
    // `&mut <ident>` mutable borrow.
    if (isOp(i, end, "&") && isWord(i + 1, end, "mut") && i + 2 < end &&
        tok(i + 2).kind == TriviaTokenKind::Identifier) {
      const NodeId un = m_out.arena.addNode(
          AstNodeKind::UnaryExpr,
          m_out.tokens.spanFromBytes(tok(i).span.start, tok(i + 2).span.end), parentNode);
      if (un != kInvalidNodeId) {
        m_out.arena.nodeMut(un).flags |= AstNodeFlags::IsMutBorrowOrAddrOf;
        m_out.arena.nodeMut(un).operatorSpan =
            m_out.tokens.spanFromBytes(tok(i).span.start, tok(i + 1).span.end);
        (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i + 2).span, un);
      }
      i += 3;
      continue;
    }

    // Nested block expression (`{ ... }`, `async { ... }`, `unsafe { ... }`).
    if (tok(i).kind == TriviaTokenKind::LBrace) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
        const NodeId blk = m_out.arena.addNode(
            AstNodeKind::Block,
            m_out.tokens.spanFromBytes(tok(i).span.start, tok(*cl).span.end), parentNode);
        if (blk != kInvalidNodeId) {
          parseBlockStatements(i + 1, *cl, blk, fnIdx, depth + 1);
        }
        i = *cl + 1;
        continue;
      }
    }

    // Member chain `base.field` (keeping field distinct from free variables).
    if (tok(i).kind == TriviaTokenKind::Identifier && i + 2 < end &&
        tok(i + 1).kind == TriviaTokenKind::Dot &&
        tok(i + 2).kind == TriviaTokenKind::Identifier) {
      std::size_t chainEnd = i + 2;
      while (chainEnd + 2 < end && tok(chainEnd + 1).kind == TriviaTokenKind::Dot &&
             tok(chainEnd + 2).kind == TriviaTokenKind::Identifier) {
        chainEnd += 2;
      }
      const NodeId mem = m_out.arena.addNode(
          AstNodeKind::MemberExpr,
          m_out.tokens.spanFromBytes(tok(i).span.start, tok(chainEnd).span.end), parentNode);
      if (mem != kInvalidNodeId) {
        (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i).span, mem);
        for (std::size_t k = i + 2; k <= chainEnd; k += 2) {
          (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(k).span, mem);
        }
      }
      i = chainEnd + 1;
      continue;
    }

    // Call expression `callee(...)` or macro `macro!(...)`.
    if (tok(i).kind == TriviaTokenKind::Identifier && i + 1 < end &&
        (tok(i + 1).kind == TriviaTokenKind::LParen ||
         (isOp(i + 1, end, "!") && i + 2 < end &&
          (tok(i + 2).kind == TriviaTokenKind::LParen ||
           tok(i + 2).kind == TriviaTokenKind::LBracket ||
           tok(i + 2).kind == TriviaTokenKind::LBrace)))) {
      const bool isMacro = isOp(i + 1, end, "!");
      const std::size_t openDelim = isMacro ? (i + 2) : (i + 1);
      const auto cl = findMatchingDelimiter(m_out.tokens, openDelim);
      if (cl.has_value() && *cl < end) {
        const NodeId call = m_out.arena.addNode(
            AstNodeKind::CallExpr,
            m_out.tokens.spanFromBytes(tok(i).span.start, tok(*cl).span.end), parentNode);
        if (call != kInvalidNodeId) {
          if (!isMacro) {
            (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i).span, call);
          }
          parseExpressionTokens(openDelim + 1, *cl, call, fnIdx, depth + 1);
        }
        i = *cl + 1;
        continue;
      }
    }

    // `?` error propagation operator.
    if (isOp(i, end, "?")) {
      const NodeId ep = m_out.arena.addNode(AstNodeKind::ErrorPropagationExpr, tok(i).span, parentNode);
      if (ep != kInvalidNodeId) {
        m_out.arena.nodeMut(ep).flags |= AstNodeFlags::HasErrorPropagation;
        m_out.arena.nodeMut(ep).operatorSpan = tok(i).span;
      }
      ++i;
      continue;
    }

    // Literals vs Identifiers (retaining `self` as a real receiver binding).
    if (tok(i).kind == TriviaTokenKind::Number || tok(i).kind == TriviaTokenKind::String ||
        tok(i).kind == TriviaTokenKind::RawString || tok(i).kind == TriviaTokenKind::Char) {
      (void)m_out.arena.addNode(AstNodeKind::Literal, tok(i).span, parentNode);
    } else if (tok(i).kind == TriviaTokenKind::Identifier) {
      const std::string_view w = text(i);
      const bool afterColonColon = (i > start && isOp(i - 1, end, "::"));
      const bool beforeColonColon = (i + 1 < end && isOp(i + 1, end, "::"));
      if (!afterColonColon && !beforeColonColon && (!isRustKeyword(w) || w == "self")) {
        (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i).span, parentNode);
      }
    }
    ++i;
  }
}

}  // namespace gridlock::core::refactor::rust::detail
