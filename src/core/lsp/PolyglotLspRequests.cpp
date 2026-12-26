/**
 * @file PolyglotLspRequests.cpp
 * @brief Document synchronization, stale-request cancellation, and refactoring/navigation
 *        requests (`codeAction`, `codeAction/resolve`, `prepareRename`, `rename`,
 *        `references`, `formatting`, `rangeFormatting`, `documentSymbol`) for `PolyglotLspClient`.
 */

#include "PolyglotLspClient.hpp"

#include <QEventLoop>
#include <QTimer>

#include <algorithm>

namespace gridlock::core {

void PolyglotLspClient::trackFileRequest(ServerSession& session, const QString& normPath, int reqId) {
  if (!normPath.isEmpty() && reqId > 0) {
    session.activeReqIdsByFile[normPath].append(reqId);
  }
}

void PolyglotLspClient::untrackFileRequest(ServerSession& session, int reqId) {
  for (auto it = session.activeReqIdsByFile.begin(); it != session.activeReqIdsByFile.end(); ++it) {
    it.value().removeAll(reqId);
  }
}

void PolyglotLspClient::cancelRequest(PolyglotLspKind kind, int requestId) {
  auto* s = sessionFor(kind);
  if (!s || requestId <= 0) return;
  s->pendingHovers.remove(requestId);
  s->pendingReferences.remove(requestId);
  sendFrame(*s, QJsonObject{
                    {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                    {QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
                    {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), requestId}}},
                });
}

void PolyglotLspClient::cancelRequestForFile(const QString& filePath, int requestId) {
  auto* s = sessionForId(serverIdForFile(filePath));
  if (!s || requestId <= 0) return;
  s->pendingHovers.remove(requestId);
  s->pendingReferences.remove(requestId);
  sendFrame(*s, QJsonObject{
                    {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                    {QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
                    {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), requestId}}},
                });
}

void PolyglotLspClient::cancelInFlightForFile(ServerSession& session, const QString& normPath) {
  const QVector<int> ids = session.activeReqIdsByFile.take(normPath);
  for (int id : ids) {
    session.pendingCodeActions.remove(id);
    session.pendingHovers.remove(id);
    session.pendingPrepareRenames.remove(id);
    session.pendingRenames.remove(id);
    session.pendingReferences.remove(id);
    session.pendingFormattings.remove(id);
    session.pendingDocumentSymbols.remove(id);
    sendFrame(session, QJsonObject{
                           {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                           {QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
                           {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), id}}},
                       });
  }
}

void PolyglotLspClient::syncDocument(const QString& filePath, const QString& sourceText) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None) return;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (normPath.isEmpty()) return;

  const QString root = polyglot_lsp::discoverWorkspaceRoot(kind, normPath, m_workspaceRoot);
  if (!ensureServerInitialized(kind, root)) return;
  auto* s = sessionFor(kind);
  if (!s) return;

  const QString uri = lsp_code_action::toFileUri(normPath);
  const int prevVer = s->openDocumentVersions.value(normPath, 0);
  if (prevVer == 0) {
    s->openDocumentVersions.insert(normPath, 1);
    sendFrame(*s,
              QJsonObject{
                  {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                  {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
                  {QStringLiteral("params"),
                   QJsonObject{
                       {QStringLiteral("textDocument"),
                        QJsonObject{
                            {QStringLiteral("uri"), uri},
                            {QStringLiteral("languageId"), languageIdForFile(normPath)},
                            {QStringLiteral("version"), 1},
                            {QStringLiteral("text"), sourceText},
                        }},
                   }},
              });
  } else {
    cancelInFlightForFile(*s, normPath);
    const int nextVer = prevVer + 1;
    s->openDocumentVersions.insert(normPath, nextVer);
    sendFrame(*s,
              QJsonObject{
                  {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                  {QStringLiteral("method"), QStringLiteral("textDocument/didChange")},
                  {QStringLiteral("params"),
                   QJsonObject{
                       {QStringLiteral("textDocument"),
                        QJsonObject{{QStringLiteral("uri"), uri}, {QStringLiteral("version"), nextVer}}},
                       {QStringLiteral("contentChanges"),
                        QJsonArray{QJsonObject{{QStringLiteral("text"), sourceText}}}},
                   }},
              });
  }
}

void PolyglotLspClient::closeDocument(const QString& filePath) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  auto* s = sessionFor(kind);
  if (!s) return;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (normPath.isEmpty() || !s->openDocumentVersions.contains(normPath)) return;

  cancelInFlightForFile(*s, normPath);
  s->openDocumentVersions.remove(normPath);
  s->rawDiagnosticsByFile.remove(normPath);
  sendFrame(*s,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("method"), QStringLiteral("textDocument/didClose")},
                {QStringLiteral("params"),
                 QJsonObject{{QStringLiteral("textDocument"),
                              QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(normPath)}}}}},
            });
}

