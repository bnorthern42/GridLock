/**
 * @file ZigRenameAndVarRefactors.cpp
 * @brief AST-backed Zig Rename (local, payload captures, quoted @"...", block labels,
 *        cross-file `@import` references), Extract `const`/`var`, and Extract Top-Level `const`.
 */

#include "ZigCoreRefactorsInternal.hpp"

#include <unordered_set>

namespace gridlock::core::refactor::zig {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::zig::detail;

std::expected<PatchSet, RefactorError> planZigRename(std::string_view sourceUtf8,
                                                     const DocumentId& documentId,
                                                     const DocumentRevision& revision,
                                                     const SyntaxSpan& selection,
                                                     std::string_view newName) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place the cursor on a Zig identifier or block label to rename.")});
  }

  const auto& targetTok = parsed.tokens.tokens[*tokIdxOpt];
  if (targetTok.kind != TriviaTokenKind::Identifier) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selected token is not a renameable Zig identifier.")});
  }

  const std::string oldName(targetTok.text(sourceUtf8));
  if (isZigKeyword(oldName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Cannot rename Zig keyword '%1'.").arg(QString::fromStdString(oldName))});
  }
  if (!isValidZigIdentifier(newName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Zig identifier.")
            .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())))});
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

  // Case A: Block/loop label (`blk:` + `break :blk` / `continue :blk`).
  for (const auto& lbl : parsed.labels) {
    bool hitLabel = (lbl.declSpan == targetTok.span);
    if (!hitLabel) {
      for (const auto& rs : lbl.refSpans) {
        if (rs == targetTok.span) {
          hitLabel = true;
          break;
        }
      }
    }
    if (hitLabel) {
      for (const auto& other : parsed.labels) {
        if (other.enclosingFnIndex == lbl.enclosingFnIndex && other.name == newName) {
          return std::unexpected(RefactorError{
              RefactorErrorCode::SemanticConflict,
              QStringLiteral("Label rename collides with existing label '%1'.")
                  .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())))});
        }
      }
      if (!lbl.declSpan.isEmpty()) fe.edits.push_back(SpanEdit{lbl.declSpan, std::string(newName)});
      for (const auto& rs : lbl.refSpans) {
        fe.edits.push_back(SpanEdit{rs, std::string(newName)});
      }
      patch.fileEdits.push_back(std::move(fe));
      return patch;
    }
  }

  // Case B: Function-local binding (`const`/`var`/param/payload capture) via `ScopeGraph`.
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
    const ZigFnInfo& fn = parsed.functions[*enclosingFn];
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
      fe.edits.push_back(SpanEdit{ref.span, std::string(newName)});
    }
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  // Case C: Module/container declaration (`fn`, `struct`, `enum`, `const`, `@import` alias) or field.
  for (const auto& d : parsed.decls) {
    if (d.name == newName) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Rename collides with existing declaration '%1'.")
              .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())))});
    }
  }
  const auto& toks = parsed.tokens.tokens;
  const bool targetIsDotField =
      (*tokIdxOpt > 0 && toks[*tokIdxOpt - 1].kind == TriviaTokenKind::Dot);
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != oldName) continue;
    const bool isMemberTail = (i > 0 && toks[i - 1].kind == TriviaTokenKind::Dot);
    if (!targetIsDotField && isMemberTail) continue;
    fe.edits.push_back(SpanEdit{toks[i].span, std::string(newName)});
  }
  if (fe.edits.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("No renameable occurrences found for '%1'.").arg(QString::fromStdString(oldName))});
  }
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigCrossFileRename(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view newName,
    const std::vector<ZigSiblingFile>& siblingFiles) {
  auto base = planZigRename(sourceUtf8, documentId, revision, selection, newName);
  if (!base.has_value()) return base;

  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) return base;
  const std::string oldName(parsed.tokens.tokens[*tokIdxOpt].text(sourceUtf8));

  // Extract stem/filename (e.g. `math.zig`) to match `@import("math.zig")` aliases in siblings.
  const std::string docPath = documentId.filePath.toStdString();
  const std::size_t slash = docPath.rfind('/');
  const std::string fileName = (slash == std::string::npos) ? docPath : docPath.substr(slash + 1);

  for (const ZigSiblingFile& sib : siblingFiles) {
    const ZigParsedFile sibParsed = parseZigFile(sib.sourceUtf8);
    std::unordered_set<std::string> importedAliases;
    for (const auto& imp : sibParsed.imports) {
      if (!fileName.empty() &&
          (imp.targetPath == fileName || imp.targetPath.ends_with("/" + fileName))) {
        importedAliases.insert(imp.alias);
      }
    }
    if (importedAliases.empty()) continue;

    FileEdit sibEdit;
    sibEdit.kind = FileEditKind::Modify;
    sibEdit.document = sib.document;
    sibEdit.expectedRevision = sib.revision;
    const auto& stoks = sibParsed.tokens.tokens;
    for (std::size_t i = 2; i < stoks.size(); ++i) {
      if (stoks[i].kind == TriviaTokenKind::Identifier &&
          stoks[i].text(sib.sourceUtf8) == oldName &&
          stoks[i - 1].kind == TriviaTokenKind::Dot &&
          stoks[i - 2].kind == TriviaTokenKind::Identifier &&
          importedAliases.contains(std::string(stoks[i - 2].text(sib.sourceUtf8)))) {
        sibEdit.edits.push_back(SpanEdit{stoks[i].span, std::string(newName)});
      }
    }
    if (!sibEdit.edits.empty()) {
      base->fileEdits.push_back(std::move(sibEdit));
      base->requiresPreview = true;
    }
  }
  return base;
}

