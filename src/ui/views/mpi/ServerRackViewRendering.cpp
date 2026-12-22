/**
 * @file ServerRackViewRendering.cpp
 * @brief Custom MPI rank blade delegate painter, theme styling, badge resolution, and collective/topology overlays for ServerRackView.
 */

#include "ServerRackView.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include <algorithm>
#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QStyledItemDelegate>

namespace gridlock::ui {

namespace {

/**
 * @class ServerNodeDelegate
 * @brief Custom styled item delegate rendering individual MPI rank blade cards.
 */
class ServerNodeDelegate : public QStyledItemDelegate {
public:
    /**
     * @brief Constructs a new ServerNodeDelegate.
     * @param view Pointer to the parent ServerRackView.
     * @param parent Optional QObject parent.
     */
    explicit ServerNodeDelegate(ServerRackView* view, QObject* parent = nullptr)
        : QStyledItemDelegate(parent), m_view(view) {}

    /**
     * @brief Paints a single MPI rank blade node with LED and status pill badge.
     * @param painter The QPainter instance.
     * @param option View item style options (state, rect, palette).
     * @param index Model index of the rank item.
     */
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);

        // Retrieve rank metadata from item user roles
        int rankId = index.data(Qt::UserRole).toInt();
        RankState state = index.data(Qt::UserRole + 1).value<RankState>();

        QRect rect = option.rect.adjusted(2, 2, -2, -2);
        bool isSelected = option.state & QStyle::State_Selected;
        bool isHovered = option.state & QStyle::State_MouseOver;
        bool hasFocus = option.state & QStyle::State_HasFocus;

        const QString status = state.isUnknown() ? QStringLiteral("idle") : state.stateString();
        const bool isDeadlock = (state.currentState == RankExecutionState::Deadlock ||
                                 state.currentState == RankExecutionState::Diverged);
        const bool isFinalizing = state.isFinalizing();
        const bool isExited = state.isExited();
        const bool isIdleOrExited = (state.isIdle() || state.isUnknown() || isExited);
        QString pcStr = (isIdleOrExited || !state.registers.contains(16) ||
                         state.registers.value(16).trimmed().isEmpty())
                            ? QStringLiteral("-")
                            : state.registers.value(16);
        if (!isIdleOrExited && m_view) {
            if (const auto cs = m_view->rankCollectiveState(rankId);
                cs.has_value() && cs->inMpiWait && !cs->callerFile.isEmpty() && cs->callerLine > 0) {
                pcStr = QStringLiteral("%1:%2")
                            .arg(QFileInfo(cs->callerFile).fileName())
                            .arg(cs->callerLine);
            }
        }

        // Determine background and outline colors based on selection, hover, and deadlock state
        const auto& tm = gridlock::core::ThemeManager::instance();
        const auto pal = tm.paletteForTheme(tm.activeThemeId());
        const QColor finBorder = pal.isDark ? QColor(pal.infoHex).lighter(108) : QColor(pal.infoHex).darker(130);
        const QColor bgColor = isSelected ? QColor(pal.selectionBgHex)
                                          : (isDeadlock ? QColor(pal.errorBgHex)
                                                        : (isHovered ? QColor(pal.hoverHex) : QColor(pal.surfaceHex)));
        const QColor borderColor = isSelected ? QColor(pal.accentHex)
                                              : (isDeadlock ? QColor(pal.errorHex)
                                                            : (isFinalizing ? finBorder
                                                                            : (isHovered ? QColor(pal.infoHex)
                                                                                         : QColor(pal.borderHex))));

        QPainterPath path;
        path.addRoundedRect(rect, 3, 3);
        painter->fillPath(path, bgColor);

        QPen borderPen(borderColor);
        borderPen.setWidth((isSelected || isDeadlock) ? 2 : 1);
        painter->setPen(borderPen);
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(path);
        if (hasFocus) {
            QPen focusPen(QColor(pal.accentHex), 1.5, Qt::DashLine);
            painter->setPen(focusPen);
            painter->drawRoundedRect(rect.adjusted(2, 2, -2, -2), 2, 2);
        }

        // Map execution state or plugin rank-badge override to LED status and pill badge color
        const QColor ledColor = m_view ? m_view->effectiveBadgeColorForRank(rankId)
                                       : ServerRackView::badgeColorForState(status);
        const QString badgeText = m_view ? m_view->effectiveBadgeTextForRank(rankId)
                                         : ServerRackView::badgeTextForState(status);

