/**
 * @file EventPointEditorDialog.cpp
 * @brief Universal Create Event Point dialog (`EventPointEditorDialog`) UI construction,
 *        dynamic type-specific target forms, `BackendCapabilities` gating, live preview,
 *        and ThemeManager dark/light palette styling.
 */

#include "EventPointEditorDialog.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QButtonGroup>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QStandardItemModel>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

using namespace core::execution;

QString humanTypeLabel(EventPointType type) {
  switch (type) {
    case EventPointType::SourceBreakpoint:
      return QStringLiteral("Source breakpoint");
    case EventPointType::SymbolicBreakpoint:
      return QStringLiteral("Symbolic breakpoint");
    case EventPointType::Watchpoint:
      return QStringLiteral("Data watchpoint");
    case EventPointType::Catchpoint:
      return QStringLiteral("Catchpoint");
    case EventPointType::Tracepoint:
      return QStringLiteral("Tracepoint");
    case EventPointType::MpiEvent:
      return QStringLiteral("MPI event");
  }
  return QStringLiteral("Event point");
}

}  // namespace

EventPointEditorDialog::EventPointEditorDialog(
    EventPointRegistry* registry,
    IBackendCoordinator* coordinator,
    QWidget* parent)
    : QDialog(parent),
      m_registry(registry ? registry : &EventPointRegistry::instance()),
      m_coordinator(coordinator) {
  setObjectName(QStringLiteral("EventPointEditorDialog"));
  setWindowTitle(tr("Create Event Point"));
  setMinimumWidth(480);

  // Default permissive local GDB context until caller supplies live session state.
  m_runtimeCtx.backend = DebuggerBackendKind::GdbMi3;
  m_runtimeCtx.hasAttachedRankPid = true;
  m_runtimeCtx.hasLuaHost = true;

  buildUi();
  repopulateTargetEventPointCombos();
  applyCapabilityConstraints();
  updateActionParamVisibility();
  updateLivePreview();
  reloadStyle();

  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });
}

