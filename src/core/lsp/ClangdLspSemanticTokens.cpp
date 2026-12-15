/**
 * @file ClangdLspSemanticTokens.cpp
 * @brief `ClangdLspClient` implementation of `textDocument/semanticTokens/{full,full/delta,range}`,
 *        `workspace/semanticTokens/refresh`, and `clangd` `textDocument/inactiveRegions`.
 */

#include "ClangdLspClient.hpp"

#include <QFileInfo>
#include <QJsonObject>

#include <utility>

namespace gridlock::core {

quint64 ClangdLspClient::requestSemanticTokensFullOrDeltaAsync(const QString& filePath,
                                                               const QString& sourceText) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;

  const auto it = m_semanticTokenCacheByFile.constFind(cleanPath);
  if (it != m_semanticTokenCacheByFile.constEnd() && !it->resultId.isEmpty()) {
    return requestSemanticTokensDeltaAsync(cleanPath, sourceText, it->resultId);
  }
  return requestSemanticTokensFullAsync(cleanPath, sourceText);
}

quint64 ClangdLspClient::requestSemanticTokensFullAsync(const QString& filePath,
                                                        const QString& sourceText) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;

  if (const int prevReq = m_activeSemanticReqIdByFile.take(cleanPath); prevReq > 0) {
    cancelRequest(prevReq);
  }
  const quint64 gen = m_nextSemanticTokensGen++;
  m_latestSemanticGenByFile.insert(cleanPath, gen);

  if (!ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) return gen;
  syncDocument(cleanPath, sourceText);

  const int reqId = m_nextRequestId++;
  m_activeSemanticReqIdByFile.insert(cleanPath, reqId);
  m_pendingSemanticTokens.insert(reqId, PendingSemanticTokens{
                                            .filePath = cleanPath,
                                            .sourceText = sourceText,
                                            .generation = gen,
                                            .range = {},
                                            .isDelta = false,
                                            .isRange = false,
                                        });
  sendJsonRpc(lsp_semantic_tokens::buildSemanticTokensFullRequestJson(reqId, cleanPath));
  return gen;
}

quint64 ClangdLspClient::requestSemanticTokensDeltaAsync(const QString& filePath,
                                                         const QString& sourceText,
                                                         const QString& previousResultId) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;

  const QString prevId = !previousResultId.isEmpty()
                             ? previousResultId
                             : m_semanticTokenCacheByFile.value(cleanPath).resultId;
  if (prevId.isEmpty()) {
    return requestSemanticTokensFullAsync(cleanPath, sourceText);
  }

  if (const int prevReq = m_activeSemanticReqIdByFile.take(cleanPath); prevReq > 0) {
    cancelRequest(prevReq);
  }
  const quint64 gen = m_nextSemanticTokensGen++;
  m_latestSemanticGenByFile.insert(cleanPath, gen);

  if (!ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) return gen;
  syncDocument(cleanPath, sourceText);

  const int reqId = m_nextRequestId++;
  m_activeSemanticReqIdByFile.insert(cleanPath, reqId);
  m_pendingSemanticTokens.insert(reqId, PendingSemanticTokens{
                                            .filePath = cleanPath,
                                            .sourceText = sourceText,
                                            .generation = gen,
                                            .range = {},
                                            .isDelta = true,
                                            .isRange = false,
                                        });
  sendJsonRpc(lsp_semantic_tokens::buildSemanticTokensDeltaRequestJson(reqId, cleanPath, prevId));
  return gen;
}

quint64 ClangdLspClient::requestSemanticTokensRangeAsync(const QString& filePath,
                                                         const QString& sourceText,
                                                         const LspRange& range) {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  if (cleanPath.isEmpty()) return 0;

  const quint64 gen = m_nextSemanticTokensGen++;
  m_latestSemanticGenByFile.insert(cleanPath, gen);

  if (!ensureServerInitialized(QFileInfo(cleanPath).absolutePath())) return gen;
  syncDocument(cleanPath, sourceText);

  const int reqId = m_nextRequestId++;
  m_pendingSemanticTokens.insert(reqId, PendingSemanticTokens{
                                            .filePath = cleanPath,
                                            .sourceText = sourceText,
                                            .generation = gen,
                                            .range = range,
                                            .isDelta = false,
                                            .isRange = true,
                                        });
  sendJsonRpc(lsp_semantic_tokens::buildSemanticTokensRangeRequestJson(reqId, cleanPath, range));
  return gen;
}

