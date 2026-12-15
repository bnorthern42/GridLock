/**
 * @file LspSemanticTokenTypes.cpp
 * @brief Implementation of LSP 3.17 Semantic Tokens 5-tuple delta decoder, `SemanticTokensDelta`
 *        patch applier, legend mapper, and `textDocument/inactiveRegions` parser.
 */

#include "LspSemanticTokenTypes.hpp"

#include <QJsonArray>
#include <QUrl>

#include <algorithm>
#include <cctype>
#include <utility>

namespace gridlock::core {

namespace {

[[nodiscard]] QStringList standardTokenTypeNames() {
  return {
      QStringLiteral("namespace"),     QStringLiteral("type"),       QStringLiteral("class"),
      QStringLiteral("enum"),          QStringLiteral("interface"),  QStringLiteral("struct"),
      QStringLiteral("typeParameter"), QStringLiteral("parameter"),  QStringLiteral("variable"),
      QStringLiteral("property"),      QStringLiteral("enumMember"), QStringLiteral("event"),
      QStringLiteral("function"),      QStringLiteral("method"),     QStringLiteral("macro"),
      QStringLiteral("keyword"),       QStringLiteral("modifier"),   QStringLiteral("comment"),
      QStringLiteral("string"),        QStringLiteral("number"),     QStringLiteral("regexp"),
      QStringLiteral("operator"),      QStringLiteral("decorator"),  QStringLiteral("concept"),
      QStringLiteral("label"),         QStringLiteral("bracket"),
  };
}

[[nodiscard]] QStringList standardAndClangdModifierNames() {
  return {
      QStringLiteral("declaration"),
      QStringLiteral("definition"),
      QStringLiteral("readonly"),
      QStringLiteral("static"),
      QStringLiteral("deprecated"),
      QStringLiteral("abstract"),
      QStringLiteral("async"),
      QStringLiteral("modification"),
      QStringLiteral("documentation"),
      QStringLiteral("defaultLibrary"),
      QStringLiteral("deduced"),
      QStringLiteral("virtual"),
      QStringLiteral("dependentName"),
      QStringLiteral("usedAsMutableReference"),
      QStringLiteral("usedAsMutablePointer"),
      QStringLiteral("constructorOrDestructor"),
      QStringLiteral("userDefined"),
      QStringLiteral("functionScope"),
      QStringLiteral("classScope"),
      QStringLiteral("fileScope"),
      QStringLiteral("globalScope"),
  };
}

}  // namespace

LspSemanticTokensLegend LspSemanticTokensLegend::fromLegendStrings(QStringList types,
                                                                   QStringList modifiers) {
  LspSemanticTokensLegend out;
  out.tokenTypes = std::move(types);
  out.tokenModifiers = std::move(modifiers);
  out.mappedTypes.reserve(out.tokenTypes.size());
  for (const QString& t : out.tokenTypes) {
    out.mappedTypes.push_back(lsp_semantic_tokens::parseTokenCategoryName(t));
  }
  out.mappedModifierBits.reserve(out.tokenModifiers.size());
  for (const QString& m : out.tokenModifiers) {
    out.mappedModifierBits.push_back(lsp_semantic_tokens::parseModifierBitName(m));
  }
  return out;
}

LspSemanticTokensLegend LspSemanticTokensLegend::fromInitializeCapabilities(
    const QJsonObject& serverCapabilities) {
  const QJsonValue providerVal = serverCapabilities.value(QStringLiteral("semanticTokensProvider"));
  if (!providerVal.isObject()) return defaultClangdLegend();
  const QJsonObject legendObj = providerVal.toObject().value(QStringLiteral("legend")).toObject();
  if (legendObj.isEmpty()) return defaultClangdLegend();

  QStringList types;
  for (const QJsonValue& v : legendObj.value(QStringLiteral("tokenTypes")).toArray()) {
    types.push_back(v.toString());
  }
  QStringList mods;
  for (const QJsonValue& v : legendObj.value(QStringLiteral("tokenModifiers")).toArray()) {
    mods.push_back(v.toString());
  }
  if (types.isEmpty() && mods.isEmpty()) return defaultClangdLegend();
  return fromLegendStrings(std::move(types), std::move(mods));
}

LspSemanticTokensLegend LspSemanticTokensLegend::defaultClangdLegend() {
  return fromLegendStrings(standardTokenTypeNames(), standardAndClangdModifierNames());
}

LspSemanticTokenCategory LspSemanticTokensLegend::mapTokenType(
    uint32_t rawTypeIndex) const noexcept {
  if (rawTypeIndex < static_cast<uint32_t>(mappedTypes.size())) {
    return mappedTypes[static_cast<qsizetype>(rawTypeIndex)];
  }
  return LspSemanticTokenCategory::Unknown;
}

uint32_t LspSemanticTokensLegend::mapModifierMask(uint32_t rawModifierMask) const noexcept {
  uint32_t normalized = 0u;
  uint32_t remaining = rawModifierMask;
  int bitIdx = 0;
  const int maxBits = (std::min)(32, static_cast<int>(mappedModifierBits.size()));
  while (remaining != 0u && bitIdx < maxBits) {
    if ((remaining & 1u) != 0u) {
      normalized |= mappedModifierBits[bitIdx];
    }
    remaining >>= 1u;
    ++bitIdx;
  }
  return normalized;
}

namespace lsp_semantic_tokens {

LspSemanticTokenCategory parseTokenCategoryName(QStringView name) noexcept {
  if (name == u"namespace") return LspSemanticTokenCategory::Namespace;
  if (name == u"type") return LspSemanticTokenCategory::Type;
  if (name == u"class") return LspSemanticTokenCategory::Class;
  if (name == u"enum") return LspSemanticTokenCategory::Enum;
  if (name == u"interface") return LspSemanticTokenCategory::Interface;
  if (name == u"struct") return LspSemanticTokenCategory::Struct;
  if (name == u"typeParameter") return LspSemanticTokenCategory::TypeParameter;
  if (name == u"parameter") return LspSemanticTokenCategory::Parameter;
  if (name == u"variable") return LspSemanticTokenCategory::Variable;
  if (name == u"property" || name == u"field") return LspSemanticTokenCategory::Property;
  if (name == u"enumMember") return LspSemanticTokenCategory::EnumMember;
  if (name == u"event") return LspSemanticTokenCategory::Event;
  if (name == u"function") return LspSemanticTokenCategory::Function;
  if (name == u"method") return LspSemanticTokenCategory::Method;
  if (name == u"macro") return LspSemanticTokenCategory::Macro;
  if (name == u"keyword") return LspSemanticTokenCategory::Keyword;
  if (name == u"modifier") return LspSemanticTokenCategory::Modifier;
  if (name == u"comment") return LspSemanticTokenCategory::Comment;
  if (name == u"string") return LspSemanticTokenCategory::String;
  if (name == u"number") return LspSemanticTokenCategory::Number;
  if (name == u"regexp") return LspSemanticTokenCategory::Regexp;
  if (name == u"operator") return LspSemanticTokenCategory::Operator;
  if (name == u"decorator") return LspSemanticTokenCategory::Decorator;
  if (name == u"concept") return LspSemanticTokenCategory::Concept;
  if (name == u"label") return LspSemanticTokenCategory::Label;
  if (name == u"bracket") return LspSemanticTokenCategory::Bracket;
  return LspSemanticTokenCategory::Unknown;
}

uint32_t parseModifierBitName(QStringView name) noexcept {
  if (name == u"declaration") return LspSemanticModifier::Declaration;
  if (name == u"definition") return LspSemanticModifier::Definition;
  if (name == u"readonly") return LspSemanticModifier::Readonly;
  if (name == u"static") return LspSemanticModifier::Static;
  if (name == u"deprecated") return LspSemanticModifier::Deprecated;
  if (name == u"abstract") return LspSemanticModifier::Abstract;
  if (name == u"async") return LspSemanticModifier::Async;
  if (name == u"modification") return LspSemanticModifier::Modification;
  if (name == u"documentation") return LspSemanticModifier::Documentation;
  if (name == u"defaultLibrary") return LspSemanticModifier::DefaultLibrary;
  if (name == u"deduced") return LspSemanticModifier::Deduced;
  if (name == u"virtual") return LspSemanticModifier::Virtual;
  if (name == u"dependentName") return LspSemanticModifier::DependentName;
  if (name == u"usedAsMutableReference") return LspSemanticModifier::UsedAsMutableReference;
  if (name == u"usedAsMutablePointer") return LspSemanticModifier::UsedAsMutablePointer;
  if (name == u"constructorOrDestructor") return LspSemanticModifier::ConstructorOrDestructor;
  if (name == u"userDefined") return LspSemanticModifier::UserDefined;
  if (name == u"functionScope") return LspSemanticModifier::FunctionScope;
  if (name == u"classScope") return LspSemanticModifier::ClassScope;
  if (name == u"fileScope") return LspSemanticModifier::FileScope;
  if (name == u"globalScope") return LspSemanticModifier::GlobalScope;
  return LspSemanticModifier::None;
}

QJsonObject buildTextDocumentSemanticTokensCapabilityJson() {
  QJsonArray typesArr;
  for (const QString& s : standardTokenTypeNames()) typesArr.append(s);
  QJsonArray modsArr;
  for (const QString& s : standardAndClangdModifierNames()) modsArr.append(s);

  return QJsonObject{
      {QStringLiteral("dynamicRegistration"), false},
      {QStringLiteral("requests"),
       QJsonObject{
           {QStringLiteral("range"), true},
           {QStringLiteral("full"), QJsonObject{{QStringLiteral("delta"), true}}},
       }},
      {QStringLiteral("tokenTypes"), typesArr},
      {QStringLiteral("tokenModifiers"), modsArr},
      {QStringLiteral("formats"), QJsonArray{QStringLiteral("relative")}},
      {QStringLiteral("overlappingTokenSupport"), false},
      {QStringLiteral("multilineTokenSupport"), true},
      {QStringLiteral("serverCancelSupport"), true},
      {QStringLiteral("augmentsSyntaxTokens"), true},
  };
}

QJsonObject buildWorkspaceSemanticTokensCapabilityJson() {
  return QJsonObject{{QStringLiteral("refreshSupport"), true}};
}

QJsonObject buildClangdInactiveRegionsCapabilityJson() {
  return QJsonObject{{QStringLiteral("inactiveRegions"), true}};
}

QJsonObject buildSemanticTokensFullRequestJson(int requestId, const QString& filePath) {
  const QString uri = QUrl::fromLocalFile(lsp_code_action::normalizeUriOrPath(filePath)).toString();
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("textDocument/semanticTokens/full")},
      {QStringLiteral("params"),
       QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), uri}}}}},
  };
}