void EventPointEditorDialog::buildUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(18, 16, 18, 16);
  root->setSpacing(10);

  // Header: ⊕ Create Event Point
  auto* hdrRow = new QHBoxLayout();
  hdrRow->setSpacing(8);
  auto* hdrIcon = new QLabel(QStringLiteral("⊕"), this);
  hdrIcon->setObjectName(QStringLiteral("createEventDialogIcon"));
  auto* hdrTitle = new QLabel(tr("Create Event Point"), this);
  hdrTitle->setObjectName(QStringLiteral("createEventDialogTitle"));
  hdrRow->addWidget(hdrIcon);
  hdrRow->addWidget(hdrTitle);
  hdrRow->addStretch(1);
  root->addLayout(hdrRow);

  auto* topDivider = new QFrame(this);
  topDivider->setObjectName(QStringLiteral("eventDialogDivider"));
  topDivider->setFixedHeight(1);
  root->addWidget(topDivider);

  // Event type selector
  root->addWidget(new QLabel(tr("Event type"), this));
  m_eventTypeCombo = new QComboBox(this);
  m_eventTypeCombo->setObjectName(QStringLiteral("eventTypeCombo"));
  m_eventTypeCombo->addItem(tr("Source breakpoint"), static_cast<int>(EventPointType::SourceBreakpoint));
  m_eventTypeCombo->addItem(tr("Symbolic / Function breakpoint"),
                            static_cast<int>(EventPointType::SymbolicBreakpoint));
  m_eventTypeCombo->addItem(tr("Data watchpoint"), static_cast<int>(EventPointType::Watchpoint));
  m_eventTypeCombo->addItem(tr("Catchpoint"), static_cast<int>(EventPointType::Catchpoint));
  m_eventTypeCombo->addItem(tr("Tracepoint / Logpoint"), static_cast<int>(EventPointType::Tracepoint));
  m_eventTypeCombo->addItem(tr("MPI Event"), static_cast<int>(EventPointType::MpiEvent));
  connect(m_eventTypeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
    if (m_updatingUi) return;
    setEventType(static_cast<EventPointType>(idx));
  });
  root->addWidget(m_eventTypeCombo);

  // Dynamic type-specific target fields
  m_targetStack = new QStackedWidget(this);
  m_targetStack->setObjectName(QStringLiteral("eventTargetFieldsStack"));
  buildTargetStackPages();
  root->addWidget(m_targetStack);

  // Condition (optional)
  root->addWidget(new QLabel(tr("Condition (optional)"), this));
  m_conditionEdit = new QLineEdit(this);
  m_conditionEdit->setObjectName(QStringLiteral("eventConditionEdit"));
  m_conditionEdit->setPlaceholderText(QStringLiteral("C/C++ expression"));
  connect(m_conditionEdit, &QLineEdit::textChanged, this, [this](const QString&) { updateLivePreview(); });
  root->addWidget(m_conditionEdit);

  // Trigger scope
  root->addWidget(new QLabel(tr("Trigger scope"), this));
  auto* scopeRow = new QHBoxLayout();
  scopeRow->setSpacing(14);
  auto* scopeGroup = new QButtonGroup(this);
  m_allRanksRadio = new QRadioButton(tr("All ranks"), this);
  m_allRanksRadio->setObjectName(QStringLiteral("scopeAllRanksRadio"));
  m_allRanksRadio->setChecked(true);
  m_selectedRanksRadio = new QRadioButton(tr("Selected ranks"), this);
  m_selectedRanksRadio->setObjectName(QStringLiteral("scopeSelectedRanksRadio"));
  m_currentThreadRadio = new QRadioButton(tr("Current thread"), this);
  m_currentThreadRadio->setObjectName(QStringLiteral("scopeCurrentThreadRadio"));
  scopeGroup->addButton(m_allRanksRadio, 0);
  scopeGroup->addButton(m_selectedRanksRadio, 1);
  scopeGroup->addButton(m_currentThreadRadio, 2);
  scopeRow->addWidget(m_allRanksRadio);
  scopeRow->addWidget(m_selectedRanksRadio);
  scopeRow->addWidget(m_currentThreadRadio);
  scopeRow->addStretch(1);
  root->addLayout(scopeRow);

  m_selectedRanksEdit = new QLineEdit(this);
  m_selectedRanksEdit->setObjectName(QStringLiteral("selectedRanksEdit"));
  m_selectedRanksEdit->setPlaceholderText(QStringLiteral("Rank range or list, e.g. 0-7 or 0, 4, 8"));
  m_selectedRanksEdit->setEnabled(false);
  connect(scopeGroup, &QButtonGroup::idToggled, this, [this](int, bool) {
    if (m_selectedRanksEdit && m_selectedRanksRadio) {
      m_selectedRanksEdit->setEnabled(m_selectedRanksRadio->isChecked());
    }
    updateLivePreview();
  });
  connect(m_selectedRanksEdit, &QLineEdit::textChanged, this,
          [this](const QString&) { updateLivePreview(); });
  root->addWidget(m_selectedRanksEdit);

  auto* midDivider = new QFrame(this);
  midDivider->setObjectName(QStringLiteral("eventDialogDivider"));
  midDivider->setFixedHeight(1);
  root->addWidget(midDivider);

  // Actions on hit (2-column checklist + inline parameter inputs)
  buildActionsSection(root);

  // Live Configuration preview card
  m_previewCard = new QFrame(this);
  m_previewCard->setObjectName(QStringLiteral("configPreviewCard"));
  auto* prevLayout = new QVBoxLayout(m_previewCard);
  prevLayout->setContentsMargins(12, 10, 12, 10);
  prevLayout->setSpacing(3);
  auto* prevCaption = new QLabel(tr("Configuration preview"), m_previewCard);
  prevCaption->setObjectName(QStringLiteral("configPreviewCaption"));
  m_previewHeadline = new QLabel(QStringLiteral("Source breakpoint · main.cpp:18"), m_previewCard);
  m_previewHeadline->setObjectName(QStringLiteral("configPreviewHeadline"));
  m_previewSubline = new QLabel(QStringLiteral("All ranks · 1 configured actions"), m_previewCard);
  m_previewSubline->setObjectName(QStringLiteral("configPreviewSubline"));
  prevLayout->addWidget(prevCaption);
  prevLayout->addWidget(m_previewHeadline);
  prevLayout->addWidget(m_previewSubline);
  root->addWidget(m_previewCard);

  // Full-width "Copy example configuration" button
  m_copyConfigBtn = new QPushButton(tr("Copy example configuration"), this);
  m_copyConfigBtn->setObjectName(QStringLiteral("copyExampleConfigBtn"));
  m_copyConfigBtn->setCursor(Qt::PointingHandCursor);
  connect(m_copyConfigBtn, &QPushButton::clicked, this,
          &EventPointEditorDialog::copyExampleConfigurationToClipboard);
  root->addWidget(m_copyConfigBtn);

  // Footer action buttons: Cancel + Create Event Point
  auto* btnRow = new QHBoxLayout();
  btnRow->addStretch(1);
  m_cancelBtn = new QPushButton(tr("Cancel"), this);
  m_createBtn = new QPushButton(tr("Create Event Point"), this);
  m_createBtn->setObjectName(QStringLiteral("confirmCreateEventPointBtn"));
  m_createBtn->setDefault(true);
  connect(m_cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
  connect(m_createBtn, &QPushButton::clicked, this, &EventPointEditorDialog::accept);
  btnRow->addWidget(m_cancelBtn);
  btnRow->addWidget(m_createBtn);
  root->addLayout(btnRow);
}

