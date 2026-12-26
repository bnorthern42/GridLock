/**
 * @file PolyglotLspClient.hpp
 * @brief Trust-gated multi-server LSP 3.17 client for Rust (`rust-analyzer`),
 *        Zig (`zls`), and Odin (`ols`) with refactoring, rename, references,
 *        formatting, and transactional `workspace/applyEdit` support.
 */

#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPoint>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVector>

#include <array>
#include <functional>

#include "../utils/JsonRpcFramer.hpp"
#include "ClangdLspClient.hpp"
#include "PolyglotLspTypes.hpp"
#include "WorkspaceEditApplier.hpp"

namespace gridlock::core {

/**
 * @class PolyglotLspClient
 * @brief Manages independent JSON-RPC 2.0 sessions for `rust-analyzer`, `zls`, and `ols`.
 */
class PolyglotLspClient : public QObject {
  Q_OBJECT

 public:
  using TestSendFn = std::function<void(const QByteArray& framedMessage)>;

  static PolyglotLspClient& instance();
  explicit PolyglotLspClient(QObject* parent = nullptr);
  ~PolyglotLspClient() override;

  [[nodiscard]] static PolyglotLspKind serverKindForFile(const QString& filePath);
  [[nodiscard]] static bool isSupportedFile(const QString& filePath);
  [[nodiscard]] static QString languageIdForFile(const QString& filePath);
  [[nodiscard]] static QJsonObject buildInitializeCapabilitiesJson();

  void setWorkspaceRoot(const QString& rootDir);
  [[nodiscard]] QString workspaceRoot() const { return m_workspaceRoot; }
  void setExecutableOverride(PolyglotLspKind kind, const QString& exePath);

  bool ensureServerInitialized(PolyglotLspKind kind, const QString& rootDir = QString());
  [[nodiscard]] bool isRunning(PolyglotLspKind kind) const;
  [[nodiscard]] bool isInitialized(PolyglotLspKind kind) const;
  [[nodiscard]] bool isInitializedForFile(const QString& filePath) const;
  [[nodiscard]] QJsonObject serverCapabilities(PolyglotLspKind kind) const;
  [[nodiscard]] QString activeWorkspaceRoot(PolyglotLspKind kind) const;

  void shutdown(PolyglotLspKind kind);
  void shutdownAll();

  // Deterministic in-process mock JSON-RPC transport hooks for unit tests.
  void setTestTransport(PolyglotLspKind kind, const QString& workspaceRoot, TestSendFn sendFn);
  void feedRawServerOutputForTest(PolyglotLspKind kind, const QByteArray& bytes);
  void clearTestTransports();

  // Document synchronization and in-flight cancellation.
  void syncDocument(const QString& filePath, const QString& sourceText);
  void closeDocument(const QString& filePath);
  [[nodiscard]] int documentVersion(const QString& filePath) const;
  void cancelRequest(PolyglotLspKind kind, int requestId);

  // Full LSP 3.17 refactoring & navigation request suite.
  quint64 requestCodeActionsAsync(const QString& filePath,
                                  const QString& sourceText,
                                  const LspRange& range,
                                  const QVector<LspDiagnostic>& diagnostics = {},
                                  const QPoint& globalPos = QPoint(),
                                  const QStringList& onlyKinds = {});
  int resolveCodeActionAsync(const QString& filePath, const LspCodeActionItem& item);
  int executeCommandAsync(const QString& filePath,
                          const QString& command,
                          const QJsonArray& arguments = {});
  int requestPrepareRenameAsync(const QString& filePath,
                                const QString& sourceText,
                                int zeroBasedLine,
                                int utf16Col);
  int requestRenameAsync(const QString& filePath,
                         const QString& sourceText,
                         int zeroBasedLine,
                         int utf16Col,
                         const QString& newName);
  int requestReferencesAsync(const QString& filePath,
                             const QString& sourceText,
                             int zeroBasedLine,
                             int utf16Col,
                             bool includeDeclaration = true);
  int requestDocumentFormattingAsync(const QString& filePath,
                                     const QString& sourceText,
                                     int tabSize = 4,
                                     bool insertSpaces = true);
  int requestRangeFormattingAsync(const QString& filePath,
                                  const QString& sourceText,
                                  const LspRange& range,
                                  int tabSize = 4,
                                  bool insertSpaces = true);
  int requestDocumentSymbolsAsync(const QString& filePath, const QString& sourceText);

  // Bounded synchronous wrappers for interactive dialogs and unit tests.
  [[nodiscard]] PolyglotPrepareRenameResult prepareRenameSync(const QString& filePath,
                                                              const QString& sourceText,
                                                              int zeroBasedLine,
                                                              int utf16Col,
                                                              int timeoutMs = 4000);
  [[nodiscard]] LspWorkspaceEdit renameSymbolSync(const QString& filePath,
                                                  const QString& sourceText,
                                                  int zeroBasedLine,
                                                  int utf16Col,
                                                  const QString& newName,
                                                  int timeoutMs = 5000,
                                                  QString* outError = nullptr);
  [[nodiscard]] QVector<LspLocation> findReferencesSync(const QString& filePath,
                                                        const QString& sourceText,
                                                        int zeroBasedLine,
                                                        int utf16Col,
                                                        bool includeDeclaration = true,
                                                        int timeoutMs = 4000);
  [[nodiscard]] QVector<LspTextEdit> formatDocumentSync(const QString& filePath,
                                                        const QString& sourceText,
                                                        int tabSize = 4,
                                                        bool insertSpaces = true,
                                                        int timeoutMs = 4000);

