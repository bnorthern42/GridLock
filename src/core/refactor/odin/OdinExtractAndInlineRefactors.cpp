/**
 * @file OdinExtractAndInlineRefactors.cpp
 * @brief AST-backed Odin Extract Procedure (`^T` pointer mutation with `.field` auto-deref,
 *        multiple returns `-> (T1, T2)`, `or_return` propagation, `defer` & calling-convention
 *        warnings) and Inline Variable / Procedure (named args, defaults, multi-return, temp
 *        bindings, alpha-renaming, recursion & `defer` safety).
 */

#include "OdinCoreRefactorsInternal.hpp"

#include "../ast/InlineSafetyAnalyzer.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::refactor::odin {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::odin::detail;

namespace {

[[nodiscard]] bool isOdinPtrOrSliceType(std::string_view ty) noexcept {
  const std::string_view t = trimSv(ty);
  return t.starts_with('^') || t.starts_with("[^]") || t.starts_with("[]") ||
         t.starts_with("[dynamic]");
}

[[nodiscard]] std::optional<std::pair<std::string, std::string>> splitNamedArg(
    std::string_view arg) {
  const TokenStream ts = tokenizeWithTrivia(arg, SyntaxLexProfile::odin());
  if (ts.tokens.size() >= 3 && ts.tokens[0].kind == TriviaTokenKind::Identifier &&
      ts.tokens[1].kind == TriviaTokenKind::Operator && ts.tokens[1].text(arg) == "=") {
    const std::string label(ts.tokens[0].text(arg));
    const std::string val(trimSv(arg.substr(static_cast<std::size_t>(ts.tokens[1].span.end))));
    return std::make_pair(label, val);
  }
  return std::nullopt;
}

}  // namespace