void EventPointEditorDialog::buildTargetStackPages() {
  // 0. Source breakpoint
  {
    auto* p = new QWidget(m_targetStack);
    auto* v = new QVBoxLayout(p);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    v->addWidget(new QLabel(tr("File and line"), p));
    m_sourceLocEdit = new QLineEdit(p);
    m_sourceLocEdit->setPlaceholderText(QStringLiteral("main.cpp:18"));
    connect(m_sourceLocEdit, &QLineEdit::textChanged, this, [this](const QString&) { updateLivePreview(); });
    v->addWidget(m_sourceLocEdit);
    m_targetStack->addWidget(p);
  }
  // 1. Symbolic / Function breakpoint
  {
    auto* p = new QWidget(m_targetStack);
    auto* v = new QVBoxLayout(p);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    v->addWidget(new QLabel(tr("C++ symbol / signature"), p));
    m_symbolEdit = new QLineEdit(p);
    m_symbolEdit->setPlaceholderText(QStringLiteral("MPI_Allreduce or solver::step"));
    m_pendingCheck = new QCheckBox(tr("Pending shared-library resolution (-f)"), p);
    m_pendingCheck->setChecked(true);
    connect(m_symbolEdit, &QLineEdit::textChanged, this, [this](const QString&) { updateLivePreview(); });
    v->addWidget(m_symbolEdit);
    v->addWidget(m_pendingCheck);
    m_targetStack->addWidget(p);
  }
  // 2. Data watchpoint
  {
    auto* p = new QWidget(m_targetStack);
    auto* v = new QVBoxLayout(p);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    v->addWidget(new QLabel(tr("Variable / address expression"), p));
    auto* row = new QHBoxLayout();
    m_watchExprEdit = new QLineEdit(p);
    m_watchExprEdit->setPlaceholderText(QStringLiteral("residual_norm"));
    m_watchAccessCombo = new QComboBox(p);
    m_watchAccessCombo->addItems({tr("Write"), tr("Read"), tr("Read/Write")});
    connect(m_watchExprEdit, &QLineEdit::textChanged, this, [this](const QString&) { updateLivePreview(); });
    connect(m_watchAccessCombo, &QComboBox::currentIndexChanged, this, [this](int) { updateLivePreview(); });
    row->addWidget(m_watchExprEdit, 1);
    row->addWidget(m_watchAccessCombo);
    v->addLayout(row);
    m_targetStack->addWidget(p);
  }
  // 3. Catchpoint
  {
    auto* p = new QWidget(m_targetStack);
    auto* v = new QVBoxLayout(p);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    v->addWidget(new QLabel(tr("Catch kind and optional filter"), p));
    auto* row = new QHBoxLayout();
    m_catchKindCombo = new QComboBox(p);
    m_catchKindCombo->addItem(tr("C++ throw"), static_cast<int>(CatchpointEventKind::CppThrow));
    m_catchKindCombo->addItem(tr("C++ catch"), static_cast<int>(CatchpointEventKind::CppCatch));
    m_catchKindCombo->addItem(tr("syscall"), static_cast<int>(CatchpointEventKind::Syscall));
    m_catchKindCombo->addItem(tr("fork"), static_cast<int>(CatchpointEventKind::Fork));
    m_catchKindCombo->addItem(tr("exec"), static_cast<int>(CatchpointEventKind::Exec));
    m_catchFilterEdit = new QLineEdit(p);
    m_catchFilterEdit->setPlaceholderText(QStringLiteral("Optional regex or syscall (e.g. futex)"));
    connect(m_catchKindCombo, &QComboBox::currentIndexChanged, this, [this](int) { updateLivePreview(); });
    connect(m_catchFilterEdit, &QLineEdit::textChanged, this, [this](const QString&) { updateLivePreview(); });
    row->addWidget(m_catchKindCombo);
    row->addWidget(m_catchFilterEdit, 1);
    v->addLayout(row);
    m_targetStack->addWidget(p);
  }
  // 4. Tracepoint / Logpoint
  {
    auto* p = new QWidget(m_targetStack);
    auto* v = new QVBoxLayout(p);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    v->addWidget(new QLabel(tr("Location or symbol & log format string"), p));
    m_traceLocEdit = new QLineEdit(p);
    m_traceLocEdit->setPlaceholderText(QStringLiteral("solver.cpp:248 or MPI_Send"));
    m_traceFormatEdit = new QLineEdit(p);
    m_traceFormatEdit->setPlaceholderText(QStringLiteral("rank={rank} iter={iter} norm={norm}"));
    connect(m_traceLocEdit, &QLineEdit::textChanged, this, [this](const QString&) { updateLivePreview(); });
    connect(m_traceFormatEdit, &QLineEdit::textChanged, this, [this](const QString& txt) {
      if (m_actionLogEdit && m_actionLogEdit->text() != txt) m_actionLogEdit->setText(txt);
      updateLivePreview();
    });
    v->addWidget(m_traceLocEdit);
    v->addWidget(m_traceFormatEdit);
    m_targetStack->addWidget(p);
  }
  // 5. MPI Event
  {
    auto* p = new QWidget(m_targetStack);
    auto* v = new QVBoxLayout(p);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    v->addWidget(new QLabel(tr("MPI function / collective"), p));
    auto* row = new QHBoxLayout();
    m_mpiSymbolCombo = new QComboBox(p);
    m_mpiSymbolCombo->setEditable(true);
    m_mpiSymbolCombo->addItems(
        {QStringLiteral("MPI_Allreduce"), QStringLiteral("MPI_Barrier"),
         QStringLiteral("MPI_Send"), QStringLiteral("MPI_Isend"),
         QStringLiteral("MPI_Irecv"), QStringLiteral("MPI_Wait"),
         QStringLiteral("MPI_Waitall"), QStringLiteral("MPI_Bcast"),
         QStringLiteral("MPI_Reduce")});
    m_mpiKindCombo = new QComboBox(p);
    m_mpiKindCombo->addItems({tr("Collective Call"), tr("Point-to-Point Call"),
                              tr("Collective Mismatch"), tr("Progress-Spin Timeout"),
                              tr("Unmatched Request")});
    connect(m_mpiSymbolCombo, &QComboBox::currentTextChanged, this,
            [this](const QString&) { updateLivePreview(); });
    connect(m_mpiKindCombo, &QComboBox::currentIndexChanged, this,
            [this](int) { updateLivePreview(); });
    row->addWidget(m_mpiSymbolCombo, 1);
    row->addWidget(m_mpiKindCombo);
    v->addLayout(row);
    m_targetStack->addWidget(p);
  }
}

