/**
 * @file RustControlFlowAndIdioms.cpp
 * @brief AST-backed Rust control-flow & idiom rewrites: `invert if`, bidirectional
 *        `if let` <-> `match`, `match` arm block toggle, fill struct fields, wrap/unwrap,
 *        `let x = match ...` -> `let ... else`, `.unwrap()` -> `?`, and explicit `return` toggle.
 */

#include "RustStructuralRefactors.hpp"

#include "../ast/CodeFormatHelpers.hpp"

#include <unordered_set>

namespace gridlock::core::refactor::rust {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] std::string_view trimSv(std::string_view s) noexcept {
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

[[nodiscard]] std::string lineIndentAt(std::string_view src, std::uint64_t off) {
  std::uint64_t ls = (off <= src.size()) ? off : src.size();
  while (ls > 0 && src[ls - 1] != '\n') --ls;
  std::uint64_t p = ls;
  while (p < src.size() && (src[p] == ' ' || src[p] == '\t')) ++p;
  return std::string(src.substr(ls, p - ls));
}

[[nodiscard]] std::string invertRustCondition(std::string_view cond) {
  const std::string_view s = trimSv(cond);
  if (s.starts_with('!') && !s.starts_with("!=")) {
    const std::string_view inner = trimSv(s.substr(1));
    if (inner.size() >= 2 && inner.front() == '(' && inner.back() == ')') {
      return std::string(trimSv(inner.substr(1, inner.size() - 2)));
    }
    return std::string(inner);
  }

  const TokenStream ts = tokenizeWithTrivia(s, SyntaxLexProfile::rust());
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
      if (op == "&&" || op == "||") {
        logicIdx = i;
        break;
      }
      if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=") {
        cmpIdx = i;
      }
    }
  }

  if (logicIdx.has_value()) {
    const auto& t = ts.tokens[*logicIdx];
    const std::string_view op = t.text(s);
    const std::string lhs = invertRustCondition(s.substr(0, static_cast<std::size_t>(t.span.start)));
    const std::string rhs = invertRustCondition(s.substr(static_cast<std::size_t>(t.span.end)));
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

  return parenthesizeExpression(s, ExprPrecedence::LogicalOr, ExprPrecedence::Unary,
                                ParentSlot::UnaryOperand)
      .insert(0, 1, '!');
}

struct ParsedMatchArm {
  std::string pat;
  std::string body;
};

[[nodiscard]] std::vector<ParsedMatchArm> parseMatchArms(const TokenStream& ts,
                                                         std::string_view src,
                                                         std::size_t openBrace,
                                                         std::size_t closeBrace) {
  std::vector<ParsedMatchArm> arms;
  const auto& toks = ts.tokens;
  std::size_t cur = openBrace + 1;
  while (cur < closeBrace) {
    std::size_t arrow = cur;
    while (arrow < closeBrace && toks[arrow].kind != TriviaTokenKind::FatArrow) ++arrow;
    if (arrow >= closeBrace || arrow == cur) break;
    const std::string pat(
        trimSv(ts.spanFromBytes(toks[cur].span.start, toks[arrow - 1].span.end).slice(src)));
    std::size_t bodyEnd = arrow + 1;
    if (bodyEnd < closeBrace && toks[bodyEnd].kind == TriviaTokenKind::LBrace) {
      if (const auto cl = findMatchingDelimiter(ts, bodyEnd); cl.has_value() && *cl < closeBrace) {
        bodyEnd = *cl + 1;
      } else {
        ++bodyEnd;
      }
    } else {
      while (bodyEnd < closeBrace && toks[bodyEnd].kind != TriviaTokenKind::Comma) {
        if (toks[bodyEnd].kind == TriviaTokenKind::LBrace ||
            toks[bodyEnd].kind == TriviaTokenKind::LParen ||
            toks[bodyEnd].kind == TriviaTokenKind::LBracket) {
          if (const auto cl = findMatchingDelimiter(ts, bodyEnd); cl.has_value() && *cl < closeBrace) {
            bodyEnd = *cl + 1;
            continue;
          }
        }
        ++bodyEnd;
      }
    }
    const std::string body(trimSv(
        ts.spanFromBytes(toks[arrow + 1].span.start,
                         toks[bodyEnd > arrow + 1 ? bodyEnd - 1 : arrow + 1].span.end)
            .slice(src)));
    arms.push_back(ParsedMatchArm{pat, body});
    cur = (bodyEnd < closeBrace && toks[bodyEnd].kind == TriviaTokenKind::Comma) ? (bodyEnd + 1)
                                                                                 : bodyEnd;
  }
  return arms;
}

}  // namespace

