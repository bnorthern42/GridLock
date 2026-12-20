/**
 * @file MemViewRender.cpp
 * @brief HTML/plain-text hex dump formatting, cross-rank diff rendering, styling, and byte-offset lookup for MemView.
 *
 * Implements setMemoryData() snapshot diffing, displayMemoryDiff() cross-rank HTML spans,
 * formatHexDumpHtml() / formatHexDump(), ThemeManager palette synchronization, and
 * cursor/viewport coordinate-to-byte-offset / 64-bit word extraction.
 */

#include "MemView.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPalette>
#include <QShowEvent>
#include <QTextCursor>
#include <QTextEdit>

#include "../../../core/managers/ThemeManager.hpp"
#include "MemoryProfilerWidget.hpp"

namespace gridlock::ui {

/** @brief Updates the toolbar source indicator badge (`IDLE (NO BINARY)`, `STATIC ELF`, `LIVE RANK`). */
void MemView::setSourceModeLabel(const QString& label) {
    if (!m_sourceBadge) return;
    m_sourceBadge->setText(label);
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const bool isLive = label.startsWith(QStringLiteral("LIVE RANK"), Qt::CaseInsensitive);
    const bool isStatic = label.startsWith(QStringLiteral("STATIC ELF"), Qt::CaseInsensitive);
    const QString fg = isLive ? pal.successHex : (isStatic ? pal.infoHex : pal.textHex);
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const double badgePt = (std::max)(8.0, (codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 9.5) - 1.5);
    m_sourceBadge->setStyleSheet(QStringLiteral(
        "QLabel#memSourceBadge { color: %1; border: 1px solid %2; border-radius: 2px; "
        "padding: 1px 6px; font-family: %3; font-size: %4pt; font-weight: 700; }")
        .arg(fg, pal.borderHex, gridlock::core::ThemeManager::codeFontCssStack(),
             QString::number(badgePt, 'f', 1)));
}

/** @brief Populates the hex dump display with raw hexadecimal memory contents and highlights mutated bytes. */
void MemView::setMemoryData(qint64 beginAddress, const QString& hexContents) {
    const uint64_t startAddr = static_cast<uint64_t>(beginAddress);
    const QByteArray currentData = QByteArray::fromHex(hexContents.toLatin1());

    m_changedByteCount = 0;
    QByteArray prevForDiff;

    if (m_hasDiffBaseline && m_previousBaseAddress == startAddr) {
        prevForDiff = m_previousRawData;
        const int compareLen = (std::min)(currentData.size(), m_previousRawData.size());
        for (int i = 0; i < compareLen; ++i) {
            if (currentData[i] != m_previousRawData[i]) m_changedByteCount++;
        }
        m_changedByteCount += qAbs(currentData.size() - m_previousRawData.size());
    }

    m_currentBaseAddress = startAddr;
    m_previousBaseAddress = startAddr;
    m_previousRawData = currentData;
    m_lastRawData = currentData;
    m_unpatchedRawData = currentData;
    m_hasDiffBaseline = true;

    if (m_addressEdit) m_addressEdit->setText(QStringLiteral("0x%1").arg(startAddr, 8, 16, QChar('0')));
    if (m_dumpEdit) m_dumpEdit->setHtml(formatHexDumpHtml(startAddr, currentData, prevForDiff));
}

/** @brief Overloaded helper to set memory data from raw byte arrays. */
void MemView::setMemoryData(const QString& address, const QByteArray& data) {
    bool ok = false;
    uint64_t startAddr = parseHexAddress(address, &ok);
    if (!ok) startAddr = m_currentBaseAddress;
    setMemoryData(static_cast<qint64>(startAddr), QString::fromLatin1(data.toHex()));
}

/** @brief Renders the visual diff output between two MPI ranks into the hex editor. */
void MemView::displayMemoryDiff(const gridlock::core::hpc::CompareResult& result, void* remoteAddr) {
    if (!result.success) {
        QMessageBox::warning(this, "Diff Failed", "Failed to read memory from one or both PIDs.");
        return;
    }

    const QFont diffCodeFont = gridlock::core::ThemeManager::codeFont();
    const double diffPt = diffCodeFont.pointSizeF() > 0.0 ? diffCodeFont.pointSizeF() : 10.0;
    QString html = QStringLiteral("<pre style=\"font-family: %1; font-size: %2pt; margin: 0;\">")
                       .arg(gridlock::core::ThemeManager::codeFontCssStack(),
                            QString::number(diffPt, 'f', 1));
    const qint64 startAddress = reinterpret_cast<qint64>(remoteAddr);

    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QString offsetHex = pal.isDark ? pal.successHex : pal.infoHex;
    const QString zeroHex = pal.disabledTextHex;
    const QString nonZeroHex = pal.textHex;
    const QString asciiHex = pal.isDark ? pal.successHex : pal.textHex;

    const int byteCount = static_cast<int>(result.baselineBuffer.size());
    m_changedByteCount = 0;
    for (int i = 0; i < byteCount; i += 16) {
        html += QString("<span style=\"color: %1;\">0x%2</span>  ")
                    .arg(offsetHex, QString::number(static_cast<quint64>(startAddress + i), 16).rightJustified(16, '0').toUpper());

        QString asciiPart = "| ";
        for (int j = 0; j < 16; ++j) {
            if (i + j < byteCount) {
                const uint8_t baseByte = result.baselineBuffer[i + j];
                const uint8_t targetByte = result.targetBuffer[i + j];
                const bool diff = result.diffMask[i + j];
                if (diff) m_changedByteCount++;

                const QString byteStr = QString::number(targetByte, 16).rightJustified(2, '0').toUpper();
                if (diff) {
                    const QString tooltip = QString("Baseline: 0x%1 | Target: 0x%2")
                                                .arg(QString::number(baseByte, 16).rightJustified(2, '0').toUpper(), byteStr);
                    html += QString("<span style=\"color: %1; font-weight: bold;\" title=\"%2\">%3</span> ").arg(pal.errorHex, tooltip, byteStr);
                } else if (targetByte == 0) {
                    html += QString("<span style=\"color: %1;\">%2</span> ").arg(zeroHex, byteStr);
                } else {
                    html += QString("<span style=\"color: %1; font-weight: 500;\">%2</span> ").arg(nonZeroHex, byteStr);
                }

                const char c = static_cast<char>(targetByte);
                if (c >= 32 && c <= 126) {
                    asciiPart += diff ? QString("<span style=\"color: %1; font-weight: bold;\">%2</span>").arg(pal.errorHex, QString(c).toHtmlEscaped())
                                      : QString("<span style=\"color: %1;\">%2</span>").arg(asciiHex, QString(c).toHtmlEscaped());
                } else {
                    asciiPart += QString("<span style=\"color: %1;\">.</span>").arg(zeroHex);
                }
            } else {
                html += "   ";
            }
        }
        html += " " + asciiPart + " |<br>";
    }
    html += "</pre>";

    m_dumpEdit->setHtml(html);
    m_currentBaseAddress = static_cast<uint64_t>(startAddress);
    m_previousBaseAddress = m_currentBaseAddress;
    m_previousRawData = QByteArray(reinterpret_cast<const char*>(result.baselineBuffer.data()),
                                   static_cast<qsizetype>(result.baselineBuffer.size()));
    m_lastRawData = QByteArray(reinterpret_cast<const char*>(result.targetBuffer.data()), static_cast<qsizetype>(result.targetBuffer.size()));
}

/** @brief Generates HTML-formatted hex dump with offset headers, syntax colors, patches, and mutation diffs. */
QString MemView::formatHexDumpHtml(uint64_t startAddress, const QByteArray& currentData, const QByteArray& prevData) {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const bool isDark = pal.isDark;
    const QString headerColor = pal.mutedTextHex;
    const QString offsetColor = isDark ? pal.successHex : pal.infoHex;
    const QString zeroColor = pal.disabledTextHex;
    const QString hexColor = pal.textHex;
    const QString asciiColor = isDark ? pal.successHex : pal.textHex;
    const QString patchColor = pal.warningHex;

    const QFont codeFont = gridlock::core::ThemeManager::codeFont();
    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString codePtStr = QString::number((std::max)(8.0, codeFont.pointSizeF()), 'f', 1);
    QString html = QStringLiteral(
        "<pre style=\"font-family: %2; font-size: %3pt; margin: 4px;\">"
        "<span style=\"color: %1;\">- offset -         00 01 02 03 04 05 06 07  08 09 0A 0B 0C 0D 0E 0F  |0123456789ABCDEF|</span>\n")
        .arg(headerColor, codeStack, codePtStr);

    const int byteCount = currentData.size();
    const uint64_t maxOffsetFromStart = (std::numeric_limits<uint64_t>::max)() - startAddress;
    for (int i = 0; i < byteCount; i += 16) {
        if (static_cast<uint64_t>(i) > maxOffsetFromStart) break;
        const uint64_t rowStart = startAddress + static_cast<uint64_t>(i);
        html += QStringLiteral("<span style=\"color: %1;\">0x%2</span> ")
                    .arg(offsetColor)
                    .arg(rowStart, 16, 16, QChar('0'));

        QString asciiPart = QStringLiteral("|");
        for (int j = 0; j < 16; ++j) {
            if (j == 8) html += QStringLiteral(" ");
            const int idx = i + j;
            if (idx < byteCount && static_cast<uint64_t>(idx) <= maxOffsetFromStart) {
                const uint64_t byteAddr = startAddress + static_cast<uint64_t>(idx);
                const bool isPatched = m_patchedBytes.contains(byteAddr);
                const uint8_t b = static_cast<uint8_t>(currentData[idx]);
                const bool mutated = !prevData.isEmpty() && idx < prevData.size() && static_cast<uint8_t>(prevData[idx]) != b;
                const QString byteStr = QStringLiteral("%1").arg(b, 2, 16, QChar('0')).toUpper();

                if (isPatched) html += QStringLiteral("<span style=\"color: %1; font-weight: bold;\">%2</span> ").arg(patchColor, byteStr);
                else if (mutated) html += QStringLiteral("<span style=\"color: %1; font-weight: bold;\">%2</span> ").arg(pal.errorHex, byteStr);
                else if (b == 0x00) html += QStringLiteral("<span style=\"color: %1;\">%2</span> ").arg(zeroColor, byteStr);
                else html += isDark ? QStringLiteral("<span style=\"color: %1;\">%2</span> ").arg(hexColor, byteStr)
                                    : QStringLiteral("<span style=\"color: %1; font-weight: 500;\">%2</span> ").arg(hexColor, byteStr);

                const char c = static_cast<char>(b);
                if (c >= 32 && c <= 126) {
                    const QString escaped = QString(QChar(c)).toHtmlEscaped();
                    if (isPatched) asciiPart += QStringLiteral("<span style=\"color: %1; font-weight: bold;\">%2</span>").arg(patchColor, escaped);
                    else if (mutated) asciiPart += QStringLiteral("<span style=\"color: %1; font-weight: bold;\">%2</span>").arg(pal.errorHex, escaped);
                    else asciiPart += QStringLiteral("<span style=\"color: %1;\">%2</span>").arg(asciiColor, escaped);
                } else {
                    asciiPart += QStringLiteral("<span style=\"color: %1;\">.</span>").arg(isPatched ? patchColor : zeroColor);
                }
            } else {
                html += QStringLiteral("   "); asciiPart += QStringLiteral(" ");
            }
        }
        asciiPart += QStringLiteral("|");
        QString overlaySuffix;
        if (m_hasTypedOverlay && m_typedOverlay.isValid()) {
            const uint64_t rowEnd = (rowStart > (std::numeric_limits<uint64_t>::max)() - 16ULL)
                                        ? (std::numeric_limits<uint64_t>::max)()
                                        : (rowStart + 16ULL);
            QStringList rowTags;
            for (const auto& entry : m_typedOverlay.entries) {
                const uint64_t fStart = m_typedOverlayBaseAddress + entry.byteOffset;
                const uint64_t fEnd = fStart + std::max<size_t>(1, entry.byteSize);
                if (fStart >= rowEnd || fEnd <= rowStart) continue;
                if (entry.isPaddingHole) {
                    rowTags << QStringLiteral("<span style=\"color: %1;\">%2</span>")
                                   .arg(pal.warningHex,
                                        entry.name.toHtmlEscaped());
                } else {
                    QString valStr;
                    if (fStart < startAddress) {
                        valStr = QStringLiteral("<out of range>");
                    } else if (m_typedOverlayBaseAddress >= startAddress) {
                        const size_t relBase = static_cast<size_t>(m_typedOverlayBaseAddress - startAddress);
                        valStr = gridlock::core::hpc::DwarfStructLayoutAnalyzer::decodeFieldValue(
                            entry, currentData, relBase);
                    } else {
                        auto relEntry = entry;
                        relEntry.byteOffset = static_cast<size_t>(fStart - startAddress);
                        valStr = gridlock::core::hpc::DwarfStructLayoutAnalyzer::decodeFieldValue(
                            relEntry, currentData, 0);
                    }
                    rowTags << QStringLiteral("<span style=\"color: %1; font-weight: 600;\">%2</span>"
                                              "<span style=\"color: %3;\">(%4)</span>="
                                              "<span style=\"color: %5;\">%6</span>")
                                   .arg(pal.infoHex,
                                        entry.name.toHtmlEscaped(),
                                        zeroColor,
                                        entry.typeName.toHtmlEscaped(),
                                        pal.successHex,
                                        valStr.toHtmlEscaped());
                }
            }
            if (!rowTags.isEmpty()) {
                overlaySuffix = QStringLiteral("  ") + rowTags.join(QStringLiteral(", "));
            }
        }
        html += QStringLiteral(" ") + asciiPart + overlaySuffix + QStringLiteral("\n");
    }

    if (m_hasTypedOverlay && m_typedOverlay.isValid()) {
        const QString banner = QStringLiteral(
            "<span style=\"color: %1; font-weight: bold;\">TYPED OVERLAY: (%2*)0x%3 | sizeof=%4 B | padding=%5 B (%6%)</span>\n")
                                   .arg(pal.infoHex,
                                        m_typedOverlay.structName.toHtmlEscaped())
                                   .arg(m_typedOverlayBaseAddress, 0, 16)
                                   .arg(m_typedOverlay.totalSize)
                                   .arg(m_typedOverlay.totalPaddingBytes)
                                   .arg(m_typedOverlay.wastedPercent, 0, 'f', 1);
        const int preEnd = html.indexOf(QLatin1Char('>'));
        if (preEnd > 0) html.insert(preEnd + 1, banner);
    }

    html += QStringLiteral("</pre>");
    return html;
}

void MemView::setTypedStructOverlay(const gridlock::core::hpc::StructLayoutReport& layout, uint64_t baseAddress) {
    m_typedOverlay = layout;
    m_typedOverlayBaseAddress = baseAddress;
    m_hasTypedOverlay = layout.isValid();
    if (m_dumpEdit && !m_lastRawData.isEmpty()) {
        m_dumpEdit->setHtml(formatHexDumpHtml(m_currentBaseAddress, m_lastRawData, {}));
    }
}

void MemView::clearTypedStructOverlay() {
    m_hasTypedOverlay = false;
    m_typedOverlay = {};
    if (m_dumpEdit && !m_lastRawData.isEmpty()) {
        m_dumpEdit->setHtml(formatHexDumpHtml(m_currentBaseAddress, m_lastRawData, {}));
    }
}

bool MemView::applyTypedCastExpression(const QString& expr) {
    QString typeName;
    uint64_t addr = 0ULL;
    if (!gridlock::core::hpc::DwarfStructLayoutAnalyzer::parseTypedCastExpression(expr, &typeName, &addr)) {
        return false;
    }
    m_hasUserPinnedWatch = true;
    if (m_structResolver) {
        const auto rep = m_structResolver(typeName);
        if (rep.isValid()) {
            m_typedOverlay = rep;
            m_typedOverlayBaseAddress = addr;
            m_hasTypedOverlay = true;
        }
    } else if (m_typedOverlay.isValid() && m_typedOverlay.structName == typeName) {
        m_typedOverlayBaseAddress = addr;
        m_hasTypedOverlay = true;
    }
    seekToAddress(addr);
    if (m_dumpEdit && !m_lastRawData.isEmpty()) {
        m_dumpEdit->setHtml(formatHexDumpHtml(m_currentBaseAddress, m_lastRawData, {}));
    }
    return m_hasTypedOverlay;
}

QString MemView::renderedDumpHtml() const {
    return m_dumpEdit ? m_dumpEdit->toHtml() : QString();
}

/** @brief Generates a plain-text hex dump representation of hexadecimal contents. */
QString MemView::formatHexDump(qint64 startAddress, const QString& hexData) {
    QString result;
    const int dataLen = hexData.size(), byteCount = dataLen / 2;
    for (int i = 0; i < byteCount; i += 16) {
        result += QString("0x%1: ").arg(QString::number(static_cast<quint64>(startAddress + i), 16).rightJustified(16, '0').toUpper());
        QString asciiPart = "| ";
        for (int j = 0; j < 16; ++j) {
            if (i + j < byteCount) {
                const QString byteStr = hexData.mid((i + j) * 2, 2);
                result += byteStr.toUpper() + " ";
                bool ok = false; const char c = static_cast<char>(byteStr.toInt(&ok, 16));
                asciiPart += (c >= 32 && c <= 126) ? c : '.';
            } else {
                result += "   ";
            }
        }
        result += asciiPart + " |\n";
    }
    return result;
}

QColor MemView::activeCanvasBackgroundColor() const {
    if (m_dumpEdit) return m_dumpEdit->palette().color(QPalette::Base);
    const auto pal = gridlock::core::ThemeManager::instance().paletteForTheme(gridlock::core::ThemeManager::instance().activeThemeId());
    return QColor(pal.canvasHex);
}

QColor MemView::activeHexTextColor() const {
    return QColor(gridlock::core::ThemeManager::activePalette().textHex);
}

void MemView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    const QString activeTheme = gridlock::core::ThemeManager::instance().activeThemeId();
    if (m_lastStyledThemeId != activeTheme) reloadStyle();
}

