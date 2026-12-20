/**
 * @file ExecutionControlDock.cpp
 * @brief Implementation of the Unified Execution Control Center dock (`ExecutionControlDock`):
 *        left navigation sidebar with live category badges, 4-column Event Points table,
 *        live search filtering, status footer, and ThemeManager palette styling.
 */

#include "ExecutionControlDock.hpp"
#include "../widgets/EmptyStateItemView.hpp"

#include "../../core/managers/ThemeManager.hpp"
#include "../views/editor/EventPointVisuals.hpp"

#include <QAbstractItemView>
#include <QBrush>
#include <QColor>
#include <QFileInfo>
#include <QHeaderView>
#include <QKeySequence>
#include <QScrollArea>
#include <QShortcut>
#include <QStyle>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

using core::execution::DebuggerBackendKind;
using core::execution::EventPointSpec;
using core::execution::EventPointType;

ExecutionControlDock::SidebarCategory categoryForEventType(EventPointType type) {
  switch (type) {
    case EventPointType::SourceBreakpoint:
    case EventPointType::SymbolicBreakpoint:
      return ExecutionControlDock::SidebarCategory::Breakpoints;
    case EventPointType::Watchpoint:
      return ExecutionControlDock::SidebarCategory::Watchpoints;
    case EventPointType::Catchpoint:
      return ExecutionControlDock::SidebarCategory::Catchpoints;
    case EventPointType::Tracepoint:
      return ExecutionControlDock::SidebarCategory::Tracepoints;
    case EventPointType::MpiEvent:
      return ExecutionControlDock::SidebarCategory::MpiEvents;
    case EventPointType::Timepoint:
      return ExecutionControlDock::SidebarCategory::Timepoints;
  }
  return ExecutionControlDock::SidebarCategory::Breakpoints;
}

EventPointType preferredEventTypeForCategory(ExecutionControlDock::SidebarCategory cat) {
  switch (cat) {
    case ExecutionControlDock::SidebarCategory::Watchpoints:
      return EventPointType::Watchpoint;
    case ExecutionControlDock::SidebarCategory::Catchpoints:
      return EventPointType::Catchpoint;
    case ExecutionControlDock::SidebarCategory::Tracepoints:
      return EventPointType::Tracepoint;
    case ExecutionControlDock::SidebarCategory::Timepoints:
      return EventPointType::Timepoint;
    case ExecutionControlDock::SidebarCategory::MpiEvents:
      return EventPointType::MpiEvent;
    default:
      return EventPointType::SourceBreakpoint;
  }
}

}  // namespace

ExecutionControlDock::ExecutionControlDock(
    core::execution::EventPointRegistry* registry,
    core::execution::HitHistoryStore* historyStore,
    QWidget* parent)
    : QDockWidget(QStringLiteral("Execution Control Center"), parent),
      m_registry(registry ? registry : &core::execution::EventPointRegistry::instance()),
      m_historyStore(historyStore ? historyStore : &core::execution::HitHistoryStore::instance()) {
  setObjectName(QStringLiteral("ExecutionControlDock"));
  setAllowedAreas(Qt::AllDockWidgetAreas);
  setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable |
              QDockWidget::DockWidgetFloatable);
  setMinimumSize(320, 260);
  setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  connect(this, &QDockWidget::topLevelChanged, this, [this](bool floating) {
    setMinimumSize(floating ? QSize(760, 520) : QSize(320, 260));
    setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    if (m_table) m_table->setMinimumHeight(floating ? 150 : 88);
    if (m_detailCard) m_detailCard->setMinimumHeight(floating ? 200 : 120);
    if (m_sizeGrip) m_sizeGrip->setVisible(floating);
  });

  if (m_registry) {
    connect(m_registry, &core::execution::EventPointRegistry::registryChanged, this, [this]() {
      if (m_uiBuilt) refreshFromRegistry();
    });
  }
  setTimepointTracker(&core::execution::TimepointTracker::instance());
  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeModeChanged, this, [this](bool) {
            if (!m_uiBuilt) return;
            core::managers::ThemeManager::syncOrDeferTheme(this, [this]() { reloadStyle(); });
          });
}

void ExecutionControlDock::ensureUiBuilt() const {
  if (m_uiBuilt) return;
  auto* self = const_cast<ExecutionControlDock*>(this);
  self->m_uiBuilt = true;
  self->buildUi();
  self->reloadStyle();
  self->selectCategory(self->m_activeCategory);
  self->refreshFromRegistry();
}

void ExecutionControlDock::showEvent(QShowEvent* event) {
  ensureUiBuilt();
  QDockWidget::showEvent(event);
}

