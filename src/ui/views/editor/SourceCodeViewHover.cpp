/**
 * @file SourceCodeViewHover.cpp
 * @brief Hover tooltips, completion popup triggers, file persistence, breadcrumbs, and symbol navigation for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"
#include "LspCodeActionPopup.hpp"
#include "SourceCodeEditingHelpers.hpp"
#include "../../../core/editor/SnippetRegistry.hpp"
#include "../../../core/lsp/ClangdConfigGenerator.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../../core/utils/SafeFileLoader.hpp"
#include "../../../services/editor/CodeFormatterService.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "LspDiagnosticHoverCard.hpp"
#include "LspSignaturePopup.hpp"
#include "SnippetHoverCard.hpp"
#include "../../widgets/editor/VimExCommandBar.hpp"
#include "../../widgets/explorer/InlineFindBar.hpp"

#include <QApplication>
#include <QFileInfo>
#include <QRegularExpression>
#include <QToolTip>

#include <algorithm>
#include <unordered_set>
#include <vector>

namespace gridlock::ui {

void SourceCodeView::handleHoverTimeout() {
    int hoveredLine = 1;
    int hoveredCol = 0;
    (void)wordUnderViewPos(m_lastMousePos, &hoveredLine, &hoveredCol);
    bool hasLineDiag = false;
    for (const auto& diag : diagnostics()) {
        if (diag.line != hoveredLine || diag.message.isEmpty()) continue;
        if (diag.column < 0 || diag.endColumn < diag.column) {
            hasLineDiag = true;
            break;
        }
        const int spanStart = (std::max)(0, diag.column - 1);
        const int spanEnd = (std::max)(spanStart + 2, diag.endColumn + 1);
        if (hoveredCol >= spanStart && hoveredCol <= spanEnd) {
            hasLineDiag = true;
            break;
        }
    }
    if (hasLineDiag) {
        dismissSnippetHoverCard();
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

bool SourceCodeView::computeGlobalCursorPopupAnchor(QPoint* outBelowGlobal,
                                                    int* outAnchorHeight) const {
    if (!outBelowGlobal || !outAnchorHeight || !m_editorViewport) return false;
    QWidget* vp = m_editorViewport->viewport();
    if (!isVisible() || !vp || !vp->isVisible() || vp->width() <= 0 || vp->height() <= 0) return false;
    QRect vpCaret;
    if (m_completionPopupLine >= 1 && m_completionPopupLine != currentLineNumber()) {
        const QRect lineRect = lineCursorRect(m_completionPopupLine);
        vpCaret = QRect(vp->mapFrom(this, lineRect.topLeft()), lineRect.size());
    } else {
        vpCaret = m_editorViewport->byte_to_cursor_rect(
            m_editorViewport->active_selections().primary().active_byte);
    }
    if (!vpCaret.isValid() || vpCaret.height() <= 0) return false;
    if (!vp->rect().adjusted(-4, -vpCaret.height(), 4, vpCaret.height()).intersects(vpCaret)) return false;
    const int clampedX = std::clamp(vpCaret.left(), 0, (std::max)(0, vp->width() - 2));
    *outBelowGlobal = vp->mapToGlobal(QPoint(clampedX, vpCaret.top() + vpCaret.height() + 2));
    *outAnchorHeight = vpCaret.height() + 2;
    return true;
}

void SourceCodeView::presentCompletionPopup(
    const QVector<core::ClangdLspClient::LspCompletionItem>& items) {
    if (items.isEmpty()) return;
    ensureCompletionPopup();
    if (!m_completionPopup->canShowPopup()) return;
    QPoint globalBelow;
    int anchorHeight = 0;
    if (!computeGlobalCursorPopupAnchor(&globalBelow, &anchorHeight)) {
        if (m_completionPopup->isVisible()) m_completionPopup->hide();
        return;
    }
    dismissSnippetHoverCard();
    if (m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible()) m_diagnosticHoverCard->hide();
    m_completionPopup->setFortranContext(core::FortlsLspClient::isFortranFile(m_currentFilePath));
    m_completionPopup->setItems(items);
    m_completionPopup->positionBelow(globalBelow, m_completionPopup->preferredPopupWidth(), anchorHeight);
    m_completionPopup->show();
    if (m_signaturePopup && m_signaturePopup->isVisible() &&
        m_completionPopup->frameGeometry().intersects(m_signaturePopup->frameGeometry())) {
        positionAndShowSignaturePopup(m_signaturePopup->signatureHelp());
    }
}

void SourceCodeView::updateCompletionPopupForCursorMove() {
    if (!m_completionPopup || !m_completionPopup->isVisible()) return;
    if (isVimCommandOrNonInsertMode()) { cancelPendingCompletionAndHide(); return; }
    const int curLine = currentLineNumber();
    const int curCol = cursorColumnZeroBased();
    const QString line = (curLine == m_completionPopupLine) ? lineText(curLine) : QString();
    if (curLine != m_completionPopupLine || curCol < m_completionPopupIdentStartCol || curCol > line.size()) {
        cancelPendingCompletionAndHide();
        return;
    }
    for (int i = m_completionPopupIdentStartCol; i < curCol; ++i) {
        if (!line.at(i).isLetterOrNumber() && line.at(i) != QLatin1Char('_')) {
            cancelPendingCompletionAndHide();
            return;
        }
    }
    if (!m_completionPopupManualOrMember &&
        !shouldAutoTriggerCompletion(line.left(curCol),
                                     core::ConfigManager::instance().lspCompletionMinChars(),
                                     core::FortlsLspClient::isFortranFile(m_currentFilePath))) {
        cancelPendingCompletionAndHide();
        return;
    }
    QPoint globalBelow;
    int anchorHeight = 0;
    if (computeGlobalCursorPopupAnchor(&globalBelow, &anchorHeight)) {
        m_completionPopup->positionBelow(globalBelow, m_completionPopup->preferredPopupWidth(), anchorHeight);
    } else {
        m_completionPopup->hide();
    }
}

bool SourceCodeView::isVimCommandOrNonInsertMode() const {
    if (m_exCommandBar && m_exCommandBar->isVisible()) return true;
    if (QWidget* fw = QApplication::focusWidget()) {
        if (m_exCommandBar && (fw == m_exCommandBar || m_exCommandBar->isAncestorOf(fw))) return true;
        if (m_findBar && (fw == m_findBar || m_findBar->isAncestorOf(fw))) return true;
    }
    if (m_editorController && m_editorController->is_vim_mode_enabled()) {
        if (m_editorController->vim_mode() != core::editor::VimMode::Insert) return true;
        if (!m_editorController->vim_handler().pending_keys_text().isEmpty()) return true;
    }
    return false;
}

void SourceCodeView::cancelPendingCompletionAndHide() {
    if (m_completionTimer) m_completionTimer->stop();
    m_pendingCompletionText.clear();
    m_latestLocalCompletionItems.clear();
    ++m_latestCompletionSeq;
    if (m_completionPopup && m_completionPopup->isVisible()) {
        m_completionPopup->hide();
    }
}

bool SourceCodeView::isMemberAccessCompletionPrefix(const QString& beforeIdent, bool isFortran) {
    return beforeIdent.endsWith(QLatin1Char('.')) ||
           beforeIdent.endsWith(QStringLiteral("->")) ||
           beforeIdent.endsWith(QStringLiteral("::")) ||
           (isFortran && beforeIdent.endsWith(QLatin1Char('%')));
}

bool SourceCodeView::shouldAutoTriggerCompletion(const QString& linePrefix,
                                                 int minChars,
                                                 bool isFortran) {
    const int clampedMin = std::clamp(minChars, 1, 10);
    int identStart = static_cast<int>(linePrefix.size());
    while (identStart > 0 && (QChar::isLetterOrNumber(linePrefix.at(identStart - 1).unicode()) ||
                              linePrefix.at(identStart - 1) == QLatin1Char('_'))) {
        --identStart;
    }
    const QString beforeIdent = linePrefix.left(identStart);
    if (isMemberAccessCompletionPrefix(beforeIdent, isFortran)) {
        return true;
    }
    const QString wordPrefix = linePrefix.mid(identStart);
    if (wordPrefix.isEmpty() || wordPrefix.at(0).isDigit()) {
        return false;
    }
    return static_cast<int>(wordPrefix.size()) >= clampedMin;
}

void SourceCodeView::triggerCompletionPopupAtCursor(const QString& linePrefix,
                                                    int lineOneBased,
                                                    bool manualTrigger) {
    if (m_largeFileMode) return;
    if (window() && window()->isMinimized()) {
        cancelPendingCompletionAndHide();
        return;
    }
    if (m_exCommandBar && m_exCommandBar->isVisible()) {
        cancelPendingCompletionAndHide();
        return;
    }
    if (!manualTrigger && isVimCommandOrNonInsertMode()) {
        cancelPendingCompletionAndHide();
        return;
    }
    const bool isFortran = core::FortlsLspClient::isFortranFile(m_currentFilePath);
    if (!manualTrigger &&
        !shouldAutoTriggerCompletion(
            linePrefix, core::ConfigManager::instance().lspCompletionMinChars(), isFortran)) {
        if (m_completionPopup && m_completionPopup->isVisible()) m_completionPopup->hide();
        return;
    }
    const QString fullText = toPlainText();
    if (!manualTrigger) {
        int lineOffset = 0;
        int curLine = 1;
        while (curLine < lineOneBased && lineOffset < fullText.size()) {
            const int nl = fullText.indexOf(QLatin1Char('\n'), lineOffset);
            if (nl < 0) {
                lineOffset = static_cast<int>(fullText.size());
                break;
            }
            lineOffset = nl + 1;
            ++curLine;
        }
        const int cursorOffset = lineOffset + static_cast<int>(linePrefix.size());
        if (core::isInsideCommentOrString(fullText, cursorOffset)) {
            if (m_completionPopup && m_completionPopup->isVisible()) m_completionPopup->hide();
            return;
        }
    }
    QVector<core::ClangdLspClient::LspCompletionItem> items =
        (blockCount() <= 500)
            ? core::ClangdLspClient::completeDetailedAtLine(
                  m_currentFilePath, fullText, lineOneBased, linePrefix,
                  std::chrono::milliseconds::zero())
            : QVector<core::ClangdLspClient::LspCompletionItem>{};
    // Merge matching built-in & user live templates (skip after `.`, `->`, or `::` member access).
    int identStart = static_cast<int>(linePrefix.size());
    while (identStart > 0 && (QChar::isLetterOrNumber(linePrefix.at(identStart - 1).unicode()) ||
                              linePrefix.at(identStart - 1) == QLatin1Char('_'))) {
        --identStart;
    }
    const QString beforeIdent = linePrefix.left(identStart);
    const bool isMemberAccess = isMemberAccessCompletionPrefix(beforeIdent, isFortran);
    const QString wordPrefix = linePrefix.mid(identStart);
    const auto snippets = isMemberAccess
                              ? QVector<core::editor::SnippetTemplate>{}
                              : core::editor::SnippetRegistry::matchingSnippetsForFile(
                                    m_currentFilePath, wordPrefix);
    for (const auto& sn : snippets) {
        core::ClangdLspClient::LspCompletionItem ci;
        ci.label = sn.prefix;
        ci.insertText = sn.body;
        ci.kindLabel = QStringLiteral("Snippet");
        ci.detailType = sn.description;
        ci.isSnippet = true;
        ci.documentation = sn.description;
        ci.snippetName = sn.label;
        ci.snippetVersion = sn.version;
        ci.snippetLanguage = sn.language;
        ci.snippetPackOrigin =
            (sn.origin == core::editor::SnippetOrigin::Workspace) ? QStringLiteral("Workspace")
          : (sn.origin == core::editor::SnippetOrigin::ImportedPack)
              ? QStringLiteral("snippets-%1.toml").arg(sn.packSlug)
          : (sn.origin == core::editor::SnippetOrigin::BuiltIn) ? QStringLiteral("Built-In")
                                                                : QStringLiteral("Global");
        items.append(std::move(ci));
    }
    m_completionPopupLine = lineOneBased;
    m_completionPopupIdentStartCol = identStart;
    m_completionPopupManualOrMember = manualTrigger || isMemberAccess;
    m_latestLocalCompletionItems = items;
    if (!items.isEmpty()) {
        presentCompletionPopup(items);
    }
    quint64 reqSeq = 0;
    if (!m_currentFilePath.isEmpty()) {
        const int zeroCol = (currentLineNumber() == lineOneBased)
                                ? cursorColumnZeroBased()
                                : static_cast<int>(linePrefix.size());
        m_inSyncCompletionDispatch = true;
        if (isFortran) {
            reqSeq = core::FortlsLspClient::instance().requestDocumentCompletionAsync(
                m_currentFilePath, fullText, (std::max)(0, lineOneBased - 1),
                (std::max)(0, zeroCol), linePrefix.right(1));
        } else {
            reqSeq = core::ClangdLspClient::instance().requestDocumentCompletionAsync(
                m_currentFilePath, fullText, (std::max)(0, lineOneBased - 1),
                (std::max)(0, zeroCol), linePrefix.right(1));
        }
        m_inSyncCompletionDispatch = false;
        if (reqSeq > 0) {
            m_latestCompletionSeq = reqSeq;
        } else {
            ++m_latestCompletionSeq;
        }
    } else {
        ++m_latestCompletionSeq;
    }
    if (items.isEmpty() && reqSeq == 0 && m_completionPopup && m_completionPopup->isVisible()) {
        m_completionPopup->hide();
    }
}

bool SourceCodeView::saveToFile(const QString& filePath) {
    const QString target = filePath.isEmpty() ? m_currentFilePath : filePath;
    if (target.isEmpty()) return false;
    if (!m_readOnly && !m_largeFileMode && core::ConfigManager::instance().formatOnSaveEnabled() &&
        services::editor::CodeFormatterService::detectLanguage(target) !=
            services::editor::FormatterLanguage::Unsupported) {
        services::editor::FormatOptions opts;
        opts.filePath = target;
        opts.sourceText = toPlainText();
        opts.timeoutMs = 2500;
        const auto fmtRes = services::editor::CodeFormatterService::formatSync(opts);
        if (fmtRes.ok) {
            if (services::editor::CodeFormatterService::applyFormattedTextToBuffer(
                    m_engine, fmtRes.formattedText.toStdString()) > 0) {
                refreshFoldRegions();
            }
            if (m_editorViewport) m_editorViewport->viewport()->update();
        } else if (fmtRes.binaryMissing) {
            emit timepointStatusMessage(
                tr("Format on Save skipped: '%1' not found in PATH.").arg(fmtRes.missingBinaryName));
        }
    }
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

void SourceCodeView::setSemanticTokens(const QVector<core::LspSemanticToken>& tokens,
                                       bool isRange,
                                       const core::LspRange& range) {
  if (!m_editorViewport) return;
  const size_t startLn = static_cast<size_t>((std::max)(0, range.start.line));
  const size_t endLn = static_cast<size_t>((std::max)(range.start.line, range.end.line));
  m_editorViewport->apply_semantic_tokens(tokens, isRange, startLn, endLn);
}

void SourceCodeView::setInactiveRegions(const QVector<core::LspRange>& regions) {
  if (!m_editorViewport) return;
  m_editorViewport->set_inactive_ranges(regions);
}

void SourceCodeView::refreshLocalIfZeroDimmingFallback() {
  if (!m_editorViewport) return;
  if (m_largeFileMode || isPlainDataFile(m_currentFilePath) ||
      core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
    return;
  }
  const auto lang =
      services::editor::TreeSitterService::detect_from_filename(m_currentFilePath.toStdString());
  if (!m_currentFilePath.isEmpty() && lang != services::editor::EditorLanguage::C &&
      lang != services::editor::EditorLanguage::Cpp &&
      lang != services::editor::EditorLanguage::Assembly) {
    return;
  }
  const std::vector<size_t> lines =
      core::lsp_semantic_tokens::scanLocalIfZeroInactiveLines(m_engine.text());
  std::unordered_set<size_t> lineSet(lines.begin(), lines.end());
  m_editorViewport->set_inactive_lines(std::move(lineSet));
}

void SourceCodeView::acceptCompletionItem(const core::ClangdLspClient::LspCompletionItem& item) {
  if (m_readOnly) return;
  const QString insertText = item.insertText.isEmpty() ? item.label : item.insertText;
  if (insertText.isEmpty() && !item.textEdit.has_value() && item.additionalTextEdits.isEmpty()) {
    return;
  }

  if (m_editorViewport && m_editorViewport->has_independent_selections()) {
    m_editorViewport->push_local_selections_to_engine();
    m_editorViewport->set_suppress_delta_shift(true);
  }

  size_t finalCursorOffset = 0;
  {
    core::editor::BufferEngine::ScopedUndoGroup undoGroup(m_engine, /*breakPriorCoalesce=*/true);

    const size_t activeByte = m_engine.selections().primary().active_byte;
    size_t replaceStart = activeByte;
    size_t replaceEnd = activeByte;
    std::string insUtf8 = insertText.toStdString();

    if (item.textEdit.has_value()) {
      replaceStart =
          core::WorkspaceEditApplier::lspPositionToByteOffset(m_engine, item.textEdit->range.start);
      replaceEnd =
          core::WorkspaceEditApplier::lspPositionToByteOffset(m_engine, item.textEdit->range.end);
      if (replaceEnd < replaceStart) replaceEnd = replaceStart;
      insUtf8 = item.textEdit->newText.toStdString();
    } else {
      const auto pt = m_engine.offset_to_point(activeByte);
      const std::string lineSlice =
          m_engine.slice(m_engine.line_range(pt.line).start_byte, pt.column);
      const QString line =
          QString::fromUtf8(lineSlice.data(), static_cast<qsizetype>(lineSlice.size()));
      const int arrowPos = line.lastIndexOf(QStringLiteral("->"));
      const int scopePos = line.lastIndexOf(QStringLiteral("::"));
      int sepPos = line.lastIndexOf(QLatin1Char('.'));
      if (arrowPos >= 0) sepPos = (std::max)(sepPos, arrowPos + 1);
      if (scopePos >= 0) sepPos = (std::max)(sepPos, scopePos + 1);
      int identStart = static_cast<int>(line.size());
      while (identStart > 0 && (QChar::isLetterOrNumber(line.at(identStart - 1).unicode()) ||
                                line.at(identStart - 1) == QLatin1Char('_'))) {
        --identStart;
      }
      if (sepPos >= 0 && identStart == sepPos + 1) {
        replaceStart = m_engine.line_range(pt.line).start_byte +
                       static_cast<size_t>(line.left(sepPos + 1).toUtf8().size());
      } else if (identStart < line.size()) {
        replaceStart = m_engine.line_range(pt.line).start_byte +
                       static_cast<size_t>(line.left(identStart).toUtf8().size());
      }
    }

    if (item.isSnippet && item.additionalTextEdits.isEmpty()) {
      const auto pt = m_engine.offset_to_point(replaceStart);
      const auto lr = m_engine.line_range(pt.line);
      const std::string lineStr = m_engine.slice(lr.start_byte, lr.end_byte - lr.start_byte);
      std::string baseIndent;
      for (char ch : lineStr) {
        if (ch == ' ' || ch == '\t') baseIndent.push_back(ch);
        else break;
      }
      if (m_snippetSession.start(m_engine, replaceStart, replaceEnd, insUtf8, baseIndent)) {
        finalCursorOffset = m_engine.selections().primary().active_byte;
      } else {
        m_engine.replace_range(replaceStart, replaceEnd - replaceStart, insUtf8);
        finalCursorOffset = replaceStart + insUtf8.size();
        m_engine.set_cursor(finalCursorOffset);
      }
    } else {
      struct PendingByteEdit {
        size_t start = 0;
        size_t end = 0;
        std::string text;
        bool isPrimary = false;
      };
      std::vector<PendingByteEdit> edits;
      edits.reserve(1u + static_cast<size_t>(item.additionalTextEdits.size()));
      edits.push_back(PendingByteEdit{replaceStart, replaceEnd, insUtf8, true});

      for (const core::LspTextEdit& addEdit : item.additionalTextEdits) {
        const size_t s =
            core::WorkspaceEditApplier::lspPositionToByteOffset(m_engine, addEdit.range.start);
        size_t e = core::WorkspaceEditApplier::lspPositionToByteOffset(m_engine, addEdit.range.end);
        if (e < s) e = s;
        edits.push_back(PendingByteEdit{s, e, addEdit.newText.toStdString(), false});
      }

      std::stable_sort(edits.begin(), edits.end(),
                       [](const PendingByteEdit& a, const PendingByteEdit& b) {
                         return a.start > b.start;
                       });

      size_t earlierDeltaBeforePrimary = 0;
      for (const auto& ed : edits) {
        m_engine.replace_range(ed.start, ed.end - ed.start, ed.text);
        if (!ed.isPrimary && ed.end <= replaceStart) {
          earlierDeltaBeforePrimary += ed.text.size();
          earlierDeltaBeforePrimary -= (ed.end - ed.start);
        }
      }
      finalCursorOffset = replaceStart + earlierDeltaBeforePrimary + insUtf8.size();
      m_engine.set_cursor(finalCursorOffset);
    }
  }

  if (m_editorViewport && m_editorViewport->has_independent_selections()) {
    m_editorViewport->set_suppress_delta_shift(false);
    m_editorViewport->pull_local_selections_from_engine();
    m_editorViewport->viewport()->update();
  } else {
    setCursorByteOffset(finalCursorOffset);
  }
}

