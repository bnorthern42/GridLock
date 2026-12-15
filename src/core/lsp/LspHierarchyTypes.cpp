/**
 * @file LspHierarchyTypes.cpp
 * @brief Implementation of LSP 3.17 Call Hierarchy and Type Hierarchy JSON builders and parsers.
 */

#include "LspHierarchyTypes.hpp"

#include <QJsonArray>

#include <utility>

namespace gridlock::core {

namespace {

template <typename TItem>
[[nodiscard]] TItem parseHierarchyItemCommon(const QJsonObject& obj, int defaultKind) {
  TItem item;
  item.rawItemJson = obj;
  item.name = obj.value(QStringLiteral("name")).toString().trimmed();
  item.detail = obj.value(QStringLiteral("detail")).toString().trimmed();
  item.kind = obj.value(QStringLiteral("kind")).toInt(defaultKind);
  item.uri = obj.value(QStringLiteral("uri")).toString();
  item.filePath = lsp_code_action::normalizeUriOrPath(item.uri);
  item.range = LspRange::fromJson(obj.value(QStringLiteral("range")).toObject());
  item.selectionRange = obj.value(QStringLiteral("selectionRange")).isObject()
                            ? LspRange::fromJson(obj.value(QStringLiteral("selectionRange")).toObject())
                            : item.range;
  item.data = obj.value(QStringLiteral("data"));
  return item;
}

template <typename TItem>
[[nodiscard]] QJsonObject serializeHierarchyItemCommon(const TItem& item) {
  if (!item.rawItemJson.isEmpty()) return item.rawItemJson;
  QJsonObject obj{
      {QStringLiteral("name"), item.name},
      {QStringLiteral("kind"), item.kind},
      {QStringLiteral("uri"),
       item.uri.isEmpty() ? lsp_code_action::toFileUri(item.filePath) : item.uri},
      {QStringLiteral("range"), item.range.toJson()},
      {QStringLiteral("selectionRange"), item.selectionRange.toJson()},
  };
  if (!item.detail.isEmpty()) obj.insert(QStringLiteral("detail"), item.detail);
  if (!item.data.isUndefined() && !item.data.isNull()) {
    obj.insert(QStringLiteral("data"), item.data);
  }
  return obj;
}

[[nodiscard]] QVector<LspRange> parseFromRanges(const QJsonValue& val) {
  QVector<LspRange> out;
  if (!val.isArray()) return out;
  const QJsonArray arr = val.toArray();
  out.reserve(arr.size());
  for (const QJsonValue& rVal : arr) {
    if (rVal.isObject()) out.append(LspRange::fromJson(rVal.toObject()));
  }
  return out;
}

}  // namespace

QString LspCallHierarchyItem::canonicalKey() const {
  const QString path = !filePath.isEmpty() ? filePath : uri;
  return QStringLiteral("%1|%2|%3:%4")
      .arg(path, name)
      .arg(selectionRange.start.line)
      .arg(selectionRange.start.character);
}

LspCallHierarchyItem LspCallHierarchyItem::fromJson(const QJsonObject& obj) {
  return parseHierarchyItemCommon<LspCallHierarchyItem>(obj, 12);
}

QJsonObject LspCallHierarchyItem::toJson() const {
  return serializeHierarchyItemCommon(*this);
}

LspPosition LspCallHierarchyEdge::preferredJumpPosition() const noexcept {
  if (!fromRanges.isEmpty()) return fromRanges.first().start;
  return item.selectionRange.start;
}

QString LspTypeHierarchyItem::canonicalKey() const {
  const QString path = !filePath.isEmpty() ? filePath : uri;
  return QStringLiteral("%1|%2|%3:%4")
      .arg(path, name)
      .arg(selectionRange.start.line)
      .arg(selectionRange.start.character);
}

LspTypeHierarchyItem LspTypeHierarchyItem::fromJson(const QJsonObject& obj) {
  return parseHierarchyItemCommon<LspTypeHierarchyItem>(obj, 5);
}

QJsonObject LspTypeHierarchyItem::toJson() const {
  return serializeHierarchyItemCommon(*this);
}

namespace lsp_hierarchy {

QJsonObject buildCallHierarchyCapabilityJson() {
  return QJsonObject{{QStringLiteral("dynamicRegistration"), false}};
}

QJsonObject buildTypeHierarchyCapabilityJson() {
  return QJsonObject{{QStringLiteral("dynamicRegistration"), false}};
}

QJsonObject buildPrepareCallHierarchyRequestJson(int requestId,
                                                 const QString& filePath,
                                                 const LspPosition& position) {
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("textDocument/prepareCallHierarchy")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("textDocument"),
            QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(filePath)}}},
           {QStringLiteral("position"),
            QJsonObject{{QStringLiteral("line"), position.line},
                        {QStringLiteral("character"), position.character}}},
       }},
  };
}

