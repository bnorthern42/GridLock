/**
 * @file MpiRmaAuditWidget.cpp
 * @brief Implementation of the MPI-3/4 One-Sided RMA & Persistent/Partitioned Request Audit panel.
 */

#include "MpiRmaAuditWidget.hpp"

#include "core/managers/ThemeManager.hpp"

#include <QAbstractItemView>
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

QTableWidget* makeAuditTable(const QStringList& headers, const QString& objName, QWidget* parent) {
    auto* tbl = new QTableWidget(0, headers.size(), parent);
    tbl->setObjectName(objName);
    tbl->setFrameShape(QFrame::NoFrame);
    tbl->setAlternatingRowColors(true);
    tbl->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tbl->setSelectionBehavior(QAbstractItemView::SelectRows);
    tbl->setSelectionMode(QAbstractItemView::SingleSelection);
    tbl->verticalHeader()->setVisible(false);
    tbl->setHorizontalHeaderLabels(headers);
    tbl->horizontalHeader()->setVisible(true);
    tbl->horizontalHeader()->setSectionsMovable(false);
    tbl->horizontalHeader()->setStretchLastSection(true);
    for (int c = 0; c < headers.size(); ++c) {
        tbl->horizontalHeader()->setSectionResizeMode(c, QHeaderView::Interactive);
    }
    return tbl;
}

QString formatRankList(const QVector<int>& ranks) {
    QStringList parts;
    parts.reserve(ranks.size());
    for (const int r : ranks) parts.append(QStringLiteral("R%1").arg(r));
    return parts.join(QStringLiteral(", "));
}

}  // namespace

MpiRmaAuditWidget::MpiRmaAuditWidget(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_summaryBar = new QWidget(this);
    m_summaryBar->setObjectName(QStringLiteral("mpiRmaSummaryBar"));
    auto* sumLay = new QHBoxLayout(m_summaryBar);
    sumLay->setContentsMargins(8, 3, 8, 3);
    sumLay->setSpacing(8);
    m_summaryLabel = new QLabel(
        tr("RMA Windows: 0 · Active Epochs: 0 · Persistent/Partitioned: 0 · Audits: 0"),
        m_summaryBar);
    m_summaryLabel->setObjectName(QStringLiteral("mpiRmaSummaryLabel"));
    sumLay->addWidget(m_summaryLabel, 1);
    root->addWidget(m_summaryBar);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("mpiRmaAuditTabs"));
    m_tabs->setDocumentMode(true);

    m_windowsTable = makeAuditTable(
        {tr("RANK"), tr("WINDOW"), tr("ALLOCATION"), tr("ACTIVE EPOCH"),
         tr("LOCK TARGET"), tr("SIZE"), tr("UNFLUSHED"), tr("STATUS")},
        QStringLiteral("mpiRmaWindowsTable"), m_tabs);

    m_persistentTable = makeAuditTable(
        {tr("RANK"), tr("REQUEST"), tr("KIND"), tr("PEER / TAG"),
         tr("PARTITIONS"), tr("STARTS"), tr("STATE"), tr("AUDIT FLAGS")},
        QStringLiteral("mpiPersistentReqTable"), m_tabs);

    m_findingsTable = makeAuditTable(
        {tr("SEVERITY"), tr("ISSUE"), tr("RANKS"), tr("TARGET"), tr("DETAILS")},
        QStringLiteral("mpiRmaFindingsTable"), m_tabs);

    m_tabs->addTab(m_windowsTable, tr("Windows & Epochs"));
    m_tabs->addTab(m_persistentTable, tr("Persistent & Partitioned"));
    m_tabs->addTab(m_findingsTable, tr("Audit Findings"));
    root->addWidget(m_tabs, 1);

    connect(m_windowsTable, &QTableWidget::cellActivated, this, [this](int row, int) {
        if (const QTableWidgetItem* it = m_windowsTable->item(row, 0)) {
            emit jumpToRankRequested(it->data(Qt::UserRole).toInt());
        }
    });
    connect(m_persistentTable, &QTableWidget::cellActivated, this, [this](int row, int) {
        if (const QTableWidgetItem* it = m_persistentTable->item(row, 0)) {
            emit jumpToRankRequested(it->data(Qt::UserRole).toInt());
        }
    });
    connect(m_findingsTable, &QTableWidget::cellActivated, this, [this](int row, int) {
        if (const QTableWidgetItem* it = m_findingsTable->item(row, 0)) {
            emit jumpToRankRequested(it->data(Qt::UserRole).toInt());
        }
    });

    reloadStyle();
}