        // Compute dynamic pill width and height from active UI font metrics so states never clip.
        const QFont baseUiFont = gridlock::core::ThemeManager::uiFont();
        const double baseUiPt = baseUiFont.pointSizeF() > 0.0 ? baseUiFont.pointSizeF() : 9.0;
        QFont badgeFont = baseUiFont;
        badgeFont.setPointSizeF((std::max)(8.0, baseUiPt - 1.0));
        badgeFont.setBold(true);
        const QFontMetrics badgeFm(badgeFont);
        const int badgeH = (std::max)(14, badgeFm.height() + 2);
        const int badgeW = (std::min)(rect.width() - 48,
                                    (std::max)(40, badgeFm.horizontalAdvance(badgeText) + 10));
        QRect badgeRect(rect.right() - badgeW - 4, rect.top() + 3, badgeW, badgeH);

        // Top row: Rank [N] header text
        QFont rankFont = baseUiFont;
        rankFont.setPointSizeF((std::max)(8.5, baseUiPt - 0.5));
        rankFont.setBold(true);
        painter->setFont(rankFont);
        const QColor rankTextColor = isExited
                                         ? QColor(pal.mutedTextHex)
                                         : QColor(pal.contrastTextFor(bgColor.name()));
        painter->setPen(rankTextColor);
        const int rankLabelH = (std::max)(14, QFontMetrics(rankFont).height() + 2);
        const int rankLabelW = (std::max)(36, badgeRect.left() - rect.left() - 8);
        painter->drawText(QRect(rect.left() + 6, rect.top() + 3, rankLabelW, rankLabelH),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          QStringLiteral("RANK %1").arg(rankId));

        // State badge pill rendered on top-right
        QPainterPath badgePath;
        badgePath.addRoundedRect(badgeRect, 2, 2);
        QColor badgeBg = ledColor;
        badgeBg.setAlpha(isDeadlock ? 64 : (isFinalizing ? (pal.isDark ? 36 : 24) : 45));
        painter->fillPath(badgePath, badgeBg);
        painter->setPen(ledColor);
        painter->setFont(badgeFont);
        painter->drawText(badgeRect, Qt::AlignCenter, badgeText);

        // Bottom row: Program counter (or NUMA/L3/PCIe topology affinity badge when Topology Overlay is active)
        QFont pcFont = gridlock::core::ThemeManager::codeFont();
        pcFont.setPointSizeF((std::max)(8.0, pcFont.pointSizeF() - 1.5));
        painter->setFont(pcFont);

        QString bottomText = pcStr;
        QColor bottomColor = isIdleOrExited
                                 ? QColor(pal.mutedTextHex)
                                 : (isDeadlock ? QColor(pal.errorHex)
                                               : (isFinalizing ? ledColor
                                                               : (pal.isDark ? QColor(pal.successHex) : QColor(pal.accentHex))));
        if (m_view && m_view->isTopologyOverlayEnabled()) {
            if (const auto topoBinding = m_view->topologyBindingForRank(rankId); topoBinding.has_value()) {
                const QColor numaColors[4] = {
                    QColor(pal.infoHex), QColor(pal.accentHex),
                    QColor(pal.successHex), QColor(pal.warningHex)};
                const bool hasTopoWarn = topoBinding->oversubscribed || topoBinding->crossSocketSplit ||
                                         topoBinding->remoteNumaMemory || topoBinding->remotePcieRoot;
                const QColor stripeColor = hasTopoWarn
                                               ? QColor(topoBinding->oversubscribed ? pal.errorHex : pal.warningHex)
                                               : numaColors[(std::max)(0, topoBinding->numaNodeId) % 4];
                painter->fillRect(QRect(rect.left() + 1, rect.top() + 2, 3, rect.height() - 4), stripeColor);
                bottomText = topoBinding->warningBadge.isEmpty()
                                 ? topoBinding->badgeText
                                 : QStringLiteral("%1 · %2").arg(topoBinding->warningBadge, topoBinding->badgeText);
                bottomColor = hasTopoWarn
                                  ? (gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(stripeColor, bgColor) >= 4.5
                                         ? stripeColor
                                         : QColor(pal.contrastTextFor(bgColor.name())))
                                  : QColor(pal.contrastTextFor(bgColor.name()));
            }
        }
        painter->setPen(bottomColor);
        const QRect pcRect(rect.left() + 6, rect.bottom() - QFontMetrics(pcFont).height() - 2, rect.width() - 12, QFontMetrics(pcFont).height() + 2);
        const QString elidedPc = QFontMetrics(pcFont).elidedText(bottomText, Qt::ElideMiddle, pcRect.width());
        painter->drawText(pcRect, Qt::AlignLeft | Qt::AlignVCenter, elidedPc);

        painter->restore();
    }

