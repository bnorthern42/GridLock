/**
 * @file ClangdLspNavigation.cpp
 * @brief Workspace-aware clangd JSON-RPC 2.0 hover, navigation, references, AST rename, and source/header switching.
 *
 * Implements `textDocument/hover`, cross-file `textDocument/definition`, `textDocument/references`,
 * range-accurate `textDocument/rename` `WorkspaceEdit` application, and `textDocument/switchSourceHeader`.
 */

#include "ClangdLspClient.hpp"
#include "ClangdLspTextHelpers.hpp"

#include <algorithm>

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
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

LspWorkspaceEdit ClangdLspClient::renameForFileSync(const QString& filePath,
                                                    const QString& sourceText,
                                                    int zeroBasedLine,
                                                    int utf16Col,
                                                    const QString& newName,
                                                    int timeoutMs,
                                                    QString* outError) {
    if (newName.trimmed().isEmpty() || !isSupportedFile(filePath)) {
        if (outError) *outError = QStringLiteral("Invalid rename request.");
        return {};
    }
    const QString normPath = normalizeLocalPath(filePath);
    const QString rootDir = resolveEffectiveRootDir(normPath.isEmpty() ? QString() : QFileInfo(normPath).absolutePath());
    const auto timeout = std::chrono::milliseconds((std::max)(100, timeoutMs));
    if (!normPath.isEmpty() && ensureServerInitialized(rootDir)) {
        syncDocument(normPath, sourceText);
        const int reqId = m_nextRequestId++;
        sendJsonRpc(QJsonObject{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), reqId},
            {QStringLiteral("method"), QStringLiteral("textDocument/rename")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), QUrl::fromLocalFile(normPath).toString()}}},
                {QStringLiteral("position"), QJsonObject{
                    {QStringLiteral("line"), (std::max)(0, zeroBasedLine)},
                    {QStringLiteral("character"), (std::max)(0, utf16Col)}
                }},
                {QStringLiteral("newName"), newName.trimmed()}
            }}
        });
        const QJsonObject resp = readResponseForId(reqId, timeout);
        if (resp.contains(QStringLiteral("error")) && resp.value(QStringLiteral("error")).isObject()) {
            if (outError) {
                *outError = resp.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
            }
            return {};
        }
        return LspWorkspaceEdit::fromJson(resp.value(QStringLiteral("result")).toObject());
    }

    // Lexical fallback strictly when clangd binary is absent on host.
    LspWorkspaceEdit fallbackEdit;
    const QStringList lines = sourceText.split(QLatin1Char('\n'));
    if (zeroBasedLine >= 0 && zeroBasedLine < lines.size()) {
        const QString sym = extractSymbolAtColumn(lines.at(zeroBasedLine), utf16Col);
        const auto matches = scanCodeIdentifierMatches(sourceText, sym);
        if (!matches.isEmpty()) {
            LspTextDocumentEdit docEdits;
            docEdits.uri = QUrl::fromLocalFile(normPath).toString();
            docEdits.filePath = normPath;
            docEdits.rawFilePath = normPath;
            for (const auto& m : matches) {
                LspTextEdit te;
                te.range = LspRange{{m.lineOneBased - 1, m.colZeroBased},
                                    {m.lineOneBased - 1, m.colZeroBased + static_cast<int>(sym.size())}};
                te.newText = newName.trimmed();
                docEdits.edits.append(std::move(te));
            }
            fallbackEdit.documentEdits.append(std::move(docEdits));
            fallbackEdit.orderedSteps.append(LspDocumentChangeStep{false, 0});
        }
    }
    return fallbackEdit;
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
