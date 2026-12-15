/**
 * @file SourceCodeViewHover.cpp
 * @brief Hover tooltips, completion popup triggers, file persistence, breadcrumbs, and symbol navigation for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"
#include "SourceCodeEditingHelpers.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../../core/utils/SafeFileLoader.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "LspDiagnosticHoverCard.hpp"
#include "LspSignaturePopup.hpp"

#include <QFileInfo>
#include <QRegularExpression>
#include <QToolTip>

#include <algorithm>

namespace gridlock::ui {

void SourceCodeView::handleHoverTimeout() {
    int hoveredLine = 1;
    int hoveredCol = 0;
    (void)wordUnderViewPos(m_lastMousePos, &hoveredLine, &hoveredCol);
    bool hasLineDiag = false;
    for (const auto& diag : diagnostics()) {
        if (diag.line == hoveredLine && !diag.message.isEmpty()) { hasLineDiag = true; break; }
    }
    if (hasLineDiag) {
        showDiagnosticHoverCardAtLine(hoveredLine, m_lastGlobalMousePos);
    } else if (m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible() &&
               !m_diagnosticHoverCard->geometry().adjusted(-12, -12, 12, 12).contains(QCursor::pos())) {
        dismissDiagnosticHoverCard();
    }
    for (const auto& ann : m_pluginAnnotations) {
        if (ann.line == hoveredLine && (!ann.detailText.isEmpty() || !ann.badgeText.isEmpty())) {
            const QString tip = ann.detailText.isEmpty() ? ann.badgeText : QStringLiteral("[%1] %2").arg(ann.badgeText, ann.detailText);
            QToolTip::showText(m_lastGlobalMousePos, tip, this); break;
        }
    }
    const QString word = extractMemberExprAtColumn(lineText(hoveredLine), hoveredCol, true);
    if (!word.isEmpty() && word != m_lastHoveredWord) {
        m_lastHoveredWord = word; emit hoverVariableRequested(word, m_lastGlobalMousePos);
    } else if (word.isEmpty()) {
        if (!m_lastHoveredWord.isEmpty()) emit hideHoverTooltip();
        m_lastHoveredWord.clear();
    }
}

QStringList SourceCodeView::editorCompletionsAtLine(int lineOneBased, const QString& linePrefix) const {
    const auto items = core::ClangdLspClient::completeDetailedAtLine(
        m_currentFilePath, toPlainText(), lineOneBased, linePrefix, std::chrono::milliseconds::zero());
    QStringList labels; labels.reserve(items.size());
    for (const auto& it : items) labels.append(it.label);
    return labels;
}

void SourceCodeView::ensureCompletionPopup() {
    if (m_completionPopup) return;
    m_completionPopup = new LspCompletionPopup(this);
    connect(m_completionPopup, &LspCompletionPopup::completionAccepted, this,
            &SourceCodeView::acceptCompletionItem);
}

void SourceCodeView::triggerCompletionPopupAtCursor(const QString& linePrefix, int lineOneBased) {
    if (m_largeFileMode) return;
    const auto items = (blockCount() <= 500)
                           ? core::ClangdLspClient::completeDetailedAtLine(
                                 m_currentFilePath, toPlainText(), lineOneBased, linePrefix,
                                 std::chrono::milliseconds::zero())
                           : QVector<core::ClangdLspClient::LspCompletionItem>{};
    if (!items.isEmpty()) {
        ensureCompletionPopup(); m_completionPopup->setItems(items);
        m_completionPopup->positionBelow(mapToGlobal(cursorRect().bottomLeft() + QPoint(0, 4)), m_completionPopup->preferredPopupWidth());
        m_completionPopup->show();
        if (m_signaturePopup && m_signaturePopup->isVisible() &&
            m_completionPopup->frameGeometry().intersects(m_signaturePopup->frameGeometry())) {
            positionAndShowSignaturePopup(m_signaturePopup->signatureHelp());
        }
    } else if (m_currentFilePath.isEmpty() && m_completionPopup) {
        m_completionPopup->hide();
    }
    if (!m_currentFilePath.isEmpty()) {
        const int zeroCol = (currentLineNumber() == lineOneBased) ? cursorColumnZeroBased() : linePrefix.size();
        if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
            m_latestCompletionSeq = core::FortlsLspClient::instance().requestDocumentCompletionAsync(
                m_currentFilePath, toPlainText(), (std::max)(0, lineOneBased - 1), (std::max)(0, zeroCol), linePrefix.right(1));
        } else {
            m_latestCompletionSeq = core::ClangdLspClient::instance().requestDocumentCompletionAsync(
                m_currentFilePath, toPlainText(), (std::max)(0, lineOneBased - 1), (std::max)(0, zeroCol), linePrefix.right(1));
        }
    }
}

bool SourceCodeView::saveToFile(const QString& filePath) {
    const QString target = filePath.isEmpty() ? m_currentFilePath : filePath;
    if (target.isEmpty()) return false;
    const auto curLine = static_cast<uint32_t>(currentLineNumber());
    const auto curCol = static_cast<uint32_t>(cursorColumnZeroBased());
    if (m_pluginBridge && m_pluginBridge->autocmdDispatcher()->dispatchBufferEvent(
                              GRIDLOCK_AUTOCMD_BUF_WRITE_PRE, m_bufferId, target, curLine, curCol, true)) {
        return false;
    }
    core::utils::SafeFileWriteOptions opts;
    opts.sourceHadInvalidUtf8 = property("hasInvalidUtf8").toBool();
    opts.allowLossyUtf8Overwrite = property("allowLossyUtf8Save").toBool();
    opts.preserveUtf8Bom = property("hasUtf8Bom").toBool();
    const auto res = core::utils::SafeFileLoader::writeTextAtomicChecked(target, toPlainText(), opts);
    if (!res.isOk()) return false;
    setProperty("hasInvalidUtf8", false);
    setModified(false);
    core::WorkspaceEditApplier::registerOpenBuffer(m_currentFilePath.isEmpty() ? target : m_currentFilePath,
                                                   &m_engine);
    refreshGitDiffGutter();
    if (m_pluginBridge) {
        (void)m_pluginBridge->autocmdDispatcher()->dispatchBufferEvent(
            GRIDLOCK_AUTOCMD_BUF_WRITE_POST, m_bufferId, target, curLine, curCol, false);
    }
    return true;
}

QString SourceCodeView::currentScopeBreadcrumb() const {
    const QString fileLabel = m_currentFilePath.isEmpty() ? QStringLiteral("buffer.cpp") : QFileInfo(m_currentFilePath).fileName();
    const int targetLineOneBased = currentLineNumber();
    static const QRegularExpression typeRe(QStringLiteral("^\\s*(?:struct|class)\\s+([A-Za-z_][A-Za-z0-9_]*)"));
    static const QRegularExpression funcRe(QStringLiteral("^\\s*(?:[A-Za-z_][A-Za-z0-9_:<>*&\\s]+\\s+)?([A-Za-z_][A-Za-z0-9_:]*)\\s*\\([^;]*\\)\\s*(?:const\\s*)?\\{?\\s*$"));
    QString activeType, activeFunc;
    const int limit = (std::min)(targetLineOneBased, blockCount());
    for (int ln = 1; ln <= limit; ++ln) {
        const QString line = lineText(ln);
        if (const auto tm = typeRe.match(line); tm.hasMatch()) activeType = tm.captured(1);
        if (const auto fm = funcRe.match(line); fm.hasMatch()) {
            const QString fn = fm.captured(1);
            if (fn != QStringLiteral("if") && fn != QStringLiteral("for") && fn != QStringLiteral("while") && fn != QStringLiteral("switch")) activeFunc = fn;
        }
    }
    QStringList parts = {fileLabel};
    if (!activeType.isEmpty()) parts.append(activeType);
    if (!activeFunc.isEmpty()) parts.append(activeFunc);
    return parts.join(QStringLiteral(" > "));
}

bool SourceCodeView::triggerGoToDefinition() {
    const int curLine0 = cursorLineZeroBased();
    const int curCol0 = cursorColumnZeroBased();
    const auto loc = !m_currentFilePath.isEmpty()
                         ? (core::FortlsLspClient::isFortranFile(m_currentFilePath)
                                ? core::FortlsLspClient::instance().findDefinition(m_currentFilePath, toPlainText(), curLine0, curCol0)
                                : core::ClangdLspClient::instance().findDefinition(m_currentFilePath, toPlainText(), curLine0, curCol0))
                         : core::ClangdLspClient::instance().findDefinition(toPlainText(), curLine0 + 1, curCol0);
    if (loc.line <= 0) return false;
    if (!m_currentFilePath.isEmpty() && !loc.filePath.isEmpty() && QFileInfo::exists(loc.filePath)) {
        const QString curCanon = QFileInfo::exists(m_currentFilePath) ? QFileInfo(m_currentFilePath).canonicalFilePath() : QFileInfo(m_currentFilePath).absoluteFilePath();
        const QString dstCanon = QFileInfo(loc.filePath).canonicalFilePath();
        if (!dstCanon.isEmpty() && dstCanon != curCanon) { emit definitionJumpRequested(dstCanon, loc.line, loc.column); return true; }
    }
    if (loc.line > blockCount()) return false;
    setCursorPosition(loc.line, (std::max)(0, loc.column));
    ensureCursorVisible();
    return true;
}

bool SourceCodeView::renameSymbolAtCursor(const QString& newName) {
    const int curLine0 = cursorLineZeroBased();
    const int curCol0 = cursorColumnZeroBased();
    if (!m_currentFilePath.isEmpty() && QFileInfo::exists(m_currentFilePath)) {
        const auto edits = core::ClangdLspClient::instance().renameSymbol(m_currentFilePath, toPlainText(), curLine0, curCol0, newName);
        const QString curCanon = QFileInfo(m_currentFilePath).canonicalFilePath();
        if (edits.contains(curCanon) && edits.value(curCanon) != toPlainText()) {
            loadFullBufferText(edits.value(curCanon), false);
            return true;
        }
    }
    const QString updated = core::ClangdLspClient::instance().renameSymbolInSource(toPlainText(), curLine0 + 1, curCol0, newName);
    if (updated == toPlainText()) return false;
    loadFullBufferText(updated, false);
    return true;
}

}  // namespace gridlock::ui
