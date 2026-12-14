#pragma once

/**
 * @file DifferentialGrid.hpp
 * @brief Multi-rank variable differential inspection grid table.
 *
 * Implements DifferentialGrid, a 2D table mapping MPI ranks (rows) against
 * watched variables or expressions (columns), highlighting divergence across ranks.
 */

#include <QTableWidget>
#include <QString>
#include <QHash>
#include <QSet>
#include <QVector>
#include <vector>

#include "../../../core/hpc/analysis/FortranArrayDescriptorResolver.hpp"

namespace gridlock::ui {

/**
 * @class DifferentialGrid
 * @brief Table widget visualizing variable evaluations across all cluster ranks.
 *
 * Rows represent MPI ranks, columns represent watched variable expressions.
 * Cells where values diverge from the modal consensus or rank 0 baseline are
 * highlighted in distinct differential alert colors.
 */
class DifferentialGrid : public QTableWidget {
    Q_OBJECT

public:
    /**
     * @brief Constructs a new DifferentialGrid widget.
     * @param parent Optional parent widget.
     */
    explicit DifferentialGrid(QWidget *parent = nullptr);

    /**
     * @brief Destructor.
     */
    ~DifferentialGrid() override = default;

    /**
     * @brief Sets all variable key-value pairs for a specific rank row.
     * @param rankId Zero-based rank index.
     * @param variables Hash of variable names to string values.
     */
    void setVariableData(int rankId, const QHash<QString, QString>& variables);

    /**
     * @brief Returns whether horizontal header columns are configured to stretch evenly across the dock width.
     * @return True if QHeaderView::Stretch is active on the horizontal header; false otherwise.
     */
    bool horizontalHeaderStretchEnabled() const;

    /**
     * @brief Returns active table canvas background color according to the theme.
     * @return Resolved QColor corresponding to active theme canvas base.
     */
    QColor activeCanvasBackgroundColor() const;

    /**
     * @brief Reloads widget styling according to the active theme palette.
     */
    Q_INVOKABLE void reloadStyle();

    /**
     * @brief Returns the empty-state placeholder guidance message shown when zero watches exist.
     */
    QString emptyPlaceholderText() const;

    /** @brief Restricts visible rank rows to @p allowedWorldRanks (typically from a selected MPI communicator). */
    void setRankFilter(const QSet<int>& allowedWorldRanks, const QString& commId = QString());

    /** @brief Clears any active MPI communicator row filter so all rank rows are visible. */
    void clearRankFilter();

    /** @brief Returns true when a communicator/rank row filter is active. */
    bool hasRankFilter() const { return m_hasRankFilter; }

    /** @brief Returns the active communicator filter identifier (empty when unfiltered). */
    QString activeCommunicatorId() const { return m_activeCommId; }

    /** @brief Returns the count of currently visible MPI rank data rows (`1..rowCount()-1`). */
    int visibleRankRowCount() const;

    /** @brief Switches DifferentialGrid into OpenMP team-thread comparison mode (`tid 0..threadCount-1` for `mpiRank`/`teamId`). */
    void setOpenMpTeamThreadMode(int mpiRank, uint64_t teamId, int threadCount);

    /** @brief Exits OpenMP team-thread comparison mode and restores standard MPI rank rows. */
    void clearOpenMpTeamThreadMode();

    /** @brief Returns true when DifferentialGrid is comparing values across OpenMP team threads (`tid 0..T-1`). */
    bool isOpenMpTeamThreadMode() const noexcept { return m_ompTeamMode; }

    /** @brief Updates a `private`/`firstprivate` variable value for OpenMP thread `ompTid` (`0..T-1`). */
    void updateOpenMpThreadVariable(int ompTid, const QString& varName, const QString& value);

    /** @brief Populates cross-rank columns for a Fortran slice expression (`u(1:10, 5)`, `arr(:, j)`) in column-major order with 1-based/custom-`lbound` index headers. */
    bool populateFortranSlice(int rankId,
                              const QString& sliceExpr,
                              const core::hpc::FortranArrayDescriptor& desc,
                              const QVector<QString>& flatColumnMajorValues);

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;


public slots:
    /**
     * @brief Updates or creates an individual cell for a given rank and variable.
     * @param rankId Rank index (row).
     * @param varName Variable identifier (column).
     * @param value Evaluated value string.
     */
    void updateVariableDisplay(int rankId, const QString& varName, const QString& value);

    /**
     * @brief Adds a new variable watch column if not already present.
     * @param name Variable identifier or expression.
     */
    void addVariableColumn(const QString& name);

    /**
     * @brief Removes a watched expression column by 1-based column index.
     */
    bool removeWatchColumn(int col);

    /**
     * @brief Removes a watched expression column by expression name.
     */
    bool removeWatchExpression(const QString& name);

    /**
     * @brief Retrieves all active watch column expression strings.
     * @return Vector of expression strings.
     */
    std::vector<std::string> getWatchExpressions() const;

    /**
     * @brief Clears all watched columns and row data.
     */
    void clearWatches();

    /**
     * @brief Preserves configured watch expression columns while resizing/clearing rank rows and consensus buckets.
     * @param rankCount Number of MPI rank rows to retain (`0` resets to only the watch-entry row).
     */
    void resetWatchValues(int rankCount = 0);

signals:
    /**
     * @brief Emitted when a new variable is added to the watch table.
     * @param name Name of the watched variable.
     */
    void watchVariableAdded(const QString& name);

    /**
     * @brief Emitted when a variable column is removed from the watch table.
     */
    void watchVariableRemoved(const QString& name);

    /**
     * @brief Emitted when the user chooses "Plot 1D/2D Array..." on a watch column.
     */
    void plotArrayRequested(const QString& expression);

    /**
     * @brief Emitted when the user chooses "Graph Pointer / Struct..." on a watch column.
     */
    void graphPointerRequested(const QString& expression, const QString& value);

    /**
     * @brief Emitted when the user chooses "Focus Rank N (Source & Call Stack)" or double-clicks a rank row.
     */
    void rankFocusRequested(int rankId);

private:
    struct ColumnStats {
        QHash<QString, int> valueCounts;
        QString majorityStr;
        int maxCount = 0;
        QString rank0Str;
    };

    void ensureColumnStatsCapacity(int cols);
    void rebuildColumnIndexMap();
    void styleCellForColumn(int row, int col, const QString& varName,
                            const ColumnStats& stats, bool hasRank0Num,
                            double rank0Num, const QColor& divFg);
    void updateColumnHighlights(int col);
    void updateHighlights();
    void applyRankRowFilter();
    void showWatchContextMenu(int row, int col, const QPoint& globalPos);

    QHash<QString, int> m_colByName;
    QVector<ColumnStats> m_columnStats;
    bool m_hasRankFilter = false;
    QString m_activeCommId;
    QSet<int> m_allowedWorldRanks;
    bool m_ompTeamMode = false;
    int m_ompMpiRank = 0;
    uint64_t m_ompTeamId = 0;
};

}  // namespace gridlock::ui

