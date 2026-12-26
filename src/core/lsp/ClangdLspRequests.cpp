/**
 * @file ClangdLspRequests.cpp
 * @brief Request cancellation, completion dispatch, hover queries, and virtual-buffer completion helpers for `ClangdLspClient`.
 */

#include "ClangdLspClient.hpp"
#include "ClangdLspScopeAnalyzer.hpp"
#include "ClangdLspTextHelpers.hpp"

#include <algorithm>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QUrl>

namespace gridlock::core {

void ClangdLspClient::parseClangdCompletionResponseForRequests(
    const QJsonObject& compResp,
    QVector<ClangdLspClient::LspCompletionItem>* intoItems) {
    if (!intoItems) return;
    const QJsonValue resultVal = compResp.value(QStringLiteral("result"));
    const QJsonArray items = resultVal.isObject()
                                 ? resultVal.toObject().value(QStringLiteral("items")).toArray()
                                 : resultVal.toArray();
    QSet<QString> seenLabels;
    seenLabels.reserve(intoItems->size() + items.size());
    for (const auto& existing : *intoItems) seenLabels.insert(existing.label);
    for (const QJsonValue& val : items) {
        const QJsonObject item = val.toObject();
        const int kind = item.value(QStringLiteral("kind")).toInt(0);
        const bool isSnippet = (item.value(QStringLiteral("insertTextFormat")).toInt(1) == 2) || (kind == 15);
        if (kind != 2 && kind != 3 && kind != 5 && kind != 6 && kind != 7 && kind != 10 && kind != 15 && kind != 22) continue;
        QString rawInsert = item.value(QStringLiteral("insertText")).toString();
        if (rawInsert.isEmpty()) {
            rawInsert = item.value(QStringLiteral("textEdit")).toObject().value(QStringLiteral("newText")).toString();
        }
        QString text = rawInsert.trimmed();
        if (text.isEmpty()) text = item.value(QStringLiteral("filterText")).toString().trimmed();
        if (text.isEmpty()) text = item.value(QStringLiteral("label")).toString().trimmed();
        while (!text.isEmpty() && (text.startsWith(QLatin1Char('.')) || text.startsWith(QLatin1Char(' ')) ||
                                   text.at(0).unicode() == 0x2022)) {
            text.remove(0, 1);
        }
        QString displayLabel = isSnippet ? item.value(QStringLiteral("label")).toString().trimmed() : text;
        if (displayLabel.isEmpty()) displayLabel = text;
        if (!isSnippet) {
            const int parenPos = text.indexOf(QLatin1Char('('));
            if (parenPos > 0) text = text.left(parenPos) + QStringLiteral("()");
            displayLabel = text;
        }
        if (displayLabel.isEmpty() || displayLabel.startsWith(QStringLiteral("__")) ||
            displayLabel.startsWith(QStringLiteral("operator")) || displayLabel.startsWith(QLatin1Char('~'))) {
            continue;
        }
        if (seenLabels.contains(displayLabel)) continue;
        seenLabels.insert(displayLabel);

        const QString kLabel = (kind == 15) ? QStringLiteral("Snippet")
                             : (kind == 2 || kind == 3) ? QStringLiteral("Method")
                             : (kind == 5 || kind == 10) ? QStringLiteral("Field")
                             : (kind == 6) ? QStringLiteral("Variable")
                             : QStringLiteral("Struct");
        QString dType = item.value(QStringLiteral("detail")).toString().trimmed();
        if (dType.isEmpty()) {
            const QJsonObject ld = item.value(QStringLiteral("labelDetails")).toObject();
            dType = ld.value(QStringLiteral("detail")).toString().trimmed();
            if (dType.isEmpty()) dType = ld.value(QStringLiteral("description")).toString().trimmed();
        }
        if (dType.isEmpty()) dType = kLabel.toLower();
        QString docText;
        const QJsonValue docVal = item.value(QStringLiteral("documentation"));
        if (docVal.isString()) {
            docText = docVal.toString().trimmed();
        } else if (docVal.isObject()) {
            docText = docVal.toObject().value(QStringLiteral("value")).toString().trimmed();
        }
        LspCompletionItem outItem;
        outItem.label = displayLabel;
        outItem.insertText = isSnippet && !rawInsert.isEmpty() ? rawInsert : text;
        outItem.kindLabel = kLabel;
        outItem.detailType = dType;
        outItem.isSnippet = isSnippet;
        outItem.documentation = docText;
        outItem.rawLspItem = item;
        intoItems->append(std::move(outItem));
    }
}

int ClangdLspClient::resolveCompletionItemAsync(const QJsonObject& rawCompletionItem) {
    if (rawCompletionItem.isEmpty() || (!isRunning() && !m_captureOutboundForTest)) return 0;
    const int reqId = m_nextRequestId++;
    m_pendingCompletionResolves.insert(reqId);
    QJsonObject req;
    req.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    req.insert(QStringLiteral("id"), reqId);
    req.insert(QStringLiteral("method"), QStringLiteral("completionItem/resolve"));
    req.insert(QStringLiteral("params"), rawCompletionItem);
    sendJsonRpc(req);
    return reqId;
}

bool ClangdLspClient::cancelRequest(int requestId) {
    if (requestId <= 0) return false;
    m_pendingCompletions.remove(requestId);
    m_pendingHovers.remove(requestId);
    m_pendingReferences.remove(requestId);
    if (m_pendingInlayHints.contains(requestId)) {
        const PendingInlayHint removed = m_pendingInlayHints.take(requestId);
        if (m_activeInlayReqIdByFile.value(removed.filePath, -1) == requestId) {
            m_activeInlayReqIdByFile.remove(removed.filePath);
        }
    }
    if (m_pendingSignatureHelps.contains(requestId)) {
        const PendingSignatureHelp removed = m_pendingSignatureHelps.take(requestId);
        if (m_activeSigReqIdByFile.value(removed.filePath, -1) == requestId) {
            m_activeSigReqIdByFile.remove(removed.filePath);
        }
    }
    if (m_pendingSemanticTokens.contains(requestId)) {
        const PendingSemanticTokens removed = m_pendingSemanticTokens.take(requestId);
        if (m_activeSemanticReqIdByFile.value(removed.filePath, -1) == requestId) {
            m_activeSemanticReqIdByFile.remove(removed.filePath);
        }
    }
    if (m_pendingCompletionRequestId == requestId) m_pendingCompletionRequestId = -1;
    if (m_process && m_process->state() != QProcess::NotRunning) {
        sendJsonRpc(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
            {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), requestId}}}
        });
    }
    return true;
}