/** @brief Reloads hex dump viewport and control header styles from ThemeManager. */
void MemView::reloadStyle() {
    auto& tm = gridlock::core::ThemeManager::instance();
    m_lastStyledThemeId = tm.activeThemeId();
    const auto pal = tm.paletteForTheme(m_lastStyledThemeId);
    if (m_dumpEdit) {
        QPalette p = m_dumpEdit->palette();
        p.setColor(QPalette::Base, QColor(pal.canvasHex));
        p.setColor(QPalette::Window, QColor(pal.canvasHex));
        p.setColor(QPalette::Text, activeHexTextColor());
        m_dumpEdit->setPalette(p);
        m_dumpEdit->setFont(gridlock::core::ThemeManager::codeFont());
        m_dumpEdit->setStyleSheet(QStringLiteral(
            "QTextEdit#cutterHexDumpEdit { background-color: %1; color: %2; border: none; font-family: %3; }")
            .arg(pal.canvasHex, activeHexTextColor().name(), gridlock::core::ThemeManager::codeFontCssStack()));
        if (m_dumpEdit->viewport()) {
            QPalette vp = m_dumpEdit->viewport()->palette();
            vp.setColor(QPalette::Base, QColor(pal.canvasHex));
            vp.setColor(QPalette::Window, QColor(pal.canvasHex));
            vp.setColor(QPalette::Text, activeHexTextColor());
            m_dumpEdit->viewport()->setPalette(vp);
            m_dumpEdit->viewport()->setAutoFillBackground(true);
        }
        if (!m_lastRawData.isEmpty()) {
            m_dumpEdit->setHtml(formatHexDumpHtml(m_currentBaseAddress, m_lastRawData, m_previousRawData));
        }
    }
    if (m_dumpEdit) m_dumpEdit->setFont(gridlock::core::ThemeManager::codeFont());
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    const QString uiPtStr = QString::number((std::max)(8.5, uiF.pointSizeF()), 'f', 1);
    const QString barQss = QStringLiteral(
        "#cutterMemHeader, #cutterMemHexToolbar { background-color: %1; border-bottom: 1px solid %2; } "
        "#cutterMemHeader QLabel, #cutterMemHexToolbar QLabel { color: %3; font-size: %8pt; font-weight: 600; } "
        "#cutterMemHeader QLineEdit, #cutterMemHeader QSpinBox, #cutterMemHeader QComboBox, "
        "#cutterMemHexToolbar QLineEdit, #cutterMemHexToolbar QSpinBox, #cutterMemHexToolbar QComboBox { "
        "min-height: %7px; padding: 1px 4px; margin: 0px; background-color: %4; color: %3; "
        "border: 1px solid %2; border-radius: 2px; font-size: %8pt; } "
        "#cutterMemHeader QPushButton, #cutterMemHexToolbar QPushButton { padding: 1px 8px; min-height: %7px; "
        "background-color: %1; color: %3; border: 1px solid %2; border-radius: 2px; font-size: %8pt; font-weight: 600; } "
        "#cutterMemHeader QPushButton:hover, #cutterMemHexToolbar QPushButton:hover { background-color: %9; color: %3; } "
        "#cutterMemHeader QPushButton:checked, #cutterMemHexToolbar QPushButton:checked { background-color: %5; color: %6; border: 1px solid %5; }")
        .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex, pal.accentTextHex)
        .arg(ctrlH - 2)
        .arg(uiPtStr, pal.hoverHex);
    if (QWidget* headerBar = m_headerBar ? m_headerBar : findChild<QWidget*>(QStringLiteral("cutterMemHeader"))) {
        headerBar->setMinimumHeight(ctrlH + 6);
        headerBar->setMaximumHeight(QWIDGETSIZE_MAX);
        headerBar->setStyleSheet(barQss);
    }
    if (QWidget* hexBar = findChild<QWidget*>(QStringLiteral("cutterMemHexToolbar"))) {
        hexBar->setStyleSheet(barQss);
    }
    QFont boldUiFont = uiF;
    boldUiFont.setBold(true);
    const QFontMetrics boldFm(boldUiFont);
    for (QPushButton* btn : {m_hexModeBtn, m_mapModeBtn, m_popOutBtn, m_readBtn, m_exportBtn, m_pinRankBtn, m_diffBtn}) {
        if (!btn) continue;
        const int textW = (std::max)(boldFm.horizontalAdvance(btn->text()), boldFm.horizontalAdvance(btn->text().toUpper()));
        btn->setMinimumWidth(textW + 20);
        btn->setMinimumHeight(ctrlH);
        btn->setMaximumHeight(QWIDGETSIZE_MAX);
    }
    if (m_sourceBadge) {
        m_sourceBadge->setMinimumHeight(ctrlH);
        m_sourceBadge->setMaximumHeight(QWIDGETSIZE_MAX);
        setSourceModeLabel(m_sourceBadge->text());
    }
    if (m_profilerWidget) m_profilerWidget->reloadStyle();
    update();
}

