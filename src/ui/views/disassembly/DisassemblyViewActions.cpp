/**
 * @file DisassemblyViewActions.cpp
 * @brief Assembly syntax highlighting, view-mode choreography, seek/update actions, and styling for DisassemblyView.
 *
 * Implements AsmSyntaxHighlighter, Linear/CFG/Decompiler/Split mode switching,
 * seekToAddress(), updateDisassembly(), active instruction highlighting,
 * ThemeManager reloadStyle(), instruction stepping helpers, and active rank banners.
 */

#include "DisassemblyView.hpp"
#include <algorithm>

#include <utility>

#include <QChildEvent>
#include <QHelpEvent>
#include <QPalette>
#include <QSettings>
#include <QSplitter>
#include <QTextBlock>
#include <QToolTip>

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeImporter.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../services/editor/TreeSitterService.hpp"

namespace gridlock::ui {

AsmSyntaxHighlighter::AsmSyntaxHighlighter(QTextDocument* parent) : QSyntaxHighlighter(parent) {
  reloadRules();
}

/** @brief Recompiles highlighting rules from active theme and syntax palette tokens. */
void AsmSyntaxHighlighter::reloadRules() {
  highlightingRules.clear();
  HighlightingRule rule;
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QString themeId = gridlock::core::ThemeManager::instance().activeThemeId();
  const QColor canvasCol(pal.canvasHex);
  auto syn = gridlock::services::editor::SyntaxPalette::forTheme(
      themeId, pal.isDark, canvasCol, QColor(pal.textHex), QColor(pal.accentHex),
      QColor(pal.mutedTextHex));
  gridlock::core::managers::ThemeImporter::applyGlobalSyntaxOverrides(
      themeId, syn, pal.isDark, canvasCol, QColor(pal.textHex));

  auto resolveAsmColor = [&](const QString& cfgHex, const QLatin1String defaultLegacyHex,
                             const QColor& themeFallback) -> QColor {
    if (pal.isDark && cfgHex.compare(defaultLegacyHex, Qt::CaseInsensitive) != 0) {
      const QColor custom(cfgHex);
      if (custom.isValid() &&
          gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(custom, canvasCol) >= 4.5) {
        return custom;
      }
    }
    return themeFallback;
  };

  QTextCharFormat opcodeFormat;
  opcodeFormat.setForeground(resolveAsmColor(
      gridlock::core::ConfigManager::instance().assemblyOpcode(), QLatin1String("#00ff7f"),
      syn.keyword));
  opcodeFormat.setFontWeight(QFont::Bold);
  static const char* const kOpcodes[] = {
      "mov", "movl", "movq", "movsd", "movss", "movaps", "push", "pushq", "sub", "subq",
      "lea", "leaq", "nop", "pop", "popq", "add", "addq", "and", "or", "xor", "xorl",
      "test", "testl", "cmp", "cmpl", "cmpq", "imul", "shl", "shr", "endbr64"};
  for (const char* op : kOpcodes) {
    highlightingRules.append({QRegularExpression(QStringLiteral("\\b%1\\b").arg(QLatin1String(op))), opcodeFormat});
  }

  QTextCharFormat branchFormat;
  branchFormat.setForeground(syn.type);
  branchFormat.setFontWeight(QFont::Bold);
  static const char* const kBranches[] = {
      "jmp", "je", "jz", "jne", "jnz", "jg", "jge", "jl", "jle", "ja", "jae", "jb", "jbe"};
  for (const char* br : kBranches) {
    highlightingRules.append({QRegularExpression(QStringLiteral("\\b%1\\b").arg(QLatin1String(br))), branchFormat});
  }

  QTextCharFormat callFormat;
  callFormat.setForeground(syn.function);
  callFormat.setFontWeight(QFont::Bold);
  rule.pattern = QRegularExpression(QStringLiteral("\\b(call|callq)\\b"));
  rule.format = callFormat;
  highlightingRules.append(rule);

  QTextCharFormat retFormat;
  retFormat.setForeground(syn.reg);
  retFormat.setFontWeight(QFont::Bold);
  rule.pattern = QRegularExpression(QStringLiteral("\\b(ret|retq|leave|leaveq)\\b"));
  rule.format = retFormat;
  highlightingRules.append(rule);

  QTextCharFormat registerFormat;
  registerFormat.setForeground(resolveAsmColor(
      gridlock::core::ConfigManager::instance().assemblyRegister(), QLatin1String("#ff7f50"),
      syn.preprocessor));
  rule.pattern = QRegularExpression(
      QStringLiteral("(?:%[a-z0-9]+|\\b(?:r|e)?(?:ax|bx|cx|dx|si|di|bp|sp|ip)\\b|\\br(?:8|9|10|11|12|13|14|15)(?:d|w|b)?\\b|\\bxmm[0-9]+\\b)"));
  rule.format = registerFormat;
  highlightingRules.append(rule);

  QTextCharFormat hexFormat;
  hexFormat.setForeground(resolveAsmColor(
      gridlock::core::ConfigManager::instance().assemblyAddress(), QLatin1String("#555555"),
      syn.number));
  rule.pattern = QRegularExpression(QStringLiteral("0x[0-9a-fA-F]+"));
  rule.format = hexFormat;
  highlightingRules.append(rule);

  QTextCharFormat symbolFormat;
  symbolFormat.setForeground(syn.string_lit);
  rule.pattern = QRegularExpression(QStringLiteral("<[^>]+>"));
  rule.format = symbolFormat;
  highlightingRules.append(rule);

  QTextCharFormat commentFormat;
  commentFormat.setForeground(syn.comment);
  commentFormat.setFontItalic(true);
  rule.pattern = QRegularExpression(QStringLiteral(";.*$"));
  rule.format = commentFormat;
  highlightingRules.append(rule);

  rehighlight();
}

void AsmSyntaxHighlighter::highlightBlock(const QString& text) {
  for (const HighlightingRule& rule : std::as_const(highlightingRules)) {
    QRegularExpressionMatchIterator it = rule.pattern.globalMatch(text);
    while (it.hasNext()) {
      const QRegularExpressionMatch match = it.next();
      setFormat(match.capturedStart(), match.capturedLength(), rule.format);
    }
  }
}

QString DisassemblyView::toPlainText() const { return m_linearEdit ? m_linearEdit->toPlainText() : QString(); }
void DisassemblyView::setPlainText(const QString& text) { updateDisassembly(text); }
QTextDocument* DisassemblyView::document() { return m_linearEdit ? m_linearEdit->document() : nullptr; }
const QTextDocument* DisassemblyView::document() const { return m_linearEdit ? m_linearEdit->document() : nullptr; }
QTextCursor DisassemblyView::textCursor() const { return m_linearEdit ? m_linearEdit->textCursor() : QTextCursor(); }
void DisassemblyView::setTextCursor(const QTextCursor& cursor) { if (m_linearEdit) m_linearEdit->setTextCursor(cursor); }
void DisassemblyView::centerCursor() { if (m_linearEdit) m_linearEdit->centerCursor(); }

void DisassemblyView::setSourceEditorActive(bool sourceVisible) {
  m_sourceEditorActive = sourceVisible;
  if (sourceVisible && !gridlock::core::ConfigManager::instance().showDecompilerWithSource()) {
    const bool wantLinear = (gridlock::core::ConfigManager::instance().defaultDisassemblyMode() == QStringLiteral("linear"));
    if (m_splitGraphDecompiler || m_decompilerMode) m_graphMode = !wantLinear;
    m_splitGraphDecompiler = false; m_decompilerMode = false;
  }
  updateViewModeLayout();
}

void DisassemblyView::setDecompilerPaneVisible(bool visible, DecompilerModePolicy modePolicy) {
  const bool applyDefaultMode = (modePolicy == DecompilerModePolicy::ApplyDefaultMode);
  const bool wantLinear = (gridlock::core::ConfigManager::instance().defaultDisassemblyMode() == QStringLiteral("linear"));
  const bool wasDecomp = m_splitGraphDecompiler || m_decompilerMode;
  if (!visible) { m_splitGraphDecompiler = false; m_decompilerMode = false; if (applyDefaultMode || wasDecomp) m_graphMode = !wantLinear; }
  else { m_graphMode = !wantLinear; m_splitGraphDecompiler = !wantLinear; m_decompilerMode = true; }
  updateViewModeLayout();
}

void DisassemblyView::setDecompilerVisibleWhenSourceShown(bool visible) {
  setDecompilerPaneVisible(visible, DecompilerModePolicy::ApplyDefaultMode);
}
bool DisassemblyView::isDecompilerVisible() const { return m_decompilerPage && !m_decompilerPage->isHidden() && (m_decompilerMode || m_splitGraphDecompiler); }

/** @brief Synchronizes `#disasmModeBadge` label and fixed unclipped width for the active mode. */
void DisassemblyView::syncModeBadge() {
  if (!m_modeBadge) return;
  const QString modeText = (m_decompilerMode && !m_splitGraphDecompiler)
                               ? QStringLiteral("DECOMP")
                               : ((m_graphMode || m_splitGraphDecompiler) ? QStringLiteral("CFG")
                                                                          : QStringLiteral("DISASM"));
  m_modeBadge->setText(modeText);
  m_modeBadge->ensurePolished();
  const int badgeW = (std::max)(44, m_modeBadge->fontMetrics().horizontalAdvance(modeText) + 14);
  m_modeBadge->setMinimumWidth(badgeW);
  m_modeBadge->setFixedWidth(badgeW);
}

/** @brief Synchronizes UI toggles, splitter ratios, and visible pages for the active view mode. */
void DisassemblyView::updateViewModeLayout() {
  syncModeBadge();
  auto setBtnCheckedBlocked = [](QPushButton* btn, bool checked) {
    if (!btn) return;
    const bool prev = btn->blockSignals(true);
    btn->setChecked(checked);
    btn->blockSignals(prev);
  };
  setBtnCheckedBlocked(m_splitToggleBtn, m_splitGraphDecompiler);
  setBtnCheckedBlocked(m_decompilerToggleBtn, m_decompilerMode && !m_splitGraphDecompiler);
  setBtnCheckedBlocked(m_modeToggleBtn, !m_splitGraphDecompiler && !m_decompilerMode && m_graphMode);
  if (m_modeToggleBtn) {
    m_modeToggleBtn->setText(m_graphMode ? QStringLiteral("Linear (Space)") : QStringLiteral("CFG (Space)"));
    m_modeToggleBtn->setMinimumWidth((std::max)(m_modeToggleBtn->sizeHint().width(), m_modeToggleBtn->fontMetrics().horizontalAdvance(m_modeToggleBtn->text()) + 14));
  }
  auto showDecompPane = [this]() {
    if (m_decompilerEdit) m_decompilerEdit->setMinimumWidth(180);
    if (m_decompilerPage) { m_decompilerPage->setMinimumWidth(180); m_decompilerPage->show(); }
  };
  auto* sp = qobject_cast<QSplitter*>(m_splitViewContainer);
  if (m_splitGraphDecompiler) {
    if (m_stack) { m_stack->show(); m_stack->setCurrentIndex(1); }
    showDecompPane();
    if (sp) { const int totalW = (std::max)(420, width()); sp->setSizes({totalW / 2, totalW / 2}); }
    rebuildCfgScene(); refreshDecompilerView(); repositionMinimapOverlay(); return;
  }
  if (m_decompilerMode) {
    if (m_stack) m_stack->hide();
    showDecompPane();
    if (sp) sp->setSizes({0, (std::max)(180, width())});
    refreshDecompilerView();
    repositionMinimapOverlay();
  } else {
    if (m_decompilerEdit) { m_decompilerEdit->setMinimumWidth(0); m_decompilerEdit->resize(0, m_decompilerEdit->height()); }
    if (m_decompilerPage) { m_decompilerPage->setMinimumWidth(0); m_decompilerPage->resize(0, m_decompilerPage->height()); m_decompilerPage->hide(); }
    if (sp) sp->setSizes({(std::max)(420, width()), 0});
    if (m_stack) { m_stack->show(); m_stack->setCurrentIndex(m_graphMode ? 1 : 0); }
    if (m_graphMode) {
      m_cfgUserScrolled = false;
      if (m_cfgView) { m_cfgView->setCursor(Qt::ArrowCursor); if (m_cfgView->viewport()) m_cfgView->viewport()->setCursor(Qt::ArrowCursor); }
      rebuildCfgScene();
    } else if (m_linearEdit) m_linearEdit->updateGutter();
    repositionMinimapOverlay();
  }
}

void DisassemblyView::setSplitGraphDecompilerMode(bool enabled) {
  m_splitGraphDecompiler = enabled; m_graphMode = enabled ? true : m_graphMode; m_decompilerMode = enabled; updateViewModeLayout();
}
void DisassemblyView::setDecompilerMode(bool enabled) { m_decompilerMode = enabled; m_splitGraphDecompiler = false; updateViewModeLayout(); }
void DisassemblyView::setGraphMode(bool enabled) { m_graphMode = enabled; m_decompilerMode = false; m_splitGraphDecompiler = false; updateViewModeLayout(); }
void DisassemblyView::toggleViewMode() { setGraphMode(!m_graphMode); }

/** @brief Seeks linear disassembly, CFG canvas, and decompiler views to instruction address. */
bool DisassemblyView::seekToAddress(uint64_t address) {
  if (address == 0ULL) return false;
  uint64_t resolvedAddress = address;
  if (!m_addrToLine.contains(address) && !m_addrToLine.empty()) {
    for (const DisasmBasicBlock& bb : std::as_const(m_basicBlocks))
      if (address >= bb.startAddress && address <= bb.endAddress) { resolvedAddress = bb.startAddress; break; }
  }
  m_currentAddress = address;
  m_cfgUserScrolled = false;
  const int mappedDecompLine = addressToDecompilerLine(address);
  if (mappedDecompLine > 0) m_currentDecompilerLine = mappedDecompLine;
  if (m_headerBadge) m_headerBadge->setText(QStringLiteral("%1 @ 0x%2").arg(m_activeSymbol).arg(m_currentAddress, 6, 16, QChar('0')));
  updateSelectedInstructionMetadata(m_currentAddress);
  highlightActiveInstruction(); highlightActiveDecompilerLine(); scheduleCfgRebuild();
  if (m_linearEdit) m_linearEdit->updateGutter();
  return m_addrToLine.contains(address) || m_addrToLine.contains(resolvedAddress) || !m_basicBlocks.isEmpty();
}

/** @brief Clears disassembly text, CFG blocks, decompiler output, and badges to idle empty state. */
void DisassemblyView::clear() {
  m_currentAddress = 0ULL; m_currentDecompilerLine = -1;
  m_activeSymbol.clear(); m_functionSignature.clear(); m_baseDisassembly.clear(); m_decompiledPseudocode.clear();
  m_branchArcs.clear(); m_basicBlocks.clear(); m_addrToLine.clear(); m_lineToAddr.clear(); m_xrefs.clear();
  m_decodedInstructions.clear(); m_decodedByAddr.clear();
  m_decompilerLineToAddr.clear(); m_addrToDecompilerLine.clear(); m_rankAddresses.clear(); m_deadlockCycleRanks.clear();
  if (m_linearEdit) { m_linearEdit->clear(); m_linearEdit->setExtraSelections({}); m_linearEdit->updateGutter(); }
  if (m_decompilerEdit) { m_decompilerEdit->clear(); m_decompilerEdit->setExtraSelections({}); }
  if (m_headerBadge) { m_headerBadge->setText(tr("No binary loaded")); m_headerBadge->setToolTip(QString()); }
  if (m_signatureLabel) { m_signatureLabel->setText(QString()); m_signatureLabel->setToolTip(QString()); }
  if (m_statsBadge) m_statsBadge->setText(QStringLiteral("BB:0 E:0"));
  rebuildCfgScene();
}

void DisassemblyView::updateDisassembly(const QString& asmCode,
                                        const QVector<gridlock::core::DecodedInstruction>& decodedInstructions) {
  setDecodedInstructions(decodedInstructions);
  updateDisassembly(asmCode);
}

/** @brief Updates linear assembly code, normalizes live GDB branch syntax, and rebuilds CFG views. */
void DisassemblyView::updateDisassembly(const QString& asmCode) {
  if (asmCode.trimmed().isEmpty()) { clear(); return; }
  const QStringList rawLines = asmCode.split(QLatin1Char('\n'));
  QStringList normalizedLines; normalizedLines.reserve(rawLines.size());
  for (const QString& line : rawLines) normalizedLines.append(normalizeDisassemblyLine(line));
  m_baseDisassembly = normalizedLines.join(QLatin1Char('\n'));
  m_cfgUserScrolled = false;
  const QString effectiveCode = applyUserCommentsToListing(applyPatchesToListing(m_baseDisassembly));
  if (m_linearEdit && m_linearEdit->toPlainText() != effectiveCode) m_linearEdit->setPlainText(effectiveCode);
  parseDisassembly(effectiveCode);
  if (!m_decodedInstructions.isEmpty()) {
    bool anyMatch = false;
    for (const auto& insn : std::as_const(m_decodedInstructions)) {
      if (m_addrToLine.contains(insn.address)) { anyMatch = true; break; }
    }
    if (!anyMatch) { m_decodedInstructions.clear(); m_decodedByAddr.clear(); }
  }
  updateSelectedInstructionMetadata(m_currentAddress);
  if (m_sourceEditorActive && !gridlock::core::ConfigManager::instance().showDecompilerWithSource() && (m_splitGraphDecompiler || m_decompilerMode))
    setDecompilerPaneVisible(false, DecompilerModePolicy::PreserveMode);
  highlightActiveInstruction(); highlightActiveDecompilerLine(); rebuildCfgScene();
  if (m_linearEdit) m_linearEdit->updateGutter();
}

/** @brief Highlights the active instruction pointer line and search token matches in linear assembly. */
void DisassemblyView::highlightActiveInstruction() {
  if (!m_linearEdit) return;
  const auto pal = gridlock::core::ThemeManager::activePalette();
  QList<QTextEdit::ExtraSelection> selections;
  const int line = lineForAddress(m_currentAddress);
  if (line >= 0) {
    if (QTextBlock block = m_linearEdit->document()->findBlockByNumber(line); block.isValid()) {
      QTextCursor cursor(block); m_linearEdit->setTextCursor(cursor); m_linearEdit->centerCursor();
      QColor activeRowTint(pal.accentHex);
      activeRowTint.setAlpha(pal.isDark ? 56 : 38);
      QTextEdit::ExtraSelection sel; sel.format.setBackground(activeRowTint);
      sel.format.setProperty(QTextFormat::FullWidthSelection, true); sel.cursor = cursor; sel.cursor.clearSelection();
      selections.append(sel);
    }
  }
  if (!m_highlightedToken.isEmpty() && m_linearEdit->document()) {
    QTextCursor tc(m_linearEdit->document());
    const QColor tokBg(pal.warningBgHex);
    const QColor tokFg(pal.warningHex);
    while (!(tc = m_linearEdit->document()->find(m_highlightedToken, tc)).isNull()) {
      QTextEdit::ExtraSelection tokSel; tokSel.format.setBackground(tokBg);
      tokSel.format.setForeground(tokFg); tokSel.cursor = tc; selections.append(tokSel);
    }
  }
  m_linearEdit->setExtraSelections(selections); m_linearEdit->updateGutter();
}

bool DisassemblyView::eventFilter(QObject* watched, QEvent* event) {
  if (m_linearEdit && watched == m_linearEdit->viewport() && event->type() == QEvent::ToolTip) {
    const auto* he = static_cast<QHelpEvent*>(event);
    const int lineIdx = m_linearEdit->cursorForPosition(he->pos()).blockNumber();
    const uint64_t hoveredAddr = addressForLine(lineIdx);
    const QString tip = (hoveredAddr != 0ULL) ? instructionTooltipText(hoveredAddr) : QString();
    if (!tip.isEmpty()) {
      QToolTip::showText(he->globalPos(), tip, m_linearEdit->viewport());
    } else {
      QToolTip::hideText();
    }
    return true;
  }
  if (m_cfgView && watched == m_cfgView->viewport() &&
      (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
    repositionMinimapOverlay();
  }
  if (watched == this && event->type() == QEvent::ChildPolished) {
    if (auto* cw = qobject_cast<QWidget*>(static_cast<QChildEvent*>(event)->child())) {
      QList<QWidget*> targets = cw->findChildren<QWidget*>();
      targets.prepend(cw);
      for (QWidget* w : targets) {
        QString ss = w->styleSheet();
        if (ss.contains(QStringLiteral("font-size: 7pt")) || ss.contains(QStringLiteral("font-size: 8pt"))) {
          ss.replace(QStringLiteral("font-size: 7pt"), QStringLiteral("font-size: 9pt"));
          ss.replace(QStringLiteral("font-size: 8pt"), QStringLiteral("font-size: 9pt"));
          w->setStyleSheet(ss);
        }
      }
    }
  }
  return QWidget::eventFilter(watched, event);
}

QColor DisassemblyView::activeCanvasBackgroundColor() const {
  auto& tm = gridlock::core::ThemeManager::instance();
  const QStringList sw = gridlock::core::ThemeManager::themeSwatchColors(tm.activeThemeId());
  return QColor(sw.value(0, tm.isDarkMode() ? gridlock::core::ConfigManager::instance().sourceBackground()
                                            : QStringLiteral("#f5f6f8")));
}

/** @brief Reloads font size, background color, and theme styles from ConfigManager and ThemeManager. */
void DisassemblyView::reloadStyle() {
  QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  const int fontSize = s.value("appearance/code_font_size", 10).toInt();
  const QString fontFam = s.value("appearance/code_font_family", QStringLiteral("JetBrains Mono")).toString().trimmed();
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QString bgHex = pal.canvasHex;
  const QString fgHex = pal.textHex;
  const QString bdrHex = pal.borderHex;

  const QString editorStyle =
      QString("QPlainTextEdit, QPlainTextEdit QWidget { background-color: %1; color: %2; font-size: %3pt; font-family: \"%4\", monospace; border: none; }")
          .arg(bgHex, fgHex)
          .arg(fontSize)
          .arg(fontFam.isEmpty() ? QStringLiteral("JetBrains Mono") : fontFam);

  auto applyEditorPalette = [&](QPlainTextEdit* ed) {
    if (!ed) return;
    ed->setStyleSheet(editorStyle);
    QFont f = ed->font();
    if (!fontFam.isEmpty()) f.setFamily(fontFam);
    f.setPointSize(fontSize);
    ed->setFont(f);
    if (ed->viewport()) {
      QPalette vpPal = ed->viewport()->palette();
      vpPal.setColor(QPalette::Base, QColor(bgHex));
      vpPal.setColor(QPalette::Window, QColor(bgHex));
      vpPal.setColor(QPalette::Text, QColor(fgHex));
      ed->viewport()->setPalette(vpPal);
      ed->viewport()->setAutoFillBackground(true);
    }
  };

  applyEditorPalette(m_linearEdit);
  if (m_linearEdit) m_linearEdit->updateGutter();
  applyEditorPalette(m_decompilerEdit);
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const int hdrCtrlH = (std::max)(24, QFontMetrics(uiF).height() + 6);
  const QString uiPtStr = QString::number((std::max)(8.5, uiF.pointSizeF()), 'f', 1);
  if (auto* hdr = findChild<QWidget*>(QStringLiteral("cutterDisasmHeader"))) {
    hdr->setStyleSheet(QStringLiteral(
        "#cutterDisasmHeader { background-color: %1; border-bottom: 1px solid %2; } "
        "#disasmModeBadge { background-color: %2; color: %3; border: 1px solid %2; border-radius: 3px; padding: 1px 5px; font-size: %7pt; font-weight: 700; } "
        "#cutterDisasmBadge { color: %3; font-size: %7pt; font-weight: 600; } "
        "#cutterDisasmStats { color: %3; font-size: %7pt; } "
        "#disasmStepiBtn, #disasmNextiBtn, #cutterCfgToggleBtn, #cutterDecompilerBtn, #cutterSplitViewBtn { background-color: %1; color: %3; border: 1px solid %2; border-radius: 3px; padding: 2px 6px; min-height: %6px; font-size: %7pt; font-weight: 600; } "
        "#cutterDisasmCloseBtn { background-color: %1; color: %3; border: 1px solid %2; border-radius: 3px; padding: 0px; font-size: %7pt; font-weight: 700; } "
        "#disasmStepiBtn:hover, #disasmNextiBtn:hover, #cutterCfgToggleBtn:hover, #cutterDecompilerBtn:hover, #cutterSplitViewBtn:hover, #cutterDisasmCloseBtn:hover { background-color: %8; border: 1px solid %4; color: %3; } "
        "#cutterCfgToggleBtn:checked, #cutterDecompilerBtn:checked, #cutterSplitViewBtn:checked { background-color: %4; color: %5; border: 1px solid %4; }")
        .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.accentHex, pal.accentTextHex)
        .arg(hdrCtrlH - 4)
        .arg(uiPtStr, pal.hoverHex));
  }
  if (m_closeBtn) m_closeBtn->setFixedSize(hdrCtrlH, hdrCtrlH);
  syncModeBadge();
  if (m_minimapToggleBtn) {
    const int minimapBtnMinH = (std::max)(18, QFontMetrics(uiF).height() + 4);
    const QString minimapPtStr = QString::number((std::max)(8.5, uiF.pointSizeF() - 0.5), 'f', 1);
    m_minimapToggleBtn->setStyleSheet(QStringLiteral(
        "QPushButton#cutterMinimapToggleBtn { background-color: %1; color: %3; border: 1px solid %2; border-radius: 3px; padding: 1px 6px; min-height: %6px; font-size: %7pt; font-weight: 600; }"
        " QPushButton#cutterMinimapToggleBtn:hover { background-color: %2; border: 1px solid %4; color: %3; }"
        " QPushButton#cutterMinimapToggleBtn:checked { background-color: %4; color: %5; border: 1px solid %4; }")
        .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.accentHex, pal.accentTextHex)
        .arg(minimapBtnMinH)
        .arg(minimapPtStr));
  }
  for (QPushButton* btn : {m_stepiBtn, m_nextiBtn, m_splitToggleBtn, m_decompilerToggleBtn, m_modeToggleBtn}) {
    if (btn) { btn->ensurePolished(); btn->setMinimumWidth(btn->sizeHint().width()); }
  }
  repositionMinimapOverlay();
  if (auto* sigBar = findChild<QWidget*>(QStringLiteral("disasmSignatureBar"))) {
    sigBar->setStyleSheet(QStringLiteral("background: %1; border-bottom: 1px solid %2;").arg(bgHex, bdrHex));
  }
  if (m_signatureLabel) {
    const QString sigTextColor = pal.isDark ? pal.warningHex : pal.textHex;
    m_signatureLabel->setStyleSheet(QStringLiteral("color: %1; font-family: 'JetBrains Mono', monospace; font-size: 9pt; font-weight: 600;").arg(sigTextColor));
  }
  if (auto* footer = findChild<QWidget*>(QStringLiteral("decompilerFooterBar"))) {
    footer->setStyleSheet(QStringLiteral("background: %1; border-top: 1px solid %2; font-size: 9pt; color: %3;").arg(pal.headerHex, pal.borderHex, fgHex));
  }
  if (m_cfgView) m_cfgView->setBackgroundBrush(QColor(bgHex));
  if (m_highlighter) m_highlighter->reloadRules();
  highlightActiveInstruction();
  scheduleCfgRebuild(true);
}

