/**
 * @file ClangdLspNavigation.cpp
 * @brief Workspace-aware clangd JSON-RPC 2.0 navigation, references, AST rename, and diagnostics.
 *
 * Implements `compile_commands.json` auto-discovery, live `didOpen`/`didChange` buffer
 * synchronization, `textDocument/publishDiagnostics` parsing, cross-file `textDocument/definition`,
 * `textDocument/references`, and range-accurate `textDocument/rename` `WorkspaceEdit` application.
 */

#include "ClangdLspClient.hpp"
#include "ClangdLspTextHelpers.hpp"
#include "../utils/ErrorLog.hpp"

#include <algorithm>
#include <mutex>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace gridlock::core {

using detail::LspTextEditSpan;
using detail::applyTextEditsBottomUp;
using detail::extractHoverMarkdown;
using detail::extractSymbolAtColumn;
using detail::materializeInlineBufferFile;
using detail::normalizeLocalPath;
using detail::scanCodeIdentifierMatches;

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

    // Walk ancestor directories checking `builddir`, `build`, `build_meson`, `build_cmake`, then `<dir>`.
    while (true) {
        for (const QString& sub : {QStringLiteral("builddir"), QStringLiteral("build"),
                                   QStringLiteral("build_meson"), QStringLiteral("build_cmake")}) {
            const QString candidate = dir.filePath(sub + QStringLiteral("/compile_commands.json"));
            if (QFileInfo::exists(candidate)) {
                return normalizeLocalPath(dir.filePath(sub));
            }
        }
        if (QFileInfo::exists(dir.filePath(QStringLiteral("compile_commands.json")))) {
            return normalizeLocalPath(dir.absolutePath());
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    return {};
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
    ensureServerInitialized(cleanRoot);
}

/**
 * @brief Synchronizes an open editor buffer with clangd via `textDocument/didOpen` or `textDocument/didChange`.
 */
void ClangdLspClient::syncDocument(const QString& filePath, const QString& sourceText) {
    const QString normPath = normalizeLocalPath(filePath);
    if (normPath.isEmpty() || QFileInfo(normPath).isDir()) {
        return;
    }
    if (m_restartScheduled) {
        m_openDocumentTexts.insert(normPath, sourceText);
        return;
    }
    const QString rootDir = resolveEffectiveRootDir(QFileInfo(normPath).absolutePath());
    if (!ensureServerInitialized(rootDir)) {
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
                    {QStringLiteral("languageId"), QStringLiteral("cpp")},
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

/**
 * @brief Queries rich symbol/type/Doxygen hover markdown at a source position via clangd `textDocument/hover`.
 * @param sourceCode Full C/C++ translation unit text.
 * @param oneBasedLine 1-based cursor line number.
 * @param zeroBasedColumn 0-based cursor character column.
 * @param timeoutMs Maximum wait time in milliseconds for clangd response.
 * @return Markdown hover summary string containing resolved declaration signature and docs.
 */
QString ClangdLspClient::requestHoverInfo(const QString& sourceCode, int oneBasedLine, int zeroBasedColumn, std::chrono::milliseconds timeout) {
    const QStringList lines = sourceCode.split(QLatin1Char('\n'));
    if (oneBasedLine < 1 || oneBasedLine > lines.size()) {
        return {};
    }
    // Synchronize inline buffer and issue `textDocument/hover` against the live clangd session.
    if (timeout > std::chrono::milliseconds::zero()) {
        const QString tempPath = materializeInlineBufferFile(QStringLiteral("gridlock_inline_hover.cpp"), sourceCode);
        if (!tempPath.isEmpty()) {
            syncDocument(tempPath, sourceCode);
            QDeadlineTimer deadline(timeout);
            if (m_process && m_process->state() == QProcess::Starting && !deadline.hasExpired()) {
                m_process->waitForStarted(static_cast<int>((std::min<qint64>)(deadline.remainingTime(), 1000)));
            }
            QString markdown;
            if (m_process && m_process->state() == QProcess::Running && !deadline.hasExpired()) {
                flushPendingOutbound();
                const int hoverId = m_nextRequestId++;
                sendJsonRpc(QJsonObject{
                    {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                    {QStringLiteral("id"), hoverId},
                    {QStringLiteral("method"), QStringLiteral("textDocument/hover")},
                    {QStringLiteral("params"), QJsonObject{
                        {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), QUrl::fromLocalFile(tempPath).toString()}}},
                        {QStringLiteral("position"), QJsonObject{{QStringLiteral("line"), oneBasedLine - 1}, {QStringLiteral("character"), zeroBasedColumn}}}
                    }}
                });
                const auto remaining = std::chrono::milliseconds((std::max<qint64>)(1, deadline.remainingTime()));
                markdown = extractHoverMarkdown(
                    readResponseForId(hoverId, remaining).value(QStringLiteral("result")).toObject());
            }
            closeDocument(tempPath);
            if (!markdown.isEmpty()) {
                return markdown;
            }
        }
    }

    // Fallback formatting when clangd is absent or cursor sits on whitespace.
    const QString& targetLine = lines.at(oneBasedLine - 1);
    const QString symbol = extractSymbolAtColumn(targetLine, zeroBasedColumn);
    return symbol.isEmpty() ? targetLine.trimmed()
                            : QStringLiteral("```cpp\n%1\n```\nSymbol: `%2`").arg(targetLine.trimmed(), symbol);
}

/**
 * @brief Resolves cross-file declaration/definition via clangd `textDocument/definition`.
 * @param filePath Canonical or absolute path of the active translation unit on disk.
 * @param sourceText Current in-memory editor text for `filePath`.
 * @param zeroBasedLine 0-based cursor line index.
 * @param zeroBasedCol 0-based cursor character column index.
 * @param timeoutMs Maximum JSON-RPC wait budget in milliseconds.
 * @return Resolved `LspLocation` with canonical target `filePath`, 1-based `line`, and 0-based `column`.
 */
LspLocation ClangdLspClient::findDefinition(const QString& filePath, const QString& sourceText,
                                            int zeroBasedLine, int zeroBasedCol, std::chrono::milliseconds timeout) {
    const QString normPath = normalizeLocalPath(filePath);
    const QString rootDir = resolveEffectiveRootDir(normPath.isEmpty() ? QString() : QFileInfo(normPath).absolutePath());

    // Perform genuine clangd JSON-RPC `textDocument/definition` round-trip when clangd is available.
    if (!normPath.isEmpty() && timeout > std::chrono::milliseconds::zero() && ensureServerInitialized(rootDir)) {
        syncDocument(normPath, sourceText);
        const QString docUri = QUrl::fromLocalFile(normPath).toString();

        // Helper lambda issuing `textDocument/definition` at a specific 0-based character column.
        auto queryAtCol = [&](int col, std::chrono::milliseconds budget) -> LspLocation {
            const int reqId = m_nextRequestId++;
            sendJsonRpc(QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), reqId},
                {QStringLiteral("method"), QStringLiteral("textDocument/definition")},
                {QStringLiteral("params"), QJsonObject{
                    {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
                    {QStringLiteral("position"), QJsonObject{
                        {QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                        {QStringLiteral("character"), (std::max)(0, col)}
                    }}
                }}
            });
            const QJsonObject resp = readResponseForId(reqId, budget);
            const QJsonValue resVal = resp.value(QStringLiteral("result"));
            QJsonObject locObj;
            if (resVal.isArray() && !resVal.toArray().isEmpty()) {
                locObj = resVal.toArray().first().toObject();
            } else if (resVal.isObject()) {
                locObj = resVal.toObject();
            }
            if (locObj.isEmpty()) {
                return {};
            }
            // Support both standard `Location` (`uri` + `range`) and `LocationLink` (`targetUri` + `targetSelectionRange`).
            const QString targetUri = locObj.contains(QStringLiteral("targetUri"))
                                          ? locObj.value(QStringLiteral("targetUri")).toString()
                                          : locObj.value(QStringLiteral("uri")).toString();
            const QJsonObject rangeObj = locObj.contains(QStringLiteral("targetSelectionRange"))
                                             ? locObj.value(QStringLiteral("targetSelectionRange")).toObject()
                                             : (locObj.contains(QStringLiteral("targetRange"))
                                                    ? locObj.value(QStringLiteral("targetRange")).toObject()
                                                    : locObj.value(QStringLiteral("range")).toObject());
            const QJsonObject startObj = rangeObj.value(QStringLiteral("start")).toObject();
            const QJsonObject endObj = rangeObj.value(QStringLiteral("end")).toObject();
            return LspLocation{
                normalizeLocalPath(targetUri),
                startObj.value(QStringLiteral("line")).toInt(0) + 1,
                startObj.value(QStringLiteral("character")).toInt(0),
                endObj.value(QStringLiteral("character")).toInt(0)};
        };

        // Probe exact cursor column first, then step one character left if positioned at identifier end.
        LspLocation resolved = queryAtCol(zeroBasedCol, timeout);
        if (resolved.line <= 0 && zeroBasedCol > 0) {
            resolved = queryAtCol(zeroBasedCol - 1, (std::max)(std::chrono::milliseconds(150), timeout / 2));
        }
        return resolved;
    }

    // Fallback to lexical scan strictly when `clangd` binary is missing on the host system.
    const QStringList lines = sourceText.split(QLatin1Char('\n'));
    if (zeroBasedLine < 0 || zeroBasedLine >= lines.size()) return {};
    const QString sym = extractSymbolAtColumn(lines.at(zeroBasedLine), zeroBasedCol);
    const auto matches = scanCodeIdentifierMatches(sourceText, sym);
    if (!matches.isEmpty()) {
        return LspLocation{normPath, matches.first().lineOneBased, matches.first().colZeroBased,
                           matches.first().colZeroBased + static_cast<int>(sym.size())};
    }
    return {};
}

