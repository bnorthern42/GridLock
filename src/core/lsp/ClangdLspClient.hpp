/**
 * @file ClangdLspClient.hpp
 * @brief Language Server Protocol (LSP) client and virtual-buffer C++ completion engine.
 *
 * Implements standard JSON-RPC 2.0 Content-Length framing over a persistent `clangd`
 * subprocess together with virtual source-line expression splicing and deterministic
 * C++ struct/STL scope analysis for conditional breakpoint autocomplete.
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
#include "ILspClient.hpp"
#include "LspHierarchyTypes.hpp"
#include "LspInlayHintTypes.hpp"
#include "LspSemanticTokenTypes.hpp"
#include "LspSignatureHelpTypes.hpp"
#include "WorkspaceEditApplier.hpp"

namespace gridlock::core {

/**
 * @class ClangdLspClient
 * @brief Persistent workspace-aware clangd JSON-RPC 2.0 client for diagnostics, navigation, refactoring, and completion.
 */
class ClangdLspClient : public ILspClient {
    Q_OBJECT

public:
    using LspDiagnostic = gridlock::core::LspDiagnostic;
    using LspLocation = gridlock::core::LspLocation;

    /**
     * @brief Returns the process-wide shared ClangdLspClient singleton instance.
     * @return Reference to the singleton ClangdLspClient.
     */
    static ClangdLspClient& instance();

    /**
     * @brief Constructs a ClangdLspClient instance.
     * @param parent Optional QObject owner.
     */
    explicit ClangdLspClient(QObject* parent = nullptr);

    /**
     * @struct LspCompletionItem
     * @brief Structured LSP completion proposal with kind badge and C++ type signature.
     */
    struct LspCompletionItem {
        QString label;      ///< Display and completion identifier (e.g., "coords", "size()").
        QString insertText; ///< Suffix text inserted into code editor or condition input.
        QString kindLabel;  ///< Kind category ("Field", "Method", "Variable", "Struct", "Keyword").
        QString detailType; ///< C++ type signature (e.g., "int", "double[5]", "float", "size_t").
        QVector<LspTextEdit> additionalTextEdits; ///< Optional side edits (e.g. auto-`#include` insertions).
        std::optional<LspTextEdit> textEdit;      ///< Optional explicit replacement range + text.
        bool isSnippet = false;                   ///< True when `insertText` uses TextMate/LSP snippet syntax.
        QString documentation = {};               ///< Extracted symbol/snippet documentation markdown or plaintext.
        QJsonObject rawLspItem = {};              ///< Raw `CompletionItem` JSON payload for `completionItem/resolve`.
        QString snippetName = {};                 ///< Human-readable snippet title.
        QString snippetVersion = {};              ///< Snippet version (`"1.0.0"`).
        QString snippetLanguage = {};             ///< Snippet language key (`"cpp"`, `"fortran"`, `"lua"`).
        QString snippetPackOrigin = {};           ///< Origin badge (`"Global"`, `"Workspace"`, `"snippets-<slug>.toml"`).
    };
    using CompletionEntry = LspCompletionItem;

    /**
     * @brief Sets the active workspace root directory and restarts `clangd` to isolate compilation DB state.
     * @param rootDir Canonical or absolute path to the active workspace root directory.
     */
    void setWorkspaceRoot(const QString& rootDir) override;

    // --- ILspClient polymorphic overrides ---
    [[nodiscard]] QString serverId() const override { return QStringLiteral("clangd"); }
    [[nodiscard]] bool supportsFile(const QString& filePath) const override {
        return isSupportedFile(filePath);
    }
    [[nodiscard]] QString fileLanguageId(const QString& filePath) const override {
        return languageIdForFile(filePath);
    }
    [[nodiscard]] bool isRunningForFile(const QString& filePath) const override {
        return (filePath.isEmpty() || isSupportedFile(filePath)) && isRunning();
    }
    [[nodiscard]] bool isInitializedForFile(const QString& filePath) const override {
        return (filePath.isEmpty() || isSupportedFile(filePath)) && isInitialized();
    }
    [[nodiscard]] QJsonObject serverCapabilitiesForFile(const QString& filePath) const override {
        return (filePath.isEmpty() || isSupportedFile(filePath)) ? m_serverCapabilities : QJsonObject{};
    }
    [[nodiscard]] QString activeWorkspaceRootForFile(const QString& /*filePath*/) const override {
        return !m_activeRootDir.isEmpty() ? m_activeRootDir : m_configuredWorkspaceRoot;
    }
    [[nodiscard]] bool supportsSemanticTokens() const override { return true; }
    void cancelRequestForFile(const QString& /*filePath*/, int requestId) override {
        (void)cancelRequest(requestId);
    }
    void shutdownClient() override { shutdown(); }
    int requestHoverAsync(const QString& filePath, const QString& sourceText,
                          int zeroBasedLine, int utf16Col, const QPoint& globalPos = QPoint()) override;
    int requestReferencesAsync(const QString& filePath, const QString& sourceText,
                               int zeroBasedLine, int utf16Col, bool includeDeclaration = true) override;
    quint64 requestSemanticTokensForFileAsync(const QString& filePath, const QString& sourceText) override {
        return requestSemanticTokensFullOrDeltaAsync(filePath, sourceText);
    }
    int resolveCodeActionForFileAsync(const QString& /*filePath*/, const LspCodeActionItem& item) override {
        return resolveCodeActionAsync(item);
    }
    int executeCommandForFileAsync(const QString& /*filePath*/, const QString& command,
                                   const QJsonArray& arguments = {}) override {
        return executeCommandAsync(command, arguments);
    }
    [[nodiscard]] LspWorkspaceEdit renameForFileSync(const QString& filePath, const QString& sourceText,
                                                     int zeroBasedLine, int utf16Col, const QString& newName,
                                                     int timeoutMs = 5000, QString* outError = nullptr) override;

