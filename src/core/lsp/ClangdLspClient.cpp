/**
 * @file ClangdLspClient.cpp
 * @brief Implementation of the ClangdLspClient JSON-RPC 2.0 completion client and AST scope analyzer.
 *
 * Manages a persistent `clangd` child process speaking standard LSP Content-Length JSON-RPC 2.0
 * frames over stdio, splices unsaved breakpoint predicate expressions into virtual C++ documents,
 * and merges structural C++ struct/STL scope completions for deterministic sub-millisecond fallback.
 */

#include "ClangdLspClient.hpp"
#include "ClangdConfigGenerator.hpp"
#include "ClangdLspScopeAnalyzer.hpp"
#include "ClangdLspTextHelpers.hpp"
#include "../managers/ConfigManager.hpp"
#include "../utils/ErrorLog.hpp"

#include <algorithm>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace gridlock::core {

/**
 * @brief Returns the shared process-wide ClangdLspClient singleton.
 * @return Singleton reference.
 */
ClangdLspClient& ClangdLspClient::instance() {
    static ClangdLspClient s_instance;
    static const bool s_postRoutineRegistered = []() {
        qAddPostRoutine([]() { ClangdLspClient::instance().shutdown(); });
        return true;
    }();
    (void)s_postRoutineRegistered;
    return s_instance;
}

ClangdLspClient::ClangdLspClient(QObject* parent) : ILspClient(parent) {
    m_monotonicClock.start();
    connect(this, &ClangdLspClient::codeActionsReady, this, &ILspClient::lspCodeActionsReady);
    connect(this, &ClangdLspClient::codeActionResolved, this, &ILspClient::lspCodeActionResolved);
    connect(this, &ClangdLspClient::commandExecuted, this, &ILspClient::lspCommandExecuted);
    connect(this, &ClangdLspClient::workspaceEditApplied, this, &ILspClient::lspWorkspaceEditApplied);
    if (QCoreApplication::instance()) {
        QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this]() {
            stopServerProcess();
        });
    }
    m_restartTimer = new QTimer(this);
    m_restartTimer->setSingleShot(true);
    QObject::connect(m_restartTimer, &QTimer::timeout, this, [this]() {
        m_restartScheduled = false;
        if (m_circuitOpen || m_stoppingProcess || (m_process && m_process->state() != QProcess::NotRunning)) return;
        const QString root = !m_lastRestartRootDir.isEmpty() ? m_lastRestartRootDir
                             : (!m_configuredWorkspaceRoot.isEmpty() ? m_configuredWorkspaceRoot : QDir::currentPath());
        (void)ensureServerInitialized(root);
    });
    m_healthyTimer = new QTimer(this);
    m_healthyTimer->setSingleShot(true);
    QObject::connect(m_healthyTimer, &QTimer::timeout, this, [this]() {
        if (isRunning()) { m_consecutiveCrashes = 0; m_crashTimestampsMs.clear(); }
    });
}

void ClangdLspClient::setCrashBackoffPolicy(int maxCrashesInWindow, int windowMs, int baseBackoffMs, int healthyResetMs) {
    m_maxCrashesInWindow = (std::max)(1, maxCrashesInWindow);
    m_crashWindowMs = (std::max)(50, windowMs);
    m_baseRestartBackoffMs = (std::max)(1, baseBackoffMs);
    m_healthyUptimeResetMs = (std::max)(10, healthyResetMs);
}

int ClangdLspClient::currentBackoffDelayMs() const {
    if (m_consecutiveCrashes <= 0) return 0;
    return (std::max)(1, m_baseRestartBackoffMs << std::clamp(m_consecutiveCrashes - 1, 0, 3));
}

bool ClangdLspClient::start(const QString& rootDir) {
    m_circuitOpen = false; m_consecutiveCrashes = 0; m_crashTimestampsMs.clear(); m_restartScheduled = false;
    if (m_restartTimer) m_restartTimer->stop();
    const QString targetRoot = !rootDir.trimmed().isEmpty() ? rootDir.trimmed()
                               : (!m_lastRestartRootDir.isEmpty() ? m_lastRestartRootDir
                                  : (!m_configuredWorkspaceRoot.isEmpty() ? m_configuredWorkspaceRoot : QDir::currentPath()));
    m_lastRestartRootDir = targetRoot;
    return ensureServerInitialized(targetRoot);
}

bool ClangdLspClient::restart() {
    ++m_restartCount;
    const QHash<QString, QString> docs = m_openDocumentTexts;
    const QString targetRoot = !m_activeRootDir.isEmpty() ? m_activeRootDir
                               : (!m_lastRestartRootDir.isEmpty() ? m_lastRestartRootDir
                                  : (!m_configuredWorkspaceRoot.isEmpty() ? m_configuredWorkspaceRoot : QDir::currentPath()));
    stopServerProcess();
    m_openDocumentTexts = docs;
    m_circuitOpen = false; m_consecutiveCrashes = 0; m_crashTimestampsMs.clear();
    m_lastRestartRootDir = targetRoot;
    return ensureServerInitialized(targetRoot);
}

