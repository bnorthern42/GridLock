/**
 * @file SourceCodeViewGutter.cpp
 * @brief Gutter widget, `AnchorStore`-backed breakpoint model, MPI rank pills, code folding,
 *        and Git diff buffer helper for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"

#include "QtAwesome.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

#include <QContextMenuEvent>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QScrollBar>
#include <QTemporaryFile>
#include <QToolTip>

#include "../../../core/execution_control/EventPointRegistry.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include <utility>

namespace gridlock::ui {

namespace {
void syncGutterBpToRegistry(const QString& filePath, int lineOneBased,
                            const SourceCodeView::BreakpointVisualInfo& info) {
    if (filePath.trimmed().isEmpty() || lineOneBased <= 0) return;
    const QString absFile = QFileInfo(filePath).absoluteFilePath();
    auto& reg = core::execution::EventPointRegistry::instance();
    const bool isLog = !info.logMessage.trimmed().isEmpty();
    core::execution::EventPointSpec spec;
    spec.type = isLog ? core::execution::EventPointType::Tracepoint
                      : core::execution::EventPointType::SourceBreakpoint;
    spec.file = absFile;
    spec.line = lineOneBased;
    spec.enabled = info.enabled;
    spec.condition = info.condition.trimmed();
    spec.scope = core::execution::TriggerScope::fromLegacyRankFilter(info.rankFilter);
    if (info.temporary) spec.hitPolicy = core::execution::HitPolicy::once();
    else if (info.ignoreCount > 0) spec.hitPolicy = core::execution::HitPolicy::afterNth(static_cast<uint32_t>(info.ignoreCount));
    if (isLog) spec.actions.append(core::execution::EventAction::logMessage(info.logMessage.trimmed()));
    if (!info.commands.isEmpty()) spec.actions.append(core::execution::EventAction::runDebuggerCommands(info.commands));
    if (!isLog) spec.actions.append(core::execution::EventAction::suspend());
    spec.target = spec.effectiveTargetLabel();
    for (const auto& ep : reg.allEventPoints()) {
        if ((ep.type == core::execution::EventPointType::SourceBreakpoint ||
             ep.type == core::execution::EventPointType::Tracepoint) &&
            ep.file == absFile && ep.line == lineOneBased) {
            if (ep.type == spec.type && ep.enabled == spec.enabled && ep.condition == spec.condition &&
                ep.scope.kind == spec.scope.kind && ep.scope.ranks == spec.scope.ranks &&
                ep.hitPolicy.kind == spec.hitPolicy.kind && ep.hitPolicy.threshold == spec.hitPolicy.threshold &&
                ep.actions.size() == spec.actions.size()) {
                bool sameActions = true;
                for (qsizetype i = 0; i < ep.actions.size(); ++i) {
                    if (ep.actions.at(i).kind != spec.actions.at(i).kind ||
                        ep.actions.at(i).payload != spec.actions.at(i).payload ||
                        ep.actions.at(i).commands != spec.actions.at(i).commands) {
                        sameActions = false;
                        break;
                    }
                }
                if (sameActions) return;
            }
            spec.id = ep.id;
            spec.displayCode = ep.displayCode;
            spec.hitCount = ep.hitCount;
            (void)reg.updateEventPoint(spec);
            return;
        }
    }
    (void)reg.addEventPoint(std::move(spec));
}

void removeGutterBpFromRegistry(const QString& filePath, int lineOneBased) {
    if (filePath.trimmed().isEmpty() || lineOneBased <= 0) return;
    const QString absFile = QFileInfo(filePath).absoluteFilePath();
    auto& reg = core::execution::EventPointRegistry::instance();
    for (const auto& ep : reg.allEventPoints()) {
        if ((ep.type == core::execution::EventPointType::SourceBreakpoint ||
             ep.type == core::execution::EventPointType::Tracepoint) &&
            ep.file == absFile && ep.line == lineOneBased) {
            (void)reg.removeEventPoint(ep.id);
        }
    }
}

bool isGutterDarkTheme() { return (qApp && qApp->property("gridlock_dark_mode").isValid()) ? qApp->property("gridlock_dark_mode").toBool() : true; }

QStringList activeGutterSwatches() {
    if (qApp && qApp->property("gridlock_swatch_colors").isValid()) {
        const QStringList sw = qApp->property("gridlock_swatch_colors").toStringList();
        if (sw.size() >= 5) return sw;
    }
    return core::ThemeManager::themeSwatchColors(isGutterDarkTheme() ? QStringLiteral("gridlock_slate") : QStringLiteral("daylight_light"));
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
struct RankBadgeMetrics { int laneW = 0; qreal pillH = 13.0; QFont font; };
RankBadgeMetrics computeRankBadgeMetrics(const QFont& baseFont, const std::vector<editor::RankLocation>& locs) {
    RankBadgeMetrics m; m.font = baseFont; m.font.setBold(true);
    if (baseFont.pointSizeF() > 0.0) m.font.setPointSizeF((std::max)(7.0, baseFont.pointSizeF() * 0.72));
    else if (baseFont.pixelSize() > 0) m.font.setPixelSize((std::max)(8, static_cast<int>(std::round(baseFont.pixelSize() * 0.72))));
    if (locs.empty()) return m;
    std::map<size_t, std::pair<int, int>> byLine;
    for (const auto& rl : locs) {
        auto [it, ins] = byLine.try_emplace(rl.line, std::make_pair(rl.rank_id, 1));
        if (!ins) { it->second.first = (std::min)(it->second.first, rl.rank_id); ++it->second.second; }
    }
    const QFontMetricsF fm(m.font); qreal maxW = 0.0;
    for (const auto& [ln, st] : byLine) {
        const QString lbl = (st.second > 1) ? QStringLiteral("R%1+%2").arg(st.first).arg(st.second - 1) : QStringLiteral("R%1").arg(st.first);
        maxW = (std::max)(maxW, fm.horizontalAdvance(lbl));
    }
    m.laneW = (std::max)(28, static_cast<int>(std::ceil(maxW)) + 10);
    m.pillH = (std::max)(12.0, std::ceil(fm.height()) + 2.0);
    return m;
}
}  // namespace

LineNumberArea::LineNumberArea(SourceCodeView* editor)
    : editor::EditorGutter(editor), sourceCodeView(editor) {
    setMouseTracking(true);
}

QSize LineNumberArea::sizeHint() const {
    return QSize(sourceCodeView ? sourceCodeView->lineNumberAreaWidth() : 60, 100);
}

bool LineNumberArea::event(QEvent* event) {
    if (event && event->type() == QEvent::ToolTip && sourceCodeView) {
        auto* helpEvent = static_cast<QHelpEvent*>(event);
        const QString tip = sourceCodeView->gutterTooltipAtY(helpEvent->pos().y());
        if (!tip.isEmpty()) {
            QToolTip::showText(helpEvent->globalPos(), tip, this);
        } else {
            QToolTip::hideText();
            event->ignore();
        }
        return true;
    }
    return editor::EditorGutter::event(event);
}

void LineNumberArea::paintEvent(QPaintEvent* event) { if (sourceCodeView) sourceCodeView->lineNumberAreaPaintEvent(event); }
void LineNumberArea::mousePressEvent(QMouseEvent* event) { if (sourceCodeView) sourceCodeView->lineNumberAreaMousePressEvent(event); }
void LineNumberArea::mouseReleaseEvent(QMouseEvent* event) { if (sourceCodeView) sourceCodeView->lineNumberAreaMouseReleaseEvent(event); }
void LineNumberArea::mouseMoveEvent(QMouseEvent* event) { if (sourceCodeView) sourceCodeView->lineNumberAreaMouseMoveEvent(event); }
void LineNumberArea::leaveEvent(QEvent* event) { if (sourceCodeView) sourceCodeView->lineNumberAreaLeaveEvent(event); }
void LineNumberArea::contextMenuEvent(QContextMenuEvent* event) { if (event) event->accept(); }

QPointF SourceCodeView::contentOffset() const {
    const qreal sx = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
    const qreal sy = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
    const qreal topPad = m_editorViewport ? m_editorViewport->top_padding_px() : 4.0;
    return QPointF(-sx, topPad - sy);
}

int SourceCodeView::gutterIconLaneWidth() const {
    const auto& cfg = core::ConfigManager::instance();
    return computeDynamicGutterLaneWidth(maxGutterMarkersOnAnyLine(), cfg.gutterMinWidthPx(),
                                         cfg.gutterMaxWidthPx());
}

int SourceCodeView::gutterLightbulbLaneWidth() const {
    return m_largeFileMode ? 0 : 15;
}

int SourceCodeView::lineNumberAreaWidth() const {
    int digits = 3, maxBlocks = (std::max)(1, blockCount());
    while (maxBlocks >= 1000) { maxBlocks /= 10; ++digits; }
    const int rankW = m_lineNumberArea ? computeRankBadgeMetrics(font(), m_lineNumberArea->rank_locations()).laneW : 0;
    return (std::max)(60, gutterIconLaneWidth() + rankW + gutterLightbulbLaneWidth() + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits + gutterFoldLaneWidth() + 14);
}

void SourceCodeView::updateLineNumberAreaWidth(int) { syncSubwidgetGeometry(); }

void SourceCodeView::updateLineNumberArea(const QRect& rect, int dy) {
    if (!m_lineNumberArea) return;
    if (dy != 0) m_lineNumberArea->scroll(0, dy);
    else m_lineNumberArea->update(0, rect.y(), m_lineNumberArea->width(), rect.height());
    syncSubwidgetGeometry();
}

int SourceCodeView::resolvedBreakpointLine(const AnchoredBreakpoint& bp) const {
    if (bp.anchorId != core::editor::kInvalidAnchorId) {
        if (const auto off = m_engine.anchor_offset(bp.anchorId); off.has_value()) {
            return static_cast<int>(m_engine.offset_to_point(*off).line) + 1;
        }
    }
    return bp.requestedLineOneBased;
}

SourceCodeView::AnchoredBreakpoint* SourceCodeView::findBreakpointMutable(int lineOneBased) {
    for (auto& bp : m_anchoredBreakpoints) {
        if (resolvedBreakpointLine(bp) == lineOneBased) return &bp;
    }
    return nullptr;
}

const SourceCodeView::AnchoredBreakpoint* SourceCodeView::findBreakpointConst(int lineOneBased) const {
    for (const auto& bp : m_anchoredBreakpoints) {
        if (resolvedBreakpointLine(bp) == lineOneBased) return &bp;
    }
    return nullptr;
}

void SourceCodeView::upsertAnchoredBreakpoint(int lineOneBased, const BreakpointVisualInfo& info, const QString& suspendScope) {
    if (lineOneBased <= 0) return;
    syncGutterBpToRegistry(m_currentFilePath, lineOneBased, info);
    if (AnchoredBreakpoint* existing = findBreakpointMutable(lineOneBased)) {
        existing->requestedLineOneBased = lineOneBased;
        existing->info = info;
        existing->suspendScope = suspendScope;
        return;
    }
    AnchoredBreakpoint bp;
    bp.requestedLineOneBased = lineOneBased;
    bp.info = info;
    bp.suspendScope = suspendScope;
    const size_t zeroLine = static_cast<size_t>(lineOneBased - 1);
    if (!m_engine.empty() && zeroLine < m_engine.line_count()) {
        bp.anchorId = m_engine.create_anchor(
            m_engine.line_range(zeroLine).start_byte, core::editor::Gravity::Right,
            core::editor::AnchorCategory::Breakpoint);
    }
    m_anchoredBreakpoints.push_back(std::move(bp));
    syncSubwidgetGeometry();
    if (m_lineNumberArea) m_lineNumberArea->updateGeometry();
}

bool SourceCodeView::eraseAnchoredBreakpoint(int lineOneBased, bool syncRegistry) {
    bool erased = false;
    for (auto it = m_anchoredBreakpoints.begin(); it != m_anchoredBreakpoints.end();) {
        if (resolvedBreakpointLine(*it) == lineOneBased) {
            if (it->anchorId != core::editor::kInvalidAnchorId) (void)m_engine.remove_anchor(it->anchorId);
            it = m_anchoredBreakpoints.erase(it);
            erased = true;
        } else {
            ++it;
        }
    }
    if (erased) {
        if (syncRegistry) removeGutterBpFromRegistry(m_currentFilePath, lineOneBased);
        syncSubwidgetGeometry();
        if (m_lineNumberArea) m_lineNumberArea->updateGeometry();
    }
    return erased;
}

void SourceCodeView::rebindBreakpointsAfterLoad() {
    for (auto& bp : m_anchoredBreakpoints) {
        bp.anchorId = core::editor::kInvalidAnchorId;
        const size_t zeroLine = static_cast<size_t>((std::max)(0, bp.requestedLineOneBased - 1));
        if (!m_engine.empty() && zeroLine < m_engine.line_count()) {
            bp.anchorId = m_engine.create_anchor(
            m_engine.line_range(zeroLine).start_byte, core::editor::Gravity::Right,
            core::editor::AnchorCategory::Breakpoint);
        }
    }
}

QColor SourceCodeView::colorForRankBreakpoint(int rankFilter) {
    return colorStyleForLegacyRank(rankFilter).fill;
}

const QHash<int, SourceCodeView::BreakpointVisualInfo>& SourceCodeView::breakpointVisualInfoMap() const {
    m_cachedBreakpointMap.clear();
    for (const auto& bp : m_anchoredBreakpoints) {
        const int ln = resolvedBreakpointLine(bp);
        if (ln > 0) m_cachedBreakpointMap.insert(ln, bp.info);
    }
    return m_cachedBreakpointMap;
}

void SourceCodeView::setBreakpoints(const QSet<int>& bps) {
    const QHash<int, BreakpointVisualInfo> prevInfo = breakpointVisualInfoMap();
    for (const auto& bp : m_anchoredBreakpoints) if (bp.anchorId != core::editor::kInvalidAnchorId) (void)m_engine.remove_anchor(bp.anchorId);
    m_anchoredBreakpoints.clear();
    for (int ln : bps) {
        if (ln <= 0) continue;
        const BreakpointVisualInfo info = prevInfo.value(ln, BreakpointVisualInfo{-1, QString(), 0, QString()});
        upsertAnchoredBreakpoint(ln, info, (info.rankFilter >= 0) ? QStringLiteral("Rank") : QStringLiteral("All"));
    }
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
}

void SourceCodeView::syncBreakpointMetadata(const QHash<int, BreakpointVisualInfo>& metaByLine) {
    for (const auto& bp : m_anchoredBreakpoints) if (bp.anchorId != core::editor::kInvalidAnchorId) (void)m_engine.remove_anchor(bp.anchorId);
    m_anchoredBreakpoints.clear();
    for (auto it = metaByLine.constBegin(); it != metaByLine.constEnd(); ++it) {
        if (it.key() <= 0) continue;
        BreakpointVisualInfo clean = {it.value().rankFilter < 0 ? -1 : it.value().rankFilter,
                                   it.value().condition.trimmed(), (std::max)(0, it.value().ignoreCount),
                                   it.value().logMessage.trimmed(), it.value().enabled,
                                   it.value().temporary, it.value().commands};
        upsertAnchoredBreakpoint(it.key(), clean, (clean.rankFilter >= 0) ? QStringLiteral("Rank") : QStringLiteral("All"));
    }
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
}

QSet<int> SourceCodeView::breakpoints() const {
    QSet<int> out;
    for (const auto& bp : m_anchoredBreakpoints) if (const int ln = resolvedBreakpointLine(bp); ln > 0) out.insert(ln);
    return out;
}

bool SourceCodeView::hasBreakpoint(int lineOneBased) const { return findBreakpointConst(lineOneBased) != nullptr; }
bool SourceCodeView::isBreakpointEnabledForLine(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp && bp->info.enabled; }
bool SourceCodeView::isTemporaryBreakpointForLine(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp && bp->info.temporary; }
QStringList SourceCodeView::breakpointCommandsForLine(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp ? bp->info.commands : QStringList{}; }
bool SourceCodeView::isLogpointForLine(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp && !bp->info.logMessage.trimmed().isEmpty(); }
int SourceCodeView::breakpointIgnoreCountForLine(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp ? (std::max)(0, bp->info.ignoreCount) : 0; }
QString SourceCodeView::breakpointLogMessageForLine(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp ? bp->info.logMessage.trimmed() : QString(); }
SourceCodeView::BreakpointVisualInfo SourceCodeView::breakpointInfoForLine(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp ? bp->info : BreakpointVisualInfo{}; }
QColor SourceCodeView::breakpointColorForLine(int lineOneBased) const { return colorForRankBreakpoint(breakpointRankFilterForLine(lineOneBased)); }
bool SourceCodeView::breakpointHasWhiteOutlineForLine(int lineOneBased) const { return hasBreakpoint(lineOneBased) && breakpointRankFilterForLine(lineOneBased) < 0; }
int SourceCodeView::breakpointRankFilterForLine(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp ? bp->info.rankFilter : -1; }
QString SourceCodeView::breakpointCondition(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp ? bp->info.condition.trimmed() : QString(); }
QString SourceCodeView::breakpointSuspendScope(int lineOneBased) const { const auto* bp = findBreakpointConst(lineOneBased); return bp ? bp->suspendScope : QStringLiteral("All"); }
QString SourceCodeView::gutterTooltipAtY(int y) const {
    return gutterTooltipForLine(gutterLineAtY(y));
}

void SourceCodeView::toggleBreakpoint(int lineNum) {
    if (lineNum <= 0) return;
    const bool isSet = !hasBreakpoint(lineNum);
    const int prevRank = breakpointRankFilterForLine(lineNum);
    if (isSet) upsertAnchoredBreakpoint(lineNum, BreakpointVisualInfo{-1, QString(), 0, QString()}, QStringLiteral("All"));
    else (void)eraseAnchoredBreakpoint(lineNum);
    highlightCurrentLine();
    if (m_lineNumberArea) {
        if (m_hoveredGutterLine == lineNum) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineNum));
        m_lineNumberArea->update();
    }
    emit rankBreakpointChanged(m_currentFilePath, lineNum, isSet, isSet ? -1 : prevRank, QString());
    emit breakpointToggled(m_currentFilePath, lineNum, isSet, QString());
}

void SourceCodeView::setRankBreakpoint(int lineOneBased, int rankFilter, const QString& condition) {
    if (lineOneBased <= 0) return;
    const int normRank = (rankFilter < 0) ? -1 : rankFilter;
    const QString cleanCond = condition.trimmed();
    const BreakpointVisualInfo prev = breakpointInfoForLine(lineOneBased);
    upsertAnchoredBreakpoint(lineOneBased,
                             BreakpointVisualInfo{normRank, cleanCond, prev.ignoreCount, prev.logMessage, prev.enabled, prev.temporary, prev.commands},
                             (normRank >= 0) ? QStringLiteral("Rank") : QStringLiteral("All"));
    highlightCurrentLine();
    if (m_lineNumberArea) {
        if (m_hoveredGutterLine == lineOneBased) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineOneBased));
        m_lineNumberArea->update();
    }
    emit rankBreakpointChanged(m_currentFilePath, lineOneBased, true, normRank, cleanCond);
    emit breakpointToggled(m_currentFilePath, lineOneBased, true, cleanCond);
}

void SourceCodeView::setConditionalBreakpoint(int lineOneBased, const QString& condition) {
    if (lineOneBased > 0) setRankBreakpoint(lineOneBased, breakpointRankFilterForLine(lineOneBased), condition);
}

void SourceCodeView::setBreakpointOptions(int lineOneBased, const QString& condition, int ignoreCount, const QString& logMessage) {
    if (lineOneBased <= 0) return;
    const int rf = breakpointRankFilterForLine(lineOneBased);
    const QString cleanCond = condition.trimmed(), cleanLog = logMessage.trimmed();
    const AnchoredBreakpoint* existing = findBreakpointConst(lineOneBased);
    const bool needInsert = !existing || (breakpointCondition(lineOneBased) != cleanCond);
    const BreakpointVisualInfo prev = existing ? existing->info : BreakpointVisualInfo{};
    QString preservedScope = existing ? existing->suspendScope : QString();
    if (preservedScope.isEmpty()) preservedScope = !cleanLog.isEmpty() ? QStringLiteral("None") : ((rf >= 0) ? QStringLiteral("Rank") : QStringLiteral("All"));
    upsertAnchoredBreakpoint(lineOneBased,
                             BreakpointVisualInfo{rf, cleanCond, (std::max)(0, ignoreCount), cleanLog, prev.enabled, prev.temporary, prev.commands},
                             preservedScope);
    if (needInsert) {
        setRankBreakpoint(lineOneBased, rf, cleanCond);
        if (AnchoredBreakpoint* bp = findBreakpointMutable(lineOneBased)) bp->suspendScope = preservedScope;
    } else {
        highlightCurrentLine();
        if (m_lineNumberArea) { if (m_hoveredGutterLine == lineOneBased) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineOneBased)); m_lineNumberArea->update(); }
    }
    emit breakpointOptionsChanged(m_currentFilePath, lineOneBased, (std::max)(0, ignoreCount), cleanLog);
}

void SourceCodeView::setBreakpointEnabled(int lineOneBased, bool enabled) {
    AnchoredBreakpoint* bp = findBreakpointMutable(lineOneBased);
    if (!bp) return;
    bp->info.enabled = enabled;
    syncGutterBpToRegistry(m_currentFilePath, lineOneBased, bp->info);
    highlightCurrentLine();
    if (m_lineNumberArea) { if (m_hoveredGutterLine == lineOneBased) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineOneBased)); m_lineNumberArea->update(); }
    emit breakpointEnabledToggled(m_currentFilePath, lineOneBased, enabled);
}

void SourceCodeView::setTemporaryBreakpoint(int lineOneBased, int rankFilter, const QString& condition) {
    if (lineOneBased <= 0) return;
    const int normRank = (rankFilter < 0) ? -1 : rankFilter;
    const QString cleanCond = condition.trimmed();
    const AnchoredBreakpoint* existing = findBreakpointConst(lineOneBased);
    BreakpointVisualInfo info = existing ? existing->info : BreakpointVisualInfo{};
    info.rankFilter = normRank; info.condition = cleanCond; info.temporary = true;
    if (!existing) info.enabled = true;
    const QString scope = (existing && !existing->suspendScope.isEmpty()) ? existing->suspendScope : ((normRank >= 0) ? QStringLiteral("Rank") : QStringLiteral("All"));
    upsertAnchoredBreakpoint(lineOneBased, info, scope);
    highlightCurrentLine();
    if (m_lineNumberArea) { if (m_hoveredGutterLine == lineOneBased) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineOneBased)); m_lineNumberArea->update(); }
    emit temporaryBreakpointInserted(m_currentFilePath, lineOneBased, cleanCond, normRank);
}

void SourceCodeView::setBreakpointTemporary(int lineOneBased, bool temporary) {
    if (temporary) { setTemporaryBreakpoint(lineOneBased, breakpointRankFilterForLine(lineOneBased), breakpointCondition(lineOneBased)); return; }
    if (AnchoredBreakpoint* bp = findBreakpointMutable(lineOneBased); bp && bp->info.temporary) {
        bp->info.temporary = false;
        syncGutterBpToRegistry(m_currentFilePath, lineOneBased, bp->info);
        if (m_lineNumberArea) { if (m_hoveredGutterLine == lineOneBased) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineOneBased)); m_lineNumberArea->update(); }
    }
}

void SourceCodeView::setBreakpointCommands(int lineOneBased, const QStringList& commands) {
    AnchoredBreakpoint* bp = findBreakpointMutable(lineOneBased);
    if (!bp) return;
    QStringList cleaned;
    for (const QString& ln : commands) if (const QString t = ln.trimmed(); !t.isEmpty()) cleaned.append(t);
    bp->info.commands = cleaned;
    syncGutterBpToRegistry(m_currentFilePath, lineOneBased, bp->info);
    if (m_lineNumberArea) {
        if (m_hoveredGutterLine == lineOneBased) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineOneBased));
        m_lineNumberArea->update();
    }
    emit breakpointCommandsChanged(m_currentFilePath, lineOneBased, cleaned);
}

void SourceCodeView::removeBreakpointQuietly(int lineOneBased, bool syncRegistry) {
    if (!eraseAnchoredBreakpoint(lineOneBased, syncRegistry)) return;
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
}

bool SourceCodeView::setBreakpointQuietly(int lineOneBased, bool enabled, bool syncRegistry) {
    if (lineOneBased <= 0) return false;
    if (!enabled) {
        if (!hasBreakpoint(lineOneBased)) return false;
        removeBreakpointQuietly(lineOneBased, syncRegistry);
        return true;
    }
    if (hasBreakpoint(lineOneBased)) return false;
    if (syncRegistry) {
        upsertAnchoredBreakpoint(lineOneBased, BreakpointVisualInfo{}, QStringLiteral("all"));
    } else {
        AnchoredBreakpoint bp;
        bp.requestedLineOneBased = lineOneBased;
        bp.suspendScope = QStringLiteral("all");
        const size_t zeroLine = static_cast<size_t>(lineOneBased - 1);
        if (!m_engine.empty() && zeroLine < m_engine.line_count()) {
            bp.anchorId = m_engine.create_anchor(
                m_engine.line_range(zeroLine).start_byte, core::editor::Gravity::Right,
                core::editor::AnchorCategory::Breakpoint);
        }
        m_anchoredBreakpoints.push_back(std::move(bp));
        syncSubwidgetGeometry();
    }
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
    return true;
}

bool SourceCodeView::relocateBreakpointQuietly(int fromLineOneBased, int toLineOneBased, bool syncRegistry) {
    if (fromLineOneBased <= 0 || toLineOneBased <= 0 || fromLineOneBased == toLineOneBased) return false;
    const AnchoredBreakpoint* existing = findBreakpointConst(fromLineOneBased);
    if (!existing) return false;
    const BreakpointVisualInfo preservedInfo = existing->info;
    const QString preservedScope = existing->suspendScope;
    (void)eraseAnchoredBreakpoint(fromLineOneBased, syncRegistry);
    if (syncRegistry) {
        upsertAnchoredBreakpoint(toLineOneBased, preservedInfo, preservedScope);
    } else {
        if (AnchoredBreakpoint* dst = findBreakpointMutable(toLineOneBased)) {
            dst->info = preservedInfo;
            dst->suspendScope = preservedScope;
        } else {
            AnchoredBreakpoint bp;
            bp.requestedLineOneBased = toLineOneBased;
            bp.info = preservedInfo;
            bp.suspendScope = preservedScope;
            const size_t zeroLine = static_cast<size_t>(toLineOneBased - 1);
            if (!m_engine.empty() && zeroLine < m_engine.line_count()) {
                bp.anchorId = m_engine.create_anchor(
                    m_engine.line_range(zeroLine).start_byte, core::editor::Gravity::Right,
                    core::editor::AnchorCategory::Breakpoint);
            }
            m_anchoredBreakpoints.push_back(std::move(bp));
        }
        syncSubwidgetGeometry();
    }
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
    return true;
}

QString SourceCodeView::breakpointTooltipForLine(int lineOneBased) const {
    if (!hasBreakpoint(lineOneBased)) return QString();
    const BreakpointVisualInfo info = breakpointInfoForLine(lineOneBased);
    QString tip = QStringLiteral("%1Breakpoint at line %2 (%3)")
                      .arg(!info.enabled ? QStringLiteral("[DISABLED] ") : info.temporary ? QStringLiteral("[Temporary tbreak] ") : QString())
                      .arg(lineOneBased)
                      .arg((info.rankFilter < 0) ? QStringLiteral("All Ranks") : QStringLiteral("Rank %1 only").arg(info.rankFilter));
    if (!info.condition.trimmed().isEmpty()) tip += QStringLiteral("\nCondition: %1").arg(info.condition.trimmed());
    if (info.ignoreCount > 0) tip += QStringLiteral("\nIgnore first %1 hits").arg(info.ignoreCount);
    if (!info.logMessage.trimmed().isEmpty()) tip += QStringLiteral("\nLogpoint: %1").arg(info.logMessage.trimmed());
    if (!info.commands.isEmpty()) tip += QStringLiteral("\nGDB Commands: %1 line(s)").arg(info.commands.size());
    return tip;
}

void SourceCodeView::set_rank_locations(std::vector<editor::RankLocation> ranks) {
    m_cachedRankLocations = ranks;
    if (m_lineNumberArea) m_lineNumberArea->set_rank_locations(std::move(ranks));
    syncSubwidgetGeometry();
    if (m_lineNumberArea) m_lineNumberArea->update();
}

void SourceCodeView::clear_rank_locations() {
    m_cachedRankLocations.clear();
    if (m_lineNumberArea) m_lineNumberArea->clear_rank_locations();
    syncSubwidgetGeometry();
    if (m_lineNumberArea) m_lineNumberArea->update();
}

std::vector<editor::RankLocation> SourceCodeView::rank_locations() const {
    return m_lineNumberArea ? m_lineNumberArea->rank_locations() : m_cachedRankLocations;
}

void SourceCodeView::setHoveredGutterLine(int lineOneBased) {
    const int normalized = (lineOneBased > 0) ? lineOneBased : -1;
    if (m_hoveredGutterLine == normalized) return;
    m_hoveredGutterLine = normalized;
    if (m_lineNumberArea) {
        const Qt::CursorShape shape = (m_executionLine > 0 && normalized == m_executionLine)
                                          ? Qt::OpenHandCursor
                                          : (normalized > 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        m_lineNumberArea->setCursor(shape);
        m_lineNumberArea->setToolTip(normalized > 0 ? breakpointTooltipForLine(normalized) : QString());
        m_lineNumberArea->update();
    }
}

GutterMarkerState SourceCodeView::gutterMarkerKindForLine(int lineOneBased) const {
    const bool hasBp = hasBreakpoint(lineOneBased);
    const bool isExec = (lineOneBased > 0 && lineOneBased == m_executionLine);
    if (hasBp && isExec) return GutterMarkerState::BreakpointAndExecutionPc;
    if (hasBp) {
        if (!isBreakpointEnabledForLine(lineOneBased)) return GutterMarkerState::DisabledBreakpoint;
        if (isTemporaryBreakpointForLine(lineOneBased)) return GutterMarkerState::TemporaryBreakpoint;
        return breakpointCondition(lineOneBased).isEmpty() ? GutterMarkerState::Breakpoint : GutterMarkerState::ConditionalBreakpoint;
    }
    if (isExec) return GutterMarkerState::ExecutionPc;
    const QString tpRole = timepointRoleBadgeForLine(lineOneBased);
    if (tpRole == QStringLiteral("T0")) return GutterMarkerState::TimepointStart;
    if (tpRole == QStringLiteral("T1")) return GutterMarkerState::TimepointEnd;
    if (lineOneBased > 0 && lineOneBased == m_hoveredGutterLine) return GutterMarkerState::HoverPreview;
    return GutterMarkerState::None;
}

QString SourceCodeView::gutterMarkerStateForLine(int lineOneBased) const { return toString(gutterMarkerKindForLine(lineOneBased)); }

int SourceCodeView::gutterLineAtY(int y, int* outTop, int* outBottom) const {
    if (!m_editorViewport || m_engine.line_count() == 0) return -1;
    const qreal lh = std::max<qreal>(1.0, m_editorViewport->layout_cache().line_height());
    const qreal topPad = m_editorViewport->top_padding_px();
    const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    const qreal docY = static_cast<qreal>(y + scrollY) - topPad;
    if (docY < 0.0) return -1;
    const size_t visRow = static_cast<size_t>(std::floor(docY / lh));
    bool isVirt = false;
    const size_t ln = m_editorViewport->visual_row_to_buffer_line(visRow, &isVirt);
    if (isVirt || ln >= m_engine.line_count() || !isLineVisible(static_cast<int>(ln) + 1)) return -1;
    const size_t row = m_editorViewport->buffer_line_to_visual_row(ln);
    const int top = static_cast<int>(std::round(topPad + static_cast<qreal>(row) * lh)) - scrollY;
    const int bottom = top + (std::max)(1, static_cast<int>(std::round(lh)));
    if (y >= top && y <= bottom) {
        if (outTop) *outTop = top;
        if (outBottom) *outBottom = bottom;
        return static_cast<int>(ln) + 1;
    }
    return -1;
}

void SourceCodeView::lineNumberAreaPaintEvent(QPaintEvent* event) {
    if (!m_lineNumberArea || !m_editorViewport) return;
    QPainter painter(m_lineNumberArea);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const int gutterW = m_lineNumberArea->width();
    const int iconLaneW = gutterIconLaneWidth();
    const QFont baseGutterFont = painter.font();

    const bool isDark = isGutterDarkTheme();
    const QStringList sw = activeGutterSwatches();
    painter.fillRect(event->rect(), QColor(sw.value(0, isDark ? QStringLiteral("#16181d") : QStringLiteral("#f5f6f8"))));
    painter.setPen(QColor(sw.value(2, isDark ? QStringLiteral("#252932") : QStringLiteral("#d0d4dc"))));
    painter.drawLine(gutterW - 1, event->rect().top(), gutterW - 1, event->rect().bottom());

    const qreal lh = m_editorViewport->layout_cache().line_height();
    const qreal topPad = m_editorViewport->top_padding_px();
    const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    const size_t firstLn = m_editorViewport->first_visible_line();
    const size_t lastLn = m_editorViewport->last_visible_line();
    const auto gutterThemePal = core::ThemeManager::activePalette();

    QHash<int, core::plugins::ExtmarkRecord> signByLine;
    QHash<int, int32_t> diagSevByLine;
    if (m_pluginBridge && m_bufferId != 0u) {
        for (const auto& ext : m_pluginBridge->bufferStore()->extmarksInRange(
                 m_bufferId, static_cast<uint32_t>(firstLn + 1), static_cast<uint32_t>(std::max<size_t>(firstLn + 1, lastLn + 1)))) {
            if (!ext.signText.isEmpty()) signByLine.insert(static_cast<int>(ext.line), ext);
        }
        for (const auto& pd : m_pluginBridge->diagnosticsStore()->diagnosticsForBuffer(m_bufferId)) {
            diagSevByLine[static_cast<int>(pd.line)] = (std::max)(diagSevByLine.value(static_cast<int>(pd.line), -1), pd.severity);
        }
    }
    for (const auto& ld : diagnostics()) {
        if (ld.line <= 0) continue;
        const int32_t mappedSev = (ld.severity <= 1)   ? GRIDLOCK_DIAG_ERROR
                                  : (ld.severity == 2) ? GRIDLOCK_DIAG_WARNING
                                  : (ld.severity == 3) ? GRIDLOCK_DIAG_INFO
                                                       : GRIDLOCK_DIAG_HINT;
        diagSevByLine[ld.line] = (std::max)(diagSevByLine.value(ld.line, -1), mappedSev);
    }

    struct RankSummary { int lead = 0; int count = 0; bool active = false; };
    std::map<int, RankSummary> ranksByLine;
    const auto rankLocs = rank_locations();
    for (const auto& rl : rankLocs) {
        const int ln1 = static_cast<int>(rl.line) + 1;
        auto [it, inserted] = ranksByLine.try_emplace(ln1, RankSummary{rl.rank_id, 1, rl.is_active_rank});
        if (!inserted) { it->second.lead = (std::min)(it->second.lead, rl.rank_id); ++it->second.count; it->second.active = it->second.active || rl.is_active_rank; }
    }
    const RankBadgeMetrics rankMetrics = computeRankBadgeMetrics(baseGutterFont, rankLocs);
    const int rankLaneW = rankMetrics.laneW;
    const int bulbLaneW = gutterLightbulbLaneWidth();
    const int foldLaneW = gutterFoldLaneWidth();
    const int firstLineOne = static_cast<int>(firstLn) + 1;
    const int lastLineOne = static_cast<int>((std::min)(lastLn, m_engine.line_count() > 0 ? m_engine.line_count() - 1 : 0)) + 1;
    const QHash<int, QVector<GutterEventMarker>> markersByLine = gutterEventMarkersByLine(firstLineOne, lastLineOne);
    const QHash<int, GitLineState> gitByLine = gitLineStatesByLine();

    for (size_t ln = firstLn; ln <= lastLn && ln < m_engine.line_count(); ++ln) {
        if (!isLineVisible(static_cast<int>(ln) + 1)) continue;
        const size_t visRow = m_editorViewport->buffer_line_to_visual_row(ln);
        const int top = static_cast<int>(std::round(topPad + static_cast<qreal>(visRow) * lh)) - scrollY;
        const int rowH = (std::max)(14, static_cast<int>(std::round(lh)));
        if (top > event->rect().bottom() || top + rowH < event->rect().top()) continue;

        const int lineOneBased = static_cast<int>(ln) + 1;
        const qreal cx = iconLaneW * 0.5, cy = top + rowH * 0.5;
        const bool isHovered = (lineOneBased == m_hoveredGutterLine);
        painter.setBrush(Qt::NoBrush); painter.setPen(Qt::NoPen);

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
            (void)paintGutterEventMarkerRow(painter, lineMarkers, iconLaneW, cy, baseGutterFont);
            if (lineOneBased == m_executionLine) {
                painter.fillRect(QRect(gutterW - 3, top, 2, rowH), QColor(gutterThemePal.successHex));
            }
        } else {
            const GutterMarkerState markerKind = (lineOneBased == m_executionLine)
                ? GutterMarkerState::ExecutionPc
                : (isHovered ? GutterMarkerState::HoverPreview : GutterMarkerState::None);
            const auto paintGutterDiagIcon = [&](int32_t sev) {
                const QColor dc = (sev >= GRIDLOCK_DIAG_ERROR)     ? QColor(gutterThemePal.errorHex)
                                  : (sev == GRIDLOCK_DIAG_WARNING) ? QColor(gutterThemePal.warningHex)
                                                                   : QColor(gutterThemePal.infoHex);
                const auto glyph = (sev >= GRIDLOCK_DIAG_ERROR)     ? fa::fa_circle_exclamation
                                   : (sev == GRIDLOCK_DIAG_WARNING) ? fa::fa_triangle_exclamation
                                                                    : fa::fa_circle_info;
                const int iconSide = std::clamp(rowH - 4, 10, 12);
                core::ThemeManager::faIcon(fa::fa_solid, glyph, dc)
                    .paint(&painter, QRect(static_cast<int>(cx - iconSide * 0.5),
                                           top + (rowH - iconSide) / 2, iconSide, iconSide));
            };
            switch (markerKind) {
                case GutterMarkerState::HoverPreview: {
                    QColor ring(gutterThemePal.isDark ? QStringLiteral("#F8FAFC") : QStringLiteral("#1E293B"));
                    ring.setAlpha(160);
                    QColor fill(gutterThemePal.accentHex); fill.setAlpha(96);
                    painter.setPen(QPen(ring, 1.0)); painter.setBrush(fill);
                    painter.drawEllipse(QPointF(cx, cy), 4.8, 4.8);
                    if (const auto dit = diagSevByLine.constFind(lineOneBased); dit != diagSevByLine.constEnd()) {
                        paintGutterDiagIcon(*dit);
                    }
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
                        painter.drawText(QRectF(1.0, top, iconLaneW, rowH), Qt::AlignCenter, sit->signText.left(2));
                    } else if (const auto dit = diagSevByLine.constFind(lineOneBased); dit != diagSevByLine.constEnd()) {
                        paintGutterDiagIcon(*dit);
                    }
                    break;
            }
        }

        if (const auto rit = ranksByLine.find(lineOneBased); rit != ranksByLine.end()) {
            const QString label = (rit->second.count > 1) ? QStringLiteral("R%1+%2").arg(rit->second.lead).arg(rit->second.count - 1) : QStringLiteral("R%1").arg(rit->second.lead);
            const qreal pillH = (std::min)(static_cast<qreal>(rowH) - 2.0, rankMetrics.pillH);
            const QRectF pillRect(iconLaneW + 1.0, cy - pillH * 0.5, rankLaneW - 3.0, pillH);
            const QString bgHex = rit->second.active ? gutterThemePal.warningHex : gutterThemePal.surfaceHex;
            painter.setPen(Qt::NoPen); painter.setBrush(QColor(bgHex)); painter.drawRoundedRect(pillRect, 3.0, 3.0);
            painter.setFont(rankMetrics.font); painter.setPen(QColor(gutterThemePal.contrastTextFor(bgHex)));
            painter.drawText(pillRect, Qt::AlignCenter, label);
        }

        bool isPreferredBulb = false;
        if (bulbLaneW > 0 && hasCodeActionLightbulbAtLine(lineOneBased, &isPreferredBulb)) {
            const int bulbLeft = iconLaneW + rankLaneW;
            const int iconSide = std::clamp(rowH - 4, 11, 13);
            const QColor bulbColor(isPreferredBulb ? gutterThemePal.warningHex : gutterThemePal.accentHex);
            const QIcon bulbIcon = core::ThemeManager::faIcon(
                isPreferredBulb ? fa::fa_solid : fa::fa_regular, fa::fa_lightbulb, bulbColor);
            bulbIcon.paint(&painter,
                           QRect(bulbLeft + (bulbLaneW - iconSide) / 2,
                                 top + (rowH - iconSide) / 2, iconSide, iconSide));
        }

        QFont rowFont = baseGutterFont; rowFont.setBold(isHovered || lineOneBased == m_executionLine); painter.setFont(rowFont);
        painter.setPen((lineOneBased == m_executionLine) ? QColor(gutterThemePal.successHex) : hasTp ? QColor(gutterThemePal.accentHex) : isHovered ? QColor(gutterThemePal.accentHex) : hasBreakpoint(lineOneBased) ? bpColor : QColor(gutterThemePal.mutedTextHex));
        const int numLeft = iconLaneW + rankLaneW + bulbLaneW + 2, numWidth = (std::max)(12, gutterW - numLeft - foldLaneW - 6);
        painter.drawText(numLeft, top, numWidth, rowH, Qt::AlignRight | Qt::AlignVCenter, QString::number(lineOneBased));

        if (isFoldableLine(lineOneBased)) {
            const bool folded = isLineFolded(lineOneBased);
            const int iconSide = std::clamp(rowH - 6, 10, 12);
            const int fLeft = gutterW - foldLaneW - 3 + (foldLaneW - iconSide) / 2;
            const int fTop = top + (rowH - iconSide) / 2;
            const QColor chevColor((folded || isHovered) ? gutterThemePal.accentHex : gutterThemePal.mutedTextHex);
            const QIcon chevIcon = core::ThemeManager::faIcon(
                fa::fa_solid, folded ? fa::fa_chevron_right : fa::fa_chevron_down, chevColor);
            chevIcon.paint(&painter, QRect(fLeft, fTop, iconSide, iconSide));
        }

        const GitLineState gitState = gitByLine.value(lineOneBased, GitLineState::Unchanged);
        if (gitState == GitLineState::Added) painter.fillRect(QRect(gutterW - 4, top, 3, rowH), QColor("#9ece6a"));
        else if (gitState == GitLineState::Modified) painter.fillRect(QRect(gutterW - 4, top, 3, rowH), QColor("#7aa2f7"));
        else if (gitState == GitLineState::Deleted) {
            QPainterPath delTri; delTri.moveTo(gutterW - 6, top); delTri.lineTo(gutterW - 1, top + 4); delTri.lineTo(gutterW - 6, top + 8); delTri.closeSubpath();
            painter.fillPath(delTri, QColor("#f7768e"));
        }
    }
}

bool SourceCodeView::isInFoldLane(int gutterX) const { return gutterX >= (lineNumberAreaWidth() - gutterFoldLaneWidth() - 4); }
bool SourceCodeView::isInLightbulbLane(int gutterX) const {
    const int bulbW = gutterLightbulbLaneWidth();
    if (bulbW <= 0) return false;
    const int rankW = m_lineNumberArea ? computeRankBadgeMetrics(font(), m_lineNumberArea->rank_locations()).laneW : 0;
    const int bulbLeft = gutterIconLaneWidth() + rankW;
    return gutterX >= bulbLeft && gutterX < (bulbLeft + bulbW);
}

QRect SourceCodeView::codeActionLightbulbGlobalRect(int lineOneBased) const {
    if (!m_lineNumberArea || !m_editorViewport || !hasCodeActionLightbulbAtLine(lineOneBased)) return {};
    const int bulbW = gutterLightbulbLaneWidth();
    if (bulbW <= 0) return {};
    const int rankW = computeRankBadgeMetrics(font(), m_lineNumberArea->rank_locations()).laneW;
    const int bulbLeft = gutterIconLaneWidth() + rankW;
    const int rowH = (std::max)(14, static_cast<int>(std::round(m_editorViewport->layout_cache().line_height())));
    const int top = lineTopY(lineOneBased);
    return QRect(m_lineNumberArea->mapToGlobal(QPoint(bulbLeft, top)), QSize(bulbW, rowH));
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
    auto lang = core::utils::SourceCodeFoldEngine::detectLanguage(m_currentFilePath);
    if (lang == core::utils::FoldLanguage::PlainText && (m_currentFilePath.isEmpty() || languageMode() == LanguageMode::Cpp)) {
        lang = core::utils::FoldLanguage::Cpp;
    }
    const auto srcLang = static_cast<core::editor::FoldSourceLanguage>(lang);
    const auto spans = core::editor::FoldRangeEngine::extract(m_engine.piece_table(), srcLang);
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