int PolyglotLspClient::documentVersion(const QString& filePath) const {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  const auto* s = sessionFor(kind);
  if (!s) return 0;
  return s->openDocumentVersions.value(lsp_code_action::normalizeUriOrPath(filePath), 0);
}

quint64 PolyglotLspClient::requestCodeActionsAsync(const QString& filePath,
                                                   const QString& sourceText,
                                                   const LspRange& range,
                                                   const QVector<LspDiagnostic>& diagnostics,
                                                   const QPoint& globalPos,
                                                   const QStringList& onlyKinds) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None) return 0;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (normPath.isEmpty()) return 0;

  const QString root = polyglot_lsp::discoverWorkspaceRoot(kind, normPath, m_workspaceRoot);
  if (!ensureServerInitialized(kind, root)) return 0;
  auto* s = sessionFor(kind);
  if (!s) return 0;

  if (s->openDocumentVersions.value(normPath, 0) == 0) {
    syncDocument(normPath, sourceText);
  }
  const int reqId = m_nextRequestId++;
  const quint64 seq = m_nextCodeActionSeq++;
  s->pendingCodeActions.insert(reqId, PendingCodeAction{seq, normPath, globalPos});
  trackFileRequest(*s, normPath, reqId);
  sendFrame(*s, lsp_code_action::buildCodeActionRequestJson(
                    reqId, normPath, range, diagnostics, onlyKinds,
                    s->rawDiagnosticsByFile.value(normPath)));
  return seq;
}

int PolyglotLspClient::resolveCodeActionAsync(const QString& filePath,
                                              const LspCodeActionItem& item) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  auto* s = sessionFor(kind);
  if (!s || (!s->serverInitialized && !s->handshakeSent)) return 0;
  const int reqId = m_nextRequestId++;
  s->pendingCodeResolves.insert(reqId, PendingCodeResolve{item});
  sendFrame(*s, lsp_code_action::buildCodeActionResolveRequestJson(reqId, item));
  return reqId;
}

int PolyglotLspClient::executeCommandAsync(const QString& filePath,
                                           const QString& command,
                                           const QJsonArray& arguments) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  auto* s = sessionFor(kind);
  if (!s || command.trimmed().isEmpty() || (!s->serverInitialized && !s->handshakeSent)) return 0;
  const int reqId = m_nextRequestId++;
  s->pendingCommands.insert(reqId, PendingCommand{command.trimmed()});
  sendFrame(*s, lsp_code_action::buildExecuteCommandRequestJson(reqId, command.trimmed(), arguments));
  return reqId;
}

int PolyglotLspClient::requestHoverAsync(const QString& filePath,
                                         const QString& sourceText,
                                         int zeroBasedLine,
                                         int utf16Col,
                                         const QPoint& globalPos) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None) return 0;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (normPath.isEmpty()) return 0;
  const QString root = polyglot_lsp::discoverWorkspaceRoot(kind, normPath, m_workspaceRoot);
  if (!ensureServerInitialized(kind, root)) return 0;
  auto* s = sessionFor(kind);
  if (!s) return 0;
  if (s->openDocumentVersions.value(normPath, 0) == 0) {
    syncDocument(normPath, sourceText);
  }

  const int reqId = m_nextRequestId++;
  s->pendingHovers.insert(reqId, PendingHover{normPath, globalPos});
  trackFileRequest(*s, normPath, reqId);
  sendFrame(*s,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), reqId},
                {QStringLiteral("method"), QStringLiteral("textDocument/hover")},
                {QStringLiteral("params"),
                 QJsonObject{
                     {QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(normPath)}}},
                     {QStringLiteral("position"),
                      QJsonObject{{QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                                  {QStringLiteral("character"), (std::max)(0, utf16Col)}}},
                 }},
            });
  return reqId;
}

