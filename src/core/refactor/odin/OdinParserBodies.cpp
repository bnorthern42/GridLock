/**
 * @file OdinParserBodies.cpp
 * @brief Statement-block and expression parsing for `OdinParserImpl` (handling Odin's
 *        newline-terminated statements, multi-LHS `:=`, `if init; cond`, `for ... in`,
 *        `switch`/`#partial switch`, `defer`, `or_return`, and named-arg calls).
 */

#include "OdinParserInternal.hpp"

namespace gridlock::core::refactor::odin::detail {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] bool isOdinAssignOp(std::string_view op) noexcept {
  return op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=" ||
         op == "&=" || op == "|=" || op == "~=" || op == "<<=" || op == ">>=";
}

[[nodiscard]] bool isOdinCompoundAssign(std::string_view op) noexcept {
  return op.size() >= 2 && op.back() == '=' && op != "==" && op != "!=" && op != "<=" && op != ">=";
}

}  // namespace

void OdinParserImpl::parseBlockStatements(std::size_t start,
                                          std::size_t end,
                                          NodeId parentBlock,
                                          std::size_t procIdx,
                                          int depth) {
  if (depth > 64 || start >= end) return;
  std::size_t i = start;
  while (i < end) {
    if (tok(i).kind == TriviaTokenKind::Semicolon) {
      ++i;
      continue;
    }

    // Skip `#partial` / `#bounds_check` / `#no_bounds_check` prefix directives before statements.
    if (isOp(i, end, "#") && i + 1 < end && tok(i + 1).kind == TriviaTokenKind::Identifier) {
      i += 2;
      continue;
    }

    // `defer` / `defer if` statement.
    if (isWord(i, end, "defer")) {
      const std::size_t stmtStart = i;
      const std::size_t stmtEnd = findStatementEnd(i, end);
      const std::size_t lastTok = (stmtEnd > stmtStart) ? (stmtEnd - 1) : stmtStart;
      const NodeId dNode = m_out.arena.addNode(
          AstNodeKind::DeferStmt,
          m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(lastTok).span.end), parentBlock);
      if (dNode != kInvalidNodeId && stmtStart + 1 < stmtEnd) {
        parseExpressionTokens(stmtStart + 1, stmtEnd, dNode, procIdx, depth + 1);
      }
      i = (stmtEnd < end && tok(stmtEnd).kind == TriviaTokenKind::Semicolon) ? (stmtEnd + 1) : stmtEnd;
      continue;
    }

    // `if` / `when` / `for` / `switch` control-flow blocks.
    if (isWord(i, end, "if") || isWord(i, end, "when") || isWord(i, end, "for") ||
        isWord(i, end, "switch")) {
      const std::size_t stmtStart = i;
      const std::string_view kw = text(i);
      AstNodeKind cfKind = AstNodeKind::IfStmt;
      if (kw == "for") cfKind = AstNodeKind::ForStmt;
      else if (kw == "switch") cfKind = AstNodeKind::SwitchMatchStmt;
      ++i;

      const std::size_t hdrStart = i;
      std::size_t semiInHdr = end;
      while (i < end && tok(i).kind != TriviaTokenKind::LBrace) {
        if (tok(i).kind == TriviaTokenKind::Semicolon && semiInHdr == end) semiInHdr = i;
        if (tok(i).kind == TriviaTokenKind::LParen || tok(i).kind == TriviaTokenKind::LBracket) {
          if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
            i = *cl + 1;
            continue;
          }
        }
        ++i;
      }
      const std::size_t openBrace = i;
      std::size_t closeTok = (i < end) ? i : (end - 1);
      if (openBrace < end && tok(openBrace).kind == TriviaTokenKind::LBrace) {
        const auto cl = findMatchingDelimiter(m_out.tokens, openBrace);
        closeTok = (cl.has_value() && *cl < end) ? *cl : (end - 1);
        i = closeTok + 1;
      } else if (i < end) {
        ++i;
      }

      // Attach trailing `else { ... }` for `if` / `when`.
      std::size_t elseOpen = end, elseClose = end;
      if ((kw == "if" || kw == "when") && isWord(i, end, "else") && i + 1 < end &&
          tok(i + 1).kind == TriviaTokenKind::LBrace) {
        elseOpen = i + 1;
        if (const auto cl = findMatchingDelimiter(m_out.tokens, elseOpen); cl.has_value() && *cl < end) {
          elseClose = *cl;
          closeTok = elseClose;
          i = elseClose + 1;
        }
      }

      const NodeId cfNode = m_out.arena.addNode(
          cfKind, m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(closeTok).span.end),
          parentBlock);
      if (cfNode != kInvalidNodeId) {
        if (semiInHdr < openBrace) {
          // `if init; cond { ... }` or `for init; cond; post { ... }`: parse init as block stmt!
          parseBlockStatements(hdrStart, semiInHdr, cfNode, procIdx, depth + 1);
          parseExpressionTokens(semiInHdr + 1, openBrace, cfNode, procIdx, depth + 1);
        } else if (kw == "for" && hdrStart < openBrace) {
          std::size_t inIdx = end;
          for (std::size_t k = hdrStart; k < openBrace; ++k) {
            if (isWord(k, openBrace, "in")) { inIdx = k; break; }
          }
          if (inIdx < openBrace) {
            for (std::size_t k = hdrStart; k < inIdx; ++k) {
              if (tok(k).kind == TriviaTokenKind::Identifier && !isOdinKeyword(text(k)) &&
                  text(k) != "_") {
                const NodeId pat = m_out.arena.addNode(AstNodeKind::VarDecl, tok(k).span, cfNode);
                if (pat != kInvalidNodeId) {
                  m_out.arena.nodeMut(pat).nameSpan = tok(k).span;
                  m_out.arena.nodeMut(pat).flags |= AstNodeFlags::IsPatternBinding;
                }
              }
            }
            parseExpressionTokens(inIdx + 1, openBrace, cfNode, procIdx, depth + 1);
          } else {
            parseExpressionTokens(hdrStart, openBrace, cfNode, procIdx, depth + 1);
          }
        } else if (hdrStart < openBrace) {
          parseExpressionTokens(hdrStart, openBrace, cfNode, procIdx, depth + 1);
        }

        if (openBrace < end && closeTok < end) {
          const std::size_t mainEnd = (elseOpen < end) ? (elseOpen - 2) : closeTok;
          if (openBrace < mainEnd) {
            parseBlockStatements(openBrace + 1, mainEnd, cfNode, procIdx, depth + 1);
          }
        }
        if (elseOpen < end && elseClose < end) {
          parseBlockStatements(elseOpen + 1, elseClose, cfNode, procIdx, depth + 1);
        }
      }
      continue;
    }

    // `case ...:` label inside `switch`: advance past `case ...:` and parse following statements!
    if (isWord(i, end, "case")) {
      while (i < end && tok(i).kind != TriviaTokenKind::Colon) ++i;
      if (i < end && tok(i).kind == TriviaTokenKind::Colon) ++i;
      continue;
    }

    // `return`, `break`, `continue`, `fallthrough`.
    if (isWord(i, end, "return") || isWord(i, end, "break") || isWord(i, end, "continue") ||
        isWord(i, end, "fallthrough")) {
      const std::size_t stmtStart = i;
      const std::string_view kw = text(i);
      AstNodeKind k = AstNodeKind::ReturnStmt;
      if (kw == "break") k = AstNodeKind::BreakStmt;
      else if (kw == "continue" || kw == "fallthrough") k = AstNodeKind::ContinueStmt;
      const std::size_t stmtEnd = findStatementEnd(i, end);
      const std::size_t lastTok = (stmtEnd > stmtStart) ? (stmtEnd - 1) : stmtStart;
      const NodeId n = m_out.arena.addNode(
          k, m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(lastTok).span.end), parentBlock);
      if (n != kInvalidNodeId && stmtStart + 1 < stmtEnd) {
        parseExpressionTokens(stmtStart + 1, stmtEnd, n, procIdx, depth + 1);
      }
      i = (stmtEnd < end && tok(stmtEnd).kind == TriviaTokenKind::Semicolon) ? (stmtEnd + 1) : stmtEnd;
      continue;
    }

    // Determine end of current statement.
    const std::size_t stmtStart = i;
    const std::size_t stmtEnd = findStatementEnd(i, end);
    const std::size_t lastTok = (stmtEnd > stmtStart) ? (stmtEnd - 1) : stmtStart;
    const SyntaxSpan stmtSpan =
        m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(lastTok).span.end);

    // Check for local declaration: `[using] a[, b] := expr`, `[using] a: Type [= expr]`, `A :: expr`.
    std::size_t cur = stmtStart;
    bool isUsing = false;
    if (isWord(cur, stmtEnd, "using")) {
      isUsing = true;
      ++cur;
    }
    std::vector<std::size_t> lhsNames;
    while (cur < stmtEnd && tok(cur).kind == TriviaTokenKind::Identifier && !isOdinKeyword(text(cur))) {
      lhsNames.push_back(cur);
      ++cur;
      if (cur < stmtEnd && tok(cur).kind == TriviaTokenKind::Comma) {
        ++cur;
        continue;
      }
      break;
    }

    if (!lhsNames.empty() && cur < stmtEnd &&
        (isOp(cur, stmtEnd, ":=") || isOp(cur, stmtEnd, "::") ||
         tok(cur).kind == TriviaTokenKind::Colon)) {
      const bool isConst = isOp(cur, stmtEnd, "::");
      SyntaxSpan typeSpan;
      std::size_t initStart = stmtEnd;

      if (tok(cur).kind == TriviaTokenKind::Colon) {
        ++cur;
        const std::size_t tStart = cur;
        while (cur < stmtEnd && !isOp(cur, stmtEnd, "=") && tok(cur).kind != TriviaTokenKind::Colon) {
          if (tok(cur).kind == TriviaTokenKind::LParen || tok(cur).kind == TriviaTokenKind::LBracket) {
            if (const auto cl = findMatchingDelimiter(m_out.tokens, cur); cl.has_value() && *cl < stmtEnd) {
              cur = *cl + 1;
              continue;
            }
          }
          ++cur;
        }
        if (tStart < cur) {
          typeSpan = m_out.tokens.spanFromBytes(tok(tStart).span.start, tok(cur - 1).span.end);
        }
        if (cur < stmtEnd && (isOp(cur, stmtEnd, "=") || tok(cur).kind == TriviaTokenKind::Colon)) {
          initStart = cur + 1;
        }
      } else {
        initStart = cur + 1;
      }

      const SyntaxSpan initSpan =
          (initStart < stmtEnd)
              ? m_out.tokens.spanFromBytes(tok(initStart).span.start, tok(lastTok).span.end)
              : SyntaxSpan{};

      NodeId firstVarNode = kInvalidNodeId;
      for (std::size_t ni = 0; ni < lhsNames.size(); ++ni) {
        const std::size_t nameIdx = lhsNames[ni];
        if (text(nameIdx) == "_") continue;
        const NodeId vNode = m_out.arena.addNode(AstNodeKind::VarDecl, stmtSpan, parentBlock);
        if (vNode != kInvalidNodeId) {
          m_out.arena.nodeMut(vNode).nameSpan = tok(nameIdx).span;
          m_out.arena.nodeMut(vNode).typeSpan = typeSpan;
          if (!isConst) m_out.arena.nodeMut(vNode).flags |= AstNodeFlags::IsMutable;
          if (firstVarNode == kInvalidNodeId) firstVarNode = vNode;
        }
        m_out.locals.push_back(OdinLocalInfo{
            vNode, procIdx, std::string(text(nameIdx)), stmtSpan, tok(nameIdx).span, typeSpan,
            initSpan, isConst, isUsing});
      }
      if (initStart < stmtEnd) {
        parseExpressionTokens(initStart, stmtEnd,
                              firstVarNode != kInvalidNodeId ? firstVarNode : parentBlock, procIdx,
                              depth + 1);
      }
      i = (stmtEnd < end && tok(stmtEnd).kind == TriviaTokenKind::Semicolon) ? (stmtEnd + 1) : stmtEnd;
      continue;
    }

    // Generic expression / assignment statement.
    if (stmtStart < stmtEnd) parseExpressionTokens(stmtStart, stmtEnd, parentBlock, procIdx, depth + 1);
    i = (stmtEnd < end && tok(stmtEnd).kind == TriviaTokenKind::Semicolon) ? (stmtEnd + 1) : stmtEnd;
  }
}

