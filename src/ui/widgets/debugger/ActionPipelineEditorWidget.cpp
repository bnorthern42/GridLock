/**
 * @file ActionPipelineEditorWidget.cpp
 * @brief Reusable action checklist & dynamic parameter subform editor for `EventPointEditorDialog`
 *        and `ExecutionControlDock`'s `Actions` tab.
 */

#include "ActionPipelineEditorWidget.hpp"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QSet>
#include <QVBoxLayout>
#include <utility>

namespace gridlock::ui {

using namespace core::execution;

ActionPipelineEditorWidget::ActionPipelineEditorWidget(EventPointRegistry* registry,
                                                       QWidget* parent)
    : QWidget(parent), m_registry(registry) {
  setObjectName(QStringLiteral("ActionPipelineEditorWidget"));
  buildUi();
  repopulateTargetCombos();
  updateLuaModeVisibility();
  updateParamVisibility();
}

void ActionPipelineEditorWidget::buildUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(6);

  auto* grid = new QGridLayout();
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(16);
  grid->setVerticalSpacing(4);

  const QList<std::pair<EventActionKind, QString>> defs = {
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
#if !(defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA)
    if (defs[i].first == EventActionKind::ExecuteLua) {
      cb->setEnabled(false);
      cb->setVisible(false);
      cb->setToolTip(tr("Lua scripting is disabled in this build."));
    }
#endif
    m_checks.insert(static_cast<int>(defs[i].first), cb);
    connect(cb, &QCheckBox::toggled, this, [this](bool) {
      updateParamVisibility();
      if (!m_updatingUi) {
        emit actionsChanged();
        emit layoutHeightChanged();
      }
    });
    grid->addWidget(cb, i / 2, i % 2);
  }
  root->addLayout(grid);

  auto makeParamRow = [&](EventActionKind kind, const QString& label, QWidget* field) -> QWidget* {
    auto* host = new QWidget(this);
    auto* h = new QHBoxLayout(host);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(6);
    auto* lbl = new QLabel(label, host);
    lbl->setMinimumWidth(120);
    h->addWidget(lbl);
    h->addWidget(field, 1);
    host->setVisible(false);
    root->addWidget(host);
    m_paramRows.insert(static_cast<int>(kind), host);
    return host;
  };

  // Log message
  m_logEdit = new QLineEdit(this);
  m_logEdit->setPlaceholderText(QStringLiteral("rank={rank} residual={residual}"));
  connect(m_logEdit, &QLineEdit::textChanged, this, [this](const QString& txt) {
    if (!m_updatingUi) {
      emit logMessageEdited(txt);
      emit actionsChanged();
    }
  });
  connect(m_logEdit, &QLineEdit::editingFinished, this, [this]() {
    if (!m_updatingUi) emit actionsChanged();
  });
  makeParamRow(EventActionKind::LogMessage, tr("Log message:"), m_logEdit);

  // Capture memory (address/expr + byte count)
  auto* memBox = new QWidget(this);
  auto* memH = new QHBoxLayout(memBox);
  memH->setContentsMargins(0, 0, 0, 0);
  memH->setSpacing(6);
  m_memExprEdit = new QLineEdit(memBox);
  m_memExprEdit->setPlaceholderText(QStringLiteral("buf_ptr or 0x7fff0000"));
  m_memBytesSpin = new QSpinBox(memBox);
  m_memBytesSpin->setRange(8, 65536);
  m_memBytesSpin->setValue(256);
  m_memBytesSpin->setSuffix(QStringLiteral(" B"));
  connect(m_memExprEdit, &QLineEdit::editingFinished, this, [this]() {
    if (!m_updatingUi) emit actionsChanged();
  });
  connect(m_memBytesSpin, &QSpinBox::valueChanged, this, [this](int) {
    if (!m_updatingUi) emit actionsChanged();
  });
  memH->addWidget(m_memExprEdit, 1);
  memH->addWidget(m_memBytesSpin);
  makeParamRow(EventActionKind::CaptureMemory, tr("Capture memory:"), memBox);