bool ClangdLspClient::cancelCompletionSeq(quint64 completionSeq) {
    int targetReqId = -1;
    if (completionSeq == 0) {
        targetReqId = m_pendingCompletionRequestId;
    } else {
        for (auto it = m_pendingCompletions.cbegin(); it != m_pendingCompletions.cend(); ++it) {
            if (it.value().seq == completionSeq) { targetReqId = it.key(); break; }
        }
    }
    if (completionSeq == 0 || completionSeq == m_activeCompletionSeq) ++m_activeCompletionSeq;
    return targetReqId > 0 && cancelRequest(targetReqId);
}

quint64 ClangdLspClient::requestDocumentCompletionAsync(const QString& filePath,
                                                        const QString& sourceText,
                                                        int zeroBasedLine,
                                                        int zeroBasedCol,
                                                        const QString& triggerChar) {
    const QString normPath = detail::normalizeLocalPath(filePath);
    if (normPath.isEmpty() || QFileInfo(normPath).isDir()) return 0;

    if (m_pendingCompletionRequestId > 0) cancelRequest(m_pendingCompletionRequestId);
    syncDocument(normPath, sourceText);
    if (!m_process || m_process->state() == QProcess::NotRunning || !m_handshakeSent) return 0;

    const quint64 seq = ++m_activeCompletionSeq;
    const int compId = m_nextRequestId++;
    m_pendingCompletionRequestId = compId;
    m_pendingCompletions.insert(compId, PendingCompletion{seq, normPath});

    QJsonObject contextObj = {{QStringLiteral("triggerKind"), triggerChar.isEmpty() ? 1 : 2}};
    if (!triggerChar.isEmpty()) contextObj[QStringLiteral("triggerCharacter")] = triggerChar.left(1);

    const QString docUri = QUrl::fromLocalFile(normPath).toString();
    sendJsonRpc(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), compId},
        {QStringLiteral("method"), QStringLiteral("textDocument/completion")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
            {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), (std::max)(0, zeroBasedLine)}, {QStringLiteral("character"), (std::max)(0, zeroBasedCol)}}},
            {QStringLiteral("context"), contextObj}
        }}
    });
    return seq;
}

