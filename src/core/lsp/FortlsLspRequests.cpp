/**
 * @file FortlsLspRequests.cpp
 * @brief LSP payload parsers, offline Fortran symbol/definition/completion fallbacks,
 *        and completion/hover/definition/documentSymbol request builders for FortlsLspClient.
 */

#include "FortlsLspClient.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>

namespace gridlock::core {

namespace detail {
QString fortlsLocalPathToUri(const QString& path);
}  // namespace detail

namespace {

QString uriToLocalPath(const QString& uri) {
  const QUrl url(uri);
  if (url.isLocalFile()) return QDir::cleanPath(url.toLocalFile());
  return QDir::cleanPath(uri);
}

QString lspSymbolKindName(int kind) {
  switch (kind) {
    case 2: return QStringLiteral("Module");
    case 5: return QStringLiteral("Type");
    case 6: return QStringLiteral("Subroutine");
    case 12: return QStringLiteral("Function");
    case 13: return QStringLiteral("Variable");
    case 14: return QStringLiteral("Constant");
    case 23: return QStringLiteral("Type");
    default: return QStringLiteral("Symbol");
  }
}

QString lspCompletionKindName(int kind) {
  switch (kind) {
    case 2: return QStringLiteral("Subroutine");
    case 3: return QStringLiteral("Function");
    case 5: return QStringLiteral("Field");
    case 6: return QStringLiteral("Variable");
    case 7: return QStringLiteral("Type");
    case 9: return QStringLiteral("Module");
    case 14: return QStringLiteral("Keyword");
    default: return QStringLiteral("Symbol");
  }
}

QString extractIdentifierAt(const QString& line, int col) {
  if (line.isEmpty()) return {};
  const int pos = std::clamp(col, 0, static_cast<int>(line.size()) - 1);
  auto isIdent = [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); };
  int start = pos;
  while (start > 0 && isIdent(line[start - 1])) --start;
  int end = pos;
  while (end < line.size() && isIdent(line[end])) ++end;
  if (end <= start) return {};
  return line.mid(start, end - start);
}

}  // namespace

QVector<FortlsLspClient::LspDiagnostic> FortlsLspClient::parsePublishDiagnostics(
    const QJsonObject& params,
    QString* outFilePath) {
  QVector<LspDiagnostic> out;
  const QString path = uriToLocalPath(params.value(QStringLiteral("uri")).toString());
  if (outFilePath) *outFilePath = path;
  const QJsonArray arr = params.value(QStringLiteral("diagnostics")).toArray();
  out.reserve(arr.size());
  for (const QJsonValue& v : arr) {
    const QJsonObject obj = v.toObject();
    const QJsonObject range = obj.value(QStringLiteral("range")).toObject();
    const QJsonObject start = range.value(QStringLiteral("start")).toObject();
    const QJsonObject end = range.value(QStringLiteral("end")).toObject();
    LspDiagnostic d;
    d.line = start.value(QStringLiteral("line")).toInt(0) + 1;
    d.column = start.value(QStringLiteral("character")).toInt(0);
    d.endColumn = end.value(QStringLiteral("character")).toInt(d.column + 1);
    d.severity = obj.value(QStringLiteral("severity")).toInt(1);
    d.message = obj.value(QStringLiteral("message")).toString().trimmed();
    if (!d.message.isEmpty()) out.append(std::move(d));
  }
  return out;
}

