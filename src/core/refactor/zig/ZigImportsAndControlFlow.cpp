/**
 * @file ZigImportsAndControlFlow.cpp
 * @brief AST-backed Zig `@import` organizer/pruner, `const` <-> `var` toggle,
 *        `invert if` (with payload-capture safety), and bidirectional `if`/`else if` <-> `switch`.
 */

#include "ZigStructuralRefactors.hpp"
#include "ZigCoreRefactorsInternal.hpp"

#include <algorithm>
#include <map>
#include <unordered_set>

namespace gridlock::core::refactor::zig {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::zig::detail;

namespace {

[[nodiscard]] int classifyZigImportGroup(std::string_view path) noexcept {
  if (path == "std") return 0;
  if (path == "builtin") return 1;
  if (path.ends_with(".zig") || path.find('/') != std::string_view::npos) return 3;  // relative path
  return 2;  // package dependency
}

[[nodiscard]] std::string invertZigCondition(std::string_view cond) {
  const std::string_view s = trimSv(cond);
  if (s.starts_with('!') && !s.starts_with("!=")) {
    const std::string_view inner = trimSv(s.substr(1));
    if (inner.size() >= 2 && inner.front() == '(' && inner.back() == ')') {
      return std::string(trimSv(inner.substr(1, inner.size() - 2)));
    }
    return std::string(inner);
  }

  const TokenStream ts = tokenizeWithTrivia(s, SyntaxLexProfile::zig());
  int p = 0, b = 0, br = 0;
  std::optional<std::size_t> logicIdx;
  std::optional<std::size_t> cmpIdx;
  for (std::size_t i = 0; i < ts.tokens.size(); ++i) {
    const auto& t = ts.tokens[i];
    if (t.kind == TriviaTokenKind::Eof) break;
    if (t.kind == TriviaTokenKind::LParen) { ++p; continue; }
    if (t.kind == TriviaTokenKind::RParen) { if (p > 0) --p; continue; }
    if (t.kind == TriviaTokenKind::LBracket) { ++b; continue; }
    if (t.kind == TriviaTokenKind::RBracket) { if (b > 0) --b; continue; }
    if (t.kind == TriviaTokenKind::LBrace) { ++br; continue; }
    if (t.kind == TriviaTokenKind::RBrace) { if (br > 0) --br; continue; }
    if (p != 0 || b != 0 || br != 0) continue;
    if (t.kind == TriviaTokenKind::Identifier &&
        (t.text(s) == "and" || t.text(s) == "or")) {
      logicIdx = i;
      break;
    }
    if (t.kind == TriviaTokenKind::Operator) {
      const std::string_view op = t.text(s);
      if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=") {
        cmpIdx = i;
      }
    }
  }

  if (logicIdx.has_value()) {
    const auto& t = ts.tokens[*logicIdx];
    const std::string_view op = t.text(s);
    const std::string lhs = invertZigCondition(s.substr(0, static_cast<std::size_t>(t.span.start)));
    const std::string rhs = invertZigCondition(s.substr(static_cast<std::size_t>(t.span.end)));
    return lhs + (op == "and" ? " or " : " and ") + rhs;
  }

  if (cmpIdx.has_value()) {
    const auto& t = ts.tokens[*cmpIdx];
    const std::string_view op = t.text(s);
    std::string_view flipped = op;
    if (op == "==") flipped = "!=";
    else if (op == "!=") flipped = "==";
    else if (op == "<") flipped = ">=";
    else if (op == ">=") flipped = "<";
    else if (op == ">") flipped = "<=";
    else if (op == "<=") flipped = ">";
    std::string out(s.substr(0, static_cast<std::size_t>(t.span.start)));
    out.append(flipped);
    out.append(s.substr(static_cast<std::size_t>(t.span.end)));
    return out;
  }

