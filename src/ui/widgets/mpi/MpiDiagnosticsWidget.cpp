/**
 * @file MpiDiagnosticsWidget.cpp
 * @brief MPI cluster diagnostic container widget implementation.
 */

#include "MpiDiagnosticsWidget.hpp"
#include "../../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/mpi/MpiDeterministicReplay.hpp"
#include "CollectiveAlignmentWidget.hpp"
#include "MpiMessageQueueWidget.hpp"
#include "MpiNetworkLogWidget.hpp"
#include "MpiRmaAuditWidget.hpp"
#include "../OpenMpInspectorWidget.hpp"
#include <QAbstractItemView>
#include <QButtonGroup>
#include <QColor>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QTabBar>
#include <QVBoxLayout>
#include <algorithm>

namespace gridlock::ui {

MpiDiagnosticsWidget::MpiDiagnosticsWidget(QWidget* parent)
    : QWidget(parent)
{
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Compact two-row header: mode selector tabs on row 1, cycle status badge + filter input on row 2.
    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("mpiDiagnosticsHeaderBar"));
    m_headerBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    QWidget* headerBar = m_headerBar;
    auto* headerLayout = new QVBoxLayout(headerBar);
    headerLayout->setContentsMargins(6, 3, 6, 3);
    headerLayout->setSpacing(3);

    auto* modeRowWidget = new QWidget(headerBar);
    modeRowWidget->setObjectName(QStringLiteral("mpiDiagnosticsModeRow"));
    auto* modeRow = new QHBoxLayout(modeRowWidget);
    modeRow->setContentsMargins(0, 0, 0, 0);
    modeRow->setSpacing(4);

    auto makeModeBtn = [&](const QString& text, const QString& objName, const QString& tip, bool checked) {
        auto* btn = new QPushButton(text, modeRowWidget);
        btn->setObjectName(objName);
        btn->setToolTip(tip);
        btn->setFocusPolicy(Qt::StrongFocus);
        btn->setCheckable(true);
        btn->setChecked(checked);
        modeRow->addWidget(btn);
        return btn;
    };
    m_analyzerModeBtn = makeModeBtn(tr("Deadlock"), QStringLiteral("mpiModeAnalyzerBtn"),
                                    tr("Inspect MPI rank wait states and circular deadlock cycles"), true);
    m_networkLogModeBtn = makeModeBtn(tr("Network Log"), QStringLiteral("mpiModeNetworkLogBtn"),
                                      tr("Inspect live MPI point-to-point and collective message logs"), false);
    m_openMpModeBtn = makeModeBtn(tr("OpenMP"), QStringLiteral("mpiModeOpenMpBtn"),
                                  tr("Inspect OpenMP parallel regions, teams, barriers, and tasks"), false);
    m_collectiveModeBtn = makeModeBtn(tr("Collectives"), QStringLiteral("mpiModeCollectiveBtn"),
                                      tr("Inspect MPI collective alignment across active ranks"), false);
    m_messageQueuesModeBtn = makeModeBtn(tr("Message Queues"), QStringLiteral("mpiModeMessageQueuesBtn"),
                                         tr("Inspect posted receives, pending sends, and unexpected MPI messages"), false);
    m_rmaModeBtn = makeModeBtn(tr("RMA & Requests"), QStringLiteral("mpiModeRmaBtn"),
                               tr("Inspect MPI-3/4 RMA windows, epochs, persistent and partitioned request audits"), false);
    modeRow->addStretch(1);

    auto* modeGroup = new QButtonGroup(this);
    modeGroup->setExclusive(true);
    modeGroup->addButton(m_analyzerModeBtn, 0);
    modeGroup->addButton(m_networkLogModeBtn, 1);
    modeGroup->addButton(m_openMpModeBtn, 2);
    modeGroup->addButton(m_collectiveModeBtn, 3);
    modeGroup->addButton(m_messageQueuesModeBtn, 4);
    modeGroup->addButton(m_rmaModeBtn, 5);

    auto* statusRowWidget = new QWidget(headerBar);
    statusRowWidget->setObjectName(QStringLiteral("mpiDiagnosticsStatusRow"));
    auto* statusRow = new QHBoxLayout(statusRowWidget);
    statusRow->setContentsMargins(0, 0, 0, 0);
    statusRow->setSpacing(6);

    m_statusBadge = new QLabel(tr("STATUS: NO CYCLE"), statusRowWidget);
    m_statusBadge->setObjectName(QStringLiteral("mpiDeadlockStatusBadge"));
    statusRow->addWidget(m_statusBadge);
    statusRow->addStretch(1);

