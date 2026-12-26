/**
 * @file ServerRackView.cpp
 * @brief MPI rank topology rack state model, filtering, selection, and context menu actions.
 *
 * Implements the ServerRackView widget's rank state updates, PC extraction, state/subset/
 * communicator filtering, selection handling, and context menus. Custom blade painting,
 * badge resolution, and collective/topology overlays live in ServerRackViewRendering.cpp.
 */

#include "ServerRackView.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include <algorithm>
#include <memory>
#include <QContextMenuEvent>
#include <QMenu>
#include <QStyledItemDelegate>
#include <QTimer>

namespace gridlock::ui {

namespace detail {
QStyledItemDelegate* createServerNodeDelegate(ServerRackView* view, QObject* parent);
}  // namespace detail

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
    setItemDelegate(detail::createServerNodeDelegate(this, this));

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
        st.registers[16] = QStringLiteral("-");
        idleRanks.append(st);
    }
    updateRanks(idleRanks);
}

/**
 * @brief Batch updates all rank blade nodes in the rack view.
 * @param ranks List of incoming RankState snapshots.
 */
void ServerRackView::updateRanks(const QList<RankState>& ranks) {
    QList<RankState> sortedRanks;
    sortedRanks.reserve(ranks.size());
    for (int i = 0; i < ranks.size(); ++i) {
        RankState st = ranks[i];
        if (st.rankId < 0) st.rankId = i;
        sortedRanks.append(std::move(st));
    }
    std::stable_sort(sortedRanks.begin(), sortedRanks.end(),
                     [](const RankState& a, const RankState& b) { return a.rankId < b.rankId; });

    m_rankCount = sortedRanks.size();
    m_selectedRank = sortedRanks.isEmpty() ? 0 : sortedRanks.first().rankId;
    m_states.clear();
    m_cachedRankPcs.clear();
    clear();

    for (int i = 0; i < sortedRanks.size(); ++i) {
        RankState st = sortedRanks[i];
        const int rankId = st.rankId;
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
    if (rank < 0 || rank >= gridlock::core::mpi::kMaxMpiRanks) {
        return;
    }
    RankState normalized = state;
    normalized.rankId = rank;
    const bool isIdle = (normalized.isIdle() || normalized.isExited());
    const bool isRunning = normalized.isRunning();
    const QString rawReg16 = normalized.registers.value(16).trimmed();
    const bool hasExplicitHexPc = rawReg16.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive);
    if (isIdle) {
        normalized.registers[16] = QStringLiteral("-");
        normalized.userAnchorAddress = 0ULL;
    } else if (isRunning && !hasExplicitHexPc) {
        normalized.registers[16] = QStringLiteral("RUNNING...");
        normalized.userAnchorAddress = 0ULL;
    } else if (rawReg16.isEmpty()) {
        const uint64_t pc = extractPcFromState(rank, normalized);
        normalized.registers[16] = (pc != 0ULL) ? QStringLiteral("0x%1").arg(pc, 8, 16, QChar('0')) : QStringLiteral("-");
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
    if (rankId < 0 || count() <= 0) {
        return false;
    }
    int rowIdx = -1;
    if (rankId < count() && item(rankId) && item(rankId)->data(Qt::UserRole).toInt() == rankId) {
        rowIdx = rankId;
    } else {
        for (int i = 0; i < count(); ++i) {
            if (item(i) && item(i)->data(Qt::UserRole).toInt() == rankId) {
                rowIdx = i;
                break;
            }
        }
    }
    if (rowIdx < 0) {
        return false;
    }
    m_selectedRank = rankId;
    setCurrentRow(rowIdx);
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

}  // namespace gridlock::ui