QVector<FortlsDocumentSymbol> FortlsLspClient::parseDocumentSymbols(const QJsonValue& resultVal) {
  QVector<FortlsDocumentSymbol> out;
  if (!resultVal.isArray()) return out;
  auto visit = [&](auto&& self, const QJsonArray& arr, const QString& scope) -> void {
    for (const QJsonValue& v : arr) {
      const QJsonObject obj = v.toObject();
      FortlsDocumentSymbol sym;
      sym.name = obj.value(QStringLiteral("name")).toString().trimmed();
      sym.kind = lspSymbolKindName(obj.value(QStringLiteral("kind")).toInt(0));
      sym.detail = obj.value(QStringLiteral("detail")).toString().trimmed();
      if (sym.detail.isEmpty() && !scope.isEmpty()) sym.detail = scope;
      if (obj.contains(QStringLiteral("selectionRange"))) {
        const QJsonObject st = obj.value(QStringLiteral("selectionRange")).toObject()
                                   .value(QStringLiteral("start")).toObject();
        sym.line = st.value(QStringLiteral("line")).toInt(0) + 1;
        sym.column = st.value(QStringLiteral("character")).toInt(0);
      } else if (obj.contains(QStringLiteral("location"))) {
        const QJsonObject st = obj.value(QStringLiteral("location")).toObject()
                                   .value(QStringLiteral("range")).toObject()
                                   .value(QStringLiteral("start")).toObject();
        sym.line = st.value(QStringLiteral("line")).toInt(0) + 1;
        sym.column = st.value(QStringLiteral("character")).toInt(0);
      }
      if (!sym.name.isEmpty()) out.append(sym);
      if (obj.contains(QStringLiteral("children")) && obj.value(QStringLiteral("children")).isArray()) {
        self(self, obj.value(QStringLiteral("children")).toArray(), sym.name);
      }
    }
  };
  visit(visit, resultVal.toArray(), QString());
  return out;
}

QVector<FortlsLspClient::LspCompletionItem> FortlsLspClient::parseCompletionItems(
    const QJsonValue& resultVal) {
  QVector<LspCompletionItem> out;
  QJsonArray items;
  if (resultVal.isArray()) {
    items = resultVal.toArray();
  } else if (resultVal.isObject()) {
    items = resultVal.toObject().value(QStringLiteral("items")).toArray();
  }
  out.reserve(items.size());
  for (const QJsonValue& v : items) {
    const QJsonObject obj = v.toObject();
    LspCompletionItem item;
    item.label = obj.value(QStringLiteral("label")).toString().trimmed();
    item.insertText = obj.value(QStringLiteral("insertText")).toString().trimmed();
    if (item.insertText.isEmpty()) item.insertText = item.label;
    item.kindLabel = lspCompletionKindName(obj.value(QStringLiteral("kind")).toInt(0));
    item.detailType = obj.value(QStringLiteral("detail")).toString().trimmed();
    item.isSnippet = (obj.value(QStringLiteral("insertTextFormat")).toInt(1) == 2) ||
                     (obj.value(QStringLiteral("kind")).toInt(0) == 15);
    const QJsonValue dv = obj.value(QStringLiteral("documentation"));
    if (dv.isString()) item.documentation = dv.toString().trimmed();
    else if (dv.isObject()) item.documentation = dv.toObject().value(QStringLiteral("value")).toString().trimmed();
    item.rawLspItem = obj;
    if (!item.label.isEmpty()) out.append(std::move(item));
  }
  return out;
}

QString FortlsLspClient::parseHoverMarkdown(const QJsonValue& resultVal) {
  if (!resultVal.isObject()) return {};
  const QJsonValue contents = resultVal.toObject().value(QStringLiteral("contents"));
  if (contents.isString()) return contents.toString().trimmed();
  if (contents.isObject()) return contents.toObject().value(QStringLiteral("value")).toString().trimmed();
  if (contents.isArray()) {
    QStringList parts;
    for (const QJsonValue& elem : contents.toArray()) {
      if (elem.isString()) parts << elem.toString().trimmed();
      else if (elem.isObject()) parts << elem.toObject().value(QStringLiteral("value")).toString().trimmed();
    }
    parts.removeAll(QString());
    return parts.join(QStringLiteral("\n\n"));
  }
  return {};
}

FortlsLspClient::LspLocation FortlsLspClient::parseDefinitionLocation(const QJsonValue& resultVal) {
  QJsonObject locObj;
  if (resultVal.isObject()) {
    locObj = resultVal.toObject();
  } else if (resultVal.isArray() && !resultVal.toArray().isEmpty()) {
    locObj = resultVal.toArray().first().toObject();
  }
  LspLocation loc;
  const QString uri = locObj.contains(QStringLiteral("targetUri"))
                          ? locObj.value(QStringLiteral("targetUri")).toString()
                          : locObj.value(QStringLiteral("uri")).toString();
  if (uri.isEmpty()) return loc;
  const QJsonObject range = locObj.contains(QStringLiteral("targetSelectionRange"))
                                ? locObj.value(QStringLiteral("targetSelectionRange")).toObject()
                                : locObj.value(QStringLiteral("range")).toObject();
  const QJsonObject start = range.value(QStringLiteral("start")).toObject();
  const QJsonObject end = range.value(QStringLiteral("end")).toObject();
  loc.filePath = uriToLocalPath(uri);
  loc.line = start.value(QStringLiteral("line")).toInt(0) + 1;
  loc.column = start.value(QStringLiteral("character")).toInt(0);
  loc.endColumn = end.value(QStringLiteral("character")).toInt(loc.column + 1);
  return loc;
}

