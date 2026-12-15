/**
 * @file WorkspaceEditApplier.hpp
 * @brief LSP 3.17 `textDocument/codeAction` protocol builders/parsers and transactional
 *        `WorkspaceEdit` applier across open `BufferEngine` Piece Tables and workspace files.
 */

#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

#include "../editor/BufferEngine.hpp"

namespace gridlock::core {

struct LspDiagnostic;

/**
 * @struct LspPosition
 * @brief 0-based LSP `(line, character)` position where `character` is a UTF-16 code-unit offset.
 */
struct LspPosition {
  int line = 0;       ///< 0-based line index.
  int character = 0;  ///< 0-based UTF-16 code-unit offset within `line`.

  constexpr bool operator==(const LspPosition&) const noexcept = default;
};

/**
 * @struct LspRange
 * @brief Half-open 0-based LSP `[start, end)` text span.
 */
struct LspRange {
  LspPosition start{};
  LspPosition end{};

  [[nodiscard]] static LspRange fromJson(const QJsonObject& obj);
  [[nodiscard]] QJsonObject toJson() const;
  [[nodiscard]] bool overlaps(const LspRange& other) const noexcept;
  constexpr bool operator==(const LspRange&) const noexcept = default;
};

/**
 * @struct LspTextEdit
 * @brief Single LSP `TextEdit` replacing `range` with `newText`.
 */
struct LspTextEdit {
  QString newText;
  LspRange range{};

  [[nodiscard]] static LspTextEdit fromJson(const QJsonObject& obj);
  [[nodiscard]] QJsonObject toJson() const;
};

/**
 * @struct LspTextDocumentEdit
 * @brief Versioned or unversioned list of `LspTextEdit` mutations targeting one document URI.
 */
struct LspTextDocumentEdit {
  QString uri;
  QString filePath;
  QVector<LspTextEdit> edits;
  std::optional<int> expectedVersion{};
};

/**
 * @struct LspWorkspaceEdit
 * @brief Parsed LSP `WorkspaceEdit` normalizing both `documentChanges` and `changes`.
 */
struct LspWorkspaceEdit {
  QVector<LspTextDocumentEdit> documentEdits;

  [[nodiscard]] bool isEmpty() const noexcept { return documentEdits.isEmpty(); }
  [[nodiscard]] int totalEditCount() const noexcept;
  [[nodiscard]] static LspWorkspaceEdit fromJson(const QJsonObject& obj);
  [[nodiscard]] QJsonObject toJson() const;
};

/**
 * @enum LspCodeActionCategory
 * @brief UI menu grouping bucket for `LspCodeActionItem`.
 */
enum class LspCodeActionCategory : uint8_t {
  QuickFix = 0,
  Refactor = 1,
  SourceAction = 2,
};

/**
 * @struct LspCodeActionItem
 * @brief Normalized representation of an LSP `CodeAction` or legacy `Command` item.
 */
struct LspCodeActionItem {
  QString title;
  QString kind;
  QString commandId;
  QString commandTitle;
  QJsonArray commandArguments;
  QJsonObject rawActionJson;
  LspWorkspaceEdit edit;
  LspCodeActionCategory category = LspCodeActionCategory::QuickFix;
  bool isPreferred = false;
  bool hasEdit = false;
  bool needsResolve = false;
  bool isLegacyCommand = false;

  /// @brief Classifies an LSP `CodeActionKind` string into `QuickFix`, `Refactor`, or `SourceAction`.
  [[nodiscard]] static LspCodeActionCategory classifyKind(const QString& kindStr) noexcept;

  /// @brief Human-readable section header for `category`.
  [[nodiscard]] static QString categoryDisplayName(LspCodeActionCategory cat);

