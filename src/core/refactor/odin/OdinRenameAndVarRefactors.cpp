/**
 * @file OdinRenameAndVarRefactors.cpp
 * @brief AST-backed Odin Rename (locals, proc params + named-arg call labels, package-level),
 *        Extract Variable (`:=`), and Extract Package Constant (`::`).
 */

#include "OdinCoreRefactorsInternal.hpp"

#include <unordered_set>

namespace gridlock::core::refactor::odin {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::odin::detail;

std::expected<PatchSet, RefactorError> planOdinRename(std::string_view sourceUtf8,
                                                      const DocumentId& documentId,
                                                      const DocumentRevision& revision,
                                                      const SyntaxSpan& selection,
                                                      std::string_view newName) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on an Odin identifier to rename.")});
  }
  const auto& targetTok = parsed.tokens.tokens[*tokIdxOpt];
  if (targetTok.kind != TriviaTokenKind::Identifier) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selected token is not a renameable Odin identifier.")});
  }

  const std::string oldName(targetTok.text(sourceUtf8));
  if (isOdinKeyword(oldName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Cannot rename Odin keyword '%1'.").arg(QString::fromStdString(oldName))});
  }
  if (!isValidOdinIdentifier(newName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Odin identifier.")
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

  const auto enclosingProc = parsed.enclosingProcIndex(targetTok.span.start);

  // Case A: Local binding, proc parameter, named return, or `for` range variable via `ScopeGraph`.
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

  if (isLocalTarget && enclosingProc.has_value()) {
    const OdinProcInfo& proc = parsed.procs[*enclosingProc];
    for (const SymbolBinding& sym : parsed.scopeGraph.symbols()) {
      if (proc.fullSpan.contains(sym.declSpan) && sym.name == newName) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Rename collides with existing binding '%1' in '%2'.")
                .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())),
                     QString::fromStdString(proc.name))});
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

    // If renaming a proc parameter, ALSO update named-argument labels `proc(old = val)`!
    bool isProcParam = false;
    for (const auto& p : proc.params) {
      if (p.nameSpan == targetSym.nameSpan) {
        isProcParam = true;
        break;
      }
    }
    if (isProcParam) {
      std::vector<SpanEdit> namedEdits;
      collectNamedArgLabelEdits(parsed, sourceUtf8, proc.name, oldName, newName, namedEdits);
      for (auto& ne : namedEdits) {
        if (editedStarts.insert(ne.span.start).second) fe.edits.push_back(std::move(ne));
      }
    }

    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  // Case B: Package-level declaration (`proc`, `struct`, `enum`, constant, import alias) or field.
  for (const auto& d : parsed.decls) {
    if (d.name == newName) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Rename collides with existing declaration '%1'.")
              .arg(QString::fromUtf8(newName.data(), static_cast<qsizetype>(newName.size())))});
    }
  }
  const auto& toks = parsed.tokens.tokens;
  const bool targetIsMember = (*tokIdxOpt > 0 && toks[*tokIdxOpt - 1].kind == TriviaTokenKind::Dot);
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != oldName) continue;
    const bool isMember = (i > 0 && toks[i - 1].kind == TriviaTokenKind::Dot);
    if (!targetIsMember && isMember) continue;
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

std::expected<PatchSet, RefactorError> planOdinPackageRename(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view newName,
    const std::vector<OdinSiblingFile>& siblingFiles) {
  auto base = planOdinRename(sourceUtf8, documentId, revision, selection, newName);
  if (!base.has_value()) return base;

  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) return base;
  const std::string oldName(parsed.tokens.tokens[*tokIdxOpt].text(sourceUtf8));

  // Determine whether target is a proc parameter (for cross-file named-arg labels) or package decl.
  std::optional<std::string> paramOwnerProc;
  if (const auto procIdx = parsed.enclosingProcIndex(parsed.tokens.tokens[*tokIdxOpt].span.start)) {
    for (const auto& p : parsed.procs[*procIdx].params) {
      if (p.nameSpan == parsed.tokens.tokens[*tokIdxOpt].span) {
        paramOwnerProc = parsed.procs[*procIdx].name;
        break;
      }
    }
  }

  for (const OdinSiblingFile& sib : siblingFiles) {
    const OdinParsedFile sibParsed = parseOdinFile(sib.sourceUtf8);
    if (sibParsed.packageName != parsed.packageName) continue;

    FileEdit sibEdit;
    sibEdit.kind = FileEditKind::Modify;
    sibEdit.document = sib.document;
    sibEdit.expectedRevision = sib.revision;
    if (paramOwnerProc.has_value()) {
      collectNamedArgLabelEdits(sibParsed, sib.sourceUtf8, *paramOwnerProc, oldName, newName,
                                sibEdit.edits);
    } else {
      const auto& stoks = sibParsed.tokens.tokens;
      for (std::size_t i = 0; i < stoks.size(); ++i) {
        if (stoks[i].kind != TriviaTokenKind::Identifier || stoks[i].text(sib.sourceUtf8) != oldName) {
          continue;
        }
        if (i > 0 && stoks[i - 1].kind == TriviaTokenKind::Dot) continue;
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

std::expected<PatchSet, RefactorError> planOdinExtractVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view variableName,
    bool replaceAllOccurrences) {
  if (!isValidOdinIdentifier(variableName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Odin variable name.")
            .arg(QString::fromUtf8(variableName.data(), static_cast<qsizetype>(variableName.size())))});
  }
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select an Odin expression to extract into a local variable.")});
  }

  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto procIdxOpt = parsed.enclosingProcIndex(trimmed.start);
  if (!procIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Extract Variable requires a selection inside an Odin procedure body.")});
  }

  const std::string_view exprText = trimmed.slice(sourceUtf8);
  const TokenStream exprTokens = tokenizeWithTrivia(exprText, SyntaxLexProfile::odin());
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
          QStringLiteral("Selection contains a statement separator; select a single expression.")});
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
        QStringLiteral("Selection must be a balanced non-empty Odin expression.")});
  }

  const OdinProcInfo& proc = parsed.procs[*procIdxOpt];
  std::vector<SyntaxSpan> occurrences;
  if (replaceAllOccurrences) {
    const auto& allToks = parsed.tokens.tokens;
    const std::size_t m = exprTokTexts.size();
    for (std::size_t i = 0; i + m <= allToks.size(); ++i) {
      if (!proc.bodySpan.contains(allToks[i].span)) continue;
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

  // Idiomatic Odin: NO trailing semicolon!
  std::string decl = indent + std::string(variableName) + " := " + std::string(exprText);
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

std::expected<PatchSet, RefactorError> planOdinExtractConstant(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view constantName) {
  if (!isValidOdinIdentifier(constantName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Odin constant identifier.")
            .arg(QString::fromUtf8(constantName.data(), static_cast<qsizetype>(constantName.size())))});
  }
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select a constant Odin expression to extract.")});
  }

  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const std::uint64_t insertAt = parsed.packageItemInsertionOffset();
  const std::string_view eol = detectLineEnding(sourceUtf8);

  std::string decl = std::string(constantName) + " :: " + std::string(trimmed.slice(sourceUtf8));
  decl.append(eol);
  decl.append(eol);

  PatchSet patch;
  patch.title = QStringLiteral("Extract Package Constant '%1'")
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

}  // namespace gridlock::core::refactor::odin
