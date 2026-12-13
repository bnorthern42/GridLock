/**
 * @file OpenMpInspectorWidget.cpp
 * @brief Implementation of the OpenMP Logical Region, Team, Task, and Barrier Inspector panel.
 */

#include "OpenMpInspectorWidget.hpp"

#include "../../core/managers/ThemeManager.hpp"

#include <QBrush>
#include <QColor>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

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
    KindThread = 3,
    KindTask = 4,
    KindTaskFrame = 5
};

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

    m_focusThreadBtn = new QPushButton(tr("Focus Team Thread"), m_headerBar);
    m_focusThreadBtn->setObjectName(QStringLiteral("openMpFocusThreadBtn"));
    m_focusThreadBtn->setToolTip(tr("Switch debugger context to the selected OpenMP thread"));

    m_syncTeamBtn = new QPushButton(tr("Sync Team Threads"), m_headerBar);
    m_syncTeamBtn->setObjectName(QStringLiteral("openMpSyncTeamBtn"));
    m_syncTeamBtn->setToolTip(tr("Align OpenMP team threads (unlock scheduler-locking and focus team master)"));

    hdrLay->addWidget(titleLbl);
    hdrLay->addWidget(m_statusBadge, 1);
    hdrLay->addWidget(m_focusThreadBtn);
    hdrLay->addWidget(m_syncTeamBtn);
    rootLayout->addWidget(m_headerBar);

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setObjectName(QStringLiteral("openMpInspectorSplitter"));
    m_splitter->setChildrenCollapsible(false);

    m_regionTree = new QTreeWidget(m_splitter);
    m_regionTree->setObjectName(QStringLiteral("openMpRegionTree"));
    m_regionTree->setColumnCount(4);
    m_regionTree->setHeaderLabels({QStringLiteral("Parallel Region / Team / Thread"),
                                   QStringLiteral("OMP TID / OS TID"),
                                   QStringLiteral("Barrier / State"),
                                   QStringLiteral("Location")});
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
    m_regionTree->setColumnWidth(1, 130);
    m_regionTree->setColumnWidth(2, 130);
    m_regionTree->setColumnWidth(3, 140);

    m_taskTree = new QTreeWidget(m_splitter);
    m_taskTree->setObjectName(QStringLiteral("openMpTaskTree"));
    m_taskTree->setColumnCount(3);
    m_taskTree->setHeaderLabels({QStringLiteral("OpenMP Task / Originating Creation Backtrace"),
                                 QStringLiteral("State / Thread"),
                                 QStringLiteral("Location")});
    m_taskTree->setFrameShape(QFrame::NoFrame);
    m_taskTree->setAlternatingRowColors(true);
    m_taskTree->setUniformRowHeights(true);
    m_taskTree->setSelectionBehavior(QAbstractItemView::SelectRows);
    QHeaderView* taskHdr = m_taskTree->header();
    taskHdr->setMinimumSectionSize(56);
    taskHdr->setStretchLastSection(true);
    taskHdr->setSectionResizeMode(0, QHeaderView::Stretch);
    taskHdr->setSectionResizeMode(1, QHeaderView::Interactive);
    taskHdr->setSectionResizeMode(2, QHeaderView::Interactive);
    m_taskTree->setColumnWidth(1, 120);
    m_taskTree->setColumnWidth(2, 130);

    m_splitter->addWidget(m_regionTree);
    m_splitter->addWidget(m_taskTree);
    m_splitter->setStretchFactor(0, 60);
    m_splitter->setStretchFactor(1, 40);
    rootLayout->addWidget(m_splitter, 1);

    connect(m_focusThreadBtn, &QPushButton::clicked, this, &OpenMpInspectorWidget::onFocusSelectedThreadClicked);
    connect(m_syncTeamBtn, &QPushButton::clicked, this, &OpenMpInspectorWidget::onSyncTeamClicked);
    connect(m_regionTree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
        if (!item || item->data(0, kItemKindRole).toInt() != KindThread) return;
        emit focusThreadRequested(item->data(0, kThreadIdRole).toInt(),
                                  item->data(0, kFileRole).toString(),
                                  item->data(0, kLineRole).toInt(),
                                  item->data(0, kAddrRole).toULongLong());
    });
    connect(m_taskTree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
        if (!item || item->data(0, kItemKindRole).toInt() != KindTaskFrame) return;
        emit taskCreationFrameActivated(item->data(0, kFileRole).toString(),
                                        item->data(0, kLineRole).toInt(),
                                        item->data(0, kAddrRole).toULongLong());
    });
}