void ExecutionControlDock::buildUi() {
  auto* root = new QWidget(this);
  root->setObjectName(QStringLiteral("ExecutionControlRoot"));
  auto* rootLayout = new QVBoxLayout(root);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  auto* bodyLayout = new QHBoxLayout();
  bodyLayout->setContentsMargins(0, 0, 0, 0);
  bodyLayout->setSpacing(0);

  bodyLayout->addWidget(buildSidebar(root));

  m_contentStack = new QStackedWidget(root);
  m_contentStack->setObjectName(QStringLiteral("executionControlStack"));
  m_contentStack->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
  m_contentStack->setMinimumSize(120, 150);
  m_eventPointsPage = buildEventPointsPage(m_contentStack);
  m_contentStack->addWidget(m_eventPointsPage);
  buildSecondaryPages();
  bodyLayout->addWidget(m_contentStack, 1);

  rootLayout->addLayout(bodyLayout, 1);

  m_footerFrame = new QFrame(root);
  m_footerFrame->setObjectName(QStringLiteral("executionControlFooter"));
  m_footerFrame->setFixedHeight(28);
  auto* footerLayout = new QHBoxLayout(m_footerFrame);
  footerLayout->setContentsMargins(12, 0, 12, 0);
  footerLayout->setSpacing(8);

  m_backendLabel = new QLabel(QStringLiteral("GDB/MI3"), m_footerFrame);
  m_backendLabel->setObjectName(QStringLiteral("executionControlBackendLabel"));
  m_caliperFooterBadge = new QPushButton(m_footerFrame);
  m_caliperFooterBadge->setObjectName(QStringLiteral("execCaliperFooterBadge"));
  m_caliperFooterBadge->setCursor(Qt::PointingHandCursor);
  m_caliperFooterBadge->setVisible(false);
  m_caliperFooterBadge->setToolTip(tr("Click to configure Caliper Profiler settings."));
  connect(m_caliperFooterBadge, &QPushButton::clicked, this,
          [this]() { selectCategory(SidebarCategory::CaliperProfiler); });

  m_summaryStatsLabel = new QLabel(QStringLiteral("0 event points · 0 ranks"), m_footerFrame);
  m_summaryStatsLabel->setObjectName(QStringLiteral("executionControlSummaryLabel"));

  footerLayout->addWidget(m_backendLabel);
  footerLayout->addWidget(m_caliperFooterBadge);
  footerLayout->addStretch(1);
  footerLayout->addWidget(m_summaryStatsLabel);
  m_sizeGrip = new QSizeGrip(m_footerFrame);
  m_sizeGrip->setObjectName(QStringLiteral("executionControlSizeGrip"));
  m_sizeGrip->setVisible(isFloating());
  footerLayout->addWidget(m_sizeGrip, 0, Qt::AlignBottom | Qt::AlignRight);
  rootLayout->addWidget(m_footerFrame);

  loadCaliperControlsFromConfig();
  setWidget(root);
}

