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
#include "../../../core/utils/ErrorLog.hpp"
#include "../../EditorTabManager.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "LspCodeActionPopup.hpp"
#include "LspDiagnosticHoverCard.hpp"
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

[[nodiscard]] QStringList refactorOnlyKinds() {
  return {
      QStringLiteral("refactor"),
      QStringLiteral("refactor.extract"),
      QStringLiteral("refactor.inline"),
      QStringLiteral("refactor.rewrite"),
  };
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
  int minCol = -1;
  int maxCol = 0;
  for (const auto& d : diagnostics()) {
    if (d.line == lineOneBased && !d.message.trimmed().isEmpty()) {
      lineDiags.append(d);
      const int sc = (std::max)(0, d.column);
      const int ec = (std::max)(sc, d.endColumn);
      minCol = (minCol < 0) ? sc : (std::min)(minCol, sc);
      maxCol = (std::max)(maxCol, ec);
    }
  }
  if (lineDiags.isEmpty()) {
    dismissDiagnosticHoverCard();
    return;
  }

  const int zeroLine = lineOneBased - 1;
  const int lineLen = static_cast<int>(lineText(lineOneBased).size());
  const int startCol = (minCol >= 0) ? (std::min)(minCol, lineLen) : 0;
  const int endCol = (maxCol > startCol) ? (std::min)(maxCol, lineLen) : lineLen;
  const core::LspRange range{{zeroLine, startCol}, {zeroLine, endCol}};
  const QPoint anchorGlobal = anchorGlobalRightOfGutter(lineOneBased, globalPos);
  ensureDiagnosticHoverCard();
  m_diagnosticHoverCard->showForDiagnostics(m_currentFilePath, lineOneBased, range, lineDiags,
                                            anchorGlobal);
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
    int localFixCount = 0;
    if (!fullText.isEmpty() && !m_currentFilePath.isEmpty()) {
      const core::LspRange lineRange{{zeroLine, 0}, {zeroLine, 0}};
      const auto localFixes = core::lsp_code_action::synthesizeLocalQuickFixes(
          m_currentFilePath, fullText, lineRange, {d});
      localFixCount = static_cast<int>(localFixes.size());
      for (const auto& fix : localFixes) {
        if (fix.isPreferred) {
          isPref = true;
          break;
        }
      }
    }
    // Missing-header #include diagnostics with 0 synthesized fixes have no actionable clangd quick fixes.
    if (localFixCount == 0 &&
        lineText(d.line).trimmed().startsWith(QStringLiteral("#include"))) {
      continue;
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
  if (core::FortlsLspClient::isFortranFile(path)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  } else {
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
  const int zeroLine = lineOneBased - 1;
  const QString lineStr = lineText(lineOneBased);
  const int lineLen = static_cast<int>(lineStr.size());
  int rangeStartCol = 0;
  int rangeEndCol = lineLen;
  while (rangeStartCol < lineLen && lineStr.at(rangeStartCol).isSpace()) ++rangeStartCol;
  while (rangeEndCol > rangeStartCol && lineStr.at(rangeEndCol - 1).isSpace()) --rangeEndCol;

  const auto diags = diagnostics();
  for (const auto& d : diags) {
    if (d.line == lineOneBased && d.column >= 0) {
      const int ds = std::clamp(d.column, 0, lineLen);
      const int de = std::clamp(d.endColumn, ds, lineLen);
      if (de > ds) {
        rangeStartCol = ds;
        rangeEndCol = de;
        break;
      }
    }
  }
  const core::LspRange range{{zeroLine, rangeStartCol}, {zeroLine, rangeEndCol}};
  const QPoint anchorGlobal = anchorGlobalRightOfGutter(lineOneBased, globalPos);
  const QString path = m_currentFilePath.isEmpty()
                           ? QDir(QDir::currentPath()).filePath(QStringLiteral("__inline_buffer.cpp"))
                           : m_currentFilePath;
  const QString src = toPlainText();

  m_latestCodeActionIsRefactorOnly = false;
  if (core::FortlsLspClient::isFortranFile(path)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        path, src, range, diags, anchorGlobal);
  } else {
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
  if (core::FortlsLspClient::isFortranFile(path)) {
    m_latestCodeActionSeq = core::FortlsLspClient::instance().requestCodeActionsAsync(
        path, src, range, effectiveDiags, anchorGlobal, refactorOnlyKinds());
  } else {
    m_latestCodeActionSeq = core::ClangdLspClient::instance().requestCodeActionsAsync(
        path, src, range, effectiveDiags, anchorGlobal, refactorOnlyKinds());
  }
  return m_latestCodeActionSeq != 0;
}

void SourceCodeView::handleCodeActionsReady(quint64 seq,
                                            const QString& filePath,
                                            const QVector<core::LspCodeActionItem>& actions,
                                            const QPoint& globalPos) {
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
      const bool isFortran = core::FortlsLspClient::isFortranFile(filePath);
      const bool serverActive = isFortran ? core::FortlsLspClient::instance().isRunning()
                                          : core::ClangdLspClient::instance().isRunning();
      emit timepointStatusMessage(
          serverActive ? tr("No refactorings available for the selected range.")
                       : tr("No refactorings available: clangd/fortls language server is offline."));
      return;
    }
    if (refactors.size() == 1 && refactors.first().isPreferred) {
      (void)applyCodeAction(refactors.first());
      return;
    }
    ensureCodeActionPopup();
    m_codeActionPopup->setActions(refactors, core::LspCodeActionCategory::Refactor);
    m_codeActionPopup->popupAt(globalPos);
    return;
  }

  if (actions.isEmpty()) {
    glLogTrace("ui", QStringLiteral("No code actions returned for location"),
               QStringLiteral("file=%1 seq=%2 refactorOnly=%3")
                  .arg(filePath)
                  .arg(seq)
                  .arg(m_latestCodeActionIsRefactorOnly));
    emit timepointStatusMessage(tr("No code actions or quick fixes available at this location."));
    return;
  }
  ensureCodeActionPopup();
  m_codeActionPopup->setActions(actions, std::nullopt);
  m_codeActionPopup->popupAt(globalPos);
}

