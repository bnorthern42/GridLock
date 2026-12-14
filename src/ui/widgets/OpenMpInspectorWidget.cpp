/**
 * @file OpenMpInspectorWidget.cpp
 * @brief Implementation of the OpenMP Logical Region, Nested Team, Task Lineage, Barrier, and Multi-Scope ICV Inspector panel.
 */

#include "OpenMpInspectorWidget.hpp"

#include "openmp/OpenMpTaskWidget.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <algorithm>
#include <functional>
#include <utility>

#include <QAbstractItemView>
#include <QBrush>
#include <QColor>
#include <QComboBox>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace gridlock::ui {

namespace {

constexpr int kItemKindRole = Qt::UserRole;
constexpr int kThreadIdRole = Qt::UserRole + 1;
constexpr int kFileRole = Qt::UserRole + 2;
constexpr int kLineRole = Qt::UserRole + 3;
constexpr int kAddrRole = Qt::UserRole + 4;
constexpr int kTeamIdRole = Qt::UserRole + 5;

enum ItemKind : int {
    KindRegion = 1,
    KindTeam = 2,
    KindThread = 3
};

QTreeWidgetItem* findFirstThreadItem(QTreeWidgetItem* item) {
    if (!item) return nullptr;
    if (item->data(0, kItemKindRole).toInt() == KindThread) return item;
    for (int i = 0; i < item->childCount(); ++i) {
        if (QTreeWidgetItem* found = findFirstThreadItem(item->child(i))) return found;
    }
    return nullptr;
}

void collectTeamThreadIds(const gridlock::core::hpc::OmpTeamInfo& team, QVector<int>& out) {
    for (const auto& th : team.threads) out.append(th.debuggerThreadId);
    for (const auto& child : team.nestedTeams) collectTeamThreadIds(child, out);
}

}  // namespace

OpenMpInspectorWidget::OpenMpInspectorWidget(QWidget* parent) : QWidget(parent) {
    setupUi();
    reloadStyle();
    clearInspector();
}

