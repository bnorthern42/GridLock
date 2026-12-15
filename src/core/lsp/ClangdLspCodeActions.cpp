/**
 * @file ClangdLspCodeActions.cpp
 * @brief `ClangdLspClient` implementation of `textDocument/codeAction` and `codeAction/resolve`.
 */

#include "ClangdLspClient.hpp"
#include "ClangdLspTextHelpers.hpp"
#include "../utils/ErrorLog.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <utility>

namespace gridlock::core {

QJsonObject ClangdLspClient::buildInitializeCapabilitiesJson() {
  return QJsonObject{
      {QStringLiteral("textDocument"),
       QJsonObject{
           {QStringLiteral("completion"),
            QJsonObject{{QStringLiteral("completionItem"),
                         QJsonObject{{QStringLiteral("snippetSupport"), false}}}}},
           {QStringLiteral("hover"),
            QJsonObject{{QStringLiteral("contentFormat"),
                         QJsonArray{QStringLiteral("markdown"), QStringLiteral("plaintext")}}}},
           {QStringLiteral("publishDiagnostics"),
            QJsonObject{{QStringLiteral("relatedInformation"), true}}},
           {QStringLiteral("definition"), QJsonObject{{QStringLiteral("linkSupport"), true}}},
           {QStringLiteral("references"), QJsonObject{}},
           {QStringLiteral("rename"), QJsonObject{{QStringLiteral("prepareSupport"), true}}},
           {QStringLiteral("codeAction"), lsp_code_action::buildClientCapabilityJson()},
           {QStringLiteral("inlayHint"), lsp_inlay_hint::buildTextDocumentCapabilityJson()},
           {QStringLiteral("signatureHelp"), lsp_signature_help::buildClientCapabilityJson()},
           {QStringLiteral("callHierarchy"), lsp_hierarchy::buildCallHierarchyCapabilityJson()},
           {QStringLiteral("typeHierarchy"), lsp_hierarchy::buildTypeHierarchyCapabilityJson()},
           {QStringLiteral("semanticTokens"),
            lsp_semantic_tokens::buildTextDocumentSemanticTokensCapabilityJson()},
           {QStringLiteral("inactiveRegionsCapabilities"),
            lsp_semantic_tokens::buildClangdInactiveRegionsCapabilityJson()},
       }},
      {QStringLiteral("workspace"),
       QJsonObject{
           {QStringLiteral("applyEdit"), true},
           {QStringLiteral("executeCommand"),
            QJsonObject{{QStringLiteral("dynamicRegistration"), false}}},
           {QStringLiteral("workspaceEdit"),
            QJsonObject{{QStringLiteral("documentChanges"), true},
                        {QStringLiteral("failureHandling"), QStringLiteral("abort")}}},
           {QStringLiteral("inlayHint"), lsp_inlay_hint::buildWorkspaceCapabilityJson()},
           {QStringLiteral("semanticTokens"),
            lsp_semantic_tokens::buildWorkspaceSemanticTokensCapabilityJson()},
       }},
      {QStringLiteral("experimental"),
       lsp_semantic_tokens::buildClangdInactiveRegionsCapabilityJson()},
  };
}

QVector<LspCodeActionItem> ClangdLspClient::requestCodeActions(
    const QString& filePath,
    const QString& sourceText,
    const LspRange& range,
    const QVector<LspDiagnostic>& diagnostics,
    std::chrono::milliseconds timeout) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return {};

  const QVector<LspDiagnostic> effectiveDiags =
      !diagnostics.isEmpty() ? diagnostics : cachedDiagnosticsForFile(cleanPath);

  if (timeout.count() > 0 && ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) {
    syncDocument(cleanPath, sourceText);
    const int reqId = m_nextRequestId++;
    const QJsonArray rawDiags =
        diagnostics.isEmpty() ? m_latestRawDiagnostics.value(cleanPath) : QJsonArray{};
    sendJsonRpc(lsp_code_action::buildCodeActionRequestJson(
        reqId, cleanPath, range, effectiveDiags, {}, rawDiags));
    const QJsonObject resp = readResponseForId(reqId, timeout);
    if (!resp.isEmpty() && !resp.contains(QStringLiteral("error"))) {
      auto items = lsp_code_action::parseCodeActionsResult(resp.value(QStringLiteral("result")));
      if (!items.isEmpty()) return items;
    }
  }

  return lsp_code_action::synthesizeLocalQuickFixes(cleanPath, sourceText, range, effectiveDiags);
}

