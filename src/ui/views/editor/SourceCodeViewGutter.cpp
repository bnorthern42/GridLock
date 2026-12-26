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
    const QString cleanLog = info.logMessage.trimmed();
    const QString cleanCond = info.condition.trimmed();
    const bool isLog = !cleanLog.isEmpty();
    for (const auto& ep : reg.allEventPoints()) {
        if ((ep.type == core::execution::EventPointType::SourceBreakpoint ||
             ep.type == core::execution::EventPointType::Tracepoint) &&
            ep.file == absFile && ep.line == lineOneBased) {
            // Preserve existing rich EventPointRegistry metadata (actions, hitPolicy, rank scope,
            // dependsOnId, groupName, condition, logMessage) when the gutter refreshes a line.
            core::execution::EventPointSpec updated = ep;
            bool changed = false;
            if (updated.enabled != info.enabled) {
                updated.enabled = info.enabled;
                changed = true;
            }
            if (!cleanCond.isEmpty() && updated.condition != cleanCond) {
                updated.condition = cleanCond;
                changed = true;
            }
            if (info.rankFilter >= 0 && updated.scope.kind == core::execution::TriggerScopeKind::AllRanks) {
                updated.scope = core::execution::TriggerScope::fromLegacyRankFilter(info.rankFilter);
                changed = true;
            }
            if (info.temporary && updated.hitPolicy.kind != core::execution::HitPolicyKind::Once) {
                updated.hitPolicy = core::execution::HitPolicy::once();
                changed = true;
            } else if (info.ignoreCount > 0 &&
                       (updated.hitPolicy.kind != core::execution::HitPolicyKind::AfterNthHit ||
                        updated.hitPolicy.threshold != static_cast<uint32_t>(info.ignoreCount))) {
                updated.hitPolicy = core::execution::HitPolicy::afterNth(static_cast<uint32_t>(info.ignoreCount));
                changed = true;
            }
            if (isLog) {
                if (updated.type != core::execution::EventPointType::Tracepoint) {
                    updated.type = core::execution::EventPointType::Tracepoint;
                    changed = true;
                }
                bool foundLog = false;
                for (auto& act : updated.actions) {
                    if (act.kind == core::execution::EventActionKind::LogMessage) {
                        if (act.payload != cleanLog) { act.payload = cleanLog; changed = true; }
                        foundLog = true;
                        break;
                    }
                }
                if (!foundLog) {
                    updated.actions.prepend(core::execution::EventAction::logMessage(cleanLog));
                    changed = true;
                }
            }
            if (!info.commands.isEmpty()) {
                bool foundCmds = false;
                for (auto& act : updated.actions) {
                    if (act.kind == core::execution::EventActionKind::RunDebuggerCommands) {
                        if (act.commands != info.commands) { act.commands = info.commands; changed = true; }
                        foundCmds = true;
                        break;
                    }
                }
                if (!foundCmds) {
                    updated.actions.append(core::execution::EventAction::runDebuggerCommands(info.commands));
                    changed = true;
                }
            }
            if (!changed) return;
            updated.target = updated.effectiveTargetLabel();
            (void)reg.updateEventPoint(updated);
            return;
        }
    }
    core::execution::EventPointSpec spec;
    spec.type = isLog ? core::execution::EventPointType::Tracepoint
                      : core::execution::EventPointType::SourceBreakpoint;
    spec.file = absFile;
    spec.line = lineOneBased;
    spec.enabled = info.enabled;
    spec.condition = cleanCond;
    spec.scope = core::execution::TriggerScope::fromLegacyRankFilter(info.rankFilter);
    if (info.temporary) spec.hitPolicy = core::execution::HitPolicy::once();
    else if (info.ignoreCount > 0) spec.hitPolicy = core::execution::HitPolicy::afterNth(static_cast<uint32_t>(info.ignoreCount));
    if (isLog) spec.actions.append(core::execution::EventAction::logMessage(cleanLog));
    if (!info.commands.isEmpty()) spec.actions.append(core::execution::EventAction::runDebuggerCommands(info.commands));
    if (!isLog) spec.actions.append(core::execution::EventAction::suspend());
    spec.target = spec.effectiveTargetLabel();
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
void LineNumberArea::mouseDoubleClickEvent(QMouseEvent* event) { if (sourceCodeView) sourceCodeView->lineNumberAreaMouseDoubleClickEvent(event); }
void LineNumberArea::leaveEvent(QEvent* event) { if (sourceCodeView) sourceCodeView->lineNumberAreaLeaveEvent(event); }
void LineNumberArea::contextMenuEvent(QContextMenuEvent* event) { if (event) event->accept(); }