    m_replayModeCombo = new QComboBox(statusRowWidget);
    m_replayModeCombo->setObjectName(QStringLiteral("mpiReplayModeCombo"));
    m_replayModeCombo->setFocusPolicy(Qt::StrongFocus);
    m_replayModeCombo->addItem(tr("Replay: Off"), static_cast<int>(gridlock::core::mpi::MpiReplayMode::Off));
    m_replayModeCombo->addItem(tr("Replay: Record"), static_cast<int>(gridlock::core::mpi::MpiReplayMode::Record));
    m_replayModeCombo->addItem(tr("Replay: Enforce"), static_cast<int>(gridlock::core::mpi::MpiReplayMode::Replay));
    m_replayModeCombo->setToolTip(
        tr("Record or deterministically replay MPI_ANY_SOURCE / MPI_ANY_TAG / MPI_Test / MPI_Waitany / MPI_Waitsome "
           "outcomes via local .gridlock/mpi_replay_rank_<r>.bin traces"));
    statusRow->addWidget(m_replayModeCombo);
    connect(m_replayModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        emit replayModeChanged(replayMode());
    });

    m_filterEdit = new QLineEdit(statusRowWidget);
    m_filterEdit->setObjectName(QStringLiteral("mpiDiagnosticsFilterEdit"));
    m_filterEdit->setPlaceholderText(tr("Filter rank, primitive, or communicator..."));
    m_filterEdit->setClearButtonEnabled(true);
    m_filterEdit->setMaximumWidth(280);
    statusRow->addWidget(m_filterEdit, 1);

    headerLayout->addWidget(modeRowWidget);
    headerLayout->addWidget(statusRowWidget);

    // Initialize borderless page container and hide its inner QTabBar to prevent double-stacked tab bars.
    m_tabWidget = new QTabWidget(this);
    m_tabWidget->setDocumentMode(true);
    m_tabWidget->setContentsMargins(0, 0, 0, 0);

    // Deadlock Analyzer container hosting the structured 6-column rank wait-state table and cycle alert list.
    QWidget* analyzerPage = new QWidget(m_tabWidget);
    analyzerPage->setContentsMargins(0, 0, 0, 0);
    QVBoxLayout* analyzerLayout = new QVBoxLayout(analyzerPage);
    analyzerLayout->setContentsMargins(0, 0, 0, 0);
    analyzerLayout->setSpacing(0);

    // Configure 6-column rank wait-state table with borderless frame and alternating row colors.
    m_rankWaitTable = new QTableWidget(0, 6, analyzerPage);
    m_rankWaitTable->setObjectName(QStringLiteral("mpiRankWaitTable"));
    m_rankWaitTable->setFrameShape(QFrame::NoFrame);
    m_rankWaitTable->setAlternatingRowColors(true);
    m_rankWaitTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_rankWaitTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_rankWaitTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_rankWaitTable->setMinimumHeight(64);
    m_rankWaitTable->verticalHeader()->setVisible(false);
    m_rankWaitTable->verticalHeader()->setDefaultSectionSize(22);
    m_rankWaitTable->setHorizontalHeaderLabels({
        QStringLiteral("RANK"),
        QStringLiteral("STATE"),
        QStringLiteral("MPI PRIMITIVE"),
        QStringLiteral("PEER / TARGET"),
        QStringLiteral("COMMUNICATOR"),
        QStringLiteral("PC / LOCATION")
    });
    // Allow user-resizable columns without clipping live Rank/PID labels, stretching the trailing Location column.
    m_rankWaitTable->horizontalHeader()->setVisible(true);
    m_rankWaitTable->horizontalHeader()->setMinimumSectionSize(48);
    m_rankWaitTable->horizontalHeader()->setDefaultSectionSize(110);
    m_rankWaitTable->horizontalHeader()->setSectionsMovable(false);
    m_rankWaitTable->horizontalHeader()->setStretchLastSection(true);
    for (int col = 0; col < 6; ++col) {
        m_rankWaitTable->horizontalHeader()->setSectionResizeMode(col, QHeaderView::Interactive);
    }
    m_rankWaitTable->setColumnWidth(0, 210);
    m_rankWaitTable->setColumnWidth(1, 90);
    m_rankWaitTable->setColumnWidth(2, 130);
    m_rankWaitTable->setColumnWidth(3, 110);
    m_rankWaitTable->setColumnWidth(4, 130);

    // Compact bottom list widget displaying detected wait-for cycle summaries.
    m_deadlockList = new QListWidget(analyzerPage);
    m_deadlockList->setObjectName(QStringLiteral("mpiDeadlockList"));
    m_deadlockList->setFrameShape(QFrame::NoFrame);
    m_deadlockList->setMaximumHeight(56);

    analyzerLayout->addWidget(m_rankWaitTable, 1);
    analyzerLayout->addWidget(m_deadlockList);

    m_networkLogWidget = new MpiNetworkLogWidget("Network Log", this);
    m_openMpPlaceholder = new QWidget(this);
    m_openMpPlaceholder->setObjectName(QStringLiteral("LazyOpenMpSubViewPlaceholder"));
    m_collectiveAlignmentWidget = new CollectiveAlignmentWidget(this);
    m_messageQueueWidget = new MpiMessageQueueWidget(this);
    m_rmaAuditWidget = new MpiRmaAuditWidget(this);

    m_tabWidget->addTab(analyzerPage, "Deadlock Analyzer");
    m_tabWidget->addTab(m_networkLogWidget, "Network Log");
    m_tabWidget->addTab(m_openMpPlaceholder, QStringLiteral("OpenMP Inspector"));
    m_tabWidget->addTab(m_collectiveAlignmentWidget, QStringLiteral("Collective Alignment"));
    m_tabWidget->addTab(m_messageQueueWidget, QStringLiteral("MPI Message Queues"));
    m_tabWidget->addTab(m_rmaAuditWidget, QStringLiteral("RMA & Requests"));
    if (m_tabWidget->tabBar()) m_tabWidget->tabBar()->hide();
    layout->addWidget(headerBar);
    layout->addWidget(m_tabWidget, 1);

    connect(m_analyzerModeBtn, &QPushButton::clicked, this, [this]() { setActiveSubView(DiagnosticsSubView::DeadlockAnalyzer); });
    connect(m_networkLogModeBtn, &QPushButton::clicked, this, [this]() { setActiveSubView(DiagnosticsSubView::NetworkLog); });
    connect(m_openMpModeBtn, &QPushButton::clicked, this, [this]() { setActiveSubView(DiagnosticsSubView::OpenMpInspector); });
    connect(m_collectiveModeBtn, &QPushButton::clicked, this, [this]() { setActiveSubView(DiagnosticsSubView::CollectiveAlignment); });
    connect(m_messageQueuesModeBtn, &QPushButton::clicked, this, [this]() { setActiveSubView(DiagnosticsSubView::MessageQueues); });
    connect(m_rmaModeBtn, &QPushButton::clicked, this, [this]() { setActiveSubView(DiagnosticsSubView::RmaAndRequests); });
    connect(m_rmaAuditWidget, &MpiRmaAuditWidget::jumpToRankRequested, this, &MpiDiagnosticsWidget::jumpToFrameRequested);
    connect(m_tabWidget, &QTabWidget::currentChanged, this, [this](int idx) {
        const auto view = static_cast<DiagnosticsSubView>(idx);
        if (m_analyzerModeBtn) m_analyzerModeBtn->setChecked(view == DiagnosticsSubView::DeadlockAnalyzer);
        if (m_networkLogModeBtn) m_networkLogModeBtn->setChecked(view == DiagnosticsSubView::NetworkLog);
        if (m_openMpModeBtn) m_openMpModeBtn->setChecked(view == DiagnosticsSubView::OpenMpInspector);
        if (m_collectiveModeBtn) m_collectiveModeBtn->setChecked(view == DiagnosticsSubView::CollectiveAlignment);
        if (m_messageQueuesModeBtn) m_messageQueuesModeBtn->setChecked(view == DiagnosticsSubView::MessageQueues);
        if (m_rmaModeBtn) m_rmaModeBtn->setChecked(view == DiagnosticsSubView::RmaAndRequests);
        if (m_filterEdit) {
            const bool showFilter = (view == DiagnosticsSubView::DeadlockAnalyzer ||
                                     view == DiagnosticsSubView::MessageQueues ||
                                     view == DiagnosticsSubView::RmaAndRequests);
            m_filterEdit->setVisible(showFilter);
        }
    });

    // Connect item/cell activation (Enter or double-click) without duplicate single+double click signals.
    connect(m_deadlockList, &QListWidget::itemActivated,
            this, &MpiDiagnosticsWidget::onItemDoubleClicked);
    connect(m_rankWaitTable, &QTableWidget::cellActivated, this, [this](int row, int) {
        if (const QTableWidgetItem* item = m_rankWaitTable->item(row, 0)) {
            emit jumpToFrameRequested(item->data(Qt::UserRole).toInt());
        }
    });
    connect(m_filterEdit, &QLineEdit::textChanged, this, &MpiDiagnosticsWidget::filterRankTable);
    reloadStyle();
}

