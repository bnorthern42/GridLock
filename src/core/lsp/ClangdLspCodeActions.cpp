/**
 * @file ClangdLspCodeActions.cpp
 * @brief `ClangdLspClient` implementation of `textDocument/codeAction` and `codeAction/resolve`.
 */

#include "ClangdLspClient.hpp"
#include "ClangdLspTextHelpers.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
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
       }},
      {QStringLiteral("workspace"),
       QJsonObject{
           {QStringLiteral("workspaceEdit"),
            QJsonObject{{QStringLiteral("documentChanges"), true},
                        {QStringLiteral("failureHandling"), QStringLiteral("abort")}}},
       }},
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
                                                 const QPoint& globalPos) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;

  const quint64 seq = m_nextCodeActionSeq++;
  const QVector<LspDiagnostic> effectiveDiags =
      !diagnostics.isEmpty() ? diagnostics : cachedDiagnosticsForFile(cleanPath);

  if (!ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) {
    const auto fallback =
        lsp_code_action::synthesizeLocalQuickFixes(cleanPath, sourceText, range, effectiveDiags);
    QTimer::singleShot(0, this, [this, seq, cleanPath, fallback, globalPos]() {
      emit codeActionsReady(seq, cleanPath, fallback, globalPos);
    });
    return seq;
  }

  syncDocument(cleanPath, sourceText);
  const int reqId = m_nextRequestId++;
  m_pendingCodeActions.insert(reqId, PendingCodeAction{
                                         .filePath = cleanPath,
                                         .sourceText = sourceText,
                                         .diagnostics = effectiveDiags,
                                         .seq = seq,
                                         .range = range,
                                         .globalPos = globalPos,
                                     });
  const QJsonArray rawDiags =
      diagnostics.isEmpty() ? m_latestRawDiagnostics.value(cleanPath) : QJsonArray{};
  sendJsonRpc(lsp_code_action::buildCodeActionRequestJson(
      reqId, cleanPath, range, effectiveDiags, {}, rawDiags));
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
  if (!item.needsResolve || item.hasEdit || !isRunning()) {
    return 0;
  }
  const int reqId = m_nextRequestId++;
  m_pendingCodeResolves.insert(reqId, item);
  sendJsonRpc(lsp_code_action::buildCodeActionResolveRequestJson(reqId, item));
  return reqId;
}

}  // namespace gridlock::core
