/**
 * @file OdinIdiomsAndGenerators.cpp
 * @brief AST-backed Odin Fill Missing Enum Cases / Struct Fields, `#partial switch` toggle,
 *        Expand/Remove `using`, Positional <-> Named Arguments, `if !ok` -> `or_return`,
 *        Wrap/Unwrap, `@(test)` Stub Generator, and Multi-Line List Toggle.
 */

#include "OdinStructuralRefactors.hpp"
#include "OdinCoreRefactorsInternal.hpp"

#include <unordered_set>

namespace gridlock::core::refactor::odin {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::odin::detail;

std::expected<PatchSet, RefactorError> planOdinFillMissingCasesOrFields(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;

  // Case A: `switch c { case .Red: ... }` -> fill missing enum cases!
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != "switch") continue;
    std::size_t lb = i + 1;
    while (lb < toks.size() && toks[lb].kind != TriviaTokenKind::LBrace) ++lb;
    if (lb >= toks.size() || lb <= i + 1) continue;
    const auto rb = findMatchingDelimiter(parsed.tokens, lb);
    if (!rb.has_value()) continue;
    const SyntaxSpan swSpan = parsed.tokens.spanFromBytes(toks[i].span.start, toks[*rb].span.end);
    if (!swSpan.overlaps(selection) && !swSpan.contains(selection.start)) continue;

