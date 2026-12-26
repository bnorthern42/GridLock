/**
 * @file ZigExtractAndInlineRefactors.cpp
 * @brief AST-backed Zig Extract Function/Method (`*T` mutated params, `self`, `!T`/`?T`,
 *        multi-output anonymous struct, `defer`/`errdefer` warnings) and Inline Const/Var/Fn
 *        (precedence parenthesization, labeled-block value rewriting, side-effect temp bindings,
 *        alpha-renaming, recursion/defer safety).
 */

#include "ZigCoreRefactorsInternal.hpp"

#include "../ast/InlineSafetyAnalyzer.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::refactor::zig {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::zig::detail;

namespace {

[[nodiscard]] bool isPointerTypeText(std::string_view ty) noexcept {
  const std::string_view t = trimSv(ty);
  return t.starts_with('*') || t.starts_with("[*]") || t.starts_with("[]");
}

[[nodiscard]] std::string pickUniqueLabel(const ZigParsedFile& parsed,
                                          std::size_t fnIdx,
                                          std::string_view base) {
  std::unordered_set<std::string> used;
  for (const auto& l : parsed.labels) {
    if (l.enclosingFnIndex == fnIdx) used.insert(l.name);
  }
  if (!used.contains(std::string(base))) return std::string(base);
  for (int i = 1; i < 64; ++i) {
    std::string cand = std::string(base) + "_" + std::to_string(i);
    if (!used.contains(cand)) return cand;
  }
  return std::string(base) + "_99";
}

}  // namespace