  return "!" + parenthesizeExpression(s, ExprPrecedence::LogicalOr, ExprPrecedence::Unary,
                                      ParentSlot::UnaryOperand);
}

[[nodiscard]] std::optional<std::pair<std::string, std::string>> parseEqualityCheck(
    std::string_view cond) {
  const TokenStream ts = tokenizeWithTrivia(cond, SyntaxLexProfile::zig());
  int p = 0;
  for (std::size_t i = 0; i < ts.tokens.size(); ++i) {
    const auto& t = ts.tokens[i];
    if (t.kind == TriviaTokenKind::Eof) break;
    if (t.kind == TriviaTokenKind::LParen) ++p;
    else if (t.kind == TriviaTokenKind::RParen && p > 0) --p;
    else if (p == 0 && t.kind == TriviaTokenKind::Operator && t.text(cond) == "==") {
      const std::string lhs(trimSv(cond.substr(0, static_cast<std::size_t>(t.span.start))));
      const std::string rhs(trimSv(cond.substr(static_cast<std::size_t>(t.span.end))));
      if (!lhs.empty() && !rhs.empty()) return std::make_pair(lhs, rhs);
    }
  }
  return std::nullopt;
}

}  // namespace

std::expected<PatchSet, RefactorError> planZigOrganizeImports(std::string_view sourceUtf8,
                                                              const DocumentId& documentId,
                                                              const DocumentRevision& revision) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  if (parsed.imports.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("No top-level `@import` declarations found to organize.")});
  }

  // Detect `@This()` / `@hasDecl` / `@field` reflection that could reference imports dynamically.
  bool hasComptimeReflection = false;
  for (const auto& t : parsed.tokens.tokens) {
    if (t.kind == TriviaTokenKind::Builtin) {
      const std::string_view b = t.text(sourceUtf8);
      if (b == "@This" || b == "@hasDecl" || b == "@field" || b == "@declarations") {
        hasComptimeReflection = true;
        break;
      }
    }
  }

  std::unordered_set<std::string> usedIdents;
  for (const auto& t : parsed.tokens.tokens) {
    if (t.kind != TriviaTokenKind::Identifier) continue;
    bool insideImport = false;
    for (const auto& imp : parsed.imports) {
      if (imp.fullSpan.contains(t.span)) {
        insideImport = true;
        break;
      }
    }
    if (!insideImport) usedIdents.emplace(t.text(sourceUtf8));
  }

  std::map<int, std::vector<std::string>> groupedPrivate;
  std::vector<std::string> pubImports;
  for (const auto& imp : parsed.imports) {
    if (imp.isPub) {
      pubImports.emplace_back(imp.fullSpan.slice(sourceUtf8));
      continue;
    }
    if (!hasComptimeReflection && !usedIdents.contains(imp.alias)) continue;
    const int grp = classifyZigImportGroup(imp.targetPath);
    groupedPrivate[grp].emplace_back(imp.fullSpan.slice(sourceUtf8));
  }

  const std::string_view eol = detectLineEnding(sourceUtf8);
  std::string out;
  bool firstGroup = true;
  for (int grp : {0, 1, 2, 3}) {
    auto& lines = groupedPrivate[grp];
    std::sort(lines.begin(), lines.end());
    lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
    if (lines.empty()) continue;
    if (!firstGroup) out.append(eol);
    firstGroup = false;
    for (const auto& ln : lines) {
      out += ln;
      out.append(eol);
    }
  }
  if (!pubImports.empty()) {
    std::sort(pubImports.begin(), pubImports.end());
    if (!firstGroup) out.append(eol);
    for (const auto& ln : pubImports) {
      out += ln;
      out.append(eol);
    }
  }

  const std::uint64_t blockStart = parsed.imports.front().fullSpan.start;
  std::uint64_t blockEnd = parsed.imports.back().fullSpan.end;
  while (blockEnd < sourceUtf8.size() && (sourceUtf8[blockEnd] == '\r' || sourceUtf8[blockEnd] == '\n')) {
    ++blockEnd;
  }

  PatchSet patch;
  patch.title = QStringLiteral("Organize & Prune `@import`s");
  patch.actionKind = ActionKind::Organize;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{blockStart, blockEnd, 0, 0}, std::move(out)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigToggleConstVar(std::string_view sourceUtf8,
                                                             const DocumentId& documentId,
                                                             const DocumentRevision& revision,
                                                             const SyntaxSpan& selection) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const ZigLocalInfo* target = nullptr;
  for (const auto& loc : parsed.locals) {
    if (loc.stmtSpan.contains(selection.start) || selection.contains(loc.nameSpan)) {
      target = &loc;
      break;
    }
  }
  if (!target) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a local Zig `const` or `var` declaration to toggle.")});
  }

  if (target->isVar) {
    if (const auto symOpt = parsed.scopeGraph.symbolForDeclNode(target->nodeId)) {
      for (const auto& ref : parsed.scopeGraph.references()) {
        if (!ref.isMemberField && ref.resolvedSymbol == *symOpt && (ref.isWrite || ref.isMutBorrow)) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::SemanticConflict,
              QStringLiteral("Cannot change `var %1` to `const`: variable is mutated or address-taken in scope.")
                  .arg(QString::fromStdString(target->name))});
        }
      }
    }
  }

  PatchSet patch;
  patch.title = target->isVar ? QStringLiteral("Convert `var` to `const`")
                              : QStringLiteral("Convert `const` to `var`");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{target->keywordSpan, target->isVar ? "const" : "var"});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigInvertIf(std::string_view sourceUtf8,
                                                       const DocumentId& documentId,
                                                       const DocumentRevision& revision,
                                                       const SyntaxSpan& selection) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> ifIdx;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind == TriviaTokenKind::Identifier && toks[i].text(sourceUtf8) == "if" &&
        toks[i].span.start <= selection.start && selection.start <= toks[i].span.end + 48) {
      ifIdx = i;
      break;
    }
  }
  if (!ifIdx.has_value() || *ifIdx + 1 >= toks.size() ||
      toks[*ifIdx + 1].kind != TriviaTokenKind::LParen) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on an `if (cond) { ... } else { ... }` statement to invert.")});
  }
  const auto condClose = findMatchingDelimiter(parsed.tokens, *ifIdx + 1);
  if (!condClose.has_value() || *condClose + 1 >= toks.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Malformed `if` condition.")});
  }

  // Refuse inverting `if (opt) |v|` payload captures cleanly!
  if (toks[*condClose + 1].kind == TriviaTokenKind::Operator &&
      toks[*condClose + 1].text(sourceUtf8) == "|") {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot invert `if` with payload capture `|...|` because swapping branches breaks capture scope.")});
  }
  if (toks[*condClose + 1].kind != TriviaTokenKind::LBrace) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Invert `if` requires braced `{ ... } else { ... }` blocks.")});
  }
  const auto thenClose = findMatchingDelimiter(parsed.tokens, *condClose + 1);
  if (!thenClose.has_value() || *thenClose + 2 >= toks.size() ||
      toks[*thenClose + 1].text(sourceUtf8) != "else") {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Invert `if` requires an `else { ... }` branch.")});
  }
  if (toks[*thenClose + 2].kind == TriviaTokenKind::Operator &&
      toks[*thenClose + 2].text(sourceUtf8) == "|") {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot invert `if` whose `else` carries an error payload capture `|err|`.")});
  }
  if (toks[*thenClose + 2].kind != TriviaTokenKind::LBrace) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Invert `if` requires a braced `else { ... }` block.")});
  }
  const auto elseClose = findMatchingDelimiter(parsed.tokens, *thenClose + 2);
  if (!elseClose.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed `else` block.")});
  }

  const SyntaxSpan condSpan =
      parsed.tokens.spanFromBytes(toks[*ifIdx + 2].span.start, toks[*condClose - 1].span.end);
  const SyntaxSpan thenSpan =
      parsed.tokens.spanFromBytes(toks[*condClose + 1].span.start, toks[*thenClose].span.end);
  const SyntaxSpan elseSpan =
      parsed.tokens.spanFromBytes(toks[*thenClose + 2].span.start, toks[*elseClose].span.end);

  const std::string inverted = invertZigCondition(condSpan.slice(sourceUtf8));
  std::string out = "if (" + inverted + ") " + std::string(elseSpan.slice(sourceUtf8)) +
                    " else " + std::string(thenSpan.slice(sourceUtf8));

  PatchSet patch;
  patch.title = QStringLiteral("Invert `if` Condition");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{
      parsed.tokens.spanFromBytes(toks[*ifIdx].span.start, toks[*elseClose].span.end),
      std::move(out),
  });
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigConvertIfSwitch(std::string_view sourceUtf8,
                                                              const DocumentId& documentId,
                                                              const DocumentRevision& revision,
                                                              const SyntaxSpan& selection) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> ifIdx;
  std::optional<std::size_t> switchIdx;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier) continue;
    const std::string_view w = toks[i].text(sourceUtf8);
    if (w == "if" && toks[i].span.start <= selection.start && selection.start <= toks[i].span.end + 48) {
      ifIdx = i;
      break;
    }
    if (w == "switch" && toks[i].span.start <= selection.start &&
        selection.start <= toks[i].span.end + 48) {
      switchIdx = i;
      break;
    }
  }

  const std::string_view eol = detectLineEnding(sourceUtf8);
  const IndentationStyle style = detectIndentation(sourceUtf8);

  // Direction A: `if (x == A) { ... } else if (x == B) { ... } [else { ... }]` -> `switch (x) { ... }`.
  if (ifIdx.has_value()) {
    struct Branch {
      std::string val;
      std::string body;
    };
    std::vector<Branch> branches;
    std::string scrutinee;
    std::string elseBody;
    std::size_t cur = *ifIdx;
    std::size_t endTok = *ifIdx;

    while (cur < toks.size() && toks[cur].text(sourceUtf8) == "if" &&
           cur + 1 < toks.size() && toks[cur + 1].kind == TriviaTokenKind::LParen) {
      const auto condCl = findMatchingDelimiter(parsed.tokens, cur + 1);
      if (!condCl.has_value() || *condCl + 1 >= toks.size() ||
          toks[*condCl + 1].kind != TriviaTokenKind::LBrace) {
        break;
      }
      const auto bodyCl = findMatchingDelimiter(parsed.tokens, *condCl + 1);
      if (!bodyCl.has_value()) break;

      const std::string_view condSlice =
          parsed.tokens.spanFromBytes(toks[cur + 2].span.start, toks[*condCl - 1].span.end)
              .slice(sourceUtf8);
      const auto eq = parseEqualityCheck(condSlice);
      if (!eq.has_value()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Convert `if`/`else if` to `switch` requires `x == value` equality branches.")});
      }
      if (scrutinee.empty()) scrutinee = eq->first;
      else if (scrutinee != eq->first) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("All `if`/`else if` branches must compare the same scrutinee '%1'.")
                .arg(QString::fromStdString(scrutinee))});
      }
      branches.push_back(Branch{
          eq->second,
          std::string(parsed.tokens.spanFromBytes(toks[*condCl + 1].span.start, toks[*bodyCl].span.end)
                          .slice(sourceUtf8)),
      });
      endTok = *bodyCl;
      if (*bodyCl + 2 < toks.size() && toks[*bodyCl + 1].text(sourceUtf8) == "else") {
        if (toks[*bodyCl + 2].text(sourceUtf8) == "if") {
          cur = *bodyCl + 2;
          continue;
        }
        if (toks[*bodyCl + 2].kind == TriviaTokenKind::LBrace) {
          if (const auto eCl = findMatchingDelimiter(parsed.tokens, *bodyCl + 2)) {
            elseBody = std::string(
                parsed.tokens.spanFromBytes(toks[*bodyCl + 2].span.start, toks[*eCl].span.end)
                    .slice(sourceUtf8));
            endTok = *eCl;
          }
        }
      }
      break;
    }
    if (branches.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("No convertible `if` chain found.")});
    }

    const std::string indent = lineIndentAt(sourceUtf8, toks[*ifIdx].span.start);
    const std::string armIndent = indent + style.unit();
    std::string out = "switch (" + scrutinee + ") {" + std::string(eol);
    for (const auto& br : branches) {
      out += armIndent + br.val + " => " + br.body + "," + std::string(eol);
    }
    out += armIndent + "else => " + (elseBody.empty() ? std::string("{}") : elseBody) + "," +
           std::string(eol);
    out += indent + "}";

    PatchSet patch;
    patch.title = QStringLiteral("Convert `if`/`else if` to `switch`");
    patch.actionKind = ActionKind::Convert;
    FileEdit fe;
    fe.kind = FileEditKind::Modify;
    fe.document = documentId;
    fe.expectedRevision = revision;
    fe.edits.push_back(SpanEdit{
        parsed.tokens.spanFromBytes(toks[*ifIdx].span.start, toks[endTok].span.end),
        std::move(out),
    });
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  // Direction B: `switch (x) { A => ..., B => ..., else => ... }` -> `if`/`else if` chain.
  if (switchIdx.has_value() && *switchIdx + 1 < toks.size() &&
      toks[*switchIdx + 1].kind == TriviaTokenKind::LParen) {
    const auto scClose = findMatchingDelimiter(parsed.tokens, *switchIdx + 1);
    if (!scClose.has_value() || *scClose + 1 >= toks.size() ||
        toks[*scClose + 1].kind != TriviaTokenKind::LBrace) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("Malformed `switch` expression.")});
    }
    const auto bodyClose = findMatchingDelimiter(parsed.tokens, *scClose + 1);
    if (!bodyClose.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed `switch` block.")});
    }
    const std::string scrutinee(trimSv(
        parsed.tokens.spanFromBytes(toks[*switchIdx + 2].span.start, toks[*scClose - 1].span.end)
            .slice(sourceUtf8)));

    struct Prong {
      std::string lhs;
      std::string body;
    };
    std::vector<Prong> prongs;
    std::size_t cur = *scClose + 2;
    while (cur < *bodyClose) {
      std::size_t arrow = cur;
      while (arrow < *bodyClose && toks[arrow].kind != TriviaTokenKind::FatArrow) ++arrow;
      if (arrow >= *bodyClose || arrow == cur) break;
      const std::string lhs(trimSv(
          parsed.tokens.spanFromBytes(toks[cur].span.start, toks[arrow - 1].span.end)
              .slice(sourceUtf8)));
      std::size_t bEnd = arrow + 1;
      if (bEnd < *bodyClose && toks[bEnd].kind == TriviaTokenKind::LBrace) {
        if (const auto cl = findMatchingDelimiter(parsed.tokens, bEnd); cl.has_value() && *cl < *bodyClose) {
          bEnd = *cl + 1;
        }
      } else {
        while (bEnd < *bodyClose && toks[bEnd].kind != TriviaTokenKind::Comma) {
          if (toks[bEnd].kind == TriviaTokenKind::LParen || toks[bEnd].kind == TriviaTokenKind::LBrace) {
            if (const auto cl = findMatchingDelimiter(parsed.tokens, bEnd); cl.has_value() && *cl < *bodyClose) {
              bEnd = *cl + 1;
              continue;
            }
          }
          ++bEnd;
        }
      }
      const std::string body(trimSv(
          parsed.tokens
              .spanFromBytes(toks[arrow + 1].span.start,
                             toks[bEnd > arrow + 1 ? bEnd - 1 : arrow + 1].span.end)
              .slice(sourceUtf8)));
      prongs.push_back(Prong{lhs, body});
      cur = (bEnd < *bodyClose && toks[bEnd].kind == TriviaTokenKind::Comma) ? (bEnd + 1) : bEnd;
    }
    if (prongs.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("`switch` has no prongs to convert.")});
    }

    auto ensureBlk = [](const std::string& b) -> std::string {
      const std::string_view t = trimSv(b);
      return (t.starts_with('{') && t.ends_with('}')) ? std::string(t) : ("{ " + std::string(t) + "; }");
    };
    std::string out;
    bool first = true;
    for (const auto& pr : prongs) {
      if (pr.lhs == "else") {
        out += " else " + ensureBlk(pr.body);
      } else {
        out += (first ? "if (" : " else if (") + scrutinee + " == " + pr.lhs + ") " +
               ensureBlk(pr.body);
        first = false;
      }
    }

    PatchSet patch;
    patch.title = QStringLiteral("Convert `switch` to `if`/`else if`");
    patch.actionKind = ActionKind::Convert;
    FileEdit fe;
    fe.kind = FileEditKind::Modify;
    fe.document = documentId;
    fe.expectedRevision = revision;
    fe.edits.push_back(SpanEdit{
        parsed.tokens.spanFromBytes(toks[*switchIdx].span.start, toks[*bodyClose].span.end),
        std::move(out),
    });
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  return std::unexpected(RefactorError{
      RefactorErrorCode::InvalidSelection,
      QStringLiteral("Place cursor on an `if`/`else if` chain or `switch` expression.")});
}

}  // namespace gridlock::core::refactor::zig
