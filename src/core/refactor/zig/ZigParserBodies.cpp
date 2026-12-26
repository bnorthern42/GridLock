/**
 * @file ZigParserBodies.cpp
 * @brief Statement-block, payload-capture, labeled-block, and expression parsing for `ZigParserImpl`.
 */

#include "ZigParserInternal.hpp"

namespace gridlock::core::refactor::zig::detail {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] bool isZigAssignOp(std::string_view op) noexcept {
  return op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=" ||
         op == "&=" || op == "|=" || op == "^=" || op == "<<=" || op == ">>=" || op == "+%=" ||
         op == "-%=" || op == "*%=" || op == "+|=" || op == "-|=" || op == "*|=";
}

[[nodiscard]] bool isZigCompoundAssign(std::string_view op) noexcept {
  return op.size() >= 2 && op.back() == '=' && op != "==" && op != "!=" && op != "<=" && op != ">=";
}

}  // namespace

void ZigParserImpl::recordLabelDecl(std::string_view name, std::size_t fnIdx, SyntaxSpan span) {
  for (auto& l : m_out.labels) {
    if (l.enclosingFnIndex == fnIdx && l.name == name) {
      if (l.declSpan.isEmpty()) l.declSpan = span;
      return;
    }
  }
  m_out.labels.push_back(ZigLabelInfo{std::string(name), fnIdx, span, {}});
}

void ZigParserImpl::recordLabelRef(std::string_view name, std::size_t fnIdx, SyntaxSpan span) {
  for (auto& l : m_out.labels) {
    if (l.enclosingFnIndex == fnIdx && l.name == name) {
      l.refSpans.push_back(span);
      return;
    }
  }
  m_out.labels.push_back(ZigLabelInfo{std::string(name), fnIdx, SyntaxSpan{}, {span}});
}

std::size_t ZigParserImpl::parsePayloadCaptures(std::size_t start,
                                                std::size_t end,
                                                NodeId parentNode) {
  if (!isOp(start, end, "|")) return start;
  std::size_t i = start + 1;
  while (i < end && !isOp(i, end, "|")) {
    if (tok(i).kind == TriviaTokenKind::Identifier && !isZigKeyword(text(i)) && text(i) != "_") {
      const NodeId cap = m_out.arena.addNode(AstNodeKind::VarDecl, tok(i).span, parentNode);
      if (cap != kInvalidNodeId) {
        m_out.arena.nodeMut(cap).nameSpan = tok(i).span;
        m_out.arena.nodeMut(cap).flags |= AstNodeFlags::IsPatternBinding;
      }
    }
    ++i;
  }
  return (i < end && isOp(i, end, "|")) ? (i + 1) : i;
}

