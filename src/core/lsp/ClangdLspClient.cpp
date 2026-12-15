/**
 * @file ClangdLspClient.cpp
 * @brief Implementation of the ClangdLspClient JSON-RPC 2.0 completion client and AST scope analyzer.
 *
 * Manages a persistent `clangd` child process speaking standard LSP Content-Length JSON-RPC 2.0
 * frames over stdio, splices unsaved breakpoint predicate expressions into virtual C++ documents,
 * and merges structural C++ struct/STL scope completions for deterministic sub-millisecond fallback.
 */

#include "ClangdLspClient.hpp"
#include "ClangdLspScopeAnalyzer.hpp"
#include "ClangdLspTextHelpers.hpp"
#include "../managers/ConfigManager.hpp"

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

ClangdLspClient::ClangdLspClient(QObject* parent) : QObject(parent) {
    m_monotonicClock.start();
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
    m_initializeRequestId = -1;
    m_framer.clear();
    m_pendingOutboundFrames.clear();
    m_activeDocumentUri.clear();
    m_pendingCompletions.clear();
    m_pendingHovers.clear();
    m_pendingCodeActions.clear();
    m_pendingCodeResolves.clear();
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
    if (clearDocumentTexts) {
        m_activeRootDir.clear();
        m_activeCompileCommandsDir.clear();
        m_openDocumentTexts.clear();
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
        m_process->start(clangdBin, args);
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
            const QString docUri = QUrl::fromLocalFile(it.key()).toString();
            const int version = m_documentVersion++;
            m_openDocumentVersions.insert(docUri, version);
            sendJsonRpc(QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
                {QStringLiteral("params"), QJsonObject{
                    {QStringLiteral("textDocument"), QJsonObject{
                        {QStringLiteral("uri"), docUri}, {QStringLiteral("languageId"), QStringLiteral("cpp")},
                        {QStringLiteral("version"), version}, {QStringLiteral("text"), it.value()}
                    }}
                }}
            });
        }
    }
    return true;
}

