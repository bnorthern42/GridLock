/**
 * @file SourceCodeViewCodeActions.cpp
 * @brief LSP `textDocument/codeAction` request dispatch, gutter lightbulb synchronization,
 *        popup handling, and transactional `WorkspaceEditApplier` integration for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"

#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../EditorTabManager.hpp"
#include "LspCodeActionPopup.hpp"
#include "LspSignaturePopup.hpp"

#include <QDir>
#include <QFileInfo>
#include <QVector>

#include <algorithm>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gridlock::ui {

namespace {

[[nodiscard]] EditorTabManager* findOwningTabManager(QWidget* start) {
  for (QWidget* w = start ? start->parentWidget() : nullptr; w != nullptr; w = w->parentWidget()) {
    if (auto* etm = qobject_cast<EditorTabManager*>(w)) return etm;
  }
  return nullptr;
}

[[nodiscard]] std::optional<int> resolveOpenLspVersion(const QString& filePath) {
  if (filePath.isEmpty()) return std::nullopt;
  if (core::FortlsLspClient::isFortranFile(filePath)) {
    const int ver = core::FortlsLspClient::instance().documentVersion(filePath);
    return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
  }
  const int ver = core::ClangdLspClient::instance().documentVersion(filePath);
  return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
}

}  // namespace

void SourceCodeView::ensureCodeActionPopup() {
  if (m_codeActionPopup) return;
  m_codeActionPopup = new LspCodeActionPopup(this);
  connect(m_codeActionPopup, &LspCodeActionPopup::actionTriggered, this,
          [this](const core::LspCodeActionItem& item) { (void)applyCodeAction(item); });
}

bool SourceCodeView::hasCodeActionLightbulbAtLine(int lineOneBased, bool* isPreferredOut) const {
  if (!m_lineNumberArea || lineOneBased <= 0) return false;
  return m_lineNumberArea->has_code_action_bulb(static_cast<size_t>(lineOneBased - 1),
                                                isPreferredOut);
}

void SourceCodeView::refreshCodeActionLightbulbsFromDiagnostics() {
  if (!m_lineNumberArea) return;
  if (m_largeFileMode || m_diagnostics.isEmpty()) {
    m_lineNumberArea->clear_code_action_lines();
    syncSubwidgetGeometry();
    return;
  }

  const QString fullText = (blockCount() <= 2000) ? toPlainText() : QString();
  std::vector<editor::CodeActionBulbLine> bulbs;
  QHash<int, bool> preferredByZeroLine;

  for (const auto& d : m_diagnostics) {
    if (d.line <= 0 || d.line > blockCount()) continue;
    const int zeroLine = d.line - 1;
    bool isPref = (d.severity == 1);
    if (!fullText.isEmpty() && !m_currentFilePath.isEmpty()) {
      const core::LspRange lineRange{{zeroLine, 0}, {zeroLine, 0}};
      const auto localFixes = core::lsp_code_action::synthesizeLocalQuickFixes(
          m_currentFilePath, fullText, lineRange, {d});
      for (const auto& fix : localFixes) {
        if (fix.isPreferred) {
          isPref = true;
          break;
        }
      }
    }
    preferredByZeroLine[zeroLine] = preferredByZeroLine.value(zeroLine, false) || isPref;
  }

  bulbs.reserve(static_cast<size_t>(preferredByZeroLine.size()));
  for (auto it = preferredByZeroLine.constBegin(); it != preferredByZeroLine.constEnd(); ++it) {
    bulbs.push_back(editor::CodeActionBulbLine{
        .line = static_cast<size_t>(it.key()),
        .is_preferred = it.value(),
    });
  }
  m_lineNumberArea->set_code_action_lines(std::move(bulbs));
  syncSubwidgetGeometry();
}

bool SourceCodeView::triggerCodeActionsAtCursor() {
  if (m_largeFileMode) return false;
  const auto& sels =
      m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
  const auto primary = sels.primary();
  const auto startPt = m_engine.offset_to_point(primary.start_byte());
  const auto endPt = m_engine.offset_to_point(primary.end_byte());

  auto byteColToUtf16 = [this](size_t zeroLine, size_t byteCol) -> int {
    if (byteCol == 0 || zeroLine >= m_engine.line_count()) return 0;
    const std::string sub = m_engine.slice(m_engine.line_range(zeroLine).start_byte, byteCol);
    return static_cast<int>(
        QString::fromUtf8(sub.data(), static_cast<qsizetype>(sub.size())).size());
  };

  const core::LspRange range{
      {static_cast<int>(startPt.line), byteColToUtf16(startPt.line, startPt.column)},
      {static_cast<int>(endPt.line), byteColToUtf16(endPt.line, endPt.column)},
  };

  const QPoint anchorGlobal = mapToGlobal(cursorRect().bottomLeft() + QPoint(0, 4));
  const QString path = m_currentFilePath.isEmpty()
                           ? QDir(QDir::currentPath()).filePath(QStringLiteral("__inline_buffer.cpp"))
                           : m_currentFilePath;
  const QString src = toPlainText();
  const auto diags = diagnostics();

  if (core::FortlsLspClient::isFortranFile(path)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  } else {
    m_latestCodeActionSeq = core::ClangdLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  }
  return m_latestCodeActionSeq != 0;
}

bool SourceCodeView::triggerCodeActionsAtLine(int lineOneBased, const QPoint& globalPos) {
  if (m_largeFileMode || lineOneBased <= 0 || lineOneBased > blockCount()) return false;
  const int zeroLine = lineOneBased - 1;
  const core::LspRange range{{zeroLine, 0}, {zeroLine, static_cast<int>(lineText(lineOneBased).size())}};
  const QPoint anchorGlobal =
      globalPos.isNull() ? mapToGlobal(lineCursorRect(lineOneBased).bottomLeft() + QPoint(0, 4))
                         : globalPos;
  const QString path = m_currentFilePath.isEmpty()
                           ? QDir(QDir::currentPath()).filePath(QStringLiteral("__inline_buffer.cpp"))
                           : m_currentFilePath;
  const QString src = toPlainText();
  const auto diags = diagnostics();

  if (core::FortlsLspClient::isFortranFile(path)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  } else {
    m_latestCodeActionSeq = core::ClangdLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  }
  return m_latestCodeActionSeq != 0;
}

bool SourceCodeView::applyCodeAction(const core::LspCodeActionItem& action) {
  if (m_readOnly) return false;

  if (action.needsResolve && !action.hasEdit) {
    if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
      m_pendingCodeResolveReqId = core::FortlsLspClient::instance().resolveCodeActionAsync(action);
    } else {
      m_pendingCodeResolveReqId = core::ClangdLspClient::instance().resolveCodeActionAsync(action);
    }
    return m_pendingCodeResolveReqId != 0;
  }

  bool appliedAny = false;
  if (action.hasEdit && !action.edit.isEmpty()) {
    EditorTabManager* etm = findOwningTabManager(this);
    const QString selfNorm = core::lsp_code_action::normalizeUriOrPath(m_currentFilePath);

    const auto applyRes = core::WorkspaceEditApplier::apply(
        action.edit,
        [this, etm, &selfNorm](const QString& targetNormPath)
            -> core::WorkspaceEditApplier::OpenBufferTarget {
          if (!selfNorm.isEmpty() && targetNormPath == selfNorm) {
            return {&m_engine, resolveOpenLspVersion(targetNormPath)};
          }
          if (etm != nullptr) {
            if (SourceCodeView* otherView = etm->getSourceCodeViewForFile(targetNormPath)) {
              return {&otherView->bufferEngine(), resolveOpenLspVersion(targetNormPath)};
            }
          }
          return {nullptr, std::nullopt};
        });

    if (!applyRes.success) return false;
    appliedAny = (applyRes.appliedEditCount > 0 || action.edit.isEmpty());
    if (etm != nullptr && !applyRes.modifiedDiskFiles.isEmpty()) {
      etm->syncFilesFromDisk(applyRes.modifiedDiskFiles);
    }
    syncLspDocument();
  }

  if (!action.commandId.isEmpty() && m_pluginBridge != nullptr &&
      m_pluginBridge->commandRegistry() != nullptr) {
    if (m_pluginBridge->commandRegistry()->executeCommand(action.commandId)) {
      appliedAny = true;
    }
  }
  return appliedAny;
}

namespace {

[[nodiscard]] editor::InlayHintKind toViewportInlayKind(core::LspInlayHintKind k) noexcept {
  switch (k) {
    case core::LspInlayHintKind::Type:
      return editor::InlayHintKind::Type;
    case core::LspInlayHintKind::Parameter:
      return editor::InlayHintKind::Parameter;
    case core::LspInlayHintKind::Unspecified:
      break;
  }
  return editor::InlayHintKind::Unspecified;
}

[[nodiscard]] std::vector<editor::EditorInlayHint> convertLspInlayHintsToViewport(
    const core::editor::BufferEngine& engine,
    const QVector<core::LspInlayHint>& hints) {
  std::vector<editor::EditorInlayHint> out;
  if (engine.line_count() == 0 || hints.isEmpty()) return out;
  out.reserve(static_cast<size_t>(hints.size()));

  for (const core::LspInlayHint& h : hints) {
    if (h.position.line < 0 || static_cast<size_t>(h.position.line) >= engine.line_count()) {
      continue;
    }
    const size_t ln = static_cast<size_t>(h.position.line);
    const size_t absByte = core::WorkspaceEditApplier::lspPositionToByteOffset(engine, h.position);
    const size_t lineStart = engine.line_range(ln).start_byte;
    const size_t byteCol = (absByte >= lineStart) ? (absByte - lineStart) : 0u;
    out.push_back(editor::EditorInlayHint{
        .label = h.label,
        .tooltip = h.tooltip,
        .line = ln,
        .byte_column = byteCol,
        .kind = toViewportInlayKind(h.kind),
        .padding_left = h.paddingLeft,
        .padding_right = h.paddingRight,
    });
  }
  return out;
}

}  // namespace

void SourceCodeView::setInlayHints(const QVector<core::LspInlayHint>& hints) {
  if (!m_editorViewport) return;
  m_editorViewport->set_inlay_hints(convertLspInlayHintsToViewport(m_engine, hints));
  syncDebuggerInlaySuppression();
}

void SourceCodeView::applyLspInlayHintsRange(const core::LspRange& range,
                                             const QVector<core::LspInlayHint>& hints) {
  if (!m_editorViewport || m_engine.line_count() == 0) return;
  const size_t startLn = static_cast<size_t>((std::max)(0, range.start.line));
  const size_t endLn =
      (std::min)(static_cast<size_t>((std::max)(range.start.line, range.end.line)),
                 m_engine.line_count() - 1);
  m_editorViewport->set_inlay_hints_for_range(
      startLn, endLn, convertLspInlayHintsToViewport(m_engine, hints));
  syncDebuggerInlaySuppression();
}

void SourceCodeView::requestVisibleInlayHints() {
  if (!m_editorViewport || m_largeFileMode || m_currentFilePath.isEmpty() ||
      isPlainDataFile(m_currentFilePath) || !m_editorViewport->inlay_hints_enabled() ||
      m_engine.line_count() == 0) {
    return;
  }

  constexpr size_t kScrollMarginLines = 16;
  const size_t firstVis = m_editorViewport->first_visible_line();
  const size_t lastVis = m_editorViewport->last_visible_line();
  const size_t startLn = (firstVis > kScrollMarginLines) ? (firstVis - kScrollMarginLines) : 0u;
  const size_t endLn = (std::min)(m_engine.line_count() - 1, lastVis + kScrollMarginLines);
  const int endLineUtf16Len = static_cast<int>(lineText(static_cast<int>(endLn) + 1).size());

  const core::LspRange visRange{
      {static_cast<int>(startLn), 0},
      {static_cast<int>(endLn), endLineUtf16Len},
  };
  const QString src = toPlainText();
  if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
    m_latestInlayHintGen = core::FortlsLspClient::instance().requestInlayHintsAsync(
        m_currentFilePath, src, visRange);
  } else {
    m_latestInlayHintGen = core::ClangdLspClient::instance().requestInlayHintsAsync(
        m_currentFilePath, src, visRange);
  }
}

void SourceCodeView::syncDebuggerInlaySuppression() {
  if (!m_editorViewport) return;
  std::unordered_set<size_t> suppressed;
  if (!m_inlineVarValues.isEmpty() &&
      core::ConfigManager::instance().inlineVariableValuesEnabled()) {
    const int total = blockCount();
    for (int ln1 = 1; ln1 <= total; ++ln1) {
      if (!inlineGhostTextForLine(ln1).isEmpty()) {
        suppressed.insert(static_cast<size_t>(ln1 - 1));
      }
    }
  }
  m_editorViewport->set_inlay_suppressed_lines(std::move(suppressed));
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

  m_signaturePopup->positionNearAnchor(globalAnchor, lineH);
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

}  // namespace gridlock::ui