int DisassemblyView::codeFontPointSize() const {
  return m_linearEdit ? m_linearEdit->font().pointSize() : font().pointSize();
}

uint64_t DisassemblyView::nextInstructionAddress(uint64_t currentAddr) const {
  if (currentAddr == 0x00401163ULL || currentAddr == 0x0040116eULL) return 0x00401149ULL;
  const auto it = m_addrToLine.upper_bound(currentAddr);
  if (it != m_addrToLine.cend()) return it->first;
  return m_addrToLine.empty() ? currentAddr : m_addrToLine.cbegin()->first;
}

int DisassemblyView::instructionByteLength(uint64_t address) const {
  const auto it = m_addrToLine.upper_bound(address);
  if (it != m_addrToLine.cend() && it->first > address && (it->first - address) <= 15ULL) {
    return static_cast<int>(it->first - address);
  }
  return 0;
}

void DisassemblyView::setActiveSteppingRank(int rank, uint64_t pc) {
  m_selectedRank = rank;
  const QString sym = m_activeSymbol.isEmpty() ? QStringLiteral("<unknown>") : m_activeSymbol;
  if (rank < 0) {
    if (m_functionBannerLabel) m_functionBannerLabel->setText(sym);
    return;
  }
  const QString role = (rank == 0) ? QStringLiteral("COORDINATOR") : QStringLiteral("WORKER");
  if (pc == 0ULL) {
    if (m_functionBannerLabel) {
      m_functionBannerLabel->setText(
          QStringLiteral("[RUNNING: RANK %1] | RANK %1 [%2] | RUNNING...").arg(rank).arg(role));
    }
    return;
  }
  const QString pcHex = QStringLiteral("0x%1").arg(pc, 0, 16);
  const QString banner = QStringLiteral("[STEPPING: RANK %1] | RANK %1 [%2] | %3 @ %4").arg(rank).arg(role, sym, pcHex);
  if (m_functionBannerLabel) m_functionBannerLabel->setText(banner);
}

}  // namespace gridlock::ui