int PolyglotLspClient::requestPrepareRenameAsync(const QString& filePath,
                                                 const QString& sourceText,
                                                 int zeroBasedLine,
                                                 int utf16Col) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None) return 0;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  const QString root = polyglot_lsp::discoverWorkspaceRoot(kind, normPath, m_workspaceRoot);
  if (!ensureServerInitialized(kind, root)) return 0;
  auto* s = sessionFor(kind);
  if (!s) return 0;
  if (s->openDocumentVersions.value(normPath, 0) == 0) syncDocument(normPath, sourceText);

  const int reqId = m_nextRequestId++;
  s->pendingPrepareRenames.insert(reqId, PendingFileRequest{normPath});
  trackFileRequest(*s, normPath, reqId);
  sendFrame(*s,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), reqId},
                {QStringLiteral("method"), QStringLiteral("textDocument/prepareRename")},
                {QStringLiteral("params"),
                 QJsonObject{
                     {QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(normPath)}}},
                     {QStringLiteral("position"),
                      QJsonObject{{QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                                  {QStringLiteral("character"), (std::max)(0, utf16Col)}}},
                 }},
            });
  return reqId;
}

int PolyglotLspClient::requestRenameAsync(const QString& filePath,
                                          const QString& sourceText,
                                          int zeroBasedLine,
                                          int utf16Col,
                                          const QString& newName) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None || newName.trimmed().isEmpty()) return 0;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  const QString root = polyglot_lsp::discoverWorkspaceRoot(kind, normPath, m_workspaceRoot);
  if (!ensureServerInitialized(kind, root)) return 0;
  auto* s = sessionFor(kind);
  if (!s) return 0;
  if (s->openDocumentVersions.value(normPath, 0) == 0) syncDocument(normPath, sourceText);

  const int reqId = m_nextRequestId++;
  s->pendingRenames.insert(reqId, PendingFileRequest{normPath});
  trackFileRequest(*s, normPath, reqId);
  sendFrame(*s,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), reqId},
                {QStringLiteral("method"), QStringLiteral("textDocument/rename")},
                {QStringLiteral("params"),
                 QJsonObject{
                     {QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(normPath)}}},
                     {QStringLiteral("position"),
                      QJsonObject{{QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                                  {QStringLiteral("character"), (std::max)(0, utf16Col)}}},
                     {QStringLiteral("newName"), newName.trimmed()},
                 }},
            });
  return reqId;
}

int PolyglotLspClient::requestReferencesAsync(const QString& filePath,
                                              const QString& sourceText,
                                              int zeroBasedLine,
                                              int utf16Col,
                                              bool includeDeclaration) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None) return 0;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  const QString root = polyglot_lsp::discoverWorkspaceRoot(kind, normPath, m_workspaceRoot);
  if (!ensureServerInitialized(kind, root)) return 0;
  auto* s = sessionFor(kind);
  if (!s) return 0;
  if (s->openDocumentVersions.value(normPath, 0) == 0) syncDocument(normPath, sourceText);

  const int reqId = m_nextRequestId++;
  s->pendingReferences.insert(reqId, PendingFileRequest{normPath});
  trackFileRequest(*s, normPath, reqId);
  sendFrame(*s,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), reqId},
                {QStringLiteral("method"), QStringLiteral("textDocument/references")},
                {QStringLiteral("params"),
                 QJsonObject{
                     {QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(normPath)}}},
                     {QStringLiteral("position"),
                      QJsonObject{{QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                                  {QStringLiteral("character"), (std::max)(0, utf16Col)}}},
                     {QStringLiteral("context"),
                      QJsonObject{{QStringLiteral("includeDeclaration"), includeDeclaration}}},
                 }},
            });
  return reqId;
}

