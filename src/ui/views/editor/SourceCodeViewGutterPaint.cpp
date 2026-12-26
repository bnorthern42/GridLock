/**
 * @file SourceCodeViewGutterPaint.cpp
 * @brief Gutter painting, rank badge metrics, and code folding implementation for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"

#include "QtAwesome.h"

#include <algorithm>
#include <cmath>
#include <map>

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>

#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"

namespace gridlock::ui {

namespace {

bool isGutterDarkTheme() {
    return (qApp && qApp->property("gridlock_dark_mode").isValid())
               ? qApp->property("gridlock_dark_mode").toBool()
               : true;
}

QStringList activeGutterSwatches() {
    if (qApp && qApp->property("gridlock_swatch_colors").isValid()) {
        const QStringList sw = qApp->property("gridlock_swatch_colors").toStringList();
        if (sw.size() >= 5) return sw;
    }
    return core::ThemeManager::themeSwatchColors(
        isGutterDarkTheme() ? QStringLiteral("gridlock_slate") : QStringLiteral("daylight_light"));
}

QColor resolveSignTokenColor(const QString& rawToken, const core::ThemeManager::ThemePalette& pal) {
    const QString tok = rawToken.trimmed().toLower();
    if (tok == QStringLiteral("error")) return QColor(pal.errorHex);
    if (tok == QStringLiteral("warning") || tok == QStringLiteral("warn")) return QColor(pal.warningHex);
    if (tok == QStringLiteral("success") || tok == QStringLiteral("ok")) return QColor(pal.successHex);
    if (tok == QStringLiteral("info")) return QColor(pal.infoHex);
    if (tok == QStringLiteral("muted") || tok == QStringLiteral("comment")) return QColor(pal.mutedTextHex);
    return (!rawToken.isEmpty() && QColor::isValidColorName(rawToken)) ? QColor(rawToken) : QColor(pal.accentHex);
}

}  // namespace

SourceRankBadgeMetrics computeRankBadgeMetrics(const QFont& baseFont,
                                               const std::vector<editor::RankLocation>& locs) {
    SourceRankBadgeMetrics m;
    m.font = baseFont;
    m.font.setBold(true);
    if (baseFont.pointSizeF() > 0.0) {
        m.font.setPointSizeF((std::max)(7.0, baseFont.pointSizeF() * 0.72));
    } else if (baseFont.pixelSize() > 0) {
        m.font.setPixelSize((std::max)(8, static_cast<int>(std::round(baseFont.pixelSize() * 0.72))));
    }
    if (locs.empty()) return m;
    std::map<size_t, std::pair<int, int>> byLine;
    for (const auto& rl : locs) {
        auto [it, ins] = byLine.try_emplace(rl.line, std::make_pair(rl.rank_id, 1));
        if (!ins) {
            it->second.first = (std::min)(it->second.first, rl.rank_id);
            ++it->second.second;
        }
    }
    const QFontMetricsF fm(m.font);
    qreal maxW = 0.0;
    for (const auto& [ln, st] : byLine) {
        const QString lbl = (st.second > 1)
                                ? QStringLiteral("R%1+%2").arg(st.first).arg(st.second - 1)
                                : QStringLiteral("R%1").arg(st.first);
        maxW = (std::max)(maxW, fm.horizontalAdvance(lbl));
    }
    m.laneW = (std::max)(28, static_cast<int>(std::ceil(maxW)) + 10);
    m.pillH = (std::max)(12.0, std::ceil(fm.height()) + 2.0);
    return m;
}

void SourceCodeView::lineNumberAreaPaintEvent(QPaintEvent* event) {
    if (!m_lineNumberArea || !m_editorViewport) return;
    QPainter painter(m_lineNumberArea);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const core::git::GutterLaneGeometry lanes = gutterLaneGeometry();
    const int gutterW = m_lineNumberArea->width();
    const int iconLaneW = lanes.iconWidth;
    const QFont baseGutterFont = painter.font();

    const bool isDark = isGutterDarkTheme();
    const QStringList sw = activeGutterSwatches();
    painter.fillRect(event->rect(), QColor(sw.value(0, isDark ? QStringLiteral("#16181d") : QStringLiteral("#f5f6f8"))));
    painter.setPen(QColor(sw.value(2, isDark ? QStringLiteral("#252932") : QStringLiteral("#d0d4dc"))));
    if (lanes.blameWidth > 0) {
        painter.drawLine(lanes.blameLeft + lanes.blameWidth - 1, event->rect().top(),
                         lanes.blameLeft + lanes.blameWidth - 1, event->rect().bottom());
    }
    painter.drawLine(gutterW - 1, event->rect().top(), gutterW - 1, event->rect().bottom());
    if (m_lineNumberArea->isResizingGutter() || m_lineNumberArea->isResizeHandleHovered()) {
        QColor handleCol(core::ThemeManager::activePalette().accentHex);
        handleCol.setAlpha(m_lineNumberArea->isResizingGutter() ? 220 : 140);
        painter.fillRect(QRect(gutterW - 2, event->rect().top(), 2, event->rect().height()), handleCol);
    }

    const qreal lh = m_editorViewport->layout_cache().line_height();
    const qreal topPad = m_editorViewport->top_padding_px();
    const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    const size_t firstLn = m_editorViewport->first_visible_line();
    const size_t lastLn = m_editorViewport->last_visible_line();
    const auto gutterThemePal = core::ThemeManager::activePalette();

    QHash<int, core::plugins::ExtmarkRecord> signByLine;
    if (m_pluginBridge && m_bufferId != 0u) {
        for (const auto& ext : m_pluginBridge->bufferStore()->extmarksInRange(
                 m_bufferId, static_cast<uint32_t>(firstLn + 1), static_cast<uint32_t>(std::max<size_t>(firstLn + 1, lastLn + 1)))) {
            if (!ext.signText.isEmpty()) signByLine.insert(static_cast<int>(ext.line), ext);
        }
    }

    struct RankSummary { int lead = 0; int count = 0; bool active = false; };
    std::map<int, RankSummary> ranksByLine;
    const auto rankLocs = rank_locations();
    for (const auto& rl : rankLocs) {
        const int ln1 = static_cast<int>(rl.line) + 1;
        auto [it, inserted] = ranksByLine.try_emplace(ln1, RankSummary{rl.rank_id, 1, rl.is_active_rank});
        if (!inserted) { it->second.lead = (std::min)(it->second.lead, rl.rank_id); ++it->second.count; it->second.active = it->second.active || rl.is_active_rank; }
    }
    const SourceRankBadgeMetrics rankMetrics = computeRankBadgeMetrics(baseGutterFont, rankLocs);
    const int rankLaneW = rankMetrics.laneW;
    const int firstLineOne = static_cast<int>(firstLn) + 1;
    const int lastLineOne = static_cast<int>((std::min)(lastLn, m_engine.line_count() > 0 ? m_engine.line_count() - 1 : 0)) + 1;
    const QHash<int, QVector<GutterEventMarker>> markersByLine = gutterEventMarkersByLine(firstLineOne, lastLineOne);
    const QHash<int, GitLineState> gitByLine = gitLineStatesByLine();
    const bool useRelativeNums = m_lineNumberArea->relativeLineNumbers();
    const int cursorLineOne = currentLineNumber();

    for (size_t ln = firstLn; ln <= lastLn && ln < m_engine.line_count(); ++ln) {
        if (!isLineVisible(static_cast<int>(ln) + 1)) continue;
        const size_t visRow = m_editorViewport->buffer_line_to_visual_row(ln);
        const int top = static_cast<int>(std::round(topPad + static_cast<qreal>(visRow) * lh)) - scrollY;
        const int rowH = (std::max)(14, static_cast<int>(std::round(lh)));
        if (top > event->rect().bottom() || top + rowH < event->rect().top()) continue;

        const int lineOneBased = static_cast<int>(ln) + 1;
        const qreal cx = lanes.iconLeft + iconLaneW * 0.5, cy = top + rowH * 0.5;
        const bool isHovered = (lineOneBased == m_hoveredGutterLine);
        painter.setBrush(Qt::NoBrush); painter.setPen(Qt::NoPen);

        if (lanes.blameWidth > 0) {
            if (const auto bit = m_gitBlameByLine.constFind(lineOneBased); bit != m_gitBlameByLine.constEnd()) {
                const bool sameGroup = !m_hoveredBlameHash.isEmpty() && bit->fullHash == m_hoveredBlameHash;
                QColor heatTint(gutterThemePal.accentHex);
                heatTint.setAlpha(sameGroup ? 64 : (10 + bit->ageBucket * 9));
                painter.fillRect(QRect(lanes.blameLeft, top, lanes.blameWidth - 1, rowH), heatTint);
                QFont bf = baseGutterFont;
                bf.setPointSize((std::max)(7, baseGutterFont.pointSize() - 1));
                painter.setFont(bf);
                painter.setPen(QColor(sameGroup ? gutterThemePal.textHex : gutterThemePal.mutedTextHex));
                const QString cellText = QStringLiteral("%1  %2").arg(bit->formattedDate, bit->authorLastName.left(10));
                painter.drawText(QRect(lanes.blameLeft + 6, top, lanes.blameWidth - 10, rowH),
                                 Qt::AlignLeft | Qt::AlignVCenter, cellText);
            }
        }

        const bool isDragTarget = m_draggingExecutionPc && (lineOneBased == m_dragTargetLine);
        if (isDragTarget) {
            painter.fillRect(QRect(0, top, gutterW - 1, rowH), QColor(245, 158, 11, 56));
            painter.setPen(QPen(QColor(245, 158, 11, 220), 1.5, Qt::DashLine));
            painter.drawLine(0, top, gutterW - 1, top); painter.setPen(Qt::NoPen);
        } else if (isHovered) {
            painter.fillRect(QRect(0, top, gutterW - 1, rowH), QColor(82, 139, 255, 36));
        }

        const int bpRank = breakpointRankFilterForLine(lineOneBased);
        const QColor bpColor = colorForRankBreakpoint(bpRank);
        const QVector<GutterEventMarker> lineMarkers = markersByLine.value(lineOneBased);
        bool hasTp = false;
        for (const auto& lm : lineMarkers) {
            if (lm.type == core::execution::EventPointType::Timepoint) { hasTp = true; break; }
        }
        if (isDragTarget) {
            QPainterPath chev; chev.moveTo(cx - 3.6, cy - 4.5); chev.lineTo(cx + 4.6, cy); chev.lineTo(cx - 3.6, cy + 4.5); chev.lineTo(cx - 1.7, cy); chev.closeSubpath();
            painter.setPen(QPen(QColor("#fbbf24"), 1.1)); painter.setBrush(QColor(245, 158, 11, 185)); painter.drawPath(chev);
        } else if (!lineMarkers.isEmpty()) {
            painter.save();
            painter.translate(lanes.iconLeft, 0);
            (void)paintGutterEventMarkerRow(painter, lineMarkers, iconLaneW, cy, baseGutterFont);
            painter.restore();
            if (lineOneBased == m_executionLine) {
                painter.fillRect(QRect(gutterW - 3, top, 2, rowH), QColor(gutterThemePal.successHex));
            }
        } else {
            const GutterMarkerState markerKind = (lineOneBased == m_executionLine)
                ? GutterMarkerState::ExecutionPc
                : (isHovered ? GutterMarkerState::HoverPreview : GutterMarkerState::None);
            switch (markerKind) {
                case GutterMarkerState::HoverPreview: {
                    QColor ring(gutterThemePal.isDark ? QStringLiteral("#F8FAFC") : QStringLiteral("#1E293B"));
                    ring.setAlpha(160);
                    QColor fill(gutterThemePal.accentHex); fill.setAlpha(96);
                    painter.setPen(QPen(ring, 1.0)); painter.setBrush(fill);
                    painter.drawEllipse(QPointF(cx, cy), 4.8, 4.8);
                    break;
                }
                case GutterMarkerState::ExecutionPc: {
                    QPainterPath chev; chev.moveTo(cx - 3.6, cy - 4.5); chev.lineTo(cx + 4.6, cy); chev.lineTo(cx - 3.6, cy + 4.5); chev.lineTo(cx - 1.7, cy); chev.closeSubpath();
                    const QColor pcCol(gutterThemePal.successHex);
                    painter.setPen(QPen(pcCol.darker(gutterThemePal.isDark ? 85 : 120), 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); painter.setBrush(pcCol); painter.drawPath(chev);
                    painter.fillRect(QRect(gutterW - 3, top, 2, rowH), pcCol);
                    break;
                }
                default:
                    if (const auto sit = signByLine.constFind(lineOneBased); sit != signByLine.constEnd()) {
                        QFont sFont = baseGutterFont; sFont.setBold(true); sFont.setPointSize((std::max)(7, baseGutterFont.pointSize() - 2));
                        painter.setFont(sFont); painter.setPen(resolveSignTokenColor(sit->signHlToken, gutterThemePal));
                        painter.drawText(QRectF(lanes.iconLeft + 1.0, top, iconLaneW, rowH), Qt::AlignCenter, sit->signText.left(2));
                    }
                    break;
            }
        }

        if (const auto rit = ranksByLine.find(lineOneBased); rit != ranksByLine.end()) {
            const QString label = (rit->second.count > 1) ? QStringLiteral("R%1+%2").arg(rit->second.lead).arg(rit->second.count - 1) : QStringLiteral("R%1").arg(rit->second.lead);
            const qreal pillH = (std::min)(static_cast<qreal>(rowH) - 2.0, rankMetrics.pillH);
            const QRectF pillRect(lanes.rankLeft + 1.0, cy - pillH * 0.5, rankLaneW - 3.0, pillH);
            const QString bgHex = rit->second.active ? gutterThemePal.warningHex : gutterThemePal.surfaceHex;
            painter.setPen(Qt::NoPen); painter.setBrush(QColor(bgHex)); painter.drawRoundedRect(pillRect, 3.0, 3.0);
            painter.setFont(rankMetrics.font); painter.setPen(QColor(gutterThemePal.contrastTextFor(bgHex)));
            painter.drawText(pillRect, Qt::AlignCenter, label);
        }

        const bool isCursorLine = (lineOneBased == cursorLineOne);
        QFont rowFont = baseGutterFont; rowFont.setBold(isHovered || lineOneBased == m_executionLine || (useRelativeNums && isCursorLine)); painter.setFont(rowFont);
        painter.setPen((lineOneBased == m_executionLine) ? QColor(gutterThemePal.successHex) : hasTp ? QColor(gutterThemePal.accentHex) : isHovered ? QColor(gutterThemePal.accentHex) : hasBreakpoint(lineOneBased) ? bpColor : (useRelativeNums && isCursorLine) ? QColor(gutterThemePal.accentHex) : QColor(gutterThemePal.mutedTextHex));
        const int numLeft = lanes.lineNumLeft, numWidth = lanes.lineNumWidth;
        painter.drawText(numLeft, top, numWidth, rowH, Qt::AlignRight | Qt::AlignVCenter,
                         formatGutterLineNumber(lineOneBased, cursorLineOne, useRelativeNums));

        if (isFoldableLine(lineOneBased)) {
            const uint64_t themeGen = core::ThemeManager::instance().themeGeneration();
            if (m_foldChevronCache.generation != themeGen) {
                const QColor accentCol(gutterThemePal.accentHex);
                const QColor mutedCol(gutterThemePal.mutedTextHex);
                m_foldChevronCache.rightAccent =
                    core::ThemeManager::faIcon(fa::fa_solid, fa::fa_chevron_right, accentCol);
                m_foldChevronCache.downAccent =
                    core::ThemeManager::faIcon(fa::fa_solid, fa::fa_chevron_down, accentCol);
                m_foldChevronCache.downMuted =
                    core::ThemeManager::faIcon(fa::fa_solid, fa::fa_chevron_down, mutedCol);
                m_foldChevronCache.generation = themeGen;
            }
            const bool folded = isLineFolded(lineOneBased);
            const int iconSide = std::clamp(rowH - 6, 10, 12);
            const int fLeft = lanes.foldLeft + (lanes.foldWidth - iconSide) / 2;
            const int fTop = top + (rowH - iconSide) / 2;
            const QIcon& chevIcon = folded ? m_foldChevronCache.rightAccent
                                           : (isHovered ? m_foldChevronCache.downAccent
                                                        : m_foldChevronCache.downMuted);
            chevIcon.paint(&painter, QRect(fLeft, fTop, iconSide, iconSide));
        }

        const GitLineState gitState = gitByLine.value(lineOneBased, GitLineState::Unchanged);
        if (gitState == GitLineState::Added) painter.fillRect(QRect(lanes.diffLeft, top, lanes.diffWidth, rowH), QColor(gutterThemePal.successHex));
        else if (gitState == GitLineState::Modified) painter.fillRect(QRect(lanes.diffLeft, top, lanes.diffWidth, rowH), QColor(gutterThemePal.infoHex));
        else if (gitState == GitLineState::Deleted) {
            QPainterPath delTri; delTri.moveTo(lanes.diffLeft - 2, top); delTri.lineTo(lanes.diffLeft + lanes.diffWidth, top + 4); delTri.lineTo(lanes.diffLeft - 2, top + 8); delTri.closeSubpath();
            painter.fillPath(delTri, QColor(gutterThemePal.errorHex));
        }
    }
}

bool SourceCodeView::isInLightbulbLane(int) const {
    return false;
}

QRect SourceCodeView::codeActionLightbulbGlobalRect(int) const {
    return {};
}

void SourceCodeView::refreshFoldRegions() {
    if (m_foldRefreshTimer) m_foldRefreshTimer->stop();
    if (m_largeFileMode) {
        if (!m_foldRegions.isEmpty() || !m_foldedStartLines.isEmpty() || !m_engine.fold_tree().empty()) {
            m_foldRegions.clear(); m_foldRegionEndByStart.clear(); m_foldedStartLines.clear();
            m_engine.fold_tree().clear();
            applyFoldVisibility();
        }
        return;
    }
    std::vector<core::editor::FoldSpan> spans;
    if (m_hasPluginHighlightResult && m_pluginHighlightResult.ok &&
        m_pluginHighlightResult.revision == m_engine.revision() &&
        !m_pluginHighlightResult.folds.empty()) {
        spans = m_pluginHighlightResult.folds;
    } else {
        services::editor::EditorLanguage effectiveLang = languageMode();
        if (effectiveLang == services::editor::EditorLanguage::PlainText && m_currentFilePath.isEmpty()) {
            effectiveLang = services::editor::EditorLanguage::Cpp;
        }
        const std::string fileUtf8 = m_currentFilePath.toStdString();
        spans = services::editor::TreeSitterService::extractFoldSpans(
            m_engine.piece_table(), effectiveLang, fileUtf8);
    }
    m_engine.fold_tree().set_spans(spans);

    m_foldRegions.clear();
    m_foldRegionEndByStart.clear();
    m_foldedStartLines.clear();
    m_foldRegions.reserve(static_cast<qsizetype>(m_engine.fold_tree().spans().size()));
    m_foldRegionEndByStart.reserve(static_cast<qsizetype>(m_engine.fold_tree().spans().size()));
    for (const auto& s : m_engine.fold_tree().spans()) {
        const int s1 = static_cast<int>(s.start_line) + 1;
        const int e1 = static_cast<int>(s.end_line) + 1;
        m_foldRegions.append(core::utils::FoldRegion{
            s1, e1, static_cast<int>(s.depth),
            static_cast<core::utils::FoldRegionKind>(s.kind)});
        m_foldRegionEndByStart.insert(s1, e1);
        if (s.collapsed) m_foldedStartLines.insert(s1);
    }
    applyFoldVisibility();
}

void SourceCodeView::applyFoldVisibility() {
    m_foldedStartLines.clear();
    for (const auto& s : m_engine.fold_tree().spans()) {
        if (s.collapsed) m_foldedStartLines.insert(static_cast<int>(s.start_line) + 1);
    }
    QVector<std::pair<int, int>> hiddenSpans;
    hiddenSpans.reserve(static_cast<qsizetype>(m_engine.fold_tree().hidden_intervals().size()));
    for (const auto& [hStart0, hEnd0] : m_engine.fold_tree().hidden_intervals()) {
        hiddenSpans.append({static_cast<int>(hStart0) + 1, static_cast<int>(hEnd0) + 1});
    }

    const bool changed = (m_hiddenFoldSpans != hiddenSpans);
    m_hiddenFoldSpans = std::move(hiddenSpans);
    if (m_editorViewport) m_editorViewport->refresh_virtual_layout();
    if (changed) syncSubwidgetGeometry();
    if (m_lineNumberArea) m_lineNumberArea->update();
    if (viewport()) viewport()->update();
}

bool SourceCodeView::isFoldableLine(int lineOneBased) const {
    return lineOneBased > 0 && m_engine.fold_tree().has_fold_at(static_cast<size_t>(lineOneBased - 1));
}
bool SourceCodeView::isLineFolded(int lineOneBased) const {
    return lineOneBased > 0 && m_engine.fold_tree().is_collapsed(static_cast<size_t>(lineOneBased - 1));
}

bool SourceCodeView::foldBlockAtLine(int lineOneBased, bool recursive) {
    if (lineOneBased <= 0) return false;
    if (m_engine.fold_tree().empty()) refreshFoldRegions();
    const auto hdrOpt = m_engine.fold_tree().close_fold_at(static_cast<size_t>(lineOneBased - 1), recursive);
    if (!hdrOpt.has_value()) return false;
    applyFoldVisibility();
    const int curLine = currentLineNumber();
    if (curLine > 0 && m_engine.is_line_hidden(static_cast<size_t>(curLine - 1))) {
        const size_t visHdr = m_engine.fold_tree().visible_header_for_line(static_cast<size_t>(curLine - 1));
        setCursorPosition(static_cast<int>(visHdr) + 1, 0);
    }
    return true;
}

bool SourceCodeView::unfoldBlockAtLine(int lineOneBased, bool recursive) {
    if (lineOneBased <= 0) return false;
    if (!m_engine.fold_tree().open_fold_at(static_cast<size_t>(lineOneBased - 1), recursive)) return false;
    applyFoldVisibility();
    return true;
}

bool SourceCodeView::toggleFoldAtLine(int lineOneBased, bool recursive) {
    if (lineOneBased <= 0) return false;
    if (m_engine.fold_tree().empty()) refreshFoldRegions();
    const auto hdrOpt = m_engine.fold_tree().toggle_fold_at(static_cast<size_t>(lineOneBased - 1), recursive);
    if (!hdrOpt.has_value()) return false;
    applyFoldVisibility();
    const int curLine = currentLineNumber();
    if (curLine > 0 && m_engine.is_line_hidden(static_cast<size_t>(curLine - 1))) {
        const size_t visHdr = m_engine.fold_tree().visible_header_for_line(static_cast<size_t>(curLine - 1));
        setCursorPosition(static_cast<int>(visHdr) + 1, 0);
    }
    return true;
}

void SourceCodeView::foldAll() {
    if (m_engine.fold_tree().empty()) refreshFoldRegions();
    if (!m_engine.fold_tree().close_all()) return;
    applyFoldVisibility();
    const int curLine = currentLineNumber();
    if (curLine > 0 && m_engine.is_line_hidden(static_cast<size_t>(curLine - 1))) {
        const size_t visHdr = m_engine.fold_tree().visible_header_for_line(static_cast<size_t>(curLine - 1));
        setCursorPosition(static_cast<int>(visHdr) + 1, 0);
    }
}

void SourceCodeView::unfoldAll() {
    if (!m_engine.fold_tree().open_all()) return;
    applyFoldVisibility();
}

void SourceCodeView::unfoldEnclosingLine(int lineOneBased) {
    if (lineOneBased <= 0) return;
    if (m_engine.unfold_line(static_cast<size_t>(lineOneBased - 1))) {
        applyFoldVisibility();
    }
}

}  // namespace gridlock::ui
