/**
 * @file DisassemblyAnalysis.cpp
 * @brief Control flow graph QGraphicsScene rendering, minimap geometry, and Xrefs for DisassemblyView.
 *
 * Delegates stateless line normalization and basic-block CFG partitioning to
 * `DisassemblyCfgBuilder.{hpp,cpp}` while managing `DisassemblyView` annotations,
 * rank occupancy queries, and the orthogonal 2D interactive CFG scene renderer.
 */

#include "DisassemblyView.hpp"
#include "DisassemblyCfgBuilder.hpp"
#include "../../dialogs/debugger/XrefInspectorDialog.hpp"
#include "../../../core/managers/ThemeImporter.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../services/editor/TreeSitterService.hpp"

#include <algorithm>
#include <cmath>

#include <QFontMetrics>
#include <QGraphicsPathItem>
#include <QGraphicsRectItem>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsView>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSet>

namespace gridlock::ui {

/**
 * @brief Returns all unique caller addresses targeting @p targetAddr via branch/call arcs.
 * @param targetAddr 64-bit destination instruction pointer address.
 * @return List of unique originating instruction addresses.
 */
QVector<uint64_t> DisassemblyView::xrefsToAddress(uint64_t targetAddr) const {
  QVector<uint64_t> callers;
  for (const auto &arc : m_branchArcs) {
    if (arc.toAddr == targetAddr && !callers.contains(arc.fromAddr)) {
      callers.append(arc.fromAddr);
    }
  }
  return callers;
}

/**
 * @brief Sets a user comment for the instruction at @p address.
 * @param address 64-bit instruction pointer address.
 * @param comment User comment text, or empty string to delete existing comment.
 */
void DisassemblyView::setAddressComment(uint64_t address,
                                        const QString &comment) {
  const QString trimmed = comment.trimmed();
  if (trimmed.isEmpty()) {
    m_userComments.remove(address);
  } else {
    m_userComments.insert(address, trimmed);
  }
  if (!m_baseDisassembly.isEmpty()) {
    updateDisassembly(m_baseDisassembly);
  }
}

/**
 * @brief Retrieves the user comment associated with an instruction address.
 * @param address 64-bit instruction pointer address.
 * @return Comment string, or empty if no annotation exists.
 */
QString DisassemblyView::addressComment(uint64_t address) const {
  return m_userComments.value(address, QString());
}

/**
 * @brief Splices user comments into the raw disassembly text as trailing line annotations.
 * @param rawCode Original disassembly text lines.
 * @return Annotated disassembly text with appended `; comment` suffixes.
 */
QString DisassemblyView::applyUserCommentsToListing(
    const QString &rawCode) const {
  if (m_userComments.isEmpty()) {
    return rawCode;
  }
  static const QRegularExpression lineAddrRe(
      QStringLiteral("^\\s*(?:=>\\s*)?(0x[0-9a-fA-F]+)"));
  QStringList lines = rawCode.split('\n');
  for (QString &line : lines) {
    QRegularExpressionMatch match = lineAddrRe.match(line);
    if (!match.hasMatch()) {
      continue;
    }
    bool ok = false;
    const uint64_t addr = match.captured(1).toULongLong(&ok, 16);
    if (ok && m_userComments.contains(addr)) {
      const QString userNote = m_userComments.value(addr);
      const int semiIdx = line.indexOf(';');
      if (semiIdx >= 0) {
        line = line.left(semiIdx).trimmed() + QStringLiteral("  ; ") + userNote;
      } else {
        line = line + QStringLiteral("  ; ") + userNote;
      }
    }
  }
  return lines.join('\n');
}

QString DisassemblyView::normalizeDisassemblyLine(const QString &rawLine) {
  return normalizeDisassemblyLineText(rawLine);
}

bool DisassemblyView::splitDisassemblyLine(const QString &line, uint64_t *outAddr, QString *outSymbol,
                                           QString *outMnemonic, QString *outOperands) {
  return splitDisassemblyLineText(line, outAddr, outSymbol, outMnemonic, outOperands);
}

QString DisassemblyView::formatCfgDisplayLine(const QString &rawLine) {
  return formatCfgBlockDisplayLine(rawLine);
}

/**
 * @brief Parses raw disassembly text via `buildDisassemblyCfg` and updates CFG/decompiler badges.
 * @param asmCode Raw linear assembly code text.
 */
void DisassemblyView::parseDisassembly(const QString &asmCode) {
  DisassemblyCfgBuildResult parsed;
  bool useStructured = false;
  if (!m_decodedInstructions.isEmpty()) {
    const QStringList lines = asmCode.split(QLatin1Char('\n'));
    uint64_t firstAddr = 0ULL;
    for (const QString& l : lines) {
      if (splitDisassemblyLineText(l, &firstAddr, nullptr, nullptr, nullptr)) break;
    }
    if (firstAddr != 0ULL && m_decodedByAddr.contains(firstAddr)) {
      parsed = buildDisassemblyCfg(m_decodedInstructions, m_activeSymbol, lines);
      useStructured = parsed.hasInstructions;
    }
  }
  if (!useStructured) {
    parsed = buildDisassemblyCfg(asmCode, m_activeSymbol);
  }
  m_branchArcs = std::move(parsed.branchArcs);
  m_basicBlocks = std::move(parsed.basicBlocks);
  m_addrToLine = std::move(parsed.addrToLine);
  m_lineToAddr = std::move(parsed.lineToAddr);
  m_xrefs = std::move(parsed.xrefs);

  if (!parsed.hasInstructions) {
    m_activeSymbol.clear();
    m_functionSignature.clear();
    m_decompiledPseudocode.clear();
    refreshDecompilerView();
    if (m_headerBadge) {
      m_headerBadge->setText(QObject::tr("No binary loaded"));
      m_headerBadge->setToolTip(QString());
    }
    if (m_signatureLabel) {
      m_signatureLabel->setText(QString());
      m_signatureLabel->setToolTip(QString());
    }
    if (m_statsBadge) m_statsBadge->setText(QStringLiteral("BB:0 E:0"));
    return;
  }

  m_activeSymbol = parsed.activeSymbol;
  m_functionSignature = parsed.functionSignature;
  if (!m_addrToLine.contains(m_currentAddress)) {
    m_currentAddress = parsed.entryAddress;
  }

  if (m_signatureLabel) {
    m_signatureLabel->setText(elideMiddleDisasmText(m_functionSignature, 92));
    m_signatureLabel->setToolTip(m_functionSignature);
  }
  refreshDecompilerView();
  if (m_headerBadge) {
    m_headerBadge->setText(QStringLiteral("%1 @ 0x%2")
                               .arg(elideMiddleDisasmText(m_activeSymbol, 44))
                               .arg(m_currentAddress, 6, 16, QChar('0')));
    m_headerBadge->setToolTip(QObject::tr("%1 @ 0x%2")
                                  .arg(m_activeSymbol)
                                  .arg(m_currentAddress, 6, 16, QChar('0')));
  }
  if (m_statsBadge) {
    m_statsBadge->setText(
        QStringLiteral("BB:%1 E:%2").arg(m_basicBlocks.size()).arg(m_branchArcs.size()));
  }
}

void DisassemblyView::setRankAddresses(const QHash<int, uint64_t> &rankPcs) {
  if (m_rankAddresses == rankPcs) return;
  m_rankAddresses = rankPcs;
  highlightActiveInstruction();
  if (m_graphMode) scheduleCfgRebuild();
  if (m_cfgView && m_cfgView->viewport()) m_cfgView->viewport()->update();
}

void DisassemblyView::setDeadlockCycleRanks(const QVector<int> &cycleRanks) {
  if (m_deadlockCycleRanks == cycleRanks) return;
  m_deadlockCycleRanks = cycleRanks;
  if (m_graphMode) scheduleCfgRebuild(true);
}

QVector<int> DisassemblyView::ranksAtBlock(uint64_t blockStartAddr) const {
  QVector<int> result;
  for (const auto &block : m_basicBlocks) {
    if (block.startAddress == blockStartAddr ||
        (blockStartAddr >= block.startAddress && blockStartAddr <= block.endAddress)) {
      for (auto it = m_rankAddresses.cbegin(); it != m_rankAddresses.cend(); ++it) {
        if (it.value() >= block.startAddress && it.value() <= block.endAddress) result.append(it.key());
      }
      std::sort(result.begin(), result.end());
      break;
    }
  }
  return result;
}

void DisassemblyView::setSelectedRank(int rankId) {
  if (m_selectedRank == rankId) return;
  m_selectedRank = rankId;
  if (m_graphMode) scheduleCfgRebuild(true);
  if (m_cfgView && m_cfgView->viewport()) m_cfgView->viewport()->update();
}

void DisassemblyView::setGraphMinimapVisible(bool visible) {
  m_graphMinimapVisible = visible;
  if (m_minimapToggleBtn && m_minimapToggleBtn->isChecked() != visible) {
    QSignalBlocker sb(m_minimapToggleBtn);
    m_minimapToggleBtn->setChecked(visible);
  }
  repositionMinimapOverlay();
  if (m_cfgView && m_cfgView->viewport()) m_cfgView->viewport()->update();
}

void DisassemblyView::repositionMinimapOverlay() {
  if (!m_minimapToggleBtn) return;
  const bool cfgActive = m_splitGraphDecompiler || (m_graphMode && !m_decompilerMode);
  m_minimapToggleBtn->setVisible(cfgActive);
  if (!cfgActive || !m_cfgView || !m_cfgView->viewport()) return;
  const QRect vp = m_cfgView->viewport()->rect();
  m_minimapToggleBtn->ensurePolished();
  const int btnW = (std::max)(56, m_minimapToggleBtn->fontMetrics().horizontalAdvance(m_minimapToggleBtn->text()) + 16);
  constexpr int btnH = 20;
  const int x = (std::max)(vp.left() + 8, vp.right() - btnW - 8);
  const int y = vp.top() + 8;
  m_minimapToggleBtn->setGeometry(x, y, btnW, btnH);
  m_minimapToggleBtn->raise();
}

QRect DisassemblyView::minimapRect() const {
  if (!m_graphMinimapVisible) return QRect();
  constexpr int mmW = 128, mmH = 92;
  if (m_cfgView && m_cfgView->viewport() &&
      m_cfgView->viewport()->width() >= mmW + 16 &&
      m_cfgView->viewport()->height() >= mmH + 38) {
    const QRect vp = m_cfgView->viewport()->rect();
    const int minTop = (m_minimapToggleBtn && m_minimapToggleBtn->isVisible())
                           ? (std::max)(vp.top() + 30, m_minimapToggleBtn->geometry().bottom() + 3)
                           : (vp.top() + 30);
    return QRect(vp.right() - mmW - 8, minTop, mmW, mmH);
  }
  return QRect(8, 30, mmW, mmH);
}

QStringList DisassemblyView::collectCfgBlockLines(int blockIndex, QStringList *outRawLines) const {
  QStringList displayLines, rawLines;
  if (blockIndex < 0 || blockIndex >= m_basicBlocks.size()) return displayLines;
  if (blockIndex == 0) {
    rawLines << QStringLiteral("(fcn) %1").arg(m_functionSignature)
             << QStringLiteral("; arg int argc @ rbp-0x88")
             << QStringLiteral("; arg char **argv @ rbp-0x90");
  }
  for (const QString &l : m_basicBlocks[blockIndex].lines) rawLines << l;
  displayLines.reserve(rawLines.size());
  for (const QString &raw : rawLines) displayLines << formatCfgDisplayLine(raw);
  if (outRawLines) *outRawLines = rawLines;
  return displayLines;
}

int DisassemblyView::blockWidthForAddress(uint64_t blockStartAddr) const {
  QFont monoFont(QStringLiteral("JetBrains Mono"), 9);
  monoFont.setStyleHint(QFont::Monospace);
  const QFontMetrics fm(monoFont);
  constexpr int kMaxCfgBlockWidth = 940;
  for (int i = 0; i < m_basicBlocks.size(); ++i) {
    const DisasmBasicBlock &bb = m_basicBlocks[i];
    if (bb.startAddress != blockStartAddr) continue;
    const QStringList renderLines = collectCfgBlockLines(i);
    const QString hdrTitle = QStringLiteral("loc_0x%1  [0x%1 .. 0x%2]")
                                 .arg(bb.startAddress, 6, 16, QChar('0'))
                                 .arg(bb.endAddress, 6, 16, QChar('0'));
    int maxPixelW = fm.horizontalAdvance(hdrTitle) + 96;
    const int charCellUnit = (std::max)(7, fm.horizontalAdvance(QLatin1Char('M')));
    for (const QString &l : renderLines) {
      const int charCellW = static_cast<int>(l.size()) * charCellUnit;
      maxPixelW = (std::max)(maxPixelW, (std::max)(fm.horizontalAdvance(l), charCellW));
    }
    return std::clamp(maxPixelW + 32, 280, kMaxCfgBlockWidth);
  }
  return 0;
}

void DisassemblyView::rebuildCfgScene() {
  if (!m_cfgScene) return;
  m_cfgRebuildPending = false;
  m_lastCfgBuiltAddress = m_currentAddress;
  m_lastCfgBuiltRankPcs = m_rankAddresses;
  ++m_cfgRebuildCount;
  m_cfgScene->clear();
  m_activeCfgBlockRect = QRectF();
  m_activeCfgInstY = -1.0;
  if (m_basicBlocks.isEmpty()) {
    const auto emptyPal = gridlock::core::ThemeManager::activePalette();
    auto* hintItem = m_cfgScene->addSimpleText(
        tr("No control-flow graph available. Load a binary or select a function."),
        gridlock::core::ThemeManager::uiFont());
    hintItem->setBrush(QColor(emptyPal.mutedTextHex));
    hintItem->setPos(24.0, 24.0);
    return;
  }

  QFont monoFont = gridlock::core::ThemeManager::codeFont();
  monoFont.setStyleHint(QFont::Monospace);
  QFontMetrics fm(monoFont);
  QHash<uint64_t, QRectF> nodeGeoms;
  const qreal horizontalCenter = 240.0;
  qreal currentY = 20.0;
  const qreal verticalGap = 40.0;
  auto &tm = gridlock::core::ThemeManager::instance();
  const bool isDark = tm.isDarkMode();
  const QStringList sw = gridlock::core::ThemeManager::themeSwatchColors(tm.activeThemeId());
  const QColor cardBg(isDark ? QStringLiteral("#181a1f") : sw.value(0, QStringLiteral("#ffffff")));
  const QColor cardBorder(isDark ? QStringLiteral("#333842") : sw.value(2, QStringLiteral("#d0d4dc")));
  const QColor bodyFg(isDark ? QStringLiteral("#d4d7dc") : sw.value(4, QStringLiteral("#1f2328")));
  static const QRegularExpression instAddrRe(QStringLiteral("^\\s*(?:=>\\s*)?(0x[0-9a-fA-F]+)"));

  for (int i = 0; i < m_basicBlocks.size(); ++i) {
    const DisasmBasicBlock &bb = m_basicBlocks[i];
    QStringList rawLines;
    const QStringList renderLines = collectCfgBlockLines(i, &rawLines);
    const qreal boxW = static_cast<qreal>(blockWidthForAddress(bb.startAddress));
    const qreal headerH = 20.0, lineH = fm.height() + 2.0;
    const qreal boxH = headerH + renderLines.size() * lineH + 8.0;

    const qreal xOffset = (i > 0 && bb.lines.size() <= 4) ? ((i % 2 == 1) ? -44.0 : 44.0) : 0.0;
    const qreal boxX = horizontalCenter - boxW * 0.5 + xOffset;
    const QRectF boxRect(boxX, currentY, boxW, boxH);

    const QVector<int> occRanks = ranksAtBlock(bb.startAddress);
    const bool isActiveBlock = (m_currentAddress >= bb.startAddress && m_currentAddress <= bb.endAddress) ||
                               occRanks.contains(m_selectedRank);
    if ((m_currentAddress >= bb.startAddress && m_currentAddress <= bb.endAddress) || m_activeCfgBlockRect.isNull()) {
      m_activeCfgBlockRect = boxRect;
    }

    const QColor hdrBg(isDark ? (isActiveBlock ? QStringLiteral("#1f3442") : QStringLiteral("#21252b"))
                              : sw.value(1, QStringLiteral("#e6e9ef")));
    auto *rectItem = m_cfgScene->addRect(
        boxRect, QPen(isActiveBlock ? QColor("#528bff") : cardBorder, isActiveBlock ? 2.0 : 1.0), QBrush(cardBg));
    rectItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(bb.startAddress));
    rectItem->setZValue(1.0);
    if (!rawLines.isEmpty()) rectItem->setToolTip(rawLines.join(QLatin1Char('\n')));

    auto *hdrItem = m_cfgScene->addRect(QRectF(boxX, currentY, boxW, headerH), QPen(Qt::NoPen), QBrush(hdrBg));
    hdrItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(bb.startAddress));
    hdrItem->setZValue(2.0);

