/**
 * @file ClangdLspTextHelpers.hpp
 * @brief Header-only path normalization, LSP hover markdown extraction, WorkspaceEdit, and lexical fallback helpers.
 *
 * Extracted from `ClangdLspNavigation.cpp` to keep all LSP translation units strictly
 * below the 800-line complexity ceiling while sharing deterministic parsing utilities
 * across `ClangdLspClient.cpp` and `ClangdLspNavigation.cpp`.
 */

#pragma once

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>
#include <QVector>

namespace gridlock::core::detail {

/**
 * @brief Normalizes a local file path or `file://` URI into a canonical filesystem path when present.
 * @param rawPath Input file path or URI string.
 * @return Canonical local path if the file (or its parent directory) exists on disk, otherwise absolute file path.
 */
inline QString normalizeLocalPath(const QString& rawPath) {
    const QString trimmed = rawPath.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    // Decode `file://` URIs into native filesystem paths first.
    const QString localCandidate = trimmed.startsWith(QStringLiteral("file://"))
                                       ? QUrl(trimmed).toLocalFile()
                                       : trimmed;
    if (localCandidate.isEmpty()) {
        return {};
    }
    const QFileInfo fi(localCandidate);
    if (fi.exists()) {
        const QString canon = fi.canonicalFilePath();
        if (!canon.isEmpty()) {
            return canon;
        }
    }
    const QFileInfo parentInfo(fi.absolutePath());
    if (parentInfo.exists()) {
        const QString canonParent = parentInfo.canonicalFilePath();
        if (!canonParent.isEmpty()) {
            return QDir(canonParent).filePath(fi.fileName());
        }
    }
    return fi.absoluteFilePath();
}

/**
 * @brief Extracts hover tooltip Markdown from an LSP `textDocument/hover` `result` object.
 *
 * Supports structured `MarkupContent` (`{kind, value}`), plain legacy `MarkedString` strings,
 * and heterogeneous `MarkedString[]` arrays concatenated with newlines.
 *
 * @param resultObj JSON object stored under the `result` key of a hover response.
 * @return Extracted hover text, or empty string when absent.
 */
inline QString extractHoverMarkdown(const QJsonObject& resultObj) {
    if (!resultObj.contains(QStringLiteral("contents"))) {
        return {};
    }
    const QJsonValue contentsVal = resultObj.value(QStringLiteral("contents"));
    if (contentsVal.isObject()) {
        return contentsVal.toObject().value(QStringLiteral("value")).toString().trimmed();
    }
    if (contentsVal.isString()) {
        return contentsVal.toString().trimmed();
    }
    if (contentsVal.isArray()) {
        QStringList parts;
        const QJsonArray arr = contentsVal.toArray();
        parts.reserve(arr.size());
        for (const QJsonValue& item : arr) {
            if (item.isString()) {
                const QString s = item.toString();
                if (!s.isEmpty()) parts.append(s);
            } else if (item.isObject()) {
                const QString v = item.toObject().value(QStringLiteral("value")).toString();
                if (!v.isEmpty()) parts.append(v);
            }
        }
        return parts.join(QLatin1Char('\n')).trimmed();
    }
    return {};
}

/**
 * @brief Extracts the C++ identifier token at or immediately left of `zeroBasedCol` on `targetLine`.
 * @param targetLine Single line of C/C++ source text.
 * @param zeroBasedCol 0-based character column index.
 * @return Extracted identifier token, or empty string if none is adjacent.
 */
inline QString extractSymbolAtColumn(const QString& targetLine, int zeroBasedCol) {
    if (targetLine.isEmpty()) {
        return {};
    }
    int col = std::clamp(zeroBasedCol, 0, static_cast<int>(targetLine.size()) - 1);
    while (col > 0 && !targetLine.at(col).isLetterOrNumber() && targetLine.at(col) != QLatin1Char('_')) {
        --col;
    }
    if (!targetLine.at(col).isLetterOrNumber() && targetLine.at(col) != QLatin1Char('_')) {
        return {};
    }
    int start = col;
    int end = col;
    while (start > 0 && (targetLine.at(start - 1).isLetterOrNumber() || targetLine.at(start - 1) == QLatin1Char('_'))) {
        --start;
    }
    while (end < targetLine.size() && (targetLine.at(end).isLetterOrNumber() || targetLine.at(end) == QLatin1Char('_'))) {
        ++end;
    }
    return targetLine.mid(start, end - start).trimmed();
}

/**
 * @struct LspTextEditSpan
 * @brief Represents a single character-offset edit decoded from an LSP `WorkspaceEdit`.
 */
struct LspTextEditSpan {
    int startLine = 0;   ///< 0-based start line.
    int startChar = 0;   ///< 0-based start character offset.
    int endLine = 0;     ///< 0-based end line.
    int endChar = 0;     ///< 0-based end character offset.
    QString newText;     ///< Replacement text payload.
};

/**
 * @brief Applies a list of LSP `TextEdit` entries bottom-up to `originalText`.
 *
 * Sorts edits in descending `(startOffset, endOffset)` order so earlier line and
 * character offsets remain invariant while applying multi-site replacements.
 *
 * @param originalText Source buffer text with `\n` line endings.
 * @param edits Unordered vector of LSP range edits for a single document.
 * @return Updated document string with all edits applied accurately.
 */
inline QString applyTextEditsBottomUp(const QString& originalText, const QVector<LspTextEditSpan>& edits) {
    if (edits.isEmpty()) {
        return originalText;
    }
    // Precompute 0-based character start offset of every line in `originalText`.
    QVector<int> lineStarts;
    lineStarts.reserve(originalText.count(QLatin1Char('\n')) + 2);
    lineStarts.append(0);
    for (int i = 0; i < originalText.size(); ++i) {
        if (originalText.at(i) == QLatin1Char('\n')) {
            lineStarts.append(i + 1);
        }
    }

    // Helper converting `(0-based line, 0-based character)` into an absolute QString index.
    auto toOffset = [&](int line, int character) -> int {
        if (line <= 0) {
            const int firstEnd = (lineStarts.size() > 1) ? (lineStarts.at(1) - 1) : static_cast<int>(originalText.size());
            return std::clamp(character, 0, (std::max)(0, firstEnd));
        }
        if (line >= lineStarts.size()) {
            return static_cast<int>(originalText.size());
        }
        const int startOff = lineStarts.at(line);
        const int endOff = (line + 1 < lineStarts.size())
                               ? (lineStarts.at(line + 1) - 1)
                               : static_cast<int>(originalText.size());
        return std::clamp(startOff + character, startOff, (std::max)(startOff, endOff));
    };

    struct ResolvedEdit {
        int startOff = 0;
        int endOff = 0;
        QString replacement;
    };
    QVector<ResolvedEdit> resolved;
    resolved.reserve(edits.size());
    for (const auto& e : edits) {
        const int s = toOffset(e.startLine, e.startChar);
        const int f = (std::max)(s, toOffset(e.endLine, e.endChar));
        resolved.append({s, f, e.newText});
    }

    // Sort descending by start offset so bottom-up replacement never shifts preceding spans.
    std::sort(resolved.begin(), resolved.end(), [](const ResolvedEdit& a, const ResolvedEdit& b) {
        return (a.startOff != b.startOff) ? (a.startOff > b.startOff) : (a.endOff > b.endOff);
    });

    QString updated = originalText;
    for (const auto& r : resolved) {
        updated.replace(r.startOff, r.endOff - r.startOff, r.replacement);
    }
    return updated;
}

/**
 * @struct LexicalTokenMatch
 * @brief Exact code-only identifier location found by `scanCodeIdentifierMatches`.
 */
struct LexicalTokenMatch {
    int offset = 0;
    int lineOneBased = 1;
    int colZeroBased = 0;
};

/**
 * @brief Lexer-aware identifier scanner used strictly when the `clangd` binary is unavailable on host.
 *
 * Tracks `//` line comments, C-style block comments, double-quoted string literals, and character
 * literals so fallback token queries and renames never corrupt comments or string constants.
 */
inline QVector<LexicalTokenMatch> scanCodeIdentifierMatches(const QString& sourceText, const QString& targetIdent) {
    QVector<LexicalTokenMatch> matches;
    if (targetIdent.isEmpty()) {
        return matches;
    }
    bool inLineComment = false;
    bool inBlockComment = false;
    bool inString = false;
    bool inChar = false;
    int lineOneBased = 1;
    int lineStartIdx = 0;

    // Walk source buffer character-by-character skipping comments and string/character literals.
    const int n = static_cast<int>(sourceText.size());
    for (int i = 0; i < n; ++i) {
        const QChar c = sourceText.at(i);
        const QChar next = (i + 1 < n) ? sourceText.at(i + 1) : QChar();

        if (c == QLatin1Char('\n')) {
            inLineComment = false;
            ++lineOneBased;
            lineStartIdx = i + 1;
            continue;
        }
        if (inLineComment) continue;
        if (inBlockComment) {
            if (c == QLatin1Char('*') && next == QLatin1Char('/')) {
                inBlockComment = false;
                ++i;
            }
            continue;
        }
        if (inString) {
            if (c == QLatin1Char('\\') && i + 1 < n) ++i;
            else if (c == QLatin1Char('"')) inString = false;
            continue;
        }
        if (inChar) {
            if (c == QLatin1Char('\\') && i + 1 < n) ++i;
            else if (c == QLatin1Char('\'')) inChar = false;
            continue;
        }

        // Transition into comments or string/char literals when delimiters appear in code state.
        if (c == QLatin1Char('/') && next == QLatin1Char('/')) {
            inLineComment = true;
            ++i;
            continue;
        }
        if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
            inBlockComment = true;
            ++i;
            continue;
        }
        if (c == QLatin1Char('"')) {
            inString = true;
            continue;
        }
        if (c == QLatin1Char('\'')) {
            inChar = true;
            continue;
        }

        // Parse maximal C++ identifier token `[A-Za-z_][A-Za-z0-9_]*` and compare against targetIdent.
        if (c.isLetter() || c == QLatin1Char('_')) {
            const int tokStart = i;
            while (i + 1 < n && (sourceText.at(i + 1).isLetterOrNumber() || sourceText.at(i + 1) == QLatin1Char('_'))) {
                ++i;
            }
            const int tokLen = i - tokStart + 1;
            if (sourceText.mid(tokStart, tokLen) == targetIdent) {
                matches.append({tokStart, lineOneBased, tokStart - lineStartIdx});
            }
        }
    }
    return matches;
}