void OpenMpInspectorWidget::updateFromDebuggerThreads(
    const QVector<ThreadEntry>& threads,
    const QHash<int, QVector<StackFrameEntry>>& perThreadStacks,
    bool targetHasOpenMpRuntime,
    const QStringList& loadedLibraries) {
    displaySnapshot(
        m_inspector.inspectFromDebuggerThreads(threads, perThreadStacks, targetHasOpenMpRuntime, loadedLibraries));
}

void OpenMpInspectorWidget::clearInspector() {
    gridlock::core::hpc::OmpdSnapshot empty;
    empty.hasOpenmpRuntime = false;
    empty.ompdLibraryLoaded = m_inspector.isOmpdLibraryAvailable();
    empty.ompdApiVersion = m_inspector.ompdApiVersion();
    empty.backendMode = empty.ompdLibraryLoaded ? QStringLiteral("libompd") : QStringLiteral("gdb-fallback");
    empty.libraryPath = m_inspector.loadedLibraryPath();
    empty.statusMessage = tr("OpenMP Inspector: No OpenMP runtime detected in target");
    displaySnapshot(empty);
}

void OpenMpInspectorWidget::displaySnapshot(const gridlock::core::hpc::OmpdSnapshot& snapshot) {
    m_snapshot = snapshot;
    const auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QColor normalFg(pal.textHex);
    const QColor activeFg(pal.isDark ? QStringLiteral("#4ec9b0") : QStringLiteral("#1a7f37"));
    const QColor warnFg(pal.isDark ? QStringLiteral("#f59e0b") : QStringLiteral("#b45309"));
    const QColor alertFg(pal.isDark ? QStringLiteral("#f44747") : QStringLiteral("#b91c1c"));

    const bool hasActiveOpenMp = snapshot.hasOpenmpRuntime || !snapshot.regions.isEmpty() || !snapshot.tasks.isEmpty();
    const int threadTotal = snapshot.totalOmpThreads();
    const int barrierWaiters = snapshot.totalBarrierWaiters();
    const QString modeTag = snapshot.ompdLibraryLoaded ? QStringLiteral("OMPD: libompd")
                                                       : QStringLiteral("OMPD: GDB Fallback");
    if (m_statusBadge) {
        if (!hasActiveOpenMp) {
            m_statusBadge->setText(tr("OpenMP Inspector: No OpenMP runtime detected in target"));
            m_statusBadge->setToolTip(snapshot.statusMessage.isEmpty() ? m_inspector.availabilitySummary()
                                                                       : snapshot.statusMessage);
        } else {
            m_statusBadge->setText(QStringLiteral("%1 | %2 thread(s) | %3 at barrier | %4 task(s)")
                                       .arg(modeTag)
                                       .arg(threadTotal)
                                       .arg(barrierWaiters)
                                       .arg(snapshot.tasks.size()));
            m_statusBadge->setToolTip(snapshot.statusMessage);
        }
    }
    const bool hasRegions = !snapshot.regions.isEmpty();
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
        for (const auto& reg : snapshot.regions) {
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
                auto* teamItem = new QTreeWidgetItem(regItem);
                const int waitCnt = team.barrierWaitingCount();
                teamItem->setText(0, QStringLiteral("Team #%1 (Level %2)").arg(team.teamId).arg(team.parallelLevel));
                teamItem->setText(1, QStringLiteral("%1 threads").arg(team.threads.size()));
                teamItem->setText(2, waitCnt > 0 ? QStringLiteral("%1 AT BARRIER").arg(waitCnt) : QStringLiteral("RUNNING/STOPPED"));
                teamItem->setText(3, team.sourceLocation);
                teamItem->setData(0, kItemKindRole, KindTeam);
                teamItem->setData(0, kTeamIdRole, static_cast<qulonglong>(team.teamId));
                teamItem->setForeground(2, waitCnt > 0 ? warnFg : activeFg);

                for (const auto& th : team.threads) {
                    auto* thItem = new QTreeWidgetItem(teamItem);
                    const QString roleTag = th.isMaster ? QStringLiteral(" [master]") : QString();
                    thItem->setText(0, QStringLiteral("OMP Thread #%1%2 - %3")
                                           .arg(th.ompThreadNum)
                                           .arg(roleTag, th.activeFunction.isEmpty() ? QStringLiteral("??") : th.activeFunction));
                    thItem->setText(1, QStringLiteral("OMP %1 / TID %2 (GDB #%3)")
                                           .arg(th.ompThreadNum)
                                           .arg(th.osTid)
                                           .arg(th.debuggerThreadId));
                    const QString badge = gridlock::core::hpc::OmpdInspector::barrierBadgeText(th.barrierState);
                    thItem->setText(2, th.barrierLabel.isEmpty() ? badge : QStringLiteral("%1: %2").arg(badge, th.barrierLabel));
                    const QString base = th.sourceFile.isEmpty() ? QString() : QFileInfo(th.sourceFile).fileName();
                    thItem->setText(3, (!base.isEmpty() && th.sourceLine > 0)
                                           ? QStringLiteral("%1:%2").arg(base, QString::number(th.sourceLine))
                                           : base);
                    thItem->setData(0, kItemKindRole, KindThread);
                    thItem->setData(0, kThreadIdRole, th.debuggerThreadId);
                    thItem->setData(0, kFileRole, th.sourceFile);
                    thItem->setData(0, kLineRole, th.sourceLine);
                    thItem->setData(0, kAddrRole, static_cast<qulonglong>(th.pcAddress));
                    thItem->setData(0, kTeamIdRole, static_cast<qulonglong>(team.teamId));
                    const QColor stateColor =
                        (th.barrierState == gridlock::core::hpc::OmpBarrierState::ExplicitBarrier ||
                         th.barrierState == gridlock::core::hpc::OmpBarrierState::ReductionWait)
                            ? alertFg
                            : (th.barrierState != gridlock::core::hpc::OmpBarrierState::None ? warnFg : activeFg);
                    thItem->setForeground(2, stateColor);
                    thItem->setForeground(0, normalFg);
                }
            }
        }
        m_regionTree->expandAll();
    }

    if (m_taskTree) {
        const QSignalBlocker sb(m_taskTree);
        m_taskTree->clear();
        for (const auto& task : snapshot.tasks) {
            auto* tkItem = new QTreeWidgetItem(m_taskTree);
            const QString parentNote = (task.parentTaskId > 0)
                                           ? QStringLiteral(" (parent #%1)").arg(task.parentTaskId)
                                           : QString();
            tkItem->setText(0, QStringLiteral("Task #%1%2: %3").arg(task.taskId).arg(parentNote, task.label));
            tkItem->setText(1, QStringLiteral("%1 (OMP #%2)").arg(task.state).arg(task.ompThreadNum));
            tkItem->setText(2, QStringLiteral("%1 creator frame(s)").arg(task.creationBacktrace.size()));
            tkItem->setData(0, kItemKindRole, KindTask);
            tkItem->setForeground(1, task.state.contains(QStringLiteral("suspend"), Qt::CaseInsensitive) ? warnFg : activeFg);

            for (int fi = 0; fi < task.creationBacktrace.size(); ++fi) {
                const auto& fr = task.creationBacktrace.at(fi);
                auto* frItem = new QTreeWidgetItem(tkItem);
                const QString base = fr.file.isEmpty() ? QString() : QFileInfo(fr.file).fileName();
                frItem->setText(0, QStringLiteral("#%1 %2").arg(fi).arg(fr.function));
                frItem->setText(1, QStringLiteral("created at"));
                frItem->setText(2, (!base.isEmpty() && fr.line > 0) ? QStringLiteral("%1:%2").arg(base).arg(fr.line) : base);
                frItem->setData(0, kItemKindRole, KindTaskFrame);
                frItem->setData(0, kFileRole, fr.file);
                frItem->setData(0, kLineRole, fr.line);
                frItem->setData(0, kAddrRole, static_cast<qulonglong>(fr.address));
            }
        }
        m_taskTree->expandAll();
    }
}

