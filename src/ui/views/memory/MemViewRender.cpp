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

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPalette>
#include <QPushButton>
#include <QShowEvent>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTextCursor>
#include <QTextEdit>

#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/DetachablePaneHost.hpp"
#include "MemoryProfilerWidget.hpp"

namespace gridlock::ui {

namespace {

QColor blendColors(const QColor& fg, const QColor& bg, double towardBg) {
    const double t = std::clamp(towardBg, 0.0, 1.0);
    return QColor::fromRgbF(
        fg.redF() * (1.0 - t) + bg.redF() * t,
        fg.greenF() * (1.0 - t) + bg.greenF() * t,
        fg.blueF() * (1.0 - t) + bg.blueF() * t);
}

QColor ensureMinContrast(const QColor& candidate, const QColor& bg, double minRatio,
                         const QColor& contrastAnchor) {
    using TP = gridlock::core::ThemeManager::ThemePalette;
    if (!candidate.isValid() || !bg.isValid()) return candidate;
    if (TP::wcagContrastRatio(candidate, bg) >= minRatio) return candidate;
    QColor cur = candidate;
    for (int step = 1; step <= 16; ++step) {
        cur = blendColors(candidate, contrastAnchor, static_cast<double>(step) / 16.0);
        if (TP::wcagContrastRatio(cur, bg) >= minRatio) return cur;
    }
    return contrastAnchor;
}

}  // namespace

void MemView::refreshThemeColorCache() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QColor canvasBg(pal.canvasHex);
    const QColor headerBg(pal.headerHex);
    const bool isDark = pal.isDark;
    const QColor canvasAnchor(isDark ? pal.contrastLightTextHex : pal.contrastDarkTextHex);
    const QColor headerAnchor(headerBg.lightness() < 128 ? pal.contrastLightTextHex : pal.contrastDarkTextHex);

    ThemeColors tc;
    tc.canvasBg = canvasBg;
    tc.headerBg = headerBg;
    tc.headerFg = ensureMinContrast(QColor(pal.mutedTextHex), canvasBg, 4.5, canvasAnchor);
    tc.addressFg = ensureMinContrast(QColor(isDark ? pal.successHex : pal.infoHex), canvasBg, 4.5, canvasAnchor);
    tc.hexByteFg = ensureMinContrast(QColor(pal.textHex), canvasBg, 4.5, canvasAnchor);
    // Keep zero bytes visually quieter than hexByteFg while guaranteeing readable >= 3.2:1 contrast.
    const QColor subduedZero = blendColors(QColor(pal.mutedTextHex), canvasBg, isDark ? 0.28 : 0.25);
    tc.zeroByteFg = ensureMinContrast(subduedZero, canvasBg, 3.2, canvasAnchor);
    tc.asciiFg = ensureMinContrast(QColor(pal.successHex), canvasBg, 4.5, canvasAnchor);
    tc.changedDiffFg = ensureMinContrast(QColor(pal.errorHex), canvasBg, 4.5, canvasAnchor);
    tc.patchedFg = ensureMinContrast(QColor(pal.warningHex), canvasBg, 4.5, canvasAnchor);
    tc.diffBadgeBg = QColor(pal.errorHex);
    const QColor diffAnchor(tc.diffBadgeBg.lightness() < 128 ? pal.contrastLightTextHex : pal.contrastDarkTextHex);
    tc.diffBadgeFg = ensureMinContrast(QColor(pal.contrastTextFor(pal.errorHex)), tc.diffBadgeBg, 4.5, diffAnchor);
    tc.overlayBannerFg = ensureMinContrast(QColor(pal.infoHex), canvasBg, 4.5, canvasAnchor);
    tc.overlayFieldFg = tc.overlayBannerFg;
    tc.overlayTypeFg = ensureMinContrast(QColor(pal.mutedTextHex), canvasBg, 4.5, canvasAnchor);
    tc.overlayValueFg = ensureMinContrast(QColor(pal.successHex), canvasBg, 4.5, canvasAnchor);
    tc.overlayPaddingFg = ensureMinContrast(QColor(pal.warningHex), canvasBg, 4.5, canvasAnchor);
    tc.placeholderFg = ensureMinContrast(QColor(pal.mutedTextHex), canvasBg, 4.5, canvasAnchor);
    tc.sourceLiveFg = ensureMinContrast(QColor(pal.successHex), headerBg, 4.5, headerAnchor);
    tc.sourceStaticFg = ensureMinContrast(QColor(pal.infoHex), headerBg, 4.5, headerAnchor);
    tc.sourceIdleFg = ensureMinContrast(QColor(pal.textHex), headerBg, 4.5, headerAnchor);
    m_themeColors = tc;
}