void MpiRmaAuditWidget::updateReport(const gridlock::core::mpi::MpiRmaAuditReport& report) {
    using gridlock::core::mpi::MpiRmaTracker;
    const auto pal = gridlock::core::ThemeManager::instance().activePalette();
    const QColor errFg(pal.errorHex);
    const QColor errBg(pal.errorBgHex);
    const QColor okFg(pal.accentHex);

    m_hasErrors = report.errorCount() > 0;
    if (m_summaryLabel) {
        m_summaryLabel->setText(
            tr("RMA Windows: %1 · Active Epochs: %2 · Persistent/Partitioned: %3 · Audits: %4")
                .arg(report.windows.size())
                .arg(report.activeEpochCount())
                .arg(report.persistentRequests.size())
                .arg(report.findings.size()));
    }

    // 1. Windows & Epochs table
    m_windowsTable->setRowCount(static_cast<int>(report.windows.size()));
    for (int row = 0; row < static_cast<int>(report.windows.size()); ++row) {
        const auto& w = report.windows[row];
        QString epochDesc = MpiRmaTracker::epochKindLabel(w.epochKind);
        if (w.epochKind == gridlock::core::mpi::MpiRmaEpochKind::Lock) {
            epochDesc += w.lockExclusive ? QStringLiteral(" (EXCL)") : QStringLiteral(" (SHARED)");
        }
        const QString lockTarget = (w.lockTargetRank >= 0)
                                       ? QStringLiteral("Rank %1").arg(w.lockTargetRank)
                                       : QStringLiteral("-");
        QString status = w.live ? QStringLiteral("LIVE") : QStringLiteral("FREED");
        bool rowErr = false;
        if (w.freedInActiveEpoch) {
            status = QStringLiteral("FREED IN EPOCH");
            rowErr = true;
        } else if (w.leakedAtFinalize) {
            status = QStringLiteral("LEAKED AT FINALIZE");
            rowErr = true;
        } else if (w.unflushedCount > 0) {
            status = QStringLiteral("UNFLUSHED (%1)").arg(w.unflushedCount);
            rowErr = true;
        }

        const QStringList cols = {
            QStringLiteral("Rank %1").arg(w.rank),
            w.label,
            MpiRmaTracker::createKindLabel(w.createKind),
            epochDesc,
            lockTarget,
            QStringLiteral("%1 B").arg(w.sizeBytes),
            QString::number(w.unflushedCount),
            status,
        };
        for (int c = 0; c < cols.size(); ++c) {
            auto* it = new QTableWidgetItem(cols[c]);
            if (c == 0) it->setData(Qt::UserRole, w.rank);
            if (rowErr) {
                it->setForeground(errFg);
                it->setBackground(QBrush(errBg));
            }
            m_windowsTable->setItem(row, c, it);
        }
    }

    // 2. Persistent & Partitioned Requests table
    m_persistentTable->setRowCount(static_cast<int>(report.persistentRequests.size()));
    for (int row = 0; row < static_cast<int>(report.persistentRequests.size()); ++row) {
        const auto& req = report.persistentRequests[row];
        const QString partDesc =
            (req.partitions > 0)
                ? QStringLiteral("%1 (ready %2 / arr %3)")
                      .arg(req.partitions)
                      .arg(req.preadyCount)
                      .arg(req.parrivedCount)
                : QStringLiteral("-");
        QStringList flags;
        if (req.doubleStartDetected) flags << QStringLiteral("DOUBLE_START");
        if (req.freedWhileActive) flags << QStringLiteral("FREED_ACTIVE");
        if (req.unfreedAtFinalize) flags << QStringLiteral("UNFREED_FINALIZE");
        if (req.preadyOutOfRange) flags << QStringLiteral("PREADY_RANGE");
        if (req.preadyDuplicate) flags << QStringLiteral("PREADY_DUP");
        const bool rowErr = !flags.isEmpty();

        const QStringList cols = {
            QStringLiteral("Rank %1").arg(req.rank),
            QStringLiteral("0x%1").arg(req.requestPtr, 0, 16),
            MpiRmaTracker::persistentKindLabel(req.kind),
            QStringLiteral("R%1 / tag %2").arg(req.peer).arg(req.tag),
            partDesc,
            QString::number(req.startCount),
            MpiRmaTracker::persistentStateLabel(req.state),
            rowErr ? flags.join(QStringLiteral(", ")) : QStringLiteral("OK"),
        };
        for (int c = 0; c < cols.size(); ++c) {
            auto* it = new QTableWidgetItem(cols[c]);
            if (c == 0) it->setData(Qt::UserRole, req.rank);
            if (rowErr) {
                it->setForeground(errFg);
                it->setBackground(QBrush(errBg));
            } else if (c == 7) {
                it->setForeground(okFg);
            }
            m_persistentTable->setItem(row, c, it);
        }
    }

    // 3. Audit Findings table
    m_findingsTable->setRowCount(static_cast<int>(report.findings.size()));
    for (int row = 0; row < static_cast<int>(report.findings.size()); ++row) {
        const auto& f = report.findings[row];
        const QStringList cols = {
            f.isError ? QStringLiteral("ERROR") : QStringLiteral("WARN"),
            MpiRmaTracker::auditKindLabel(f.kind),
            formatRankList(f.involvedRanks),
            f.targetLabel,
            f.summary,
        };
        for (int c = 0; c < cols.size(); ++c) {
            auto* it = new QTableWidgetItem(cols[c]);
            if (c == 0) it->setData(Qt::UserRole, f.primaryRank);
            if (f.isError) {
                it->setForeground(errFg);
                it->setBackground(QBrush(errBg));
            }
            m_findingsTable->setItem(row, c, it);
        }
    }

    if (m_tabs) {
        m_tabs->setTabText(0, tr("Windows & Epochs (%1)").arg(report.windows.size()));
        m_tabs->setTabText(1, tr("Persistent & Partitioned (%1)").arg(report.persistentRequests.size()));
        m_tabs->setTabText(2, tr("Audit Findings (%1)").arg(report.findings.size()));
    }

    reloadStyle();
    applyRowFilter();
}