std::optional<MpiDiagnosticsWidget::RankTelemetryState> MpiDiagnosticsWidget::rankTelemetryStateFromString(QStringView text) noexcept {
    const QStringView norm = text.trimmed();
    if (norm.compare(u"IDLE", Qt::CaseInsensitive) == 0) return RankTelemetryState::Idle;
    if (norm.compare(u"RUNNING", Qt::CaseInsensitive) == 0) return RankTelemetryState::Running;
    if (norm.compare(u"FINALIZING", Qt::CaseInsensitive) == 0) return RankTelemetryState::Finalizing;
    if (norm.compare(u"PAUSED", Qt::CaseInsensitive) == 0 ||
        norm.compare(u"STOPPED", Qt::CaseInsensitive) == 0) {
        return RankTelemetryState::Paused;
    }
    if (norm.compare(u"STEPPED", Qt::CaseInsensitive) == 0) return RankTelemetryState::Stepped;
    if (norm.compare(u"EXITED", Qt::CaseInsensitive) == 0) return RankTelemetryState::Exited;
    if (norm.compare(u"DEADLOCKED", Qt::CaseInsensitive) == 0 ||
        norm.compare(u"DEADLOCK", Qt::CaseInsensitive) == 0) {
        return RankTelemetryState::Deadlocked;
    }
    if (norm.compare(u"COLL MISMATCH", Qt::CaseInsensitive) == 0) return RankTelemetryState::CollectiveMismatch;
    return std::nullopt;
}

QString MpiDiagnosticsWidget::toDisplayName(RankTelemetryState state) {
    switch (state) {
        case RankTelemetryState::Idle:               return QStringLiteral("IDLE");
        case RankTelemetryState::Running:            return QStringLiteral("RUNNING");
        case RankTelemetryState::Finalizing:         return QStringLiteral("FINALIZING");
        case RankTelemetryState::Paused:             return QStringLiteral("PAUSED");
        case RankTelemetryState::Stepped:            return QStringLiteral("STEPPED");
        case RankTelemetryState::Exited:             return QStringLiteral("EXITED");
        case RankTelemetryState::Deadlocked:         return QStringLiteral("DEADLOCKED");
        case RankTelemetryState::CollectiveMismatch: return QStringLiteral("COLL MISMATCH");
        case RankTelemetryState::Unknown:            return QStringLiteral("UNKNOWN");
    }
    return QStringLiteral("UNKNOWN");
}

OpenMpInspectorWidget* MpiDiagnosticsWidget::ensureOpenMpInspectorWidget() {
    if (m_openMpInspectorWidget) return m_openMpInspectorWidget;
    m_openMpInspectorWidget = new OpenMpInspectorWidget(this);
    m_openMpInspectorWidget->setObjectName(QStringLiteral("OpenMpInspectorWidget"));
    if (m_tabWidget && m_openMpPlaceholder) {
        const int idx = m_tabWidget->indexOf(m_openMpPlaceholder);
        if (idx >= 0) {
            const QSignalBlocker blocker(m_tabWidget);
            const int prevIdx = m_tabWidget->currentIndex();
            m_tabWidget->removeTab(idx);
            m_tabWidget->insertTab(idx, m_openMpInspectorWidget, QStringLiteral("OpenMP Inspector"));
            m_tabWidget->setCurrentIndex(prevIdx);
            m_openMpPlaceholder->deleteLater();
            m_openMpPlaceholder = nullptr;
        }
    }
    return m_openMpInspectorWidget;
}

void MpiDiagnosticsWidget::setActiveSubView(DiagnosticsSubView view) {
    if (!m_tabWidget) return;
    switch (view) {
        case DiagnosticsSubView::DeadlockAnalyzer:
            m_tabWidget->setCurrentIndex(0);
            break;
        case DiagnosticsSubView::NetworkLog:
            m_tabWidget->setCurrentIndex(1);
            break;
        case DiagnosticsSubView::OpenMpInspector:
            if (auto* omp = ensureOpenMpInspectorWidget()) m_tabWidget->setCurrentWidget(omp);
            else m_tabWidget->setCurrentIndex(2);
            break;
        case DiagnosticsSubView::CollectiveAlignment:
            if (m_collectiveAlignmentWidget) m_tabWidget->setCurrentWidget(m_collectiveAlignmentWidget);
            else m_tabWidget->setCurrentIndex(3);
            break;
        case DiagnosticsSubView::MessageQueues:
            if (m_messageQueueWidget) m_tabWidget->setCurrentWidget(m_messageQueueWidget);
            else m_tabWidget->setCurrentIndex(4);
            break;
        case DiagnosticsSubView::RmaAndRequests:
            if (m_rmaAuditWidget) m_tabWidget->setCurrentWidget(m_rmaAuditWidget);
            else m_tabWidget->setCurrentIndex(5);
            break;
    }
}

MpiDiagnosticsWidget::DiagnosticsSubView MpiDiagnosticsWidget::activeSubView() const noexcept {
    if (!m_tabWidget) return DiagnosticsSubView::DeadlockAnalyzer;
    switch (m_tabWidget->currentIndex()) {
        case 1: return DiagnosticsSubView::NetworkLog;
        case 2: return DiagnosticsSubView::OpenMpInspector;
        case 3: return DiagnosticsSubView::CollectiveAlignment;
        case 4: return DiagnosticsSubView::MessageQueues;
        case 5: return DiagnosticsSubView::RmaAndRequests;
        default: return DiagnosticsSubView::DeadlockAnalyzer;
    }
}

