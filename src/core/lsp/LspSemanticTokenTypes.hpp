/**
 * @file LspSemanticTokenTypes.hpp
 * @brief LSP 3.17 Semantic Tokens (`full`, `full/delta`, `range`) 5-tuple decoder,
 *        delta patch applier, legend mapper, and `clangd` `textDocument/inactiveRegions` parser.
 */

#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "WorkspaceEditApplier.hpp"

namespace gridlock::core {

/**
 * @enum LspSemanticTokenCategory
 * @brief Normalized semantic token categories mapped from a server's `SemanticTokensLegend`.
 */
enum class LspSemanticTokenCategory : uint8_t {
  Unknown = 0,
  Namespace,
  Type,
  Class,
  Enum,
  Interface,
  Struct,
  TypeParameter,
  Parameter,
  Variable,
  Property,
  EnumMember,
  Event,
  Function,
  Method,
  Macro,
  Keyword,
  Modifier,
  Comment,
  String,
  Number,
  Regexp,
  Operator,
  Decorator,
  Concept,
  Label,
  Bracket,
};

/**
 * @namespace LspSemanticModifier
 * @brief Normalized semantic token modifier bitmask flags (standard LSP 3.17 + `clangd` extensions).
 */
namespace LspSemanticModifier {
inline constexpr uint32_t None = 0u;
inline constexpr uint32_t Declaration = 1u << 0;
inline constexpr uint32_t Definition = 1u << 1;
inline constexpr uint32_t Readonly = 1u << 2;
inline constexpr uint32_t Static = 1u << 3;
inline constexpr uint32_t Deprecated = 1u << 4;
inline constexpr uint32_t Abstract = 1u << 5;
inline constexpr uint32_t Async = 1u << 6;
inline constexpr uint32_t Modification = 1u << 7;
inline constexpr uint32_t Documentation = 1u << 8;
inline constexpr uint32_t DefaultLibrary = 1u << 9;
inline constexpr uint32_t Deduced = 1u << 10;
inline constexpr uint32_t Virtual = 1u << 11;
inline constexpr uint32_t DependentName = 1u << 12;
inline constexpr uint32_t UsedAsMutableReference = 1u << 13;
inline constexpr uint32_t UsedAsMutablePointer = 1u << 14;
inline constexpr uint32_t ConstructorOrDestructor = 1u << 15;
inline constexpr uint32_t UserDefined = 1u << 16;
inline constexpr uint32_t FunctionScope = 1u << 17;
inline constexpr uint32_t ClassScope = 1u << 18;
inline constexpr uint32_t FileScope = 1u << 19;
inline constexpr uint32_t GlobalScope = 1u << 20;
}  // namespace LspSemanticModifier

/**
 * @struct LspSemanticTokensLegend
 * @brief Server-negotiated `tokenTypes` and `tokenModifiers` legend with O(1) index/bit mapping.
 */
struct LspSemanticTokensLegend {
  QStringList tokenTypes;
  QStringList tokenModifiers;
  QVector<LspSemanticTokenCategory> mappedTypes;
  QVector<uint32_t> mappedModifierBits;

  [[nodiscard]] static LspSemanticTokensLegend fromLegendStrings(QStringList types,
                                                                 QStringList modifiers);
  [[nodiscard]] static LspSemanticTokensLegend fromInitializeCapabilities(
      const QJsonObject& serverCapabilities);
  [[nodiscard]] static LspSemanticTokensLegend defaultClangdLegend();

  [[nodiscard]] LspSemanticTokenCategory mapTokenType(uint32_t rawTypeIndex) const noexcept;
  [[nodiscard]] uint32_t mapModifierMask(uint32_t rawModifierMask) const noexcept;
};

/**
 * @struct LspSemanticToken
 * @brief Decoded single-line LSP semantic token in 0-based line and UTF-16 character coordinates.
 */
struct LspSemanticToken {
  int line = 0;
  int startCharUtf16 = 0;
  int lengthUtf16 = 0;
  uint32_t rawType = 0;
  uint32_t rawModifiers = 0;
  uint32_t modifiers = 0;
  LspSemanticTokenCategory category = LspSemanticTokenCategory::Unknown;
  uint8_t _pad[3] = {0, 0, 0};