std::expected<PatchSet, RefactorError> planZigExtractFunction(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view functionName) {
  if (!isValidZigIdentifier(functionName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Zig function name.")
            .arg(QString::fromUtf8(functionName.data(), static_cast<qsizetype>(functionName.size())))});
  }
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select statements or an expression inside a Zig function to extract.")});
  }

  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto fnIdxOpt = parsed.enclosingFunctionIndex(trimmed.start);
  if (!fnIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Extract Function requires a selection inside a Zig function body.")});
  }
  const ZigFnInfo& enclosingFn = parsed.functions[*fnIdxOpt];
  if (!enclosingFn.bodySpan.contains(trimmed)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selection must lie completely inside '%1'.")
            .arg(QString::fromStdString(enclosingFn.name))});
  }

  std::unordered_map<std::string, std::string> knownTypes;
  std::unordered_set<std::string> comptimeParams;
  for (const auto& p : enclosingFn.params) {
    if (!p.typeText.empty()) knownTypes[p.name] = p.typeText;
    if (p.isComptime) comptimeParams.insert(p.name);
  }
  for (const auto& loc : parsed.locals) {
    if (loc.enclosingFnIndex == *fnIdxOpt && !loc.typeSpan.isEmpty()) {
      knownTypes[loc.name] = std::string(trimSv(loc.typeSpan.slice(sourceUtf8)));
    }
  }

  const SelectionFlowAnalysis flow =
      parsed.scopeGraph.analyzeSelectionFlow(parsed.arena, trimmed, zigKeywords());

  bool hasErrorProp = false;
  for (const auto& ex : flow.controlFlowExits) {
    if (ex.kind == ControlFlowExitKind::ErrorPropagation) {
      hasErrorProp = true;
    } else {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot extract selection: %1.").arg(QString::fromStdString(ex.detail))});
    }
  }

  // Detect `defer` / `errdefer` scope-split hazards!
  std::vector<QString> warnings;
  const std::string_view selSlice = trimmed.slice(sourceUtf8);
  bool selectionHasDefer = false;
  const TokenStream selToks = tokenizeWithTrivia(selSlice, SyntaxLexProfile::zig());
  for (const auto& t : selToks.tokens) {
    if (t.kind == TriviaTokenKind::Identifier &&
        (t.text(selSlice) == "defer" || t.text(selSlice) == "errdefer")) {
      selectionHasDefer = true;
      break;
    }
  }
  if (selectionHasDefer && !flow.outputs.empty()) {
    warnings.push_back(QStringLiteral(
        "Selection contains `defer`/`errdefer` alongside live-out values; cleanup will execute when '%1' returns instead of at the end of '%2'.")
        .arg(QString::fromUtf8(functionName.data(), static_cast<qsizetype>(functionName.size())),
             QString::fromStdString(enclosingFn.name)));
  } else {
    // Check if an outside `defer`/`errdefer` in `enclosingFn` references a live-out local.
    for (std::uint32_t nid = 0; nid < static_cast<std::uint32_t>(parsed.arena.nodeCount()); ++nid) {
      const auto& node = parsed.arena.node(nid);
      if (node.kind != AstNodeKind::DeferStmt || !enclosingFn.bodySpan.contains(node.span) ||
          trimmed.contains(node.span)) {
        continue;
      }
      const std::string_view dText = node.span.slice(sourceUtf8);
      for (const auto& ov : flow.outputs) {
        if (identifierAppearsInText(dText, ov.symbol.name)) {
          warnings.push_back(QStringLiteral(
              "A `defer`/`errdefer` outside the selection references '%1'; verify resource lifetime.")
              .arg(QString::fromStdString(ov.symbol.name)));
          break;
        }
      }
    }
  }

  std::unordered_set<std::string> mutatedNames;
  for (const auto& m : flow.mutatedInputs) mutatedNames.insert(m.name);

  bool usesSelf = false;
  std::vector<std::string> paramDecls;
  std::vector<std::string> callArgs;
  std::vector<std::string> promotedPtrParams;

  for (const auto& inp : flow.inputs) {
    const auto tIt = knownTypes.find(inp.name);
    if (tIt == knownTypes.end() || tIt->second.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot extract function: missing explicit type annotation for '%1' (use zls or annotate the variable type).")
              .arg(QString::fromStdString(inp.name))});
    }
    const std::string& ty = tIt->second;
    if (inp.name == "self" && enclosingFn.isMethod) {
      usesSelf = true;
      paramDecls.insert(paramDecls.begin(), "self: " + ty);
      continue;
    }
    const std::string pfx = comptimeParams.contains(inp.name) ? "comptime " : "";
    const bool isMut = mutatedNames.contains(inp.name);
    if (isMut && !isPointerTypeText(ty)) {
      paramDecls.push_back(pfx + inp.name + ": *" + ty);
      callArgs.push_back("&" + inp.name);
      promotedPtrParams.push_back(inp.name);
    } else {
      paramDecls.push_back(pfx + inp.name + ": " + ty);
      callArgs.push_back(inp.name);
    }
  }

  // Compute return type (`void`, `T`, `struct { ... }`) + `!` for `try` error propagation.
  std::string coreReturnType = "void";
  std::string tailReturnStmt;
  bool multiOutStruct = false;
  if (flow.outputs.size() == 1) {
    const auto& ov = flow.outputs[0];
    const auto tIt = knownTypes.find(ov.symbol.name);
    if (tIt == knownTypes.end()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot infer return type for live-out variable '%1'.")
              .arg(QString::fromStdString(ov.symbol.name))});
    }
    coreReturnType = tIt->second;
    tailReturnStmt = "return " + ov.symbol.name + ";";
  } else if (flow.outputs.size() > 1) {
    multiOutStruct = true;
    std::string st = "struct { ";
    std::string retLit = "return .{ ";
    for (std::size_t i = 0; i < flow.outputs.size(); ++i) {
      const auto& ov = flow.outputs[i];
      const auto tIt = knownTypes.find(ov.symbol.name);
      if (tIt == knownTypes.end()) {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Cannot infer return type for live-out variable '%1'.")
                .arg(QString::fromStdString(ov.symbol.name))});
      }
      if (i > 0) {
        st += ", ";
        retLit += ", ";
      }
      st += ov.symbol.name + ": " + tIt->second;
      retLit += "." + ov.symbol.name + " = " + ov.symbol.name;
    }
    st += " }";
    retLit += " };";
    coreReturnType = std::move(st);
    tailReturnStmt = std::move(retLit);
  }

  const bool returnsNull = identifierAppearsInText(selSlice, "null") && flow.outputs.size() == 1 &&
                           !coreReturnType.starts_with('?');
  if (returnsNull) coreReturnType = "?" + coreReturnType;
  const std::string finalReturnType = hasErrorProp ? ("!" + coreReturnType) : coreReturnType;

  // Dereference promoted `*T` params inside extracted body (`acc` -> `acc.*`).
  std::string bodyText(selSlice);
  if (!promotedPtrParams.empty()) {
    const TokenStream bts = tokenizeWithTrivia(bodyText, SyntaxLexProfile::zig());
    std::vector<SpanEdit> derefEdits;
    for (std::size_t i = 0; i < bts.tokens.size(); ++i) {
      if (bts.tokens[i].kind != TriviaTokenKind::Identifier) continue;
      if (i > 0 && bts.tokens[i - 1].kind == TriviaTokenKind::Dot) continue;
      const std::string_view w = bts.tokens[i].text(bodyText);
      if (std::find(promotedPtrParams.begin(), promotedPtrParams.end(), w) !=
          promotedPtrParams.end()) {
        derefEdits.push_back(SpanEdit{bts.tokens[i].span, std::string(w) + ".*"});
      }
    }
    PatchSet tmp;
    FileEdit tfe;
    tfe.kind = FileEditKind::Modify;
    tfe.edits = std::move(derefEdits);
    tmp.fileEdits.push_back(std::move(tfe));
    if (const auto res = tmp.applyToString(bodyText, {}, {}); res.has_value()) {
      bodyText = *res;
    }
  }

  const IndentationStyle indentStyle = detectIndentation(sourceUtf8);
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string fnIndent = lineIndentAt(sourceUtf8, enclosingFn.fullSpan.start);
  const std::string bodyIndent = fnIndent + indentStyle.unit();
  const std::string callIndent = lineIndentAt(sourceUtf8, trimmed.start);

  std::string formattedBody = reindentBlock(bodyText, bodyIndent, indentStyle, eol);
  if (!formattedBody.empty() && !formattedBody.ends_with('\n')) formattedBody.append(eol);
  if (!tailReturnStmt.empty()) {
    formattedBody += bodyIndent + tailReturnStmt;
    formattedBody.append(eol);
  }

  std::string newFn;
  newFn.append(eol);
  newFn.append(eol);
  newFn += fnIndent + "fn " + std::string(functionName) + "(";
  for (std::size_t i = 0; i < paramDecls.size(); ++i) {
    if (i > 0) newFn += ", ";
    newFn += paramDecls[i];
  }
  newFn += ") " + finalReturnType + " {";
  newFn.append(eol);
  newFn += formattedBody;
  newFn += fnIndent + "}";

  std::string callExpr = (hasErrorProp ? "try " : "") +
                         std::string(usesSelf && enclosingFn.isMethod ? "self." : "") +
                         std::string(functionName) + "(";
  for (std::size_t i = 0; i < callArgs.size(); ++i) {
    if (i > 0) callExpr += ", ";
    callExpr += callArgs[i];
  }
  callExpr += ")";

  std::string callBlock;
  if (flow.outputs.empty()) {
    callBlock = callIndent + callExpr + ";" + std::string(eol);
  } else if (!multiOutStruct) {
    const auto& ov = flow.outputs[0];
    callBlock = callIndent + std::string(ov.reassignedAfter ? "var " : "const ") +
                ov.symbol.name + " = " + callExpr + ";" + std::string(eol);
  } else {
    const std::string resName = std::string(functionName) + "_res";
    callBlock = callIndent + "const " + resName + " = " + callExpr + ";" + std::string(eol);
    for (const auto& ov : flow.outputs) {
      callBlock += callIndent + std::string(ov.reassignedAfter ? "var " : "const ") +
                   ov.symbol.name + " = " + resName + "." + ov.symbol.name + ";" + std::string(eol);
    }
  }

  const std::uint64_t replaceStart = lineStartOffset(sourceUtf8, trimmed.start);
  const std::uint64_t replaceEnd = lineEndWithNewline(sourceUtf8, trimmed.end);

  PatchSet patch;
  patch.title = QStringLiteral("Extract Function '%1'")
                    .arg(QString::fromUtf8(functionName.data(), static_cast<qsizetype>(functionName.size())));
  patch.actionKind = ActionKind::Extract;
  patch.warnings = std::move(warnings);
  patch.requiresPreview = !patch.warnings.empty();
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{replaceStart, replaceEnd, 0, 0}, std::move(callBlock)});
  fe.edits.push_back(SpanEdit{SyntaxSpan{enclosingFn.fullSpan.end, enclosingFn.fullSpan.end, 0, 0},
                              std::move(newFn)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigInlineVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Zig `const`/`var` local to inline.")});
  }
  const SyntaxSpan tokSpan = parsed.tokens.tokens[*tokIdxOpt].span;

  const ZigLocalInfo* targetLoc = nullptr;
  for (const auto& loc : parsed.locals) {
    if (loc.nameSpan == tokSpan) {
      targetLoc = &loc;
      break;
    }
  }
  if (!targetLoc) {
    for (const auto& ref : parsed.scopeGraph.references()) {
      if (ref.span == tokSpan && ref.resolvedSymbol != kInvalidSymbolId) {
        const NodeId declNode = parsed.scopeGraph.symbol(ref.resolvedSymbol).declNode;
        for (const auto& loc : parsed.locals) {
          if (loc.nodeId == declNode) {
            targetLoc = &loc;
            break;
          }
        }
        break;
      }
    }
  }
  if (!targetLoc || targetLoc->initSpan.isEmpty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Target is not an initialized Zig local declaration.")});
  }

  const auto symOpt = parsed.scopeGraph.symbolForDeclNode(targetLoc->nodeId);
  if (!symOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InternalError,
        QStringLiteral("Could not resolve symbol binding for Zig local.")});
  }

  std::vector<SymbolReference> uses;
  for (const auto& ref : parsed.scopeGraph.references()) {
    if (ref.isMemberField || ref.resolvedSymbol != *symOpt) continue;
    if (ref.isWrite || ref.isMutBorrow) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot inline mutated variable '%1'.")
              .arg(QString::fromStdString(targetLoc->name))});
    }
    uses.push_back(ref);
  }

  InlineSafetyRequest sreq;
  sreq.arena = &parsed.arena;
  sreq.scopeGraph = &parsed.scopeGraph;
  sreq.bodyOrInitializerNode = targetLoc->nodeId;
  sreq.useCount = uses.size();
  const InlineSafetyResult safety = analyzeInlineSafety(sreq);
  if (safety.requiresTempBindings) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot inline side-effecting initializer of '%1' referenced %2 times.")
            .arg(QString::fromStdString(targetLoc->name))
            .arg(uses.size())});
  }

  const std::string_view initText = trimSv(targetLoc->initSpan.slice(sourceUtf8));
  const ExprPrecedence initPrec = classifyZigPrecedence(initText);

  PatchSet patch;
  patch.title = QStringLiteral("Inline Local '%1'").arg(QString::fromStdString(targetLoc->name));
  patch.actionKind = ActionKind::Inline;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  const std::uint64_t delStart = lineStartOffset(sourceUtf8, targetLoc->stmtSpan.start);
  const std::uint64_t delEnd = lineEndWithNewline(sourceUtf8, targetLoc->stmtSpan.end);
  fe.edits.push_back(SpanEdit{SyntaxSpan{delStart, delEnd, 0, 0}, ""});

  for (const auto& u : uses) {
    const auto uTokIdx = findTokenAtSpan(parsed.tokens, u.span);
    std::string repl(initText);
    if (uTokIdx.has_value()) {
      const auto [outerPrec, slotInfo] = detectOuterContextAtToken(parsed.tokens, sourceUtf8, *uTokIdx);
      repl = parenthesizeExpression(initText, initPrec, outerPrec, slotInfo.first, slotInfo.second);
    }
    fe.edits.push_back(SpanEdit{u.span, std::move(repl)});
  }
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planZigInlineFunction(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const ZigParsedFile parsed = parseZigFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Zig function call to inline.")});
  }
  const auto& toks = parsed.tokens.tokens;
  const std::size_t calleeTokIdx = *tokIdxOpt;
  if (toks[calleeTokIdx].kind != TriviaTokenKind::Identifier ||
      calleeTokIdx + 1 >= toks.size() || toks[calleeTokIdx + 1].kind != TriviaTokenKind::LParen) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Cursor must be on a Zig function call identifier.")});
  }
  const auto closeParen = findMatchingDelimiter(parsed.tokens, calleeTokIdx + 1);
  if (!closeParen.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed call argument list.")});
  }
  const SyntaxSpan callSpan =
      parsed.tokens.spanFromBytes(toks[calleeTokIdx].span.start, toks[*closeParen].span.end);
  const std::string calleeName(toks[calleeTokIdx].text(sourceUtf8));

  const ZigFnInfo* calleeFn = nullptr;
  for (const auto& fn : parsed.functions) {
    if (fn.name == calleeName && !fn.bodySpan.isEmpty()) {
      calleeFn = &fn;
      break;
    }
  }
  if (!calleeFn) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Callee '%1' definition was not found in this file.")
            .arg(QString::fromStdString(calleeName))});
  }
  const std::string_view rawCalleeBody = calleeFn->bodySpan.slice(sourceUtf8);
  if (identifierAppearsInText(rawCalleeBody, calleeName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot inline recursive function '%1'.")
            .arg(QString::fromStdString(calleeName))});
  }
  if (identifierAppearsInText(rawCalleeBody, "defer") ||
      identifierAppearsInText(rawCalleeBody, "errdefer")) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot safely inline '%1': body contains `defer`/`errdefer` whose scope would change.")
            .arg(QString::fromStdString(calleeName))});
  }

  const std::string_view argsSlice =
      (*closeParen > calleeTokIdx + 2)
          ? parsed.tokens
                .spanFromBytes(toks[calleeTokIdx + 2].span.start, toks[*closeParen - 1].span.end)
                .slice(sourceUtf8)
          : std::string_view{};
  const std::vector<std::string> argTexts = splitTopLevelComma(argsSlice);
  if (argTexts.size() != calleeFn->params.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Argument count (%1) does not match parameter count (%2) of '%3'.")
            .arg(argTexts.size())
            .arg(calleeFn->params.size())
            .arg(QString::fromStdString(calleeName))});
  }

  std::vector<NodeId> paramNodes;
  for (NodeId cid : parsed.arena.childrenOf(calleeFn->nodeId)) {
    if (parsed.arena.node(cid).kind == AstNodeKind::Param) paramNodes.push_back(cid);
  }
  std::vector<NodeId> argNodes;
  const NodeId callNode = parsed.arena.findDeepestContaining(callSpan, parsed.moduleNode);
  if (callNode != kInvalidNodeId) {
    const auto callChildren = parsed.arena.childrenOf(callNode);
    for (std::size_t ci = 1; ci < callChildren.size(); ++ci) {
      argNodes.push_back(callChildren[ci]);
    }
  }
  const ScopeId callerScope =
      (callNode != kInvalidNodeId) ? parsed.scopeGraph.scopeForNode(callNode) : kInvalidScopeId;

  InlineSafetyRequest sreq;
  sreq.arena = &parsed.arena;
  sreq.scopeGraph = &parsed.scopeGraph;
  sreq.bodyOrInitializerNode = calleeFn->bodyNodeId;
  sreq.targetUseSiteNode = callNode;
  sreq.targetScope = callerScope;
  sreq.paramNodes = paramNodes;
  sreq.argNodes = argNodes;
  sreq.reservedKeywords = zigKeywords();
  const InlineSafetyResult safety = analyzeInlineSafety(sreq);

  std::string_view innerBody = rawCalleeBody;
  if (innerBody.size() >= 2 && innerBody.front() == '{' && innerBody.back() == '}') {
    innerBody = trimSv(innerBody.substr(1, innerBody.size() - 2));
  }

  std::unordered_map<std::string, std::string> renameMap;
  for (const auto& ar : safety.alphaRenames) renameMap[ar.originalName] = ar.renamedName;
  std::unordered_set<std::size_t> tempParamIndices(safety.tempBindingParamIndices.begin(),
                                                   safety.tempBindingParamIndices.end());

  std::vector<std::string> tempLines;
  for (std::size_t pi = 0; pi < calleeFn->params.size(); ++pi) {
    const std::string& pName = calleeFn->params[pi].name;
    if (tempParamIndices.contains(pi)) {
      tempLines.push_back("const " + pName + " = " + argTexts[pi] + ";");
    } else {
      renameMap[pName] = argTexts[pi];
    }
  }

  // Rewrite identifiers & `return <expr>;` -> `break :<lbl> <expr>;` inside `innerBody`.
  const auto callerFnIdx = parsed.enclosingFunctionIndex(callSpan.start);
  const std::string lbl = pickUniqueLabel(
      parsed, callerFnIdx.value_or(static_cast<std::size_t>(-1)), "blk");

  std::string rewrittenBody(innerBody);
  {
    const TokenStream bts = tokenizeWithTrivia(rewrittenBody, SyntaxLexProfile::zig());
    std::vector<SpanEdit> bEdits;
    for (std::size_t i = 0; i < bts.tokens.size(); ++i) {
      if (bts.tokens[i].kind != TriviaTokenKind::Identifier) continue;
      if (i > 0 && bts.tokens[i - 1].kind == TriviaTokenKind::Dot) continue;
      const std::string w(bts.tokens[i].text(rewrittenBody));
      if (w == "return") {
        bEdits.push_back(SpanEdit{bts.tokens[i].span, "break :" + lbl});
        continue;
      }
      const auto it = renameMap.find(w);
      if (it == renameMap.end()) continue;
      std::string repl = it->second;
      if (!isValidZigIdentifier(repl)) {
        const auto [outerPrec, slotInfo] = detectOuterContextAtToken(bts, rewrittenBody, i);
        repl = parenthesizeExpression(repl, classifyZigPrecedence(repl), outerPrec,
                                      slotInfo.first, slotInfo.second);
      }
      bEdits.push_back(SpanEdit{bts.tokens[i].span, std::move(repl)});
    }
    PatchSet tmp;
    FileEdit tfe;
    tfe.kind = FileEditKind::Modify;
    tfe.edits = std::move(bEdits);
    tmp.fileEdits.push_back(std::move(tfe));
    if (const auto res = tmp.applyToString(rewrittenBody, {}, {}); res.has_value()) {
      rewrittenBody = *res;
    }
  }

  const IndentationStyle indentStyle = detectIndentation(sourceUtf8);
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string callIndent = lineIndentAt(sourceUtf8, callSpan.start);
  const std::string innerIndent = callIndent + indentStyle.unit();

  std::string replacement;
  // Single-statement `return <expr>;` with zero temps simplifies to `<expr>` directly!
  const std::string breakPfx = "break :" + lbl + " ";
  if (tempLines.empty() && rewrittenBody.starts_with(breakPfx) && rewrittenBody.ends_with(';') &&
      rewrittenBody.find(';') == rewrittenBody.size() - 1) {
    replacement = std::string(
        trimSv(std::string_view(rewrittenBody).substr(breakPfx.size(), rewrittenBody.size() - breakPfx.size() - 1)));
  } else {
    replacement = lbl + ": {" + std::string(eol);
    for (const std::string& tl : tempLines) {
      replacement += innerIndent + tl + std::string(eol);
    }
    replacement += reindentBlock(rewrittenBody, innerIndent, indentStyle, eol);
    if (!replacement.ends_with('\n')) replacement.append(eol);
    replacement += callIndent + "}";
  }

  PatchSet patch;
  patch.title = QStringLiteral("Inline Function '%1'").arg(QString::fromStdString(calleeName));
  patch.actionKind = ActionKind::Inline;
  for (const std::string& w : safety.warnings) patch.warnings.push_back(QString::fromStdString(w));
  patch.requiresPreview = !patch.warnings.empty();

  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{callSpan, std::move(replacement)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::zig
