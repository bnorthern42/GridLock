/// @file FortlsLspClient.hpp
/// @brief Language Server Protocol (LSP) client for Fortran (`fortls`) over JSON-RPC 2.0 stdio.
///
/// Spawns and manages `fortls` when Fortran source files (`.f`, `.for`, `.f77`, `.f90`, `.f95`,
/// `.f03`, `.f08`) are opened, honoring `.fortls` / `.fortls.json` workspace configuration and
/// degrading gracefully to deterministic local Fortran outline/definition/completion helpers when
/// `fortls` is not installed on the host.

#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <chrono>

#include "ClangdLspClient.hpp"
#include "LspInlayHintTypes.hpp"
#include "LspSignatureHelpTypes.hpp"
#include "WorkspaceEditApplier.hpp"
#include "../utils/JsonRpcFramer.hpp"

namespace gridlock::core {

/// @brief Structured symbol returned by `fortls` `textDocument/documentSymbol` or local Fortran scan.
struct FortlsDocumentSymbol {
  QString name;    ///< Symbol identifier (module, program, subroutine, function, derived type).
  QString kind;    ///< Human-readable kind ("Module", "Subroutine", "Function", "Type", "Program").
  QString detail;  ///< Optional signature or enclosing scope detail.
  int line = 1;    ///< 1-based declaration line number.
  int column = 0;  ///< 0-based declaration column.
};

/// @brief Persistent JSON-RPC 2.0 LSP client for `fortls` with graceful offline fallback.
class FortlsLspClient : public ILspClient {
  Q_OBJECT

 public:
  using LspDiagnostic = gridlock::core::LspDiagnostic;
  using LspLocation = gridlock::core::LspLocation;
  using LspCompletionItem = ClangdLspClient::LspCompletionItem;

  /// @brief Returns the shared process-wide `FortlsLspClient` singleton.
  static FortlsLspClient& instance();

  explicit FortlsLspClient(QObject* parent = nullptr);
  ~FortlsLspClient() override;

  /// @brief Returns true if `filePath` has a Fortran extension (`.f`, `.for`, `.f77`, `.f90`, `.f95`, `.f03`, `.f08`, `.fpp`, `.ftn`).
  static bool isFortranFile(const QString& filePath);

  /// @brief Resolves the `fortls` executable on PATH (or explicit override); returns empty string if absent.
  static QString resolveFortlsExecutable(const QString& configuredPath = QString());

  /// @brief Discovers `.fortls.json` or `.fortls` walking upward from `startDir`.
  static QString discoverFortlsConfigFile(const QString& startDir);

  /// @brief Builds the `fortls` CLI argument vector for `workspaceRoot`.
  static QStringList buildLaunchArguments(const QString& workspaceRoot,
                                          const QString& explicitConfigPath = QString());

  /// @brief Encodes a JSON-RPC 2.0 payload into an LSP `Content-Length` wire frame.
  static QByteArray encodeLspMessage(const QJsonObject& payload);

  /// @brief Parses a `textDocument/publishDiagnostics` notification payload into `LspDiagnostic` records.
  static QVector<LspDiagnostic> parsePublishDiagnostics(const QJsonObject& params,
                                                        QString* outFilePath = nullptr);

  /// @brief Parses a `textDocument/documentSymbol` JSON result into `FortlsDocumentSymbol` entries.
  static QVector<FortlsDocumentSymbol> parseDocumentSymbols(const QJsonValue& resultVal);

  /// @brief Parses a `textDocument/completion` JSON result into `LspCompletionItem` entries.
  static QVector<LspCompletionItem> parseCompletionItems(const QJsonValue& resultVal);

  /// @brief Parses a `textDocument/hover` JSON result into plain/markdown hover text.
  static QString parseHoverMarkdown(const QJsonValue& resultVal);

  /// @brief Parses a `textDocument/definition` JSON result into an `LspLocation`.
  static LspLocation parseDefinitionLocation(const QJsonValue& resultVal);

  /// @brief Deterministic local Fortran document-symbol extractor used when `fortls` is absent.
  static QVector<FortlsDocumentSymbol> extractLocalFortranSymbols(const QString& sourceText);

