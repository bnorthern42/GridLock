/**
 * @file OdinImportsAndControlFlow.cpp
 * @brief AST-backed Odin `import` organizer/pruner, `invert if` (preserving `if init; cond`),
 *        and bidirectional `if`/`else if` <-> `switch` rewrites.
 */

#include "OdinStructuralRefactors.hpp"
#include "OdinCoreRefactorsInternal.hpp"

#include <algorithm>
#include <map>
#include <unordered_set>

namespace gridlock::core::refactor::odin {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::odin::detail;

namespace {

[[nodiscard]] int classifyOdinImportGroup(std::string_view collection) noexcept {
  if (collection == "base") return 0;
  if (collection == "core") return 1;
  if (collection == "vendor") return 2;
  return 3;  // local / custom collections
}

[[nodiscard]] std::string invertOdinCondition(std::string_view cond) {
  const std::string_view s = trimSv(cond);
  if (s.starts_with('!') && !s.starts_with("!=")) {
    const std::string_view inner = trimSv(s.substr(1));
    if (inner.size() >= 2 && inner.front() == '(' && inner.back() == ')') {
      return std::string(trimSv(inner.substr(1, inner.size() - 2)));
    }
    return std::string(inner);
  }

  const TokenStream ts = tokenizeWithTrivia(s, SyntaxLexProfile::odin());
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
    if (t.kind == TriviaTokenKind::Operator) {
      const std::string_view op = t.text(s);
      if (op == "&&" || op == "||") { logicIdx = i; break; }
      if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=") {
        cmpIdx = i;
      }
    }
  }

  if (logicIdx.has_value()) {
    const auto& t = ts.tokens[*logicIdx];
    const std::string_view op = t.text(s);
    const std::string lhs = invertOdinCondition(s.substr(0, static_cast<std::size_t>(t.span.start)));
    const std::string rhs = invertOdinCondition(s.substr(static_cast<std::size_t>(t.span.end)));
    return lhs + (op == "&&" ? " || " : " && ") + rhs;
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

[[nodiscard]] std::optional<std::pair<std::string, std::string>> parseOdinEquality(
    std::string_view cond) {
  const TokenStream ts = tokenizeWithTrivia(cond, SyntaxLexProfile::odin());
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

std::expected<PatchSet, RefactorError> planOdinOrganizeImports(std::string_view sourceUtf8,
                                                               const DocumentId& documentId,
                                                               const DocumentRevision& revision) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  if (parsed.imports.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("No `import` statements found to organize.")});
  }

  std::unordered_set<std::string> usedIdents;
  for (const auto& t : parsed.tokens.tokens) {
    if (t.kind != TriviaTokenKind::Identifier) continue;
    bool insideImp = false;
    for (const auto& imp : parsed.imports) {
      if (imp.fullSpan.contains(t.span)) { insideImp = true; break; }
    }
    if (!insideImp) usedIdents.emplace(t.text(sourceUtf8));
  }

  std::map<int, std::vector<std::string>> grouped;
  for (const auto& imp : parsed.imports) {
    if (imp.alias != "_" && !usedIdents.contains(imp.effectiveName)) continue;
    grouped[classifyOdinImportGroup(imp.collection)].emplace_back(imp.fullSpan.slice(sourceUtf8));
  }

  const std::string_view eol = detectLineEnding(sourceUtf8);
  std::string out;
  bool firstGroup = true;
  for (int grp : {0, 1, 2, 3}) {
    auto& lines = grouped[grp];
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

  const std::uint64_t blockStart = parsed.imports.front().fullSpan.start;
  std::uint64_t blockEnd = parsed.imports.back().fullSpan.end;
  while (blockEnd < sourceUtf8.size() && (sourceUtf8[blockEnd] == '\r' || sourceUtf8[blockEnd] == '\n')) {
    ++blockEnd;
  }

  PatchSet patch;
  patch.title = QStringLiteral("Organize & Prune `import`s");
  patch.actionKind = ActionKind::Organize;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{blockStart, blockEnd, 0, 0}, std::move(out)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planOdinInvertIf(std::string_view sourceUtf8,
                                                        const DocumentId& documentId,
                                                        const DocumentRevision& revision,
                                                        const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> ifIdx;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind == TriviaTokenKind::Identifier && toks[i].text(sourceUtf8) == "if" &&
        toks[i].span.start <= selection.start && selection.start <= toks[i].span.end + 48) {
      ifIdx = i;
      break;
    }
  }
  if (!ifIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on an Odin `if [init;] cond { ... } else { ... }` statement.")});
  }

