/**
 * @file ILspClient.hpp
 * @brief Polymorphic Language Server Protocol (LSP) client interface and shared core types.
 *
 * Unifies `ClangdLspClient`, `FortlsLspClient`, `PolyglotLspClient`, and test mocks behind
 * a single `QObject`-derived polymorphic contract so UI and refactoring callers route by
 * file path through `LspClientRegistry` without hardcoded concrete client chains.
 */

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPoint>
#include <QString>
#include <QStringList>
#include <QVector>

#include "WorkspaceEditApplier.hpp"

namespace gridlock::core {

/**
 * @struct LspDiagnostic
 * @brief Represents a compiler diagnostic (error or warning) reported by an LSP server or AST analysis.
 */
struct LspDiagnostic {
  int line = 0;       ///< 1-based source line number.
  int column = 0;     ///< 0-based start column offset.
  int endColumn = 0;  ///< 0-based end column offset.
  int severity = 1;   ///< LSP DiagnosticSeverity: 1 = Error, 2 = Warning, 3 = Information, 4 = Hint.
  QString message;    ///< Human-readable compiler diagnostic message.
};

/**
 * @struct LspLocation
 * @brief Represents a 1-based line and 0-based column span in a source file for definition/reference navigation.
 */
struct LspLocation {
  QString filePath;   ///< File path or URI where the symbol occurs.
  int line = 0;       ///< 1-based source line number.
  int column = 0;     ///< 0-based start column offset.
  int endColumn = 0;  ///< 0-based end column offset.
};

/**
 * @struct LspPrepareRenameResult
 * @brief Outcome of an LSP `textDocument/prepareRename` query.
 */
struct LspPrepareRenameResult {
  bool canRename = false;
  LspRange range{};
  QString placeholder;
  QString errorMessage;
};

namespace utils {
using LspDiagnostic = gridlock::core::LspDiagnostic;
using LspLocation = gridlock::core::LspLocation;
}  // namespace utils

/**
 * @class ILspClient
 * @brief Abstract polymorphic base class for GridLock language server clients.
 */
class ILspClient : public QObject {
  Q_OBJECT

 public:
  using LspDiagnostic = gridlock::core::LspDiagnostic;
  using LspLocation = gridlock::core::LspLocation;

  explicit ILspClient(QObject* parent = nullptr) : QObject(parent) {}
  ~ILspClient() override = default;

  // --- Identity, routing & server state ---

  /// @brief Stable primary identifier for this client (e.g., `"clangd"`, `"fortls"`, `"polyglot"`).
  [[nodiscard]] virtual QString serverId() const = 0;

  /// @brief Concrete server identifier handling @p filePath (e.g., `"rust-analyzer"`, `"zls"`, `"ols"`).
  [[nodiscard]] virtual QString serverIdForFile(const QString& filePath) const {
    return supportsFile(filePath) ? serverId() : QString();
  }

  /// @brief Returns true if this client owns LSP traffic for @p filePath.
  [[nodiscard]] virtual bool supportsFile(const QString& filePath) const = 0;

  /// @brief Returns the LSP `languageId` for @p filePath, or empty string if unsupported.
  [[nodiscard]] virtual QString fileLanguageId(const QString& filePath) const = 0;

  /// @brief Returns true if the underlying server (or any managed session) is running.
  [[nodiscard]] virtual bool isRunning() const = 0;

  /// @brief Returns true if the server responsible for @p filePath is currently running.
  [[nodiscard]] virtual bool isRunningForFile(const QString& filePath) const {
    return supportsFile(filePath) && isRunning();
  }

  /// @brief Returns true if the server responsible for @p filePath completed LSP `initialize`.
  [[nodiscard]] virtual bool isInitializedForFile(const QString& filePath) const {
    return isRunningForFile(filePath);
  }

  /// @brief Returns negotiated `initialize` `result.capabilities` for @p filePath.
  [[nodiscard]] virtual QJsonObject serverCapabilitiesForFile(const QString& filePath) const = 0;

  /// @brief Returns the active workspace root directory for @p filePath, if known.
  [[nodiscard]] virtual QString activeWorkspaceRootForFile(const QString& filePath) const {
    Q_UNUSED(filePath);
    return {};
  }

  /// @brief Capability hint indicating whether `textDocument/hover` is supported for @p filePath.
  [[nodiscard]] virtual bool supportsHoverForFile(const QString& filePath) const {
    return supportsFile(filePath);
  }

  /// @brief Capability hint indicating whether `textDocument/references` is supported for @p filePath.
  [[nodiscard]] virtual bool supportsReferencesForFile(const QString& filePath) const {
    return supportsFile(filePath);
  }

  /// @brief Capability hint indicating whether `textDocument/semanticTokens` is supported.
  [[nodiscard]] virtual bool supportsSemanticTokens() const { return false; }

  // --- Workspace & document lifecycle ---

  virtual void setWorkspaceRoot(const QString& rootDir) = 0;
  virtual void syncDocument(const QString& filePath, const QString& sourceText) = 0;
  virtual void closeDocument(const QString& filePath) = 0;
  [[nodiscard]] virtual int documentVersion(const QString& filePath) const = 0;
  virtual void cancelRequestForFile(const QString& filePath, int requestId) = 0;
  virtual void shutdownClient() = 0;

  // Non-virtual LSP lifecycle aliases delegating cleanly to syncDocument/closeDocument.
  void didOpen(const QString& filePath, const QString& sourceText) {
    syncDocument(filePath, sourceText);
  }
  void didChange(const QString& filePath, const QString& sourceText) {
    syncDocument(filePath, sourceText);
  }
  void didClose(const QString& filePath) { closeDocument(filePath); }