void OpenMpInspectorWidget::setupUi() {
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("openMpHeaderBar"));
    auto* hdrLay = new QHBoxLayout(m_headerBar);
    hdrLay->setContentsMargins(6, 2, 6, 2);
    hdrLay->setSpacing(6);

    auto* titleLbl = new QLabel(tr("OPENMP INSPECTOR"), m_headerBar);
    titleLbl->setObjectName(QStringLiteral("openMpTitleLabel"));
    m_statusBadge = new QLabel(m_headerBar);
    m_statusBadge->setObjectName(QStringLiteral("openMpStatusBadge"));

    m_jumpStragglerBtn = new QPushButton(tr("Jump to Straggler Thread"), m_headerBar);
    m_jumpStragglerBtn->setObjectName(QStringLiteral("openMpJumpStragglerBtn"));
    m_jumpStragglerBtn->setToolTip(tr("Focus the active straggler thread holding up peers at an OpenMP barrier"));

    m_focusThreadBtn = new QPushButton(tr("Focus Team Thread"), m_headerBar);
    m_focusThreadBtn->setObjectName(QStringLiteral("openMpFocusThreadBtn"));
    m_focusThreadBtn->setToolTip(tr("Switch debugger context to the selected OpenMP thread"));

    m_syncTeamBtn = new QPushButton(tr("Sync Team Threads"), m_headerBar);
    m_syncTeamBtn->setObjectName(QStringLiteral("openMpSyncTeamBtn"));
    m_syncTeamBtn->setToolTip(tr("Align OpenMP team threads (unlock scheduler-locking and focus team master)"));

    hdrLay->addWidget(titleLbl);
    hdrLay->addWidget(m_statusBadge, 1);
    hdrLay->addWidget(m_jumpStragglerBtn);
    hdrLay->addWidget(m_focusThreadBtn);
    hdrLay->addWidget(m_syncTeamBtn);
    rootLayout->addWidget(m_headerBar);

    m_deadlockBanner = new QFrame(this);
    m_deadlockBanner->setObjectName(QStringLiteral("openMpDeadlockBanner"));
    m_deadlockBanner->setFrameShape(QFrame::NoFrame);
    auto* dlLay = new QHBoxLayout(m_deadlockBanner);
    dlLay->setContentsMargins(8, 3, 8, 3);
    dlLay->setSpacing(8);
    m_deadlockBannerLabel = new QLabel(m_deadlockBanner);
    m_deadlockBannerLabel->setObjectName(QStringLiteral("openMpDeadlockBannerLabel"));
    m_deadlockBannerLabel->setWordWrap(true);
    m_deadlockJumpBtn = new QPushButton(tr("Focus Deadlocked Thread"), m_deadlockBanner);
    m_deadlockJumpBtn->setObjectName(QStringLiteral("openMpDeadlockJumpBtn"));
    m_deadlockJumpBtn->setToolTip(tr("Jump debugger context to the primary thread involved in the OpenMP deadlock"));
    dlLay->addWidget(m_deadlockBannerLabel, 1);
    dlLay->addWidget(m_deadlockJumpBtn, 0);
    m_deadlockBanner->setVisible(false);
    rootLayout->addWidget(m_deadlockBanner);

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setObjectName(QStringLiteral("openMpInspectorSplitter"));
    m_splitter->setChildrenCollapsible(false);

    m_regionTree = new QTreeWidget(m_splitter);
    m_regionTree->setObjectName(QStringLiteral("openMpRegionTree"));
    m_regionTree->setColumnCount(5);
    m_regionTree->setHeaderLabels({QStringLiteral("Parallel Region / Nested Team / Thread"),
                                   QStringLiteral("OMP TID / OS TID"),
                                   QStringLiteral("Barrier / State"),
                                   QStringLiteral("Location"),
                                   QStringLiteral("CPU / NUMA")});
    m_regionTree->setFrameShape(QFrame::NoFrame);
    m_regionTree->setAlternatingRowColors(true);
    m_regionTree->setUniformRowHeights(true);
    m_regionTree->setSelectionBehavior(QAbstractItemView::SelectRows);
    QHeaderView* regHdr = m_regionTree->header();
    regHdr->setMinimumSectionSize(56);
    regHdr->setStretchLastSection(true);
    regHdr->setSectionResizeMode(0, QHeaderView::Stretch);
    regHdr->setSectionResizeMode(1, QHeaderView::Interactive);
    regHdr->setSectionResizeMode(2, QHeaderView::Interactive);
    regHdr->setSectionResizeMode(3, QHeaderView::Interactive);
    regHdr->setSectionResizeMode(4, QHeaderView::Interactive);
    m_regionTree->setColumnWidth(1, 130);
    m_regionTree->setColumnWidth(2, 130);
    m_regionTree->setColumnWidth(3, 124);
    m_regionTree->setColumnWidth(4, 156);

    m_rightSplitter = new QSplitter(Qt::Vertical, m_splitter);
    m_rightSplitter->setObjectName(QStringLiteral("openMpRightSplitter"));
    m_rightSplitter->setChildrenCollapsible(false);

    m_taskWidget = new OpenMpTaskWidget(m_rightSplitter);
    m_taskWidget->setObjectName(QStringLiteral("openMpTaskWidget"));

    m_icvContainer = new QWidget(m_rightSplitter);
    m_icvContainer->setObjectName(QStringLiteral("openMpIcvContainer"));
    auto* icvLay = new QVBoxLayout(m_icvContainer);
    icvLay->setContentsMargins(0, 0, 0, 0);
    icvLay->setSpacing(0);

    m_icvHeaderBar = new QWidget(m_icvContainer);
    m_icvHeaderBar->setObjectName(QStringLiteral("openMpIcvHeaderBar"));
    auto* icvHdrLay = new QHBoxLayout(m_icvHeaderBar);
    icvHdrLay->setContentsMargins(6, 2, 6, 2);
    icvHdrLay->setSpacing(6);

    auto* icvTitle = new QLabel(tr("ICV SCOPES"), m_icvHeaderBar);
    icvTitle->setObjectName(QStringLiteral("openMpIcvTitleLabel"));
    m_icvScopeFilter = new QComboBox(m_icvHeaderBar);
    m_icvScopeFilter->setObjectName(QStringLiteral("openMpIcvScopeFilter"));
    m_icvScopeFilter->setToolTip(tr("Filter OpenMP Internal Control Variables by OMPD scope"));
    m_icvScopeFilter->addItem(tr("All Scopes"), -1);
    m_icvScopeFilter->addItem(tr("Global"), static_cast<int>(gridlock::core::hpc::OmpIcvScope::Global));
    m_icvScopeFilter->addItem(tr("Parallel"), static_cast<int>(gridlock::core::hpc::OmpIcvScope::Parallel));
    m_icvScopeFilter->addItem(tr("Task"), static_cast<int>(gridlock::core::hpc::OmpIcvScope::Task));
    m_icvScopeFilter->addItem(tr("Thread"), static_cast<int>(gridlock::core::hpc::OmpIcvScope::Thread));

    icvHdrLay->addWidget(icvTitle);
    icvHdrLay->addStretch(1);
    icvHdrLay->addWidget(m_icvScopeFilter);
    icvLay->addWidget(m_icvHeaderBar);

    m_icvTable = new QTableWidget(0, 4, m_icvContainer);
    m_icvTable->setObjectName(QStringLiteral("openMpIcvTable"));
    m_icvTable->setHorizontalHeaderLabels({QStringLiteral("Scope"),
                                           QStringLiteral("ICV"),
                                           QStringLiteral("Value"),
                                           QStringLiteral("Context")});
    m_icvTable->setFrameShape(QFrame::NoFrame);
    m_icvTable->setAlternatingRowColors(true);
    m_icvTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_icvTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_icvTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_icvTable->verticalHeader()->setVisible(false);
    QHeaderView* icvHdr = m_icvTable->horizontalHeader();
    icvHdr->setMinimumSectionSize(56);
    icvHdr->setStretchLastSection(true);
    icvHdr->setSectionResizeMode(0, QHeaderView::Interactive);
    icvHdr->setSectionResizeMode(1, QHeaderView::Interactive);
    icvHdr->setSectionResizeMode(2, QHeaderView::Interactive);
    icvHdr->setSectionResizeMode(3, QHeaderView::Stretch);
    m_icvTable->setColumnWidth(0, 74);
    m_icvTable->setColumnWidth(1, 148);
    m_icvTable->setColumnWidth(2, 92);
    icvLay->addWidget(m_icvTable, 1);

    m_rightSplitter->addWidget(m_taskWidget);
    m_rightSplitter->addWidget(m_icvContainer);
    m_rightSplitter->setStretchFactor(0, 56);
    m_rightSplitter->setStretchFactor(1, 44);

    m_splitter->addWidget(m_regionTree);
    m_splitter->addWidget(m_rightSplitter);
    m_splitter->setStretchFactor(0, 56);
    m_splitter->setStretchFactor(1, 44);
    rootLayout->addWidget(m_splitter, 1);

    connect(m_jumpStragglerBtn, &QPushButton::clicked, this,
            &OpenMpInspectorWidget::onJumpToStragglerClicked, Qt::UniqueConnection);
    connect(m_focusThreadBtn, &QPushButton::clicked, this,
            &OpenMpInspectorWidget::onFocusSelectedThreadClicked, Qt::UniqueConnection);
    connect(m_syncTeamBtn, &QPushButton::clicked, this,
            &OpenMpInspectorWidget::onSyncTeamClicked, Qt::UniqueConnection);
    connect(m_deadlockJumpBtn, &QPushButton::clicked, this,
            &OpenMpInspectorWidget::onJumpToDeadlockThreadClicked, Qt::UniqueConnection);
    connect(m_icvScopeFilter, &QComboBox::currentIndexChanged, this, [this](int) { populateIcvTable(); });
    connect(m_regionTree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
        if (!item || item->data(0, kItemKindRole).toInt() != KindThread) return;
        emit focusThreadRequested(item->data(0, kThreadIdRole).toInt(),
                                  item->data(0, kFileRole).toString(),
                                  item->data(0, kLineRole).toInt(),
                                  item->data(0, kAddrRole).toULongLong());
    });
    connect(m_taskWidget, &OpenMpTaskWidget::taskCreationFrameActivated, this,
            &OpenMpInspectorWidget::taskCreationFrameActivated, Qt::UniqueConnection);
}