void ZigParserImpl::parseBlockStatements(std::size_t start,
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

    // Local `const` or `var` declaration.
    if (isWord(i, end, "const") || isWord(i, end, "var")) {
      const std::size_t stmtStart = i;
      const std::size_t kwIdx = i;
      const bool isVar = isWord(i, end, "var");
      ++i;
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
      if (isOp(i, end, "=")) {
        ++i;
        initStart = i;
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
        initEnd = i;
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

      const NodeId vNode = m_out.arena.addNode(
          isVar ? AstNodeKind::VarDecl : AstNodeKind::VarDecl, stmtSpan, parentBlock);
      if (vNode != kInvalidNodeId) {
        m_out.arena.nodeMut(vNode).nameSpan = nameSpan;
        m_out.arena.nodeMut(vNode).typeSpan = typeSpan;
        if (isVar) m_out.arena.nodeMut(vNode).flags |= AstNodeFlags::IsMutable;
        if (initStart < initEnd) {
          parseExpressionTokens(initStart, initEnd, vNode, fnIdx, depth + 1);
        }
      }
      if (!varName.empty()) {
        m_out.locals.push_back(ZigLocalInfo{
            vNode, fnIdx, varName, stmtSpan, tok(kwIdx).span, nameSpan, typeSpan, initSpan, isVar});
      }
      if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) ++i;
      continue;
    }

    // `defer` / `errdefer [|err|]` statement.
    if (isWord(i, end, "defer") || isWord(i, end, "errdefer")) {
      const std::size_t stmtStart = i;
      ++i;
      const NodeId dNode = m_out.arena.addNode(
          AstNodeKind::DeferStmt, tok(stmtStart).span, parentBlock);
      if (isOp(i, end, "|")) {
        i = parsePayloadCaptures(i, end, dNode != kInvalidNodeId ? dNode : parentBlock);
      }
      const std::size_t bodyStart = i;
      if (i < end && tok(i).kind == TriviaTokenKind::LBrace) {
        if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
          if (dNode != kInvalidNodeId) {
            m_out.arena.nodeMut(dNode).span =
                m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(*cl).span.end);
            parseBlockStatements(i + 1, *cl, dNode, fnIdx, depth + 1);
          }
          i = *cl + 1;
          continue;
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
      if (dNode != kInvalidNodeId) {
        m_out.arena.nodeMut(dNode).span =
            m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(endTok).span.end);
        if (bodyStart < i) parseExpressionTokens(bodyStart, i, dNode, fnIdx, depth + 1);
      }
      if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) ++i;
      continue;
    }

    // Labeled statement `lbl: { ... }`, `lbl: while (...)`, `lbl: for (...)`.
    if (tok(i).kind == TriviaTokenKind::Identifier && i + 2 < end &&
        tok(i + 1).kind == TriviaTokenKind::Colon &&
        (tok(i + 2).kind == TriviaTokenKind::LBrace || isWord(i + 2, end, "while") ||
         isWord(i + 2, end, "for"))) {
      recordLabelDecl(text(i), fnIdx, tok(i).span);
      i += 2;
      continue;
    }

    // Control-flow statements (`if`, `while`, `for`, `switch`, `comptime { ... }`).
    if (isWord(i, end, "if") || isWord(i, end, "while") || isWord(i, end, "for") ||
        isWord(i, end, "switch") || (isWord(i, end, "comptime") && i + 1 < end &&
                                     tok(i + 1).kind == TriviaTokenKind::LBrace)) {
      const std::size_t stmtStart = i;
      const std::string_view kw = text(i);
      AstNodeKind cfKind = AstNodeKind::IfStmt;
      if (kw == "while") cfKind = AstNodeKind::WhileStmt;
      else if (kw == "for") cfKind = AstNodeKind::ForStmt;
      else if (kw == "switch") cfKind = AstNodeKind::SwitchMatchStmt;
      else if (kw == "comptime") cfKind = AstNodeKind::Block;
      ++i;

      const NodeId cfNode = m_out.arena.addNode(cfKind, tok(stmtStart).span, parentBlock);
      if (i < end && tok(i).kind == TriviaTokenKind::LParen) {
        if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
          parseExpressionTokens(i + 1, *cl, cfNode != kInvalidNodeId ? cfNode : parentBlock, fnIdx, depth + 1);
          i = *cl + 1;
        }
      }
      if (isOp(i, end, "|")) {
        i = parsePayloadCaptures(i, end, cfNode != kInvalidNodeId ? cfNode : parentBlock);
      }
      // Optional `while (...) |v| : (step)` continuation expression.
      if (kw == "while" && i + 1 < end && tok(i).kind == TriviaTokenKind::Colon &&
          tok(i + 1).kind == TriviaTokenKind::LParen) {
        if (const auto cl = findMatchingDelimiter(m_out.tokens, i + 1); cl.has_value() && *cl < end) {
          parseExpressionTokens(i + 2, *cl, cfNode != kInvalidNodeId ? cfNode : parentBlock, fnIdx, depth + 1);
          i = *cl + 1;
        }
      }

      std::size_t closeTok = (i < end) ? i : (end - 1);
      if (i < end && tok(i).kind == TriviaTokenKind::LBrace) {
        const auto cl = findMatchingDelimiter(m_out.tokens, i);
        closeTok = (cl.has_value() && *cl < end) ? *cl : (end - 1);
        parseBlockStatements(i + 1, closeTok, cfNode != kInvalidNodeId ? cfNode : parentBlock, fnIdx, depth + 1);
        i = closeTok + 1;
      } else {
        const std::size_t armStart = i;
        while (i < end && tok(i).kind != TriviaTokenKind::Semicolon && !isWord(i, end, "else")) {
          if (tok(i).kind == TriviaTokenKind::LParen || tok(i).kind == TriviaTokenKind::LBracket ||
              tok(i).kind == TriviaTokenKind::LBrace) {
            if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
              i = *cl + 1;
              continue;
            }
          }
          ++i;
        }
        closeTok = (i > armStart) ? (i - 1) : armStart;
        if (armStart < i) {
          parseExpressionTokens(armStart, i, cfNode != kInvalidNodeId ? cfNode : parentBlock, fnIdx, depth + 1);
        }
        if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) {
          closeTok = i;
          ++i;
        }
      }

      if (kw == "if" && isWord(i, end, "else")) {
        ++i;
        if (isOp(i, end, "|")) {
          i = parsePayloadCaptures(i, end, cfNode != kInvalidNodeId ? cfNode : parentBlock);
        }
        if (i < end && tok(i).kind == TriviaTokenKind::LBrace) {
          if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
            parseBlockStatements(i + 1, *cl, cfNode != kInvalidNodeId ? cfNode : parentBlock, fnIdx, depth + 1);
            closeTok = *cl;
            i = *cl + 1;
          }
        }
      }

      if (cfNode != kInvalidNodeId) {
        m_out.arena.nodeMut(cfNode).span =
            m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(closeTok).span.end);
      }
      continue;
    }

    // `return`, `break [:label] [expr]`, `continue [:label]`.
    if (isWord(i, end, "return") || isWord(i, end, "break") || isWord(i, end, "continue")) {
      const std::size_t stmtStart = i;
      const std::string_view kw = text(i);
      AstNodeKind k = AstNodeKind::ReturnStmt;
      if (kw == "break") k = AstNodeKind::BreakStmt;
      else if (kw == "continue") k = AstNodeKind::ContinueStmt;
      ++i;
      if ((kw == "break" || kw == "continue") && i + 1 < end &&
          tok(i).kind == TriviaTokenKind::Colon && tok(i + 1).kind == TriviaTokenKind::Identifier) {
        recordLabelRef(text(i + 1), fnIdx, tok(i + 1).span);
        i += 2;
      }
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
          k, m_out.tokens.spanFromBytes(tok(stmtStart).span.start, tok(endTok).span.end), parentBlock);
      if (n != kInvalidNodeId && exprStart < i) {
        parseExpressionTokens(exprStart, i, n, fnIdx, depth + 1);
      }
      if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) ++i;
      continue;
    }

    // Standalone `{ ... }` block or expression statement.
    if (tok(i).kind == TriviaTokenKind::LBrace) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i); cl.has_value() && *cl < end) {
        const NodeId blk = m_out.arena.addNode(
            AstNodeKind::Block,
            m_out.tokens.spanFromBytes(tok(i).span.start, tok(*cl).span.end), parentBlock);
        if (blk != kInvalidNodeId) parseBlockStatements(i + 1, *cl, blk, fnIdx, depth + 1);
        i = *cl + 1;
        continue;
      }
    }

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
    if (exprStart < i) parseExpressionTokens(exprStart, i, parentBlock, fnIdx, depth + 1);
    if (i < end && tok(i).kind == TriviaTokenKind::Semicolon) ++i;
  }
}

