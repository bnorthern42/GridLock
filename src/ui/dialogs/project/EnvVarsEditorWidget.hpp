/**
 * @file EnvVarsEditorWidget.hpp
 * @brief Reusable KEY=VALUE environment variables table editor for ProjectSettingsDialog and LaunchConfigDialog.
 */

#pragma once

#include <QHash>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QWidget>

class QDialog;
class QPlainTextEdit;

namespace gridlock::ui {

/**
 * @class EnvVarsEditorWidget
 * @brief Key-value environment variables editor supporting Add, Remove, and KEY=VALUE paste/edit validation.
 */
class EnvVarsEditorWidget : public QWidget {
  Q_OBJECT

 public:
  /// @brief Constructs the environment variables table editor widget.
  explicit EnvVarsEditorWidget(QWidget* parent = nullptr);

  /// @brief Populates the table from key-value pairs in `envMap`.
  void setEnvironmentMap(const QHash<QString, QString>& envMap);
  /// @brief Returns validated key-value environment pairs from the table.
  QHash<QString, QString> environmentMap() const;

  /// @brief Parses semicolon/newline-delimited `KEY=VALUE` entries into the table.
  void setSerializedEnvironment(const QString& raw);
  /// @brief Serializes table rows into a semicolon-delimited `KEY=VALUE` string.
  QString serializedEnvironment() const;

  /// @brief Creates the themed multi-line Paste Environment Variables popup dialog.
  /// @param seedText Initial text pre-populated in the editor (for example from clipboard).
  /// @param outTextEdit Optional output pointer receiving the dialog's multi-line `QPlainTextEdit`.
  [[nodiscard]] QDialog* createPasteEnvDialog(const QString& seedText = QString(),
                                              QPlainTextEdit** outTextEdit = nullptr);

  /// @brief Parses and merges multi-line `KEY=VALUE` pairs into the table and emits `environmentChanged`.
  void applyPastedEnvironmentText(const QString& raw);

 signals:
  /// @brief Emitted whenever rows are added, removed, or edited.
  void environmentChanged();

 private:
  void addRow(const QString& key = QString(), const QString& value = QString());
  void removeSelectedRows();
  void pasteKeyValueLines();
  void updateButtonStates();
  void handleItemChanged(QTableWidgetItem* item);

  QTableWidget* m_table = nullptr;
  QPushButton* m_addBtn = nullptr;
  QPushButton* m_removeBtn = nullptr;
  QPushButton* m_pasteBtn = nullptr;
  QLabel* m_validationLabel = nullptr;
};

}  // namespace gridlock::ui