QWidget* ExecutionControlDock::buildSidebar(QWidget* parent) {
  auto* scroll = new QScrollArea(parent);
  scroll->setObjectName(QStringLiteral("executionControlSidebarScroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setFixedWidth(198);
  auto* sidebar = new QFrame(scroll);
  sidebar->setObjectName(QStringLiteral("executionControlSidebar"));
  auto* v = new QVBoxLayout(sidebar);
  v->setContentsMargins(8, 10, 8, 10);
  v->setSpacing(2);

  auto addSectionHeader = [&](const QString& title, bool topDivider) {
    if (topDivider) {
      auto* line = new QFrame(sidebar);
      line->setObjectName(QStringLiteral("execNavDivider"));
      line->setFixedHeight(1);
      v->addSpacing(6);
      v->addWidget(line);
      v->addSpacing(6);
    }
    auto* hdr = new QLabel(title, sidebar);
    hdr->setObjectName(QStringLiteral("execNavSectionHeader"));
    v->addWidget(hdr);
  };

  auto addNavItem = [&](SidebarCategory cat, const QString& iconGlyph, bool withBadge) {
    auto* rowHost = new QWidget(sidebar);
    auto* rowLayout = new QHBoxLayout(rowHost);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(4);

    QString btnTitle = categoryTitle(cat);
    btnTitle.replace(QLatin1Char('&'), QStringLiteral("&&"));
    auto* btn = new QPushButton(QStringLiteral("%1  %2").arg(iconGlyph, btnTitle), rowHost);
    btn->setObjectName(QStringLiteral("execNavBtn_%1").arg(static_cast<int>(cat)));
    btn->setProperty("execNavBtn", true);
    btn->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(btn, 1);

    QLabel* badge = nullptr;
    if (withBadge) {
      badge = new QLabel(QStringLiteral("0"), rowHost);
      badge->setObjectName(QStringLiteral("execNavBadge_%1").arg(static_cast<int>(cat)));
      badge->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      badge->setMinimumWidth(22);
      rowLayout->addWidget(badge);
    }

    m_navRows.insert(static_cast<int>(cat), NavRowWidgets{btn, badge});
    connect(btn, &QPushButton::clicked, this, [this, cat]() { selectCategory(cat); });
    v->addWidget(rowHost);
  };

  addSectionHeader(tr("EVENT POINTS"), false);
  addNavItem(SidebarCategory::Breakpoints, QStringLiteral("●"), true);
  addNavItem(SidebarCategory::Watchpoints, QStringLiteral("◉"), true);
  addNavItem(SidebarCategory::Catchpoints, QStringLiteral("⚡"), true);
  addNavItem(SidebarCategory::Tracepoints, QStringLiteral("◫"), true);
  addNavItem(SidebarCategory::Timepoints, QStringLiteral("⏱"), true);
  addNavItem(SidebarCategory::MpiEvents, QStringLiteral("☍"), true);
  addNavItem(SidebarCategory::Dependencies, QStringLiteral("⑂"), true);

  addSectionHeader(tr("RUNTIME POLICIES"), true);
  addNavItem(SidebarCategory::SignalDisposition, QStringLiteral("📡"), false);
  addNavItem(SidebarCategory::ExecutionScope, QStringLiteral("⊞"), false);

  addSectionHeader(tr("PROFILING"), true);
  addNavItem(SidebarCategory::CaliperProfiler, QStringLiteral("◈"), true);

  addSectionHeader(tr("EXECUTION STATE"), true);
  addNavItem(SidebarCategory::Checkpoints, QStringLiteral("↺"), false);
  addNavItem(SidebarCategory::Snapshots, QStringLiteral("⧉"), false);
  addNavItem(SidebarCategory::HitHistory, QStringLiteral("▤"), false);

  addSectionHeader(tr("CONFIGURATION"), true);
  addNavItem(SidebarCategory::GroupsAndPresets, QStringLiteral("❐"), false);
  addNavItem(SidebarCategory::Defaults, QStringLiteral("⚙"), false);

  v->addStretch(1);
  scroll->setWidget(sidebar);
  return scroll;
}

QWidget* ExecutionControlDock::buildEventPointsPage(QWidget* parent) {
  auto* page = new QWidget(parent);
  page->setObjectName(QStringLiteral("eventPointsMainPage"));
  auto* layout = new QVBoxLayout(page);
  layout->setContentsMargins(12, 10, 12, 10);
  layout->setSpacing(8);

  auto* headerRow = new QHBoxLayout();
  headerRow->setContentsMargins(0, 0, 0, 0);
  const QString initialHeading = tr("Event Points: %1").arg(categoryTitle(m_activeCategory));
  m_pageTitleLabel = new QLabel(initialHeading, page);
  m_pageTitleLabel->setObjectName(QStringLiteral("execPageHeading"));
  m_pageTitleLabel->setToolTip(initialHeading);
  m_pageTitleLabel->setMinimumWidth(0);

  m_plotTimepointsBtn = new QPushButton(tr("Plot Timepoints..."), page);
  m_plotTimepointsBtn->setObjectName(QStringLiteral("plotTimepointsBtn"));
  m_plotTimepointsBtn->setCursor(Qt::PointingHandCursor);
  m_plotTimepointsBtn->setVisible(false);
  m_plotTimepointsBtn->setToolTip(
      tr("Open the Array & Timing Plotter for recorded Timepoint durations and per-rank intervals."));
  connect(m_plotTimepointsBtn, &QPushButton::clicked, this,
          &ExecutionControlDock::openTimepointsPlotter);

  m_newEventPointBtn = new QPushButton(tr("+ New Event Point"), page);
  m_newEventPointBtn->setObjectName(QStringLiteral("newEventPointBtn"));
  m_newEventPointBtn->setCursor(Qt::PointingHandCursor);
  connect(m_newEventPointBtn, &QPushButton::clicked, this, [this]() {
    emit newEventPointRequested(preferredEventTypeForCategory(m_activeCategory));
  });

  headerRow->addWidget(m_pageTitleLabel);
  headerRow->addStretch(1);
  headerRow->addWidget(m_plotTimepointsBtn);
  headerRow->addWidget(m_newEventPointBtn);
  layout->addLayout(headerRow);

  m_filterEdit = new QLineEdit(page);
  m_filterEdit->setObjectName(QStringLiteral("eventPointsFilterEdit"));
  m_filterEdit->setPlaceholderText(QStringLiteral("Filter by location, type, rank..."));
  m_filterEdit->setClearButtonEnabled(true);
  connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString&) {
    rebuildEventPointsTable();
  });
  layout->addWidget(m_filterEdit);

  m_table = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No event points configured. Click '+ New Event Point' to add one."); },
      0, 4, page);
  m_table->setObjectName(QStringLiteral("eventPointsTable"));
  m_table->setHorizontalHeaderLabels({tr("Type"), tr("Target"), tr("Scope"), tr("Hits")});
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::SingleSelection);
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->setShowGrid(false);
  m_table->verticalHeader()->setVisible(false);
  m_table->verticalHeader()->setDefaultSectionSize(28);
  m_table->verticalHeader()->setMinimumSectionSize(26);
  m_table->setMinimumHeight(isFloating() ? 150 : 88);
  m_table->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  auto* hh = m_table->horizontalHeader();
  hh->setSectionResizeMode(0, QHeaderView::Fixed);
  hh->setSectionResizeMode(1, QHeaderView::Stretch);
  hh->setSectionResizeMode(2, QHeaderView::Fixed);
  hh->setSectionResizeMode(3, QHeaderView::Fixed);
  m_table->setColumnWidth(0, 50);
  m_table->setColumnWidth(2, 82);
  m_table->setColumnWidth(3, 62);
  m_table->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_table, &QWidget::customContextMenuRequested, this,
          &ExecutionControlDock::showEventPointsTableContextMenu);

  connect(m_table, &QTableWidget::itemSelectionChanged, this, [this]() {
    if (m_updatingTable || !m_table) return;
    const auto items = m_table->selectedItems();
    if (items.isEmpty()) {
      m_selectedEventPointId = 0;
      populateDetailCard(nullptr);
      return;
    }
    const int row = items.front()->row();
    if (auto* cell = m_table->item(row, 0)) {
      m_selectedEventPointId = cell->data(Qt::UserRole).toULongLong();
      const auto spec = m_registry ? m_registry->eventPoint(m_selectedEventPointId) : std::nullopt;
      populateDetailCard(spec ? &*spec : nullptr);
    }
  });
  connect(m_table, &QTableWidget::cellActivated, this, [this](int row, int) {
    if (!m_table || !m_registry) return;
    if (auto* cell = m_table->item(row, 0)) {
      const auto spec = m_registry->eventPoint(cell->data(Qt::UserRole).toULongLong());
      if (spec && !spec->file.isEmpty() && spec->line > 0) emit navigateToSourceRequested(spec->file, spec->line);
    }
  });
  auto* deleteShortcut = new QShortcut(QKeySequence::Delete, m_table, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
  connect(deleteShortcut, &QShortcut::activated, this, [this]() {
    if (!m_table || !m_registry) return;
    const int row = m_table->currentRow();
    if (row < 0) return;
    if (auto* cell = m_table->item(row, 0)) {
      const uint64_t id = cell->data(Qt::UserRole).toULongLong();
      const auto spec = m_registry->eventPoint(id);
      if (spec && m_registry->removeEventPoint(id) && spec->type == EventPointType::Timepoint && m_timepointTracker) {
        m_timepointTracker->resetStats(id);
      }
    }
  });
  m_eventPointsSplitter = new QSplitter(Qt::Vertical, page);
  m_eventPointsSplitter->setObjectName(QStringLiteral("eventPointsVerticalSplitter"));
  m_eventPointsSplitter->setChildrenCollapsible(false);
  m_eventPointsSplitter->setHandleWidth(6);
  m_eventPointsSplitter->addWidget(m_table);
  buildDetailCard(nullptr);
  m_eventPointsSplitter->addWidget(m_detailCard);
  m_eventPointsSplitter->setStretchFactor(0, 2);
  m_eventPointsSplitter->setStretchFactor(1, 3);
  m_eventPointsSplitter->setSizes({220, 360});
  layout->addWidget(m_eventPointsSplitter, 1);
  return page;
}

