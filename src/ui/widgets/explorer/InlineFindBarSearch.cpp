/**
 * @file InlineFindBarSearch.cpp
 * @brief RFC 3629 UTF-8 matching, context-aware regex replacement, and split-pane selection
 *        logic for `InlineFindBar`.
 */

#include "InlineFindBar.hpp"

#include <algorithm>

#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QStyle>
#include <QTextCursor>
#include <QTextDocument>

#include "../../../core/utils/WorkspaceReplaceEngine.hpp"
#include "../../editor/EditorViewport.hpp"
#include "../../views/editor/SourceCodeView.hpp"

namespace gridlock::ui {
namespace {

/** @brief Decodes UTF-8 per RFC 3629 maximal-subpart rules in lockstep with `u16ToByte`. */
void decodeUtf8WithByteMap(const std::string& utf8, QString& outText, std::vector<size_t>& outU16ToByte) {
    outText.clear();
    outText.reserve(static_cast<qsizetype>(utf8.size()));
    outU16ToByte.clear();
    outU16ToByte.reserve(utf8.size() + 1u);
    auto isCont = [](unsigned char c) noexcept { return (c & 0xC0u) == 0x80u; };
    const size_t n = utf8.size();
    for (size_t b = 0; b < n;) {
        const unsigned char c0 = static_cast<unsigned char>(utf8[b]);
        if (c0 < 0x80u) {
            outU16ToByte.push_back(b); outText.append(QChar(c0)); ++b; continue;
        }
        if (c0 >= 0xC2u && c0 <= 0xDFu) {
            if (b + 1 < n && isCont(static_cast<unsigned char>(utf8[b + 1]))) {
                const uint32_t cp = ((c0 & 0x1Fu) << 6) | (static_cast<unsigned char>(utf8[b + 1]) & 0x3Fu);
                outU16ToByte.push_back(b); outText.append(QChar(static_cast<char16_t>(cp))); b += 2;
            } else {
                outU16ToByte.push_back(b); outText.append(QChar(0xFFFD)); ++b;
            }
            continue;
        }
        if (c0 >= 0xE0u && c0 <= 0xEFu) {
            const unsigned char lo1 = (c0 == 0xE0u) ? 0xA0u : 0x80u, hi1 = (c0 == 0xEDu) ? 0x9Fu : 0xBFu;
            const bool ok1 = (b + 1 < n) && static_cast<unsigned char>(utf8[b + 1]) >= lo1 &&
                             static_cast<unsigned char>(utf8[b + 1]) <= hi1;
            if (ok1 && b + 2 < n && isCont(static_cast<unsigned char>(utf8[b + 2]))) {
                const uint32_t cp = ((c0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(utf8[b + 1]) & 0x3Fu) << 6) |
                                    (static_cast<unsigned char>(utf8[b + 2]) & 0x3Fu);
                outU16ToByte.push_back(b); outText.append(QChar(static_cast<char16_t>(cp))); b += 3;
            } else {
                outU16ToByte.push_back(b); outText.append(QChar(0xFFFD)); b += ok1 ? 2u : 1u;
            }
            continue;
        }
        if (c0 >= 0xF0u && c0 <= 0xF4u) {
            const unsigned char lo1 = (c0 == 0xF0u) ? 0x90u : 0x80u, hi1 = (c0 == 0xF4u) ? 0x8Fu : 0xBFu;
            const bool ok1 = (b + 1 < n) && static_cast<unsigned char>(utf8[b + 1]) >= lo1 &&
                             static_cast<unsigned char>(utf8[b + 1]) <= hi1;
            const bool ok2 = ok1 && (b + 2 < n) && isCont(static_cast<unsigned char>(utf8[b + 2]));
            if (ok2 && b + 3 < n && isCont(static_cast<unsigned char>(utf8[b + 3]))) {
                const uint32_t cp = ((c0 & 0x07u) << 18) | ((static_cast<unsigned char>(utf8[b + 1]) & 0x3Fu) << 12) |
                                    ((static_cast<unsigned char>(utf8[b + 2]) & 0x3Fu) << 6) |
                                    (static_cast<unsigned char>(utf8[b + 3]) & 0x3Fu);
                const uint32_t adj = cp - 0x10000u;
                outU16ToByte.push_back(b); outU16ToByte.push_back(b);
                outText.append(QChar(static_cast<char16_t>(0xD800u | (adj >> 10))));
                outText.append(QChar(static_cast<char16_t>(0xDC00u | (adj & 0x3FFu))));
                b += 4;
            } else {
                outU16ToByte.push_back(b); outText.append(QChar(0xFFFD)); b += ok2 ? 3u : (ok1 ? 2u : 1u);
            }
            continue;
        }
        outU16ToByte.push_back(b); outText.append(QChar(0xFFFD)); ++b;
    }
    outU16ToByte.push_back(n);
}

QString expandRegexInContext(const QString& ctxText, const std::vector<size_t>& u16ToByte,
                             size_t relStartByte, const QRegularExpression& re, const QString& replRaw) {
    if (!re.isValid() || u16ToByte.empty()) return replRaw;
    const auto it = std::lower_bound(u16ToByte.begin(), u16ToByte.end(), relStartByte);
    const qsizetype startU16 = static_cast<qsizetype>(std::distance(u16ToByte.begin(), it));
    if (startU16 < 0 || startU16 > ctxText.size()) return replRaw;
    const QRegularExpressionMatch liveMatch = re.match(ctxText, startU16);
    if (liveMatch.hasMatch() && liveMatch.capturedStart() == startU16) {
        return core::utils::WorkspaceReplaceEngine::expandReplacement(replRaw, liveMatch, true);
    }
    return replRaw;
}

QRegularExpression buildInlineRegex(const QString& query,
                                    bool caseSensitive,
                                    bool wholeWord,
                                    bool useRegex,
                                    bool* validOut = nullptr) {
    if (query.isEmpty()) {
        if (validOut) *validOut = true;
        return {};
    }
    if (useRegex) {
        const QRegularExpression raw(query);
        if (!raw.isValid()) {
            if (validOut) *validOut = false;
            return {};
        }
    }
    QString pattern = useRegex ? query : QRegularExpression::escape(query);
    if (wholeWord) {
        pattern = QStringLiteral("\\b(?:") + pattern + QStringLiteral(")\\b");
    }
    QRegularExpression::PatternOptions opts = QRegularExpression::MultilineOption;
    if (!caseSensitive) opts |= QRegularExpression::CaseInsensitiveOption;
    QRegularExpression re(pattern, opts);
    if (validOut) *validOut = re.isValid();
    return re;
}

}  // namespace

std::vector<std::pair<size_t, size_t>> InlineFindBar::findAll(
    const core::editor::PieceTable& table,
    const QString& query,
    bool caseSensitive,
    bool wholeWord,
    bool useRegex,
    bool* validOut) {
    std::vector<std::pair<size_t, size_t>> out;
    if (validOut) *validOut = true;
    if (query.isEmpty()) return out;

    const std::string utf8 = table.text();
    if (utf8.empty()) return out;

    // Fast path: direct UTF-8 byte search for case-sensitive literal queries (zero QString conversion).
    if (!useRegex && !wholeWord && caseSensitive) {
        const std::string needle = query.toStdString();
        if (needle.empty()) return out;
        size_t pos = 0;
        while (pos < utf8.size()) {
            const size_t found = utf8.find(needle, pos);
            if (found == std::string::npos) break;
            out.emplace_back(found, found + needle.size());
            pos = found + needle.size();
        }
        return out;
    }

    // Decode UTF-8 using RFC 3629 maximal-subpart validation in lockstep with `u16ToByte`.
    QString text;
    std::vector<size_t> u16ToByte;
    decodeUtf8WithByteMap(utf8, text, u16ToByte);

    if (wholeWord || useRegex) {
        bool valid = false;
        const QRegularExpression re = buildInlineRegex(query, caseSensitive, wholeWord, useRegex, &valid);
        if (!valid || !re.isValid()) {
            if (validOut) *validOut = false;
            return out;
        }
        auto it = re.globalMatch(text);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() > 0) {
                const size_t s = u16ToByte[static_cast<size_t>(m.capturedStart())];
                const size_t e = u16ToByte[static_cast<size_t>(m.capturedEnd())];
                out.emplace_back(s, e);
            }
        }
    } else {
        const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
        qsizetype pos = 0;
        while (pos < text.size()) {
            const qsizetype found = text.indexOf(query, pos, cs);
            if (found < 0) break;
            const qsizetype endPos = found + query.size();
            out.emplace_back(u16ToByte[static_cast<size_t>(found)], u16ToByte[static_cast<size_t>(endPos)]);
            pos = endPos;
        }
    }
    return out;
}

