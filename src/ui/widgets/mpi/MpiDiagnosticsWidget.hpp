#pragma once

/**
 * @file MpiDiagnosticsWidget.hpp
 * @brief MPI cluster diagnostic panel for deadlock detection and message logging.
 *
 * Implements MpiDiagnosticsWidget, housing tabs for automated deadlock alerts,
 * collective communication verification, and point-to-point network log tracking.
 */

#include <QComboBox>
#include <QElapsedTimer>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QWidget>
#include <QStringView>
#include <optional>

namespace gridlock::core {
struct DeadlockInfo;
namespace mpi {
enum class MpiReplayMode;
struct MpiRmaAuditReport;
}
}

namespace gridlock::ui {
class CollectiveAlignmentWidget;
class MpiMessageQueueWidget;
class MpiNetworkLogWidget;
class MpiRmaAuditWidget;
class OpenMpInspectorWidget;

/**
 * @class MpiDiagnosticsWidget
 * @brief Tabbed container widget for MPI network logs and deadlock diagnosis.
 */
class MpiDiagnosticsWidget : public QWidget {
    Q_OBJECT

public:
    /** @brief Sub-views housed inside MpiDiagnosticsWidget. */
    enum class DiagnosticsSubView {
        DeadlockAnalyzer = 0,
        NetworkLog = 1,
        OpenMpInspector = 2,
        CollectiveAlignment = 3,
        MessageQueues = 4,
        RmaAndRequests = 5,
    };

    /** @brief Strongly typed rank wait-state badges rendered in MpiDiagnosticsWidget. */
    enum class RankTelemetryState {
        Idle,
        Running,
        Finalizing,
        Paused,
        Stepped,
        Exited,
        Deadlocked,
        CollectiveMismatch,
        Unknown,
    };

    /** @brief Parses a wait-state badge string into RankTelemetryState if recognized. */
    static std::optional<RankTelemetryState> rankTelemetryStateFromString(QStringView text) noexcept;

    /** @brief Returns the canonical uppercase display badge for a RankTelemetryState. */
    static QString toDisplayName(RankTelemetryState state);

    /** @brief Activates one of the DiagnosticsSubView pages and syncs the header toggle buttons. */
    void setActiveSubView(DiagnosticsSubView view);

    /** @brief Returns the currently active DiagnosticsSubView page. */
    DiagnosticsSubView activeSubView() const noexcept;

    /**
     * @brief Constructs a new MpiDiagnosticsWidget.
     * @param parent Optional parent widget.
     */
    explicit MpiDiagnosticsWidget(QWidget* parent = nullptr);

    /**
     * @brief Destructor.
     */
    ~MpiDiagnosticsWidget() override = default;

    /**
     * @brief Returns the number of visible rank rows in the Deadlock Analyzer wait-state table.
     * @return Number of populated rank wait-state rows.
     */
    int rankWaitTableRowCount() const;

    /**
     * @brief Reports whether the inner tab bar is hidden and view switching is driven by the single 26px header bar.
     * @return True when the inner QTabBar is hidden and inline header toggle buttons control active sub-views.
     */
    bool hasCompactSingleRowHeader() const;

    /** @brief Re-applies active ThemeManager colors to header chrome, badge, wait table, and network log. */
    Q_INVOKABLE void reloadStyle();

signals:
    /**
     * @brief Emitted when double-clicking a deadlock node to seek that rank's frame.
     * @param rankId The MPI rank identifier.
     */
    void jumpToFrameRequested(int rankId);

    /** @brief Emitted when the user switches deterministic wildcard replay mode ("off", "record", "replay"). */
    void replayModeChanged(gridlock::core::mpi::MpiReplayMode mode);

public slots:
    /**
     * @brief Handles a newly detected MPI deadlock condition alert.
     * @param info Detailed deadlock state and cycle information.
     */
    void onDeadlockDetected(const gridlock::core::DeadlockInfo& info);

    /**
     * @brief Clears deadlock alerts for a specific rank after resolution.
     * @param rankId Resolved MPI rank index.
     */
    void onRankCleared(int rankId);

