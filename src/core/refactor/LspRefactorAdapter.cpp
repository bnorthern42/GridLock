/**
 * @file LspRefactorAdapter.cpp
 * @brief Implementation of LspRefactorAdapter capability gating, UTF-8/UTF-16 position mapping,
 *        multi-file WorkspaceEdit translation, and stale-revision async response filtering.
 */

#include "LspRefactorAdapter.hpp"

#include "../lsp/ClangdLspClient.hpp"
#include "../lsp/FortlsLspClient.hpp"
#include "../lsp/PolyglotLspClient.hpp"

#include <QDir>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace gridlock::core::refactor {

namespace {

bool isProviderEnabled(const QJsonValue& val) noexcept {
  if (val.isBool()) return val.toBool(false);
  return val.isObject();
}

QString defaultCanonicalIntent(QStringView idOrTitle) {
  QString out;
  out.reserve(idOrTitle.size());
  for (const QChar ch : idOrTitle) {
    if (ch.isLetterOrNumber()) {
      out.append(ch.toLower());
    }
  }
  return out;
}

QString capabilityNameForOperation(LspRefactorOperation op) {
  switch (op) {
    case LspRefactorOperation::Rename:
      return QStringLiteral("renameProvider");
    case LspRefactorOperation::RangeFormatting:
      return QStringLiteral("documentRangeFormattingProvider");
    case LspRefactorOperation::CodeAction:
      return QStringLiteral("codeActionProvider");
  }
  return QStringLiteral("unknownProvider");
}

struct LineBounds {
  std::uint64_t start = 0;
  std::uint64_t contentEnd = 0;
};

/**
 * @brief Finds the [start, contentEnd) byte bounds of 0-based @p targetLine in @p utf8Bytes.
 *        Supports targeting the trailing virtual empty line after a final '\n'.
 */
std::optional<LineBounds> findLineBounds(QByteArrayView utf8Bytes, int targetLine) noexcept {
  if (targetLine < 0) return std::nullopt;
  const auto total = static_cast<std::uint64_t>(utf8Bytes.size());
  int currentLine = 0;
  std::uint64_t lineStart = 0;

  for (std::uint64_t i = 0; i < total; ++i) {
    if (currentLine == targetLine) {
      std::uint64_t end = i;
      while (end < total && utf8Bytes.at(static_cast<qsizetype>(end)) != '\n') {
        ++end;
      }
      if (end > lineStart && utf8Bytes.at(static_cast<qsizetype>(end - 1)) == '\r') {
        --end;
      }
      return LineBounds{lineStart, end};
    }
    if (utf8Bytes.at(static_cast<qsizetype>(i)) == '\n') {
      ++currentLine;
      lineStart = i + 1;
    }
  }

  // Handles either line 0 of an empty buffer or the virtual line immediately after a trailing '\n'.
  if (currentLine == targetLine) {
    return LineBounds{lineStart, total};
  }
  return std::nullopt;
}

std::optional<std::pair<std::uint64_t, int>> decodeUtf8CodePointStep(QByteArrayView utf8Bytes,
                                                                     std::uint64_t offset,
                                                                     std::uint64_t limit) noexcept {
  if (offset >= limit) return std::nullopt;
  const auto lead = static_cast<unsigned char>(utf8Bytes.at(static_cast<qsizetype>(offset)));
  if (lead < 0x80u) {
    return std::pair<std::uint64_t, int>{1u, 1};
  }
  if ((lead & 0xE0u) == 0xC0u) {
    if (offset + 2u > limit) return std::nullopt;
    return std::pair<std::uint64_t, int>{2u, 1};
  }
  if ((lead & 0xF0u) == 0xE0u) {
    if (offset + 3u > limit) return std::nullopt;
    return std::pair<std::uint64_t, int>{3u, 1};
  }
  if ((lead & 0xF8u) == 0xF0u) {
    if (offset + 4u > limit) return std::nullopt;
    return std::pair<std::uint64_t, int>{4u, 2};
  }
  return std::nullopt;
}

void appendResourceOperationsFromDocumentChanges(const QJsonObject& workspaceEditJson,
                                                 std::vector<FileOperation>& outOps) {
  const QJsonValue dcVal = workspaceEditJson.value(QStringLiteral("documentChanges"));
  if (!dcVal.isArray()) return;
  for (const QJsonValue& itemVal : dcVal.toArray()) {
    if (!itemVal.isObject()) continue;
    const QJsonObject item = itemVal.toObject();
    const QString kind = item.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("create")) {
      FileOperation op;
      op.kind = FileOperationKind::Create;
      op.path = lsp_code_action::normalizeUriOrPath(item.value(QStringLiteral("uri")).toString());
      op.overwrite =
          item.value(QStringLiteral("options")).toObject().value(QStringLiteral("overwrite")).toBool(false);
      if (!op.path.isEmpty()) outOps.push_back(std::move(op));
    } else if (kind == QLatin1String("rename")) {
      FileOperation op;
      op.kind = FileOperationKind::Rename;
      op.path = lsp_code_action::normalizeUriOrPath(item.value(QStringLiteral("oldUri")).toString());
      op.newPath =
          lsp_code_action::normalizeUriOrPath(item.value(QStringLiteral("newUri")).toString());
      op.overwrite =
          item.value(QStringLiteral("options")).toObject().value(QStringLiteral("overwrite")).toBool(false);
      if (!op.path.isEmpty() && !op.newPath.isEmpty()) outOps.push_back(std::move(op));
    } else if (kind == QLatin1String("delete")) {
      FileOperation op;
      op.kind = FileOperationKind::Delete;
      op.path = lsp_code_action::normalizeUriOrPath(item.value(QStringLiteral("uri")).toString());
      if (!op.path.isEmpty()) outOps.push_back(std::move(op));
    }
  }
}

}  // namespace