  /// @brief Deterministic local Fortran Go-to-Definition fallback for modules, subroutines, functions, and types.
  static LspLocation findLocalFortranDefinition(const QString& filePath,
                                                const QString& sourceText,
                                                int zeroBasedLine,
                                                int zeroBasedCol);

  /// @brief Deterministic local Fortran completion fallback (`use`, intrinsics, local symbols).
  static QVector<LspCompletionItem> buildLocalFortranCompletions(const QString& sourceText,
                                                                 int zeroBasedLine,
                                                                 int zeroBasedCol);

  /// @brief Sets the active workspace root directory and restarts `fortls` if running on a different root.
  void setWorkspaceRoot(const QString& rootDir) override;

  // --- ILspClient polymorphic identity & dispatch overrides ---
  [[nodiscard]] QString serverId() const override { return QStringLiteral("fortls"); }
  [[nodiscard]] bool supportsFile(const QString& filePath) const override {
    return isFortranFile(filePath);
  }
  [[nodiscard]] QString fileLanguageId(const QString& filePath) const override {
    return isFortranFile(filePath) ? QStringLiteral("fortran") : QString();
  }
  [[nodiscard]] bool isRunningForFile(const QString& filePath) const override {
    return (filePath.isEmpty() || isFortranFile(filePath)) && isRunning();
  }
  [[nodiscard]] bool isInitializedForFile(const QString& filePath) const override {
    return (filePath.isEmpty() || isFortranFile(filePath)) && isInitialized();
  }
  [[nodiscard]] QJsonObject serverCapabilitiesForFile(const QString& filePath) const override {
    return (filePath.isEmpty() || isFortranFile(filePath)) ? m_serverCapabilities : QJsonObject{};
  }
  [[nodiscard]] QString activeWorkspaceRootForFile(const QString& /*filePath*/) const override {
    return !m_activeRootDir.isEmpty() ? m_activeRootDir : m_workspaceRoot;
  }
  void cancelRequestForFile(const QString& filePath, int requestId) override;
  void shutdownClient() override { shutdown(); }
  int requestHoverAsync(const QString& filePath,
                        const QString& sourceText,
                        int zeroBasedLine,
                        int utf16Col,
                        const QPoint& globalPos = QPoint()) override;
  int requestReferencesAsync(const QString& filePath,
                             const QString& sourceText,
                             int zeroBasedLine,
                             int utf16Col,
                             bool includeDeclaration = true) override;
  int resolveCodeActionForFileAsync(const QString& /*filePath*/,
                                    const LspCodeActionItem& item) override {
    return resolveCodeActionAsync(item);
  }
  int executeCommandForFileAsync(const QString& /*filePath*/,
                                 const QString& command,
                                 const QJsonArray& arguments = {}) override {
    return executeCommandAsync(command, arguments);
  }

  /// @brief Explicitly overrides the `fortls` executable path (used by tests or user settings).
  void setFortlsExecutableOverride(const QString& executablePath);

  /// @brief Returns true when the `fortls` subprocess is running and initialized.
  bool isRunning() const override;

  /// @brief Synchronizes an open Fortran buffer via `textDocument/didOpen` or `textDocument/didChange`.
  void syncDocument(const QString& filePath, const QString& sourceText) override;

  /// @brief Closes an open Fortran document via `textDocument/didClose`.
  void closeDocument(const QString& filePath) override;

  /// @brief Returns cached diagnostics published for `filePath`.
  QVector<LspDiagnostic> cachedDiagnosticsForFile(const QString& filePath) const;

  /// @brief Returns the synchronized LSP document version for `filePath`, or 0 if not open.
  int documentVersion(const QString& filePath) const override;

  /// @brief Returns true after the fortls `initialize` capabilities reply has been received.
  bool isInitialized() const { return m_serverInitialized; }

  /// @brief Returns the raw negotiated fortls `initialize` `result.capabilities` JSON object.
  const QJsonObject& serverCapabilities() const { return m_serverCapabilities; }

  /// @brief Returns the LSP `initialize` client capabilities advertised by `FortlsLspClient` (including `codeAction`).
  static QJsonObject buildInitializeCapabilitiesJson();

