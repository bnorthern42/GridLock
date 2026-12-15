/**
 * @file LspInlayHintTypes.cpp
 * @brief Implementation of LSP 3.17 `textDocument/inlayHint` capability, request, and response helpers.
 */

#include "LspInlayHintTypes.hpp"

#include <QJsonArray>
#include <QStringList>

#include <algorithm>
#include <utility>

namespace gridlock::core::lsp_inlay_hint {

namespace {

[[nodiscard]] QString extractMarkupOrString(const QJsonValue& val) {
  if (val.isString()) return val.toString().trimmed();
  if (val.isObject()) {
    return val.toObject().value(QStringLiteral("value")).toString().trimmed();
  }
  return {};
}

}  // namespace

QJsonObject buildTextDocumentCapabilityJson() {
  return QJsonObject{
      {QStringLiteral("dynamicRegistration"), false},
      {QStringLiteral("resolveSupport"),
       QJsonObject{{QStringLiteral("properties"),
                    QJsonArray{
                        QStringLiteral("tooltip"),
                        QStringLiteral("textEdits"),
                        QStringLiteral("label.tooltip"),
                        QStringLiteral("label.location"),
                        QStringLiteral("label.command"),
                    }}}},
  };
}

QJsonObject buildWorkspaceCapabilityJson() {
  return QJsonObject{{QStringLiteral("refreshSupport"), true}};
}

QJsonObject buildInlayHintRequestJson(int requestId,
                                      const QString& filePath,
                                      const LspRange& visibleRange) {
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("textDocument/inlayHint")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("textDocument"),
            QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(filePath)}}},
           {QStringLiteral("range"), visibleRange.toJson()},
       }},
  };
}

QJsonObject buildRefreshAckResponseJson(const QJsonValue& idValue) {
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), idValue},
      {QStringLiteral("result"), QJsonValue::Null},
  };
}

QVector<LspInlayHint> parseInlayHintsResult(const QJsonValue& resultVal) {
  QVector<LspInlayHint> hints;
  if (!resultVal.isArray()) return hints;

  const QJsonArray arr = resultVal.toArray();
  hints.reserve(arr.size());
  for (const QJsonValue& entryVal : arr) {
    if (!entryVal.isObject()) continue;
    const QJsonObject obj = entryVal.toObject();
    if (!obj.contains(QStringLiteral("position")) || !obj.contains(QStringLiteral("label"))) {
      continue;
    }

    LspInlayHint hint;
    hint.rawHintJson = obj;
    const QJsonObject posObj = obj.value(QStringLiteral("position")).toObject();
    hint.position.line = (std::max)(0, posObj.value(QStringLiteral("line")).toInt(0));
    hint.position.character = (std::max)(0, posObj.value(QStringLiteral("character")).toInt(0));

    const int rawKind = obj.value(QStringLiteral("kind")).toInt(0);
    if (rawKind == 1) {
      hint.kind = LspInlayHintKind::Type;
    } else if (rawKind == 2) {
      hint.kind = LspInlayHintKind::Parameter;
    } else {
      hint.kind = LspInlayHintKind::Unspecified;
    }

    hint.paddingLeft = obj.value(QStringLiteral("paddingLeft")).toBool(false);
    hint.paddingRight = obj.value(QStringLiteral("paddingRight")).toBool(false);
    hint.tooltip = extractMarkupOrString(obj.value(QStringLiteral("tooltip")));

    const QJsonValue labelVal = obj.value(QStringLiteral("label"));
    if (labelVal.isString()) {
      hint.label = labelVal.toString();
    } else if (labelVal.isArray()) {
      const QJsonArray partsArr = labelVal.toArray();
      hint.labelParts.reserve(partsArr.size());
      QStringList partTooltips;
      for (const QJsonValue& partVal : partsArr) {
        if (!partVal.isObject()) continue;
        const QJsonObject partObj = partVal.toObject();
        LspInlayHintLabelPart part;
        part.value = partObj.value(QStringLiteral("value")).toString();
        part.tooltip = extractMarkupOrString(partObj.value(QStringLiteral("tooltip")));
        if (partObj.contains(QStringLiteral("location")) &&
            partObj.value(QStringLiteral("location")).isObject()) {
          const QJsonObject locObj = partObj.value(QStringLiteral("location")).toObject();
          part.locationFilePath =
              lsp_code_action::normalizeUriOrPath(locObj.value(QStringLiteral("uri")).toString());
          const LspRange locRange =
              LspRange::fromJson(locObj.value(QStringLiteral("range")).toObject());
          part.locationLineOneBased = locRange.start.line + 1;
          part.locationColumnZeroBased = locRange.start.character;
        }
        hint.label.append(part.value);
        if (!part.tooltip.isEmpty()) partTooltips.append(part.tooltip);
        hint.labelParts.append(std::move(part));
      }
      if (hint.tooltip.isEmpty() && !partTooltips.isEmpty()) {
        hint.tooltip = partTooltips.join(QLatin1Char('\n'));
      }
    }

    if (!hint.label.trimmed().isEmpty()) {
      hints.append(std::move(hint));
    }
  }

  std::stable_sort(hints.begin(), hints.end(), [](const LspInlayHint& a, const LspInlayHint& b) {
    if (a.position.line != b.position.line) return a.position.line < b.position.line;
    return a.position.character < b.position.character;
  });
  return hints;
}

}  // namespace gridlock::core::lsp_inlay_hint