void MpiDiagnosticsWidget::updateRmaReport(const gridlock::core::mpi::MpiRmaAuditReport& report) {
    if (m_rmaAuditWidget) m_rmaAuditWidget->updateReport(report);
}

gridlock::core::mpi::MpiReplayMode MpiDiagnosticsWidget::replayMode() const noexcept {
    if (!m_replayModeCombo) return gridlock::core::mpi::MpiReplayMode::Off;
    return static_cast<gridlock::core::mpi::MpiReplayMode>(m_replayModeCombo->currentData().toInt());
}

void MpiDiagnosticsWidget::setReplayMode(gridlock::core::mpi::MpiReplayMode mode) {
    if (!m_replayModeCombo) return;
    const QSignalBlocker blocker(m_replayModeCombo);
    const int idx = m_replayModeCombo->findData(static_cast<int>(mode));
    m_replayModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void MpiDiagnosticsWidget::showOpenMpInspector() {
    setActiveSubView(DiagnosticsSubView::OpenMpInspector);
}

void MpiDiagnosticsWidget::setOpenMpTabVisible(bool visible) {
    if (m_openMpModeBtn) m_openMpModeBtn->setVisible(visible);
}

void MpiDiagnosticsWidget::applyStatusBadgeStyle(bool alertActive) {
    m_hasActiveDeadlock = alertActive;
    if (!m_statusBadge) return;
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QString fg = alertActive ? pal.errorHex : pal.successHex;
    const QString bg = alertActive ? pal.errorBgHex : pal.successBgHex;
    const QString bdr = QColor(fg).darker(pal.isDark ? 150 : 85).name();
    const QString uiPtStr = QString::number(gridlock::core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
    m_statusBadge->setStyleSheet(
        QStringLiteral("color: %1; font-family: %4; font-size: %5pt; "
                       "font-weight: bold; padding: 1px 6px; background: %2; border: 1px solid %3; border-radius: 2px;")
            .arg(fg, bg, bdr, gridlock::core::ThemeManager::uiFontCssStack(), uiPtStr));
}

void MpiDiagnosticsWidget::reloadStyle() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFontMetrics uiFm(uiF);
    const int ctrlMinH = (std::max)(22, uiFm.height() + 6);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPtStr = QString::number(uiF.pointSizeF(), 'g', 4);
    if (m_headerBar) {
        m_headerBar->setMinimumHeight(ctrlMinH * 2 + 14);
        m_headerBar->setStyleSheet(QStringLiteral(
            "#mpiDiagnosticsHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %6; }"
            "#mpiDiagnosticsHeaderBar QLabel { color: %3; font-family: %6; font-size: %7pt; font-weight: 600; }"
            "#mpiDiagnosticsHeaderBar QPushButton { background-color: %4; color: %3; border: 1px solid %2; border-radius: 2px; padding: 2px 8px; font-family: %6; font-size: %7pt; font-weight: 600; min-height: %8px; text-transform: none; }"
            "#mpiDiagnosticsHeaderBar QPushButton:hover { background-color: %2; color: %3; border-color: %5; }"
            "#mpiDiagnosticsHeaderBar QPushButton:focus { border: 1.5px solid %5; outline: none; }"
            "#mpiDiagnosticsHeaderBar QPushButton:checked { background-color: %4; color: %5; border: 1px solid %5; }")
                                       .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex, uiStack, uiPtStr)
                                       .arg(ctrlMinH));
    }
    if (m_filterEdit) m_filterEdit->setMinimumHeight(ctrlMinH);
    if (m_replayModeCombo) {
        m_replayModeCombo->setMinimumHeight(ctrlMinH);
        m_replayModeCombo->setStyleSheet(QStringLiteral(
            "QComboBox#mpiReplayModeCombo { background-color: %1; color: %2; border: 1px solid %3; "
            "border-radius: 2px; padding: 1px 6px; font-family: %4; font-size: %5pt; font-weight: 600; }"
            "QComboBox#mpiReplayModeCombo:focus { border: 1.5px solid %6; outline: none; }")
                                             .arg(pal.canvasHex, pal.textHex, pal.borderHex,
                                                  uiStack, uiPtStr, pal.accentHex));
    }
    if (m_rankWaitTable) {
        m_rankWaitTable->verticalHeader()->setDefaultSectionSize(ctrlMinH);
        QFont boldMetricF = uiF;
        boldMetricF.setBold(true);
        const QFontMetrics boldFm(boldMetricF);
        m_rankWaitTable->setColumnWidth(0, (std::max)(120, boldFm.horizontalAdvance(QStringLiteral("Rank 12 (PID 4200)")) + 22));
        m_rankWaitTable->setColumnWidth(1, (std::max)(115, boldFm.horizontalAdvance(QStringLiteral("DEADLOCKED")) + 24));
        m_rankWaitTable->setColumnWidth(2, (std::max)(125, boldFm.horizontalAdvance(QStringLiteral("MPI_Allreduce")) + 22));
        m_rankWaitTable->setColumnWidth(3, (std::max)(115, boldFm.horizontalAdvance(QStringLiteral("CYCLE WAIT")) + 22));
        m_rankWaitTable->setColumnWidth(4, (std::max)(150, boldFm.horizontalAdvance(QStringLiteral("MPI_COMM_WORLD")) + 24));
    }
    if (m_deadlockList) {
        m_deadlockList->setStyleSheet(QStringLiteral(
            "QListWidget#mpiDeadlockList { background-color: %1; color: %2; border: none; border-top: 1px solid %3; font-family: %4; font-size: %5pt; padding: 2px 6px; }")
                                          .arg(pal.canvasHex, pal.textHex, pal.borderHex, uiStack, uiPtStr));
    }
    if (m_rankWaitTable) {
        const QColor baseBg(pal.canvasHex);
        const QColor altBg(pal.altRowHex);
        const QColor fgColor(pal.textHex);
        const QColor errFg(pal.errorHex);
        const QColor errBg(pal.errorBgHex);
        const QColor finFg = pal.isDark ? QColor(pal.infoHex).lighter(108) : QColor(pal.infoHex).darker(130);
        m_rankWaitTable->setStyleSheet(QStringLiteral(
            "QTableWidget#mpiRankWaitTable { background-color: %1; alternate-background-color: %5; color: %2; gridline-color: %3; border: none; font-family: %6; font-size: %7pt; }"
            "QTableWidget#mpiRankWaitTable::item { color: %2; padding: 1px 4px; }"
            "QTableWidget#mpiRankWaitTable::item:selected { background-color: %8; color: %9; }"
            "QTableWidget#mpiRankWaitTable QHeaderView::section { background-color: %4; color: %2; border: 1px solid %3; padding: 2px 6px; font-family: %6; font-size: %7pt; font-weight: 600; }")
                                           .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.headerHex, altBg.name(),
                                                uiStack, uiPtStr, pal.selectionBgHex, pal.selectionTextHex));
        QPalette tblPal = m_rankWaitTable->palette();
        tblPal.setColor(QPalette::Base, baseBg);
        tblPal.setColor(QPalette::AlternateBase, altBg);
        tblPal.setColor(QPalette::Text, fgColor);
        tblPal.setColor(QPalette::WindowText, fgColor);
        m_rankWaitTable->setPalette(tblPal);
        QFont boldUiF = uiF;
        boldUiF.setBold(true);
        for (int r = 0; r < m_rankWaitTable->rowCount(); ++r) {
            const QString stText = m_rankWaitTable->item(r, 1) ? m_rankWaitTable->item(r, 1)->text() : QString();
            const bool isAlert = stText.contains(QStringLiteral("DEADLOCK"), Qt::CaseInsensitive) ||
                                 stText.contains(QStringLiteral("MISMATCH"), Qt::CaseInsensitive);
            const bool isFinalizing = (stText.compare(QStringLiteral("FINALIZING"), Qt::CaseInsensitive) == 0);
            for (int c = 0; c < m_rankWaitTable->columnCount(); ++c) {
                if (QTableWidgetItem* it = m_rankWaitTable->item(r, c)) {
                    it->setForeground(isAlert ? errFg : (isFinalizing && c == 1 ? finFg : fgColor));
                    it->setBackground(isAlert ? QBrush(errBg) : QBrush());
                    it->setFont((isAlert || (isFinalizing && c == 1)) ? boldUiF : uiF);
                }
            }
        }
        if (m_rankWaitTable->viewport()) m_rankWaitTable->viewport()->update();
        if (QHeaderView* hdr = m_rankWaitTable->horizontalHeader()) {
            const QFontMetrics hfm(hdr->font());
            for (int c = 1; c < m_rankWaitTable->columnCount() - 1; ++c) {
                const QString hText = m_rankWaitTable->horizontalHeaderItem(c)
                                          ? m_rankWaitTable->horizontalHeaderItem(c)->text()
                                          : QString();
                const int minW = hfm.horizontalAdvance(hText) + 28;
                if (m_rankWaitTable->columnWidth(c) < minW) m_rankWaitTable->setColumnWidth(c, minW);
            }
        }
    }
    applyStatusBadgeStyle(m_hasActiveDeadlock);
    if (m_networkLogWidget) m_networkLogWidget->reloadStyle();
    if (m_openMpInspectorWidget) m_openMpInspectorWidget->reloadStyle();
    if (m_collectiveAlignmentWidget) m_collectiveAlignmentWidget->reloadStyle();
    if (m_messageQueueWidget) m_messageQueueWidget->reloadStyle();
    if (m_rmaAuditWidget) m_rmaAuditWidget->reloadStyle();
}

