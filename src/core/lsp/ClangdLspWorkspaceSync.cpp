/**
 * @file ClangdLspWorkspaceSync.cpp
 * @brief Workspace root, compile_commands.json discovery, document synchronization, and diagnostics.
 *
 * Implements `compile_commands.json` auto-discovery, MPI/OpenMP fallback compilation database
 * overrides, live `didOpen`/`didChange`/`didClose` buffer synchronization, and
 * `textDocument/publishDiagnostics` parsing and inline diagnostics analysis.
 */

#include "ClangdLspClient.hpp"
#include "ClangdLspTextHelpers.hpp"
#include "GpuSdkDetector.hpp"
#include "../managers/ConfigManager.hpp"
#include "../project/providers/BuildSystemRegistry.hpp"
#include "../utils/ErrorLog.hpp"

#include <algorithm>
#include <mutex>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QQueue>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>

namespace gridlock::core {

using detail::materializeInlineBufferFile;
using detail::normalizeLocalPath;

/**
 * @brief Configures an explicit directory containing `compile_commands.json` (empty restores auto-discovery).
 */
void ClangdLspClient::setCompileCommandsDir(const QString& dir) {
    const QString trimmed = dir.trimmed();
    if (m_configuredCompileCommandsDir == trimmed) {
        return;
    }
    m_configuredCompileCommandsDir = trimmed;
    if (isRunning()) {
        const QString root = !m_configuredWorkspaceRoot.isEmpty()
                                 ? m_configuredWorkspaceRoot
                                 : (!m_activeRootDir.isEmpty() ? m_activeRootDir : QDir::currentPath());
        const QString nextCc = discoverCompileCommandsDir(root, m_configuredCompileCommandsDir);
        if (nextCc != m_activeCompileCommandsDir) {
            const QHash<QString, QString> savedDocs = m_openDocumentTexts;
            stopServerProcess();
            m_openDocumentTexts = savedDocs;
        }
    }
}

/**
 * @brief Auto-discovers the directory containing `compile_commands.json` walking upward from `startPath`.
 */
QString ClangdLspClient::discoverCompileCommandsDir(const QString& startPath,
                                                    const QString& explicitOverride) {
    const QString overridePath = explicitOverride.trimmed();
    if (!overridePath.isEmpty()) {
        const QFileInfo overrideInfo(overridePath);
        if (overrideInfo.isFile() && overrideInfo.fileName() == QStringLiteral("compile_commands.json")) {
            return normalizeLocalPath(overrideInfo.absolutePath());
        }
        const QDir overrideDir(overridePath);
        if (overrideDir.exists(QStringLiteral("compile_commands.json"))) {
            return normalizeLocalPath(overrideDir.absolutePath());
        }
    }

    const QFileInfo startInfo(startPath.trimmed().isEmpty() ? QDir::currentPath() : startPath);
    QDir dir(startInfo.isDir() ? startInfo.absoluteFilePath() : startInfo.absolutePath());
    if (!dir.exists()) {
        return {};
    }

    // Resolve optional workspace-configured custom build directory when startPath belongs to active workspace.
    QString customBuildDir;
    const QString activeWs = normalizeLocalPath(ConfigManager::instance().workspacePath());
    const QString normStartDir = normalizeLocalPath(dir.absolutePath());
    if (!activeWs.isEmpty() &&
        (normStartDir == activeWs || normStartDir.startsWith(activeWs + QLatin1Char('/')))) {
        customBuildDir = ConfigManager::instance().loadProjectSettings().buildDirectory.trimmed();
    }
    const QStringList candidateDirs = BuildSystemRegistry::instance().allCompileCommandsDirs(customBuildDir);

    // Walk ancestor directories checking custom build dir + all registered provider compile_commands dirs.
    while (true) {
        for (const QString& sub : candidateDirs) {
            const QString candDir = (sub == QLatin1String("."))
                                        ? dir.absolutePath()
                                        : (QDir::isAbsolutePath(sub) ? sub : dir.filePath(sub));
            const QString candidate = QDir(candDir).filePath(QStringLiteral("compile_commands.json"));
            if (QFileInfo::exists(candidate)) {
                return normalizeLocalPath(candDir);
            }
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    return {};
}

bool ClangdLspClient::workspaceHasClangdEvidence(const QString& workspaceRoot,
                                                 const QString& explicitOverride) {
    const QString overridePath = explicitOverride.trimmed();
    if (!overridePath.isEmpty()) {
        const QFileInfo ovInfo(overridePath);
        if (ovInfo.isFile() && ovInfo.fileName() == QLatin1String("compile_commands.json")) {
            return true;
        }
        if (ovInfo.isDir() && QFileInfo::exists(QDir(overridePath).filePath(QStringLiteral("compile_commands.json")))) {
            return true;
        }
    }

    const QFileInfo rootInfo(workspaceRoot.trimmed());
    if (workspaceRoot.trimmed().isEmpty() || !rootInfo.exists()) {
        return false;
    }
    const QString cleanRoot = normalizeLocalPath(rootInfo.isDir() ? rootInfo.absoluteFilePath() : rootInfo.absolutePath());
    const QString canonRoot = QFileInfo(cleanRoot).canonicalFilePath();
    if (cleanRoot.isEmpty() || canonRoot.isEmpty()) {
        return false;
    }

    // 1. Check compile_commands.json inside workspaceRoot and configured/known build dirs (never above workspaceRoot).
    QString customBuildDir;
    const QString activeWs = normalizeLocalPath(ConfigManager::instance().workspacePath());
    if (!activeWs.isEmpty() &&
        (cleanRoot == activeWs || cleanRoot.startsWith(activeWs + QLatin1Char('/')))) {
        customBuildDir = ConfigManager::instance().loadProjectSettings().buildDirectory.trimmed();
    }
    const auto& buildReg = BuildSystemRegistry::instance();
    const QStringList ccCandidates = buildReg.allCompileCommandsDirs(customBuildDir);
    const QDir rootDir(cleanRoot);
    for (const QString& sub : ccCandidates) {
        const QString candDir = (sub == QLatin1String("."))
                                    ? cleanRoot
                                    : (QDir::isAbsolutePath(sub) ? sub : rootDir.filePath(sub));
        if (QFileInfo::exists(QDir(candDir).filePath(QStringLiteral("compile_commands.json")))) {
            return true;
        }
    }

    // 2. Bounded, symlink-confined BFS scan for any C/C++/Obj-C/CUDA/HIP source or header file.
    constexpr int kMaxDepth = 4;
    constexpr int kMaxEntries = 2048;
    const QString canonPrefix = canonRoot.endsWith(QLatin1Char('/')) ? canonRoot : (canonRoot + QLatin1Char('/'));

    QQueue<QPair<QString, int>> queue;
    QSet<QString> visitedDirs;
    visitedDirs.insert(canonRoot);
    queue.enqueue({canonRoot, 0});

    int inspected = 0;
    while (!queue.isEmpty() && inspected < kMaxEntries) {
        const auto [curDirPath, depth] = queue.dequeue();
        const QDir curDir(curDirPath);
        const QFileInfoList entries = curDir.entryInfoList(
            QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo& fi : entries) {
            if (++inspected > kMaxEntries) return false;
            const QString name = fi.fileName();
            if (name.startsWith(QLatin1Char('.'))) continue;
            if (fi.isSymLink()) {
                const QString targetCanon = fi.canonicalFilePath();
                if (targetCanon.isEmpty() ||
                    (targetCanon != canonRoot && !targetCanon.startsWith(canonPrefix))) {
                    continue;
                }
            }
            if (fi.isFile()) {
                if (!languageIdForFile(fi.absoluteFilePath(), cleanRoot, explicitOverride).isEmpty()) {
                    return true;
                }
            } else if (fi.isDir() && depth < kMaxDepth) {
                if (name == QLatin1String("node_modules") || name == QLatin1String("target") ||
                    name == QLatin1String("zig-out") || name == QLatin1String("zig-cache") ||
                    buildReg.isIgnoredBuildDirName(name)) {
                    continue;
                }
                const QString subCanon = fi.canonicalFilePath();
                if (subCanon.isEmpty() || visitedDirs.contains(subCanon)) continue;
                if (subCanon != canonRoot && !subCanon.startsWith(canonPrefix)) continue;
                visitedDirs.insert(subCanon);
                queue.enqueue({subCanon, depth + 1});
            }
        }
    }
    return false;
}

QStringList ClangdLspClient::parseMpiCompileFlags(const QString& rawOutput) {
    QStringList flags;
    auto appendUnique = [&flags](const QString& flag) {
        if (!flag.isEmpty() && !flags.contains(flag)) flags.append(flag);
    };
    const QStringList tokens = QProcess::splitCommand(rawOutput.trimmed());
    for (int i = 0; i < tokens.size(); ++i) {
        const QString& tok = tokens.at(i);
        if (tok == QStringLiteral("-I") || tok == QStringLiteral("-isystem") || tok == QStringLiteral("-D")) {
            if (i + 1 < tokens.size() && !tokens.at(i + 1).isEmpty()) {
                appendUnique(tok + tokens.at(i + 1));
                ++i;
            }
        } else if ((tok.startsWith(QStringLiteral("-I")) && tok.size() > 2) ||
                   (tok.startsWith(QStringLiteral("-isystem")) && tok.size() > 8) ||
                   (tok.startsWith(QStringLiteral("-D")) && tok.size() > 2)) {
            appendUnique(tok);
        }
    }
    return flags;
}

QStringList ClangdLspClient::detectFallbackCompileFlags(const QString& workspaceRoot) {
    static std::once_flag s_probeOnce;
    static QStringList s_cachedMpiFlags;
    std::call_once(s_probeOnce, []() {
        auto probeCmd = [](const QString& program, const QStringList& args) -> QStringList {
            const QString exe = QStandardPaths::findExecutable(program);
            if (exe.isEmpty()) return {};
            QProcess proc;
            proc.setProcessChannelMode(QProcess::SeparateChannels);
            proc.start(exe, args);
            if (!proc.waitForFinished(400) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
                if (proc.state() != QProcess::NotRunning) {
                    proc.kill();
                    proc.waitForFinished(150);
                }
                return {};
            }
            return parseMpiCompileFlags(QString::fromUtf8(proc.readAllStandardOutput()));
        };

        struct ProbeSpec { const char* prog; QStringList args; };
        const QVector<ProbeSpec> probes = {
            {"mpicxx", {QStringLiteral("-showme:compile")}},
            {"mpicc", {QStringLiteral("-showme:compile")}},
            {"mpicxx", {QStringLiteral("-compile_info")}},
            {"pkg-config", {QStringLiteral("--cflags"), QStringLiteral("ompi")}},
            {"pkg-config", {QStringLiteral("--cflags"), QStringLiteral("mpich")}},
        };
        for (const auto& p : probes) {
            const QStringList parsed = probeCmd(QLatin1String(p.prog), p.args);
            if (!parsed.isEmpty()) {
                s_cachedMpiFlags = parsed;
                break;
            }
        }
    });

    QStringList flags = {QStringLiteral("-std=c++23")};
    auto appendUnique = [&flags](const QString& flag) {
        if (!flag.isEmpty() && !flags.contains(flag)) flags.append(flag);
    };
    for (const QString& f : s_cachedMpiFlags) appendUnique(f);

    for (const QString& dir : {QStringLiteral("/usr/include/openmpi-x86_64"),
                               QStringLiteral("/usr/lib/x86_64-linux-gnu/openmpi/include"),
                               QStringLiteral("/usr/include/mpich"),
                               QStringLiteral("/usr/include/openmpi")}) {
        if (QDir(dir).exists()) appendUnique(QStringLiteral("-I") + dir);
    }
    if (!workspaceRoot.trimmed().isEmpty()) {
        const QString incDir = QDir(workspaceRoot).filePath(QStringLiteral("include"));
        if (QDir(incDir).exists()) appendUnique(QStringLiteral("-I") + QDir::cleanPath(incDir));
    }
    return flags;
}

void ClangdLspClient::ensureCompileDbSourceIndexLoaded() {
    if (m_activeCompileCommandsDir.isEmpty()) {
        m_cachedCompileDbJsonPath.clear();
        m_cachedCompileDbSources.clear();
        return;
    }
    const QString ccJson =
        QDir(m_activeCompileCommandsDir).filePath(QStringLiteral("compile_commands.json"));
    if (m_cachedCompileDbJsonPath == ccJson) return;

    m_cachedCompileDbJsonPath = ccJson;
    m_cachedCompileDbSources.clear();
    QFile f(ccJson);
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isArray()) return;
    const QJsonArray arr = doc.array();
    for (const QJsonValue& val : arr) {
        if (!val.isObject()) continue;
        const QJsonObject entry = val.toObject();
        const QString dir = entry.value(QStringLiteral("directory")).toString();
        const QString file = entry.value(QStringLiteral("file")).toString();
        if (file.isEmpty()) continue;
        const QString rawPath = QFileInfo(file).isAbsolute() ? file : QDir(dir).filePath(file);
        const QString norm = normalizeLocalPath(rawPath);
        if (!norm.isEmpty()) m_cachedCompileDbSources.insert(norm);
    }
}

void ClangdLspClient::applyFallbackCompileDbOverride(const QString& normPath,
                                                     const QString& sourceText) {
    if (m_activeCompileCommandsDir.isEmpty() || normPath.isEmpty()) return;
    if (m_sentCompileDbOverrides.contains(normPath)) return;

    const QString ext = QFileInfo(normPath).suffix().toLower();
    static const QSet<QString> kTranslationUnitExts = {
        QStringLiteral("cpp"), QStringLiteral("cc"),  QStringLiteral("cxx"),
        QStringLiteral("c"),   QStringLiteral("cu"),  QStringLiteral("c++"),
        QStringLiteral("cp"),
    };
    if (!kTranslationUnitExts.contains(ext)) return;

    const bool usesMpi = sourceText.contains(QLatin1String("mpi.h"));
    const bool usesOmp = sourceText.contains(QLatin1String("omp.h"));
    if (!usesMpi && !usesOmp) return;

    ensureCompileDbSourceIndexLoaded();
    if (m_cachedCompileDbSources.contains(normPath)) return;

    const bool isCFile = (ext == QStringLiteral("c"));
    auto findFirstCompiler = [](std::initializer_list<const char*> candidates,
                                const QString& fallback) -> QString {
        for (const char* name : candidates) {
            const QString found = QStandardPaths::findExecutable(QLatin1String(name));
            if (!found.isEmpty()) return found;
        }
        return fallback;
    };
    const QString compiler =
        isCFile ? findFirstCompiler({"cc", "gcc", "clang"}, QStringLiteral("/usr/bin/cc"))
                : findFirstCompiler({"c++", "g++", "clang++"}, QStringLiteral("/usr/bin/c++"));

    QJsonArray cmd;
    cmd.append(compiler);
    if (isCFile) cmd.append(QStringLiteral("-std=c11"));
    const QStringList fallbackFlags = detectFallbackCompileFlags(m_activeRootDir);
    for (const QString& flag : fallbackFlags) {
        if (isCFile && !flag.startsWith(QStringLiteral("-I")) &&
            !flag.startsWith(QStringLiteral("-isystem")) && !flag.startsWith(QStringLiteral("-D"))) {
            continue;
        }
        cmd.append(flag);
    }
    if (usesOmp && !fallbackFlags.contains(QStringLiteral("-fopenmp"))) {
        cmd.append(QStringLiteral("-fopenmp"));
    }
    cmd.append(normPath);

    const QString workDir =
        !m_activeRootDir.isEmpty() ? m_activeRootDir : QFileInfo(normPath).absolutePath();
    QJsonObject entry;
    entry.insert(QStringLiteral("workingDirectory"), workDir);
    entry.insert(QStringLiteral("compilationCommand"), cmd);
    QJsonObject dbChanges;
    dbChanges.insert(normPath, entry);

    glLogInfo("lsp", QStringLiteral("Applying clangd compilationDatabaseChanges fallback for unindexed MPI/OpenMP file"),
              normPath);
    sendJsonRpc(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("workspace/didChangeConfiguration")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("settings"), QJsonObject{
                {QStringLiteral("compilationDatabaseChanges"), dbChanges}
            }}
        }}
    });
    m_sentCompileDbOverrides.insert(normPath);
}