    const std::string scrut(trimSv(
        parsed.tokens.spanFromBytes(toks[i + 1].span.start, toks[lb - 1].span.end).slice(sourceUtf8)));
    std::string enumTypeName;
    if (const auto procIdx = parsed.enclosingProcIndex(toks[i].span.start)) {
      for (const auto& p : parsed.procs[*procIdx].params) {
        if (p.name == scrut) { enumTypeName = p.typeText; break; }
      }
      if (enumTypeName.empty()) {
        for (const auto& loc : parsed.locals) {
          if (loc.enclosingProcIndex == *procIdx && loc.name == scrut && !loc.typeSpan.isEmpty()) {
            enumTypeName = std::string(trimSv(loc.typeSpan.slice(sourceUtf8)));
            break;
          }
        }
      }
    }
    const OdinTypeDeclInfo* enumDef = nullptr;
    for (const auto& s : parsed.structs) {
      if (s.keyword == "enum" && (s.name == enumTypeName || enumTypeName.empty())) {
        enumDef = &s;
        if (s.name == enumTypeName) break;
      }
    }
    if (!enumDef || enumDef->enumVariants.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::Unsupported,
          QStringLiteral("No visible `enum` definition found for `switch` scrutinee '%1'.")
              .arg(QString::fromStdString(scrut))});
    }

    std::unordered_set<std::string> present;
    for (std::size_t k = lb + 1; k + 1 < *rb; ++k) {
      if (toks[k].kind == TriviaTokenKind::Dot && toks[k + 1].kind == TriviaTokenKind::Identifier) {
        present.emplace(toks[k + 1].text(sourceUtf8));
      }
    }
    std::vector<std::string> missing;
    for (const auto& v : enumDef->enumVariants) {
      if (!present.contains(v)) missing.push_back(v);
    }
    if (missing.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("All variants of '%1' are already handled in `switch`.")
              .arg(QString::fromStdString(enumDef->name))});
    }

    const std::string_view eol = detectLineEnding(sourceUtf8);
    const std::string swIndent = lineIndentAt(sourceUtf8, toks[i].span.start);
    const std::string bodyIndent = swIndent + detectIndentation(sourceUtf8).unit();
    std::string ins;
    for (const auto& v : missing) {
      ins += swIndent + "case ." + v + ":" + std::string(eol);
      ins += bodyIndent + "// TODO" + std::string(eol);
    }
    const std::uint64_t insPos = lineStartOffset(sourceUtf8, toks[*rb].span.start);

    PatchSet patch;
    patch.title = QStringLiteral("Fill Missing `switch` Cases for '%1'")
                      .arg(QString::fromStdString(enumDef->name));
    patch.actionKind = ActionKind::Generate;
    FileEdit fe;
    fe.kind = FileEditKind::Modify;
    fe.document = documentId;
    fe.expectedRevision = revision;
    fe.edits.push_back(SpanEdit{SyntaxSpan{insPos, insPos, 0, 0}, std::move(ins)});
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  // Case B: Struct literal `MyStruct{ x = 1 }` -> fill missing fields with `field = {}`!
  std::optional<std::size_t> bestName;
  std::optional<std::size_t> bestClose;
  std::uint64_t bestLen = UINT64_MAX;
  for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i + 1].kind != TriviaTokenKind::LBrace) {
      continue;
    }
    if (i > 0 && toks[i - 1].kind == TriviaTokenKind::Arrow) continue;
    if (isOdinKeyword(toks[i].text(sourceUtf8))) continue;
    const auto cl = findMatchingDelimiter(parsed.tokens, i + 1);
    if (!cl.has_value()) continue;
    const SyntaxSpan litSpan = parsed.tokens.spanFromBytes(toks[i].span.start, toks[*cl].span.end);
    if (!litSpan.overlaps(selection) && !litSpan.contains(selection.start)) continue;
    if (litSpan.length() < bestLen) {
      bestLen = litSpan.length();
      bestName = i;
      bestClose = *cl;
    }
  }
  if (bestName.has_value() && bestClose.has_value()) {
    const std::size_t i = *bestName;
    const std::size_t cl = *bestClose;
    const std::string structName(toks[i].text(sourceUtf8));
    const OdinTypeDeclInfo* sDef = nullptr;
    for (const auto& s : parsed.structs) {
      if (s.name == structName && !s.fields.empty()) { sDef = &s; break; }
    }
    if (!sDef) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::Unsupported,
          QStringLiteral("Struct '%1' definition was not found in this file.")
              .arg(QString::fromStdString(structName))});
    }
    std::unordered_set<std::string> present;
    for (std::size_t k = i + 2; k + 1 < cl; ++k) {
      if (toks[k].kind == TriviaTokenKind::Identifier &&
          toks[k + 1].kind == TriviaTokenKind::Operator && toks[k + 1].text(sourceUtf8) == "=") {
        present.emplace(toks[k].text(sourceUtf8));
      }
    }
    std::vector<std::string> missing;
    for (const auto& f : sDef->fields) {
      if (!present.contains(f.name)) missing.push_back(f.name + " = {}");
    }
    if (missing.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("All fields of '%1' are already initialized.")
              .arg(QString::fromStdString(structName))});
    }
    const bool hadExisting = (cl > i + 2);
    const bool endsComma = (hadExisting && toks[cl - 1].kind == TriviaTokenKind::Comma);
    std::string ins;
    if (hadExisting && !endsComma) ins += ", ";
    else if (hadExisting) ins += " ";
    for (std::size_t k = 0; k < missing.size(); ++k) {
      if (k > 0) ins += ", ";
      ins += missing[k];
    }
    const std::uint64_t insPos = hadExisting ? toks[cl - 1].span.end : toks[cl].span.start;

    PatchSet patch;
    patch.title = QStringLiteral("Fill Missing Fields of '%1'").arg(QString::fromStdString(structName));
    patch.actionKind = ActionKind::Generate;
    FileEdit fe;
    fe.kind = FileEditKind::Modify;
    fe.document = documentId;
    fe.expectedRevision = revision;
    fe.edits.push_back(SpanEdit{SyntaxSpan{insPos, insPos, 0, 0}, std::move(ins)});
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  return std::unexpected(RefactorError{
      RefactorErrorCode::InvalidSelection,
      QStringLiteral("Place cursor on an Odin `switch` or struct literal.")});
}