void MpiDiagnosticsWidget::clear() {
    m_lastLoggedRankEvent.clear();
    m_loggedDeadlockKey.clear();
    if (m_deadlockList) m_deadlockList->clear();
    if (m_rankWaitTable) m_rankWaitTable->setRowCount(0);
    if (m_messageQueueWidget) m_messageQueueWidget->clear();
    if (m_rmaAuditWidget) m_rmaAuditWidget->clear();
    if (m_statusBadge) {
        m_statusBadge->setText(QStringLiteral("STATUS: NO CYCLE"));
        applyStatusBadgeStyle(false);
    }
}

void MpiDiagnosticsWidget::populateDefaultRankTelemetry() {
    if (!m_rankWaitTable) return;
    struct RankRowSpec { int rank; const char* state; const char* primitive; const char* target; const char* comm; const char* location; };
    static const RankRowSpec kDefaultRows[] = {
        {0, "PAUSED (BP)",   "MPI_Init",      "ALL RANKS",     "MPI_COMM_WORLD", "0x00401120 <main+0>"},
        {1, "PAUSED (SYNC)", "MPI_Allreduce", "COLL BARRIER",  "MPI_COMM_WORLD", "0x00401157 <main+55>"},
        {2, "RUNNING",       "MPI_Send",      "Rank 3 (tag 0)","MPI_COMM_WORLD", "0x0040115f <main+63>"},
        {3, "WAITING",       "MPI_Recv",      "Rank 2 (tag 0)","MPI_COMM_WORLD", "0x00401163 <main+67>"}
    };
    m_rankWaitTable->setRowCount(4);
    for (int r = 0; r < 4; ++r) {
        auto* rankItem = new QTableWidgetItem(QStringLiteral("Rank %1").arg(kDefaultRows[r].rank));
        rankItem->setData(Qt::UserRole, kDefaultRows[r].rank);
        m_rankWaitTable->setItem(r, 0, rankItem);
        m_rankWaitTable->setItem(r, 1, new QTableWidgetItem(QString::fromLatin1(kDefaultRows[r].state)));
        m_rankWaitTable->setItem(r, 2, new QTableWidgetItem(QString::fromLatin1(kDefaultRows[r].primitive)));
        m_rankWaitTable->setItem(r, 3, new QTableWidgetItem(QString::fromLatin1(kDefaultRows[r].target)));
        m_rankWaitTable->setItem(r, 4, new QTableWidgetItem(QString::fromLatin1(kDefaultRows[r].comm)));
        m_rankWaitTable->setItem(r, 5, new QTableWidgetItem(QString::fromLatin1(kDefaultRows[r].location)));
    }
}

int MpiDiagnosticsWidget::rankWaitTableRowCount() const {
    return m_rankWaitTable ? m_rankWaitTable->rowCount() : 0;
}

