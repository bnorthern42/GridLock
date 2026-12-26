/**
 * @file ClangdLspClient.cpp
 * @brief Implementation of the ClangdLspClient JSON-RPC 2.0 completion client and AST scope analyzer.
 *
 * Manages a persistent `clangd` child process speaking standard LSP Content-Length JSON-RPC 2.0
 * frames over stdio, splices unsaved breakpoint predicate expressions into virtual C++ documents,
 * and merges structural C++ struct/STL scope completions for deterministic sub-millisecond fallback.
 */

#include "ClangdLspClient.hpp"
#include "ClangdConfigGenerator.hpp"
#include "ClangdLspScopeAnalyzer.hpp"
#include "ClangdLspTextHelpers.hpp"
#include "../managers/ConfigManager.hpp"
#include "../utils/ErrorLog.hpp"

#include <algorithm>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace gridlock::core {

void ClangdLspClient::flushPendingOutbound() {
    if (!m_process || m_process->state() != QProcess::Running || !m_process->isOpen() || !m_process->isWritable()) return;
    while (!m_pendingOutboundFrames.isEmpty()) {
        m_process->write(m_pendingOutboundFrames.takeFirst());
    }
}

/**
 * @brief Writes or queues a framed JSON-RPC message to the clangd child process stdin without blocking the GUI thread.
 * @param payload JSON-RPC 2.0 request or notification object.
 */
void ClangdLspClient::sendJsonRpc(const QJsonObject& payload) {
    if (m_captureOutboundForTest) m_capturedOutboundForTest.append(payload);
    if (!m_process) return;
    const QByteArray frame = encodeLspMessage(payload);
    if (m_process->state() == QProcess::Starting) {
        m_pendingOutboundFrames.append(frame);
        return;
    }
    if (m_process->state() != QProcess::Running || !m_process->isOpen() || !m_process->isWritable()) return;
    flushPendingOutbound();
    m_process->write(frame);
}

/**
 * @brief Drains complete Content-Length frames from stdout, caching responses and emitting diagnostics/completions.
 *
 * Called both asynchronously from `QProcess::readyReadStandardOutput` and synchronously inside
 * `readResponseForId` so neither notifications nor request responses can be lost during nested waits.
 */
void ClangdLspClient::drainIncomingMessages() {
    if (!m_process || m_process->bytesAvailable() <= 0) {
        return;
    }
    processRawOutput(m_process->readAllStandardOutput());
}