  /// @brief Queries `textDocument/codeAction` synchronously for `range` and overlapping diagnostics.
  QVector<LspCodeActionItem> requestCodeActions(
      const QString& filePath,
      const QString& sourceText,
      const LspRange& range,
      const QVector<LspDiagnostic>& diagnostics = {},
      std::chrono::milliseconds timeout = std::chrono::milliseconds(500));

  /// @brief Dispatches an async `textDocument/codeAction` request (or emits local Fortran fallback).
  quint64 requestCodeActionsAsync(const QString& filePath,
                                  const QString& sourceText,
                                  const LspRange& range,
                                  const QVector<LspDiagnostic>& diagnostics = {},
                                  const QPoint& globalPos = QPoint(),
                                  const QStringList& onlyKinds = {}) override;

  /// @brief Resolves a deferred `CodeAction` via `codeAction/resolve`.
  LspCodeActionItem resolveCodeAction(
      const LspCodeActionItem& item,
      std::chrono::milliseconds timeout = std::chrono::milliseconds(500));

  /// @brief Dispatches an async `codeAction/resolve` request and emits `codeActionResolved`.
  int resolveCodeActionAsync(const LspCodeActionItem& item);
  int resolveCompletionItemAsync(const QJsonObject& rawCompletionItem);

  /// @brief Dispatches an async `workspace/executeCommand` request to `fortls`.
  int executeCommandAsync(const QString& command, const QJsonArray& arguments = {});

  /// @brief Enables or disables in-memory outbound JSON-RPC capture for offline protocol tests.
  void setOutboundCaptureEnabledForTest(bool enabled);

  /// @brief Drains and returns captured outbound JSON-RPC payloads.
  [[nodiscard]] QVector<QJsonObject> takeCapturedOutboundMessagesForTest();

  /// @brief Dispatches an async `textDocument/inlayHint` request scoped to `visibleRange` with stale cancellation.
  quint64 requestInlayHintsAsync(const QString& filePath,
                                 const QString& sourceText,
                                 const LspRange& visibleRange);

  /// @brief Cancels any in-flight `textDocument/inlayHint` request for `filePath`.
  bool cancelInlayHintsForFile(const QString& filePath);

  /// @brief Dispatches an async `textDocument/signatureHelp` request for Fortran calls.
  quint64 requestSignatureHelpAsync(
      const QString& filePath,
      const QString& sourceText,
      const LspPosition& position,
      LspSignatureTriggerKind triggerKind,
      const QString& triggerCharacter = QString(),
      bool isRetrigger = false,
      const std::optional<LspSignatureHelp>& activeSignatureHelp = std::nullopt);

  /// @brief Cancels any in-flight `textDocument/signatureHelp` request for `filePath`.
  bool cancelSignatureHelpForFile(const QString& filePath);

  /// @brief Dispatches an async `textDocument/completion` request (or emits local fallback if `fortls` is absent).
  quint64 requestDocumentCompletionAsync(const QString& filePath,
                                         const QString& sourceText,
                                         int zeroBasedLine,
                                         int zeroBasedCol,
                                         const QString& triggerChar = QString());

  /// @brief Dispatches an async `textDocument/hover` request.
  int requestHoverAsync(const QString& filePath,
                        int zeroBasedLine,
                        int zeroBasedCol,
                        const QPoint& globalPos = QPoint());

  /// @brief Resolves Go-to-Definition via `fortls` (with local fallback if unavailable).
  LspLocation findDefinition(const QString& filePath,
                             const QString& sourceText,
                             int zeroBasedLine,
                             int zeroBasedCol);

  /// @brief Returns document symbols via `fortls` (falling back to `extractLocalFortranSymbols`).
  QVector<FortlsDocumentSymbol> requestDocumentSymbols(const QString& filePath,
                                                       const QString& sourceText);

  /// @brief Feeds raw stdout LSP frames directly into the parser (used by unit tests).
  void feedRawServerOutputForTest(const QByteArray& rawBytes);

  /// @brief Stops the `fortls` child process cleanly.
  void shutdown();

