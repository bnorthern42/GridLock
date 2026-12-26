/**
 * @file ZigIdiomsAndGenerators.cpp
 * @brief AST-backed Zig Fill Missing Struct Fields / Enum Switch Prongs,
 *        `catch unreachable` <-> `try`, Wrap/Unwrap Selection, Test Stub Generator,
 *        and Multi-Line / Single-Line Trailing-Comma List Toggle.
 */

#include "ZigStructuralRefactors.hpp"
#include "ZigCoreRefactorsInternal.hpp"

#include <unordered_set>

namespace gridlock::core::refactor::zig {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::zig::detail;

std::expected<PatchSet, RefactorError> planZigFillMissingFieldsOrProngs(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;

  // Case A: `switch (val) { .a => ..., }` -> fill missing enum variants!
  for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != "switch") continue;
    if (toks[i + 1].kind != TriviaTokenKind::LParen) continue;
    const auto scClose = findMatchingDelimiter(parsed.tokens, i + 1);
    if (!scClose.has_value() || *scClose + 1 >= toks.size() ||
        toks[*scClose + 1].kind != TriviaTokenKind::LBrace) {
      continue;
    }
    const auto bodyClose = findMatchingDelimiter(parsed.tokens, *scClose + 1);
    if (!bodyClose.has_value()) continue;
    const SyntaxSpan swSpan =
        parsed.tokens.spanFromBytes(toks[i].span.start, toks[*bodyClose].span.end);
    if (!swSpan.overlaps(selection) && !swSpan.contains(selection.start)) continue;

    // Resolve scrutinee type from enclosing function params/locals.
    const std::string scrut(trimSv(
        parsed.tokens.spanFromBytes(toks[i + 2].span.start, toks[*scClose - 1].span.end)
            .slice(sourceUtf8)));
    std::string enumTypeName;
    if (const auto fnIdx = parsed.enclosingFunctionIndex(toks[i].span.start)) {
      for (const auto& p : parsed.functions[*fnIdx].params) {
        if (p.name == scrut) { enumTypeName = p.typeText; break; }
      }
      if (enumTypeName.empty()) {
        for (const auto& loc : parsed.locals) {
          if (loc.enclosingFnIndex == *fnIdx && loc.name == scrut && !loc.typeSpan.isEmpty()) {
            enumTypeName = std::string(trimSv(loc.typeSpan.slice(sourceUtf8)));
            break;
          }
        }
      }
    }
    const ZigContainerInfo* enumDef = nullptr;
    for (const auto& c : parsed.containers) {
      if (c.containerKeyword == "enum" && (c.name == enumTypeName || enumTypeName.empty())) {
        enumDef = &c;
        if (c.name == enumTypeName) break;
      }
    }
    if (!enumDef || enumDef->enumVariants.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::Unsupported,
          QStringLiteral("No visible `enum` definition found for `switch` scrutinee '%1'.")
              .arg(QString::fromStdString(scrut))});
    }

    std::unordered_set<std::string> present;
    for (std::size_t k = *scClose + 2; k + 1 < *bodyClose; ++k) {
      if (toks[k].kind == TriviaTokenKind::Dot && toks[k + 1].kind == TriviaTokenKind::Identifier) {
        present.emplace(toks[k + 1].text(sourceUtf8));
      }
    }
    std::vector<std::string> missing;
    for (const auto& v : enumDef->enumVariants) {
      if (!present.contains(v)) missing.push_back("." + v + " => unreachable,");
    }
    if (missing.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("All variants of '%1' are already handled in `switch`.")
              .arg(QString::fromStdString(enumDef->name))});
    }

    const std::string_view eol = detectLineEnding(sourceUtf8);
    const std::string swIndent = lineIndentAt(sourceUtf8, toks[i].span.start);
    const std::string armIndent = swIndent + detectIndentation(sourceUtf8).unit();
    std::string ins;
    for (const auto& m : missing) ins += armIndent + m + std::string(eol);

    const std::uint64_t insPos = lineStartOffset(sourceUtf8, toks[*bodyClose].span.start);
    PatchSet patch;
    patch.title = QStringLiteral("Fill Missing `switch` Prongs for '%1'")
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

  // Case B: Struct literal `MyStruct{ .a = 1 }` -> fill missing fields with `.field = undefined`!
  // Pick the innermost (smallest span) struct literal matching `selection`, skipping function bodies.
  std::optional<std::size_t> bestNameTok;
  std::optional<std::size_t> bestCloseBrace;
  std::uint64_t bestLen = UINT64_MAX;
  for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i + 1].kind != TriviaTokenKind::LBrace) {
      continue;
    }
    // Skip return-type + fn-body (`fn foo() MyStruct { ... }`) and container decls (`struct {`).
    if (i > 0 && toks[i - 1].kind == TriviaTokenKind::RParen) continue;
    const std::string_view w = toks[i].text(sourceUtf8);
    if (isZigKeyword(w)) continue;
    const auto closeBrace = findMatchingDelimiter(parsed.tokens, i + 1);
    if (!closeBrace.has_value()) continue;
    const SyntaxSpan litSpan =
        parsed.tokens.spanFromBytes(toks[i].span.start, toks[*closeBrace].span.end);
    if (!litSpan.overlaps(selection) && !litSpan.contains(selection.start)) continue;
    if (litSpan.length() < bestLen) {
      bestLen = litSpan.length();
      bestNameTok = i;
      bestCloseBrace = *closeBrace;
    }
  }
  if (bestNameTok.has_value() && bestCloseBrace.has_value()) {
    const std::size_t i = *bestNameTok;
    const std::size_t closeBrace = *bestCloseBrace;
    const std::string structName(toks[i].text(sourceUtf8));
    const ZigContainerInfo* sDef = nullptr;
    for (const auto& c : parsed.containers) {
      if (c.name == structName && !c.fields.empty()) {
        sDef = &c;
        break;
      }
    }
    if (!sDef) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::Unsupported,
          QStringLiteral("Struct '%1' definition with fields was not found in this file.")
              .arg(QString::fromStdString(structName))});
    }

    std::unordered_set<std::string> present;
    for (std::size_t k = i + 2; k + 2 < closeBrace; ++k) {
      if (toks[k].kind == TriviaTokenKind::Dot && toks[k + 1].kind == TriviaTokenKind::Identifier &&
          toks[k + 2].kind == TriviaTokenKind::Operator && toks[k + 2].text(sourceUtf8) == "=") {
        present.emplace(toks[k + 1].text(sourceUtf8));
      }
    }
    std::vector<std::string> missing;
    for (const auto& f : sDef->fields) {
      if (!present.contains(f.name)) missing.push_back("." + f.name + " = undefined");
    }
    if (missing.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("All fields of '%1' are already initialized.")
              .arg(QString::fromStdString(structName))});
    }

    const bool hadExisting = (closeBrace > i + 2);
    const bool endsComma = (hadExisting && toks[closeBrace - 1].kind == TriviaTokenKind::Comma);
    std::string ins;
    if (hadExisting && !endsComma) ins += ", ";
    else if (hadExisting) ins += " ";
    for (std::size_t k = 0; k < missing.size(); ++k) {
      if (k > 0) ins += ", ";
      ins += missing[k];
    }
    const std::uint64_t insPos =
        hadExisting ? toks[closeBrace - 1].span.end : toks[closeBrace].span.start;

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
      QStringLiteral("Place cursor on a Zig struct literal or `switch` expression.")});
}

