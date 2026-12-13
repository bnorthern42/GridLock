/**
 * @file EventPointEditorDialog.hpp
 * @brief Universal Create Event Point dialog (`EventPointEditorDialog`) supporting dynamic
 *        type-specific target forms, rank/thread trigger scopes, 10 composable on-hit actions
 *        gated by `BackendCapabilities`, live configuration preview, and TOML/Lua snippet export.
 */

#pragma once

#include "../../../core/execution_control/BackendCapabilities.hpp"
#include "../../../core/execution_control/EventPointRegistry.hpp"
#include "../../../core/hpc/IBackendCoordinator.hpp"
#include "../../widgets/debugger/ActionPipelineEditorWidget.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QPointer>
#include <QFrame>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class EventPointEditorDialog
 * @brief Unified modal/non-modal creation workflow for Source Breakpoints, Symbolic Breakpoints,
 *        Data Watchpoints, Catchpoints, Tracepoints/Logpoints, and MPI Events.
 */
class EventPointEditorDialog : public QDialog {
  Q_OBJECT

 public:
  explicit EventPointEditorDialog(
      core::execution::EventPointRegistry* registry = nullptr,
      IBackendCoordinator* coordinator = nullptr,
      QWidget* parent = nullptr);
  ~EventPointEditorDialog() override = default;

  /** @brief Selects the active event point type and swaps the dynamic target input stack. */
  void setEventType(core::execution::EventPointType type);
  [[nodiscard]] core::execution::EventPointType eventType() const;

  /** @brief Applies live backend/session capabilities (`GDB/MI3` vs. `LLDB`, attached PID, etc.). */
  void setRuntimeContext(const core::execution::SessionRuntimeContext& ctx);
  [[nodiscard]] const core::execution::SessionRuntimeContext& runtimeContext() const noexcept {
    return m_runtimeCtx;
  }

  /** @brief Binds an optional `IBackendCoordinator` synced across matching MPI ranks on `accept()`. */
  void setCoordinator(IBackendCoordinator* coordinator) noexcept { m_coordinator = coordinator; }

  /** @brief Convenience helpers for programmatic setup and UI testing. */
  void setTargetInputText(const QString& text);
  void setConditionText(const QString& expr);
  void setSelectedRanksSpec(const QString& spec);
  void setCurrentThreadScope(int rank = 0, int threadId = 1);
  void setAllRanksScope();
  void setActionChecked(core::execution::EventActionKind kind, bool checked);
  [[nodiscard]] bool isActionChecked(core::execution::EventActionKind kind) const;

  /** @brief Assembles an `EventPointSpec` from the current dialog state without mutating the registry. */
  [[nodiscard]] core::execution::EventPointSpec buildSpec() const;

  /** @brief Expands a `TriggerScope` into target rank indices (`{-1}` only for `AllRanks`; empty if explicit filter matches no ranks). */
  [[nodiscard]] static QVector<int> expandRankTargets(const core::execution::TriggerScope& scope,
                                                      const IBackendCoordinator* coordinator);

  /** @brief Synchronizes a created `EventPointSpec` onto an active `IBackendCoordinator` across matching ranks. */
  static void syncSpecToCoordinator(const core::execution::EventPointSpec& spec,
                                    IBackendCoordinator* coordinator);

  /** @brief Generates a reusable TOML + Lua configuration snippet for the current dialog state. */
  [[nodiscard]] QString generateExampleConfiguration() const;

  /** @brief Copies `generateExampleConfiguration()` to the system clipboard and records `lastCopiedSnippet()`. */
  void copyExampleConfigurationToClipboard();
  [[nodiscard]] QString lastCopiedSnippet() const { return m_lastCopiedSnippet; }

  /** @brief ID assigned by `EventPointRegistry` after `accept()` (`0` if rejected/not yet accepted). */
  [[nodiscard]] uint64_t createdEventPointId() const noexcept { return m_createdId; }

