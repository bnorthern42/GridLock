/**
 * @file LspSignatureHelpTypes.cpp
 * @brief Implementation of LSP 3.17 `textDocument/signatureHelp` builders, parsers,
 *        UTF-16 parameter-range slicing, and nested call-site scanning.
 */

#include "LspSignatureHelpTypes.hpp"

#include <QJsonArray>
#include <QStringList>

#include <algorithm>
#include <utility>
#include <vector>

namespace gridlock::core {

namespace {

[[nodiscard]] QString extractDocText(const QJsonValue& val) {
  if (val.isString()) return val.toString().trimmed();
  if (val.isObject()) return val.toObject().value(QStringLiteral("value")).toString().trimmed();
  return {};
}

[[nodiscard]] int utf16PosToLinearOffset(const QStringList& lines, int line, int colUtf16) {
  if (lines.isEmpty() || line < 0) return 0;
  const int clampedLine = (std::min)(line, static_cast<int>(lines.size()) - 1);
  int off = 0;
  for (int i = 0; i < clampedLine; ++i) {
    off += static_cast<int>(lines.at(i).size()) + 1;
  }
  const int clampedCol = std::clamp(colUtf16, 0, static_cast<int>(lines.at(clampedLine).size()));
  return off + clampedCol;
}

void linearOffsetToLineCol(const QStringList& lines,
                           int linearOff,
                           int* outLine,
                           int* outColUtf16) {
  int rem = (std::max)(0, linearOff);
  for (int i = 0; i < lines.size(); ++i) {
    const int len = static_cast<int>(lines.at(i).size());
    if (rem <= len || i + 1 == lines.size()) {
      if (outLine) *outLine = i;
      if (outColUtf16) *outColUtf16 = std::clamp(rem, 0, len);
      return;
    }
    rem -= (len + 1);
  }
  if (outLine) *outLine = 0;
  if (outColUtf16) *outColUtf16 = 0;
}

}  // namespace

std::pair<int, int> LspSignatureParameterInfo::resolveRangeInSignature(
    const QString& signatureLabel,
    int searchFromUtf16) const {
  const int sigLen = static_cast<int>(signatureLabel.size());
  if (hasOffsetRange) {
    const int s = std::clamp(labelStartUtf16, 0, sigLen);
    const int e = std::clamp(labelEndUtf16, s, sigLen);
    return {s, e};
  }
  if (labelText.isEmpty()) return {-1, -1};
  const int from = std::clamp(searchFromUtf16, 0, sigLen);
  int idx = signatureLabel.indexOf(labelText, from);
  if (idx < 0 && from > 0) {
    idx = signatureLabel.indexOf(labelText);
  }
  if (idx < 0) return {-1, -1};
  return {idx, (std::min)(sigLen, idx + static_cast<int>(labelText.size()))};
}

int LspSignatureHelp::clampedActiveSignature() const noexcept {
  if (signatures.isEmpty()) return 0;
  return std::clamp(activeSignature, 0, static_cast<int>(signatures.size()) - 1);
}

int LspSignatureHelp::effectiveActiveParameter(int sigIndex) const noexcept {
  if (sigIndex < 0 || sigIndex >= signatures.size()) return activeParameter;
  const auto& sig = signatures.at(sigIndex);
  const int raw = sig.activeParameter.has_value() ? *sig.activeParameter : activeParameter;
  if (sig.parameters.isEmpty()) return (std::max)(0, raw);
  return std::clamp(raw, 0, static_cast<int>(sig.parameters.size()) - 1);
}

namespace lsp_signature_help {

QJsonObject buildClientCapabilityJson() {
  return QJsonObject{
      {QStringLiteral("dynamicRegistration"), false},
      {QStringLiteral("contextSupport"), true},
      {QStringLiteral("signatureInformation"),
       QJsonObject{
           {QStringLiteral("documentationFormat"),
            QJsonArray{QStringLiteral("markdown"), QStringLiteral("plaintext")}},
           {QStringLiteral("parameterInformation"),
            QJsonObject{{QStringLiteral("labelOffsetSupport"), true}}},
           {QStringLiteral("activeParameterSupport"), true},
       }},
  };
}

QJsonObject buildSignatureHelpRequestJson(
    int requestId,
    const QString& filePath,
    const LspPosition& position,
    LspSignatureTriggerKind triggerKind,
    const QString& triggerCharacter,
    bool isRetrigger,
    const std::optional<LspSignatureHelp>& activeSignatureHelp) {
  QJsonObject contextObj{
      {QStringLiteral("triggerKind"), static_cast<int>(triggerKind)},
      {QStringLiteral("isRetrigger"), isRetrigger},
  };
  if (!triggerCharacter.isEmpty()) {
    contextObj.insert(QStringLiteral("triggerCharacter"), triggerCharacter);
  }
  if (isRetrigger && activeSignatureHelp.has_value() && !activeSignatureHelp->rawJson.isEmpty()) {
    contextObj.insert(QStringLiteral("activeSignatureHelp"), activeSignatureHelp->rawJson);
  }

  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("textDocument/signatureHelp")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("textDocument"),
            QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(filePath)}}},
           {QStringLiteral("position"),
            QJsonObject{{QStringLiteral("line"), position.line},
                        {QStringLiteral("character"), position.character}}},
           {QStringLiteral("context"), contextObj},
       }},
  };
}