  // Execute Lua script (mode selector stacked above Script File + Browse... | Inline Code)
  auto* luaHost = new QWidget(this);
  auto* luaV = new QVBoxLayout(luaHost);
  luaV->setContentsMargins(0, 0, 0, 0);
  luaV->setSpacing(4);
  m_luaModeCombo = new QComboBox(luaHost);
  m_luaModeCombo->addItem(tr("Script File"), static_cast<int>(LuaExecutionMode::ScriptFile));
  m_luaModeCombo->addItem(tr("Inline Code"), static_cast<int>(LuaExecutionMode::InlineSnippet));
  connect(m_luaModeCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    updateLuaModeVisibility();
    if (!m_updatingUi) {
      emit actionsChanged();
      emit layoutHeightChanged();
    }
  });
  luaV->addWidget(m_luaModeCombo);

  m_luaFileHost = new QWidget(luaHost);
  auto* fileH = new QHBoxLayout(m_luaFileHost);
  fileH->setContentsMargins(0, 0, 0, 0);
  fileH->setSpacing(4);
  m_luaPathEdit = new QLineEdit(m_luaFileHost);
  m_luaPathEdit->setPlaceholderText(tr("/path/to/on_hit.lua"));
  connect(m_luaPathEdit, &QLineEdit::editingFinished, this, [this]() {
    if (!m_updatingUi) emit actionsChanged();
  });
  m_luaBrowseBtn = new QPushButton(tr("Browse..."), m_luaFileHost);
  m_luaBrowseBtn->setObjectName(QStringLiteral("luaScriptBrowseBtn"));
  m_luaBrowseBtn->setCursor(Qt::PointingHandCursor);
  connect(m_luaBrowseBtn, &QPushButton::clicked, this,
          &ActionPipelineEditorWidget::browseForLuaScript);
  fileH->addWidget(m_luaPathEdit, 1);
  fileH->addWidget(m_luaBrowseBtn);
  luaV->addWidget(m_luaFileHost);

  m_luaInlineEdit = new QLineEdit(luaHost);
  m_luaInlineEdit->setPlaceholderText(QStringLiteral("print(ctx.rank, args.residual)"));
  connect(m_luaInlineEdit, &QLineEdit::editingFinished, this, [this]() {
    if (!m_updatingUi) emit actionsChanged();
  });
  luaV->addWidget(m_luaInlineEdit);

  auto* argsRow = new QWidget(luaHost);
  auto* argsH = new QHBoxLayout(argsRow);
  argsH->setContentsMargins(0, 0, 0, 0);
  argsH->setSpacing(4);
  auto* argsLbl = new QLabel(tr("Args:"), argsRow);
  argsLbl->setProperty("gl_subtle", true);
  m_luaArgsEdit = new QLineEdit(argsRow);
  m_luaArgsEdit->setObjectName(QStringLiteral("luaArgsEdit"));
  m_luaArgsEdit->setPlaceholderText(QStringLiteral("rank_val=my_rank, residual=err, idx=i"));
  m_luaArgsEdit->setToolTip(tr(
      "Comma- or semicolon-separated named (name=expr) or positional arguments evaluated on hit.\n"
      "-- Access in Lua via args.residual, ctx.args, ctx.rank, or varargs (...)"));
  connect(m_luaArgsEdit, &QLineEdit::editingFinished, this, [this]() {
    if (!m_updatingUi) emit actionsChanged();
  });
  m_luaAddVarBtn = new QPushButton(tr("+ Add Variable"), argsRow);
  m_luaAddVarBtn->setObjectName(QStringLiteral("luaAddVarBtn"));
  m_luaAddVarBtn->setCursor(Qt::PointingHandCursor);
  m_luaAddVarBtn->setToolTip(tr("Insert a local variable from the current paused frame or a register expression."));
  connect(m_luaAddVarBtn, &QPushButton::clicked, this,
          &ActionPipelineEditorWidget::showAddLuaVariableMenu);
  argsH->addWidget(argsLbl);
  argsH->addWidget(m_luaArgsEdit, 1);
  argsH->addWidget(m_luaAddVarBtn);
  luaV->addWidget(argsRow);

  makeParamRow(EventActionKind::ExecuteLua, tr("Lua script:"), luaHost);

  // Run debugger commands
  m_gdbCmdEdit = new QLineEdit(this);
  m_gdbCmdEdit->setPlaceholderText(QStringLiteral("bt 4; info locals"));
  connect(m_gdbCmdEdit, &QLineEdit::editingFinished, this, [this]() {
    if (!m_updatingUi) emit actionsChanged();
  });
  makeParamRow(EventActionKind::RunDebuggerCommands, tr("Debugger commands:"), m_gdbCmdEdit);

  // Enable / Disable target event point
  m_enableTargetCombo = new QComboBox(this);
  connect(m_enableTargetCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    if (!m_updatingUi) emit actionsChanged();
  });
  makeParamRow(EventActionKind::EnableEventPoint, tr("Enable target:"), m_enableTargetCombo);

  m_disableTargetCombo = new QComboBox(this);
  connect(m_disableTargetCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    if (!m_updatingUi) emit actionsChanged();
  });
  makeParamRow(EventActionKind::DisableEventPoint, tr("Disable target:"), m_disableTargetCombo);

  // Notify user
  m_notifyEdit = new QLineEdit(this);
  m_notifyEdit->setPlaceholderText(QStringLiteral("Threshold reached on rank"));
  connect(m_notifyEdit, &QLineEdit::editingFinished, this, [this]() {
    if (!m_updatingUi) emit actionsChanged();
  });
  makeParamRow(EventActionKind::NotifyUser, tr("Notification:"), m_notifyEdit);
}