QJsonObject buildCallHierarchyIncomingRequestJson(int requestId,
                                                  const LspCallHierarchyItem& item) {
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("callHierarchy/incomingCalls")},
      {QStringLiteral("params"), QJsonObject{{QStringLiteral("item"), item.toJson()}}},
  };
}

QJsonObject buildCallHierarchyOutgoingRequestJson(int requestId,
                                                  const LspCallHierarchyItem& item) {
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("callHierarchy/outgoingCalls")},
      {QStringLiteral("params"), QJsonObject{{QStringLiteral("item"), item.toJson()}}},
  };
}

QJsonObject buildPrepareTypeHierarchyRequestJson(int requestId,
                                                 const QString& filePath,
                                                 const LspPosition& position) {
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("textDocument/prepareTypeHierarchy")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("textDocument"),
            QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(filePath)}}},
           {QStringLiteral("position"),
            QJsonObject{{QStringLiteral("line"), position.line},
                        {QStringLiteral("character"), position.character}}},
       }},
  };
}

QJsonObject buildTypeHierarchySupertypesRequestJson(int requestId,
                                                    const LspTypeHierarchyItem& item) {
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("typeHierarchy/supertypes")},
      {QStringLiteral("params"), QJsonObject{{QStringLiteral("item"), item.toJson()}}},
  };
}

QJsonObject buildTypeHierarchySubtypesRequestJson(int requestId,
                                                  const LspTypeHierarchyItem& item) {
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("typeHierarchy/subtypes")},
      {QStringLiteral("params"), QJsonObject{{QStringLiteral("item"), item.toJson()}}},
  };
}

QVector<LspCallHierarchyItem> parseCallHierarchyItems(const QJsonValue& resultVal) {
  QVector<LspCallHierarchyItem> out;
  if (!resultVal.isArray()) return out;
  const QJsonArray arr = resultVal.toArray();
  out.reserve(arr.size());
  for (const QJsonValue& v : arr) {
    if (!v.isObject()) continue;
    LspCallHierarchyItem item = LspCallHierarchyItem::fromJson(v.toObject());
    if (!item.name.isEmpty()) out.append(std::move(item));
  }
  return out;
}

QVector<LspCallHierarchyEdge> parseCallHierarchyIncomingCalls(const QJsonValue& resultVal) {
  QVector<LspCallHierarchyEdge> out;
  if (!resultVal.isArray()) return out;
  const QJsonArray arr = resultVal.toArray();
  out.reserve(arr.size());
  for (const QJsonValue& v : arr) {
    if (!v.isObject()) continue;
    const QJsonObject obj = v.toObject();
    if (!obj.contains(QStringLiteral("from")) || !obj.value(QStringLiteral("from")).isObject()) {
      continue;
    }
    LspCallHierarchyEdge edge;
    edge.item = LspCallHierarchyItem::fromJson(obj.value(QStringLiteral("from")).toObject());
    edge.fromRanges = parseFromRanges(obj.value(QStringLiteral("fromRanges")));
    if (!edge.item.name.isEmpty()) out.append(std::move(edge));
  }
  return out;
}

QVector<LspCallHierarchyEdge> parseCallHierarchyOutgoingCalls(const QJsonValue& resultVal) {
  QVector<LspCallHierarchyEdge> out;
  if (!resultVal.isArray()) return out;
  const QJsonArray arr = resultVal.toArray();
  out.reserve(arr.size());
  for (const QJsonValue& v : arr) {
    if (!v.isObject()) continue;
    const QJsonObject obj = v.toObject();
    if (!obj.contains(QStringLiteral("to")) || !obj.value(QStringLiteral("to")).isObject()) {
      continue;
    }
    LspCallHierarchyEdge edge;
    edge.item = LspCallHierarchyItem::fromJson(obj.value(QStringLiteral("to")).toObject());
    edge.fromRanges = parseFromRanges(obj.value(QStringLiteral("fromRanges")));
    if (!edge.item.name.isEmpty()) out.append(std::move(edge));
  }
  return out;
}

QVector<LspTypeHierarchyItem> parseTypeHierarchyItems(const QJsonValue& resultVal) {
  QVector<LspTypeHierarchyItem> out;
  if (!resultVal.isArray()) return out;
  const QJsonArray arr = resultVal.toArray();
  out.reserve(arr.size());
  for (const QJsonValue& v : arr) {
    if (!v.isObject()) continue;
    LspTypeHierarchyItem item = LspTypeHierarchyItem::fromJson(v.toObject());
    if (!item.name.isEmpty()) out.append(std::move(item));
  }
  return out;
}

}  // namespace lsp_hierarchy

}  // namespace gridlock::core
