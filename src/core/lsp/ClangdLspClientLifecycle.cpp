/**
 * @file ClangdLspClientLifecycle.cpp
 * @brief Process lifecycle, workspace trust gating, crash backoff, and ILspClient
 *        forwarding overrides for `ClangdLspClient`.
 */

#include "ClangdLspClient.hpp"
#include "ClangdConfigGenerator.hpp"
#include "ClangdLspTextHelpers.hpp"
#include "../managers/ConfigManager.hpp"
#include "../utils/ErrorLog.hpp"

#include <algorithm>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QStandardPaths>
#include <QUrl>

namespace gridlock::core {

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

ClangdLspClient::~ClangdLspClient() {
    if (QCoreApplication::instance()) {
        stopServerProcess();
    } else {
        m_process = nullptr;
    }
}

QString ClangdLspClient::serverId() const { return QStringLiteral("clangd"); }

bool ClangdLspClient::supportsFile(const QString& filePath) const {
    return !fileLanguageId(filePath).isEmpty();
}

QString ClangdLspClient::fileLanguageId(const QString& filePath) const {
    return languageIdForFile(filePath, activeWorkspaceRootForFile(filePath),
                             m_configuredCompileCommandsDir);
}

bool ClangdLspClient::isRunningForFile(const QString& filePath) const {
    return (filePath.isEmpty() || isSupportedFile(filePath)) && isRunning();
}

bool ClangdLspClient::isInitializedForFile(const QString& filePath) const {
    return (filePath.isEmpty() || isSupportedFile(filePath)) && isInitialized();
}

QJsonObject ClangdLspClient::serverCapabilitiesForFile(const QString& filePath) const {
    return (filePath.isEmpty() || isSupportedFile(filePath)) ? m_serverCapabilities : QJsonObject{};
}

QString ClangdLspClient::activeWorkspaceRootForFile(const QString& /*filePath*/) const {
    return !m_activeRootDir.isEmpty() ? m_activeRootDir : m_configuredWorkspaceRoot;
}

bool ClangdLspClient::supportsSemanticTokens() const { return true; }

void ClangdLspClient::cancelRequestForFile(const QString& /*filePath*/, int requestId) {
    (void)cancelRequest(requestId);
}

void ClangdLspClient::shutdownClient() { shutdown(); }

quint64 ClangdLspClient::requestSemanticTokensForFileAsync(const QString& filePath, const QString& sourceText) {
    return requestSemanticTokensFullOrDeltaAsync(filePath, sourceText);
}

int ClangdLspClient::resolveCodeActionForFileAsync(const QString& /*filePath*/, const LspCodeActionItem& item) {
    return resolveCodeActionAsync(item);
}

int ClangdLspClient::executeCommandForFileAsync(const QString& /*filePath*/, const QString& command,
                                                const QJsonArray& arguments) {
    return executeCommandAsync(command, arguments);
}

bool ClangdLspClient::isSupportedFile(const QString& filePath) {
    return !languageIdForFile(filePath).isEmpty();
}

void ClangdLspClient::shutdown() { stopServerProcess(); }

bool ClangdLspClient::isRunning() const {
    return m_process && m_process->state() != QProcess::NotRunning;
}

qsizetype ClangdLspClient::bufferedBytes() const { return m_framer.bufferedBytes(); }

qint64 ClangdLspClient::serverProcessId() const { return isRunning() ? m_process->processId() : 0; }

void ClangdLspClient::setCrashBackoffPolicy(int maxCrashesInWindow, int windowMs,
                                            int baseBackoffMs, int healthyResetMs) {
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

QString ClangdLspClient::buildVirtualCompletionDocument(const QString& sourceCode,
                                                        int targetLineOneBased,
                                                        const QString& partialExpression,
                                                        int* outZeroBasedLine,
                                                        int* outZeroBasedCharacter) {
    QStringList lines = sourceCode.split(QLatin1Char('\n'));
    const int insertIdx = std::clamp(targetLineOneBased - 1, 0, static_cast<int>(lines.size()));

    const QString statementPrefix = QStringLiteral("    auto __gl_cond = (");
    const QString injectedLine = statementPrefix + partialExpression + QStringLiteral(");");
    lines.insert(insertIdx, injectedLine);

    if (outZeroBasedLine) *outZeroBasedLine = insertIdx;
    if (outZeroBasedCharacter) *outZeroBasedCharacter = static_cast<int>(statementPrefix.size() + partialExpression.size());
    return lines.join(QLatin1Char('\n'));
}

QByteArray ClangdLspClient::encodeLspMessage(const QJsonObject& payload) {
    return JsonRpcFramer::encode(payload);
}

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
    if (!ConfigManager::instance().isWorkspaceTrusted(cleanRoot)) {
        if (!m_loggedUntrustedRoots.contains(cleanRoot)) {
            m_loggedUntrustedRoots.insert(cleanRoot);
            glLogWarn("lsp", QStringLiteral("Skipped clangd launch in untrusted workspace"),
                      QStringLiteral("root=%1").arg(cleanRoot));
        }
        if (m_warnedUntrustedRoot != cleanRoot) {
            m_warnedUntrustedRoot = cleanRoot;
            emit serverStatusWarning(
                QStringLiteral("clangd disabled in untrusted workspace; trust the workspace to enable C/C++ LSP."));
        }
        return false;
    }
    m_loggedUntrustedRoots.remove(cleanRoot);
    if (m_warnedUntrustedRoot == cleanRoot) {
        m_warnedUntrustedRoot.clear();
    }

    const QString ccDir = discoverCompileCommandsDir(cleanRoot, m_configuredCompileCommandsDir);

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

    const QString clangdBin = resolveClangdExecutable();
    if (clangdBin.isEmpty()) {
        return false;
    }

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

    sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), initId},
                            {QStringLiteral("method"), QStringLiteral("initialize")}, {QStringLiteral("params"), params}});
    sendJsonRpc(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                            {QStringLiteral("method"), QStringLiteral("initialized")}, {QStringLiteral("params"), QJsonObject{}}});
    m_handshakeSent = true;
    if (spawnedFromStopped && !m_openDocumentTexts.isEmpty()) {
        const QHash<QString, QString> docs = m_openDocumentTexts;
        for (auto it = docs.constBegin(); it != docs.constEnd(); ++it) {
            const QString langId =
                languageIdForFile(it.key(), cleanRoot, m_configuredCompileCommandsDir);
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

}  // namespace gridlock::core
