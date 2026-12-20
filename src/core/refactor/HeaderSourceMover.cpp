/**
 * @file HeaderSourceMover.cpp
 * @brief Implementation of C/C++ header/source definition movement with synchronized signatures.
 */

#include "HeaderSourceMover.hpp"
#include "ExtractRefactorSyntax.hpp"
#include "HeaderSourceSyntax.hpp"
#include "RefactorValidator.hpp"

#include <QByteArray>
#include <QStringList>

#include <algorithm>
#include <vector>

namespace gridlock::core::refactor {

namespace {

using namespace extract_detail;
using namespace header_source_detail;

QByteArray reindentBlock(QByteArrayView rawBlock,
                         const QByteArray& oldBaseIndent,
                         const QByteArray& newBaseIndent,
                         const QByteArray& targetEol) {
  QByteArray normalized(rawBlock.data(), rawBlock.size());
  normalized.replace("\r\n", "\n");
  const QList<QByteArray> lines = normalized.split('\n');
  QByteArray out;
  for (qsizetype i = 0; i < lines.size(); ++i) {
    QByteArray line = lines[i];
    if (i == 0) {
      out += line;
    } else {
      out += targetEol;
      if (line.trimmed().isEmpty()) {
        // Keep blank lines whitespace-free.
      } else {
        if (!oldBaseIndent.isEmpty() && line.startsWith(oldBaseIndent)) {
          line = line.mid(oldBaseIndent.size());
        }
        out += newBaseIndent + line;
      }
    }
  }
  return out;
}

QByteArray buildReturnTypePrefix(const std::vector<Token>& toks,
                                 size_t stmtStart,
                                 size_t nameStart) {
  QStringList parts;
  int bracket = 0;
  for (size_t k = stmtStart; k < nameStart; ++k) {
    if (isNonCode(toks[k])) continue;
    if (toks[k].kind == TokKind::Symbol && toks[k].text == QLatin1String("[")) {
      ++bracket;
      continue;
    }
    if (toks[k].kind == TokKind::Symbol && toks[k].text == QLatin1String("]") && bracket > 0) {
      --bracket;
      continue;
    }
    if (bracket > 0) continue;
    if (toks[k].kind == TokKind::Ident && isDeclOnlyLeadingSpec(toks[k].text)) continue;
    parts.append(toks[k].text);
  }
  if (parts.isEmpty()) return {};
  QString joined = parts.join(QLatin1Char(' '));
  joined.replace(QStringLiteral(" :: "), QStringLiteral("::"));
  joined.replace(QStringLiteral(" < "), QStringLiteral("<"));
  joined.replace(QStringLiteral(" <"), QStringLiteral("<"));
  joined.replace(QStringLiteral("< "), QStringLiteral("<"));
  joined.replace(QStringLiteral(" >"), QStringLiteral(">"));
  joined.replace(QStringLiteral(" *"), QStringLiteral("*"));
  joined.replace(QStringLiteral(" &"), QStringLiteral("&"));
  return joined.trimmed().toUtf8() + ' ';
}

QByteArray buildTrailingQualifiers(const std::vector<Token>& toks,
                                   size_t closeParen,
                                   size_t declEnd) {
  QStringList parts;
  int paren = 0;
  for (size_t k = closeParen + 1; k < declEnd; ++k) {
    if (isNonCode(toks[k])) continue;
    if (toks[k].kind == TokKind::Symbol) {
      if (toks[k].text == QLatin1String("(")) ++paren;
      else if (toks[k].text == QLatin1String(")") && paren > 0) --paren;
    }
    if (paren == 0 && toks[k].kind == TokKind::Ident && isDeclOnlyTrailingSpec(toks[k].text)) {
      continue;
    }
    parts.append(toks[k].text);
  }
  if (parts.isEmpty()) return {};
  QString joined = parts.join(QLatin1Char(' '));
  joined.replace(QStringLiteral(" ( "), QStringLiteral("("));
  joined.replace(QStringLiteral(" ("), QStringLiteral("("));
  joined.replace(QStringLiteral("( "), QStringLiteral("("));
  joined.replace(QStringLiteral(" )"), QStringLiteral(")"));
  joined.replace(QStringLiteral(" :: "), QStringLiteral("::"));
  return QByteArrayLiteral(" ") + joined.trimmed().toUtf8();
}

const ParsedFunction* findDefinitionAtCursor(const std::vector<ParsedFunction>& fns,
                                             std::uint64_t cursorByte) {
  const ParsedFunction* best = nullptr;
  for (const auto& fn : fns) {
    if (!fn.isDefinition) continue;
    if (cursorByte >= fn.declStartByte && cursorByte <= fn.defEndByte) {
      if (!best || (fn.defEndByte - fn.declStartByte) < (best->defEndByte - best->declStartByte)) {
        best = &fn;
      }
    }
  }
  return best;
}

std::uint64_t trimBackSpaces(QByteArrayView src, std::uint64_t offset) noexcept {
  while (offset > 0) {
    const char c = src[static_cast<qsizetype>(offset - 1)];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') --offset;
    else break;
  }
  return offset;
}

PlanResult planHeaderToSource(const DocumentSnapshot& headerDoc,
                              const DocumentSnapshot& sourceDoc,
                              ByteOffset cursorOffset) {
  const QByteArray headerSrc = headerDoc.materializeUtf8();
  const QByteArray sourceSrc = sourceDoc.materializeUtf8();
  const std::vector<Token> headerToks = tokenize(headerSrc);
  const std::vector<BraceBlock> headerBlocks = buildBraceTree(headerToks);

  std::vector<ScopeEntry> hScopes;
  std::vector<ParsedFunction> hFns;
  collectFunctionsInScope(headerSrc, headerToks, headerBlocks, 0, headerToks.size(), hScopes, &hFns,
                          nullptr);

  const ParsedFunction* def = findDefinitionAtCursor(hFns, cursorOffset.value);
  if (!def) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("No movable function or method definition found at cursor in header.")});
  }
  if (def->isTemplate || def->inClassTemplate) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Template definitions cannot be safely moved to a source file.")});
  }
  if (def->isConsteval) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("consteval definitions must remain visible in the header.")});
  }

  // 1. Header edits: strip redundant `inline` specifier (if present) and replace body (plus any
  //    constructor member-initializer list) with `;`.
  DocumentEdit headerEdit;
  headerEdit.document = headerDoc.id;
  headerEdit.expectedRevision = headerDoc.revision;

  if (def->inlineSpecTok.has_value()) {
    const std::uint64_t inlStart = headerToks[*def->inlineSpecTok].begin;
    std::uint64_t inlEnd = headerToks[*def->inlineSpecTok].end;
    while (inlEnd < static_cast<std::uint64_t>(headerSrc.size()) &&
           (headerSrc[static_cast<qsizetype>(inlEnd)] == ' ' ||
            headerSrc[static_cast<qsizetype>(inlEnd)] == '\t')) {
      ++inlEnd;
    }
    headerEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{inlStart}, ByteOffset{inlEnd}}, {}});
  }

  const auto lastDeclTok = prevCodeTok(headerToks, def->declEndTok);
  const std::uint64_t declAnchorEnd =
      lastDeclTok.has_value() ? headerToks[*lastDeclTok].end : def->bodyOpenByte;
  headerEdit.edits.push_back(TextEdit{
      ByteRange{ByteOffset{declAnchorEnd}, ByteOffset{def->defEndByte}},
      QByteArrayLiteral(";"),
  });

  // 2. Source insertion point: match an existing namespace block in `.cpp` when available.
  const std::vector<Token> sourceToks = tokenize(sourceSrc);
  const std::vector<BraceBlock> sourceBlocks = buildBraceTree(sourceToks);
  std::vector<ScopeEntry> sScopes;
  std::vector<ParsedFunction> sFns;
  std::vector<std::pair<QStringList, int>> sourceNamespaces;
  collectFunctionsInScope(sourceSrc, sourceToks, sourceBlocks, 0, sourceToks.size(), sScopes, &sFns,
                          &sourceNamespaces);

  int matchedNsBlock = -1;
  if (!def->enclosingNamespaces.isEmpty()) {
    for (const auto& [nsList, blkIdx] : sourceNamespaces) {
      if (nsList == def->enclosingNamespaces) matchedNsBlock = blkIdx;
    }
  }

  const QByteArray sourceEol = detectEol(sourceSrc);
  std::uint64_t insertByte = static_cast<std::uint64_t>(sourceSrc.size());
  QByteArray targetIndent;
  bool insideMatchedNamespace = false;
  if (matchedNsBlock >= 0) {
    const BraceBlock& nb = sourceBlocks[static_cast<size_t>(matchedNsBlock)];
    insertByte = lineStartOffset(sourceSrc, (nb.closeByte > 0) ? (nb.closeByte - 1) : 0);
    targetIndent = leadingIndentAt(sourceSrc, (nb.closeByte > 0) ? (nb.closeByte - 1) : 0);
    insideMatchedNamespace = true;
  }

  // Build qualified function name for `.cpp`.
  QStringList qualParts;
  if (!insideMatchedNamespace) {
    qualParts.append(def->enclosingNamespaces);
  }
  qualParts.append(def->enclosingClasses);
  qualParts.append(def->explicitQualifiers);
  qualParts.append(def->unqualifiedName);
  const QByteArray qualifiedName = qualParts.join(QStringLiteral("::")).toUtf8();

  const QByteArray retPrefix =
      (def->isConstructor || def->isDestructor)
          ? QByteArray()
          : buildReturnTypePrefix(headerToks, def->stmtStartTok, def->nameStartTok);
  const QByteArray cleanParams =
      stripDefaultArgsFromParams(headerSrc, headerToks, def->openParenTok, def->closeParenTok);
  const QByteArray trailingQuals =
      buildTrailingQualifiers(headerToks, def->closeParenTok, def->declEndTok);

  const QByteArray headerBaseIndent = leadingIndentAt(headerSrc, def->declStartByte);
  QByteArray initListPart;
  if (def->initColonTok.has_value()) {
    const std::uint64_t initStart = headerToks[*def->initColonTok].begin;
    const std::uint64_t initEnd = trimBackSpaces(headerSrc, def->bodyOpenByte);
    if (initEnd > initStart) {
      const QByteArrayView rawInit(headerSrc.data() + initStart,
                                   static_cast<qsizetype>(initEnd - initStart));
      initListPart =
          QByteArrayLiteral(" ") + reindentBlock(rawInit, headerBaseIndent, targetIndent, sourceEol);
    }
  }

  const BraceBlock& bodyBlk = headerBlocks[static_cast<size_t>(*def->bodyBlockIdx)];
  const QByteArrayView rawBody(headerSrc.data() + bodyBlk.openByte,
                               static_cast<qsizetype>(bodyBlk.closeByte - bodyBlk.openByte));
  const QByteArray reindentedBody =
      reindentBlock(rawBody, headerBaseIndent, targetIndent, sourceEol);

  QByteArray defText = targetIndent + retPrefix + qualifiedName + QByteArrayLiteral("(") +
                       cleanParams + QByteArrayLiteral(")") + trailingQuals + initListPart +
                       QByteArrayLiteral(" ") + reindentedBody + sourceEol;

  // Ensure clean blank-line separation before the inserted definition.
  QByteArray prefix;
  if (insertByte > 0) {
    const bool prevEndsNl = (sourceSrc[static_cast<qsizetype>(insertByte - 1)] == '\n');
    if (!prevEndsNl) {
      prefix = sourceEol + sourceEol;
    } else {
      std::uint64_t prevLineEnd = insertByte - 1;
      if (prevLineEnd > 0 && sourceSrc[static_cast<qsizetype>(prevLineEnd - 1)] == '\r') {
        --prevLineEnd;
      }
      const std::uint64_t prevLineStart = lineStartOffset(sourceSrc, prevLineEnd);
      const QByteArray prevLine =
          sourceSrc.mid(static_cast<qsizetype>(prevLineStart),
                        static_cast<qsizetype>(prevLineEnd - prevLineStart))
              .trimmed();
      if (!prevLine.isEmpty() && !prevLine.endsWith('{')) {
        prefix = sourceEol;
      }
    }
  }

  DocumentEdit sourceEdit;
  sourceEdit.document = sourceDoc.id;
  sourceEdit.expectedRevision = sourceDoc.revision;
  sourceEdit.edits.push_back(TextEdit{
      ByteRange{ByteOffset{insertByte}, ByteOffset{insertByte}},
      prefix + defText,
  });

  auto vHeader = RefactorValidator::validateDocumentEdit(headerEdit, headerDoc);
  if (!vHeader.has_value()) return std::unexpected(std::move(vHeader.error()));
  headerEdit.edits = std::move(*vHeader);

  auto vSource = RefactorValidator::validateDocumentEdit(sourceEdit, sourceDoc);
  if (!vSource.has_value()) return std::unexpected(std::move(vSource.error()));
  sourceEdit.edits = std::move(*vSource);

  RefactorPlan plan;
  plan.title = QStringLiteral("Move '%1' to Source").arg(QString::fromUtf8(qualifiedName));
  plan.description =
      QStringLiteral("Replaces inline definition of '%1' in header with a declaration and emits "
                     "the synchronized out-of-line definition in source.")
          .arg(QString::fromUtf8(qualifiedName));
  plan.documents.push_back(std::move(headerEdit));
  plan.documents.push_back(std::move(sourceEdit));
  plan.requiresPreview = true;

  auto fullCheck = RefactorValidator::validatePlan(plan, {headerDoc, sourceDoc});
  if (!fullCheck.has_value()) return std::unexpected(std::move(fullCheck.error()));
  return plan;
}