quint64 ClangdLspClient::requestVirtualCompletionAsync(const QString& filePath,
                                                       const QString& sourceCode,
                                                       int targetLineOneBased,
                                                       const QString& partialExpression) {
    if (sourceCode.isEmpty() || partialExpression.trimmed().isEmpty()) return 0;
    if (m_pendingCompletionRequestId > 0) cancelRequest(m_pendingCompletionRequestId);
    const QString normFile = detail::normalizeLocalPath(filePath);
    const QString fileParent = (!normFile.isEmpty() && !QFileInfo(normFile).isDir()) ? QFileInfo(normFile).absolutePath() : QString();
    const QString rootDir = resolveEffectiveRootDir(fileParent);
    if (!ensureServerInitialized(rootDir)) return 0;

    int zeroLine = 0, zeroCol = 0;
    const QString virtualDoc = buildVirtualCompletionDocument(sourceCode, targetLineOneBased, partialExpression, &zeroLine, &zeroCol);
    const QString virtualDir = !fileParent.isEmpty() ? fileParent : rootDir;
    const QString docUri = QUrl::fromLocalFile(virtualDir + QStringLiteral("/.__gridlock_virtual_comp.cpp")).toString();
    if (!m_activeDocumentUri.isEmpty()) {
        sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("textDocument/didClose")},
                                {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), m_activeDocumentUri}}}}}});
    }
    m_activeDocumentUri = docUri;
    sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
                            {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}, {QStringLiteral("languageId"), QStringLiteral("cpp")}, {QStringLiteral("version"), m_documentVersion++}, {QStringLiteral("text"), virtualDoc}}}}}});
    const quint64 seq = ++m_activeCompletionSeq;
    const int compId = m_nextRequestId++;
    m_pendingCompletionRequestId = compId;
    m_pendingCompletions.insert(compId, PendingCompletion{seq, filePath});
    sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), compId}, {QStringLiteral("method"), QStringLiteral("textDocument/completion")},
                            {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
                                                                   {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), zeroLine}, {QStringLiteral("character"), zeroCol}}}}}});
    return seq;
}

int ClangdLspClient::requestHoverAsync(const QString& filePath,
                                       int zeroBasedLine,
                                       int zeroBasedCol,
                                       const QPoint& globalPos) {
    if (!m_handshakeSent && !m_serverInitialized) {
        return 0;
    }
    const QString normPath = detail::normalizeLocalPath(filePath);
    const QString uriPath = normPath.isEmpty() ? filePath.trimmed() : normPath;
    if (uriPath.isEmpty()) {
        return 0;
    }

    const int reqId = m_nextRequestId++;
    m_pendingHovers.insert(reqId, PendingHover{uriPath, globalPos});
    const QString docUri = QUrl::fromLocalFile(uriPath).toString();
    sendJsonRpc(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), reqId},
        {QStringLiteral("method"), QStringLiteral("textDocument/hover")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
            {QStringLiteral("position"), QJsonObject{
                {QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                {QStringLiteral("character"), (std::max)(0, zeroBasedCol)}
            }}
        }}
    });
    return reqId;
}

int ClangdLspClient::requestHoverAsync(const QString& filePath,
                                       const QString& sourceText,
                                       int zeroBasedLine,
                                       int utf16Col,
                                       const QPoint& globalPos) {
    if (!isSupportedFile(filePath)) return 0;
    if (!sourceText.isEmpty() && (!m_serverInitialized || isRunning())) {
        syncDocument(filePath, sourceText);
    }
    return requestHoverAsync(filePath, zeroBasedLine, utf16Col, globalPos);
}