void ClangdLspClient::handleUnexpectedServerCrash(int exitCode) {
    if (m_healthyTimer) m_healthyTimer->stop();
    if (!m_activeRootDir.isEmpty()) m_lastRestartRootDir = m_activeRootDir;
    else if (m_lastRestartRootDir.isEmpty()) m_lastRestartRootDir = !m_configuredWorkspaceRoot.isEmpty() ? m_configuredWorkspaceRoot : QDir::currentPath();
    resetSessionState(false);
    const qint64 nowMs = m_monotonicClock.isValid() ? m_monotonicClock.elapsed() : 0;
    while (!m_crashTimestampsMs.isEmpty() && m_crashTimestampsMs.first() < (nowMs - m_crashWindowMs)) m_crashTimestampsMs.removeFirst();
    m_crashTimestampsMs.append(nowMs);
    ++m_consecutiveCrashes;
    const bool tripCircuit = (m_crashTimestampsMs.size() >= m_maxCrashesInWindow);
    glLogWarn("lsp", QStringLiteral("clangd exited unexpectedly"),
              QStringLiteral("exitCode=%1 crashes=%2 circuitOpen=%3")
                  .arg(exitCode)
                  .arg(m_consecutiveCrashes)
                  .arg(tripCircuit));
    QString warningMsg;
    if (tripCircuit) {
        m_circuitOpen = true; m_restartScheduled = false;
        if (m_restartTimer) m_restartTimer->stop();
        warningMsg = QStringLiteral("clangd disabled after repeated crashes; use Restart LSP to retry");
        qWarning() << "[clangd LSP]" << warningMsg;
    } else {
        m_restartScheduled = true;
        if (m_restartTimer) m_restartTimer->start(currentBackoffDelayMs());
    }
    emit serverExitedUnexpectedly(exitCode);
    if (tripCircuit) {
        emit serverStatusWarning(warningMsg);
    }
}

/**
 * @brief Shuts down any running clangd background process when destroyed.
 */
ClangdLspClient::~ClangdLspClient() {
    if (QCoreApplication::instance()) {
        stopServerProcess();
    } else {
        // QCoreApplication has already been destroyed during static teardown; avoid touching QProcess.
        m_process = nullptr;
    }
}

void ClangdLspClient::resetSessionState(bool clearDocumentTexts) {
    m_handshakeSent = false;
    m_serverInitialized = false;
    m_serverCapabilities = QJsonObject{};
    m_initializeRequestId = -1;
    m_framer.clear();
    m_pendingOutboundFrames.clear();
    m_activeDocumentUri.clear();
    m_pendingCompletions.clear();
    m_pendingHovers.clear();
    m_pendingReferences.clear();
    m_pendingCodeActions.clear();
    m_pendingCodeResolves.clear();
    m_pendingCompletionResolves.clear();
    m_pendingExecuteCommands.clear();
    m_pendingInlayHints.clear();
    m_pendingSignatureHelps.clear();
    m_pendingHierarchyPrepares.clear();
    m_pendingHierarchyExpands.clear();
    m_pendingSemanticTokens.clear();
    m_semanticTokenCacheByFile.clear();
    m_activeSemanticReqIdByFile.clear();
    m_activeInlayReqIdByFile.clear();
    m_activeSigReqIdByFile.clear();
    m_pendingCompletionRequestId = -1;
    m_completedResponses.clear();
    m_completedResponseOrder.clear();
    m_openDocumentVersions.clear();
    m_sentCompileDbOverrides.clear();
    if (clearDocumentTexts) {
        m_activeRootDir.clear();
        m_activeCompileCommandsDir.clear();
        m_cachedCompileDbJsonPath.clear();
        m_cachedCompileDbSources.clear();
        m_openDocumentTexts.clear();
        m_latestInactiveRegions.clear();
    }
}

/**
 * @brief Gracefully stops and deallocates any running clangd child process.
 *
 * Disconnects readyRead slots first, closes stdin, terminates the OS child process,
 * and clears cached document version state so subsequent workspaces start cleanly.
 */
void ClangdLspClient::stopServerProcess() {
    m_stoppingProcess = true;
    m_restartScheduled = false;
    if (m_restartTimer) m_restartTimer->stop();
    if (m_healthyTimer) m_healthyTimer->stop();
    if (m_process) {
        m_process->disconnect(this);
        if (m_process->state() != QProcess::NotRunning) {
            if (m_process->isOpen() && m_process->isWritable()) {
                m_process->closeWriteChannel();
            }
            m_process->kill();
            m_process->waitForFinished(1000);
        }
        delete m_process;
        m_process = nullptr;
    }
    resetSessionState(true);
    m_stoppingProcess = false;
}