  std::size_t i = *ifIdx + 1;
  std::size_t semiIdx = toks.size();
  while (i < toks.size() && toks[i].kind != TriviaTokenKind::LBrace) {
    if (toks[i].kind == TriviaTokenKind::Semicolon && semiIdx == toks.size()) semiIdx = i;
    ++i;
  }
  if (i >= toks.size() || i <= *ifIdx + 1) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Incomplete Odin `if` statement.")});
  }
  const auto thenClose = findMatchingDelimiter(parsed.tokens, i);
  if (!thenClose.has_value() || *thenClose + 2 >= toks.size() ||
      toks[*thenClose + 1].text(sourceUtf8) != "else" ||
      toks[*thenClose + 2].kind != TriviaTokenKind::LBrace) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Invert `if` requires a braced `else { ... }` branch.")});
  }
  const auto elseClose = findMatchingDelimiter(parsed.tokens, *thenClose + 2);
  if (!elseClose.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed `else` block.")});
  }

  std::string initPrefix;
  std::size_t condStart = *ifIdx + 1;
  if (semiIdx < i) {
    initPrefix = std::string(trimSv(
                     parsed.tokens.spanFromBytes(toks[*ifIdx + 1].span.start, toks[semiIdx].span.end)
                         .slice(sourceUtf8))) +
                 " ";
    condStart = semiIdx + 1;
  }
  if (condStart >= i) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Missing condition after `;` in `if`.")});
  }

  const SyntaxSpan condSpan = parsed.tokens.spanFromBytes(toks[condStart].span.start, toks[i - 1].span.end);
  const SyntaxSpan thenSpan = parsed.tokens.spanFromBytes(toks[i].span.start, toks[*thenClose].span.end);
  const SyntaxSpan elseSpan =
      parsed.tokens.spanFromBytes(toks[*thenClose + 2].span.start, toks[*elseClose].span.end);

  std::string out = "if " + initPrefix + invertOdinCondition(condSpan.slice(sourceUtf8)) + " " +
                    std::string(elseSpan.slice(sourceUtf8)) + " else " +
                    std::string(thenSpan.slice(sourceUtf8));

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