void EventPointEditorDialog::buildActionsSection(QVBoxLayout* rootLayout) {
  auto* secTitle = new QLabel(tr("Actions on hit"), this);
  secTitle->setObjectName(QStringLiteral("actionsSectionTitle"));
  rootLayout->addWidget(secTitle);

  auto* grid = new QGridLayout();
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(18);
  grid->setVerticalSpacing(4);

  const QList<QPair<EventActionKind, QString>> defs = {
      {EventActionKind::Suspend, tr("Suspend execution")},
      {EventActionKind::LogMessage, tr("Log message")},
      {EventActionKind::CaptureStack, tr("Capture stack")},
      {EventActionKind::CreateCheckpoint, tr("Create checkpoint")},
      {EventActionKind::CaptureMemory, tr("Capture memory")},
      {EventActionKind::ExecuteLua, tr("Execute Lua script")},
      {EventActionKind::RunDebuggerCommands, tr("Run debugger commands")},
      {EventActionKind::EnableEventPoint, tr("Enable event point")},
      {EventActionKind::DisableEventPoint, tr("Disable event point")},
      {EventActionKind::NotifyUser, tr("Notify user")},
  };

  for (int i = 0; i < defs.size(); ++i) {
    auto* cb = new QCheckBox(defs[i].second, this);
    cb->setChecked(defs[i].first == EventActionKind::Suspend);
    m_actionChecks.insert(static_cast<int>(defs[i].first), cb);
    connect(cb, &QCheckBox::toggled, this, [this](bool) {
      updateActionParamVisibility();
      updateLivePreview();
    });
    grid->addWidget(cb, i / 2, i % 2);
  }
  rootLayout->addLayout(grid);

  auto makeParamRow = [&](const QString& label, QWidget* field) -> QWidget* {
    auto* host = new QWidget(this);
    auto* h = new QHBoxLayout(host);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(6);
    h->addWidget(new QLabel(label, host));
    h->addWidget(field, 1);
    host->setVisible(false);
    rootLayout->addWidget(host);
    return host;
  };

  m_actionLogEdit = new QLineEdit(this);
  m_actionLogEdit->setPlaceholderText(QStringLiteral("rank={rank} residual={residual}"));
  connect(m_actionLogEdit, &QLineEdit::textChanged, this, [this](const QString& txt) {
    if (m_traceFormatEdit && m_traceFormatEdit->text() != txt) m_traceFormatEdit->setText(txt);
  });
  m_logParamRow = makeParamRow(tr("Log message:"), m_actionLogEdit);

  auto* memBox = new QWidget(this);
  auto* memH = new QHBoxLayout(memBox);
  memH->setContentsMargins(0, 0, 0, 0);
  m_actionMemExprEdit = new QLineEdit(memBox);
  m_actionMemExprEdit->setPlaceholderText(QStringLiteral("buf_ptr"));
  m_actionMemBytesSpin = new QSpinBox(memBox);
  m_actionMemBytesSpin->setRange(8, 65536);
  m_actionMemBytesSpin->setValue(256);
  memH->addWidget(m_actionMemExprEdit, 1);
  memH->addWidget(m_actionMemBytesSpin);
  m_memParamRow = makeParamRow(tr("Capture memory:"), memBox);

  m_actionLuaEdit = new QLineEdit(this);
  m_actionLuaEdit->setPlaceholderText(QStringLiteral("gl.api.log('event hit')"));
  m_luaParamRow = makeParamRow(tr("Lua script:"), m_actionLuaEdit);

  m_actionGdbCmdEdit = new QLineEdit(this);
  m_actionGdbCmdEdit->setPlaceholderText(QStringLiteral("bt 4; info locals"));
  m_gdbCmdParamRow = makeParamRow(tr("Debugger commands:"), m_actionGdbCmdEdit);

  m_enableTargetCombo = new QComboBox(this);
  m_enableTargetRow = makeParamRow(tr("Enable target:"), m_enableTargetCombo);

  m_disableTargetCombo = new QComboBox(this);
  m_disableTargetRow = makeParamRow(tr("Disable target:"), m_disableTargetCombo);

  m_actionNotifyEdit = new QLineEdit(this);
  m_actionNotifyEdit->setPlaceholderText(QStringLiteral("Threshold reached on rank"));
  m_notifyParamRow = makeParamRow(tr("Notification:"), m_actionNotifyEdit);
}

