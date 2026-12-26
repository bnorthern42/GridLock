/**
 * @file RustExtractAndInlineRefactors.cpp
 * @brief AST-backed Rust Extract Function/Method (`&mut`, `self`, generics, `async`, `unsafe`, `?`,
 *        partial-borrow checks) and Inline Variable/Function (precedence, temp bindings, alpha-rename).
 */

#include "RustCoreRefactorsInternal.hpp"

#include "../ast/InlineSafetyAnalyzer.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::refactor::rust {

using namespace gridlock::core::refactor::ast;
using namespace gridlock::core::refactor::rust::detail;

namespace {

[[nodiscard]] std::string extractGenericParamName(std::string_view decl) {
  const std::string_view s = trimSv(decl);
  if (s.empty()) return {};
  if (s[0] == '\'') {
    std::size_t e = 1;
    while (e < s.size() && (std::isalnum(static_cast<unsigned char>(s[e])) || s[e] == '_')) ++e;
    return std::string(s.substr(0, e));
  }
  std::string_view body = s;
  if (body.starts_with("const ")) body = trimSv(body.substr(6));
  std::size_t e = 0;
  while (e < body.size() && (std::isalnum(static_cast<unsigned char>(body[e])) || body[e] == '_')) ++e;
  return std::string(body.substr(0, e));
}

[[nodiscard]] std::string extractResultErrorType(std::string_view returnType, bool* outIsOption) {
  if (outIsOption) *outIsOption = false;
  const std::string_view s = trimSv(returnType);
  if (s.starts_with("Option<") && s.ends_with('>')) {
    if (outIsOption) *outIsOption = true;
    return {};
  }
  const std::size_t lt = s.find('<');
  if (lt == std::string_view::npos || !s.ends_with('>')) return {};
  const std::string_view head = trimSv(s.substr(0, lt));
  if (!head.ends_with("Result")) return {};
  const auto args = splitTopLevelComma(s.substr(lt + 1, s.size() - lt - 2));
  return (args.size() >= 2) ? args[1] : std::string();
}

}  // namespace

