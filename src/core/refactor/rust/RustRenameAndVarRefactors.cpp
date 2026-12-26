/**
 * @file RustRenameAndVarRefactors.cpp
 * @brief AST-backed Rust Rename (local, lifetime, shorthand struct fields, cross-file),
 *        Extract Variable (single/multi-occurrence), and Extract Constant engines.
 */

#include "RustCoreRefactorsInternal.hpp"

#include <unordered_set>

namespace gridlock::core::refactor::rust {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::rust::detail;

namespace {

[[nodiscard]] bool isShorthandStructFieldToken(const TokenStream& stream,
                                               std::string_view src,
                                               std::size_t idx) noexcept {
  if (idx == 0 || idx + 1 >= stream.tokens.size()) return false;
  const auto prevK = stream.tokens[idx - 1].kind;
  const auto nextK = stream.tokens[idx + 1].kind;
  if (!((prevK == TriviaTokenKind::LBrace || prevK == TriviaTokenKind::Comma) &&
        (nextK == TriviaTokenKind::Comma || nextK == TriviaTokenKind::RBrace))) {
    return false;
  }
  int depth = 0;
  std::size_t openBrace = stream.tokens.size();
  for (std::size_t j = idx; j > 0; --j) {
    const auto k = stream.tokens[j - 1].kind;
    if (k == TriviaTokenKind::RBrace) ++depth;
    else if (k == TriviaTokenKind::LBrace) {
      if (depth == 0) {
        openBrace = j - 1;
        break;
      }
      --depth;
    }
  }
  if (openBrace == 0 || openBrace >= stream.tokens.size()) return false;
  const auto& beforeBrace = stream.tokens[openBrace - 1];
  if (beforeBrace.kind != TriviaTokenKind::Identifier) return false;
  const std::string_view word = beforeBrace.text(src);
  if (isRustKeyword(word) && word != "Self") return false;
  if (openBrace >= 2 && stream.tokens[openBrace - 2].kind == TriviaTokenKind::Identifier) {
    const std::string_view kw = stream.tokens[openBrace - 2].text(src);
    if (kw == "struct" || kw == "enum" || kw == "trait" || kw == "union" || kw == "mod") {
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::string inferPrimitiveLiteralType(std::string_view expr, bool* outAmbiguous) {
  if (outAmbiguous) *outAmbiguous = false;
  const std::string_view s = trimSv(expr);
  if (s == "true" || s == "false") return "bool";
  if (s.starts_with('"') || s.starts_with("r\"") || s.starts_with("r#")) return "&'static str";
  if (s.starts_with("b\"") || s.starts_with("br\"") || s.starts_with("br#")) return "&'static [u8]";
  if (s.starts_with('\'') && s.ends_with('\'') && s.size() >= 3) return "char";
  if (!s.empty() && ((s[0] >= '0' && s[0] <= '9') ||
                     (s[0] == '-' && s.size() > 1 && s[1] >= '0' && s[1] <= '9'))) {
    for (std::string_view suf : {"i8", "i16", "i32", "i64", "i128", "isize",
                                 "u8", "u16", "u32", "u64", "u128", "usize", "f32", "f64"}) {
      if (s.ends_with(suf)) return std::string(suf);
    }
    const bool isHex = s.starts_with("0x") || s.starts_with("0X") || s.starts_with("-0x");
    if (!isHex && (s.find('.') != std::string_view::npos || s.find('e') != std::string_view::npos ||
                   s.find('E') != std::string_view::npos)) {
      return "f64";
    }
    return "i32";
  }
  if (outAmbiguous) *outAmbiguous = true;
  return "_";
}

}  // namespace

std::expected<PatchSet, RefactorError> planRustRename(std::string_view sourceUtf8,
                                                      const DocumentId& documentId,
                                                      const DocumentRevision& revision,
                                                      const SyntaxSpan& selection,
                                                      std::string_view newName) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place the cursor on a Rust identifier or lifetime to rename.")});
  }

  const auto& targetTok = parsed.tokens.tokens[*tokIdxOpt];
  const bool isLifetime = (targetTok.kind == TriviaTokenKind::Lifetime);
  if (!isLifetime && targetTok.kind != TriviaTokenKind::Identifier) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selected token is not a renameable Rust identifier or lifetime.")});
  }

