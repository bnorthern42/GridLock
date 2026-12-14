/**
 * @file OpenMpInspectorWidget.hpp
 * @brief Interactive OpenMP Logical Region, Nested Team, Task Lineage, Barrier, and Multi-Scope ICV Inspector panel.
 */

#pragma once

#include <QColor>
#include <QHash>
#include <QSet>
#include <QVector>
#include <QWidget>

#include "../../core/hpc/openmp/LibgompFallbackInspector.hpp"
#include "../../core/analyzers/HybridMpiOmpAnalyzer.hpp"
#include "../../core/hpc/openmp/OmpConcurrencyAnalyzer.hpp"
#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/hpc/openmp/ThreadAffinityProbe.hpp"
#include "../../core/hpc/topology/HardwareTopologyProbe.hpp"

class QComboBox;
class QFrame;
class QLabel;
class QPushButton;
class QTableWidget;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace gridlock::ui {

class OpenMpTaskWidget;

/**
 * @class OpenMpInspectorWidget
 * @brief Displays nested OpenMP `Parallel Region -> Team (-> Nested Team) -> Thread` hierarchy, barrier waits,
 *        `omp task` generating/scheduling lineage and creation backtraces, and Global/Parallel/Task/Thread ICVs.
 */
class OpenMpInspectorWidget : public QWidget {
    Q_OBJECT

public:
    explicit OpenMpInspectorWidget(QWidget* parent = nullptr);
    ~OpenMpInspectorWidget() override = default;

    /** @brief Populates the inspector directly from a resolved `OmpdSnapshot`. */
    void displaySnapshot(const gridlock::core::hpc::OmpdSnapshot& snapshot);

    /** @brief Updates the inspector from live debugger threads and per-thread stack frames. */
    void updateFromDebuggerThreads(const QVector<ThreadEntry>& threads,
                                   const QHash<int, QVector<StackFrameEntry>>& perThreadStacks,
                                   bool targetHasOpenMpRuntime = false,
                                   const QStringList& loadedLibraries = {});

    /** @brief Populates the inspector via GCC `libgomp` symbol/DWARF fallback (`gomp_thread`/`gomp_team`/`gomp_icv`) when `libompd.so` is absent. */
    void updateFromLibgompFallback(const gridlock::core::hpc::GompProbeSnapshot& probe);

    /** @brief Updates explicit OpenMP lock/critical ownership & waiter records and refreshes deadlock diagnostics. */
    void setOpenMpLocks(const QVector<gridlock::core::hpc::OmpLockRecord>& locks);

    /** @brief Sets the local Linux target PID used for single-host `/proc` & `sched_getaffinity` CPU/NUMA probing. */
    void setTargetProcessId(qint64 pid);

    /** @brief Supplies a precomputed CPU/NUMA affinity report (for external probes or deterministic tests). */
    void setAffinityReport(const gridlock::core::hpc::AffinityReport& report);

    /** @brief Clears active region, team, task, affinity, and ICV views (preserving OMPD library status). */
    void clearInspector();

    /** @brief Returns the active `OmpdInspector` engine instance. */
    const gridlock::core::hpc::OmpdInspector& inspector() const { return m_inspector; }

    /** @brief Returns the latest rendered OpenMP telemetry snapshot. */
    const gridlock::core::hpc::OmpdSnapshot& currentSnapshot() const { return m_snapshot; }

    /** @brief Returns the latest OpenMP barrier-straggler and lock/critical deadlock analysis report. */
    const gridlock::core::hpc::OmpConcurrencyReport& concurrencyReport() const { return m_concurrencyReport; }

    /** @brief Returns the latest single-host CPU/NUMA pinning report. */
    const gridlock::core::hpc::AffinityReport& affinityReport() const { return m_affinityReport; }

    /** @brief Returns the logical `Parallel Region -> Team (-> Nested Team) -> Thread` tree widget (`#openMpRegionTree`). */
    QTreeWidget* regionTreeWidget() const { return m_regionTree; }

    /** @brief Returns the embedded OpenMP task & dependency inspector widget. */
    OpenMpTaskWidget* taskWidget() const { return m_taskWidget; }

    /** @brief Returns the `omp task` lineage and creation-backtrace tree widget (`#openMpTaskTree`). */
    QTreeWidget* taskTreeWidget() const;

    /** @brief Returns the multi-scope ICV table widget (`#openMpIcvTable`). */
    QTableWidget* icvTableWidget() const { return m_icvTable; }

    /** @brief Returns the ICV scope filter combo box (`#openMpIcvScopeFilter`). */
    QComboBox* icvScopeFilterCombo() const { return m_icvScopeFilter; }

    /** @brief Returns the `"Jump to Straggler Thread"` action button (`#openMpJumpStragglerBtn`). */
    QPushButton* jumpStragglerButton() const { return m_jumpStragglerBtn; }

    /** @brief Returns the inline OpenMP deadlock alert label (`#openMpDeadlockBannerLabel`). */
    QLabel* deadlockBannerLabel() const { return m_deadlockBannerLabel; }

    /** @brief Returns the inline OpenMP deadlock alert banner frame (`#openMpDeadlockBanner`). */
    QFrame* deadlockBannerFrame() const { return m_deadlockBanner; }

    /** @brief Returns the 4-tab container (`Teams & Barriers`, `Tasks & DAG`, `ICV Scopes`, `CPU & NUMA`). */
    QTabWidget* tabWidget() const { return m_tabs; }

    /** @brief Returns the dedicated CPU & NUMA placement table (`#openMpAffinityTable`). */
    QTableWidget* affinityTableWidget() const { return m_affinityTable; }

    /** @brief Returns the CPU & NUMA diagnostics summary label (`#openMpAffinitySummaryLabel`). */
    QLabel* affinitySummaryLabel() const { return m_affinitySummaryLabel; }

