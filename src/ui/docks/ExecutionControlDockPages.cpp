/**
 * @file ExecutionControlDockPages.cpp
 * @brief Context-sensitive 5-tab event-point properties card (`General`, `Conditions`,
 *        `Scope`, `Actions`, `Dependencies`) and secondary runtime/state/config pages
 *        for `ExecutionControlDock`.
 */

#include "ExecutionControlDock.hpp"

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../dialogs/debugger/CheckpointDialog.hpp"
#include "../views/editor/EventPointVisuals.hpp"

#include <QAbstractItemView>
#include <QDateTime>
#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>

namespace gridlock::ui {

namespace {

using namespace core::execution;

QString shortActionPillLabel(EventActionKind kind) {
  switch (kind) {
    case EventActionKind::Suspend:
      return QStringLiteral("Suspend");
    case EventActionKind::LogMessage:
      return QStringLiteral("Log");
    case EventActionKind::CaptureStack:
      return QStringLiteral("Stack");
    case EventActionKind::CreateCheckpoint:
      return QStringLiteral("Checkpoint");
    case EventActionKind::CaptureMemory:
      return QStringLiteral("Memory");
    case EventActionKind::ExecuteLua:
      return QStringLiteral("Lua");
    case EventActionKind::RunDebuggerCommands:
      return QStringLiteral("GDB Cmds");
    case EventActionKind::EnableEventPoint:
      return QStringLiteral("Enable");
    case EventActionKind::DisableEventPoint:
      return QStringLiteral("Disable");
    case EventActionKind::NotifyUser:
      return QStringLiteral("Notify");
  }
  return QStringLiteral("Action");
}

QString shortActionIcon(EventActionKind kind) {
  switch (kind) {
    case EventActionKind::Suspend:
      return QStringLiteral("⏸");
    case EventActionKind::LogMessage:
      return QStringLiteral("▸");
    case EventActionKind::CreateCheckpoint:
      return QStringLiteral("↺");
    case EventActionKind::CaptureStack:
      return QStringLiteral("≡");
    case EventActionKind::CaptureMemory:
      return QStringLiteral("▦");
    case EventActionKind::ExecuteLua:
      return QStringLiteral("λ");
    default:
      return QStringLiteral("•");
  }
}

}  // namespace

void ExecutionControlDock::buildDetailCard(QVBoxLayout* parentLayout) {
  m_detailCard = new QFrame(m_eventPointsPage);
  m_detailCard->setObjectName(QStringLiteral("eventPointDetailsCard"));
  auto* cardLayout = new QVBoxLayout(m_detailCard);
  cardLayout->setContentsMargins(12, 10, 12, 10);
  cardLayout->setSpacing(6);

  // Header bar inside card: [●] [main.cpp:18] [Enabled] ........... [BP-001]
  auto* hdrRow = new QHBoxLayout();
  hdrRow->setContentsMargins(0, 0, 0, 2);
  hdrRow->setSpacing(8);

  m_detailTypeGlyph = new QLabel(QStringLiteral("●"), m_detailCard);
  m_detailTargetLabel = new QLabel(tr("No event point selected"), m_detailCard);
  m_detailTargetLabel->setObjectName(QStringLiteral("detailTargetTitle"));

  m_detailEnabledCheck = new QCheckBox(tr("Enabled"), m_detailCard);
  m_detailEnabledCheck->setChecked(true);
  connect(m_detailEnabledCheck, &QCheckBox::toggled, this,
          [this](bool) { commitDetailEditsToRegistry(); });

  m_detailCodeLabel = new QLabel(QStringLiteral("—"), m_detailCard);
  m_detailCodeLabel->setObjectName(QStringLiteral("detailDisplayCode"));

  hdrRow->addWidget(m_detailTypeGlyph);
  hdrRow->addWidget(m_detailTargetLabel);
  hdrRow->addStretch(1);
  hdrRow->addWidget(m_detailEnabledCheck);
  hdrRow->addWidget(m_detailCodeLabel);
  cardLayout->addLayout(hdrRow);

  m_detailTabs = new QTabWidget(m_detailCard);
  m_detailTabs->setObjectName(QStringLiteral("eventPointDetailTabs"));

  // --- Tab 0: General (scrollable for docked layouts) ---
  auto* generalScroll = new QScrollArea(m_detailTabs);
  generalScroll->setObjectName(QStringLiteral("detailGeneralScroll"));
  generalScroll->setWidgetResizable(true);
  generalScroll->setFrameShape(QFrame::NoFrame);
  auto* generalTab = new QWidget(generalScroll);
  auto* genLayout = new QVBoxLayout(generalTab);
  genLayout->setContentsMargins(6, 8, 6, 6);
  genLayout->setSpacing(6);

  m_timepointIntervalRow = new QWidget(generalTab);
  m_timepointIntervalRow->setObjectName(QStringLiteral("detailTimepointIntervalRow"));
  auto* tpGrid = new QGridLayout(m_timepointIntervalRow);
  tpGrid->setContentsMargins(0, 0, 0, 0);
  tpGrid->setHorizontalSpacing(6);
  tpGrid->setVerticalSpacing(4);

  tpGrid->addWidget(new QLabel(tr("T0 Rank:"), m_timepointIntervalRow), 0, 0);
  m_timepointStartScopeEdit = new QLineEdit(m_timepointIntervalRow);
  m_timepointStartScopeEdit->setObjectName(QStringLiteral("detailTimepointStartScopeEdit"));
  m_timepointStartScopeEdit->setPlaceholderText(QStringLiteral("All or 1"));
  m_timepointStartScopeEdit->setMaximumWidth(84);
  connect(m_timepointStartScopeEdit, &QLineEdit::editingFinished, this,
          [this]() { commitDetailEditsToRegistry(); });
  tpGrid->addWidget(m_timepointStartScopeEdit, 0, 1);

  tpGrid->addWidget(new QLabel(tr("File:"), m_timepointIntervalRow), 0, 2);
  m_timepointStartFileEdit = new QLineEdit(m_timepointIntervalRow);
  m_timepointStartFileEdit->setObjectName(QStringLiteral("detailTimepointStartFileEdit"));
  connect(m_timepointStartFileEdit, &QLineEdit::editingFinished, this,
          [this]() { commitDetailEditsToRegistry(); });
  tpGrid->addWidget(m_timepointStartFileEdit, 0, 3);

  tpGrid->addWidget(new QLabel(tr("Line:"), m_timepointIntervalRow), 0, 4);
  m_timepointStartLineSpin = new QSpinBox(m_timepointIntervalRow);
  m_timepointStartLineSpin->setObjectName(QStringLiteral("detailTimepointStartLineSpin"));
  m_timepointStartLineSpin->setRange(1, 1000000);
  connect(m_timepointStartLineSpin, &QSpinBox::valueChanged, this,
          [this](int) { commitDetailEditsToRegistry(); });
  tpGrid->addWidget(m_timepointStartLineSpin, 0, 5);

  tpGrid->addWidget(new QLabel(tr("T1 Rank:"), m_timepointIntervalRow), 1, 0);
  m_timepointEndScopeEdit = new QLineEdit(m_timepointIntervalRow);
  m_timepointEndScopeEdit->setObjectName(QStringLiteral("detailTimepointEndScopeEdit"));
  m_timepointEndScopeEdit->setPlaceholderText(QStringLiteral("All or 2"));
  m_timepointEndScopeEdit->setMaximumWidth(84);
  connect(m_timepointEndScopeEdit, &QLineEdit::editingFinished, this,
          [this]() { commitDetailEditsToRegistry(); });
  tpGrid->addWidget(m_timepointEndScopeEdit, 1, 1);

  tpGrid->addWidget(new QLabel(tr("File:"), m_timepointIntervalRow), 1, 2);
  m_timepointEndFileEdit = new QLineEdit(m_timepointIntervalRow);
  m_timepointEndFileEdit->setObjectName(QStringLiteral("detailTimepointEndFileEdit"));
  connect(m_timepointEndFileEdit, &QLineEdit::editingFinished, this,
          [this]() { commitDetailEditsToRegistry(); });
  tpGrid->addWidget(m_timepointEndFileEdit, 1, 3);

  tpGrid->addWidget(new QLabel(tr("Line:"), m_timepointIntervalRow), 1, 4);
  m_timepointEndLineSpin = new QSpinBox(m_timepointIntervalRow);
  m_timepointEndLineSpin->setObjectName(QStringLiteral("detailTimepointEndLineSpin"));
  m_timepointEndLineSpin->setRange(0, 1000000);
  m_timepointEndLineSpin->setSpecialValueText(tr("Pending"));
  connect(m_timepointEndLineSpin, &QSpinBox::valueChanged, this,
          [this](int) { commitDetailEditsToRegistry(); });
  tpGrid->addWidget(m_timepointEndLineSpin, 1, 5);
  tpGrid->setColumnStretch(3, 1);

  m_timepointIntervalRow->setVisible(false);
  genLayout->addWidget(m_timepointIntervalRow);

  genLayout->addWidget(new QLabel(tr("Condition"), generalTab));
  m_generalConditionEdit = new QLineEdit(generalTab);
  m_generalConditionEdit->setObjectName(QStringLiteral("detailGeneralConditionEdit"));
  m_generalConditionEdit->setPlaceholderText(QStringLiteral("rank == 0 && iteration > 100"));
  connect(m_generalConditionEdit, &QLineEdit::editingFinished, this, [this]() {
    if (m_conditionsTabEdit && !m_updatingDetailUi) {
      m_conditionsTabEdit->setText(m_generalConditionEdit->text());
    }
    commitDetailEditsToRegistry();
  });
  genLayout->addWidget(m_generalConditionEdit);

  auto* policyRow = new QHBoxLayout();
  policyRow->setSpacing(8);

  auto* hitCol = new QVBoxLayout();
  hitCol->addWidget(new QLabel(tr("Hit policy"), generalTab));
  m_hitPolicyCombo = new QComboBox(generalTab);
  m_hitPolicyCombo->addItems(
      {tr("Always"), tr("Every Nth hit"), tr("After Nth hit"), tr("Once")});
  connect(m_hitPolicyCombo, &QComboBox::currentIndexChanged, this,
          [this](int) { commitDetailEditsToRegistry(); });
  hitCol->addWidget(m_hitPolicyCombo);

  auto* suspCol = new QVBoxLayout();
  suspCol->addWidget(new QLabel(tr("Suspend scope"), generalTab));
  m_suspendScopeCombo = new QComboBox(generalTab);
  m_suspendScopeCombo->addItems(
      {tr("All ranks"), tr("Triggering rank"), tr("Communicator ranks"), tr("None (non-stopping)")});
  connect(m_suspendScopeCombo, &QComboBox::currentIndexChanged, this,
          [this](int) { commitDetailEditsToRegistry(); });
  suspCol->addWidget(m_suspendScopeCombo);

  policyRow->addLayout(hitCol, 1);
  policyRow->addLayout(suspCol, 1);
  genLayout->addLayout(policyRow);

  genLayout->addWidget(new QLabel(tr("Configured actions"), generalTab));
  auto* pillsScroll = new QScrollArea(generalTab);
  pillsScroll->setObjectName(QStringLiteral("detailActionPillsScroll"));
  pillsScroll->setWidgetResizable(true);
  pillsScroll->setFrameShape(QFrame::NoFrame);
  pillsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  pillsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  pillsScroll->setMaximumHeight(36);
  m_actionPillsHost = new QWidget(pillsScroll);
  m_actionPillsLayout = new QHBoxLayout(m_actionPillsHost);
  m_actionPillsLayout->setContentsMargins(0, 0, 0, 0);
  m_actionPillsLayout->setSpacing(6);
  m_actionPillsLayout->addStretch(1);
  pillsScroll->setWidget(m_actionPillsHost);
  genLayout->addWidget(pillsScroll);
  genLayout->addStretch(1);
  generalScroll->setWidget(generalTab);
  m_detailTabs->addTab(generalScroll, tr("General"));

  // --- Tab 1: Conditions ---
  auto* condTab = new QWidget(m_detailTabs);
  auto* condLayout = new QGridLayout(condTab);
  condLayout->setContentsMargins(6, 8, 6, 6);
  condLayout->addWidget(new QLabel(tr("Expression:"), condTab), 0, 0);
  m_conditionsTabEdit = new QLineEdit(condTab);
  connect(m_conditionsTabEdit, &QLineEdit::editingFinished, this, [this]() {
    if (m_generalConditionEdit && !m_updatingDetailUi) {
      m_generalConditionEdit->setText(m_conditionsTabEdit->text());
    }
    commitDetailEditsToRegistry();
  });
  condLayout->addWidget(m_conditionsTabEdit, 0, 1);

  condLayout->addWidget(new QLabel(tr("Hit N threshold:"), condTab), 1, 0);
  m_hitThresholdSpin = new QSpinBox(condTab);
  m_hitThresholdSpin->setRange(1, 1000000);
  m_hitThresholdSpin->setValue(10);
  connect(m_hitThresholdSpin, &QSpinBox::valueChanged, this,
          [this](int) { commitDetailEditsToRegistry(); });
  condLayout->addWidget(m_hitThresholdSpin, 1, 1);

  condLayout->addWidget(new QLabel(tr("Group:"), condTab), 2, 0);
  m_groupNameEdit = new QLineEdit(condTab);
  m_groupNameEdit->setPlaceholderText(QStringLiteral("default / solver / halo"));
  connect(m_groupNameEdit, &QLineEdit::editingFinished, this,
          [this]() { commitDetailEditsToRegistry(); });
  condLayout->addWidget(m_groupNameEdit, 2, 1);
  m_detailTabs->addTab(condTab, tr("Conditions"));

  // --- Tab 2: Scope ---
  auto* scopeTab = new QWidget(m_detailTabs);
  auto* scopeLayout = new QGridLayout(scopeTab);
  scopeLayout->setContentsMargins(6, 8, 6, 6);
  scopeLayout->addWidget(new QLabel(tr("Trigger scope:"), scopeTab), 0, 0);
  m_scopeKindCombo = new QComboBox(scopeTab);
  m_scopeKindCombo->addItems({tr("All ranks"), tr("Rank range"), tr("Selected ranks"), tr("Current thread")});
  connect(m_scopeKindCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
    if (m_updatingDetailUi) return;
    const bool isAll = (idx == 0);
    if (m_scopeSpecEdit) {
      m_scopeSpecEdit->setEnabled(!isAll);
      if (isAll) { QSignalBlocker blk(m_scopeSpecEdit); m_scopeSpecEdit->clear(); }
      else {
        m_scopeSpecEdit->setPlaceholderText(idx == 1 ? QStringLiteral("0-7") : (idx == 2 ? QStringLiteral("0, 4, 8") : QStringLiteral("r0:t1")));
        if (m_scopeSpecEdit->text().trimmed().isEmpty()) { m_scopeSpecEdit->setFocus(); return; }
      }
    }
    commitDetailEditsToRegistry();
  });
  scopeLayout->addWidget(m_scopeKindCombo, 0, 1);