std::expected<PatchSet, RefactorError> planZigToggleCatchTry(std::string_view sourceUtf8,
                                                             const DocumentId& documentId,
                                                             const DocumentRevision& revision,
                                                             const SyntaxSpan& selection) {
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select `expr catch unreachable` or `try expr` to convert.")});
  }
  const std::string_view s = trimmed.slice(sourceUtf8);
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);

  PatchSet patch;
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  if (s.starts_with("try ")) {
    const std::string_view inner = trimSv(s.substr(4));
    patch.title = QStringLiteral("Convert `try` to `catch unreachable`");
    fe.edits.push_back(SpanEdit{trimmed, std::string(inner) + " catch unreachable"});
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  const std::size_t catchPos = s.rfind("catch unreachable");
  if (catchPos != std::string_view::npos &&
      trimSv(s.substr(catchPos)) == "catch unreachable") {
    if (const auto fnIdx = parsed.enclosingFunctionIndex(trimmed.start)) {
      if (!parsed.functions[*fnIdx].returnsErrorUnion) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Enclosing function '%1' does not return an error union (`!T`).")
                .arg(QString::fromStdString(parsed.functions[*fnIdx].name))});
      }
    }
    const std::string_view inner = trimSv(s.substr(0, catchPos));
    patch.title = QStringLiteral("Convert `catch unreachable` to `try`");
    fe.edits.push_back(SpanEdit{trimmed, "try " + std::string(inner)});
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  return std::unexpected(RefactorError{
      RefactorErrorCode::InvalidSelection,
      QStringLiteral("Selection must be `expr catch unreachable` or `try expr`.")});
}