LspServerCapabilities LspServerCapabilities::fromInitializeCapabilities(
    const QJsonObject& capabilities,
    bool isInitialized) {
  LspServerCapabilities out;
  out.initialized = isInitialized;

  const QString enc = capabilities.value(QStringLiteral("positionEncoding")).toString().trimmed().toLower();
  if (enc == QLatin1String("utf-8")) {
    out.positionEncoding = LspPositionEncoding::Utf8;
  } else {
    out.positionEncoding = LspPositionEncoding::Utf16;
  }

  const QJsonValue renameVal = capabilities.value(QStringLiteral("renameProvider"));
  out.renameProvider = isProviderEnabled(renameVal);
  if (renameVal.isObject()) {
    out.prepareRenameProvider =
        renameVal.toObject().value(QStringLiteral("prepareProvider")).toBool(false);
  }

  out.documentRangeFormattingProvider =
      isProviderEnabled(capabilities.value(QStringLiteral("documentRangeFormattingProvider")));

  const QJsonValue caVal = capabilities.value(QStringLiteral("codeActionProvider"));
  out.codeActionProvider = isProviderEnabled(caVal);
  if (caVal.isObject()) {
    out.codeActionResolveProvider =
        caVal.toObject().value(QStringLiteral("resolveProvider")).toBool(false);
  }

  return out;
}

LspServerCapabilities LspServerCapabilities::fromClangdClient(const ClangdLspClient* client) {
  if (!client || !client->isInitialized()) {
    return LspServerCapabilities{};
  }
  return fromInitializeCapabilities(client->serverCapabilities(), true);
}

LspServerCapabilities LspServerCapabilities::fromFortlsClient(const FortlsLspClient* client) {
  if (!client || !client->isInitialized()) {
    return LspServerCapabilities{};
  }
  return fromInitializeCapabilities(client->serverCapabilities(), true);
}

LspServerCapabilities LspServerCapabilities::fromPolyglotClient(const PolyglotLspClient* client,
                                                                const QString& filePath) {
  if (!client) return LspServerCapabilities{};
  const PolyglotLspKind kind = PolyglotLspClient::serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None || !client->isInitialized(kind)) {
    return LspServerCapabilities{};
  }
  return fromInitializeCapabilities(client->serverCapabilities(kind), true);
}

LspRefactorAdapter::LspRefactorAdapter(QObject* parent) : QObject(parent) {}

void LspRefactorAdapter::syncFromClangdClient(const ClangdLspClient* client) {
  m_backendAttached = (client != nullptr && client->isRunning());
  m_capabilities = LspServerCapabilities::fromClangdClient(client);
}

void LspRefactorAdapter::syncFromFortlsClient(const FortlsLspClient* client) {
  m_backendAttached = (client != nullptr && client->isInitialized());
  m_capabilities = LspServerCapabilities::fromFortlsClient(client);
}

void LspRefactorAdapter::syncFromPolyglotClient(const PolyglotLspClient* client,
                                                const QString& filePath) {
  const PolyglotLspKind kind = PolyglotLspClient::serverKindForFile(filePath);
  m_backendAttached = (client != nullptr && kind != PolyglotLspKind::None &&
                       client->isInitialized(kind));
  m_capabilities = LspServerCapabilities::fromPolyglotClient(client, filePath);
}