void OdinParserImpl::parseExpressionTokens(std::size_t start,
                                           std::size_t end,
                                           NodeId parentNode,
                                           std::size_t procIdx,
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
    else if (p == 0 && b == 0 && br == 0 && k == TriviaTokenKind::Operator && isOdinAssignOp(text(i))) {
      // Skip `_ = expr` discard assignments.
      if (i == start + 1 && tok(start).kind == TriviaTokenKind::Identifier &&
          text(start) == "_" && text(i) == "=") {
        parseExpressionTokens(i + 1, end, parentNode, procIdx, depth + 1);
        return;
      }
      const NodeId assignNode = m_out.arena.addNode(
          AstNodeKind::AssignExpr,
          m_out.tokens.spanFromBytes(tok(start).span.start, tok(end - 1).span.end), parentNode);
      if (assignNode != kInvalidNodeId) {
        m_out.arena.nodeMut(assignNode).operatorSpan = tok(i).span;
        if (isOdinCompoundAssign(text(i))) {
          m_out.arena.nodeMut(assignNode).flags |= AstNodeFlags::IsCompoundAssign;
        }
        parseExpressionTokens(start, i, assignNode, procIdx, depth + 1);
        parseExpressionTokens(i + 1, end, assignNode, procIdx, depth + 1);
      }
      return;
    }
  }

  std::size_t i = start;
  while (i < end) {
    // `or_return` error/bool propagation!
    if (isWord(i, end, "or_return")) {
      const NodeId ep = m_out.arena.addNode(AstNodeKind::ErrorPropagationExpr, tok(i).span, parentNode);
      if (ep != kInvalidNodeId) {
        m_out.arena.nodeMut(ep).flags |= AstNodeFlags::HasErrorPropagation;
        m_out.arena.nodeMut(ep).operatorSpan = tok(i).span;
      }
      ++i;
      continue;
    }

    // Address-of `&<ident>`.
    if (isOp(i, end, "&") && i + 1 < end && tok(i + 1).kind == TriviaTokenKind::Identifier) {
      const NodeId un = m_out.arena.addNode(
          AstNodeKind::UnaryExpr,
          m_out.tokens.spanFromBytes(tok(i).span.start, tok(i + 1).span.end), parentNode);
      if (un != kInvalidNodeId) {
        m_out.arena.nodeMut(un).flags |= AstNodeFlags::IsMutBorrowOrAddrOf;
        m_out.arena.nodeMut(un).operatorSpan = tok(i).span;
        (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i + 1).span, un);
      }
      i += 2;
      continue;
    }

    // Nested block `{ ... }`.
    if (tok(i).kind == TriviaTokenKind::LBrace) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
        const NodeId blk = m_out.arena.addNode(
            AstNodeKind::Block,
            m_out.tokens.spanFromBytes(tok(i).span.start, tok(*cl).span.end), parentNode);
        if (blk != kInvalidNodeId) parseBlockStatements(i + 1, *cl, blk, procIdx, depth + 1);
        i = *cl + 1;
        continue;
      }
    }

    // Member access `base.field` (or `base.a.b`).
    if (tok(i).kind == TriviaTokenKind::Identifier && !isOdinKeyword(text(i)) && i + 2 < end &&
        tok(i + 1).kind == TriviaTokenKind::Dot && tok(i + 2).kind == TriviaTokenKind::Identifier) {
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

    // Call expression `callee(...)`: parse each comma-separated argument as its own child
    // (skipping `label =` on named arguments so named arg labels are NOT treated as free vars!).
    if (tok(i).kind == TriviaTokenKind::Identifier && !isOdinKeyword(text(i)) && i + 1 < end &&
        tok(i + 1).kind == TriviaTokenKind::LParen) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i + 1); cl.has_value() && *cl < end) {
        const NodeId call = m_out.arena.addNode(
            AstNodeKind::CallExpr,
            m_out.tokens.spanFromBytes(tok(i).span.start, tok(*cl).span.end), parentNode);
        if (call != kInvalidNodeId) {
          (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i).span, call);
          std::size_t ai = i + 2;
          while (ai < *cl) {
            const std::size_t aStart = ai;
            int ap = 0, ab = 0, abr = 0;
            while (ai < *cl) {
              const auto k = tok(ai).kind;
              if (k == TriviaTokenKind::LParen) ++ap;
              else if (k == TriviaTokenKind::RParen && ap > 0) --ap;
              else if (k == TriviaTokenKind::LBracket) ++ab;
              else if (k == TriviaTokenKind::RBracket && ab > 0) --ab;
              else if (k == TriviaTokenKind::LBrace) ++abr;
              else if (k == TriviaTokenKind::RBrace && abr > 0) --abr;
              else if (k == TriviaTokenKind::Comma && ap == 0 && ab == 0 && abr == 0) break;
              ++ai;
            }
            std::size_t valStart = aStart;
            if (valStart + 2 <= ai && tok(valStart).kind == TriviaTokenKind::Identifier &&
                isOp(valStart + 1, ai, "=")) {
              valStart += 2;  // Named argument `param = expr`: parse `expr` only!
            }
            if (valStart < ai) parseExpressionTokens(valStart, ai, call, procIdx, depth + 1);
            if (ai < *cl && tok(ai).kind == TriviaTokenKind::Comma) ++ai;
          }
        }
        i = *cl + 1;
        continue;
      }
    }

    // Implicit selector `.Red` (NOT a free variable!).
    if (tok(i).kind == TriviaTokenKind::Dot && i + 1 < end &&
        tok(i + 1).kind == TriviaTokenKind::Identifier) {
      i += 2;
      continue;
    }

    if (tok(i).kind == TriviaTokenKind::Number || tok(i).kind == TriviaTokenKind::String ||
        tok(i).kind == TriviaTokenKind::RawString || tok(i).kind == TriviaTokenKind::Char) {
      (void)m_out.arena.addNode(AstNodeKind::Literal, tok(i).span, parentNode);
    } else if (tok(i).kind == TriviaTokenKind::Identifier && !isOdinKeyword(text(i)) &&
               text(i) != "_") {
      (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i).span, parentNode);
    }
    ++i;
  }
}

}  // namespace gridlock::core::refactor::odin::detail
