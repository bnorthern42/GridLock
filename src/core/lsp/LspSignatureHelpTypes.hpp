/**
 * @file LspSignatureHelpTypes.hpp
 * @brief LSP 3.17 `textDocument/signatureHelp` protocol types, capability/request builders,
 *        UTF-16 parameter-range slicer, and nested call-site scanner.
 */

#pragma once

#include <QChar>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>
#include <utility>

#include "WorkspaceEditApplier.hpp"

namespace gridlock::core {

/**
 * @enum LspSignatureTriggerKind
 * @brief LSP `SignatureHelpTriggerKind` (`Invoked = 1`, `TriggerCharacter = 2`, `ContentChange = 3`).
 */
enum class LspSignatureTriggerKind : uint8_t {
  Invoked = 1,
  TriggerCharacter = 2,
  ContentChange = 3,
};

/**
 * @struct LspSignatureParameterInfo
 * @brief Single `ParameterInformation` entry supporting `[start, end]` UTF-16 offsets or substring labels.
 */
struct LspSignatureParameterInfo {
  QString labelText;
  QString documentation;
  int labelStartUtf16 = -1;
  int labelEndUtf16 = -1;
  bool hasOffsetRange = false;

  /// @brief Resolves the `[start, end)` UTF-16 character span of this parameter inside `signatureLabel`.
  [[nodiscard]] std::pair<int, int> resolveRangeInSignature(const QString& signatureLabel,
                                                            int searchFromUtf16 = 0) const;
};

/**
 * @struct LspSignatureInfo
 * @brief Single overload `SignatureInformation` entry with parameter slices and documentation.
 */
struct LspSignatureInfo {
  QString label;
  QString documentation;
  QVector<LspSignatureParameterInfo> parameters;
  std::optional<int> activeParameter{};
};

/**
 * @struct LspSignatureHelp
 * @brief Parsed LSP `SignatureHelp` response payload.
 */
struct LspSignatureHelp {
  QVector<LspSignatureInfo> signatures;
  QJsonObject rawJson;
  int activeSignature = 0;
  int activeParameter = 0;

  [[nodiscard]] bool isEmpty() const noexcept { return signatures.isEmpty(); }
  [[nodiscard]] int clampedActiveSignature() const noexcept;
  [[nodiscard]] int effectiveActiveParameter(int sigIndex) const noexcept;
};

/**
 * @struct CallSiteContext
 * @brief Result of scanning backward from the caret for an active enclosing `(` or `<` call/template site.
 */
struct CallSiteContext {
  int openLineZeroBased = 0;
  int openColUtf16 = 0;
  int commaCount = 0;
  QChar openChar{};
  bool insideCall = false;
};

namespace lsp_signature_help {

/// @brief Builds the `textDocument.signatureHelp` client capability object advertised during `initialize`.
[[nodiscard]] QJsonObject buildClientCapabilityJson();

/// @brief Builds a JSON-RPC 2.0 `textDocument/signatureHelp` request with optional retrigger context.
[[nodiscard]] QJsonObject buildSignatureHelpRequestJson(
    int requestId,
    const QString& filePath,
    const LspPosition& position,
    LspSignatureTriggerKind triggerKind,
    const QString& triggerCharacter = {},
    bool isRetrigger = false,
    const std::optional<LspSignatureHelp>& activeSignatureHelp = std::nullopt);

/// @brief Parses `result` from `textDocument/signatureHelp`.
[[nodiscard]] LspSignatureHelp parseSignatureHelpResult(const QJsonValue& resultVal);

/// @brief Scans `sourceText` backward from `(cursorLineZeroBased, cursorColUtf16)` to locate the innermost active call site.
[[nodiscard]] CallSiteContext findEnclosingCallSite(const QString& sourceText,
                                                    int cursorLineZeroBased,
                                                    int cursorColUtf16);

}  // namespace lsp_signature_help

}  // namespace gridlock::core