void LspRefactorAdapter::setTransport(DispatchCallback dispatchFn, CancelCallback cancelFn) {
  m_dispatchFn = std::move(dispatchFn);
  m_cancelFn = std::move(cancelFn);
}

void LspRefactorAdapter::setSnapshotLookup(RefactorValidator::SnapshotLookup lookup) {
  m_snapshotLookup = std::move(lookup);
}

void LspRefactorAdapter::setLiveRevisionLookup(LiveRevisionLookup lookup) {
  m_liveRevisionLookup = std::move(lookup);
}

Availability LspRefactorAdapter::checkAvailability(LspRefactorOperation op,
                                                   const RefactorContext& ctx) const {
  if (ctx.readOnly) {
    return Availability{AvailabilityState::ReadOnly,
                        QStringLiteral("Document is read-only; LSP refactoring is unavailable.")};
  }
  if (!m_backendAttached || !m_capabilities.initialized) {
    return Availability{
        AvailabilityState::MissingBackend,
        QStringLiteral("No initialized language server backend is attached for this document.")};
  }

  bool supported = false;
  switch (op) {
    case LspRefactorOperation::Rename:
      supported = m_capabilities.renameProvider;
      break;
    case LspRefactorOperation::RangeFormatting:
      supported = m_capabilities.documentRangeFormattingProvider;
      break;
    case LspRefactorOperation::CodeAction:
      supported = m_capabilities.codeActionProvider;
      break;
  }
  if (!supported) {
    return Availability{
        AvailabilityState::Unsupported,
        QStringLiteral("Attached language server does not advertise '%1'.")
            .arg(capabilityNameForOperation(op))};
  }

  const std::uint64_t totalBytes = ctx.document.byteSize();
  if (!ctx.selection.isOrdered() || ctx.selection.end.value > totalBytes ||
      !ctx.document.isCharBoundary(ctx.selection.begin.value) ||
      !ctx.document.isCharBoundary(ctx.selection.end.value)) {
    return Availability{AvailabilityState::InvalidSelection,
                        QStringLiteral("Selection does not lie on valid UTF-8 byte boundaries.")};
  }

  return Availability{AvailabilityState::Available, {}};
}

std::expected<ByteOffset, RefactorError> LspRefactorAdapter::lspPositionToByteOffset(
    QByteArrayView utf8Bytes,
    const LspPosition& pos,
    LspPositionEncoding encoding) {
  if (pos.line < 0 || pos.character < 0) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidEdits,
        QStringLiteral("LSP position has negative line (%1) or character (%2).")
            .arg(pos.line)
            .arg(pos.character)});
  }

  const std::optional<LineBounds> bounds = findLineBounds(utf8Bytes, pos.line);
  if (!bounds.has_value()) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidEdits,
        QStringLiteral("LSP line %1 exceeds document line count.").arg(pos.line)});
  }

  const std::uint64_t lineStart = bounds->start;
  const std::uint64_t lineEnd = bounds->contentEnd;
  const auto targetUnits = static_cast<std::uint64_t>(pos.character);

  if (encoding == LspPositionEncoding::Utf8) {
    const std::uint64_t clamped = std::min(lineStart + targetUnits, lineEnd);
    if (!RefactorValidator::isValidUtf8Boundary(utf8Bytes, clamped)) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("LSP UTF-8 position (%1:%2) lands inside a multi-byte UTF-8 sequence.")
              .arg(pos.line)
              .arg(pos.character)});
    }
    return ByteOffset{clamped};
  }

  // UTF-16 code-unit walk (LSP 3.17 default).
  std::uint64_t cursor = lineStart;
  std::uint64_t unitsConsumed = 0;
  while (cursor < lineEnd && unitsConsumed < targetUnits) {
    const auto step = decodeUtf8CodePointStep(utf8Bytes, cursor, lineEnd);
    if (!step.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("Invalid UTF-8 byte sequence encountered at offset %1.").arg(cursor)});
    }
    const auto [byteLen, utf16Units] = *step;
    if (unitsConsumed + static_cast<std::uint64_t>(utf16Units) > targetUnits) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("LSP UTF-16 position (%1:%2) splits a UTF-16 surrogate pair.")
              .arg(pos.line)
              .arg(pos.character)});
    }
    cursor += byteLen;
    unitsConsumed += static_cast<std::uint64_t>(utf16Units);
  }
  return ByteOffset{cursor};
}