/**
 * @brief Configures the active workspace root and restarts `clangd` whenever the workspace root changes.
 */
void ClangdLspClient::setWorkspaceRoot(const QString& rootDir) {
    const QFileInfo info(rootDir.trimmed().isEmpty() ? QDir::currentPath() : rootDir.trimmed());
    const QString cleanRoot = normalizeLocalPath(info.isDir() ? info.absoluteFilePath() : info.absolutePath());
    if (cleanRoot.isEmpty()) {
        return;
    }
    const QString ccDir = discoverCompileCommandsDir(cleanRoot, m_configuredCompileCommandsDir);
    if (m_configuredWorkspaceRoot != cleanRoot || m_activeRootDir != cleanRoot || m_activeCompileCommandsDir != ccDir) {
        m_configuredWorkspaceRoot = cleanRoot;
        stopServerProcess();
        m_circuitOpen = false;
        m_consecutiveCrashes = 0;
        m_crashTimestampsMs.clear();
        m_restartScheduled = false;
        if (m_restartTimer) m_restartTimer->stop();
        m_openDocumentTexts.clear();
        m_latestDiagnostics.clear();
    }
    if (workspaceHasClangdEvidence(cleanRoot, m_configuredCompileCommandsDir)) {
        ensureServerInitialized(cleanRoot);
    }
}