  scopeLayout->addWidget(new QLabel(tr("Ranks / range:"), scopeTab), 1, 0);
  m_scopeSpecEdit = new QLineEdit(scopeTab);
  m_scopeSpecEdit->setPlaceholderText(QStringLiteral("0-7 or 0, 4, 8"));
  m_scopeSpecEdit->setEnabled(false);
  connect(m_scopeSpecEdit, &QLineEdit::editingFinished, this, [this]() { commitDetailEditsToRegistry(); });
  scopeLayout->addWidget(m_scopeSpecEdit, 1, 1);
  m_detailTabs->addTab(scopeTab, tr("Scope"));

  // --- Tab 3: Actions (shared ActionPipelineEditorWidget inside compact scroll container) ---
  auto* actScroll = new QScrollArea(m_detailTabs);
  actScroll->setWidgetResizable(true);
  actScroll->setFrameShape(QFrame::NoFrame);
  auto* actTab = new QWidget(actScroll);
  auto* actLayout = new QVBoxLayout(actTab);
  actLayout->setContentsMargins(6, 8, 6, 6);
  actLayout->setSpacing(6);
  m_actionPipelineEditor = new ActionPipelineEditorWidget(m_registry, actTab);
  if (!m_cachedFrameVariables.isEmpty()) {
    m_actionPipelineEditor->setAvailableFrameVariables(m_cachedFrameVariables);
  }
  connect(m_actionPipelineEditor, &ActionPipelineEditorWidget::actionsChanged, this, [this]() { commitDetailEditsToRegistry(); });
  syncActionCapabilities();
  actLayout->addWidget(m_actionPipelineEditor);
  actLayout->addStretch(1);
  actScroll->setWidget(actTab);
  m_detailTabs->addTab(actScroll, tr("Actions"));