QJsonObject buildSemanticTokensDeltaRequestJson(int requestId,
                                                const QString& filePath,
                                                const QString& previousResultId) {
  const QString uri = QUrl::fromLocalFile(lsp_code_action::normalizeUriOrPath(filePath)).toString();
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("textDocument/semanticTokens/full/delta")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), uri}}},
           {QStringLiteral("previousResultId"), previousResultId},
       }},
  };
}

QJsonObject buildSemanticTokensRangeRequestJson(int requestId,
                                                const QString& filePath,
                                                const LspRange& range) {
  const QString uri = QUrl::fromLocalFile(lsp_code_action::normalizeUriOrPath(filePath)).toString();
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("textDocument/semanticTokens/range")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), uri}}},
           {QStringLiteral("range"),
            QJsonObject{
                {QStringLiteral("start"),
                 QJsonObject{{QStringLiteral("line"), (std::max)(0, range.start.line)},
                             {QStringLiteral("character"), (std::max)(0, range.start.character)}}},
                {QStringLiteral("end"),
                 QJsonObject{{QStringLiteral("line"), (std::max)(0, range.end.line)},
                             {QStringLiteral("character"), (std::max)(0, range.end.character)}}},
            }},
       }},
  };
}

QVector<uint32_t> parseRawSemanticTokens(const QJsonValue& resultVal, QString* outResultId) {
  if (outResultId) outResultId->clear();
  if (!resultVal.isObject()) return {};
  const QJsonObject obj = resultVal.toObject();
  if (outResultId) {
    *outResultId = obj.value(QStringLiteral("resultId")).toString();
  }
  const QJsonArray dataArr = obj.value(QStringLiteral("data")).toArray();
  QVector<uint32_t> out;
  out.reserve(dataArr.size());
  for (const QJsonValue& v : dataArr) {
    const qint64 raw = v.toInteger(0);
    out.push_back(raw >= 0 ? static_cast<uint32_t>(raw) : 0u);
  }
  return out;
}