namespace {

/**
 * @brief Extracts structured completion items from a clangd `textDocument/completion` response without fake `int` types.
 */
void parseClangdCompletionResponse(const QJsonObject& compResp,
                                   QVector<ClangdLspClient::LspCompletionItem>* intoItems) {
    if (!intoItems) return;
    const QJsonValue resultVal = compResp.value(QStringLiteral("result"));
    const QJsonArray items = resultVal.isObject()
                                 ? resultVal.toObject().value(QStringLiteral("items")).toArray()
                                 : resultVal.toArray();
    QSet<QString> seenLabels;
    seenLabels.reserve(intoItems->size() + items.size());
    for (const auto& existing : *intoItems) seenLabels.insert(existing.label);
    for (const QJsonValue& val : items) {
        const QJsonObject item = val.toObject();
        const int kind = item.value(QStringLiteral("kind")).toInt(0);
        // Retain Method (2), Function (3), Field (5), Variable (6), Class (7), Property (10), and Struct (22).
        if (kind != 2 && kind != 3 && kind != 5 && kind != 6 && kind != 7 && kind != 10 && kind != 22) continue;
        QString text = item.value(QStringLiteral("insertText")).toString().trimmed();
        if (text.isEmpty()) {
            text = item.value(QStringLiteral("textEdit")).toObject().value(QStringLiteral("newText")).toString().trimmed();
        }
        if (text.isEmpty()) text = item.value(QStringLiteral("filterText")).toString().trimmed();
        if (text.isEmpty()) text = item.value(QStringLiteral("label")).toString().trimmed();
        while (!text.isEmpty() && (text.startsWith(QLatin1Char('.')) || text.startsWith(QLatin1Char(' ')) ||
                                   text.at(0).unicode() == 0x2022)) {
            text.remove(0, 1);
        }
        const int parenPos = text.indexOf(QLatin1Char('('));
        if (parenPos > 0) text = text.left(parenPos) + QStringLiteral("()");
        if (text.isEmpty() || text.startsWith(QStringLiteral("__")) || text.startsWith(QStringLiteral("operator")) ||
            text.startsWith(QLatin1Char('~'))) {
            continue;
        }
        if (seenLabels.contains(text)) continue;
        seenLabels.insert(text);

        const QString kLabel = (kind == 2 || kind == 3) ? QStringLiteral("Method")
                             : (kind == 5 || kind == 10) ? QStringLiteral("Field")
                             : (kind == 6) ? QStringLiteral("Variable")
                             : QStringLiteral("Struct");
        QString dType = item.value(QStringLiteral("detail")).toString().trimmed();
        if (dType.isEmpty()) {
            const QJsonObject ld = item.value(QStringLiteral("labelDetails")).toObject();
            dType = ld.value(QStringLiteral("detail")).toString().trimmed();
            if (dType.isEmpty()) dType = ld.value(QStringLiteral("description")).toString().trimmed();
        }
        if (dType.isEmpty()) dType = kLabel.toLower();
        intoItems->append({text, text, kLabel, dType});
    }
}

}  // namespace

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
        qWarning() << "[clangd LSP]" << err;
        emit protocolError(err);
    }

    // Dispatch every complete Content-Length frame extracted by the bounded framer.
    for (const QByteArray& bodyBytes : framed.payloads) {
        const QJsonDocument doc = QJsonDocument::fromJson(bodyBytes);
        if (!doc.isObject()) continue;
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
                updateSemanticTokensLegendFromCapabilities(
                    resultObj.value(QStringLiteral("capabilities")).toObject());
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
                if (!obj.contains(QStringLiteral("error"))) {
                    const QString markdown = detail::extractHoverMarkdown(resultObj);
                    if (!markdown.isEmpty()) {
                        emit hoverResultReceived(markdown, pending.globalPos);
                    }
                }
                continue;
            }

            if (m_pendingCompletions.contains(id)) {
                const PendingCompletion pending = m_pendingCompletions.take(id);
                if (m_pendingCompletionRequestId == id) m_pendingCompletionRequestId = -1;
                if (pending.seq == m_activeCompletionSeq && !obj.contains(QStringLiteral("error"))) {
                    QVector<LspCompletionItem> items;
                    parseClangdCompletionResponse(obj, &items);
                    emit completionReady(pending.seq, pending.filePath, items);
                }
                continue;
            }

            if (m_pendingCodeActions.contains(id)) {
                const PendingCodeAction pending = m_pendingCodeActions.take(id);
                QVector<LspCodeActionItem> actions;
                if (!obj.contains(QStringLiteral("error"))) {
                    actions = lsp_code_action::parseCodeActionsResult(obj.value(QStringLiteral("result")));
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
                emit codeActionsReady(pending.seq, pending.filePath, actions, pending.globalPos);
                continue;
            }

            if (m_pendingCodeResolves.contains(id)) {
                const LspCodeActionItem baseItem = m_pendingCodeResolves.take(id);
                const LspCodeActionItem resolved = obj.contains(QStringLiteral("error"))
                                                       ? baseItem
                                                       : lsp_code_action::mergeResolvedCodeAction(
                                                             baseItem, obj.value(QStringLiteral("result")));
                emit codeActionResolved(id, resolved);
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
        return m_completedResponses.take(requestId);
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
            return m_completedResponses.take(requestId);
        }
        if (!procAlive()) break;
        const int remaining = static_cast<int>((std::max<qint64>)(10, deadline.remainingTime()));
        if (m_process->waitForReadyRead((std::min)(remaining, 60))) {
            if (!procAlive()) break;
            drainIncomingMessages();
            if (m_completedResponses.contains(requestId)) {
                return m_completedResponses.take(requestId);
            }
        }
    }
    return m_completedResponses.take(requestId);
}

bool ClangdLspClient::cancelRequest(int requestId) {
    if (requestId <= 0) return false;
    m_pendingCompletions.remove(requestId);
    m_pendingHovers.remove(requestId);
    if (m_pendingInlayHints.contains(requestId)) {
        const PendingInlayHint removed = m_pendingInlayHints.take(requestId);
        if (m_activeInlayReqIdByFile.value(removed.filePath, -1) == requestId) {
            m_activeInlayReqIdByFile.remove(removed.filePath);
        }
    }
    if (m_pendingSignatureHelps.contains(requestId)) {
        const PendingSignatureHelp removed = m_pendingSignatureHelps.take(requestId);
        if (m_activeSigReqIdByFile.value(removed.filePath, -1) == requestId) {
            m_activeSigReqIdByFile.remove(removed.filePath);
        }
    }
    if (m_pendingSemanticTokens.contains(requestId)) {
        const PendingSemanticTokens removed = m_pendingSemanticTokens.take(requestId);
        if (m_activeSemanticReqIdByFile.value(removed.filePath, -1) == requestId) {
            m_activeSemanticReqIdByFile.remove(removed.filePath);
        }
    }
    if (m_pendingCompletionRequestId == requestId) m_pendingCompletionRequestId = -1;
    if (m_process && m_process->state() != QProcess::NotRunning) {
        sendJsonRpc(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
            {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), requestId}}}
        });
    }
    return true;
}