void OpenMpInspectorWidget::onFocusSelectedThreadClicked() {
    if (!m_regionTree) return;
    QTreeWidgetItem* cur = m_regionTree->currentItem();
    if (!cur) return;
    if (cur->data(0, kItemKindRole).toInt() == KindTeam && cur->childCount() > 0) {
        cur = cur->child(0);
    }
    if (cur->data(0, kItemKindRole).toInt() != KindThread) return;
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
    for (const auto& reg : m_snapshot.regions) {
        for (const auto& team : reg.teams) {
            if (targetTeamId != 0 && team.teamId != targetTeamId) continue;
            QVector<int> tids;
            tids.reserve(team.threads.size());
            for (const auto& th : team.threads) tids.append(th.debuggerThreadId);
            emit syncTeamThreadsRequested(team.teamId, tids);
            return;
        }
    }
}

void OpenMpInspectorWidget::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString codePt = QString::number(codeF.pointSizeF(), 'g', 4);
    if (m_headerBar) m_headerBar->setMinimumHeight(ctrlH + 4);
    if (m_focusThreadBtn) m_focusThreadBtn->setMinimumHeight(ctrlH);
    if (m_syncTeamBtn) m_syncTeamBtn->setMinimumHeight(ctrlH);

    setStyleSheet(QStringLiteral(
        "#openMpHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %8; } "
        "#openMpTitleLabel { color: %3; font-family: %8; font-size: %10pt; font-weight: 700; background: transparent; } "
        "#openMpStatusBadge { color: %5; font-family: %8; font-size: %10pt; font-weight: 600; background: transparent; } "
        "QPushButton#openMpFocusThreadBtn, QPushButton#openMpSyncTeamBtn { background-color: %4; color: %3; "
        "border: 1px solid %2; border-radius: 3px; padding: 2px 8px; font-family: %8; font-size: %10pt; font-weight: 600; } "
        "QPushButton#openMpFocusThreadBtn:hover, QPushButton#openMpSyncTeamBtn:hover { border-color: %5; } "
        "QPushButton#openMpFocusThreadBtn:disabled, QPushButton#openMpSyncTeamBtn:disabled { background-color: %12; color: %13; border-color: %2; } "
        "QTreeWidget#openMpRegionTree, QTreeWidget#openMpTaskTree { background-color: %4; alternate-background-color: %6; "
        "color: %3; border: none; font-family: %9; font-size: %11pt; } "
        "QTreeWidget#openMpRegionTree::item:selected, QTreeWidget#openMpTaskTree::item:selected { background-color: %5; color: %7; } "
        "QHeaderView::section { background-color: %1; color: %3; border: none; border-right: 1px solid %2; "
        "border-bottom: 1px solid %2; padding: 3px 6px; font-family: %8; font-size: %10pt; font-weight: 600; }")
        .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex, pal.altRowHex, pal.accentTextHex,
             uiStack, codeStack, uiPt, codePt, pal.disabledBgHex, pal.disabledTextHex));
    displaySnapshot(m_snapshot);
}

}  // namespace gridlock::ui