void MpiRmaAuditWidget::clear() {
    m_hasErrors = false;
    if (m_windowsTable) m_windowsTable->setRowCount(0);
    if (m_persistentTable) m_persistentTable->setRowCount(0);
    if (m_findingsTable) m_findingsTable->setRowCount(0);
    if (m_summaryLabel) {
        m_summaryLabel->setText(
            tr("RMA Windows: 0 · Active Epochs: 0 · Persistent/Partitioned: 0 · Audits: 0"));
    }
    if (m_tabs) {
        m_tabs->setTabText(0, tr("Windows & Epochs"));
        m_tabs->setTabText(1, tr("Persistent & Partitioned"));
        m_tabs->setTabText(2, tr("Audit Findings"));
    }
}

void MpiRmaAuditWidget::setFilterText(const QString& filterText) {
    m_filterText = filterText.trimmed();
    applyRowFilter();
}

void MpiRmaAuditWidget::applyRowFilter() {
    auto filterTable = [&](QTableWidget* tbl) {
        if (!tbl) return;
        for (int r = 0; r < tbl->rowCount(); ++r) {
            bool match = m_filterText.isEmpty();
            if (!match) {
                for (int c = 0; c < tbl->columnCount(); ++c) {
                    if (const QTableWidgetItem* it = tbl->item(r, c);
                        it && it->text().contains(m_filterText, Qt::CaseInsensitive)) {
                        match = true;
                        break;
                    }
                }
            }
            tbl->setRowHidden(r, !match);
        }
    };
    filterTable(m_windowsTable);
    filterTable(m_persistentTable);
    filterTable(m_findingsTable);
}