QVector<FortlsDocumentSymbol> FortlsLspClient::extractLocalFortranSymbols(const QString& sourceText) {
  QVector<FortlsDocumentSymbol> out;
  static const QRegularExpression kDeclRe(
      QStringLiteral(R"(^\s*(?:(?:pure|elemental|recursive|impure)\s+)*(?:(?:real|integer|logical|complex|character|double\s+precision|type\s*\([^)]*\))(?:\s*\([^)]*\))?\s+)?(program|module|subroutine|function|type)\s*(?:,\s*[^:]+::\s*|\s+)([a-zA-Z_][a-zA-Z0-9_]*))"),
      QRegularExpression::CaseInsensitiveOption);
  const QStringList lines = sourceText.split(QLatin1Char('\n'));
  for (int i = 0; i < lines.size(); ++i) {
    const QString trimmed = lines[i].trimmed();
    if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('!')) ||
        trimmed.startsWith(QStringLiteral("end "), Qt::CaseInsensitive) ||
        trimmed.compare(QStringLiteral("end"), Qt::CaseInsensitive) == 0 ||
        trimmed.startsWith(QStringLiteral("module procedure"), Qt::CaseInsensitive)) {
      continue;
    }
    if (const auto m = kDeclRe.match(lines[i]); m.hasMatch()) {
      const QString kw = m.captured(1).toLower();
      FortlsDocumentSymbol sym;
      sym.name = m.captured(2);
      sym.line = i + 1;
      sym.column = static_cast<int>(m.capturedStart(2));
      if (kw == QLatin1String("module")) sym.kind = QStringLiteral("Module");
      else if (kw == QLatin1String("program")) sym.kind = QStringLiteral("Program");
      else if (kw == QLatin1String("subroutine")) sym.kind = QStringLiteral("Subroutine");
      else if (kw == QLatin1String("function")) sym.kind = QStringLiteral("Function");
      else sym.kind = QStringLiteral("Type");
      sym.detail = trimmed.left(80);
      out.append(std::move(sym));
    }
  }
  return out;
}

FortlsLspClient::LspLocation FortlsLspClient::findLocalFortranDefinition(const QString& filePath,
                                                                         const QString& sourceText,
                                                                         int zeroBasedLine,
                                                                         int zeroBasedCol) {
  const QStringList lines = sourceText.split(QLatin1Char('\n'));
  if (zeroBasedLine < 0 || zeroBasedLine >= lines.size()) return {};
  const QString ident = extractIdentifierAt(lines[zeroBasedLine], zeroBasedCol);
  if (ident.isEmpty()) return {};
  const auto syms = extractLocalFortranSymbols(sourceText);
  for (const auto& s : syms) {
    if (s.name.compare(ident, Qt::CaseInsensitive) == 0) {
      return LspLocation{filePath, s.line, s.column, s.column + static_cast<int>(s.name.size())};
    }
  }
  return {};
}