int PolyglotLspClient::requestDocumentFormattingAsync(const QString& filePath,
                                                      const QString& sourceText,
                                                      int tabSize,
                                                      bool insertSpaces) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None) return 0;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  const QString root = polyglot_lsp::discoverWorkspaceRoot(kind, normPath, m_workspaceRoot);
  if (!ensureServerInitialized(kind, root)) return 0;
  auto* s = sessionFor(kind);
  if (!s) return 0;
  if (s->openDocumentVersions.value(normPath, 0) == 0) syncDocument(normPath, sourceText);

  const int reqId = m_nextRequestId++;
  s->pendingFormattings.insert(reqId, PendingFileRequest{normPath});
  trackFileRequest(*s, normPath, reqId);
  sendFrame(*s,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), reqId},
                {QStringLiteral("method"), QStringLiteral("textDocument/formatting")},
                {QStringLiteral("params"),
                 QJsonObject{
                     {QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(normPath)}}},
                     {QStringLiteral("options"),
                      QJsonObject{{QStringLiteral("tabSize"), (std::max)(1, tabSize)},
                                  {QStringLiteral("insertSpaces"), insertSpaces}}},
                 }},
            });
  return reqId;
}

int PolyglotLspClient::requestRangeFormattingAsync(const QString& filePath,
                                                   const QString& sourceText,
                                                   const LspRange& range,
                                                   int tabSize,
                                                   bool insertSpaces) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None) return 0;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  const QString root = polyglot_lsp::discoverWorkspaceRoot(kind, normPath, m_workspaceRoot);
  if (!ensureServerInitialized(kind, root)) return 0;
  auto* s = sessionFor(kind);
  if (!s) return 0;
  if (s->openDocumentVersions.value(normPath, 0) == 0) syncDocument(normPath, sourceText);

  const int reqId = m_nextRequestId++;
  s->pendingFormattings.insert(reqId, PendingFileRequest{normPath});
  trackFileRequest(*s, normPath, reqId);
  sendFrame(*s,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), reqId},
                {QStringLiteral("method"), QStringLiteral("textDocument/rangeFormatting")},
                {QStringLiteral("params"),
                 QJsonObject{
                     {QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(normPath)}}},
                     {QStringLiteral("range"), range.toJson()},
                     {QStringLiteral("options"),
                      QJsonObject{{QStringLiteral("tabSize"), (std::max)(1, tabSize)},
                                  {QStringLiteral("insertSpaces"), insertSpaces}}},
                 }},
            });
  return reqId;
}

int PolyglotLspClient::requestDocumentSymbolsAsync(const QString& filePath,
                                                   const QString& sourceText) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None) return 0;
  const QString normPath = lsp_code_action::normalizeUriOrPath(filePath);
  const QString root = polyglot_lsp::discoverWorkspaceRoot(kind, normPath, m_workspaceRoot);
  if (!ensureServerInitialized(kind, root)) return 0;
  auto* s = sessionFor(kind);
  if (!s) return 0;
  if (s->openDocumentVersions.value(normPath, 0) == 0) syncDocument(normPath, sourceText);

  const int reqId = m_nextRequestId++;
  s->pendingDocumentSymbols.insert(reqId, PendingFileRequest{normPath});
  trackFileRequest(*s, normPath, reqId);
  sendFrame(*s,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), reqId},
                {QStringLiteral("method"), QStringLiteral("textDocument/documentSymbol")},
                {QStringLiteral("params"),
                 QJsonObject{{QStringLiteral("textDocument"),
                              QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(normPath)}}}}},
            });
  return reqId;
}