void ClangdLspClient::processRawOutput(const QByteArray& data) {
    const auto framed = m_framer.feed(data);
    for (const QString& err : framed.errors) {
        glLogError("lsp", QStringLiteral("clangd framing error"), err);
        emit protocolError(err);
    }

    // Dispatch every complete Content-Length frame extracted by the bounded framer.
    for (const QByteArray& bodyBytes : framed.payloads) {
        const QJsonDocument doc = QJsonDocument::fromJson(bodyBytes);
        if (!doc.isObject()) {
            glLogWarn("lsp", QStringLiteral("clangd emitted non-object JSON-RPC frame"),
                      QString::fromUtf8(bodyBytes.left(240)));
            continue;
        }
        const QJsonObject obj = doc.object();

        // Dispatch asynchronous `textDocument/publishDiagnostics` notifications to UI listeners.
        const QString rpcMethod = obj.value(QStringLiteral("method")).toString();
        if (handleSemanticTokenNotificationOrRequest(rpcMethod, obj) ||
            handleWorkspaceServerRequest(rpcMethod, obj)) {
            continue;
        }
        if (rpcMethod == QStringLiteral("workspace/inlayHint/refresh")) {
            if (obj.contains(QStringLiteral("id"))) {
                sendJsonRpc(lsp_inlay_hint::buildRefreshAckResponseJson(obj.value(QStringLiteral("id"))));
            }
            emit inlayHintRefreshRequested();
            continue;
        }
        if (rpcMethod == QStringLiteral("textDocument/publishDiagnostics")) {
            const QString uri = obj.value(QStringLiteral("params")).toObject().value(QStringLiteral("uri")).toString();
            QString localPath = QUrl(uri).toLocalFile();
            // Ignore transient virtual completion buffers so real editor diagnostics remain pristine.
            if (!localPath.isEmpty() && !localPath.endsWith(QStringLiteral(".__gridlock_virtual_comp.cpp"))) {
                if (QFileInfo::exists(localPath)) {
                    const QString canon = QFileInfo(localPath).canonicalFilePath();
                    if (!canon.isEmpty()) localPath = canon;
                }
                const QVector<LspDiagnostic> diags = parsePublishDiagnostics(bodyBytes);
                m_latestDiagnostics.insert(localPath, diags);
                m_latestRawDiagnostics.insert(
                    localPath,
                    obj.value(QStringLiteral("params")).toObject().value(QStringLiteral("diagnostics")).toArray());
                emit diagnosticsPublished(localPath, diags);
            }
            continue;
        }

        // Route JSON-RPC responses (initialize ack, async hover, async completion, or bounded sync cache).
        if (obj.contains(QStringLiteral("id")) && !obj.contains(QStringLiteral("method"))) {
            const int id = obj.value(QStringLiteral("id")).toInt(-1);
            if (id < 0) continue;

            const QJsonObject resultObj = obj.value(QStringLiteral("result")).toObject();
            if (!m_serverInitialized && (id == m_initializeRequestId || resultObj.contains(QStringLiteral("capabilities")))) {
                m_serverInitialized = true;
                m_serverCapabilities = resultObj.value(QStringLiteral("capabilities")).toObject();
                updateSemanticTokensLegendFromCapabilities(m_serverCapabilities);
                if (!m_handshakeSent) {
                    sendJsonRpc(QJsonObject{
                        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                        {QStringLiteral("method"), QStringLiteral("initialized")},
                        {QStringLiteral("params"), QJsonObject{}}
                    });
                }
                continue;
            }

            if (m_pendingHovers.contains(id)) {
                const PendingHover pending = m_pendingHovers.take(id);
                QString markdown;
                if (!obj.contains(QStringLiteral("error"))) {
                    markdown = detail::extractHoverMarkdown(resultObj);
                    if (!markdown.isEmpty()) {
                        emit hoverResultReceived(markdown, pending.globalPos);
                    }
                }
                emit lspHoverReady(id, pending.filePath, markdown, pending.globalPos);
                continue;
            }

            if (m_pendingReferences.contains(id)) {
                const PendingReferences pending = m_pendingReferences.take(id);
                QVector<LspLocation> locs;
                QString errMsg;
                if (obj.contains(QStringLiteral("error")) && obj.value(QStringLiteral("error")).isObject()) {
                    errMsg = obj.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
                } else if (obj.value(QStringLiteral("result")).isArray()) {
                    const QJsonArray arr = obj.value(QStringLiteral("result")).toArray();
                    locs.reserve(arr.size());
                    for (const QJsonValue& v : arr) {
                        if (!v.isObject()) continue;
                        const QJsonObject o = v.toObject();
                        const QJsonObject r = o.value(QStringLiteral("range")).toObject();
                        const QJsonObject s = r.value(QStringLiteral("start")).toObject();
                        const QJsonObject e = r.value(QStringLiteral("end")).toObject();
                        const QString locPath = detail::normalizeLocalPath(o.value(QStringLiteral("uri")).toString());
                        if (!locPath.isEmpty()) {
                            locs.append(LspLocation{
                                locPath,
                                s.value(QStringLiteral("line")).toInt(0) + 1,
                                s.value(QStringLiteral("character")).toInt(0),
                                e.value(QStringLiteral("character")).toInt(0)});
                        }
                    }
                }
                emit lspReferencesReady(id, pending.filePath, locs, errMsg);
                continue;
            }

            if (m_pendingCompletions.contains(id)) {
                const PendingCompletion pending = m_pendingCompletions.take(id);
                if (m_pendingCompletionRequestId == id) m_pendingCompletionRequestId = -1;
                if (pending.seq == m_activeCompletionSeq && !obj.contains(QStringLiteral("error"))) {
                    QVector<LspCompletionItem> items;
                    parseClangdCompletionResponseForRequests(obj, &items);
                    emit completionReady(pending.seq, pending.filePath, items);
                }
                continue;
            }

            if (m_pendingCodeActions.contains(id)) {
                const PendingCodeAction pending = m_pendingCodeActions.take(id);
                QVector<LspCodeActionItem> actions;
                if (!obj.contains(QStringLiteral("error"))) {
                    actions = lsp_code_action::parseCodeActionsResult(obj.value(QStringLiteral("result")));
                } else {
                    glLogError("lsp", QStringLiteral("textDocument/codeAction returned JSON-RPC error"),
                               QStringLiteral("id=%1 file=%2 err=%3")
                                   .arg(id)
                                   .arg(pending.filePath,
                                        QString::fromUtf8(QJsonDocument(obj.value(QStringLiteral("error")).toObject())
                                                              .toJson(QJsonDocument::Compact))));
                }
                if (!pending.onlyKinds.isEmpty()) {
                    actions.erase(std::remove_if(actions.begin(), actions.end(), [&](const LspCodeActionItem& it) {
                        for (const QString& ok : pending.onlyKinds) {
                            if (!ok.isEmpty() && (it.kind == ok || it.kind.startsWith(ok + QLatin1Char('.')))) return false;
                        }
                        return true;
                    }), actions.end());
                }
                if (actions.isEmpty() && (pending.onlyKinds.isEmpty() || pending.onlyKinds.contains(QStringLiteral("quickfix")))) {
                    actions = lsp_code_action::synthesizeLocalQuickFixes(
                        pending.filePath, pending.sourceText, pending.range, pending.diagnostics);
                }
                if (actions.isEmpty()) {
                    glLogTrace("lsp", QStringLiteral("textDocument/codeAction yielded 0 actions"),
                               QStringLiteral("id=%1 file=%2 range=%3:%4..%5:%6 only=[%7]")
                                  .arg(id)
                                  .arg(pending.filePath)
                                  .arg(pending.range.start.line + 1)
                                  .arg(pending.range.start.character)
                                  .arg(pending.range.end.line + 1)
                                  .arg(pending.range.end.character)
                                  .arg(pending.onlyKinds.join(QStringLiteral(","))));
                }
                emit codeActionsReady(pending.seq, pending.filePath, actions, pending.globalPos);
                continue;
            }

            if (m_pendingCodeResolves.contains(id)) {
                const LspCodeActionItem baseItem = m_pendingCodeResolves.take(id);
                if (obj.contains(QStringLiteral("error"))) {
                    glLogError("lsp", QStringLiteral("codeAction/resolve returned JSON-RPC error"),
                               QStringLiteral("id=%1 title='%2' err=%3")
                                   .arg(id)
                                   .arg(baseItem.title,
                                        QString::fromUtf8(QJsonDocument(obj.value(QStringLiteral("error")).toObject())
                                                              .toJson(QJsonDocument::Compact))));
                }
                const LspCodeActionItem resolved = obj.contains(QStringLiteral("error"))
                                                       ? baseItem
                                                       : lsp_code_action::mergeResolvedCodeAction(
                                                             baseItem, obj.value(QStringLiteral("result")));
                emit codeActionResolved(id, resolved);
                continue;
            }

            if (m_pendingCompletionResolves.remove(id)) {
                if (!obj.contains(QStringLiteral("error"))) {
                    const QJsonObject resObj = obj.value(QStringLiteral("result")).toObject();
                    QString doc;
                    const QJsonValue dv = resObj.value(QStringLiteral("documentation"));
                    if (dv.isString()) doc = dv.toString().trimmed();
                    else if (dv.isObject()) doc = dv.toObject().value(QStringLiteral("value")).toString().trimmed();
                    const QString det = resObj.value(QStringLiteral("detail")).toString().trimmed();
                    emit completionItemResolved(id, doc, det);
                }
                continue;
            }

            if (m_pendingInlayHints.contains(id)) {
                const PendingInlayHint pending = m_pendingInlayHints.take(id);
                if (m_activeInlayReqIdByFile.value(pending.filePath, -1) == id) {
                    m_activeInlayReqIdByFile.remove(pending.filePath);
                }
                if (pending.generation == m_latestInlayGenByFile.value(pending.filePath, 0) &&
                    !obj.contains(QStringLiteral("error"))) {
                    const auto hints = lsp_inlay_hint::parseInlayHintsResult(obj.value(QStringLiteral("result")));
                    emit inlayHintsReady(pending.generation, pending.filePath, pending.range, hints);
                }
                continue;
            }

            if (m_pendingSignatureHelps.contains(id)) {
                const PendingSignatureHelp pending = m_pendingSignatureHelps.take(id);
                if (m_activeSigReqIdByFile.value(pending.filePath, -1) == id) {
                    m_activeSigReqIdByFile.remove(pending.filePath);
                }
                if (pending.generation == m_latestSigGenByFile.value(pending.filePath, 0) &&
                    !obj.contains(QStringLiteral("error"))) {
                    const auto help = lsp_signature_help::parseSignatureHelpResult(
                        obj.value(QStringLiteral("result")));
                    emit signatureHelpReady(pending.generation, pending.filePath, help);
                }
                continue;
            }

            if (m_pendingHierarchyPrepares.contains(id)) {
                const PendingHierarchyPrepare pending = m_pendingHierarchyPrepares.take(id);
                const QJsonValue resVal = obj.contains(QStringLiteral("error"))
                                              ? QJsonValue::Null
                                              : obj.value(QStringLiteral("result"));
                if (pending.isTypeHierarchy) {
                    emit typeHierarchyPrepared(
                        pending.seq, pending.filePath,
                        lsp_hierarchy::parseTypeHierarchyItems(resVal));
                } else {
                    emit callHierarchyPrepared(
                        pending.seq, pending.filePath,
                        lsp_hierarchy::parseCallHierarchyItems(resVal));
                }
                continue;
            }

            if (m_pendingHierarchyExpands.contains(id)) {
                const HierarchyExpandKind kind = m_pendingHierarchyExpands.take(id);
                const QJsonValue resVal = obj.contains(QStringLiteral("error"))
                                              ? QJsonValue::Null
                                              : obj.value(QStringLiteral("result"));
                switch (kind) {
                    case HierarchyExpandKind::IncomingCalls:
                        emit callHierarchyIncomingReady(
                            id, lsp_hierarchy::parseCallHierarchyIncomingCalls(resVal));
                        break;
                    case HierarchyExpandKind::OutgoingCalls:
                        emit callHierarchyOutgoingReady(
                            id, lsp_hierarchy::parseCallHierarchyOutgoingCalls(resVal));
                        break;
                    case HierarchyExpandKind::Supertypes:
                        emit typeHierarchySupertypesReady(
                            id, lsp_hierarchy::parseTypeHierarchyItems(resVal));
                        break;
                    case HierarchyExpandKind::Subtypes:
                        emit typeHierarchySubtypesReady(
                            id, lsp_hierarchy::parseTypeHierarchyItems(resVal));
                        break;
                }
                continue;
            }
            if (handleSemanticTokenResponse(id, obj) || handleExecuteCommandResponse(id, obj)) {
                continue;
            }

            if (!m_completedResponses.contains(id)) {
                m_completedResponseOrder.append(id);
            }
            m_completedResponses.insert(id, obj);
            while (m_completedResponseOrder.size() > kMaxCachedResponses) {
                const int staleId = m_completedResponseOrder.takeFirst();
                m_completedResponses.remove(staleId);
            }
        }
    }
}