void SourceCodeView::ensureSignaturePopup() {
  if (!m_signaturePopup) {
    m_signaturePopup = new LspSignaturePopup(this);
  }
}

void SourceCodeView::dismissSignaturePopup() {
  m_activeCallSite = {};
  if (m_signaturePopup && m_signaturePopup->isVisible()) {
    m_signaturePopup->hide();
  }
  if (!m_currentFilePath.isEmpty()) {
    if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
      (void)core::FortlsLspClient::instance().cancelSignatureHelpForFile(m_currentFilePath);
    } else {
      (void)core::ClangdLspClient::instance().cancelSignatureHelpForFile(m_currentFilePath);
    }
  }
}

bool SourceCodeView::triggerSignatureHelpAtCursor(core::LspSignatureTriggerKind triggerKind,
                                                  const QString& triggerChar) {
  if (m_largeFileMode || m_currentFilePath.isEmpty() || isPlainDataFile(m_currentFilePath)) {
    return false;
  }
  const QString src = toPlainText();
  const int zeroLine = cursorLineZeroBased();
  const int zeroCol = cursorColumnZeroBased();
  m_activeCallSite = core::lsp_signature_help::findEnclosingCallSite(src, zeroLine, zeroCol);
  if (!m_activeCallSite.insideCall && triggerKind != core::LspSignatureTriggerKind::Invoked) {
    dismissSignaturePopup();
    return false;
  }

  const bool isRetrigger = (m_signaturePopup && m_signaturePopup->isVisible());
  const std::optional<core::LspSignatureHelp> activeHelp =
      isRetrigger ? std::optional<core::LspSignatureHelp>(m_signaturePopup->signatureHelp())
                  : std::nullopt;
  const core::LspPosition pos{zeroLine, zeroCol};

  if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
    m_latestSignatureHelpGen = core::FortlsLspClient::instance().requestSignatureHelpAsync(
        m_currentFilePath, src, pos, triggerKind, triggerChar, isRetrigger, activeHelp);
  } else {
    m_latestSignatureHelpGen = core::ClangdLspClient::instance().requestSignatureHelpAsync(
        m_currentFilePath, src, pos, triggerKind, triggerChar, isRetrigger, activeHelp);
  }
  return m_latestSignatureHelpGen != 0;
}

