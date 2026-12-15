/**
 * @file LspInlayHintTypes.hpp
 * @brief LSP 3.17 `textDocument/inlayHint` protocol data structures, capability descriptors,
 *        request builders, response parsers, and offline C++/Fortran fallback hints.
 */

#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

#include <cstdint>

#include "WorkspaceEditApplier.hpp"

namespace gridlock::core {

/**
 * @enum LspInlayHintKind
 * @brief LSP 3.17 `InlayHintKind` classification (`Type = 1`, `Parameter = 2`).
 */
enum class LspInlayHintKind : uint8_t {
  Unspecified = 0,
  Type = 1,
  Parameter = 2,
};

/**
 * @struct LspInlayHintLabelPart
 * @brief Structured segment of a multi-part LSP `InlayHint.label` array.
 */
struct LspInlayHintLabelPart {
  QString value;
  QString tooltip;
  QString locationFilePath;
  int locationLineOneBased = 0;
  int locationColumnZeroBased = 0;
};

/**
 * @struct LspInlayHint
 * @brief Normalized LSP 3.17 `InlayHint` annotation anchored at a 0-based `(line, UTF-16 character)`.
 */
struct LspInlayHint {
  QString label;
  QString tooltip;
  QVector<LspInlayHintLabelPart> labelParts;
  QJsonObject rawHintJson;
  LspPosition position{};
  LspInlayHintKind kind = LspInlayHintKind::Unspecified;
  bool paddingLeft = false;
  bool paddingRight = false;
};

/**
 * @namespace lsp_inlay_hint
 * @brief Stateless JSON-RPC 2.0 builders and parsers for `textDocument/inlayHint`.
 */
namespace lsp_inlay_hint {

/// @brief Builds the `textDocument.inlayHint` client capability object advertised during `initialize`.
[[nodiscard]] QJsonObject buildTextDocumentCapabilityJson();

/// @brief Builds the `workspace.inlayHint` client capability object (`refreshSupport: true`).
[[nodiscard]] QJsonObject buildWorkspaceCapabilityJson();

/// @brief Builds a JSON-RPC 2.0 `textDocument/inlayHint` request scoped to `visibleRange`.
[[nodiscard]] QJsonObject buildInlayHintRequestJson(int requestId,
                                                    const QString& filePath,
                                                    const LspRange& visibleRange);

/// @brief Builds a JSON-RPC 2.0 `result: null` acknowledgement for server `workspace/inlayHint/refresh`.
[[nodiscard]] QJsonObject buildRefreshAckResponseJson(const QJsonValue& idValue);

/// @brief Parses `result` from `textDocument/inlayHint` (handling string or `InlayHintLabelPart[]` labels).
[[nodiscard]] QVector<LspInlayHint> parseInlayHintsResult(const QJsonValue& resultVal);

}  // namespace lsp_inlay_hint

}  // namespace gridlock::core