/**
 * @brief Reads Content-Length framed JSON-RPC messages from clangd until `requestId` arrives.
 * @param requestId Monotonic JSON-RPC integer request identifier to await.
 * @param timeoutMs Maximum wait budget in milliseconds.
 * @return Decoded JSON-RPC response object, or empty QJsonObject on timeout.
 */
QJsonObject ClangdLspClient::readResponseForId(int requestId, std::chrono::milliseconds timeout) {
    if (m_completedResponses.contains(requestId)) {
        const QJsonObject finalResp = m_completedResponses.take(requestId);
    if (finalResp.isEmpty()) {
        glLogWarn("lsp", QStringLiteral("readResponseForId timed out or process exited before reply"),
                  QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(timeout.count()));
    }
    return finalResp;
    }
    QProcess* const proc = m_process;
    if (!proc) return {};
    QDeadlineTimer deadline(timeout);
    if (proc->state() == QProcess::Starting) {
        proc->waitForStarted(static_cast<int>((std::min<qint64>)(deadline.remainingTime(), 1000)));
    }
    auto procAlive = [&]() {
        return m_process != nullptr && m_process == proc && m_process->state() == QProcess::Running;
    };
    if (!procAlive()) return {};
    flushPendingOutbound();

    // Poll stdout in bounded slices while re-validating process liveness against crashes or re-entrant shutdown.
    while (!deadline.hasExpired() && procAlive()) {
        if (m_process->bytesToWrite() > 0) m_process->waitForBytesWritten(30);
        if (!procAlive()) break;
        drainIncomingMessages();
        if (m_completedResponses.contains(requestId)) {
            const QJsonObject finalResp = m_completedResponses.take(requestId);
    if (finalResp.isEmpty()) {
        glLogWarn("lsp", QStringLiteral("readResponseForId timed out or process exited before reply"),
                  QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(timeout.count()));
    }
    return finalResp;
        }
        if (!procAlive()) break;
        const int remaining = static_cast<int>((std::max<qint64>)(10, deadline.remainingTime()));
        if (m_process->waitForReadyRead((std::min)(remaining, 60))) {
            if (!procAlive()) break;
            drainIncomingMessages();
            if (m_completedResponses.contains(requestId)) {
                const QJsonObject finalResp = m_completedResponses.take(requestId);
    if (finalResp.isEmpty()) {
        glLogWarn("lsp", QStringLiteral("readResponseForId timed out or process exited before reply"),
                  QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(timeout.count()));
    }
    return finalResp;
            }
        }
    }
    const QJsonObject finalResp = m_completedResponses.take(requestId);
    if (finalResp.isEmpty()) {
        glLogWarn("lsp", QStringLiteral("readResponseForId timed out or process exited before reply"),
                  QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(timeout.count()));
    }
    return finalResp;
}

}  // namespace gridlock::core