    /** @brief Correlates this OpenMP inspector with an MPI rank and `MPI_Init_thread` level. */
    void setHybridMpiContext(int mpiRank, gridlock::core::analyzers::MpiThreadLevel providedLevel);

    /** @brief Surfaces live `MPI_Init_thread` concurrency violations in the inspector banner. */
    void setHybridViolations(const QVector<gridlock::core::analyzers::HybridViolation>& violations);

    /** @brief Returns the currently surfaced hybrid `MPI_Init_thread` concurrency violations. */
    const QVector<gridlock::core::analyzers::HybridViolation>& hybridViolations() const { return m_hybridViolations; }

    /** @brief Re-applies active `ThemeManager` palette styling across header, trees, and ICV table. */
    Q_INVOKABLE void reloadStyle();

    /** @brief Applies a `HardwareTopologyProbe` audit to enrich the `CPU & NUMA` tab with socket, L3 cache domain, and PCIe locality details. */
    void setHardwareTopologyAudit(const gridlock::core::hpc::TopologyBindingAudit& audit);

    /** @brief Returns the active hardware topology summary string, if set. */
    QString hardwareTopologySummary() const { return m_hardwareTopologyAudit.summaryText; }

    /** @brief Returns the underlying `CPU & NUMA` table widget for inspection and testing. */
    QTableWidget* affinityTable() const { return m_affinityTable; }

signals:
    /** @brief Emitted when the user clicks or activates a logical OpenMP thread or Focus Team Thread. */
    void focusThreadRequested(int debuggerThreadId, const QString& file, int line, quint64 address);

    /** @brief Emitted when the user activates `"Jump to Straggler Thread"` to focus a non-barrier straggler. */
    void jumpToStragglerRequested(int debuggerThreadId, const QString& file, int line, quint64 address);

    /** @brief Emitted when an OpenMP AB-BA lock cycle or barrier-inside-critical deadlock is detected. */
    void openMpDeadlockDetected(const gridlock::core::hpc::OmpDeadlockFinding& finding);

    /** @brief Emitted when the user activates an originating `omp task` creation backtrace frame. */
    void taskCreationFrameActivated(const QString& file, int line, quint64 address);

    /** @brief Emitted when the user clicks `Sync Team Threads` to align scheduler-locking and focus the team. */
    void syncTeamThreadsRequested(quint64 teamId, const QVector<int>& debuggerThreadIds);

private:
    void setupUi();
    QVector<gridlock::core::hpc::OmpDeadlockFinding> runConcurrencyAnalysis();
    void emitNewDeadlockFindings(const QVector<gridlock::core::hpc::OmpDeadlockFinding>& findings);
    void scheduleAsyncAffinityProbe();
    void refreshRegionAndStatusUi();
    void populateTeamTreeItem(QTreeWidgetItem* parentItem,
                              const gridlock::core::hpc::OmpTeamInfo& team,
                              const QColor& normalFg,
                              const QColor& activeFg,
                              const QColor& warnFg,
                              const QColor& alertFg);
    void populateIcvTable();
    void populateAffinityTable();
    void selectThreadInRegionTree(int debuggerThreadId);
    void onFocusSelectedThreadClicked();
    void onJumpToStragglerClicked();
    void onJumpToDeadlockThreadClicked();
    void onSyncTeamClicked();

    gridlock::core::hpc::OmpdInspector m_inspector;
    gridlock::core::hpc::OmpdSnapshot m_snapshot;
    gridlock::core::hpc::OmpConcurrencyReport m_concurrencyReport;
    gridlock::core::hpc::AffinityReport m_affinityReport;
    gridlock::core::hpc::TopologyBindingAudit m_hardwareTopologyAudit;
    QVector<gridlock::core::hpc::OmpLockRecord> m_explicitLocks;
    QHash<int, QVector<StackFrameEntry>> m_lastPerThreadStacks;
    QHash<qint64, int> m_previousCpuByTid;
    qint64 m_targetPid = 0;
    uint64_t m_affinityProbeGeneration = 0;
    bool m_hasManualAffinityOverride = false;
    QHash<int, int> m_stragglerWaitPeersByTid;
    QHash<int, QString> m_deadlockTitleByTid;
    QSet<QString> m_emittedDeadlockSigs;
    int m_hybridMpiRank = -1;
    gridlock::core::analyzers::MpiThreadLevel m_hybridThreadLevel =
        gridlock::core::analyzers::MpiThreadLevel::Unknown;
    QVector<gridlock::core::analyzers::HybridViolation> m_hybridViolations;

    QWidget* m_headerBar = nullptr;
    QLabel* m_statusBadge = nullptr;
    QPushButton* m_jumpStragglerBtn = nullptr;
    QPushButton* m_focusThreadBtn = nullptr;
    QPushButton* m_syncTeamBtn = nullptr;
    QFrame* m_deadlockBanner = nullptr;
    QLabel* m_deadlockBannerLabel = nullptr;
    QPushButton* m_deadlockJumpBtn = nullptr;
    QTabWidget* m_tabs = nullptr;
    QTreeWidget* m_regionTree = nullptr;
    OpenMpTaskWidget* m_taskWidget = nullptr;
    QWidget* m_icvContainer = nullptr;
    QWidget* m_icvHeaderBar = nullptr;
    QComboBox* m_icvScopeFilter = nullptr;
    QTableWidget* m_icvTable = nullptr;
    QWidget* m_affinityContainer = nullptr;
    QWidget* m_affinityHeaderBar = nullptr;
    QLabel* m_affinitySummaryLabel = nullptr;
    QTableWidget* m_affinityTable = nullptr;
};

}  // namespace gridlock::ui