bool applySemanticTokensDelta(QVector<uint32_t>* rawDataInOut,
                              const QJsonValue& resultVal,
                              QString* outResultId) {
  if (!rawDataInOut) return false;
  if (resultVal.isNull() || resultVal.isUndefined()) return false;
  if (!resultVal.isObject()) return false;

  const QJsonObject obj = resultVal.toObject();
  if (outResultId) {
    *outResultId = obj.value(QStringLiteral("resultId")).toString();
  }

  // Per LSP 3.17, `semanticTokens/full/delta` may return full `SemanticTokens` (`data`) instead of `edits`.
  if (obj.contains(QStringLiteral("data")) && !obj.contains(QStringLiteral("edits"))) {
    *rawDataInOut = parseRawSemanticTokens(resultVal, outResultId);
    return true;
  }

  if (!obj.contains(QStringLiteral("edits")) || !obj.value(QStringLiteral("edits")).isArray()) {
    return false;
  }

  const QJsonArray editsArr = obj.value(QStringLiteral("edits")).toArray();
  QVector<LspSemanticTokensEdit> edits;
  edits.reserve(editsArr.size());
  for (const QJsonValue& ev : editsArr) {
    if (!ev.isObject()) return false;
    const QJsonObject eo = ev.toObject();
    LspSemanticTokensEdit edit;
    edit.start = eo.value(QStringLiteral("start")).toInt(-1);
    edit.deleteCount = eo.value(QStringLiteral("deleteCount")).toInt(-1);
    if (edit.start < 0 || edit.deleteCount < 0) return false;
    if (eo.contains(QStringLiteral("data")) && eo.value(QStringLiteral("data")).isArray()) {
      const QJsonArray replArr = eo.value(QStringLiteral("data")).toArray();
      edit.data.reserve(replArr.size());
      for (const QJsonValue& dv : replArr) {
        const qint64 raw = dv.toInteger(0);
        edit.data.push_back(raw >= 0 ? static_cast<uint32_t>(raw) : 0u);
      }
    }
    edits.push_back(std::move(edit));
  }

  std::sort(edits.begin(), edits.end(),
            [](const LspSemanticTokensEdit& a, const LspSemanticTokensEdit& b) {
              return a.start < b.start;
            });

  const int oldSize = static_cast<int>(rawDataInOut->size());
  int cursor = 0;
  qsizetype newCapacity = oldSize;
  for (const auto& e : edits) {
    if (e.start < cursor || e.start > oldSize || e.start + e.deleteCount > oldSize) {
      return false;
    }
    cursor = e.start + e.deleteCount;
    newCapacity += (e.data.size() - e.deleteCount);
  }

  QVector<uint32_t> patched;
  patched.reserve((std::max<qsizetype>)(0, newCapacity));
  int srcIdx = 0;
  for (const auto& e : edits) {
    for (int i = srcIdx; i < e.start; ++i) {
      patched.push_back((*rawDataInOut)[i]);
    }
    for (uint32_t val : e.data) {
      patched.push_back(val);
    }
    srcIdx = e.start + e.deleteCount;
  }
  for (int i = srcIdx; i < oldSize; ++i) {
    patched.push_back((*rawDataInOut)[i]);
  }

  *rawDataInOut = std::move(patched);
  return true;
}