QString ClangdLspClient::resolveClangdExecutable(const QString& configuredPath) {
    QString candidate = configuredPath.trimmed();
    if (candidate.isEmpty()) {
        candidate = ConfigManager::instance().globalClangdPath().trimmed();
    }
    if (candidate.isEmpty()) {
        candidate = QStringLiteral("clangd");
    }
    // Explicit path with directory separator must exist and be executable before spawning QProcess.
    if (candidate.contains(QLatin1Char('/'))) {
        const QFileInfo fi(candidate);
        if (fi.exists() && fi.isFile() && fi.isExecutable()) {
            return fi.absoluteFilePath();
        }
        return {};
    }
    QString resolved = QStandardPaths::findExecutable(candidate);
    if (resolved.isEmpty() && candidate == QStringLiteral("clangd")) {
        resolved = QStandardPaths::findExecutable(
            QStringLiteral("clangd"),
            {QStringLiteral("/usr/bin"), QStringLiteral("/usr/local/bin"), QStringLiteral("/llvm/bin")});
    }
    return resolved;
}

/**
 * @brief Splices `auto __gl_cond = (<partialExpression>);` into sourceCode at targetLineOneBased.
 *
 * Injects a synthetic `auto` variable initialization immediately before `targetLineOneBased`
 * so `clangd` evaluates the expression with full visibility of enclosing function parameters,
 * local variables, loop induction variables, and struct definitions in scope.
 */
QString ClangdLspClient::buildVirtualCompletionDocument(const QString& sourceCode,
                                                        int targetLineOneBased,
                                                        const QString& partialExpression,
                                                        int* outZeroBasedLine,
                                                        int* outZeroBasedCharacter) {
    QStringList lines = sourceCode.split(QLatin1Char('\n'));
    const int insertIdx = std::clamp(targetLineOneBased - 1, 0, static_cast<int>(lines.size()));

    // Construct synthetic local variable initializer placing cursor right after partialExpression.
    const QString statementPrefix = QStringLiteral("    auto __gl_cond = (");
    const QString injectedLine = statementPrefix + partialExpression + QStringLiteral(");");
    lines.insert(insertIdx, injectedLine);

    // Populate 0-based LSP Position coordinates pointing directly at the end of partialExpression.
    if (outZeroBasedLine) *outZeroBasedLine = insertIdx;
    if (outZeroBasedCharacter) *outZeroBasedCharacter = static_cast<int>(statementPrefix.size() + partialExpression.size());
    return lines.join(QLatin1Char('\n'));
}

/**
 * @brief Encodes a QJsonObject into an LSP `Content-Length: <bytes>\r\n\r\n<json>` wire frame.
 * @param payload JSON-RPC 2.0 request, notification, or response object.
 * @return UTF-8 encoded LSP message frame ready for `QProcess::write`.
 */
QByteArray ClangdLspClient::encodeLspMessage(const QJsonObject& payload) {
    return JsonRpcFramer::encode(payload);
}

/**
 * @brief Ensures clangd is started for `rootDir` with auto-discovered `compile_commands.json`.
 *
 * Automatically detects `compile_commands.json` in `<root>`, `<root>/builddir`, or `<root>/build`,
 * passing `--compile-commands-dir=<dir>` and `--background-index` when present, and restarts the
 * daemon cleanly if the active compilation database directory changes between workspaces.
 *
 * @param rootDir Workspace directory or translation unit parent directory.
 * @return True when the `clangd` daemon is running and its `initialize` handshake has completed.
 */
QString ClangdLspClient::resolveEffectiveRootDir(const QString& candidateDir) const {
    if (!m_configuredWorkspaceRoot.isEmpty() && QDir(m_configuredWorkspaceRoot).exists()) {
        return m_configuredWorkspaceRoot;
    }
    const QString norm = detail::normalizeLocalPath(candidateDir);
    if (!norm.isEmpty()) return norm;
    return (!m_activeRootDir.isEmpty() && QDir(m_activeRootDir).exists())
               ? m_activeRootDir
               : detail::normalizeLocalPath(QDir::currentPath());
}

