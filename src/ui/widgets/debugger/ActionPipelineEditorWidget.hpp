/**
 * @file ActionPipelineEditorWidget.hpp
 * @brief Reusable 2-column action checklist and dynamic parameter subform editor shared by
 *        `EventPointEditorDialog` and `ExecutionControlDock`'s `Actions` tab.
 */

#pragma once

#include "../../../core/execution_control/BackendCapabilities.hpp"
#include "../../../core/execution_control/EventPointRegistry.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QHash>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class ActionPipelineEditorWidget
 * @brief Edits an ordered `QVector<core::execution::EventAction>` with 10 action checkboxes
 *        and dynamically revealed parameter rows (including Lua Script File + Browse / Inline).
 */
class ActionPipelineEditorWidget : public QWidget {
  Q_OBJECT

 public:
  explicit ActionPipelineEditorWidget(core::execution::EventPointRegistry* registry = nullptr,
                                      QWidget* parent = nullptr);
  ~ActionPipelineEditorWidget() override = default;

  void setRegistry(core::execution::EventPointRegistry* registry, uint64_t excludeEventPointId = 0);
  void repopulateTargetCombos();

  void setActions(const QVector<core::execution::EventAction>& actions);
  [[nodiscard]] QVector<core::execution::EventAction> buildActions(
      core::execution::SuspendScope suspendScope = core::execution::SuspendScope::AllRanks,
      bool allowSuspend = true) const;

  void setActionChecked(core::execution::EventActionKind kind, bool checked);
  [[nodiscard]] bool isActionChecked(core::execution::EventActionKind kind) const;
  [[nodiscard]] QCheckBox* actionCheckBox(core::execution::EventActionKind kind) const;
  [[nodiscard]] QWidget* paramRow(core::execution::EventActionKind kind) const;

  void applyCapabilities(const core::execution::SessionRuntimeContext& runtimeCtx);

  void setLogMessageText(const QString& text);
  [[nodiscard]] QString logMessageText() const;

  void setLuaMode(core::execution::LuaExecutionMode mode);
  [[nodiscard]] core::execution::LuaExecutionMode luaMode() const;

  void setAvailableFrameVariables(const QStringList& varNames);
  void setLuaArgsText(const QString& text);
  [[nodiscard]] QString luaArgsText() const;

  /// @name Introspection Accessors
  /// @{
  /// @brief Returns the log message template input.
  [[nodiscard]] QLineEdit* logMessageEdit() const noexcept { return m_logEdit; }
  /// @brief Returns the memory-dump expression input.
  [[nodiscard]] QLineEdit* memoryExprEdit() const noexcept { return m_memExprEdit; }
  /// @brief Returns the memory-dump byte count spinbox.
  [[nodiscard]] QSpinBox* memoryBytesSpin() const noexcept { return m_memBytesSpin; }
  /// @brief Returns the Lua execution mode combo box.
  [[nodiscard]] QComboBox* luaModeCombo() const noexcept { return m_luaModeCombo; }
  /// @brief Returns the Lua script path input.
  [[nodiscard]] QLineEdit* luaScriptPathEdit() const noexcept { return m_luaPathEdit; }
  /// @brief Returns the Lua script browse button.
  [[nodiscard]] QPushButton* luaBrowseButton() const noexcept { return m_luaBrowseBtn; }
  /// @brief Returns the inline Lua expression input.
  [[nodiscard]] QLineEdit* luaInlineEdit() const noexcept { return m_luaInlineEdit; }
  /// @brief Returns the Lua arguments (`name=expr, ...`) input.
  [[nodiscard]] QLineEdit* luaArgsEdit() const noexcept { return m_luaArgsEdit; }
  /// @brief Returns the `+ Add Variable` quick-picker button for Lua arguments.
  [[nodiscard]] QPushButton* luaAddVariableButton() const noexcept { return m_luaAddVarBtn; }
  /// @brief Returns the debugger commands input.
  [[nodiscard]] QLineEdit* debuggerCommandsEdit() const noexcept { return m_gdbCmdEdit; }
  /// @brief Returns the target eventpoint enable combo box.
  [[nodiscard]] QComboBox* enableTargetCombo() const noexcept { return m_enableTargetCombo; }
  /// @}
  [[nodiscard]] QComboBox* disableTargetCombo() const noexcept { return m_disableTargetCombo; }
  [[nodiscard]] QLineEdit* notifyMessageEdit() const noexcept { return m_notifyEdit; }

 signals:
  void actionsChanged();
  void logMessageEdited(const QString& text);
  void layoutHeightChanged();

 private:
  void buildUi();
  void updateParamVisibility();
  void updateLuaModeVisibility();
  void browseForLuaScript();
  void showAddLuaVariableMenu();
  void appendLuaVariableArg(const QString& varName, const QString& expr);
  void selectComboTargetId(QComboBox* combo, uint64_t targetId);

  core::execution::EventPointRegistry* m_registry = nullptr;
  uint64_t m_excludeEventPointId = 0;
  bool m_updatingUi = false;

  QHash<int, QCheckBox*> m_checks;
  QHash<int, QWidget*> m_paramRows;

  QLineEdit* m_logEdit = nullptr;
  QLineEdit* m_memExprEdit = nullptr;
  QSpinBox* m_memBytesSpin = nullptr;

  QComboBox* m_luaModeCombo = nullptr;
  QWidget* m_luaFileHost = nullptr;
  QLineEdit* m_luaPathEdit = nullptr;
  QPushButton* m_luaBrowseBtn = nullptr;
  QLineEdit* m_luaInlineEdit = nullptr;
  QLineEdit* m_luaArgsEdit = nullptr;
  QPushButton* m_luaAddVarBtn = nullptr;
  QStringList m_availableFrameVariables;

  QLineEdit* m_gdbCmdEdit = nullptr;
  QComboBox* m_enableTargetCombo = nullptr;
  QComboBox* m_disableTargetCombo = nullptr;
  QLineEdit* m_notifyEdit = nullptr;
};

}  // namespace gridlock::ui