QString ClangdLspClient::languageIdForFile(const QString& filePath) {
    return languageIdForFile(filePath, QString(), QString(), nullptr);
}

QString ClangdLspClient::languageIdForFile(const QString& filePath,
                                           const QString& workspaceRoot,
                                           const QString& explicitCompileCommandsDir,
                                           QString* outSkipHint) {
    if (outSkipHint) outSkipHint->clear();
    const QString trimmed = filePath.trimmed();
    const QString ext = QFileInfo(trimmed).suffix().toLower();
    if (ext == QLatin1String("c")) return QStringLiteral("c");
    if (ext == QLatin1String("cpp") || ext == QLatin1String("cc") || ext == QLatin1String("cxx") ||
        ext == QLatin1String("c++") || ext == QLatin1String("cp") || ext == QLatin1String("hpp") ||
        ext == QLatin1String("hh") || ext == QLatin1String("hxx") || ext == QLatin1String("h++") ||
        ext == QLatin1String("h") || ext == QLatin1String("inl") || ext == QLatin1String("tpp") ||
        ext == QLatin1String("ipp")) {
        return QStringLiteral("cpp");
    }
    if (ext == QLatin1String("m")) return QStringLiteral("objective-c");
    if (ext == QLatin1String("mm")) return QStringLiteral("objective-cpp");

    const GpuLanguageKind gpuKind = GpuSdkDetector::gpuKindForFile(trimmed);
    if (gpuKind != GpuLanguageKind::None) {
        QString effectiveWs = workspaceRoot.trimmed();
        if (effectiveWs.isEmpty()) {
            const QString activeWs = normalizeLocalPath(ConfigManager::instance().workspacePath());
            const QString normFile = normalizeLocalPath(trimmed);
            if (!activeWs.isEmpty() && !normFile.isEmpty() &&
                (normFile == activeWs || normFile.startsWith(activeWs + QLatin1Char('/')))) {
                effectiveWs = activeWs;
            }
        }
        if (GpuSdkDetector::isGpuFileClangdEnabled(gpuKind, trimmed, effectiveWs,
                                                   explicitCompileCommandsDir)) {
            // Verified with local clangd 22.1.8: `.hip` uses `languageId = "hip"` (ROCm/HIP driver mode),
            // while `.cu`/`.cuh` use `languageId = "cuda"`.
            return (gpuKind == GpuLanguageKind::Hip) ? QStringLiteral("hip")
                                                     : QStringLiteral("cuda");
        }
        const QString hint = GpuSdkDetector::formatSkipHint(gpuKind, trimmed);
        if (outSkipHint) *outSkipHint = hint;
        (void)GpuSdkDetector::recordAndLogSkipOnce(gpuKind, trimmed, effectiveWs);
        return QString();
    }
    return QString();
}