QTreeWidget* OpenMpInspectorWidget::taskTreeWidget() const {
    return m_taskWidget ? m_taskWidget->taskTreeWidget() : nullptr;
}

void OpenMpInspectorWidget::updateFromDebuggerThreads(
    const QVector<ThreadEntry>& threads,
    const QHash<int, QVector<StackFrameEntry>>& perThreadStacks,
    bool targetHasOpenMpRuntime,
    const QStringList& loadedLibraries) {
    m_lastPerThreadStacks = perThreadStacks;
    displaySnapshot(
        m_inspector.inspectFromDebuggerThreads(threads, perThreadStacks, targetHasOpenMpRuntime, loadedLibraries));
}

void OpenMpInspectorWidget::updateFromLibgompFallback(const gridlock::core::hpc::GompProbeSnapshot& probe) {
    m_lastPerThreadStacks.clear();
    for (const auto& th : probe.threads) {
        if (!th.frames.isEmpty()) m_lastPerThreadStacks.insert(th.debuggerThreadId, th.frames);
    }
    displaySnapshot(gridlock::core::hpc::LibgompFallbackInspector::buildSnapshot(probe));
}

void OpenMpInspectorWidget::setOpenMpLocks(const QVector<gridlock::core::hpc::OmpLockRecord>& locks) {
    m_explicitLocks = locks;
    const auto newlyDetected = runConcurrencyAnalysis();
    refreshRegionAndStatusUi();
    emitNewDeadlockFindings(newlyDetected);
}

void OpenMpInspectorWidget::setTargetProcessId(qint64 pid) {
    if (m_targetPid != pid) {
        m_targetPid = pid;
        ++m_affinityProbeGeneration;
        m_previousCpuByTid.clear();
        m_affinityReport = {};
    }
    m_hasManualAffinityOverride = false;
}

void OpenMpInspectorWidget::setAffinityReport(const gridlock::core::hpc::AffinityReport& report) {
    ++m_affinityProbeGeneration;
    m_affinityReport = report;
    m_hasManualAffinityOverride = true;
    refreshRegionAndStatusUi();
}

void OpenMpInspectorWidget::clearInspector() {
    ++m_affinityProbeGeneration;
    m_explicitLocks.clear();
    m_lastPerThreadStacks.clear();
    m_emittedDeadlockSigs.clear();
    m_previousCpuByTid.clear();
    m_targetPid = 0;
    m_hasManualAffinityOverride = false;
    m_affinityReport = {};
    gridlock::core::hpc::OmpdSnapshot empty;
    empty.hasOpenmpRuntime = false;
    empty.ompdLibraryLoaded = m_inspector.isOmpdLibraryAvailable();
    empty.ompdApiVersion = m_inspector.ompdApiVersion();
    empty.backendMode = empty.ompdLibraryLoaded ? QStringLiteral("libompd") : QStringLiteral("gdb-fallback");
    empty.libraryPath = m_inspector.loadedLibraryPath();
    empty.statusMessage = tr("OpenMP Inspector: No OpenMP runtime detected in target");
    displaySnapshot(empty);
}