std::expected<PatchSet, RefactorError> planOdinConvertIfSwitch(std::string_view sourceUtf8,
                                                               const DocumentId& documentId,
                                                               const DocumentRevision& revision,
                                                               const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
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

  // Direction A: `if x == A { ... } else if x == B { ... } else { ... }` -> `switch x { case A: ... }`.
  if (ifIdx.has_value()) {
    struct Branch {
      std::string val;
      std::string innerBody;
    };
    std::vector<Branch> branches;
    std::string scrutinee;
    std::string elseInner;
    std::size_t cur = *ifIdx;
    std::size_t endTok = *ifIdx;

    while (cur < toks.size() && toks[cur].text(sourceUtf8) == "if") {
      std::size_t lb = cur + 1;
      while (lb < toks.size() && toks[lb].kind != TriviaTokenKind::LBrace) ++lb;
      if (lb >= toks.size() || lb <= cur + 1) break;
      const auto rb = findMatchingDelimiter(parsed.tokens, lb);
      if (!rb.has_value()) break;

      const std::string_view condSlice =
          parsed.tokens.spanFromBytes(toks[cur + 1].span.start, toks[lb - 1].span.end).slice(sourceUtf8);
      const auto eq = parseOdinEquality(condSlice);
      if (!eq.has_value()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Convert `if`/`else if` to `switch` requires `x == value` branches.")});
      }
      if (scrutinee.empty()) scrutinee = eq->first;
      else if (scrutinee != eq->first) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("All branches must compare the same scrutinee '%1'.")
                .arg(QString::fromStdString(scrutinee))});
      }
      const std::string_view rawBlk =
          parsed.tokens.spanFromBytes(toks[lb].span.start, toks[*rb].span.end).slice(sourceUtf8);
      const std::string_view inner =
          (rawBlk.size() >= 2) ? trimSv(rawBlk.substr(1, rawBlk.size() - 2)) : std::string_view{};
      branches.push_back(Branch{eq->second, std::string(inner)});
      endTok = *rb;

      if (*rb + 2 < toks.size() && toks[*rb + 1].text(sourceUtf8) == "else") {
        if (toks[*rb + 2].text(sourceUtf8) == "if") {
          cur = *rb + 2;
          continue;
        }
        if (toks[*rb + 2].kind == TriviaTokenKind::LBrace) {
          if (const auto eCl = findMatchingDelimiter(parsed.tokens, *rb + 2)) {
            const std::string_view eBlk =
                parsed.tokens.spanFromBytes(toks[*rb + 2].span.start, toks[*eCl].span.end).slice(sourceUtf8);
            elseInner = std::string(eBlk.size() >= 2 ? trimSv(eBlk.substr(1, eBlk.size() - 2)) : std::string_view{});
            endTok = *eCl;
          }
        }
      }
      break;
    }

    const std::string indent = lineIndentAt(sourceUtf8, toks[*ifIdx].span.start);
    const std::string bodyIndent = indent + style.unit();
    std::string out = "switch " + scrutinee + " {" + std::string(eol);
    for (const auto& br : branches) {
      out += indent + "case " + br.val + ":" + std::string(eol);
      out += reindentBlock(br.innerBody, bodyIndent, style, eol) + std::string(eol);
    }
    if (!elseInner.empty()) {
      out += indent + "case:" + std::string(eol);
      out += reindentBlock(elseInner, bodyIndent, style, eol) + std::string(eol);
    }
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

  // Direction B: `switch x { case A: ... case B: ... case: ... }` -> `if`/`else if` chain.
  if (switchIdx.has_value()) {
    std::size_t lb = *switchIdx + 1;
    while (lb < toks.size() && toks[lb].kind != TriviaTokenKind::LBrace) ++lb;
    if (lb >= toks.size() || lb <= *switchIdx + 1) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("Malformed Odin `switch`.")});
    }
    const auto rb = findMatchingDelimiter(parsed.tokens, lb);
    if (!rb.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed `switch` block.")});
    }
    const std::string scrutinee(trimSv(
        parsed.tokens.spanFromBytes(toks[*switchIdx + 1].span.start, toks[lb - 1].span.end)
            .slice(sourceUtf8)));

    struct CaseArm {
      std::string val;  // Empty for default `case:`.
      std::string body;
    };
    std::vector<CaseArm> arms;
    std::size_t cur = lb + 1;
    while (cur < *rb) {
      if (toks[cur].kind == TriviaTokenKind::Identifier && toks[cur].text(sourceUtf8) == "case") {
        std::size_t colon = cur + 1;
        while (colon < *rb && toks[colon].kind != TriviaTokenKind::Colon) ++colon;
        if (colon >= *rb) break;
        const std::string val =
            (colon > cur + 1)
                ? std::string(trimSv(
                      parsed.tokens.spanFromBytes(toks[cur + 1].span.start, toks[colon - 1].span.end)
                          .slice(sourceUtf8)))
                : std::string();
        std::size_t bodyStart = colon + 1;
        std::size_t nextCase = bodyStart;
        while (nextCase < *rb &&
               !(toks[nextCase].kind == TriviaTokenKind::Identifier &&
                 toks[nextCase].text(sourceUtf8) == "case")) {
          if (toks[nextCase].kind == TriviaTokenKind::LBrace) {
            if (const auto cl = findMatchingDelimiter(parsed.tokens, nextCase); cl.has_value() && *cl < *rb) {
              nextCase = *cl + 1;
              continue;
            }
          }
          ++nextCase;
        }
        const std::string body =
            (bodyStart < nextCase)
                ? std::string(trimSv(
                      parsed.tokens.spanFromBytes(toks[bodyStart].span.start, toks[nextCase - 1].span.end)
                          .slice(sourceUtf8)))
                : std::string();
        arms.push_back(CaseArm{val, body});
        cur = nextCase;
      } else {
        ++cur;
      }
    }
    if (arms.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("`switch` has no `case:` arms.")});
    }

    const std::string indent = lineIndentAt(sourceUtf8, toks[*switchIdx].span.start);
    const std::string bodyIndent = indent + style.unit();
    std::string out;
    bool first = true;
    for (const auto& a : arms) {
      if (a.val.empty()) {
        out += " else {" + std::string(eol) + reindentBlock(a.body, bodyIndent, style, eol) +
               std::string(eol) + indent + "}";
      } else {
        out += (first ? "if " : " else if ") + scrutinee + " == " + a.val + " {" + std::string(eol) +
               reindentBlock(a.body, bodyIndent, style, eol) + std::string(eol) + indent + "}";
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
        parsed.tokens.spanFromBytes(toks[*switchIdx].span.start, toks[*rb].span.end),
        std::move(out),
    });
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  return std::unexpected(RefactorError{
      RefactorErrorCode::InvalidSelection,
      QStringLiteral("Place cursor on an `if`/`else if` chain or `switch` statement.")});
}

}  // namespace gridlock::core::refactor::odin