QString ClangdLspClient::gpuSkipHintForFile(const QString& filePath,
                                            const QString& workspaceRoot,
                                            const QString& explicitCompileCommandsDir) {
    const GpuLanguageKind gpuKind = GpuSdkDetector::gpuKindForFile(filePath);
    if (gpuKind == GpuLanguageKind::None) return QString();
    QString hint;
    if (!languageIdForFile(filePath, workspaceRoot, explicitCompileCommandsDir, &hint).isEmpty()) {
        return QString();
    }
    return hint;
}

/**
 * @brief Synchronizes an open editor buffer with clangd via `textDocument/didOpen` or `textDocument/didChange`.
 */
void ClangdLspClient::syncDocument(const QString& filePath, const QString& sourceText) {
    const QString normPath = normalizeLocalPath(filePath);
    if (normPath.isEmpty() || QFileInfo(normPath).isDir()) {
        return;
    }
    const QString rootDir = resolveEffectiveRootDir(QFileInfo(normPath).absolutePath());
    const QString langId = languageIdForFile(normPath, rootDir, m_configuredCompileCommandsDir);
    if (langId.isEmpty()) {
        m_latestDiagnostics.remove(normPath);
        return;
    }
    if (m_restartScheduled) {
        m_openDocumentTexts.insert(normPath, sourceText);
        return;
    }
    if (!ensureServerInitialized(rootDir) && !m_captureOutboundForTest) {
        return;
    }

    const QString docUri = QUrl::fromLocalFile(normPath).toString();
    // Skip redundant `didChange` notifications when buffer contents have not changed so clangd
    // quick-fix WorkspaceEdits remain aligned with the active open document version.
    if (m_openDocumentVersions.contains(docUri) &&
        m_openDocumentTexts.contains(normPath) &&
        m_openDocumentTexts.value(normPath) == sourceText) {
        return;
    }

    m_openDocumentTexts.insert(normPath, sourceText);
    const int version = m_documentVersion++;

    // Send `didOpen` the first time clangd sees this URI, and `didChange` on subsequent edits.
    if (!m_openDocumentVersions.contains(docUri)) {
        applyFallbackCompileDbOverride(normPath, sourceText);
        m_openDocumentVersions.insert(docUri, version);
        sendJsonRpc(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("textDocument"), QJsonObject{
                    {QStringLiteral("uri"), docUri},
                    {QStringLiteral("languageId"), langId},
                    {QStringLiteral("version"), version},
                    {QStringLiteral("text"), sourceText}
                }}
            }}
        });
    } else {
        m_openDocumentVersions.insert(docUri, version);
        sendJsonRpc(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("method"), QStringLiteral("textDocument/didChange")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("textDocument"), QJsonObject{
                    {QStringLiteral("uri"), docUri},
                    {QStringLiteral("version"), version}
                }},
                {QStringLiteral("contentChanges"), QJsonArray{
                    QJsonObject{{QStringLiteral("text"), sourceText}}
                }}
            }}
        });
    }
}