void ActionPipelineEditorWidget::setRegistry(EventPointRegistry* registry,
                                             uint64_t excludeEventPointId) {
  m_registry = registry;
  m_excludeEventPointId = excludeEventPointId;
  repopulateTargetCombos();
}

void ActionPipelineEditorWidget::repopulateTargetCombos() {
  const bool wasUpdating = m_updatingUi;
  m_updatingUi = true;
  for (QComboBox* combo : {m_enableTargetCombo, m_disableTargetCombo}) {
    if (!combo) continue;
    const uint64_t prevId = combo->currentData().toULongLong();
    combo->clear();
    combo->addItem(tr("(Select event point)"), QVariant::fromValue<qulonglong>(0));
    if (m_registry) {
      for (const auto& ep : m_registry->allEventPoints()) {
        if (m_excludeEventPointId != 0 && ep.id == m_excludeEventPointId) continue;
        combo->addItem(QStringLiteral("%1 — %2").arg(ep.displayCode, ep.effectiveTargetLabel()),
                       QVariant::fromValue<qulonglong>(ep.id));
      }
    }
    selectComboTargetId(combo, prevId);
  }
  m_updatingUi = wasUpdating;
}

void ActionPipelineEditorWidget::selectComboTargetId(QComboBox* combo, uint64_t targetId) {
  if (!combo) return;
  for (int i = 0; i < combo->count(); ++i) {
    if (combo->itemData(i).toULongLong() == targetId) {
      combo->setCurrentIndex(i);
      return;
    }
  }
  combo->setCurrentIndex(0);
}