bool ExecutionControlDock::isEventPointsCategory(SidebarCategory category) noexcept {
  switch (category) {
    case SidebarCategory::Breakpoints:
    case SidebarCategory::Watchpoints:
    case SidebarCategory::Catchpoints:
    case SidebarCategory::Tracepoints:
    case SidebarCategory::Timepoints:
    case SidebarCategory::MpiEvents:
    case SidebarCategory::Dependencies:
      return true;
    default:
      return false;
  }
}

QString ExecutionControlDock::categoryTitle(SidebarCategory category) {
  switch (category) {
    case SidebarCategory::Breakpoints:
      return QStringLiteral("Breakpoints");
    case SidebarCategory::Watchpoints:
      return QStringLiteral("Watchpoints");
    case SidebarCategory::Catchpoints:
      return QStringLiteral("Catchpoints");
    case SidebarCategory::Tracepoints:
      return QStringLiteral("Tracepoints");
    case SidebarCategory::Timepoints:
      return QStringLiteral("Timepoints");
    case SidebarCategory::MpiEvents:
      return QStringLiteral("MPI Events");
    case SidebarCategory::Dependencies:
      return QStringLiteral("Dependencies");
    case SidebarCategory::SignalDisposition:
      return QStringLiteral("Signal Disposition");
    case SidebarCategory::ExecutionScope:
      return QStringLiteral("Execution Scope");
    case SidebarCategory::CaliperProfiler:
      return QStringLiteral("Caliper Profiler");
    case SidebarCategory::Checkpoints:
      return QStringLiteral("Checkpoints");
    case SidebarCategory::Snapshots:
      return QStringLiteral("Snapshots");
    case SidebarCategory::HitHistory:
      return QStringLiteral("Hit History");
    case SidebarCategory::GroupsAndPresets:
      return QStringLiteral("Groups & Presets");
    case SidebarCategory::Defaults:
      return QStringLiteral("Defaults");
  }
  return QStringLiteral("Event Points");
}

void ExecutionControlDock::selectCategory(SidebarCategory category) {
  ensureUiBuilt();
  m_activeCategory = category;
  for (auto it = m_navRows.begin(); it != m_navRows.end(); ++it) {
    const bool active = (it.key() == static_cast<int>(category));
    if (QPushButton* btn = it.value().button; btn && btn->property("gl_active").toBool() != active) {
      btn->setProperty("gl_active", active);
      if (btn->style()) { btn->style()->unpolish(btn); btn->style()->polish(btn); }
      btn->update();
    }
  }

  if (isEventPointsCategory(category)) {
    if (m_contentStack && m_eventPointsPage) m_contentStack->setCurrentWidget(m_eventPointsPage);
    if (m_pageTitleLabel) {
      const QString heading = tr("Event Points: %1").arg(categoryTitle(category));
      m_pageTitleLabel->setText(heading);
      m_pageTitleLabel->setToolTip(heading);
    }
    if (m_plotTimepointsBtn) {
      m_plotTimepointsBtn->setVisible(category == SidebarCategory::Timepoints);
    }
    rebuildEventPointsTable();
  } else {
    if (QWidget* page = m_secondaryPages.value(static_cast<int>(category), nullptr)) {
      if (m_contentStack) m_contentStack->setCurrentWidget(page);
    }
    refreshSecondaryPages();
  }
}