    auto *hdrText = m_cfgScene->addSimpleText(
        QStringLiteral("loc_0x%1  [0x%1 .. 0x%2]").arg(bb.startAddress, 6, 16, QChar('0')).arg(bb.endAddress, 6, 16, QChar('0')),
        monoFont);
    hdrText->setBrush(isActiveBlock ? (isDark ? QColor("#ffffff") : QColor("#0969da"))
                                    : (isDark ? QColor("#4ec9b0") : QColor("#116329")));
    hdrText->setPos(boxX + 8.0, currentY + 2.0);
    hdrText->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(bb.startAddress));
    hdrText->setZValue(3.0);

    if (!occRanks.isEmpty()) {
      bool hasDeadlock = false;
      for (int r : occRanks) {
        if (m_deadlockCycleRanks.contains(r)) { hasDeadlock = true; break; }
      }
      QString rankLabel;
      if (occRanks.size() == 1) {
        rankLabel = QStringLiteral("[R%1]").arg(occRanks.first());
      } else if (occRanks.last() - occRanks.first() + 1 == occRanks.size()) {
        rankLabel = QStringLiteral("[R%1-R%2 (%3)]").arg(occRanks.first()).arg(occRanks.last()).arg(occRanks.size());
      } else {
        QStringList rStrs;
        for (int r : occRanks) rStrs << QStringLiteral("R%1").arg(r);
        rankLabel = QStringLiteral("[%1]").arg(rStrs.join(','));
      }
      if (hasDeadlock) rankLabel = QStringLiteral("[DEADLOCK] ") + rankLabel;
      auto *rankBadgeText = m_cfgScene->addSimpleText(rankLabel, monoFont);
      rankBadgeText->setBrush(hasDeadlock ? QColor("#f44747") : (occRanks.contains(0) ? QColor("#dcdcaa") : QColor("#4ec9b0")));
      rankBadgeText->setPos(boxX + boxW - rankBadgeText->boundingRect().width() - 8.0, currentY + 2.0);
      rankBadgeText->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(bb.startAddress));
      rankBadgeText->setZValue(3.2);
    }

    qreal lineY = currentY + headerH + 3.0;
    const int maxTextPx = (std::max)(120, static_cast<int>(boxW) - 18);
    for (int li = 0; li < renderLines.size(); ++li) {
      const QString &instLine = renderLines[li];
      const QString &rawLine = rawLines.value(li, instLine);
      uint64_t instAddr = 0ULL;
      const QRegularExpressionMatch addrMatch = instAddrRe.match(instLine);
      if (addrMatch.hasMatch()) {
        bool ok = false;
        instAddr = addrMatch.captured(1).toULongLong(&ok, 16);
      }
      const bool isCurrentInst = (instAddr != 0ULL && instAddr == m_currentAddress);
      const bool isBookmarkedInst = (instAddr != 0ULL && m_bookmarks.contains(instAddr));
      if (isCurrentInst) m_activeCfgInstY = lineY + lineH * 0.5;

      const qreal cy = lineY + lineH * 0.5 - 1.0, bx = boxX + 9.0;
      if (isCurrentInst || isBookmarkedInst) {
        auto *rowBg = m_cfgScene->addRect(
            QRectF(boxX + 2.0, lineY - 1.0, boxW - 4.0, lineH),
            isCurrentInst ? QPen(QColor("#4ec9b0"), 1.0) : QPen(Qt::NoPen),
            QBrush(isCurrentInst ? (isDark ? QColor("#20342c") : QColor(46, 160, 67, 45)) : QColor(224, 108, 117, 25)));
        rowBg->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(instAddr));
        rowBg->setZValue(isCurrentInst ? 2.4 : 2.3);
      } else if (!m_highlightedToken.isEmpty() && rawLine.contains(m_highlightedToken, Qt::CaseInsensitive)) {
        auto *tokBg = m_cfgScene->addRect(QRectF(boxX + 4.0, lineY - 1.0, boxW - 8.0, lineH),
                                          QPen(Qt::NoPen), QBrush(QColor(0x3a, 0x3d, 0x41, 180)));
        tokBg->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(bb.startAddress));
        tokBg->setZValue(2.5);
      }
      if (isBookmarkedInst) {
        m_cfgScene->addEllipse(QRectF(bx - 4.5, cy - 4.5, 9.0, 9.0), QPen(QColor("#ff949d"), 1.1),
                               QBrush(isCurrentInst ? QColor("#24181c") : QColor("#e06c75")))->setZValue(3.1);
      }
      if (isCurrentInst) {
        const QPolygonF chev({QPointF(bx - 2.5, cy - 3.2), QPointF(bx + 3.2, cy),
                              QPointF(bx - 2.5, cy + 3.2), QPointF(bx - 1.0, cy)});
        m_cfgScene->addPolygon(chev, QPen(QColor("#98c379"), 0.8), QBrush(QColor("#4ec9b0")))->setZValue(3.2);
      }

      const QString prefix = (isCurrentInst && isBookmarkedInst) ? QStringLiteral("●▶ ")
                           : (isCurrentInst ? QStringLiteral("▶ ") : (isBookmarkedInst ? QStringLiteral("● ") : QString()));
      const QString fittedLine = fm.elidedText(prefix + instLine, Qt::ElideRight, maxTextPx);
      auto *txt = m_cfgScene->addSimpleText(fittedLine, monoFont);
      txt->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(instAddr != 0ULL ? instAddr : bb.startAddress));
      if (rawLine != instLine || fittedLine != (prefix + instLine)) txt->setToolTip(rawLine);

      static const QRegularExpression kBranchRe(QStringLiteral("\\b(je|jne|jg|jl|jmp|jz|jnz)\\b"));
      static const QRegularExpression kCallRe(
          QStringLiteral("\\b(call|callq|bl|blr|ret|retq|retaa|retab|leave)\\b"));
      static const QRegularExpression kMoveRe(QStringLiteral("\\b(push|pop|sub|add|lea|mov|endbr64)\\b"));
      const auto pal = gridlock::core::ThemeManager::activePalette();
      const QString cfgThemeId = gridlock::core::ThemeManager::instance().activeThemeId();
      auto cfgSyn = gridlock::services::editor::SyntaxPalette::forTheme(
          cfgThemeId, isDark, QColor(pal.canvasHex),
          bodyFg, QColor(pal.accentHex), QColor(pal.mutedTextHex));
      gridlock::core::managers::ThemeImporter::applyGlobalSyntaxOverrides(
          cfgThemeId, cfgSyn, isDark, QColor(pal.canvasHex), bodyFg);
      if (isCurrentInst) txt->setBrush(isDark ? QColor("#ffffff") : bodyFg);
      else if (instLine.startsWith(QStringLiteral("(fcn)"))) txt->setBrush(cfgSyn.type);
      else if (instLine.startsWith(';')) txt->setBrush(cfgSyn.comment);
      else if (instLine.contains(kBranchRe)) txt->setBrush(cfgSyn.reg);
      else if (instLine.contains(kCallRe)) txt->setBrush(cfgSyn.function);
      else if (instLine.contains(kMoveRe)) txt->setBrush(cfgSyn.keyword);
      else txt->setBrush(bodyFg);
      txt->setPos(boxX + 8.0, lineY);
      txt->setZValue(3.0);
      lineY += lineH;
    }

    nodeGeoms.insert(bb.startAddress, boxRect);
    currentY += boxH + verticalGap;
  }

  for (const DisasmBasicBlock &bb : std::as_const(m_basicBlocks)) {
    if (!nodeGeoms.contains(bb.startAddress)) continue;
    const QRectF srcRect = nodeGeoms.value(bb.startAddress);
    for (uint64_t succAddr : bb.successors) {
      if (!nodeGeoms.contains(succAddr)) continue;
      const QRectF dstRect = nodeGeoms.value(succAddr);
      QColor edgeColor("#569cd6");
      qreal portOffset = 0.0;
      if (bb.trueTarget != 0 && bb.falseTarget != 0) {
        edgeColor = (succAddr == bb.trueTarget) ? QColor("#4ec9b0") : QColor("#f44747");
        portOffset = (succAddr == bb.trueTarget) ? 14.0 : -14.0;
      }
      const QPointF startPt(srcRect.center().x() + portOffset, srcRect.bottom());
      const QPointF endPt(dstRect.center().x(), dstRect.top());
      QPainterPath path(startPt);
      if (dstRect.top() >= srcRect.bottom()) {
        const qreal midY = (startPt.y() + endPt.y()) * 0.5;
        path.lineTo(startPt.x(), midY);
        path.lineTo(endPt.x(), midY);
        path.lineTo(endPt);
      } else {
        const qreal loopX = (std::min)(srcRect.left(), dstRect.left()) - 28.0;
        path.lineTo(startPt.x(), startPt.y() + 12.0);
        path.lineTo(loopX, startPt.y() + 12.0);
        path.lineTo(loopX, endPt.y() - 12.0);
        path.lineTo(endPt.x(), endPt.y() - 12.0);
        path.lineTo(endPt);
      }
      m_cfgScene->addPath(path, QPen(edgeColor, 1.8))->setZValue(0.5);
      QPolygonF arrowHead;
      arrowHead << endPt << QPointF(endPt.x() - 4.0, endPt.y() - 7.0) << QPointF(endPt.x() + 4.0, endPt.y() - 7.0);
      m_cfgScene->addPolygon(arrowHead, QPen(edgeColor), QBrush(edgeColor))->setZValue(2.5);
    }
  }

  constexpr qreal kMinimapPadX = 144.0;
  constexpr qreal kMinimapPadY = 114.0;
  m_cfgScene->setSceneRect(m_cfgScene->itemsBoundingRect().adjusted(-80, -56, kMinimapPadX, kMinimapPadY));
  alignCfgViewportToActiveBlock(false);
  repositionMinimapOverlay();
}

}  // namespace gridlock::ui