bool ClangdLspClient::ensureServerInitialized(const QString& rootDir) {
    if (m_circuitOpen || m_restartScheduled) {
        return false;
    }
    const bool hasValidConfiguredRoot = !m_configuredWorkspaceRoot.isEmpty() && QDir(m_configuredWorkspaceRoot).exists();
    const QString cleanRoot = resolveEffectiveRootDir(rootDir);
    const QString ccDir = discoverCompileCommandsDir(cleanRoot, m_configuredCompileCommandsDir);

    // Retain the active clangd daemon when inspecting external headers or inline buffers; restart only if compile DB changed/vanished.
    if (m_process && m_process->state() != QProcess::NotRunning && m_handshakeSent) {
        const bool ccStale = (!m_activeCompileCommandsDir.isEmpty() && !QDir(m_activeCompileCommandsDir).exists());
        const bool ccChanged = hasValidConfiguredRoot
                                   ? (ccDir != m_activeCompileCommandsDir)
                                   : (!ccDir.isEmpty() && ccDir != m_activeCompileCommandsDir);
        if (!ccChanged && !ccStale) {
            return true;
        }
        const QHash<QString, QString> savedDocs = m_openDocumentTexts;
        stopServerProcess();
        m_openDocumentTexts = savedDocs;
    }

    // Verify configured or PATH clangd binary exists before allocating or starting QProcess.
    const QString clangdBin = resolveClangdExecutable();
    if (clangdBin.isEmpty()) {
        return false;
    }

    // Lazily allocate the persistent QProcess and wire asynchronous stdout and crash recovery signals.
    if (!m_process) {
        m_process = new QProcess();
        m_process->setProcessChannelMode(QProcess::SeparateChannels);
        m_process->setStandardErrorFile(QProcess::nullDevice());
        QObject::connect(m_process, &QProcess::started, this, [this]() {
            if (m_healthyTimer && !m_stoppingProcess) m_healthyTimer->start(m_healthyUptimeResetMs);
            flushPendingOutbound();
        });
        QObject::connect(m_process, &QProcess::readyReadStandardOutput, this, [this]() {
            drainIncomingMessages();
        });
        QObject::connect(m_process,
                         QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         this, [this](int exitCode, QProcess::ExitStatus) {
                             if (m_stoppingProcess) return;
                             handleUnexpectedServerCrash(exitCode);
                         });
        QObject::connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
            if (m_stoppingProcess) return;
            if (err == QProcess::FailedToStart || err == QProcess::Crashed) {
                resetSessionState(false);
            }
        });
    }

    // Spawn the clangd subprocess asynchronously when starting fresh or recovering from a crash/workspace switch.
    const bool spawnedFromStopped = (m_process->state() == QProcess::NotRunning);
    if (spawnedFromStopped) {
        resetSessionState(false);
        QStringList args = {QStringLiteral("--log=error"),
                         QStringLiteral("--header-insertion=never"),
                         QStringLiteral("--completion-parse=always"),
                         QStringLiteral("--completion-style=detailed")};
        if (!ccDir.isEmpty()) {
            args << (QStringLiteral("--compile-commands-dir=") + ccDir)
                 << QStringLiteral("--background-index");
        } else {
            args << QStringLiteral("--background-index=false");
        }
        // Apply calm clangd YAML defaults via managed XDG_CONFIG_HOME unless user already has a clangd/config.yaml.
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        const QString userXdg = env.value(QStringLiteral("XDG_CONFIG_HOME"),
                                          QDir::home().filePath(QStringLiteral(".config")));
        const QString userClangdCfg = QDir(userXdg).filePath(QStringLiteral("clangd/config.yaml"));
        if (!QFileInfo::exists(userClangdCfg)) {
            const QString managedXdg =
                ConfigManager::cacheDirectory() + QStringLiteral("/clangd_xdg");
            const QString managedCfg = QDir(managedXdg).filePath(QStringLiteral("clangd/config.yaml"));
            ClangdCalmConfigOptions calmOpts;
            auto& cfg = ConfigManager::instance();
            calmOpts.inlayBlockEnd = cfg.inlayHintBlockEnd();
            calmOpts.inlayDefaultArguments = cfg.inlayHintDefaultArguments();
            calmOpts.inlayTypeNameLimit = cfg.inlayHintTypeNameLimit();
            calmOpts.clangdMajorVersion = detectClangdMajorVersion(clangdBin);
            if (writeManagedClangdConfig(managedCfg, calmOpts)) {
                env.insert(QStringLiteral("XDG_CONFIG_HOME"), managedXdg);
                m_process->setProcessEnvironment(env);
            }
        }
        m_process->start(clangdBin, args);
        glLogInfo("lsp", QStringLiteral("Started clangd server"),
                  QStringLiteral("bin=%1 ccDir=%2 root=%3").arg(clangdBin, ccDir, cleanRoot));
    }

    m_activeRootDir = cleanRoot;
    m_activeCompileCommandsDir = ccDir;

    // Build initialize request with C++23 and probed host MPI fallback compile flags.
    const int initId = m_nextRequestId++;
    m_initializeRequestId = initId;
    QJsonObject initOptions;
    if (ccDir.isEmpty() || !QFileInfo::exists(QDir(cleanRoot).filePath(QStringLiteral(".clangd")))) {
        QJsonArray fallbackArr;
        for (const QString& flag : detectFallbackCompileFlags(cleanRoot)) {
            fallbackArr.append(flag);
        }
        initOptions[QStringLiteral("fallbackFlags")] = fallbackArr;
    }

    QJsonObject params;
    params[QStringLiteral("processId")] = static_cast<qint64>(QCoreApplication::applicationPid());
    params[QStringLiteral("rootUri")] = QUrl::fromLocalFile(cleanRoot).toString();
    params[QStringLiteral("initializationOptions")] = initOptions;
    params[QStringLiteral("capabilities")] = buildInitializeCapabilitiesJson();

    // Queue or transmit `initialize` and `initialized` without blocking the GUI thread on startup.
    sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), initId},
                            {QStringLiteral("method"), QStringLiteral("initialize")}, {QStringLiteral("params"), params}});
    sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                            {QStringLiteral("method"), QStringLiteral("initialized")}, {QStringLiteral("params"), QJsonObject{}}});
    m_handshakeSent = true;
    if (spawnedFromStopped && !m_openDocumentTexts.isEmpty()) {
        const QHash<QString, QString> docs = m_openDocumentTexts;
        for (auto it = docs.constBegin(); it != docs.constEnd(); ++it) {
            const QString langId = languageIdForFile(it.key());
            if (langId.isEmpty()) continue;
            applyFallbackCompileDbOverride(it.key(), it.value());
            const QString docUri = QUrl::fromLocalFile(it.key()).toString();
            const int version = m_documentVersion++;
            m_openDocumentVersions.insert(docUri, version);
            sendJsonRpc(QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
                {QStringLiteral("params"), QJsonObject{
                    {QStringLiteral("textDocument"), QJsonObject{
                        {QStringLiteral("uri"), docUri}, {QStringLiteral("languageId"), langId},
                        {QStringLiteral("version"), version}, {QStringLiteral("text"), it.value()}
                    }}
                }}
            });
        }
    }
    return true;
}