  // --- Hover, references & semantic tokens ---

  /// @brief Dispatches async `textDocument/hover` and emits `lspHoverReady` tagged with the returned request ID.
  virtual int requestHoverAsync(const QString& filePath,
                                const QString& sourceText,
                                int zeroBasedLine,
                                int utf16Col,
                                const QPoint& globalPos = QPoint()) = 0;

  /// @brief Dispatches async `textDocument/references` and emits `lspReferencesReady` tagged with request ID.
  virtual int requestReferencesAsync(const QString& filePath,
                                     const QString& sourceText,
                                     int zeroBasedLine,
                                     int utf16Col,
                                     bool includeDeclaration = true) = 0;

  /// @brief Optional semantic tokens request for clients advertising `supportsSemanticTokens()`.
  virtual quint64 requestSemanticTokensForFileAsync(const QString& filePath,
                                                    const QString& sourceText) {
    Q_UNUSED(filePath);
    Q_UNUSED(sourceText);
    return 0;
  }

  // --- Code actions, commands, rename & formatting ---

  virtual quint64 requestCodeActionsAsync(const QString& filePath,
                                          const QString& sourceText,
                                          const LspRange& range,
                                          const QVector<LspDiagnostic>& diagnostics = {},
                                          const QPoint& globalPos = QPoint(),
                                          const QStringList& onlyKinds = {}) = 0;

  virtual int resolveCodeActionForFileAsync(const QString& filePath,
                                            const LspCodeActionItem& item) = 0;

  virtual int executeCommandForFileAsync(const QString& filePath,
                                         const QString& command,
                                         const QJsonArray& arguments = {}) = 0;

  virtual int requestPrepareRenameAsync(const QString& filePath,
                                        const QString& sourceText,
                                        int zeroBasedLine,
                                        int utf16Col) {
    Q_UNUSED(filePath);
    Q_UNUSED(sourceText);
    Q_UNUSED(zeroBasedLine);
    Q_UNUSED(utf16Col);
    return 0;
  }

  virtual int requestRenameAsync(const QString& filePath,
                                 const QString& sourceText,
                                 int zeroBasedLine,
                                 int utf16Col,
                                 const QString& newName) {
    Q_UNUSED(filePath);
    Q_UNUSED(sourceText);
    Q_UNUSED(zeroBasedLine);
    Q_UNUSED(utf16Col);
    Q_UNUSED(newName);
    return 0;
  }

  virtual int requestDocumentFormattingAsync(const QString& filePath,
                                             const QString& sourceText,
                                             int tabSize = 4,
                                             bool insertSpaces = true) {
    Q_UNUSED(filePath);
    Q_UNUSED(sourceText);
    Q_UNUSED(tabSize);
    Q_UNUSED(insertSpaces);
    return 0;
  }

  [[nodiscard]] virtual LspPrepareRenameResult prepareRenameForFileSync(
      const QString& filePath,
      const QString& sourceText,
      int zeroBasedLine,
      int utf16Col,
      int timeoutMs = 4000) {
    Q_UNUSED(filePath);
    Q_UNUSED(sourceText);
    Q_UNUSED(zeroBasedLine);
    Q_UNUSED(utf16Col);
    Q_UNUSED(timeoutMs);
    LspPrepareRenameResult res;
    res.canRename = true;
    return res;
  }

  [[nodiscard]] virtual LspWorkspaceEdit renameForFileSync(
      const QString& filePath,
      const QString& sourceText,
      int zeroBasedLine,
      int utf16Col,
      const QString& newName,
      int timeoutMs = 5000,
      QString* outError = nullptr) {
    Q_UNUSED(filePath);
    Q_UNUSED(sourceText);
    Q_UNUSED(zeroBasedLine);
    Q_UNUSED(utf16Col);
    Q_UNUSED(newName);
    Q_UNUSED(timeoutMs);
    if (outError) *outError = QStringLiteral("Language server does not support rename.");
    return {};
  }

 signals:
  void lspHoverReady(int requestId,
                     const QString& filePath,
                     const QString& markdown,
                     const QPoint& globalPos);

  void lspReferencesReady(int requestId,
                          const QString& filePath,
                          const QVector<gridlock::core::LspLocation>& locations,
                          const QString& errorMessage);

  void lspCodeActionsReady(quint64 seq,
                           const QString& filePath,
                           const QVector<gridlock::core::LspCodeActionItem>& actions,
                           const QPoint& globalPos);

  void lspCodeActionResolved(int requestId,
                             const gridlock::core::LspCodeActionItem& resolvedAction);

  void lspCommandExecuted(int requestId,
                          const QString& command,
                          bool success,
                          const QString& errorMessage);

  void lspWorkspaceEditApplied(const QString& label,
                               const QStringList& modifiedFiles,
                               const QStringList& modifiedDiskFiles,
                               bool success,
                               const QString& errorMessage);

  void lspPrepareRenameReady(int requestId,
                             const QString& filePath,
                             const gridlock::core::LspPrepareRenameResult& result);

  void lspRenameReady(int requestId,
                      const QString& filePath,
                      const gridlock::core::LspWorkspaceEdit& edit,
                      const QString& errorMessage);

  void lspFormattingReady(int requestId,
                          const QString& filePath,
                          const QVector<gridlock::core::LspTextEdit>& edits,
                          const QString& errorMessage);
};

}  // namespace gridlock::core

Q_DECLARE_METATYPE(gridlock::core::LspLocation)
Q_DECLARE_METATYPE(gridlock::core::LspPrepareRenameResult)