 signals:
  void serverInitializedChanged(gridlock::core::PolyglotLspKind kind, bool initialized);
  void statusMessage(const QString& message);
  void diagnosticsReady(const QString& filePath,
                        const QVector<gridlock::core::LspDiagnostic>& diagnostics);
  void codeActionsReady(quint64 seq,
                        const QString& filePath,
                        const QVector<gridlock::core::LspCodeActionItem>& actions,
                        const QPoint& globalPos);
  void codeActionResolved(int requestId, const gridlock::core::LspCodeActionItem& resolved);
  void commandExecuted(int requestId,
                       const QString& command,
                       bool ok,
                       const QString& errorMessage);
  void workspaceEditApplied(const QString& label,
                            const QStringList& modifiedFiles,
                            const QStringList& modifiedDiskFiles,
                            bool ok,
                            const QString& errorMessage);
  void prepareRenameReady(int requestId,
                          const QString& filePath,
                          const gridlock::core::PolyglotPrepareRenameResult& result);
  void renameReady(int requestId,
                   const QString& filePath,
                   const gridlock::core::LspWorkspaceEdit& edit,
                   const QString& errorMessage);
  void referencesReady(int requestId,
                       const QString& filePath,
                       const QVector<gridlock::core::LspLocation>& locations,
                       const QString& errorMessage);
  void formattingReady(int requestId,
                       const QString& filePath,
                       const QVector<gridlock::core::LspTextEdit>& edits,
                       const QString& errorMessage);
  void documentSymbolsReady(int requestId, const QString& filePath, const QJsonArray& symbols);

 private:
  struct PendingCodeAction {
    quint64 seq = 0;
    QString filePath;
    QPoint globalPos;
  };
  struct PendingCodeResolve {
    LspCodeActionItem baseItem;
  };
  struct PendingCommand {
    QString command;
  };
  struct PendingFileRequest {
    QString filePath;
  };

  struct ServerSession {
    PolyglotLspKind kind = PolyglotLspKind::None;
    QProcess* process = nullptr;
    TestSendFn testSendFn;
    QString executableOverride;
    QString activeRootDir;
    JsonRpcFramer framer;
    QJsonObject serverCapabilities;
    bool handshakeSent = false;
    bool serverInitialized = false;
    bool unavailableLogged = false;
    int initializeRequestId = -1;
    QVector<QByteArray> pendingOutboundFrames;
    QHash<QString, int> openDocumentVersions;
    QHash<QString, QJsonArray> rawDiagnosticsByFile;
    QHash<int, PendingCodeAction> pendingCodeActions;
    QHash<int, PendingCodeResolve> pendingCodeResolves;
    QHash<int, PendingCommand> pendingCommands;
    QHash<int, PendingFileRequest> pendingPrepareRenames;
    QHash<int, PendingFileRequest> pendingRenames;
    QHash<int, PendingFileRequest> pendingReferences;
    QHash<int, PendingFileRequest> pendingFormattings;
    QHash<int, PendingFileRequest> pendingDocumentSymbols;
    QHash<QString, QVector<int>> activeReqIdsByFile;
  };

  static int sessionIndex(PolyglotLspKind kind) noexcept;
  ServerSession* sessionFor(PolyglotLspKind kind);
  const ServerSession* sessionFor(PolyglotLspKind kind) const;

  void stopSession(ServerSession& session);
  void sendFrame(ServerSession& session, const QJsonObject& payload, bool allowBeforeInit = false);
  void flushPendingOutbound(ServerSession& session);
  void onProcessReadyRead(PolyglotLspKind kind);
  void dispatchIncomingMessage(ServerSession& session, const QJsonObject& msg);
  void handleServerRequest(ServerSession& session, const QJsonObject& msg);
  void handleServerNotification(ServerSession& session, const QJsonObject& msg);
  void cancelInFlightForFile(ServerSession& session, const QString& normPath);
  void trackFileRequest(ServerSession& session, const QString& normPath, int reqId);
  void untrackFileRequest(ServerSession& session, int reqId);

  std::array<ServerSession, 3> m_sessions;
  QString m_workspaceRoot;
  int m_nextRequestId = 1;
  quint64 m_nextCodeActionSeq = 1;
};

}  // namespace gridlock::core

Q_DECLARE_METATYPE(gridlock::core::PolyglotLspKind)
Q_DECLARE_METATYPE(gridlock::core::PolyglotPrepareRenameResult)