QVector<LspSemanticToken> decodeSemanticTokens(const QVector<uint32_t>& rawData,
                                               const LspSemanticTokensLegend& legend,
                                               const QStringList* sourceLines) {
  QVector<LspSemanticToken> out;
  const qsizetype tupleCount = rawData.size() / 5;
  if (tupleCount <= 0) return out;
  out.reserve(tupleCount);

  int curLine = 0;
  int curStart = 0;
  for (qsizetype i = 0; i + 4 < rawData.size(); i += 5) {
    const int deltaLine = static_cast<int>(rawData[i]);
    const int deltaStart = static_cast<int>(rawData[i + 1]);
    const int length = static_cast<int>(rawData[i + 2]);
    const uint32_t rawType = rawData[i + 3];
    const uint32_t rawMods = rawData[i + 4];
    if (deltaLine < 0 || deltaStart < 0) continue;

    curLine += deltaLine;
    curStart = (deltaLine == 0) ? (curStart + deltaStart) : deltaStart;
    if (length <= 0) continue;

    const LspSemanticTokenCategory cat = legend.mapTokenType(rawType);
    const uint32_t normMods = legend.mapModifierMask(rawMods);

    if (sourceLines != nullptr && curLine >= 0 && curLine < sourceLines->size()) {
      int remLen = length;
      int segLine = curLine;
      int segStart = curStart;
      while (remLen > 0 && segLine < sourceLines->size()) {
        const int lineUtf16Len = static_cast<int>((*sourceLines)[segLine].size());
        const int availOnLine = (std::max)(0, lineUtf16Len - segStart);
        if (remLen <= availOnLine || segLine + 1 >= sourceLines->size()) {
          const int clampedLen = (availOnLine > 0) ? (std::min)(remLen, availOnLine) : remLen;
          if (clampedLen > 0) {
            out.push_back(LspSemanticToken{
                .line = segLine,
                .startCharUtf16 = segStart,
                .lengthUtf16 = clampedLen,
                .rawType = rawType,
                .rawModifiers = rawMods,
                .modifiers = normMods,
                .category = cat,
            });
          }
          break;
        }
        if (availOnLine > 0) {
          out.push_back(LspSemanticToken{
              .line = segLine,
              .startCharUtf16 = segStart,
              .lengthUtf16 = availOnLine,
              .rawType = rawType,
              .rawModifiers = rawMods,
              .modifiers = normMods,
              .category = cat,
          });
        }
        // Advance past the current line plus the `\n` separator character (1 UTF-16 code unit).
        remLen -= (availOnLine + 1);
        ++segLine;
        segStart = 0;
      }
      continue;
    }

    out.push_back(LspSemanticToken{
        .line = curLine,
        .startCharUtf16 = curStart,
        .lengthUtf16 = length,
        .rawType = rawType,
        .rawModifiers = rawMods,
        .modifiers = normMods,
        .category = cat,
    });
  }
  return out;
}

