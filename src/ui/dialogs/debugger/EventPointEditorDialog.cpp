/**
 * @file EventPointEditorDialog.cpp
 * @brief Universal Create Event Point dialog (`EventPointEditorDialog`) UI construction,
 *        dynamic type-specific target forms, `BackendCapabilities` gating, live preview,
 *        and ThemeManager dark/light palette styling.
 */

#include "EventPointEditorDialog.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QButtonGroup>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QScreen>
#include <QStandardItemModel>
#include <QVBoxLayout>
#include <algorithm>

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
    case EventPointType::Timepoint:
      return QStringLiteral("Timepoint");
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
  fitDialogToScreen();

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

  // Scrollable body between pinned header and pinned footer so expanded actions never clip buttons off-screen
  m_formScrollArea = new QScrollArea(this);
  m_formScrollArea->setObjectName(QStringLiteral("eventPointFormScrollArea"));
  m_formScrollArea->setWidgetResizable(true);
  m_formScrollArea->setFrameShape(QFrame::NoFrame);
  m_formScrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_formScrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

  auto* formBody = new QWidget(m_formScrollArea);
  formBody->setObjectName(QStringLiteral("eventPointFormBody"));
  auto* bodyLayout = new QVBoxLayout(formBody);
  bodyLayout->setContentsMargins(0, 0, 4, 0);
  bodyLayout->setSpacing(10);

  // Event type selector
  bodyLayout->addWidget(new QLabel(tr("Event type"), formBody));
  m_eventTypeCombo = new QComboBox(formBody);
  m_eventTypeCombo->setObjectName(QStringLiteral("eventTypeCombo"));
  m_eventTypeCombo->addItem(tr("Source breakpoint"), static_cast<int>(EventPointType::SourceBreakpoint));
  m_eventTypeCombo->addItem(tr("Symbolic / Function breakpoint"),
                            static_cast<int>(EventPointType::SymbolicBreakpoint));
  m_eventTypeCombo->addItem(tr("Data watchpoint"), static_cast<int>(EventPointType::Watchpoint));
  m_eventTypeCombo->addItem(tr("Catchpoint"), static_cast<int>(EventPointType::Catchpoint));
  m_eventTypeCombo->addItem(tr("Tracepoint / Logpoint"), static_cast<int>(EventPointType::Tracepoint));
  m_eventTypeCombo->addItem(tr("MPI Event"), static_cast<int>(EventPointType::MpiEvent));
  m_eventTypeCombo->addItem(tr("Timepoint"), static_cast<int>(EventPointType::Timepoint));
  connect(m_eventTypeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
    if (m_updatingUi) return;
    setEventType(static_cast<EventPointType>(idx));
  });
  bodyLayout->addWidget(m_eventTypeCombo);

  // Dynamic type-specific target fields (compact height tracking active page only)
  m_targetStack = new QStackedWidget(formBody);
  m_targetStack->setObjectName(QStringLiteral("eventTargetFieldsStack"));
  m_targetStack->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  buildTargetStackPages();
  connect(m_targetStack, &QStackedWidget::currentChanged, this,
          [this](int) { updateTargetStackGeometry(); });
  bodyLayout->addWidget(m_targetStack);
  updateTargetStackGeometry();

  // Condition (optional)
  bodyLayout->addWidget(new QLabel(tr("Condition (optional)"), formBody));
  m_conditionEdit = new QLineEdit(formBody);
  m_conditionEdit->setObjectName(QStringLiteral("eventConditionEdit"));
  m_conditionEdit->setPlaceholderText(QStringLiteral("C/C++ expression"));
  connect(m_conditionEdit, &QLineEdit::textChanged, this, [this](const QString&) { updateLivePreview(); });
  bodyLayout->addWidget(m_conditionEdit);

  // Trigger scope
  bodyLayout->addWidget(new QLabel(tr("Trigger scope"), formBody));
  auto* scopeRow = new QHBoxLayout();
  scopeRow->setSpacing(14);
  auto* scopeGroup = new QButtonGroup(formBody);
  m_allRanksRadio = new QRadioButton(tr("All ranks"), formBody);
  m_allRanksRadio->setObjectName(QStringLiteral("scopeAllRanksRadio"));
  m_allRanksRadio->setChecked(true);
  m_selectedRanksRadio = new QRadioButton(tr("Selected ranks"), formBody);
  m_selectedRanksRadio->setObjectName(QStringLiteral("scopeSelectedRanksRadio"));
  m_currentThreadRadio = new QRadioButton(tr("Current thread"), formBody);
  m_currentThreadRadio->setObjectName(QStringLiteral("scopeCurrentThreadRadio"));
  scopeGroup->addButton(m_allRanksRadio, 0);
  scopeGroup->addButton(m_selectedRanksRadio, 1);
  scopeGroup->addButton(m_currentThreadRadio, 2);
  scopeRow->addWidget(m_allRanksRadio);
  scopeRow->addWidget(m_selectedRanksRadio);
  scopeRow->addWidget(m_currentThreadRadio);
  scopeRow->addStretch(1);
  bodyLayout->addLayout(scopeRow);

  m_selectedRanksEdit = new QLineEdit(formBody);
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
  bodyLayout->addWidget(m_selectedRanksEdit);

  auto* midDivider = new QFrame(formBody);
  midDivider->setObjectName(QStringLiteral("eventDialogDivider"));
  midDivider->setFixedHeight(1);
  bodyLayout->addWidget(midDivider);

  // Actions on hit (2-column checklist + inline parameter inputs)
  buildActionsSection(bodyLayout);

  // Live Configuration preview card
  m_previewCard = new QFrame(formBody);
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
  bodyLayout->addWidget(m_previewCard);

  // Full-width "Copy example configuration" button
  m_copyConfigBtn = new QPushButton(tr("Copy example configuration"), formBody);
  m_copyConfigBtn->setObjectName(QStringLiteral("copyExampleConfigBtn"));
  m_copyConfigBtn->setCursor(Qt::PointingHandCursor);
  connect(m_copyConfigBtn, &QPushButton::clicked, this,
          &EventPointEditorDialog::copyExampleConfigurationToClipboard);
  bodyLayout->addWidget(m_copyConfigBtn);
  bodyLayout->addStretch(1);

  m_formScrollArea->setWidget(formBody);
  root->addWidget(m_formScrollArea, 1);

  // Pinned inline validation banner (shown on empty/invalid submission)
  m_validationLabel = new QLabel(this);
  m_validationLabel->setObjectName(QStringLiteral("eventPointValidationLabel"));
  m_validationLabel->setWordWrap(true);
  m_validationLabel->hide();
  root->addWidget(m_validationLabel);

  // Pinned footer action bar using QDialogButtonBox for OS-native ordering & Escape dismissal
  auto* footerBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  footerBox->setObjectName(QStringLiteral("eventPointFooterBox"));
  m_cancelBtn = footerBox->button(QDialogButtonBox::Cancel);
  m_createBtn = footerBox->button(QDialogButtonBox::Ok);
  if (m_createBtn) {
    m_createBtn->setText(tr("Create Event Point"));
    m_createBtn->setObjectName(QStringLiteral("confirmCreateEventPointBtn"));
    m_createBtn->setDefault(true);
  }
  connect(footerBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(footerBox, &QDialogButtonBox::accepted, this, &EventPointEditorDialog::accept);
  root->addWidget(footerBox);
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
    connect(m_sourceLocEdit, &QLineEdit::textChanged, this, [this](const QString&) {
      clearValidationMessage();
      updateLivePreview();
    });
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
    connect(m_symbolEdit, &QLineEdit::textChanged, this, [this](const QString&) {
      clearValidationMessage();
      updateLivePreview();
    });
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
    connect(m_watchExprEdit, &QLineEdit::textChanged, this, [this](const QString&) {
      clearValidationMessage();
      updateLivePreview();
    });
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
    connect(m_catchKindCombo, &QComboBox::currentIndexChanged, this, [this](int) {
      clearValidationMessage();
      updateLivePreview();
    });
    connect(m_catchFilterEdit, &QLineEdit::textChanged, this, [this](const QString&) {
      clearValidationMessage();
      updateLivePreview();
    });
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
    connect(m_traceLocEdit, &QLineEdit::textChanged, this, [this](const QString&) {
      clearValidationMessage();
      updateLivePreview();
    });
    connect(m_traceFormatEdit, &QLineEdit::textChanged, this, [this](const QString& txt) {
      if (m_actionEditor) m_actionEditor->setLogMessageText(txt);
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
         QStringLiteral("MPI_Reduce"), QStringLiteral("GOMP_parallel"),
         QStringLiteral("__kmpc_fork_call"), QStringLiteral("GOMP_barrier"),
         QStringLiteral("__kmpc_barrier"), QStringLiteral("omp_set_lock")});
    m_mpiKindCombo = new QComboBox(p);
    m_mpiKindCombo->setObjectName(QStringLiteral("eventPointMpiKindCombo"));
    m_mpiKindCombo->addItem(tr("Collective Call"), static_cast<int>(MpiEventKind::CollectiveCall));
    m_mpiKindCombo->addItem(tr("Point-to-Point Call"), static_cast<int>(MpiEventKind::PointToPointCall));
    m_mpiKindCombo->addItem(tr("Collective Mismatch"), static_cast<int>(MpiEventKind::CollectiveMismatch));
    m_mpiKindCombo->addItem(tr("Unmatched Request / Leak"), static_cast<int>(MpiEventKind::RequestLeak));
    m_mpiKindCombo->addItem(tr("Rank Divergence / Progress-Spin"), static_cast<int>(MpiEventKind::RankDivergence));
    m_mpiKindCombo->addItem(tr("MPI_Finalize Reached"), static_cast<int>(MpiEventKind::FinalizeReached));
    m_mpiKindCombo->addItem(tr("OpenMP Parallel Enter"), static_cast<int>(MpiEventKind::OpenMpParallelEnter));
    m_mpiKindCombo->addItem(tr("OpenMP Parallel Exit"), static_cast<int>(MpiEventKind::OpenMpParallelExit));
    m_mpiKindCombo->addItem(tr("OpenMP Barrier Stall"), static_cast<int>(MpiEventKind::OpenMpBarrierStall));
    m_mpiKindCombo->addItem(tr("OpenMP Lock Contention"), static_cast<int>(MpiEventKind::OpenMpLockContention));
    connect(m_mpiSymbolCombo, &QComboBox::currentTextChanged, this, [this](const QString&) {
      clearValidationMessage();
      updateLivePreview();
    });
    connect(m_mpiKindCombo, &QComboBox::currentIndexChanged, this,
            [this](int) { updateLivePreview(); });
    row->addWidget(m_mpiSymbolCombo, 1);
    row->addWidget(m_mpiKindCombo);
    v->addLayout(row);
    m_targetStack->addWidget(p);
  }
  // 6. Timepoint (Start -> End paired per-rank timing)
  {
    auto* p = new QWidget(m_targetStack);
    auto* v = new QVBoxLayout(p);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    v->addWidget(new QLabel(tr("Start location"), p));
    m_timepointStartEdit = new QLineEdit(p);
    m_timepointStartEdit->setObjectName(QStringLiteral("timepointStartEdit"));
    m_timepointStartEdit->setPlaceholderText(QStringLiteral("solver.cpp:112 or compute_step"));
    connect(m_timepointStartEdit, &QLineEdit::textChanged, this, [this](const QString&) {
      clearValidationMessage();
      updateLivePreview();
    });
    v->addWidget(m_timepointStartEdit);

    v->addWidget(new QLabel(tr("End location"), p));
    m_timepointEndEdit = new QLineEdit(p);
    m_timepointEndEdit->setObjectName(QStringLiteral("timepointEndEdit"));
    m_timepointEndEdit->setPlaceholderText(QStringLiteral("solver.cpp:189 or compute_step_end"));
    connect(m_timepointEndEdit, &QLineEdit::textChanged, this, [this](const QString&) {
      clearValidationMessage();
      updateLivePreview();
    });
    v->addWidget(m_timepointEndEdit);

    m_timepointInlineLensCheck = new QCheckBox(tr("Show inline timing lens at End target"), p);
    m_timepointInlineLensCheck->setChecked(true);
    v->addWidget(m_timepointInlineLensCheck);
    m_targetStack->addWidget(p);
  }
}

