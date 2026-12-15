/**
 * @file FortlsLspCodeActions.cpp
 * @brief `FortlsLspClient` implementation of `textDocument/codeAction`, `textDocument/inlayHint`,
 *        and `textDocument/signatureHelp`.
 */

#include "FortlsLspClient.hpp"
#include "../utils/ErrorLog.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <utility>

namespace gridlock::core {

QVector<LspCodeActionItem> FortlsLspClient::requestCodeActions(
    const QString& filePath,
    const QString& sourceText,
    const LspRange& range,
    const QVector<LspDiagnostic>& diagnostics,
    std::chrono::milliseconds timeout) {
  if (!isFortranFile(filePath)) return {};
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  const QVector<LspDiagnostic> effectiveDiags =
      !diagnostics.isEmpty() ? diagnostics : cachedDiagnosticsForFile(clean);

  if (timeout.count() > 0 && ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    syncDocument(clean, sourceText);
    const int reqId = m_nextRequestId++;
    sendJsonRpcMessage(
        lsp_code_action::buildCodeActionRequestJson(reqId, clean, range, effectiveDiags));
    const QJsonObject resp = waitForResponse(reqId, timeout);
    if (resp.contains(QStringLiteral("result"))) {
      auto items = lsp_code_action::parseCodeActionsResult(resp.value(QStringLiteral("result")));
      if (!items.isEmpty()) return items;
    }
  }
  return lsp_code_action::synthesizeLocalQuickFixes(clean, sourceText, range, effectiveDiags);
}

quint64 FortlsLspClient::requestCodeActionsAsync(const QString& filePath,
                                                 const QString& sourceText,
                                                 const LspRange& range,
                                                 const QVector<LspDiagnostic>& diagnostics,
                                                 const QPoint& globalPos,
                                                 const QStringList& onlyKinds) {
  if (!isFortranFile(filePath)) return 0;
  const quint64 seq = m_nextCodeActionSeq++;
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  const QVector<LspDiagnostic> effectiveDiags =
      !diagnostics.isEmpty() ? diagnostics : cachedDiagnosticsForFile(clean);

  if (!m_captureOutboundForTest && !ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    const QVector<LspCodeActionItem> fallback =
        (onlyKinds.isEmpty() || onlyKinds.contains(QStringLiteral("quickfix")))
            ? lsp_code_action::synthesizeLocalQuickFixes(clean, sourceText, range, effectiveDiags)
            : QVector<LspCodeActionItem>{};
    emit codeActionsReady(seq, clean, fallback, globalPos);
    return seq;
  }

  if (!m_captureOutboundForTest) {
    syncDocument(clean, sourceText);
  }
  const int reqId = m_nextRequestId++;
  m_pendingCodeActions.insert(reqId, PendingCodeAction{
                                         .filePath = clean,
                                         .sourceText = sourceText,
                                         .diagnostics = effectiveDiags,
                                         .onlyKinds = onlyKinds,
                                         .seq = seq,
                                         .range = range,
                                         .globalPos = globalPos,
                                     });
  sendJsonRpcMessage(
      lsp_code_action::buildCodeActionRequestJson(reqId, clean, range, effectiveDiags, onlyKinds));
  return seq;
}

LspCodeActionItem FortlsLspClient::resolveCodeAction(const LspCodeActionItem& item,
                                                     std::chrono::milliseconds timeout) {
  if (!item.needsResolve || item.hasEdit || timeout.count() <= 0 || !isRunning()) return item;
  const int reqId = m_nextRequestId++;
  sendJsonRpcMessage(lsp_code_action::buildCodeActionResolveRequestJson(reqId, item));
  const QJsonObject resp = waitForResponse(reqId, timeout);
  if (!resp.contains(QStringLiteral("result"))) return item;
  return lsp_code_action::mergeResolvedCodeAction(item, resp.value(QStringLiteral("result")));
}

int FortlsLspClient::resolveCodeActionAsync(const LspCodeActionItem& item) {
  if (!item.needsResolve || item.hasEdit || (!isRunning() && !m_captureOutboundForTest)) {
    glLogWarn("lsp", QStringLiteral("Fortls resolveCodeActionAsync aborted early"),
              QStringLiteral("title='%1' running=%2").arg(item.title).arg(isRunning()));
    return 0;
  }
  const int reqId = m_nextRequestId++;
  m_pendingCodeResolves.insert(reqId, item);
  glLogTrace("lsp", QStringLiteral("Fortls sending codeAction/resolve"),
             QStringLiteral("id=%1 title='%2'").arg(reqId).arg(item.title));
  sendJsonRpcMessage(lsp_code_action::buildCodeActionResolveRequestJson(reqId, item));
  return reqId;
}

int FortlsLspClient::resolveCompletionItemAsync(const QJsonObject& rawCompletionItem) {
  if (rawCompletionItem.isEmpty() || (!isRunning() && !m_captureOutboundForTest)) return 0;
  const int reqId = m_nextRequestId++;
  m_pendingCompletionResolves.insert(reqId);
  QJsonObject req;
  req.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
  req.insert(QStringLiteral("id"), reqId);
  req.insert(QStringLiteral("method"), QStringLiteral("completionItem/resolve"));
  req.insert(QStringLiteral("params"), rawCompletionItem);
  sendJsonRpcMessage(req);
  return reqId;
}

int FortlsLspClient::executeCommandAsync(const QString& command, const QJsonArray& arguments) {
  const QString cleanCmd = command.trimmed();
  if (cleanCmd.isEmpty() || (!isRunning() && !m_captureOutboundForTest)) {
    glLogError("lsp", QStringLiteral("Fortls executeCommandAsync aborted early"),
               QStringLiteral("cmd='%1' running=%2").arg(cleanCmd).arg(isRunning()));
    return 0;
  }
  const int reqId = m_nextRequestId++;
  m_pendingExecuteCommands.insert(reqId, cleanCmd);
  glLogInfo("lsp", QStringLiteral("Fortls sending workspace/executeCommand"),
            QStringLiteral("id=%1 cmd='%2'").arg(reqId).arg(cleanCmd));
  sendJsonRpcMessage(lsp_code_action::buildExecuteCommandRequestJson(reqId, cleanCmd, arguments));
  return reqId;
}

void FortlsLspClient::setOutboundCaptureEnabledForTest(bool enabled) {
  m_captureOutboundForTest = enabled;
  if (!enabled) m_capturedOutboundForTest.clear();
}

QVector<QJsonObject> FortlsLspClient::takeCapturedOutboundMessagesForTest() {
  QVector<QJsonObject> out = std::move(m_capturedOutboundForTest);
  m_capturedOutboundForTest.clear();
  return out;
}

bool FortlsLspClient::handleWorkspaceServerRequest(const QString& method, const QJsonObject& msg) {
  if (method != QLatin1String("workspace/applyEdit")) return false;
  QString label;
  const LspWorkspaceEdit wsEdit = lsp_code_action::parseWorkspaceApplyEditParams(
      msg.value(QStringLiteral("params")).toObject(), &label);
  const auto res = WorkspaceEditApplier::applyWithRegisteredBuffers(wsEdit);
  const QString fortlsApplyDetail =
      QStringLiteral("label='%1' ok=%2 modBuf=[%3] err='%4'")
          .arg(label)
          .arg(res.success)
          .arg(res.modifiedFiles.join(QStringLiteral(", ")), res.errorMessage);
  if (res.success) {
    glLogInfo("lsp", QStringLiteral("Fortls handled server workspace/applyEdit"), fortlsApplyDetail);
  } else {
    glLogWarn("lsp", QStringLiteral("Fortls handled server workspace/applyEdit"), fortlsApplyDetail);
  }
  if (msg.contains(QStringLiteral("id"))) {
    sendJsonRpcMessage(lsp_code_action::buildApplyEditResponseJson(
        msg.value(QStringLiteral("id")), res.success, res.errorMessage));
  }
  emit workspaceEditApplied(label, res.modifiedFiles, res.modifiedDiskFiles, res.success,
                            res.errorMessage);
  return true;
}

bool FortlsLspClient::handleExecuteCommandResponse(int id, const QJsonObject& msg) {
  if (!m_pendingExecuteCommands.contains(id)) return false;
  const QString cmd = m_pendingExecuteCommands.take(id);
  const bool ok = !msg.contains(QStringLiteral("error"));
  const QString errMsg =
      ok ? QString()
         : msg.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
  if (!ok) {
    glLogError("lsp", QStringLiteral("Fortls workspace/executeCommand error"),
               QStringLiteral("id=%1 cmd='%2' err='%3'").arg(id).arg(cmd, errMsg));
  }
  emit commandExecuted(id, cmd, ok, errMsg);
  return true;
}

bool FortlsLspClient::cancelInlayHintsForFile(const QString& filePath) {
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  if (clean.isEmpty()) return false;
  m_latestInlayGenByFile.insert(clean, m_nextInlayHintGen++);
  const int prevId = m_activeInlayReqIdByFile.take(clean);
  if (prevId > 0) {
    m_pendingInlayHints.remove(prevId);
    sendJsonRpcMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
        {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), prevId}}},
    });
    return true;
  }
  return false;
}