    /**
     * @brief Computes font-metric scaled card size hint for each rank blade item.
     */
    QSize sizeHint(const QStyleOptionViewItem &/*option*/, const QModelIndex &/*index*/) const override {
        QFont rankFont = gridlock::core::ThemeManager::uiFont();
        rankFont.setPointSizeF((std::max)(8.0, rankFont.pointSizeF() - 1.0));
        rankFont.setBold(true);
        QFont pcFont = gridlock::core::ThemeManager::codeFont();
        pcFont.setPointSizeF((std::max)(8.0, pcFont.pointSizeF() - 1.5));
        const int w = (std::max)(136, QFontMetrics(pcFont).horizontalAdvance(QStringLiteral("0x00007fff123456")) + 16);
        const int h = (std::max)(34, QFontMetrics(rankFont).height() + QFontMetrics(pcFont).height() + 12);
        return QSize(w, h);
    }

private:
    ServerRackView* m_view;
};

}  // namespace

namespace detail {

QStyledItemDelegate* createServerNodeDelegate(ServerRackView* view, QObject* parent) {
    return new ServerNodeDelegate(view, parent);
}

}  // namespace detail

QString ServerRackView::badgeTextForState(const QString& state) {
    const QString s = state.trimmed().toLower();
    if (s == QStringLiteral("running")) return QStringLiteral("RUN");
    if (s == QStringLiteral("finalizing")) return QStringLiteral("FINALIZING");
    if (s == QStringLiteral("stopped") || s == QStringLiteral("paused")) return QStringLiteral("BRK");
    if (s == QStringLiteral("deadlock") || s == QStringLiteral("deadlocked")) return QStringLiteral("DLOCK");
    if (s == QStringLiteral("diverged")) return QStringLiteral("DIV");
    if (s == QStringLiteral("exited")) return QStringLiteral("EXIT");
    return QStringLiteral("IDLE");
}

QColor ServerRackView::badgeColorForState(const QString& state) {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QString s = state.trimmed().toLower();
    if (s == QStringLiteral("running")) return pal.isDark ? QColor(QStringLiteral("#2ecc71")) : QColor(QStringLiteral("#166534"));
    if (s == QStringLiteral("finalizing")) {
        const QColor infoCol(pal.infoHex);
        return pal.isDark ? infoCol.lighter(108) : infoCol.darker(130);
    }
    if (s == QStringLiteral("stopped") || s == QStringLiteral("paused"))
        return pal.isDark ? QColor(QStringLiteral("#f1c40f")) : QColor(QStringLiteral("#92400e"));
    if (s == QStringLiteral("deadlock") || s == QStringLiteral("deadlocked") || s == QStringLiteral("diverged"))
        return pal.isDark ? QColor(QStringLiteral("#f44747")) : QColor(QStringLiteral("#991b1b"));
    if (s == QStringLiteral("exited")) return pal.isDark ? QColor(QStringLiteral("#64748b")) : QColor(QStringLiteral("#475569"));
    return QColor(pal.mutedTextHex);
}

QString ServerRackView::effectiveBadgeTextForRank(int rankId) const {
    if (m_pluginBridge && m_pluginBridge->debuggerRegistry()) {
        if (const auto ov = m_pluginBridge->debuggerRegistry()->rankBadgeForRank(rankId); ov.has_value()) {
            return ov->badgeText;
        }
    }
    const QString st = rankStateForRank(rankId).trimmed().toLower();
    if (st != QStringLiteral("idle") && st != QStringLiteral("exited") && st != QStringLiteral("running")) {
        const auto it = m_collectiveStates.constFind(rankId);
        if (it != m_collectiveStates.constEnd() && it.value().inMpiWait && !it.value().statusBadge.isEmpty()) {
            return it.value().statusBadge;
        }
    }
    return badgeTextForState(rankStateForRank(rankId));
}

QColor ServerRackView::effectiveBadgeColorForRank(int rankId) const {
    if (m_pluginBridge && m_pluginBridge->debuggerRegistry()) {
        if (const auto ov = m_pluginBridge->debuggerRegistry()->rankBadgeForRank(rankId); ov.has_value()) {
            const auto pal = gridlock::core::ThemeManager::activePalette();
            switch (ov->severity) {
                case GRIDLOCK_BADGE_ERROR: return QColor(pal.errorHex);
                case GRIDLOCK_BADGE_WARNING: return QColor(pal.warningHex);
                case GRIDLOCK_BADGE_SUCCESS: return QColor(pal.successHex);
                default: return QColor(pal.infoHex);
            }
        }
    }
    const QString st = rankStateForRank(rankId).trimmed().toLower();
    if (st != QStringLiteral("idle") && st != QStringLiteral("exited") && st != QStringLiteral("running")) {
        const auto it = m_collectiveStates.constFind(rankId);
        if (it != m_collectiveStates.constEnd() && it.value().inMpiWait) {
            const auto pal = gridlock::core::ThemeManager::activePalette();
            return QColor(it.value().mismatch ? pal.errorHex : pal.warningHex);
        }
    }
    return badgeColorForState(rankStateForRank(rankId));
}