std::expected<PatchSet, RefactorError> planRustExtractFunction(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection,
    std::string_view functionName) {
  if (!isValidRustIdentifier(functionName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid Rust function name.")
            .arg(QString::fromUtf8(functionName.data(), static_cast<qsizetype>(functionName.size())))});
  }
  const SyntaxSpan trimmed = trimSpan(sourceUtf8, selection);
  if (trimmed.isEmpty() || !trimmed.isValid() || trimmed.end > sourceUtf8.size()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Select statements or an expression inside a Rust function to extract.")});
  }

  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto fnIdxOpt = parsed.enclosingFunctionIndex(trimmed.start);
  if (!fnIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Extract Function requires a selection inside a Rust function body.")});
  }
  const RustFnInfo& enclosingFn = parsed.functions[*fnIdxOpt];
  if (!enclosingFn.bodySpan.contains(trimmed)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Selection must lie completely inside '%1'.")
            .arg(QString::fromStdString(enclosingFn.name))});
  }

  std::unordered_map<std::string, std::string> knownTypes;
  for (const auto& p : enclosingFn.params) {
    if (!p.typeText.empty()) knownTypes[p.name] = p.typeText;
  }
  for (const auto& lt : parsed.lets) {
    if (lt.enclosingFnIndex == *fnIdxOpt && !lt.typeSpan.isEmpty()) {
      knownTypes[lt.name] = std::string(trimSv(lt.typeSpan.slice(sourceUtf8)));
    }
  }

  const SelectionFlowAnalysis flow =
      parsed.scopeGraph.analyzeSelectionFlow(parsed.arena, trimmed, rustKeywords());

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

  const std::string_view selSlice = trimmed.slice(sourceUtf8);
  const TokenStream selToks = tokenizeWithTrivia(selSlice, SyntaxLexProfile::rust());
  bool needsAsync = false;
  bool needsUnsafe = false;
  for (std::size_t i = 0; i < selToks.tokens.size(); ++i) {
    const auto& t = selToks.tokens[i];
    if (t.kind == TriviaTokenKind::Identifier && t.text(selSlice) == "await" && i > 0 &&
        selToks.tokens[i - 1].kind == TriviaTokenKind::Dot) {
      needsAsync = true;
    } else if (t.kind == TriviaTokenKind::Identifier && t.text(selSlice) == "unsafe") {
      needsUnsafe = true;
    }
  }

  std::unordered_set<std::string> mutatedNames;
  for (const auto& m : flow.mutatedInputs) mutatedNames.insert(m.name);

  bool usesSelf = false;
  bool mutatesSelf = false;
  std::vector<std::string> paramDecls;
  std::vector<std::string> callArgs;
  std::vector<std::string> mutatedRefParamNames;
  std::string allUsedTypeText(selSlice);

  for (const auto& inp : flow.inputs) {
    if (inp.name == "self") {
      usesSelf = true;
      if (mutatedNames.contains("self")) mutatesSelf = true;
      continue;
    }
    const auto tIt = knownTypes.find(inp.name);
    if (tIt == knownTypes.end() || tIt->second.empty()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot extract function: missing explicit type annotation for '%1' (install rust-analyzer for inferred types).")
              .arg(QString::fromStdString(inp.name))});
    }
    const std::string& ty = tIt->second;
    allUsedTypeText.push_back(' ');
    allUsedTypeText.append(ty);
    const bool isMut = mutatedNames.contains(inp.name);
    if (isMut && !ty.starts_with("&mut ")) {
      paramDecls.push_back(inp.name + ": &mut " + ty);
      callArgs.push_back("&mut " + inp.name);
      mutatedRefParamNames.push_back(inp.name);
    } else {
      paramDecls.push_back(inp.name + ": " + ty);
      callArgs.push_back(inp.name);
    }
  }

  std::vector<QString> warnings;
  if (usesSelf && enclosingFn.isMethod) {
    const std::string recv =
        mutatesSelf ? std::string("&mut self")
                    : (!enclosingFn.receiverText.empty() ? enclosingFn.receiverText : std::string("&self"));
    paramDecls.insert(paramDecls.begin(), recv);
    if (mutatesSelf) {
      for (const auto& lt : parsed.lets) {
        if (lt.enclosingFnIndex != *fnIdxOpt) continue;
        if (lt.stmtSpan.end > trimmed.start) continue;
        const std::string_view initTxt = lt.initSpan.slice(sourceUtf8);
        if (initTxt.find("&self.") == std::string_view::npos) continue;
        const auto ltSym = parsed.scopeGraph.symbolForDeclNode(lt.nodeId);
        if (!ltSym.has_value()) continue;
        for (const auto& ref : parsed.scopeGraph.references()) {
          if (ref.resolvedSymbol == *ltSym && ref.span.start >= trimmed.end) {
            warnings.push_back(QStringLiteral(
                "Partial borrow conflict on 'self': '%1' borrows a field of 'self' across the extracted '&mut self' method call. Consider passing '&mut self.<field>' instead of '&mut self'.")
                .arg(QString::fromStdString(lt.name)));
            break;
          }
        }
      }
    }
  }

  std::string coreReturnType;
  std::string tailReturnExpr;
  std::string callBindingPrefix;
  if (flow.outputs.size() == 1) {
    const auto& outVar = flow.outputs[0];
    const auto tIt = knownTypes.find(outVar.symbol.name);
    if (tIt == knownTypes.end()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot infer return type for live-out variable '%1'.")
              .arg(QString::fromStdString(outVar.symbol.name))});
    }
    coreReturnType = tIt->second;
    allUsedTypeText.push_back(' ');
    allUsedTypeText.append(coreReturnType);
    tailReturnExpr = outVar.symbol.name;
    callBindingPrefix =
        std::string(outVar.reassignedAfter ? "let mut " : "let ") + outVar.symbol.name + " = ";
  } else if (flow.outputs.size() > 1) {
    std::string tupleTypes = "(";
    std::string tupleExprs = "(";
    std::string tuplePats = "(";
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
        tupleTypes += ", ";
        tupleExprs += ", ";
        tuplePats += ", ";
      }
      tupleTypes += tIt->second;
      tupleExprs += ov.symbol.name;
      tuplePats += (ov.reassignedAfter ? "mut " : "") + ov.symbol.name;
      allUsedTypeText.push_back(' ');
      allUsedTypeText.append(tIt->second);
    }
    tupleTypes += ")";
    tupleExprs += ")";
    tuplePats += ")";
    coreReturnType = tupleTypes;
    tailReturnExpr = tupleExprs;
    callBindingPrefix = "let " + tuplePats + " = ";
  }

  // Filter enclosing generics & `where` predicates keeping ONLY generics referenced by extracted code/types.
  std::string filteredGenerics;
  std::vector<std::string> keptGenericNames;
  if (!enclosingFn.genericsSpan.isEmpty()) {
    const std::string_view gTxt = trimSv(enclosingFn.genericsSpan.slice(sourceUtf8));
    if (gTxt.size() >= 2 && gTxt.front() == '<' && gTxt.back() == '>') {
      const auto gParams = splitTopLevelComma(gTxt.substr(1, gTxt.size() - 2));
      std::vector<std::string> kept;
      for (const std::string& gp : gParams) {
        const std::string gpName = extractGenericParamName(gp);
        if (!gpName.empty() && identifierAppearsInText(allUsedTypeText, gpName)) {
          kept.push_back(gp);
          keptGenericNames.push_back(gpName);
        }
      }
      if (!kept.empty()) {
        filteredGenerics = "<";
        for (std::size_t i = 0; i < kept.size(); ++i) {
          if (i > 0) filteredGenerics += ", ";
          filteredGenerics += kept[i];
        }
        filteredGenerics += ">";
      }
    }
  }
  std::string filteredWhere;
  if (!enclosingFn.whereSpan.isEmpty() && !keptGenericNames.empty()) {
    std::string_view wTxt = trimSv(enclosingFn.whereSpan.slice(sourceUtf8));
    if (wTxt.starts_with("where")) {
      wTxt = trimSv(wTxt.substr(5));
      std::vector<std::string> keptPreds;
      for (const std::string& pred : splitTopLevelComma(wTxt)) {
        for (const std::string& gn : keptGenericNames) {
          if (identifierAppearsInText(pred, gn)) {
            keptPreds.push_back(pred);
            break;
          }
        }
      }
      if (!keptPreds.empty()) {
        filteredWhere = " where ";
        for (std::size_t i = 0; i < keptPreds.size(); ++i) {
          if (i > 0) filteredWhere += ", ";
          filteredWhere += keptPreds[i];
        }
      }
    }
  }

  std::string finalReturnType = coreReturnType;
  if (hasErrorProp) {
    bool isOpt = false;
    const std::string errType =
        extractResultErrorType(enclosingFn.returnTypeSpan.slice(sourceUtf8), &isOpt);
    const std::string inner = coreReturnType.empty() ? std::string("()") : coreReturnType;
    if (isOpt) {
      finalReturnType = "Option<" + inner + ">";
      tailReturnExpr = "Some(" + (tailReturnExpr.empty() ? std::string("()") : tailReturnExpr) + ")";
    } else {
      finalReturnType = "Result<" + inner + ", " + (errType.empty() ? std::string("_") : errType) + ">";
      tailReturnExpr = "Ok(" + (tailReturnExpr.empty() ? std::string("()") : tailReturnExpr) + ")";
    }
  }

  std::string bodyText(selSlice);
  if (!mutatedRefParamNames.empty()) {
    const TokenStream bts = tokenizeWithTrivia(bodyText, SyntaxLexProfile::rust());
    std::vector<SpanEdit> derefEdits;
    for (std::size_t i = 0; i < bts.tokens.size(); ++i) {
      if (bts.tokens[i].kind != TriviaTokenKind::Identifier) continue;
      if (i > 0 && bts.tokens[i - 1].kind == TriviaTokenKind::Dot) continue;
      const std::string_view w = bts.tokens[i].text(bodyText);
      if (std::find(mutatedRefParamNames.begin(), mutatedRefParamNames.end(), w) !=
          mutatedRefParamNames.end()) {
        derefEdits.push_back(SpanEdit{bts.tokens[i].span, "(*" + std::string(w) + ")"});
      }
    }
    PatchSet tmpPatch;
    FileEdit tfe;
    tfe.kind = FileEditKind::Modify;
    tfe.edits = std::move(derefEdits);
    tmpPatch.fileEdits.push_back(std::move(tfe));
    if (const auto rewritten = tmpPatch.applyToString(bodyText, {}, {}); rewritten.has_value()) {
      bodyText = *rewritten;
    }
  }

  const IndentationStyle indentStyle = detectIndentation(sourceUtf8);
  const std::string_view eol = detectLineEnding(sourceUtf8);
  const std::string fnIndent = lineIndentAt(sourceUtf8, enclosingFn.fullSpan.start);
  const std::string bodyIndent = fnIndent + indentStyle.unit();
  const std::string callIndent = lineIndentAt(sourceUtf8, trimmed.start);

  std::string formattedBody = reindentBlock(bodyText, bodyIndent, indentStyle, eol);
  if (!formattedBody.empty() && !formattedBody.ends_with('\n')) formattedBody.append(eol);
  if (!tailReturnExpr.empty()) {
    formattedBody += bodyIndent + tailReturnExpr;
    formattedBody.append(eol);
  }

  std::string newFn;
  newFn.append(eol);
  newFn.append(eol);
  newFn += fnIndent;
  if (needsAsync) newFn += "async ";
  if (needsUnsafe) newFn += "unsafe ";
  newFn += "fn " + std::string(functionName) + filteredGenerics + "(";
  for (std::size_t i = 0; i < paramDecls.size(); ++i) {
    if (i > 0) newFn += ", ";
    newFn += paramDecls[i];
  }
  newFn += ")";
  if (!finalReturnType.empty()) newFn += " -> " + finalReturnType;
  newFn += filteredWhere;
  newFn += " {";
  newFn.append(eol);
  newFn += formattedBody;
  newFn += fnIndent + "}";

  std::string callExpr = (usesSelf && enclosingFn.isMethod ? "self." : "") +
                         std::string(functionName) + "(";
  for (std::size_t i = 0; i < callArgs.size(); ++i) {
    if (i > 0) callExpr += ", ";
    callExpr += callArgs[i];
  }
  callExpr += ")";
  if (needsAsync) callExpr += ".await";
  if (hasErrorProp) callExpr += "?";

  const std::uint64_t replaceStart = lineStartOffset(sourceUtf8, trimmed.start);
  const std::uint64_t replaceEnd = lineEndWithNewline(sourceUtf8, trimmed.end);
  std::string callLine = callIndent + callBindingPrefix + callExpr + ";";
  callLine.append(eol);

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
  fe.edits.push_back(SpanEdit{SyntaxSpan{replaceStart, replaceEnd, 0, 0}, std::move(callLine)});
  fe.edits.push_back(SpanEdit{SyntaxSpan{enclosingFn.fullSpan.end, enclosingFn.fullSpan.end, 0, 0},
                              std::move(newFn)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<PatchSet, RefactorError> planRustInlineVariable(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Rust `let` variable to inline.")});
  }
  const SyntaxSpan tokSpan = parsed.tokens.tokens[*tokIdxOpt].span;

  const RustLetInfo* targetLet = nullptr;
  for (const auto& lt : parsed.lets) {
    if (lt.nameSpan == tokSpan) {
      targetLet = &lt;
      break;
    }
  }
  if (!targetLet) {
    for (const auto& ref : parsed.scopeGraph.references()) {
      if (ref.span == tokSpan && ref.resolvedSymbol != kInvalidSymbolId) {
        const NodeId declNode = parsed.scopeGraph.symbol(ref.resolvedSymbol).declNode;
        for (const auto& lt : parsed.lets) {
          if (lt.nodeId == declNode) {
            targetLet = &lt;
            break;
          }
        }
        break;
      }
    }
  }
  if (!targetLet || targetLet->initSpan.isEmpty()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Target is not an initialized `let` binding.")});
  }

  const auto symOpt = parsed.scopeGraph.symbolForDeclNode(targetLet->nodeId);
  if (!symOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InternalError,
        QStringLiteral("Could not resolve symbol binding for local variable.")});
  }

  std::vector<SymbolReference> uses;
  for (const auto& ref : parsed.scopeGraph.references()) {
    if (ref.isMemberField || ref.resolvedSymbol != *symOpt) continue;
    if (ref.isWrite || ref.isMutBorrow) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::SemanticConflict,
          QStringLiteral("Cannot inline mutated variable '%1'.")
              .arg(QString::fromStdString(targetLet->name))});
    }
    uses.push_back(ref);
  }

  InlineSafetyRequest sreq;
  sreq.arena = &parsed.arena;
  sreq.scopeGraph = &parsed.scopeGraph;
  sreq.bodyOrInitializerNode = targetLet->nodeId;
  sreq.useCount = uses.size();
  const InlineSafetyResult safety = analyzeInlineSafety(sreq);
  if (safety.requiresTempBindings) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot inline side-effecting initializer of '%1' referenced %2 times.")
            .arg(QString::fromStdString(targetLet->name))
            .arg(uses.size())});
  }

  const std::string_view initText = trimSv(targetLet->initSpan.slice(sourceUtf8));
  const ExprPrecedence initPrec = classifyExpressionPrecedence(initText);

  PatchSet patch;
  patch.title = QStringLiteral("Inline Variable '%1'").arg(QString::fromStdString(targetLet->name));
  patch.actionKind = ActionKind::Inline;
  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;

  const std::uint64_t delStart = lineStartOffset(sourceUtf8, targetLet->stmtSpan.start);
  const std::uint64_t delEnd = lineEndWithNewline(sourceUtf8, targetLet->stmtSpan.end);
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