    /**
     * @brief Updates a rank row to FINALIZING (`MPI_Finalize`) without raising a deadlock alert.
     */
    void onRankFinalizing(int rankId, const QString& primitive, const QString& file, int line);

    /**
     * @brief Records an unexpected GDB worker crash for @p rankId in the table and network log.
     */
    void onRankProcessCrashed(int rankId, const QString& reason);

    /**
     * @brief Returns a pointer to the child MPI network log widget.
     * @return MpiNetworkLogWidget pointer.
     */
    MpiNetworkLogWidget* networkLogWidget() const { return m_networkLogWidget; }

    /** @brief Returns the embedded OpenMP Logical Region, Task, and Barrier Inspector widget. */
    OpenMpInspectorWidget* openMpInspectorWidget() const { return m_openMpInspectorWidget; }

    /** @brief Returns the embedded MPI Collective Alignment Matrix widget. */
    CollectiveAlignmentWidget* collectiveAlignmentWidget() const { return m_collectiveAlignmentWidget; }

    /** @brief Returns the embedded Point-to-Point Message Queue & MPI_Request Inspector widget. */
    MpiMessageQueueWidget* messageQueueWidget() const { return m_messageQueueWidget; }

    /** @brief Returns the embedded MPI-3/4 One-Sided RMA & Persistent/Partitioned Request Audit widget. */
    MpiRmaAuditWidget* rmaAuditWidget() const { return m_rmaAuditWidget; }

    /** @brief Updates the RMA & Persistent/Partitioned Request Audit sub-view with the latest report. */
    void updateRmaReport(const gridlock::core::mpi::MpiRmaAuditReport& report);

    /** @brief Returns the currently selected deterministic wildcard replay mode. */
    gridlock::core::mpi::MpiReplayMode replayMode() const noexcept;

    /** @brief Programmatically sets the deterministic wildcard replay mode selector without re-emitting. */
    void setReplayMode(gridlock::core::mpi::MpiReplayMode mode);

    /** @brief Activates the embedded OpenMP Inspector sub-page. */
    void showOpenMpInspector();

    /** @brief Shows or hides the inline OpenMP header button (hidden when MainWindow hosts a dedicated OpenMP dock). */
    void setOpenMpTabVisible(bool visible);

    /**
     * @brief Clears static placeholder rows and prepares per-rank live telemetry rows.
     * @param rankCount Active number of MPI ranks in the newly launched or attached session.
     */
    void beginLiveSession(int rankCount);

    /**
     * @brief Updates a rank telemetry row with live OS PID, state, MPI primitive, and source location.
     * @param rankId Zero-based MPI rank index.
     * @param pid Live OS child PID (`<= 0` omits the `(PID ...)` suffix until spawned).
     * @param stateText Execution state string (`"RUNNING"`, `"PAUSED"`, `"EXITED"`, etc.).
     * @param primitive Active `MPI_*` primitive or function symbol in the rank's backtrace.
     * @param target Peer rank, communicator, or collective wait target label.
     * @param location Formatted `file:line (0xaddr)` or PC location string.
     * @param totalRanks Optional total rank count used to resize the table on demand.
     */
    void updateLiveRankRow(int rankId, qint64 pid, const QString& stateText,
                           const QString& primitive, const QString& target,
                           const QString& location, int totalRanks = -1);

    /**
     * @brief Dynamically updates or inserts a rank state row in the wait-state table.
     * @param rankId Zero-based MPI rank identifier.
     * @param stateText Execution state string (e.g. "PAUSED (BP)", "STEPPED", "RUNNING").
     * @param primitive Active MPI primitive or instruction phase.
     * @param target Peer rank or collective target description.
     * @param pcAddr Active 64-bit program counter address.
     * @param totalRanks Optional total cluster rank count to resize table rows.
     */
    void updateRankStateRow(int rankId, const QString& stateText, const QString& primitive,
                            const QString& target, uint64_t pcAddr, int totalRanks = -1);