quint64 ClangdLspClient::requestCodeActionsAsync(const QString& filePath,
                                                 const QString& sourceText,
                                                 const LspRange& range,
                                                 const QVector<LspDiagnostic>& diagnostics,
                                                 const QPoint& globalPos,
                                                 const QStringList& onlyKinds) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;

  const quint64 seq = m_nextCodeActionSeq++;
  const QVector<LspDiagnostic> effectiveDiags =
      !diagnostics.isEmpty() ? diagnostics : cachedDiagnosticsForFile(cleanPath);

  if (!m_captureOutboundForTest && !ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) {
    const QVector<LspCodeActionItem> fallback =
        (onlyKinds.isEmpty() || onlyKinds.contains(QStringLiteral("quickfix")))
            ? lsp_code_action::synthesizeLocalQuickFixes(cleanPath, sourceText, range, effectiveDiags)
            : QVector<LspCodeActionItem>{};
    QTimer::singleShot(0, this, [this, seq, cleanPath, fallback, globalPos]() {
      emit codeActionsReady(seq, cleanPath, fallback, globalPos);
    });
    return seq;
  }

  if (!m_captureOutboundForTest) {
    syncDocument(cleanPath, sourceText);
  }
  const int reqId = m_nextRequestId++;
  m_pendingCodeActions.insert(reqId, PendingCodeAction{
                                         .filePath = cleanPath,
                                         .sourceText = sourceText,
                                         .diagnostics = effectiveDiags,
                                         .onlyKinds = onlyKinds,
                                         .seq = seq,
                                         .range = range,
                                         .globalPos = globalPos,
                                     });
  const QJsonArray cachedRaw = m_latestRawDiagnostics.value(cleanPath);
  const QJsonArray rawDiags = !cachedRaw.isEmpty() ? cachedRaw : QJsonArray{};
  sendJsonRpc(lsp_code_action::buildCodeActionRequestJson(
      reqId, cleanPath, range, effectiveDiags, onlyKinds, rawDiags));
  return seq;
}

LspCodeActionItem ClangdLspClient::resolveCodeAction(const LspCodeActionItem& item,
                                                     std::chrono::milliseconds timeout) {
  if (!item.needsResolve || item.hasEdit || timeout.count() <= 0 || !isRunning()) {
    return item;
  }
  const int reqId = m_nextRequestId++;
  sendJsonRpc(lsp_code_action::buildCodeActionResolveRequestJson(reqId, item));
  const QJsonObject resp = readResponseForId(reqId, timeout);
  if (resp.isEmpty() || resp.contains(QStringLiteral("error"))) return item;
  return lsp_code_action::mergeResolvedCodeAction(item, resp.value(QStringLiteral("result")));
}

int ClangdLspClient::resolveCodeActionAsync(const LspCodeActionItem& item) {
  if (!item.needsResolve || item.hasEdit || (!isRunning() && !m_captureOutboundForTest)) {
    glLogWarn("lsp", QStringLiteral("resolveCodeActionAsync aborted early"),
              QStringLiteral("title='%1' needsResolve=%2 hasEdit=%3 running=%4")
                  .arg(item.title)
                  .arg(item.needsResolve)
                  .arg(item.hasEdit)
                  .arg(isRunning()));
    return 0;
  }
  const int reqId = m_nextRequestId++;
  m_pendingCodeResolves.insert(reqId, item);
  glLogTrace("lsp", QStringLiteral("Sending codeAction/resolve"),
             QStringLiteral("id=%1 title='%2' kind='%3'").arg(reqId).arg(item.title, item.kind));
  sendJsonRpc(lsp_code_action::buildCodeActionResolveRequestJson(reqId, item));
  return reqId;
}

int ClangdLspClient::executeCommandAsync(const QString& command, const QJsonArray& arguments) {
  const QString cleanCmd = command.trimmed();
  if (cleanCmd.isEmpty() || (!isRunning() && !m_captureOutboundForTest)) {
    glLogError("lsp", QStringLiteral("executeCommandAsync aborted early"),
               QStringLiteral("cmd='%1' running=%2").arg(cleanCmd).arg(isRunning()));
    return 0;
  }
  const int reqId = m_nextRequestId++;
  m_pendingExecuteCommands.insert(reqId, cleanCmd);
  glLogInfo("lsp", QStringLiteral("Sending workspace/executeCommand"),
            QStringLiteral("id=%1 cmd='%2' args=%3")
                .arg(reqId)
                .arg(cleanCmd,
                     QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))));
  sendJsonRpc(lsp_code_action::buildExecuteCommandRequestJson(reqId, cleanCmd, arguments));
  return reqId;
}

void ClangdLspClient::setOutboundCaptureEnabledForTest(bool enabled) {
  m_captureOutboundForTest = enabled;
  if (!enabled) m_capturedOutboundForTest.clear();
}

QVector<QJsonObject> ClangdLspClient::takeCapturedOutboundMessagesForTest() {
  QVector<QJsonObject> out = std::move(m_capturedOutboundForTest);
  m_capturedOutboundForTest.clear();
  return out;
}