void SourceCodeView::positionAndShowSignaturePopup(const core::LspSignatureHelp& help) {
  if (help.isEmpty()) {
    dismissSignaturePopup();
    return;
  }
  ensureSignaturePopup();
  m_signaturePopup->setSignatureHelp(help);

  // Anchor just above the opening `(` / `<` call site so it never obscures the active typing line.
  const QString src = toPlainText();
  const core::CallSiteContext ctx = core::lsp_signature_help::findEnclosingCallSite(
      src, cursorLineZeroBased(), cursorColumnZeroBased());
  int anchorLineOne = currentLineNumber();
  int anchorColUtf16 = cursorColumnZeroBased();
  if (ctx.insideCall) {
    m_activeCallSite = ctx;
    anchorLineOne = ctx.openLineZeroBased + 1;
    anchorColUtf16 = ctx.openColUtf16;
  }

  QPoint globalAnchor;
  int lineH = 18;
  if (m_editorViewport && m_engine.line_count() > 0) {
    const size_t ln0 =
        (std::min)(static_cast<size_t>((std::max)(0, anchorLineOne - 1)), m_engine.line_count() - 1);
    const std::string lineUtf8 = m_engine.line_text(ln0);
    const QString lineQ = QString::fromUtf8(lineUtf8.data(), static_cast<qsizetype>(lineUtf8.size()));
    const int clampedCol = std::clamp(anchorColUtf16, 0, static_cast<int>(lineQ.size()));
    const size_t byteCol = static_cast<size_t>(lineQ.left(clampedCol).toUtf8().size());
    const QRect vpCaret =
        m_editorViewport->byte_to_cursor_rect(m_engine.line_range(ln0).start_byte + byteCol);
    lineH = (std::max)(14, vpCaret.height());
    globalAnchor = viewport() ? viewport()->mapToGlobal(vpCaret.topLeft())
                              : mapToGlobal(vpCaret.topLeft());
  } else {
    globalAnchor = mapToGlobal(cursorRect().topLeft());
  }

  const QRect avoidRect =
      (m_completionPopup && m_completionPopup->isVisible()) ? m_completionPopup->frameGeometry()
                                                            : QRect();
  m_signaturePopup->positionNearAnchor(globalAnchor, lineH, avoidRect);
  m_signaturePopup->show();
}