int InlineFindBar::selectAllMatches() {
    if (!m_sourceView) return 0;
    if (m_byteMatches.empty()) recomputeMatches(false);
    if (m_byteMatches.empty()) return 0;
    std::vector<core::editor::SelectionRange> ranges;
    ranges.reserve(m_byteMatches.size());
    for (const auto& [s, e] : m_byteMatches) {
        ranges.push_back(core::editor::SelectionRange{s, e});
    }
    const size_t primaryIdx = (m_activeMatchIndex >= 0 && static_cast<size_t>(m_activeMatchIndex) < ranges.size())
                                  ? static_cast<size_t>(m_activeMatchIndex)
                                  : 0;
    if (auto* vp = m_sourceView->editorViewport(); vp && vp->has_independent_selections()) {
        vp->local_selections().set_ranges(std::move(ranges), primaryIdx);
    } else {
        m_sourceView->bufferEngine().set_selections(std::move(ranges), primaryIdx);
    }
    if (m_sourceView->viewport()) m_sourceView->viewport()->update();
    m_sourceView->ensureCursorVisible();
    return static_cast<int>(m_byteMatches.size());
}

bool InlineFindBar::replaceCurrent() {
    QTextDocument* doc = hostDocument();
    if ((!m_sourceView && !doc) || hostIsReadOnly() || m_invalidRegex) return false;
    if (matchCount() == 0 || m_activeMatchIndex < 0 || m_activeMatchIndex >= matchCount()) {
        recomputeMatches(true);
    }
    if (matchCount() == 0 || m_activeMatchIndex < 0 || m_activeMatchIndex >= matchCount()) return false;

    const QString replRaw = m_replaceEdit ? m_replaceEdit->text() : QString();
    QString replacement = replRaw;
    if (m_sourceView) {
        auto& eng = m_sourceView->bufferEngine();
        const auto [startByte, endByte] = m_byteMatches[static_cast<size_t>(m_activeMatchIndex)];
        if (isRegex()) {
            const QRegularExpression re = buildInlineRegex(searchText(), isCaseSensitive(), isWholeWord(), true);
            size_t baseByte = 0u;
            std::string ctxUtf8;
            if (eng.byte_length() <= 512 * 1024) {
                ctxUtf8 = eng.text();
            } else {
                const size_t sLn = eng.offset_to_point(startByte).line;
                const size_t eLn = eng.offset_to_point(endByte).line;
                baseByte = eng.line_range(sLn).start_byte;
                const size_t ctxEnd = eng.line_range(eLn).end_byte;
                ctxUtf8 = eng.slice(baseByte, ctxEnd - baseByte);
            }
            QString ctxText;
            std::vector<size_t> u16ToByte;
            decodeUtf8WithByteMap(ctxUtf8, ctxText, u16ToByte);
            replacement = expandRegexInContext(ctxText, u16ToByte, startByte - baseByte, re, replRaw);
        }
        const std::string repUtf8 = replacement.toStdString();
        {
            QScopedValueRollback<bool> replaceGuard(m_replacingInProgress, true);
            eng.replace_range(startByte, endByte - startByte, repUtf8);
            m_sourceView->setCursorByteOffset(startByte + repUtf8.size());
        }
        recomputeMatches(true);
        return true;
    }

    const auto range = m_matches[m_activeMatchIndex];
    const QString docText = hostPlainText();
    if (isRegex()) {
        const QRegularExpression re = buildInlineRegex(searchText(), isCaseSensitive(), isWholeWord(), true);
        const QRegularExpressionMatch liveMatch = re.match(docText, range.first);
        if (liveMatch.hasMatch() && liveMatch.capturedStart() == range.first) {
            replacement = core::utils::WorkspaceReplaceEngine::expandReplacement(replRaw, liveMatch, true);
        }
    }
    QTextCursor cur(doc);
    cur.beginEditBlock();
    cur.setPosition(range.first);
    cur.setPosition(range.second, QTextCursor::KeepAnchor);
    cur.insertText(replacement);
    cur.endEditBlock();
    setHostTextCursor(cur);
    recomputeMatches(true);
    return true;
}