std::expected<PatchSet, RefactorError> planZigWrapSelection(std::string_view sourceUtf8,
                                                            const DocumentId& documentId,
                                                            const DocumentRevision& revision,
                                                            const SyntaxSpan& selection,
                                                            std::string_view wrapperKind) {
  if (selection.isEmpty() || !selection.isValid() || selection.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Select Zig code to wrap.")});
  }
  const std::string_view inner = trimSv(selection.slice(sourceUtf8));
  const std::string indent = lineIndentAt(sourceUtf8, selection.start);
  const IndentationStyle style = detectIndentation(sourceUtf8);
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string bodyIndent = indent + style.unit();

  std::string wrapped;
  if (wrapperKind == "try") {
    wrapped = "try " + std::string(inner);
  } else if (wrapperKind == "defer") {
    wrapped = "defer " + std::string(inner);
  } else if (wrapperKind == "errdefer") {
    wrapped = "errdefer " + std::string(inner);
  } else if (wrapperKind == "if") {
    wrapped = "if (cond) {" + std::string(eol) + reindentBlock(inner, bodyIndent, style, eol) +
              std::string(eol) + indent + "}";
  } else if (wrapperKind == "while") {
    wrapped = "while (cond) {" + std::string(eol) + reindentBlock(inner, bodyIndent, style, eol) +
              std::string(eol) + indent + "}";
  } else if (wrapperKind == "for") {
    wrapped = "for (items) |item| {" + std::string(eol) +
              reindentBlock(inner, bodyIndent, style, eol) + std::string(eol) + indent + "}";
  } else if (wrapperKind == "switch") {
    wrapped = "switch (" + std::string(inner) + ") {" + std::string(eol) + bodyIndent +
              "else => unreachable," + std::string(eol) + indent + "}";
  } else if (wrapperKind == "comptime") {
    wrapped = "comptime {" + std::string(eol) + reindentBlock(inner, bodyIndent, style, eol) +
              std::string(eol) + indent + "}";
  } else if (wrapperKind == "blk") {
    wrapped = "blk: {" + std::string(eol) + bodyIndent + "break :blk " + std::string(inner) + ";" +
              std::string(eol) + indent + "}";
  } else {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("Unsupported Zig wrapper '%1'.")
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

std::expected<PatchSet, RefactorError> planZigUnwrapSelection(std::string_view sourceUtf8,
                                                              const DocumentId& documentId,
                                                              const DocumentRevision& revision,
                                                              const SyntaxSpan& selection) {
  if (selection.isEmpty() || !selection.isValid() || selection.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Select a Zig wrapper to unwrap.")});
  }
  const std::string_view s = trimSv(selection.slice(sourceUtf8));
  std::string_view inner;
  for (std::string_view pfx : {"try ", "defer ", "errdefer ", "comptime "}) {
    if (s.starts_with(pfx)) {
      inner = trimSv(s.substr(pfx.size()));
      break;
    }
  }
  if (inner.empty() && s.starts_with('{') && s.ends_with('}')) {
    inner = trimSv(s.substr(1, s.size() - 2));
  }
  if (inner.empty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selection is not a supported `try`, `defer`, `errdefer`, `comptime`, or `{ ... }` wrapper.")});
  }

  PatchSet patch;
  patch.title = QStringLiteral("Unwrap Zig Expression");
  patch.actionKind = ActionKind::Convert;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{selection, std::string(inner)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigGenerateTestStub(std::string_view sourceUtf8,
                                                               const DocumentId& documentId,
                                                               const DocumentRevision& revision,
                                                               const SyntaxSpan& selection) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto fnIdx = parsed.enclosingFunctionIndex(selection.start);
  if (!fnIdx.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor inside or on a Zig function to generate a `test` stub.")});
  }
  const ZigFnInfo& fn = parsed.functions[*fnIdx];
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string unit = detectIndentation(sourceUtf8).unit();

  std::string stub;
  stub.append(eol);
  stub.append(eol);
  stub += "test \"" + fn.name + "\" {" + std::string(eol);
  stub += unit + "// TODO: invoke `" + fn.name + "` and assert expected output" + std::string(eol);
  stub += unit + "try std.testing.expect(true);" + std::string(eol);
  stub += "}";

  const std::uint64_t insertAt =
      (fn.enclosingContainerIndex < parsed.containers.size())
          ? parsed.containers[fn.enclosingContainerIndex].fullSpan.end
          : fn.fullSpan.end;

  PatchSet patch;
  patch.title = QStringLiteral("Generate `test` Stub for '%1'").arg(QString::fromStdString(fn.name));
  patch.actionKind = ActionKind::Generate;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{insertAt, insertAt, 0, 0}, std::move(stub)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigToggleMultilineList(std::string_view sourceUtf8,
                                                                  const DocumentId& documentId,
                                                                  const DocumentRevision& revision,
                                                                  const SyntaxSpan& selection) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto& toks = parsed.tokens.tokens;
  std::optional<std::size_t> openIdx;
  std::optional<std::size_t> closeIdx;
  char openCh = '(';
  char closeCh = ')';

  for (std::size_t i = 0; i < toks.size(); ++i) {
    const bool isParen = (toks[i].kind == TriviaTokenKind::LParen);
    const bool isStructLit =
        (toks[i].kind == TriviaTokenKind::LBrace && i > 0 &&
         (toks[i - 1].kind == TriviaTokenKind::Dot || toks[i - 1].kind == TriviaTokenKind::Identifier));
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
        QStringLiteral("Place cursor inside a parenthesized list or struct literal `.{ ... }`.")});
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
    // Always include trailing comma on every element so `zig fmt` remains idempotent!
    for (const auto& it : items) {
      out += itemIndent + it + "," + std::string(eol);
    }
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

}  // namespace gridlock::core::refactor::zig