void ClangdLspClient::flushPendingOutbound() {
    if (!m_process || m_process->state() != QProcess::Running || !m_process->isOpen() || !m_process->isWritable()) return;
    while (!m_pendingOutboundFrames.isEmpty()) {
        m_process->write(m_pendingOutboundFrames.takeFirst());
    }
}

/**
 * @brief Writes or queues a framed JSON-RPC message to the clangd child process stdin without blocking the GUI thread.
 * @param payload JSON-RPC 2.0 request or notification object.
 */
void ClangdLspClient::sendJsonRpc(const QJsonObject& payload) {
    if (m_captureOutboundForTest) m_capturedOutboundForTest.append(payload);
    if (!m_process) return;
    const QByteArray frame = encodeLspMessage(payload);
    if (m_process->state() == QProcess::Starting) {
        m_pendingOutboundFrames.append(frame);
        return;
    }
    if (m_process->state() != QProcess::Running || !m_process->isOpen() || !m_process->isWritable()) return;
    flushPendingOutbound();
    m_process->write(frame);
}

/**
 * @brief Drains complete Content-Length frames from stdout, caching responses and emitting diagnostics/completions.
 *
 * Called both asynchronously from `QProcess::readyReadStandardOutput` and synchronously inside
 * `readResponseForId` so neither notifications nor request responses can be lost during nested waits.
 */
void ClangdLspClient::drainIncomingMessages() {
    if (!m_process || m_process->bytesAvailable() <= 0) {
        return;
    }
    processRawOutput(m_process->readAllStandardOutput());
}