QVector<LspRange> ClangdLspClient::cachedInactiveRegionsForFile(const QString& filePath) const {
  const QString cleanPath = lsp_code_action::normalizeUriOrPath(filePath);
  return cleanPath.isEmpty() ? QVector<LspRange>{} : m_latestInactiveRegions.value(cleanPath);
}

void ClangdLspClient::updateSemanticTokensLegendFromCapabilities(
    const QJsonObject& serverCapabilities) {
  m_semanticTokensLegend =
      LspSemanticTokensLegend::fromInitializeCapabilities(serverCapabilities);
}

bool ClangdLspClient::handleSemanticTokenNotificationOrRequest(const QString& rpcMethod,
                                                               const QJsonObject& obj) {
  if (rpcMethod == QStringLiteral("workspace/semanticTokens/refresh")) {
    if (obj.contains(QStringLiteral("id"))) {
      sendJsonRpc(lsp_inlay_hint::buildRefreshAckResponseJson(obj.value(QStringLiteral("id"))));
    }
    emit semanticTokensRefreshRequested();
    return true;
  }
  if (rpcMethod == QStringLiteral("textDocument/inactiveRegions")) {
    QString localPath;
    const QVector<LspRange> regions = lsp_semantic_tokens::parseInactiveRegionsNotification(
        obj.value(QStringLiteral("params")).toObject(), &localPath);
    if (!localPath.isEmpty() &&
        !localPath.endsWith(QStringLiteral(".__gridlock_virtual_comp.cpp"))) {
      m_latestInactiveRegions.insert(localPath, regions);
      emit inactiveRegionsPublished(localPath, regions);
    }
    return true;
  }
  return false;
}

bool ClangdLspClient::handleSemanticTokenResponse(int id, const QJsonObject& obj) {
  if (!m_pendingSemanticTokens.contains(id)) return false;

  const PendingSemanticTokens pending = m_pendingSemanticTokens.take(id);
  if (m_activeSemanticReqIdByFile.value(pending.filePath, -1) == id) {
    m_activeSemanticReqIdByFile.remove(pending.filePath);
  }
  if (pending.generation != m_latestSemanticGenByFile.value(pending.filePath, 0) ||
      obj.contains(QStringLiteral("error"))) {
    if (pending.isDelta && obj.contains(QStringLiteral("error"))) {
      m_semanticTokenCacheByFile.remove(pending.filePath);
    }
    return true;
  }

  const QJsonValue resVal = obj.value(QStringLiteral("result"));
  QVector<uint32_t> rawTokens;
  if (pending.isRange) {
    rawTokens = lsp_semantic_tokens::parseRawSemanticTokens(resVal, nullptr);
  } else if (pending.isDelta) {
    CachedSemanticTokens cached = m_semanticTokenCacheByFile.value(pending.filePath);
    QString newResultId;
    if (!lsp_semantic_tokens::applySemanticTokensDelta(&cached.rawData, resVal, &newResultId)) {
      m_semanticTokenCacheByFile.remove(pending.filePath);
      return true;
    }
    cached.resultId = newResultId;
    rawTokens = cached.rawData;
    m_semanticTokenCacheByFile.insert(pending.filePath, std::move(cached));
  } else {
    QString newResultId;
    rawTokens = lsp_semantic_tokens::parseRawSemanticTokens(resVal, &newResultId);
    m_semanticTokenCacheByFile.insert(
        pending.filePath, CachedSemanticTokens{.resultId = newResultId, .rawData = rawTokens});
  }

  const QString currentText =
      m_openDocumentTexts.value(pending.filePath, pending.sourceText);
  const QStringList lines =
      currentText.isEmpty() ? QStringList{} : currentText.split(QLatin1Char('\n'));
  const QVector<LspSemanticToken> decoded = lsp_semantic_tokens::decodeSemanticTokens(
      rawTokens, m_semanticTokensLegend, lines.isEmpty() ? nullptr : &lines);
  emit semanticTokensReady(pending.generation, pending.filePath, decoded, pending.isRange,
                           pending.range);
  return true;
}

}  // namespace gridlock::core