  // --- Tab 4: Dependencies ---
  auto* depTab = new QWidget(m_detailTabs);
  auto* depLayout = new QVBoxLayout(depTab);
  depLayout->setContentsMargins(6, 8, 6, 6);
  depLayout->addWidget(new QLabel(tr("Enable after prerequisite event point hits:"), depTab));
  m_dependsOnCombo = new QComboBox(depTab);
  connect(m_dependsOnCombo, &QComboBox::currentIndexChanged, this, [this](int) { commitDetailEditsToRegistry(); });
  depLayout->addWidget(m_dependsOnCombo);
  m_dependentsSummaryLabel = new QLabel(tr("Downstream dependents: none"), depTab);
  depLayout->addWidget(m_dependentsSummaryLabel);
  depLayout->addStretch(1);
  m_detailTabs->addTab(depTab, tr("Dependencies"));

  // --- Tab 5: Timing Metrics (per-rank latency, skew & live interval log for Timepoints) ---
  buildTimingMetricsTab();

  cardLayout->addWidget(m_detailTabs);
  m_detailCard->setMinimumHeight(isFloating() ? 200 : 120);
  if (parentLayout) parentLayout->addWidget(m_detailCard);
}

void ExecutionControlDock::syncActionCapabilities() {
  core::execution::SessionRuntimeContext ctx;
  ctx.backend = m_backendKind;
  ctx.hasAttachedRankPid = (m_coordinator && m_coordinator->pidForRank(0) > 0);
  ctx.activeRankCount = m_activeRankCount;
  if (m_actionPipelineEditor) {
    m_actionPipelineEditor->applyCapabilities(ctx);
  }
  const auto caps = core::execution::BackendCapabilities::query(m_backendKind, ctx);
  if (m_schedulerLockCombo) {
    m_schedulerLockCombo->setEnabled(caps.schedulerLocking);
  }
  if (m_schedulerLockStatusLabel) {
    m_schedulerLockStatusLabel->setText(
        caps.schedulerLocking
            ? tr("Active backend: GDB/MI3 (supported).")
            : tr("Scheduler locking is unsupported on LLDB-DAP (requires GDB/MI3)."));
  }
}