void EventPointEditorDialog::buildActionsSection(QVBoxLayout* rootLayout) {
  auto* secTitle = new QLabel(tr("Actions on hit"), this);
  secTitle->setObjectName(QStringLiteral("actionsSectionTitle"));
  rootLayout->addWidget(secTitle);

  m_actionEditor = new ActionPipelineEditorWidget(m_registry, this);
  connect(m_actionEditor, &ActionPipelineEditorWidget::actionsChanged, this, [this]() {
    updateActionParamVisibility();
    updateLivePreview();
  });
  connect(m_actionEditor, &ActionPipelineEditorWidget::logMessageEdited, this,
          [this](const QString& txt) {
            if (m_traceFormatEdit && m_traceFormatEdit->text() != txt) {
              m_traceFormatEdit->setText(txt);
            }
          });
  connect(m_actionEditor, &ActionPipelineEditorWidget::layoutHeightChanged, this,
          [this]() { fitDialogToScreen(); });
  rootLayout->addWidget(m_actionEditor);
}

void EventPointEditorDialog::updateTargetStackGeometry() {
  if (!m_targetStack) return;
  const int curIdx = m_targetStack->currentIndex();
  for (int i = 0; i < m_targetStack->count(); ++i) {
    if (QWidget* page = m_targetStack->widget(i)) {
      const bool active = (i == curIdx);
      page->setSizePolicy(QSizePolicy::Preferred,
                          active ? QSizePolicy::Preferred : QSizePolicy::Ignored);
      if (active) page->adjustSize();
    }
  }
  m_targetStack->updateGeometry();
  if (m_formScrollArea && m_formScrollArea->widget()) {
    if (auto* bodyLay = m_formScrollArea->widget()->layout()) bodyLay->activate();
  }
  if (layout()) layout()->activate();
  fitDialogToScreen();
}