    /**
     * @brief Clears all wait-state rows and deadlock alert entries when returning to idle.
     */
    void clear();

    /**
     * @brief Populates preview cluster rank wait-state telemetry rows into m_rankWaitTable.
     */
    void populateDefaultRankTelemetry();

private slots:
    /**
     * @brief Handles double-clicking deadlock alert items in the list.
     * @param item The clicked QListWidgetItem.
     */
    void onItemDoubleClicked(QListWidgetItem* item);

    /**
     * @brief Filters rows in the rank wait-state table by rank ID, primitive, or state.
     * @param filterText Substring filter query.
     */
    void filterRankTable(const QString& filterText);

private:
    void applyStatusBadgeStyle(bool alertActive);

    /// Unified 26px top control strip.
    QWidget* m_headerBar = nullptr;
    /// Tracks whether the status pill is currently displaying a deadlock/divergence alert.
    bool m_hasActiveDeadlock = false;

    /// Tab widget container (with hidden inner QTabBar for single-row header switching).
    QTabWidget* m_tabWidget = nullptr;

    /// Inline header button activating the Deadlock Analyzer wait-state table view.
    QPushButton* m_analyzerModeBtn = nullptr;

    /// Inline header button activating the Network Log packet/collective trace view.
    QPushButton* m_networkLogModeBtn = nullptr;

    /// Inline header button activating the OpenMP Logical Region, Task, and Barrier Inspector.
    QPushButton* m_openMpModeBtn = nullptr;

    /// Inline header button activating the Collective Alignment Matrix.
    QPushButton* m_collectiveModeBtn = nullptr;

    /// Inline header button activating the Point-to-Point Message Queue & MPI_Request Inspector.
    QPushButton* m_messageQueuesModeBtn = nullptr;

    /// Inline header button activating the MPI-3/4 RMA & Persistent/Partitioned Request Audit view.
    QPushButton* m_rmaModeBtn = nullptr;

    /// Status badge label in the 26px control strip.
    QLabel* m_statusBadge = nullptr;

    /// Filter input box in the 26px control strip.
    QLineEdit* m_filterEdit = nullptr;

    /// Compact deterministic wildcard record/replay mode selector.
    QComboBox* m_replayModeCombo = nullptr;

    /// Structured 6-column rank wait-state table inside the Deadlock Analyzer tab.
    QTableWidget* m_rankWaitTable = nullptr;

    /// Deadlock alert listing widget.
    QListWidget* m_deadlockList = nullptr;

    /// Integrated MPI network packet/call log widget.
    MpiNetworkLogWidget* m_networkLogWidget = nullptr;

    /// Integrated OpenMP logical region, task, and barrier inspector widget (lazily constructed on OpenMP sub-view activation).
    OpenMpInspectorWidget* ensureOpenMpInspectorWidget();
    QWidget* m_openMpPlaceholder = nullptr;
    OpenMpInspectorWidget* m_openMpInspectorWidget = nullptr;

    /// Integrated MPI Collective Alignment Matrix widget.
    CollectiveAlignmentWidget* m_collectiveAlignmentWidget = nullptr;

    /// Integrated Point-to-Point Message Queue & MPI_Request Inspector widget.
    MpiMessageQueueWidget* m_messageQueueWidget = nullptr;

    /// Integrated MPI-3/4 RMA Epoch & Persistent/Partitioned Request Audit widget.
    MpiRmaAuditWidget* m_rmaAuditWidget = nullptr;

    /// Formats elapsed session time as MM:SS.mmm for live network log events.
    QString formatSessionTimestamp() const;

    /// Elapsed timer started on beginLiveSession() for live network log timestamps.
    QElapsedTimer m_sessionTimer;

    /// Per-rank last logged event signature to avoid flooding identical polling rows.
    QHash<int, QString> m_lastLoggedRankEvent;

    /// Per-rank last logged deadlock signature to suppress duplicate DEADLOCK rows.
    QHash<int, QString> m_loggedDeadlockKey;
};

}  // namespace gridlock::ui

