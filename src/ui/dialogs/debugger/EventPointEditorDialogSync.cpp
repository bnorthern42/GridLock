/**
 * @file EventPointEditorDialogSync.cpp
 * @brief Spec assembly, programmatic setters, `IBackendCoordinator` multi-rank installation,
 *        and TOML/Lua example configuration export for `EventPointEditorDialog`.
 */

#include "EventPointEditorDialog.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "../../../core/managers/BreakpointManager.hpp"

#include <QClipboard>
#include <QDebug>
#include <QGuiApplication>
#include <QPointer>
#include <QStringList>
#include <QTimer>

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

}  // namespace

QVector<int> EventPointEditorDialog::expandRankTargets(const TriggerScope& scope,
                                                       const IBackendCoordinator* coordinator) {
  constexpr int64_t kMaxExpandedRankSpan = gridlock::core::mpi::kMaxMpiRanks;
  const int procCount = coordinator ? coordinator->processCount() : 0;
  switch (scope.kind) {
    case TriggerScopeKind::AllRanks:
      return {-1};
    case TriggerScopeKind::RankRange: {
      const int64_t lo = std::max<int64_t>(0, (std::min)(scope.rangeStart, scope.rangeEnd));
      int64_t hi = (std::max)(scope.rangeStart, scope.rangeEnd);
      if (procCount > 0) hi = std::min<int64_t>(hi, static_cast<int64_t>(procCount) - 1);
      hi = std::min<int64_t>(hi, lo + kMaxExpandedRankSpan - 1);
      QVector<int> out;
      if (hi >= lo) {
        const qsizetype span = static_cast<qsizetype>(hi) - static_cast<qsizetype>(lo) + 1;
        out.reserve(span);
        for (int64_t r = lo; r <= hi; ++r) out.append(static_cast<int>(r));
      }
      return out;
    }
    case TriggerScopeKind::RankList: {
      QVector<int> out;
      out.reserve(std::min<qsizetype>(scope.ranks.size(), static_cast<qsizetype>(kMaxExpandedRankSpan)));
      for (int r : scope.ranks) {
        if (r < 0) continue;
        if (procCount > 0 && r >= procCount) continue;
        out.append(r);
        if (out.size() >= kMaxExpandedRankSpan) break;
      }
      return out;
    }
    case TriggerScopeKind::CurrentThread:
      if (scope.targetRank < 0 || (procCount > 0 && scope.targetRank >= procCount)) return {};
      return {scope.targetRank};
  }
  return {};
}

void EventPointEditorDialog::repopulateTargetEventPointCombos() {
  if (m_actionEditor) {
    m_actionEditor->setRegistry(m_registry, 0);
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
    case EventPointType::Timepoint:
      if (m_timepointStartEdit) m_timepointStartEdit->setText(text);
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
  m_threadScopeRank = (std::max)(0, rank);
  m_threadScopeTid = (std::max)(1, threadId);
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
        s.mpiKind = static_cast<MpiEventKind>(m_mpiKindCombo->currentData().toInt());
      }
      break;
    case EventPointType::Timepoint:
      parseFileLineSpec(m_timepointStartEdit ? m_timepointStartEdit->text() : QString(), &s.file,
                        &s.line, &s.symbol);
      if (m_timepointEndEdit) {
        s.endTarget = m_timepointEndEdit->text().trimmed();
        parseFileLineSpec(s.endTarget, &s.endFile, &s.endLine, &s.endSymbol);
      }
      s.showInlineLens = !m_timepointInlineLensCheck || m_timepointInlineLensCheck->isChecked();
      break;
  }

  if (m_actionEditor) {
    s.actions = m_actionEditor->buildActions(s.suspendScope, true);
    if (s.type == EventPointType::Tracepoint && m_traceFormatEdit) {
      for (auto& act : s.actions) {
        if (act.kind == EventActionKind::LogMessage) {
          act.payload = m_traceFormatEdit->text().trimmed();
        }
      }
    }
  }

  s.target = s.effectiveTargetLabel();
  return s;
}