int InlineFindBar::replaceAll() {
    QTextDocument* doc = hostDocument();
    if ((!m_sourceView && !doc) || hostIsReadOnly() || m_invalidRegex) return 0;
    const size_t approxSize = m_sourceView ? m_sourceView->bufferEngine().byte_length()
                                           : static_cast<size_t>((std::max)(0, doc->characterCount()));
    if (isRegex() && approxSize > 512 * 1024) {
        if (m_matchLabel) m_matchLabel->setToolTip(tr("Regex Replace All skipped in large-file mode"));
        return 0;
    }
    recomputeMatches(false);
    if (matchCount() == 0) return 0;

    const QString replRaw = m_replaceEdit ? m_replaceEdit->text() : QString();
    const bool useRegex = isRegex();
    const QRegularExpression re = useRegex
                                      ? buildInlineRegex(searchText(), isCaseSensitive(), isWholeWord(), true)
                                      : QRegularExpression();

    if (m_sourceView) {
        auto& eng = m_sourceView->bufferEngine();
        const auto byteMatchesCopy = m_byteMatches;
        const std::string literalRepUtf8 = replRaw.toStdString();
        QString ctxText;
        std::vector<size_t> u16ToByte;
        if (useRegex && re.isValid()) {
            decodeUtf8WithByteMap(eng.text(), ctxText, u16ToByte);
        }
        int count = 0;
        {
            QScopedValueRollback<bool> replaceGuard(m_replacingInProgress, true);
            eng.begin_undo_group();
            for (size_t i = byteMatchesCopy.size(); i-- > 0;) {
                const auto [startByte, endByte] = byteMatchesCopy[i];
                const std::string repUtf8 = (useRegex && re.isValid())
                                                ? expandRegexInContext(ctxText, u16ToByte, startByte, re, replRaw).toStdString()
                                                : literalRepUtf8;
                eng.replace_range(startByte, endByte - startByte, repUtf8);
                ++count;
            }
            eng.end_undo_group();
        }
        recomputeMatches(false);
        return count;
    }

    const QString docText = hostPlainText();

    QTextCursor cur(doc);
    cur.beginEditBlock();
    int count = 0;
    for (int i = m_matches.size() - 1; i >= 0; --i) {
        const auto& range = m_matches[i];
        QString replacement = replRaw;
        if (useRegex && re.isValid()) {
            const QRegularExpressionMatch liveMatch = re.match(docText, range.first);
            if (liveMatch.hasMatch() && liveMatch.capturedStart() == range.first) {
                replacement = core::utils::WorkspaceReplaceEngine::expandReplacement(replRaw, liveMatch, true);
            }
        }
        cur.setPosition(range.first);
        cur.setPosition(range.second, QTextCursor::KeepAnchor);
        cur.insertText(replacement);
        ++count;
    }
    cur.endEditBlock();
    recomputeMatches(false);
    return count;
}

