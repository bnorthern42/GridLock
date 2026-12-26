/**
 * @file ExtractRefactorEngine.cpp
 * @brief Implementation of C/C++ Extract Function / Extract Method inference and plan generation.
 */

#include "ExtractRefactorEngine.hpp"
#include "ExtractRefactorSyntax.hpp"
#include "RefactorValidator.hpp"

#include <QByteArray>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <unordered_map>

namespace gridlock::core::refactor {

namespace {

using namespace extract_detail;

bool isMutatingMethodName(const QString& method) {
  static const QSet<QString> kMutators = {
      QStringLiteral("push_back"), QStringLiteral("emplace_back"), QStringLiteral("pop_back"),
      QStringLiteral("clear"),     QStringLiteral("resize"),       QStringLiteral("reserve"),
      QStringLiteral("insert"),    QStringLiteral("emplace"),      QStringLiteral("erase"),
      QStringLiteral("append"),    QStringLiteral("assign"),       QStringLiteral("swap"),
      QStringLiteral("sort"),      QStringLiteral("push"),         QStringLiteral("pop"),
      QStringLiteral("reset"),     QStringLiteral("release"),
  };
  return kMutators.contains(method);
}

bool isAssignmentOp(const QString& op) {
  return op == QLatin1String("=") || op == QLatin1String("+=") || op == QLatin1String("-=") ||
         op == QLatin1String("*=") || op == QLatin1String("/=") || op == QLatin1String("%=") ||
         op == QLatin1String("&=") || op == QLatin1String("|=") || op == QLatin1String("^=") ||
         op == QLatin1String("<<=") || op == QLatin1String(">>=");
}

bool isTokenMutated(const std::vector<Token>& toks,
                    size_t idx,
                    size_t rangeEndTok,
                    bool isRawPointer = false) {
  const auto prev = prevCodeTok(toks, idx);
  if (prev.has_value()) {
    const QString& ps = toks[*prev].text;
    if (ps == QLatin1String("++") || ps == QLatin1String("--")) return true;
    if (ps == QLatin1String("&")) {
      const auto pprev = prevCodeTok(toks, *prev);
      const bool unaryAddr = !pprev.has_value() ||
                             (toks[*pprev].kind == TokKind::Symbol &&
                              toks[*pprev].text != QLatin1String(")") &&
                              toks[*pprev].text != QLatin1String("]"));
      if (unaryAddr) return true;
    }
  }

  size_t cur = idx;
  while (true) {
    const auto nxt = nextCodeTok(toks, cur);
    if (!nxt.has_value() || *nxt >= rangeEndTok) return false;
    const QString& ns = toks[*nxt].text;
    if (ns == QLatin1String("++") || ns == QLatin1String("--") || isAssignmentOp(ns)) {
      return true;
    }
    if (ns == QLatin1String("[")) {
      // Subscripting a raw pointer (`out[i] = ...`) mutates the pointee, not the pointer binding.
      if (isRawPointer) return false;
      int b = 1;
      size_t k = *nxt + 1;
      while (k < rangeEndTok && b > 0) {
        if (toks[k].kind == TokKind::Symbol) {
          if (toks[k].text == QLatin1String("[")) ++b;
          else if (toks[k].text == QLatin1String("]")) --b;
        }
        ++k;
      }
      if (b != 0) return false;
      cur = k - 1;
      continue;
    }
    if (ns == QLatin1String(".") || ns == QLatin1String("->")) {
      if (isRawPointer && ns == QLatin1String("->")) return false;
      const auto mem = nextCodeTok(toks, *nxt);
      if (!mem.has_value() || *mem >= rangeEndTok) return false;
      if (toks[*mem].kind == TokKind::Ident && isMutatingMethodName(toks[*mem].text)) {
        const auto lp = nextCodeTok(toks, *mem);
        if (lp.has_value() && *lp < rangeEndTok && toks[*lp].text == QLatin1String("(")) {
          return true;
        }
      }
      cur = *mem;
      continue;
    }
    return false;
  }
}

bool hasLeadingConstQualifier(const QString& typeStr) {
  const QStringList parts = typeStr.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
  return !parts.isEmpty() && (parts.first() == QLatin1String("const") ||
                              parts.last() == QLatin1String("const"));
}

bool isMemberOrNamespaceAccess(const std::vector<Token>& toks, size_t idx) {
  if (const auto prev = prevCodeTok(toks, idx); prev.has_value()) {
    const QString& ps = toks[*prev].text;
    if (ps == QLatin1String(".") || ps == QLatin1String("->") || ps == QLatin1String("::")) {
      return true;
    }
  }
  if (const auto nxt = nextCodeTok(toks, idx); nxt.has_value()) {
    if (toks[*nxt].text == QLatin1String("::")) return true;
  }
  return false;
}

Availability validateSelectionRaw(QByteArrayView src,
                                  ByteRange selection,
                                  const std::vector<Token>& toks,
                                  const std::vector<BraceBlock>& blocks,
                                  EnclosingFuncInfo* outFunc) {
  if (!selection.isOrdered() || selection.isEmpty()) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Select one or more statements to extract.")};
  }
  if (selection.end.value > static_cast<std::uint64_t>(src.size())) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Selection extends past the end of the document.")};
  }
  if (!RefactorValidator::isValidUtf8Boundary(src, selection.begin.value) ||
      !RefactorValidator::isValidUtf8Boundary(src, selection.end.value)) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Selection must start and end on UTF-8 code-point boundaries.")};
  }

  int paren = 0;
  int bracket = 0;
  int brace = 0;
  int codeTokens = 0;
  int loopDepth = 0;
  for (size_t i = 0; i < toks.size(); ++i) {
    const Token& t = toks[i];
    if (t.end <= selection.begin.value) continue;
    if (t.begin >= selection.end.value) break;
    if (t.begin < selection.begin.value || t.end > selection.end.value) {
      return Availability{AvailabilityState::InvalidSelection,
                          QStringLiteral("Selection splits a token, string literal, or comment.")};
    }
    if (isNonCode(t)) continue;
    ++codeTokens;
    if (t.kind == TokKind::Ident) {
      if (t.text == QLatin1String("for") || t.text == QLatin1String("while") ||
          t.text == QLatin1String("do") || t.text == QLatin1String("switch")) {
        ++loopDepth;
      } else if ((t.text == QLatin1String("break") || t.text == QLatin1String("continue")) &&
                 loopDepth == 0) {
        return Availability{
            AvailabilityState::InvalidSelection,
            QStringLiteral("Selection contains '%1' targeting an enclosing loop or switch.")
                .arg(t.text)};
      }
    } else if (t.kind == TokKind::Symbol) {
      if (t.text == QLatin1String("(")) ++paren;
      else if (t.text == QLatin1String(")")) --paren;
      else if (t.text == QLatin1String("[")) ++bracket;
      else if (t.text == QLatin1String("]")) --bracket;
      else if (t.text == QLatin1String("{")) ++brace;
      else if (t.text == QLatin1String("}")) {
        --brace;
        if (loopDepth > 0 && brace == 0) --loopDepth;
      }
      if (paren < 0 || bracket < 0 || brace < 0) {
        return Availability{
            AvailabilityState::InvalidSelection,
            QStringLiteral("Selected code has unbalanced braces, parentheses, or brackets.")};
      }
    }
  }
  if (codeTokens == 0) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Selection contains only whitespace or comments.")};
  }
  if (paren != 0 || bracket != 0 || brace != 0) {
    return Availability{
        AvailabilityState::InvalidSelection,
        QStringLiteral("Selected code has unbalanced braces, parentheses, or brackets.")};
  }

  auto fn = findEnclosingFunction(src, toks, blocks, selection);
  if (!fn.has_value()) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Selection must be inside a function or method body.")};
  }
  if (outFunc) *outFunc = std::move(*fn);
  return Availability{AvailabilityState::Available, {}};
}