void ExecutionControlDock::setSchedulerLockingModeUi(const QString& mode, const QString& statusMessage) {
  ensureUiBuilt();
  if (m_schedulerLockCombo) {
    const int idx = m_schedulerLockCombo->findData(mode.trimmed().toLower());
    if (idx >= 0) {
      QSignalBlocker sb(m_schedulerLockCombo);
      m_schedulerLockCombo->setCurrentIndex(idx);
    }
  }
  if (m_schedulerLockStatusLabel && !statusMessage.isEmpty()) {
    m_schedulerLockStatusLabel->setText(statusMessage);
  }
}

void ExecutionControlDock::rebuildActionPills(const QVector<EventAction>& actions) {
  m_currentActionPills.clear();
  if (!m_actionPillsLayout || !m_actionPillsHost) return;

  while (QLayoutItem* item = m_actionPillsLayout->takeAt(0)) {
    if (QWidget* w = item->widget()) delete w;
    delete item;
  }
  for (const auto& act : actions) {
    QString label = shortActionPillLabel(act.kind);
    QString tooltip;
    if (act.kind == EventActionKind::ExecuteLua && !act.luaArgs.isEmpty()) {
      label = QStringLiteral("%1 (%2 args)").arg(label).arg(act.luaArgs.size());
      tooltip = core::execution::LuaArgSpec::formatArgList(act.luaArgs);
    }
    if (!m_currentActionPills.contains(label)) m_currentActionPills.append(label);
    auto* pill = new QLabel(
        QStringLiteral("%1 %2").arg(shortActionIcon(act.kind), label), m_actionPillsHost);
    pill->setProperty("gl_action_pill", true);
    if (!tooltip.isEmpty()) pill->setToolTip(tooltip);
    m_actionPillsLayout->addWidget(pill);
  }
  if (actions.isEmpty()) {
    auto* nonePill = new QLabel(tr("Non-stopping (no actions)"), m_actionPillsHost);
    nonePill->setProperty("gl_action_pill", true);
    m_actionPillsLayout->addWidget(nonePill);
  }
  m_actionPillsLayout->addStretch(1);
}