void EventPointEditorDialog::setEventType(EventPointType type) {
  m_updatingUi = true;
  const int idx = static_cast<int>(type);
  if (m_eventTypeCombo && m_eventTypeCombo->currentIndex() != idx) {
    m_eventTypeCombo->setCurrentIndex(idx);
  }
  if (m_targetStack && idx >= 0 && idx < m_targetStack->count()) {
    m_targetStack->setCurrentIndex(idx);
  }
  // Tracepoint / Logpoint defaults to non-stopping LogMessage (`Suspend` unchecked!)
  if (type == EventPointType::Tracepoint) {
    setActionChecked(EventActionKind::Suspend, false);
    setActionChecked(EventActionKind::LogMessage, true);
  } else if (!isActionChecked(EventActionKind::Suspend)) {
    setActionChecked(EventActionKind::Suspend, true);
  }
  m_updatingUi = false;
  applyCapabilityConstraints();
  updateActionParamVisibility();
  updateLivePreview();
}

EventPointType EventPointEditorDialog::eventType() const {
  if (!m_eventTypeCombo) return EventPointType::SourceBreakpoint;
  return static_cast<EventPointType>(m_eventTypeCombo->currentIndex());
}

void EventPointEditorDialog::setRuntimeContext(const SessionRuntimeContext& ctx) {
  m_runtimeCtx = ctx;
  applyCapabilityConstraints();
  updateLivePreview();
}