void ClangdLspClient::closeDocument(const QString& filePath) {
    const QString normPath = normalizeLocalPath(filePath);
    if (normPath.isEmpty()) {
        return;
    }
    const QString docUri = QUrl::fromLocalFile(normPath).toString();
    const bool wasOpen = m_openDocumentVersions.remove(docUri) > 0;
    m_openDocumentTexts.remove(normPath);
    const bool hadDiags = m_latestDiagnostics.remove(normPath) > 0;
    m_semanticTokenCacheByFile.remove(normPath);
    m_latestInactiveRegions.remove(normPath);
    if (hadDiags) {
        emit diagnosticsPublished(normPath, {});
    }
    if (const int semReq = m_activeSemanticReqIdByFile.take(normPath); semReq > 0) {
        cancelRequest(semReq);
    }
    if (wasOpen && isRunning() && m_handshakeSent) {
        sendJsonRpc(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("method"), QStringLiteral("textDocument/didClose")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}}
            }}
        });
    }
}

bool ClangdLspClient::isDocumentOpen(const QString& filePath) const {
    const QString normPath = normalizeLocalPath(filePath);
    if (normPath.isEmpty()) {
        return false;
    }
    return m_openDocumentVersions.contains(QUrl::fromLocalFile(normPath).toString());
}