std::expected<PatchSet, RefactorError> planOdinTogglePartialSwitch(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != "switch") continue;
    if (toks[i].span.start > selection.end + 48 || toks[i].span.end + 48 < selection.start) continue;

    PatchSet patch;
    patch.title = QStringLiteral("Toggle `#partial switch`");
    patch.actionKind = ActionKind::Convert;
    FileEdit fe;
    fe.kind = FileEditKind::Modify;
    fe.document = documentId;
    fe.expectedRevision = revision;

    if (i >= 2 && toks[i - 2].kind == TriviaTokenKind::Operator && toks[i - 2].text(sourceUtf8) == "#" &&
        toks[i - 1].kind == TriviaTokenKind::Identifier && toks[i - 1].text(sourceUtf8) == "partial") {
      fe.edits.push_back(SpanEdit{SyntaxSpan{toks[i - 2].span.start, toks[i].span.start, 0, 0}, ""});
    } else {
      fe.edits.push_back(SpanEdit{SyntaxSpan{toks[i].span.start, toks[i].span.start, 0, 0}, "#partial "});
    }
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }
  return std::unexpected(RefactorError{
      RefactorErrorCode::InvalidSelection, QStringLiteral("Place cursor on a `switch` statement.")});
}

std::expected<PatchSet, RefactorError> planOdinExpandUsing(std::string_view sourceUtf8,
                                                           const DocumentId& documentId,
                                                           const DocumentRevision& revision,
                                                           const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto procIdx = parsed.enclosingProcIndex(selection.start);
  if (!procIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a `using` parameter or local declaration inside a `proc`.")});
  }
  const OdinProcInfo& proc = parsed.procs[*procIdx];

  std::string varName;
  std::string typeName;
  SyntaxSpan usingDeclSpan;
  for (const auto& p : proc.params) {
    if (p.isUsing && (p.span.overlaps(selection) || p.span.contains(selection.start))) {
      varName = p.name;
      typeName = p.typeText;
      usingDeclSpan = p.span;
      break;
    }
  }
  if (varName.empty()) {
    for (const auto& loc : parsed.locals) {
      if (loc.enclosingProcIndex == *procIdx && loc.isUsing &&
          (loc.stmtSpan.overlaps(selection) || loc.stmtSpan.contains(selection.start))) {
        varName = loc.name;
        typeName = std::string(trimSv(loc.typeSpan.slice(sourceUtf8)));
        usingDeclSpan = loc.stmtSpan;
        break;
      }
    }
  }
  if (varName.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("No `using` parameter or local found at cursor.")});
  }

  // Strip leading `^` pointer from struct type name.
  std::string_view cleanType = trimSv(typeName);
  if (cleanType.starts_with('^')) cleanType = trimSv(cleanType.substr(1));

  const OdinTypeDeclInfo* sDef = nullptr;
  for (const auto& s : parsed.structs) {
    if (s.name == cleanType && !s.fields.empty()) { sDef = &s; break; }
  }
  if (!sDef) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Struct '%1' definition was not found in this file.")
            .arg(QString::fromUtf8(cleanType.data(), static_cast<qsizetype>(cleanType.size())))});
  }

  std::unordered_set<std::string> fieldNames;
  for (const auto& f : sDef->fields) fieldNames.insert(f.name);

  PatchSet patch;
  patch.title = QStringLiteral("Expand `using %1`").arg(QString::fromStdString(varName));
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  // Remove `using ` keyword from declaration span.
  const std::string_view declSlice = usingDeclSpan.slice(sourceUtf8);
  const std::size_t uPos = declSlice.find("using");
  if (uPos != std::string_view::npos) {
    std::uint64_t delStart = usingDeclSpan.start + uPos;
    std::uint64_t delEnd = delStart + 5;
    while (delEnd < sourceUtf8.size() && sourceUtf8[delEnd] == ' ') ++delEnd;
    fe.edits.push_back(SpanEdit{SyntaxSpan{delStart, delEnd, 0, 0}, ""});
  }

  // Qualify bare references to `sDef`'s fields inside `proc.bodySpan` as `varName.field`.
  const auto& toks = parsed.tokens.tokens;
  for (std::size_t i = 0; i < toks.size(); ++i) {
    if (!proc.bodySpan.contains(toks[i].span)) continue;
    if (toks[i].kind != TriviaTokenKind::Identifier) continue;
    if (i > 0 && toks[i - 1].kind == TriviaTokenKind::Dot) continue;
    const std::string w(toks[i].text(sourceUtf8));
    if (!fieldNames.contains(w)) continue;
    // Skip struct literal field keys (`x = ...`) or local declarations (`x := ...`).
    if (i + 1 < toks.size() && toks[i + 1].kind == TriviaTokenKind::Operator &&
        (toks[i + 1].text(sourceUtf8) == ":=" || toks[i + 1].text(sourceUtf8) == "::")) {
      continue;
    }
    fe.edits.push_back(SpanEdit{toks[i].span, varName + "." + w});
  }
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planOdinToggleNamedArgs(std::string_view sourceUtf8,
                                                               const DocumentId& documentId,
                                                               const DocumentRevision& revision,
                                                               const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> calleeIdx;
  std::optional<std::size_t> closeParen;
  for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i + 1].kind != TriviaTokenKind::LParen) {
      continue;
    }
    const auto cl = findMatchingDelimiter(parsed.tokens, i + 1);
    if (!cl.has_value()) continue;
    const SyntaxSpan cSpan = parsed.tokens.spanFromBytes(toks[i].span.start, toks[*cl].span.end);
    if (cSpan.overlaps(selection) || cSpan.contains(selection.start)) {
      calleeIdx = i;
      closeParen = *cl;
      break;
    }
  }
  if (!calleeIdx.has_value() || !closeParen.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Place cursor on an Odin proc call.")});
  }
  const std::string calleeName(toks[*calleeIdx].text(sourceUtf8));
  const OdinProcInfo* calleeProc = nullptr;
  for (const auto& pr : parsed.procs) {
    if (pr.name == calleeName) { calleeProc = &pr; break; }
  }
  if (!calleeProc) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Procedure '%1' definition was not found in this file.")
            .arg(QString::fromStdString(calleeName))});
  }

  const std::string_view argsSlice =
      (*closeParen > *calleeIdx + 2)
          ? parsed.tokens
                .spanFromBytes(toks[*calleeIdx + 2].span.start, toks[*closeParen - 1].span.end)
                .slice(sourceUtf8)
          : std::string_view{};
  const auto args = splitTopLevelComma(argsSlice);
  if (args.empty() || args.size() > calleeProc->params.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot toggle named arguments: argument count mismatch.")});
  }

  bool anyNamed = false;
  for (const auto& a : args) {
    const TokenStream ts = tokenizeWithTrivia(a, SyntaxLexProfile::odin());
    if (ts.tokens.size() >= 3 && ts.tokens[0].kind == TriviaTokenKind::Identifier &&
        ts.tokens[1].kind == TriviaTokenKind::Operator && ts.tokens[1].text(a) == "=") {
      anyNamed = true;
      break;
    }
  }

  std::string rebuilt = "(";
  for (std::size_t i = 0; i < args.size(); ++i) {
    if (i > 0) rebuilt += ", ";
    const TokenStream ts = tokenizeWithTrivia(args[i], SyntaxLexProfile::odin());
    const bool isNamed =
        (ts.tokens.size() >= 3 && ts.tokens[0].kind == TriviaTokenKind::Identifier &&
         ts.tokens[1].kind == TriviaTokenKind::Operator && ts.tokens[1].text(args[i]) == "=");
    if (anyNamed) {
      rebuilt += isNamed
                     ? std::string(trimSv(std::string_view(args[i]).substr(
                           static_cast<std::size_t>(ts.tokens[1].span.end))))
                     : args[i];
    } else {
      rebuilt += calleeProc->params[i].name + " = " + args[i];
    }
  }
  rebuilt += ")";

  PatchSet patch;
  patch.title = anyNamed ? QStringLiteral("Convert to Positional Arguments")
                         : QStringLiteral("Convert to Named Arguments");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{
      parsed.tokens.spanFromBytes(toks[*calleeIdx + 1].span.start, toks[*closeParen].span.end),
      std::move(rebuilt),
  });
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planOdinConvertIfNotOkToOrReturn(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select `v, ok := call()\\nif !ok { return }` to convert to `or_return`.")});
  }
  const std::string_view s = trimmed.slice(sourceUtf8);
  const std::size_t ifPos = s.find("if !");
  const std::size_t assignPos = s.find(":=");
  if (ifPos == std::string_view::npos || assignPos == std::string_view::npos || assignPos > ifPos) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selection must contain `v, ok := expr` followed by `if !ok { return ... }`.")});
  }
  const std::string_view lhs = trimSv(s.substr(0, assignPos));
  const std::size_t comma = lhs.rfind(',');
  if (comma == std::string_view::npos) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Expected `val, ok := expr` pattern.")});
  }
  const std::string_view valName = trimSv(lhs.substr(0, comma));
  const std::string_view callExpr = trimSv(s.substr(assignPos + 2, ifPos - assignPos - 2));
  const std::string out = std::string(valName) + " := " + std::string(callExpr) + " or_return";

  PatchSet patch;
  patch.title = QStringLiteral("Convert `if !ok` to `or_return`");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{trimmed, out});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planOdinWrapSelection(std::string_view sourceUtf8,
                                                             const DocumentId& documentId,
                                                             const DocumentRevision& revision,
                                                             const SyntaxSpan& selection,
                                                             std::string_view wrapperKind) {
  if (selection.isEmpty() || !selection.isValid() || selection.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Select Odin code to wrap.")});
  }
  const std::string_view inner = trimSv(selection.slice(sourceUtf8));
  const std::string indent = lineIndentAt(sourceUtf8, selection.start);
  const IndentationStyle style = detectIndentation(sourceUtf8);
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string bodyIndent = indent + style.unit();

  std::string wrapped;
  if (wrapperKind == "defer") {
    wrapped = "defer " + std::string(inner);
  } else if (wrapperKind == "defer_if") {
    wrapped = "defer if cond {" + std::string(eol) + reindentBlock(inner, bodyIndent, style, eol) +
              std::string(eol) + indent + "}";
  } else if (wrapperKind == "or_else") {
    wrapped = std::string(inner) + " or_else {}";
  } else if (wrapperKind == "if") {
    wrapped = "if cond {" + std::string(eol) + reindentBlock(inner, bodyIndent, style, eol) +
              std::string(eol) + indent + "}";
  } else if (wrapperKind == "when") {
    wrapped = "when cond {" + std::string(eol) + reindentBlock(inner, bodyIndent, style, eol) +
              std::string(eol) + indent + "}";
  } else if (wrapperKind == "for") {
    wrapped = "for item in items {" + std::string(eol) +
              reindentBlock(inner, bodyIndent, style, eol) + std::string(eol) + indent + "}";
  } else if (wrapperKind == "switch") {
    wrapped = "switch " + std::string(inner) + " {" + std::string(eol) + indent + "case:" +
              std::string(eol) + bodyIndent + "// TODO" + std::string(eol) + indent + "}";
  } else {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("Unsupported Odin wrapper '%1'.")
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

std::expected<PatchSet, RefactorError> planOdinUnwrapSelection(std::string_view sourceUtf8,
                                                               const DocumentId& documentId,
                                                               const DocumentRevision& revision,
                                                               const SyntaxSpan& selection) {
  if (selection.isEmpty() || !selection.isValid() || selection.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Select an Odin wrapper to unwrap.")});
  }
  const std::string_view s = trimSv(selection.slice(sourceUtf8));
  std::string_view inner;
  if (s.starts_with("defer ")) inner = trimSv(s.substr(6));
  else if (const std::size_t oe = s.rfind(" or_else "); oe != std::string_view::npos) {
    inner = trimSv(s.substr(0, oe));
  } else if (s.starts_with('{') && s.ends_with('}')) {
    inner = trimSv(s.substr(1, s.size() - 2));
  }
  if (inner.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selection is not a supported `defer`, `or_else`, or `{ ... }` wrapper.")});
  }

  PatchSet patch;
  patch.title = QStringLiteral("Unwrap Odin Expression");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{selection, std::string(inner)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planOdinGenerateTestStub(std::string_view sourceUtf8,
                                                                const DocumentId& documentId,
                                                                const DocumentRevision& revision,
                                                                const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto procIdx = parsed.enclosingProcIndex(selection.start);
  if (!procIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on an Odin procedure to generate an `@(test)` stub.")});
  }
  const OdinProcInfo& proc = parsed.procs[*procIdx];
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string unit = detectIndentation(sourceUtf8).unit();

  std::string stub;
  stub.append(eol);
  stub.append(eol);
  stub += "@(test)" + std::string(eol);
  stub += "test_" + proc.name + " :: proc(t: ^testing.T) {" + std::string(eol);
  stub += unit + "_ = t" + std::string(eol);
  stub += unit + "// TODO: invoke `" + proc.name + "` and assert with testing.expect" + std::string(eol);
  stub += "}";

  PatchSet patch;
  patch.title = QStringLiteral("Generate `@(test)` Stub for '%1'").arg(QString::fromStdString(proc.name));
  patch.actionKind = ActionKind::Generate;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{proc.fullSpan.end, proc.fullSpan.end, 0, 0}, std::move(stub)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planOdinToggleMultilineList(std::string_view sourceUtf8,
                                                                   const DocumentId& documentId,
                                                                   const DocumentRevision& revision,
                                                                   const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> openIdx;
  std::optional<std::size_t> closeIdx;
  char openCh = '(';
  char closeCh = ')';

  for (std::size_t i = 0; i < toks.size(); ++i) {
    const bool isParen = (toks[i].kind == TriviaTokenKind::LParen);
    const bool isStructLit =
        (toks[i].kind == TriviaTokenKind::LBrace && i > 0 &&
         toks[i - 1].kind == TriviaTokenKind::Identifier && !isOdinKeyword(toks[i - 1].text(sourceUtf8)));
    if (!isParen && !isStructLit) continue;
    const auto cl = findMatchingDelimiter(parsed.tokens, i);
    if (!cl.has_value()) continue;
    const SyntaxSpan span = parsed.tokens.spanFromBytes(toks[i].span.start, toks[*cl].span.end);
    if (span.contains(selection.start)) {
      openIdx = i;
      closeIdx = *cl;
      openCh = isParen ? '(' : '{';
      closeCh = isParen ? ')' : '}';
    }
  }
  if (!openIdx.has_value() || !closeIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor inside a parenthesized list or struct literal.")});
  }

  const SyntaxSpan span =
      parsed.tokens.spanFromBytes(toks[*openIdx].span.start, toks[*closeIdx].span.end);
  const std::string_view raw = span.slice(sourceUtf8);
  const std::string_view inner =
      (raw.size() >= 2) ? trimSv(raw.substr(1, raw.size() - 2)) : std::string_view{};
  const auto items = splitTopLevelComma(inner);

  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string indent = lineIndentAt(sourceUtf8, span.start);
  const std::string itemIndent = indent + detectIndentation(sourceUtf8).unit();

  std::string out;
  if (raw.find('\n') != std::string_view::npos) {
    out.push_back(openCh);
    if (openCh == '{') out.push_back(' ');
    for (std::size_t i = 0; i < items.size(); ++i) {
      if (i > 0) out += ", ";
      out += items[i];
    }
    if (openCh == '{') out.push_back(' ');
    out.push_back(closeCh);
  } else {
    out.push_back(openCh);
    out.append(eol);
    for (const auto& it : items) out += itemIndent + it + "," + std::string(eol);
    out += indent;
    out.push_back(closeCh);
  }

  PatchSet patch;
  patch.title = QStringLiteral("Toggle Multi-Line / Single-Line List");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{span, std::move(out)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::odin