quint64 FortlsLspClient::requestInlayHintsAsync(const QString& filePath,
                                                const QString& sourceText,
                                                const LspRange& visibleRange) {
  if (!isFortranFile(filePath)) return 0;
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  if (clean.isEmpty()) return 0;

  (void)cancelInlayHintsForFile(clean);
  const quint64 gen = m_nextInlayHintGen++;
  m_latestInlayGenByFile.insert(clean, gen);

  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) return 0;
  syncDocument(clean, sourceText);
  const int reqId = m_nextRequestId++;
  m_activeInlayReqIdByFile.insert(clean, reqId);
  m_pendingInlayHints.insert(reqId, PendingInlayHint{
                                        .filePath = clean,
                                        .generation = gen,
                                        .range = visibleRange,
                                    });
  sendJsonRpcMessage(lsp_inlay_hint::buildInlayHintRequestJson(reqId, clean, visibleRange));
  return gen;
}

bool FortlsLspClient::cancelSignatureHelpForFile(const QString& filePath) {
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  if (clean.isEmpty()) return false;
  m_latestSigGenByFile.insert(clean, m_nextSignatureHelpGen++);
  const int prevId = m_activeSigReqIdByFile.take(clean);
  if (prevId > 0) {
    m_pendingSignatureHelps.remove(prevId);
    sendJsonRpcMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
        {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), prevId}}},
    });
    return true;
  }
  return false;
}

quint64 FortlsLspClient::requestSignatureHelpAsync(
    const QString& filePath,
    const QString& sourceText,
    const LspPosition& position,
    LspSignatureTriggerKind triggerKind,
    const QString& triggerCharacter,
    bool isRetrigger,
    const std::optional<LspSignatureHelp>& activeSignatureHelp) {
  if (!isFortranFile(filePath)) return 0;
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  if (clean.isEmpty()) return 0;

  (void)cancelSignatureHelpForFile(clean);
  const quint64 gen = m_nextSignatureHelpGen++;
  m_latestSigGenByFile.insert(clean, gen);

  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) return 0;
  syncDocument(clean, sourceText);
  const int reqId = m_nextRequestId++;
  m_activeSigReqIdByFile.insert(clean, reqId);
  m_pendingSignatureHelps.insert(reqId, PendingSignatureHelp{
                                            .filePath = clean,
                                            .generation = gen,
                                        });
  sendJsonRpcMessage(lsp_signature_help::buildSignatureHelpRequestJson(
      reqId, clean, position, triggerKind, triggerCharacter, isRetrigger, activeSignatureHelp));
  return gen;
}

}  // namespace gridlock::core