std::expected<ByteRange, RefactorError> LspRefactorAdapter::lspRangeToByteRange(
    QByteArrayView utf8Bytes,
    const LspRange& range,
    LspPositionEncoding encoding) {
  const auto begin = lspPositionToByteOffset(utf8Bytes, range.start, encoding);
  if (!begin.has_value()) return std::unexpected(begin.error());
  const auto end = lspPositionToByteOffset(utf8Bytes, range.end, encoding);
  if (!end.has_value()) return std::unexpected(end.error());
  if (end->value < begin->value) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidEdits,
        QStringLiteral("LSP range end (%1) precedes start (%2).")
            .arg(end->value)
            .arg(begin->value)});
  }
  return ByteRange{*begin, *end};
}

std::expected<LspPosition, RefactorError> LspRefactorAdapter::byteOffsetToLspPosition(
    QByteArrayView utf8Bytes,
    ByteOffset offset,
    LspPositionEncoding encoding) {
  const auto total = static_cast<std::uint64_t>(utf8Bytes.size());
  if (offset.value > total || !RefactorValidator::isValidUtf8Boundary(utf8Bytes, offset.value)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidSelection,
        QStringLiteral("ByteOffset %1 is out of bounds or not a UTF-8 boundary.").arg(offset.value)});
  }

  int line = 0;
  std::uint64_t lineStart = 0;
  for (std::uint64_t i = 0; i < offset.value; ++i) {
    if (utf8Bytes.at(static_cast<qsizetype>(i)) == '\n') {
      ++line;
      lineStart = i + 1;
    }
  }

  if (encoding == LspPositionEncoding::Utf8) {
    return LspPosition{line, static_cast<int>(offset.value - lineStart)};
  }

  int utf16Col = 0;
  std::uint64_t cursor = lineStart;
  while (cursor < offset.value) {
    const auto step = decodeUtf8CodePointStep(utf8Bytes, cursor, offset.value);
    if (!step.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidSelection,
          QStringLiteral("Invalid UTF-8 byte sequence encountered while converting offset %1.")
              .arg(offset.value)});
    }
    cursor += step->first;
    utf16Col += step->second;
  }
  return LspPosition{line, utf16Col};
}

std::expected<LspRange, RefactorError> LspRefactorAdapter::byteRangeToLspRange(
    QByteArrayView utf8Bytes,
    const ByteRange& range,
    LspPositionEncoding encoding) {
  if (!range.isOrdered()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidSelection,
                                         QStringLiteral("ByteRange end precedes begin.")});
  }
  const auto start = byteOffsetToLspPosition(utf8Bytes, range.begin, encoding);
  if (!start.has_value()) return std::unexpected(start.error());
  const auto end = byteOffsetToLspPosition(utf8Bytes, range.end, encoding);
  if (!end.has_value()) return std::unexpected(end.error());
  return LspRange{*start, *end};
}