int ExecutionControlDock::categoryBadgeCount(SidebarCategory category) const {
  ensureUiBuilt();
  return m_badgeCounts.value(static_cast<int>(category), 0);
}

void ExecutionControlDock::setFilterText(const QString& text) {
  ensureUiBuilt();
  if (m_filterEdit) m_filterEdit->setText(text);
}

QString ExecutionControlDock::filterText() const {
  ensureUiBuilt();
  return m_filterEdit ? m_filterEdit->text() : QString();
}

bool ExecutionControlDock::focusEventPoint(uint64_t eventPointId) {
  ensureUiBuilt();
  if (!m_registry || eventPointId == 0) return false;
  const auto spec = m_registry->eventPoint(eventPointId);
  if (!spec) return false;

  const SidebarCategory targetCat = categoryForEventType(spec->type);
  if (m_filterEdit && !matchesSearchQuery(*spec, m_filterEdit->text())) {
    m_filterEdit->clear();
  }
  m_selectedEventPointId = eventPointId;
  selectCategory(targetCat);

  if (m_table) {
    for (int r = 0; r < m_table->rowCount(); ++r) {
      if (auto* cell = m_table->item(r, 0);
          cell && cell->data(Qt::UserRole).toULongLong() == eventPointId) {
        m_table->selectRow(r);
        m_table->scrollToItem(cell);
        populateDetailCard(&*spec);
        return true;
      }
    }
  }
  return false;
}

bool ExecutionControlDock::focusSourceLocation(const QString& filePath, int lineOneBased) {
  if (!m_registry || filePath.trimmed().isEmpty() || lineOneBased <= 0) return false;
  const QString absTarget = QFileInfo(filePath).absoluteFilePath();
  const QString baseTarget = QFileInfo(filePath).fileName();
  for (const auto& ep : m_registry->allEventPoints()) {
    if (ep.line == lineOneBased &&
        (QFileInfo(ep.file).absoluteFilePath() == absTarget ||
         QFileInfo(ep.file).fileName() == baseTarget)) {
      return focusEventPoint(ep.id);
    }
  }
  return false;
}

void ExecutionControlDock::setBackendAndRankSummary(DebuggerBackendKind backend, int activeRanks) {
  m_backendKind = backend;
  m_activeRankCount = (std::max)(0, activeRanks);
  if (m_uiBuilt) { updateFooterLabels(); syncActionCapabilities(); }
}

void ExecutionControlDock::setCoordinator(IBackendCoordinator* coordinator) {
  if (m_coordinator == coordinator) {
    if (m_uiBuilt) { refreshSecondaryPages(); syncActionCapabilities(); }
    return;
  }
  if (m_coordinator) disconnect(m_coordinator, nullptr, this, nullptr);
  m_coordinator = coordinator;
  if (m_coordinator) {
    connect(m_coordinator, &IBackendCoordinator::signalDispositionsReady, this,
            [this](int, const QVector<SignalDisposition>& dispositions) {
              if (m_uiBuilt) applySignalDispositions(dispositions);
            });
    connect(m_coordinator, &IBackendCoordinator::stackVariableNamesListed, this,
            [this](int, const QStringList& names) {
              m_cachedFrameVariables = names;
              if (m_uiBuilt && m_actionPipelineEditor) {
                m_actionPipelineEditor->setAvailableFrameVariables(names);
              }
            });
  }
  if (m_uiBuilt) { refreshSecondaryPages(); syncActionCapabilities(); }
}

void ExecutionControlDock::setCheckpointManager(core::execution::CheckpointManager* manager) {
  if (m_checkpointManager == manager) {
    if (m_uiBuilt) refreshSecondaryPages();
    return;
  }
  if (m_checkpointManager) disconnect(m_checkpointManager, nullptr, this, nullptr);
  m_checkpointManager = manager;
  if (m_checkpointManager) {
    connect(m_checkpointManager, &core::execution::CheckpointManager::checkpointsChanged, this,
            [this]() {
              if (m_uiBuilt) refreshSecondaryPages();
            });
  }
  if (m_uiBuilt) refreshSecondaryPages();
}

QString ExecutionControlDock::checkpointSafetyBadgeText() const {
  ensureUiBuilt();
  return m_checkpointSafetyBadge ? m_checkpointSafetyBadge->text() : QString();
}

QString ExecutionControlDock::checkpointScopeTitleText() const {
  ensureUiBuilt();
  return m_checkpointScopeLabel ? m_checkpointScopeLabel->text() : QString();
}

void ExecutionControlDock::refreshFromRegistry() {
  ensureUiBuilt();
  updateBadgeCounts();
  rebuildEventPointsTable();
  refreshSecondaryPages();
  updateFooterLabels();
}