bool MpiDiagnosticsWidget::hasCompactSingleRowHeader() const {
    return m_tabWidget != nullptr && m_tabWidget->tabBar() != nullptr &&
           m_tabWidget->tabBar()->isHidden() && m_analyzerModeBtn != nullptr &&
           m_networkLogModeBtn != nullptr;
}

void MpiDiagnosticsWidget::beginLiveSession(int rankCount) {
    m_sessionTimer.restart();
    m_lastLoggedRankEvent.clear();
    m_loggedDeadlockKey.clear();
    if (m_deadlockList) m_deadlockList->clear();
    if (m_networkLogWidget) {
        m_networkLogWidget->clear();
        m_networkLogWidget->insertStructuredRow(
            QStringLiteral("00:00.000"), QStringLiteral("ALL"), QStringLiteral("ALL"),
            QStringLiteral("MPI_Launch"), QStringLiteral("MPI_COMM_WORLD"),
            QStringLiteral("%1 ranks").arg((std::max)(1, rankCount)));
    }
    if (m_statusBadge) {
        m_statusBadge->setText(QStringLiteral("STATUS: NO CYCLE"));
        applyStatusBadgeStyle(false);
    }
    if (!m_rankWaitTable) return;
    const int n = (std::max)(1, rankCount);
    m_rankWaitTable->setRowCount(0);
    m_rankWaitTable->setRowCount(n);
    for (int r = 0; r < n; ++r) {
        updateLiveRankRow(r, 0, QStringLiteral("RUNNING"), QStringLiteral("main"),
                          QStringLiteral("ALL RANKS"), QStringLiteral("running"), n);
    }
}

void MpiDiagnosticsWidget::updateLiveRankRow(int rankId, qint64 pid, const QString& stateText,
                                             const QString& primitive, const QString& target,
                                             const QString& location, int totalRanks) {
    if (!m_rankWaitTable || rankId < 0) return;
    if (totalRanks > 0 && m_rankWaitTable->rowCount() != totalRanks) m_rankWaitTable->setRowCount(totalRanks);
    if (rankId >= m_rankWaitTable->rowCount()) m_rankWaitTable->setRowCount(rankId + 1);

    const RankTelemetryState parsedState =
        rankTelemetryStateFromString(stateText).value_or(RankTelemetryState::Unknown);

    // Clear stale deadlock alert entries whenever a rank resumes execution, waits in MPI_Finalize, or exits.
    if (parsedState == RankTelemetryState::Running || parsedState == RankTelemetryState::Finalizing ||
        parsedState == RankTelemetryState::Exited) {
        onRankCleared(rankId);
    }

    // Preserve any previously captured `(PID ...)` badge when pid is temporarily 0 during updates.
    QString rankLabel = (pid > 0) ? QStringLiteral("Rank %1 (PID %2)").arg(rankId).arg(pid)
                                  : QStringLiteral("Rank %1").arg(rankId);
    if (pid <= 0 && parsedState != RankTelemetryState::Idle) {
        if (const QTableWidgetItem* prevRank = m_rankWaitTable->item(rankId, 0)) {
            if (prevRank->text().contains(QStringLiteral("(PID "))) {
                rankLabel = prevRank->text();
            }
        }
    }

    // Preserve active DEADLOCKED / COLL MISMATCH state badge if this rank is still flagged in m_deadlockList.
    QString effectiveState = (parsedState == RankTelemetryState::Finalizing)
                                 ? toDisplayName(RankTelemetryState::Finalizing)
                                 : stateText;
    const QString effectivePrim = (parsedState == RankTelemetryState::Finalizing &&
                                   (primitive.trimmed().isEmpty() || primitive == QLatin1String("main")))
                                      ? QStringLiteral("MPI_Finalize")
                                      : primitive;
    if (parsedState == RankTelemetryState::Paused && m_deadlockList) {
        for (int i = 0; i < m_deadlockList->count(); ++i) {
            if (m_deadlockList->item(i)->data(Qt::UserRole).toInt() == rankId) {
                if (const QTableWidgetItem* prevSt = m_rankWaitTable->item(rankId, 1)) {
                    const auto prevKind = rankTelemetryStateFromString(prevSt->text());
                    if (prevKind == RankTelemetryState::Deadlocked ||
                        prevKind == RankTelemetryState::CollectiveMismatch) {
                        effectiveState = toDisplayName(*prevKind);
                    }
                }
                break;
            }
        }
    }

    // Ensure column 0 never clips live Rank + PID text while remaining user-resizable.
    const int neededWidth = m_rankWaitTable->fontMetrics().horizontalAdvance(rankLabel) + 24;
    if (m_rankWaitTable->columnWidth(0) < neededWidth) {
        m_rankWaitTable->setColumnWidth(0, neededWidth);
    }

    // Populate all 6 columns (`Rank`, `State`, `Primitive`, `Peer/Target`, `Comm`, `Location`) with tooltips.
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QColor finFg = pal.isDark ? QColor(pal.infoHex).lighter(108) : QColor(pal.infoHex).darker(130);
    const bool isAlert = effectiveState.contains(QStringLiteral("DEADLOCK"), Qt::CaseInsensitive) ||
                         effectiveState.contains(QStringLiteral("MISMATCH"), Qt::CaseInsensitive);
    QFont boldUiF = gridlock::core::ThemeManager::uiFont();
    boldUiF.setBold(true);
    const QStringList colTexts = {rankLabel, effectiveState, effectivePrim, target,
                                  QStringLiteral("MPI_COMM_WORLD"), location};
    for (int col = 0; col < colTexts.size(); ++col) {
        auto* cell = new QTableWidgetItem(colTexts[col]);
        if (col == 0) cell->setData(Qt::UserRole, rankId);
        if (isAlert) {
            cell->setForeground(QColor(pal.errorHex));
            cell->setBackground(QColor(pal.errorBgHex));
            cell->setFont(boldUiF);
        } else if (col == 1 && parsedState == RankTelemetryState::Finalizing) {
            cell->setForeground(finFg);
            cell->setFont(boldUiF);
        }
        cell->setToolTip(colTexts[col]);
        m_rankWaitTable->setItem(rankId, col, cell);
    }
    if (m_filterEdit && !m_filterEdit->text().trimmed().isEmpty()) {
        filterRankTable(m_filterEdit->text());
    }

    // Emit deduplicated live execution events to MpiNetworkLogWidget for MPI calls, state changes, and PID attach.
    if (m_networkLogWidget) {
        const bool isMpiPrim = effectivePrim.startsWith(QStringLiteral("MPI_")) ||
                               effectivePrim.startsWith(QStringLiteral("PMPI_")) ||
                               effectivePrim.contains(QStringLiteral("barrierWait"));
        const bool isNotableState = effectiveState == QLatin1String("PAUSED") ||
                                    effectiveState == QLatin1String("FINALIZING") ||
                                    effectiveState == QLatin1String("EXITED") ||
                                    effectiveState == QLatin1String("DEADLOCKED") ||
                                    effectiveState == QLatin1String("COLL MISMATCH");
        const QString sig =
            QStringLiteral("%1|%2|%3|%4").arg(QString::number(pid), effectiveState, effectivePrim, location);
        if (m_lastLoggedRankEvent.value(rankId) != sig) {
            const bool firstAttach = pid > 0 && !m_lastLoggedRankEvent.contains(rankId);
            m_lastLoggedRankEvent.insert(rankId, sig);
            if (firstAttach || isMpiPrim || isNotableState) {
                const QString loggedPrim = isMpiPrim ? effectivePrim
                                                     : (firstAttach ? QStringLiteral("MPI_Attach") : effectiveState);
                const bool isErr = effectiveState == QLatin1String("DEADLOCKED") ||
                                   effectiveState == QLatin1String("COLL MISMATCH");
                m_networkLogWidget->insertStructuredRow(
                    formatSessionTimestamp(), QStringLiteral("Rank %1").arg(rankId),
                    target.isEmpty() ? QStringLiteral("ALL") : target, loggedPrim,
                    QStringLiteral("MPI_COMM_WORLD"), location, isErr);
            }
        }
    }
}