void EventPointEditorDialog::applyCapabilityConstraints() {
  const auto caps = BackendCapabilities::query(m_runtimeCtx.backend, m_runtimeCtx);
  auto gateAction = [&](EventActionKind kind, bool allowed) {
    if (QCheckBox* cb = actionCheckBox(kind)) {
      EventAction probe;
      probe.kind = kind;
      const auto val = BackendCapabilities::validateAction(probe, m_runtimeCtx);
      cb->setEnabled(allowed && val.supported);
      cb->setToolTip(val.supported ? QString() : val.reason);
      if (!cb->isEnabled() && cb->isChecked()) cb->setChecked(false);
    }
  };
  gateAction(EventActionKind::CreateCheckpoint, caps.cowProcessCheckpoints);
  gateAction(EventActionKind::ExecuteLua, caps.luaActionExecution);
  gateAction(EventActionKind::RunDebuggerCommands, caps.debuggerCommandLists);

  if (m_catchKindCombo) {
    if (auto* model = qobject_cast<QStandardItemModel*>(m_catchKindCombo->model())) {
      for (int i = 0; i < model->rowCount(); ++i) {
        const auto kind = static_cast<CatchpointEventKind>(m_catchKindCombo->itemData(i).toInt());
        bool ok = true;
        if (kind == CatchpointEventKind::Syscall) ok = caps.syscallCatchpoints;
        else if (kind == CatchpointEventKind::Fork || kind == CatchpointEventKind::Exec) {
          ok = caps.forkExecCatchpoints;
        }
        if (auto* item = model->item(i)) {
          item->setFlags(ok ? (item->flags() | Qt::ItemIsEnabled)
                            : (item->flags() & ~Qt::ItemIsEnabled));
        }
      }
    }
  }
  if (m_watchAccessCombo) {
    if (auto* model = qobject_cast<QStandardItemModel*>(m_watchAccessCombo->model())) {
      for (int i : {1, 2}) {
        if (auto* item = model->item(i)) {
          item->setFlags(caps.readWatchpoints ? (item->flags() | Qt::ItemIsEnabled)
                                              : (item->flags() & ~Qt::ItemIsEnabled));
        }
      }
    }
  }
}

void EventPointEditorDialog::updateActionParamVisibility() {
  if (m_logParamRow) {
    m_logParamRow->setVisible(isActionChecked(EventActionKind::LogMessage) &&
                              eventType() != EventPointType::Tracepoint);
  }
  if (m_memParamRow) m_memParamRow->setVisible(isActionChecked(EventActionKind::CaptureMemory));
  if (m_luaParamRow) m_luaParamRow->setVisible(isActionChecked(EventActionKind::ExecuteLua));
  if (m_gdbCmdParamRow) {
    m_gdbCmdParamRow->setVisible(isActionChecked(EventActionKind::RunDebuggerCommands));
  }
  if (m_enableTargetRow) {
    m_enableTargetRow->setVisible(isActionChecked(EventActionKind::EnableEventPoint));
  }
  if (m_disableTargetRow) {
    m_disableTargetRow->setVisible(isActionChecked(EventActionKind::DisableEventPoint));
  }
  if (m_notifyParamRow) m_notifyParamRow->setVisible(isActionChecked(EventActionKind::NotifyUser));
}

