/**
 * @file FieldMethodPickerDialog.hpp
 * @brief Reusable themed modal checklist dialog for ConstructorGenerator, SpecialMembersGenerator,
 *        and ComparisonOperatorGenerator.
 */

#pragma once

#include "../../core/refactor/ComparisonOperatorGenerator.hpp"
#include "../../core/refactor/ConstructorGenerator.hpp"
#include "../../core/refactor/SpecialMembersGenerator.hpp"

#include <QDialog>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QListWidget;
class QPushButton;

namespace gridlock::ui {

/** @brief Single checkable row displayed inside FieldMethodPickerDialog. */
struct FieldMethodPickerItem {
  QString id;
  QString label;
  QString detail;
  bool checked = true;
  bool enabled = true;
};

/** @brief Optional mode entry shown in the dialog's generation-style combo box. */
struct FieldMethodPickerModeOption {
  QString id;
  QString label;
};

/** @brief Optional boolean flag rendered as a checkbox below the checklist. */
struct FieldMethodPickerCheckbox {
  QString id;
  QString label;
  QString tooltip;
  bool checked = false;
  bool enabled = true;
};

/** @brief Declarative configuration driving FieldMethodPickerDialog presentation and presets. */
struct FieldMethodPickerConfig {
  QString title;
  QString description;
  QString acceptButtonText;
  bool allowEmptySelection = false;
  QVector<FieldMethodPickerItem> items;
  QString modeLabel;
  QVector<FieldMethodPickerModeOption> modes;
  int defaultModeIndex = 0;
  QVector<FieldMethodPickerCheckbox> options;
};

/**
 * @class FieldMethodPickerDialog
 * @brief Theme-aware modal checklist dialog with Select All/None controls, optional generation
 *        mode selector, and configurable option checkboxes.
 */
class FieldMethodPickerDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit FieldMethodPickerDialog(const FieldMethodPickerConfig& config,
                                   QWidget* parent = nullptr);
  ~FieldMethodPickerDialog() override = default;

  /** @brief Builds a preset config for ConstructorGenerator (fields + explicit checkbox). */
  [[nodiscard]] static FieldMethodPickerConfig forConstructor(
      const core::refactor::EnclosingClassContext& cls);

  /** @brief Builds a preset config for SpecialMembersGenerator (Rule of 5 + style + virtual ~). */
  [[nodiscard]] static FieldMethodPickerConfig forSpecialMembers(
      const QString& className,
      const core::refactor::ExistingSpecialMembers& existing);

  /** @brief Builds a preset config for ComparisonOperatorGenerator (fields + C++20 <=>). */
  [[nodiscard]] static FieldMethodPickerConfig forComparisonOperators(
      const core::refactor::EnclosingClassContext& cls,
      const core::refactor::ExistingComparisonOperators& existing,
      bool cpp20Default = true);

  [[nodiscard]] QStringList selectedIds() const;
  [[nodiscard]] QVector<int> selectedIndices() const;
  [[nodiscard]] QString selectedModeId() const;
  [[nodiscard]] bool isOptionChecked(const QString& optionId) const;

  void selectAll();
  void selectNone();

  [[nodiscard]] QListWidget* listWidget() const noexcept { return m_listWidget; }
  [[nodiscard]] QComboBox* modeCombo() const noexcept { return m_modeCombo; }
  [[nodiscard]] QCheckBox* optionCheckBox(const QString& optionId) const noexcept {
    return m_optionBoxes.value(optionId, nullptr);
  }
  [[nodiscard]] QPushButton* selectAllButton() const noexcept { return m_selectAllBtn; }
  [[nodiscard]] QPushButton* selectNoneButton() const noexcept { return m_selectNoneBtn; }
  [[nodiscard]] QPushButton* acceptButton() const noexcept { return m_acceptButton; }
  [[nodiscard]] QPushButton* cancelButton() const noexcept { return m_cancelButton; }

  Q_INVOKABLE void reloadStyle();

 private:
  void updateSelectionState();

  bool m_allowEmptySelection = false;

  QLabel* m_titleLabel = nullptr;
  QLabel* m_descLabel = nullptr;
  QLabel* m_countBadge = nullptr;
  QPushButton* m_selectAllBtn = nullptr;
  QPushButton* m_selectNoneBtn = nullptr;
  QListWidget* m_listWidget = nullptr;
  QLabel* m_modeLabel = nullptr;
  QComboBox* m_modeCombo = nullptr;
  QHash<QString, QCheckBox*> m_optionBoxes;
  QDialogButtonBox* m_buttonBox = nullptr;
  QPushButton* m_acceptButton = nullptr;
  QPushButton* m_cancelButton = nullptr;
};

}  // namespace gridlock::ui