/**
 * @brief Resolves the declaration/definition location in an inline source buffer (1-based line).
 * @param sourceCode Full C/C++ translation unit text.
 * @param oneBasedLine 1-based cursor line number.
 * @param zeroBasedCol 0-based cursor character column.
 * @param timeoutMs Maximum JSON-RPC wait budget in milliseconds.
 * @return Resolved `LspLocation` with 1-based `line` and 0-based `column`.
 */
LspLocation ClangdLspClient::findDefinition(const QString& sourceCode, int oneBasedLine, int zeroBasedCol, std::chrono::milliseconds timeout) {
    const QString tempPath = materializeInlineBufferFile(QStringLiteral("gridlock_inline_def.cpp"), sourceCode);
    const LspLocation loc = findDefinition(tempPath, sourceCode, (std::max)(0, oneBasedLine - 1), zeroBasedCol, timeout);
    if (!tempPath.isEmpty()) closeDocument(tempPath);
    return loc;
}

QVector<LspLocation> ClangdLspClient::findReferences(const QString& filePath, const QString& sourceText,
                                                     int zeroBasedLine, int zeroBasedCol, std::chrono::milliseconds timeout) {
    const QString normPath = normalizeLocalPath(filePath);
    const QString rootDir = resolveEffectiveRootDir(normPath.isEmpty() ? QString() : QFileInfo(normPath).absolutePath());

    // Query live `clangd` `textDocument/references` with `includeDeclaration: true` when daemon is available.
    if (!normPath.isEmpty() && timeout > std::chrono::milliseconds::zero() && ensureServerInitialized(rootDir)) {
        syncDocument(normPath, sourceText);
        const QString docUri = QUrl::fromLocalFile(normPath).toString();
        const int reqId = m_nextRequestId++;
        sendJsonRpc(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), reqId},
            {QStringLiteral("method"), QStringLiteral("textDocument/references")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
                {QStringLiteral("position"), QJsonObject{
                    {QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                    {QStringLiteral("character"), (std::max)(0, zeroBasedCol)}
                }},
                {QStringLiteral("context"), QJsonObject{{QStringLiteral("includeDeclaration"), true}}}
            }}
        });
        const QJsonObject resp = readResponseForId(reqId, timeout);
        const QJsonArray arr = resp.value(QStringLiteral("result")).toArray();
        QVector<LspLocation> locs;
        locs.reserve(arr.size());
        for (const QJsonValue v : arr) {
            const QJsonObject o = v.toObject();
            const QJsonObject r = o.value(QStringLiteral("range")).toObject();
            const QJsonObject s = r.value(QStringLiteral("start")).toObject();
            const QJsonObject e = r.value(QStringLiteral("end")).toObject();
            locs.append(LspLocation{
                normalizeLocalPath(o.value(QStringLiteral("uri")).toString()),
                s.value(QStringLiteral("line")).toInt(0) + 1,
                s.value(QStringLiteral("character")).toInt(0),
                e.value(QStringLiteral("character")).toInt(0)});
        }
        return locs;
    }

    // Fallback to lexical code-only scan strictly when `clangd` binary is missing on host.
    QVector<LspLocation> fallback;
    const QStringList lines = sourceText.split(QLatin1Char('\n'));
    if (zeroBasedLine < 0 || zeroBasedLine >= lines.size()) return fallback;
    const QString sym = extractSymbolAtColumn(lines.at(zeroBasedLine), zeroBasedCol);
    for (const auto& m : scanCodeIdentifierMatches(sourceText, sym)) {
        fallback.append({normPath, m.lineOneBased, m.colZeroBased, m.colZeroBased + static_cast<int>(sym.size())});
    }
    return fallback;
}