void ExecutionControlDock::populateDetailCard(const EventPointSpec* spec) {
  m_updatingDetailUi = true;
  if (!spec) {
    if (m_detailTargetLabel) {
      m_detailTargetLabel->setText(tr("No event point selected"));
      m_detailTargetLabel->setToolTip(QString());
    }
    if (m_detailCodeLabel) m_detailCodeLabel->setText(QStringLiteral("—"));
    if (m_timepointIntervalRow) m_timepointIntervalRow->setVisible(false);
    if (m_generalConditionEdit) m_generalConditionEdit->clear();
    if (m_conditionsTabEdit) m_conditionsTabEdit->clear();
    rebuildActionPills({});
    if (m_detailCard) m_detailCard->setEnabled(false);
    m_updatingDetailUi = false;
    return;
  }

  if (m_detailCard) m_detailCard->setEnabled(true);
  if (m_detailTypeGlyph) {
    const auto shape = shapeForEventPointType(spec->type);
    const auto colScope =
        (spec->type == EventPointType::Timepoint) ? spec->effectiveStartScope() : spec->scope;
    const QString badge = (spec->type == EventPointType::Timepoint) ? QStringLiteral("T0") : QString();
    m_detailTypeGlyph->setPixmap(
        buildEventPointPixmap(shape, colorStyleForScope(colScope), spec->enabled, badge, 16));
  }
  if (m_detailTargetLabel) {
    m_detailTargetLabel->setText(spec->effectiveTargetLabel());
    m_detailTargetLabel->setToolTip(spec->effectiveTargetTooltip());
  }
  if (m_detailCodeLabel) m_detailCodeLabel->setText(spec->displayCode);
  if (m_detailEnabledCheck) m_detailEnabledCheck->setChecked(spec->enabled);
  if (m_timepointIntervalRow) {
    const bool isTp = (spec->type == EventPointType::Timepoint);
    m_timepointIntervalRow->setVisible(isTp);
    if (isTp) {
      if (m_timepointStartScopeEdit) {
        m_timepointStartScopeEdit->setText(spec->effectiveStartScope().toDisplayString());
      }
      if (m_timepointStartFileEdit) m_timepointStartFileEdit->setText(spec->file);
      if (m_timepointStartLineSpin) m_timepointStartLineSpin->setValue((std::max)(1, spec->line));
      if (m_timepointEndScopeEdit) {
        m_timepointEndScopeEdit->setText(spec->effectiveEndScope().toDisplayString());
      }
      if (m_timepointEndFileEdit) {
        m_timepointEndFileEdit->setText(spec->endFile.trimmed().isEmpty() ? spec->file : spec->endFile);
      }
      if (m_timepointEndLineSpin) m_timepointEndLineSpin->setValue((std::max)(0, spec->endLine));
    }
  }
  if (m_generalConditionEdit) m_generalConditionEdit->setText(spec->condition);
  if (m_conditionsTabEdit) m_conditionsTabEdit->setText(spec->condition);
  if (m_groupNameEdit) m_groupNameEdit->setText(spec->groupName);

  if (m_hitPolicyCombo) {
    int hpIdx = 0;
    if (spec->hitPolicy.kind == HitPolicyKind::EveryNthHit) hpIdx = 1;
    else if (spec->hitPolicy.kind == HitPolicyKind::AfterNthHit) hpIdx = 2;
    else if (spec->hitPolicy.kind == HitPolicyKind::Once) hpIdx = 3;
    m_hitPolicyCombo->setCurrentIndex(hpIdx);
  }
  if (m_hitThresholdSpin) {
    m_hitThresholdSpin->setValue(static_cast<int>(std::max<uint32_t>(1, spec->hitPolicy.threshold)));
  }

  if (m_suspendScopeCombo) {
    int ssIdx = 3;
    for (const auto& a : spec->actions) {
      if (a.kind == EventActionKind::Suspend) {
        if (a.suspendScope == SuspendScope::AllRanks) ssIdx = 0;
        else if (a.suspendScope == SuspendScope::TriggeringRank) ssIdx = 1;
        else ssIdx = 2;
        break;
      }
    }
    m_suspendScopeCombo->setCurrentIndex(ssIdx);
  }

  if (m_scopeKindCombo && m_scopeSpecEdit) {
    const bool isAll = (spec->scope.kind == TriggerScopeKind::AllRanks);
    m_scopeKindCombo->setCurrentIndex(static_cast<int>(spec->scope.kind));
    m_scopeSpecEdit->setEnabled(!isAll);
    m_scopeSpecEdit->setText(isAll ? QString() : spec->scope.toDisplayString());
  }

  if (m_actionPipelineEditor) {
    m_actionPipelineEditor->setRegistry(m_registry, spec->id);
    m_actionPipelineEditor->setActions(spec->actions);
  }

  if (m_dependsOnCombo && m_registry) {
    m_dependsOnCombo->clear();
    m_dependsOnCombo->addItem(tr("None"), QVariant::fromValue<qulonglong>(0));
    int selDepIdx = 0;
    QStringList downstreamCodes;
    for (const auto& ep : m_registry->allEventPoints()) {
      if (ep.id == spec->id) continue;
      const int idx = m_dependsOnCombo->count();
      m_dependsOnCombo->addItem(
          QStringLiteral("%1 — %2").arg(ep.displayCode, ep.effectiveTargetLabel()),
          QVariant::fromValue<qulonglong>(ep.id));
      if (spec->dependsOnId == ep.id) selDepIdx = idx;
      if (ep.dependsOnId == spec->id) {
        downstreamCodes.append(ep.displayCode);
      }
    }
    m_dependsOnCombo->setCurrentIndex(selDepIdx);
    if (m_dependentsSummaryLabel) {
      m_dependentsSummaryLabel->setText(
          downstreamCodes.isEmpty()
              ? tr("Downstream dependents: none")
              : tr("Downstream dependents: %1").arg(downstreamCodes.join(QStringLiteral(", "))));
    }
  }

  if (m_detailTabs && m_timingMetricsTab) {
    const int tmIdx = m_detailTabs->indexOf(m_timingMetricsTab);
    if (tmIdx >= 0) {
      m_detailTabs->setTabVisible(tmIdx, spec->type == EventPointType::Timepoint);
    }
  }
  if (spec->type == EventPointType::Timepoint) {
    refreshTimingMetricsTab(spec->id);
  }

  rebuildActionPills(spec->actions);
  reloadStyle();
  m_updatingDetailUi = false;
}