std::expected<PatchSet, RefactorError> planRustInlineFunction(
    std::string_view sourceUtf8,
    const DocumentId& documentId,
    const DocumentRevision& revision,
    const SyntaxSpan& selection) {
  const RustParsedFile parsed = parseRustFile(sourceUtf8);
  const auto tokIdxOpt = findTokenAtSpan(parsed.tokens, selection);
  if (!tokIdxOpt.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Place cursor on a Rust function call to inline.")});
  }
  const auto& toks = parsed.tokens.tokens;
  const std::size_t calleeTokIdx = *tokIdxOpt;
  if (toks[calleeTokIdx].kind != TriviaTokenKind::Identifier ||
      calleeTokIdx + 1 >= toks.size() || toks[calleeTokIdx + 1].kind != TriviaTokenKind::LParen) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Cursor must be on a function call identifier.")});
  }
  const auto closeParen = findMatchingDelimiter(parsed.tokens, calleeTokIdx + 1);
  if (!closeParen.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("Unclosed call argument list.")});
  }
  const SyntaxSpan callSpan =
      parsed.tokens.spanFromBytes(toks[calleeTokIdx].span.start, toks[*closeParen].span.end);
  const std::string calleeName(toks[calleeTokIdx].text(sourceUtf8));

  const RustFnInfo* calleeFn = nullptr;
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
  if (identifierAppearsInText(calleeFn->bodySpan.slice(sourceUtf8), calleeName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::SemanticConflict,
        QStringLiteral("Cannot inline recursive function '%1'.")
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
  sreq.reservedKeywords = rustKeywords();
  const InlineSafetyResult safety = analyzeInlineSafety(sreq);

  std::string_view rawBody = calleeFn->bodySpan.slice(sourceUtf8);
  if (rawBody.size() >= 2 && rawBody.front() == '{' && rawBody.back() == '}') {
    rawBody = trimSv(rawBody.substr(1, rawBody.size() - 2));
  }

  std::unordered_map<std::string, std::string> renameMap;
  for (const auto& ar : safety.alphaRenames) {
    renameMap[ar.originalName] = ar.renamedName;
  }
  std::unordered_set<std::size_t> tempParamIndices(safety.tempBindingParamIndices.begin(),
                                                   safety.tempBindingParamIndices.end());
  const std::string callIndent = lineIndentAt(sourceUtf8, callSpan.start);
  const std::string_view eol = detectLineEnding(sourceUtf8);
  std::string prelude;
  for (std::size_t pi = 0; pi < calleeFn->params.size(); ++pi) {
    const std::string& pName = calleeFn->params[pi].name;
    if (tempParamIndices.contains(pi)) {
      prelude += callIndent + "let " + pName + " = " + argTexts[pi] + ";";
      prelude.append(eol);
    } else {
      renameMap[pName] = argTexts[pi];
    }
  }

  std::string rewrittenBody(rawBody);
  {
    const TokenStream bts = tokenizeWithTrivia(rewrittenBody, SyntaxLexProfile::rust());
    std::vector<SpanEdit> bEdits;
    for (std::size_t i = 0; i < bts.tokens.size(); ++i) {
      if (bts.tokens[i].kind != TriviaTokenKind::Identifier) continue;
      if (i > 0 && bts.tokens[i - 1].kind == TriviaTokenKind::Dot) continue;
      const std::string w(bts.tokens[i].text(rewrittenBody));
      const auto it = renameMap.find(w);
      if (it == renameMap.end()) continue;
      std::string repl = it->second;
      if (!isValidRustIdentifier(repl)) {
        const auto [outerPrec, slotInfo] = detectOuterContextAtToken(bts, rewrittenBody, i);
        repl = parenthesizeExpression(repl, classifyExpressionPrecedence(repl), outerPrec,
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

  std::size_t lastTopSemi = std::string::npos;
  int p = 0, b = 0, br = 0;
  for (std::size_t i = 0; i < rewrittenBody.size(); ++i) {
    const char c = rewrittenBody[i];
    if (c == '(') ++p;
    else if (c == ')' && p > 0) --p;
    else if (c == '[') ++b;
    else if (c == ']' && b > 0) --b;
    else if (c == '{') ++br;
    else if (c == '}' && br > 0) --br;
    else if (c == ';' && p == 0 && b == 0 && br == 0) lastTopSemi = i;
  }

  const IndentationStyle indentStyle = detectIndentation(sourceUtf8);
  std::string callReplacement;
  if (lastTopSemi != std::string::npos) {
    const std::string_view stmts = trimSv(std::string_view(rewrittenBody).substr(0, lastTopSemi + 1));
    const std::string_view tail = trimSv(std::string_view(rewrittenBody).substr(lastTopSemi + 1));
    if (!stmts.empty()) {
      prelude += reindentBlock(stmts, callIndent, indentStyle, eol);
      if (!prelude.ends_with('\n')) prelude.append(eol);
    }
    callReplacement = tail.empty() ? std::string("()") : std::string(tail);
  } else {
    callReplacement = std::string(trimSv(rewrittenBody));
  }

  PatchSet patch;
  patch.title = QStringLiteral("Inline Function '%1'").arg(QString::fromStdString(calleeName));
  patch.actionKind = ActionKind::Inline;
  for (const std::string& w : safety.warnings) {
    patch.warnings.push_back(QString::fromStdString(w));
  }
  patch.requiresPreview = !patch.warnings.empty();

  FileEdit fe;
  fe.kind = FileEditKind::Modify;
  fe.document = documentId;
  fe.expectedRevision = revision;
  if (!prelude.empty()) {
    const std::uint64_t stmtStart = lineStartOffset(sourceUtf8, callSpan.start);
    fe.edits.push_back(SpanEdit{SyntaxSpan{stmtStart, stmtStart, 0, 0}, std::move(prelude)});
  }
  fe.edits.push_back(SpanEdit{callSpan, std::move(callReplacement)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::rust
