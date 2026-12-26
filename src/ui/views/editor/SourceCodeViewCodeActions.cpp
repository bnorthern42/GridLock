/**
 * @file SourceCodeViewCodeActions.cpp
 * @brief LSP `textDocument/codeAction` request dispatch, gutter lightbulb synchronization,
 *        popup handling, and transactional `WorkspaceEditApplier` integration for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"

#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/PolyglotLspClient.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../../core/refactor/LspRefactorAdapter.hpp"
#include "../../../core/utils/ErrorLog.hpp"
#include "../../EditorTabManager.hpp"
#include "../../dialogs/RefactorPreviewDialog.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "LspCodeActionPopup.hpp"
#include "LspDiagnosticHoverCard.hpp"
#include "LspSignaturePopup.hpp"

#include <QDir>
#include <QFileInfo>
#include <QToolTip>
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
  if (core::PolyglotLspClient::isSupportedFile(filePath)) {
    const int ver = core::PolyglotLspClient::instance().documentVersion(filePath);
    return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
  }
  if (core::FortlsLspClient::isFortranFile(filePath)) {
    const int ver = core::FortlsLspClient::instance().documentVersion(filePath);
    return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
  }
  const int ver = core::ClangdLspClient::instance().documentVersion(filePath);
  return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
}

[[nodiscard]] QStringList refactorOnlyKinds() {
  return {
      QStringLiteral("refactor"),
      QStringLiteral("refactor.extract"),
      QStringLiteral("refactor.inline"),
      QStringLiteral("refactor.rewrite"),
  };
}

[[nodiscard]] bool lspServerReadyForProbing(const QString& filePath) {
  if (filePath.isEmpty()) return false;
  if (core::PolyglotLspClient::isSupportedFile(filePath)) {
    return core::PolyglotLspClient::instance().isInitializedForFile(filePath);
  }
  if (core::FortlsLspClient::isFortranFile(filePath)) {
    return core::FortlsLspClient::instance().isRunning();
  }
  return core::ClangdLspClient::instance().isRunning();
}

[[nodiscard]] QString activeWorkspaceRootForFile(const QString& filePath) {
  if (core::PolyglotLspClient::isSupportedFile(filePath)) {
    const auto kind = core::PolyglotLspClient::serverKindForFile(filePath);
    const QString root = core::PolyglotLspClient::instance().activeWorkspaceRoot(kind);
    if (!root.isEmpty() && core::WorkspaceEditApplier::isPathConfinedToWorkspace(filePath, root)) {
      return root;
    }
  }
  const QString cfgRoot = core::ConfigManager::instance().workspacePath();
  if (!cfgRoot.isEmpty() &&
      core::WorkspaceEditApplier::isPathConfinedToWorkspace(filePath, cfgRoot)) {
    return cfgRoot;
  }
  if (!filePath.trimmed().isEmpty()) {
    return QFileInfo(filePath).absolutePath();
  }
  return cfgRoot;
}

[[nodiscard]] QVector<core::LspCodeActionItem> tagAndDeduplicateLspActions(
    const QVector<core::LspCodeActionItem>& raw) {
  QVector<core::LspCodeActionItem> out;
  out.reserve(raw.size());
  QSet<QString> seenTitles;
  for (core::LspCodeActionItem item : raw) {
    const QString baseKey = item.title.trimmed().toLower();
    if (baseKey.isEmpty() || seenTitles.contains(baseKey)) continue;
    seenTitles.insert(baseKey);
    if (!item.title.startsWith(QStringLiteral("[LSP] ")) &&
        !item.title.startsWith(QStringLiteral("[AST] "))) {
      item.title = QStringLiteral("[LSP] ") + item.title;
    }
    out.append(std::move(item));
  }
  return out;
}

[[nodiscard]] core::LspRange diagnosticRangeForLine(
    int lineOneBased,
    const QString& lineStr,
    const QVector<core::utils::LspDiagnostic>& diags) {
  const int zeroLine = (std::max)(0, lineOneBased - 1);
  const int lineLen = static_cast<int>(lineStr.size());
  int rangeStartCol = 0;
  int rangeEndCol = lineLen;
  while (rangeStartCol < lineLen && lineStr.at(rangeStartCol).isSpace()) ++rangeStartCol;
  while (rangeEndCol > rangeStartCol && lineStr.at(rangeEndCol - 1).isSpace()) --rangeEndCol;

  // Include all overlapping diagnostic columns while preserving the full trimmed statement span so
  // clangd returns both diagnostic quick fixes and statement-level tweaks (e.g. ExtractFunction).
  for (const auto& d : diags) {
    if (d.line == lineOneBased && d.column >= 0) {
      const int ds = std::clamp(d.column, 0, lineLen);
      const int de = std::clamp(d.endColumn, ds, lineLen);
      rangeStartCol = (std::min)(rangeStartCol, ds);
      rangeEndCol = (std::max)(rangeEndCol, de);
    }
  }
  return core::LspRange{{zeroLine, rangeStartCol}, {zeroLine, rangeEndCol}};
}

void showEmptyActionFeedbackTooltip(QWidget* owner,
                                    const QPoint& globalPos,
                                    const QString& message) {
  if (!owner || !owner->isVisible() || message.isEmpty() || globalPos.isNull()) return;
  QToolTip::showText(globalPos, message, owner, {}, 2600);
}

}  // namespace

void SourceCodeView::ensureCodeActionPopup() {
  if (m_codeActionPopup) return;
  m_codeActionPopup = new LspCodeActionPopup(this);
  connect(m_codeActionPopup, &LspCodeActionPopup::actionTriggered, this,
          [this](const core::LspCodeActionItem& item) { (void)applyCodeAction(item); });
  connect(m_codeActionPopup, &LspCodeActionPopup::refactorQueryRequested, this,
          [this](const QPoint&) { (void)triggerRefactorAtCursor(); });
}

void SourceCodeView::ensureDiagnosticHoverCard() {
  if (m_diagnosticHoverCard) return;
  m_diagnosticHoverCard = new LspDiagnosticHoverCard(this);
  connect(m_diagnosticHoverCard, &LspDiagnosticHoverCard::quickFixRequested, this,
          [this](const QString&, int lineOneBased, const core::LspRange&,
                 const QVector<core::LspDiagnostic>&, const QPoint& anchorPos) {
            (void)triggerCodeActionsAtLine(lineOneBased, anchorPos);
          });
  connect(m_diagnosticHoverCard, &LspDiagnosticHoverCard::refactorRequested, this,
          [this](const QString&, int, const core::LspRange& range,
                 const QVector<core::LspDiagnostic>& diags, const QPoint& anchorPos) {
            (void)triggerRefactorAtRange(range, diags, anchorPos);
          });
}

void SourceCodeView::showDiagnosticHoverCardAtLine(int lineOneBased, const QPoint& globalPos) {
  if (m_largeFileMode || lineOneBased <= 0 || lineOneBased > blockCount()) {
    dismissDiagnosticHoverCard();
    return;
  }
  QVector<core::LspDiagnostic> lineDiags;
  for (const auto& d : diagnostics()) {
    if (d.line == lineOneBased && !d.message.trimmed().isEmpty()) {
      lineDiags.append(d);
    }
  }
  if (lineDiags.isEmpty()) {
    dismissDiagnosticHoverCard();
    return;
  }

  const int zeroLine = lineOneBased - 1;
  const core::LspRange range = diagnosticRangeForLine(lineOneBased, lineText(lineOneBased), lineDiags);
  const QPoint anchorGlobal = anchorGlobalRightOfGutter(lineOneBased, globalPos);
  ensureDiagnosticHoverCard();
  m_diagnosticHoverCard->showForDiagnostics(m_currentFilePath, lineOneBased, range, lineDiags,
                                            anchorGlobal);

  const QString fullText = (blockCount() <= 2000) ? toPlainText() : QString();
  int localFixCount = 0;
  if (!fullText.isEmpty() && !m_currentFilePath.isEmpty()) {
    localFixCount = static_cast<int>(
        core::lsp_code_action::synthesizeLocalQuickFixes(
            m_currentFilePath, fullText, core::LspRange{{zeroLine, 0}, {zeroLine, 0}}, lineDiags)
            .size());
  }
  const int docVer = resolveOpenLspVersion(m_currentFilePath).value_or(-1);
  if (const auto it = m_probedCodeActionsByZeroLine.constFind(zeroLine);
      it != m_probedCodeActionsByZeroLine.constEnd() && it->docVersion == docVer) {
    m_diagnosticHoverCard->updateActionAvailability(
        (std::max)(localFixCount, it->quickFixCount), it->refactorCount);
  } else if (lspServerReadyForProbing(m_currentFilePath) && localFixCount == 0) {
    probeCodeActionsForDiagnosticLine(lineOneBased, fullText, lineDiags, docVer);
  }
}

void SourceCodeView::flushPendingLspSync() {
  if (m_lspSyncTimer && m_lspSyncTimer->isActive()) {
    m_lspSyncTimer->stop();
    syncLspDocument();
  }
}

QPoint SourceCodeView::anchorGlobalRightOfGutter(int lineOneBased,
                                                 const QPoint& rawGlobalPos) const {
  const int gutterRightX = mapToGlobal(QPoint(lineNumberAreaWidth() + 6, 0)).x();
  const int lineH = (std::max)(14, lineCursorRect(lineOneBased).height());
  const int lineBottomY = mapToGlobal(QPoint(0, lineTopY(lineOneBased) + lineH + 2)).y();
  if (rawGlobalPos.isNull()) {
    const QPoint fallback = mapToGlobal(lineCursorRect(lineOneBased).bottomLeft() + QPoint(0, 4));
    return QPoint((std::max)(fallback.x(), gutterRightX), fallback.y());
  }
  const bool cameFromGutter = (rawGlobalPos.x() < gutterRightX);
  return QPoint((std::max)(rawGlobalPos.x(), gutterRightX),
                cameFromGutter ? lineBottomY : rawGlobalPos.y());
}

void SourceCodeView::dismissDiagnosticHoverCard() {
  if (m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible()) {
    m_diagnosticHoverCard->hide();
  }
}

bool SourceCodeView::hasCodeActionLightbulbAtLine(int, bool* isPreferredOut) const {
  if (isPreferredOut) *isPreferredOut = false;
  return false;
}

void SourceCodeView::refreshCodeActionLightbulbsFromDiagnostics() {
  if (!m_lineNumberArea) return;
  if (m_largeFileMode || m_diagnostics.isEmpty()) {
    m_probedCodeActionsByZeroLine.clear();
    m_pendingProbeZeroLineBySeq.clear();
  }
  m_lineNumberArea->clear_code_action_lines();
  syncSubwidgetGeometry();
}

void SourceCodeView::probeCodeActionsForDiagnosticLine(
    int lineOneBased,
    const QString& fullText,
    const QVector<core::utils::LspDiagnostic>& diags,
    int docVersion) {
  if (m_largeFileMode || lineOneBased <= 0 || lineOneBased > blockCount()) return;
  if (!lspServerReadyForProbing(m_currentFilePath)) return;
  const int zeroLine = lineOneBased - 1;
  for (auto sIt = m_pendingProbeZeroLineBySeq.constBegin();
       sIt != m_pendingProbeZeroLineBySeq.constEnd(); ++sIt) {
    if (sIt.value() == zeroLine) return;
  }
  if (const auto pIt = m_probedCodeActionsByZeroLine.constFind(zeroLine);
      pIt != m_probedCodeActionsByZeroLine.constEnd() && pIt->docVersion == docVersion) {
    return;
  }

  const core::LspRange range = diagnosticRangeForLine(lineOneBased, lineText(lineOneBased), diags);
  quint64 seq = 0;
  if (core::PolyglotLspClient::isSupportedFile(m_currentFilePath)) {
    seq = core::PolyglotLspClient::instance().requestCodeActionsAsync(
        m_currentFilePath, fullText, range, diags, QPoint());
  } else if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
    seq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        m_currentFilePath, fullText, range, diags, QPoint());
  } else if (core::ClangdLspClient::isSupportedFile(m_currentFilePath)) {
    seq = core::ClangdLspClient::instance().requestCodeActionsAsync(
        m_currentFilePath, fullText, range, diags, QPoint());
  }
  if (seq != 0) {
    m_pendingProbeZeroLineBySeq.insert(seq, zeroLine);
  }
}

bool SourceCodeView::triggerCodeActionsAtCursor() {
  if (m_largeFileMode) {
    glLogTrace("ui", QStringLiteral("triggerCodeActionsAtCursor aborted: largeFileMode"), m_currentFilePath);
    return false;
  }
  flushPendingLspSync();
  if (m_codeActionPopup && m_codeActionPopup->isVisible()) m_codeActionPopup->hide();
  dismissDiagnosticHoverCard();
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

  const QPoint anchorGlobal = anchorGlobalRightOfGutter(
      static_cast<int>(startPt.line) + 1,
      mapToGlobal(cursorRect().bottomLeft() + QPoint(0, 4)));
  const QString path = m_currentFilePath.isEmpty()
                           ? QDir(QDir::currentPath()).filePath(QStringLiteral("__inline_buffer.cpp"))
                           : m_currentFilePath;
  if (m_currentFilePath.isEmpty()) {
    glLogTrace("ui", QStringLiteral("triggerCodeActionsAtCursor using synthetic inline buffer path"), path);
  }
  const QString src = toPlainText();
  const auto diags = diagnostics();

  m_latestCodeActionIsRefactorOnly = false;
  m_latestCodeActionSeq = 0;
  if (core::PolyglotLspClient::isSupportedFile(path)) {
    m_latestCodeActionSeq = core::PolyglotLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  } else if (core::FortlsLspClient::isFortranFile(path)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  } else if (core::ClangdLspClient::isSupportedFile(path)) {
    m_latestCodeActionSeq = core::ClangdLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  }
  if (m_latestCodeActionSeq == 0) {
    glLogError("ui", QStringLiteral("requestCodeActionsAsync returned seq=0"), path);
  }
  return m_latestCodeActionSeq != 0;
}

bool SourceCodeView::triggerCodeActionsAtLine(int lineOneBased, const QPoint& globalPos) {
  if (m_largeFileMode || lineOneBased <= 0 || lineOneBased > blockCount()) {
    glLogTrace("ui", QStringLiteral("triggerCodeActionsAtLine aborted early"),
              QStringLiteral("line=%1 blockCount=%2 largeFile=%3")
                  .arg(lineOneBased)
                  .arg(blockCount())
                  .arg(m_largeFileMode));
    return false;
  }
  flushPendingLspSync();
  if (m_codeActionPopup && m_codeActionPopup->isVisible()) {
    m_codeActionPopup->hide();
  }
  dismissDiagnosticHoverCard();
  const auto diags = diagnostics();
  const core::LspRange range = diagnosticRangeForLine(lineOneBased, lineText(lineOneBased), diags);
  const QPoint anchorGlobal = anchorGlobalRightOfGutter(lineOneBased, globalPos);
  const QString path = m_currentFilePath.isEmpty()
                           ? QDir(QDir::currentPath()).filePath(QStringLiteral("__inline_buffer.cpp"))
                           : m_currentFilePath;
  const QString src = toPlainText();

  m_latestCodeActionIsRefactorOnly = false;
  m_latestCodeActionSeq = 0;
  if (core::PolyglotLspClient::isSupportedFile(path)) {
    m_latestCodeActionSeq = core::PolyglotLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  } else if (core::FortlsLspClient::isFortranFile(path)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  } else if (core::ClangdLspClient::isSupportedFile(path)) {
    m_latestCodeActionSeq = core::ClangdLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  }
  if (m_latestCodeActionSeq == 0) {
    glLogError("ui", QStringLiteral("triggerCodeActionsAtLine returned seq=0"),
               QStringLiteral("line=%1 path=%2").arg(lineOneBased).arg(path));
  }
  return m_latestCodeActionSeq != 0;
}

bool SourceCodeView::triggerRefactorAtCursor() {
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
  return triggerRefactorAtRange(range, diagnostics(), anchorGlobal);
}

bool SourceCodeView::triggerRefactorAtRange(const core::LspRange& range,
                                            const QVector<core::utils::LspDiagnostic>& diags,
                                            const QPoint& globalPos) {
  if (m_largeFileMode) {
    glLogTrace("ui", QStringLiteral("triggerRefactorAtRange aborted: largeFileMode"), m_currentFilePath);
    return false;
  }
  flushPendingLspSync();
  if (m_codeActionPopup && m_codeActionPopup->isVisible()) m_codeActionPopup->hide();
  const QPoint anchorGlobal = anchorGlobalRightOfGutter(range.start.line + 1, globalPos);
  const QString path = m_currentFilePath.isEmpty()
                           ? QDir(QDir::currentPath()).filePath(QStringLiteral("__inline_buffer.cpp"))
                           : m_currentFilePath;
  const QString src = toPlainText();
  const auto effectiveDiags = !diags.isEmpty() ? diags : diagnostics();

  m_latestCodeActionIsRefactorOnly = true;
  m_latestCodeActionSeq = 0;
  if (core::PolyglotLspClient::isSupportedFile(path)) {
    m_latestCodeActionSeq = core::PolyglotLspClient::instance().requestCodeActionsAsync(
        path, src, range, effectiveDiags, anchorGlobal, refactorOnlyKinds());
  } else if (core::FortlsLspClient::isFortranFile(path)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        path, src, range, effectiveDiags, anchorGlobal, refactorOnlyKinds());
  } else if (core::ClangdLspClient::isSupportedFile(path)) {
    m_latestCodeActionSeq = core::ClangdLspClient::instance().requestCodeActionsAsync(
        path, src, range, effectiveDiags, anchorGlobal, refactorOnlyKinds());
  }
  return m_latestCodeActionSeq != 0;
}

bool SourceCodeView::triggerOrganizeImports() {
  if (m_largeFileMode || m_readOnly || m_currentFilePath.isEmpty()) return false;
  flushPendingLspSync();
  const core::LspRange fullRange{{0, 0}, {(std::max)(0, blockCount() - 1), 0}};
  const QPoint anchorGlobal = mapToGlobal(cursorRect().bottomLeft() + QPoint(0, 4));
  const QString src = toPlainText();
  const QStringList kinds{QStringLiteral("source.organizeImports")};
  m_latestCodeActionIsRefactorOnly = false;
  m_latestCodeActionSeq = 0;
  if (core::PolyglotLspClient::isSupportedFile(m_currentFilePath)) {
    m_latestCodeActionSeq = core::PolyglotLspClient::instance().requestCodeActionsAsync(
        m_currentFilePath, src, fullRange, diagnostics(), anchorGlobal, kinds);
  } else if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        m_currentFilePath, src, fullRange, diagnostics(), anchorGlobal, kinds);
  } else if (core::ClangdLspClient::isSupportedFile(m_currentFilePath)) {
    m_latestCodeActionSeq = core::ClangdLspClient::instance().requestCodeActionsAsync(
        m_currentFilePath, src, fullRange, diagnostics(), anchorGlobal, kinds);
  }
  return m_latestCodeActionSeq != 0;
}

bool SourceCodeView::triggerFixAll() {
  if (m_largeFileMode || m_readOnly || m_currentFilePath.isEmpty()) return false;
  flushPendingLspSync();
  const core::LspRange fullRange{{0, 0}, {(std::max)(0, blockCount() - 1), 0}};
  const QPoint anchorGlobal = mapToGlobal(cursorRect().bottomLeft() + QPoint(0, 4));
  const QString src = toPlainText();
  const QStringList kinds{QStringLiteral("source.fixAll")};
  m_latestCodeActionIsRefactorOnly = false;
  m_latestCodeActionSeq = 0;
  if (core::PolyglotLspClient::isSupportedFile(m_currentFilePath)) {
    m_latestCodeActionSeq = core::PolyglotLspClient::instance().requestCodeActionsAsync(
        m_currentFilePath, src, fullRange, diagnostics(), anchorGlobal, kinds);
  } else if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        m_currentFilePath, src, fullRange, diagnostics(), anchorGlobal, kinds);
  } else if (core::ClangdLspClient::isSupportedFile(m_currentFilePath)) {
    m_latestCodeActionSeq = core::ClangdLspClient::instance().requestCodeActionsAsync(
        m_currentFilePath, src, fullRange, diagnostics(), anchorGlobal, kinds);
  }
  return m_latestCodeActionSeq != 0;
}

void SourceCodeView::handleCodeActionsReady(quint64 seq,
                                            const QString& filePath,
                                            const QVector<core::LspCodeActionItem>& actions,
                                            const QPoint& globalPos) {
  if (const auto probeIt = m_pendingProbeZeroLineBySeq.constFind(seq);
      probeIt != m_pendingProbeZeroLineBySeq.constEnd()) {
    const int probedZeroLine = probeIt.value();
    m_pendingProbeZeroLineBySeq.remove(seq);
    if (!m_currentFilePath.isEmpty() &&
        core::lsp_code_action::normalizeUriOrPath(m_currentFilePath) !=
            core::lsp_code_action::normalizeUriOrPath(filePath)) {
      return;
    }
    int qfCount = 0;
    int rfCount = 0;
    bool hasPreferred = false;
    for (const auto& a : actions) {
      if (a.category == core::LspCodeActionCategory::Refactor ||
          a.kind.startsWith(QStringLiteral("refactor"))) {
        ++rfCount;
      } else {
        ++qfCount;
      }
      if (a.isPreferred) hasPreferred = true;
    }
    m_probedCodeActionsByZeroLine.insert(
        probedZeroLine,
        ProbedLineCodeActions{
            .docVersion = resolveOpenLspVersion(m_currentFilePath).value_or(-1),
            .totalActions = static_cast<int>(actions.size()),
            .quickFixCount = qfCount,
            .refactorCount = rfCount,
            .hasPreferred = hasPreferred,
        });
    if (m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible() &&
        m_diagnosticHoverCard->diagnosticLine() == (probedZeroLine + 1)) {
      m_diagnosticHoverCard->updateActionAvailability(qfCount, rfCount);
    }
    return;
  }

  if (seq == 0 || seq != m_latestCodeActionSeq) {
    glLogTrace("ui", QStringLiteral("Dropped stale codeActionsReady response"),
               QStringLiteral("seq=%1 expected=%2 file=%3").arg(seq).arg(m_latestCodeActionSeq).arg(filePath));
    return;
  }
  if (!m_currentFilePath.isEmpty() &&
      core::lsp_code_action::normalizeUriOrPath(m_currentFilePath) !=
          core::lsp_code_action::normalizeUriOrPath(filePath)) {
    glLogTrace("ui", QStringLiteral("Dropped codeActionsReady due to active file mismatch"),
               QStringLiteral("current=%1 response=%2").arg(m_currentFilePath, filePath));
    return;
  }

  if (m_latestCodeActionIsRefactorOnly) {
    QVector<core::LspCodeActionItem> refactors;
    refactors.reserve(actions.size());
    for (const auto& a : actions) {
      if (a.category == core::LspCodeActionCategory::Refactor ||
          a.kind.startsWith(QStringLiteral("refactor"))) {
        refactors.append(a);
      }
    }
    if (refactors.isEmpty()) {
      const bool serverActive = lspServerReadyForProbing(filePath);
      const QString msg =
          serverActive ? tr("No refactorings available for the selected range.")
                       : tr("No refactorings available: language server is offline.");
      glLogTrace("ui", QStringLiteral("No refactorings returned for location"),
                 QStringLiteral("file=%1 seq=%2 refactorOnly=1 serverActive=%3")
                     .arg(filePath)
                     .arg(seq)
                     .arg(serverActive));
      emit timepointStatusMessage(msg);
      showEmptyActionFeedbackTooltip(this, globalPos, msg);
      return;
    }
    if (refactors.size() == 1 && refactors.first().isPreferred) {
      (void)applyCodeAction(refactors.first());
      return;
    }
    ensureCodeActionPopup();
    m_codeActionPopup->setActions(tagAndDeduplicateLspActions(refactors),
                                  core::LspCodeActionCategory::Refactor);
    m_codeActionPopup->popupAt(globalPos);
    return;
  }

  if (actions.isEmpty()) {
    glLogTrace("ui", QStringLiteral("No code actions returned for location"),
               QStringLiteral("file=%1 seq=%2 refactorOnly=%3")
                  .arg(filePath)
                  .arg(seq)
                  .arg(m_latestCodeActionIsRefactorOnly));
    const QString msg = tr("No code actions or quick fixes available at this location.");
    emit timepointStatusMessage(msg);
    showEmptyActionFeedbackTooltip(this, globalPos, msg);
    return;
  }
  ensureCodeActionPopup();
  m_codeActionPopup->setActions(tagAndDeduplicateLspActions(actions), std::nullopt);
  m_codeActionPopup->popupAt(globalPos);
}

bool SourceCodeView::applyCodeAction(const core::LspCodeActionItem& action) {
  if (m_readOnly) {
    glLogWarn("ui", QStringLiteral("applyCodeAction aborted: buffer is readOnly"), action.title);
    return false;
  }

  if (action.needsResolve && !action.hasEdit && action.commandId.isEmpty()) {
    if (core::PolyglotLspClient::isSupportedFile(m_currentFilePath)) {
      m_pendingCodeResolveReqId =
          core::PolyglotLspClient::instance().resolveCodeActionAsync(m_currentFilePath, action);
    } else if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
      m_pendingCodeResolveReqId = core::FortlsLspClient::instance().resolveCodeActionAsync(action);
    } else {
      m_pendingCodeResolveReqId = core::ClangdLspClient::instance().resolveCodeActionAsync(action);
    }
    if (m_pendingCodeResolveReqId == 0) {
      glLogError("ui", QStringLiteral("resolveCodeActionAsync failed to dispatch"), action.title);
    }
    return m_pendingCodeResolveReqId != 0;
  }

  bool appliedAny = false;
  if (action.hasEdit && !action.edit.isEmpty()) {
    EditorTabManager* etm = findOwningTabManager(this);
    const QString selfNorm = core::lsp_code_action::normalizeUriOrPath(m_currentFilePath);
    const QString wsRoot = activeWorkspaceRootForFile(m_currentFilePath);

    if (action.edit.isMultiFileOrDestructive()) {
      auto snapLookup = [this, etm, &selfNorm](const core::refactor::DocumentId& docId)
          -> std::optional<core::refactor::DocumentSnapshot> {
        const QString norm = core::lsp_code_action::normalizeUriOrPath(docId.filePath);
        if (!selfNorm.isEmpty() && norm == selfNorm) {
          return core::refactor::DocumentSnapshot::fromPieceTable(docId, m_engine);
        }
        if (etm != nullptr) {
          if (SourceCodeView* other = etm->getSourceCodeViewForFile(norm)) {
            return core::refactor::DocumentSnapshot::fromPieceTable(docId, other->bufferEngine());
          }
        }
        if (auto* openEng = core::WorkspaceEditApplier::registeredOpenBuffer(norm)) {
          return core::refactor::DocumentSnapshot::fromPieceTable(docId, *openEng);
        }
        QFile f(norm);
        if (f.open(QIODevice::ReadOnly)) {
          const QByteArray bytes = f.readAll();
          return core::refactor::DocumentSnapshot::fromUtf8(
              docId, core::refactor::DocumentRevision::fromUtf8Bytes(bytes), bytes);
        }
        return std::nullopt;
      };
      const auto planRes = core::refactor::LspRefactorAdapter::translateWorkspaceEdit(
          action.edit.toJson(), core::refactor::LspPositionEncoding::Utf16, snapLookup,
          action.title.isEmpty() ? tr("LSP Refactoring") : action.title);
      if (planRes.has_value()) {
        RefactorPreviewDialog preview(*planRes, snapLookup, this);
        if (preview.exec() != QDialog::Accepted) {
          emit timepointStatusMessage(tr("Code action cancelled."));
          return false;
        }
      }
    }

    const core::WorkspaceEditApplier::ApplyOptions applyOpts{wsRoot, false};

    const auto applyRes = core::WorkspaceEditApplier::applyWithRegisteredBuffers(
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
        },
        applyOpts);

    if (!applyRes.success) {
      glLogError("ui", QStringLiteral("applyCodeAction WorkspaceEdit failed"),
                 QStringLiteral("title='%1' err='%2'").arg(action.title, applyRes.errorMessage));
      if (!applyRes.errorMessage.isEmpty()) {
        emit timepointStatusMessage(tr("Code action failed: %1").arg(applyRes.errorMessage));
      }
      return false;
    }
    appliedAny = (applyRes.appliedEditCount > 0 || !applyRes.createdFiles.isEmpty() ||
                  !applyRes.renamedFiles.isEmpty() || !applyRes.deletedFiles.isEmpty() ||
                  action.edit.isEmpty());
    if (etm != nullptr && !applyRes.modifiedDiskFiles.isEmpty()) {
      etm->syncFilesFromDisk(applyRes.modifiedDiskFiles);
    }
    if (m_lspSyncTimer && m_lspSyncTimer->isActive()) {
      m_lspSyncTimer->stop();
    }
    syncLspDocument();
  }

  if (!action.commandId.isEmpty()) {
    bool handledByPlugin = false;
    if (m_pluginBridge != nullptr && m_pluginBridge->commandRegistry() != nullptr &&
        m_pluginBridge->commandRegistry()->hasCommand(action.commandId)) {
      const GridLockStatus pluginSt =
          m_pluginBridge->commandRegistry()->executeCommand(action.commandId);
      handledByPlugin = (pluginSt == GRIDLOCK_OK);
      if (!handledByPlugin) {
        glLogWarn("ui", QStringLiteral("Plugin command in codeAction failed"),
                  QStringLiteral("cmd='%1' status=%2")
                      .arg(action.commandId)
                      .arg(static_cast<int>(pluginSt)));
      }
    }
    if (handledByPlugin) {
      glLogInfo("ui", QStringLiteral("Code action command handled by plugin registry"),
                action.commandId);
      appliedAny = true;
    } else {
      const QString targetPath = m_currentFilePath;
      int execReqId = 0;
      if (core::PolyglotLspClient::isSupportedFile(targetPath)) {
        execReqId = core::PolyglotLspClient::instance().executeCommandAsync(
            targetPath, action.commandId, action.commandArguments);
      } else if (core::FortlsLspClient::isFortranFile(targetPath)) {
        execReqId = core::FortlsLspClient::instance().executeCommandAsync(
            action.commandId, action.commandArguments);
      } else {
        execReqId = core::ClangdLspClient::instance().executeCommandAsync(
            action.commandId, action.commandArguments);
      }
      if (execReqId > 0) {
        m_pendingExecuteCommandReqId = execReqId;
        appliedAny = true;
      } else if (!appliedAny) {
        glLogError("ui", QStringLiteral("executeCommandAsync failed (language server offline)"),
                   QStringLiteral("title='%1' cmd='%2' file='%3'")
                       .arg(action.title, action.commandId, targetPath));
        emit timepointStatusMessage(
            tr("Cannot execute refactor '%1': language server is offline.").arg(action.title));
      }
    }
  } else if (!appliedAny) {
    glLogWarn("ui", QStringLiteral("applyCodeAction had neither edit nor commandId"),
              action.title);
  }
  return appliedAny;
}

void SourceCodeView::handleServerWorkspaceEditApplied(const QStringList& modifiedFiles,
                                                      const QStringList& modifiedDiskFiles,
                                                      bool success,
                                                      const QString& errorMessage) {
  if (!success) {
    glLogError("ui", QStringLiteral("Server workspace/applyEdit failed"), errorMessage);
    if (!errorMessage.isEmpty()) {
      emit timepointStatusMessage(tr("Workspace edit failed: %1").arg(errorMessage));
    }
    return;
  }
  if (EditorTabManager* etm = findOwningTabManager(this);
      etm != nullptr && !modifiedDiskFiles.isEmpty()) {
    etm->syncFilesFromDisk(modifiedDiskFiles);
  }
  if (!m_currentFilePath.isEmpty()) {
    const QString selfNorm = core::lsp_code_action::normalizeUriOrPath(m_currentFilePath);
    if (modifiedFiles.contains(selfNorm)) {
      if (m_lspSyncTimer && m_lspSyncTimer->isActive()) {
        m_lspSyncTimer->stop();
      }
      syncLspDocument();
      if (m_editorViewport) m_editorViewport->viewport()->update();
    } else {
      glLogWarn("ui", QStringLiteral("Server workspace/applyEdit modified files did not include active view"),
                QStringLiteral("self=%1 modified=[%2]")
                    .arg(selfNorm, modifiedFiles.join(QStringLiteral(", "))));
    }
  }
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
  } else if (core::ClangdLspClient::isSupportedFile(m_currentFilePath)) {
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

}  // namespace gridlock::ui