PlanResult LspRefactorAdapter::translateWorkspaceEdit(
    const QJsonObject& workspaceEditJson,
    LspPositionEncoding encoding,
    const RefactorValidator::SnapshotLookup& snapshotLookup,
    const QString& title,
    const QString& description) {
  if (!snapshotLookup) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::BackendUnavailable,
        QStringLiteral("Snapshot lookup is required to translate LSP WorkspaceEdit.")});
  }

  const LspWorkspaceEdit parsed = LspWorkspaceEdit::fromJson(workspaceEditJson);
  RefactorPlan plan;
  plan.title = title;
  plan.description = description;
  plan.requiresPreview = true;
  appendResourceOperationsFromDocumentChanges(workspaceEditJson, plan.fileOperations);

  // Merge edits per canonical document path while preserving first-seen deterministic order.
  QHash<QString, std::size_t> docIndexByPath;
  for (const LspTextDocumentEdit& lspDocEdit : parsed.documentEdits) {
    const QString cleanPath = QDir::cleanPath(lspDocEdit.filePath);
    const DocumentId docId = DocumentId::fromPath(cleanPath);
    if (!docId.isValid()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::InvalidEdits,
          QStringLiteral("LSP WorkspaceEdit contains an empty or invalid document URI.")});
    }

    const std::optional<DocumentSnapshot> snapOpt = snapshotLookup(docId);
    if (!snapOpt.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("No document snapshot available for '%1'.").arg(cleanPath)});
    }
    const DocumentSnapshot& snap = *snapOpt;

    if (lspDocEdit.expectedVersion.has_value() && snap.revision.hasVersion &&
        static_cast<std::uint64_t>(*lspDocEdit.expectedVersion) != snap.revision.version) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("LSP TextDocumentEdit expected version %1 for '%2', but snapshot is at "
                         "version %3.")
              .arg(*lspDocEdit.expectedVersion)
              .arg(cleanPath)
              .arg(snap.revision.version)});
    }

    const QByteArray utf8 = snap.materializeUtf8();
    const QByteArrayView view(utf8.constData(), utf8.size());

    std::size_t targetIdx = 0;
    if (auto it = docIndexByPath.constFind(cleanPath); it != docIndexByPath.constEnd()) {
      targetIdx = it.value();
    } else {
      targetIdx = plan.documents.size();
      docIndexByPath.insert(cleanPath, targetIdx);
      plan.documents.push_back(DocumentEdit{
          .document = snap.id,
          .expectedRevision = snap.revision,
          .edits = {},
      });
    }

    DocumentEdit& outDoc = plan.documents[targetIdx];
    outDoc.edits.reserve(outDoc.edits.size() + static_cast<std::size_t>(lspDocEdit.edits.size()));
    for (const LspTextEdit& te : lspDocEdit.edits) {
      const auto byteRange = lspRangeToByteRange(view, te.range, encoding);
      if (!byteRange.has_value()) {
        return std::unexpected(byteRange.error());
      }
      outDoc.edits.push_back(TextEdit{
          .range = *byteRange,
          .replacementUtf8 = te.newText.toUtf8(),
      });
    }
  }

  // Sort edits deterministically per document and run full preflight validation.
  for (DocumentEdit& docEdit : plan.documents) {
    const auto snapOpt = snapshotLookup(docEdit.document);
    if (!snapOpt.has_value()) {
      return std::unexpected(RefactorError{
          RefactorErrorCode::StaleSnapshot,
          QStringLiteral("Document snapshot vanished during validation.")});
    }
    auto sorted = RefactorValidator::validateDocumentEdit(docEdit, *snapOpt);
    if (!sorted.has_value()) {
      return std::unexpected(std::move(sorted.error()));
    }
    docEdit.edits = std::move(*sorted);
  }

  if (plan.description.isEmpty()) {
    plan.description = QStringLiteral("LSP workspace edit across %1 document(s).")
                           .arg(plan.documents.size());
  }
  return plan;
}

PlanResult LspRefactorAdapter::translateTextEdits(const QJsonArray& textEditsJson,
                                                  const DocumentSnapshot& snapshot,
                                                  LspPositionEncoding encoding,
                                                  const QString& title,
                                                  const QString& description) {
  const QByteArray utf8 = snapshot.materializeUtf8();
  const QByteArrayView view(utf8.constData(), utf8.size());

  DocumentEdit docEdit;
  docEdit.document = snapshot.id;
  docEdit.expectedRevision = snapshot.revision;
  docEdit.edits.reserve(static_cast<std::size_t>(textEditsJson.size()));

  for (const QJsonValue& val : textEditsJson) {
    if (!val.isObject()) continue;
    const LspTextEdit te = LspTextEdit::fromJson(val.toObject());
    const auto byteRange = lspRangeToByteRange(view, te.range, encoding);
    if (!byteRange.has_value()) {
      return std::unexpected(byteRange.error());
    }
    docEdit.edits.push_back(TextEdit{
        .range = *byteRange,
        .replacementUtf8 = te.newText.toUtf8(),
    });
  }

  auto validated = RefactorValidator::validateDocumentEdit(docEdit, snapshot);
  if (!validated.has_value()) {
    return std::unexpected(std::move(validated.error()));
  }
  docEdit.edits = std::move(*validated);

  RefactorPlan plan;
  plan.title = title;
  plan.description = description.isEmpty()
                         ? QStringLiteral("LSP edits (%1 replacement(s)).").arg(docEdit.edits.size())
                         : description;
  plan.requiresPreview = false;
  plan.documents.push_back(std::move(docEdit));
  return plan;
}