void SourceCodeView::handlePostKeySignatureHelp(const QString& typedText) {
  if (typedText.isEmpty()) return;
  const QChar ch = typedText.at(0);
  if (ch == QLatin1Char('(') || ch == QLatin1Char(',') || ch == QLatin1Char('<')) {
    const QString src = toPlainText();
    const core::CallSiteContext ctx = core::lsp_signature_help::findEnclosingCallSite(
        src, cursorLineZeroBased(), cursorColumnZeroBased());
    if (ctx.insideCall) {
      if (m_signaturePopup && m_signaturePopup->isVisible() &&
          ctx.openLineZeroBased == m_activeCallSite.openLineZeroBased &&
          ctx.openColUtf16 == m_activeCallSite.openColUtf16) {
        m_signaturePopup->setActiveParameterIndex(ctx.commaCount);
      }
      (void)triggerSignatureHelpAtCursor(core::LspSignatureTriggerKind::TriggerCharacter,
                                         QString(ch));
    }
    return;
  }
  if (ch == QLatin1Char(')')) {
    const QString src = toPlainText();
    const core::CallSiteContext ctx = core::lsp_signature_help::findEnclosingCallSite(
        src, cursorLineZeroBased(), cursorColumnZeroBased());
    if (!ctx.insideCall) {
      dismissSignaturePopup();
    } else if (m_signaturePopup && m_signaturePopup->isVisible()) {
      m_activeCallSite = ctx;
      (void)triggerSignatureHelpAtCursor(core::LspSignatureTriggerKind::TriggerCharacter,
                                         QStringLiteral(")"));
    }
  }
}