void ActionPipelineEditorWidget::setActions(const QVector<EventAction>& actions) {
  m_updatingUi = true;
  repopulateTargetCombos();

  QSet<int> present;
  QString logTpl;
  QString memExpr;
  uint64_t memBytes = 256;
  LuaExecutionMode luaMd = LuaExecutionMode::ScriptFile;
  QString luaPath;
  QString luaInline;
  QString luaArgs;
  QString gdbCmds;
  uint64_t enableId = 0;
  uint64_t disableId = 0;
  QString notifyMsg;

  for (const auto& a : actions) {
    present.insert(static_cast<int>(a.kind));
    switch (a.kind) {
      case EventActionKind::LogMessage:
        logTpl = a.payload;
        break;
      case EventActionKind::CaptureMemory:
        memExpr = a.payload;
        memBytes = a.captureByteCount > 0 ? a.captureByteCount : 256;
        break;
      case EventActionKind::ExecuteLua:
        luaMd = a.luaMode;
        luaPath = a.luaScriptPath;
        luaInline = a.payload;
        luaArgs = LuaArgSpec::formatArgList(a.luaArgs);
        break;
      case EventActionKind::RunDebuggerCommands:
        gdbCmds = a.commands.join(QStringLiteral("; "));
        break;
      case EventActionKind::EnableEventPoint:
        enableId = a.targetEventPointId;
        break;
      case EventActionKind::DisableEventPoint:
        disableId = a.targetEventPointId;
        break;
      case EventActionKind::NotifyUser:
        notifyMsg = a.payload;
        break;
      default:
        break;
    }
  }

  for (auto it = m_checks.begin(); it != m_checks.end(); ++it) {
    if (it.value()) it.value()->setChecked(present.contains(it.key()));
  }
  if (m_logEdit) m_logEdit->setText(logTpl);
  if (m_memExprEdit) m_memExprEdit->setText(memExpr);
  if (m_memBytesSpin) m_memBytesSpin->setValue(static_cast<int>(std::clamp<uint64_t>(memBytes, 8, 65536)));
  if (m_luaModeCombo) m_luaModeCombo->setCurrentIndex(static_cast<int>(luaMd));
  if (m_luaPathEdit) m_luaPathEdit->setText(luaPath);
  if (m_luaInlineEdit) m_luaInlineEdit->setText(luaInline);
  if (m_luaArgsEdit) m_luaArgsEdit->setText(luaArgs);
  if (m_gdbCmdEdit) m_gdbCmdEdit->setText(gdbCmds);
  selectComboTargetId(m_enableTargetCombo, enableId);
  selectComboTargetId(m_disableTargetCombo, disableId);
  if (m_notifyEdit) m_notifyEdit->setText(notifyMsg);

  updateLuaModeVisibility();
  updateParamVisibility();
  m_updatingUi = false;
}

QVector<EventAction> ActionPipelineEditorWidget::buildActions(SuspendScope suspendScope,
                                                              bool allowSuspend) const {
  QVector<EventAction> out;
  if (isActionChecked(EventActionKind::LogMessage)) {
    out.append(EventAction::logMessage(m_logEdit ? m_logEdit->text().trimmed() : QString()));
  }
  if (isActionChecked(EventActionKind::CaptureStack)) {
    out.append(EventAction::captureStack());
  }
  if (isActionChecked(EventActionKind::CreateCheckpoint)) {
    out.append(EventAction::createCheckpoint());
  }
  if (isActionChecked(EventActionKind::CaptureMemory)) {
    out.append(EventAction::captureMemory(
        m_memExprEdit ? m_memExprEdit->text().trimmed() : QString(),
        m_memBytesSpin ? static_cast<uint64_t>(m_memBytesSpin->value()) : 256u));
  }
  if (isActionChecked(EventActionKind::ExecuteLua)) {
    const QVector<LuaArgSpec> parsedArgs =
        m_luaArgsEdit ? LuaArgSpec::parseArgList(m_luaArgsEdit->text()) : QVector<LuaArgSpec>{};
    if (luaMode() == LuaExecutionMode::ScriptFile) {
      EventAction act = EventAction::executeLuaFile(
          m_luaPathEdit ? m_luaPathEdit->text().trimmed() : QString(), parsedArgs);
      if (m_luaInlineEdit) act.payload = m_luaInlineEdit->text().trimmed();
      out.append(std::move(act));
    } else {
      EventAction act = EventAction::executeLua(
          m_luaInlineEdit ? m_luaInlineEdit->text().trimmed() : QString(), parsedArgs);
      if (m_luaPathEdit) act.luaScriptPath = m_luaPathEdit->text().trimmed();
      out.append(std::move(act));
    }
  }
  if (isActionChecked(EventActionKind::RunDebuggerCommands)) {
    QStringList cmds;
    const QString raw = m_gdbCmdEdit ? m_gdbCmdEdit->text() : QString();
    for (const QString& part : raw.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
      if (!part.trimmed().isEmpty()) cmds.append(part.trimmed());
    }
    out.append(EventAction::runDebuggerCommands(std::move(cmds)));
  }
  if (isActionChecked(EventActionKind::EnableEventPoint) && m_enableTargetCombo) {
    out.append(EventAction::enableEventPoint(m_enableTargetCombo->currentData().toULongLong()));
  }
  if (isActionChecked(EventActionKind::DisableEventPoint) && m_disableTargetCombo) {
    out.append(EventAction::disableEventPoint(m_disableTargetCombo->currentData().toULongLong()));
  }
  if (isActionChecked(EventActionKind::NotifyUser)) {
    out.append(EventAction::notifyUser(m_notifyEdit ? m_notifyEdit->text().trimmed() : QString()));
  }
  if (allowSuspend && isActionChecked(EventActionKind::Suspend)) {
    out.append(EventAction::suspend(suspendScope));
  }
  return out;
}