    /**
     * @brief Configures an explicit directory containing `compile_commands.json` (empty restores auto-discovery).
     * @param dir Explicit directory path (or path to `compile_commands.json`), or empty string.
     */
    void setCompileCommandsDir(const QString& dir);

    /**
     * @brief Returns the explicitly configured `compile_commands.json` directory override, if any.
     */
    QString compileCommandsDir() const { return m_configuredCompileCommandsDir; }

    /**
     * @brief Resolves the configured `clangd` executable path and verifies it exists before spawning.
     * @param configuredPath Optional explicit executable path or binary name (empty reads ConfigManager).
     * @return Executable path if found and runnable, or empty string when unavailable.
     */
    static QString resolveClangdExecutable(const QString& configuredPath = QString());

    /**
     * @brief Dispatches a non-blocking `textDocument/completion` request on the real synced source document.
     * @param filePath Local file path of the opened translation unit or header.
     * @param sourceText Full current text of the editor buffer.
     * @param zeroBasedLine 0-based cursor line number.
     * @param zeroBasedCol 0-based cursor character offset.
     * @param triggerChar Optional trigger character (".", ">", ":") or empty for manual invocation.
     * @return Monotonic sequence number (> 0) matched against `completionReady`, or 0 on failure.
     */
    quint64 requestDocumentCompletionAsync(const QString& filePath,
                                           const QString& sourceText,
                                           int zeroBasedLine,
                                           int zeroBasedCol,
                                           const QString& triggerChar = QString());

    /**
     * @brief Dispatches a non-blocking spliced virtual-buffer `textDocument/completion` request for breakpoint conditions.
     * @param filePath Local file path of the active source file (for relative `#include` resolution).
     * @param sourceCode Full text of the active source document.
     * @param targetLineOneBased 1-based line number of the conditional breakpoint.
     * @param partialExpression Partial C/C++ condition expression typed by the user.
     * @return Monotonic sequence number (> 0) matched against `completionReady`, or 0 when clangd is unavailable.
     */
    quint64 requestVirtualCompletionAsync(const QString& filePath,
                                          const QString& sourceCode,
                                          int targetLineOneBased,
                                          const QString& partialExpression);

    /**
     * @brief Sends an LSP `$/cancelRequest` notification for @p requestId and drops any pending completion/hover waiter.
     * @param requestId JSON-RPC integer request ID to cancel.
     * @return True if @p requestId was valid (`> 0`) and a cancellation notification was dispatched/cleared.
     */
    bool cancelRequest(int requestId);

    /**
     * @brief Cancels any pending async completion matching @p completionSeq (or the active completion when `0`).
     */
    bool cancelCompletionSeq(quint64 completionSeq = 0);

    /** @brief Returns the active in-flight completion JSON-RPC request ID, or `-1` when idle. */
    int activePendingCompletionRequestId() const { return m_pendingCompletionRequestId; }

    /** @brief Returns true if JSON-RPC @p requestId is still tracked in `m_pendingCompletions`. */
    bool hasPendingCompletion(int requestId) const { return m_pendingCompletions.contains(requestId); }

    /**
     * @brief Dispatches a non-blocking `textDocument/hover` request and emits `hoverResultReceived` on reply.
     * @param filePath Local file path of the queried translation unit or header.
     * @param zeroBasedLine 0-based cursor line number.
     * @param zeroBasedCol 0-based cursor character offset.
     * @param globalPos Optional global screen coordinates forwarded in `hoverResultReceived`.
     * @return Monotonic JSON-RPC request ID (> 0), or 0 when the client is not initialized.
     */
    int requestHoverAsync(const QString& filePath,
                          int zeroBasedLine,
                          int zeroBasedCol,
                          const QPoint& globalPos = QPoint());

    /**
     * @brief Auto-discovers the directory containing `compile_commands.json` for a workspace or source file.
     *
     * Checks `explicitOverride` first when non-empty, then walks upward from `startPath`
     * inspecting `<dir>/builddir/compile_commands.json`, `<dir>/build/compile_commands.json`,
     * `<dir>/build_meson/compile_commands.json`, `<dir>/build_cmake/compile_commands.json`,
     * and `<dir>/compile_commands.json`.
     *
     * @param startPath File path or workspace root directory to begin searching from.
     * @param explicitOverride Optional explicit directory or file override taking highest precedence.
     * @return Canonical directory path containing `compile_commands.json`, or empty string if none exists.
     */
    static QString discoverCompileCommandsDir(const QString& startPath,
                                              const QString& explicitOverride = QString());

    /**
     * @brief Parses `-I`, `-isystem`, and `-D` preprocessor flags from `mpicxx -showme:compile` / `pkg-config` output.
     */
    static QStringList parseMpiCompileFlags(const QString& rawOutput);

    /**
     * @brief Returns cached C++23 + host MPI fallback compile flags for `clangd` `initializationOptions.fallbackFlags`.
     */
    static QStringList detectFallbackCompileFlags(const QString& workspaceRoot = QString());

    /**
     * @brief Returns the LSP `languageId` handled by `clangd` for `filePath` (`"c"`, `"cpp"`,
     *        `"objective-c"`, `"objective-cpp"`, or `"cuda"`), or empty string if unsupported.
     */
    static QString languageIdForFile(const QString& filePath);