void OpenMpInspectorWidget::populateTeamTreeItem(QTreeWidgetItem* parentItem,
                                                 const gridlock::core::hpc::OmpTeamInfo& team,
                                                 const QColor& normalFg,
                                                 const QColor& activeFg,
                                                 const QColor& warnFg,
                                                 const QColor& alertFg) {
    auto* teamItem = new QTreeWidgetItem(parentItem);
    const bool isNested = (team.parentTeamId != 0ULL) || (team.parallelLevel > 1);
    const int waitCnt = team.totalBarrierWaitingCount();
    const int directThreads = team.threads.size();
    const int totalThreads = team.totalThreadCount();

    QString teamTitle = isNested
                            ? QStringLiteral("Nested Team #%1 (Level %2)").arg(team.teamId).arg(team.parallelLevel)
                            : QStringLiteral("Team #%1 (Level %2)").arg(team.teamId).arg(team.parallelLevel);
    if (isNested && !team.regionName.isEmpty()) {
        teamTitle += QStringLiteral(" - %1").arg(team.regionName);
    }
    int teamStragglerCnt = 0;
    int teamOversubCnt = 0;
    int teamUnboundCnt = 0;
    for (const auto& th : team.threads) {
        if (m_stragglerWaitPeersByTid.contains(th.debuggerThreadId)) ++teamStragglerCnt;
        const auto* aff = m_affinityReport.findByOsTid(th.osTid);
        if (!aff) aff = m_affinityReport.findByDebuggerTid(th.debuggerThreadId);
        if (aff) {
            if (aff->status == gridlock::core::hpc::OmpAffinityStatus::Oversubscribed) ++teamOversubCnt;
            else if (aff->status == gridlock::core::hpc::OmpAffinityStatus::UnboundMigration) ++teamUnboundCnt;
        }
    }
    teamItem->setText(0, teamTitle);
    teamItem->setText(1, (totalThreads > directThreads)
                             ? QStringLiteral("%1 threads (+%2 nested)").arg(directThreads).arg(totalThreads - directThreads)
                             : QStringLiteral("%1 threads").arg(directThreads));
    if (waitCnt > 0 && teamStragglerCnt > 0) {
        teamItem->setText(2, QStringLiteral("%1 AT BARRIER / %2 STRAGGLER").arg(waitCnt).arg(teamStragglerCnt));
    } else {
        teamItem->setText(2, waitCnt > 0 ? QStringLiteral("%1 AT BARRIER").arg(waitCnt) : QStringLiteral("RUNNING/STOPPED"));
    }
    teamItem->setText(3, team.sourceLocation);
    if (teamOversubCnt > 0) {
        teamItem->setText(4, QStringLiteral("%1 OVERSUBSCRIBED").arg(teamOversubCnt));
        teamItem->setForeground(4, alertFg);
    } else if (teamUnboundCnt > 0) {
        teamItem->setText(4, QStringLiteral("%1 UNBOUND/MIGRATED").arg(teamUnboundCnt));
        teamItem->setForeground(4, warnFg);
    } else if (m_affinityReport.hasAffinityData) {
        teamItem->setText(4, QStringLiteral("%1 NUMA node(s)").arg((std::max)(1, m_affinityReport.topology.nodeCount)));
        teamItem->setForeground(4, activeFg);
    }
    teamItem->setData(0, kItemKindRole, KindTeam);
    teamItem->setData(0, kTeamIdRole, static_cast<qulonglong>(team.teamId));
    teamItem->setForeground(2, waitCnt > 0 ? warnFg : activeFg);
    if (isNested) {
        QFont tf = teamItem->font(0);
        tf.setBold(true);
        teamItem->setFont(0, tf);
    }

    for (const auto& th : team.threads) {
        auto* thItem = new QTreeWidgetItem(teamItem);
        const QString roleTag = th.isMaster ? QStringLiteral(" [master]") : QString();
        thItem->setText(0, QStringLiteral("OMP Thread #%1%2 - %3")
                               .arg(th.ompThreadNum)
                               .arg(roleTag)
                               .arg(th.activeFunction.isEmpty() ? QStringLiteral("??") : th.activeFunction));
        thItem->setText(1, QStringLiteral("OMP %1 / TID %2 (GDB #%3)")
                               .arg(th.ompThreadNum)
                               .arg(th.osTid)
                               .arg(th.debuggerThreadId));
        const QString badge = gridlock::core::hpc::OmpdInspector::barrierBadgeText(th.barrierState);
        const bool isDeadlocked = m_deadlockTitleByTid.contains(th.debuggerThreadId);
        const bool isStraggler = m_stragglerWaitPeersByTid.contains(th.debuggerThreadId);
        if (isDeadlocked) {
            thItem->setText(2, QStringLiteral("DEADLOCK: %1").arg(m_deadlockTitleByTid.value(th.debuggerThreadId)));
        } else if (isStraggler) {
            thItem->setText(2, QStringLiteral("STRAGGLER (blocking %1 at barrier)")
                                   .arg(m_stragglerWaitPeersByTid.value(th.debuggerThreadId)));
        } else {
            thItem->setText(2, th.barrierLabel.isEmpty() ? badge : QStringLiteral("%1: %2").arg(badge).arg(th.barrierLabel));
        }
        const QString base = th.sourceFile.isEmpty() ? QString() : QFileInfo(th.sourceFile).fileName();
        thItem->setText(3, (!base.isEmpty() && th.sourceLine > 0)
                               ? QStringLiteral("%1:%2").arg(base).arg(th.sourceLine)
                               : base);
        thItem->setData(0, kItemKindRole, KindThread);
        thItem->setData(0, kThreadIdRole, th.debuggerThreadId);
        thItem->setData(0, kFileRole, th.sourceFile);
        thItem->setData(0, kLineRole, th.sourceLine);
        thItem->setData(0, kAddrRole, static_cast<qulonglong>(th.pcAddress));
        thItem->setData(0, kTeamIdRole, static_cast<qulonglong>(team.teamId));
        const QColor stateColor =
            (isDeadlocked ||
             th.barrierState == gridlock::core::hpc::OmpBarrierState::ExplicitBarrier ||
             th.barrierState == gridlock::core::hpc::OmpBarrierState::ReductionWait)
                ? alertFg
                : ((isStraggler || th.barrierState != gridlock::core::hpc::OmpBarrierState::None) ? warnFg : activeFg);
        thItem->setForeground(2, stateColor);
        thItem->setForeground(0, normalFg);
        if (isDeadlocked || isStraggler) {
            QFont sf = thItem->font(2);
            sf.setBold(true);
            thItem->setFont(2, sf);
        }

        const auto* aff = m_affinityReport.findByOsTid(th.osTid);
        if (!aff) aff = m_affinityReport.findByDebuggerTid(th.debuggerThreadId);
        if (aff && !aff->summaryLabel.isEmpty()) {
            thItem->setText(4, aff->summaryLabel);
            thItem->setToolTip(4, aff->detailTooltip);
            using AS = gridlock::core::hpc::OmpAffinityStatus;
            if (aff->status == AS::Oversubscribed) {
                thItem->setForeground(4, alertFg);
                QFont af = thItem->font(4);
                af.setBold(true);
                thItem->setFont(4, af);
            } else if (aff->status == AS::UnboundMigration) {
                thItem->setForeground(4, warnFg);
                QFont af = thItem->font(4);
                af.setBold(true);
                thItem->setFont(4, af);
            } else if (aff->status == AS::Pinned) {
                thItem->setForeground(4, activeFg);
            } else {
                thItem->setForeground(4, normalFg);
            }
        }
    }

    for (const auto& nested : team.nestedTeams) {
        populateTeamTreeItem(teamItem, nested, normalFg, activeFg, warnFg, alertFg);
    }
}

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