void ZigParserImpl::parseExpressionTokens(std::size_t start,
                                          std::size_t end,
                                          NodeId parentNode,
                                          std::size_t fnIdx,
                                          int depth) {
  if (depth > 64 || start >= end) return;

  // Top-level assignment `lhs = rhs` or `lhs += rhs`.
  int p = 0, b = 0, br = 0;
  for (std::size_t i = start; i < end; ++i) {
    const auto k = tok(i).kind;
    if (k == TriviaTokenKind::LParen) ++p;
    else if (k == TriviaTokenKind::RParen && p > 0) --p;
    else if (k == TriviaTokenKind::LBracket) ++b;
    else if (k == TriviaTokenKind::RBracket && b > 0) --b;
    else if (k == TriviaTokenKind::LBrace) ++br;
    else if (k == TriviaTokenKind::RBrace && br > 0) --br;
    else if (p == 0 && b == 0 && br == 0 && k == TriviaTokenKind::Operator && isZigAssignOp(text(i))) {
      // Ignore `_ = expr` discard assignments when classifying mutations.
      const bool isDiscard = (i == start + 1 && tok(start).kind == TriviaTokenKind::Identifier &&
                              text(start) == "_" && text(i) == "=");
      if (isDiscard) {
        parseExpressionTokens(i + 1, end, parentNode, fnIdx, depth + 1);
        return;
      }
      const NodeId assignNode = m_out.arena.addNode(
          AstNodeKind::AssignExpr,
          m_out.tokens.spanFromBytes(tok(start).span.start, tok(end - 1).span.end), parentNode);
      if (assignNode != kInvalidNodeId) {
        m_out.arena.nodeMut(assignNode).operatorSpan = tok(i).span;
        if (isZigCompoundAssign(text(i))) {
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
    // `try` error propagation expression.
    if (isWord(i, end, "try")) {
      const NodeId ep = m_out.arena.addNode(AstNodeKind::ErrorPropagationExpr, tok(i).span, parentNode);
      if (ep != kInvalidNodeId) {
        m_out.arena.nodeMut(ep).flags |= AstNodeFlags::HasErrorPropagation;
        m_out.arena.nodeMut(ep).operatorSpan = tok(i).span;
      }
      ++i;
      continue;
    }

    // Labeled block expression `blk: { ... }`.
    if (tok(i).kind == TriviaTokenKind::Identifier && i + 2 < end &&
        tok(i + 1).kind == TriviaTokenKind::Colon && tok(i + 2).kind == TriviaTokenKind::LBrace) {
      recordLabelDecl(text(i), fnIdx, tok(i).span);
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i + 2); cl.has_value() && *cl < end) {
        const NodeId blk = m_out.arena.addNode(
            AstNodeKind::Block,
            m_out.tokens.spanFromBytes(tok(i).span.start, tok(*cl).span.end), parentNode);
        if (blk != kInvalidNodeId) parseBlockStatements(i + 3, *cl, blk, fnIdx, depth + 1);
        i = *cl + 1;
        continue;
      }
    }

    // `break :blk val` inside expression contexts (e.g. `if (cond) break :blk x`).
    if ((isWord(i, end, "break") || isWord(i, end, "continue")) && i + 2 < end &&
        tok(i + 1).kind == TriviaTokenKind::Colon && tok(i + 2).kind == TriviaTokenKind::Identifier) {
      recordLabelRef(text(i + 2), fnIdx, tok(i + 2).span);
      i += 3;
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
        if (blk != kInvalidNodeId) parseBlockStatements(i + 1, *cl, blk, fnIdx, depth + 1);
        i = *cl + 1;
        continue;
      }
    }

    // Builtin call `@builtin(...)`.
    if (tok(i).kind == TriviaTokenKind::Builtin && i + 1 < end &&
        tok(i + 1).kind == TriviaTokenKind::LParen) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i + 1); cl.has_value() && *cl < end) {
        const NodeId call = m_out.arena.addNode(
            AstNodeKind::CallExpr,
            m_out.tokens.spanFromBytes(tok(i).span.start, tok(*cl).span.end), parentNode);
        if (call != kInvalidNodeId) parseExpressionTokens(i + 2, *cl, call, fnIdx, depth + 1);
        i = *cl + 1;
        continue;
      }
    }

    // Member access `base.field` (or `base.*` deref) keeping tail fields distinct from free vars.
    if (tok(i).kind == TriviaTokenKind::Identifier && i + 2 < end &&
        tok(i + 1).kind == TriviaTokenKind::Dot &&
        (tok(i + 2).kind == TriviaTokenKind::Identifier || isOp(i + 2, end, "*"))) {
      std::size_t chainEnd = i + 2;
      while (chainEnd + 2 < end && tok(chainEnd + 1).kind == TriviaTokenKind::Dot &&
             (tok(chainEnd + 2).kind == TriviaTokenKind::Identifier || isOp(chainEnd + 2, end, "*"))) {
        chainEnd += 2;
      }
      const NodeId mem = m_out.arena.addNode(
          AstNodeKind::MemberExpr,
          m_out.tokens.spanFromBytes(tok(i).span.start, tok(chainEnd).span.end), parentNode);
      if (mem != kInvalidNodeId) {
        if (!isZigKeyword(text(i))) {
          (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i).span, mem);
        }
        for (std::size_t k = i + 2; k <= chainEnd; k += 2) {
          if (tok(k).kind == TriviaTokenKind::Identifier) {
            (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(k).span, mem);
          }
        }
      }
      i = chainEnd + 1;
      continue;
    }

    // Function call `callee(...)`.
    if (tok(i).kind == TriviaTokenKind::Identifier && !isZigKeyword(text(i)) && i + 1 < end &&
        tok(i + 1).kind == TriviaTokenKind::LParen) {
      if (const auto cl = findMatchingDelimiter(m_out.tokens, i + 1); cl.has_value() && *cl < end) {
        const NodeId call = m_out.arena.addNode(
            AstNodeKind::CallExpr,
            m_out.tokens.spanFromBytes(tok(i).span.start, tok(*cl).span.end), parentNode);
        if (call != kInvalidNodeId) {
          (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i).span, call);
          parseExpressionTokens(i + 2, *cl, call, fnIdx, depth + 1);
        }
        i = *cl + 1;
        continue;
      }
    }

    // Anonymous enum/field literal `.ident` (NOT a free variable!).
    if (tok(i).kind == TriviaTokenKind::Dot && i + 1 < end &&
        tok(i + 1).kind == TriviaTokenKind::Identifier) {
      i += 2;
      continue;
    }

    // Literals vs standalone identifiers.
    if (tok(i).kind == TriviaTokenKind::Number || tok(i).kind == TriviaTokenKind::String ||
        tok(i).kind == TriviaTokenKind::RawString || tok(i).kind == TriviaTokenKind::Char) {
      (void)m_out.arena.addNode(AstNodeKind::Literal, tok(i).span, parentNode);
    } else if (tok(i).kind == TriviaTokenKind::Identifier && !isZigKeyword(text(i)) &&
               text(i) != "_") {
      (void)m_out.arena.addNode(AstNodeKind::IdentExpr, tok(i).span, parentNode);
    }
    ++i;
  }
}

}  // namespace gridlock::core::refactor::zig::detail