void SourceCodeView::updateSignaturePopupForCursorMove() {
  if (!m_signaturePopup || !m_signaturePopup->isVisible()) return;
  const core::CallSiteContext ctx = core::lsp_signature_help::findEnclosingCallSite(
      toPlainText(), cursorLineZeroBased(), cursorColumnZeroBased());
  if (!ctx.insideCall) {
    dismissSignaturePopup();
    return;
  }
  if (ctx.openLineZeroBased != m_activeCallSite.openLineZeroBased ||
      ctx.openColUtf16 != m_activeCallSite.openColUtf16) {
    m_activeCallSite = ctx;
    (void)triggerSignatureHelpAtCursor(core::LspSignatureTriggerKind::ContentChange, {});
  } else if (ctx.commaCount != m_activeCallSite.commaCount) {
    m_activeCallSite.commaCount = ctx.commaCount;
    m_signaturePopup->setActiveParameterIndex(ctx.commaCount);
  }
}

void SourceCodeView::triggerCallHierarchyAtCursor() {
  if (m_currentFilePath.isEmpty()) return;
  emit callHierarchyRequested(m_currentFilePath, toPlainText(), cursorLineZeroBased(),
                              cursorColumnZeroBased());
}

void SourceCodeView::triggerTypeHierarchyAtCursor() {
  if (m_currentFilePath.isEmpty()) return;
  emit typeHierarchyRequested(m_currentFilePath, toPlainText(), cursorLineZeroBased(),
                              cursorColumnZeroBased());
}