 signals:
  void diagnosticsPublished(const QString& filePath, const QVector<LspDiagnostic>& diagnostics);
  void completionReady(quint64 completionSeq, const QVector<LspCompletionItem>& items);
  void hoverResultReceived(int requestId, const QString& filePath, const QString& markdown, const QPoint& globalPos);
  void documentSymbolsReady(const QString& filePath, const QVector<FortlsDocumentSymbol>& symbols);
  void codeActionsReady(quint64 requestSeq,
                        const QString& filePath,
                        const QVector<gridlock::core::LspCodeActionItem>& actions,
                        const QPoint& globalPos);
  void codeActionResolved(int requestId, const gridlock::core::LspCodeActionItem& resolvedAction);
  void completionItemResolved(int requestId, const QString& documentation, const QString& detail);
  void commandExecuted(int requestId, const QString& command, bool success, const QString& errorMessage);
  void workspaceEditApplied(const QString& label,
                            const QStringList& modifiedFiles,
                            const QStringList& modifiedDiskFiles,
                            bool success,
                            const QString& errorMessage);
  void inlayHintsReady(quint64 generation,
                       const QString& filePath,
                       const gridlock::core::LspRange& requestedRange,
                       const QVector<gridlock::core::LspInlayHint>& hints);
  void inlayHintRefreshRequested();
  void signatureHelpReady(quint64 generation,
                          const QString& filePath,
                          const gridlock::core::LspSignatureHelp& signatureHelp);

 private:
  struct PendingHover {
    QString filePath;
    QPoint globalPos;
  };

  struct PendingCodeAction {
    QString filePath;
    QString sourceText;
    QVector<LspDiagnostic> diagnostics;
    QStringList onlyKinds;
    quint64 seq = 0;
    LspRange range{};
    QPoint globalPos;
  };

  struct PendingInlayHint {
    QString filePath;
    quint64 generation = 0;
    LspRange range{};
  };

  struct PendingSignatureHelp {
    QString filePath;
    quint64 generation = 0;
  };

  bool ensureServerInitialized(const QString& rootDir);
  void stopServerProcess();
  void sendJsonRpcMessage(const QJsonObject& payload);
  void flushPendingOutboundFrames();
  void onProcessReadyRead();
  void handleIncomingMessage(const QJsonObject& msg);
  bool handleWorkspaceServerRequest(const QString& method, const QJsonObject& msg);
  bool handleExecuteCommandResponse(int id, const QJsonObject& msg);
  QJsonObject waitForResponse(int requestId, std::chrono::milliseconds timeout = std::chrono::milliseconds(450));

  QPointer<QProcess> m_process;
  JsonRpcFramer m_framer;
  QString m_workspaceRoot;
  QString m_activeRootDir;
  QString m_executableOverride;
  bool m_handshakeSent = false;
  bool m_serverInitialized = false;
  QJsonObject m_serverCapabilities;
  bool m_captureOutboundForTest = false;
  int m_initializeRequestId = -1;
  int m_nextRequestId = 1;
  quint64 m_nextCompletionSeq = 1;
  quint64 m_nextCodeActionSeq = 1;
  quint64 m_nextInlayHintGen = 1;
  quint64 m_nextSignatureHelpGen = 1;

  QVector<QByteArray> m_pendingOutboundFrames;
  QHash<QString, int> m_openDocumentVersions;
  QHash<QString, QString> m_openDocumentTexts;
  QHash<QString, QVector<LspDiagnostic>> m_cachedDiagnostics;
  QHash<int, quint64> m_pendingCompletions;
  QHash<int, PendingHover> m_pendingHovers;
  QHash<int, QString> m_pendingReferences;
  QHash<int, PendingCodeAction> m_pendingCodeActions;
  QHash<int, LspCodeActionItem> m_pendingCodeResolves;
  QSet<int> m_pendingCompletionResolves;
  QHash<int, QString> m_pendingExecuteCommands;
  QVector<QJsonObject> m_capturedOutboundForTest;
  QHash<int, PendingInlayHint> m_pendingInlayHints;
  QHash<int, PendingSignatureHelp> m_pendingSignatureHelps;
  QHash<QString, int> m_activeInlayReqIdByFile;
  QHash<QString, quint64> m_latestInlayGenByFile;
  QHash<QString, int> m_activeSigReqIdByFile;
  QHash<QString, quint64> m_latestSigGenByFile;
  QHash<int, QJsonObject> m_completedResponses;
  QSet<QString> m_loggedUntrustedRoots;
};

}  // namespace gridlock::core