void ClangdLspClient::processRawOutput(const QByteArray& data) {
    const auto framed = m_framer.feed(data);
    for (const QString& err : framed.errors) {
        glLogError("lsp", QStringLiteral("clangd framing error"), err);
        emit protocolError(err);
    }

    // Dispatch every complete Content-Length frame extracted by the bounded framer.
    for (const QByteArray& bodyBytes : framed.payloads) {
        const QJsonDocument doc = QJsonDocument::fromJson(bodyBytes);
        if (!doc.isObject()) {
            glLogWarn("lsp", QStringLiteral("clangd emitted non-object JSON-RPC frame"),
                      QString::fromUtf8(bodyBytes.left(240)));
            continue;
        }
        const QJsonObject obj = doc.object();

        // Dispatch asynchronous `textDocument/publishDiagnostics` notifications to UI listeners.
        const QString rpcMethod = obj.value(QStringLiteral("method")).toString();
        if (handleSemanticTokenNotificationOrRequest(rpcMethod, obj) ||
            handleWorkspaceServerRequest(rpcMethod, obj)) {
            continue;
        }
        if (rpcMethod == QStringLiteral("workspace/inlayHint/refresh")) {
            if (obj.contains(QStringLiteral("id"))) {
                sendJsonRpc(lsp_inlay_hint::buildRefreshAckResponseJson(obj.value(QStringLiteral("id"))));
            }
            emit inlayHintRefreshRequested();
            continue;
        }
        if (rpcMethod == QStringLiteral("textDocument/publishDiagnostics")) {
            const QString uri = obj.value(QStringLiteral("params")).toObject().value(QStringLiteral("uri")).toString();
            QString localPath = QUrl(uri).toLocalFile();
            // Ignore transient virtual completion buffers so real editor diagnostics remain pristine.
            if (!localPath.isEmpty() && !localPath.endsWith(QStringLiteral(".__gridlock_virtual_comp.cpp"))) {
                if (QFileInfo::exists(localPath)) {
                    const QString canon = QFileInfo(localPath).canonicalFilePath();
                    if (!canon.isEmpty()) localPath = canon;
                }
                const QVector<LspDiagnostic> diags = parsePublishDiagnostics(bodyBytes);
                m_latestDiagnostics.insert(localPath, diags);
                m_latestRawDiagnostics.insert(
                    localPath,
                    obj.value(QStringLiteral("params")).toObject().value(QStringLiteral("diagnostics")).toArray());
                emit diagnosticsPublished(localPath, diags);
            }
            continue;
        }

        // Route JSON-RPC responses (initialize ack, async hover, async completion, or bounded sync cache).
        if (obj.contains(QStringLiteral("id")) && !obj.contains(QStringLiteral("method"))) {
            const int id = obj.value(QStringLiteral("id")).toInt(-1);
            if (id < 0) continue;

            const QJsonObject resultObj = obj.value(QStringLiteral("result")).toObject();
            if (!m_serverInitialized && (id == m_initializeRequestId || resultObj.contains(QStringLiteral("capabilities")))) {
                m_serverInitialized = true;
                m_serverCapabilities = resultObj.value(QStringLiteral("capabilities")).toObject();
                updateSemanticTokensLegendFromCapabilities(m_serverCapabilities);
                if (!m_handshakeSent) {
                    sendJsonRpc(QJsonObject{
                        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                        {QStringLiteral("method"), QStringLiteral("initialized")},
                        {QStringLiteral("params"), QJsonObject{}}
                    });
                }
                continue;
            }

            if (m_pendingHovers.contains(id)) {
                const PendingHover pending = m_pendingHovers.take(id);
                QString markdown;
                if (!obj.contains(QStringLiteral("error"))) {
                    markdown = detail::extractHoverMarkdown(resultObj);
                    if (!markdown.isEmpty()) {
                        emit hoverResultReceived(markdown, pending.globalPos);
                    }
                }
                emit lspHoverReady(id, pending.filePath, markdown, pending.globalPos);
                continue;
            }

            if (m_pendingReferences.contains(id)) {
                const PendingReferences pending = m_pendingReferences.take(id);
                QVector<LspLocation> locs;
                QString errMsg;
                if (obj.contains(QStringLiteral("error")) && obj.value(QStringLiteral("error")).isObject()) {
                    errMsg = obj.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
                } else if (obj.value(QStringLiteral("result")).isArray()) {
                    const QJsonArray arr = obj.value(QStringLiteral("result")).toArray();
                    locs.reserve(arr.size());
                    for (const QJsonValue& v : arr) {
                        if (!v.isObject()) continue;
                        const QJsonObject o = v.toObject();
                        const QJsonObject r = o.value(QStringLiteral("range")).toObject();
                        const QJsonObject s = r.value(QStringLiteral("start")).toObject();
                        const QJsonObject e = r.value(QStringLiteral("end")).toObject();
                        const QString locPath = detail::normalizeLocalPath(o.value(QStringLiteral("uri")).toString());
                        if (!locPath.isEmpty()) {
                            locs.append(LspLocation{
                                locPath,
                                s.value(QStringLiteral("line")).toInt(0) + 1,
                                s.value(QStringLiteral("character")).toInt(0),
                                e.value(QStringLiteral("character")).toInt(0)});
                        }
                    }
                }
                emit lspReferencesReady(id, pending.filePath, locs, errMsg);
                continue;
            }

            if (m_pendingCompletions.contains(id)) {
                const PendingCompletion pending = m_pendingCompletions.take(id);
                if (m_pendingCompletionRequestId == id) m_pendingCompletionRequestId = -1;
                if (pending.seq == m_activeCompletionSeq && !obj.contains(QStringLiteral("error"))) {
                    QVector<LspCompletionItem> items;
                    parseClangdCompletionResponseForRequests(obj, &items);
                    emit completionReady(pending.seq, pending.filePath, items);
                }
                continue;
            }

            if (m_pendingCodeActions.contains(id)) {
                const PendingCodeAction pending = m_pendingCodeActions.take(id);
                QVector<LspCodeActionItem> actions;
                if (!obj.contains(QStringLiteral("error"))) {
                    actions = lsp_code_action::parseCodeActionsResult(obj.value(QStringLiteral("result")));
                } else {
                    glLogError("lsp", QStringLiteral("textDocument/codeAction returned JSON-RPC error"),
                               QStringLiteral("id=%1 file=%2 err=%3")
                                   .arg(id)
                                   .arg(pending.filePath,
                                        QString::fromUtf8(QJsonDocument(obj.value(QStringLiteral("error")).toObject())
                                                              .toJson(QJsonDocument::Compact))));
                }
                if (!pending.onlyKinds.isEmpty()) {
                    actions.erase(std::remove_if(actions.begin(), actions.end(), [&](const LspCodeActionItem& it) {
                        for (const QString& ok : pending.onlyKinds) {
                            if (!ok.isEmpty() && (it.kind == ok || it.kind.startsWith(ok + QLatin1Char('.')))) return false;
                        }
                        return true;
                    }), actions.end());
                }
                if (actions.isEmpty() && (pending.onlyKinds.isEmpty() || pending.onlyKinds.contains(QStringLiteral("quickfix")))) {
                    actions = lsp_code_action::synthesizeLocalQuickFixes(
                        pending.filePath, pending.sourceText, pending.range, pending.diagnostics);
                }
                if (actions.isEmpty()) {
                    glLogTrace("lsp", QStringLiteral("textDocument/codeAction yielded 0 actions"),
                               QStringLiteral("id=%1 file=%2 range=%3:%4..%5:%6 only=[%7]")
                                  .arg(id)
                                  .arg(pending.filePath)
                                  .arg(pending.range.start.line + 1)
                                  .arg(pending.range.start.character)
                                  .arg(pending.range.end.line + 1)
                                  .arg(pending.range.end.character)
                                  .arg(pending.onlyKinds.join(QStringLiteral(","))));
                }
                emit codeActionsReady(pending.seq, pending.filePath, actions, pending.globalPos);
                continue;
            }

            if (m_pendingCodeResolves.contains(id)) {
                const LspCodeActionItem baseItem = m_pendingCodeResolves.take(id);
                if (obj.contains(QStringLiteral("error"))) {
                    glLogError("lsp", QStringLiteral("codeAction/resolve returned JSON-RPC error"),
                               QStringLiteral("id=%1 title='%2' err=%3")
                                   .arg(id)
                                   .arg(baseItem.title,
                                        QString::fromUtf8(QJsonDocument(obj.value(QStringLiteral("error")).toObject())
                                                              .toJson(QJsonDocument::Compact))));
                }
                const LspCodeActionItem resolved = obj.contains(QStringLiteral("error"))
                                                       ? baseItem
                                                       : lsp_code_action::mergeResolvedCodeAction(
                                                             baseItem, obj.value(QStringLiteral("result")));
                emit codeActionResolved(id, resolved);
                continue;
            }

            if (m_pendingCompletionResolves.remove(id)) {
                if (!obj.contains(QStringLiteral("error"))) {
                    const QJsonObject resObj = obj.value(QStringLiteral("result")).toObject();
                    QString doc;
                    const QJsonValue dv = resObj.value(QStringLiteral("documentation"));
                    if (dv.isString()) doc = dv.toString().trimmed();
                    else if (dv.isObject()) doc = dv.toObject().value(QStringLiteral("value")).toString().trimmed();
                    const QString det = resObj.value(QStringLiteral("detail")).toString().trimmed();
                    emit completionItemResolved(id, doc, det);
                }
                continue;
            }

            if (m_pendingInlayHints.contains(id)) {
                const PendingInlayHint pending = m_pendingInlayHints.take(id);
                if (m_activeInlayReqIdByFile.value(pending.filePath, -1) == id) {
                    m_activeInlayReqIdByFile.remove(pending.filePath);
                }
                if (pending.generation == m_latestInlayGenByFile.value(pending.filePath, 0) &&
                    !obj.contains(QStringLiteral("error"))) {
                    const auto hints = lsp_inlay_hint::parseInlayHintsResult(obj.value(QStringLiteral("result")));
                    emit inlayHintsReady(pending.generation, pending.filePath, pending.range, hints);
                }
                continue;
            }

            if (m_pendingSignatureHelps.contains(id)) {
                const PendingSignatureHelp pending = m_pendingSignatureHelps.take(id);
                if (m_activeSigReqIdByFile.value(pending.filePath, -1) == id) {
                    m_activeSigReqIdByFile.remove(pending.filePath);
                }
                if (pending.generation == m_latestSigGenByFile.value(pending.filePath, 0) &&
                    !obj.contains(QStringLiteral("error"))) {
                    const auto help = lsp_signature_help::parseSignatureHelpResult(
                        obj.value(QStringLiteral("result")));
                    emit signatureHelpReady(pending.generation, pending.filePath, help);
                }
                continue;
            }

            if (m_pendingHierarchyPrepares.contains(id)) {
                const PendingHierarchyPrepare pending = m_pendingHierarchyPrepares.take(id);
                const QJsonValue resVal = obj.contains(QStringLiteral("error"))
                                              ? QJsonValue::Null
                                              : obj.value(QStringLiteral("result"));
                if (pending.isTypeHierarchy) {
                    emit typeHierarchyPrepared(
                        pending.seq, pending.filePath,
                        lsp_hierarchy::parseTypeHierarchyItems(resVal));
                } else {
                    emit callHierarchyPrepared(
                        pending.seq, pending.filePath,
                        lsp_hierarchy::parseCallHierarchyItems(resVal));
                }
                continue;
            }

            if (m_pendingHierarchyExpands.contains(id)) {
                const HierarchyExpandKind kind = m_pendingHierarchyExpands.take(id);
                const QJsonValue resVal = obj.contains(QStringLiteral("error"))
                                              ? QJsonValue::Null
                                              : obj.value(QStringLiteral("result"));
                switch (kind) {
                    case HierarchyExpandKind::IncomingCalls:
                        emit callHierarchyIncomingReady(
                            id, lsp_hierarchy::parseCallHierarchyIncomingCalls(resVal));
                        break;
                    case HierarchyExpandKind::OutgoingCalls:
                        emit callHierarchyOutgoingReady(
                            id, lsp_hierarchy::parseCallHierarchyOutgoingCalls(resVal));
                        break;
                    case HierarchyExpandKind::Supertypes:
                        emit typeHierarchySupertypesReady(
                            id, lsp_hierarchy::parseTypeHierarchyItems(resVal));
                        break;
                    case HierarchyExpandKind::Subtypes:
                        emit typeHierarchySubtypesReady(
                            id, lsp_hierarchy::parseTypeHierarchyItems(resVal));
                        break;
                }
                continue;
            }
            if (handleSemanticTokenResponse(id, obj) || handleExecuteCommandResponse(id, obj)) {
                continue;
            }

            if (!m_completedResponses.contains(id)) {
                m_completedResponseOrder.append(id);
            }
            m_completedResponses.insert(id, obj);
            while (m_completedResponseOrder.size() > kMaxCachedResponses) {
                const int staleId = m_completedResponseOrder.takeFirst();
                m_completedResponses.remove(staleId);
            }
        }
    }
}

