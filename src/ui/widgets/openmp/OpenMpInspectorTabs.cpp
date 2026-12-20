/**
 * @file OpenMpInspectorTabs.cpp
 * @brief Sub-tab population (`ICV Scopes`, `CPU & NUMA`) and theme styling for `OpenMpInspectorWidget`.
 */

#include "../OpenMpInspectorWidget.hpp"

#include "OpenMpTaskWidget.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>
#include <utility>

#include <QBrush>
#include <QColor>
#include <QComboBox>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTreeWidget>

namespace gridlock::ui {

namespace {

QString formatCpuRangeList(const QVector<int>& cpus) {
    if (cpus.isEmpty()) return QStringLiteral("-");
    QStringList parts;
    int start = cpus.first();
    int prev = start;
    for (qsizetype i = 1; i < cpus.size(); ++i) {
        if (cpus.at(i) == prev + 1) {
            prev = cpus.at(i);
            continue;
        }
        parts.append(start == prev ? QString::number(start) : QStringLiteral("%1-%2").arg(start).arg(prev));
        start = prev = cpus.at(i);
    }
    parts.append(start == prev ? QString::number(start) : QStringLiteral("%1-%2").arg(start).arg(prev));
    return parts.join(QLatin1Char(','));
}

}  // namespace

void OpenMpInspectorWidget::populateIcvTable() {
    if (!m_icvTable) return;
    const QSignalBlocker sb(m_icvTable);
    m_icvTable->setRowCount(0);

    const int filterData = m_icvScopeFilter ? m_icvScopeFilter->currentData().toInt() : -1;
    const auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QColor globalFg(pal.accentHex);
    const QColor parallelFg(pal.successHex);
    const QColor taskFg(pal.warningHex);
    const QColor threadFg(pal.infoHex);

    for (const auto& icv : std::as_const(m_snapshot.icvs)) {
        if (filterData >= 0 && static_cast<int>(icv.scope) != filterData) continue;
        const int row = m_icvTable->rowCount();
        m_icvTable->insertRow(row);

        const QString scopeLabel = gridlock::core::hpc::OmpdInspector::icvScopeName(icv.scope);
        auto* scopeItem = new QTableWidgetItem(scopeLabel);
        QFont sf = scopeItem->font();
        sf.setBold(true);
        scopeItem->setFont(sf);
        switch (icv.scope) {
            case gridlock::core::hpc::OmpIcvScope::Global: scopeItem->setForeground(globalFg); break;
            case gridlock::core::hpc::OmpIcvScope::Parallel: scopeItem->setForeground(parallelFg); break;
            case gridlock::core::hpc::OmpIcvScope::Task: scopeItem->setForeground(taskFg); break;
            case gridlock::core::hpc::OmpIcvScope::Thread: scopeItem->setForeground(threadFg); break;
        }
        auto* nameItem = new QTableWidgetItem(icv.name);
        auto* valItem = new QTableWidgetItem(icv.value);
        const QString ctxText = icv.scopeEntityLabel.isEmpty() ? scopeLabel : icv.scopeEntityLabel;
        auto* ctxItem = new QTableWidgetItem(ctxText);

        m_icvTable->setItem(row, 0, scopeItem);
        m_icvTable->setItem(row, 1, nameItem);
        m_icvTable->setItem(row, 2, valItem);
        m_icvTable->setItem(row, 3, ctxItem);
    }
}

void OpenMpInspectorWidget::populateAffinityTable() {
    if (!m_affinityTable) return;
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QColor normalFg(pal.textHex);
    const QColor okFg(pal.successHex);
    const QColor warnFg(pal.warningHex);
    const QColor alertFg(pal.errorHex);

    const QSignalBlocker sb(m_affinityTable);
    m_affinityTable->setRowCount(0);
    for (const auto& info : std::as_const(m_affinityReport.threads)) {
        const int row = m_affinityTable->rowCount();
        m_affinityTable->insertRow(row);
        const QString ompCol = (info.ompThreadNum >= 0) ? QStringLiteral("OMP #%1").arg(info.ompThreadNum)
                                                        : QStringLiteral("GDB #%1").arg(info.debuggerThreadId);
        const QString osCol = (info.osTid > 0) ? QString::number(info.osTid) : QStringLiteral("-");
        const QString cpuCol = (info.activeCpu >= 0) ? QStringLiteral("CPU %1").arg(info.activeCpu) : QStringLiteral("-");
        const QString numaCol =
            (info.activeNumaNode >= 0) ? QStringLiteral("NUMA %1").arg(info.activeNumaNode) : QStringLiteral("-");
        const QString maskCol = formatCpuRangeList(info.allowedCpus);

        QString statusText = info.summaryLabel;
        QColor statusFg = normalFg;
        switch (info.status) {
            case gridlock::core::hpc::OmpAffinityStatus::Pinned:
                if (statusText.isEmpty()) statusText = tr("Pinned (1 core)");
                statusFg = okFg;
                break;
            case gridlock::core::hpc::OmpAffinityStatus::NodeBound:
                if (statusText.isEmpty()) statusText = tr("NUMA Node-Bound");
                statusFg = okFg;
                break;
            case gridlock::core::hpc::OmpAffinityStatus::UnboundMigration:
                if (statusText.isEmpty()) statusText = tr("Unbound / Migrated");
                statusFg = warnFg;
                break;
            case gridlock::core::hpc::OmpAffinityStatus::Oversubscribed:
                if (statusText.isEmpty()) statusText = tr("Oversubscribed");
                statusFg = alertFg;
                break;
            case gridlock::core::hpc::OmpAffinityStatus::Unknown:
                if (statusText.isEmpty()) statusText = tr("Unavailable");
                break;
        }

        const QStringList cols = {ompCol, osCol, cpuCol, numaCol, maskCol, statusText};
        for (int c = 0; c < cols.size(); ++c) {
            auto* item = new QTableWidgetItem(cols.at(c));
            if (c == 5) {
                item->setForeground(QBrush(statusFg));
                if (info.status == gridlock::core::hpc::OmpAffinityStatus::Oversubscribed ||
                    info.status == gridlock::core::hpc::OmpAffinityStatus::UnboundMigration) {
                    QFont f = item->font();
                    f.setBold(true);
                    item->setFont(f);
                }
            }
            if (!info.detailTooltip.isEmpty()) item->setToolTip(info.detailTooltip);
            m_affinityTable->setItem(row, c, item);
        }
    }

        if (m_affinityReport.threads.isEmpty() && !m_hardwareTopologyAudit.bindings.isEmpty()) {
            for (const auto& b : std::as_const(m_hardwareTopologyAudit.bindings)) {
                const int row = m_affinityTable->rowCount();
                m_affinityTable->insertRow(row);
                const QStringList cols = {
                    QStringLiteral("T%1").arg(b.entityId),
                    QString::number(b.tid > 0 ? b.tid : b.pid),
                    QStringLiteral("PU %1 (S%2 · L3#%3 · C%4)")
                        .arg(b.activePu)
                        .arg(b.socketId)
                        .arg(b.l3DomainId)
                        .arg(b.coreId),
                    QStringLiteral("Node %1").arg(b.numaNodeId),
                    b.badgeText,
                    b.warningBadge.isEmpty() ? tr("Pinned / Local") : b.warningBadge,
                };
                for (int c = 0; c < cols.size(); ++c) {
                    auto* it = new QTableWidgetItem(cols.at(c));
                    if (c == 5 && !b.warningBadge.isEmpty()) {
                        it->setForeground(QBrush(b.oversubscribed ? alertFg : warnFg));
                    }
                    if (!b.detailTooltip.isEmpty()) it->setToolTip(b.detailTooltip);
                    m_affinityTable->setItem(row, c, it);
                }
            }
        }

        if (m_affinitySummaryLabel) {
            if (!m_affinityReport.hasAffinityData || m_affinityReport.threads.isEmpty()) {
                m_affinitySummaryLabel->setText(
                    m_hardwareTopologyAudit.topology.valid
                        ? m_hardwareTopologyAudit.summaryText
                        : tr("No single-host /proc affinity samples captured yet"));
            } else {
                const QString baseSummary =
                    tr("%1 thread(s) | %2 NUMA node(s) / %3 CPU(s) | %4 oversubscribed | %5 unbound/migrated")
                        .arg(m_affinityReport.threads.size())
                        .arg((std::max)(1, m_affinityReport.topology.nodeCount))
                        .arg(m_affinityReport.topology.totalLogicalCpus)
                        .arg(m_affinityReport.oversubscribedThreadCount)
                        .arg(m_affinityReport.unboundOrMigratedCount);
                m_affinitySummaryLabel->setText(
                    m_hardwareTopologyAudit.topology.valid
                        ? QStringLiteral("%1  |  %2").arg(baseSummary, m_hardwareTopologyAudit.summaryText)
                        : baseSummary);
            }
        }
}

void OpenMpInspectorWidget::setHardwareTopologyAudit(
    const gridlock::core::hpc::TopologyBindingAudit& audit) {
    m_hardwareTopologyAudit = audit;
    populateAffinityTable();
}

void OpenMpInspectorWidget::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const QFontMetrics uiFm(uiF);
    const QFontMetrics codeFm(codeF);
    const int ctrlH = (std::max)(22, uiFm.height() + 6);
    const int tabH = (std::max)(24, uiFm.height() + 8);
    const int bannerLabelH = (std::max)(22, uiFm.height() + 10);
    const int minSectionW = (std::max)(64, uiFm.horizontalAdvance(QStringLiteral("Scope")) + 20);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString codePt = QString::number(codeF.pointSizeF(), 'g', 4);
    if (m_headerBar) m_headerBar->setMinimumHeight(ctrlH + 6);
    if (m_deadlockBanner) m_deadlockBanner->setMinimumHeight((std::max)(34, uiFm.height() + 16));
    if (m_deadlockBannerLabel) m_deadlockBannerLabel->setMinimumHeight(bannerLabelH);
    if (m_icvHeaderBar) m_icvHeaderBar->setMinimumHeight(ctrlH + 4);
    if (m_affinityHeaderBar) m_affinityHeaderBar->setMinimumHeight(ctrlH + 4);
    if (m_jumpStragglerBtn) m_jumpStragglerBtn->setMinimumHeight(ctrlH);
    if (m_focusThreadBtn) m_focusThreadBtn->setMinimumHeight(ctrlH);
    if (m_syncTeamBtn) m_syncTeamBtn->setMinimumHeight(ctrlH);
    if (m_deadlockJumpBtn) m_deadlockJumpBtn->setMinimumHeight(ctrlH);
    if (m_icvScopeFilter) m_icvScopeFilter->setMinimumHeight(ctrlH);
    if (m_regionTree && m_regionTree->header()) {
        m_regionTree->header()->setMinimumSectionSize(minSectionW);
        m_regionTree->setColumnWidth(0, (std::max)(185, codeFm.horizontalAdvance(QStringLiteral("Parallel Region #1: stencil")) + 24));
        m_regionTree->setColumnWidth(3, (std::max)(130, codeFm.horizontalAdvance(QStringLiteral("stencil_omp.f90:58")) + 18));
    }
    if (m_taskWidget) {
        m_taskWidget->reloadStyle();
    }
    if (m_icvTable) {
        if (m_icvTable->verticalHeader()) m_icvTable->verticalHeader()->setDefaultSectionSize(ctrlH);
        if (m_icvTable->horizontalHeader()) m_icvTable->horizontalHeader()->setMinimumSectionSize(minSectionW);
        m_icvTable->setColumnWidth(2, (std::max)(112, codeFm.horizontalAdvance(QStringLiteral("{0:4},{4:4}")) + 24));
    }
    if (m_affinityTable) {
        if (m_affinityTable->verticalHeader()) m_affinityTable->verticalHeader()->setDefaultSectionSize(ctrlH);
        if (m_affinityTable->horizontalHeader()) m_affinityTable->horizontalHeader()->setMinimumSectionSize(minSectionW);
        m_affinityTable->setColumnWidth(4, (std::max)(132, codeFm.horizontalAdvance(QStringLiteral("0-3,8-11")) + 24));
    }