void ActionPipelineEditorWidget::setActionChecked(EventActionKind kind, bool checked) {
  if (auto* cb = actionCheckBox(kind)) {
    cb->setChecked(checked);
  }
}

bool ActionPipelineEditorWidget::isActionChecked(EventActionKind kind) const {
  auto* cb = actionCheckBox(kind);
  return cb && cb->isChecked();
}

QCheckBox* ActionPipelineEditorWidget::actionCheckBox(EventActionKind kind) const {
  return m_checks.value(static_cast<int>(kind), nullptr);
}

QWidget* ActionPipelineEditorWidget::paramRow(EventActionKind kind) const {
  return m_paramRows.value(static_cast<int>(kind), nullptr);
}

void ActionPipelineEditorWidget::applyCapabilities(const SessionRuntimeContext& runtimeCtx) {
  const auto caps = BackendCapabilities::query(runtimeCtx.backend, runtimeCtx);
  auto gateAction = [&](EventActionKind kind, bool allowed) {
    if (QCheckBox* cb = actionCheckBox(kind)) {
      EventAction probe;
      probe.kind = kind;
      const auto val = BackendCapabilities::validateAction(probe, runtimeCtx);
      cb->setEnabled(allowed && val.supported);
      cb->setToolTip(val.supported ? QString() : val.reason);
      if (!cb->isEnabled() && cb->isChecked()) cb->setChecked(false);
    }
  };
  gateAction(EventActionKind::CreateCheckpoint, caps.cowProcessCheckpoints);
  gateAction(EventActionKind::ExecuteLua, caps.luaActionExecution);
  gateAction(EventActionKind::RunDebuggerCommands, caps.debuggerCommandLists);
  updateParamVisibility();
}

void ActionPipelineEditorWidget::setLogMessageText(const QString& text) {
  if (m_logEdit && m_logEdit->text() != text) {
    const bool wasUpdating = m_updatingUi;
    m_updatingUi = true;
    m_logEdit->setText(text);
    m_updatingUi = wasUpdating;
  }
}

QString ActionPipelineEditorWidget::logMessageText() const {
  return m_logEdit ? m_logEdit->text() : QString();
}

void ActionPipelineEditorWidget::setLuaMode(LuaExecutionMode mode) {
  if (m_luaModeCombo) {
    m_luaModeCombo->setCurrentIndex(static_cast<int>(mode));
  }
}