void ExecutionControlDock::commitDetailEditsToRegistry() {
  if (m_updatingDetailUi || !m_registry || m_selectedEventPointId == 0) return;
  auto current = m_registry->eventPoint(m_selectedEventPointId);
  if (!current) return;

  EventPointSpec updated = *current;
  if (m_detailEnabledCheck) updated.enabled = m_detailEnabledCheck->isChecked();
  if (updated.type == EventPointType::Timepoint) {
    if (m_timepointStartScopeEdit) {
      updated.startScope = TriggerScope::parseSpec(m_timepointStartScopeEdit->text());
    }
    if (m_timepointStartFileEdit && !m_timepointStartFileEdit->text().trimmed().isEmpty()) {
      updated.file = m_timepointStartFileEdit->text().trimmed();
    }
    if (m_timepointStartLineSpin) updated.line = m_timepointStartLineSpin->value();
    if (m_timepointEndScopeEdit) {
      updated.endScope = TriggerScope::parseSpec(m_timepointEndScopeEdit->text());
    }
    if (m_timepointEndFileEdit && !m_timepointEndFileEdit->text().trimmed().isEmpty()) {
      updated.endFile = m_timepointEndFileEdit->text().trimmed();
    }
    if (m_timepointEndLineSpin) {
      updated.endLine = m_timepointEndLineSpin->value();
      const QString effEnd = updated.endFile.trimmed().isEmpty() ? updated.file : updated.endFile;
      if (updated.endLine > 0 && !effEnd.trimmed().isEmpty()) {
        const QString base = (effEnd == QStringLiteral("<buffer>"))
                                 ? effEnd
                                 : QFileInfo(effEnd).fileName();
        updated.endTarget = QStringLiteral("%1:%2").arg(base).arg(updated.endLine);
      } else if (updated.endLine <= 0) {
        updated.endTarget.clear();
      }
    }
    updated.target.clear();
  }
  if (m_generalConditionEdit) updated.condition = m_generalConditionEdit->text().trimmed();
  if (m_groupNameEdit) updated.groupName = m_groupNameEdit->text().trimmed();

  if (m_hitPolicyCombo) {
    const uint32_t n = m_hitThresholdSpin ? static_cast<uint32_t>((std::max)(1, m_hitThresholdSpin->value())) : 1u;
    switch (m_hitPolicyCombo->currentIndex()) {
      case 1: updated.hitPolicy = HitPolicy::everyNth(n); break;
      case 2: updated.hitPolicy = HitPolicy::afterNth(n); break;
      case 3: updated.hitPolicy = HitPolicy::once(); break;
      default: updated.hitPolicy = HitPolicy::always(); break;
    }
  }
  if (m_scopeKindCombo && m_scopeSpecEdit) {
    const QString rawScope = m_scopeSpecEdit->text().trimmed();
    if (m_scopeKindCombo->currentIndex() == 0) updated.scope = TriggerScope::allRanks();
    else if (!rawScope.isEmpty()) updated.scope = TriggerScope::parseSpec(rawScope);
  }
  if (m_dependsOnCombo) updated.dependsOnId = m_dependsOnCombo->currentData().toULongLong();
  if (m_actionPipelineEditor) {
    SuspendScope sc = SuspendScope::AllRanks;
    if (m_suspendScopeCombo && m_suspendScopeCombo->currentIndex() == 1) sc = SuspendScope::TriggeringRank;
    else if (m_suspendScopeCombo && m_suspendScopeCombo->currentIndex() == 2) sc = SuspendScope::CommunicatorRanks;
    const bool allowSuspend = (!m_suspendScopeCombo || m_suspendScopeCombo->currentIndex() != 3);
    updated.actions = m_actionPipelineEditor->buildActions(sc, allowSuspend);
  }

  (void)m_registry->updateEventPoint(updated);
}