LspSignatureHelp parseSignatureHelpResult(const QJsonValue& resultVal) {
  LspSignatureHelp help;
  if (!resultVal.isObject()) return help;
  const QJsonObject obj = resultVal.toObject();
  help.rawJson = obj;

  const QJsonArray sigsArr = obj.value(QStringLiteral("signatures")).toArray();
  help.signatures.reserve(sigsArr.size());
  for (const QJsonValue& sigVal : sigsArr) {
    if (!sigVal.isObject()) continue;
    const QJsonObject sigObj = sigVal.toObject();
    LspSignatureInfo info;
    info.label = sigObj.value(QStringLiteral("label")).toString();
    info.documentation = extractDocText(sigObj.value(QStringLiteral("documentation")));
    if (sigObj.contains(QStringLiteral("activeParameter")) &&
        !sigObj.value(QStringLiteral("activeParameter")).isNull()) {
      info.activeParameter = sigObj.value(QStringLiteral("activeParameter")).toInt(0);
    }

    const QJsonArray paramsArr = sigObj.value(QStringLiteral("parameters")).toArray();
    info.parameters.reserve(paramsArr.size());
    for (const QJsonValue& pVal : paramsArr) {
      if (!pVal.isObject()) continue;
      const QJsonObject pObj = pVal.toObject();
      LspSignatureParameterInfo pInfo;
      pInfo.documentation = extractDocText(pObj.value(QStringLiteral("documentation")));
      const QJsonValue lblVal = pObj.value(QStringLiteral("label"));
      if (lblVal.isArray()) {
        const QJsonArray rangeArr = lblVal.toArray();
        if (rangeArr.size() >= 2) {
          pInfo.labelStartUtf16 = rangeArr.at(0).toInt(-1);
          pInfo.labelEndUtf16 = rangeArr.at(1).toInt(-1);
          pInfo.hasOffsetRange = (pInfo.labelStartUtf16 >= 0 && pInfo.labelEndUtf16 >= pInfo.labelStartUtf16);
          if (pInfo.hasOffsetRange && pInfo.labelEndUtf16 <= info.label.size()) {
            pInfo.labelText = info.label.mid(pInfo.labelStartUtf16,
                                             pInfo.labelEndUtf16 - pInfo.labelStartUtf16);
          }
        }
      } else if (lblVal.isString()) {
        pInfo.labelText = lblVal.toString();
      }
      info.parameters.append(std::move(pInfo));
    }

    if (!info.label.isEmpty()) {
      help.signatures.append(std::move(info));
    }
  }

  help.activeSignature = (std::max)(0, obj.value(QStringLiteral("activeSignature")).toInt(0));
  help.activeParameter = (std::max)(0, obj.value(QStringLiteral("activeParameter")).toInt(0));
  if (!help.signatures.isEmpty()) {
    help.activeSignature = help.clampedActiveSignature();
  }
  return help;
}

