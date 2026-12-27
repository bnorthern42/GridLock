/**
 * @file ClangdLspClient.hpp
 * @brief Language Server Protocol (LSP) client and virtual-buffer C++ completion engine.
 */

#pragma once

#include <QByteArray>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPoint>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <chrono>

#include "../utils/JsonRpcFramer.hpp"
#include "ClangdLspPendingTypes.hpp"
#include "ILspClient.hpp"
#include "LspHierarchyTypes.hpp"
#include "LspInlayHintTypes.hpp"
#include "LspSemanticTokenTypes.hpp"
#include "LspSignatureHelpTypes.hpp"
#include "WorkspaceEditApplier.hpp"

namespace gridlock::core {

/// @brief Persistent workspace-aware clangd JSON-RPC 2.0 client for diagnostics, navigation, refactoring, and completion.
class ClangdLspClient : public ILspClient {
    Q_OBJECT

public:
    using LspDiagnostic = gridlock::core::LspDiagnostic;
    using LspLocation = gridlock::core::LspLocation;

    /// @brief Returns the process-wide shared ClangdLspClient singleton instance.
    static ClangdLspClient& instance();

    explicit ClangdLspClient(QObject* parent = nullptr);
    ~ClangdLspClient() override;

    /// @brief Structured LSP completion proposal with kind badge and C++ type signature.
    struct LspCompletionItem {
        QString label;
        QString insertText;
        QString kindLabel;
        QString detailType;
        QVector<LspTextEdit> additionalTextEdits;
        std::optional<LspTextEdit> textEdit;
        bool isSnippet = false;
        QString documentation = {};
        QJsonObject rawLspItem = {};
        QString snippetName = {};
        QString snippetVersion = {};
        QString snippetLanguage = {};
        QString snippetPackOrigin = {};
    };
    using CompletionEntry = LspCompletionItem;

    void setWorkspaceRoot(const QString& rootDir) override;

    // --- ILspClient polymorphic overrides ---
    [[nodiscard]] QString serverId() const override;
    [[nodiscard]] bool supportsFile(const QString& filePath) const override;
    [[nodiscard]] QString fileLanguageId(const QString& filePath) const override;
    [[nodiscard]] bool isRunningForFile(const QString& filePath) const override;
    [[nodiscard]] bool isInitializedForFile(const QString& filePath) const override;
    [[nodiscard]] QJsonObject serverCapabilitiesForFile(const QString& filePath) const override;
    [[nodiscard]] QString activeWorkspaceRootForFile(const QString& filePath) const override;
    [[nodiscard]] bool supportsSemanticTokens() const override;
    void cancelRequestForFile(const QString& filePath, int requestId) override;
    void shutdownClient() override;
    int requestHoverAsync(const QString& filePath, const QString& sourceText,
                          int zeroBasedLine, int utf16Col, const QPoint& globalPos = QPoint()) override;
    int requestReferencesAsync(const QString& filePath, const QString& sourceText,
                               int zeroBasedLine, int utf16Col, bool includeDeclaration = true) override;
    quint64 requestSemanticTokensForFileAsync(const QString& filePath, const QString& sourceText) override;
    int resolveCodeActionForFileAsync(const QString& filePath, const LspCodeActionItem& item) override;
    int executeCommandForFileAsync(const QString& filePath, const QString& command,
                                   const QJsonArray& arguments = {}) override;
    [[nodiscard]] LspWorkspaceEdit renameForFileSync(const QString& filePath, const QString& sourceText,
                                                     int zeroBasedLine, int utf16Col, const QString& newName,
                                                     int timeoutMs = 5000, QString* outError = nullptr) override;

    /// @brief Configures an explicit directory containing `compile_commands.json` (empty restores auto-discovery).
    void setCompileCommandsDir(const QString& dir);
    QString compileCommandsDir() const { return m_configuredCompileCommandsDir; }

    /// @brief Resolves the configured `clangd` executable path and verifies it exists before spawning.
    static QString resolveClangdExecutable(const QString& configuredPath = QString());

    /// @brief Dispatches a non-blocking `textDocument/completion` request on the synced document.
    quint64 requestDocumentCompletionAsync(const QString& filePath,
                                           const QString& sourceText,
                                           int zeroBasedLine,
                                           int zeroBasedCol,
                                           const QString& triggerChar = QString());