bool ClangdLspClient::cancelCompletionSeq(quint64 completionSeq) {
    int targetReqId = -1;
    if (completionSeq == 0) {
        targetReqId = m_pendingCompletionRequestId;
    } else {
        for (auto it = m_pendingCompletions.cbegin(); it != m_pendingCompletions.cend(); ++it) {
            if (it.value().seq == completionSeq) { targetReqId = it.key(); break; }
        }
    }
    if (completionSeq == 0 || completionSeq == m_activeCompletionSeq) ++m_activeCompletionSeq;
    return targetReqId > 0 && cancelRequest(targetReqId);
}

quint64 ClangdLspClient::requestDocumentCompletionAsync(const QString& filePath,
                                                        const QString& sourceText,
                                                        int zeroBasedLine,
                                                        int zeroBasedCol,
                                                        const QString& triggerChar) {
    const QString normPath = detail::normalizeLocalPath(filePath);
    if (normPath.isEmpty() || QFileInfo(normPath).isDir()) return 0;

    if (m_pendingCompletionRequestId > 0) cancelRequest(m_pendingCompletionRequestId);
    syncDocument(normPath, sourceText);
    if (!m_process || m_process->state() == QProcess::NotRunning || !m_handshakeSent) return 0;

    const quint64 seq = ++m_activeCompletionSeq;
    const int compId = m_nextRequestId++;
    m_pendingCompletionRequestId = compId;
    m_pendingCompletions.insert(compId, PendingCompletion{seq, normPath});

    QJsonObject contextObj = {{QStringLiteral("triggerKind"), triggerChar.isEmpty() ? 1 : 2}};
    if (!triggerChar.isEmpty()) contextObj[QStringLiteral("triggerCharacter")] = triggerChar.left(1);

    const QString docUri = QUrl::fromLocalFile(normPath).toString();
    sendJsonRpc(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), compId},
        {QStringLiteral("method"), QStringLiteral("textDocument/completion")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
            {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), (std::max)(0, zeroBasedLine)}, {QStringLiteral("character"), (std::max)(0, zeroBasedCol)}}},
            {QStringLiteral("context"), contextObj}
        }}
    });
    return seq;
}

quint64 ClangdLspClient::requestVirtualCompletionAsync(const QString& filePath,
                                                       const QString& sourceCode,
                                                       int targetLineOneBased,
                                                       const QString& partialExpression) {
    if (sourceCode.isEmpty() || partialExpression.trimmed().isEmpty()) return 0;
    if (m_pendingCompletionRequestId > 0) cancelRequest(m_pendingCompletionRequestId);
    const QString normFile = detail::normalizeLocalPath(filePath);
    const QString fileParent = (!normFile.isEmpty() && !QFileInfo(normFile).isDir()) ? QFileInfo(normFile).absolutePath() : QString();
    const QString rootDir = resolveEffectiveRootDir(fileParent);
    if (!ensureServerInitialized(rootDir)) return 0;

    int zeroLine = 0, zeroCol = 0;
    const QString virtualDoc = buildVirtualCompletionDocument(sourceCode, targetLineOneBased, partialExpression, &zeroLine, &zeroCol);
    const QString virtualDir = !fileParent.isEmpty() ? fileParent : rootDir;
    const QString docUri = QUrl::fromLocalFile(virtualDir + QStringLiteral("/.__gridlock_virtual_comp.cpp")).toString();
    if (!m_activeDocumentUri.isEmpty()) {
        sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("textDocument/didClose")},
                                {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), m_activeDocumentUri}}}}}});
    }
    m_activeDocumentUri = docUri;
    sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
                            {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}, {QStringLiteral("languageId"), QStringLiteral("cpp")}, {QStringLiteral("version"), m_documentVersion++}, {QStringLiteral("text"), virtualDoc}}}}}});
    const quint64 seq = ++m_activeCompletionSeq;
    const int compId = m_nextRequestId++;
    m_pendingCompletionRequestId = compId;
    m_pendingCompletions.insert(compId, PendingCompletion{seq, filePath});
    sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), compId}, {QStringLiteral("method"), QStringLiteral("textDocument/completion")},
                            {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
                                                                   {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), zeroLine}, {QStringLiteral("character"), zeroCol}}}}}});
    return seq;
}