void ExecutionControlDock::setTimepointTracker(core::execution::TimepointTracker* tracker) {
  if (m_timepointConn) QObject::disconnect(m_timepointConn);
  if (m_timepointIntervalConn) QObject::disconnect(m_timepointIntervalConn);
  if (m_timepointLogConn) QObject::disconnect(m_timepointLogConn);
  m_timepointTracker = tracker ? tracker : &core::execution::TimepointTracker::instance();
  const bool isGlobalTracker = (m_timepointTracker == &core::execution::TimepointTracker::instance());
  if (!m_timepointTracker->registry() && m_registry &&
      (!isGlobalTracker || m_registry == &core::execution::EventPointRegistry::instance())) {
    m_timepointTracker->setRegistry(m_registry);
  }
  if (!m_timepointTracker->hitHistoryStore() && m_historyStore &&
      (!isGlobalTracker || m_historyStore == &core::execution::HitHistoryStore::instance())) {
    m_timepointTracker->setHitHistoryStore(m_historyStore);
  }
  auto onTpUpdate = [this](uint64_t epId) {
    if (!m_uiBuilt) return;
    if (epId == m_selectedEventPointId) refreshTimingMetricsTab(epId);
    refreshHitHistoryTable();
  };
  m_timepointConn = connect(m_timepointTracker, &core::execution::TimepointTracker::statsUpdated, this, onTpUpdate);
  m_timepointIntervalConn = connect(
      m_timepointTracker, &core::execution::TimepointTracker::intervalRecorded, this,
      [onTpUpdate](uint64_t epId, const core::execution::TimepointHitEntry&) { onTpUpdate(epId); });
  m_timepointLogConn = connect(
      m_timepointTracker, &core::execution::TimepointTracker::logMessageRecorded, this,
      [onTpUpdate](uint64_t epId, const core::execution::TimepointHitEntry&) { onTpUpdate(epId); });
  if (m_uiBuilt && m_selectedEventPointId != 0) {
    refreshTimingMetricsTab(m_selectedEventPointId);
  }
}

void ExecutionControlDock::updateBadgeCounts() {
  m_badgeCounts.clear();
  int bp = 0, wp = 0, cp = 0, tp = 0, tm = 0, mpi = 0, dep = 0;
  if (m_registry) {
    for (const auto& ep : m_registry->allEventPoints()) {
      switch (ep.type) {
        case EventPointType::SourceBreakpoint:
        case EventPointType::SymbolicBreakpoint:
          ++bp;
          break;
        case EventPointType::Watchpoint:
          ++wp;
          break;
        case EventPointType::Catchpoint:
          ++cp;
          break;
        case EventPointType::Tracepoint:
          ++tp;
          break;
        case EventPointType::MpiEvent:
          ++mpi;
          break;
        case EventPointType::Timepoint:
          ++tm;
          break;
      }
      if (ep.dependsOnId > 0) ++dep;
    }
  }
  m_badgeCounts[static_cast<int>(SidebarCategory::Breakpoints)] = bp;
  m_badgeCounts[static_cast<int>(SidebarCategory::Watchpoints)] = wp;
  m_badgeCounts[static_cast<int>(SidebarCategory::Catchpoints)] = cp;
  m_badgeCounts[static_cast<int>(SidebarCategory::Tracepoints)] = tp;
  m_badgeCounts[static_cast<int>(SidebarCategory::Timepoints)] = tm;
  m_badgeCounts[static_cast<int>(SidebarCategory::MpiEvents)] = mpi;
  m_badgeCounts[static_cast<int>(SidebarCategory::Dependencies)] = dep;

  for (auto it = m_navRows.begin(); it != m_navRows.end(); ++it) {
    if (it.key() == static_cast<int>(SidebarCategory::CaliperProfiler)) continue;
    if (it.value().badge) {
      it.value().badge->setText(QString::number(m_badgeCounts.value(it.key(), 0)));
    }
  }
}

bool ExecutionControlDock::matchesActiveCategory(const EventPointSpec& spec) const {
  switch (m_activeCategory) {
    case SidebarCategory::Breakpoints:
      return spec.type == EventPointType::SourceBreakpoint ||
             spec.type == EventPointType::SymbolicBreakpoint;
    case SidebarCategory::Watchpoints:
      return spec.type == EventPointType::Watchpoint;
    case SidebarCategory::Catchpoints:
      return spec.type == EventPointType::Catchpoint;
    case SidebarCategory::Tracepoints:
      return spec.type == EventPointType::Tracepoint;
    case SidebarCategory::Timepoints:
      return spec.type == EventPointType::Timepoint;
    case SidebarCategory::MpiEvents:
      return spec.type == EventPointType::MpiEvent;
    case SidebarCategory::Dependencies:
      return spec.dependsOnId > 0;
    default:
      return true;
  }
}

bool ExecutionControlDock::matchesSearchQuery(const EventPointSpec& spec,
                                              const QString& query) const {
  const QString q = query.trimmed();
  if (q.isEmpty()) return true;
  const QString scopeLabel = spec.scope.toDisplayString();
  if (spec.effectiveTargetLabel().contains(q, Qt::CaseInsensitive) ||
      spec.file.contains(q, Qt::CaseInsensitive) ||
      spec.symbol.contains(q, Qt::CaseInsensitive) ||
      spec.displayCode.contains(q, Qt::CaseInsensitive) ||
      spec.condition.contains(q, Qt::CaseInsensitive) ||
      spec.groupName.contains(q, Qt::CaseInsensitive) ||
      scopeLabel.contains(q, Qt::CaseInsensitive) ||
      core::execution::eventPointTypeToString(spec.type).contains(q, Qt::CaseInsensitive)) {
    return true;
  }
  bool okRank = false;
  const int rankVal = q.toInt(&okRank);
  if (okRank && rankVal >= 0 &&
      (spec.scope.kind != core::execution::TriggerScopeKind::AllRanks) &&
      scopeLabel.contains(QString::number(rankVal))) {
    return true;
  }
  return false;
}

