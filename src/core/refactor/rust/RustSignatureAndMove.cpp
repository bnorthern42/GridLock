/**
 * @file RustSignatureAndMove.cpp
 * @brief AST-backed Rust Change Signature, Move Item Up/Down, Move Item to Sibling Module,
 *        and Free `fn` <-> `impl` Method conversion engines.
 */

#include "RustStructuralRefactors.hpp"

#include "../ast/CodeFormatHelpers.hpp"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace gridlock::core::refactor::rust {

using namespace gridlock::core::refactor::ast;

namespace {

[[nodiscard]] std::string_view trimSv(std::string_view s) noexcept {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

[[nodiscard]] std::vector<std::string> splitCallArgs(std::string_view argsText) {
  std::vector<std::string> out;
  int p = 0, b = 0, br = 0, a = 0;
  std::size_t start = 0;
  for (std::size_t i = 0; i < argsText.size(); ++i) {
    const char c = argsText[i];
    if (c == '(') ++p;
    else if (c == ')' && p > 0) --p;
    else if (c == '[') ++b;
    else if (c == ']' && b > 0) --b;
    else if (c == '{') ++br;
    else if (c == '}' && br > 0) --br;
    else if (c == '<') ++a;
    else if (c == '>' && a > 0) --a;
    else if (c == ',' && p == 0 && b == 0 && br == 0 && a == 0) {
      const std::string_view chunk = trimSv(argsText.substr(start, i - start));
      if (!chunk.empty()) out.emplace_back(chunk);
      start = i + 1;
    }
  }
  const std::string_view tail = trimSv(argsText.substr(start));
  if (!tail.empty()) out.emplace_back(tail);
  return out;
}

[[nodiscard]] std::uint64_t lineStartAt(std::string_view src, std::uint64_t off) noexcept {
  std::uint64_t p = (off <= src.size()) ? off : src.size();
  while (p > 0 && src[p - 1] != '\n') --p;
  return p;
}

[[nodiscard]] std::uint64_t lineEndIncludingNewline(std::string_view src, std::uint64_t off) noexcept {
  std::uint64_t p = (off <= src.size()) ? off : src.size();
  while (p < src.size() && src[p] != '\n') ++p;
  if (p < src.size() && src[p] == '\n') ++p;
  return p;
}

[[nodiscard]] std::string stripReceiverPrefix(std::string_view ty, bool* outIsRef, bool* outIsMut) {
  if (outIsRef) *outIsRef = false;
  if (outIsMut) *outIsMut = false;
  std::string_view s = trimSv(ty);
  if (s.starts_with("&mut ")) {
    if (outIsRef) *outIsRef = true;
    if (outIsMut) *outIsMut = true;
    s = trimSv(s.substr(5));
  } else if (s.starts_with('&')) {
    if (outIsRef) *outIsRef = true;
    s = trimSv(s.substr(1));
    if (s.starts_with('\'')) {
      const std::size_t sp = s.find(' ');
      if (sp != std::string_view::npos) s = trimSv(s.substr(sp + 1));
    }
    if (s.starts_with("mut ")) {
      if (outIsMut) *outIsMut = true;
      s = trimSv(s.substr(4));
    }
  }
  // Strip trailing generics `<...>` for type name matching if needed.
  const std::size_t lt = s.find('<');
  return std::string(trimSv(lt == std::string_view::npos ? s : s.substr(0, lt)));
}

void rewriteCallSitesInFile(const RustParsedFile& parsed,
                            std::string_view src,
                            const std::string& fnName,
                            const RustFnInfo* skipDefFn,
                            const std::vector<RustParamSpec>& newParams,
                            FileEdit& outEdit) {
  const auto& toks = parsed.tokens.tokens;
  for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
    if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(src) != fnName) continue;
    if (skipDefFn && skipDefFn->nameSpan == toks[i].span) continue;
    if (toks[i + 1].kind != TriviaTokenKind::LParen) continue;
    if (i > 0 && toks[i - 1].kind == TriviaTokenKind::Identifier && toks[i - 1].text(src) == "fn") {
      continue;
    }
    const auto cl = findMatchingDelimiter(parsed.tokens, i + 1);
    if (!cl.has_value()) continue;

    const std::string_view innerArgs =
        (*cl > i + 2)
            ? parsed.tokens.spanFromBytes(toks[i + 2].span.start, toks[*cl - 1].span.end).slice(src)
            : std::string_view{};
    const std::vector<std::string> oldArgs = splitCallArgs(innerArgs);

    std::string rebuilt = "(";
    for (std::size_t k = 0; k < newParams.size(); ++k) {
      if (k > 0) rebuilt += ", ";
      const auto& spec = newParams[k];
      if (spec.originalIndex >= 0 && static_cast<std::size_t>(spec.originalIndex) < oldArgs.size()) {
        rebuilt += oldArgs[static_cast<std::size_t>(spec.originalIndex)];
      } else {
        rebuilt += spec.defaultCallArg.empty() ? std::string("todo!()") : spec.defaultCallArg;
      }
    }
    rebuilt += ")";
    outEdit.edits.push_back(SpanEdit{
        parsed.tokens.spanFromBytes(toks[i + 1].span.start, toks[*cl].span.end),
        std::move(rebuilt),
    });
  }
}

}  // namespace