  /// @name Widget Introspection Accessors
  /// @{
  [[nodiscard]] QComboBox* eventTypeCombo() const noexcept { return m_eventTypeCombo; }
  [[nodiscard]] QStackedWidget* targetFieldsStack() const noexcept { return m_targetStack; }
  [[nodiscard]] QLineEdit* sourceLocationEdit() const noexcept { return m_sourceLocEdit; }
  [[nodiscard]] QLineEdit* symbolEdit() const noexcept { return m_symbolEdit; }
  [[nodiscard]] QCheckBox* pendingCheck() const noexcept { return m_pendingCheck; }
  [[nodiscard]] QLineEdit* watchExpressionEdit() const noexcept { return m_watchExprEdit; }
  [[nodiscard]] QComboBox* watchAccessCombo() const noexcept { return m_watchAccessCombo; }
  [[nodiscard]] QComboBox* catchKindCombo() const noexcept { return m_catchKindCombo; }
  [[nodiscard]] QLineEdit* catchFilterEdit() const noexcept { return m_catchFilterEdit; }
  [[nodiscard]] QLineEdit* traceLocationEdit() const noexcept { return m_traceLocEdit; }
  [[nodiscard]] QLineEdit* traceLogFormatEdit() const noexcept { return m_traceFormatEdit; }
  [[nodiscard]] QComboBox* mpiSymbolCombo() const noexcept { return m_mpiSymbolCombo; }
  [[nodiscard]] QComboBox* mpiKindCombo() const noexcept { return m_mpiKindCombo; }
  [[nodiscard]] QLineEdit* timepointStartEdit() const noexcept { return m_timepointStartEdit; }
  [[nodiscard]] QLineEdit* timepointEndEdit() const noexcept { return m_timepointEndEdit; }
  [[nodiscard]] QCheckBox* timepointInlineLensCheck() const noexcept {
    return m_timepointInlineLensCheck;
  }
  [[nodiscard]] QLineEdit* conditionEdit() const noexcept { return m_conditionEdit; }
  [[nodiscard]] QRadioButton* allRanksRadio() const noexcept { return m_allRanksRadio; }
  [[nodiscard]] QRadioButton* selectedRanksRadio() const noexcept { return m_selectedRanksRadio; }
  [[nodiscard]] QRadioButton* currentThreadRadio() const noexcept { return m_currentThreadRadio; }
  [[nodiscard]] QLineEdit* selectedRanksEdit() const noexcept { return m_selectedRanksEdit; }
  [[nodiscard]] QCheckBox* actionCheckBox(core::execution::EventActionKind kind) const;
  [[nodiscard]] ActionPipelineEditorWidget* actionPipelineEditor() const noexcept {
    return m_actionEditor;
  }
  [[nodiscard]] QPushButton* copyExampleConfigButton() const noexcept { return m_copyConfigBtn; }
  [[nodiscard]] QPushButton* createButton() const noexcept { return m_createBtn; }
  [[nodiscard]] QScrollArea* formScrollArea() const noexcept { return m_formScrollArea; }
  [[nodiscard]] QLabel* validationLabel() const noexcept { return m_validationLabel; }
  [[nodiscard]] QString previewHeadlineText() const;
  [[nodiscard]] QString previewSublineText() const;
  /// @}

  void accept() override;

 public slots:
  void reloadStyle();

 signals:
  void eventPointCreated(uint64_t eventPointId);

 private:
  void buildUi();
  void buildTargetStackPages();
  void buildActionsSection(QVBoxLayout* rootLayout);
  void updateTargetStackGeometry();
  void fitDialogToScreen();
  void clearValidationMessage();
  void showValidationError(const QString& message, QWidget* focusTarget);
  [[nodiscard]] QWidget* activeTargetFocusWidget() const;
  void applyCapabilityConstraints();
  void updateActionParamVisibility();
  void updateLivePreview();
  void repopulateTargetEventPointCombos();

  QPointer<core::execution::EventPointRegistry> m_registry;
  QPointer<IBackendCoordinator> m_coordinator;
  core::execution::SessionRuntimeContext m_runtimeCtx = {};
  uint64_t m_createdId = 0;
  int m_threadScopeRank = 0;
  int m_threadScopeTid = 1;
  bool m_updatingUi = false;
  QString m_lastCopiedSnippet;

  QComboBox* m_eventTypeCombo = nullptr;
  QStackedWidget* m_targetStack = nullptr;

  /// @name Dynamic target page inputs (0..5)
  /// @{
  QLineEdit* m_sourceLocEdit = nullptr;
  QLineEdit* m_symbolEdit = nullptr;
  QCheckBox* m_pendingCheck = nullptr;
  QLineEdit* m_watchExprEdit = nullptr;
  QComboBox* m_watchAccessCombo = nullptr;
  QComboBox* m_catchKindCombo = nullptr;
  QLineEdit* m_catchFilterEdit = nullptr;
  QLineEdit* m_traceLocEdit = nullptr;
  QLineEdit* m_traceFormatEdit = nullptr;
  QComboBox* m_mpiSymbolCombo = nullptr;
  QComboBox* m_mpiKindCombo = nullptr;
  QLineEdit* m_timepointStartEdit = nullptr;
  QLineEdit* m_timepointEndEdit = nullptr;
  QCheckBox* m_timepointInlineLensCheck = nullptr;
  /// @}

  /// @name Condition & Trigger scope
  /// @{
  QLineEdit* m_conditionEdit = nullptr;
  QRadioButton* m_allRanksRadio = nullptr;
  QRadioButton* m_selectedRanksRadio = nullptr;
  QRadioButton* m_currentThreadRadio = nullptr;
  QLineEdit* m_selectedRanksEdit = nullptr;
  /// @}

  /// @name Shared 10-action checklist & dynamic parameter editor
  /// @{
  ActionPipelineEditorWidget* m_actionEditor = nullptr;
  /// @}

  /// @name Scrollable body, live preview, inline validation & footer buttons
  /// @{
  QScrollArea* m_formScrollArea = nullptr;
  QFrame* m_previewCard = nullptr;
  QLabel* m_previewHeadline = nullptr;
  QLabel* m_previewSubline = nullptr;
  QPushButton* m_copyConfigBtn = nullptr;
  QLabel* m_validationLabel = nullptr;
  QPushButton* m_cancelBtn = nullptr;
  QPushButton* m_createBtn = nullptr;
  /// @}
};

}  // namespace gridlock::ui