    /**
     * @brief Returns true when `filePath` is a C/C++/ObjC/CUDA source or header handled by `clangd`.
     */
    static bool isSupportedFile(const QString& filePath) {
        return !languageIdForFile(filePath).isEmpty();
    }

    /**
     * @brief Synchronizes an open editor buffer with clangd via `textDocument/didOpen` or `textDocument/didChange`.
     * @param filePath Local file path of the translation unit or header.
     * @param sourceText Full current text of the editor buffer.
     */
    void syncDocument(const QString& filePath, const QString& sourceText) override;

    /**
     * @brief Closes an open document with clangd via `textDocument/didClose` and clears cached buffer state.
     * @param filePath Local file path of the closed translation unit or header.
     */
    void closeDocument(const QString& filePath) override;

    /**
     * @brief Returns true when `filePath` is currently tracked as open (`didOpen` sent, not yet closed).
     */
    bool isDocumentOpen(const QString& filePath) const;

    /**
     * @brief Returns the latest synchronized LSP document version for `filePath`, or 0 if not open.
     */
    int documentVersion(const QString& filePath) const override;

    /**
     * @brief Returns the most recently published diagnostics cached for `filePath`.
     * @param filePath Local file path to query.
     * @return Cached vector of LspDiagnostic records.
     */
    QVector<LspDiagnostic> cachedDiagnosticsForFile(const QString& filePath) const;

    /**
     * @brief Resolves detailed completions with kind and type metadata for expression at target line.
     * @param filePath Path to the active source file.
     * @param sourceCode Full text of the source file.
     * @param targetLineOneBased 1-based line number.
     * @param partialExpression Partial C/C++ condition or editor expression.
     * @param timeoutMs Timeout in milliseconds for LSP server response.
     * @return Ordered list of structured LspCompletionItem objects.
     */
    static QVector<LspCompletionItem> completeDetailedAtLine(
        const QString& filePath,
        const QString& sourceCode,
        int targetLineOneBased,
        const QString& partialExpression,
        std::chrono::milliseconds timeout = std::chrono::milliseconds(450));

    /**
     * @brief Parses a JSON-RPC `textDocument/publishDiagnostics` notification into LspDiagnostic records.
     * @param jsonMessage Raw JSON-RPC notification payload (with or without Content-Length header).
     * @return Vector of parsed LspDiagnostic entries with 1-based line numbers.
     */
    static QVector<LspDiagnostic> parsePublishDiagnostics(const QByteArray& jsonMessage);

    /**
     * @brief Analyzes C/C++ source code for compiler errors and warnings via clangd and AST rules.
     * @param sourceCode Full C/C++ source buffer text.
     * @param timeout Maximum wait time for live clangd diagnostics.
     * @return Vector of LspDiagnostic records.
     */
    QVector<LspDiagnostic> analyzeSourceDiagnostics(
        const QString& sourceCode,
        std::chrono::milliseconds timeout = std::chrono::milliseconds(2500));