int ClangdLspClient::documentVersion(const QString& filePath) const {
    const QString normPath = normalizeLocalPath(filePath);
    if (normPath.isEmpty()) {
        return 0;
    }
    return m_openDocumentVersions.value(QUrl::fromLocalFile(normPath).toString(), 0);
}

/**
 * @brief Returns the most recently published diagnostics cached for `filePath`.
 * @param filePath Local filesystem path or `file://` URI of an opened translation unit.
 * @return Cached `QVector<LspDiagnostic>` from the latest `textDocument/publishDiagnostics` push.
 */
QVector<LspDiagnostic> ClangdLspClient::cachedDiagnosticsForFile(const QString& filePath) const {
    return m_latestDiagnostics.value(normalizeLocalPath(filePath));
}

/**
 * @brief Parses a JSON-RPC `textDocument/publishDiagnostics` notification into LspDiagnostic records.
 * @param jsonMessage Raw JSON payload or `Content-Length` framed LSP notification bytes.
 * @return Vector of 1-based line `LspDiagnostic` entries decoded from `params.diagnostics`.
 */
QVector<LspDiagnostic> ClangdLspClient::parsePublishDiagnostics(const QByteArray& jsonMessage) {
    QVector<LspDiagnostic> result;
    // Strip optional HTTP-like Content-Length header if present.
    QByteArray body = jsonMessage;
    const int sepIdx = body.indexOf("\r\n\r\n");
    if (sepIdx >= 0) {
        body = body.mid(sepIdx + 4);
    }
    // Parse JSON document and validate root object structure.
    QJsonParseError err = {};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return result;
    }
    const QJsonObject root = doc.object();
    const QJsonObject params = root.value(QStringLiteral("params")).toObject();
    const QJsonArray diags = params.contains(QStringLiteral("diagnostics"))
                                 ? params.value(QStringLiteral("diagnostics")).toArray()
                                 : root.value(QStringLiteral("diagnostics")).toArray();

    // Convert each 0-based LSP range entry into a 1-based line LspDiagnostic record.
    for (const QJsonValue val : diags) {
        if (!val.isObject()) continue;
        const QJsonObject dObj = val.toObject();
        const QJsonObject rangeObj = dObj.value(QStringLiteral("range")).toObject();
        const QJsonObject startObj = rangeObj.value(QStringLiteral("start")).toObject();
        const QJsonObject endObj = rangeObj.value(QStringLiteral("end")).toObject();

        LspDiagnostic diag;
        diag.line = startObj.value(QStringLiteral("line")).toInt(0) + 1;
        diag.column = startObj.value(QStringLiteral("character")).toInt(0);
        diag.endColumn = endObj.value(QStringLiteral("character")).toInt(diag.column + 1);
        diag.severity = dObj.value(QStringLiteral("severity")).toInt(1);
        diag.message = dObj.value(QStringLiteral("message")).toString().trimmed();
        result.append(diag);
    }
    return result;
}

