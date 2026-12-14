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
#include <QSizePolicy>
#include <QTabBar>
#include <QTabWidget>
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

    auto* titleLbl = new QLabel(tr("RUNTIME:"), m_headerBar);
    titleLbl->setObjectName(QStringLiteral("openMpTitleLabel"));
    m_statusBadge = new QLabel(m_headerBar);
    m_statusBadge->setObjectName(QStringLiteral("openMpStatusBadge"));
    m_statusBadge->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_statusBadge->setMinimumWidth(0);

    m_jumpStragglerBtn = new QPushButton(tr("Jump to Straggler Thread"), m_headerBar);
    m_jumpStragglerBtn->setObjectName(QStringLiteral("openMpJumpStragglerBtn"));
    m_jumpStragglerBtn->setFocusPolicy(Qt::StrongFocus);
    m_jumpStragglerBtn->setToolTip(tr("Focus the active straggler thread holding up peers at an OpenMP barrier"));

    m_focusThreadBtn = new QPushButton(tr("Focus Thread"), m_headerBar);
    m_focusThreadBtn->setObjectName(QStringLiteral("openMpFocusThreadBtn"));
    m_focusThreadBtn->setFocusPolicy(Qt::StrongFocus);
    m_focusThreadBtn->setToolTip(tr("Switch debugger context to the selected OpenMP thread"));

    m_syncTeamBtn = new QPushButton(tr("Sync Team"), m_headerBar);
    m_syncTeamBtn->setObjectName(QStringLiteral("openMpSyncTeamBtn"));
    m_syncTeamBtn->setFocusPolicy(Qt::StrongFocus);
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
    m_deadlockBanner->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    auto* dlLay = new QHBoxLayout(m_deadlockBanner);
    dlLay->setContentsMargins(10, 5, 10, 5);
    dlLay->setSpacing(10);
    m_deadlockBannerLabel = new QLabel(m_deadlockBanner);
    m_deadlockBannerLabel->setObjectName(QStringLiteral("openMpDeadlockBannerLabel"));
    m_deadlockBannerLabel->setWordWrap(true);
    m_deadlockBannerLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_deadlockJumpBtn = new QPushButton(tr("Focus Deadlocked Thread"), m_deadlockBanner);
    m_deadlockJumpBtn->setObjectName(QStringLiteral("openMpDeadlockJumpBtn"));
    m_deadlockJumpBtn->setFocusPolicy(Qt::StrongFocus);
    m_deadlockJumpBtn->setToolTip(tr("Jump debugger context to the primary thread involved in the OpenMP deadlock"));
    dlLay->addWidget(m_deadlockBannerLabel, 1);
    dlLay->addWidget(m_deadlockJumpBtn, 0, Qt::AlignVCenter);
    m_deadlockBanner->setVisible(false);
    rootLayout->addWidget(m_deadlockBanner);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("openMpInspectorTabs"));
    m_tabs->setDocumentMode(true);
    if (m_tabs->tabBar()) {
        m_tabs->tabBar()->setUsesScrollButtons(true);
        m_tabs->tabBar()->setElideMode(Qt::ElideNone);
        m_tabs->tabBar()->setExpanding(false);
    }

    // Tab 1: Teams & Barriers
    m_regionTree = new QTreeWidget(m_tabs);
    m_regionTree->setObjectName(QStringLiteral("openMpRegionTree"));
    m_regionTree->setColumnCount(5);
    m_regionTree->setHeaderLabels({QStringLiteral("Parallel Region / Nested Team / Thread"),
                                   QStringLiteral("OMP TID / OS TID"),
                                   QStringLiteral("Barrier / Lock State"),
                                   QStringLiteral("Location"),
                                   QStringLiteral("CPU / NUMA")});
    m_regionTree->setFrameShape(QFrame::NoFrame);
    m_regionTree->setAlternatingRowColors(true);
    m_regionTree->setUniformRowHeights(true);
    m_regionTree->setSelectionBehavior(QAbstractItemView::SelectRows);
    QHeaderView* regHdr = m_regionTree->header();
    regHdr->setMinimumSectionSize(72);
    regHdr->setStretchLastSection(true);
    regHdr->setSectionResizeMode(0, QHeaderView::Interactive);
    regHdr->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    regHdr->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    regHdr->setSectionResizeMode(3, QHeaderView::Interactive);
    regHdr->setSectionResizeMode(4, QHeaderView::Interactive);
    m_regionTree->setColumnWidth(0, 210);
    m_regionTree->setColumnWidth(3, 145);

    // Tab 2: Tasks & DAG
    m_taskWidget = new OpenMpTaskWidget(m_tabs);
    m_taskWidget->setObjectName(QStringLiteral("openMpTaskWidget"));

    // Tab 3: ICV Scopes
    m_icvContainer = new QWidget(m_tabs);
    m_icvContainer->setObjectName(QStringLiteral("openMpIcvContainer"));
    auto* icvLay = new QVBoxLayout(m_icvContainer);
    icvLay->setContentsMargins(0, 0, 0, 0);
    icvLay->setSpacing(0);

    m_icvHeaderBar = new QWidget(m_icvContainer);
    m_icvHeaderBar->setObjectName(QStringLiteral("openMpIcvHeaderBar"));
    auto* icvHdrLay = new QHBoxLayout(m_icvHeaderBar);
    icvHdrLay->setContentsMargins(8, 3, 8, 3);
    icvHdrLay->setSpacing(8);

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
    icvHdr->setMinimumSectionSize(64);
    icvHdr->setStretchLastSection(true);
    icvHdr->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    icvHdr->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    icvHdr->setSectionResizeMode(2, QHeaderView::Interactive);
    icvHdr->setSectionResizeMode(3, QHeaderView::Stretch);
    m_icvTable->setColumnWidth(2, 128);
    icvLay->addWidget(m_icvTable, 1);

    // Tab 4: CPU & NUMA
    m_affinityContainer = new QWidget(m_tabs);
    m_affinityContainer->setObjectName(QStringLiteral("openMpAffinityContainer"));
    auto* affLay = new QVBoxLayout(m_affinityContainer);
    affLay->setContentsMargins(0, 0, 0, 0);
    affLay->setSpacing(0);

    m_affinityHeaderBar = new QWidget(m_affinityContainer);
    m_affinityHeaderBar->setObjectName(QStringLiteral("openMpAffinityHeaderBar"));
    auto* affHdrLay = new QHBoxLayout(m_affinityHeaderBar);
    affHdrLay->setContentsMargins(8, 3, 8, 3);
    affHdrLay->setSpacing(8);
    auto* affTitle = new QLabel(tr("CPU & NUMA PLACEMENT"), m_affinityHeaderBar);
    affTitle->setObjectName(QStringLiteral("openMpAffinityTitleLabel"));
    m_affinitySummaryLabel = new QLabel(tr("No single-host /proc affinity samples captured yet"), m_affinityHeaderBar);
    m_affinitySummaryLabel->setObjectName(QStringLiteral("openMpAffinitySummaryLabel"));
    m_affinitySummaryLabel->setWordWrap(true);
    affHdrLay->addWidget(affTitle);
    affHdrLay->addWidget(m_affinitySummaryLabel, 1);
    affLay->addWidget(m_affinityHeaderBar);

    m_affinityTable = new QTableWidget(0, 6, m_affinityContainer);
    m_affinityTable->setObjectName(QStringLiteral("openMpAffinityTable"));
    m_affinityTable->setHorizontalHeaderLabels({QStringLiteral("OMP TID"),
                                                QStringLiteral("OS TID"),
                                                QStringLiteral("CPU Core"),
                                                QStringLiteral("NUMA Node"),
                                                QStringLiteral("Affinity Mask"),
                                                QStringLiteral("Placement Status")});
    m_affinityTable->setFrameShape(QFrame::NoFrame);
    m_affinityTable->setAlternatingRowColors(true);
    m_affinityTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_affinityTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_affinityTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_affinityTable->verticalHeader()->setVisible(false);
    QHeaderView* affHdr = m_affinityTable->horizontalHeader();
    affHdr->setMinimumSectionSize(64);
    affHdr->setStretchLastSection(true);
    affHdr->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    affHdr->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    affHdr->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    affHdr->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    affHdr->setSectionResizeMode(4, QHeaderView::Interactive);
    affHdr->setSectionResizeMode(5, QHeaderView::Stretch);
    m_affinityTable->setColumnWidth(4, 148);
    affLay->addWidget(m_affinityTable, 1);

    m_tabs->addTab(m_regionTree, tr("Teams && Barriers"));
    m_tabs->addTab(m_taskWidget, tr("Tasks && DAG"));
    m_tabs->addTab(m_icvContainer, tr("ICV Scopes"));
    m_tabs->addTab(m_affinityContainer, tr("CPU && NUMA"));
    rootLayout->addWidget(m_tabs, 1);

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
            m_statusBadge->setToolTip(
                !m_snapshot.statusMessage.isEmpty()
                    ? m_snapshot.statusMessage
                    : (m_inspector.isLibraryProbed()
                           ? m_inspector.availabilitySummary()
                           : tr("OMPD probe deferred until OpenMP inspection runs")));
        } else {
            const QString depthTag = (maxDepth > 1) ? QStringLiteral(" · depth %1").arg(maxDepth) : QString();
            const QString icvTag = !m_snapshot.icvs.isEmpty()
                                       ? QStringLiteral(" · %1 ICV%2")
                                             .arg(m_snapshot.icvs.size())
                                             .arg(m_snapshot.icvs.size() == 1 ? QString() : QStringLiteral("s"))
                                       : QString();
            const QString stragglerTag = m_concurrencyReport.hasStragglers()
                                             ? QStringLiteral(" · %1 straggler%2")
                                                   .arg(m_concurrencyReport.stragglers.size())
                                                   .arg(m_concurrencyReport.stragglers.size() == 1 ? QString() : QStringLiteral("s"))
                                             : QString();
            QString affinityTag;
            if (m_affinityReport.oversubscribedThreadCount > 0) {
                affinityTag = QStringLiteral(" · %1 oversub").arg(m_affinityReport.oversubscribedThreadCount);
            } else if (m_affinityReport.unboundOrMigratedCount > 0) {
                affinityTag = QStringLiteral(" · %1 unbound").arg(m_affinityReport.unboundOrMigratedCount);
            }
            const QString summary = QStringLiteral("%1 · %2 thread(s)%3 · %4 barrier%5 · %6 task%7%8%9")
                                        .arg(modeTag)
                                        .arg(threadTotal)
                                        .arg(depthTag)
                                        .arg(barrierWaiters)
                                        .arg(stragglerTag)
                                        .arg(m_snapshot.tasks.size())
                                        .arg(m_snapshot.tasks.size() == 1 ? QString() : QStringLiteral("s"))
                                        .arg(icvTag)
                                        .arg(affinityTag);
            m_statusBadge->setText(summary);
            m_statusBadge->setToolTip(m_snapshot.statusMessage.isEmpty() ? summary : m_snapshot.statusMessage);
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
    populateAffinityTable();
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

void OpenMpInspectorWidget::setHybridMpiContext(
    int mpiRank, gridlock::core::analyzers::MpiThreadLevel providedLevel) {
    m_hybridMpiRank = mpiRank;
    m_hybridThreadLevel = providedLevel;
    if (m_statusBadge && m_hybridMpiRank >= 0) {
        const QString prefix = QStringLiteral("Rank %1 (%2) · ")
                                   .arg(m_hybridMpiRank)
                                   .arg(gridlock::core::analyzers::HybridMpiOmpAnalyzer::threadLevelLabel(
                                       m_hybridThreadLevel));
        if (!m_statusBadge->text().startsWith(prefix)) {
            m_statusBadge->setText(prefix + m_statusBadge->text());
        }
    }
}

void OpenMpInspectorWidget::setHybridViolations(
    const QVector<gridlock::core::analyzers::HybridViolation>& violations) {
    m_hybridViolations = violations;
    if (!m_deadlockBanner || !m_deadlockBannerLabel) return;
    if (!m_hybridViolations.isEmpty() && !m_concurrencyReport.hasDeadlocks()) {
        QStringList msgs;
        for (const auto& v : m_hybridViolations) msgs.append(v.summary);
        m_deadlockBannerLabel->setText(msgs.join(QStringLiteral(" | ")));
        m_deadlockBanner->setVisible(true);
    }
}

}  // namespace gridlock::ui
