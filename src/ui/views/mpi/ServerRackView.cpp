/**
 * @file ServerRackView.cpp
 * @brief MPI rank topology rack visualizer and delegate renderer.
 *
 * Implements the ServerRackView widget and its custom item delegate ServerNodeDelegate,
 * rendering each MPI rank as a hardware blade card with execution state indicators,
 * program counter readouts, and cluster divergence telemetry.
 */

#include "ServerRackView.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include <memory>
#include <QApplication>
#include <QContextMenuEvent>
#include <QFileInfo>
#include <QMenu>
#include <QPalette>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>
#include <QTimer>

namespace gridlock::ui {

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
                            ? QStringLiteral("—")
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

/**
 * @brief Constructs the ServerRackView widget.
 *
 * Configures the list view into horizontal wrapping icon mode to render a grid
 * of compact server blade nodes.
 *
 * @param parent Optional parent widget.
 */
ServerRackView::ServerRackView(QWidget *parent) : QListWidget(parent) {
    // Layout nodes horizontally wrapping across available width
    setViewMode(QListView::IconMode);
    setFlow(QListView::LeftToRight);
    setWrapping(true);
    setResizeMode(QListView::Adjust);
    setSpacing(3);
    setContentsMargins(2, 2, 2, 2);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    // Install the custom node painter delegate
    setItemDelegate(new ServerNodeDelegate(this, this));

    // Coalesce burst per-rank state updates into a single ranksUpdated emission.
    m_ranksUpdatedTimer = new QTimer(this);
    m_ranksUpdatedTimer->setSingleShot(true);
    m_ranksUpdatedTimer->setInterval(16);
    connect(m_ranksUpdatedTimer, &QTimer::timeout, this, [this]() {
        emit ranksUpdated(rankPcAddresses());
    });

    // Connect user clicks and keyboard selection changes to selection dispatcher
    connect(this, &QListWidget::itemClicked, this, &ServerRackView::onItemClicked);
    connect(this, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem* current, QListWidgetItem*) {
              if (!current || signalsBlocked()) return;
              const int rankId = current->data(Qt::UserRole).toInt();
              if (rankId != m_selectedRank) {
                m_selectedRank = rankId;
                viewport()->update();
                emit rankSelected(rankId, rankPcAddress(rankId));
              }
            });
    reloadStyle();
    connect(&gridlock::core::ThemeManager::instance(),
            &gridlock::core::ThemeManager::themeModeChanged,
            this, [this](bool) {
              gridlock::core::ThemeManager::syncOrDeferTheme(
                  this, [this]() { reloadStyle(); });
            });
}

/**
 * @brief Parses or extracts a program counter address from rank state telemetry.
 *
 * Inspects register index 16 (RIP on x86_64) or currentFunction string, converting
 * hex strings to uint64_t. Returns 0ULL when the rank is in IDLE or EXITED state.
 *
 * @param rankId Rank index.
 * @param state Rank state structure.
 * @return Extracted 64-bit instruction pointer address, or 0ULL when idle.
 */
uint64_t ServerRackView::extractPcFromState(int rankId, const RankState& state) {
    if (state.isIdle() || state.isExited()) {
        return 0ULL;
    }
    // Helper to safely parse hexadecimal address strings
    auto tryParseHex = [](QString raw, uint64_t* outVal) -> bool {
        raw = raw.trimmed();
        if (raw.isEmpty()) {
            return false;
        }
        const int spaceIdx = raw.indexOf(' ');
        if (spaceIdx > 0) {
            raw = raw.left(spaceIdx);
        }
        if (!raw.startsWith("0x", Qt::CaseInsensitive)) {
            return false;
        }
        raw = raw.mid(2);
        bool ok = false;
        const uint64_t val = raw.toULongLong(&ok, 16);
        if (ok && val != 0ULL) {
            *outVal = val;
            return true;
        }
        return false;
    };

    uint64_t parsed = 0ULL;
    // Check if register 16 (x86 RIP) contains a valid parseable address
    if (state.registers.contains(16) && tryParseHex(state.registers.value(16), &parsed)) {
        return parsed;
    }
    // Check if current function string contains a hex address
    if (!state.currentFunction.isEmpty() && tryParseHex(state.currentFunction, &parsed)) {
        return parsed;
    }
    // No active instruction pointer reported for this rank.
    Q_UNUSED(rankId);
    return 0ULL;
}

/**
 * @brief Resets the cluster rack view into pre-launch idle cards with zero mock addresses.
 * @param count Number of rank nodes to generate.
 */
void ServerRackView::resetRanks(int count) {
    setSessionIdle(count);
}