std::expected<PatchSet, RefactorError> planOdinExtractProc(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view procName) {
  if (!isValidOdinIdentifier(procName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Odin procedure name.")
            .arg(QString::fromUtf8(procName.data(), static_cast<qsizetype>(procName.size())))});
  }
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select statements inside an Odin procedure to extract.")});
  }

  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto procIdxOpt = parsed.enclosingProcIndex(trimmed.start);
  if (!procIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Extract Procedure requires a selection inside an Odin procedure body.")});
  }
  const OdinProcInfo& enclosingProc = parsed.procs[*procIdxOpt];
  if (!enclosingProc.bodySpan.contains(trimmed)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selection must lie completely inside '%1'.")
            .arg(QString::fromStdString(enclosingProc.name))});
  }

  std::unordered_map<std::string, std::string> knownTypes;
  for (const auto& p : enclosingProc.params) {
    if (!p.typeText.empty()) knownTypes[p.name] = p.typeText;
  }
  for (const auto& r : enclosingProc.returns) {
    if (!r.name.empty() && !r.typeText.empty()) knownTypes[r.name] = r.typeText;
  }
  for (const auto& loc : parsed.locals) {
    if (loc.enclosingProcIndex == *procIdxOpt && !loc.typeSpan.isEmpty()) {
      knownTypes[loc.name] = std::string(trimSv(loc.typeSpan.slice(sourceUtf8)));
    }
  }

  const SelectionFlowAnalysis flow =
      parsed.scopeGraph.analyzeSelectionFlow(parsed.arena, trimmed, odinKeywords());

  bool hasOrReturn = false;
  for (const auto& ex : flow.controlFlowExits) {
    if (ex.kind == ControlFlowExitKind::ErrorPropagation) {
      hasOrReturn = true;
    } else {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot extract selection: %1.").arg(QString::fromStdString(ex.detail))});
    }
  }

  std::vector<QString> warnings;
  const std::string_view selSlice = trimmed.slice(sourceUtf8);
  if (!enclosingProc.callingConv.empty() &&
      (enclosingProc.callingConv == "c" || enclosingProc.callingConv == "contextless")) {
    warnings.push_back(QStringLiteral(
        "Enclosing proc uses `proc \"%1\"`; verify extracted procedure calling convention and `context` usage.")
        .arg(QString::fromStdString(enclosingProc.callingConv)));
  }

  // Detect `defer` scope-split hazards.
  if (identifierAppearsInText(selSlice, "defer") && !flow.outputs.empty()) {
    warnings.push_back(QStringLiteral(
        "Selection contains `defer` alongside live-out values; deferred cleanup will run when '%1' returns instead of at the end of '%2'.")
        .arg(QString::fromUtf8(procName.data(), static_cast<qsizetype>(procName.size())),
             QString::fromStdString(enclosingProc.name)));
  } else {
    for (std::uint32_t nid = 0; nid < static_cast<std::uint32_t>(parsed.arena.nodeCount()); ++nid) {
      const auto& node = parsed.arena.node(nid);
      if (node.kind != AstNodeKind::DeferStmt || !enclosingProc.bodySpan.contains(node.span) ||
          trimmed.contains(node.span)) {
        continue;
      }
      const std::string_view dText = node.span.slice(sourceUtf8);
      for (const auto& ov : flow.outputs) {
        if (identifierAppearsInText(dText, ov.symbol.name)) {
          warnings.push_back(QStringLiteral(
              "A `defer` outside the selection references '%1'; verify resource lifetime.")
              .arg(QString::fromStdString(ov.symbol.name)));
          break;
        }
      }
    }
  }

  std::unordered_set<std::string> mutatedNames;
  for (const auto& m : flow.mutatedInputs) mutatedNames.insert(m.name);

  std::vector<std::string> paramDecls;
  std::vector<std::string> callArgs;
  std::vector<std::string> promotedPtrParams;
  for (const auto& inp : flow.inputs) {
    const auto tIt = knownTypes.find(inp.name);
    if (tIt == knownTypes.end() || tIt->second.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot extract procedure: missing explicit type for '%1'.")
              .arg(QString::fromStdString(inp.name))});
    }
    const std::string& ty = tIt->second;
    const bool isMut = mutatedNames.contains(inp.name);
    if (isMut && !isOdinPtrOrSliceType(ty)) {
      paramDecls.push_back(inp.name + ": ^" + ty);
      callArgs.push_back("&" + inp.name);
      promotedPtrParams.push_back(inp.name);
    } else {
      paramDecls.push_back(inp.name + ": " + ty);
      callArgs.push_back(inp.name);
    }
  }

  // Build return type list (single, multi-return `-> (T1, T2)`, plus trailing `or_return` type!).
  std::vector<std::string> retTypes;
  std::vector<std::string> retExprs;
  std::vector<std::string> callLhsNames;
  for (const auto& ov : flow.outputs) {
    const auto tIt = knownTypes.find(ov.symbol.name);
    if (tIt == knownTypes.end()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot infer return type for live-out variable '%1'.")
              .arg(QString::fromStdString(ov.symbol.name))});
    }
    retTypes.push_back(tIt->second);
    retExprs.push_back(ov.symbol.name);
    callLhsNames.push_back(ov.symbol.name);
  }

  if (hasOrReturn) {
    std::string trailingType = "bool";
    if (!enclosingProc.returns.empty() && !enclosingProc.returns.back().typeText.empty()) {
      trailingType = enclosingProc.returns.back().typeText;
    }
    retTypes.push_back(trailingType);
    retExprs.push_back(trailingType == "bool" ? "true" : "nil");
  }

  std::string returnSpec;
  if (retTypes.size() == 1) {
    returnSpec = " -> " + retTypes[0];
  } else if (retTypes.size() > 1) {
    returnSpec = " -> (";
    if (hasOrReturn) {
      // Odin requires named return values when `or_return` is used in a multi-return proc.
      for (std::size_t i = 0; i < retTypes.size(); ++i) {
        if (i > 0) returnSpec += ", ";
        std::string rName = (i + 1 == retTypes.size())
                                ? (retTypes[i] == "bool" ? "ok" : "err")
                                : ("ret_" + std::to_string(i));
        if (identifierAppearsInText(selSlice, rName)) rName += "_out";
        returnSpec += rName + ": " + retTypes[i];
      }
    } else {
      for (std::size_t i = 0; i < retTypes.size(); ++i) {
        if (i > 0) returnSpec += ", ";
        returnSpec += retTypes[i];
      }
    }
    returnSpec += ")";
  }

  // Rewrite mutated pointer inputs `x` -> `x^` inside body (preserving Odin's `.field` auto-deref!).
  const std::uint64_t bodyLineStart = lineStartOffset(sourceUtf8, trimmed.start);
  std::string bodyText(
      sourceUtf8.substr(static_cast<std::size_t>(bodyLineStart),
                        static_cast<std::size_t>(trimmed.end - bodyLineStart)));
  if (!promotedPtrParams.empty()) {
    const TokenStream bts = tokenizeWithTrivia(bodyText, SyntaxLexProfile::odin());
    std::vector<SpanEdit> derefEdits;
    for (std::size_t i = 0; i < bts.tokens.size(); ++i) {
      if (bts.tokens[i].kind != TriviaTokenKind::Identifier) continue;
      if (i > 0 && bts.tokens[i - 1].kind == TriviaTokenKind::Dot) continue;
      if (i + 1 < bts.tokens.size() && bts.tokens[i + 1].kind == TriviaTokenKind::Dot) continue;
      const std::string_view w = bts.tokens[i].text(bodyText);
      if (std::find(promotedPtrParams.begin(), promotedPtrParams.end(), w) !=
          promotedPtrParams.end()) {
        derefEdits.push_back(SpanEdit{bts.tokens[i].span, std::string(w) + "^"});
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
  const std::string procIndent = lineIndentAt(sourceUtf8, enclosingProc.fullSpan.start);
  const std::string bodyIndent = procIndent + indentStyle.unit();
  const std::string callIndent = lineIndentAt(sourceUtf8, trimmed.start);

  std::string formattedBody = reindentBlock(bodyText, bodyIndent, indentStyle, eol);
  if (!formattedBody.empty() && !formattedBody.ends_with('\n')) formattedBody.append(eol);
  if (!retExprs.empty()) {
    formattedBody += bodyIndent + "return ";
    for (std::size_t i = 0; i < retExprs.size(); ++i) {
      if (i > 0) formattedBody += ", ";
      formattedBody += retExprs[i];
    }
    formattedBody.append(eol);
  }

  std::string newProc;
  newProc.append(eol);
  newProc.append(eol);
  newProc += procIndent + std::string(procName) + " :: proc";
  if (!enclosingProc.callingConv.empty()) newProc += " \"" + enclosingProc.callingConv + "\"";
  newProc += "(";
  for (std::size_t i = 0; i < paramDecls.size(); ++i) {
    if (i > 0) newProc += ", ";
    newProc += paramDecls[i];
  }
  newProc += ")" + returnSpec + " {";
  newProc.append(eol);
  newProc += formattedBody;
  newProc += procIndent + "}";

  std::string callExpr = std::string(procName) + "(";
  for (std::size_t i = 0; i < callArgs.size(); ++i) {
    if (i > 0) callExpr += ", ";
    callExpr += callArgs[i];
  }
  callExpr += ")";
  if (hasOrReturn) callExpr += " or_return";

  std::string callLine = callIndent;
  if (!callLhsNames.empty()) {
    for (std::size_t i = 0; i < callLhsNames.size(); ++i) {
      if (i > 0) callLine += ", ";
      callLine += callLhsNames[i];
    }
    callLine += " := ";
  }
  callLine += callExpr;
  callLine.append(eol);

  const std::uint64_t replaceStart = lineStartOffset(sourceUtf8, trimmed.start);
  const std::uint64_t replaceEnd = lineEndWithNewline(sourceUtf8, trimmed.end);

  PatchSet patch;
  patch.title = QStringLiteral("Extract Procedure '%1'")
                    .arg(QString::fromUtf8(procName.data(), static_cast<qsizetype>(procName.size())));
  patch.actionKind = ActionKind::Extract;
  patch.warnings = std::move(warnings);
  patch.requiresPreview = !patch.warnings.empty();
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  fe.edits.push_back(SpanEdit{SyntaxSpan{replaceStart, replaceEnd, 0, 0}, std::move(callLine)});
  fe.edits.push_back(SpanEdit{SyntaxSpan{enclosingProc.fullSpan.end, enclosingProc.fullSpan.end, 0, 0},
                              std::move(newProc)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planOdinInlineVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on an Odin local variable to inline.")});
  }
  const SyntaxSpan tokSpan = parsed.tokens.tokens[*tokIdxOpt].span;

  const OdinLocalInfo* targetLoc = nullptr;
  for (const auto& loc : parsed.locals) {
    if (loc.nameSpan == tokSpan) { targetLoc = &loc; break; }
  }
  if (!targetLoc) {
    for (const auto& ref : parsed.scopeGraph.references()) {
      if (ref.span == tokSpan && ref.resolvedSymbol != kInvalidSymbolId) {
        const NodeId declNode = parsed.scopeGraph.symbol(ref.resolvedSymbol).declNode;
        for (const auto& loc : parsed.locals) {
          if (loc.nodeId == declNode) { targetLoc = &loc; break; }
        }
        break;
      }
    }
  }
  if (!targetLoc || targetLoc->initSpan.isEmpty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Target is not an initialized Odin local binding.")});
  }

  const auto symOpt = parsed.scopeGraph.symbolForDeclNode(targetLoc->nodeId);
  if (!symOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InternalError,
        QStringLiteral("Could not resolve symbol binding for Odin local.")});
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
  const ExprPrecedence initPrec = classifyOdinPrecedence(initText);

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

std::expected<PatchSet, RefactorError> planOdinInlineProc(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const OdinParsedFile parsed = parseOdinFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on an Odin procedure call to inline.")});
  }
  const auto& toks = parsed.tokens.tokens;
  const std::size_t calleeTokIdx = *tokIdxOpt;
  if (toks[calleeTokIdx].kind != TriviaTokenKind::Identifier ||
      calleeTokIdx + 1 >= toks.size() || toks[calleeTokIdx + 1].kind != TriviaTokenKind::LParen) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Cursor must be on an Odin procedure call identifier.")});
  }
  const auto closeParen = findMatchingDelimiter(parsed.tokens, calleeTokIdx + 1);
  if (!closeParen.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection, QStringLiteral("Unclosed call argument list.")});
  }
  const SyntaxSpan callSpan =
      parsed.tokens.spanFromBytes(toks[calleeTokIdx].span.start, toks[*closeParen].span.end);
  const std::string calleeName(toks[calleeTokIdx].text(sourceUtf8));

  const OdinProcInfo* calleeProc = nullptr;
  for (const auto& pr : parsed.procs) {
    if (pr.name == calleeName && !pr.bodySpan.isEmpty()) { calleeProc = &pr; break; }
  }
  if (!calleeProc) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Callee '%1' definition was not found in this file.")
            .arg(QString::fromStdString(calleeName))});
  }
  const std::string_view rawBody = calleeProc->bodySpan.slice(sourceUtf8);
  if (identifierAppearsInText(rawBody, calleeName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot inline recursive procedure '%1'.")
            .arg(QString::fromStdString(calleeName))});
  }
  if (identifierAppearsInText(rawBody, "defer")) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot safely inline '%1': body contains `defer` whose scope would change.")
            .arg(QString::fromStdString(calleeName))});
  }

  // Map positional args, named args (`name = expr`), AND default parameter values!
  const std::string_view argsSlice =
      (*closeParen > calleeTokIdx + 2)
          ? parsed.tokens
                .spanFromBytes(toks[calleeTokIdx + 2].span.start, toks[*closeParen - 1].span.end)
                .slice(sourceUtf8)
          : std::string_view{};
  const auto rawArgs = splitTopLevelComma(argsSlice);

  const NodeId callNode = parsed.arena.findDeepestContaining(callSpan, parsed.moduleNode);
  std::vector<NodeId> rawArgNodes;
  if (callNode != kInvalidNodeId) {
    const auto callChildren = parsed.arena.childrenOf(callNode);
    for (std::size_t ci = 1; ci < callChildren.size(); ++ci) rawArgNodes.push_back(callChildren[ci]);
  }

  const std::size_t paramCount = calleeProc->params.size();
  std::vector<std::optional<std::string>> boundArgTexts(paramCount);
  std::vector<NodeId> alignedArgNodes(paramCount, kInvalidNodeId);
  std::size_t nextPos = 0;

  for (std::size_t ai = 0; ai < rawArgs.size(); ++ai) {
    const auto named = splitNamedArg(rawArgs[ai]);
    std::size_t targetPi = paramCount;
    std::string valText = rawArgs[ai];
    if (named.has_value()) {
      for (std::size_t pi = 0; pi < paramCount; ++pi) {
        if (calleeProc->params[pi].name == named->first) {
          targetPi = pi;
          valText = named->second;
          break;
        }
      }
    } else if (nextPos < paramCount) {
      targetPi = nextPos++;
    }
    if (targetPi >= paramCount) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Could not map argument #%1 to a parameter of '%2'.")
              .arg(ai + 1)
              .arg(QString::fromStdString(calleeName))});
    }
    boundArgTexts[targetPi] = std::move(valText);
    if (ai < rawArgNodes.size()) alignedArgNodes[targetPi] = rawArgNodes[ai];
  }
  for (std::size_t pi = 0; pi < paramCount; ++pi) {
    if (!boundArgTexts[pi].has_value()) {
      if (!calleeProc->params[pi].defaultValueText.empty()) {
        boundArgTexts[pi] = calleeProc->params[pi].defaultValueText;
      } else {
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            QStringLiteral("Missing argument for parameter '%1' of '%2'.")
                .arg(QString::fromStdString(calleeProc->params[pi].name),
                     QString::fromStdString(calleeName))});
      }
    }
  }

  std::vector<NodeId> paramNodes;
  for (NodeId cid : parsed.arena.childrenOf(calleeProc->nodeId)) {
    if (parsed.arena.node(cid).kind == AstNodeKind::Param && paramNodes.size() < paramCount) {
      paramNodes.push_back(cid);
    }
  }
  const ScopeId callerScope =
      (callNode != kInvalidNodeId) ? parsed.scopeGraph.scopeForNode(callNode) : kInvalidScopeId;

  InlineSafetyRequest sreq;
  sreq.arena = &parsed.arena;
  sreq.scopeGraph = &parsed.scopeGraph;
  sreq.bodyOrInitializerNode = calleeProc->bodyNodeId;
  sreq.targetUseSiteNode = callNode;
  sreq.targetScope = callerScope;
  sreq.paramNodes = paramNodes;
  sreq.argNodes = alignedArgNodes;
  sreq.reservedKeywords = odinKeywords();
  const InlineSafetyResult safety = analyzeInlineSafety(sreq);

  std::string_view innerBody = rawBody;
  if (innerBody.size() >= 2 && innerBody.front() == '{' && innerBody.back() == '}') {
    innerBody = trimSv(innerBody.substr(1, innerBody.size() - 2));
  }

  std::unordered_map<std::string, std::string> renameMap;
  for (const auto& ar : safety.alphaRenames) renameMap[ar.originalName] = ar.renamedName;
  std::unordered_set<std::size_t> tempIndices(safety.tempBindingParamIndices.begin(),
                                              safety.tempBindingParamIndices.end());

  const std::string callIndent = lineIndentAt(sourceUtf8, callSpan.start);
  const std::string_view eol = detectLineEnding(sourceUtf8);
  std::string prelude;
  for (std::size_t pi = 0; pi < paramCount; ++pi) {
    const std::string& pName = calleeProc->params[pi].name;
    if (tempIndices.contains(pi)) {
      prelude += callIndent + pName + " := " + *boundArgTexts[pi] + std::string(eol);
    } else {
      renameMap[pName] = *boundArgTexts[pi];
    }
  }

  std::string rewritten(innerBody);
  {
    const TokenStream bts = tokenizeWithTrivia(rewritten, SyntaxLexProfile::odin());
    std::vector<SpanEdit> bEdits;
    for (std::size_t i = 0; i < bts.tokens.size(); ++i) {
      if (bts.tokens[i].kind != TriviaTokenKind::Identifier) continue;
      if (i > 0 && bts.tokens[i - 1].kind == TriviaTokenKind::Dot) continue;
      const std::string w(bts.tokens[i].text(rewritten));
      const auto it = renameMap.find(w);
      if (it == renameMap.end()) continue;
      std::string repl = it->second;
      if (!isValidOdinIdentifier(repl)) {
        const auto [outerPrec, slotInfo] = detectOuterContextAtToken(bts, rewritten, i);
        repl = parenthesizeExpression(repl, classifyOdinPrecedence(repl), outerPrec,
                                      slotInfo.first, slotInfo.second);
      }
      bEdits.push_back(SpanEdit{bts.tokens[i].span, std::move(repl)});
    }
    PatchSet tmp;
    FileEdit tfe;
    tfe.kind = FileEditKind::Modify;
    tfe.edits = std::move(bEdits);
    tmp.fileEdits.push_back(std::move(tfe));
    if (const auto res = tmp.applyToString(rewritten, {}, {}); res.has_value()) rewritten = *res;
  }

  // Split rewritten body into preceding lines + trailing `return <expr1[, expr2]>`.
  const IndentationStyle style = detectIndentation(sourceUtf8);
  std::string callReplacement;
  const std::size_t retPos = rewritten.rfind("return ");
  if (retPos != std::string::npos) {
    const std::string_view beforeRet = trimSv(std::string_view(rewritten).substr(0, retPos));
    const std::string_view retVals = trimSv(std::string_view(rewritten).substr(retPos + 7));
    if (!beforeRet.empty()) {
      prelude += reindentBlock(beforeRet, callIndent, style, eol);
      if (!prelude.ends_with('\n')) prelude.append(eol);
    }
    callReplacement = std::string(retVals);
  } else {
    prelude += reindentBlock(rewritten, callIndent, style, eol);
    if (!prelude.ends_with('\n')) prelude.append(eol);
  }

  PatchSet patch;
  patch.title = QStringLiteral("Inline Procedure '%1'").arg(QString::fromStdString(calleeName));
  patch.actionKind = ActionKind::Inline;
  for (const std::string& w : safety.warnings) patch.warnings.push_back(QString::fromStdString(w));
  patch.requiresPreview = !patch.warnings.empty();

  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  if (!prelude.empty()) {
    const std::uint64_t stmtStart = lineStartOffset(sourceUtf8, callSpan.start);
    fe.edits.push_back(SpanEdit{SyntaxSpan{stmtStart, stmtStart, 0, 0}, std::move(prelude)});
  }
  if (!callReplacement.empty()) {
    fe.edits.push_back(SpanEdit{callSpan, std::move(callReplacement)});
  } else {
    const std::uint64_t lS = lineStartOffset(sourceUtf8, callSpan.start);
    const std::uint64_t lE = lineEndWithNewline(sourceUtf8, callSpan.end);
    fe.edits.push_back(SpanEdit{SyntaxSpan{lS, lE, 0, 0}, ""});
  }
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::odin