  const std::string oldName(targetTok.text(sourceUtf8));
  if (!isLifetime && isRustKeyword(oldName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Cannot rename Rust keyword '%1'.").arg(QString::fromStdString(oldName))});
  }
  if (isLifetime ? !isValidRustLifetime(newName) : !isValidRustIdentifier(newName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Rust %2.")
            .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())),
                 isLifetime ? QStringLiteral("lifetime") : QStringLiteral("identifier"))});
  }
  if (oldName == newName) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("New name matches the existing symbol name.")});
  }

  PatchSet patch;
  patch.title = QStringLiteral("Rename '%1' to '%2'")
                    .arg(QString::fromStdString(oldName),
                         QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())));
  patch.actionKind = ActionKind::Rename;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  const auto enclosingFn = parsed.enclosingFunctionIndex(targetTok.span.start);

  // Case A: Lifetime rename scoped to the enclosing function or item.
  if (isLifetime) {
    const SyntaxSpan scopeSpan =
        enclosingFn.has_value() ? parsed.functions[*enclosingFn].fullSpan
                                : SyntaxSpan{0, sourceUtf8.size(), 0, 0};
    for (const auto& t : parsed.tokens.tokens) {
      if (t.kind == TriviaTokenKind::Lifetime && scopeSpan.contains(t.span) &&
          t.text(sourceUtf8) == oldName) {
        fe.edits.push_back(SpanEdit{t.span, std::string(newName)});
      }
    }
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  // Case B: Resolve local symbol via ScopeGraph (respecting shadowing and shorthand struct fields).
  std::optional<SymbolId> targetSymId;
  for (const SymbolBinding& sym : parsed.scopeGraph.symbols()) {
    if (sym.nameSpan == targetTok.span) {
      targetSymId = sym.id;
      break;
    }
  }
  if (!targetSymId.has_value()) {
    for (const SymbolReference& ref : parsed.scopeGraph.references()) {
      if (ref.span == targetTok.span && !ref.isMemberField && ref.resolvedSymbol != kInvalidSymbolId) {
        targetSymId = ref.resolvedSymbol;
        break;
      }
    }
  }

  const bool isLocalTarget =
      targetSymId.has_value() &&
      (parsed.scopeGraph.symbol(*targetSymId).kind == SymbolKind::Variable ||
       parsed.scopeGraph.symbol(*targetSymId).kind == SymbolKind::Constant ||
       parsed.scopeGraph.symbol(*targetSymId).kind == SymbolKind::Parameter ||
       parsed.scopeGraph.symbol(*targetSymId).kind == SymbolKind::PatternBinding);

  if (isLocalTarget && enclosingFn.has_value()) {
    const RustFnInfo& fn = parsed.functions[*enclosingFn];
    for (const SymbolBinding& sym : parsed.scopeGraph.symbols()) {
      if (fn.fullSpan.contains(sym.declSpan) && sym.name == newName) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Rename collides with existing binding '%1' in '%2'.")
                .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())),
                     QString::fromStdString(fn.name))});
      }
    }

    const SymbolBinding& targetSym = parsed.scopeGraph.symbol(*targetSymId);
    std::unordered_set<std::uint64_t> editedStarts;
    if (!targetSym.nameSpan.isEmpty()) {
      fe.edits.push_back(SpanEdit{targetSym.nameSpan, std::string(newName)});
      editedStarts.insert(targetSym.nameSpan.start);
    }
    for (const SymbolReference& ref : parsed.scopeGraph.references()) {
      if (ref.isMemberField || ref.resolvedSymbol != *targetSymId) continue;
      if (!editedStarts.insert(ref.span.start).second) continue;
      const auto refTokIdx = findTokenAtSpan(parsed.tokens, ref.span);
      if (refTokIdx.has_value() && isShorthandStructFieldToken(parsed.tokens, sourceUtf8, *refTokIdx)) {
        fe.edits.push_back(SpanEdit{ref.span, oldName + ": " + std::string(newName)});
      } else {
        fe.edits.push_back(SpanEdit{ref.span, std::string(newName)});
      }
    }
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  // Case C: Module-level item (`fn`, `struct`, `enum`, `const`, etc.) or field rename within file.
  for (const auto& item : parsed.items) {
    if (item.name == newName) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Rename collides with existing item '%1'.")
              .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())))});
    }
  }
  const auto& toks = parsed.tokens.tokens;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != oldName) continue;
    const bool isMemberTail = (i > 0 && toks[i - 1].kind == TriviaTokenKind::Dot);
    const bool targetIsField =
        (*tokIdxOpt > 0 && toks[*tokIdxOpt - 1].kind == TriviaTokenKind::Dot);
    if (isMemberTail != targetIsField && !targetIsField) continue;
    if (isShorthandStructFieldToken(parsed.tokens, sourceUtf8, i)) {
      fe.edits.push_back(SpanEdit{toks[i].span, oldName + ": " + std::string(newName)});
    } else {
      fe.edits.push_back(SpanEdit{toks[i].span, std::string(newName)});
    }
  }
  if (fe.edits.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("No renameable occurrences found for '%1'.").arg(QString::fromStdString(oldName))});
  }
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustCrossFileRename(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view newName,
    const std::vector<RustSiblingFile>& siblingFiles) {
  auto base = planRustRename(sourceUtf8, documentId, revision, selection, newName);
  if (!base.has_value()) return base;

  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) return base;
  const std::string oldName(parsed.tokens.tokens[*tokIdxOpt].text(sourceUtf8));

  for (const RustSiblingFile& sib : siblingFiles) {
    const RustParsedFile sibParsed = parseRustFile(sib.sourceUtf8);
    bool importsOld = false;
    for (const auto& u : sibParsed.uses) {
      if (identifierAppearsInText(u.rawPath, oldName)) {
        importsOld = true;
        break;
      }
    }
    if (!importsOld && sib.sourceUtf8.find("::" + oldName) == std::string::npos) continue;

    FileEdit sibEdit;
    sibEdit.kind = FileEditKind::Modify;
    sibEdit.document = sib.document;
    sibEdit.expectedRevision = sib.revision;
    const auto& stoks = sibParsed.tokens.tokens;
    for (std::size_t i = 0; i < stoks.size(); ++i) {
      if (stoks[i].kind != TriviaTokenKind::Identifier || stoks[i].text(sib.sourceUtf8) != oldName) {
        continue;
      }
      if (i > 0 && stoks[i - 1].kind == TriviaTokenKind::Dot) continue;
      sibEdit.edits.push_back(SpanEdit{stoks[i].span, std::string(newName)});
    }
    if (!sibEdit.edits.empty()) {
      base->fileEdits.push_back(std::move(sibEdit));
      base->requiresPreview = true;
    }
  }
  return base;
}