    /// @brief Dispatches a non-blocking spliced virtual-buffer completion request for breakpoint conditions.
    quint64 requestVirtualCompletionAsync(const QString& filePath,
                                          const QString& sourceCode,
                                          int targetLineOneBased,
                                          const QString& partialExpression);

    bool cancelRequest(int requestId);
    bool cancelCompletionSeq(quint64 completionSeq = 0);
    int activePendingCompletionRequestId() const { return m_pendingCompletionRequestId; }
    bool hasPendingCompletion(int requestId) const { return m_pendingCompletions.contains(requestId); }

    /// @brief Dispatches a non-blocking `textDocument/hover` request and emits `hoverResultReceived`.
    int requestHoverAsync(const QString& filePath,
                          int zeroBasedLine,
                          int zeroBasedCol,
                          const QPoint& globalPos = QPoint());

    static QString discoverCompileCommandsDir(const QString& startPath,
                                              const QString& explicitOverride = QString());
    /// @brief Returns true when @p workspaceRoot contains a discoverable `compile_commands.json`
    ///        or at least one C/C++/Obj-C/GPU source or header file (bounded, symlink-safe walk).
    [[nodiscard]] static bool workspaceHasClangdEvidence(const QString& workspaceRoot,
                                                         const QString& explicitOverride = QString());
    static QStringList parseMpiCompileFlags(const QString& rawOutput);
    static QStringList detectFallbackCompileFlags(const QString& workspaceRoot = QString());
    static QString languageIdForFile(const QString& filePath);
    static QString languageIdForFile(const QString& filePath,
                                     const QString& workspaceRoot,
                                     const QString& explicitCompileCommandsDir = QString(),
                                     QString* outSkipHint = nullptr);
    static QString gpuSkipHintForFile(const QString& filePath,
                                      const QString& workspaceRoot = QString(),
                                      const QString& explicitCompileCommandsDir = QString());
    static bool isSupportedFile(const QString& filePath);

    void syncDocument(const QString& filePath, const QString& sourceText) override;
    void closeDocument(const QString& filePath) override;
    bool isDocumentOpen(const QString& filePath) const;
    int documentVersion(const QString& filePath) const override;
    QVector<LspDiagnostic> cachedDiagnosticsForFile(const QString& filePath) const;

    static QVector<LspCompletionItem> completeDetailedAtLine(
        const QString& filePath,
        const QString& sourceCode,
        int targetLineOneBased,
        const QString& partialExpression,
        std::chrono::milliseconds timeout = std::chrono::milliseconds(450));

    static QVector<LspDiagnostic> parsePublishDiagnostics(const QByteArray& jsonMessage);

    QVector<LspDiagnostic> analyzeSourceDiagnostics(
        const QString& sourceCode,
        std::chrono::milliseconds timeout = std::chrono::milliseconds(2500));

