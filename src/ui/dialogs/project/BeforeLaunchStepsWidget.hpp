#pragma once

/**
 * @file BeforeLaunchStepsWidget.hpp
 * @brief Ordered Before Launch pipeline step editor for `LaunchConfigDialog`.
 */

#include "../../../core/managers/LaunchConfigManager.hpp"

#include <QVector>
#include <QWidget>

class QComboBox;
class QDialog;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace gridlock::ui {

/// @brief Compact ordered step table (`+`, `-`, `Edit`, `Up`, `Down`) for pre-launch build/check steps.
class BeforeLaunchStepsWidget : public QWidget {
  Q_OBJECT

 public:
  explicit BeforeLaunchStepsWidget(QWidget* parent = nullptr);

  /// @brief Replaces displayed steps with @p steps.
  void setSteps(const QVector<core::LaunchBeforeStep>& steps);

  /// @brief Collects the ordered list of steps currently shown in the table.
  [[nodiscard]] QVector<core::LaunchBeforeStep> steps() const;

  /// @brief Creates the themed Edit Before Launch Step popup (`>= 420 px` min width).
  [[nodiscard]] QDialog* createEditStepDialog(const QString& stepLabel,
                                              const QString& currentArg,
                                              QLineEdit** outArgEdit = nullptr);

 signals:
  /// @brief Emitted whenever the step list or enabled state changes.
  void stepsChanged();

 private:
  void addStepRow(const core::LaunchBeforeStep& step);
  void updateButtonStates();
  void onAddStep();
  void onRemoveStep();
  void onEditStep();
  void onMoveUp();
  void onMoveDown();

  QComboBox* m_kindCombo = nullptr;
  QPushButton* m_addBtn = nullptr;
  QPushButton* m_removeBtn = nullptr;
  QPushButton* m_editBtn = nullptr;
  QPushButton* m_upBtn = nullptr;
  QPushButton* m_downBtn = nullptr;
  QTableWidget* m_table = nullptr;
  bool m_updating = false;
};

}  // namespace gridlock::ui