  bool operator==(const LspSemanticToken& o) const noexcept {
    return line == o.line && startCharUtf16 == o.startCharUtf16 &&
           lengthUtf16 == o.lengthUtf16 && rawType == o.rawType &&
           rawModifiers == o.rawModifiers && modifiers == o.modifiers && category == o.category;
  }
};

/**
 * @struct LspSemanticTokensEdit
 * @brief Single `SemanticTokensEdit` patch applied against a previous raw `uint32_t` token stream.
 */
struct LspSemanticTokensEdit {
  QVector<uint32_t> data;
  int start = 0;
  int deleteCount = 0;
};

namespace lsp_semantic_tokens {

[[nodiscard]] LspSemanticTokenCategory parseTokenCategoryName(QStringView name) noexcept;
[[nodiscard]] uint32_t parseModifierBitName(QStringView name) noexcept;

[[nodiscard]] QJsonObject buildTextDocumentSemanticTokensCapabilityJson();
[[nodiscard]] QJsonObject buildWorkspaceSemanticTokensCapabilityJson();
[[nodiscard]] QJsonObject buildClangdInactiveRegionsCapabilityJson();

[[nodiscard]] QJsonObject buildSemanticTokensFullRequestJson(int requestId,
                                                             const QString& filePath);
[[nodiscard]] QJsonObject buildSemanticTokensDeltaRequestJson(int requestId,
                                                              const QString& filePath,
                                                              const QString& previousResultId);
[[nodiscard]] QJsonObject buildSemanticTokensRangeRequestJson(int requestId,
                                                              const QString& filePath,
                                                              const LspRange& range);

/** @brief Parses a `SemanticTokens` response (`{ resultId?, data: uint32[] }`). */
[[nodiscard]] QVector<uint32_t> parseRawSemanticTokens(const QJsonValue& resultVal,
                                                       QString* outResultId = nullptr);

/**
 * @brief Applies a `SemanticTokensDelta` (`{ resultId?, edits: [...] }`) or full `SemanticTokens`
 *        response onto `*rawDataInOut` per LSP 3.17 pre-edit indexing rules.
 * @return True if `resultVal` was a valid delta or full token payload; false on malformed edits.
 */
[[nodiscard]] bool applySemanticTokensDelta(QVector<uint32_t>* rawDataInOut,
                                            const QJsonValue& resultVal,
                                            QString* outResultId = nullptr);

/**
 * @brief Decodes the 5-integer relative stream `(deltaLine, deltaStart, length, tokenType, tokenModifiers)`
 *        into single-line `LspSemanticToken` spans (splitting multiline tokens if `sourceLines` is given).
 */
[[nodiscard]] QVector<LspSemanticToken> decodeSemanticTokens(
    const QVector<uint32_t>& rawData,
    const LspSemanticTokensLegend& legend,
    const QStringList* sourceLines = nullptr);

/**
 * @brief Parses `clangd`'s `textDocument/inactiveRegions` notification `params` into 0-based `LspRange`s.
 */
[[nodiscard]] QVector<LspRange> parseInactiveRegionsNotification(const QJsonObject& params,
                                                                 QString* outFilePath = nullptr);

/**
 * @brief Expands 0-based `LspRange` inactive regions into sorted, deduplicated 0-based inactive line indices.
 *
 * Honors `clangd` half-open line-start end positions (`end.character == 0 && end.line > start.line`
 * excludes `end.line`, which typically holds `#else` / `#elif` / `#endif`).
 */
[[nodiscard]] std::vector<size_t> inactiveLinesFromRanges(const QVector<LspRange>& ranges,
                                                          size_t maxLineCount = SIZE_MAX);

/**
 * @brief Deterministic local `#if 0` / `#if false` preprocessor scanner used as an offline fallback
 *        before `clangd` publishes `compile_commands.json`-resolved `textDocument/inactiveRegions`.
 */
[[nodiscard]] std::vector<size_t> scanLocalIfZeroInactiveLines(std::string_view sourceUtf8);

}  // namespace lsp_semantic_tokens

}  // namespace gridlock::core