/**
 * @brief Dynamically updates or inserts a rank state row in the wait-state table.
 * @param rankId Zero-based MPI rank index.
 * @param stateText Execution state label.
 * @param primitive Active MPI call or symbol name.
 * @param target Peer rank or collective scope label.
 * @param pcAddr Active 64-bit instruction pointer address.
 * @param totalRanks Total MPI communicator size.
 */
void MpiDiagnosticsWidget::updateRankStateRow(int rankId, const QString& stateText,
                                              const QString& primitive, const QString& target,
                                              uint64_t pcAddr, int totalRanks) {
    const int offset = (pcAddr >= 0x00401120ULL && pcAddr <= 0x00401190ULL)
                           ? static_cast<int>(pcAddr - 0x00401120ULL)
                           : 0;
    const QString loc = QStringLiteral("0x%1 <main+%2>")
                            .arg(pcAddr, 8, 16, QChar('0'))
                            .arg(offset);
    updateLiveRankRow(rankId, 0, stateText, primitive, target, loc, totalRanks);
}

void MpiDiagnosticsWidget::filterRankTable(const QString& filterText) {
    if (m_messageQueueWidget) m_messageQueueWidget->applyTextFilter(filterText);
    if (m_rmaAuditWidget) m_rmaAuditWidget->setFilterText(filterText);
    if (!m_rankWaitTable) return;
    const QString q = filterText.trimmed();
    for (int row = 0; row < m_rankWaitTable->rowCount(); ++row) {
        bool matches = q.isEmpty();
        for (int col = 0; !matches && col < m_rankWaitTable->columnCount(); ++col) {
            if (const QTableWidgetItem* it = m_rankWaitTable->item(row, col); it && it->text().contains(q, Qt::CaseInsensitive))
                matches = true;
        }
        m_rankWaitTable->setRowHidden(row, !matches);
    }
}

/**
 * @brief Records a detected deadlock or collective mismatch event across table and alert list.
 * @param info Deadlock descriptor containing blocked rank, primitive, and mismatch reason.
 */
void MpiDiagnosticsWidget::onDeadlockDetected(const gridlock::core::DeadlockInfo& info) {
    const QString deadlockKey = QStringLiteral("%1|%2").arg(info.blockedFunction).arg(info.isCollectiveMismatch ? 1 : 0);
    const bool alreadyLoggedSame = (m_loggedDeadlockKey.value(info.rankId) == deadlockKey);

    // Clear any previous stale alert entry for this rank before inserting the refreshed alert.
    onRankCleared(info.rankId);
    m_loggedDeadlockKey.insert(info.rankId, deadlockKey);

    // Create new alert item storing rank ID in UserRole for double-click frame seeking.
    QListWidgetItem* item = new QListWidgetItem();
    const QString detail = !info.reason.isEmpty()
                               ? QStringLiteral("Rank %1: %2").arg(info.rankId).arg(info.reason)
                               : QStringLiteral("Rank %1: Blocked in %2")
                                     .arg(info.rankId)
                                     .arg(info.blockedFunction);
    item->setText(detail);
    item->setData(Qt::UserRole, info.rankId);
    m_deadlockList->addItem(item);

    if (m_networkLogWidget && !alreadyLoggedSame) {
        m_networkLogWidget->insertStructuredRow(
            formatSessionTimestamp(), QStringLiteral("Rank %1").arg(info.rankId),
            QStringLiteral("ALL"),
            info.isCollectiveMismatch ? QStringLiteral("COLL_MISMATCH") : QStringLiteral("DEADLOCK"),
            QStringLiteral("MPI_COMM_WORLD"),
            info.blockedFunction.isEmpty() ? detail : info.blockedFunction, true);
    }

    // Switch header badge to crimson COLL DIVERGENCE or CYCLE DETECTED alert styling.
    if (m_statusBadge) {
        m_statusBadge->setText(info.isCollectiveMismatch
                                   ? QStringLiteral("STATUS: COLL DIVERGENCE")
                                   : QStringLiteral("STATUS: CYCLE DETECTED"));
        applyStatusBadgeStyle(true);
    }

    // Update or populate row == info.rankId in m_rankWaitTable while preserving live PID text.
    if (m_rankWaitTable && info.rankId >= 0) {
        const int targetRow = info.rankId;
        if (targetRow >= m_rankWaitTable->rowCount()) {
            const int prevRows = m_rankWaitTable->rowCount();
            m_rankWaitTable->setRowCount(targetRow + 1);
            for (int r = prevRows; r <= targetRow; ++r) {
                auto* rItem = new QTableWidgetItem(QStringLiteral("Rank %1").arg(r));
                rItem->setData(Qt::UserRole, r);
                m_rankWaitTable->setItem(r, 0, rItem);
                m_rankWaitTable->setItem(r, 4, new QTableWidgetItem(QStringLiteral("MPI_COMM_WORLD")));
            }
        } else if (!m_rankWaitTable->item(targetRow, 0)) {
            auto* rItem = new QTableWidgetItem(QStringLiteral("Rank %1").arg(targetRow));
            rItem->setData(Qt::UserRole, targetRow);
            m_rankWaitTable->setItem(targetRow, 0, rItem);
            if (!m_rankWaitTable->item(targetRow, 4)) {
                m_rankWaitTable->setItem(targetRow, 4, new QTableWidgetItem(QStringLiteral("MPI_COMM_WORLD")));
            }
        }
        // Highlight state, blocked MPI primitive, divergence category, and DWARF source location.
        m_rankWaitTable->setItem(
            targetRow, 1,
            new QTableWidgetItem(info.isCollectiveMismatch ? QStringLiteral("COLL MISMATCH")
                                                           : QStringLiteral("DEADLOCKED")));
        m_rankWaitTable->setItem(targetRow, 2, new QTableWidgetItem(info.blockedFunction));
        m_rankWaitTable->setItem(
            targetRow, 3,
            new QTableWidgetItem(info.isCollectiveMismatch ? QStringLiteral("COLLECTIVE DIVERGENCE")
                                                           : QStringLiteral("CYCLE WAIT")));
        if (!info.file.isEmpty() && info.line > 0) {
            m_rankWaitTable->setItem(
                targetRow, 5,
                new QTableWidgetItem(QStringLiteral("%1:%2")
                                         .arg(QFileInfo(info.file).fileName())
                                         .arg(info.line)));
        } else if (!m_rankWaitTable->item(targetRow, 5)) {
            m_rankWaitTable->setItem(targetRow, 5, new QTableWidgetItem(QStringLiteral("0x0040113d")));
        }
        const auto pal = gridlock::core::ThemeManager::activePalette();
        const QColor errFg(pal.errorHex);
        const QColor errBg(pal.errorBgHex);
        QFont boldF = gridlock::core::ThemeManager::uiFont();
        boldF.setBold(true);
        for (int c = 0; c < m_rankWaitTable->columnCount(); ++c) {
            if (QTableWidgetItem* cell = m_rankWaitTable->item(targetRow, c)) {
                cell->setForeground(errFg);
                cell->setBackground(errBg);
                cell->setFont(boldF);
            }
        }
    }
}