/** @brief Updates the toolbar source indicator badge (`IDLE (NO BINARY)`, `STATIC ELF`, `LIVE RANK`). */
void MemView::setSourceModeLabel(const QString& label) {
    if (!m_sourceBadge) return;
    m_sourceBadge->setText(label);
    if (!m_themeColors.canvasBg.isValid()) refreshThemeColorCache();
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const bool isLive = label.startsWith(QStringLiteral("LIVE RANK"), Qt::CaseInsensitive);
    const bool isStatic = label.startsWith(QStringLiteral("STATIC ELF"), Qt::CaseInsensitive);
    const QString fg = (isLive ? m_themeColors.sourceLiveFg
                               : (isStatic ? m_themeColors.sourceStaticFg : m_themeColors.sourceIdleFg))
                           .name();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const double badgePt = (std::max)(8.0, (codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 9.5) - 1.5);
    m_sourceBadge->setStyleSheet(QStringLiteral(
        "QLabel#memSourceBadge { color: %1; border: 1px solid %2; border-radius: 2px; "
        "padding: 1px 6px; font-family: %3; font-size: %4pt; font-weight: 600; }")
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
    m_lastDiffBaselineData = prevForDiff;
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

/** @brief Renders the visual diff output between two MPI ranks into the tabbed diff view. */
void MemView::displayMemoryDiff(const gridlock::core::hpc::CompareResult& result, void* remoteAddr) {
    MemoryDiffBatchResult batch;
    batch.scope = MemoryCompareScope::Ranks;
    batch.expression = QStringLiteral("0x%1").arg(reinterpret_cast<uintptr_t>(remoteAddr), 0, 16);
    batch.requestedLength = static_cast<int>(result.baselineBuffer.size());
    batch.baseline.rank = m_baselineRankBox ? m_baselineRankBox->value() : 0;
    batch.baseline.label = QStringLiteral("Rank %1").arg(batch.baseline.rank);
    batch.baseline.resolvedAddress = reinterpret_cast<uintptr_t>(remoteAddr);
    batch.baseline.isBaseline = true;

    MemoryDiffTargetEntry tgt;
    tgt.rank = m_targetRankBox ? m_targetRankBox->value() : 1;
    tgt.label = QStringLiteral("Rank %1").arg(tgt.rank);
    tgt.resolvedAddress = reinterpret_cast<uintptr_t>(remoteAddr);
    if (!result.success) {
        batch.baseline.error = QStringLiteral("Failed to read baseline memory");
        tgt.error = QStringLiteral("Failed to read target memory");
    } else {
        batch.baseline.bytes = QByteArray(reinterpret_cast<const char*>(result.baselineBuffer.data()),
                                          static_cast<qsizetype>(result.baselineBuffer.size()));
        tgt.bytes = QByteArray(reinterpret_cast<const char*>(result.targetBuffer.data()),
                               static_cast<qsizetype>(result.targetBuffer.size()));
    }
    batch.targets.append(std::move(tgt));
    displayTabbedMemoryDiff(batch);
}

QString MemView::formatDiffTabHtml(const MemoryDiffTargetEntry& baseline,
                                   const MemoryDiffTargetEntry& target,
                                   int* diffCountOut) const {
    if (diffCountOut) *diffCountOut = 0;
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const ThemeColors& tc = m_themeColors;
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const double codePt = (std::max)(8.5, codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 10.0);
    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString diffBg = tc.diffBadgeBg.isValid() ? tc.diffBadgeBg.name() : pal.errorHex;
    const QString diffFg = tc.diffBadgeFg.isValid() ? tc.diffBadgeFg.name() : pal.contrastTextFor(diffBg);
    const QString offsetHex = tc.addressFg.isValid() ? tc.addressFg.name() : (pal.isDark ? pal.successHex : pal.infoHex);
    const QString zeroHex = tc.zeroByteFg.isValid() ? tc.zeroByteFg.name() : pal.mutedTextHex;
    const QString textHex = tc.hexByteFg.isValid() ? tc.hexByteFg.name() : pal.textHex;
    const QString mutedHex = tc.headerFg.isValid() ? tc.headerFg.name() : pal.mutedTextHex;
    const QString errHex = tc.changedDiffFg.isValid() ? tc.changedDiffFg.name() : pal.errorHex;

    if (!target.error.isEmpty()) {
        return QStringLiteral(
            "<div style=\"font-family: %1; font-size: %2pt; padding: 10px; color: %3; "
            "border: 1px solid %4; border-radius: 4px; background: %5;\">"
            "<b>%6</b>: %7</div>")
            .arg(codeStack, QString::number(codePt, 'f', 1), errHex, errHex,
                 pal.surfaceHex, target.label.toHtmlEscaped(), target.error.toHtmlEscaped());
    }

    const int typeIdx = m_typeBox ? m_typeBox->currentIndex() : 4;
    const QByteArray& baseBytes = baseline.bytes;
    const QByteArray& tgtBytes = target.bytes;
    const int n = tgtBytes.size();

    QString html = QStringLiteral("<pre style=\"font-family: %1; font-size: %2pt; margin: 4px;\">")
                       .arg(codeStack, QString::number(codePt, 'f', 1));
    html += QStringLiteral("<span style=\"color: %1;\">%2 @ 0x%3 (%4 bytes)</span>\n")
                .arg(pal.mutedTextHex, target.label.toHtmlEscaped())
                .arg(target.resolvedAddress, 0, 16)
                .arg(n);

    if (target.isBaseline) {
        if (typeIdx == 0 || typeIdx == 1 || typeIdx == 2 || typeIdx == 3) {
            const int stride = (typeIdx == 0 || typeIdx == 1) ? 4 : 8;
            html += QStringLiteral("<span style=\"color: %1;\">OFFSET       VALUE (%2)</span>\n")
                        .arg(pal.mutedTextHex, m_typeBox ? m_typeBox->currentText().toHtmlEscaped() : QStringLiteral("Bytes"));
            for (int off = 0; off + stride <= n; off += stride) {
                QString valStr;
                if (typeIdx == 0) {
                    int32_t v = 0; std::memcpy(&v, tgtBytes.constData() + off, sizeof(v));
                    valStr = QString::number(v);
                } else if (typeIdx == 1) {
                    float v = 0.0f; std::memcpy(&v, tgtBytes.constData() + off, sizeof(v));
                    valStr = QString::number(v, 'g', 7);
                } else if (typeIdx == 2) {
                    double v = 0.0; std::memcpy(&v, tgtBytes.constData() + off, sizeof(v));
                    valStr = QString::number(v, 'g', 12);
                } else {
                    uint64_t v = 0; std::memcpy(&v, tgtBytes.constData() + off, sizeof(v));
                    valStr = QStringLiteral("0x%1").arg(v, 16, 16, QChar('0')).toUpper();
                }
                html += QStringLiteral("<span style=\"color: %1;\">+0x%2</span>  <span style=\"color: %3;\">%4</span>\n")
                            .arg(offsetHex)
                            .arg(off, 4, 16, QChar('0')).toUpper()
                            .arg(pal.textHex, valStr.toHtmlEscaped());
            }
        } else {
            html += QStringLiteral("<span style=\"color: %1;\">OFFSET       BYTES</span>\n").arg(pal.mutedTextHex);
            for (int off = 0; off < n; off += 16) {
                html += QStringLiteral("<span style=\"color: %1;\">+0x%2</span>  ")
                            .arg(offsetHex).arg(off, 4, 16, QChar('0')).toUpper();
                for (int j = 0; j < 16 && off + j < n; ++j) {
                    const uint8_t b = static_cast<uint8_t>(tgtBytes[off + j]);
                    html += QStringLiteral("<span style=\"color: %1;\">%2</span> ")
                                .arg(b == 0 ? zeroHex : textHex)
                                .arg(b, 2, 16, QChar('0')).toUpper();
                }
                html += QLatin1Char('\n');
            }
        }
        html += QStringLiteral("</pre>");
        return html;
    }

    int diffCount = 0;
    const bool hasBase = baseline.ok();
    if (typeIdx == 0 || typeIdx == 1 || typeIdx == 2 || typeIdx == 3) {
        const int stride = (typeIdx == 0 || typeIdx == 1) ? 4 : 8;
        const QString typeLabel = m_typeBox ? m_typeBox->currentText().toHtmlEscaped() : QStringLiteral("Word");
        html += QStringLiteral("<span style=\"color: %1;\">OFFSET       BASELINE (%2)            TARGET (%2)</span>\n")
                    .arg(pal.mutedTextHex, typeLabel);
        for (int off = 0; off + stride <= n; off += stride) {
            const bool baseAvail = hasBase && off + stride <= baseBytes.size();
            const bool differs = baseAvail && (std::memcmp(baseBytes.constData() + off, tgtBytes.constData() + off, static_cast<size_t>(stride)) != 0);
            if (differs) ++diffCount;
            auto fmtElem = [typeIdx](const char* ptr) -> QString {
                if (typeIdx == 0) { int32_t v = 0; std::memcpy(&v, ptr, sizeof(v)); return QString::number(v); }
                if (typeIdx == 1) { float v = 0.0f; std::memcpy(&v, ptr, sizeof(v)); return QString::number(v, 'g', 7); }
                if (typeIdx == 2) { double v = 0.0; std::memcpy(&v, ptr, sizeof(v)); return QString::number(v, 'g', 12); }
                uint64_t v = 0; std::memcpy(&v, ptr, sizeof(v));
                return QStringLiteral("0x%1").arg(v, 16, 16, QChar('0')).toUpper();
            };
            const QString bStr = baseAvail ? fmtElem(baseBytes.constData() + off).leftJustified(24) : QStringLiteral("(n/a)").leftJustified(24);
            const QString tStr = fmtElem(tgtBytes.constData() + off);
            html += QStringLiteral("<span style=\"color: %1;\">+0x%2</span>  ").arg(offsetHex).arg(off, 4, 16, QChar('0')).toUpper();
            if (differs) {
                html += QStringLiteral("<span style=\"color: %1;\">%2</span> <span style=\"background: %3; color: %4; font-weight: bold; padding: 0 3px;\">%5</span>\n")
                            .arg(pal.mutedTextHex, bStr.toHtmlEscaped(), diffBg, diffFg, tStr.toHtmlEscaped());
            } else {
                html += QStringLiteral("<span style=\"color: %1;\">%2</span> <span style=\"color: %3;\">%4</span>\n")
                            .arg(pal.mutedTextHex, bStr.toHtmlEscaped(), pal.textHex, tStr.toHtmlEscaped());
            }
        }
    } else {
        html += QStringLiteral("<span style=\"color: %1;\">OFFSET       BASELINE (8B)              | TARGET (8B)</span>\n")
                    .arg(pal.mutedTextHex);
        for (int off = 0; off < n; off += 8) {
            html += QStringLiteral("<span style=\"color: %1;\">+0x%2</span>  ")
                        .arg(offsetHex).arg(off, 4, 16, QChar('0')).toUpper();
            QString basePart;
            QString tgtPart;
            for (int j = 0; j < 8; ++j) {
                if (off + j < n) {
                    const uint8_t tb = static_cast<uint8_t>(tgtBytes[off + j]);
                    const bool baseAvail = hasBase && (off + j < baseBytes.size());
                    const uint8_t bb = baseAvail ? static_cast<uint8_t>(baseBytes[off + j]) : 0;
                    const bool differs = baseAvail && (bb != tb);
                    if (differs) ++diffCount;
                    const QString bHex = baseAvail ? QStringLiteral("%1").arg(bb, 2, 16, QChar('0')).toUpper() : QStringLiteral("--");
                    const QString tHex = QStringLiteral("%1").arg(tb, 2, 16, QChar('0')).toUpper();
                    basePart += QStringLiteral("<span style=\"color: %1;\">%2</span> ")
                                    .arg(differs ? textHex : mutedHex, bHex);
                    if (differs) {
                        tgtPart += QStringLiteral("<span style=\"background: %1; color: %2; font-weight: bold;\">%3</span> ")
                                       .arg(diffBg, diffFg, tHex);
                    } else {
                        tgtPart += QStringLiteral("<span style=\"color: %1;\">%2</span> ")
                                       .arg(tb == 0 ? zeroHex : textHex, tHex);
                    }
                } else {
                    basePart += QStringLiteral("   ");
                    tgtPart += QStringLiteral("   ");
                }
            }
            html += basePart + QStringLiteral(" | ") + tgtPart + QLatin1Char('\n');
        }
    }
    html += QStringLiteral("</pre>");
    if (diffCountOut) *diffCountOut = diffCount;
    return html;
}

void MemView::displayTabbedMemoryDiff(const MemoryDiffBatchResult& batch) {
    m_lastDiffBatch = batch;
    m_hasDiffBatch = true;
    if (batch.baseline.resolvedAddress != 0ULL) {
        m_currentBaseAddress = batch.baseline.resolvedAddress;
    }
    if (batch.baseline.ok()) {
        m_previousRawData = batch.baseline.bytes;
    }
    if (!batch.targets.isEmpty() && batch.targets.first().ok()) {
        m_lastRawData = batch.targets.first().bytes;
    }
    if (m_diffModeBtn) m_diffModeBtn->setChecked(true);
    if (m_hexModeBtn) m_hexModeBtn->setChecked(false);
    if (m_mapModeBtn) m_mapModeBtn->setChecked(false);
    setHexControlsVisible(true);
    if (m_viewStack) m_viewStack->setCurrentIndex(2);
    rerenderTabbedDiff();
}

void MemView::rerenderTabbedDiff() {
    if (!m_diffTabWidget || !m_hasDiffBatch) return;
    const int prevTabIdx = m_diffTabWidget->currentIndex();
    while (m_diffTabWidget->count() > 0) {
        QWidget* page = m_diffTabWidget->widget(0);
        m_diffTabWidget->removeTab(0);
        if (page) page->deleteLater();
    }

    const auto pal = gridlock::core::ThemeManager::activePalette();
    auto makeTabEdit = [&]() {
        auto* edit = new QTextEdit(m_diffTabWidget);
        edit->setReadOnly(true);
        edit->setFrameShape(QFrame::NoFrame);
        edit->setFont(gridlock::core::ThemeManager::codeFont());
        QPalette ep = edit->palette();
        ep.setColor(QPalette::Base, QColor(pal.canvasHex));
        ep.setColor(QPalette::Text, QColor(pal.textHex));
        edit->setPalette(ep);
        return edit;
    };

    // Pinned Baseline tab (index 0).
    QTextEdit* baseEdit = makeTabEdit();
    baseEdit->setHtml(formatDiffTabHtml(m_lastDiffBatch.baseline, m_lastDiffBatch.baseline, nullptr));
    const QString baseTitle = m_lastDiffBatch.baseline.error.isEmpty()
                                  ? QStringLiteral("Baseline: %1").arg(m_lastDiffBatch.baseline.label)
                                  : QStringLiteral("Baseline: %1 (%2)").arg(m_lastDiffBatch.baseline.label, m_lastDiffBatch.baseline.error);
    m_diffTabWidget->addTab(baseEdit, baseTitle);

    int totalDiffs = 0;
    for (const auto& target : m_lastDiffBatch.targets) {
        int diffCount = 0;
        QTextEdit* tgtEdit = makeTabEdit();
        tgtEdit->setHtml(formatDiffTabHtml(m_lastDiffBatch.baseline, target, &diffCount));
        totalDiffs += diffCount;
        QString title;
        if (!target.error.isEmpty()) {
            title = QStringLiteral("%1 (%2)").arg(target.label, target.error);
        } else if (diffCount == 0) {
            title = QStringLiteral("%1 (identical)").arg(target.label);
        } else {
            title = QStringLiteral("%1 (%2 diffs)").arg(target.label).arg(diffCount);
        }
        m_diffTabWidget->addTab(tgtEdit, title);
    }
    m_changedByteCount = totalDiffs;

    if (prevTabIdx >= 0 && prevTabIdx < m_diffTabWidget->count()) {
        m_diffTabWidget->setCurrentIndex(prevTabIdx);
    } else if (m_diffTabWidget->count() > 1) {
        m_diffTabWidget->setCurrentIndex(1);
    }
}

void MemView::ensureDiffEmptyStateTab() {
    if (!m_diffTabWidget || m_hasDiffBatch) return;
    while (m_diffTabWidget->count() > 0) {
        QWidget* page = m_diffTabWidget->widget(0);
        m_diffTabWidget->removeTab(0);
        if (page) page->deleteLater();
    }
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QString uiPt = QString::number((std::max)(8.5, uiF.pointSizeF()), 'f', 1);
    auto* emptyLabel = new QLabel(
        tr("No rank or thread comparison yet.\nEnter an address and click Diff Ranks to compare memory across ranks or threads."),
        m_diffTabWidget);
    emptyLabel->setObjectName(QStringLiteral("memDiffEmptyStateLabel"));
    emptyLabel->setAlignment(Qt::AlignCenter);
    emptyLabel->setWordWrap(true);
    emptyLabel->setFont(uiF);
    emptyLabel->setStyleSheet(QStringLiteral(
        "QLabel#memDiffEmptyStateLabel { background-color: %1; color: %2; padding: 16px; font-size: %3pt; }")
                                  .arg(pal.canvasHex, pal.mutedTextHex, uiPt));
    m_diffTabWidget->addTab(emptyLabel, tr("Rank Diff"));
}

/** @brief Generates HTML-formatted hex dump with offset headers, syntax colors, patches, and mutation diffs. */
QString MemView::formatHexDumpHtml(uint64_t startAddress, const QByteArray& currentData, const QByteArray& prevData) {
    if (!m_themeColors.canvasBg.isValid()) refreshThemeColorCache();
    const bool isDark = gridlock::core::ThemeManager::instance().isDarkMode();
    const QString headerColor = m_themeColors.headerFg.name();
    const QString offsetColor = m_themeColors.addressFg.name();
    const QString zeroColor = m_themeColors.zeroByteFg.name();
    const QString hexColor = m_themeColors.hexByteFg.name();
    const QString asciiColor = m_themeColors.asciiFg.name();
    const QString patchColor = m_themeColors.patchedFg.name();
    const QString mutatedColor = m_themeColors.changedDiffFg.name();
    const QString overlayBannerColor = m_themeColors.overlayBannerFg.name();
    const QString overlayFieldColor = m_themeColors.overlayFieldFg.name();
    const QString overlayTypeColor = m_themeColors.overlayTypeFg.name();
    const QString overlayValueColor = m_themeColors.overlayValueFg.name();
    const QString overlayPaddingColor = m_themeColors.overlayPaddingFg.name();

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
                else if (mutated) html += QStringLiteral("<span style=\"color: %1; font-weight: bold;\">%2</span> ").arg(mutatedColor, byteStr);
                else if (b == 0x00) html += QStringLiteral("<span style=\"color: %1;\">%2</span> ").arg(zeroColor, byteStr);
                else html += isDark ? QStringLiteral("<span style=\"color: %1;\">%2</span> ").arg(hexColor, byteStr)
                                    : QStringLiteral("<span style=\"color: %1; font-weight: 500;\">%2</span> ").arg(hexColor, byteStr);

                const char c = static_cast<char>(b);
                if (c >= 32 && c <= 126) {
                    const QString escaped = QString(QChar(c)).toHtmlEscaped();
                    if (isPatched) asciiPart += QStringLiteral("<span style=\"color: %1; font-weight: bold;\">%2</span>").arg(patchColor, escaped);
                    else if (mutated) asciiPart += QStringLiteral("<span style=\"color: %1; font-weight: bold;\">%2</span>").arg(mutatedColor, escaped);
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
                                   .arg(overlayPaddingColor,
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
                                   .arg(overlayFieldColor,
                                        entry.name.toHtmlEscaped(),
                                        overlayTypeColor,
                                        entry.typeName.toHtmlEscaped(),
                                        overlayValueColor,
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
                                   .arg(overlayBannerColor,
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
        m_dumpEdit->setHtml(formatHexDumpHtml(m_currentBaseAddress, m_lastRawData, m_lastDiffBaselineData));
    }
}

void MemView::clearTypedStructOverlay() {
    m_hasTypedOverlay = false;
    m_typedOverlay = {};
    if (m_dumpEdit && !m_lastRawData.isEmpty()) {
        m_dumpEdit->setHtml(formatHexDumpHtml(m_currentBaseAddress, m_lastRawData, m_lastDiffBaselineData));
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
    return m_themeColors.hexByteFg.isValid()
               ? m_themeColors.hexByteFg
               : QColor(gridlock::core::ThemeManager::activePalette().textHex);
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
    refreshThemeColorCache();
    if (m_dumpEdit) {
        QPalette p = m_dumpEdit->palette();
        p.setColor(QPalette::Base, m_themeColors.canvasBg);
        p.setColor(QPalette::Window, m_themeColors.canvasBg);
        p.setColor(QPalette::Text, m_themeColors.hexByteFg);
        p.setColor(QPalette::PlaceholderText, m_themeColors.placeholderFg);
        m_dumpEdit->setPalette(p);
        m_dumpEdit->setFont(gridlock::core::ThemeManager::codeFont());
        m_dumpEdit->setStyleSheet(QStringLiteral(
            "QTextEdit#cutterHexDumpEdit { background-color: %1; color: %2; border: none; font-family: %3; }")
            .arg(m_themeColors.canvasBg.name(), m_themeColors.hexByteFg.name(),
                 gridlock::core::ThemeManager::codeFontCssStack()));
        if (m_dumpEdit->viewport()) {
            QPalette vp = m_dumpEdit->viewport()->palette();
            vp.setColor(QPalette::Base, m_themeColors.canvasBg);
            vp.setColor(QPalette::Window, m_themeColors.canvasBg);
            vp.setColor(QPalette::Text, m_themeColors.hexByteFg);
            vp.setColor(QPalette::PlaceholderText, m_themeColors.placeholderFg);
            m_dumpEdit->viewport()->setPalette(vp);
            m_dumpEdit->viewport()->setAutoFillBackground(true);
        }
        if (!m_lastRawData.isEmpty()) {
            m_dumpEdit->setHtml(formatHexDumpHtml(m_currentBaseAddress, m_lastRawData, m_lastDiffBaselineData));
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
        "#cutterMemHeader QLineEdit:focus, #cutterMemHeader QSpinBox:focus, #cutterMemHeader QComboBox:focus, "
        "#cutterMemHexToolbar QLineEdit:focus, #cutterMemHexToolbar QSpinBox:focus, #cutterMemHexToolbar QComboBox:focus { "
        "border: 1.5px solid %5; } "
        "#cutterMemHeader QLineEdit:disabled, #cutterMemHeader QSpinBox:disabled, #cutterMemHeader QComboBox:disabled, "
        "#cutterMemHexToolbar QLineEdit:disabled, #cutterMemHexToolbar QSpinBox:disabled, #cutterMemHexToolbar QComboBox:disabled { "
        "background-color: %10; color: %11; border: 1px solid %2; } "
        "#cutterMemHeader QPushButton, #cutterMemHexToolbar QPushButton { padding: 1px 8px; min-height: %7px; "
        "background-color: %1; color: %3; border: 1px solid %2; border-radius: 2px; font-size: %8pt; font-weight: 400; } "
        "#cutterMemHeader QPushButton:hover, #cutterMemHexToolbar QPushButton:hover { background-color: %9; color: %3; } "
        "#cutterMemHeader QPushButton:focus, #cutterMemHexToolbar QPushButton:focus { border: 1.5px solid %5; outline: none; } "
        "#cutterMemHeader QPushButton:checked, #cutterMemHexToolbar QPushButton:checked { background-color: %5; color: %6; border: 1px solid %5; font-weight: 600; } "
        "#cutterMemHeader QPushButton:disabled, #cutterMemHexToolbar QPushButton:disabled { background-color: %10; color: %11; border: 1px solid %2; } "
        "#cutterMemHeader QToolButton#memPopOutBtn { background-color: transparent; color: %3; border: 1px solid transparent; border-radius: 3px; min-height: %7px; min-width: %7px; padding: 1px 4px; } "
        "#cutterMemHeader QToolButton#memPopOutBtn:hover { background-color: %9; border-color: %5; } "
        "#cutterMemHeader QToolButton#memPopOutBtn:focus { border: 1.5px solid %5; outline: none; }")
        .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex, pal.accentTextHex)
        .arg(ctrlH - 2)
        .arg(uiPtStr, pal.hoverHex, pal.disabledBgHex, pal.disabledTextHex);
    if (QWidget* headerBar = m_headerBar ? m_headerBar : findChild<QWidget*>(QStringLiteral("cutterMemHeader"))) {
        headerBar->setMinimumHeight(ctrlH + 6);
        headerBar->setMaximumHeight(QWIDGETSIZE_MAX);
        headerBar->setStyleSheet(barQss);
    }
    if (QWidget* hexBar = findChild<QWidget*>(QStringLiteral("cutterMemHexToolbar"))) {
        hexBar->setStyleSheet(barQss);
    }
    if (m_diffTabWidget) {
        m_diffTabWidget->setStyleSheet(QStringLiteral(
            "QTabWidget#memDiffTabWidget::pane { background-color: %1; border: none; border-top: 1px solid %2; } "
            "QTabWidget#memDiffTabWidget QTabBar { background-color: %3; } "
            "QTabWidget#memDiffTabWidget QTabBar::tab { background-color: %3; color: %4; border: none; "
            "border-right: 1px solid %2; padding: 4px 10px; min-height: %7px; font-size: %8pt; font-weight: 400; } "
            "QTabWidget#memDiffTabWidget QTabBar::tab:selected { background-color: %1; color: %5; border-bottom: 2px solid %6; font-weight: 600; } "
            "QTabWidget#memDiffTabWidget QTabBar::tab:hover:!selected { background-color: %9; color: %5; } "
            "QTabWidget#memDiffTabWidget QTabBar::tab:focus { border: 1.5px solid %6; outline: none; }")
            .arg(pal.canvasHex, pal.borderHex, pal.headerHex, pal.mutedTextHex, pal.textHex, pal.accentHex)
            .arg(ctrlH)
            .arg(uiPtStr, pal.hoverHex));
    }
    QFont boldUiFont = uiF;
    boldUiFont.setBold(true);
    const QFontMetrics boldFm(boldUiFont);
    for (QPushButton* btn : {m_hexModeBtn, m_mapModeBtn, m_diffModeBtn, m_readBtn, m_exportBtn, m_pinRankBtn, m_diffBtn}) {
        if (!btn) continue;
        const int textW = (std::max)(boldFm.horizontalAdvance(btn->text()), boldFm.horizontalAdvance(btn->text().toUpper()));
        btn->setMinimumWidth(textW + 20);
        btn->setMinimumHeight(ctrlH);
        btn->setMaximumHeight(QWIDGETSIZE_MAX);
    }
    DetachablePaneHost::syncPopOutButtonVisuals(m_popOutBtn, m_isPoppedOut, paneTitle());
    if (m_sourceBadge) {
        m_sourceBadge->setMinimumHeight(ctrlH);
        m_sourceBadge->setMaximumHeight(QWIDGETSIZE_MAX);
        setSourceModeLabel(m_sourceBadge->text());
    }
    if (m_profilerWidget) m_profilerWidget->reloadStyle();
    if (m_hasDiffBatch) {
        rerenderTabbedDiff();
    } else {
        ensureDiffEmptyStateTab();
    }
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