bool ClangdLspClient::handleWorkspaceServerRequest(const QString& rpcMethod,
                                                   const QJsonObject& obj) {
  if (rpcMethod != QStringLiteral("workspace/applyEdit")) return false;
  QString label;
  const LspWorkspaceEdit wsEdit = lsp_code_action::parseWorkspaceApplyEditParams(
      obj.value(QStringLiteral("params")).toObject(), &label);
  QStringList targetSummary;
  for (const auto& doc : wsEdit.documentEdits) {
    targetSummary.append(QStringLiteral("%1(%2 edits)").arg(doc.filePath).arg(doc.edits.size()));
  }
  const auto res = WorkspaceEditApplier::applyWithRegisteredBuffers(wsEdit);
  const QString applyDetail =
      QStringLiteral("label='%1' targets=[%2] ok=%3 modBuf=[%4] modDisk=[%5] err='%6'")
          .arg(label, targetSummary.join(QStringLiteral(", ")))
          .arg(res.success)
          .arg(res.modifiedFiles.join(QStringLiteral(", ")),
               res.modifiedDiskFiles.join(QStringLiteral(", ")),
               res.errorMessage);
  if (res.success) {
    glLogInfo("lsp", QStringLiteral("Handled server workspace/applyEdit"), applyDetail);
  } else {
    glLogWarn("lsp", QStringLiteral("Handled server workspace/applyEdit"), applyDetail);
  }
  if (obj.contains(QStringLiteral("id"))) {
    sendJsonRpc(lsp_code_action::buildApplyEditResponseJson(
        obj.value(QStringLiteral("id")), res.success, res.errorMessage));
  }
  emit workspaceEditApplied(label, res.modifiedFiles, res.modifiedDiskFiles, res.success,
                            res.errorMessage);
  return true;
}

bool ClangdLspClient::handleExecuteCommandResponse(int id, const QJsonObject& obj) {
  if (!m_pendingExecuteCommands.contains(id)) return false;
  const QString cmd = m_pendingExecuteCommands.take(id);
  const bool ok = !obj.contains(QStringLiteral("error"));
  const QString errMsg =
      ok ? QString()
         : obj.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
  if (!ok) {
    glLogError("lsp", QStringLiteral("workspace/executeCommand returned JSON-RPC error"),
               QStringLiteral("id=%1 cmd='%2' err='%3'").arg(id).arg(cmd, errMsg));
  }
  emit commandExecuted(id, cmd, ok, errMsg);
  return true;
}

bool ClangdLspClient::cancelInlayHintsForFile(const QString& filePath) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return false;
  m_latestInlayGenByFile.insert(cleanPath, m_nextInlayHintGen++);
  const int prevReqId = m_activeInlayReqIdByFile.take(cleanPath);
  if (prevReqId > 0) {
    return cancelRequest(prevReqId);
  }
  return false;
}

quint64 ClangdLspClient::latestInlayHintGeneration(const QString& filePath) const {
  return m_latestInlayGenByFile.value(lsp_code_action::normalizeUriOrPath(filePath), 0);
}

int ClangdLspClient::registerPendingInlayHintForTest(const QString& filePath,
                                                     const LspRange& visibleRange,
                                                     quint64* outGeneration) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;
  const int prevReqId = m_activeInlayReqIdByFile.take(cleanPath);
  if (prevReqId > 0) (void)cancelRequest(prevReqId);

  const quint64 gen = m_nextInlayHintGen++;
  const int reqId = m_nextRequestId++;
  m_latestInlayGenByFile.insert(cleanPath, gen);
  m_activeInlayReqIdByFile.insert(cleanPath, reqId);
  m_pendingInlayHints.insert(reqId, PendingInlayHint{
                                        .filePath = cleanPath,
                                        .generation = gen,
                                        .range = visibleRange,
                                    });
  if (outGeneration) *outGeneration = gen;
  return reqId;
}

quint64 ClangdLspClient::requestInlayHintsAsync(const QString& filePath,
                                                const QString& sourceText,
                                                const LspRange& visibleRange) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;

  const int prevReqId = m_activeInlayReqIdByFile.take(cleanPath);
  if (prevReqId > 0) (void)cancelRequest(prevReqId);

  const quint64 gen = m_nextInlayHintGen++;
  m_latestInlayGenByFile.insert(cleanPath, gen);

  if (!ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) {
    return 0;
  }

  syncDocument(cleanPath, sourceText);
  const int reqId = m_nextRequestId++;
  m_activeInlayReqIdByFile.insert(cleanPath, reqId);
  m_pendingInlayHints.insert(reqId, PendingInlayHint{
                                        .filePath = cleanPath,
                                        .generation = gen,
                                        .range = visibleRange,
                                    });
  sendJsonRpc(lsp_inlay_hint::buildInlayHintRequestJson(reqId, cleanPath, visibleRange));
  return gen;
}