QStringList fullScopeOf(const ParsedFunction& fn) {
  QStringList out = fn.enclosingNamespaces;
  out.append(fn.enclosingClasses);
  out.append(fn.explicitQualifiers);
  return out;
}

bool scopeMatches(const QStringList& declScope, const QStringList& defScope, bool allowSuffix) {
  if (declScope == defScope) return true;
  if (!allowSuffix || defScope.size() > declScope.size()) return false;
  const qsizetype offset = declScope.size() - defScope.size();
  for (qsizetype i = 0; i < defScope.size(); ++i) {
    if (declScope[offset + i] != defScope[i]) return false;
  }
  return true;
}

const ParsedFunction* matchHeaderDeclaration(const std::vector<ParsedFunction>& headerFns,
                                             const ParsedFunction& sourceDef,
                                             bool* outAmbiguous) {
  *outAmbiguous = false;
  const QStringList defScope = fullScopeOf(sourceDef);

  auto collectCandidates = [&](bool allowSuffix, bool requireExactTypes) {
    std::vector<const ParsedFunction*> matches;
    for (const auto& h : headerFns) {
      if (h.isDefinition || h.isPureOrDefaulted) continue;
      if (h.unqualifiedName != sourceDef.unqualifiedName) continue;
      if (h.isConstMethod != sourceDef.isConstMethod) continue;
      if (h.refQualifier != sourceDef.refQualifier) continue;
      if (h.normalizedParamTypes.size() != sourceDef.normalizedParamTypes.size()) continue;
      if (!scopeMatches(fullScopeOf(h), defScope, allowSuffix)) continue;
      if (requireExactTypes && h.normalizedParamTypes != sourceDef.normalizedParamTypes) continue;
      matches.push_back(&h);
    }
    return matches;
  };

  for (const bool allowSuffix : {false, true}) {
    auto exact = collectCandidates(allowSuffix, true);
    if (exact.size() == 1) return exact.front();
    if (exact.size() > 1) {
      *outAmbiguous = true;
      return nullptr;
    }
    auto loose = collectCandidates(allowSuffix, false);
    if (loose.size() == 1) return loose.front();
    if (loose.size() > 1) {
      *outAmbiguous = true;
      return nullptr;
    }
  }
  return nullptr;
}