QVector<gridlock::core::hpc::OmpDeadlockFinding> OpenMpInspectorWidget::runConcurrencyAnalysis() {
    m_concurrencyReport = gridlock::core::hpc::OmpConcurrencyAnalyzer::analyze(
        m_snapshot, m_explicitLocks, m_lastPerThreadStacks);
    m_stragglerWaitPeersByTid.clear();
    for (const auto& s : std::as_const(m_concurrencyReport.stragglers)) {
        m_stragglerWaitPeersByTid.insert(s.debuggerThreadId, s.waitingPeerCount);
    }
    m_deadlockTitleByTid.clear();
    QVector<gridlock::core::hpc::OmpDeadlockFinding> newlyDetected;
    for (const auto& dl : std::as_const(m_concurrencyReport.deadlocks)) {
        for (int tid : dl.involvedThreadIds) {
            if (!m_deadlockTitleByTid.contains(tid)) m_deadlockTitleByTid.insert(tid, dl.title);
        }
        if (!dl.canonicalSignature.isEmpty() && !m_emittedDeadlockSigs.contains(dl.canonicalSignature)) {
            m_emittedDeadlockSigs.insert(dl.canonicalSignature);
            newlyDetected.append(dl);
        }
    }
    return newlyDetected;
}

void OpenMpInspectorWidget::emitNewDeadlockFindings(
    const QVector<gridlock::core::hpc::OmpDeadlockFinding>& findings) {
    if (findings.isEmpty()) return;
    const QPointer<OpenMpInspectorWidget> self(this);
    for (const auto& dl : findings) {
        if (!self) return;
        emit openMpDeadlockDetected(dl);
    }
}

void OpenMpInspectorWidget::scheduleAsyncAffinityProbe() {
    if (m_hasManualAffinityOverride || m_targetPid <= 0 || m_snapshot.regions.isEmpty()) return;
    const uint64_t gen = ++m_affinityProbeGeneration;
    const qint64 pid = m_targetPid;
    const gridlock::core::hpc::OmpdSnapshot snapCopy = m_snapshot;
    const QHash<qint64, int> prevCpuCopy = m_previousCpuByTid;
    const QPointer<OpenMpInspectorWidget> self(this);

    (void)QtConcurrent::run([self, gen, pid, snapCopy, prevCpuCopy]() {
        gridlock::core::hpc::AffinityReport report =
            gridlock::core::hpc::ThreadAffinityProbe::probeSnapshot(pid, snapCopy, prevCpuCopy);
        if (!self) return;
        QMetaObject::invokeMethod(
            self,
            [self, gen, report = std::move(report)]() mutable {
                if (!self || self->m_affinityProbeGeneration != gen || self->m_hasManualAffinityOverride) return;
                self->m_affinityReport = std::move(report);
                for (const auto& info : std::as_const(self->m_affinityReport.threads)) {
                    if (info.osTid > 0 && info.activeCpu >= 0) {
                        self->m_previousCpuByTid.insert(info.osTid, info.activeCpu);
                    }
                }
                self->refreshRegionAndStatusUi();
            },
            Qt::QueuedConnection);
    });
}

