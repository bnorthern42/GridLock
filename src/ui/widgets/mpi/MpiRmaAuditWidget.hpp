#pragma once

/**
 * @file MpiRmaAuditWidget.hpp
 * @brief MPI-3/4 One-Sided RMA Window/Epoch & Persistent/Partitioned Request Audit panel.
 */

#include "core/mpi/MpiRmaTracker.hpp"

#include <QLabel>
#include <QTabWidget>
#include <QTableWidget>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class MpiRmaAuditWidget
 * @brief Displays active MPI-3 RMA windows/epochs, persistent & MPI-4 partitioned requests,
 *        and automated semantic audit findings (out-of-epoch ops, missing flush, conflicting
 *        concurrent Puts, double-starts, unfreed handles).
 */
class MpiRmaAuditWidget : public QWidget {
    Q_OBJECT

public:
    explicit MpiRmaAuditWidget(QWidget* parent = nullptr);
    ~MpiRmaAuditWidget() override = default;

    /** @brief Replaces displayed tables with the latest RMA & persistent/partitioned audit report. */
    void updateReport(const gridlock::core::mpi::MpiRmaAuditReport& report);

    /** @brief Clears all tables and resets the summary badge. */
    void clear();

    /** @brief Applies substring filtering across Windows, Persistent Requests, and Audit Findings tables. */
    void setFilterText(const QString& filterText);

    /** @brief Re-applies active ThemeManager colors and QFontMetrics column sizing. */
    Q_INVOKABLE void reloadStyle();

    /** @brief Accessors for inspection and offscreen UI tests. */
    QTabWidget* tabWidget() const noexcept { return m_tabs; }
    QTableWidget* windowsTable() const noexcept { return m_windowsTable; }
    QTableWidget* persistentTable() const noexcept { return m_persistentTable; }
    QTableWidget* findingsTable() const noexcept { return m_findingsTable; }
    int windowRowCount() const noexcept { return m_windowsTable ? m_windowsTable->rowCount() : 0; }
    int persistentRowCount() const noexcept { return m_persistentTable ? m_persistentTable->rowCount() : 0; }
    int findingRowCount() const noexcept { return m_findingsTable ? m_findingsTable->rowCount() : 0; }

signals:
    /** @brief Emitted when the user activates an audit finding or window row to focus that rank. */
    void jumpToRankRequested(int rankId);

private:
    void applyRowFilter();

    QWidget* m_summaryBar = nullptr;
    QLabel* m_summaryLabel = nullptr;
    QTabWidget* m_tabs = nullptr;
    QTableWidget* m_windowsTable = nullptr;
    QTableWidget* m_persistentTable = nullptr;
    QTableWidget* m_findingsTable = nullptr;
    QString m_filterText;
    bool m_hasErrors = false;
};

}  // namespace gridlock::ui
