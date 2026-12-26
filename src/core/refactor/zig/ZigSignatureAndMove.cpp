/**
 * @file ZigSignatureAndMove.cpp
 * @brief AST-backed Zig Change Signature, Move Declaration Up/Down, Move Declaration to
 *        Sibling `.zig` File, and Convert Free `fn` <-> Container Method implementations.
 */

#include "ZigStructuralRefactors.hpp"
#include "ZigCoreRefactorsInternal.hpp"

#include <QDir>
#include <QFileInfo>

#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::refactor::zig {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::zig::detail;

namespace {

[[nodiscard]] std::string stripPointerPrefix(std::string_view ty) {
  std::string_view s = trimSv(ty);
  if (s.starts_with("*const ")) s = trimSv(s.substr(7));
  else if (s.starts_with('*')) s = trimSv(s.substr(1));
  return std::string(s);
}

[[nodiscard]] std::string rewriteIdentifiersInSlice(
    std::string_view slice,
    const std::unordered_map<std::string, std::string>& renames) {
  if (renames.empty()) return std::string(slice);
  const TokenStream ts = tokenizeWithTrivia(slice, SyntaxLexProfile::zig());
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

}  // namespace

std::expected<PatchSet, RefactorError> planZigChangeSignature(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    const ZigSignatureChange& change) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto fnIdx = parsed.enclosingFunctionIndex(selection.start);
  if (!fnIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Zig function declaration to change its signature.")});
  }
  const ZigFnInfo& fn = parsed.functions[*fnIdx];
  const std::string targetName = change.newName.value_or(fn.name);
  if (!isValidZigIdentifier(targetName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Zig function name.")
            .arg(QString::fromStdString(targetName))});
  }

  std::string newParamList = "(";
  std::unordered_map<std::string, std::string> paramRenames;
  for (std::size_t i = 0; i < change.newParams.size(); ++i) {
    const auto& spec = change.newParams[i];
    if (i > 0) newParamList += ", ";
    newParamList += spec.name + ": " + spec.typeText;
    if (spec.originalIndex >= 0 &&
        static_cast<std::size_t>(spec.originalIndex) < fn.params.size()) {
      const std::string& oldP = fn.params[static_cast<std::size_t>(spec.originalIndex)].name;
      if (oldP != spec.name) paramRenames[oldP] = spec.name;
    }
  }
  newParamList += ")";

  PatchSet patch;
  patch.title = QStringLiteral("Change Signature of '%1'").arg(QString::fromStdString(fn.name));
  patch.actionKind = ActionKind::Signature;
  patch.requiresPreview = true;

  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  // Visibility toggle.
  if (change.makePublic.has_value()) {
    if (*change.makePublic && fn.visSpan.isEmpty()) {
      fe.edits.push_back(SpanEdit{SyntaxSpan{fn.fullSpan.start, fn.fullSpan.start, 0, 0}, "pub "});
    } else if (!*change.makePublic && !fn.visSpan.isEmpty()) {
      std::uint64_t endVis = fn.visSpan.end;
      while (endVis < sourceUtf8.size() && sourceUtf8[endVis] == ' ') ++endVis;
      fe.edits.push_back(SpanEdit{SyntaxSpan{fn.visSpan.start, endVis, 0, 0}, ""});
    }
  }

  if (targetName != fn.name) fe.edits.push_back(SpanEdit{fn.nameSpan, targetName});
  fe.edits.push_back(SpanEdit{fn.paramsSpan, newParamList});

  // Error union `!` return wrapper toggle.
  if (change.wrapErrorUnion.has_value() && !fn.returnTypeSpan.isEmpty()) {
    const std::string_view ret = trimSv(fn.returnTypeSpan.slice(sourceUtf8));
    if (*change.wrapErrorUnion && !ret.starts_with('!')) {
      fe.edits.push_back(SpanEdit{fn.returnTypeSpan, "!" + std::string(ret)});
    } else if (!*change.wrapErrorUnion && ret.starts_with('!')) {
      fe.edits.push_back(SpanEdit{fn.returnTypeSpan, std::string(trimSv(ret.substr(1)))});
    }
  }

  // Rename updated parameters inside `fn` body, strip trivial `_ = <removed>;` discards,
  // and add `_ = <added>;` discards for newly introduced Zig params so `zig ast-check` passes!
  if (!fn.bodySpan.isEmpty()) {
    const std::string_view bodySlice = fn.bodySpan.slice(sourceUtf8);
    std::string rewritten = rewriteIdentifiersInSlice(bodySlice, paramRenames);

    std::unordered_set<std::size_t> keptOldIndices;
    std::vector<std::string> addedParamNames;
    for (const auto& spec : change.newParams) {
      if (spec.originalIndex >= 0) keptOldIndices.insert(static_cast<std::size_t>(spec.originalIndex));
      else if (!spec.name.empty()) addedParamNames.push_back(spec.name);
    }

    for (std::size_t oi = 0; oi < fn.params.size(); ++oi) {
      if (keptOldIndices.contains(oi)) continue;
      const std::string discardStmt = "_ = " + fn.params[oi].name + ";";
      const std::size_t pos = rewritten.find(discardStmt);
      if (pos != std::string::npos) {
        std::size_t delStart = pos;
        while (delStart > 0 && (rewritten[delStart - 1] == ' ' || rewritten[delStart - 1] == '\t')) {
          --delStart;
        }
        std::size_t delEnd = pos + discardStmt.size();
        if (delEnd < rewritten.size() && rewritten[delEnd] == '\r') ++delEnd;
        if (delEnd < rewritten.size() && rewritten[delEnd] == '\n') ++delEnd;
        rewritten.erase(delStart, delEnd - delStart);
      }
    }

    if (!addedParamNames.empty() && rewritten.starts_with('{')) {
      const std::string_view eol = detectLineEnding(sourceUtf8);
      const std::string bodyIndent =
          lineIndentAt(sourceUtf8, fn.fullSpan.start) + detectIndentation(sourceUtf8).unit();
      std::string discards;
      for (const std::string& nm : addedParamNames) {
        if (!identifierAppearsInText(rewritten, nm)) {
          discards += std::string(eol) + bodyIndent + "_ = " + nm + ";";
        }
      }
      if (!discards.empty()) rewritten.insert(1, discards);
    }

    if (rewritten != bodySlice) fe.edits.push_back(SpanEdit{fn.bodySpan, rewritten});
  }

  // Rewrite call sites across file.
  const auto& toks = parsed.tokens.tokens;
  for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != fn.name) continue;
    if (toks[i].span == fn.nameSpan) continue;
    if (toks[i + 1].kind != TriviaTokenKind::LParen) continue;
    const auto cl = findMatchingDelimiter(parsed.tokens, i + 1);
    if (!cl.has_value()) continue;
    const std::string_view argSlice =
        (*cl > i + 2)
            ? parsed.tokens.spanFromBytes(toks[i + 2].span.start, toks[*cl - 1].span.end).slice(sourceUtf8)
            : std::string_view{};
    const auto oldArgs = splitTopLevelComma(argSlice);
    std::string rebuiltArgs;
    for (std::size_t pi = 0; pi < change.newParams.size(); ++pi) {
      if (pi > 0) rebuiltArgs += ", ";
      const auto& spec = change.newParams[pi];
      if (spec.originalIndex >= 0 &&
          static_cast<std::size_t>(spec.originalIndex) < oldArgs.size()) {
        rebuiltArgs += oldArgs[static_cast<std::size_t>(spec.originalIndex)];
      } else {
        rebuiltArgs += spec.defaultCallArg.empty() ? "undefined" : spec.defaultCallArg;
      }
    }
    fe.edits.push_back(SpanEdit{
        parsed.tokens.spanFromBytes(toks[i].span.start, toks[*cl].span.end),
        targetName + "(" + rebuiltArgs + ")",
    });
  }

  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigMoveDeclUpDown(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    bool moveUp) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto idxOpt = parsed.declIndexAtOffset(selection.start);
  if (!idxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a top-level Zig declaration to move it.")});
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

std::expected<PatchSet, RefactorError> planZigMoveDeclToFile(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    const QString& targetModuleName) {
  const std::string modName = targetModuleName.trimmed().toStdString();
  if (!isValidZigIdentifier(modName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Zig module identifier.").arg(targetModuleName)});
  }
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto idxOpt = parsed.declIndexAtOffset(selection.start);
  if (!idxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a top-level Zig declaration to move to a sibling file.")});
  }
  const ZigDeclInfo& decl = parsed.decls[*idxOpt];
  const std::string_view eol = detectLineEnding(sourceUtf8);

  std::string movedCode(decl.fullSpan.slice(sourceUtf8));
  if (!decl.isPub) movedCode.insert(0, "pub ");
  if (!movedCode.ends_with('\n')) movedCode.append(eol);

  const QFileInfo srcInfo(documentId.filePath);
  const QString siblingPath =
      srcInfo.dir().filePath(QString::fromStdString(modName) + QStringLiteral(".zig"));

  PatchSet patch;
  patch.title = QStringLiteral("Move '%1' to '%2.zig'")
                    .arg(QString::fromStdString(decl.name), QString::fromStdString(modName));
  patch.actionKind = ActionKind::Move;
  patch.requiresPreview = true;

  // 1. Update original file: remove declaration, add `@import("<mod>.zig")`, qualify remaining uses.
  FileEdit srcEdit;
  srcEdit.kind = FileEditKind::Modify;
  srcEdit.document = documentId;
  srcEdit.expectedRevision = revision;

  const std::uint64_t remStart = lineStartOffset(sourceUtf8, decl.fullSpan.start);
  const std::uint64_t remEnd = lineEndWithNewline(sourceUtf8, decl.fullSpan.end);
  srcEdit.edits.push_back(SpanEdit{SyntaxSpan{remStart, remEnd, 0, 0}, ""});

  const std::string impLine = "const " + modName + " = @import(\"" + modName + ".zig\");";
  if (sourceUtf8.find(impLine) == std::string_view::npos) {
    const std::uint64_t insAt = parsed.containerItemInsertionOffset();
    srcEdit.edits.push_back(SpanEdit{SyntaxSpan{insAt, insAt, 0, 0}, impLine + std::string(eol)});
  }

  // Qualify unqualified references to `decl.name` outside the removed decl span.
  const auto& toks = parsed.tokens.tokens;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != decl.name) continue;
    if (decl.fullSpan.contains(toks[i].span)) continue;
    if (i > 0 && toks[i - 1].kind == TriviaTokenKind::Dot) continue;
    srcEdit.edits.push_back(SpanEdit{toks[i].span, modName + "." + decl.name});
  }
  patch.fileEdits.push_back(std::move(srcEdit));

  // 2. Create sibling `.zig` file.
  FileEdit createEdit;
  createEdit.kind = FileEditKind::CreateFile;
  createEdit.document = DocumentId::fromPath(siblingPath);
  createEdit.initialContentUtf8 =
      QByteArray(movedCode.data(), static_cast<qsizetype>(movedCode.size()));
  patch.fileEdits.push_back(std::move(createEdit));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigConvertFnMethod(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto fnIdx = parsed.enclosingFunctionIndex(selection.start);
  if (!fnIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Zig function or method to convert.")});
  }
  const ZigFnInfo& fn = parsed.functions[*fnIdx];
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const IndentationStyle style = detectIndentation(sourceUtf8);

  PatchSet patch;
  patch.actionKind = ActionKind::Convert;
  patch.requiresPreview = true;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  if (!fn.isMethod) {
    // Direction A: Free `fn foo(v: *const MyStruct, k: i32)` -> method inside `MyStruct = struct { ... }`.
    if (fn.params.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Free function '%1' has no first parameter to bind as `self`.")
              .arg(QString::fromStdString(fn.name))});
    }
    const auto& p0 = fn.params[0];
    const std::string targetStruct = stripPointerPrefix(p0.typeText);
    const ZigContainerInfo* container = nullptr;
    for (const auto& c : parsed.containers) {
      if (c.name == targetStruct && !c.bodySpan.isEmpty()) {
        container = &c;
        break;
      }
    }
    if (!container) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::Unsupported,
          QStringLiteral("Container '%1' definition was not found in this file.")
              .arg(QString::fromStdString(targetStruct))});
    }

    const std::string cIndent = lineIndentAt(sourceUtf8, container->fullSpan.start);
    const std::string mIndent = cIndent + style.unit();
    std::string methodText =
        rewriteIdentifiersInSlice(fn.fullSpan.slice(sourceUtf8), {{p0.name, "self"}});
    methodText = reindentBlock(methodText, mIndent, style, eol);

    const std::uint64_t insertBeforeClose = container->bodySpan.end - 1;
    fe.edits.push_back(SpanEdit{
        SyntaxSpan{insertBeforeClose, insertBeforeClose, 0, 0},
        std::string(eol) + methodText + std::string(eol) + cIndent,
    });
    const std::uint64_t remStart = lineStartOffset(sourceUtf8, fn.fullSpan.start);
    const std::uint64_t remEnd = lineEndWithNewline(sourceUtf8, fn.fullSpan.end);
    fe.edits.push_back(SpanEdit{SyntaxSpan{remStart, remEnd, 0, 0}, ""});

    // Rewrite call sites `foo(&p, k)` -> `p.foo(k)`.
    const auto& toks = parsed.tokens.tokens;
    for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
      if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != fn.name) continue;
      if (fn.fullSpan.contains(toks[i].span)) continue;
      if (toks[i + 1].kind != TriviaTokenKind::LParen) continue;
      const auto cl = findMatchingDelimiter(parsed.tokens, i + 1);
      if (!cl.has_value()) continue;
      const std::string_view argSlice =
          (*cl > i + 2)
              ? parsed.tokens.spanFromBytes(toks[i + 2].span.start, toks[*cl - 1].span.end).slice(sourceUtf8)
              : std::string_view{};
      const auto args = splitTopLevelComma(argSlice);
      if (args.empty()) continue;
      std::string recv = args[0];
      if (recv.starts_with('&')) recv = std::string(trimSv(std::string_view(recv).substr(1)));
      std::string rest;
      for (std::size_t k = 1; k < args.size(); ++k) {
        if (k > 1) rest += ", ";
        rest += args[k];
      }
      fe.edits.push_back(SpanEdit{
          parsed.tokens.spanFromBytes(toks[i].span.start, toks[*cl].span.end),
          recv + "." + fn.name + "(" + rest + ")",
      });
    }
    patch.title = QStringLiteral("Convert '%1' to Method on '%2'")
                      .arg(QString::fromStdString(fn.name), QString::fromStdString(targetStruct));
  } else {
    // Direction B: Container method -> free top-level `fn`.
    if (fn.enclosingContainerIndex >= parsed.containers.size()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InternalError, QStringLiteral("Enclosing container not found.")});
    }
    const auto& container = parsed.containers[fn.enclosingContainerIndex];
    const bool recvIsPtr = (!fn.params.empty() && fn.params[0].typeText.starts_with('*'));
    const std::string cIndent = lineIndentAt(sourceUtf8, container.fullSpan.start);
    const std::string freeFn = reindentBlock(fn.fullSpan.slice(sourceUtf8), cIndent, style, eol);

    const std::uint64_t remStart = lineStartOffset(sourceUtf8, fn.fullSpan.start);
    const std::uint64_t remEnd = lineEndWithNewline(sourceUtf8, fn.fullSpan.end);
    fe.edits.push_back(SpanEdit{SyntaxSpan{remStart, remEnd, 0, 0}, ""});
    fe.edits.push_back(SpanEdit{
        SyntaxSpan{container.fullSpan.end, container.fullSpan.end, 0, 0},
        std::string(eol) + std::string(eol) + freeFn,
    });

    // Rewrite `obj.foo(k)` -> `foo(&obj, k)` (or `foo(obj, k)` for value self).
    const auto& toks = parsed.tokens.tokens;
    for (std::size_t i = 2; i + 1 < toks.size(); ++i) {
      if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != fn.name) continue;
      if (fn.fullSpan.contains(toks[i].span)) continue;
      if (toks[i - 1].kind != TriviaTokenKind::Dot || toks[i - 2].kind != TriviaTokenKind::Identifier) continue;
      if (toks[i + 1].kind != TriviaTokenKind::LParen) continue;
      const auto cl = findMatchingDelimiter(parsed.tokens, i + 1);
      if (!cl.has_value()) continue;
      const std::string_view argSlice =
          (*cl > i + 2)
              ? parsed.tokens.spanFromBytes(toks[i + 2].span.start, toks[*cl - 1].span.end).slice(sourceUtf8)
              : std::string_view{};
      const std::string firstArg = (recvIsPtr ? "&" : "") + std::string(toks[i - 2].text(sourceUtf8));
      const std::string rebuilt = argSlice.empty()
                                      ? (fn.name + "(" + firstArg + ")")
                                      : (fn.name + "(" + firstArg + ", " + std::string(trimSv(argSlice)) + ")");
      fe.edits.push_back(SpanEdit{
          parsed.tokens.spanFromBytes(toks[i - 2].span.start, toks[*cl].span.end),
          rebuilt,
      });
    }
    patch.title = QStringLiteral("Convert Method '%1' to Free Function").arg(QString::fromStdString(fn.name));
  }

  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::zig