void EventPointEditorDialog::fitDialogToScreen() {
  int maxH = 680;
  QScreen* scr = screen();
  if (!scr) scr = QGuiApplication::primaryScreen();
  if (scr && scr->availableGeometry().isValid()) {
    maxH = (std::max)(360, scr->availableGeometry().height() - 48);
  }
  setMaximumHeight(maxH);
  const int targetW = (std::max)(width(), (std::max)(minimumWidth(), 520));
  int desiredH = sizeHint().height();
  if (m_formScrollArea && m_formScrollArea->widget()) {
    m_formScrollArea->widget()->adjustSize();
    const int bodyH = m_formScrollArea->widget()->sizeHint().height();
    const int chromeH = (std::max)(0, sizeHint().height() - m_formScrollArea->sizeHint().height());
    desiredH = bodyH + chromeH + 16;
  }
  const int minH = (std::min)(420, maxH);
  resize(targetW, std::clamp(desiredH, minH, maxH));
}

void EventPointEditorDialog::clearValidationMessage() {
  if (m_validationLabel && m_validationLabel->isVisible()) {
    m_validationLabel->clear();
    m_validationLabel->hide();
  }
}

void EventPointEditorDialog::showValidationError(const QString& message, QWidget* focusTarget) {
  if (m_validationLabel) {
    m_validationLabel->setText(message);
    m_validationLabel->show();
  }
  if (focusTarget) {
    if (m_formScrollArea) m_formScrollArea->ensureWidgetVisible(focusTarget);
    focusTarget->setFocus(Qt::OtherFocusReason);
  }
}