void EventPointEditorDialog::syncSpecToCoordinator(const EventPointSpec& spec,
                                                   IBackendCoordinator* coordinator) {
  if (!coordinator || !spec.enabled) return;
  const QVector<int> rankTargets = expandRankTargets(spec.scope, coordinator);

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
        coordinator->setBreakpointForRanks(spec.file, spec.line, spec.condition, rankTargets);
        if (!logTpl.isEmpty()) {
          coordinator->configureBreakpointOptions(spec.file, spec.line, 0, logTpl);
        }
        if (!gdbCmds.isEmpty()) coordinator->setBreakpointCommands(spec.file, spec.line, gdbCmds);
      } else if (!spec.symbol.isEmpty()) {
        coordinator->setSymbolicBreakpointForRanks(spec.symbol, spec.condition, rankTargets, spec.pending);
      }
      break;
    }
    case EventPointType::SymbolicBreakpoint:
      if (!spec.symbol.isEmpty()) {
        coordinator->setSymbolicBreakpointForRanks(spec.symbol, spec.condition, rankTargets, spec.pending);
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
      bool supported = true;
      switch (spec.catchKind) {
        case CatchpointEventKind::CppThrow: cp.kind = CatchpointSpec::Kind::CppThrow; break;
        case CatchpointEventKind::CppRethrow: cp.kind = CatchpointSpec::Kind::CppRethrow; break;
        case CatchpointEventKind::CppCatch: cp.kind = CatchpointSpec::Kind::CppCatch; break;
        case CatchpointEventKind::Syscall: cp.kind = CatchpointSpec::Kind::Syscall; break;
        case CatchpointEventKind::LoadLib: cp.kind = CatchpointSpec::Kind::LoadLib; break;
        case CatchpointEventKind::UnloadLib: cp.kind = CatchpointSpec::Kind::UnloadLib; break;
        case CatchpointEventKind::Fork: cp.kind = CatchpointSpec::Kind::Fork; break;
        case CatchpointEventKind::Exec: cp.kind = CatchpointSpec::Kind::Exec; break;
      }
      if (!supported) break;
      cp.filter = spec.catchFilter;
      cp.enabled = true;
      coordinator->insertCatchpoint(cp);
      break;
    }
    case EventPointType::MpiEvent:
      if (!spec.mpiSymbolFilter.isEmpty()) {
        coordinator->setSymbolicBreakpointForRanks(spec.mpiSymbolFilter, spec.condition, rankTargets, true);
      }
      break;
    case EventPointType::Timepoint: {
      // Install paired Start (T0) and End (T1) probes across their respective MPI rank scopes.
      const QVector<int> startRanks = expandRankTargets(spec.effectiveStartScope(), coordinator);
      const QVector<int> endRanks = expandRankTargets(spec.effectiveEndScope(), coordinator);
      if (!spec.file.isEmpty() && spec.line > 0) {
        coordinator->setBreakpointForRanks(spec.file, spec.line, spec.condition, startRanks);
      } else if (!spec.symbol.isEmpty()) {
        coordinator->setSymbolicBreakpointForRanks(spec.symbol, spec.condition, startRanks, spec.pending);
      }
      const QString effEndFile = spec.endFile.trimmed().isEmpty() ? spec.file : spec.endFile;
      if (!effEndFile.isEmpty() && spec.endLine > 0) {
        coordinator->setBreakpointForRanks(effEndFile, spec.endLine, spec.condition, endRanks);
      } else if (!spec.endSymbol.isEmpty()) {
        coordinator->setSymbolicBreakpointForRanks(spec.endSymbol, spec.condition, endRanks, spec.pending);
      }
      break;
    }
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
  if (m_copyConfigBtn) {
    m_copyConfigBtn->setText(tr("Copied!"));
    QPointer<QPushButton> btnPtr(m_copyConfigBtn);
    QTimer::singleShot(1500, this, [btnPtr]() {
      if (btnPtr) btnPtr->setText(tr("Copy example configuration"));
    });
  }
}

void EventPointEditorDialog::accept() {
  EventPointSpec spec = buildSpec();
  if (spec.effectiveTargetLabel().trimmed().isEmpty()) {
    showValidationError(
        tr("Please enter a target location, symbol, or expression before creating this event point."),
        activeTargetFocusWidget());
    return;
  }
  if (spec.type == EventPointType::Timepoint && spec.endTarget.trimmed().isEmpty()) {
    showValidationError(
        tr("Please enter both a start and an end location for this timepoint."),
        m_timepointEndEdit ? static_cast<QWidget*>(m_timepointEndEdit) : activeTargetFocusWidget());
    return;
  }
  const CapabilityValidation capVal = BackendCapabilities::validateEventPoint(spec, m_runtimeCtx);
  if (!capVal.supported) {
    showValidationError(
        capVal.reason.isEmpty()
            ? tr("This event point or one of its configured actions is unsupported by the active debugger backend.")
            : capVal.reason,
        m_eventTypeCombo);
    return;
  }
  clearValidationMessage();
  if (m_registry) {
    m_createdId = m_registry->addEventPoint(spec);
    if (auto stored = m_registry->eventPoint(m_createdId)) spec = *stored;
  }
  auto& bpMgr = gridlock::core::BreakpointManager::instance();
  if (spec.type == EventPointType::SymbolicBreakpoint && !spec.symbol.trimmed().isEmpty()) {
    (void)bpMgr.addSymbolicBreakpoint(spec.symbol.trimmed(), spec.scope.toLegacyRankFilter(),
                                      spec.condition, spec.pending);
    (void)bpMgr.setSymbolicBreakpointEnabled(spec.symbol.trimmed(), spec.enabled);
    bpMgr.saveToConfig();
  } else if (spec.type == EventPointType::Tracepoint && !spec.file.trimmed().isEmpty() && spec.line > 0) {
    QString logTpl;
    bool hasSuspend = false;
    for (const auto& act : spec.actions) {
      if (act.kind == EventActionKind::LogMessage && !act.payload.trimmed().isEmpty()) logTpl = act.payload.trimmed();
      if (act.kind == EventActionKind::Suspend) hasSuspend = true;
    }
    if (!logTpl.isEmpty()) {
      (void)bpMgr.addLogpoint(spec.file.trimmed(), spec.line, logTpl, spec.scope.toLegacyRankFilter(),
                              spec.condition, !hasSuspend);
      bpMgr.saveToConfig();
    }
  }
  syncSpecToCoordinator(spec, m_coordinator);
  if (m_createdId > 0) emit eventPointCreated(m_createdId);
  QDialog::accept();
}

}  // namespace gridlock::ui
