/**
 * @file OdinSignatureAndMove.cpp
 * @brief AST-backed Odin Change Signature (positional + named call rewrites, `@(private)`
 *        visibility toggle, removed-param discard cleanup), Move Decl Up/Down, and Move Decl
 *        to Same-Package `.odin` File (with automatic import migration & unused import cleanup).
 */

#include "OdinStructuralRefactors.hpp"
#include "OdinCoreRefactorsInternal.hpp"

#include <QDir>
#include <QFileInfo>

#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::refactor::odin {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::odin::detail;

namespace {

[[nodiscard]] std::string rewriteIdentifiersInSlice(
    std::string_view slice,
    const std::unordered_map<std::string, std::string>& renames) {
  if (renames.empty()) return std::string(slice);
  const TokenStream ts = tokenizeWithTrivia(slice, SyntaxLexProfile::odin());
  std::vector<SpanEdit> edits;
  for (std::size_t i = 0; i < ts.tokens.size(); ++i) {
    if (ts.tokens[i].kind != TriviaTokenKind::Identifier) continue;
    if (i > 0 && ts.tokens[i - 1].kind == TriviaTokenKind::Dot) continue;
    const std::string w(ts.tokens[i].text(slice));
    const auto it = renames.find(w);
    if (it != renames.end() && it->second != w) {
      edits.push_back(SpanEdit{ts.tokens[i].span, it->second});
    }
  }
  if (edits.empty()) return std::string(slice);
  PatchSet tmp;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.edits = std::move(edits);
  tmp.fileEdits.push_back(std::move(fe));
  const auto res = tmp.applyToString(slice, {}, {});
  return res.has_value() ? *res : std::string(slice);
}

[[nodiscard]] std::optional<std::pair<std::string, std::string>> parseNamedCallArg(
    std::string_view arg) {
  const TokenStream ts = tokenizeWithTrivia(arg, SyntaxLexProfile::odin());
  if (ts.tokens.size() >= 3 && ts.tokens[0].kind == TriviaTokenKind::Identifier &&
      ts.tokens[1].kind == TriviaTokenKind::Operator && ts.tokens[1].text(arg) == "=") {
    return std::make_pair(std::string(ts.tokens[0].text(arg)),
                          std::string(trimSv(arg.substr(static_cast<std::size_t>(ts.tokens[1].span.end)))));
  }
  return std::nullopt;
}

}  // namespace