void ExecutionControlDock::buildSecondaryPages() {
  auto makePage = [&](SidebarCategory cat, const QString& subtitle) -> QVBoxLayout* {
    auto* page = new QWidget(m_contentStack);
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(14, 12, 14, 12);
    v->setSpacing(8);
    auto* hdr = new QLabel(categoryTitle(cat), page);
    hdr->setObjectName(QStringLiteral("secondaryPageHeading"));
    v->addWidget(hdr);
    auto* sub = new QLabel(subtitle, page);
    sub->setWordWrap(true);
    v->addWidget(sub);
    m_contentStack->addWidget(page);
    m_secondaryPages.insert(static_cast<int>(cat), page);
    return v;
  };

  // 1. Signal Disposition (interactive Stop / Print / Pass matrix bound to coordinator)
  if (auto* v = makePage(SidebarCategory::SignalDisposition,
                         tr("Configure POSIX signal stop, print, and pass-to-program policies across MPI ranks."))) {
    const QStringList sigs = {QStringLiteral("SIGINT"),  QStringLiteral("SIGSEGV"),
                              QStringLiteral("SIGFPE"),  QStringLiteral("SIGABRT"),
                              QStringLiteral("SIGPIPE"), QStringLiteral("SIGBUS"),
                              QStringLiteral("SIGTERM"), QStringLiteral("SIGUSR1"),
                              QStringLiteral("SIGUSR2")};
    m_signalTable = new QTableWidget(sigs.size(), 4, v->parentWidget());
    m_signalTable->setObjectName(QStringLiteral("execSignalDispositionTable"));
    m_signalTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_signalTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_signalTable->setHorizontalHeaderLabels({tr("Signal"), tr("Stop"), tr("Print"), tr("Pass")});
    m_signalTable->verticalHeader()->setVisible(false);
    m_signalTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int r = 0; r < sigs.size(); ++r) {
      m_signalTable->setItem(r, 0, new QTableWidgetItem(sigs[r]));
      const bool defStop = (r < 4 || r == 5 || r == 6);
      const bool defPass = (r != 0);
      auto* stopCb = new QCheckBox(m_signalTable);
      auto* printCb = new QCheckBox(m_signalTable);
      auto* passCb = new QCheckBox(m_signalTable);
      stopCb->setChecked(defStop);
      printCb->setChecked(true);
      passCb->setChecked(defPass);
      const QString sigName = sigs[r];
      auto dispatchSig = [this, sigName, stopCb, printCb, passCb]() {
        if (!m_coordinator) return;
        SignalDispositionFlags flags = SignalDispositionFlag::None;
        if (stopCb->isChecked()) flags |= SignalDispositionFlag::Stop;
        if (printCb->isChecked()) flags |= SignalDispositionFlag::Print;
        if (passCb->isChecked()) flags |= SignalDispositionFlag::Pass;
        m_coordinator->setSignalDisposition(sigName, flags);
      };
      connect(stopCb, &QCheckBox::toggled, this, [dispatchSig](bool) { dispatchSig(); });
      connect(printCb, &QCheckBox::toggled, this, [dispatchSig](bool) { dispatchSig(); });
      connect(passCb, &QCheckBox::toggled, this, [dispatchSig](bool) { dispatchSig(); });
      m_signalTable->setCellWidget(r, 1, stopCb);
      m_signalTable->setCellWidget(r, 2, printCb);
      m_signalTable->setCellWidget(r, 3, passCb);
    }
    v->addWidget(m_signalTable, 1);
    auto* btn = new QPushButton(tr("Open Signals & Catchpoints Matrix..."), v->parentWidget());
    connect(btn, &QPushButton::clicked, this, &ExecutionControlDock::openSignalsDialogRequested);
    v->addWidget(btn);
  }

  // 2. Execution Scope & Scheduler Locking
  if (auto* v = makePage(SidebarCategory::ExecutionScope,
                         tr("Control default MPI rank stepping, GDB scheduler-locking, and collective-wait resume protection."))) {
    v->addWidget(new QLabel(tr("Default MPI stepping scope:"), v->parentWidget()));
    auto* scopeCombo = new QComboBox(v->parentWidget());
    scopeCombo->addItems({tr("All MPI ranks (lockstep)"), tr("Focused rank only")});
    connect(scopeCombo, &QComboBox::currentIndexChanged, this,
            [this](int idx) { emit executionScopePolicyChanged(idx == 0); });
    v->addWidget(scopeCombo);

    v->addWidget(new QLabel(tr("Scheduler locking (set scheduler-locking):"), v->parentWidget()));
    m_schedulerLockCombo = new QComboBox(v->parentWidget());
    m_schedulerLockCombo->setObjectName(QStringLiteral("execSchedulerLockCombo"));
    m_schedulerLockCombo->setAccessibleName(tr("Scheduler locking mode"));
    m_schedulerLockCombo->addItem(tr("off - Other threads run freely"), QStringLiteral("off"));
    m_schedulerLockCombo->addItem(tr("step - Lock other threads while stepping"), QStringLiteral("step"));
    m_schedulerLockCombo->addItem(tr("on - Lock all other threads during continue/step"), QStringLiteral("on"));
    m_schedulerLockCombo->addItem(tr("replay - Lock other threads during reverse replay"), QStringLiteral("replay"));
    connect(m_schedulerLockCombo, &QComboBox::currentIndexChanged, this, [this](int) {
      if (!m_schedulerLockCombo) return;
      const QString mode = m_schedulerLockCombo->currentData().toString();
      emit schedulerLockingModeChanged(mode);
    });
    v->addWidget(m_schedulerLockCombo);
    m_schedulerLockStatusLabel = new QLabel(tr("Active backend: GDB/MI3 (supported)."), v->parentWidget());
    m_schedulerLockStatusLabel->setObjectName(QStringLiteral("execSchedulerLockStatusLabel"));
    m_schedulerLockStatusLabel->setAccessibleName(tr("Scheduler locking status"));
    m_schedulerLockStatusLabel->setWordWrap(true);
    v->addWidget(m_schedulerLockStatusLabel);
    v->addStretch(1);
  }

  // 3. Per-Rank Process Checkpoints (honest `Not Evaluated` safety state + rolling retention)
  if (auto* v = makePage(SidebarCategory::Checkpoints,
                         tr("Copy-on-Write (`fork`) per-rank process checkpoints on Linux GDB/MI3 targets."))) {
    m_checkpointScopeLabel = new QLabel(
        tr("Per-Rank Process Checkpoints (local fork CoW — distinct from coordinated distributed MPI snapshots)"),
        v->parentWidget());
    m_checkpointScopeLabel->setWordWrap(true);
    v->addWidget(m_checkpointScopeLabel);

    auto* safetyRow = new QHBoxLayout();
    m_checkpointSafetyBadge = new QLabel(QStringLiteral("Not Evaluated"), v->parentWidget());
    m_checkpointSafetyBadge->setObjectName(QStringLiteral("execCheckpointSafetyBadge"));
    m_checkpointSafetySummary = new QLabel(
        tr("No live rank PID attached; safety scan has not been evaluated yet."), v->parentWidget());
    m_checkpointSafetySummary->setWordWrap(true);
    safetyRow->addWidget(m_checkpointSafetyBadge);
    safetyRow->addWidget(m_checkpointSafetySummary, 1);
    v->addLayout(safetyRow);

    auto* retRow = new QHBoxLayout();
    retRow->addWidget(new QLabel(tr("Rolling retention cap (max checkpoints per rank):"), v->parentWidget()));
    m_checkpointRetentionSpin = new QSpinBox(v->parentWidget());
    m_checkpointRetentionSpin->setRange(1, 256);
    m_checkpointRetentionSpin->setValue(16);
    connect(m_checkpointRetentionSpin, &QSpinBox::valueChanged, this, [this](int val) {
      if (m_checkpointManager) m_checkpointManager->setMaxRetainedPerRank(val);
    });
    retRow->addWidget(m_checkpointRetentionSpin);
    retRow->addStretch(1);
    v->addLayout(retRow);

    m_checkpointsTable = new QTableWidget(0, 5, v->parentWidget());
    m_checkpointsTable->setObjectName(QStringLiteral("execCheckpointsTable"));
    m_checkpointsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_checkpointsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_checkpointsTable->setHorizontalHeaderLabels({tr("ID"), tr("Event"), tr("Rank"), tr("Callsite"), tr("Timestamp")});
    m_checkpointsTable->verticalHeader()->setVisible(false);
    m_checkpointsTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    v->addWidget(m_checkpointsTable, 1);

    auto* btn = new QPushButton(tr("Open Process Checkpoints Dialog..."), v->parentWidget());
    connect(btn, &QPushButton::clicked, this, &ExecutionControlDock::openCheckpointsDialogRequested);
    v->addWidget(btn);
  }

  // 4. Snapshots
  if (auto* v = makePage(SidebarCategory::Snapshots, tr("Stack and memory buffer snapshots captured by `ActionPipeline` on hit."))) {
    m_snapshotsTable = new QTableWidget(0, 4, v->parentWidget());
    m_snapshotsTable->setObjectName(QStringLiteral("execSnapshotsTable"));
    m_snapshotsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_snapshotsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_snapshotsTable->setHorizontalHeaderLabels({tr("Code"), tr("Rank"), tr("Frames"), tr("Memory Bytes")});
    m_snapshotsTable->verticalHeader()->setVisible(false);
    m_snapshotsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    v->addWidget(m_snapshotsTable, 1);
  }

  // 5. Hit History
  if (auto* v = makePage(SidebarCategory::HitHistory,
                         tr("Chronological log of triggered event points, T0 -> T1 timing intervals, logpoint messages, and warnings."))) {
    m_hitHistoryFilterEdit = new QLineEdit(v->parentWidget());
    m_hitHistoryFilterEdit->setObjectName(QStringLiteral("hitHistoryFilterEdit"));
    m_hitHistoryFilterEdit->setPlaceholderText(
        tr("Filter by code (e.g. TM-001), target, rank, or output..."));
    m_hitHistoryFilterEdit->setClearButtonEnabled(true);
    connect(m_hitHistoryFilterEdit, &QLineEdit::textChanged, this,
            [this](const QString&) { refreshHitHistoryTable(); });
    v->addWidget(m_hitHistoryFilterEdit);

    m_hitHistoryTable = new QTableWidget(0, 5, v->parentWidget());
    m_hitHistoryTable->setObjectName(QStringLiteral("execHitHistoryTable"));
    m_hitHistoryTable->setHorizontalHeaderLabels(
        {tr("Code"), tr("Target"), tr("Rank"), tr("Hit #"), tr("Details / Output")});
    m_hitHistoryTable->verticalHeader()->setVisible(false);
    m_hitHistoryTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_hitHistoryTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_hitHistoryTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_hitHistoryTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    v->addWidget(m_hitHistoryTable, 1);
  }

  // 6. Groups & Presets
  if (auto* v = makePage(SidebarCategory::GroupsAndPresets, tr("Manage named event-point groups and workspace presets."))) {
    buildGroupsAndPresetsPage(v);
  }
  if (auto* v = makePage(SidebarCategory::Defaults, tr("Default creation settings for new breakpoints, watchpoints, and tracepoints."))) {
    auto* defScope = new QComboBox(v->parentWidget());
    defScope->addItems({tr("Suspend all ranks"), tr("Suspend triggering rank only")});
    QSettings ini(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    defScope->setCurrentIndex(std::clamp(ini.value(QStringLiteral("execution_control/default_suspend_scope"), 0).toInt(), 0, 1));
    connect(defScope, &QComboBox::currentIndexChanged, this, [](int idx) {
      QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("execution_control/default_suspend_scope"), std::clamp(idx, 0, 1));
    });
    v->addWidget(new QLabel(tr("Default breakpoint suspend scope:"), v->parentWidget()));
    v->addWidget(defScope); v->addStretch(1);
  }

  buildCaliperProfilerPage();
}