void ServerRackView::setRankCollectiveState(int rankId, const gridlock::core::RankCollectiveState& info) {
    if (rankId < 0) return;
    m_collectiveStates.insert(rankId, info);
    if (rankId < count()) {
        if (QListWidgetItem* it = item(rankId)) {
            if (info.inMpiWait) {
                const QString loc = (!info.callerFile.isEmpty() && info.callerLine > 0)
                                        ? QStringLiteral("%1:%2").arg(info.callerFile).arg(info.callerLine)
                                        : info.callerFunc;
                it->setToolTip(tr("Rank %1: %2\nCaller: %3 (%4)")
                                   .arg(rankId)
                                   .arg(info.statusBadge, info.callerFunc, loc));
            } else {
                it->setToolTip(QString());
            }
        }
    }
    if (viewport()) viewport()->update();
}

void ServerRackView::clearRankCollectiveStates() {
    if (m_collectiveStates.isEmpty()) return;
    m_collectiveStates.clear();
    if (viewport()) viewport()->update();
}

std::optional<gridlock::core::RankCollectiveState> ServerRackView::rankCollectiveState(int rankId) const {
    const auto it = m_collectiveStates.constFind(rankId);
    if (it == m_collectiveStates.constEnd()) return std::nullopt;
    return it.value();
}

void ServerRackView::paintEvent(QPaintEvent* event) {
    QListWidget::paintEvent(event);
    if (visibleRankCount() > 0 || !viewport()) return;
    QPainter p(viewport());
    const auto pal = gridlock::core::ThemeManager::activePalette();
    p.setPen(QColor(pal.mutedTextHex));
    p.setFont(gridlock::core::ThemeManager::uiFont());
    const QString hint = (count() == 0)
                             ? tr("No active MPI ranks.\nStart a debug session to populate the server rack.")
                             : tr("No ranks match the current filter.");
    p.drawText(viewport()->rect().adjusted(12, 12, -12, -12), Qt::AlignCenter | Qt::TextWordWrap, hint);
}

/**
 * @brief Returns active list canvas background color according to the theme.
 */
QColor ServerRackView::activeCanvasBackgroundColor() const {
    return palette().color(QPalette::Base);
}

/**
 * @brief Reloads widget styling according to the active theme palette.
 */
void ServerRackView::reloadStyle() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    QPalette p = palette();
    p.setColor(QPalette::Base, QColor(pal.canvasHex));
    p.setColor(QPalette::Window, QColor(pal.canvasHex));
    p.setColor(QPalette::Text, QColor(pal.textHex));
    setPalette(p);
    setStyleSheet(QStringLiteral(
        "QListWidget { background-color: %1; color: %2; border: none; }")
        .arg(pal.canvasHex, pal.textHex));
    if (viewport()) {
        viewport()->setPalette(p);
        viewport()->setStyleSheet(QStringLiteral("background-color: %1; border: none;").arg(pal.canvasHex));
    }
    update();
}

void ServerRackView::setTopologyOverlayEnabled(bool enabled) {
    if (m_topologyOverlayEnabled == enabled) return;
    m_topologyOverlayEnabled = enabled;
    if (viewport()) viewport()->update();
}

void ServerRackView::setTopologyBindings(const gridlock::core::hpc::TopologyBindingAudit& audit) {
    m_topologyBindings.clear();
    m_topologySummary = audit.summaryText;
    for (const auto& b : audit.bindings) {
        if (b.entityId >= 0 && b.entityId < 256) {
            m_topologyBindings.insert(b.entityId, b);
        }
    }
    for (int i = 0; i < count(); ++i) {
        if (auto* it = item(i)) {
            const int r = it->data(Qt::UserRole).toInt();
            if (m_topologyBindings.contains(r)) {
                const auto& b = m_topologyBindings[r];
                QString tip = it->toolTip();
                if (!b.detailTooltip.isEmpty()) {
                    if (!tip.isEmpty()) tip += QStringLiteral("\n\n");
                    tip += b.detailTooltip;
                    it->setToolTip(tip);
                }
            }
        }
    }
    if (viewport()) viewport()->update();
}

std::optional<gridlock::core::hpc::TopologyEntityBinding> ServerRackView::topologyBindingForRank(
    int rankId) const {
    if (!m_topologyBindings.contains(rankId)) return std::nullopt;
    return m_topologyBindings.value(rankId);
}

}  // namespace gridlock::ui