/**
 * @brief Removes deadlock alert entries for a specific rank once it resumes execution.
 * @param rankId The resolved MPI rank index.
 */
void MpiDiagnosticsWidget::onRankCleared(int rankId) {
    m_loggedDeadlockKey.remove(rankId);
    // Remove matching rank alert item from m_deadlockList if present.
    for (int i = 0; i < m_deadlockList->count(); ++i) {
        QListWidgetItem* item = m_deadlockList->item(i);
        if (item->data(Qt::UserRole).toInt() == rankId) {
            delete m_deadlockList->takeItem(i);
            break;
        }
    }
    // Restore green NO CYCLE badge once all rank deadlock/divergence alerts have cleared.
    if (m_deadlockList && m_deadlockList->count() == 0 && m_statusBadge) {
        m_statusBadge->setText(QStringLiteral("STATUS: NO CYCLE"));
        applyStatusBadgeStyle(false);
    }
}

void MpiDiagnosticsWidget::onRankFinalizing(int rankId, const QString& primitive,
                                            const QString& file, int line) {
    const QString prim = primitive.trimmed().isEmpty() ? QStringLiteral("MPI_Finalize") : primitive.trimmed();
    QString loc = (!file.isEmpty() && line > 0)
                      ? QStringLiteral("%1:%2").arg(QFileInfo(file).fileName()).arg(line)
                      : QStringLiteral("MPI_Finalize");
    if (m_rankWaitTable && rankId >= 0 && rankId < m_rankWaitTable->rowCount()) {
        if (const QTableWidgetItem* prevLoc = m_rankWaitTable->item(rankId, 5);
            prevLoc && !prevLoc->text().trimmed().isEmpty() && (file.isEmpty() || line <= 0)) {
            loc = prevLoc->text();
        }
    }
    updateLiveRankRow(rankId, 0, QStringLiteral("FINALIZING"), prim, QStringLiteral("FINALIZE WAIT"), loc);
}

void MpiDiagnosticsWidget::onRankProcessCrashed(int rankId, const QString& reason) {
    const QString detail = reason.trimmed().isEmpty() ? QStringLiteral("GDB process terminated unexpectedly") : reason.trimmed();
    updateLiveRankRow(rankId, 0, QStringLiteral("EXITED"), QStringLiteral("GDB CRASH"), QStringLiteral("CRASHED"), detail);
    if (m_networkLogWidget) {
        m_networkLogWidget->insertStructuredRow(
            formatSessionTimestamp(), QStringLiteral("Rank %1").arg(rankId),
            QStringLiteral("GDB"), QStringLiteral("GDB_CRASH"),
            QStringLiteral("MPI_COMM_WORLD"), detail, true);
    }
}

/**
 * @brief Handles double-clicking an alert row to request focusing the deadlocked rank.
 * @param item Pointer to the clicked list item.
 */
void MpiDiagnosticsWidget::onItemDoubleClicked(QListWidgetItem* item) {
    if (item) {
        int rankId = item->data(Qt::UserRole).toInt();
        emit jumpToFrameRequested(rankId);
    }
}

/**
 * @brief Formats elapsed session time as MM:SS.mmm for live network log rows.
 * @return Zero-padded elapsed timestamp string.
 */
QString MpiDiagnosticsWidget::formatSessionTimestamp() const {
    const qint64 elapsedMs = m_sessionTimer.isValid() ? m_sessionTimer.elapsed() : 0;
    const qint64 totalSec = elapsedMs / 1000;
    const qint64 mins = (totalSec / 60) % 100;
    const qint64 secs = totalSec % 60;
    const qint64 ms = elapsedMs % 1000;
    return QStringLiteral("%1:%2.%3")
        .arg(mins, 2, 10, QChar('0'))
        .arg(secs, 2, 10, QChar('0'))
        .arg(ms, 3, 10, QChar('0'));
}

}  // namespace gridlock::ui