PlanResult planSourceToHeader(const DocumentSnapshot& headerDoc,
                              const DocumentSnapshot& sourceDoc,
                              ByteOffset cursorOffset) {
  const QByteArray headerSrc = headerDoc.materializeUtf8();
  const QByteArray sourceSrc = sourceDoc.materializeUtf8();
  const std::vector<Token> sourceToks = tokenize(sourceSrc);
  const std::vector<BraceBlock> sourceBlocks = buildBraceTree(sourceToks);

  std::vector<ScopeEntry> sScopes;
  std::vector<ParsedFunction> sFns;
  collectFunctionsInScope(sourceSrc, sourceToks, sourceBlocks, 0, sourceToks.size(), sScopes, &sFns,
                          nullptr);

  const ParsedFunction* def = findDefinitionAtCursor(sFns, cursorOffset.value);
  if (!def) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("No out-of-line function or method definition found at cursor in source.")});
  }

  const std::vector<Token> headerToks = tokenize(headerSrc);
  const std::vector<BraceBlock> headerBlocks = buildBraceTree(headerToks);
  std::vector<ScopeEntry> hScopes;
  std::vector<ParsedFunction> hFns;
  collectFunctionsInScope(headerSrc, headerToks, headerBlocks, 0, headerToks.size(), hScopes, &hFns,
                          nullptr);

  bool ambiguous = false;
  const ParsedFunction* decl = matchHeaderDeclaration(hFns, *def, &ambiguous);
  if (ambiguous) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Multiple matching declarations for '%1' were found in header.")
            .arg(def->unqualifiedName)});
  }
  if (!decl) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Matching declaration for '%1' was not found in header.")
            .arg(def->unqualifiedName)});
  }

  // 1. Header edit: replace `;` with optional constructor initializer list + reindented body.
  const QByteArray headerEol = detectEol(headerSrc);
  const QByteArray sourceBaseIndent = leadingIndentAt(sourceSrc, def->declStartByte);
  const QByteArray headerDeclIndent = leadingIndentAt(headerSrc, decl->declStartByte);

  QByteArray initPart;
  if (def->initColonTok.has_value()) {
    const std::uint64_t initStart = sourceToks[*def->initColonTok].begin;
    const std::uint64_t initEnd = trimBackSpaces(sourceSrc, def->bodyOpenByte);
    if (initEnd > initStart) {
      const QByteArrayView rawInit(sourceSrc.data() + initStart,
                                   static_cast<qsizetype>(initEnd - initStart));
      initPart = QByteArrayLiteral(" ") +
                 reindentBlock(rawInit, sourceBaseIndent, headerDeclIndent, headerEol);
    }
  }

  const BraceBlock& bodyBlk = sourceBlocks[static_cast<size_t>(*def->bodyBlockIdx)];
  const QByteArrayView rawBody(sourceSrc.data() + bodyBlk.openByte,
                               static_cast<qsizetype>(bodyBlk.closeByte - bodyBlk.openByte));
  const QByteArray inlinedBody =
      reindentBlock(rawBody, sourceBaseIndent, headerDeclIndent, headerEol);

  DocumentEdit headerEdit;
  headerEdit.document = headerDoc.id;
  headerEdit.expectedRevision = headerDoc.revision;

  // Free functions inlined into a header need `inline` to avoid ODR multiple-definition errors.
  const bool isFreeFunction = decl->enclosingClasses.isEmpty();
  if (isFreeFunction && !decl->hasInlineSpecifier && !decl->hasStaticSpecifier &&
      !decl->hasConstexprSpecifier && !decl->isConsteval) {
    headerEdit.edits.push_back(TextEdit{
        ByteRange{ByteOffset{decl->declStartByte}, ByteOffset{decl->declStartByte}},
        QByteArrayLiteral("inline "),
    });
  }

  headerEdit.edits.push_back(TextEdit{
      ByteRange{ByteOffset{decl->semiByte}, ByteOffset{decl->defEndByte}},
      initPart + QByteArrayLiteral(" ") + inlinedBody,
  });

  // 2. Source edit: cleanly remove the out-of-line definition without leaving orphaned blank lines.
  std::uint64_t removeStart = def->declStartByte;
  if (isAtLineStart(sourceSrc, def->declStartByte)) {
    removeStart = lineStartOffset(sourceSrc, def->declStartByte);
  }
  std::uint64_t removeEnd = def->defEndByte;
  const std::uint64_t srcLen = static_cast<std::uint64_t>(sourceSrc.size());
  while (removeEnd < srcLen && (sourceSrc[static_cast<qsizetype>(removeEnd)] == ' ' ||
                                sourceSrc[static_cast<qsizetype>(removeEnd)] == '\t')) {
    ++removeEnd;
  }
  if (removeEnd < srcLen && sourceSrc[static_cast<qsizetype>(removeEnd)] == '\r') ++removeEnd;
  if (removeEnd < srcLen && sourceSrc[static_cast<qsizetype>(removeEnd)] == '\n') ++removeEnd;

  // Collapse at most one extra blank line immediately following (or preceding if at EOF / `}`).
  auto consumeOneBlankLineForward = [&](std::uint64_t pos) -> std::uint64_t {
    std::uint64_t p = pos;
    while (p < srcLen && (sourceSrc[static_cast<qsizetype>(p)] == ' ' ||
                          sourceSrc[static_cast<qsizetype>(p)] == '\t')) {
      ++p;
    }
    if (p < srcLen && sourceSrc[static_cast<qsizetype>(p)] == '\r') ++p;
    if (p < srcLen && sourceSrc[static_cast<qsizetype>(p)] == '\n') return p + 1;
    return pos;
  };

  const std::uint64_t afterBlank = consumeOneBlankLineForward(removeEnd);
  if (afterBlank > removeEnd) {
    removeEnd = afterBlank;
  } else if (removeStart > 0 && sourceSrc[static_cast<qsizetype>(removeStart - 1)] == '\n') {
    std::uint64_t prevEnd = removeStart - 1;
    if (prevEnd > 0 && sourceSrc[static_cast<qsizetype>(prevEnd - 1)] == '\r') --prevEnd;
    const std::uint64_t prevStart = lineStartOffset(sourceSrc, prevEnd);
    const QByteArray prevLine =
        sourceSrc.mid(static_cast<qsizetype>(prevStart),
                      static_cast<qsizetype>(prevEnd - prevStart))
            .trimmed();
    if (prevLine.isEmpty()) removeStart = prevStart;
  }

  DocumentEdit sourceEdit;
  sourceEdit.document = sourceDoc.id;
  sourceEdit.expectedRevision = sourceDoc.revision;
  sourceEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{removeStart}, ByteOffset{removeEnd}}, {}});

  auto vHeader = RefactorValidator::validateDocumentEdit(headerEdit, headerDoc);
  if (!vHeader.has_value()) return std::unexpected(std::move(vHeader.error()));
  headerEdit.edits = std::move(*vHeader);

  auto vSource = RefactorValidator::validateDocumentEdit(sourceEdit, sourceDoc);
  if (!vSource.has_value()) return std::unexpected(std::move(vSource.error()));
  sourceEdit.edits = std::move(*vSource);

  RefactorPlan plan;
  plan.title = QStringLiteral("Move '%1' to Header").arg(def->unqualifiedName);
  plan.description =
      QStringLiteral("Inlines definition of '%1' into the header declaration and removes the "
                     "out-of-line definition from source.")
          .arg(def->unqualifiedName);
  plan.documents.push_back(std::move(headerEdit));
  plan.documents.push_back(std::move(sourceEdit));
  plan.requiresPreview = true;

  auto fullCheck = RefactorValidator::validatePlan(plan, {headerDoc, sourceDoc});
  if (!fullCheck.has_value()) return std::unexpected(std::move(fullCheck.error()));
  return plan;
}

}  // namespace