LuaExecutionMode ActionPipelineEditorWidget::luaMode() const {
  if (!m_luaModeCombo) return LuaExecutionMode::ScriptFile;
  return static_cast<LuaExecutionMode>(m_luaModeCombo->currentData().toInt());
}

void ActionPipelineEditorWidget::setAvailableFrameVariables(const QStringList& varNames) {
  m_availableFrameVariables = varNames;
}

void ActionPipelineEditorWidget::setLuaArgsText(const QString& text) {
  if (m_luaArgsEdit && m_luaArgsEdit->text() != text) {
    const bool wasUpdating = m_updatingUi;
    m_updatingUi = true;
    m_luaArgsEdit->setText(text);
    m_updatingUi = wasUpdating;
  }
}

QString ActionPipelineEditorWidget::luaArgsText() const {
  return m_luaArgsEdit ? m_luaArgsEdit->text() : QString();
}

void ActionPipelineEditorWidget::appendLuaVariableArg(const QString& varName, const QString& expr) {
  if (!m_luaArgsEdit) return;
  const QString entry = varName.isEmpty() ? expr : QStringLiteral("%1=%2").arg(varName, expr);
  const QString cur = m_luaArgsEdit->text().trimmed();
  m_luaArgsEdit->setText(cur.isEmpty() ? entry : QStringLiteral("%1, %2").arg(cur, entry));
  if (!m_updatingUi) emit actionsChanged();
}

void ActionPipelineEditorWidget::showAddLuaVariableMenu() {
  if (!m_luaAddVarBtn) return;
  QMenu menu(this);
  if (!m_availableFrameVariables.isEmpty()) {
    for (const QString& var : m_availableFrameVariables) {
      const QString trimmed = var.trimmed();
      if (trimmed.isEmpty()) continue;
      menu.addAction(trimmed, this, [this, trimmed]() {
        appendLuaVariableArg(trimmed, trimmed);
      });
    }
    menu.addSeparator();
  } else {
    QAction* hint = menu.addAction(tr("(Pause debugger to list frame locals)"));
    hint->setEnabled(false);
    menu.addSeparator();
  }
  menu.addAction(QStringLiteral("pc = $pc"), this, [this]() {
    appendLuaVariableArg(QStringLiteral("pc"), QStringLiteral("$pc"));
  });
  menu.addAction(QStringLiteral("sp = $sp"), this, [this]() {
    appendLuaVariableArg(QStringLiteral("sp"), QStringLiteral("$sp"));
  });
  menu.exec(m_luaAddVarBtn->mapToGlobal(QPoint(0, m_luaAddVarBtn->height())));
}

void ActionPipelineEditorWidget::updateParamVisibility() {
  for (auto it = m_paramRows.begin(); it != m_paramRows.end(); ++it) {
    if (!it.value()) continue;
    const auto kind = static_cast<EventActionKind>(it.key());
    it.value()->setVisible(isActionChecked(kind));
  }
}

void ActionPipelineEditorWidget::updateLuaModeVisibility() {
  const bool isFile = (luaMode() == LuaExecutionMode::ScriptFile);
  if (m_luaFileHost) m_luaFileHost->setVisible(isFile);
  if (m_luaInlineEdit) m_luaInlineEdit->setVisible(!isFile);
}

void ActionPipelineEditorWidget::browseForLuaScript() {
  const QString startDir =
      (m_luaPathEdit && !m_luaPathEdit->text().trimmed().isEmpty())
          ? QFileInfo(m_luaPathEdit->text().trimmed()).absolutePath()
          : QDir::currentPath();
  const QString picked = QFileDialog::getOpenFileName(
      this, tr("Select Lua Script"), startDir, tr("Lua Scripts (*.lua);;All Files (*)"));
  if (!picked.isEmpty() && m_luaPathEdit) {
    m_luaPathEdit->setText(picked);
    if (!m_updatingUi) emit actionsChanged();
  }
}

}  // namespace gridlock::ui