QVector<LspLocation> ClangdLspClient::findReferences(const QString& sourceCode, int oneBasedLine, int zeroBasedCol, std::chrono::milliseconds timeout) {
    const QString tempPath = materializeInlineBufferFile(QStringLiteral("gridlock_inline_refs.cpp"), sourceCode);
    const auto refs = findReferences(tempPath, sourceCode, (std::max)(0, oneBasedLine - 1), zeroBasedCol, timeout);
    if (!tempPath.isEmpty()) closeDocument(tempPath);
    return refs;
}

QHash<QString, QString> ClangdLspClient::renameSymbol(const QString& filePath, const QString& sourceText,
                                                    int zeroBasedLine, int zeroBasedCol,
                                                    const QString& newName, std::chrono::milliseconds timeout) {
    QHash<QString, QString> updatedFiles;
    if (newName.trimmed().isEmpty()) {
        return updatedFiles;
    }
    const QString normPath = normalizeLocalPath(filePath);
    const QString rootDir = resolveEffectiveRootDir(normPath.isEmpty() ? QString() : QFileInfo(normPath).absolutePath());

    // Dispatch a single non-spinning `textDocument/rename` request when clangd is available.
    if (!normPath.isEmpty() && timeout > std::chrono::milliseconds::zero() && ensureServerInitialized(rootDir)) {
        syncDocument(normPath, sourceText);
        const QString docUri = QUrl::fromLocalFile(normPath).toString();
        const int reqId = m_nextRequestId++;
        sendJsonRpc(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), reqId},
            {QStringLiteral("method"), QStringLiteral("textDocument/rename")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), docUri}}},
                {QStringLiteral("position"), QJsonObject{
                    {QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                    {QStringLiteral("character"), (std::max)(0, zeroBasedCol)}
                }},
                {QStringLiteral("newName"), newName.trimmed()}
            }}
        });
        const QJsonObject resp = readResponseForId(reqId, timeout);
        const QJsonObject editRoot = resp.value(QStringLiteral("result")).toObject();
        QHash<QString, QString> inMemory = m_openDocumentTexts;
        if (!normPath.isEmpty() && !sourceText.isEmpty()) inMemory.insert(normPath, sourceText);
        return applyWorkspaceEditJson(editRoot, inMemory);
    }

    // Fallback to lexer-aware code-only token replacement strictly when `clangd` is absent on host.
    const QStringList lines = sourceText.split(QLatin1Char('\n'));
    if (zeroBasedLine >= 0 && zeroBasedLine < lines.size()) {
        const QString sym = extractSymbolAtColumn(lines.at(zeroBasedLine), zeroBasedCol);
        const auto matches = scanCodeIdentifierMatches(sourceText, sym);
        QString out = sourceText;
        for (int i = static_cast<int>(matches.size()) - 1; i >= 0; --i) {
            out.replace(matches.at(i).offset, static_cast<int>(sym.size()), newName.trimmed());
        }
        updatedFiles.insert(normPath, out);
    }
    return updatedFiles;
}

