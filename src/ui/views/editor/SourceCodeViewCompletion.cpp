/**
 * @file SourceCodeViewCompletion.cpp
 * @brief LSP completion popup triggering, anchor positioning, item acceptance, and snippet expansion for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"
#include "LspDiagnosticHoverCard.hpp"
#include "LspSignaturePopup.hpp"
#include "../../../core/editor/SnippetRegistry.hpp"
#include "../../../core/lsp/ClangdConfigGenerator.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../../widgets/editor/VimExCommandBar.hpp"
#include "../../widgets/explorer/InlineFindBar.hpp"

#include <QApplication>

#include <algorithm>
#include <vector>

namespace gridlock::ui {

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
        } else if (core::ClangdLspClient::isSupportedFile(m_currentFilePath)) {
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

}  // namespace gridlock::ui