    /**
     * @brief Queries rich symbol/type/Doxygen hover markdown at a source position via clangd and AST fallback.
     * @param sourceCode Full C/C++ source buffer text.
     * @param oneBasedLine 1-based line number of the hovered token.
     * @param zeroBasedColumn 0-based column offset of the hovered token.
     * @param timeout Maximum wait time for live clangd hover response.
     * @return Formatted Markdown hover card description.
     */
    QString requestHoverInfo(const QString& sourceCode, int oneBasedLine, int zeroBasedColumn,
                             std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    /**
     * @brief Resolves cross-file declaration/definition via `textDocument/definition` at 0-based coordinates.
     * @param filePath Local file path of the active document.
     * @param sourceText Current source text of `filePath`.
     * @param zeroBasedLine 0-based line number of the symbol usage.
     * @param zeroBasedCol 0-based character offset of the symbol usage.
     * @param timeout Maximum wait time for clangd JSON-RPC response.
     * @return Resolved LspLocation (canonical target `filePath`, 1-based `line`, 0-based `column`).
     */
    LspLocation findDefinition(const QString& filePath, const QString& sourceText,
                               int zeroBasedLine, int zeroBasedCol,
                               std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    /**
     * @brief Queries clangd's `textDocument/switchSourceHeader` extension for @p filePath.
     * @return Local filesystem path of the companion header/source, or empty string if unavailable.
     */
    QString switchSourceHeader(const QString& filePath,
                               std::chrono::milliseconds timeout = std::chrono::milliseconds(400));

    /**
     * @brief Resolves the declaration/definition location of the symbol in an inline buffer (1-based line).
     * @param sourceCode Full C/C++ source buffer text.
     * @param oneBasedLine 1-based line number of the symbol usage.
     * @param zeroBasedCol 0-based column offset of the symbol usage.
     * @param timeout Maximum wait time for live clangd response.
     * @return Resolved LspLocation (1-based line, 0-based column).
     */
    LspLocation findDefinition(const QString& sourceCode, int oneBasedLine, int zeroBasedCol,
                               std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    /**
     * @brief Finds cross-file symbol references via `textDocument/references` at 0-based coordinates.
     * @param filePath Local file path of the active document.
     * @param sourceText Current source text of `filePath`.
     * @param zeroBasedLine 0-based line number of the symbol.
     * @param zeroBasedCol 0-based character offset of the symbol.
     * @param timeout Maximum wait time for clangd JSON-RPC response.
     * @return Vector of LspLocation reference sites across opened/indexed translation units.
     */
    QVector<LspLocation> findReferences(const QString& filePath, const QString& sourceText,
                                        int zeroBasedLine, int zeroBasedCol,
                                        std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    /**
     * @brief Finds all reference locations of the symbol in an inline buffer (1-based line).
     * @param sourceCode Full C/C++ source buffer text.
     * @param oneBasedLine 1-based line number of the symbol.
     * @param zeroBasedCol 0-based column offset of the symbol.
     * @param timeout Maximum wait time for live clangd response.
     * @return Vector of LspLocation reference sites.
     */
    QVector<LspLocation> findReferences(const QString& sourceCode, int oneBasedLine, int zeroBasedCol,
                                        std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    /**
     * @brief Executes cross-file AST rename via `textDocument/rename` returning updated contents per file.
     * @param filePath Local file path of the active document.
     * @param sourceText Current source text of `filePath`.
     * @param zeroBasedLine 0-based line number of the symbol to rename.
     * @param zeroBasedCol 0-based character offset of the symbol to rename.
     * @param newName Replacement C++ identifier.
     * @param timeout Maximum wait time for clangd `WorkspaceEdit` response.
     * @return Map of canonical local file path to updated source code after applying `WorkspaceEdit`.
     */
    QHash<QString, QString> renameSymbol(const QString& filePath, const QString& sourceText,
                                         int zeroBasedLine, int zeroBasedCol,
                                         const QString& newName,
                                         std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    /** @brief Applies an LSP `WorkspaceEdit` JSON object (`documentChanges` preferred over `changes`) to @p inMemoryFiles or disk. */
    static QHash<QString, QString> applyWorkspaceEditJson(const QJsonObject& editRoot,
                                                          const QHash<QString, QString>& inMemoryFiles = {});

    /**
     * @brief Performs clangd AST `WorkspaceEdit` symbol renaming on a single source buffer (1-based line).
     * @param sourceCode Full C/C++ source buffer text.
     * @param oneBasedLine 1-based line number of the symbol to rename.
     * @param zeroBasedCol 0-based column offset of the symbol to rename.
     * @param newName Replacement C++ identifier.
     * @param timeout Maximum wait time for live clangd response.
     * @return Updated source code with all AST symbol references renamed while comments/strings remain untouched.
     */
    QString renameSymbolInSource(const QString& sourceCode, int oneBasedLine, int zeroBasedCol,
                                 const QString& newName,
                                 std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));

    /** @brief Returns the LSP `initialize` client capabilities advertised by `ClangdLspClient` (including `codeAction`). */
    static QJsonObject buildInitializeCapabilitiesJson();

    /**
     * @brief Queries `textDocument/codeAction` synchronously for @p range and overlapping diagnostics.
     */
    QVector<LspCodeActionItem> requestCodeActions(
        const QString& filePath,
        const QString& sourceText,
        const LspRange& range,
        const QVector<LspDiagnostic>& diagnostics = {},
        std::chrono::milliseconds timeout = std::chrono::milliseconds(800));

    /**
     * @brief Dispatches an asynchronous `textDocument/codeAction` request and emits `codeActionsReady`.
     */
    quint64 requestCodeActionsAsync(const QString& filePath,
                                    const QString& sourceText,
                                    const LspRange& range,
                                    const QVector<LspDiagnostic>& diagnostics = {},
                                    const QPoint& globalPos = QPoint(),
                                    const QStringList& onlyKinds = {}) override;

    /**
     * @brief Resolves a deferred `CodeAction` (`codeAction/resolve`) synchronously when `edit` was omitted.
     */
    LspCodeActionItem resolveCodeAction(
        const LspCodeActionItem& item,
        std::chrono::milliseconds timeout = std::chrono::milliseconds(800));

    /**
     * @brief Dispatches an asynchronous `codeAction/resolve` request and emits `codeActionResolved`.
     */
    int resolveCodeActionAsync(const LspCodeActionItem& item);
    /// @brief Sends an async `completionItem/resolve` request for deferred documentation/detail.
    int resolveCompletionItemAsync(const QJsonObject& rawCompletionItem);

    /**
     * @brief Dispatches an asynchronous `workspace/executeCommand` request (e.g. `clangd.applyTweak`).
     * @return JSON-RPC request ID (`> 0`), or `0` if the server is unavailable.
     */
    int executeCommandAsync(const QString& command, const QJsonArray& arguments = {});

    /** @brief Enables or disables in-memory outbound JSON-RPC message capture for offline protocol tests. */
    void setOutboundCaptureEnabledForTest(bool enabled);

    /** @brief Drains and returns outbound JSON-RPC payloads captured while test capture mode was enabled. */
    [[nodiscard]] QVector<QJsonObject> takeCapturedOutboundMessagesForTest();

    /**
     * @brief Dispatches an asynchronous `textDocument/inlayHint` request for @p visibleRange, cancelling
     *        any older in-flight inlay-hint request for @p filePath.
     * @return Monotonic request generation (`> 0`), or `0` if unavailable.
     */
    quint64 requestInlayHintsAsync(const QString& filePath,
                                   const QString& sourceText,
                                   const LspRange& visibleRange);

    /** @brief Cancels any in-flight `textDocument/inlayHint` request for @p filePath and advances its generation. */
    bool cancelInlayHintsForFile(const QString& filePath);

    /** @brief Returns the latest monotonic inlay-hint generation issued for @p filePath (`0` if none). */
    quint64 latestInlayHintGeneration(const QString& filePath) const;

    /** @brief Returns true if JSON-RPC @p requestId is currently tracked in `m_pendingInlayHints`. */
    bool hasPendingInlayHint(int requestId) const { return m_pendingInlayHints.contains(requestId); }

    /**
     * @brief Test hook registering an in-flight inlay-hint waiter (cancelling any prior waiter for @p filePath)
     *        so offline framing tests can verify stale-generation cancellation via `processRawOutput()`.
     */
    int registerPendingInlayHintForTest(const QString& filePath,
                                        const LspRange& visibleRange,
                                        quint64* outGeneration = nullptr);

    /**
     * @brief Dispatches an asynchronous `textDocument/signatureHelp` request, cancelling any
     *        older in-flight signature-help request for @p filePath.
     */
    quint64 requestSignatureHelpAsync(
        const QString& filePath,
        const QString& sourceText,
        const LspPosition& position,
        LspSignatureTriggerKind triggerKind,
        const QString& triggerCharacter = QString(),
        bool isRetrigger = false,
        const std::optional<LspSignatureHelp>& activeSignatureHelp = std::nullopt);

    /** @brief Cancels any in-flight `textDocument/signatureHelp` request for @p filePath. */
    bool cancelSignatureHelpForFile(const QString& filePath);

    /** @brief Dispatches `textDocument/prepareCallHierarchy` and emits `callHierarchyPrepared`. */
    quint64 prepareCallHierarchyAsync(const QString& filePath,
                                      const QString& sourceText,
                                      const LspPosition& position);
    /** @brief Dispatches `callHierarchy/incomingCalls` and emits `callHierarchyIncomingReady`. */
    int requestCallHierarchyIncomingAsync(const LspCallHierarchyItem& item);
    /** @brief Dispatches `callHierarchy/outgoingCalls` and emits `callHierarchyOutgoingReady`. */
    int requestCallHierarchyOutgoingAsync(const LspCallHierarchyItem& item);

    /** @brief Dispatches `textDocument/prepareTypeHierarchy` and emits `typeHierarchyPrepared`. */
    quint64 prepareTypeHierarchyAsync(const QString& filePath,
                                      const QString& sourceText,
                                      const LspPosition& position);
    /** @brief Dispatches `typeHierarchy/supertypes` and emits `typeHierarchySupertypesReady`. */
    int requestTypeHierarchySupertypesAsync(const LspTypeHierarchyItem& item);
    /** @brief Dispatches `typeHierarchy/subtypes` and emits `typeHierarchySubtypesReady`. */
    int requestTypeHierarchySubtypesAsync(const LspTypeHierarchyItem& item);

    /** @brief Dispatches `semanticTokens/full/delta` when a `previousResultId` is cached, else `semanticTokens/full`. */
    quint64 requestSemanticTokensFullOrDeltaAsync(const QString& filePath, const QString& sourceText);
    /** @brief Dispatches `textDocument/semanticTokens/full` and emits `semanticTokensReady`. */
    quint64 requestSemanticTokensFullAsync(const QString& filePath, const QString& sourceText);
    /** @brief Dispatches `textDocument/semanticTokens/full/delta` against `previousResultId`. */
    quint64 requestSemanticTokensDeltaAsync(const QString& filePath,
                                            const QString& sourceText,
                                            const QString& previousResultId = QString());
    /** @brief Dispatches `textDocument/semanticTokens/range` for `range` and emits `semanticTokensReady`. */
    quint64 requestSemanticTokensRangeAsync(const QString& filePath,
                                            const QString& sourceText,
                                            const LspRange& range);
    /** @brief Returns the active `LspSemanticTokensLegend` negotiated during `initialize`. */
    [[nodiscard]] const LspSemanticTokensLegend& semanticTokensLegend() const noexcept {
        return m_semanticTokensLegend;
    }
    /** @brief Overrides the active `LspSemanticTokensLegend` (for deterministic offline protocol tests). */
    void setSemanticTokensLegend(LspSemanticTokensLegend legend) {
        m_semanticTokensLegend = std::move(legend);
    }
    /** @brief Returns the latest `textDocument/inactiveRegions` ranges cached for `filePath`. */
    [[nodiscard]] QVector<LspRange> cachedInactiveRegionsForFile(const QString& filePath) const;

    /**
     * @brief Terminates any active clangd background process cleanly on destruction.
     */
    ~ClangdLspClient() override;

    /// Shuts down any running clangd background process immediately while QCoreApplication is alive.
    void shutdown() { stopServerProcess(); }
    /// Explicitly starts `clangd` for `rootDir`, resetting any crash-backoff circuit breaker state.
    bool start(const QString& rootDir = QString());
    /// Stops any running `clangd` instance, clears crash-backoff state, and restarts cleanly.
    bool restart();
    /// Returns the total number of explicit `restart()` invocations in this process lifetime.
    int restartCount() const { return m_restartCount; }
    /// Configures crash-backoff limits (`maxCrashesInWindow`, `windowMs`, `baseBackoffMs`, `healthyResetMs`).
    void setCrashBackoffPolicy(int maxCrashesInWindow, int windowMs, int baseBackoffMs, int healthyResetMs = 30000);
    /// Returns true when repeated crashes opened the circuit breaker and halted automatic restarts.
    bool isCircuitOpen() const { return m_circuitOpen; }
    /// Returns true when a delayed single-shot crash-recovery restart timer is currently pending.
    bool isRestartScheduled() const { return m_restartScheduled; }
    /// Returns the number of consecutive crashes since the last healthy uptime reset or manual restart.
    int consecutiveCrashCount() const { return m_consecutiveCrashes; }
    /// Returns the backoff delay (ms) scheduled for the current consecutive crash count.
    int currentBackoffDelayMs() const;
    /// Returns true when the underlying clangd child process is currently running.
    bool isRunning() const override { return m_process && m_process->state() != QProcess::NotRunning; }
    /// Returns true after the LSP server's `initialize` capabilities response has been received.
    bool isInitialized() const { return m_serverInitialized; }
    /// Returns the raw negotiated LSP `initialize` `result.capabilities` JSON object.
    const QJsonObject& serverCapabilities() const { return m_serverCapabilities; }
    /// Returns current unconsumed byte count inside the bounded incoming JSON-RPC stream framer.
    qsizetype bufferedBytes() const { return m_framer.bufferedBytes(); }
    /// Returns OS process ID of the active clangd subprocess, or 0 when not running.
    qint64 serverProcessId() const { return isRunning() ? m_process->processId() : 0; }

    /**
     * @brief Feeds raw `Content-Length` framed stdout bytes through the unified LSP message dispatcher.
     *
     * Used directly by `QProcess::readyReadStandardOutput` and exposed for deterministic offline
     * protocol tests without requiring a live `clangd` subprocess.
     */
    void processRawOutput(const QByteArray& data);

    /**
     * @brief Splices a partial C++ condition expression into sourceCode right before targetLineOneBased.
     */
    static QString buildVirtualCompletionDocument(const QString& sourceCode,
                                                  int targetLineOneBased,
                                                  const QString& partialExpression,
                                                  int* outZeroBasedLine,
                                                  int* outZeroBasedCharacter);

    /**
     * @brief Serializes a JSON-RPC 2.0 payload into an HTTP-style `Content-Length` LSP frame.
     */
    static QByteArray encodeLspMessage(const QJsonObject& payload);

    /**
     * @brief Resolves member and symbol completions for partialExpression at targetLineOneBased.
     */
    QStringList completeExpressionAtLine(const QString& filePath,
                                         const QString& sourceCode,
                                         int targetLineOneBased,
                                         const QString& partialExpression,
                                         std::chrono::milliseconds timeout = std::chrono::milliseconds(450));

    /**
     * @brief Performs fast structural C++ AST/scope analysis for structs, nested structs, and STL containers.
     */
    static QStringList analyzeInScopeCompletions(const QString& sourceCode,
                                                 int targetLineOneBased,
                                                 const QString& partialExpression);

signals:
    /**
     * @brief Emitted whenever clangd publishes compiler diagnostics (`textDocument/publishDiagnostics`).
     * @param filePath Canonical local file path for the diagnosed translation unit or header.
     * @param diagnostics Structured 1-based line / 0-based column diagnostic list.
     */
    void diagnosticsPublished(const QString& filePath,
                              const QVector<gridlock::core::LspDiagnostic>& diagnostics);

    /**
     * @brief Emitted asynchronously when a `requestDocumentCompletionAsync` response arrives from `clangd`.
     * @param requestSeq Monotonic request sequence identifier returned by `requestDocumentCompletionAsync`.
     * @param filePath Canonical local file path of the completed translation unit.
     * @param items Structured completion candidates with accurate C++ member/return types.
     */
    void completionReady(quint64 requestSeq,
                         const QString& filePath,
                         const QVector<gridlock::core::ClangdLspClient::LspCompletionItem>& items);

    /**
     * @brief Emitted asynchronously when a `requestHoverAsync` response arrives from `clangd`.
     * @param markdown Extracted Markdown/plaintext hover documentation.
     * @param globalPos Screen coordinates associated with the originating hover request.
     */
    void hoverResultReceived(const QString& markdown, const QPoint& globalPos);

    /**
     * @brief Emitted asynchronously when a `requestCodeActionsAsync` response arrives (or local fallback resolves).
     */
    void codeActionsReady(quint64 requestSeq,
                          const QString& filePath,
                          const QVector<gridlock::core::LspCodeActionItem>& actions,
                          const QPoint& globalPos);

    /**
     * @brief Emitted asynchronously when a `resolveCodeActionAsync` (`codeAction/resolve`) response arrives.
     */
    void codeActionResolved(int requestId,
                            const gridlock::core::LspCodeActionItem& resolvedAction);
    void completionItemResolved(int requestId,
                                const QString& documentation,
                                const QString& detail);

    /**
     * @brief Emitted when a `workspace/executeCommand` request completes.
     */
    void commandExecuted(int requestId, const QString& command, bool success, const QString& errorMessage);

    /**
     * @brief Emitted after handling a server-to-client `workspace/applyEdit` request.
     */
    void workspaceEditApplied(const QString& label,
                              const QStringList& modifiedFiles,
                              const QStringList& modifiedDiskFiles,
                              bool success,
                              const QString& errorMessage);

    /**
     * @brief Emitted when a non-stale `textDocument/inlayHint` response arrives for @p filePath.
     */
    void inlayHintsReady(quint64 generation,
                         const QString& filePath,
                         const gridlock::core::LspRange& requestedRange,
                         const QVector<gridlock::core::LspInlayHint>& hints);

    /**
     * @brief Emitted when the LSP server sends `workspace/inlayHint/refresh`.
     */
    void inlayHintRefreshRequested();

    /**
     * @brief Emitted when a non-stale `textDocument/signatureHelp` response arrives for @p filePath.
     */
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

    /**
     * @brief Emitted when malformed, oversized, or corrupted JSON-RPC framing is rejected.
     */
    void protocolError(const QString& message);

    /**
     * @brief Emitted when the active clangd child process crashes or exits unexpectedly.
     */
    void serverExitedUnexpectedly(int exitCode);

    /**
     * @brief Emitted when repeated crashes disable automatic `clangd` restarts or trigger backoff warnings.
     */
    void serverStatusWarning(const QString& message);

private:
    static constexpr int kMaxCachedResponses = 128;

    struct PendingCompletion {
        quint64 seq = 0;  ///< Monotonic completion sequence number.
        QString filePath; ///< Canonical local file path for the request.
    };

    struct PendingHover {
        QString filePath; ///< Canonical local file path associated with the async hover query.
        QPoint globalPos; ///< Global screen anchor associated with the async hover query.
    };

    struct PendingReferences {
        QString filePath; ///< Canonical local file path associated with the async references query.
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

    struct PendingHierarchyPrepare {
        QString filePath;
        quint64 seq = 0;
        bool isTypeHierarchy = false;
    };

    enum class HierarchyExpandKind : uint8_t {
        IncomingCalls = 0,
        OutgoingCalls = 1,
        Supertypes = 2,
        Subtypes = 3,
    };

    struct PendingSemanticTokens {
        QString filePath;
        QString sourceText;
        quint64 generation = 0;
        LspRange range{};
        bool isDelta = false;
        bool isRange = false;
    };

    struct CachedSemanticTokens {
        QString resultId;
        QVector<uint32_t> rawData;
    };

    void updateSemanticTokensLegendFromCapabilities(const QJsonObject& serverCapabilities);
    bool handleSemanticTokenNotificationOrRequest(const QString& rpcMethod, const QJsonObject& obj);
    bool handleSemanticTokenResponse(int id, const QJsonObject& obj);
    bool handleWorkspaceServerRequest(const QString& rpcMethod, const QJsonObject& obj);
    bool handleExecuteCommandResponse(int id, const QJsonObject& obj);
    static void parseClangdCompletionResponseForRequests(
        const QJsonObject& compResp,
        QVector<LspCompletionItem>* intoItems);

    /**
     * @brief Records an unexpected process crash, applying exponential backoff or opening the circuit breaker.
     */
    void handleUnexpectedServerCrash(int exitCode);

    /**
     * @brief Resets transient protocol/session state after a crash or explicit server teardown.
     */
    void resetSessionState(bool clearDocumentTexts);

    /**
     * @brief Resolves the canonical clangd root directory, staying anchored to any configured workspace root.
     */
    QString resolveEffectiveRootDir(const QString& candidateDir) const;

    /**
     * @brief Ensures the background clangd QProcess is started and LSP-initialized for `rootDir`.
     */
    bool ensureServerInitialized(const QString& rootDir);

    /**
     * @brief Gracefully stops and deallocates any running clangd child process.
     */
    void stopServerProcess();

    /**
     * @brief Sends a JSON-RPC payload over the clangd stdin pipe.
     */
    void sendJsonRpc(const QJsonObject& payload);

    /**
     * @brief Flushes any queued JSON-RPC frames once the clangd QProcess transitions to Running.
     */
    void flushPendingOutbound();

    /**
     * @brief Drains complete Content-Length JSON-RPC frames from stdout, caching responses and emitting diagnostics.
     */
    void drainIncomingMessages();

    /**
     * @brief Waits for and parses the JSON-RPC response matching requestId from clangd stdout.
     */
    QJsonObject readResponseForId(int requestId, std::chrono::milliseconds timeout);

    /**
     * @brief Loads and caches canonical translation-unit paths from the active `compile_commands.json`.
     */
    void ensureCompileDbSourceIndexLoaded();

    /**
     * @brief Supplies fallback MPI/OpenMP flags via `workspace/didChangeConfiguration` when an open
     *        translation unit is absent from `compile_commands.json` so clangd avoids false missing-header errors.
     */
    void applyFallbackCompileDbOverride(const QString& normPath, const QString& sourceText);

    QProcess* m_process = nullptr;                        ///< Persistent clangd stdio child process.
    JsonRpcFramer m_framer;                               ///< Bounded accumulator for incoming Content-Length frames.
    QVector<QByteArray> m_pendingOutboundFrames;          ///< Outbound LSP frames queued while clangd is starting.
    bool m_handshakeSent = false;                         ///< True after initialize/initialized handshake is queued or sent.
    bool m_serverInitialized = false;                     ///< True after server capabilities reply to `initialize` arrives.
    QJsonObject m_serverCapabilities;                     ///< Negotiated server capabilities from `initialize` reply.
    bool m_stoppingProcess = false;                       ///< Guards intentional shutdown from triggering unexpected-exit signals.
    int m_initializeRequestId = -1;                       ///< JSON-RPC `id` of the active `initialize` request.
    int m_nextRequestId = 1;                              ///< Monotonically increasing JSON-RPC request identifier.
    int m_documentVersion = 1;                            ///< Monotonically increasing document version counter.
    quint64 m_activeCompletionSeq = 0;                    ///< Monotonically increasing async completion sequence ID.
    int m_pendingCompletionRequestId = -1;                ///< JSON-RPC `id` of in-flight completion request (or -1).
    QString m_activeDocumentUri;                          ///< URI of the temporary virtual completion document.
    QString m_configuredWorkspaceRoot;                    ///< Explicitly configured workspace root directory.
    QString m_configuredCompileCommandsDir;               ///< Explicitly configured `--compile-commands-dir` override.
    QString m_activeRootDir;                              ///< Active workspace root passed to `initialize`.
    QString m_activeCompileCommandsDir;                   ///< Active `--compile-commands-dir` directory (empty if none).
    QString m_cachedCompileDbJsonPath;                    ///< Path to parsed `compile_commands.json` for `m_cachedCompileDbSources`.
    QSet<QString> m_cachedCompileDbSources;               ///< Canonical paths listed in active `compile_commands.json`.
    QSet<QString> m_sentCompileDbOverrides;               ///< Files sent `compilationDatabaseChanges` in current session.
    QHash<int, PendingCompletion> m_pendingCompletions;    ///< In-flight async completion requests keyed by JSON-RPC `id`.
    QHash<int, PendingHover> m_pendingHovers;              ///< In-flight async hover requests keyed by JSON-RPC `id`.
    QHash<int, PendingReferences> m_pendingReferences;     ///< In-flight async references requests keyed by JSON-RPC `id`.
    QHash<int, PendingCodeAction> m_pendingCodeActions;    ///< In-flight async codeAction requests keyed by JSON-RPC `id`.
    QHash<int, LspCodeActionItem> m_pendingCodeResolves;   ///< In-flight async codeAction/resolve requests keyed by `id`.
    QSet<int> m_pendingCompletionResolves;                 ///< In-flight async completionItem/resolve request IDs.
    QHash<int, QString> m_pendingExecuteCommands;          ///< In-flight `workspace/executeCommand` requests keyed by `id`.
    QVector<QJsonObject> m_capturedOutboundForTest;        ///< Captured outbound JSON-RPC payloads for unit tests.
    QHash<int, PendingInlayHint> m_pendingInlayHints;      ///< In-flight async inlayHint requests keyed by JSON-RPC `id`.
    QHash<int, PendingSignatureHelp> m_pendingSignatureHelps; ///< In-flight async signatureHelp requests keyed by `id`.
    QHash<int, PendingHierarchyPrepare> m_pendingHierarchyPrepares; ///< In-flight prepareCall/TypeHierarchy requests.
    QHash<int, HierarchyExpandKind> m_pendingHierarchyExpands;      ///< In-flight incoming/outgoing/super/subtype requests.
    QHash<int, PendingSemanticTokens> m_pendingSemanticTokens;      ///< In-flight semanticTokens/{full,delta,range} requests.
    QHash<QString, CachedSemanticTokens> m_semanticTokenCacheByFile; ///< Per-file last `resultId` + raw 5-tuple stream.
    QHash<QString, QVector<LspRange>> m_latestInactiveRegions;      ///< Cached `textDocument/inactiveRegions` per file.
    QHash<QString, int> m_activeSemanticReqIdByFile;       ///< Active in-flight semanticTokens request ID per file.
    QHash<QString, quint64> m_latestSemanticGenByFile;     ///< Latest monotonic semanticTokens generation per file.
    LspSemanticTokensLegend m_semanticTokensLegend = LspSemanticTokensLegend::defaultClangdLegend();
    QHash<QString, int> m_activeInlayReqIdByFile;          ///< Active in-flight inlayHint JSON-RPC `id` per canonical file.
    QHash<QString, quint64> m_latestInlayGenByFile;        ///< Latest monotonic inlayHint generation per canonical file.
    QHash<QString, int> m_activeSigReqIdByFile;            ///< Active in-flight signatureHelp JSON-RPC `id` per canonical file.
    QHash<QString, quint64> m_latestSigGenByFile;          ///< Latest monotonic signatureHelp generation per canonical file.
    quint64 m_nextCodeActionSeq = 1;                      ///< Monotonic async codeAction sequence counter.
    quint64 m_nextInlayHintGen = 1;                       ///< Monotonic async inlayHint generation counter.
    quint64 m_nextSignatureHelpGen = 1;                   ///< Monotonic async signatureHelp generation counter.
    quint64 m_nextHierarchySeq = 1;                       ///< Monotonic async hierarchy prepare sequence counter.
    quint64 m_nextSemanticTokensGen = 1;                  ///< Monotonic async semanticTokens generation counter.
    QHash<int, QJsonObject> m_completedResponses;          ///< Bounded cache of completed JSON-RPC responses indexed by `id`.
    QVector<int> m_completedResponseOrder;                ///< Insertion order for evicting stale `m_completedResponses` entries.
    QHash<QString, int> m_openDocumentVersions;            ///< Tracks open document URI -> latest LSP version number.
    QHash<QString, QString> m_openDocumentTexts;           ///< Tracks canonical local file path -> latest synced buffer text.
    QHash<QString, QVector<LspDiagnostic>> m_latestDiagnostics; ///< Cached diagnostics per canonical local file path.
    QHash<QString, QJsonArray> m_latestRawDiagnostics;     ///< Cached raw LSP diagnostic JSON arrays per canonical file path.
    QElapsedTimer m_monotonicClock;                       ///< Monotonic clock for rolling crash-window accounting.
    QVector<qint64> m_crashTimestampsMs;                  ///< Monotonic timestamps of recent unexpected crashes.
    QTimer* m_restartTimer = nullptr;                     ///< Single-shot exponential backoff restart timer.
    QTimer* m_healthyTimer = nullptr;                     ///< Single-shot healthy-uptime timer resetting crash counters.
    QString m_lastRestartRootDir;                         ///< Last workspace root used for scheduled crash restarts.
    int m_crashWindowMs = 60000;                          ///< Rolling crash accounting window (default 60 s).
    int m_maxCrashesInWindow = 3;                         ///< Crash threshold opening the circuit breaker (default 3).
    int m_baseRestartBackoffMs = 500;                     ///< Initial exponential restart backoff delay (default 500 ms).
    int m_healthyUptimeResetMs = 30000;                   ///< Healthy uptime required to reset crash counters (default 30 s).
    int m_consecutiveCrashes = 0;                         ///< Consecutive crash count since last healthy reset / restart.
    int m_restartCount = 0;                               ///< Cumulative explicit `restart()` invocation count.
    bool m_circuitOpen = false;                           ///< True when auto-restarts are halted after repeated crashes.
    bool m_restartScheduled = false;                      ///< True while `m_restartTimer` is armed.
    bool m_captureOutboundForTest = false;                ///< True when outbound JSON-RPC payloads are recorded for tests.
};

}  // namespace gridlock::core