QVector<FortlsLspClient::LspCompletionItem> FortlsLspClient::buildLocalFortranCompletions(
    const QString& sourceText,
    int zeroBasedLine,
    int zeroBasedCol) {
  QVector<LspCompletionItem> out;
  const QStringList lines = sourceText.split(QLatin1Char('\n'));
  QString prefix;
  if (zeroBasedLine >= 0 && zeroBasedLine < lines.size()) {
    const QString& ln = lines[zeroBasedLine];
    int start = std::clamp(zeroBasedCol, 0, static_cast<int>(ln.size()));
    while (start > 0 && (ln[start - 1].isLetterOrNumber() || ln[start - 1] == QLatin1Char('_'))) {
      --start;
    }
    prefix = ln.mid(start, std::clamp(zeroBasedCol, 0, static_cast<int>(ln.size())) - start);
  }
  auto matchesPrefix = [&](const QString& label) {
    return prefix.isEmpty() || label.startsWith(prefix, Qt::CaseInsensitive);
  };
  for (const auto& sym : extractLocalFortranSymbols(sourceText)) {
    if (matchesPrefix(sym.name)) {
      out.append(LspCompletionItem{sym.name, sym.name, sym.kind, sym.detail, {}, std::nullopt});
    }
  }
  static const QStringList kKeywords = {
      QStringLiteral("allocatable"), QStringLiteral("allocate"),   QStringLiteral("deallocate"),
      QStringLiteral("dimension"),   QStringLiteral("intent(in)"), QStringLiteral("intent(out)"),
      QStringLiteral("intent(inout)"), QStringLiteral("implicit none"), QStringLiteral("module"),
      QStringLiteral("subroutine"),  QStringLiteral("function"),   QStringLiteral("lbound"),
      QStringLiteral("ubound"),      QStringLiteral("shape"),      QStringLiteral("size"),
      QStringLiteral("use"),         QStringLiteral("real(8)"),    QStringLiteral("integer(4)")};
  for (const QString& kw : kKeywords) {
    if (matchesPrefix(kw)) {
      out.append(LspCompletionItem{kw, kw, QStringLiteral("Keyword"), QStringLiteral("Fortran"), {}, std::nullopt});
    }
  }
  return out;
}

quint64 FortlsLspClient::requestDocumentCompletionAsync(const QString& filePath,
                                                        const QString& sourceText,
                                                        int zeroBasedLine,
                                                        int zeroBasedCol,
                                                        const QString& triggerChar) {
  if (!isFortranFile(filePath)) return 0;
  const quint64 seq = m_nextCompletionSeq++;
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    const auto fallback = buildLocalFortranCompletions(sourceText, zeroBasedLine, zeroBasedCol);
    emit completionReady(seq, fallback);
    return seq;
  }
  syncDocument(clean, sourceText);
  const int reqId = m_nextRequestId++;
  m_pendingCompletions.insert(reqId, seq);
  QJsonObject params{
      {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), detail::fortlsLocalPathToUri(clean)}}},
      {QStringLiteral("position"),
       QJsonObject{{QStringLiteral("line"), zeroBasedLine},
                   {QStringLiteral("character"), zeroBasedCol}}},
  };
  if (!triggerChar.isEmpty()) {
    params.insert(QStringLiteral("context"),
                  QJsonObject{{QStringLiteral("triggerKind"), 2},
                              {QStringLiteral("triggerCharacter"), triggerChar}});
  }
  sendJsonRpcMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), reqId},
      {QStringLiteral("method"), QStringLiteral("textDocument/completion")},
      {QStringLiteral("params"), params},
  });
  return seq;
}

int FortlsLspClient::requestHoverAsync(const QString& filePath,
                                       int zeroBasedLine,
                                       int zeroBasedCol,
                                       const QPoint& globalPos) {
  if (!isFortranFile(filePath)) return 0;
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (!m_serverInitialized && !ensureServerInitialized(QFileInfo(clean).absolutePath()) &&
      !m_captureOutboundForTest) {
    return 0;
  }
  const int reqId = m_nextRequestId++;
  m_pendingHovers.insert(reqId, PendingHover{clean, globalPos});
  sendJsonRpcMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), reqId},
      {QStringLiteral("method"), QStringLiteral("textDocument/hover")},
      {QStringLiteral("params"),
       QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), detail::fortlsLocalPathToUri(clean)}}},
                   {QStringLiteral("position"),
                    QJsonObject{{QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                                {QStringLiteral("character"), (std::max)(0, zeroBasedCol)}}}}},
  });
  return reqId;
}

int FortlsLspClient::requestHoverAsync(const QString& filePath,
                                       const QString& sourceText,
                                       int zeroBasedLine,
                                       int utf16Col,
                                       const QPoint& globalPos) {
  if (!isFortranFile(filePath)) return 0;
  if (!sourceText.isEmpty() && (!m_serverInitialized || isRunning())) {
    syncDocument(filePath, sourceText);
  }
  return requestHoverAsync(filePath, zeroBasedLine, utf16Col, globalPos);
}