void OpenMpInspectorWidget::refreshRegionAndStatusUi() {
    const auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QColor normalFg(pal.textHex);
    const QColor activeFg(pal.successHex);
    const QColor warnFg(pal.warningHex);
    const QColor alertFg(pal.errorHex);

    const bool hasActiveOpenMp =
        m_snapshot.hasOpenmpRuntime || !m_snapshot.regions.isEmpty() || !m_snapshot.tasks.isEmpty();
    const int threadTotal = m_snapshot.totalOmpThreads();
    const int barrierWaiters = m_snapshot.totalBarrierWaiters();
    const int maxDepth = m_snapshot.maxParallelDepth();
    const QString modeTag = m_snapshot.ompdLibraryLoaded
                                ? QStringLiteral("OMPD: libompd")
                                : (m_snapshot.backendMode == QLatin1String("libgomp-fallback")
                                       ? QStringLiteral("OMPD: libgomp Fallback")
                                       : QStringLiteral("OMPD: GDB Fallback"));
    if (m_statusBadge) {
        if (!hasActiveOpenMp) {
            m_statusBadge->setText(tr("OpenMP Inspector: No OpenMP runtime detected in target"));
            m_statusBadge->setToolTip(m_snapshot.statusMessage.isEmpty() ? m_inspector.availabilitySummary()
                                                                         : m_snapshot.statusMessage);
        } else {
            const QString depthTag = (maxDepth > 1) ? QStringLiteral(" | depth %1").arg(maxDepth) : QString();
            const QString icvTag = !m_snapshot.icvs.isEmpty()
                                       ? QStringLiteral(" | %1 ICV(s)").arg(m_snapshot.icvs.size())
                                       : QString();
            const QString stragglerTag = m_concurrencyReport.hasStragglers()
                                             ? QStringLiteral(" | %1 straggler(s)").arg(m_concurrencyReport.stragglers.size())
                                             : QString();
            QString affinityTag;
            if (m_affinityReport.oversubscribedThreadCount > 0) {
                affinityTag = QStringLiteral(" | %1 oversubscribed").arg(m_affinityReport.oversubscribedThreadCount);
            } else if (m_affinityReport.unboundOrMigratedCount > 0) {
                affinityTag = QStringLiteral(" | %1 unbound/migrated").arg(m_affinityReport.unboundOrMigratedCount);
            }
            m_statusBadge->setText(QStringLiteral("%1 | %2 thread(s)%3 | %4 at barrier%5 | %6 task(s)%7%8")
                                       .arg(modeTag)
                                       .arg(threadTotal)
                                       .arg(depthTag)
                                       .arg(barrierWaiters)
                                       .arg(stragglerTag)
                                       .arg(m_snapshot.tasks.size())
                                       .arg(icvTag)
                                       .arg(affinityTag));
            m_statusBadge->setToolTip(m_snapshot.statusMessage);
        }
    }
    const bool hasRegions = !m_snapshot.regions.isEmpty();
    const bool hasStragglers = m_concurrencyReport.hasStragglers();
    if (m_jumpStragglerBtn) {
        m_jumpStragglerBtn->setEnabled(hasStragglers);
        if (hasStragglers) {
            const auto& primary = m_concurrencyReport.stragglers.first();
            m_jumpStragglerBtn->setToolTip(
                tr("Jump to straggler OMP #%1 (GDB #%2) blocking %3 peer(s) at %4")
                    .arg(primary.ompThreadNum)
                    .arg(primary.debuggerThreadId)
                    .arg(primary.waitingPeerCount)
                    .arg(primary.barrierKindLabel));
        } else {
            m_jumpStragglerBtn->setToolTip(
                tr("Disabled: no active OpenMP barrier straggler detected"));
        }
    }
    if (m_deadlockBanner && m_deadlockBannerLabel) {
        const bool hasDeadlocks = m_concurrencyReport.hasDeadlocks();
        m_deadlockBanner->setVisible(hasDeadlocks);
        if (hasDeadlocks) {
            QStringList lines;
            for (const auto& dl : std::as_const(m_concurrencyReport.deadlocks)) {
                lines.append(dl.summary);
            }
            m_deadlockBannerLabel->setText(lines.join(QStringLiteral(" | ")));
            if (m_deadlockJumpBtn) {
                m_deadlockJumpBtn->setEnabled(m_concurrencyReport.deadlocks.first().primaryThreadId > 0);
            }
        } else {
            m_deadlockBannerLabel->clear();
        }
    }
    if (m_focusThreadBtn) {
        m_focusThreadBtn->setEnabled(hasRegions);
        m_focusThreadBtn->setToolTip(
            hasRegions ? tr("Switch debugger context to the selected OpenMP thread")
                       : tr("Disabled: no active OpenMP parallel region or team detected"));
    }
    if (m_syncTeamBtn) {
        m_syncTeamBtn->setEnabled(hasRegions);
        m_syncTeamBtn->setToolTip(
            hasRegions ? tr("Align OpenMP team threads (unlock scheduler-locking and focus team master)")
                       : tr("Disabled: no active OpenMP parallel region or team detected"));
    }

    if (m_regionTree) {
        const QSignalBlocker sb(m_regionTree);
        m_regionTree->clear();
        for (const auto& reg : std::as_const(m_snapshot.regions)) {
            auto* regItem = new QTreeWidgetItem(m_regionTree);
            regItem->setText(0, QStringLiteral("Parallel Region #%1: %2").arg(reg.regionId).arg(reg.name));
            regItem->setText(1, QStringLiteral("%1 team(s)").arg(reg.teams.size()));
            regItem->setText(2, QStringLiteral("REGION"));
            regItem->setText(3, reg.location);
            regItem->setData(0, kItemKindRole, KindRegion);
            QFont rf = regItem->font(0);
            rf.setBold(true);
            regItem->setFont(0, rf);

            for (const auto& team : reg.teams) {
                populateTeamTreeItem(regItem, team, normalFg, activeFg, warnFg, alertFg);
            }
        }
        m_regionTree->expandAll();
    }
}

