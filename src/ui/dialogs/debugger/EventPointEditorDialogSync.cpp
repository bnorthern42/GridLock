/**
 * @file EventPointEditorDialogSync.cpp
 * @brief Spec assembly, programmatic setters, `IBackendCoordinator` multi-rank installation,
 *        and TOML/Lua example configuration export for `EventPointEditorDialog`.
 */

#include "EventPointEditorDialog.hpp"

#include <QClipboard>
#include <QGuiApplication>
#include <QStringList>

namespace gridlock::ui {

namespace {

using namespace core::execution;

void parseFileLineSpec(const QString& raw, QString* outFile, int* outLine, QString* outSymbol) {
  const QString trimmed = raw.trimmed();
  const qsizetype colon = trimmed.lastIndexOf(QLatin1Char(':'));
  if (colon > 0) {
    bool ok = false;
    const int ln = trimmed.mid(colon + 1).trimmed().toInt(&ok);
    if (ok && ln > 0) {
      if (outFile) *outFile = trimmed.left(colon).trimmed();
      if (outLine) *outLine = ln;
      return;
    }
  }
  if (outSymbol) *outSymbol = trimmed;
}

QVector<int> expandRankTargets(const TriggerScope& scope) {
  switch (scope.kind) {
    case TriggerScopeKind::AllRanks:
      return {-1};
    case TriggerScopeKind::RankRange: {
      QVector<int> out;
      for (int r = scope.rangeStart; r <= scope.rangeEnd; ++r) out.append(r);
      return out.isEmpty() ? QVector<int>{-1} : out;
    }
    case TriggerScopeKind::RankList:
      return scope.ranks.isEmpty() ? QVector<int>{-1} : scope.ranks;
    case TriggerScopeKind::CurrentThread:
      return {scope.targetRank};
  }
  return {-1};
}

}  // namespace

void EventPointEditorDialog::repopulateTargetEventPointCombos() {
  for (QComboBox* combo : {m_enableTargetCombo, m_disableTargetCombo}) {
    if (!combo) continue;
    combo->clear();
    combo->addItem(tr("(Select event point)"), QVariant::fromValue<qulonglong>(0));
    if (!m_registry) continue;
    for (const auto& ep : m_registry->allEventPoints()) {
      combo->addItem(QStringLiteral("%1 — %2").arg(ep.displayCode, ep.effectiveTargetLabel()),
                     QVariant::fromValue<qulonglong>(ep.id));
    }
  }
}

void EventPointEditorDialog::setTargetInputText(const QString& text) {
  switch (eventType()) {
    case EventPointType::SourceBreakpoint:
      if (m_sourceLocEdit) m_sourceLocEdit->setText(text);
      break;
    case EventPointType::SymbolicBreakpoint:
      if (m_symbolEdit) m_symbolEdit->setText(text);
      break;
    case EventPointType::Watchpoint:
      if (m_watchExprEdit) m_watchExprEdit->setText(text);
      break;
    case EventPointType::Catchpoint:
      if (m_catchFilterEdit) m_catchFilterEdit->setText(text);
      break;
    case EventPointType::Tracepoint:
      if (m_traceLocEdit) m_traceLocEdit->setText(text);
      break;
    case EventPointType::MpiEvent:
      if (m_mpiSymbolCombo) m_mpiSymbolCombo->setEditText(text);
      break;
  }
  updateLivePreview();
}

void EventPointEditorDialog::setConditionText(const QString& expr) {
  if (m_conditionEdit) m_conditionEdit->setText(expr);
}

void EventPointEditorDialog::setSelectedRanksSpec(const QString& spec) {
  if (m_selectedRanksRadio) m_selectedRanksRadio->setChecked(true);
  if (m_selectedRanksEdit) {
    m_selectedRanksEdit->setEnabled(true);
    m_selectedRanksEdit->setText(spec);
  }
  updateLivePreview();
}

void EventPointEditorDialog::setCurrentThreadScope(int rank, int threadId) {
  m_threadScopeRank = std::max(0, rank);
  m_threadScopeTid = std::max(1, threadId);
  if (m_currentThreadRadio) m_currentThreadRadio->setChecked(true);
  updateLivePreview();
}

void EventPointEditorDialog::setAllRanksScope() {
  if (m_allRanksRadio) m_allRanksRadio->setChecked(true);
  updateLivePreview();
}

EventPointSpec EventPointEditorDialog::buildSpec() const {
  EventPointSpec s;
  s.type = eventType();
  s.enabled = true;
  s.condition = m_conditionEdit ? m_conditionEdit->text().trimmed() : QString();

  if (m_selectedRanksRadio && m_selectedRanksRadio->isChecked()) {
    s.scope = TriggerScope::parseSpec(m_selectedRanksEdit ? m_selectedRanksEdit->text() : QString());
  } else if (m_currentThreadRadio && m_currentThreadRadio->isChecked()) {
    s.scope = TriggerScope::currentThread(m_threadScopeRank, m_threadScopeTid);
  } else {
    s.scope = TriggerScope::allRanks();
  }

  switch (s.type) {
    case EventPointType::SourceBreakpoint:
      parseFileLineSpec(m_sourceLocEdit ? m_sourceLocEdit->text() : QString(), &s.file, &s.line,
                        &s.symbol);
      break;
    case EventPointType::SymbolicBreakpoint:
      s.symbol = m_symbolEdit ? m_symbolEdit->text().trimmed() : QString();
      s.pending = !m_pendingCheck || m_pendingCheck->isChecked();
      break;
    case EventPointType::Watchpoint:
      s.watchExpression = m_watchExprEdit ? m_watchExprEdit->text().trimmed() : QString();
      if (m_watchAccessCombo) {
        const int m = m_watchAccessCombo->currentIndex();
        s.watchAccess = (m == 1)   ? IBackendCoordinator::WatchpointAccessMode::Read
                        : (m == 2) ? IBackendCoordinator::WatchpointAccessMode::ReadWrite
                                   : IBackendCoordinator::WatchpointAccessMode::Write;
      }
      break;
    case EventPointType::Catchpoint:
      if (m_catchKindCombo) {
        s.catchKind = static_cast<CatchpointEventKind>(m_catchKindCombo->currentData().toInt());
      }
      s.catchFilter = m_catchFilterEdit ? m_catchFilterEdit->text().trimmed() : QString();
      break;
    case EventPointType::Tracepoint:
      parseFileLineSpec(m_traceLocEdit ? m_traceLocEdit->text() : QString(), &s.file, &s.line,
                        &s.symbol);
      break;
    case EventPointType::MpiEvent:
      s.mpiSymbolFilter = m_mpiSymbolCombo ? m_mpiSymbolCombo->currentText().trimmed() : QString();
      if (m_mpiKindCombo) {
        s.mpiKind = static_cast<MpiEventKind>(m_mpiKindCombo->currentIndex());
      }
      break;
  }

  if (isActionChecked(EventActionKind::LogMessage)) {
    const QString tpl = (s.type == EventPointType::Tracepoint && m_traceFormatEdit)
                            ? m_traceFormatEdit->text().trimmed()
                            : (m_actionLogEdit ? m_actionLogEdit->text().trimmed() : QString());
    s.actions.append(EventAction::logMessage(tpl));
  }
  if (isActionChecked(EventActionKind::CaptureStack)) s.actions.append(EventAction::captureStack());
  if (isActionChecked(EventActionKind::CreateCheckpoint)) {
    s.actions.append(EventAction::createCheckpoint());
  }
  if (isActionChecked(EventActionKind::CaptureMemory)) {
    s.actions.append(EventAction::captureMemory(
        m_actionMemExprEdit ? m_actionMemExprEdit->text().trimmed() : QString(),
        m_actionMemBytesSpin ? static_cast<uint64_t>(m_actionMemBytesSpin->value()) : 256u));
  }
  if (isActionChecked(EventActionKind::ExecuteLua)) {
    s.actions.append(
        EventAction::executeLua(m_actionLuaEdit ? m_actionLuaEdit->text().trimmed() : QString()));
  }
  if (isActionChecked(EventActionKind::RunDebuggerCommands)) {
    QStringList cmds;
    const QString raw = m_actionGdbCmdEdit ? m_actionGdbCmdEdit->text() : QString();
    for (const QString& part : raw.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
      if (!part.trimmed().isEmpty()) cmds.append(part.trimmed());
    }
    s.actions.append(EventAction::runDebuggerCommands(std::move(cmds)));
  }
  if (isActionChecked(EventActionKind::EnableEventPoint) && m_enableTargetCombo) {
    s.actions.append(
        EventAction::enableEventPoint(m_enableTargetCombo->currentData().toULongLong()));
  }
  if (isActionChecked(EventActionKind::DisableEventPoint) && m_disableTargetCombo) {
    s.actions.append(
        EventAction::disableEventPoint(m_disableTargetCombo->currentData().toULongLong()));
  }
  if (isActionChecked(EventActionKind::NotifyUser)) {
    s.actions.append(EventAction::notifyUser(
        m_actionNotifyEdit ? m_actionNotifyEdit->text().trimmed() : QString()));
  }
  if (isActionChecked(EventActionKind::Suspend)) {
    s.actions.append(EventAction::suspend(s.suspendScope));
  }

  s.target = s.effectiveTargetLabel();
  return s;
}

void EventPointEditorDialog::syncSpecToCoordinator(const EventPointSpec& spec,
                                                   IBackendCoordinator* coordinator) {
  if (!coordinator || !spec.enabled) return;
  const QVector<int> rankTargets = expandRankTargets(spec.scope);

  switch (spec.type) {
    case EventPointType::SourceBreakpoint:
    case EventPointType::Tracepoint: {
      QString logTpl;
      QStringList gdbCmds;
      for (const auto& a : spec.actions) {
        if (a.kind == EventActionKind::LogMessage) logTpl = a.payload;
        if (a.kind == EventActionKind::RunDebuggerCommands) gdbCmds = a.commands;
      }
      if (!spec.file.isEmpty() && spec.line > 0) {
        for (int rf : rankTargets) {
          coordinator->setBreakpoint(spec.file, spec.line, spec.condition, rf);
        }
        if (!logTpl.isEmpty()) {
          coordinator->configureBreakpointOptions(spec.file, spec.line, 0, logTpl);
        }
        if (!gdbCmds.isEmpty()) coordinator->setBreakpointCommands(spec.file, spec.line, gdbCmds);
      } else if (!spec.symbol.isEmpty()) {
        for (int rf : rankTargets) {
          coordinator->setSymbolicBreakpoint(spec.symbol, spec.condition, rf, spec.pending);
        }
      }
      break;
    }
    case EventPointType::SymbolicBreakpoint:
      if (!spec.symbol.isEmpty()) {
        for (int rf : rankTargets) {
          coordinator->setSymbolicBreakpoint(spec.symbol, spec.condition, rf, spec.pending);
        }
      }
      break;
    case EventPointType::Watchpoint:
      if (!spec.watchExpression.isEmpty()) {
        for (int rf : rankTargets) {
          coordinator->setDataWatchpoint(spec.watchExpression, spec.watchAccess, rf);
        }
      }
      break;
    case EventPointType::Catchpoint: {
      CatchpointSpec cp;
      if (spec.catchKind == CatchpointEventKind::CppCatch) cp.kind = CatchpointSpec::Kind::CppCatch;
      else if (spec.catchKind == CatchpointEventKind::Syscall) cp.kind = CatchpointSpec::Kind::Syscall;
      else if (spec.catchKind == CatchpointEventKind::LoadLib) cp.kind = CatchpointSpec::Kind::LoadLib;
      else if (spec.catchKind == CatchpointEventKind::UnloadLib) cp.kind = CatchpointSpec::Kind::UnloadLib;
      else cp.kind = CatchpointSpec::Kind::CppThrow;
      cp.filter = spec.catchFilter;
      cp.enabled = true;
      coordinator->insertCatchpoint(cp);
      break;
    }
    case EventPointType::MpiEvent:
      if (!spec.mpiSymbolFilter.isEmpty()) {
        for (int rf : rankTargets) {
          coordinator->setSymbolicBreakpoint(spec.mpiSymbolFilter, spec.condition, rf, true);
        }
      }
      break;
  }
}

QString EventPointEditorDialog::generateExampleConfiguration() const {
  EventPointRegistry temp;
  (void)temp.addEventPoint(buildSpec());
  return temp.exportToToml(QStringLiteral("example"));
}

void EventPointEditorDialog::copyExampleConfigurationToClipboard() {
  m_lastCopiedSnippet = generateExampleConfiguration();
  if (QClipboard* cb = QGuiApplication::clipboard()) cb->setText(m_lastCopiedSnippet);
}

void EventPointEditorDialog::accept() {
  EventPointSpec spec = buildSpec();
  if (spec.effectiveTargetLabel().trimmed().isEmpty()) return;
  if (m_registry) {
    m_createdId = m_registry->addEventPoint(spec);
    if (auto stored = m_registry->eventPoint(m_createdId)) spec = *stored;
  }
  syncSpecToCoordinator(spec, m_coordinator);
  if (m_createdId > 0) emit eventPointCreated(m_createdId);
  QDialog::accept();
}

}  // namespace gridlock::ui