/**
 * @brief Returns the process-private `0700` temporary directory used for transient inline clangd buffers.
 */
inline QString privateInlineBufferDir() {
    static QTemporaryDir s_privateDir(QDir::tempPath() + QStringLiteral("/gridlock-lsp-XXXXXX"));
    if (!s_privateDir.isValid()) {
        return {};
    }
    QFile::setPermissions(s_privateDir.path(),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    return s_privateDir.path();
}

/**
 * @brief Writes an inline C++ snippet to a private temporary file (`0700` dir, checked write) for clangd TU queries.
 * @return Canonical path to the materialized file, or an empty string on I/O failure.
 */
inline QString materializeInlineBufferFile(const QString& fileTag, const QString& sourceCode) {
    const QString dirPath = privateInlineBufferDir();
    const QString safeName = QFileInfo(fileTag.trimmed()).fileName();
    if (dirPath.isEmpty() || safeName.isEmpty()) {
        return {};
    }
    const QString tempPath = QDir(dirPath).filePath(safeName);
    QFile f(tempPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return {};
    }
    const QByteArray utf8 = sourceCode.toUtf8();
    const qint64 written = f.write(utf8);
    const bool flushed = f.flush();
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    f.close();
    if (written != utf8.size() || !flushed) {
        QFile::remove(tempPath);
        return {};
    }
    return normalizeLocalPath(tempPath);
}

}  // namespace gridlock::core::detail