/**
 * @brief Analyzes C/C++ source code for compiler errors and warnings via clangd `publishDiagnostics`.
 * @param sourceCode Full C/C++ translation unit text.
 * @param timeoutMs Maximum wait time in milliseconds for asynchronous clangd diagnostics.
 * @return Vector of compiler diagnostics with 1-based line numbers and column spans.
 */
QVector<LspDiagnostic> ClangdLspClient::analyzeSourceDiagnostics(const QString& sourceCode, std::chrono::milliseconds timeout) {
    if (sourceCode.trimmed().isEmpty()) {
        return {};
    }
    // Sync inline buffer with clangd and pump stdout until `publishDiagnostics` arrives for it.
    if (timeout > std::chrono::milliseconds::zero()) {
        const QString tempPath = materializeInlineBufferFile(QStringLiteral("gridlock_inline_diag.cpp"), sourceCode);
        if (!tempPath.isEmpty()) {
            m_latestDiagnostics.remove(tempPath);
            syncDocument(tempPath, sourceCode);
            QDeadlineTimer deadline(timeout);
            QProcess* const proc = m_process;
            if (m_process != nullptr && m_process == proc && m_process->state() == QProcess::Starting && !deadline.hasExpired()) {
                m_process->waitForStarted(static_cast<int>((std::min<qint64>)(deadline.remainingTime(), 1000)));
            }
            auto procAlive = [&]() { return m_process != nullptr && m_process == proc && m_process->state() == QProcess::Running; };
            if (procAlive()) {
                flushPendingOutbound();
                while (!deadline.hasExpired() && !m_latestDiagnostics.contains(tempPath) && procAlive()) {
                    m_process->waitForReadyRead(static_cast<int>((std::min<qint64>)(50, (std::max<qint64>)(10, deadline.remainingTime()))));
                    if (!procAlive()) break;
                    drainIncomingMessages();
                }
                if (m_latestDiagnostics.contains(tempPath)) {
                    const auto diags = m_latestDiagnostics.value(tempPath);
                    closeDocument(tempPath);
                    return diags;
                }
            }
            closeDocument(tempPath);
        }
    }

    // Fallback scalar-string mismatch check only when clangd is unavailable or timed out.
    QVector<LspDiagnostic> fallback;
    const QStringList lines = sourceCode.split(QLatin1Char('\n'));
    static const QRegularExpression scalarStringInitRe(
        QStringLiteral("^\\s*(?:const\\s+)?(int|long|short|unsigned|double|float|bool|size_t|uint64_t|int64_t)\\s+([A-Za-z_][A-Za-z0-9_]*)\\s*=\\s*\"([^\"]*)\""));
    for (int i = 0; i < lines.size(); ++i) {
        const auto match = scalarStringInitRe.match(lines.at(i));
        if (match.hasMatch()) {
            fallback.append({i + 1, (std::max)(0, static_cast<int>(lines.at(i).indexOf(match.captured(1)))),
                             static_cast<int>(lines.at(i).size()), 1,
                             QStringLiteral("Cannot initialize a variable of type '%1' with a string literal").arg(match.captured(1))});
        }
    }
    return fallback;
}

}  // namespace gridlock::core
