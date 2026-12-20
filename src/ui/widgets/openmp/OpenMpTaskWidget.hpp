/**
 * @file OpenMpTaskWidget.hpp
 * @brief Compact OpenMP Task & `depend(in|out|inout)` hierarchy, blocker analysis, and DAG graph view.
 */

#pragma once

#include <cstdint>

#include <QHash>
#include <QVector>
#include <QWidget>

#include "../../../core/hpc/openmp/OmpdInspector.hpp"

class QComboBox;
class QLabel;
class QPushButton;
class QSplitter;
class QTreeWidget;
class QTreeWidgetItem;

namespace gridlock::ui {

/** @brief Normalized OpenMP task execution category. */
enum class OmpTaskStateCategory {
    Active,     ///< Currently executing on a team thread (`executing`, `active`, `running`).
    Suspended,  ///< Temporarily yielded or suspended at a task scheduling point (`suspended`, `yielded`).
    Queued      ///< Deferred, ready, or waiting on unmet `depend(...)` clauses (`queued`, `deferred`, `waiting`, `ready`).
};

/** @brief Directed edge between two OpenMP tasks (either parent-child lineage or a `depend` clause edge). */
struct OmpTaskGraphEdge {
    uint64_t fromTaskId = 0;  ///< Predecessor / parent task ID.
    uint64_t toTaskId = 0;    ///< Dependent / child task ID.
    bool isParentChild = false;
    bool isUnmetBlocker = false;
    gridlock::core::hpc::OmpTaskDependKind dependKind = gridlock::core::hpc::OmpTaskDependKind::In;
    QString locator;  ///< Expression or hex address of the shared dependency locator.
};

/** @brief Summary analysis of an OpenMP task set including parent-child edges and unmet `depend` blockers. */
struct OmpTaskGraphSummary {
    int activeCount = 0;
    int suspendedCount = 0;
    int queuedCount = 0;
    int blockedTaskCount = 0;
    int unmetBlockerEdgeCount = 0;
    QVector<OmpTaskGraphEdge> parentEdges;
    QVector<OmpTaskGraphEdge> dependencyEdges;
    QHash<uint64_t, QVector<OmpTaskGraphEdge>> unmetBlockersByTaskId;
};

/**
 * @class OpenMpTaskGraphView
 * @brief Lightweight theme-aware `QPainter` DAG canvas showing OpenMP task nodes, parent-child edges, and `depend` blockers.
 */
class OpenMpTaskGraphView : public QWidget {
    Q_OBJECT

public:
    explicit OpenMpTaskGraphView(QWidget* parent = nullptr);
    ~OpenMpTaskGraphView() override = default;

    void setTaskGraph(const QVector<gridlock::core::hpc::OmpTaskInfo>& tasks,
                      const OmpTaskGraphSummary& summary);
    void setSelectedTaskId(uint64_t taskId);
    void refreshLayout();
    uint64_t selectedTaskId() const { return m_selectedTaskId; }
    int renderedNodeCount() const { return m_nodeRects.size(); }
    double minRenderedNodeHeight() const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void taskNodeClicked(quint64 taskId);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    struct NodeLayout {
        uint64_t taskId = 0;
        QRectF rect;
        int layer = 0;
    };

    void recomputeLayout();

    QVector<gridlock::core::hpc::OmpTaskInfo> m_tasks;
    OmpTaskGraphSummary m_summary;
    QHash<uint64_t, qsizetype> m_taskIndexById;
    QVector<NodeLayout> m_nodeRects;
    QHash<uint64_t, QRectF> m_rectByTaskId;
    uint64_t m_selectedTaskId = 0;
};

/**
 * @class OpenMpTaskWidget
 * @brief Compact OpenMP Task & `depend(in|out|inout)` inspector displaying active, suspended, and queued tasks
 *        (`tied`/`untied`/`final`), parent-child edges, unmet dependency blockers, creation backtraces, and a toggleable DAG view.
 */
class OpenMpTaskWidget : public QWidget {
    Q_OBJECT

public:
    explicit OpenMpTaskWidget(QWidget* parent = nullptr);
    ~OpenMpTaskWidget() override = default;

    /** @brief Classifies a raw task state string into `Active`, `Suspended`, or `Queued`. */
    static OmpTaskStateCategory classifyTaskState(const QString& stateText);

    /** @brief Formats an `OmpTaskDependKind` as `"in"`, `"out"`, `"inout"`, `"mutexinoutset"`, or `"depobj"`. */
    static QString dependKindLabel(gridlock::core::hpc::OmpTaskDependKind kind);

    /** @brief Formats `tied`/`untied`/`final`/`implicit` flag badges for `task`. */
    static QString formatTaskFlags(const gridlock::core::hpc::OmpTaskInfo& task);

    /** @brief Computes parent-child lineage edges and unmet `depend(in|out|inout)` blockers across `tasks`. */
    static OmpTaskGraphSummary analyzeTaskGraph(const QVector<gridlock::core::hpc::OmpTaskInfo>& tasks);

    /** @brief Populates the task hierarchy tree and compact dependency DAG from `tasks`. */
    void setTasks(const QVector<gridlock::core::hpc::OmpTaskInfo>& tasks);

    /** @brief Clears all rendered tasks and graph edges. */
    void clearTasks();

    /** @brief Returns the latest computed task summary and dependency edges. */
    const OmpTaskGraphSummary& graphSummary() const { return m_summary; }

    /** @brief Returns the underlying task hierarchy tree widget (`#openMpTaskTree`). */
    QTreeWidget* taskTreeWidget() const { return m_taskTree; }

    /** @brief Returns the task state filter combo box (`#openMpTaskStateFilter`). */
    QComboBox* stateFilterCombo() const { return m_stateFilter; }

    /** @brief Returns the compact dependency DAG graph view (`#openMpTaskGraphView`). */
    OpenMpTaskGraphView* graphView() const { return m_graphView; }

    /** @brief Returns the DAG visibility toggle button (`#openMpTaskGraphToggleBtn`). */
    QPushButton* graphToggleButton() const { return m_graphToggleBtn; }

    /** @brief Returns the summary badge label (`#openMpTaskSummaryLabel`). */
    QLabel* summaryLabel() const { return m_summaryLabel; }

    /** @brief Re-applies active `ThemeManager` palette styling and HiDPI column metrics. */
    Q_INVOKABLE void reloadStyle();

signals:
    /** @brief Emitted when the user activates an originating `omp task` creation backtrace frame. */
    void taskCreationFrameActivated(const QString& file, int line, quint64 address);

    /** @brief Emitted when the user selects a task row or clicks a task node in the dependency graph. */
    void taskSelected(quint64 taskId);

private:
    void setupUi();
    void populateTaskTree();
    void selectTaskInTree(uint64_t taskId);

    QVector<gridlock::core::hpc::OmpTaskInfo> m_tasks;
    OmpTaskGraphSummary m_summary;

    QWidget* m_headerBar = nullptr;
    QLabel* m_summaryLabel = nullptr;
    QComboBox* m_stateFilter = nullptr;
    QPushButton* m_graphToggleBtn = nullptr;
    QSplitter* m_splitter = nullptr;
    QTreeWidget* m_taskTree = nullptr;
    OpenMpTaskGraphView* m_graphView = nullptr;
};

}  // namespace gridlock::ui