int ClangdLspClient::requestHoverAsync(const QString& filePath,
                                       int zeroBasedLine,
                                       int zeroBasedCol,
                                       const QPoint& globalPos) {
    if (!m_handshakeSent && !m_serverInitialized) {
        return 0;
    }
    const QString normPath = detail::normalizeLocalPath(filePath);
    const QString uriPath = normPath.isEmpty() ? filePath.trimmed() : normPath;
    if (uriPath.isEmpty()) {
        return 0;
    }

    const int reqId = m_nextRequestId++;
    m_pendingHovers.insert(reqId, PendingHover{globalPos});
    const QString docUri = QUrl::fromLocalFile(uriPath).toString();
    sendJsonRpc(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), reqId},
        {QStringLiteral("method"), QStringLiteral("textDocument/hover")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
            {QStringLiteral("position"), QJsonObject{
                {QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                {QStringLiteral("character"), (std::max)(0, zeroBasedCol)}
            }}
        }}
    });
    return reqId;
}
QVector<ClangdLspClient::LspCompletionItem> ClangdLspClient::completeDetailedAtLine(
    const QString& filePath, const QString& sourceCode, int targetLineOneBased,
    const QString& partialExpression, std::chrono::milliseconds timeout) {
    QVector<LspCompletionItem> filtered = detail::analyzeStructuralCompletions(sourceCode, targetLineOneBased, partialExpression);
    if (timeout > std::chrono::milliseconds::zero()) {
        int zeroLine = 0, zeroCol = 0;
        const QString virtualDoc = buildVirtualCompletionDocument(sourceCode, targetLineOneBased, partialExpression, &zeroLine, &zeroCol);
        auto& cli = ClangdLspClient::instance();
        const QString normFile = detail::normalizeLocalPath(filePath);
        const QString fileParent = (!normFile.isEmpty() && !QFileInfo(normFile).isDir()) ? QFileInfo(normFile).absolutePath() : QString();
        const QString rootDir = cli.resolveEffectiveRootDir(fileParent);
        if (cli.ensureServerInitialized(rootDir)) {
            const QString virtualDir = !fileParent.isEmpty() ? fileParent : rootDir;
            const QString docUri = QUrl::fromLocalFile(virtualDir + QStringLiteral("/.__gridlock_virtual_comp.cpp")).toString();
            if (!cli.m_activeDocumentUri.isEmpty()) {
                cli.sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("textDocument/didClose")},
                                            {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), cli.m_activeDocumentUri}}}}}});
            }
            cli.m_activeDocumentUri = docUri;
            cli.sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
                                        {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}, {QStringLiteral("languageId"), QStringLiteral("cpp")}, {QStringLiteral("version"), cli.m_documentVersion++}, {QStringLiteral("text"), virtualDoc}}}}}});
            const int compId = cli.m_nextRequestId++;
            cli.sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), compId}, {QStringLiteral("method"), QStringLiteral("textDocument/completion")},
                                        {QStringLiteral("params"), QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
                                                                               {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), zeroLine}, {QStringLiteral("character"), zeroCol}}}}}});
            parseClangdCompletionResponse(cli.readResponseForId(compId, timeout), &filtered);
        }
    }
    return filtered;
}

QStringList ClangdLspClient::analyzeInScopeCompletions(const QString& sourceCode, int targetLineOneBased, const QString& partialExpression) {
    const auto detailed = completeDetailedAtLine(QString(), sourceCode, targetLineOneBased, partialExpression, std::chrono::milliseconds::zero());
    QStringList labels; labels.reserve(detailed.size());
    for (const auto& item : detailed) labels.append(item.label);
    return labels;
}

QStringList ClangdLspClient::completeExpressionAtLine(const QString& filePath, const QString& sourceCode, int targetLineOneBased, const QString& partialExpression, std::chrono::milliseconds timeout) {
    const auto detailed = completeDetailedAtLine(filePath, sourceCode, targetLineOneBased, partialExpression, timeout);
    QStringList labels; labels.reserve(detailed.size());
    for (const auto& item : detailed) labels.append(item.label);
    return labels;
}

}  // namespace gridlock::core