void ExecutionControlDock::refreshSecondaryPages() {
  if (m_checkpointSafetyBadge && m_checkpointSafetySummary) {
    const auto rep = inspectProcessCheckpointSafety(m_coordinator ? m_coordinator->pidForRank(0) : 0);
    m_checkpointSafetyBadge->setText(rep.badgeText); m_checkpointSafetySummary->setText(rep.summary);
    const auto pal = core::managers::ThemeManager::activePalette();
    QString bg = pal.surfaceHex, fg = pal.mutedTextHex;
    if (rep.level == SafetyLevel::Safe) { bg = pal.successBgHex; fg = pal.successHex; }
    else if (rep.level == SafetyLevel::Warning) { bg = pal.warningBgHex; fg = pal.warningHex; }
    else if (rep.level == SafetyLevel::BlockedOrUnsafe) { bg = pal.errorBgHex; fg = pal.errorHex; }
    m_checkpointSafetyBadge->setStyleSheet(QStringLiteral("background: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 2px 8px; font-weight: 700;").arg(bg, fg, pal.borderHex));
  }
  if (m_checkpointsTable && m_checkpointManager) {
    const auto ckpts = m_checkpointManager->records();
    m_checkpointsTable->setRowCount(ckpts.size());
    for (int i = 0; i < ckpts.size(); ++i) {
      m_checkpointsTable->setItem(i, 0, new QTableWidgetItem(QString::number(ckpts[i].checkpointId)));
      m_checkpointsTable->setItem(i, 1, new QTableWidgetItem(ckpts[i].eventPointCode));
      m_checkpointsTable->setItem(i, 2, new QTableWidgetItem(QString::number(ckpts[i].rank)));
      m_checkpointsTable->setItem(i, 3, new QTableWidgetItem(ckpts[i].callsite));
      m_checkpointsTable->setItem(i, 4, new QTableWidgetItem(QDateTime::fromMSecsSinceEpoch(ckpts[i].timestampMs).toString(QStringLiteral("HH:mm:ss"))));
    }
    if (m_checkpointRetentionSpin) { QSignalBlocker sb(m_checkpointRetentionSpin); m_checkpointRetentionSpin->setValue(m_checkpointManager->maxRetainedPerRank()); }
  }
  refreshGroupsAndPresetsPage();
  if (!m_historyStore) return;
  refreshHitHistoryTable();
  const auto recs = m_historyStore->records();
  if (m_snapshotsTable) {
    m_snapshotsTable->setRowCount(recs.size());
    for (int i = 0; i < recs.size(); ++i) {
      m_snapshotsTable->setItem(i, 0, new QTableWidgetItem(recs[i].displayCode));
      m_snapshotsTable->setItem(i, 1, new QTableWidgetItem(QString::number(recs[i].rank)));
      m_snapshotsTable->setItem(i, 2, new QTableWidgetItem(QString::number(recs[i].capturedFrames.size())));
      m_snapshotsTable->setItem(i, 3, new QTableWidgetItem(QString::number(recs[i].capturedMemory.size())));
    }
  }
}

}  // namespace gridlock::ui