void OpenMpInspectorWidget::displaySnapshot(const gridlock::core::hpc::OmpdSnapshot& snapshot) {
    const gridlock::core::hpc::OmpdSnapshot snapCopy = snapshot;
    m_snapshot = snapCopy;
    if (!m_hasManualAffinityOverride && (m_targetPid <= 0 || m_snapshot.regions.isEmpty())) {
        ++m_affinityProbeGeneration;
        m_affinityReport = {};
    }
    const auto newlyDetected = runConcurrencyAnalysis();
    refreshRegionAndStatusUi();
    if (m_taskWidget) {
        m_taskWidget->setTasks(m_snapshot.tasks);
    }
    populateIcvTable();
    scheduleAsyncAffinityProbe();
    emitNewDeadlockFindings(newlyDetected);
}

void OpenMpInspectorWidget::selectThreadInRegionTree(int debuggerThreadId) {
    if (!m_regionTree || debuggerThreadId <= 0) return;
    std::function<QTreeWidgetItem*(QTreeWidgetItem*)> findByTid = [&](QTreeWidgetItem* item) -> QTreeWidgetItem* {
        if (!item) return nullptr;
        if (item->data(0, kItemKindRole).toInt() == KindThread &&
            item->data(0, kThreadIdRole).toInt() == debuggerThreadId) {
            return item;
        }
        for (int i = 0; i < item->childCount(); ++i) {
            if (QTreeWidgetItem* found = findByTid(item->child(i))) return found;
        }
        return nullptr;
    };
    for (int i = 0; i < m_regionTree->topLevelItemCount(); ++i) {
        if (QTreeWidgetItem* found = findByTid(m_regionTree->topLevelItem(i))) {
            m_regionTree->setCurrentItem(found);
            m_regionTree->scrollToItem(found);
            return;
        }
    }
}

void OpenMpInspectorWidget::onJumpToStragglerClicked() {
    if (m_concurrencyReport.stragglers.isEmpty()) return;
    uint64_t preferredTeamId = 0;
    if (m_regionTree && m_regionTree->currentItem()) {
        preferredTeamId = m_regionTree->currentItem()->data(0, kTeamIdRole).toULongLong();
    }
    const gridlock::core::hpc::OmpBarrierStraggler* chosen = &m_concurrencyReport.stragglers.first();
    if (preferredTeamId != 0ULL) {
        for (const auto& s : std::as_const(m_concurrencyReport.stragglers)) {
            if (s.teamId == preferredTeamId) {
                chosen = &s;
                break;
            }
        }
    }
    const int targetTid = chosen->debuggerThreadId;
    const QString targetFile = chosen->sourceFile;
    const int targetLine = chosen->sourceLine;
    const quint64 targetAddr = static_cast<quint64>(chosen->pcAddress);
    selectThreadInRegionTree(targetTid);
    const QPointer<OpenMpInspectorWidget> self(this);
    emit jumpToStragglerRequested(targetTid, targetFile, targetLine, targetAddr);
    if (!self) return;
    emit focusThreadRequested(targetTid, targetFile, targetLine, targetAddr);
}

void OpenMpInspectorWidget::onJumpToDeadlockThreadClicked() {
    if (m_concurrencyReport.deadlocks.isEmpty()) return;
    const auto primary = m_concurrencyReport.deadlocks.first();
    if (primary.primaryThreadId <= 0) return;
    selectThreadInRegionTree(primary.primaryThreadId);
    emit focusThreadRequested(primary.primaryThreadId, primary.sourceFile, primary.sourceLine,
                              static_cast<quint64>(primary.pcAddress));
}

void OpenMpInspectorWidget::onFocusSelectedThreadClicked() {
    if (!m_regionTree) return;
    QTreeWidgetItem* cur = m_regionTree->currentItem();
    if (!cur) return;
    if (cur->data(0, kItemKindRole).toInt() != KindThread) {
        cur = findFirstThreadItem(cur);
    }
    if (!cur || cur->data(0, kItemKindRole).toInt() != KindThread) return;
    emit focusThreadRequested(cur->data(0, kThreadIdRole).toInt(),
                              cur->data(0, kFileRole).toString(),
                              cur->data(0, kLineRole).toInt(),
                              cur->data(0, kAddrRole).toULongLong());
}