void InlineFindBar::recomputeMatches(bool preserveNearestToCursor) {
    m_matches.clear();
    m_byteMatches.clear();
    m_activeMatchIndex = -1;
    m_invalidRegex = false;
    if (!hostWidget()) {
        updateMatchLabel();
        return;
    }

    const QString query = searchText();
    if (query.isEmpty()) {
        updateMatchLabel();
        if (m_editor && !m_externalSelectionSync && isVisible()) m_editor->setExtraSelections({});
        emit matchesUpdated();
        return;
    }

    if (m_sourceView) {
        m_regexErrorString.clear();
        bool valid = true;
        m_byteMatches = findAll(m_sourceView->bufferEngine().piece_table(), query,
                                isCaseSensitive(), isWholeWord(), isRegex(), &valid);
        if (!valid) {
            m_invalidRegex = true;
            const QRegularExpression re = buildInlineRegex(query, isCaseSensitive(), isWholeWord(), isRegex());
            m_regexErrorString = re.errorString();
            updateMatchLabel();
            emit matchesUpdated();
            return;
        }
        if (!m_byteMatches.empty()) {
            const auto* vp = m_sourceView->editorViewport();
            const auto& sels = vp ? vp->active_selections() : m_sourceView->bufferEngine().selections();
            const size_t anchorByte = sels.primary().start_byte();
            m_activeMatchIndex = 0;
            if (preserveNearestToCursor) {
                for (size_t i = 0; i < m_byteMatches.size(); ++i) {
                    if (m_byteMatches[i].first >= anchorByte) {
                        m_activeMatchIndex = static_cast<int>(i);
                        break;
                    }
                }
            }
        }
        focusActiveMatch(preserveNearestToCursor && isVisible());
        return;
    }

    m_regexErrorString.clear();
    const QString docText = hostPlainText();
    if (isWholeWord() || isRegex()) {
        bool valid = false;
        const QRegularExpression re = buildInlineRegex(query, isCaseSensitive(), isWholeWord(), isRegex(), &valid);
        if (!valid || !re.isValid()) {
            m_invalidRegex = true;
            m_regexErrorString = re.errorString();
            updateMatchLabel();
            if (m_editor && !m_externalSelectionSync && isVisible()) m_editor->setExtraSelections({});
            emit matchesUpdated();
            return;
        }
        auto it = re.globalMatch(docText);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() > 0) {
                m_matches.append({static_cast<int>(m.capturedStart()), static_cast<int>(m.capturedEnd())});
            }
        }
    } else {
        const Qt::CaseSensitivity cs = isCaseSensitive() ? Qt::CaseSensitive : Qt::CaseInsensitive;
        qsizetype pos = 0;
        while (pos < docText.size()) {
            const qsizetype found = docText.indexOf(query, pos, cs);
            if (found < 0) break;
            const qsizetype endPos = found + query.size();
            m_matches.append({static_cast<int>(found), static_cast<int>(endPos)});
            pos = endPos;
        }
    }

    if (!m_matches.isEmpty()) {
        const int anchorPos = hostTextCursor().selectionStart();
        m_activeMatchIndex = 0;
        if (preserveNearestToCursor) {
            for (int i = 0; i < m_matches.size(); ++i) {
                if (m_matches[i].first >= anchorPos) {
                    m_activeMatchIndex = i;
                    break;
                }
            }
        }
    }
    focusActiveMatch(preserveNearestToCursor && isVisible());
}