QByteArray reindentBody(QByteArrayView selectedUtf8,
                        const QByteArray& targetBodyIndent,
                        const QByteArray& eol) {
  QByteArray norm = selectedUtf8.toByteArray();
  norm.replace("\r\n", "\n");
  QList<QByteArray> lines = norm.split('\n');
  while (!lines.isEmpty() && lines.first().trimmed().isEmpty()) lines.removeFirst();
  while (!lines.isEmpty() && lines.last().trimmed().isEmpty()) lines.removeLast();

  qsizetype minIndent = -1;
  for (const QByteArray& ln : lines) {
    if (ln.trimmed().isEmpty()) continue;
    qsizetype ws = 0;
    while (ws < ln.size() && (ln.at(ws) == ' ' || ln.at(ws) == '\t')) ++ws;
    if (minIndent < 0 || ws < minIndent) minIndent = ws;
  }
  if (minIndent < 0) minIndent = 0;

  QByteArray out;
  for (qsizetype i = 0; i < lines.size(); ++i) {
    const QByteArray& ln = lines.at(i);
    if (!ln.trimmed().isEmpty()) {
      out += targetBodyIndent + ln.mid((std::min)(minIndent, ln.size()));
    }
    if (i + 1 < lines.size()) out += eol;
  }
  return out;
}