std::expected<PatchSet, RefactorError> planOdinChangeSignature(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    const OdinSignatureChange& change) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto procIdx = parsed.enclosingProcIndex(selection.start);
  if (!procIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on an Odin procedure declaration to change its signature.")});
  }
  const OdinProcInfo& proc = parsed.procs[*procIdx];
  const std::string targetName = change.newName.value_or(proc.name);
  if (!isValidOdinIdentifier(targetName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Odin procedure name.")
            .arg(QString::fromStdString(targetName))});
  }

  std::string newParamList = "(";
  std::unordered_map<std::string, std::string> paramRenames;
  std::unordered_set<std::size_t> keptOldIndices;
  for (std::size_t i = 0; i < change.newParams.size(); ++i) {
    const auto& spec = change.newParams[i];
    if (i > 0) newParamList += ", ";
    newParamList += spec.name + ": " + spec.typeText;
    if (!spec.defaultValueText.empty()) newParamList += " = " + spec.defaultValueText;
    if (spec.originalIndex >= 0 &&
        static_cast<std::size_t>(spec.originalIndex) < proc.params.size()) {
      keptOldIndices.insert(static_cast<std::size_t>(spec.originalIndex));
      const std::string& oldP = proc.params[static_cast<std::size_t>(spec.originalIndex)].name;
      if (oldP != spec.name) paramRenames[oldP] = spec.name;
    }
  }
  newParamList += ")";

  PatchSet patch;
  patch.title = QStringLiteral("Change Signature of '%1'").arg(QString::fromStdString(proc.name));
  patch.actionKind = ActionKind::Signature;
  patch.requiresPreview = true;

  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string procIndent = lineIndentAt(sourceUtf8, proc.fullSpan.start);

  // Visibility attribute `@(private)` / `@(private="file")` / exported toggle.
  if (change.visibility.has_value()) {
    std::string desiredAttr;
    if (*change.visibility == OdinVisibility::Private) desiredAttr = "@(private)";
    else if (*change.visibility == OdinVisibility::PrivateFile) desiredAttr = "@(private=\"file\")";

    if (!proc.attrsSpan.isEmpty()) {
      if (desiredAttr.empty()) {
        const std::uint64_t aEnd = lineEndWithNewline(sourceUtf8, proc.attrsSpan.end);
        fe.edits.push_back(SpanEdit{SyntaxSpan{proc.attrsSpan.start, aEnd, 0, 0}, ""});
      } else {
        fe.edits.push_back(SpanEdit{proc.attrsSpan, desiredAttr});
      }
    } else if (!desiredAttr.empty()) {
      fe.edits.push_back(SpanEdit{
          SyntaxSpan{proc.fullSpan.start, proc.fullSpan.start, 0, 0},
          desiredAttr + std::string(eol) + procIndent,
      });
    }
  }

  if (targetName != proc.name) fe.edits.push_back(SpanEdit{proc.nameSpan, targetName});
  fe.edits.push_back(SpanEdit{proc.paramsSpan, newParamList});

  if (change.newReturns.has_value()) {
    std::string retText;
    if (change.newReturns->size() == 1) retText = (*change.newReturns)[0];
    else if (change.newReturns->size() > 1) {
      retText = "(";
      for (std::size_t i = 0; i < change.newReturns->size(); ++i) {
        if (i > 0) retText += ", ";
        retText += (*change.newReturns)[i];
      }
      retText += ")";
    }
    if (!proc.returnSpan.isEmpty()) {
      fe.edits.push_back(SpanEdit{proc.returnSpan, retText});
    } else if (!retText.empty()) {
      fe.edits.push_back(SpanEdit{
          SyntaxSpan{proc.paramsSpan.end, proc.paramsSpan.end, 0, 0},
          " -> " + retText,
      });
    }
  }

  // Rewrite body: rename parameters and strip `_ = <removed>` discard lines cleanly.
  if (!proc.bodySpan.isEmpty()) {
    const std::string_view bodySlice = proc.bodySpan.slice(sourceUtf8);
    std::string rewritten = rewriteIdentifiersInSlice(bodySlice, paramRenames);
    for (std::size_t oi = 0; oi < proc.params.size(); ++oi) {
      if (keptOldIndices.contains(oi)) continue;
      const std::string discard = "_ = " + proc.params[oi].name;
      const std::size_t pos = rewritten.find(discard);
      if (pos != std::string::npos) {
        std::size_t delStart = pos;
        while (delStart > 0 && (rewritten[delStart - 1] == ' ' || rewritten[delStart - 1] == '\t')) {
          --delStart;
        }
        std::size_t delEnd = pos + discard.size();
        if (delEnd < rewritten.size() && rewritten[delEnd] == ';') ++delEnd;
        if (delEnd < rewritten.size() && rewritten[delEnd] == '\r') ++delEnd;
        if (delEnd < rewritten.size() && rewritten[delEnd] == '\n') ++delEnd;
        rewritten.erase(delStart, delEnd - delStart);
      }
    }
    if (rewritten != bodySlice) fe.edits.push_back(SpanEdit{proc.bodySpan, rewritten});
  }

  // Rewrite call sites across file (supporting BOTH positional and named-argument calls!).
  const auto& toks = parsed.tokens.tokens;
  for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != proc.name) continue;
    if (toks[i].span == proc.nameSpan) continue;
    if (toks[i + 1].kind != TriviaTokenKind::LParen) continue;
    const auto cl = findMatchingDelimiter(parsed.tokens, i + 1);
    if (!cl.has_value()) continue;
    const std::string_view argSlice =
        (*cl > i + 2)
            ? parsed.tokens.spanFromBytes(toks[i + 2].span.start, toks[*cl - 1].span.end).slice(sourceUtf8)
            : std::string_view{};
    const auto rawArgs = splitTopLevelComma(argSlice);

    bool anyNamed = false;
    std::vector<std::string> oldByIndex(proc.params.size());
    std::size_t posIdx = 0;
    for (const std::string& a : rawArgs) {
      if (const auto named = parseNamedCallArg(a)) {
        anyNamed = true;
        for (std::size_t oi = 0; oi < proc.params.size(); ++oi) {
          if (proc.params[oi].name == named->first) {
            oldByIndex[oi] = named->second;
            break;
          }
        }
      } else if (posIdx < proc.params.size()) {
        oldByIndex[posIdx++] = a;
      }
    }

    std::string rebuilt;
    for (std::size_t pi = 0; pi < change.newParams.size(); ++pi) {
      if (pi > 0) rebuilt += ", ";
      const auto& spec = change.newParams[pi];
      std::string val;
      if (spec.originalIndex >= 0 &&
          static_cast<std::size_t>(spec.originalIndex) < oldByIndex.size() &&
          !oldByIndex[static_cast<std::size_t>(spec.originalIndex)].empty()) {
        val = oldByIndex[static_cast<std::size_t>(spec.originalIndex)];
      } else {
        val = !spec.defaultCallArg.empty() ? spec.defaultCallArg
                                           : (!spec.defaultValueText.empty() ? spec.defaultValueText : "{}");
      }
      if (anyNamed) rebuilt += spec.name + " = " + val;
      else rebuilt += val;
    }
    fe.edits.push_back(SpanEdit{
        parsed.tokens.spanFromBytes(toks[i].span.start, toks[*cl].span.end),
        targetName + "(" + rebuilt + ")",
    });
  }

  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planOdinMoveDeclUpDown(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    bool moveUp) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto idxOpt = parsed.declIndexAtOffset(selection.start);
  if (!idxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a top-level Odin declaration to move it.")});
  }
  const std::size_t idx = *idxOpt;
  if (moveUp && idx == 0) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Declaration is already first.")});
  }
  if (!moveUp && idx + 1 >= parsed.decls.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Declaration is already last.")});
  }
  const std::size_t otherIdx = moveUp ? (idx - 1) : (idx + 1);
  const SyntaxSpan first = parsed.decls[moveUp ? otherIdx : idx].fullSpan;
  const SyntaxSpan second = parsed.decls[moveUp ? idx : otherIdx].fullSpan;
  const std::string_view between =
      sourceUtf8.substr(static_cast<std::size_t>(first.end),
                        static_cast<std::size_t>(second.start - first.end));
  std::string swapped;
  swapped.append(second.slice(sourceUtf8));
  swapped.append(between);
  swapped.append(first.slice(sourceUtf8));

  PatchSet patch;
  patch.title = moveUp ? QStringLiteral("Move Declaration Up") : QStringLiteral("Move Declaration Down");
  patch.actionKind = ActionKind::Move;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{first.start, second.end, 0, 0}, std::move(swapped)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planOdinMoveDeclToFile(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    const QString& targetFileStem) {
  const std::string stem = targetFileStem.trimmed().toStdString();
  if (!isValidOdinIdentifier(stem)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Odin file stem.").arg(targetFileStem)});
  }
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto idxOpt = parsed.declIndexAtOffset(selection.start);
  if (!idxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a top-level Odin declaration to move to a package file.")});
  }
  const OdinDeclInfo& decl = parsed.decls[*idxOpt];
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string movedCode(decl.fullSpan.slice(sourceUtf8));

  // Build new same-package `.odin` file migrating ONLY the `import`s used by `movedCode`!
  std::string newFile;
  const std::string pkgName = parsed.packageName.empty() ? std::string("main") : parsed.packageName;
  newFile += "package " + pkgName + std::string(eol);

  std::vector<const OdinImportInfo*> migratedImports;
  for (const auto& imp : parsed.imports) {
    if (identifierAppearsInText(movedCode, imp.effectiveName)) {
      migratedImports.push_back(&imp);
    }
  }
  if (!migratedImports.empty()) {
    newFile.append(eol);
    for (const auto* imp : migratedImports) {
      newFile += std::string(imp->fullSpan.slice(sourceUtf8)) + std::string(eol);
    }
  }
  newFile.append(eol);
  newFile += movedCode;
  if (!newFile.ends_with('\n')) newFile.append(eol);

  // Determine which imports in the original file are no longer used after removing `decl`!
  std::unordered_set<std::string> remainingIdents;
  for (const auto& t : parsed.tokens.tokens) {
    if (t.kind != TriviaTokenKind::Identifier) continue;
    if (decl.fullSpan.contains(t.span)) continue;
    bool insideImp = false;
    for (const auto& imp : parsed.imports) {
      if (imp.fullSpan.contains(t.span)) { insideImp = true; break; }
    }
    if (!insideImp) remainingIdents.emplace(t.text(sourceUtf8));
  }

  const QFileInfo srcInfo(documentId.filePath);
  const QString siblingPath =
      srcInfo.dir().filePath(QString::fromStdString(stem) + QStringLiteral(".odin"));

  PatchSet patch;
  patch.title = QStringLiteral("Move '%1' to '%2.odin'")
                    .arg(QString::fromStdString(decl.name), QString::fromStdString(stem));
  patch.actionKind = ActionKind::Move;
  patch.requiresPreview = true;

  FileEdit srcEdit;
  srcEdit.kind = FileEditKind::Modify;
  srcEdit.document = documentId;
  srcEdit.expectedRevision = revision;
  const std::uint64_t remStart = lineStartOffset(sourceUtf8, decl.fullSpan.start);
  const std::uint64_t remEnd = lineEndWithNewline(sourceUtf8, decl.fullSpan.end);
  srcEdit.edits.push_back(SpanEdit{SyntaxSpan{remStart, remEnd, 0, 0}, ""});

  // Remove imports that became completely unused in the source file (Odin forbids unused imports).
  for (const auto* imp : migratedImports) {
    if (!remainingIdents.contains(imp->effectiveName)) {
      const std::uint64_t iS = lineStartOffset(sourceUtf8, imp->fullSpan.start);
      const std::uint64_t iE = lineEndWithNewline(sourceUtf8, imp->fullSpan.end);
      srcEdit.edits.push_back(SpanEdit{SyntaxSpan{iS, iE, 0, 0}, ""});
    }
  }
  patch.fileEdits.push_back(std::move(srcEdit));

  FileEdit createEdit;
  createEdit.kind = FileEditKind::CreateFile;
  createEdit.document = DocumentId::fromPath(siblingPath);
  createEdit.initialContentUtf8 =
      QByteArray(newFile.data(), static_cast<qsizetype>(newFile.size()));
  patch.fileEdits.push_back(std::move(createEdit));
  return patch;
}

}  // namespace gridlock::core::refactor::odin