PolyglotPrepareRenameResult PolyglotLspClient::prepareRenameSync(const QString& filePath,
                                                                 const QString& sourceText,
                                                                 int zeroBasedLine,
                                                                 int utf16Col,
                                                                 int timeoutMs) {
  PolyglotPrepareRenameResult result;
  bool done = false;
  int targetId = -1;
  QEventLoop loop;
  QMetaObject::Connection conn = connect(
      this, &PolyglotLspClient::prepareRenameReady, &loop,
      [&](int reqId, const QString&, const PolyglotPrepareRenameResult& res) {
        if (targetId > 0 && reqId != targetId) return;
        result = res;
        done = true;
        if (loop.isRunning()) loop.quit();
      });
  targetId = requestPrepareRenameAsync(filePath, sourceText, zeroBasedLine, utf16Col);
  if (targetId <= 0) {
    disconnect(conn);
    return result;
  }
  if (!done) {
    QTimer::singleShot((std::max)(100, timeoutMs), &loop, &QEventLoop::quit);
    loop.exec();
  }
  disconnect(conn);
  return result;
}

LspWorkspaceEdit PolyglotLspClient::renameSymbolSync(const QString& filePath,
                                                     const QString& sourceText,
                                                     int zeroBasedLine,
                                                     int utf16Col,
                                                     const QString& newName,
                                                     int timeoutMs,
                                                     QString* outError) {
  LspWorkspaceEdit edit;
  QString err;
  bool done = false;
  int targetId = -1;
  QEventLoop loop;
  QMetaObject::Connection conn = connect(
      this, &PolyglotLspClient::renameReady, &loop,
      [&](int reqId, const QString&, const LspWorkspaceEdit& resEdit, const QString& errMsg) {
        if (targetId > 0 && reqId != targetId) return;
        edit = resEdit;
        err = errMsg;
        done = true;
        if (loop.isRunning()) loop.quit();
      });
  targetId = requestRenameAsync(filePath, sourceText, zeroBasedLine, utf16Col, newName);
  if (targetId <= 0) {
    disconnect(conn);
    if (outError) *outError = QStringLiteral("Language server is offline or untrusted.");
    return edit;
  }
  if (!done) {
    QTimer::singleShot((std::max)(100, timeoutMs), &loop, &QEventLoop::quit);
    loop.exec();
  }
  disconnect(conn);
  if (outError) *outError = err;
  return edit;
}

QVector<LspLocation> PolyglotLspClient::findReferencesSync(const QString& filePath,
                                                           const QString& sourceText,
                                                           int zeroBasedLine,
                                                           int utf16Col,
                                                           bool includeDeclaration,
                                                           int timeoutMs) {
  QVector<LspLocation> locs;
  bool done = false;
  int targetId = -1;
  QEventLoop loop;
  QMetaObject::Connection conn = connect(
      this, &PolyglotLspClient::referencesReady, &loop,
      [&](int reqId, const QString&, const QVector<LspLocation>& resLocs, const QString&) {
        if (targetId > 0 && reqId != targetId) return;
        locs = resLocs;
        done = true;
        if (loop.isRunning()) loop.quit();
      });
  targetId = requestReferencesAsync(filePath, sourceText, zeroBasedLine, utf16Col, includeDeclaration);
  if (targetId <= 0) {
    disconnect(conn);
    return locs;
  }
  if (!done) {
    QTimer::singleShot((std::max)(100, timeoutMs), &loop, &QEventLoop::quit);
    loop.exec();
  }
  disconnect(conn);
  return locs;
}

QVector<LspTextEdit> PolyglotLspClient::formatDocumentSync(const QString& filePath,
                                                           const QString& sourceText,
                                                           int tabSize,
                                                           bool insertSpaces,
                                                           int timeoutMs) {
  QVector<LspTextEdit> edits;
  bool done = false;
  int targetId = -1;
  QEventLoop loop;
  QMetaObject::Connection conn = connect(
      this, &PolyglotLspClient::formattingReady, &loop,
      [&](int reqId, const QString&, const QVector<LspTextEdit>& resEdits, const QString&) {
        if (targetId > 0 && reqId != targetId) return;
        edits = resEdits;
        done = true;
        if (loop.isRunning()) loop.quit();
      });
  targetId = requestDocumentFormattingAsync(filePath, sourceText, tabSize, insertSpaces);
  if (targetId <= 0) {
    disconnect(conn);
    return edits;
  }
  if (!done) {
    QTimer::singleShot((std::max)(100, timeoutMs), &loop, &QEventLoop::quit);
    loop.exec();
  }
  disconnect(conn);
  return edits;
}

}  // namespace gridlock::core