QByteArray rewritePointerParamUses(QByteArrayView bodyUtf8, const QSet<QString>& ptrParams) {
  if (ptrParams.isEmpty()) return bodyUtf8.toByteArray();
  const std::vector<Token> toks = tokenize(bodyUtf8);
  QByteArray out = bodyUtf8.toByteArray();
  for (size_t i = toks.size(); i > 0; --i) {
    const Token& t = toks[i - 1];
    if (t.kind != TokKind::Ident || !ptrParams.contains(t.text)) continue;
    if (isMemberOrNamespaceAccess(toks, i - 1)) continue;
    const QByteArray repl = QByteArrayLiteral("(*") + t.text.toUtf8() + QByteArrayLiteral(")");
    out.replace(static_cast<qsizetype>(t.begin), static_cast<qsizetype>(t.end - t.begin), repl);
  }
  return out;
}

struct FullExtractComputation {
  EnclosingFuncInfo enclosingFunc;
  ExtractAnalysis analysis;
};

std::expected<FullExtractComputation, RefactorError> runAnalysis(const RefactorContext& ctx,
                                                                 const ExtractOptions& options,
                                                                 bool isCpp) {
  if (ctx.readOnly) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::Unsupported,
        QStringLiteral("Document is read-only; extract refactoring is unavailable.")});
  }
  const QByteArray utf8 = ctx.document.materializeUtf8();
  const std::vector<Token> toks = tokenize(utf8);
  const std::vector<BraceBlock> blocks = buildBraceTree(toks);

  EnclosingFuncInfo fn;
  const Availability avail = validateSelectionRaw(utf8, ctx.selection, toks, blocks, &fn);
  if (!avail.isAvailable()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidEdits, avail.reason});
  }

  const int selBlock = blockAtOffset(blocks, ctx.selection.begin.value);

  std::vector<VarDecl> outerVars;
  collectFunctionParams(toks, fn, &outerVars, isCpp);
  collectLocalDeclsInRange(toks, blocks, fn.bodyOpenByte + 1, ctx.selection.begin.value, selBlock,
                           &outerVars, isCpp);

  std::vector<VarDecl> innerVars;
  collectLocalDeclsInRange(toks, blocks, ctx.selection.begin.value, ctx.selection.end.value, -1,
                           &innerVars, isCpp);

  std::unordered_map<std::string, VarDecl> outerMap;
  for (const auto& v : outerVars) outerMap[v.name.toStdString()] = v;
  std::unordered_map<std::string, VarDecl> innerMap;
  for (const auto& v : innerVars) innerMap[v.name.toStdString()] = v;

  size_t selStartTok = 0;
  while (selStartTok < toks.size() && toks[selStartTok].begin < ctx.selection.begin.value) {
    ++selStartTok;
  }
  size_t selEndTok = selStartTok;
  while (selEndTok < toks.size() && toks[selEndTok].end <= ctx.selection.end.value) {
    ++selEndTok;
  }

  const bool willBeMethod =
      isCpp && !fn.classInfo.name.isEmpty() && options.placement != ExtractPlacement::FreeFunction;

  std::vector<QString> referencedOrder;
  QSet<QString> referencedSet;
  QSet<QString> mutatedOuter;
  QSet<QString> readOuter;
  bool mutatesMemberField = false;
  int returnStmtCount = 0;

  for (size_t i = selStartTok; i < selEndTok; ++i) {
    const Token& t = toks[i];
    if (t.kind != TokKind::Ident) continue;
    if (t.text == QLatin1String("return")) {
      ++returnStmtCount;
      continue;
    }
    if (cppKeywords().contains(t.text)) continue;
    if (isMemberOrNamespaceAccess(toks, i)) continue;
    if (innerMap.contains(t.text.toStdString())) continue;
    if (willBeMethod && fn.classInfo.memberNames.contains(t.text)) {
      if (isTokenMutated(toks, i, selEndTok)) mutatesMemberField = true;
      continue;
    }
    const auto outerIt = outerMap.find(t.text.toStdString());
    if (outerIt == outerMap.end()) continue;
    if (!referencedSet.contains(t.text)) {
      referencedSet.insert(t.text);
      referencedOrder.push_back(t.text);
    }
    if (isTokenMutated(toks, i, selEndTok, outerIt->second.isPtr)) {
      mutatedOuter.insert(t.text);
      const auto nxt = nextCodeTok(toks, i);
      const auto prev = prevCodeTok(toks, i);
      const bool pureOverwrite =
          nxt.has_value() && *nxt < selEndTok && toks[*nxt].text == QLatin1String("=") &&
          (!prev.has_value() ||
           (toks[*prev].text != QLatin1String("++") && toks[*prev].text != QLatin1String("--")));
      if (!pureOverwrite) readOuter.insert(t.text);
    } else {
      readOuter.insert(t.text);
    }
  }

  QSet<QString> liveOutInner;
  QSet<QString> liveOutOuter;
  for (size_t i = selEndTok; i < toks.size() && toks[i].end <= fn.bodyCloseByte; ++i) {
    const Token& t = toks[i];
    if (t.kind != TokKind::Ident || cppKeywords().contains(t.text)) continue;
    if (isMemberOrNamespaceAccess(toks, i)) continue;
    if (innerMap.contains(t.text.toStdString())) liveOutInner.insert(t.text);
    if (mutatedOuter.contains(t.text)) liveOutOuter.insert(t.text);
  }

  ExtractAnalysis analysis;
  analysis.isMethod = willBeMethod;
  analysis.enclosingClassName = willBeMethod ? fn.classInfo.name : QString();
  analysis.enclosingFunctionReturnType = fn.returnType;
  analysis.isConstMethod = willBeMethod && fn.isConstMethod && !mutatesMemberField;

  QString returnedOuterVar;
  if (returnStmtCount > 0) {
    analysis.returnType = fn.returnType;
    analysis.propagatesReturnStatement = true;
  } else if (liveOutInner.size() == 1 && liveOutOuter.isEmpty()) {
    const QString vName = *liveOutInner.cbegin();
    const VarDecl& decl = innerMap.at(vName.toStdString());
    analysis.returnType = decl.baseType;
    analysis.returnVariableName = vName;
    analysis.returnVariableDeclaredType = decl.baseType;
    analysis.returnVariableDeclaredInSelection = true;
  } else if (liveOutInner.isEmpty() && liveOutOuter.size() == 1 && mutatedOuter.size() == 1) {
    const QString vName = *liveOutOuter.cbegin();
    const VarDecl& decl = outerMap.at(vName.toStdString());
    if (!decl.isEnclosingRefParam && !decl.isEnclosingPtrParam) {
      analysis.returnType = decl.baseType;
      analysis.returnVariableName = vName;
      analysis.returnVariableDeclaredType = decl.baseType;
      analysis.returnVariableDeclaredInSelection = false;
      returnedOuterVar = vName;
    }
  }

  for (const QString& name : referencedOrder) {
    const VarDecl& decl = outerMap.at(name.toStdString());
    if (name == returnedOuterVar && !readOuter.contains(name)) continue;

    const bool mutatedParam = mutatedOuter.contains(name) && (name != returnedOuterVar);
    InferredParameter param;
    param.name = name;
    param.baseType = decl.baseType;
    param.mutated = mutatedParam;

    if (mutatedParam) {
      if (isCpp) {
        param.signatureType = decl.baseType + QLatin1Char('&');
      } else {
        param.signatureType = decl.baseType + QLatin1Char('*');
        param.passedByPointer = true;
      }
    } else if (name == returnedOuterVar || isTrivialValueType(decl.baseType)) {
      param.signatureType = decl.baseType;
    } else if (isCpp) {
      param.signatureType = hasLeadingConstQualifier(decl.baseType)
                                ? (decl.baseType + QLatin1Char('&'))
                                : (QStringLiteral("const ") + decl.baseType + QLatin1Char('&'));
    } else {
      param.signatureType = decl.baseType;
    }
    analysis.parameters.push_back(std::move(param));
  }

  return FullExtractComputation{std::move(fn), std::move(analysis)};
}

}  // namespace