void SourceCodeView::formatDocument() {
  if (m_readOnly || m_largeFileMode || m_currentFilePath.isEmpty()) return;
  services::editor::FormatOptions opts;
  opts.filePath = m_currentFilePath;
  opts.sourceText = toPlainText();
  const QString expectedPath = m_currentFilePath;
  services::editor::CodeFormatterService::formatAsync(
      this, opts, [this, expectedPath](services::editor::FormatResult res) {
        if (m_currentFilePath != expectedPath || m_readOnly) return;
        if (!res.ok) {
          emit timepointStatusMessage(res.errorMessage);
          return;
        }
        const size_t hunks = services::editor::CodeFormatterService::applyFormattedTextToBuffer(
            m_engine, res.formattedText.toStdString());
        if (hunks > 0) {
          refreshFoldRegions();
          if (m_lspSyncTimer && m_lspSyncTimer->isActive()) m_lspSyncTimer->stop();
          syncLspDocument();
          if (m_editorViewport) m_editorViewport->viewport()->update();
          emit timepointStatusMessage(tr("Formatted document (%1 change hunk(s)).").arg(hunks));
        } else {
          emit timepointStatusMessage(tr("Document is already formatted."));
        }
      });
}

void SourceCodeView::formatSelection() {
  if (m_readOnly || m_largeFileMode || m_currentFilePath.isEmpty()) return;
  const auto& sels =
      m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
  const auto primary = sels.primary();
  if (primary.is_caret()) {
    formatDocument();
    return;
  }
  const auto startPt = m_engine.offset_to_point(primary.start_byte());
  const auto endPt = m_engine.offset_to_point(primary.end_byte());
  services::editor::FormatOptions opts;
  opts.filePath = m_currentFilePath;
  opts.sourceText = toPlainText();
  opts.startLineOneBased = static_cast<int>(startPt.line) + 1;
  opts.endLineOneBased = static_cast<int>(endPt.line) + 1;
  const QString expectedPath = m_currentFilePath;
  services::editor::CodeFormatterService::formatAsync(
      this, opts, [this, expectedPath](services::editor::FormatResult res) {
        if (m_currentFilePath != expectedPath || m_readOnly) return;
        if (!res.ok) {
          emit timepointStatusMessage(res.errorMessage);
          return;
        }
        const size_t hunks = services::editor::CodeFormatterService::applyFormattedTextToBuffer(
            m_engine, res.formattedText.toStdString());
        if (hunks > 0) {
          refreshFoldRegions();
          if (m_lspSyncTimer && m_lspSyncTimer->isActive()) m_lspSyncTimer->stop();
          syncLspDocument();
          if (m_editorViewport) m_editorViewport->viewport()->update();
          emit timepointStatusMessage(tr("Formatted selection (%1 change hunk(s)).").arg(hunks));
        }
      });
}

