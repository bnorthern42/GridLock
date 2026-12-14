#pragma once

/**
 * @file ServerRackView.hpp
 * @brief MPI server rack topology visualizer and rank selector.
 *
 * Implements a list-based representation of computing nodes/ranks in an MPI
 * job, displaying rank status, current program counter (PC), and emitting
 * synchronization signals when ranks are selected or updated.
 */

#include <QList>
#include <QListWidget>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QString>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include "../../../RankState.hpp"
#include "../../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../../../core/hpc/topology/HardwareTopologyProbe.hpp"
#include "../../../core/mpi/MpiCommunicatorRegistry.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"

class QContextMenuEvent;
class QMenu;
class QTimer;

namespace gridlock::core::hpc {
using RankState = ::gridlock::RankState;
}  // namespace gridlock::core::hpc

namespace gridlock::ui {

/**
 * @class ServerRackView
 * @brief Widget displaying MPI cluster rank nodes and their operational states.
 *
 * Renders each rank as a distinct node item with status indicators (Running,
 * Paused, Diverged, Terminated) and program counter values. Allows selecting
 * ranks to direct debugging views (registers, disassembly, memory) to that rank.
 *
 * @par Rendering & Cache Behavior
 * Sizes rank cards dynamically from `QFontMetrics(ThemeManager::uiFont())` and elides program-counter
 * addresses with `Qt::ElideMiddle`, re-applying WCAG-compliant light/dark status badges on theme changes.
 */
class ServerRackView : public QListWidget {
    Q_OBJECT

public:
    /**
     * @brief Constructs a new ServerRackView.
     * @param parent Optional parent widget.
     */
    explicit ServerRackView(QWidget *parent = nullptr);

    /**
     * @brief Destructor.
     */
    ~ServerRackView() override = default;

    /**
     * @brief Reinitializes the rack list with a specific number of default ranks.
     * @param count Total rank count.
     */
    void resetRanks(int count);

    /**
     * @brief Places all configured rank cards into pre-launch IDLE state with no instruction address.
     * @param configuredRanks Number of configured MPI ranks (-np).
     */
    void setSessionIdle(int configuredRanks);

    /**
     * @brief Batch updates the states of multiple ranks.
     * @param ranks List of RankState snapshots.
     */
    void updateRanks(const QList<RankState>& ranks);

    /**
     * @brief Returns active list canvas background color according to the theme.
     * @return Resolved QColor corresponding to active theme canvas base.
     */
    QColor activeCanvasBackgroundColor() const;

    /**
     * @brief Reloads widget styling according to the active theme palette.
     */
    Q_INVOKABLE void reloadStyle();

    /**
     * @brief Updates the execution state of an individual rank node.
     * @param rank Zero-based rank index.
     * @param state New RankState.
     */
    void updateRankState(int rank, const RankState& state);

    /**
     * @brief Returns the total number of rank nodes rendered in the view.
     * @return Rank count.
     */
    int rankNodeCount() const { return count(); }

    /**
     * @brief Selects a rank programmatically.
     * @param rankId Zero-based rank identifier.
     * @return True if rank was found and selected; false otherwise.
     */
    bool selectRank(int rankId);

    /** @brief Retrieves the currently selected rank ID. */
    int selectedRank() const { return m_selectedRank; }

    /** @brief Returns the current execution state token (e.g. `"running"`, `"finalizing"`) for @p rankId. */
    QString rankStateForRank(int rankId) const {
        const auto it = m_states.find(rankId);
        return (it != m_states.end()) ? it->second.stateString() : QString();
    }

    /**
     * @brief Retrieves the program counter (PC) for a specific rank.
     * @param rankId Rank index.
     * @return 64-bit PC address.
     */
    uint64_t rankPcAddress(int rankId) const;

    /**
     * @brief Retrieves a mapping of all active ranks to their respective program counters.
     * @return Map from rank ID to 64-bit PC address.
     */
    QHash<int, uint64_t> rankPcAddresses() const;

    /** @brief Applies a state filter (`"all"`, `"deadlock"`, `"stopped"`, `"running"`, `"exited"`). */
    void setStateFilter(const QString& filter);

    /** @brief Restricts visible rank cards to @p allowedRanks (dynamic rank sub-group filter). */
    void setRankSubsetFilter(const QSet<int>& allowedRanks);

    /** @brief Clears any active dynamic rank sub-group filter so all state-matching ranks are shown. */
    void clearRankSubsetFilter();

    /** @brief Returns true when an explicit rank sub-group filter is active. */
    bool hasRankSubsetFilter() const { return m_hasRankSubsetFilter; }

    /** @brief Restricts visible rank cards to world ranks belonging to @p comm (empty / `MPI_COMM_WORLD` clears). */
    void setCommunicatorFilter(const std::optional<gridlock::core::mpi::MpiCommunicatorInfo>& comm);

    /** @brief Clears any active MPI communicator filter. */
    void clearCommunicatorFilter();

    /** @brief Returns the active MPI communicator filter ID (empty when unfiltered). */
    QString activeCommunicatorFilterId() const { return m_activeCommId; }

    /** @brief Returns a map of world rank -> execution state token for topology overlays. */
    QHash<int, QString> rankStateStrings() const;

    /** @brief Toggles the NUMA / L3 / PCIe hardware topology overlay on rank blades. */
    void setTopologyOverlayEnabled(bool enabled);

    /** @brief Returns true when the NUMA / L3 / PCIe topology overlay is active. */
    bool isTopologyOverlayEnabled() const { return m_topologyOverlayEnabled; }

    /** @brief Applies a single-host (`<= 256`) `HardwareTopologyProbe` audit to rank blades. */
    void setTopologyBindings(const gridlock::core::hpc::TopologyBindingAudit& audit);