void EventPointEditorDialog::updateLivePreview() {
  const EventPointSpec spec = buildSpec();
  const QString tgt = spec.effectiveTargetLabel().trimmed().isEmpty()
                          ? tr("(unset)")
                          : spec.effectiveTargetLabel();
  if (m_previewHeadline) {
    m_previewHeadline->setText(QStringLiteral("%1 · %2").arg(humanTypeLabel(spec.type), tgt));
  }
  if (m_previewSubline) {
    const QString scopeStr = (spec.scope.kind == TriggerScopeKind::AllRanks)
                                 ? tr("All ranks")
                                 : spec.scope.toDisplayString();
    QString sub = QStringLiteral("%1 · %2 configured actions").arg(scopeStr).arg(spec.actions.size());
    if (!spec.condition.isEmpty()) sub += QStringLiteral(" · if (%1)").arg(spec.condition);
    m_previewSubline->setText(sub);
  }
}

QCheckBox* EventPointEditorDialog::actionCheckBox(EventActionKind kind) const {
  return m_actionChecks.value(static_cast<int>(kind), nullptr);
}

void EventPointEditorDialog::setActionChecked(EventActionKind kind, bool checked) {
  if (QCheckBox* cb = actionCheckBox(kind)) {
    if (cb->isEnabled() || !checked) cb->setChecked(checked);
  }
}

bool EventPointEditorDialog::isActionChecked(EventActionKind kind) const {
  const QCheckBox* cb = actionCheckBox(kind);
  return cb && cb->isChecked();
}

QString EventPointEditorDialog::previewHeadlineText() const {
  return m_previewHeadline ? m_previewHeadline->text() : QString();
}

QString EventPointEditorDialog::previewSublineText() const {
  return m_previewSubline ? m_previewSubline->text() : QString();
}

void EventPointEditorDialog::reloadStyle() {
  const auto p = core::managers::ThemeManager::activePalette();
  setStyleSheet(QStringLiteral(
      "QDialog#EventPointEditorDialog { background: %1; color: %2; }\n"
      "QStackedWidget#eventTargetFieldsStack, QStackedWidget#eventTargetFieldsStack > QWidget { background: transparent; border: none; }\n"
      "QLabel { color: %2; font-size: 8.5pt; }\n"
      "QLabel#createEventDialogIcon { color: %3; font-size: 11pt; font-weight: 700; }\n"
      "QLabel#createEventDialogTitle, QLabel#actionsSectionTitle { color: %2; font-size: 9.5pt; font-weight: 700; }\n"
      "QFrame#eventDialogDivider { background: %4; border: none; }\n"
      "QLineEdit, QComboBox, QSpinBox { background: %5; color: %2; border: 1px solid %4; "
      "border-radius: 6px; padding: 4px 8px; min-height: 24px; }\n"
      "QCheckBox, QRadioButton { color: %2; spacing: 7px; font-size: 8.5pt; }\n"
      "QCheckBox:disabled { color: %6; }\n"
      "QFrame#configPreviewCard { background: %7; border: 1px solid %4; border-radius: 8px; }\n"
      "QLabel#configPreviewCaption, QLabel#configPreviewSubline { color: %6; font-size: 8pt; }\n"
      "QLabel#configPreviewHeadline { color: %2; font-size: 9pt; font-weight: 700; }\n"
      "QPushButton { background: %7; color: %2; border: 1px solid %4; border-radius: 6px; "
      "padding: 5px 12px; font-size: 8.5pt; }\n"
      "QPushButton:hover { border-color: %3; }\n"
      "QPushButton#confirmCreateEventPointBtn { background: %3; color: %8; border-color: %3; font-weight: 600; }\n")
      .arg(p.canvasHex, p.textHex, p.accentHex, p.borderHex, p.inputHex, p.mutedTextHex,
           p.surfaceHex, p.accentTextHex));
}

}  // namespace gridlock::ui