QVector<LspRange> parseInactiveRegionsNotification(const QJsonObject& params,
                                                   QString* outFilePath) {
  if (outFilePath) outFilePath->clear();
  QString uri = params.value(QStringLiteral("textDocument"))
                    .toObject()
                    .value(QStringLiteral("uri"))
                    .toString();
  if (uri.isEmpty()) {
    uri = params.value(QStringLiteral("uri")).toString();
  }
  if (outFilePath && !uri.isEmpty()) {
    *outFilePath = lsp_code_action::normalizeUriOrPath(uri);
  }

  QJsonArray regionsArr = params.value(QStringLiteral("regions")).toArray();
  if (regionsArr.isEmpty() && params.contains(QStringLiteral("ranges"))) {
    regionsArr = params.value(QStringLiteral("ranges")).toArray();
  }

  QVector<LspRange> out;
  out.reserve(regionsArr.size());
  for (const QJsonValue& rv : regionsArr) {
    if (!rv.isObject()) continue;
    const QJsonObject ro = rv.toObject();
    const QJsonObject sObj = ro.value(QStringLiteral("start")).toObject();
    const QJsonObject eObj = ro.value(QStringLiteral("end")).toObject();
    LspRange r;
    r.start.line = sObj.value(QStringLiteral("line")).toInt(-1);
    r.start.character = (std::max)(0, sObj.value(QStringLiteral("character")).toInt(0));
    r.end.line = eObj.value(QStringLiteral("line")).toInt(-1);
    r.end.character = (std::max)(0, eObj.value(QStringLiteral("character")).toInt(0));
    if (r.start.line >= 0 && r.end.line >= r.start.line) {
      out.push_back(r);
    }
  }
  return out;
}

std::vector<size_t> inactiveLinesFromRanges(const QVector<LspRange>& ranges,
                                            size_t maxLineCount) {
  std::vector<size_t> lines;
  for (const LspRange& r : ranges) {
    if (r.start.line < 0 || r.end.line < r.start.line) continue;
    if (r.start.line == r.end.line && r.end.character == 0 && r.start.character == 0) {
      // Empty zero-width range `[L:0, L:0)` dims zero lines; non-empty single-line `[L:0, L:k)` dims L.
      continue;
    }
    const int lastInclusive =
        (r.end.line > r.start.line && r.end.character == 0) ? (r.end.line - 1) : r.end.line;
    for (int ln = r.start.line; ln <= lastInclusive; ++ln) {
      const auto zln = static_cast<size_t>(ln);
      if (zln < maxLineCount) {
        lines.push_back(zln);
      }
    }
  }
  std::sort(lines.begin(), lines.end());
  lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
  return lines;
}