int FortlsLspClient::requestReferencesAsync(const QString& filePath,
                                            const QString& sourceText,
                                            int zeroBasedLine,
                                            int utf16Col,
                                            bool includeDeclaration) {
  if (!isFortranFile(filePath)) return 0;
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (!sourceText.isEmpty() && (!m_serverInitialized || isRunning())) {
    syncDocument(clean, sourceText);
  }
  if (!m_serverInitialized && !ensureServerInitialized(QFileInfo(clean).absolutePath()) &&
      !m_captureOutboundForTest) {
    return 0;
  }
  const int reqId = m_nextRequestId++;
  m_pendingReferences.insert(reqId, clean);
  sendJsonRpcMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), reqId},
      {QStringLiteral("method"), QStringLiteral("textDocument/references")},
      {QStringLiteral("params"),
       QJsonObject{{QStringLiteral("textDocument"),
                    QJsonObject{{QStringLiteral("uri"), detail::fortlsLocalPathToUri(clean)}}},
                   {QStringLiteral("position"),
                    QJsonObject{{QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                                {QStringLiteral("character"), (std::max)(0, utf16Col)}}},
                   {QStringLiteral("context"),
                    QJsonObject{{QStringLiteral("includeDeclaration"), includeDeclaration}}}}},
  });
  return reqId;
}

void FortlsLspClient::cancelRequestForFile(const QString& /*filePath*/, int requestId) {
  if (requestId <= 0) return;
  m_pendingHovers.remove(requestId);
  m_pendingReferences.remove(requestId);
  sendJsonRpcMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
      {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), requestId}}},
  });
}

FortlsLspClient::LspLocation FortlsLspClient::findDefinition(const QString& filePath,
                                                             const QString& sourceText,
                                                             int zeroBasedLine,
                                                             int zeroBasedCol) {
  if (!isFortranFile(filePath)) return {};
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    syncDocument(clean, sourceText);
    const int reqId = m_nextRequestId++;
    sendJsonRpcMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), reqId},
        {QStringLiteral("method"), QStringLiteral("textDocument/definition")},
        {QStringLiteral("params"),
         QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), detail::fortlsLocalPathToUri(clean)}}},
                     {QStringLiteral("position"),
                      QJsonObject{{QStringLiteral("line"), zeroBasedLine},
                                  {QStringLiteral("character"), zeroBasedCol}}}}},
    });
    const QJsonObject resp = waitForResponse(reqId, std::chrono::milliseconds(450));
    if (resp.contains(QStringLiteral("result"))) {
      const LspLocation loc = parseDefinitionLocation(resp.value(QStringLiteral("result")));
      if (!loc.filePath.isEmpty() && loc.line > 0) return loc;
    }
  }
  return findLocalFortranDefinition(clean, sourceText, zeroBasedLine, zeroBasedCol);
}

QVector<FortlsDocumentSymbol> FortlsLspClient::requestDocumentSymbols(const QString& filePath,
                                                                      const QString& sourceText) {
  if (!isFortranFile(filePath)) return {};
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    syncDocument(clean, sourceText);
    const int reqId = m_nextRequestId++;
    sendJsonRpcMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), reqId},
        {QStringLiteral("method"), QStringLiteral("textDocument/documentSymbol")},
        {QStringLiteral("params"),
         QJsonObject{{QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), detail::fortlsLocalPathToUri(clean)}}}}},
    });
    const QJsonObject resp = waitForResponse(reqId, std::chrono::milliseconds(450));
    if (resp.contains(QStringLiteral("result"))) {
      const auto syms = parseDocumentSymbols(resp.value(QStringLiteral("result")));
      if (!syms.isEmpty()) {
        emit documentSymbolsReady(clean, syms);
        return syms;
      }
    }
  }
  const auto localSyms = extractLocalFortranSymbols(sourceText);
  emit documentSymbolsReady(clean, localSyms);
  return localSyms;
}

}  // namespace gridlock::core