  /// @brief Builds a concise multi-line preview tooltip summarizing files and replacement snippets.
  [[nodiscard]] QString previewTooltip() const;
};

/**
 * @namespace lsp_code_action
 * @brief Stateless JSON-RPC 2.0 capability, request, and response helpers for `textDocument/codeAction`.
 */
namespace lsp_code_action {

/// @brief Builds the `textDocument.codeAction` client capability object advertised during `initialize`.
[[nodiscard]] QJsonObject buildClientCapabilityJson();

/// @brief Converts a local path or `file://` URI into a clean canonical/absolute local file path.
[[nodiscard]] QString normalizeUriOrPath(const QString& uriOrPath);

/// @brief Converts a local file path into a `file://` URI string.
[[nodiscard]] QString toFileUri(const QString& filePath);

/// @brief Builds a JSON-RPC 2.0 `textDocument/codeAction` request filtering diagnostics overlapping `range`.
[[nodiscard]] QJsonObject buildCodeActionRequestJson(
    int requestId,
    const QString& filePath,
    const LspRange& range,
    const QVector<LspDiagnostic>& diagnostics,
    const QStringList& onlyKinds = {},
    const QJsonArray& rawPublishDiagnostics = {});

/// @brief Builds a JSON-RPC 2.0 `codeAction/resolve` request for a deferred `LspCodeActionItem`.
[[nodiscard]] QJsonObject buildCodeActionResolveRequestJson(int requestId,
                                                            const LspCodeActionItem& item);

/// @brief Parses `result` from `textDocument/codeAction` (handling `CodeAction[]`, `Command[]`, or `null`).
[[nodiscard]] QVector<LspCodeActionItem> parseCodeActionsResult(const QJsonValue& resultVal);

/// @brief Merges a `codeAction/resolve` response object into `baseItem`.
[[nodiscard]] LspCodeActionItem mergeResolvedCodeAction(const LspCodeActionItem& baseItem,
                                                        const QJsonValue& resolvedResultVal);

/// @brief Builds a JSON-RPC 2.0 `workspace/executeCommand` request (`clangd.applyTweak`, etc.).
[[nodiscard]] QJsonObject buildExecuteCommandRequestJson(int requestId,
                                                         const QString& command,
                                                         const QJsonArray& arguments = {});

/// @brief Parses `ApplyWorkspaceEditParams` from an incoming `workspace/applyEdit` server request.
[[nodiscard]] LspWorkspaceEdit parseWorkspaceApplyEditParams(const QJsonObject& params,
                                                             QString* outLabel = nullptr);

/// @brief Builds the JSON-RPC 2.0 `ApplyWorkspaceEditResult` reply for an incoming `workspace/applyEdit` request.
[[nodiscard]] QJsonObject buildApplyEditResponseJson(const QJsonValue& requestId,
                                                     bool applied,
                                                     const QString& failureReason = QString());

/// @brief Synthesizes deterministic offline quick fixes (missing C/C++ `#include`, Fortran `implicit none`) when no external server is running.
[[nodiscard]] QVector<LspCodeActionItem> synthesizeLocalQuickFixes(
    const QString& filePath,
    const QString& sourceText,
    const LspRange& range,
    const QVector<LspDiagnostic>& diagnostics);

}  // namespace lsp_code_action

/**
 * @class WorkspaceEditApplier
 * @brief Transactional applier for `LspWorkspaceEdit` across open `BufferEngine`s and unopened disk files.
 *
 * @par Atomicity, Undo Grouping & Anchor Preservation
 * 1. Validates all `TextDocumentEdit.textDocument.version` constraints and disk file readability
 *    up front before mutating any open buffer or disk file.
 * 2. Applies edits to open `BufferEngine` instances in descending byte-offset order wrapped in
 *    `begin_undo_group()` / `end_undo_group()`, collapsing multi-edit actions into a single undo
 *    step while preserving `AnchorStore` breakpoint and bookmark line positions.
 * 3. Writes unopened workspace files via `QSaveFile` atomic rename, rolling back open buffers via
 *    `undo()` if any disk commit fails.
 */
class WorkspaceEditApplier {
 public:
  /**
   * @struct OpenBufferTarget
   * @brief Handle to an open `BufferEngine` and its current synchronized LSP document version.
   */
  struct OpenBufferTarget {
    editor::BufferEngine* engine = nullptr;
    std::optional<int> documentVersion{};
  };

  using BufferResolverFn = std::function<OpenBufferTarget(const QString& canonicalOrAbsPath)>;
  using VersionProviderFn = std::function<std::optional<int>()>;

  /**
   * @struct ApplyResult
   * @brief Outcome report returned by `WorkspaceEditApplier::apply()`.
   */
  struct ApplyResult {
    QString errorMessage;
    QStringList modifiedFiles;
    QStringList modifiedDiskFiles;
    int appliedEditCount = 0;
    bool success = false;
  };

  /// @brief Converts an LSP 0-based `(line, UTF-16 character)` position to a `BufferEngine` UTF-8 byte offset.
  [[nodiscard]] static size_t lspPositionToByteOffset(const editor::BufferEngine& engine,
                                                      LspPosition pos);

  /// @brief Registers an open `BufferEngine` for `filePath` so server-initiated `workspace/applyEdit` mutates live buffers directly.
  static void registerOpenBuffer(const QString& filePath,
                                 editor::BufferEngine* engine,
                                 VersionProviderFn versionProvider = {});

  /// @brief Unregisters all open-buffer bindings pointing to `engine`.
  static void unregisterOpenBuffer(const editor::BufferEngine* engine);

  /// @brief Returns the registered open `BufferEngine*` for `filePath`, or `nullptr` if not open.
  [[nodiscard]] static editor::BufferEngine* registeredOpenBuffer(const QString& filePath);

  /// @brief Applies `workspaceEdit` using any `extraResolver` plus registered open `BufferEngine`s and disk fallback.
  [[nodiscard]] static ApplyResult applyWithRegisteredBuffers(
      const LspWorkspaceEdit& workspaceEdit,
      const BufferResolverFn& extraResolver = {});

  /// @brief Applies `workspaceEdit` transactionally across open buffers resolved by `resolver` and disk files.
  [[nodiscard]] static ApplyResult apply(const LspWorkspaceEdit& workspaceEdit,
                                         const BufferResolverFn& resolver);
};

}  // namespace gridlock::core