std::expected<PatchSet, RefactorError> planRustInvertIf(std::string_view sourceUtf8,
                                                        const DocumentId& documentId,
                                                        const DocumentRevision& revision,
                                                        const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> ifIdx;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind == TriviaTokenKind::Identifier && toks[i].text(sourceUtf8) == "if") {
      if (toks[i].span.start <= selection.start && selection.start <= toks[i].span.end + 48) {
        ifIdx = i;
        break;
      }
    }
  }
  if (!ifIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on an `if ... { ... } else { ... }` expression to invert.")});
  }
  std::size_t i = *ifIdx + 1;
  if (i < toks.size() && toks[i].kind == TriviaTokenKind::Identifier && toks[i].text(sourceUtf8) == "let") {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Cannot invert `if let`; use Convert `if let` <-> `match` instead.")});
  }
  const std::size_t condStart = i;
  while (i < toks.size() && toks[i].kind != TriviaTokenKind::LBrace) ++i;
  if (i >= toks.size() || i <= condStart) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Incomplete `if` expression.")});
  }
  const auto thenClose = findMatchingDelimiter(parsed.tokens, i);
  if (!thenClose.has_value() || *thenClose + 2 >= toks.size() ||
      toks[*thenClose + 1].text(sourceUtf8) != "else" ||
      toks[*thenClose + 2].kind != TriviaTokenKind::LBrace) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Invert `if` requires an `else { ... }` branch.")});
  }
  const auto elseClose = findMatchingDelimiter(parsed.tokens, *thenClose + 2);
  if (!elseClose.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed `else` block.")});
  }

  const SyntaxSpan condSpan = parsed.tokens.spanFromBytes(toks[condStart].span.start, toks[i - 1].span.end);
  const SyntaxSpan thenSpan = parsed.tokens.spanFromBytes(toks[i].span.start, toks[*thenClose].span.end);
  const SyntaxSpan elseSpan =
      parsed.tokens.spanFromBytes(toks[*thenClose + 2].span.start, toks[*elseClose].span.end);

  const std::string inverted = invertRustCondition(condSpan.slice(sourceUtf8));
  std::string replacement = "if " + inverted + " " + std::string(elseSpan.slice(sourceUtf8)) +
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
      std::move(replacement),
  });
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustConvertIfLetMatch(std::string_view sourceUtf8,
                                                                 const DocumentId& documentId,
                                                                 const DocumentRevision& revision,
                                                                 const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> ifIdx;
  std::optional<std::size_t> matchIdx;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (i + 1 < toks.size() && toks[i].kind == TriviaTokenKind::Identifier &&
        toks[i].text(sourceUtf8) == "if" && toks[i + 1].kind == TriviaTokenKind::Identifier &&
        toks[i + 1].text(sourceUtf8) == "let" && toks[i].span.start <= selection.start &&
        selection.start <= toks[i + 1].span.end + 32) {
      ifIdx = i;
      break;
    }
    if (toks[i].kind == TriviaTokenKind::Identifier && toks[i].text(sourceUtf8) == "match" &&
        toks[i].span.start <= selection.start && selection.start <= toks[i].span.end + 32) {
      matchIdx = i;
    }
  }

  // Direction A: `if let Pat = scrut { then } [else { elseBody }]` -> `match scrut { ... }`.
  if (ifIdx.has_value()) {
    std::size_t i = *ifIdx + 2;
    const std::size_t patStart = i;
    std::size_t eqIdx = toks.size();
    while (i < toks.size() && toks[i].kind != TriviaTokenKind::LBrace) {
      if (toks[i].kind == TriviaTokenKind::Operator && toks[i].text(sourceUtf8) == "=" &&
          eqIdx == toks.size()) {
        eqIdx = i;
      }
      ++i;
    }
    if (eqIdx >= i || i >= toks.size()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("Malformed `if let` syntax.")});
    }
    const auto thenClose = findMatchingDelimiter(parsed.tokens, i);
    if (!thenClose.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed `if let` block.")});
    }
    std::size_t endTok = *thenClose;
    std::string elseBody = "{}";
    if (*thenClose + 2 < toks.size() && toks[*thenClose + 1].text(sourceUtf8) == "else" &&
        toks[*thenClose + 2].kind == TriviaTokenKind::LBrace) {
      if (const auto elseCl = findMatchingDelimiter(parsed.tokens, *thenClose + 2)) {
        elseBody = std::string(
            parsed.tokens.spanFromBytes(toks[*thenClose + 2].span.start, toks[*elseCl].span.end)
                .slice(sourceUtf8));
        endTok = *elseCl;
      }
    }

    const std::string pat(
        trimSv(parsed.tokens.spanFromBytes(toks[patStart].span.start, toks[eqIdx - 1].span.end)
                   .slice(sourceUtf8)));
    const std::string scrut(
        trimSv(parsed.tokens.spanFromBytes(toks[eqIdx + 1].span.start, toks[i - 1].span.end)
                   .slice(sourceUtf8)));
    const std::string thenBody(
        parsed.tokens.spanFromBytes(toks[i].span.start, toks[*thenClose].span.end).slice(sourceUtf8));

    const std::string indent = lineIndentAt(sourceUtf8, toks[*ifIdx].span.start);
    const std::string armIndent = indent + detectIndentation(sourceUtf8).unit();
    const std::string_view eol = detectLineEnding(sourceUtf8);

    std::string out = "match " + scrut + " {";
    out.append(eol);
    out += armIndent + pat + " => " + thenBody;
    out.append(eol);
    out += armIndent + "_ => " + elseBody;
    out.append(eol);
    out += indent + "}";

    PatchSet patch;
    patch.title = QStringLiteral("Convert `if let` to `match`");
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

  // Direction B: two-arm `match scrut { Pat => then, _ | None => else }` -> `if let Pat = scrut { ... }`.
  if (matchIdx.has_value()) {
    std::size_t lb = *matchIdx + 1;
    while (lb < toks.size() && toks[lb].kind != TriviaTokenKind::LBrace) ++lb;
    if (lb >= toks.size() || lb <= *matchIdx + 1) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("Malformed `match` expression.")});
    }
    const auto rb = findMatchingDelimiter(parsed.tokens, lb);
    if (!rb.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed `match` block.")});
    }
    const std::string scrut(trimSv(
        parsed.tokens.spanFromBytes(toks[*matchIdx + 1].span.start, toks[lb - 1].span.end)
            .slice(sourceUtf8)));
    const auto arms = parseMatchArms(parsed.tokens, sourceUtf8, lb, *rb);
    if (arms.size() != 2 || (arms[1].pat != "_" && arms[1].pat != "None")) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Convert `match` to `if let` requires two arms with `_` or `None` fallback.")});
    }
    auto ensureBlock = [](const std::string& b) -> std::string {
      const std::string_view t = trimSv(b);
      if (t.starts_with('{') && t.ends_with('}')) return std::string(t);
      return "{ " + std::string(t) + " }";
    };
    const std::string thenBlk = ensureBlock(arms[0].body);
    const std::string_view elseTrim = trimSv(arms[1].body);
    std::string out = "if let " + arms[0].pat + " = " + scrut + " " + thenBlk;
    if (elseTrim != "{}" && elseTrim != "()") {
      out += " else " + ensureBlock(arms[1].body);
    }

    PatchSet patch;
    patch.title = QStringLiteral("Convert `match` to `if let`");
    patch.actionKind = ActionKind::Convert;
    FileEdit fe;
    fe.kind = FileEditKind::Modify;
    fe.document = documentId;
    fe.expectedRevision = revision;
    fe.edits.push_back(SpanEdit{
        parsed.tokens.spanFromBytes(toks[*matchIdx].span.start, toks[*rb].span.end),
        std::move(out),
    });
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  return std::unexpected(RefactorError{
      RefactorErrorCode::InvalidSelection,
      QStringLiteral("Place cursor on an `if let` or two-arm `match` expression.")});
}