int MemView::byteOffsetAtCursor(const QTextCursor& cursor) const {
    if (!m_dumpEdit || m_lastRawData.isEmpty()) return 0;
    const QString fullText = m_dumpEdit->toPlainText();
    const int docPos = std::clamp(cursor.position(), 0, static_cast<int>(fullText.size()));
    const int nlPrev = fullText.lastIndexOf(QLatin1Char('\n'), (std::max)(0, docPos - 1));
    const int lineStart = (nlPrev < 0) ? 0 : (nlPrev + 1);
    const int nlNext = fullText.indexOf(QLatin1Char('\n'), docPos);
    const QString line = fullText.mid(lineStart, ((nlNext < 0) ? fullText.size() : nlNext) - lineStart);
    const int col = docPos - lineStart, pipeIdx = line.indexOf(QLatin1Char('|'));
    const bool isDataRow = line.startsWith(QLatin1String("0x"), Qt::CaseInsensitive);
    const int hexStart = isDataRow ? (line.indexOf(QLatin1Char(' ')) + 1) : 19;
    int rowOffset = 0, byteInRow = 0;
    if (isDataRow && hexStart > 3) { bool ok = false; const uint64_t a = parseHexAddress(line.left(hexStart - 1), &ok); if (ok && a >= m_currentBaseAddress) rowOffset = static_cast<int>(a - m_currentBaseAddress); }
    if (pipeIdx >= 0 && col > pipeIdx && col <= pipeIdx + 16) byteInRow = col - (pipeIdx + 1);
    else if (hexStart > 0 && col >= hexStart) {
        const int rel = col - hexStart;
        const bool midGap = (line.mid(hexStart + 24, 1) == QLatin1String(" "));
        byteInRow = midGap ? ((rel < 24) ? (rel / 3) : ((rel == 24) ? 8 : (8 + (rel - 25) / 3))) : (rel / 3);
    }
    return std::clamp(rowOffset + std::clamp(byteInRow, 0, 15), 0, static_cast<int>(m_lastRawData.size()) - 1);
}

int MemView::byteOffsetAtPosition(const QPoint& pos) const {
    return m_dumpEdit ? byteOffsetAtCursor(m_dumpEdit->cursorForPosition(pos)) : 0;
}

QString MemView::wordHexAtByteOffset(int byteOffset, int* outBitWidth) const {
    if (outBitWidth) *outBitWidth = 0;
    if (byteOffset < 0 || byteOffset >= m_lastRawData.size()) return QString();
    const int rem = static_cast<int>(m_lastRawData.size()) - byteOffset;
    if (rem >= 8) { uint64_t w = 0; std::memcpy(&w, m_lastRawData.constData() + byteOffset, 8); if (outBitWidth) *outBitWidth = 64; return QStringLiteral("0x") + QString::number(w, 16).toUpper(); }
    if (rem >= 4) { uint32_t w = 0; std::memcpy(&w, m_lastRawData.constData() + byteOffset, 4); if (outBitWidth) *outBitWidth = 32; return QStringLiteral("0x") + QString::number(w, 16).toUpper(); }
    return QString();
}

}  // namespace gridlock::ui