std::vector<size_t> scanLocalIfZeroInactiveLines(std::string_view sourceUtf8) {
  struct Frame {
    bool parentInactive = false;
    bool branchInactive = false;
    bool takenPriorBranch = false;
    bool isExplicitIfZero = false;
  };
  std::vector<Frame> stack;
  std::vector<size_t> inactiveLines;

  auto trim = [](std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
      sv.remove_suffix(1);
    }
    return sv;
  };

  auto stripTrailingComment = [&](std::string_view sv) noexcept {
    const size_t sl = sv.find("//");
    if (sl != std::string_view::npos) sv = sv.substr(0, sl);
    const size_t bl = sv.find("/*");
    if (bl != std::string_view::npos) sv = sv.substr(0, bl);
    return trim(sv);
  };

  auto isLiteralZeroOrFalse = [&](std::string_view expr) noexcept {
    expr = stripTrailingComment(expr);
    while (expr.size() >= 2 && expr.front() == '(' && expr.back() == ')') {
      expr = trim(expr.substr(1, expr.size() - 2));
    }
    return expr == "0" || expr == "0u" || expr == "0U" || expr == "0L" || expr == "0LL" ||
           expr == "false";
  };

  auto isLiteralNonZeroTrue = [&](std::string_view expr) noexcept {
    expr = stripTrailingComment(expr);
    while (expr.size() >= 2 && expr.front() == '(' && expr.back() == ')') {
      expr = trim(expr.substr(1, expr.size() - 2));
    }
    return expr == "1" || expr == "true";
  };

  size_t lineIdx = 0;
  size_t pos = 0;
  while (pos <= sourceUtf8.size()) {
    const size_t nl = sourceUtf8.find('\n', pos);
    const std::string_view rawLine =
        (nl == std::string_view::npos) ? sourceUtf8.substr(pos) : sourceUtf8.substr(pos, nl - pos);
    const std::string_view t = trim(rawLine);

    const bool currentlyInactive = !stack.empty() && (stack.back().parentInactive || stack.back().branchInactive);

    if (!t.empty() && t.front() == '#') {
      std::string_view rest = trim(t.substr(1));
      size_t kwEnd = 0;
      while (kwEnd < rest.size() && std::isalpha(static_cast<unsigned char>(rest[kwEnd])) != 0) {
        ++kwEnd;
      }
      const std::string_view dir = rest.substr(0, kwEnd);
      const std::string_view arg = trim(rest.substr(kwEnd));

      if (dir == "if") {
        const bool zero = isLiteralZeroOrFalse(arg);
        const bool one = isLiteralNonZeroTrue(arg);
        Frame f;
        f.parentInactive = currentlyInactive;
        f.isExplicitIfZero = zero || one;
        f.branchInactive = currentlyInactive || zero;
        f.takenPriorBranch = !zero && one;
        if (f.parentInactive) inactiveLines.push_back(lineIdx);
        stack.push_back(f);
      } else if (dir == "ifdef" || dir == "ifndef") {
        Frame f;
        f.parentInactive = currentlyInactive;
        f.branchInactive = currentlyInactive;
        f.isExplicitIfZero = false;
        if (f.parentInactive) inactiveLines.push_back(lineIdx);
        stack.push_back(f);
      } else if (dir == "else") {
        if (!stack.empty()) {
          Frame& top = stack.back();
          if (top.parentInactive) {
            inactiveLines.push_back(lineIdx);
            top.branchInactive = true;
          } else if (top.isExplicitIfZero) {
            top.branchInactive = top.takenPriorBranch;
          }
        }
      } else if (dir == "elif") {
        if (!stack.empty()) {
          Frame& top = stack.back();
          if (top.parentInactive) {
            inactiveLines.push_back(lineIdx);
            top.branchInactive = true;
          } else if (top.isExplicitIfZero) {
            if (top.takenPriorBranch || isLiteralZeroOrFalse(arg)) {
              top.branchInactive = true;
            } else if (isLiteralNonZeroTrue(arg)) {
              top.branchInactive = false;
              top.takenPriorBranch = true;
            } else {
              top.branchInactive = false;
              top.isExplicitIfZero = false;
            }
          }
        }
      } else if (dir == "endif") {
        if (!stack.empty()) {
          if (stack.back().parentInactive) inactiveLines.push_back(lineIdx);
          stack.pop_back();
        }
      } else if (currentlyInactive) {
        inactiveLines.push_back(lineIdx);
      }
    } else if (currentlyInactive) {
      inactiveLines.push_back(lineIdx);
    }

    if (nl == std::string_view::npos) break;
    pos = nl + 1;
    ++lineIdx;
  }
  return inactiveLines;
}

}  // namespace lsp_semantic_tokens

}  // namespace gridlock::core