QVector<LspCodeActionItem> LspRefactorAdapter::mergeProviderActions(
    const QVector<LspCodeActionItem>& lspActions,
    const std::vector<ActionDescriptor>& astActions,
    const ILanguageRefactorProvider* provider) {
  auto resolveIntent = [provider](QStringView text, QStringView kind = {}) -> QString {
    if (provider != nullptr) {
      return provider->canonicalActionIntent(text, kind);
    }
    return defaultCanonicalIntent(text);
  };

  QVector<LspCodeActionItem> out;
  out.reserve(lspActions.size() + static_cast<qsizetype>(astActions.size()));
  QSet<QString> claimedIntents;
  QSet<QString> seenLspTitles;

  for (const auto& item : lspActions) {
    const QString trimmed = item.title.trimmed();
    if (trimmed.isEmpty()) {
      continue;
    }
    QString rawTitle = trimmed;
    if (rawTitle.startsWith(QStringLiteral("[LSP] "))) {
      rawTitle = rawTitle.mid(6).trimmed();
    } else if (rawTitle.startsWith(QStringLiteral("[AST] "))) {
      rawTitle = rawTitle.mid(6).trimmed();
    }
    const QString titleKey = rawTitle.toLower();
    if (seenLspTitles.contains(titleKey)) {
      continue;
    }
    seenLspTitles.insert(titleKey);

    const QString intent = resolveIntent(rawTitle, item.kind);
    if (!intent.isEmpty()) {
      claimedIntents.insert(intent);
    }

    LspCodeActionItem tagged = item;
    if (!trimmed.startsWith(QStringLiteral("[LSP] ")) &&
        !trimmed.startsWith(QStringLiteral("[AST] "))) {
      tagged.title = QStringLiteral("[LSP] ") + trimmed;
    }
    out.push_back(std::move(tagged));
  }

  for (const auto& desc : astActions) {
    const QString intentById = resolveIntent(desc.id);
    const QString intentByTitle = resolveIntent(desc.title);
    if ((!intentById.isEmpty() && claimedIntents.contains(intentById)) ||
        (!intentByTitle.isEmpty() && claimedIntents.contains(intentByTitle))) {
      continue;
    }
    if (!intentById.isEmpty()) {
      claimedIntents.insert(intentById);
    }
    if (!intentByTitle.isEmpty()) {
      claimedIntents.insert(intentByTitle);
    }
    LspCodeActionItem astItem;
    astItem.title = QStringLiteral("[AST] ") + desc.title;
    astItem.kind = QStringLiteral("refactor");
    astItem.category = LspCodeActionCategory::Refactor;
    astItem.commandId = desc.id;
    out.push_back(std::move(astItem));
  }
  return out;
}

std::expected<std::uint64_t, RefactorError> LspRefactorAdapter::requestRenameAsync(
    const RefactorContext& ctx,
    const RenameArgs& args,
    CompletionCallback onComplete,
    std::stop_token stop) {
  if (args.newName.trimmed().isEmpty()) {
    return std::unexpected(RefactorError{RefactorErrorCode::InvalidArguments,
                                         QStringLiteral("Rename target name must not be empty.")});
  }

  const QByteArray utf8 = ctx.document.materializeUtf8();
  const auto lspPos = byteOffsetToLspPosition(QByteArrayView(utf8.constData(), utf8.size()),
                                              ctx.selection.begin, m_capabilities.positionEncoding);
  if (!lspPos.has_value()) {
    return std::unexpected(lspPos.error());
  }

  const QJsonObject params{
      {QStringLiteral("textDocument"),
       QJsonObject{{QStringLiteral("uri"), lsp_code_action::toFileUri(ctx.document.id.filePath)}}},
      {QStringLiteral("position"),
       QJsonObject{{QStringLiteral("line"), lspPos->line},
                   {QStringLiteral("character"), lspPos->character}}},
      {QStringLiteral("newName"), args.newName},
  };

  return requestWorkspaceEditAsync(
      LspRefactorOperation::Rename, ctx, QStringLiteral("textDocument/rename"), params,
      QStringLiteral("Rename Symbol to '%1'").arg(args.newName), std::move(onComplete), stop);
}