std::expected<PatchSet, RefactorError> planRustChangeSignature(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    const RustSignatureChange& change,
    const std::vector<RustSiblingFile>& siblingFiles) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto fnIdxOpt = parsed.enclosingFunctionIndex(selection.start);
  if (!fnIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Rust function declaration to change its signature.")});
  }
  const RustFnInfo& fn = parsed.functions[*fnIdxOpt];
  if (fn.paramsSpan.isEmpty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Function '%1' has no editable parameter list.").arg(QString::fromStdString(fn.name))});
  }

  // Validate parameter names and map renamed params inside body.
  std::unordered_map<std::string, std::string> bodyParamRenames;
  std::string newParamList = "(";
  for (std::size_t i = 0; i < change.newParams.size(); ++i) {
    const auto& spec = change.newParams[i];
    if (i > 0) newParamList += ", ";
    if (spec.originalIndex >= 0 && static_cast<std::size_t>(spec.originalIndex) < fn.params.size()) {
      const auto& orig = fn.params[static_cast<std::size_t>(spec.originalIndex)];
      const std::string nm = spec.name.empty() ? orig.name : spec.name;
      const std::string ty = spec.typeText.empty() ? orig.typeText : spec.typeText;
      if (!orig.isSelf && !isValidRustIdentifier(nm)) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidArguments,
            QStringLiteral("Invalid Rust parameter name '%1'.").arg(QString::fromStdString(nm))});
      }
      if (orig.isSelf) {
        newParamList += ty;
      } else {
        newParamList += (orig.isMut ? "mut " : "") + nm + ": " + ty;
        if (nm != orig.name) bodyParamRenames[orig.name] = nm;
      }
    } else {
      if (!isValidRustIdentifier(spec.name) || spec.typeText.empty()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::InvalidArguments,
            QStringLiteral("Added parameters require a valid Rust name and explicit type.")});
      }
      newParamList += spec.name + ": " + spec.typeText;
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

  // 1. Visibility toggle.
  if (change.makePublic.has_value()) {
    if (*change.makePublic && fn.visSpan.isEmpty()) {
      const std::uint64_t kwStart = fn.attrsSpan.isEmpty() ? fn.fullSpan.start : fn.attrsSpan.end;
      std::uint64_t pos = kwStart;
      while (pos < sourceUtf8.size() && (sourceUtf8[pos] == ' ' || sourceUtf8[pos] == '\t' ||
                                         sourceUtf8[pos] == '\r' || sourceUtf8[pos] == '\n')) {
        ++pos;
      }
      fe.edits.push_back(SpanEdit{SyntaxSpan{pos, pos, 0, 0}, "pub "});
    } else if (!*change.makePublic && !fn.visSpan.isEmpty()) {
      std::uint64_t delEnd = fn.visSpan.end;
      while (delEnd < sourceUtf8.size() && sourceUtf8[delEnd] == ' ') ++delEnd;
      fe.edits.push_back(SpanEdit{SyntaxSpan{fn.visSpan.start, delEnd, 0, 0}, ""});
    }
  }

  // 2. Replace parameter list & optional return type.
  fe.edits.push_back(SpanEdit{fn.paramsSpan, std::move(newParamList)});
  if (change.newReturnType.has_value() && !fn.returnTypeSpan.isEmpty()) {
    fe.edits.push_back(SpanEdit{fn.returnTypeSpan, *change.newReturnType});
  }

  // 3. Rename renamed parameters inside function body.
  if (!bodyParamRenames.empty() && !fn.bodySpan.isEmpty()) {
    for (const SymbolReference& ref : parsed.scopeGraph.references()) {
      if (ref.isMemberField || !fn.bodySpan.contains(ref.span)) continue;
      const auto it = bodyParamRenames.find(ref.name);
      if (it != bodyParamRenames.end()) {
        fe.edits.push_back(SpanEdit{ref.span, it->second});
      }
    }
  }

  // 4. Rewrite call sites in current file + sibling files.
  rewriteCallSitesInFile(parsed, sourceUtf8, fn.name, &fn, change.newParams, fe);
  patch.fileEdits.push_back(std::move(fe));

  for (const RustSiblingFile& sib : siblingFiles) {
    const RustParsedFile sibParsed = parseRustFile(sib.sourceUtf8);
    FileEdit sibEdit;
    sibEdit.kind = FileEditKind::Modify;
    sibEdit.document = sib.document;
    sibEdit.expectedRevision = sib.revision;
    rewriteCallSitesInFile(sibParsed, sib.sourceUtf8, fn.name, nullptr, change.newParams, sibEdit);
    if (!sibEdit.edits.empty()) patch.fileEdits.push_back(std::move(sibEdit));
  }
  return patch;
}