    QString requestHoverInfo(const QString& sourceCode, int oneBasedLine, int zeroBasedColumn,
                             std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    LspLocation findDefinition(const QString& filePath, const QString& sourceText,
                               int zeroBasedLine, int zeroBasedCol,
                               std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    QString switchSourceHeader(const QString& filePath,
                               std::chrono::milliseconds timeout = std::chrono::milliseconds(400));

    LspLocation findDefinition(const QString& sourceCode, int oneBasedLine, int zeroBasedCol,
                               std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    QVector<LspLocation> findReferences(const QString& filePath, const QString& sourceText,
                                        int zeroBasedLine, int zeroBasedCol,
                                        std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    QVector<LspLocation> findReferences(const QString& sourceCode, int oneBasedLine, int zeroBasedCol,
                                        std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    QHash<QString, QString> renameSymbol(const QString& filePath, const QString& sourceText,
                                         int zeroBasedLine, int zeroBasedCol,
                                         const QString& newName,
                                         std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    static QHash<QString, QString> applyWorkspaceEditJson(const QJsonObject& editRoot,
                                                          const QHash<QString, QString>& inMemoryFiles = {});

    QString renameSymbolInSource(const QString& sourceCode, int oneBasedLine, int zeroBasedCol,
                                 const QString& newName,
                                 std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    static QJsonObject buildInitializeCapabilitiesJson();

    QVector<LspCodeActionItem> requestCodeActions(
        const QString& filePath,
        const QString& sourceText,
        const LspRange& range,
        const QVector<LspDiagnostic>& diagnostics = {},
        std::chrono::milliseconds timeout = std::chrono::milliseconds(800));

    quint64 requestCodeActionsAsync(const QString& filePath,
                                    const QString& sourceText,
                                    const LspRange& range,
                                    const QVector<LspDiagnostic>& diagnostics = {},
                                    const QPoint& globalPos = QPoint(),
                                    const QStringList& onlyKinds = {}) override;

    LspCodeActionItem resolveCodeAction(
        const LspCodeActionItem& item,
        std::chrono::milliseconds timeout = std::chrono::milliseconds(800));

    int resolveCodeActionAsync(const LspCodeActionItem& item);
    int resolveCompletionItemAsync(const QJsonObject& rawCompletionItem);
    int executeCommandAsync(const QString& command, const QJsonArray& arguments = {});

    void setOutboundCaptureEnabledForTest(bool enabled);
    [[nodiscard]] QVector<QJsonObject> takeCapturedOutboundMessagesForTest();

    quint64 requestInlayHintsAsync(const QString& filePath,
                                   const QString& sourceText,
                                   const LspRange& visibleRange);
    bool cancelInlayHintsForFile(const QString& filePath);
    quint64 latestInlayHintGeneration(const QString& filePath) const;
    bool hasPendingInlayHint(int requestId) const { return m_pendingInlayHints.contains(requestId); }

    int registerPendingInlayHintForTest(const QString& filePath,
                                        const LspRange& visibleRange,
                                        quint64* outGeneration = nullptr);

    quint64 requestSignatureHelpAsync(
        const QString& filePath,
        const QString& sourceText,
        const LspPosition& position,
        LspSignatureTriggerKind triggerKind,
        const QString& triggerCharacter = QString(),
        bool isRetrigger = false,
        const std::optional<LspSignatureHelp>& activeSignatureHelp = std::nullopt);
    bool cancelSignatureHelpForFile(const QString& filePath);

    quint64 prepareCallHierarchyAsync(const QString& filePath,
                                      const QString& sourceText,
                                      const LspPosition& position);
    int requestCallHierarchyIncomingAsync(const LspCallHierarchyItem& item);
    int requestCallHierarchyOutgoingAsync(const LspCallHierarchyItem& item);

    quint64 prepareTypeHierarchyAsync(const QString& filePath,
                                      const QString& sourceText,
                                      const LspPosition& position);
    int requestTypeHierarchySupertypesAsync(const LspTypeHierarchyItem& item);
    int requestTypeHierarchySubtypesAsync(const LspTypeHierarchyItem& item);

    quint64 requestSemanticTokensFullOrDeltaAsync(const QString& filePath, const QString& sourceText);
    quint64 requestSemanticTokensFullAsync(const QString& filePath, const QString& sourceText);
    quint64 requestSemanticTokensDeltaAsync(const QString& filePath,
                                            const QString& sourceText,
                                            const QString& previousResultId = QString());
    quint64 requestSemanticTokensRangeAsync(const QString& filePath,
                                            const QString& sourceText,
                                            const LspRange& range);
    [[nodiscard]] const LspSemanticTokensLegend& semanticTokensLegend() const noexcept {
        return m_semanticTokensLegend;
    }
    void setSemanticTokensLegend(LspSemanticTokensLegend legend) {
        m_semanticTokensLegend = std::move(legend);
    }
    [[nodiscard]] QVector<LspRange> cachedInactiveRegionsForFile(const QString& filePath) const;

    void shutdown();
    bool start(const QString& rootDir = QString());
    bool restart();
    int restartCount() const { return m_restartCount; }
    void setCrashBackoffPolicy(int maxCrashesInWindow, int windowMs, int baseBackoffMs, int healthyResetMs = 30000);
    bool isCircuitOpen() const { return m_circuitOpen; }
    bool isRestartScheduled() const { return m_restartScheduled; }
    int consecutiveCrashCount() const { return m_consecutiveCrashes; }
    int currentBackoffDelayMs() const;
    bool isRunning() const override;
    bool isInitialized() const { return m_serverInitialized; }
    const QJsonObject& serverCapabilities() const { return m_serverCapabilities; }
    qsizetype bufferedBytes() const;
    qint64 serverProcessId() const;

    void processRawOutput(const QByteArray& data);

    static QString buildVirtualCompletionDocument(const QString& sourceCode,
                                                  int targetLineOneBased,
                                                  const QString& partialExpression,
                                                  int* outZeroBasedLine,
                                                  int* outZeroBasedCharacter);

    static QByteArray encodeLspMessage(const QJsonObject& payload);

    QStringList completeExpressionAtLine(const QString& filePath,
                                         const QString& sourceCode,
                                         int targetLineOneBased,
                                         const QString& partialExpression,
                                         std::chrono::milliseconds timeout = std::chrono::milliseconds(450));

    static QStringList analyzeInScopeCompletions(const QString& sourceCode,
                                                 int targetLineOneBased,
                                                 const QString& partialExpression);

signals:
    void diagnosticsPublished(const QString& filePath,
                              const QVector<gridlock::core::LspDiagnostic>& diagnostics);
    void completionReady(quint64 requestSeq,
                         const QString& filePath,
                         const QVector<gridlock::core::ClangdLspClient::LspCompletionItem>& items);
    void hoverResultReceived(const QString& markdown, const QPoint& globalPos);
    void codeActionsReady(quint64 requestSeq,
                          const QString& filePath,
                          const QVector<gridlock::core::LspCodeActionItem>& actions,
                          const QPoint& globalPos);
    void codeActionResolved(int requestId,
                            const gridlock::core::LspCodeActionItem& resolvedAction);
    void completionItemResolved(int requestId,
                                const QString& documentation,
                                const QString& detail);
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
    void callHierarchyPrepared(quint64 seq,
                               const QString& filePath,
                               const QVector<gridlock::core::LspCallHierarchyItem>& items);
    void callHierarchyIncomingReady(int requestId,
                                    const QVector<gridlock::core::LspCallHierarchyEdge>& calls);
    void callHierarchyOutgoingReady(int requestId,
                                    const QVector<gridlock::core::LspCallHierarchyEdge>& calls);
    void typeHierarchyPrepared(quint64 seq,
                               const QString& filePath,
                               const QVector<gridlock::core::LspTypeHierarchyItem>& items);
    void typeHierarchySupertypesReady(int requestId,
                                      const QVector<gridlock::core::LspTypeHierarchyItem>& items);
    void typeHierarchySubtypesReady(int requestId,
                                    const QVector<gridlock::core::LspTypeHierarchyItem>& items);
    void semanticTokensReady(quint64 generation,
                             const QString& filePath,
                             const QVector<gridlock::core::LspSemanticToken>& tokens,
                             bool isRange,
                             const gridlock::core::LspRange& range);
    void semanticTokensRefreshRequested();
    void inactiveRegionsPublished(const QString& filePath,
                                  const QVector<gridlock::core::LspRange>& regions);
    void protocolError(const QString& message);
    void serverExitedUnexpectedly(int exitCode);
    void serverStatusWarning(const QString& message);

private:
    static constexpr int kMaxCachedResponses = 128;

    using PendingCompletion = detail::ClangdPendingCompletion;
    using PendingHover = detail::ClangdPendingHover;
    using PendingReferences = detail::ClangdPendingReferences;
    using PendingCodeAction = detail::ClangdPendingCodeAction;
    using PendingInlayHint = detail::ClangdPendingInlayHint;
    using PendingSignatureHelp = detail::ClangdPendingSignatureHelp;
    using PendingHierarchyPrepare = detail::ClangdPendingHierarchyPrepare;
    using HierarchyExpandKind = detail::ClangdHierarchyExpandKind;
    using PendingSemanticTokens = detail::ClangdPendingSemanticTokens;
    using CachedSemanticTokens = detail::ClangdCachedSemanticTokens;

    void updateSemanticTokensLegendFromCapabilities(const QJsonObject& serverCapabilities);
    bool handleSemanticTokenNotificationOrRequest(const QString& rpcMethod, const QJsonObject& obj);
    bool handleSemanticTokenResponse(int id, const QJsonObject& obj);
    bool handleWorkspaceServerRequest(const QString& rpcMethod, const QJsonObject& obj);
    bool handleExecuteCommandResponse(int id, const QJsonObject& obj);
    static void parseClangdCompletionResponseForRequests(
        const QJsonObject& compResp,
        QVector<LspCompletionItem>* intoItems);

    void handleUnexpectedServerCrash(int exitCode);
    void resetSessionState(bool clearDocumentTexts);
    QString resolveEffectiveRootDir(const QString& candidateDir) const;
    bool ensureServerInitialized(const QString& rootDir);
    void stopServerProcess();
    void sendJsonRpc(const QJsonObject& payload);
    void flushPendingOutbound();
    void drainIncomingMessages();
    QJsonObject readResponseForId(int requestId, std::chrono::milliseconds timeout);
    void ensureCompileDbSourceIndexLoaded();
    void applyFallbackCompileDbOverride(const QString& normPath, const QString& sourceText);

    QProcess* m_process = nullptr;
    JsonRpcFramer m_framer;
    QVector<QByteArray> m_pendingOutboundFrames;
    bool m_handshakeSent = false;
    bool m_serverInitialized = false;
    QJsonObject m_serverCapabilities;
    bool m_stoppingProcess = false;
    int m_initializeRequestId = -1;
    int m_nextRequestId = 1;
    int m_documentVersion = 1;
    quint64 m_activeCompletionSeq = 0;
    int m_pendingCompletionRequestId = -1;
    QString m_activeDocumentUri;
    QString m_configuredWorkspaceRoot;
    QString m_configuredCompileCommandsDir;
    QString m_activeRootDir;
    QString m_activeCompileCommandsDir;
    QString m_cachedCompileDbJsonPath;
    QSet<QString> m_cachedCompileDbSources;
    QSet<QString> m_sentCompileDbOverrides;
    QHash<int, PendingCompletion> m_pendingCompletions;
    QHash<int, PendingHover> m_pendingHovers;
    QHash<int, PendingReferences> m_pendingReferences;
    QHash<int, PendingCodeAction> m_pendingCodeActions;
    QHash<int, LspCodeActionItem> m_pendingCodeResolves;
    QSet<int> m_pendingCompletionResolves;
    QHash<int, QString> m_pendingExecuteCommands;
    QVector<QJsonObject> m_capturedOutboundForTest;
    QHash<int, PendingInlayHint> m_pendingInlayHints;
    QHash<int, PendingSignatureHelp> m_pendingSignatureHelps;
    QHash<int, PendingHierarchyPrepare> m_pendingHierarchyPrepares;
    QHash<int, HierarchyExpandKind> m_pendingHierarchyExpands;
    QHash<int, PendingSemanticTokens> m_pendingSemanticTokens;
    QHash<QString, CachedSemanticTokens> m_semanticTokenCacheByFile;
    QHash<QString, QVector<LspRange>> m_latestInactiveRegions;
    QHash<QString, int> m_activeSemanticReqIdByFile;
    QHash<QString, quint64> m_latestSemanticGenByFile;
    LspSemanticTokensLegend m_semanticTokensLegend = LspSemanticTokensLegend::defaultClangdLegend();
    QHash<QString, int> m_activeInlayReqIdByFile;
    QHash<QString, quint64> m_latestInlayGenByFile;
    QHash<QString, int> m_activeSigReqIdByFile;
    QHash<QString, quint64> m_latestSigGenByFile;
    quint64 m_nextCodeActionSeq = 1;
    quint64 m_nextInlayHintGen = 1;
    quint64 m_nextSignatureHelpGen = 1;
    quint64 m_nextHierarchySeq = 1;
    quint64 m_nextSemanticTokensGen = 1;
    QHash<int, QJsonObject> m_completedResponses;
    QVector<int> m_completedResponseOrder;
    QHash<QString, int> m_openDocumentVersions;
    QHash<QString, QString> m_openDocumentTexts;
    QHash<QString, QVector<LspDiagnostic>> m_latestDiagnostics;
    QHash<QString, QJsonArray> m_latestRawDiagnostics;
    QElapsedTimer m_monotonicClock;
    QVector<qint64> m_crashTimestampsMs;
    QTimer* m_restartTimer = nullptr;
    QTimer* m_healthyTimer = nullptr;
    QString m_lastRestartRootDir;
    QString m_warnedUntrustedRoot;
    QSet<QString> m_loggedUntrustedRoots;
    int m_crashWindowMs = 60000;
    int m_maxCrashesInWindow = 3;
    int m_baseRestartBackoffMs = 500;
    int m_healthyUptimeResetMs = 30000;
    int m_consecutiveCrashes = 0;
    int m_restartCount = 0;
    bool m_circuitOpen = false;
    bool m_restartScheduled = false;
    bool m_captureOutboundForTest = false;
};

}  // namespace gridlock::core