void OpenMpInspectorWidget::onSyncTeamClicked() {
    if (m_snapshot.regions.isEmpty()) return;
    uint64_t targetTeamId = 0;
    if (m_regionTree && m_regionTree->currentItem()) {
        targetTeamId = m_regionTree->currentItem()->data(0, kTeamIdRole).toULongLong();
    }
    for (const auto& reg : std::as_const(m_snapshot.regions)) {
        for (const auto& team : reg.teams) {
            const gridlock::core::hpc::OmpTeamInfo* found =
                (targetTeamId != 0ULL) ? team.findTeamById(targetTeamId) : &team;
            if (!found) continue;
            QVector<int> tids;
            collectTeamThreadIds(*found, tids);
            emit syncTeamThreadsRequested(found->teamId, tids);
            return;
        }
    }
}

void OpenMpInspectorWidget::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const QFontMetrics uiFm(uiF);
    const QFontMetrics codeFm(codeF);
    const int ctrlH = (std::max)(22, uiFm.height() + 6);
    const int minSectionW = (std::max)(56, uiFm.horizontalAdvance(QStringLiteral("Scope")) + 20);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString codePt = QString::number(codeF.pointSizeF(), 'g', 4);
    if (m_headerBar) m_headerBar->setMinimumHeight(ctrlH + 4);
    if (m_icvHeaderBar) m_icvHeaderBar->setMinimumHeight(ctrlH + 2);
    if (m_jumpStragglerBtn) m_jumpStragglerBtn->setMinimumHeight(ctrlH);
    if (m_focusThreadBtn) m_focusThreadBtn->setMinimumHeight(ctrlH);
    if (m_syncTeamBtn) m_syncTeamBtn->setMinimumHeight(ctrlH);
    if (m_deadlockJumpBtn) m_deadlockJumpBtn->setMinimumHeight(ctrlH);
    if (m_icvScopeFilter) m_icvScopeFilter->setMinimumHeight(ctrlH);
    if (m_regionTree && m_regionTree->header()) {
        m_regionTree->header()->setMinimumSectionSize(minSectionW);
        m_regionTree->setColumnWidth(4, (std::max)(156, codeFm.horizontalAdvance(QStringLiteral("CPU 15 / NUMA 1 [OVERSUBSCRIBED x2]")) + 14));
    }
    if (m_taskWidget) {
        m_taskWidget->reloadStyle();
    }
    if (m_icvTable) {
        if (m_icvTable->verticalHeader()) {
            m_icvTable->verticalHeader()->setDefaultSectionSize(ctrlH);
        }
        if (m_icvTable->horizontalHeader()) {
            m_icvTable->horizontalHeader()->setMinimumSectionSize(minSectionW);
        }
        m_icvTable->setColumnWidth(0, (std::max)(74, codeFm.horizontalAdvance(QStringLiteral("Parallel")) + 24));
        m_icvTable->setColumnWidth(1, (std::max)(148, codeFm.horizontalAdvance(QStringLiteral("max-active-levels-var")) + 22));
        m_icvTable->setColumnWidth(2, (std::max)(92, codeFm.horizontalAdvance(QStringLiteral("{0:4},{4:4}")) + 22));
    }

    setStyleSheet(QStringLiteral(
        "#openMpHeaderBar, #openMpIcvHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %8; } "
        "#openMpTitleLabel, #openMpIcvTitleLabel { color: %3; font-family: %8; font-size: %10pt; font-weight: 700; background: transparent; } "
        "#openMpStatusBadge { color: %5; font-family: %8; font-size: %10pt; font-weight: 600; background: transparent; } "
        "#openMpDeadlockBanner { background-color: %14; border-bottom: 1px solid %15; font-family: %8; } "
        "#openMpDeadlockBannerLabel { color: %15; font-family: %8; font-size: %10pt; font-weight: 700; background: transparent; } "
        "QPushButton#openMpJumpStragglerBtn, QPushButton#openMpFocusThreadBtn, QPushButton#openMpSyncTeamBtn, "
        "QPushButton#openMpDeadlockJumpBtn, QComboBox#openMpIcvScopeFilter { background-color: %4; color: %3; "
        "border: 1px solid %2; border-radius: 3px; padding: 2px 8px; font-family: %8; font-size: %10pt; font-weight: 600; } "
        "QPushButton#openMpJumpStragglerBtn:hover, QPushButton#openMpFocusThreadBtn:hover, QPushButton#openMpSyncTeamBtn:hover, "
        "QPushButton#openMpDeadlockJumpBtn:hover, QComboBox#openMpIcvScopeFilter:hover { border-color: %5; } "
        "QPushButton#openMpJumpStragglerBtn:disabled, QPushButton#openMpFocusThreadBtn:disabled, QPushButton#openMpSyncTeamBtn:disabled, "
        "QPushButton#openMpDeadlockJumpBtn:disabled { background-color: %12; color: %13; border-color: %2; } "
        "QTreeWidget#openMpRegionTree, QTreeWidget#openMpTaskTree, QTableWidget#openMpIcvTable { background-color: %4; alternate-background-color: %6; "
        "color: %3; border: none; font-family: %9; font-size: %11pt; } "
        "QTreeWidget#openMpRegionTree::item:selected, QTreeWidget#openMpTaskTree::item:selected, QTableWidget#openMpIcvTable::item:selected { background-color: %5; color: %7; } "
        "QHeaderView::section { background-color: %1; color: %3; border: none; border-right: 1px solid %2; "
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
        .arg(pal.errorHex));
    refreshRegionAndStatusUi();
    populateIcvTable();
}

}  // namespace gridlock::ui