QWidget* EventPointEditorDialog::activeTargetFocusWidget() const {
  switch (eventType()) {
    case EventPointType::SourceBreakpoint:
      return m_sourceLocEdit;
    case EventPointType::SymbolicBreakpoint:
      return m_symbolEdit;
    case EventPointType::Watchpoint:
      return m_watchExprEdit;
    case EventPointType::Catchpoint:
      return m_catchFilterEdit ? static_cast<QWidget*>(m_catchFilterEdit)
                               : static_cast<QWidget*>(m_catchKindCombo);
    case EventPointType::Tracepoint:
      return m_traceLocEdit;
    case EventPointType::MpiEvent:
      return m_mpiSymbolCombo;
    case EventPointType::Timepoint:
      return m_timepointStartEdit;
  }
  return m_sourceLocEdit;
}

void EventPointEditorDialog::setEventType(EventPointType type) {
  m_updatingUi = true;
  clearValidationMessage();
  const int idx = static_cast<int>(type);
  if (m_eventTypeCombo && m_eventTypeCombo->currentIndex() != idx) {
    m_eventTypeCombo->setCurrentIndex(idx);
  }
  if (m_targetStack && idx >= 0 && idx < m_targetStack->count()) {
    m_targetStack->setCurrentIndex(idx);
  }
  // Tracepoint / Logpoint and Timepoint default to non-stopping (`Suspend` unchecked!)
  if (type == EventPointType::Tracepoint) {
    setActionChecked(EventActionKind::Suspend, false);
    setActionChecked(EventActionKind::LogMessage, true);
  } else if (type == EventPointType::Timepoint) {
    setActionChecked(EventActionKind::Suspend, false);
  } else if (!isActionChecked(EventActionKind::Suspend)) {
    setActionChecked(EventActionKind::Suspend, true);
  }
  m_updatingUi = false;
  updateTargetStackGeometry();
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
  if (m_actionEditor) {
    m_actionEditor->applyCapabilities(m_runtimeCtx);
  }

  auto ensureEnabledSelection = [](QComboBox* combo, QStandardItemModel* model) {
    if (!combo || !model) return;
    const int cur = combo->currentIndex();
    if (cur >= 0 && cur < model->rowCount()) {
      if (auto* item = model->item(cur); item && (item->flags() & Qt::ItemIsEnabled)) return;
    }
    for (int i = 0; i < model->rowCount(); ++i) {
      if (auto* item = model->item(i); item && (item->flags() & Qt::ItemIsEnabled)) {
        combo->setCurrentIndex(i);
        return;
      }
    }
  };

  if (m_eventTypeCombo) {
    if (auto* model = qobject_cast<QStandardItemModel*>(m_eventTypeCombo->model())) {
      const bool anyCatchSupported = caps.cppExceptionCatchpoints || caps.syscallCatchpoints ||
                                     caps.forkExecCatchpoints || caps.libraryCatchpoints;
      for (int i = 0; i < model->rowCount(); ++i) {
        const auto et = static_cast<EventPointType>(m_eventTypeCombo->itemData(i).toInt());
        bool ok = true;
        if (et == EventPointType::Catchpoint) {
          ok = anyCatchSupported;
        } else {
          EventPointSpec probe;
          probe.type = et;
          ok = BackendCapabilities::validateEventType(et, probe, m_runtimeCtx).supported;
        }
        if (auto* item = model->item(i)) {
          item->setFlags(ok ? (item->flags() | Qt::ItemIsEnabled)
                            : (item->flags() & ~Qt::ItemIsEnabled));
        }
      }
    }
  }

  if (m_catchKindCombo) {
    if (auto* model = qobject_cast<QStandardItemModel*>(m_catchKindCombo->model())) {
      for (int i = 0; i < model->rowCount(); ++i) {
        const auto kind = static_cast<CatchpointEventKind>(m_catchKindCombo->itemData(i).toInt());
        bool ok = true;
        if (kind == CatchpointEventKind::CppThrow || kind == CatchpointEventKind::CppRethrow ||
            kind == CatchpointEventKind::CppCatch) {
          ok = caps.cppExceptionCatchpoints;
        } else if (kind == CatchpointEventKind::Syscall) {
          ok = caps.syscallCatchpoints;
        } else if (kind == CatchpointEventKind::Fork || kind == CatchpointEventKind::Exec) {
          ok = caps.forkExecCatchpoints;
        } else if (kind == CatchpointEventKind::LoadLib || kind == CatchpointEventKind::UnloadLib) {
          ok = caps.libraryCatchpoints;
        }
        if (auto* item = model->item(i)) {
          item->setFlags(ok ? (item->flags() | Qt::ItemIsEnabled)
                            : (item->flags() & ~Qt::ItemIsEnabled));
        }
      }
      ensureEnabledSelection(m_catchKindCombo, model);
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
      ensureEnabledSelection(m_watchAccessCombo, model);
    }
  }
}