std::expected<PatchSet, RefactorError> planRustMoveItemUpDown(std::string_view sourceUtf8,
                                                              const DocumentId& documentId,
                                                              const DocumentRevision& revision,
                                                              const SyntaxSpan& selection,
                                                              bool moveUp) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto idxOpt = parsed.itemIndexAtOffset(selection.start);
  if (!idxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor inside a top-level Rust item to move.")});
  }
  const std::size_t idx = *idxOpt;
  if (moveUp && idx == 0) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Item is already the first top-level item.")});
  }
  if (!moveUp && idx + 1 >= parsed.items.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Item is already the last top-level item.")});
  }
  const std::size_t aIdx = moveUp ? (idx - 1) : idx;
  const std::size_t bIdx = aIdx + 1;
  const SyntaxSpan spanA = parsed.items[aIdx].fullSpan;
  const SyntaxSpan spanB = parsed.items[bIdx].fullSpan;

  PatchSet patch;
  patch.title = moveUp ? QStringLiteral("Move Item Up") : QStringLiteral("Move Item Down");
  patch.actionKind = ActionKind::Move;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{spanA, std::string(spanB.slice(sourceUtf8))});
  fe.edits.push_back(SpanEdit{spanB, std::string(spanA.slice(sourceUtf8))});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustMoveItemToModule(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    const QString& moduleName,
    std::optional<std::string> existingTargetModuleContent) {
  const std::string modName = moduleName.trimmed().toStdString();
  if (!isValidRustIdentifier(modName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Rust module name.").arg(moduleName)});
  }
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto idxOpt = parsed.itemIndexAtOffset(selection.start);
  if (!idxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a top-level Rust item to move to a sibling module.")});
  }

  const RustItemInfo& item = parsed.items[*idxOpt];
  const std::string_view eol = detectLineEnding(sourceUtf8);

  // Extract item text and upgrade private visibility to `pub(crate)` so originating module can call it!
  std::string itemText(item.fullSpan.slice(sourceUtf8));
  if (item.visSpan.isEmpty() && item.kind != AstNodeKind::ImplOrBlock &&
      !item.keywordSpan.isEmpty() && item.keywordSpan.start >= item.fullSpan.start) {
    const std::size_t relKw = static_cast<std::size_t>(item.keywordSpan.start - item.fullSpan.start);
    itemText.insert(relKw, "pub(crate) ");
  }
  if (!itemText.ends_with('\n')) itemText.append(eol);

  const QFileInfo srcFi(documentId.filePath);
  const QString siblingPath =
      QDir(srcFi.absolutePath()).filePath(QString::fromStdString(modName) + QStringLiteral(".rs"));

  PatchSet patch;
  patch.title = QStringLiteral("Move '%1' to module '%2'")
                    .arg(QString::fromStdString(item.name), QString::fromStdString(modName));
  patch.actionKind = ActionKind::Move;
  patch.requiresPreview = true;

  // 1. Source file edits: remove item, insert `mod <name>;` + `use <name>::<item>;` if absent.
  FileEdit srcEdit;
  srcEdit.kind = FileEditKind::Modify;
  srcEdit.document = documentId;
  srcEdit.expectedRevision = revision;

  const std::uint64_t remStart = lineStartAt(sourceUtf8, item.fullSpan.start);
  const std::uint64_t remEnd = lineEndIncludingNewline(sourceUtf8, item.fullSpan.end);
  srcEdit.edits.push_back(SpanEdit{SyntaxSpan{remStart, remEnd, 0, 0}, ""});

  const std::string modDecl = "mod " + modName + ";";
  const std::string useDecl =
      item.name.empty() ? std::string() : ("use " + modName + "::" + item.name + ";");
  std::string headerInsert;
  if (sourceUtf8.find(modDecl) == std::string_view::npos) {
    headerInsert += modDecl;
    headerInsert.append(eol);
  }
  if (!useDecl.empty() && sourceUtf8.find(useDecl) == std::string_view::npos) {
    headerInsert += useDecl;
    headerInsert.append(eol);
  }
  if (!headerInsert.empty()) {
    const std::uint64_t insAt = parsed.moduleItemInsertionOffset();
    srcEdit.edits.push_back(SpanEdit{SyntaxSpan{insAt, insAt, 0, 0}, std::move(headerInsert)});
  }
  patch.fileEdits.push_back(std::move(srcEdit));

  // 2. Sibling module file edit (CreateFile or append to existing file).
  if (existingTargetModuleContent.has_value()) {
    FileEdit dstEdit;
    dstEdit.kind = FileEditKind::Modify;
    dstEdit.document = DocumentId::fromPath(siblingPath);
    const std::uint64_t endOff = static_cast<std::uint64_t>(existingTargetModuleContent->size());
    std::string appendPayload;
    if (!existingTargetModuleContent->empty() && !existingTargetModuleContent->ends_with('\n')) {
      appendPayload.append(eol);
    }
    appendPayload.append(eol);
    appendPayload += itemText;
    dstEdit.edits.push_back(SpanEdit{SyntaxSpan{endOff, endOff, 0, 0}, std::move(appendPayload)});
    patch.fileEdits.push_back(std::move(dstEdit));
  } else {
    FileEdit createEdit;
    createEdit.kind = FileEditKind::CreateFile;
    createEdit.document = DocumentId::fromPath(siblingPath);
    createEdit.initialContentUtf8 =
        QByteArray(itemText.data(), static_cast<qsizetype>(itemText.size()));
    patch.fileEdits.push_back(std::move(createEdit));
  }
  return patch;
}

std::expected<PatchSet, RefactorError> planRustConvertFnMethod(std::string_view sourceUtf8,
                                                               const DocumentId& documentId,
                                                               const DocumentRevision& revision,
                                                               const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto fnIdxOpt = parsed.enclosingFunctionIndex(selection.start);
  if (!fnIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Rust function or method to convert.")});
  }
  const RustFnInfo& fn = parsed.functions[*fnIdxOpt];
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const IndentationStyle indentStyle = detectIndentation(sourceUtf8);

  PatchSet patch;
  patch.actionKind = ActionKind::Convert;
  patch.requiresPreview = true;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  // Direction A: Free function `fn f(v: &T, k: i32)` -> `impl T { fn f(&self, k: i32) }` + `f(&p, 4)` -> `p.f(4)`!
  if (!fn.isMethod) {
    if (fn.params.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("Free function '%1' needs at least one receiver parameter to convert to a method.")
              .arg(QString::fromStdString(fn.name))});
    }
    const RustParamInfo& p0 = fn.params.front();
    bool isRef = false, isMut = false;
    const std::string targetType = stripReceiverPrefix(p0.typeText, &isRef, &isMut);
    if (targetType.empty() || !isValidRustIdentifier(targetType)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("First parameter type '%1' cannot form an inherent impl target.")
              .arg(QString::fromStdString(p0.typeText))});
    }
    const std::string receiver = isRef ? (isMut ? "&mut self" : "&self") : (p0.isMut ? "mut self" : "self");

    std::string newParams = "(" + receiver;
    for (std::size_t i = 1; i < fn.params.size(); ++i) {
      newParams += ", " + std::string(trimSv(fn.params[i].span.slice(sourceUtf8)));
    }
    newParams += ")";

    // Replace `p0.name` with `self` inside `fn.bodySpan`.
    std::string newBody(fn.bodySpan.slice(sourceUtf8));
    {
      const TokenStream bts = tokenizeWithTrivia(newBody, SyntaxLexProfile::rust());
      std::vector<SpanEdit> bEdits;
      for (std::size_t i = 0; i < bts.tokens.size(); ++i) {
        if (bts.tokens[i].kind == TriviaTokenKind::Identifier &&
            bts.tokens[i].text(newBody) == p0.name &&
            !(i > 0 && bts.tokens[i - 1].kind == TriviaTokenKind::Dot)) {
          bEdits.push_back(SpanEdit{bts.tokens[i].span, "self"});
        }
      }
      PatchSet tmp;
      FileEdit tfe;
      tfe.kind = FileEditKind::Modify;
      tfe.edits = std::move(bEdits);
      tmp.fileEdits.push_back(std::move(tfe));
      if (const auto r = tmp.applyToString(newBody, {}, {}); r.has_value()) newBody = *r;
    }

    std::string methodHdr;
    if (!fn.visSpan.isEmpty()) methodHdr += std::string(fn.visSpan.slice(sourceUtf8)) + " ";
    if (fn.isAsync) methodHdr += "async ";
    if (fn.isUnsafe) methodHdr += "unsafe ";
    if (fn.isConst) methodHdr += "const ";
    methodHdr += "fn " + fn.name + std::string(fn.genericsSpan.slice(sourceUtf8)) + newParams;
    if (!fn.returnTypeSpan.isEmpty()) {
      methodHdr += " -> " + std::string(trimSv(fn.returnTypeSpan.slice(sourceUtf8)));
    }
    methodHdr += " " + newBody;

    const std::string reindMethod = reindentBlock(methodHdr, indentStyle.unit(), indentStyle, eol);
    std::string implBlock = "impl " + targetType + " {";
    implBlock.append(eol);
    implBlock += reindMethod;
    if (!implBlock.ends_with('\n')) implBlock.append(eol);
    implBlock += "}";

    patch.title = QStringLiteral("Convert '%1' to `impl %2` Method")
                      .arg(QString::fromStdString(fn.name), QString::fromStdString(targetType));
    fe.edits.push_back(SpanEdit{fn.fullSpan, std::move(implBlock)});

    // Rewrite call sites `fn_name(&x, y)` -> `x.fn_name(y)`.
    const auto& toks = parsed.tokens.tokens;
    for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
      if (toks[i].kind != TriviaTokenKind::Identifier || toks[i].text(sourceUtf8) != fn.name) continue;
      if (fn.fullSpan.contains(toks[i].span)) continue;
      if (toks[i + 1].kind != TriviaTokenKind::LParen) continue;
      const auto cl = findMatchingDelimiter(parsed.tokens, i + 1);
      if (!cl.has_value()) continue;
      const std::string_view argsRaw =
          (*cl > i + 2)
              ? parsed.tokens.spanFromBytes(toks[i + 2].span.start, toks[*cl - 1].span.end).slice(sourceUtf8)
              : std::string_view{};
      const auto args = splitCallArgs(argsRaw);
      if (args.empty()) continue;
      std::string recvArg = args[0];
      if (recvArg.starts_with("&mut ")) recvArg = std::string(trimSv(std::string_view(recvArg).substr(5)));
      else if (recvArg.starts_with('&')) recvArg = std::string(trimSv(std::string_view(recvArg).substr(1)));
      std::string methodCall = recvArg + "." + fn.name + "(";
      for (std::size_t a = 1; a < args.size(); ++a) {
        if (a > 1) methodCall += ", ";
        methodCall += args[a];
      }
      methodCall += ")";
      fe.edits.push_back(SpanEdit{
          parsed.tokens.spanFromBytes(toks[i].span.start, toks[*cl].span.end),
          std::move(methodCall),
      });
    }
    patch.fileEdits.push_back(std::move(fe));
    return patch;
  }

  // Direction B: `impl T` method `fn f(&self, k: i32)` -> free function `fn f(this: &T, k: i32)`!
  if (fn.enclosingImplIndex >= parsed.impls.size() || fn.params.empty() || !fn.params.front().isSelf) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Method '%1' has no `self` receiver to convert to a free function.")
            .arg(QString::fromStdString(fn.name))});
  }
  const RustImplInfo& imp = parsed.impls[fn.enclosingImplIndex];
  const std::string recvType =
      fn.receiverText.find("mut") != std::string::npos
          ? ("&mut " + imp.targetTypeName)
          : (fn.receiverText.find('&') != std::string::npos ? ("&" + imp.targetTypeName)
                                                            : imp.targetTypeName);
  std::string newParams = "(this: " + recvType;
  for (std::size_t i = 1; i < fn.params.size(); ++i) {
    newParams += ", " + std::string(trimSv(fn.params[i].span.slice(sourceUtf8)));
  }
  newParams += ")";

  std::string newBody(fn.bodySpan.slice(sourceUtf8));
  {
    const TokenStream bts = tokenizeWithTrivia(newBody, SyntaxLexProfile::rust());
    std::vector<SpanEdit> bEdits;
    for (std::size_t i = 0; i < bts.tokens.size(); ++i) {
      if (bts.tokens[i].kind == TriviaTokenKind::Identifier && bts.tokens[i].text(newBody) == "self") {
        bEdits.push_back(SpanEdit{bts.tokens[i].span, "this"});
      }
    }
    PatchSet tmp;
    FileEdit tfe;
    tfe.kind = FileEditKind::Modify;
    tfe.edits = std::move(bEdits);
    tmp.fileEdits.push_back(std::move(tfe));
    if (const auto r = tmp.applyToString(newBody, {}, {}); r.has_value()) newBody = *r;
  }

  std::string freeFn;
  freeFn.append(eol);
  freeFn.append(eol);
  if (!fn.visSpan.isEmpty()) freeFn += std::string(fn.visSpan.slice(sourceUtf8)) + " ";
  freeFn += "fn " + fn.name + newParams;
  if (!fn.returnTypeSpan.isEmpty()) {
    freeFn += " -> " + std::string(trimSv(fn.returnTypeSpan.slice(sourceUtf8)));
  }
  freeFn += " " + newBody;

  patch.title = QStringLiteral("Convert Method '%1' to Free Function").arg(QString::fromStdString(fn.name));
  fe.edits.push_back(SpanEdit{SyntaxSpan{lineStartAt(sourceUtf8, fn.fullSpan.start),
                                         lineEndIncludingNewline(sourceUtf8, fn.fullSpan.end), 0, 0},
                              ""});
  fe.edits.push_back(SpanEdit{SyntaxSpan{imp.fullSpan.end, imp.fullSpan.end, 0, 0}, std::move(freeFn)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::rust