std::expected<std::uint64_t, RefactorError> LspRefactorAdapter::requestRangeFormattingAsync(
    const RefactorContext& ctx,
    int tabSize,
    bool insertSpaces,
    CompletionCallback onComplete,
    std::stop_token stop) {
  if (stop.stop_requested()) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("LSP request was cancelled.")});
  }
  const Availability avail = checkAvailability(LspRefactorOperation::RangeFormatting, ctx);
  if (!avail.isAvailable()) {
    return std::unexpected(RefactorError{availabilityToErrorCode(avail.state), avail.reason});
  }
  if (!m_dispatchFn) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::BackendUnavailable,
        QStringLiteral("No async LSP transport dispatcher is configured.")});
  }

  const QByteArray utf8 = ctx.document.materializeUtf8();
  const auto lspRange = byteRangeToLspRange(QByteArrayView(utf8.constData(), utf8.size()),
                                            ctx.selection, m_capabilities.positionEncoding);
  if (!lspRange.has_value()) {
    return std::unexpected(lspRange.error());
  }

  const std::uint64_t requestId = m_nextRequestId++;
  const QJsonObject request{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), static_cast<qint64>(requestId)},
      {QStringLiteral("method"), QStringLiteral("textDocument/rangeFormatting")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("textDocument"),
            QJsonObject{{QStringLiteral("uri"),
                         lsp_code_action::toFileUri(ctx.document.id.filePath)}}},
           {QStringLiteral("range"), lspRange->toJson()},
           {QStringLiteral("options"),
            QJsonObject{{QStringLiteral("tabSize"), std::max(1, tabSize)},
                        {QStringLiteral("insertSpaces"), insertSpaces}}},
       }},
  };

  m_pending.insert(requestId, PendingRequest{
                                  .requestId = requestId,
                                  .generation = m_generation,
                                  .operation = LspRefactorOperation::RangeFormatting,
                                  .expectsTextEditArray = true,
                                  .title = QStringLiteral("Format Selection"),
                                  .primarySnapshot = ctx.document,
                                  .encoding = m_capabilities.positionEncoding,
                                  .stop = stop,
                                  .callback = std::move(onComplete),
                              });
  m_dispatchFn(requestId, request);
  return requestId;
}

std::expected<std::uint64_t, RefactorError> LspRefactorAdapter::requestWorkspaceEditAsync(
    LspRefactorOperation op,
    const RefactorContext& ctx,
    const QString& method,
    const QJsonObject& params,
    const QString& title,
    CompletionCallback onComplete,
    std::stop_token stop) {
  if (stop.stop_requested()) {
    return std::unexpected(
        RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("LSP request was cancelled.")});
  }
  const Availability avail = checkAvailability(op, ctx);
  if (!avail.isAvailable()) {
    return std::unexpected(RefactorError{availabilityToErrorCode(avail.state), avail.reason});
  }
  if (!m_dispatchFn) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::BackendUnavailable,
        QStringLiteral("No async LSP transport dispatcher is configured.")});
  }

  const std::uint64_t requestId = m_nextRequestId++;
  const QJsonObject request{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), static_cast<qint64>(requestId)},
      {QStringLiteral("method"), method},
      {QStringLiteral("params"), params},
  };

  m_pending.insert(requestId, PendingRequest{
                                  .requestId = requestId,
                                  .generation = m_generation,
                                  .operation = op,
                                  .expectsTextEditArray = false,
                                  .title = title,
                                  .primarySnapshot = ctx.document,
                                  .encoding = m_capabilities.positionEncoding,
                                  .stop = stop,
                                  .callback = std::move(onComplete),
                              });
  m_dispatchFn(requestId, request);
  return requestId;
}

