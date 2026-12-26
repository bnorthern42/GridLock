/**
 * @file SourceCodeViewHover.cpp
 * @brief Hover tooltips, signature help, file persistence, formatting, breadcrumbs, and symbol navigation for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"
#include "LspCodeActionPopup.hpp"
#include "LspDiagnosticHoverCard.hpp"
#include "LspSignaturePopup.hpp"
#include "LspSymbolHoverCard.hpp"
#include "SnippetHoverCard.hpp"
#include "SourceCodeEditingHelpers.hpp"
#include "../../../core/editor/SnippetRegistry.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/LspClientRegistry.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../../core/utils/SafeFileLoader.hpp"
#include "../../../services/editor/CodeFormatterService.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"

#include <QFileInfo>
#include <QRegularExpression>
#include <QToolTip>

#include <algorithm>
#include <unordered_set>
#include <vector>

namespace gridlock::ui {

void SourceCodeView::setDebugHoverActiveQuery(std::function<bool()> query) {
    m_debugHoverActiveQuery = std::move(query);
}

void SourceCodeView::setDebugHoverActive(bool active) {
    m_debugHoverActiveOverride = active;
}

bool SourceCodeView::isDebugHoverActive() const {
    if (m_debugHoverActiveOverride.has_value()) return *m_debugHoverActiveOverride;
    if (m_debugHoverActiveQuery) return m_debugHoverActiveQuery();
    return m_executionLine > 0;
}

void SourceCodeView::ensureSymbolHoverCard() {
    if (!m_symbolHoverCard) {
        m_symbolHoverCard = new LspSymbolHoverCard(this);
    }
}

void SourceCodeView::cancelPendingSymbolHover() {
    if (m_pendingSymbolHover.requestId > 0) {
        if (auto* client = effectiveLspRegistry()->clientForFile(m_pendingSymbolHover.filePath)) {
            client->cancelRequestForFile(m_pendingSymbolHover.filePath, m_pendingSymbolHover.requestId);
        }
    }
    m_pendingSymbolHover = {};
}

void SourceCodeView::dismissSymbolHoverCard() {
    cancelPendingSymbolHover();
    if (m_symbolHoverCard && m_symbolHoverCard->isVisible()) {
        m_symbolHoverCard->hide();
    }
}

bool SourceCodeView::requestLspSymbolHoverAtPos(int lineOneBased,
                                                int colUtf16,
                                                const QPoint& globalPos) {
    if (m_largeFileMode || m_currentFilePath.isEmpty() || isPlainDataFile(m_currentFilePath) ||
        lineOneBased <= 0 || lineOneBased > blockCount()) {
        return false;
    }
    core::ILspClient* client = effectiveLspRegistry()->clientForFile(m_currentFilePath);
    if (!client || !client->supportsHoverForFile(m_currentFilePath)) {
        return false;
    }
    flushPendingLspSync();
    cancelPendingSymbolHover();

    const QPoint anchor = globalPos.isNull()
                              ? anchorGlobalRightOfGutter(lineOneBased, QPoint())
                              : globalPos;
    const int reqId = client->requestHoverAsync(
        m_currentFilePath, toPlainText(), lineOneBased - 1, (std::max)(0, colUtf16), anchor);
    if (reqId <= 0) return false;

    m_pendingSymbolHover = PendingSymbolHover{
        .requestId = reqId,
        .filePath = m_currentFilePath,
        .documentRevision = m_engine.revision(),
        .lineZeroBased = lineOneBased - 1,
        .colUtf16 = (std::max)(0, colUtf16),
        .globalPos = anchor,
    };
    return true;
}

bool SourceCodeView::requestLspSymbolHoverAtLastPos(const QPoint& globalPos) {
    if (m_lastHoverLine <= 0 || m_lastHoverCol < 0) return false;
    return requestLspSymbolHoverAtPos(
        m_lastHoverLine, m_lastHoverCol, globalPos.isNull() ? m_lastGlobalMousePos : globalPos);
}

void SourceCodeView::handleSymbolHoverReady(int requestId,
                                            const QString& filePath,
                                            const QString& markdown,
                                            const QPoint& globalPos) {
    if (requestId <= 0 || requestId != m_pendingSymbolHover.requestId) {
        return;
    }
    const PendingSymbolHover pending = m_pendingSymbolHover;
    m_pendingSymbolHover = {};

    if (m_currentFilePath.isEmpty() ||
        core::lsp_code_action::normalizeUriOrPath(m_currentFilePath) !=
            core::lsp_code_action::normalizeUriOrPath(filePath)) {
        return;
    }
    if (m_engine.revision() != pending.documentRevision) {
        return;
    }
    if ((m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible()) ||
        (m_completionPopup && m_completionPopup->isVisible()) ||
        (m_codeActionPopup && m_codeActionPopup->isVisible())) {
        return;
    }

    if (markdown.trimmed().isEmpty()) {
        if (m_symbolHoverCard && m_symbolHoverCard->isVisible()) {
            m_symbolHoverCard->hide();
        }
        return;
    }

    dismissSnippetHoverCard();
    ensureSymbolHoverCard();
    const QPoint anchor = !globalPos.isNull() ? globalPos : pending.globalPos;
    m_symbolHoverCard->showHoverMarkdown(markdown, anchor);
}

bool SourceCodeView::triggerHoverAtViewPos(const QPoint& viewPos, const QPoint& globalPos) {
    m_lastMousePos = viewPos;
    m_lastGlobalMousePos = globalPos.isNull() ? mapToGlobal(viewPos) : globalPos;
    handleHoverTimeout();
    return (m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible()) ||
           (m_symbolHoverCard && m_symbolHoverCard->isVisible()) ||
           m_pendingSymbolHover.requestId > 0 || !m_lastHoveredWord.isEmpty();
}

void SourceCodeView::handleHoverTimeout() {
    int hoveredLine = 1;
    int hoveredCol = 0;
    const QString plainWord = wordUnderViewPos(m_lastMousePos, &hoveredLine, &hoveredCol);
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
    // Priority 1: Diagnostic hover card on active diagnostic ranges (suppresses symbol hover).
    if (hasLineDiag) {
        dismissSnippetHoverCard();
        dismissSymbolHoverCard();
        m_lastHoveredWord.clear();
        showDiagnosticHoverCardAtLine(hoveredLine, m_lastGlobalMousePos);
        return;
    }
    if (m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible() &&
        !m_diagnosticHoverCard->geometry().adjusted(-12, -12, 12, 12).contains(QCursor::pos())) {
        dismissDiagnosticHoverCard();
    }
    for (const auto& ann : m_pluginAnnotations) {
        if (ann.line == hoveredLine && (!ann.detailText.isEmpty() || !ann.badgeText.isEmpty())) {
            const QString tip = ann.detailText.isEmpty() ? ann.badgeText : QStringLiteral("[%1] %2").arg(ann.badgeText, ann.detailText);
            QToolTip::showText(m_lastGlobalMousePos, tip, this); break;
        }
    }
    const QString memberWord = extractMemberExprAtColumn(lineText(hoveredLine), hoveredCol, true);
    const QString word = !memberWord.isEmpty() ? memberWord : plainWord;
    if (word.isEmpty()) {
        dismissSymbolHoverCard();
        if (!m_lastHoveredWord.isEmpty()) emit hideHoverTooltip();
        m_lastHoveredWord.clear();
        m_lastHoverLine = -1;
        m_lastHoverCol = -1;
        return;
    }

    m_lastHoverLine = hoveredLine;
    m_lastHoverCol = hoveredCol;

    // Priority 2: Live debugger hover evaluation when a paused debug session is active.
    if (isDebugHoverActive()) {
        dismissSymbolHoverCard();
        if (word != m_lastHoveredWord) {
            m_lastHoveredWord = word;
            emit hoverVariableRequested(word, m_lastGlobalMousePos);
        }
        return;
    }

    // Priority 3: LSP symbol hover when not debugging.
    const bool alreadyShowingSameSymbol =
        (word == m_lastHoveredWord && m_symbolHoverCard && m_symbolHoverCard->isVisible());
    if (!alreadyShowingSameSymbol) {
        m_lastHoveredWord = word;
        (void)requestLspSymbolHoverAtPos(hoveredLine, hoveredCol, m_lastGlobalMousePos);
    }
}

bool SourceCodeView::saveToFile(const QString& filePath) {
    const QString target = filePath.isEmpty() ? m_currentFilePath : filePath;
    if (target.isEmpty()) return false;
    if (!m_readOnly && !m_largeFileMode && core::ConfigManager::instance().formatOnSaveEnabled() &&
        services::editor::CodeFormatterService::supportsFile(target)) {
        services::editor::FormatOptions opts;
        opts.filePath = target;
        const QString activeWs = core::ConfigManager::instance().workspacePath().trimmed();
        opts.workspaceRoot = !activeWs.isEmpty() ? activeWs : QFileInfo(target).absolutePath();
        opts.sourceText = toPlainText();
        opts.timeoutMs = 2500;
        const auto fmtRes = services::editor::CodeFormatterService::formatSync(opts);
        if (fmtRes.ok) {
            if (services::editor::CodeFormatterService::applyFormattedTextToBuffer(
                    m_engine, fmtRes.formattedText.toStdString()) > 0) {
                refreshFoldRegions();
            }
            if (m_editorViewport) m_editorViewport->viewport()->update();
        } else if (fmtRes.trustBlocked) {
            emit timepointStatusMessage(
                tr("Format on Save skipped: workspace is untrusted."));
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
                                : (core::ClangdLspClient::isSupportedFile(m_currentFilePath)
                                       ? core::ClangdLspClient::instance().findDefinition(m_currentFilePath, toPlainText(), curLine0, curCol0)
                                       : core::ClangdLspClient::LspLocation{}))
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
    if (!m_currentFilePath.isEmpty() && QFileInfo::exists(m_currentFilePath) &&
        core::ClangdLspClient::isSupportedFile(m_currentFilePath)) {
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
    } else if (core::ClangdLspClient::isSupportedFile(m_currentFilePath)) {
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

  m_latestSignatureHelpGen = 0;
  if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
    m_latestSignatureHelpGen = core::FortlsLspClient::instance().requestSignatureHelpAsync(
        m_currentFilePath, src, pos, triggerKind, triggerChar, isRetrigger, activeHelp);
  } else if (core::ClangdLspClient::isSupportedFile(m_currentFilePath)) {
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

bool SourceCodeView::triggerFindReferencesAtPosition(int oneBasedLine,
                                                     int zeroBasedCol,
                                                     const QString& symbolHint) {
  if (m_currentFilePath.isEmpty()) {
    emit timepointStatusMessage(
        tr("Find References requires an open file with language server support."));
    return false;
  }
  const int safeLine = std::clamp(oneBasedLine, 1, (std::max)(1, blockCount()));
  const int safeCol = (std::max)(0, zeroBasedCol);
  QString sym = symbolHint.trimmed();
  if (sym.isEmpty()) {
    const QString line = lineText(safeLine);
    auto isWordChar = [](char16_t c) { return QChar::isLetterOrNumber(c) || c == u'_'; };
    int idx = (std::min)(safeCol, static_cast<int>(line.size()));
    if (idx == line.size() || !isWordChar(line[idx].unicode())) {
      if (idx > 0 && isWordChar(line[idx - 1].unicode())) --idx;
      else idx = -1;
    }
    if (idx >= 0) {
      int start = idx;
      while (start > 0 && isWordChar(line[start - 1].unicode())) --start;
      int end = idx + 1;
      while (end < line.size() && isWordChar(line[end].unicode())) ++end;
      sym = line.mid(start, end - start);
    }
  }
  flushPendingLspSync();
  emit findReferencesRequested(m_currentFilePath, toPlainText(), safeLine - 1, safeCol, sym);
  return true;
}

bool SourceCodeView::triggerFindReferencesAtCursor() {
  return triggerFindReferencesAtPosition(currentLineNumber(), cursorColumnZeroBased());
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
  opts.workspaceRoot = core::ConfigManager::instance().workspacePath();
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
  opts.workspaceRoot = core::ConfigManager::instance().workspacePath();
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