std::expected<PatchSet, RefactorError> planRustToggleMatchArmBlock(std::string_view sourceUtf8,
                                                                   const DocumentId& documentId,
                                                                   const DocumentRevision& revision,
                                                                   const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> arrowIdx;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind == TriviaTokenKind::FatArrow &&
        toks[i].span.start <= selection.end + 48 && toks[i].span.end + 48 >= selection.start) {
      arrowIdx = i;
      break;
    }
  }
  if (!arrowIdx.has_value() || *arrowIdx + 1 >= toks.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a `match` arm (`Pat => expr`) to toggle block braces.")});
  }
  const std::size_t bodyStart = *arrowIdx + 1;
  PatchSet patch;
  patch.title = QStringLiteral("Toggle `match` Arm Block");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  if (toks[bodyStart].kind == TriviaTokenKind::LBrace) {
    const auto cl = findMatchingDelimiter(parsed.tokens, bodyStart);
    if (!cl.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed match arm block.")});
    }
    const std::string_view inner =
        (*cl > bodyStart + 1)
            ? trimSv(parsed.tokens
                         .spanFromBytes(toks[bodyStart + 1].span.start, toks[*cl - 1].span.end)
                         .slice(sourceUtf8))
            : std::string_view{};
    if (inner.find(';') != std::string_view::npos) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot collapse multi-statement match arm block into a single expression.")});
    }
    fe.edits.push_back(SpanEdit{
        parsed.tokens.spanFromBytes(toks[bodyStart].span.start, toks[*cl].span.end),
        std::string(inner) + ",",
    });
  } else {
    std::size_t endIdx = bodyStart;
    while (endIdx < toks.size() && toks[endIdx].kind != TriviaTokenKind::Comma &&
           toks[endIdx].kind != TriviaTokenKind::RBrace) {
      if (toks[endIdx].kind == TriviaTokenKind::LParen ||
          toks[endIdx].kind == TriviaTokenKind::LBracket) {
        if (const auto cl = findMatchingDelimiter(parsed.tokens, endIdx)) {
          endIdx = *cl + 1;
          continue;
        }
      }
      ++endIdx;
    }
    const std::size_t replEnd = (endIdx < toks.size() && toks[endIdx].kind == TriviaTokenKind::Comma)
                                    ? endIdx
                                    : (endIdx > bodyStart ? endIdx - 1 : bodyStart);
    const std::string_view expr =
        trimSv(parsed.tokens
                   .spanFromBytes(toks[bodyStart].span.start,
                                  toks[endIdx > bodyStart ? endIdx - 1 : bodyStart].span.end)
                   .slice(sourceUtf8));
    fe.edits.push_back(SpanEdit{
        parsed.tokens.spanFromBytes(toks[bodyStart].span.start, toks[replEnd].span.end),
        "{ " + std::string(expr) + " }",
    });
  }
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustFillStructFields(std::string_view sourceUtf8,
                                                                const DocumentId& documentId,
                                                                const DocumentRevision& revision,
                                                                const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> nameTok;
  for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
    if (toks[i].kind == TriviaTokenKind::Identifier && toks[i + 1].kind == TriviaTokenKind::LBrace &&
        toks[i].span.start <= selection.end && toks[i + 1].span.end >= selection.start) {
      nameTok = i;
      break;
    }
  }
  if (!nameTok.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Rust struct literal (`MyStruct { ... }`).")});
  }
  const std::string structName(toks[*nameTok].text(sourceUtf8));
  const RustStructInfo* def = nullptr;
  for (const auto& s : parsed.structs) {
    if (s.name == structName) {
      def = &s;
      break;
    }
  }
  if (!def || def->fields.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Struct '%1' definition with named fields was not found in this file.")
            .arg(QString::fromStdString(structName))});
  }
  const auto closeBrace = findMatchingDelimiter(parsed.tokens, *nameTok + 1);
  if (!closeBrace.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed struct literal.")});
  }

  std::unordered_set<std::string> presentFields;
  for (std::size_t i = *nameTok + 2; i < *closeBrace; ++i) {
    if (toks[i].kind == TriviaTokenKind::Identifier &&
        ((i + 1 < *closeBrace && toks[i + 1].kind == TriviaTokenKind::Colon) ||
         (i + 1 <= *closeBrace && (toks[i + 1].kind == TriviaTokenKind::Comma ||
                                   toks[i + 1].kind == TriviaTokenKind::RBrace)))) {
      presentFields.emplace(toks[i].text(sourceUtf8));
    }
  }

  std::vector<std::string> missing;
  for (const auto& f : def->fields) {
    if (!presentFields.contains(f.name)) missing.push_back(f.name + ": todo!()");
  }
  if (missing.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("All fields of '%1' are already initialized.")
            .arg(QString::fromStdString(structName))});
  }

  std::string insertText;
  const bool hadExisting = (*closeBrace > *nameTok + 2);
  const bool endsComma = (hadExisting && toks[*closeBrace - 1].kind == TriviaTokenKind::Comma);
  if (hadExisting && !endsComma) insertText += ", ";
  else if (hadExisting) insertText += " ";
  for (std::size_t i = 0; i < missing.size(); ++i) {
    if (i > 0) insertText += ", ";
    insertText += missing[i];
  }
  const std::uint64_t insertPos =
      hadExisting ? toks[*closeBrace - 1].span.end : toks[*closeBrace].span.start;

  PatchSet patch;
  patch.title = QStringLiteral("Fill Missing Fields of '%1'").arg(QString::fromStdString(structName));
  patch.actionKind = ActionKind::Generate;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{insertPos, insertPos, 0, 0}, std::move(insertText)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustWrapSelection(std::string_view sourceUtf8,
                                                             const DocumentId& documentId,
                                                             const DocumentRevision& revision,
                                                             const SyntaxSpan& selection,
                                                             std::string_view wrapperKind) {
  if (selection.isEmpty() || !selection.isValid() || selection.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Select Rust code to wrap.")});
  }
  const std::string_view inner = trimSv(selection.slice(sourceUtf8));
  const std::string indent = lineIndentAt(sourceUtf8, selection.start);
  const IndentationStyle style = detectIndentation(sourceUtf8);
  const std::string_view eol = detectLineEnding(sourceUtf8);
  std::string wrapped;

  if (wrapperKind == "Some" || wrapperKind == "Ok" || wrapperKind == "Err") {
    wrapped = std::string(wrapperKind) + "(" + std::string(inner) + ")";
  } else if (wrapperKind == "if") {
    wrapped = "if cond {" + std::string(eol) +
              reindentBlock(inner, indent + style.unit(), style, eol) + std::string(eol) + indent + "}";
  } else if (wrapperKind == "loop") {
    wrapped = "loop {" + std::string(eol) +
              reindentBlock(inner, indent + style.unit(), style, eol) + std::string(eol) + indent + "}";
  } else if (wrapperKind == "unsafe") {
    wrapped = "unsafe {" + std::string(eol) +
              reindentBlock(inner, indent + style.unit(), style, eol) + std::string(eol) + indent + "}";
  } else if (wrapperKind == "match") {
    wrapped = "match " + std::string(inner) + " {" + std::string(eol) +
              indent + style.unit() + "_ => todo!()," + std::string(eol) + indent + "}";
  } else {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("Unsupported Rust wrapper '%1'.")
            .arg(QString::fromUtf8(wrapperKind.data(), static_cast<qsizetype>(wrapperKind.size())))});
  }

  PatchSet patch;
  patch.title = QStringLiteral("Wrap Selection in `%1`")
                    .arg(QString::fromUtf8(wrapperKind.data(), static_cast<qsizetype>(wrapperKind.size())));
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{selection, std::move(wrapped)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustUnwrapSelection(std::string_view sourceUtf8,
                                                               const DocumentId& documentId,
                                                               const DocumentRevision& revision,
                                                               const SyntaxSpan& selection) {
  if (selection.isEmpty() || !selection.isValid() || selection.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Select a wrapper expression to unwrap.")});
  }
  const std::string_view s = trimSv(selection.slice(sourceUtf8));
  std::string_view inner;
  for (std::string_view pfx : {"Some(", "Ok(", "Err("}) {
    if (s.starts_with(pfx) && s.ends_with(')')) {
      inner = trimSv(s.substr(pfx.size(), s.size() - pfx.size() - 1));
      break;
    }
  }
  if (inner.empty() && s.starts_with('{') && s.ends_with('}')) {
    inner = trimSv(s.substr(1, s.size() - 2));
  }
  if (inner.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selection is not a supported `Some(...)`, `Ok(...)`, `Err(...)`, or `{ ... }` wrapper.")});
  }

  PatchSet patch;
  patch.title = QStringLiteral("Unwrap Expression");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{selection, std::string(inner)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustConvertMatchToLetElse(std::string_view sourceUtf8,
                                                                     const DocumentId& documentId,
                                                                     const DocumentRevision& revision,
                                                                     const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const RustLetInfo* targetLet = nullptr;
  for (const auto& lt : parsed.lets) {
    if (lt.stmtSpan.contains(selection.start) || selection.contains(lt.nameSpan)) {
      targetLet = &lt;
      break;
    }
  }
  if (!targetLet || targetLet->initSpan.isEmpty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on `let x = match expr { Some(v) => v, None => ... };`.")});
  }
  const std::string_view initTxt = trimSv(targetLet->initSpan.slice(sourceUtf8));
  if (!initTxt.starts_with("match ")) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("`let` initializer is not a `match` expression.")});
  }
  const TokenStream ts = tokenizeWithTrivia(initTxt, SyntaxLexProfile::rust());
  const auto& toks = ts.tokens;
  std::size_t lb = 1;
  while (lb < toks.size() && toks[lb].kind != TriviaTokenKind::LBrace) ++lb;
  if (lb >= toks.size() || lb <= 1) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Malformed `match` expression.")});
  }
  const auto rb = findMatchingDelimiter(ts, lb);
  if (!rb.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed `match` block.")});
  }

  const std::string scrut(
      trimSv(ts.spanFromBytes(toks[1].span.start, toks[lb - 1].span.end).slice(initTxt)));
  const auto arms = parseMatchArms(ts, initTxt, lb, *rb);
  if (arms.size() != 2) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Convert to `let ... else` requires a two-arm match expression.")});
  }

  std::string letPat = arms[0].pat;
  if (const std::size_t lp = letPat.find('('); lp != std::string::npos && letPat.ends_with(')')) {
    letPat = letPat.substr(0, lp + 1) + (targetLet->isMut ? "mut " : "") + targetLet->name + ")";
  }
  std::string elseBody = arms[1].body;
  if (!elseBody.ends_with(';') && !elseBody.ends_with('}')) elseBody += ";";

  const std::string out = "let " + letPat + " = " + scrut + " else { " + elseBody + " };";
  PatchSet patch;
  patch.title = QStringLiteral("Convert `match` to `let ... else`");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{targetLet->stmtSpan, out});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustUnwrapToQuestionMark(std::string_view sourceUtf8,
                                                                    const DocumentId& documentId,
                                                                    const DocumentRevision& revision,
                                                                    const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto fnIdx = parsed.enclosingFunctionIndex(selection.start);
  if (!fnIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on `.unwrap()` inside a function returning Result/Option.")});
  }
  const std::string_view retTy = trimSv(parsed.functions[*fnIdx].returnTypeSpan.slice(sourceUtf8));
  if (retTy.find("Result") == std::string_view::npos &&
      retTy.find("Option") == std::string_view::npos) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Enclosing function '%1' does not return Result or Option.")
            .arg(QString::fromStdString(parsed.functions[*fnIdx].name))});
  }

  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> dotIdx;
  for (std::size_t i = 0; i + 3 < toks.size(); ++i) {
    if (toks[i].kind == TriviaTokenKind::Dot &&
        toks[i + 1].kind == TriviaTokenKind::Identifier && toks[i + 1].text(sourceUtf8) == "unwrap" &&
        toks[i + 2].kind == TriviaTokenKind::LParen && toks[i + 3].kind == TriviaTokenKind::RParen) {
      const SyntaxSpan callSpan =
          parsed.tokens.spanFromBytes(toks[i].span.start, toks[i + 3].span.end);
      if (callSpan.overlaps(selection) || callSpan.contains(selection.start)) {
        dotIdx = i;
        break;
      }
    }
  }
  if (!dotIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("No `.unwrap()` call found at selection.")});
  }

  PatchSet patch;
  patch.title = QStringLiteral("Convert `.unwrap()` to `?`");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{
      parsed.tokens.spanFromBytes(toks[*dotIdx].span.start, toks[*dotIdx + 3].span.end),
      "?",
  });
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustToggleExplicitReturn(std::string_view sourceUtf8,
                                                                    const DocumentId& documentId,
                                                                    const DocumentRevision& revision,
                                                                    const SyntaxSpan& selection) {
  if (selection.isEmpty() || !selection.isValid() || selection.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select a tail expression or `return expr;` statement to toggle.")});
  }
  const std::string_view s = trimSv(selection.slice(sourceUtf8));
  std::string replacement;
  if (s.starts_with("return ")) {
    std::string_view body = trimSv(s.substr(7));
    if (body.ends_with(';')) body.remove_suffix(1);
    replacement = std::string(trimSv(body));
  } else {
    std::string_view body = s;
    if (body.ends_with(';')) body.remove_suffix(1);
    replacement = "return " + std::string(trimSv(body)) + ";";
  }

  PatchSet patch;
  patch.title = QStringLiteral("Toggle Explicit `return`");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{selection, std::move(replacement)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::rust