void LspRefactorAdapter::handleAsyncResponse(std::uint64_t requestId,
                                             const QJsonObject& jsonRpcResponse) {
  if (!m_pending.contains(requestId)) {
    return;
  }
  PendingRequest req = m_pending.take(requestId);

  if (req.generation != m_generation || req.stop.stop_requested()) {
    completeRequest(requestId, std::move(req.callback),
                    std::unexpected(RefactorError{
                        RefactorErrorCode::Cancelled,
                        QStringLiteral("LSP refactoring request was cancelled or superseded.")}));
    return;
  }

  if (jsonRpcResponse.contains(QStringLiteral("error")) &&
      jsonRpcResponse.value(QStringLiteral("error")).isObject()) {
    const QJsonObject errObj = jsonRpcResponse.value(QStringLiteral("error")).toObject();
    const int errCode = errObj.value(QStringLiteral("code")).toInt(0);
    const QString errMsg = errObj.value(QStringLiteral("message"))
                               .toString(QStringLiteral("LSP server returned an error."));
    const RefactorErrorCode mapped =
        (errCode == -32800) ? RefactorErrorCode::Cancelled : RefactorErrorCode::SemanticConflict;
    completeRequest(requestId, std::move(req.callback),
                    std::unexpected(RefactorError{mapped, errMsg}));
    return;
  }

  // Verify the primary document revision has not changed since request dispatch.
  if (m_liveRevisionLookup && req.primarySnapshot.id.isValid()) {
    const std::optional<DocumentRevision> liveRev = m_liveRevisionLookup(req.primarySnapshot.id);
    if (!liveRev.has_value() || !req.primarySnapshot.revision.matches(*liveRev)) {
      completeRequest(requestId, std::move(req.callback),
                      std::unexpected(RefactorError{
                          RefactorErrorCode::StaleSnapshot,
                          QStringLiteral("Document '%1' changed while LSP request was in flight.")
                              .arg(req.primarySnapshot.id.filePath)}));
      return;
    }
  }

  const QJsonValue resultVal = jsonRpcResponse.value(QStringLiteral("result"));
  if (resultVal.isNull() || resultVal.isUndefined()) {
    RefactorPlan emptyPlan;
    emptyPlan.title = req.title;
    emptyPlan.description = QStringLiteral("Language server produced no edits.");
    emptyPlan.requiresPreview = false;
    completeRequest(requestId, std::move(req.callback), std::move(emptyPlan));
    return;
  }

  PlanResult translated = std::unexpected(
      RefactorError{RefactorErrorCode::InternalError, QStringLiteral("Unhandled LSP result.")});

  if (req.expectsTextEditArray) {
    if (!resultVal.isArray()) {
      completeRequest(requestId, std::move(req.callback),
                      std::unexpected(RefactorError{
                          RefactorErrorCode::InvalidEdits,
                          QStringLiteral("Expected LSP TextEdit array for range formatting.")}));
      return;
    }
    translated = translateTextEdits(resultVal.toArray(), req.primarySnapshot, req.encoding,
                                    req.title);
  } else {
    if (!resultVal.isObject()) {
      completeRequest(requestId, std::move(req.callback),
                      std::unexpected(RefactorError{
                          RefactorErrorCode::InvalidEdits,
                          QStringLiteral("Expected LSP WorkspaceEdit JSON object.")}));
      return;
    }

    const auto lookup = [this, &req](const DocumentId& docId) -> std::optional<DocumentSnapshot> {
      if (req.primarySnapshot.id.isValid() && docId == req.primarySnapshot.id) {
        return req.primarySnapshot;
      }
      if (m_snapshotLookup) {
        return m_snapshotLookup(docId);
      }
      return std::nullopt;
    };
    translated = translateWorkspaceEdit(resultVal.toObject(), req.encoding, lookup, req.title);
  }

  if (!translated.has_value()) {
    completeRequest(requestId, std::move(req.callback), std::move(translated));
    return;
  }

  // Re-verify live revisions across every document affected by a multi-file WorkspaceEdit.
  if (m_liveRevisionLookup) {
    for (const DocumentEdit& docEdit : translated->documents) {
      const std::optional<DocumentRevision> liveRev = m_liveRevisionLookup(docEdit.document);
      if (!liveRev.has_value() || !docEdit.expectedRevision.matches(*liveRev)) {
        completeRequest(
            requestId, std::move(req.callback),
            std::unexpected(RefactorError{
                RefactorErrorCode::StaleSnapshot,
                QStringLiteral("Affected document '%1' changed before LSP edits could be staged.")
                    .arg(docEdit.document.filePath)}));
        return;
      }
    }
  }

  completeRequest(requestId, std::move(req.callback), std::move(translated));
}

bool LspRefactorAdapter::cancelRequest(std::uint64_t requestId) {
  if (!m_pending.contains(requestId)) return false;
  PendingRequest req = m_pending.take(requestId);
  if (m_cancelFn) {
    m_cancelFn(requestId);
  }
  completeRequest(requestId, std::move(req.callback),
                  std::unexpected(RefactorError{
                      RefactorErrorCode::Cancelled,
                      QStringLiteral("LSP refactoring request %1 was cancelled.").arg(requestId)}));
  return true;
}

void LspRefactorAdapter::invalidateGeneration() {
  ++m_generation;
  const QList<std::uint64_t> ids = m_pending.keys();
  for (std::uint64_t id : ids) {
    cancelRequest(id);
  }
}

void LspRefactorAdapter::completeRequest(std::uint64_t requestId,
                                         CompletionCallback callback,
                                         PlanResult result) {
  const bool ok = result.has_value();
  const QString errMsg = ok ? QString() : result.error().message;
  if (callback) {
    callback(requestId, std::move(result));
  }
  emit planCompleted(static_cast<quint64>(requestId), ok, errMsg);
}

}  // namespace gridlock::core::refactor
