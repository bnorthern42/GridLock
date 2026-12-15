/**
 * @file FortlsLspCodeActions.cpp
 * @brief `FortlsLspClient` implementation of `textDocument/codeAction`, `textDocument/inlayHint`,
 *        and `textDocument/signatureHelp`.
 */

#include "FortlsLspClient.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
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
                                                 const QPoint& globalPos) {
  if (!isFortranFile(filePath)) return 0;
  const quint64 seq = m_nextCodeActionSeq++;
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  const QVector<LspDiagnostic> effectiveDiags =
      !diagnostics.isEmpty() ? diagnostics : cachedDiagnosticsForFile(clean);

  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    const auto fallback =
        lsp_code_action::synthesizeLocalQuickFixes(clean, sourceText, range, effectiveDiags);
    emit codeActionsReady(seq, clean, fallback, globalPos);
    return seq;
  }

  syncDocument(clean, sourceText);
  const int reqId = m_nextRequestId++;
  m_pendingCodeActions.insert(reqId, PendingCodeAction{
                                         .filePath = clean,
                                         .sourceText = sourceText,
                                         .diagnostics = effectiveDiags,
                                         .seq = seq,
                                         .range = range,
                                         .globalPos = globalPos,
                                     });
  sendJsonRpcMessage(
      lsp_code_action::buildCodeActionRequestJson(reqId, clean, range, effectiveDiags));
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
  if (!item.needsResolve || item.hasEdit || !isRunning()) return 0;
  const int reqId = m_nextRequestId++;
  m_pendingCodeResolves.insert(reqId, item);
  sendJsonRpcMessage(lsp_code_action::buildCodeActionResolveRequestJson(reqId, item));
  return reqId;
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