void EventPointEditorDialog::updateActionParamVisibility() {
  if (!m_actionEditor) return;
  if (QWidget* logRow = m_actionEditor->paramRow(EventActionKind::LogMessage)) {
    logRow->setVisible(isActionChecked(EventActionKind::LogMessage) &&
                       eventType() != EventPointType::Tracepoint);
  }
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
  return m_actionEditor ? m_actionEditor->actionCheckBox(kind) : nullptr;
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
  const QFont uiF = core::managers::ThemeManager::uiFont();
  const double uiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const int ctrlMinH = (std::max)(24, QFontMetrics(uiF).height() + 8);
  setStyleSheet(QStringLiteral(
      "QDialog#EventPointEditorDialog { background: %1; color: %2; }\n"
      "QScrollArea#eventPointFormScrollArea, QWidget#eventPointFormBody, "
      "QStackedWidget#eventTargetFieldsStack, QStackedWidget#eventTargetFieldsStack > QWidget { background: transparent; border: none; }\n"
      "QWidget#eventPointFormBody QLabel, QDialog#EventPointEditorDialog > QLabel { color: %2; font-size: %9pt; }\n"
      "QLabel#createEventDialogIcon { color: %3; font-size: %10pt; font-weight: 700; }\n"
      "QLabel#createEventDialogTitle, QLabel#actionsSectionTitle { color: %2; font-size: %11pt; font-weight: 700; }\n"
      "QFrame#eventDialogDivider { background: %4; border: none; }\n"
      "QWidget#eventPointFormBody QLineEdit, QWidget#eventPointFormBody QComboBox, QWidget#eventPointFormBody QSpinBox { background: %5; color: %2; border: 1px solid %4; "
      "border-radius: 6px; padding: 4px 8px; min-height: %12px; font-size: %9pt; }\n"
      "QWidget#eventPointFormBody QLineEdit:focus, QWidget#eventPointFormBody QComboBox:focus, QWidget#eventPointFormBody QSpinBox:focus { border-color: %3; }\n"
      "QWidget#eventPointFormBody QCheckBox, QWidget#eventPointFormBody QRadioButton { color: %2; spacing: 7px; font-size: %9pt; }\n"
      "QWidget#eventPointFormBody QCheckBox:disabled { color: %6; }\n"
      "QFrame#configPreviewCard { background: %7; border: 1px solid %4; border-radius: 8px; }\n"
      "QLabel#configPreviewCaption, QLabel#configPreviewSubline { color: %6; font-size: %13pt; }\n"
      "QLabel#configPreviewHeadline { color: %2; font-size: %9pt; font-weight: 700; }\n"
      "QLabel#eventPointValidationLabel { background: %14; color: %15; border: 1px solid %15; "
      "border-radius: 6px; padding: 6px 10px; font-size: %9pt; font-weight: 600; }\n"
      "QDialog#EventPointEditorDialog > QPushButton, QWidget#eventPointFormBody QPushButton { background: %7; color: %2; border: 1px solid %4; border-radius: 6px; "
      "padding: 5px 12px; min-height: %12px; font-size: %9pt; }\n"
      "QDialog#EventPointEditorDialog > QPushButton:hover, QDialog#EventPointEditorDialog > QPushButton:focus, "
      "QWidget#eventPointFormBody QPushButton:hover, QWidget#eventPointFormBody QPushButton:focus { border-color: %3; }\n"
      "QDialog#EventPointEditorDialog > QPushButton:disabled, QWidget#eventPointFormBody QPushButton:disabled { background: %16; color: %17; border-color: %4; }\n"
      "QPushButton#confirmCreateEventPointBtn { background: %3; color: %8; border-color: %3; font-weight: 600; }\n")
      .arg(p.canvasHex, p.textHex, p.accentHex, p.borderHex, p.inputHex, p.mutedTextHex,
           p.surfaceHex, p.accentTextHex,
           QString::number(uiPt, 'f', 1),
           QString::number(uiPt + 2.0, 'f', 1),
           QString::number(uiPt + 0.5, 'f', 1),
           QString::number(ctrlMinH),
           QString::number((std::max)(7.5, uiPt - 0.5), 'f', 1),
           p.errorBgHex, p.errorHex, p.disabledBgHex, p.disabledTextHex));
}

}  // namespace gridlock::ui