int ClangdLspClient::requestReferencesAsync(const QString& filePath,
                                            const QString& sourceText,
                                            int zeroBasedLine,
                                            int utf16Col,
                                            bool includeDeclaration) {
    if (!isSupportedFile(filePath)) return 0;
    const QString normPath = detail::normalizeLocalPath(filePath);
    const QString uriPath = normPath.isEmpty() ? filePath.trimmed() : normPath;
    if (uriPath.isEmpty()) return 0;
    if (!sourceText.isEmpty() && (!m_serverInitialized || isRunning())) {
        syncDocument(uriPath, sourceText);
    }
    if (!m_handshakeSent && !m_serverInitialized && !m_captureOutboundForTest) {
        return 0;
    }

    const int reqId = m_nextRequestId++;
    m_pendingReferences.insert(reqId, PendingReferences{uriPath});
    const QString docUri = QUrl::fromLocalFile(uriPath).toString();
    sendJsonRpc(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), reqId},
        {QStringLiteral("method"), QStringLiteral("textDocument/references")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
            {QStringLiteral("position"), QJsonObject{
                {QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                {QStringLiteral("character"), (std::max)(0, utf16Col)}
            }},
            {QStringLiteral("context"), QJsonObject{
                {QStringLiteral("includeDeclaration"), includeDeclaration}
            }}
        }}
    });
    return reqId;
}

QVector<ClangdLspClient::LspCompletionItem> ClangdLspClient::completeDetailedAtLine(
    const QString& filePath, const QString& sourceCode, int targetLineOneBased,
    const QString& partialExpression, std::chrono::milliseconds timeout) {
    QVector<LspCompletionItem> filtered = detail::analyzeStructuralCompletions(sourceCode, targetLineOneBased, partialExpression);
    if (timeout > std::chrono::milliseconds::zero()) {
        int zeroLine = 0, zeroCol = 0;
        const QString virtualDoc = buildVirtualCompletionDocument(sourceCode, targetLineOneBased, partialExpression, &zeroLine, &zeroCol);
        auto& cli = ClangdLspClient::instance();
        const QString normFile = detail::normalizeLocalPath(filePath);
        const QString fileParent = (!normFile.isEmpty() && !QFileInfo(normFile).isDir()) ? QFileInfo(normFile).absolutePath() : QString();
        const QString rootDir = cli.resolveEffectiveRootDir(fileParent);
        if (cli.ensureServerInitialized(rootDir)) {
            const QString virtualDir = !fileParent.isEmpty() ? fileParent : rootDir;
            const QString docUri = QUrl::fromLocalFile(virtualDir + QStringLiteral("/.__gridlock_virtual_comp.cpp")).toString();
            if (!cli.m_activeDocumentUri.isEmpty()) {
                cli.sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("textDocument/didClose")},
                                            {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), cli.m_activeDocumentUri}}}}}});
            }
            cli.m_activeDocumentUri = docUri;
            cli.sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
                                        {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}, {QStringLiteral("languageId"), QStringLiteral("cpp")}, {QStringLiteral("version"), cli.m_documentVersion++}, {QStringLiteral("text"), virtualDoc}}}}}});
            const int compId = cli.m_nextRequestId++;
            cli.sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), compId}, {QStringLiteral("method"), QStringLiteral("textDocument/completion")},
                                        {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
                                                                               {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), zeroLine}, {QStringLiteral("character"), zeroCol}}}}}});
            parseClangdCompletionResponseForRequests(cli.readResponseForId(compId, timeout), &filtered);
        }
    }
    return filtered;
}

QStringList ClangdLspClient::analyzeInScopeCompletions(const QString& sourceCode, int targetLineOneBased, const QString& partialExpression) {
    const auto detailed = completeDetailedAtLine(QString(), sourceCode, targetLineOneBased, partialExpression, std::chrono::milliseconds::zero());
    QStringList labels; labels.reserve(detailed.size());
    for (const auto& item : detailed) labels.append(item.label);
    return labels;
}

QStringList ClangdLspClient::completeExpressionAtLine(const QString& filePath, const QString& sourceCode, int targetLineOneBased, const QString& partialExpression, std::chrono::milliseconds timeout) {
    const auto detailed = completeDetailedAtLine(filePath, sourceCode, targetLineOneBased, partialExpression, timeout);
    QStringList labels; labels.reserve(detailed.size());
    for (const auto& item : detailed) labels.append(item.label);
    return labels;
}

}  // namespace gridlock::core
