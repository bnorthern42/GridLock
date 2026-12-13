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

namespace gridlock::ui {

/**
 * @class EnvVarsEditorWidget
 * @brief Key-value environment variables editor supporting Add, Remove, and KEY=VALUE paste/edit validation.
 */
class EnvVarsEditorWidget : public QWidget {
  Q_OBJECT

 public:
  explicit EnvVarsEditorWidget(QWidget* parent = nullptr);

  void setEnvironmentMap(const QHash<QString, QString>& envMap);
  QHash<QString, QString> environmentMap() const;

  void setSerializedEnvironment(const QString& raw);
  QString serializedEnvironment() const;

 signals:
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
