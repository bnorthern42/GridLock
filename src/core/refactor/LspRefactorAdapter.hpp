/**
 * @file LspRefactorAdapter.hpp
 * @brief Async LSP 3.17 refactoring adapter translating negotiated capabilities, UTF-8/UTF-16
 *        positions, and multi-file WorkspaceEdits into versioned RefactorPlan instances.
 */

#pragma once

#include "../lsp/WorkspaceEditApplier.hpp"
#include "ILanguageRefactorProvider.hpp"
#include "RefactorAction.hpp"
#include "RefactorTypes.hpp"
#include "RefactorValidator.hpp"

#include <QByteArrayView>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>
#include <QVector>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <stop_token>
#include <vector>

namespace gridlock::core {
class ClangdLspClient;
class FortlsLspClient;
class PolyglotLspClient;
}  // namespace gridlock::core

namespace gridlock::core::refactor {

/** @brief Negotiated LSP 3.17 character offset encoding (`positionEncoding`). */
enum class LspPositionEncoding : std::uint8_t {
  Utf16,
  Utf8,
};

/** @brief Capability-gated LSP refactoring operation categories. */
enum class LspRefactorOperation : std::uint8_t {
  Rename,
  RangeFormatting,
  CodeAction,
};

/** @brief Subset of negotiated LSP 3.17 server capabilities relevant to refactoring. */
struct LspServerCapabilities {
  bool initialized = false;
  LspPositionEncoding positionEncoding = LspPositionEncoding::Utf16;
  bool renameProvider = false;
  bool prepareRenameProvider = false;
  bool documentRangeFormattingProvider = false;
  bool codeActionProvider = false;
  bool codeActionResolveProvider = false;

  [[nodiscard]] static LspServerCapabilities fromInitializeCapabilities(
      const QJsonObject& capabilities,
      bool isInitialized = true);

  [[nodiscard]] static LspServerCapabilities fromClangdClient(const ClangdLspClient* client);
  [[nodiscard]] static LspServerCapabilities fromFortlsClient(const FortlsLspClient* client);
  [[nodiscard]] static LspServerCapabilities fromPolyglotClient(const PolyglotLspClient* client,
                                                                const QString& filePath);

  bool operator==(const LspServerCapabilities&) const noexcept = default;
};

/**
 * @class LspRefactorAdapter
 * @brief Thin, non-blocking adapter bridging async LSP 3.17 JSON-RPC responses into
 *        version-checked RefactorPlan values without duplicating protocol framing.
 */
class LspRefactorAdapter final : public QObject {
  Q_OBJECT

 public:
  using CompletionCallback = std::function<void(std::uint64_t requestId, PlanResult)>;
  using DispatchCallback = std::function<void(std::uint64_t requestId, const QJsonObject& request)>;
  using CancelCallback = std::function<void(std::uint64_t requestId)>;
  using LiveRevisionLookup = std::function<std::optional<DocumentRevision>(const DocumentId&)>;

  explicit LspRefactorAdapter(QObject* parent = nullptr);
  ~LspRefactorAdapter() override = default;

  /** @brief Attaches or detaches the backend capability snapshot. */
  void setBackendAttached(bool attached) noexcept { m_backendAttached = attached; }
  [[nodiscard]] bool isBackendAttached() const noexcept { return m_backendAttached; }

  void setServerCapabilities(const LspServerCapabilities& capabilities) noexcept {
    m_capabilities = capabilities;
  }
  [[nodiscard]] const LspServerCapabilities& serverCapabilities() const noexcept {
    return m_capabilities;
  }

  /** @brief Synchronizes attached state and capabilities from a live ClangdLspClient. */
  void syncFromClangdClient(const ClangdLspClient* client);

  /** @brief Synchronizes attached state and capabilities from a live FortlsLspClient. */
  void syncFromFortlsClient(const FortlsLspClient* client);

  /** @brief Synchronizes attached state and capabilities from a live PolyglotLspClient for @p filePath. */
  void syncFromPolyglotClient(const PolyglotLspClient* client, const QString& filePath);

  /** @brief Convenience accessor returning the negotiated server capabilities snapshot. */
  [[nodiscard]] const LspServerCapabilities& capabilities() const noexcept { return m_capabilities; }

  /** @brief Registers async transport dispatch and optional `$/cancelRequest` hook. */
  void setTransport(DispatchCallback dispatchFn, CancelCallback cancelFn = {});

  /** @brief Registers snapshot lookup for translating multi-file edits into byte ranges. */
  void setSnapshotLookup(RefactorValidator::SnapshotLookup lookup);

  /** @brief Registers live revision lookup used to detect stale responses before delivery. */
  void setLiveRevisionLookup(LiveRevisionLookup lookup);

  /**
   * @brief Evaluates capability-gated availability for @p op against @p ctx.
   *        Returns MissingBackend when unattached/uninitialized, Unsupported when the server
   *        lacks the required provider capability, ReadOnly when read-only, or InvalidSelection.
   */
  [[nodiscard]] Availability checkAvailability(LspRefactorOperation op,
                                               const RefactorContext& ctx) const;

  /** @brief Converts an LSP 0-based (line, character) position to a UTF-8 ByteOffset. */
  [[nodiscard]] static std::expected<ByteOffset, RefactorError> lspPositionToByteOffset(
      QByteArrayView utf8Bytes,
      const LspPosition& pos,
      LspPositionEncoding encoding = LspPositionEncoding::Utf16);