/**
 * @brief Places all configured rank cards into pre-launch IDLE state with no instruction address.
 * @param configuredRanks Number of configured MPI ranks (-np).
 */
void ServerRackView::setSessionIdle(int configuredRanks) {
    const int n = (std::clamp)(configuredRanks, 1, gridlock::core::mpi::kMaxMpiRanks);
    QList<RankState> idleRanks;
    idleRanks.reserve(n);
    for (int i = 0; i < n; ++i) {
        RankState st;
        st.rankId = i;
        st.currentState = RankExecutionState::Idle;
        st.registers[16] = QStringLiteral("—");
        idleRanks.append(st);
    }
    updateRanks(idleRanks);
}

/**
 * @brief Batch updates all rank blade nodes in the rack view.
 * @param ranks List of incoming RankState snapshots.
 */
void ServerRackView::updateRanks(const QList<RankState>& ranks) {
    m_rankCount = ranks.size();
    m_selectedRank = 0;
    m_states.clear();
    m_cachedRankPcs.clear();
    clear();

    for (int i = 0; i < ranks.size(); ++i) {
        RankState st = ranks[i];
        const int rankId = (st.rankId >= 0) ? st.rankId : i;
        st.rankId = rankId;
        const bool isIdle = (st.isIdle() || st.isExited());
        const bool isRunning = st.isRunning();
        const QString rawReg16 = st.registers.value(16).trimmed();
        const bool hasExplicitHexPc = rawReg16.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive);
        // Ensure register 16 holds a dash when idle/exited, RUNNING... when running without an explicit preview PC, or formatted PC
        if (isIdle) {
            st.registers[16] = QStringLiteral("-");
            st.userAnchorAddress = 0ULL;
        } else if (isRunning && !hasExplicitHexPc) {
            st.registers[16] = QStringLiteral("RUNNING...");
            st.userAnchorAddress = 0ULL;
        } else if (rawReg16.isEmpty()) {
            const uint64_t pc = extractPcFromState(rankId, st);
            st.registers[16] = (pc != 0ULL) ? QStringLiteral("0x%1").arg(pc, 8, 16, QChar('0')) : QStringLiteral("-");
        }
        m_states[rankId] = st;
        if (const uint64_t pc = extractPcFromState(rankId, st); pc != 0ULL) {
            m_cachedRankPcs.insert(rankId, pc);
        }

        // Allocate and associate item with rank data
        auto* item = new QListWidgetItem(this);
        item->setData(Qt::UserRole, rankId);
        item->setData(Qt::UserRole + 1, QVariant::fromValue(st));
        addItem(item);
    }

    if (count() > 0) {
        setCurrentRow(0);
    }
    applyStateFilter();
    viewport()->update();
    // Notify connected views (DisassemblyView) of all rank positions
    emit ranksUpdated(rankPcAddresses());
}

/**
 * @brief Updates an individual rank's state, dynamically growing the item list if needed.
 * @param rank Zero-based rank index.
 * @param state Updated RankState.
 */