void MpiRmaAuditWidget::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::instance().activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFontMetrics fm(uiF);
    const int rowH = (std::max)(22, fm.height() + 8);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPtStr = QString::number(uiF.pointSizeF(), 'g', 4);

    if (m_summaryBar) {
        m_summaryBar->setStyleSheet(QStringLiteral(
            "#mpiRmaSummaryBar { background-color: %1; border-bottom: 1px solid %2; }"
            "#mpiRmaSummaryLabel { color: %3; font-family: %4; font-size: %5pt; font-weight: 600; }")
                                        .arg(pal.headerHex, pal.borderHex,
                                             m_hasErrors ? pal.errorHex : pal.textHex,
                                             uiStack, uiPtStr));
    }

    const QString tblCss = QStringLiteral(
        "QTableWidget { background-color: %1; alternate-background-color: %2; color: %3; "
        "gridline-color: %4; border: none; font-family: %5; font-size: %6pt; }"
        "QTableWidget::item { padding: 1px 6px; }"
        "QTableWidget::item:selected { background-color: %7; color: %8; }"
        "QHeaderView::section { background-color: %9; color: %3; border: 1px solid %4; "
        "padding: 2px 6px; font-family: %5; font-size: %6pt; font-weight: 600; }")
                               .arg(pal.canvasHex, pal.altRowHex, pal.textHex, pal.borderHex,
                                    uiStack, uiPtStr, pal.selectionBgHex, pal.selectionTextHex,
                                    pal.headerHex);

    for (QTableWidget* tbl : {m_windowsTable, m_persistentTable, m_findingsTable}) {
        if (!tbl) continue;
        tbl->verticalHeader()->setDefaultSectionSize(rowH);
        tbl->setStyleSheet(tblCss);
    }

    if (m_windowsTable) {
        m_windowsTable->setColumnWidth(0, (std::max)(74, fm.horizontalAdvance(QStringLiteral("Rank 255")) + 18));
        m_windowsTable->setColumnWidth(1, (std::max)(150, fm.horizontalAdvance(QStringLiteral("win#1(MPI_COMM_WORLD)")) + 18));
        m_windowsTable->setColumnWidth(2, (std::max)(130, fm.horizontalAdvance(QStringLiteral("Win_allocate_shared")) + 18));
        m_windowsTable->setColumnWidth(3, (std::max)(125, fm.horizontalAdvance(QStringLiteral("PSCW Exposure")) + 18));
        m_windowsTable->setColumnWidth(4, (std::max)(92, fm.horizontalAdvance(QStringLiteral("LOCK TARGET")) + 18));
        m_windowsTable->setColumnWidth(5, (std::max)(80, fm.horizontalAdvance(QStringLiteral("1048576 B")) + 16));
        m_windowsTable->setColumnWidth(6, (std::max)(84, fm.horizontalAdvance(QStringLiteral("UNFLUSHED")) + 18));
    }
    if (m_persistentTable) {
        m_persistentTable->setColumnWidth(0, (std::max)(74, fm.horizontalAdvance(QStringLiteral("Rank 255")) + 18));
        m_persistentTable->setColumnWidth(1, (std::max)(115, fm.horizontalAdvance(QStringLiteral("0x7fffffff0000")) + 16));
        m_persistentTable->setColumnWidth(2, (std::max)(120, fm.horizontalAdvance(QStringLiteral("MPI_Psend_init")) + 18));
        m_persistentTable->setColumnWidth(3, (std::max)(110, fm.horizontalAdvance(QStringLiteral("R255 / tag 100")) + 16));
        m_persistentTable->setColumnWidth(4, (std::max)(135, fm.horizontalAdvance(QStringLiteral("8 (ready 8 / arr 8)")) + 16));
        m_persistentTable->setColumnWidth(5, (std::max)(66, fm.horizontalAdvance(QStringLiteral("STARTS")) + 18));
        m_persistentTable->setColumnWidth(6, (std::max)(88, fm.horizontalAdvance(QStringLiteral("INACTIVE")) + 18));
    }
    if (m_findingsTable) {
        m_findingsTable->setColumnWidth(0, (std::max)(80, fm.horizontalAdvance(QStringLiteral("SEVERITY")) + 18));
        m_findingsTable->setColumnWidth(1, (std::max)(175, fm.horizontalAdvance(QStringLiteral("Conflicting Concurrent Put")) + 20));
        m_findingsTable->setColumnWidth(2, (std::max)(95, fm.horizontalAdvance(QStringLiteral("R0, R1, R2")) + 18));
        m_findingsTable->setColumnWidth(3, (std::max)(140, fm.horizontalAdvance(QStringLiteral("win#1(MPI_COMM_WORLD)")) + 18));
    }
}

}  // namespace gridlock::ui