void SourceCodeView::openSnippetCompletionPicker() {
  const int ln1 = currentLineNumber();
  triggerCompletionPopupAtCursor(lineText(ln1).left(cursorColumnZeroBased()), ln1, true);
}

bool SourceCodeView::expandSnippetByPrefix(const QString& snippetPrefix) {
  if (m_readOnly || snippetPrefix.trimmed().isEmpty()) return false;
  const QString targetPrefix = snippetPrefix.trimmed();
  const QString fileLang = core::editor::SnippetRegistry::languageKeyForFile(m_currentFilePath);
  const auto all = core::editor::SnippetRegistry::allResolvedSnippets();

  const core::editor::SnippetTemplate* chosen = nullptr;
  for (const auto& sn : all) {
    if (sn.prefix != targetPrefix) continue;
    if (!fileLang.isEmpty() && sn.language == fileLang) {
      chosen = &sn;
      break;
    }
    if (!chosen) chosen = &sn;
  }
  if (!chosen) return false;

  if (m_editorController && m_editorController->is_vim_mode_enabled() &&
      m_editorController->vim_mode() != core::editor::VimMode::Insert) {
    m_editorController->vim_handler().set_mode(
        core::editor::VimMode::Insert, &m_engine, m_editorViewport);
  }
  if (m_editorViewport && m_editorViewport->has_independent_selections()) {
    m_editorViewport->push_local_selections_to_engine();
    m_editorViewport->set_suppress_delta_shift(true);
  }

  const size_t activeByte = m_engine.selections().primary().active_byte;
  const auto pt = m_engine.offset_to_point(activeByte);
  const auto lr = m_engine.line_range(pt.line);
  const std::string lineStr = m_engine.slice(lr.start_byte, lr.end_byte - lr.start_byte);
  std::string baseIndent;
  for (char ch : lineStr) {
    if (ch == ' ' || ch == '\t') baseIndent.push_back(ch);
    else break;
  }

  {
    core::editor::BufferEngine::ScopedUndoGroup undoGroup(m_engine, /*breakPriorCoalesce=*/true);
    if (!m_snippetSession.start(m_engine, activeByte, activeByte,
                                chosen->body.toStdString(), baseIndent)) {
      const std::string utf8 = chosen->body.toStdString();
      m_engine.replace_range(activeByte, 0, utf8);
      m_engine.set_cursor(activeByte + utf8.size());
    }
  }

  if (m_editorViewport) {
    if (m_editorViewport->has_independent_selections()) {
      m_editorViewport->set_suppress_delta_shift(false);
    }
    m_editorViewport->pull_local_selections_from_engine();
    m_editorViewport->viewport()->update();
  }
  return true;
}