    /** @brief Returns the resolved hardware topology binding for @p rankId, if available. */
    std::optional<gridlock::core::hpc::TopologyEntityBinding> topologyBindingForRank(int rankId) const;

    /** @brief Returns the concise hardware topology audit summary banner text. */
    QString topologyAuditSummary() const { return m_topologySummary; }

    /** @brief Returns the active rank state filter key. */
    QString stateFilter() const { return m_stateFilter; }

    /** @brief Returns the number of rank cards currently visible under the active state filter. */
    int visibleRankCount() const;

    /** @brief Returns true if @p state matches filter key @p filter. */
    static bool stateMatchesFilter(const QString& state, const QString& filter);

    /** @brief Returns the short pill label rendered for rank execution @p state. */
    static QString badgeTextForState(const QString& state);

    /** @brief Returns the accent color rendered for rank execution @p state. */
    static QColor badgeColorForState(const QString& state);

    /** @brief Returns the effective badge pill text for @p rankId (plugin override or execution state). */
    QString effectiveBadgeTextForRank(int rankId) const;

    /** @brief Returns the effective badge accent color for @p rankId (theme-aware plugin override or execution state). */
    QColor effectiveBadgeColorForRank(int rankId) const;

    /** @brief Updates unwound `[MPI WAIT]` collective state for @p rankId and repaints the rack card. */
    void setRankCollectiveState(int rankId, const gridlock::core::RankCollectiveState& info);

    /** @brief Clears all cached unwound `[MPI WAIT]` collective states. */
    void clearRankCollectiveStates();

    /** @brief Returns the cached unwound collective state for @p rankId if present. */
    std::optional<gridlock::core::RankCollectiveState> rankCollectiveState(int rankId) const;

    /** @brief Attaches the native plugin host bridge for `GRIDLOCK_SURFACE_RANK_LIST` actions and custom rank badges. */
    void setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge);

    /** @brief Builds a caller-owned context menu for @p rankId including matching **Plugin Actions**. */
    QMenu* createContextMenuForRank(int rankId, QWidget* menuParent = nullptr);

protected:
    /** @brief Opens the rank context menu on right-click over a server-rack blade item. */
    void contextMenuEvent(QContextMenuEvent* event) override;
    /** @brief Renders centered empty-state hint when no rank cards are visible. */
    void paintEvent(QPaintEvent* event) override;

signals:
    /**
     * @brief Emitted when a rank node is selected by user click or programmatic seek.
     * @param rankId The selected rank ID.
     * @param pcAddress The rank's current program counter.
     */
    void rankSelected(int rankId, uint64_t pcAddress = 0ULL);

    /**
     * @brief Emitted when rank program counters change across the cluster.
     * @param rankPcMap Mapping of rank IDs to updated PC addresses.
     */
    void ranksUpdated(const QHash<int, uint64_t>& rankPcMap);

    /** @brief Emitted when the user requests pausing a specific MPI rank from the blade context menu. */
    void pauseRankRequested(int rankId);

    /** @brief Emitted when the user requests continuing a specific MPI rank from the blade context menu. */
    void continueRankRequested(int rankId);

    /** @brief Emitted when the user requests isolating execution scope to a specific MPI rank. */
    void isolateRankScopeRequested(int rankId);

    /** @brief Emitted when the user requests opening Memory View focused on a specific MPI rank. */
    void openMemoryAtRankRequested(int rankId);

private slots:
    /**
     * @brief Handles user clicks on rank items in the list.
     * @param item Pointer to the clicked QListWidgetItem.
     */
    void onItemClicked(QListWidgetItem* item);

private:
    /** @brief Re-evaluates item visibility for all rank cards against `m_stateFilter`. */
    void applyStateFilter();

    /**
     * @brief Extracts or synthesizes a program counter address from rank state telemetry.
     * @param rankId Target rank ID.
     * @param state Rank state object containing registers and execution info.
     * @return Extracted 64-bit PC address.
     */
    static uint64_t extractPcFromState(int rankId, const RankState& state);

    /// Total number of ranks in the current topology.
    int m_rankCount = 0;

    /// Currently highlighted/selected rank index.
    int m_selectedRank = 0;

    /// Active state filter key (`"all"`, `"deadlock"`, `"stopped"`, `"running"`, `"exited"`).
    QString m_stateFilter = QStringLiteral("all");

    /// Optional dynamic rank sub-group filter restricting visible rank cards.
    bool m_hasRankSubsetFilter = false;
    QSet<int> m_rankSubsetFilter;

    /// Optional MPI sub-communicator filter restricting visible rank cards.
    bool m_hasCommFilter = false;
    QString m_activeCommId;
    QSet<int> m_commRankFilter;
    QHash<int, int> m_commSubRankByWorldRank;

    /// Internal cache of rank states indexed by rank ID.
    std::unordered_map<int, RankState> m_states;

    /// Incrementally maintained map of non-zero rank program counters.
    QHash<int, uint64_t> m_cachedRankPcs;

    /// Single-shot timer coalescing rapid ranksUpdated emissions during high-rank stops.
    QTimer* m_ranksUpdatedTimer = nullptr;

    /// Optional plugin host bridge providing `GRIDLOCK_SURFACE_RANK_LIST` actions and rank badges.
    QPointer<gridlock::core::plugins::PluginHostBridge> m_pluginBridge;
    QMetaObject::Connection m_rankBadgesConn;
    QHash<int, gridlock::core::RankCollectiveState> m_collectiveStates;
    bool m_topologyOverlayEnabled = false;
    QHash<int, gridlock::core::hpc::TopologyEntityBinding> m_topologyBindings;
    QString m_topologySummary;
};

}  // namespace gridlock::ui