std::expected<PatchSet, RefactorError> planRustExtractVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view variableName,
    bool replaceAllOccurrences,
    bool forceMutable) {
  if (!isValidRustIdentifier(variableName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Rust variable name.")
            .arg(QString::fromUtf8(variableName.data(), static_cast<qsizetype>(variableName.size())))});
  }
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select a Rust expression to extract into a local variable.")});
  }

  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto fnIdxOpt = parsed.enclosingFunctionIndex(trimmed.start);
  if (!fnIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Extract Variable requires a selection inside a Rust function body.")});
  }

  const std::string_view exprText = trimmed.slice(sourceUtf8);
  const TokenStream exprTokens = tokenizeWithTrivia(exprText, SyntaxLexProfile::rust());
  std::vector<std::string> exprTokTexts;
  int p = 0, b = 0, br = 0;
  for (const auto& t : exprTokens.tokens) {
    if (t.kind == TriviaTokenKind::Eof) break;
    if (t.kind == TriviaTokenKind::LParen) ++p;
    else if (t.kind == TriviaTokenKind::RParen) --p;
    else if (t.kind == TriviaTokenKind::LBracket) ++b;
    else if (t.kind == TriviaTokenKind::RBracket) --b;
    else if (t.kind == TriviaTokenKind::LBrace) ++br;
    else if (t.kind == TriviaTokenKind::RBrace) --br;
    else if (t.kind == TriviaTokenKind::Semicolon && p == 0 && b == 0 && br == 0) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("Selection contains a statement terminator; select a single expression.")});
    }
    if (p < 0 || b < 0 || br < 0) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("Selection has unbalanced delimiters.")});
    }
    exprTokTexts.emplace_back(t.text(exprText));
  }
  if (p != 0 || b != 0 || br != 0 || exprTokTexts.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selection must be a balanced non-empty Rust expression.")});
  }

  const RustFnInfo& fn = parsed.functions[*fnIdxOpt];
  std::vector<SyntaxSpan> occurrences;
  if (replaceAllOccurrences) {
    const auto& allToks = parsed.tokens.tokens;
    const std::size_t m = exprTokTexts.size();
    for (std::size_t i = 0; i + m <= allToks.size(); ++i) {
      if (!fn.bodySpan.contains(allToks[i].span)) continue;
      if (allToks[i].span.start < lineStartOffset(sourceUtf8, trimmed.start)) continue;
      bool match = true;
      for (std::size_t k = 0; k < m; ++k) {
        if (allToks[i + k].kind == TriviaTokenKind::Eof ||
            allToks[i + k].text(sourceUtf8) != exprTokTexts[k]) {
          match = false;
          break;
        }
      }
      if (match) {
        const SyntaxSpan cand =
            parsed.tokens.spanFromBytes(allToks[i].span.start, allToks[i + m - 1].span.end);
        if (occurrences.empty() || cand.start >= occurrences.back().end) {
          occurrences.push_back(cand);
        }
        i += m - 1;
      }
    }
  }
  if (occurrences.empty()) occurrences.push_back(trimmed);

  const std::uint64_t insertAt = lineStartOffset(sourceUtf8, occurrences.front().start);
  const std::string indent = lineIndentAt(sourceUtf8, occurrences.front().start);
  const std::string_view eol = detectLineEnding(sourceUtf8);

  std::string decl = indent + (forceMutable ? "let mut " : "let ") + std::string(variableName) +
                     " = " + std::string(exprText) + ";";
  decl.append(eol);

  PatchSet patch;
  patch.title = QStringLiteral("Extract Variable '%1'")
                    .arg(QString::fromUtf8(variableName.data(), static_cast<qsizetype>(variableName.size())));
  patch.actionKind = ActionKind::Extract;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{insertAt, insertAt, 0, 0}, std::move(decl)});
  for (const SyntaxSpan& occ : occurrences) {
    fe.edits.push_back(SpanEdit{occ, std::string(variableName)});
  }
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustExtractConstant(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view constantName) {
  if (!isValidRustIdentifier(constantName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Rust constant identifier.")
            .arg(QString::fromUtf8(constantName.data(), static_cast<qsizetype>(constantName.size())))});
  }
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select a constant Rust expression to extract.")});
  }

  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const std::string_view exprText = trimmed.slice(sourceUtf8);
  bool ambiguous = false;
  const std::string inferredType = inferPrimitiveLiteralType(exprText, &ambiguous);
  const std::uint64_t insertAt = parsed.moduleItemInsertionOffset();
  const std::string_view eol = detectLineEnding(sourceUtf8);

  std::string decl = "const " + std::string(constantName) + ": " + inferredType + " = " +
                     std::string(exprText) + ";";
  decl.append(eol);
  decl.append(eol);

  PatchSet patch;
  patch.title = QStringLiteral("Extract Constant '%1'")
                    .arg(QString::fromUtf8(constantName.data(), static_cast<qsizetype>(constantName.size())));
  patch.actionKind = ActionKind::Extract;
  if (ambiguous) {
    patch.requiresPreview = true;
    patch.warnings.push_back(QStringLiteral(
        "Exact const type could not be inferred offline without rust-analyzer; replace '_' with an explicit type."));
  }
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{insertAt, insertAt, 0, 0}, std::move(decl)});
  fe.edits.push_back(SpanEdit{trimmed, std::string(constantName)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::rust