std::expected<PatchSet, RefactorError> planZigExtractVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view variableName,
    bool replaceAllOccurrences,
    bool forceMutable) {
  if (!isValidZigIdentifier(variableName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Zig variable name.")
            .arg(QString::fromUtf8(variableName.data(), static_cast<qsizetype>(variableName.size())))});
  }
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select a Zig expression to extract.")});
  }

  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto fnIdxOpt = parsed.enclosingFunctionIndex(trimmed.start);
  if (!fnIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Extract Constant/Variable requires a selection inside a Zig function body.")});
  }

  const std::string_view exprText = trimmed.slice(sourceUtf8);
  const TokenStream exprTokens = tokenizeWithTrivia(exprText, SyntaxLexProfile::zig());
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
        QStringLiteral("Selection must be a balanced non-empty Zig expression.")});
  }

  const ZigFnInfo& fn = parsed.functions[*fnIdxOpt];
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

  std::string decl = indent + (forceMutable ? "var " : "const ") + std::string(variableName) +
                     " = " + std::string(exprText) + ";";
  decl.append(eol);

  PatchSet patch;
  patch.title = QStringLiteral("Extract %1 '%2'")
                    .arg(forceMutable ? QStringLiteral("Variable (var)")
                                      : QStringLiteral("Constant (const)"),
                         QString::fromUtf8(variableName.data(), static_cast<qsizetype>(variableName.size())));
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

std::expected<PatchSet, RefactorError> planZigExtractConstant(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view constantName) {
  if (!isValidZigIdentifier(constantName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Zig constant name.")
            .arg(QString::fromUtf8(constantName.data(), static_cast<qsizetype>(constantName.size())))});
  }
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select a constant Zig expression to extract to container scope.")});
  }

  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const std::uint64_t insertAt = parsed.containerItemInsertionOffset();
  const std::string_view eol = detectLineEnding(sourceUtf8);

  std::string decl = "const " + std::string(constantName) + " = " +
                     std::string(trimmed.slice(sourceUtf8)) + ";";
  decl.append(eol);
  decl.append(eol);

  PatchSet patch;
  patch.title = QStringLiteral("Extract Top-Level Constant '%1'")
                    .arg(QString::fromUtf8(constantName.data(), static_cast<qsizetype>(constantName.size())));
  patch.actionKind = ActionKind::Extract;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{insertAt, insertAt, 0, 0}, std::move(decl)});
  fe.edits.push_back(SpanEdit{trimmed, std::string(constantName)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::zig