Availability ExtractRefactorEngine::checkAvailability(const RefactorContext& ctx, bool isCpp) {
  if (ctx.readOnly) {
    return Availability{AvailabilityState::ReadOnly,
                        QStringLiteral("Document is read-only; extract refactoring is unavailable.")};
  }
  const QByteArray utf8 = ctx.document.materializeUtf8();
  const std::vector<Token> toks = tokenize(utf8);
  const std::vector<BraceBlock> blocks = buildBraceTree(toks);
  (void)isCpp;
  return validateSelectionRaw(utf8, ctx.selection, toks, blocks, nullptr);
}

std::expected<ExtractAnalysis, RefactorError> ExtractRefactorEngine::analyze(
    const RefactorContext& ctx,
    const ExtractOptions& options,
    bool isCpp) {
  auto computed = runAnalysis(ctx, options, isCpp);
  if (!computed.has_value()) return std::unexpected(std::move(computed.error()));
  return std::move(computed->analysis);
}

PlanResult ExtractRefactorEngine::planExtract(const RefactorContext& ctx,
                                              const ExtractOptions& options,
                                              bool isCpp,
                                              std::stop_token stop) {
  if (stop.stop_requested()) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Extract refactoring cancelled.")});
  }
  const QString fnName =
      options.functionName.trimmed().isEmpty() ? QStringLiteral("extracted")
                                               : options.functionName.trimmed();
  if (!isValidIdentifierName(fnName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is not a valid function identifier.").arg(fnName)});
  }

  auto computed = runAnalysis(ctx, options, isCpp);
  if (!computed.has_value()) return std::unexpected(std::move(computed.error()));
  if (stop.stop_requested()) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Extract refactoring cancelled.")});
  }

  const EnclosingFuncInfo& fn = computed->enclosingFunc;
  const ExtractAnalysis& an = computed->analysis;
  const QByteArray src = ctx.document.materializeUtf8();
  const QByteArray eol = detectEol(src);

  QStringList paramSigList;
  QStringList callArgList;
  QSet<QString> ptrParams;
  for (const auto& p : an.parameters) {
    paramSigList.append(p.signatureType + QLatin1Char(' ') + p.name);
    if (p.passedByPointer) {
      callArgList.append(QLatin1Char('&') + p.name);
      ptrParams.insert(p.name);
    } else {
      callArgList.append(p.name);
    }
  }
  const QByteArray paramSig = paramSigList.join(QStringLiteral(", ")).toUtf8();
  const QByteArray callArgs = callArgList.join(QStringLiteral(", ")).toUtf8();

  ExtractPlacement placement = options.placement;
  if (placement == ExtractPlacement::Auto) {
    if (!an.isMethod) placement = ExtractPlacement::FreeFunction;
    else if (fn.isInlineInClass) placement = ExtractPlacement::InlineMethod;
    else placement = ExtractPlacement::OutOfLineMethod;
  }
  if (!an.isMethod) placement = ExtractPlacement::FreeFunction;

  const QByteArray defIndent =
      (placement == ExtractPlacement::OutOfLineMethod && fn.isInlineInClass)
          ? leadingIndentAt(src, fn.classInfo.closeBraceByte)
          : leadingIndentAt(src, fn.declStartByte);
  const QByteArray stepIndent = QByteArrayLiteral("  ");
  const QByteArray bodyIndent = defIndent + stepIndent;

  QByteArray bodySlice(src.data() + ctx.selection.begin.value,
                       static_cast<qsizetype>(ctx.selection.length()));
  if (!ptrParams.isEmpty()) bodySlice = rewritePointerParamUses(bodySlice, ptrParams);

  QByteArray formattedBody = reindentBody(bodySlice, bodyIndent, eol);

  if (!an.returnVariableName.isEmpty() && !an.returnVariableDeclaredInSelection) {
    const bool alreadyParam = std::any_of(
        an.parameters.cbegin(), an.parameters.cend(),
        [&](const InferredParameter& p) { return p.name == an.returnVariableName; });
    if (!alreadyParam) {
      const QByteArray zeroInit = isCpp ? QByteArrayLiteral("{};") : QByteArrayLiteral(" = {0};");
      formattedBody = bodyIndent + an.returnVariableDeclaredType.toUtf8() + QByteArrayLiteral(" ") +
                      an.returnVariableName.toUtf8() + zeroInit + eol + formattedBody;
    }
  }
  if (!an.returnVariableName.isEmpty()) {
    formattedBody += eol + bodyIndent + QByteArrayLiteral("return ") +
                     an.returnVariableName.toUtf8() + QByteArrayLiteral(";");
  }

  const QByteArray constSuffix = an.isConstMethod ? QByteArrayLiteral(" const") : QByteArray();
  const QByteArray qualPrefix = (placement == ExtractPlacement::OutOfLineMethod)
                                    ? (an.enclosingClassName.toUtf8() + QByteArrayLiteral("::"))
                                    : QByteArray();
  const QByteArray extractedDef =
      defIndent + an.returnType.toUtf8() + QByteArrayLiteral(" ") + qualPrefix + fnName.toUtf8() +
      QByteArrayLiteral("(") + paramSig + QByteArrayLiteral(")") + constSuffix +
      QByteArrayLiteral(" {") + eol + formattedBody + eol + defIndent + QByteArrayLiteral("}") +
      eol + eol;

  const QByteArray selPrefixIndent =
      (ctx.selection.begin.value == lineStartOffset(src, ctx.selection.begin.value))
          ? leadingIndentAt(src, ctx.selection.begin.value)
          : QByteArray();
  const bool hadTrailingEol =
      ctx.selection.length() > 0 && src[static_cast<qsizetype>(ctx.selection.end.value - 1)] == '\n';

  QByteArray callStmt = selPrefixIndent;
  if (an.propagatesReturnStatement) {
    if (an.returnType == QLatin1String("void")) {
      callStmt += fnName.toUtf8() + QByteArrayLiteral("(") + callArgs + QByteArrayLiteral(");") +
                  eol + leadingIndentAt(src, ctx.selection.begin.value) + QByteArrayLiteral("return;");
    } else {
      callStmt += QByteArrayLiteral("return ") + fnName.toUtf8() + QByteArrayLiteral("(") +
                  callArgs + QByteArrayLiteral(");");
    }
  } else if (!an.returnVariableName.isEmpty()) {
    if (an.returnVariableDeclaredInSelection) {
      callStmt += an.returnVariableDeclaredType.toUtf8() + QByteArrayLiteral(" ") +
                  an.returnVariableName.toUtf8() + QByteArrayLiteral(" = ") + fnName.toUtf8() +
                  QByteArrayLiteral("(") + callArgs + QByteArrayLiteral(");");
    } else {
      callStmt += an.returnVariableName.toUtf8() + QByteArrayLiteral(" = ") + fnName.toUtf8() +
                  QByteArrayLiteral("(") + callArgs + QByteArrayLiteral(");");
    }
  } else {
    callStmt += fnName.toUtf8() + QByteArrayLiteral("(") + callArgs + QByteArrayLiteral(");");
  }
  if (hadTrailingEol) callStmt += eol;

  DocumentEdit docEdit;
  docEdit.document = ctx.document.id;
  docEdit.expectedRevision = ctx.document.revision;

  if (placement == ExtractPlacement::OutOfLineMethod && fn.classInfo.blockIdx >= 0) {
    const QByteArray memberIndent =
        leadingIndentAt(src, fn.classInfo.closeBraceByte) + stepIndent;
    const QByteArray declStmt =
        memberIndent + an.returnType.toUtf8() + QByteArrayLiteral(" ") + fnName.toUtf8() +
        QByteArrayLiteral("(") + paramSig + QByteArrayLiteral(")") + constSuffix +
        QByteArrayLiteral(";") + eol;
    if (fn.isInlineInClass) {
      docEdit.edits.push_back(
          TextEdit{ByteRange{ByteOffset{fn.declStartByte}, ByteOffset{fn.declStartByte}},
                   leadingIndentAt(src, fn.declStartByte) + an.returnType.toUtf8() +
                       QByteArrayLiteral(" ") + fnName.toUtf8() + QByteArrayLiteral("(") +
                       paramSig + QByteArrayLiteral(")") + constSuffix + QByteArrayLiteral(";") +
                       eol});
      const std::uint64_t afterClass = fn.classInfo.afterSemicolonByte;
      docEdit.edits.push_back(
          TextEdit{ByteRange{ByteOffset{afterClass}, ByteOffset{afterClass}},
                   eol + eol + extractedDef.trimmed() + eol});
    } else {
      const std::uint64_t classCloseLine = lineStartOffset(src, fn.classInfo.closeBraceByte);
      docEdit.edits.push_back(
          TextEdit{ByteRange{ByteOffset{classCloseLine}, ByteOffset{classCloseLine}}, declStmt});
      docEdit.edits.push_back(
          TextEdit{ByteRange{ByteOffset{fn.declStartByte}, ByteOffset{fn.declStartByte}},
                   extractedDef});
    }
  } else {
    docEdit.edits.push_back(
        TextEdit{ByteRange{ByteOffset{fn.declStartByte}, ByteOffset{fn.declStartByte}},
                 extractedDef});
  }
  docEdit.edits.push_back(TextEdit{ctx.selection, callStmt});

  auto validated = RefactorValidator::validateDocumentEdit(docEdit, ctx.document);
  if (!validated.has_value()) {
    return std::unexpected(std::move(validated.error()));
  }
  docEdit.edits = std::move(*validated);

  RefactorPlan plan;
  plan.title = an.isMethod ? QStringLiteral("Extract Method '%1'").arg(fnName)
                           : QStringLiteral("Extract Function '%1'").arg(fnName);
  plan.description = an.isMethod
                         ? QStringLiteral("Extracts selected statements into %1::%2.")
                               .arg(an.enclosingClassName, fnName)
                         : QStringLiteral("Extracts selected statements into %1.").arg(fnName);
  plan.documents.push_back(std::move(docEdit));
  plan.requiresPreview = true;
  return plan;
}