bool SourceCodeView::previewSnippetHoverAtPos(const QPoint& viewPos, const QPoint& globalPos) {
  int hoveredLine = 1;
  int hoveredCol = 0;
  const QString token = wordUnderViewPos(viewPos, &hoveredLine, &hoveredCol).trimmed();
  if (token.isEmpty()) {
    dismissSnippetHoverCard();
    return false;
  }

  // Yield cleanly to diagnostic hover card when an error/warning spans this token.
  for (const auto& diag : diagnostics()) {
    if (diag.line != hoveredLine || diag.message.isEmpty()) continue;
    if (diag.column < 0 || diag.endColumn < diag.column) {
      dismissSnippetHoverCard();
      return false;
    }
    const int spanStart = (std::max)(0, diag.column - 1);
    const int spanEnd = (std::max)(spanStart + 2, diag.endColumn + 1);
    if (hoveredCol >= spanStart && hoveredCol <= spanEnd) {
      dismissSnippetHoverCard();
      return false;
    }
  }
  if ((m_completionPopup && m_completionPopup->isVisible()) ||
      (m_codeActionPopup && m_codeActionPopup->isVisible()) ||
      (m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible())) {
    dismissSnippetHoverCard();
    return false;
  }

  const QString fileLang =
      m_currentFilePath.isEmpty()
          ? QStringLiteral("cpp")
          : core::editor::SnippetRegistry::languageKeyForFile(m_currentFilePath);
  const auto resolved = core::editor::SnippetRegistry::allResolvedSnippets();
  const core::editor::SnippetTemplate* hit = nullptr;
  for (const auto& sn : resolved) {
    if (sn.prefix != token) continue;
    if (fileLang.isEmpty() || sn.language == fileLang || sn.language == QLatin1String("all")) {
      hit = &sn;
      break;
    }
  }
  if (!hit) {
    dismissSnippetHoverCard();
    return false;
  }

  if (!m_snippetHoverCard) m_snippetHoverCard = new SnippetHoverCard(this);
  m_snippetHoverCard->showSnippet(*hit, globalPos);
  return true;
}

void SourceCodeView::dismissSnippetHoverCard() {
  if (m_snippetHoverTimer) m_snippetHoverTimer->stop();
  if (m_snippetHoverCard && m_snippetHoverCard->isVisible()) m_snippetHoverCard->hide();
}

}  // namespace gridlock::ui