QPointF SourceCodeView::contentOffset() const {
    const qreal sx = horizontalScrollBar() ? static_cast<qreal>(horizontalScrollBar()->value()) : 0.0;
    const qreal sy = verticalScrollBar() ? static_cast<qreal>(verticalScrollBar()->value()) : 0.0;
    const qreal topPad = m_editorViewport ? m_editorViewport->top_padding_px() : 7.0;
    return QPointF(-sx, topPad - sy);
}

int SourceCodeView::gutterIconLaneWidth() const {
    const auto& cfg = core::ConfigManager::instance();
    return computeDynamicGutterLaneWidth(maxGutterMarkersOnAnyLine(), cfg.gutterMinWidthPx(),
                                         cfg.gutterMaxWidthPx());
}

int SourceCodeView::gutterLightbulbLaneWidth() const {
    return 0;
}

int SourceCodeView::computeDynamicGutterWidth() const {
    int digits = 2, maxBlocks = (std::max)(1, blockCount());
    while (maxBlocks >= 100) { maxBlocks /= 10; ++digits; }
    const int rankW = m_lineNumberArea ? computeRankBadgeMetrics(font(), m_lineNumberArea->rank_locations()).laneW : 0;
    const int digitAdv = fontMetrics().horizontalAdvance(QLatin1Char('9'));
    return (std::max)(60, core::git::GitGutterWorker::computeGutterLaneGeometry(
        m_gitBlameEnabled, digitAdv, digitAdv, digits, gutterIconLaneWidth(), rankW, gutterFoldLaneWidth()).totalWidth);
}

core::git::GutterLaneGeometry SourceCodeView::gutterLaneGeometry() const {
    int digits = 2, maxBlocks = (std::max)(1, blockCount());
    while (maxBlocks >= 100) { maxBlocks /= 10; ++digits; }
    const int rankW = m_lineNumberArea ? computeRankBadgeMetrics(font(), m_lineNumberArea->rank_locations()).laneW : 0;
    const int digitAdv = fontMetrics().horizontalAdvance(QLatin1Char('9'));
    auto g = core::git::GitGutterWorker::computeGutterLaneGeometry(
        m_gitBlameEnabled, digitAdv, digitAdv, digits, gutterIconLaneWidth(), rankW, gutterFoldLaneWidth());
    const int targetW = lineNumberAreaWidth();
    const int extra = targetW - g.totalWidth;
    if (extra > 0) {
        if (g.blameWidth > 0) { g.blameWidth += extra; g.iconLeft += extra; g.rankLeft += extra; g.lineNumLeft += extra; }
        else { g.lineNumWidth += extra; }
        g.foldLeft += extra; g.diffLeft += extra; g.totalWidth = targetW;
    }
    return g;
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
    if (AnchoredBreakpoint* existing = findBreakpointMutable(lineOneBased)) {
        existing->requestedLineOneBased = lineOneBased;
        existing->info = info;
        existing->suspendScope = suspendScope;
        syncGutterBpToRegistry(m_currentFilePath, lineOneBased, info);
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
    syncGutterBpToRegistry(m_currentFilePath, lineOneBased, info);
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

}  // namespace gridlock::ui