void ServerRackView::updateRankState(int rank, const RankState& state) {
    if (rank < 0) {
        return;
    }
    RankState normalized = state;
    normalized.rankId = rank;
    const bool isIdle = (normalized.isIdle() || normalized.isExited());
    const bool isRunning = normalized.isRunning();
    const QString rawReg16 = normalized.registers.value(16).trimmed();
    const bool hasExplicitHexPc = rawReg16.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive);
    if (isIdle) {
        normalized.registers[16] = QStringLiteral("—");
        normalized.userAnchorAddress = 0ULL;
    } else if (isRunning && !hasExplicitHexPc) {
        normalized.registers[16] = QStringLiteral("RUNNING...");
        normalized.userAnchorAddress = 0ULL;
    } else if (rawReg16.isEmpty()) {
        const uint64_t pc = extractPcFromState(rank, normalized);
        normalized.registers[16] = (pc != 0ULL) ? QStringLiteral("0x%1").arg(pc, 8, 16, QChar('0')) : QStringLiteral("—");
    }
    m_states[rank] = normalized;

    // Dynamically expand list items if the updated rank index exceeds current count
    const bool grewCount = (count() <= rank);
    while (count() <= rank) {
        const int idx = count();
        RankState placeholder;
        placeholder.rankId = idx;
        placeholder.currentState = RankExecutionState::Idle;
        placeholder.registers[16] = QStringLiteral("-");
        if (m_states.find(idx) == m_states.end()) {
            m_states[idx] = placeholder;
        }
        auto* item = new QListWidgetItem(this);
        item->setData(Qt::UserRole, idx);
        item->setData(Qt::UserRole + 1, QVariant::fromValue(m_states[idx]));
        const bool phStateOk = stateMatchesFilter(m_states[idx].stateString(), m_stateFilter);
        const bool phSubsetOk = !m_hasRankSubsetFilter || m_rankSubsetFilter.contains(idx);
        const bool phCommOk = !m_hasCommFilter || m_commRankFilter.contains(idx);
        item->setHidden(!(phStateOk && phSubsetOk && phCommOk));
        addItem(item);
    }
    const uint64_t newPc = extractPcFromState(rank, normalized);
    bool pcChanged = false;
    if (newPc != 0ULL) {
        pcChanged = (m_cachedRankPcs.value(rank, 0ULL) != newPc);
        m_cachedRankPcs.insert(rank, newPc);
    } else {
        pcChanged = (m_cachedRankPcs.remove(rank) > 0);
    }
    m_rankCount = count();
    if (QListWidgetItem* item = this->item(rank)) {
        item->setData(Qt::UserRole + 1, QVariant::fromValue(normalized));
        const bool stateOk = stateMatchesFilter(normalized.stateString(), m_stateFilter);
        const bool subsetOk = !m_hasRankSubsetFilter || m_rankSubsetFilter.contains(rank);
        const bool commOk = !m_hasCommFilter || m_commRankFilter.contains(rank);
        item->setHidden(!(stateOk && subsetOk && commOk));
        const QString pc = normalized.registers.value(16);
        QString commNote;
        if (m_hasCommFilter && m_commSubRankByWorldRank.contains(rank)) {
            commNote = QStringLiteral("\nSub-comm rank: %1").arg(m_commSubRankByWorldRank.value(rank));
        }
        item->setToolTip(QStringLiteral("Rank %1 (%2)%3%4")
                             .arg(rank)
                             .arg(badgeTextForState(normalized.stateString()))
                             .arg(pc.isEmpty() ? QString() : QStringLiteral("\nPC: %1").arg(pc))
                             .arg(commNote));
        doItemsLayout();
        viewport()->update();
        update();
    }
    if (pcChanged || grewCount) {
        if (m_ranksUpdatedTimer) m_ranksUpdatedTimer->start();
        else emit ranksUpdated(rankPcAddresses());
    }
}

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