ExtractFunctionAction::ExtractFunctionAction(bool isCpp, ExtractPlacement defaultPlacement)
    : m_isCpp(isCpp), m_defaultPlacement(defaultPlacement) {}

ActionDescriptor ExtractFunctionAction::descriptor() const {
  return ActionDescriptor{
      .id = QString(kActionId),
      .title = m_isCpp ? QStringLiteral("&Extract Function / Method...")
                       : QStringLiteral("&Extract Function..."),
      .category = QStringLiteral("Refactor"),
      .requirement = AnalysisRequirement::SyntaxTree,
      .supportsMultiFile = false,
      .inputSpec = ActionInputSpec{ActionInputKind::ExtractFunctionDialog,
                                   m_isCpp ? QStringLiteral("Extract Function / Method...")
                                           : QStringLiteral("Extract Function..."),
                                   QStringLiteral("New function / subroutine name:"),
                                   QStringLiteral("extracted"),
                                   QStringLiteral("refactorExtractFnPromptDialog")},
      .menuObjectName = QStringLiteral("refactorAction_extract_function"),
      .accessibleName = m_isCpp ? QStringLiteral("Extract Function / Method")
                                : QStringLiteral("Extract Function"),
      .defaultShortcut = {},
  };
}

Availability ExtractFunctionAction::availability(const RefactorContext& ctx) const {
  return ExtractRefactorEngine::checkAvailability(ctx, m_isCpp);
}

PlanResult ExtractFunctionAction::plan(const RefactorContext& ctx,
                                       const ActionArguments& args,
                                       std::stop_token stop) const {
  ExtractOptions opts;
  opts.placement = m_defaultPlacement;
  if (const auto* extractArgs = std::get_if<ExtractFunctionArgs>(&args)) {
    opts.functionName = extractArgs->functionName;
    if (extractArgs->placement.has_value()) {
      switch (*extractArgs->placement) {
        case 1:
          opts.placement = ExtractPlacement::FreeFunction;
          break;
        case 2:
          opts.placement = ExtractPlacement::InlineMethod;
          break;
        case 3:
          opts.placement = ExtractPlacement::OutOfLineMethod;
          break;
        default:
          opts.placement = ExtractPlacement::Auto;
          break;
      }
    }
  } else if (std::holds_alternative<NoArgs>(args)) {
    opts.functionName = QStringLiteral("extracted");
  } else {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("ExtractFunctionAction requires ExtractFunctionArgs or NoArgs.")});
  }
  return ExtractRefactorEngine::planExtract(ctx, opts, m_isCpp, stop);
}

}  // namespace gridlock::core::refactor