    setStyleSheet(QStringLiteral(
        "#openMpHeaderBar, #openMpIcvHeaderBar, #openMpAffinityHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %8; } "
        "#openMpTitleLabel, #openMpIcvTitleLabel, #openMpAffinityTitleLabel { color: %3; font-family: %8; font-size: %10pt; font-weight: 700; background: transparent; } "
        "#openMpStatusBadge, #openMpAffinitySummaryLabel { color: %5; font-family: %8; font-size: %10pt; font-weight: 600; background: transparent; } "
        "#openMpDeadlockBanner { background-color: %14; border-bottom: 1px solid %15; font-family: %8; } "
        "#openMpDeadlockBannerLabel { color: %15; font-family: %8; font-size: %10pt; font-weight: 700; background: transparent; padding: 2px 0px; } "
        "QTabWidget#openMpInspectorTabs::pane { border: 0px; margin: 0px; padding: 0px; background-color: %4; } "
        "QTabWidget#openMpInspectorTabs QTabBar { background-color: %1; border-bottom: 1px solid %2; font-family: %8; font-size: %10pt; } "
        "QTabWidget#openMpInspectorTabs QTabBar::tab { background-color: %1; color: %3; padding: 3px 12px; min-height: %16px; border-right: 1px solid %2; border-bottom: 1px solid %2; font-family: %8; font-size: %10pt; font-weight: 600; } "
        "QTabWidget#openMpInspectorTabs QTabBar::tab:selected { background-color: %4; color: %3; border-bottom: 2px solid %5; } "
        "QTabWidget#openMpInspectorTabs QTabBar::tab:hover:!selected { background-color: %2; color: %3; } "
        "QPushButton#openMpJumpStragglerBtn, QPushButton#openMpFocusThreadBtn, QPushButton#openMpSyncTeamBtn, "
        "QPushButton#openMpDeadlockJumpBtn, QComboBox#openMpIcvScopeFilter { background-color: %4; color: %3; "
        "border: 1px solid %2; border-radius: 3px; padding: 2px 8px; font-family: %8; font-size: %10pt; font-weight: 600; } "
        "QPushButton#openMpJumpStragglerBtn:hover, QPushButton#openMpFocusThreadBtn:hover, QPushButton#openMpSyncTeamBtn:hover, "
        "QPushButton#openMpDeadlockJumpBtn:hover, QComboBox#openMpIcvScopeFilter:hover { border-color: %5; } "
        "QPushButton#openMpJumpStragglerBtn:pressed, QPushButton#openMpFocusThreadBtn:pressed, QPushButton#openMpSyncTeamBtn:pressed, "
        "QPushButton#openMpDeadlockJumpBtn:pressed { background-color: %2; border-color: %5; } "
        "QPushButton#openMpJumpStragglerBtn:focus, QPushButton#openMpFocusThreadBtn:focus, QPushButton#openMpSyncTeamBtn:focus, "
        "QPushButton#openMpDeadlockJumpBtn:focus, QComboBox#openMpIcvScopeFilter:focus { border: 1.5px solid %5; outline: none; } "
        "QPushButton#openMpJumpStragglerBtn:disabled, QPushButton#openMpFocusThreadBtn:disabled, QPushButton#openMpSyncTeamBtn:disabled, "
        "QPushButton#openMpDeadlockJumpBtn:disabled { background-color: %12; color: %13; border-color: %2; } "
        "QTreeWidget#openMpRegionTree, QTreeWidget#openMpTaskTree, QTableWidget#openMpIcvTable, QTableWidget#openMpAffinityTable { background-color: %4; alternate-background-color: %6; "
        "color: %3; border: none; font-family: %9; font-size: %11pt; } "
        "QTreeWidget#openMpRegionTree::item:selected, QTreeWidget#openMpTaskTree::item:selected, QTableWidget#openMpIcvTable::item:selected, QTableWidget#openMpAffinityTable::item:selected { background-color: %5; color: %7; } "
        "QTabWidget#openMpInspectorTabs QHeaderView::section { background-color: %1; color: %3; border: none; border-right: 1px solid %2; "
        "border-bottom: 1px solid %2; padding: 3px 6px; font-family: %8; font-size: %10pt; font-weight: 600; }")
        .arg(pal.headerHex)
        .arg(pal.borderHex)
        .arg(pal.textHex)
        .arg(pal.canvasHex)
        .arg(pal.accentHex)
        .arg(pal.altRowHex)
        .arg(pal.accentTextHex)
        .arg(uiStack)
        .arg(codeStack)
        .arg(uiPt)
        .arg(codePt)
        .arg(pal.disabledBgHex)
        .arg(pal.disabledTextHex)
        .arg(pal.errorBgHex)
        .arg(pal.errorHex)
        .arg(tabH));
    refreshRegionAndStatusUi();
    populateIcvTable();
}

}  // namespace gridlock::ui