void ServerRackView::setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge) {
    if (m_rankBadgesConn) QObject::disconnect(m_rankBadgesConn);
    m_pluginBridge = bridge;
    if (m_pluginBridge && m_pluginBridge->debuggerRegistry()) {
        m_rankBadgesConn = connect(
            m_pluginBridge->debuggerRegistry(),
            &gridlock::core::plugins::DebuggerExtensionRegistry::rankBadgesChanged,
            this, [this]() {
                if (viewport()) viewport()->update();
                update();
            });
        connect(m_pluginBridge, &QObject::destroyed, this, [this]() {
            if (m_rankBadgesConn) QObject::disconnect(m_rankBadgesConn);
            m_pluginBridge.clear();
        });
    }
    if (viewport()) viewport()->update();
    update();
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

bool ServerRackView::stateMatchesFilter(const QString& state, const QString& filter) {
    const QString f = filter.trimmed().toLower();
    if (f.isEmpty() || f == QStringLiteral("all")) return true;
    const QString s = state.trimmed().toLower();
    if (f == QStringLiteral("deadlock") || f == QStringLiteral("diverged"))
        return s == QStringLiteral("deadlock") || s == QStringLiteral("deadlocked") || s == QStringLiteral("diverged");
    if (f == QStringLiteral("stopped") || f == QStringLiteral("paused"))
        return s == QStringLiteral("stopped") || s == QStringLiteral("paused");
    if (f == QStringLiteral("deadlock_stopped"))
        return s == QStringLiteral("deadlock") || s == QStringLiteral("deadlocked") ||
               s == QStringLiteral("diverged") || s == QStringLiteral("stopped") || s == QStringLiteral("paused");
    if (f == QStringLiteral("running"))
        return s == QStringLiteral("running") || s == QStringLiteral("finalizing");
    if (f == QStringLiteral("exited")) return s == QStringLiteral("exited");
    return s == f;
}

void ServerRackView::setStateFilter(const QString& filter) {
    const QString normalized = filter.trimmed().isEmpty() ? QStringLiteral("all") : filter.trimmed().toLower();
    if (m_stateFilter == normalized) return;
    m_stateFilter = normalized;
    applyStateFilter();
}

int ServerRackView::visibleRankCount() const {
    int visible = 0;
    for (int i = 0; i < count(); ++i) {
        if (const QListWidgetItem* it = item(i); it && !it->isHidden()) ++visible;
    }
    return visible;
}

void ServerRackView::setRankSubsetFilter(const QSet<int>& allowedRanks) {
    m_hasRankSubsetFilter = true;
    m_rankSubsetFilter = allowedRanks;
    applyStateFilter();
}

void ServerRackView::clearRankSubsetFilter() {
    if (!m_hasRankSubsetFilter) return;
    m_hasRankSubsetFilter = false;
    m_rankSubsetFilter.clear();
    applyStateFilter();
}

void ServerRackView::setCommunicatorFilter(const std::optional<gridlock::core::mpi::MpiCommunicatorInfo>& comm) {
    if (!comm.has_value() || comm->id.isEmpty() || comm->id == QLatin1String("MPI_COMM_WORLD")) {
        clearCommunicatorFilter();
        return;
    }
    m_hasCommFilter = true;
    m_activeCommId = comm->id;
    m_commRankFilter = comm->worldRankSet();
    m_commSubRankByWorldRank = comm->subRankByWorldRank;
    applyStateFilter();
}

void ServerRackView::clearCommunicatorFilter() {
    if (!m_hasCommFilter && m_activeCommId.isEmpty()) return;
    m_hasCommFilter = false;
    m_activeCommId.clear();
    m_commRankFilter.clear();
    m_commSubRankByWorldRank.clear();
    applyStateFilter();
}

QHash<int, QString> ServerRackView::rankStateStrings() const {
    QHash<int, QString> out;
    out.reserve(static_cast<qsizetype>(m_states.size()));
    for (const auto& kv : m_states) {
        out.insert(kv.first, kv.second.stateString());
    }
    return out;
}

void ServerRackView::applyStateFilter() {
    for (int i = 0; i < count(); ++i) {
        if (QListWidgetItem* it = item(i)) {
            const int rankId = it->data(Qt::UserRole).toInt();
            const RankState st = it->data(Qt::UserRole + 1).value<RankState>();
            const bool stateOk = stateMatchesFilter(st.stateString(), m_stateFilter);
            const bool subsetOk = !m_hasRankSubsetFilter || m_rankSubsetFilter.contains(rankId);
            const bool commOk = !m_hasCommFilter || m_commRankFilter.contains(rankId);
            it->setHidden(!(stateOk && subsetOk && commOk));
            const QString pc = st.registers.value(16);
            QString commNote;
            if (m_hasCommFilter && m_commSubRankByWorldRank.contains(rankId)) {
                commNote = QStringLiteral("\nSub-comm rank: %1").arg(m_commSubRankByWorldRank.value(rankId));
            }
            it->setToolTip(QStringLiteral("Rank %1 (%2)%3%4")
                               .arg(rankId)
                               .arg(badgeTextForState(st.stateString()))
                               .arg(pc.isEmpty() ? QString() : QStringLiteral("\nPC: %1").arg(pc))
                               .arg(commNote));
        }
    }
    doItemsLayout();
    viewport()->update();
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
 * @brief Returns the 64-bit program counter address for a specified rank.
 * @param rankId Rank index.
 * @return 64-bit address or 0 if rank not tracked or idle.
 */
uint64_t ServerRackView::rankPcAddress(int rankId) const {
    auto it = m_states.find(rankId);
    if (it == m_states.end()) {
        return 0ULL;
    }
    return extractPcFromState(rankId, it->second);
}

/**
 * @brief Constructs a mapping of all active ranks to their current program counters.
 * @return Map of rank ID to 64-bit PC address (omitting idle ranks with 0ULL PC).
 */
QHash<int, uint64_t> ServerRackView::rankPcAddresses() const {
    QHash<int, uint64_t> ordered;
    for (auto it = m_cachedRankPcs.cbegin(); it != m_cachedRankPcs.cend(); ++it) {
        ordered.insert(it.key(), it.value());
    }
    return ordered;
}

/**
 * @brief Selects a rank node programmatically, updating highlights and firing rankSelected.
 * @param rankId Zero-based rank index.
 * @return True if rank was within range; false otherwise.
 */
bool ServerRackView::selectRank(int rankId) {
    if (rankId < 0 || rankId >= count()) {
        return false;
    }
    m_selectedRank = rankId;
    setCurrentRow(rankId);
    viewport()->update();

    const uint64_t pcAddr = rankPcAddress(rankId);
    emit rankSelected(rankId, pcAddr);
    return true;
}

/**
 * @brief Handles user click events on individual rank cards.
 * @param item Pointer to the clicked list item.
 */
void ServerRackView::onItemClicked(QListWidgetItem* item) {
    if (item) {
        int rankId = item->data(Qt::UserRole).toInt();
        selectRank(rankId);
    }
}

QMenu* ServerRackView::createContextMenuForRank(int rankId, QWidget* menuParent) {
    if (rankId < 0 || rankId >= count()) return nullptr;
    selectRank(rankId);
    const auto stIt = m_states.find(rankId);
    const RankState st = (stIt != m_states.end()) ? stIt->second : RankState{};
    const QString stateStr = st.isUnknown() ? QStringLiteral("idle") : st.stateString();

    auto* menu = new QMenu(menuParent ? menuParent : this);
    menu->addAction(tr("Focus Rank %1 (%2)").arg(rankId).arg(badgeTextForState(stateStr)),
                    this, [this, rankId]() { selectRank(rankId); });
    menu->addSeparator();
    QAction* pauseAct = menu->addAction(tr("Pause Rank %1").arg(rankId),
                                        this, [this, rankId]() { emit pauseRankRequested(rankId); });
    pauseAct->setObjectName(QStringLiteral("rankCtxPauseAction"));
    QAction* contAct = menu->addAction(tr("Continue Rank %1").arg(rankId),
                                       this, [this, rankId]() { emit continueRankRequested(rankId); });
    contAct->setObjectName(QStringLiteral("rankCtxContinueAction"));
    QAction* isolateAct = menu->addAction(tr("Isolate Scope to Rank %1").arg(rankId),
                                          this, [this, rankId]() { emit isolateRankScopeRequested(rankId); });
    isolateAct->setObjectName(QStringLiteral("rankCtxIsolateScopeAction"));
    QAction* memAct = menu->addAction(tr("Open Memory View at Rank %1").arg(rankId),
                                      this, [this, rankId]() { emit openMemoryAtRankRequested(rankId); });
    memAct->setObjectName(QStringLiteral("rankCtxOpenMemAction"));

    if (m_pluginBridge != nullptr) {
        const auto matches = m_pluginBridge->matchingContextActions(GRIDLOCK_SURFACE_RANK_LIST, stateStr.left(2048));
        if (!matches.isEmpty()) {
            menu->addSeparator();
            QMenu* plugSub = menu->addMenu(tr("Plugin Actions"));
            plugSub->setObjectName(QStringLiteral("rankListPluginActionsMenu"));
            const uint64_t pcAddr = rankPcAddress(rankId);
            for (const auto& act : matches) {
                const QString actId = act.actionId;
                QAction* pAct = plugSub->addAction(act.menuLabel);
                pAct->setObjectName(QStringLiteral("pluginCtxAct_") + actId);
                connect(pAct, &QAction::triggered, this, [this, actId, rankId, pcAddr, st, stateStr]() {
                    if (m_pluginBridge == nullptr) return;
                    const QByteArray symUtf8 = (st.currentFunction.isEmpty() ? stateStr : st.currentFunction).toUtf8();
                    const QByteArray stateUtf8 = stateStr.toUtf8();
                    const QByteArray fileUtf8 = st.currentFile.toUtf8();
                    GridLockSurfaceContext ctx = {};
                    ctx.struct_size = static_cast<uint32_t>(sizeof(GridLockSurfaceContext));
                    ctx.abi_major = GRIDLOCK_PLUGIN_ABI_MAJOR;
                    ctx.abi_minor = GRIDLOCK_PLUGIN_ABI_MINOR;
                    ctx.surface = GRIDLOCK_SURFACE_RANK_LIST;
                    ctx.rank = rankId;
                    ctx.frame_level = 0;
                    ctx.line = (st.currentLine > 0) ? st.currentLine : -1;
                    ctx.column = -1;
                    ctx.bp_id = -1;
                    ctx.address = pcAddr;
                    ctx.symbol_utf8 = symUtf8.constData();
                    ctx.type_utf8 = stateUtf8.constData();
                    ctx.file_utf8 = fileUtf8.isEmpty() ? nullptr : fileUtf8.constData();
                    ctx.selected_text_utf8 = stateUtf8.constData();
                    (void)m_pluginBridge->invokeContextAction(actId, ctx);
                });
            }
        }
    }
    return menu;
}

void ServerRackView::contextMenuEvent(QContextMenuEvent* event) {
    if (!event) return;
    QListWidgetItem* clicked = itemAt(event->pos());
    if (!clicked && currentItem()) clicked = currentItem();
    if (!clicked) return;
    const int rankId = clicked->data(Qt::UserRole).toInt();
    std::unique_ptr<QMenu> menu(createContextMenuForRank(rankId, this));
    if (menu) menu->exec(event->globalPos());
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