PlanResult HeaderSourceMover::moveToSource(const DocumentSnapshot& headerDocument,
                                           const DocumentSnapshot& sourceDocument,
                                           ByteOffset headerCursor,
                                           bool readOnly) {
  HeaderSourceMoveRequest req;
  req.headerDocument = headerDocument;
  req.sourceDocument = sourceDocument;
  req.direction = MoveDirection::HeaderToSource;
  req.cursorOffset = headerCursor;
  req.readOnly = readOnly;
  return move(req);
}

PlanResult HeaderSourceMover::moveToHeader(const DocumentSnapshot& headerDocument,
                                           const DocumentSnapshot& sourceDocument,
                                           ByteOffset sourceCursor,
                                           bool readOnly) {
  HeaderSourceMoveRequest req;
  req.headerDocument = headerDocument;
  req.sourceDocument = sourceDocument;
  req.direction = MoveDirection::SourceToHeader;
  req.cursorOffset = sourceCursor;
  req.readOnly = readOnly;
  return move(req);
}

PlanResult HeaderSourceMover::move(const HeaderSourceMoveRequest& request) {
  if (request.readOnly) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Documents are read-only; header/source move is unavailable.")});
  }
  if (!request.headerDocument.id.isValid() || !request.sourceDocument.id.isValid()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidEdits,
        QStringLiteral("Both header and source documents must have valid identifiers.")});
  }
  if (request.headerDocument.id == request.sourceDocument.id) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("Header and source documents must be distinct files.")});
  }
  if (request.expectedHeaderRevision.has_value() &&
      !request.expectedHeaderRevision->matches(request.headerDocument.revision)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::StaleSnapshot,
        QStringLiteral("Header document snapshot is stale; re-capture before moving.")});
  }
  if (request.expectedSourceRevision.has_value() &&
      !request.expectedSourceRevision->matches(request.sourceDocument.revision)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::StaleSnapshot,
        QStringLiteral("Source document snapshot is stale; re-capture before moving.")});
  }

  if (request.direction == MoveDirection::HeaderToSource) {
    return planHeaderToSource(request.headerDocument, request.sourceDocument, request.cursorOffset);
  }
  return planSourceToHeader(request.headerDocument, request.sourceDocument, request.cursorOffset);
}

}  // namespace gridlock::core::refactor
