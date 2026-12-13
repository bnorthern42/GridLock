/**
 * @file OpenMpInspectorWidget.hpp
 * @brief Interactive OpenMP Logical Region, Team, Task, and Barrier Inspector panel.
 */

#pragma once

#include <QHash>
#include <QVector>
#include <QWidget>

#include "../../core/hpc/openmp/OmpdInspector.hpp"

class QLabel;
class QPushButton;
class QSplitter;
class QTreeWidget;
class QTreeWidgetItem;

namespace gridlock::ui {

/**
 * @class OpenMpInspectorWidget
 * @brief Displays OpenMP `Parallel Region -> Team -> Thread` hierarchy, barrier waits, and `omp task` creation backtraces.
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

    /** @brief Clears active region, team, and task views (preserving OMPD library status). */
    void clearInspector();

    /** @brief Returns the active `OmpdInspector` engine instance. */
    const gridlock::core::hpc::OmpdInspector& inspector() const { return m_inspector; }

    /** @brief Returns the latest rendered OpenMP telemetry snapshot. */
    const gridlock::core::hpc::OmpdSnapshot& currentSnapshot() const { return m_snapshot; }

    /** @brief Returns the logical `Parallel Region -> Team -> Thread` tree widget (`#openMpRegionTree`). */
    QTreeWidget* regionTreeWidget() const { return m_regionTree; }

    /** @brief Returns the `omp task` lineage and creation-backtrace tree widget (`#openMpTaskTree`). */
    QTreeWidget* taskTreeWidget() const { return m_taskTree; }

    /** @brief Re-applies active `ThemeManager` palette styling across header and trees. */
    Q_INVOKABLE void reloadStyle();

signals:
    /** @brief Emitted when the user clicks or activates a logical OpenMP thread or Focus Team Thread. */
    void focusThreadRequested(int debuggerThreadId, const QString& file, int line, quint64 address);

    /** @brief Emitted when the user activates an originating `omp task` creation backtrace frame. */
    void taskCreationFrameActivated(const QString& file, int line, quint64 address);

    /** @brief Emitted when the user clicks `Sync Team Threads` to align scheduler-locking and focus the team. */
    void syncTeamThreadsRequested(quint64 teamId, const QVector<int>& debuggerThreadIds);

private:
    void setupUi();
    void onFocusSelectedThreadClicked();
    void onSyncTeamClicked();

    gridlock::core::hpc::OmpdInspector m_inspector;
    gridlock::core::hpc::OmpdSnapshot m_snapshot;

    QWidget* m_headerBar = nullptr;
    QLabel* m_statusBadge = nullptr;
    QPushButton* m_focusThreadBtn = nullptr;
    QPushButton* m_syncTeamBtn = nullptr;
    QSplitter* m_splitter = nullptr;
    QTreeWidget* m_regionTree = nullptr;
    QTreeWidget* m_taskTree = nullptr;
};

}  // namespace gridlock::ui