CallSiteContext findEnclosingCallSite(const QString& sourceText,
                                      int cursorLineZeroBased,
                                      int cursorColUtf16) {
  CallSiteContext ctx;
  if (sourceText.isEmpty() || cursorLineZeroBased < 0) return ctx;

  const QStringList lines = sourceText.split(QLatin1Char('\n'));
  const int limit = utf16PosToLinearOffset(lines, cursorLineZeroBased, cursorColUtf16);
  if (limit <= 0) return ctx;

  // Forward lexical scan up to `limit` tracking strings, comments, and nested call frames.
  struct OpenFrame {
    QChar openChar;
    int linearPos = 0;
    int commaCount = 0;
    int braceDepth = 0;
    int bracketDepth = 0;
  };
  std::vector<OpenFrame> stack;

  bool inLineComment = false;
  bool inBlockComment = false;
  bool inDoubleQuote = false;
  bool inSingleQuote = false;
  int braceDepth = 0;
  int bracketDepth = 0;

  for (int i = 0; i < limit; ++i) {
    const QChar c = sourceText.at(i);
    const QChar next = (i + 1 < limit) ? sourceText.at(i + 1) : QChar();

    if (inLineComment) {
      if (c == QLatin1Char('\n')) inLineComment = false;
      continue;
    }
    if (inBlockComment) {
      if (c == QLatin1Char('*') && next == QLatin1Char('/')) {
        inBlockComment = false;
        ++i;
      }
      continue;
    }
    if (inDoubleQuote) {
      if (c == QLatin1Char('\\')) {
        ++i;
      } else if (c == QLatin1Char('"')) {
        inDoubleQuote = false;
      }
      continue;
    }
    if (inSingleQuote) {
      if (c == QLatin1Char('\\')) {
        ++i;
      } else if (c == QLatin1Char('\'')) {
        inSingleQuote = false;
      }
      continue;
    }

    if (c == QLatin1Char('/') && next == QLatin1Char('/')) {
      inLineComment = true;
      ++i;
      continue;
    }
    if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
      inBlockComment = true;
      ++i;
      continue;
    }
    if (c == QLatin1Char('"')) {
      inDoubleQuote = true;
      continue;
    }
    if (c == QLatin1Char('\'')) {
      inSingleQuote = true;
      continue;
    }

    if (c == QLatin1Char('{')) {
      ++braceDepth;
      continue;
    }
    if (c == QLatin1Char('}')) {
      if (braceDepth > 0) --braceDepth;
      // Pop any unclosed call frames opened inside a mismatched block.
      while (!stack.empty() && stack.back().braceDepth > braceDepth) {
        stack.pop_back();
      }
      continue;
    }
    if (c == QLatin1Char('[')) {
      ++bracketDepth;
      continue;
    }
    if (c == QLatin1Char(']')) {
      if (bracketDepth > 0) --bracketDepth;
      continue;
    }

    if (c == QLatin1Char('(')) {
      stack.push_back(OpenFrame{c, i, 0, braceDepth, bracketDepth});
    } else if (c == QLatin1Char('<')) {
      // Only treat `<` as a template argument list when immediately preceded by an identifier or `>`.
      int k = i - 1;
      while (k >= 0 && sourceText.at(k).isSpace()) --k;
      if (k >= 0 && (sourceText.at(k).isLetterOrNumber() || sourceText.at(k) == QLatin1Char('_') ||
                     sourceText.at(k) == QLatin1Char('>'))) {
        stack.push_back(OpenFrame{c, i, 0, braceDepth, bracketDepth});
      }
    } else if (c == QLatin1Char(')')) {
      while (!stack.empty() && stack.back().openChar == QLatin1Char('<')) {
        stack.pop_back();  // Discard unmatched `<` comparison operators inside `(...)`.
      }
      if (!stack.empty() && stack.back().openChar == QLatin1Char('(')) {
        stack.pop_back();
      }
    } else if (c == QLatin1Char('>')) {
      if (!stack.empty() && stack.back().openChar == QLatin1Char('<')) {
        stack.pop_back();
      }
    } else if (c == QLatin1Char(',')) {
      if (!stack.empty() && stack.back().braceDepth == braceDepth &&
          stack.back().bracketDepth == bracketDepth) {
        ++stack.back().commaCount;
      }
    } else if (c == QLatin1Char(';')) {
      // Statement terminator closes any unclosed template `<` frames.
      while (!stack.empty() && stack.back().openChar == QLatin1Char('<')) {
        stack.pop_back();
      }
    }
  }

  if (stack.empty()) return ctx;
  const OpenFrame& top = stack.back();
  ctx.insideCall = true;
  ctx.openChar = top.openChar;
  ctx.commaCount = top.commaCount;
  linearOffsetToLineCol(lines, top.linearPos, &ctx.openLineZeroBased, &ctx.openColUtf16);
  return ctx;
}

}  // namespace lsp_signature_help

}  // namespace gridlock::core