  /** @brief Converts an LSP half-open range to a validated UTF-8 ByteRange. */
  [[nodiscard]] static std::expected<ByteRange, RefactorError> lspRangeToByteRange(
      QByteArrayView utf8Bytes,
      const LspRange& range,
      LspPositionEncoding encoding = LspPositionEncoding::Utf16);

  /** @brief Converts a UTF-8 ByteOffset into an LSP 0-based (line, character) position. */
  [[nodiscard]] static std::expected<LspPosition, RefactorError> byteOffsetToLspPosition(
      QByteArrayView utf8Bytes,
      ByteOffset offset,
      LspPositionEncoding encoding = LspPositionEncoding::Utf16);

  /** @brief Converts a UTF-8 ByteRange into an LSP 0-based LspRange. */
  [[nodiscard]] static std::expected<LspRange, RefactorError> byteRangeToLspRange(
      QByteArrayView utf8Bytes,
      const ByteRange& range,
      LspPositionEncoding encoding = LspPositionEncoding::Utf16);

  /**
   * @brief Translates an LSP 3.17 WorkspaceEdit JSON object (`documentChanges` and `changes`)
   *        into a validated multi-document RefactorPlan without truncating affected files.
   */
  [[nodiscard]] static PlanResult translateWorkspaceEdit(
      const QJsonObject& workspaceEditJson,
      LspPositionEncoding encoding,
      const RefactorValidator::SnapshotLookup& snapshotLookup,
      const QString& title = QStringLiteral("LSP Refactoring"),
      const QString& description = {});

  /**
   * @brief Translates an LSP `TextEdit[]` JSON array (e.g., `textDocument/rangeFormatting`)
   *        into a validated single-document RefactorPlan.
   */
  [[nodiscard]] static PlanResult translateTextEdits(
      const QJsonArray& textEditsJson,
      const DocumentSnapshot& snapshot,
      LspPositionEncoding encoding,
      const QString& title = QStringLiteral("Format Range"),
      const QString& description = {});

  /**
   * @brief Merges live LSP code actions with offline provider AST descriptors, keeping `[LSP]`
   *        authoritative for overlapping intents resolved via `provider->canonicalActionIntent()`
   *        while retaining unique AST actions tagged `[AST]` with `commandId = desc.id`.
   */
  [[nodiscard]] static QVector<LspCodeActionItem> mergeProviderActions(
      const QVector<LspCodeActionItem>& lspActions,
      const std::vector<ActionDescriptor>& astActions,
      const ILanguageRefactorProvider* provider = nullptr);

  /**
   * @brief Dispatches an asynchronous `textDocument/rename` request without blocking.
   */
  [[nodiscard]] std::expected<std::uint64_t, RefactorError> requestRenameAsync(
      const RefactorContext& ctx,
      const RenameArgs& args,
      CompletionCallback onComplete,
      std::stop_token stop = {});

  /**
   * @brief Dispatches an asynchronous `textDocument/rangeFormatting` request without blocking.
   */
  [[nodiscard]] std::expected<std::uint64_t, RefactorError> requestRangeFormattingAsync(
      const RefactorContext& ctx,
      int tabSize,
      bool insertSpaces,
      CompletionCallback onComplete,
      std::stop_token stop = {});

  /**
   * @brief Dispatches a generic capability-gated async LSP refactoring request returning a
   *        WorkspaceEdit (for example `textDocument/codeAction` edit application).
   */
  [[nodiscard]] std::expected<std::uint64_t, RefactorError> requestWorkspaceEditAsync(
      LspRefactorOperation op,
      const RefactorContext& ctx,
      const QString& method,
      const QJsonObject& params,
      const QString& title,
      CompletionCallback onComplete,
      std::stop_token stop = {});

  /**
   * @brief Delivers an asynchronous JSON-RPC response payload for @p requestId.
   *        Verifies request generation, cancellation state, and live DocumentRevisions before
   *        translating and validating the plan.
   */
  void handleAsyncResponse(std::uint64_t requestId, const QJsonObject& jsonRpcResponse);

  /** @brief Cancels a single in-flight request and discards any late response. */
  bool cancelRequest(std::uint64_t requestId);

  /** @brief Bumps generation and cancels all in-flight requests so stale replies are discarded. */
  void invalidateGeneration();

  [[nodiscard]] std::uint64_t generation() const noexcept { return m_generation; }
  [[nodiscard]] qsizetype pendingRequestCount() const noexcept { return m_pending.size(); }

 signals:
  void planCompleted(quint64 requestId, bool ok, const QString& errorMessage);

 private:
  struct PendingRequest {
    std::uint64_t requestId = 0;
    std::uint64_t generation = 0;
    LspRefactorOperation operation = LspRefactorOperation::Rename;
    bool expectsTextEditArray = false;
    QString title;
    DocumentSnapshot primarySnapshot;
    LspPositionEncoding encoding = LspPositionEncoding::Utf16;
    std::stop_token stop;
    CompletionCallback callback;
  };

  void completeRequest(std::uint64_t requestId, CompletionCallback callback, PlanResult result);

  bool m_backendAttached = false;
  LspServerCapabilities m_capabilities;
  std::uint64_t m_generation = 1;
  std::uint64_t m_nextRequestId = 1;
  DispatchCallback m_dispatchFn;
  CancelCallback m_cancelFn;
  RefactorValidator::SnapshotLookup m_snapshotLookup;
  LiveRevisionLookup m_liveRevisionLookup;
  QHash<std::uint64_t, PendingRequest> m_pending;
};

}  // namespace gridlock::core::refactor