void InlineFindBar::focusActiveMatch(bool moveEditorCursor) {
    updateMatchLabel();
    if (moveEditorCursor && m_activeMatchIndex >= 0 && m_activeMatchIndex < matchCount()) {
        if (m_sourceView) {
            const auto [sByte, eByte] = m_byteMatches[static_cast<size_t>(m_activeMatchIndex)];
            if (auto* vp = m_sourceView->editorViewport(); vp && vp->has_independent_selections()) {
                vp->local_selections().set_single({sByte, eByte});
            } else {
                m_sourceView->bufferEngine().set_selection({sByte, eByte});
            }
            if (m_sourceView->viewport()) m_sourceView->viewport()->update();
            m_sourceView->ensureCursorVisible();
        } else if (QTextDocument* doc = hostDocument()) {
            const auto range = m_matches[m_activeMatchIndex];
            QTextCursor cur(doc);
            cur.setPosition(range.first);
            cur.setPosition(range.second, QTextCursor::KeepAnchor);
            setHostTextCursor(cur);
            ensureHostCursorVisible();
        }
    }
    if (m_editor && !m_externalSelectionSync) {
        m_editor->setExtraSelections(isVisible() ? matchSelections() : QList<QTextEdit::ExtraSelection>{});
    }
    emit matchesUpdated();
}

void InlineFindBar::updateMatchLabel() {
    if (m_findEdit) {
        const bool wasInvalid = m_findEdit->property("gl_invalid_regex").toBool();
        if (wasInvalid != m_invalidRegex) {
            m_findEdit->setProperty("gl_invalid_regex", m_invalidRegex);
            if (m_findEdit->style()) {
                m_findEdit->style()->unpolish(m_findEdit);
                m_findEdit->style()->polish(m_findEdit);
            }
        }
        m_findEdit->setToolTip(m_invalidRegex ? tr("Invalid regular expression: %1").arg(m_regexErrorString) : QString());
    }
    if (!m_matchLabel) return;
    const int total = matchCount();
    m_matchLabel->setToolTip(m_invalidRegex ? m_regexErrorString : QString());
    if (m_invalidRegex) m_matchLabel->setText(tr("err"));
    else if (searchText().isEmpty()) m_matchLabel->setText(QString());
    else if (total == 0 || m_activeMatchIndex < 0) m_matchLabel->setText(QStringLiteral("0/0"));
    else m_matchLabel->setText(QStringLiteral("%1/%2").arg(m_activeMatchIndex + 1).arg(total));
}

}  // namespace gridlock::ui