void ExecutionControlDock::rebuildEventPointsTable() {
  if (!m_table) return;
  m_updatingTable = true;
  const auto pal = core::managers::ThemeManager::activePalette();
  const QString query = m_filterEdit ? m_filterEdit->text() : QString();

  QVector<EventPointSpec> rows;
  if (m_registry) {
    for (const auto& ep : m_registry->allEventPoints()) {
      if (matchesActiveCategory(ep) && matchesSearchQuery(ep, query)) rows.append(ep);
    }
  }

  m_table->setRowCount(rows.size());
  int rowToSelect = -1;
  for (int i = 0; i < rows.size(); ++i) {
    const auto& ep = rows[i];
    const auto shape = shapeForEventPointType(ep.type);
    const auto scopeForColor =
        (ep.type == EventPointType::Timepoint) ? ep.effectiveStartScope() : ep.scope;
    const auto colStyle = colorStyleForScope(scopeForColor);
    const QString badge = (ep.type == EventPointType::Timepoint) ? QStringLiteral("T0") : QString();
    auto* typeItem = new QTableWidgetItem(unicodeGlyphForShape(shape));
    typeItem->setIcon(buildEventPointIcon(shape, colStyle, ep.enabled, badge, 16));
    typeItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(ep.id));
    typeItem->setTextAlignment(Qt::AlignCenter);
    typeItem->setForeground(QBrush(colStyle.fill));
    typeItem->setToolTip(
        QStringLiteral("%1 (%2)").arg(core::execution::eventPointTypeToString(ep.type), ep.displayCode));

    auto* targetItem = new QTableWidgetItem(ep.effectiveTargetLabel());
    targetItem->setToolTip(ep.effectiveTargetTooltip());
    if (!ep.enabled) targetItem->setForeground(QBrush(QColor(pal.mutedTextHex)));

    const QString scopeDisplay =
        ep.isCrossRankTimepoint()
            ? QStringLiteral("%1->%2").arg(ep.effectiveStartScope().toDisplayString(),
                                            ep.effectiveEndScope().toDisplayString())
            : scopeForColor.toDisplayString();
    auto* scopeItem = new QTableWidgetItem(scopeDisplay);
    scopeItem->setForeground(QBrush(QColor(pal.mutedTextHex)));

    auto* hitsItem = new QTableWidgetItem(QString::number(ep.hitCount));
    hitsItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);

    m_table->setItem(i, 0, typeItem);
    m_table->setItem(i, 1, targetItem);
    m_table->setItem(i, 2, scopeItem);
    m_table->setItem(i, 3, hitsItem);

    if (ep.id == m_selectedEventPointId) rowToSelect = i;
  }

  if (rowToSelect < 0 && !rows.isEmpty()) {
    rowToSelect = 0;
    m_selectedEventPointId = rows.front().id;
  }
  if (rowToSelect >= 0) {
    m_table->selectRow(rowToSelect);
    const auto spec = m_registry ? m_registry->eventPoint(m_selectedEventPointId) : std::nullopt;
    populateDetailCard(spec ? &*spec : nullptr);
  } else {
    m_selectedEventPointId = 0;
    populateDetailCard(nullptr);
  }
  m_updatingTable = false;
}

void ExecutionControlDock::updateFooterLabels() {
  if (m_backendLabel) {
    m_backendLabel->setText(m_backendKind == DebuggerBackendKind::LldbDap
                                ? QStringLiteral("LLDB")
                                : QStringLiteral("GDB/MI3"));
  }
  if (m_summaryStatsLabel) {
    const size_t total = m_registry ? m_registry->size() : 0;
    m_summaryStatsLabel->setText(
        QStringLiteral("%1 event points · %2 ranks").arg(total).arg(m_activeRankCount));
  }
}

QString ExecutionControlDock::activePageHeading() const {
  ensureUiBuilt();
  if (isEventPointsCategory(m_activeCategory)) {
    return m_pageTitleLabel ? m_pageTitleLabel->text()
                            : tr("Event Points: %1").arg(categoryTitle(m_activeCategory));
  }
  if (QWidget* page = m_secondaryPages.value(static_cast<int>(m_activeCategory), nullptr)) {
    if (auto* lbl = page->findChild<QLabel*>(QStringLiteral("secondaryPageHeading"))) {
      return lbl->text();
    }
  }
  return categoryTitle(m_activeCategory);
}

QString ExecutionControlDock::detailTargetText() const { ensureUiBuilt(); return m_detailTargetLabel ? m_detailTargetLabel->text() : QString(); }
QString ExecutionControlDock::detailDisplayCode() const { ensureUiBuilt(); return m_detailCodeLabel ? m_detailCodeLabel->text() : QString(); }
QString ExecutionControlDock::detailConditionText() const { ensureUiBuilt(); return m_generalConditionEdit ? m_generalConditionEdit->text() : QString(); }
QStringList ExecutionControlDock::configuredActionLabels() const { ensureUiBuilt(); return m_currentActionPills; }
QString ExecutionControlDock::footerBackendText() const { ensureUiBuilt(); return m_backendLabel ? m_backendLabel->text() : QString(); }
QString ExecutionControlDock::footerSummaryText() const { ensureUiBuilt(); return m_summaryStatsLabel ? m_summaryStatsLabel->text() : QString(); }