QString ClangdLspClient::renameSymbolInSource(const QString& sourceCode, int oneBasedLine, int zeroBasedCol,
                                              const QString& newName, std::chrono::milliseconds timeout) {
    if (sourceCode.isEmpty() || newName.trimmed().isEmpty()) {
        return sourceCode;
    }
    const QString tempPath = materializeInlineBufferFile(QStringLiteral("gridlock_inline_rename.cpp"), sourceCode);
    const auto edits = renameSymbol(tempPath, sourceCode, (std::max)(0, oneBasedLine - 1), zeroBasedCol, newName, timeout);
    if (!tempPath.isEmpty()) closeDocument(tempPath);
    return edits.value(tempPath, sourceCode);
}

QHash<QString, QString> ClangdLspClient::applyWorkspaceEditJson(
    const QJsonObject& editRoot, const QHash<QString, QString>& inMemoryFiles) {
    QHash<QString, QVector<LspTextEditSpan>> fileEdits;
    auto appendJsonEdits = [&](const QString& uri, const QJsonArray& arr) {
        const QString targetPath = normalizeLocalPath(uri);
        if (targetPath.isEmpty()) return;
        auto& vec = fileEdits[targetPath];
        for (const QJsonValue ev : arr) {
            const QJsonObject eo = ev.toObject();
            const QJsonObject r = eo.value(QStringLiteral("range")).toObject();
            const QJsonObject s = r.value(QStringLiteral("start")).toObject();
            const QJsonObject e = r.value(QStringLiteral("end")).toObject();
            vec.append({s.value(QStringLiteral("line")).toInt(0),
                        s.value(QStringLiteral("character")).toInt(0),
                        e.value(QStringLiteral("line")).toInt(0),
                        e.value(QStringLiteral("character")).toInt(0),
                        eo.value(QStringLiteral("newText")).toString()});
        }
    };

    // Per LSP 3.17, prefer `documentChanges` over `changes` when both are provided.
    const QJsonArray docChanges = editRoot.value(QStringLiteral("documentChanges")).toArray();
    if (!docChanges.isEmpty()) {
        for (const QJsonValue dcv : docChanges) {
            const QJsonObject dco = dcv.toObject();
            const QString uri = dco.value(QStringLiteral("textDocument")).toObject().value(QStringLiteral("uri")).toString();
            if (!uri.isEmpty()) appendJsonEdits(uri, dco.value(QStringLiteral("edits")).toArray());
        }
    } else {
        const QJsonObject changesObj = editRoot.value(QStringLiteral("changes")).toObject();
        for (auto it = changesObj.begin(); it != changesObj.end(); ++it) {
            appendJsonEdits(it.key(), it.value().toArray());
        }
    }

    QHash<QString, QString> updatedFiles;
    for (auto it = fileEdits.constBegin(); it != fileEdits.constEnd(); ++it) {
        QString baseText;
        if (inMemoryFiles.contains(it.key())) {
            baseText = inMemoryFiles.value(it.key());
        } else {
            QFile f(it.key());
            if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                baseText = QString::fromUtf8(f.readAll()).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            }
        }
        if (!baseText.isEmpty()) {
            updatedFiles.insert(it.key(), applyTextEditsBottomUp(baseText, it.value()));
        }
    }
    return updatedFiles;
}

QString ClangdLspClient::switchSourceHeader(const QString& filePath,
                                            std::chrono::milliseconds timeout) {
    const QString normPath = normalizeLocalPath(filePath);
    if (normPath.isEmpty() || timeout.count() <= 0 || !isRunning() || !m_handshakeSent) {
        return {};
    }
    const int reqId = m_nextRequestId++;
    sendJsonRpc(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), reqId},
        {QStringLiteral("method"), QStringLiteral("textDocument/switchSourceHeader")},
        {QStringLiteral("params"),
         QJsonObject{{QStringLiteral("uri"), QUrl::fromLocalFile(normPath).toString()}}},
    });
    const QJsonObject resp = readResponseForId(reqId, timeout);
    if (resp.isEmpty() || resp.contains(QStringLiteral("error"))) {
        return {};
    }
    const QJsonValue resVal = resp.value(QStringLiteral("result"));
    if (!resVal.isString()) {
        return {};
    }
    const QString uriStr = resVal.toString().trimmed();
    if (uriStr.isEmpty()) {
        return {};
    }
    const QUrl url(uriStr);
    return url.isLocalFile() ? normalizeLocalPath(url.toLocalFile()) : normalizeLocalPath(uriStr);
}

}  // namespace gridlock::core