bool SourceCodeView::applyCodeAction(const core::LspCodeActionItem& action) {
  if (m_readOnly) {
    glLogWarn("ui", QStringLiteral("applyCodeAction aborted: buffer is readOnly"), action.title);
    return false;
  }

  if (action.needsResolve && !action.hasEdit && action.commandId.isEmpty()) {
    if (core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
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
        });

    if (!applyRes.success) {
      glLogError("ui", QStringLiteral("applyCodeAction WorkspaceEdit failed"),
                 QStringLiteral("title='%1' err='%2'").arg(action.title, applyRes.errorMessage));
      if (!applyRes.errorMessage.isEmpty()) {
        emit timepointStatusMessage(tr("Code action failed: %1").arg(applyRes.errorMessage));
      }
      return false;
    }
    appliedAny = (applyRes.appliedEditCount > 0 || action.edit.isEmpty());
    if (etm != nullptr && !applyRes.modifiedDiskFiles.isEmpty()) {
      etm->syncFilesFromDisk(applyRes.modifiedDiskFiles);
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
      const int execReqId = core::FortlsLspClient::isFortranFile(targetPath)
                                ? core::FortlsLspClient::instance().executeCommandAsync(
                                      action.commandId, action.commandArguments)
                                : core::ClangdLspClient::instance().executeCommandAsync(
                                      action.commandId, action.commandArguments);
      if (execReqId > 0) {
        m_pendingExecuteCommandReqId = execReqId;
        appliedAny = true;
      } else if (!appliedAny) {
        glLogError("ui", QStringLiteral("executeCommandAsync failed (language server offline)"),
                   QStringLiteral("title='%1' cmd='%2' file='%3'")
                       .arg(action.title, action.commandId, targetPath));
        emit timepointStatusMessage(
            tr("Cannot execute refactor '%1': clangd/fortls language server is offline.")
                .arg(action.title));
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

  if (m_editorViewport && m_editorViewport->has_independent_selections()) {
    m_editorViewport->set_suppress_delta_shift(false);
    m_editorViewport->pull_local_selections_from_engine();
    m_editorViewport->viewport()->update();
  } else {
    setCursorByteOffset(finalCursorOffset);
  }
}

}  // namespace gridlock::ui