void ExecutionControlDock::reloadStyle() {
  const auto p = core::managers::ThemeManager::activePalette();
  const qreal basePt = (std::max)(8.5, core::ThemeManager::uiFont().pointSizeF());
  const QString smallPt = QString::number((std::max)(7.5, basePt - 1.5), 'f', 1);
  const QString bodyPt = QString::number((std::max)(8.5, basePt - 0.5), 'f', 1);
  const QString headPt = QString::number(basePt + 1.0, 'f', 1);
  const QString qss = QStringLiteral(
      "QWidget#ExecutionControlRoot { background: %1; color: %2; }\n"
      "QFrame#executionControlSidebar { background: %3; border-right: 1px solid %4; }\n"
      "QFrame#execNavDivider { background: %4; border: none; }\n"
      "QLabel#execNavSectionHeader { color: %5; font-size: %13pt; font-weight: 700; padding: 2px 6px; }\n"
      "QPushButton[execNavBtn=\"true\"] { text-align: left; background: transparent; color: %2; "
      "border: 1px solid transparent; border-radius: 5px; padding: 5px 8px; font-size: %14pt; }\n"
      "QPushButton[execNavBtn=\"true\"]:hover { background: %6; }\n"
      "QPushButton[execNavBtn=\"true\"]:focus { border-color: %9; }\n"
      "QPushButton[execNavBtn=\"true\"][gl_active=\"true\"] { background: %7; color: %8; border-color: %4; font-weight: 600; }\n"
      "QLabel#execPageHeading, QLabel#secondaryPageHeading { color: %2; font-size: %15pt; font-weight: 700; }\n"
      "QPushButton#newEventPointBtn { background: %9; color: %10; border: 1px solid %9; border-radius: 5px; padding: 4px 12px; font-size: %14pt; font-weight: 600; }\n"
      "QPushButton#newEventPointBtn:focus { border: 1.5px solid %2; }\n"
      "QLineEdit#eventPointsFilterEdit { background: %11; color: %2; border: 1px solid %4; border-radius: 6px; padding: 4px 8px; min-height: 24px; }\n"
      "QLineEdit#eventPointsFilterEdit:focus { border-color: %9; }\n"
      "QTableWidget { background: %1; color: %2; border: 1px solid %4; border-radius: 6px; selection-background-color: %7; selection-color: %8; }\n"
      "QHeaderView::section { background: %3; color: %5; border: none; border-bottom: 1px solid %4; padding: 4px 6px; font-size: %13pt; font-weight: 600; }\n"
      "QFrame#eventPointDetailsCard { background: %12; border: 1px solid %4; border-radius: 8px; }\n"
      "QSplitter#eventPointsVerticalSplitter::handle { background: %4; height: 4px; margin: 2px 0; border-radius: 2px; }\n"
      "QLabel#detailTargetTitle { color: %2; font-size: %15pt; font-weight: 700; }\n"
      "QLabel#detailDisplayCode { color: %5; font-family: monospace; font-size: %14pt; }\n"
      "QLabel[gl_action_pill=\"true\"] { background: %11; color: %2; border: 1px solid %4; border-radius: 4px; padding: 2px 8px; font-size: %13pt; }\n"
      "QFrame[gl_caliper_card=\"true\"] { background: %12; border: 1px solid %4; border-radius: 8px; }\n"
      "QLabel#execCaliperCardTitle { color: %2; font-size: %14pt; font-weight: 700; }\n"
      "QLabel#execCaliperMutedHint { color: %5; font-size: %13pt; }\n"
      "QLineEdit#execCaliperConfigPreview { background: %11; color: %5; border: 1px solid %4; border-radius: 5px; padding: 4px 8px; font-family: monospace; }\n"
      "QLabel#execCaliperEnvSummary { background: %11; color: %2; border: 1px solid %4; border-radius: 6px; padding: 8px 10px; font-family: monospace; font-size: %13pt; }\n"
      "QPushButton#execCaliperFooterBadge { background: %12; color: %9; border: 1px solid %4; border-radius: 4px; padding: 1px 8px; font-size: %13pt; font-weight: 600; }\n"
      "QPushButton#execCaliperFooterBadge:hover, QPushButton#execCaliperFooterBadge:focus { background: %6; border-color: %9; }\n"
      "QFrame#executionControlFooter { background: %3; border-top: 1px solid %4; }\n"
      "QLabel#executionControlBackendLabel, QLabel#executionControlSummaryLabel { color: %5; font-size: %13pt; }\n")
      .arg(p.canvasHex, p.textHex, p.headerHex, p.borderHex, p.mutedTextHex, p.hoverHex,
           p.selectionBgHex, p.selectionTextHex, p.accentHex, p.accentTextHex, p.inputHex,
           p.surfaceHex)
      .arg(smallPt, bodyPt, headPt);
  if (widget()) widget()->setStyleSheet(qss);
  if (m_caliperPresetCombo) syncAndPersistCaliperControls(false);
}

}  // namespace gridlock::ui
