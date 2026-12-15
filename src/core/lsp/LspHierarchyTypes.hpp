/**
 * @file LspHierarchyTypes.hpp
 * @brief LSP 3.17 Call Hierarchy (`prepareCallHierarchy`, `incomingCalls`, `outgoingCalls`)
 *        and Type Hierarchy (`prepareTypeHierarchy`, `supertypes`, `subtypes`) types and JSON helpers.
 */

#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

#include "WorkspaceEditApplier.hpp"

namespace gridlock::core {

/**
 * @struct LspCallHierarchyItem
 * @brief Parsed LSP `CallHierarchyItem` with canonical key for recursive cycle detection.
 */
struct LspCallHierarchyItem {
  QString name;
  QString detail;
  QString uri;
  QString filePath;
  QJsonValue data;
  QJsonObject rawItemJson;
  LspRange range{};
  LspRange selectionRange{};
  int kind = 12;  // SymbolKind::Function = 12

  [[nodiscard]] QString canonicalKey() const;
  [[nodiscard]] static LspCallHierarchyItem fromJson(const QJsonObject& obj);
  [[nodiscard]] QJsonObject toJson() const;
};

/**
 * @struct LspCallHierarchyEdge
 * @brief Incoming or outgoing call edge carrying the target/caller `item` and `fromRanges` call sites.
 */
struct LspCallHierarchyEdge {
  LspCallHierarchyItem item;
  QVector<LspRange> fromRanges;

  /// @brief Best 1-based line and 0-based UTF-16 column to jump to (`fromRanges[0]` if present, else `selectionRange`).
  [[nodiscard]] LspPosition preferredJumpPosition() const noexcept;
};

/**
 * @struct LspTypeHierarchyItem
 * @brief Parsed LSP `TypeHierarchyItem` representing a C++/Fortran class, struct, or derived type.
 */
struct LspTypeHierarchyItem {
  QString name;
  QString detail;
  QString uri;
  QString filePath;
  QJsonValue data;
  QJsonObject rawItemJson;
  LspRange range{};
  LspRange selectionRange{};
  int kind = 5;  // SymbolKind::Class = 5, Struct = 23

  [[nodiscard]] QString canonicalKey() const;
  [[nodiscard]] static LspTypeHierarchyItem fromJson(const QJsonObject& obj);
  [[nodiscard]] QJsonObject toJson() const;
};

namespace lsp_hierarchy {

[[nodiscard]] QJsonObject buildCallHierarchyCapabilityJson();
[[nodiscard]] QJsonObject buildTypeHierarchyCapabilityJson();

[[nodiscard]] QJsonObject buildPrepareCallHierarchyRequestJson(int requestId,
                                                               const QString& filePath,
                                                               const LspPosition& position);
[[nodiscard]] QJsonObject buildCallHierarchyIncomingRequestJson(
    int requestId, const LspCallHierarchyItem& item);
[[nodiscard]] QJsonObject buildCallHierarchyOutgoingRequestJson(
    int requestId, const LspCallHierarchyItem& item);

[[nodiscard]] QJsonObject buildPrepareTypeHierarchyRequestJson(int requestId,
                                                               const QString& filePath,
                                                               const LspPosition& position);
[[nodiscard]] QJsonObject buildTypeHierarchySupertypesRequestJson(
    int requestId, const LspTypeHierarchyItem& item);
[[nodiscard]] QJsonObject buildTypeHierarchySubtypesRequestJson(
    int requestId, const LspTypeHierarchyItem& item);

[[nodiscard]] QVector<LspCallHierarchyItem> parseCallHierarchyItems(const QJsonValue& resultVal);
[[nodiscard]] QVector<LspCallHierarchyEdge> parseCallHierarchyIncomingCalls(
    const QJsonValue& resultVal);
[[nodiscard]] QVector<LspCallHierarchyEdge> parseCallHierarchyOutgoingCalls(
    const QJsonValue& resultVal);
[[nodiscard]] QVector<LspTypeHierarchyItem> parseTypeHierarchyItems(const QJsonValue& resultVal);

}  // namespace lsp_hierarchy

}  // namespace gridlock::core