bool ClangdLspClient::cancelSignatureHelpForFile(const QString& filePath) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return false;
  m_latestSigGenByFile.insert(cleanPath, m_nextSignatureHelpGen++);
  const int prevReqId = m_activeSigReqIdByFile.take(cleanPath);
  if (prevReqId > 0) return cancelRequest(prevReqId);
  return false;
}

quint64 ClangdLspClient::requestSignatureHelpAsync(
    const QString& filePath,
    const QString& sourceText,
    const LspPosition& position,
    LspSignatureTriggerKind triggerKind,
    const QString& triggerCharacter,
    bool isRetrigger,
    const std::optional<LspSignatureHelp>& activeSignatureHelp) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;

  const int prevReqId = m_activeSigReqIdByFile.take(cleanPath);
  if (prevReqId > 0) (void)cancelRequest(prevReqId);

  const quint64 gen = m_nextSignatureHelpGen++;
  m_latestSigGenByFile.insert(cleanPath, gen);

  if (!ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) return 0;

  syncDocument(cleanPath, sourceText);
  const int reqId = m_nextRequestId++;
  m_activeSigReqIdByFile.insert(cleanPath, reqId);
  m_pendingSignatureHelps.insert(reqId, PendingSignatureHelp{
                                            .filePath = cleanPath,
                                            .generation = gen,
                                        });
  sendJsonRpc(lsp_signature_help::buildSignatureHelpRequestJson(
      reqId, cleanPath, position, triggerKind, triggerCharacter, isRetrigger, activeSignatureHelp));
  return gen;
}

quint64 ClangdLspClient::prepareCallHierarchyAsync(const QString& filePath,
                                                   const QString& sourceText,
                                                   const LspPosition& position) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;
  const quint64 seq = m_nextHierarchySeq++;
  if (!ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) return 0;
  syncDocument(cleanPath, sourceText);
  const int reqId = m_nextRequestId++;
  m_pendingHierarchyPrepares.insert(reqId, PendingHierarchyPrepare{cleanPath, seq, false});
  sendJsonRpc(lsp_hierarchy::buildPrepareCallHierarchyRequestJson(reqId, cleanPath, position));
  return seq;
}

int ClangdLspClient::requestCallHierarchyIncomingAsync(const LspCallHierarchyItem& item) {
  if (!isRunning()) return 0;
  const int reqId = m_nextRequestId++;
  m_pendingHierarchyExpands.insert(reqId, HierarchyExpandKind::IncomingCalls);
  sendJsonRpc(lsp_hierarchy::buildCallHierarchyIncomingRequestJson(reqId, item));
  return reqId;
}

int ClangdLspClient::requestCallHierarchyOutgoingAsync(const LspCallHierarchyItem& item) {
  if (!isRunning()) return 0;
  const int reqId = m_nextRequestId++;
  m_pendingHierarchyExpands.insert(reqId, HierarchyExpandKind::OutgoingCalls);
  sendJsonRpc(lsp_hierarchy::buildCallHierarchyOutgoingRequestJson(reqId, item));
  return reqId;
}

quint64 ClangdLspClient::prepareTypeHierarchyAsync(const QString& filePath,
                                                   const QString& sourceText,
                                                   const LspPosition& position) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;
  const quint64 seq = m_nextHierarchySeq++;
  if (!ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) return 0;
  syncDocument(cleanPath, sourceText);
  const int reqId = m_nextRequestId++;
  m_pendingHierarchyPrepares.insert(reqId, PendingHierarchyPrepare{cleanPath, seq, true});
  sendJsonRpc(lsp_hierarchy::buildPrepareTypeHierarchyRequestJson(reqId, cleanPath, position));
  return seq;
}

int ClangdLspClient::requestTypeHierarchySupertypesAsync(const LspTypeHierarchyItem& item) {
  if (!isRunning()) return 0;
  const int reqId = m_nextRequestId++;
  m_pendingHierarchyExpands.insert(reqId, HierarchyExpandKind::Supertypes);
  sendJsonRpc(lsp_hierarchy::buildTypeHierarchySupertypesRequestJson(reqId, item));
  return reqId;
}

int ClangdLspClient::requestTypeHierarchySubtypesAsync(const LspTypeHierarchyItem& item) {
  if (!isRunning()) return 0;
  const int reqId = m_nextRequestId++;
  m_pendingHierarchyExpands.insert(reqId, HierarchyExpandKind::Subtypes);
  sendJsonRpc(lsp_hierarchy::buildTypeHierarchySubtypesRequestJson(reqId, item));
  return reqId;
}

}  // namespace gridlock::core