/**
 * @brief Reads Content-Length framed JSON-RPC messages from clangd until `requestId` arrives.
 * @param requestId Monotonic JSON-RPC integer request identifier to await.
 * @param timeoutMs Maximum wait budget in milliseconds.
 * @return Decoded JSON-RPC response object, or empty QJsonObject on timeout.
 */
QJsonObject ClangdLspClient::readResponseForId(int requestId, std::chrono::milliseconds timeout) {
    if (m_completedResponses.contains(requestId)) {
        const QJsonObject finalResp = m_completedResponses.take(requestId);
    if (finalResp.isEmpty()) {
        glLogWarn("lsp", QStringLiteral("readResponseForId timed out or process exited before reply"),
                  QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(timeout.count()));
    }
    return finalResp;
    }
    QProcess* const proc = m_process;
    if (!proc) return {};
    QDeadlineTimer deadline(timeout);
    if (proc->state() == QProcess::Starting) {
        proc->waitForStarted(static_cast<int>((std::min<qint64>)(deadline.remainingTime(), 1000)));
    }
    auto procAlive = [&]() {
        return m_process != nullptr && m_process == proc && m_process->state() == QProcess::Running;
    };
    if (!procAlive()) return {};
    flushPendingOutbound();

    // Poll stdout in bounded slices while re-validating process liveness against crashes or re-entrant shutdown.
    while (!deadline.hasExpired() && procAlive()) {
        if (m_process->bytesToWrite() > 0) m_process->waitForBytesWritten(30);
        if (!procAlive()) break;
        drainIncomingMessages();
        if (m_completedResponses.contains(requestId)) {
            const QJsonObject finalResp = m_completedResponses.take(requestId);
    if (finalResp.isEmpty()) {
        glLogWarn("lsp", QStringLiteral("readResponseForId timed out or process exited before reply"),
                  QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(timeout.count()));
    }
    return finalResp;
        }
        if (!procAlive()) break;
        const int remaining = static_cast<int>((std::max<qint64>)(10, deadline.remainingTime()));
        if (m_process->waitForReadyRead((std::min)(remaining, 60))) {
            if (!procAlive()) break;
            drainIncomingMessages();
            if (m_completedResponses.contains(requestId)) {
                const QJsonObject finalResp = m_completedResponses.take(requestId);
    if (finalResp.isEmpty()) {
        glLogWarn("lsp", QStringLiteral("readResponseForId timed out or process exited before reply"),
                  QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(timeout.count()));
    }
    return finalResp;
            }
        }
    }
    const QJsonObject finalResp = m_completedResponses.take(requestId);
    if (finalResp.isEmpty()) {
        glLogWarn("lsp", QStringLiteral("readResponseForId timed out or process exited before reply"),
                  QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(timeout.count()));
    }
    return finalResp;
}

}  // namespace gridlock::core
