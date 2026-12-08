/**
 * @file EnvVarsEditorWidget.cpp
 * @brief Implementation of the reusable KEY=VALUE environment variables table editor.
 */

#include "EnvVarsEditorWidget.hpp"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "../../../core/managers/LaunchConfigManager.hpp"

namespace gridlock::ui {

EnvVarsEditorWidget::EnvVarsEditorWidget(QWidget* parent) : QWidget(parent) {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(4);

  m_table = new QTableWidget(0, 2, this);
  m_table->setObjectName(QStringLiteral("envVarsTable"));
  m_table->setHorizontalHeaderLabels({tr("Variable"), tr("Value")});
  m_table->horizontalHeader()->setStretchLastSection(true);
  m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
  m_table->setColumnWidth(0, 180);
  m_table->verticalHeader()->setVisible(false);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_table->setMinimumHeight(110);
  m_table->setMaximumHeight(180);
  root->addWidget(m_table, 1);

  auto* btnRow = new QHBoxLayout();
  btnRow->setContentsMargins(0, 0, 0, 0);
  btnRow->setSpacing(6);

  m_addBtn = new QPushButton(tr("Add"), this);
  m_addBtn->setObjectName(QStringLiteral("envVarsAddBtn"));
  m_removeBtn = new QPushButton(tr("Remove"), this);
  m_removeBtn->setObjectName(QStringLiteral("envVarsRemoveBtn"));
  m_pasteBtn = new QPushButton(tr("Paste KEY=VALUE..."), this);
  m_pasteBtn->setObjectName(QStringLiteral("envVarsPasteBtn"));

  btnRow->addWidget(m_addBtn);
  btnRow->addWidget(m_removeBtn);
  btnRow->addWidget(m_pasteBtn);
  btnRow->addStretch(1);
  root->addLayout(btnRow);

  connect(m_addBtn, &QPushButton::clicked, this, [this]() {
    addRow(QString(), QString());
    if (m_table->rowCount() > 0) {
      m_table->setCurrentCell(m_table->rowCount() - 1, 0);
    }
    emit environmentChanged();
  });
  connect(m_removeBtn, &QPushButton::clicked, this, &EnvVarsEditorWidget::removeSelectedRows);
  connect(m_pasteBtn, &QPushButton::clicked, this, &EnvVarsEditorWidget::pasteKeyValueLines);
  connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem*) {
    emit environmentChanged();
  });
}

void EnvVarsEditorWidget::addRow(const QString& key, const QString& value) {
  const QSignalBlocker blocker(m_table);
  const int row = m_table->rowCount();
  m_table->insertRow(row);
  auto* keyItem = new QTableWidgetItem(key);
  auto* valItem = new QTableWidgetItem(value);
  m_table->setItem(row, 0, keyItem);
  m_table->setItem(row, 1, valItem);
}

void EnvVarsEditorWidget::removeSelectedRows() {
  const auto ranges = m_table->selectedRanges();
  if (ranges.isEmpty()) {
    const int cur = m_table->currentRow();
    if (cur >= 0) {
      m_table->removeRow(cur);
      emit environmentChanged();
    }
    return;
  }
  QList<int> rows;
  for (const auto& r : ranges) {
    for (int i = r.topRow(); i <= r.bottomRow(); ++i) {
      if (!rows.contains(i)) rows.append(i);
    }
  }
  std::sort(rows.begin(), rows.end(), std::greater<int>());
  for (int row : rows) m_table->removeRow(row);
  emit environmentChanged();
}

void EnvVarsEditorWidget::pasteKeyValueLines() {
  const QClipboard* cb = QApplication::clipboard();
  const QString seed = cb ? cb->text().trimmed() : QString();
  bool ok = false;
  const QString raw = QInputDialog::getMultiLineText(
      this, tr("Paste Environment Variables"),
      tr("Enter one KEY=VALUE pair per line:"), seed, &ok);
  if (!ok || raw.trimmed().isEmpty()) return;

  const auto parsed = gridlock::core::LaunchConfigManager::parseEnvironmentLines(raw);
  if (parsed.isEmpty()) return;

  QHash<QString, QString> merged = environmentMap();
  for (auto it = parsed.constBegin(); it != parsed.constEnd(); ++it) {
    merged.insert(it.key(), it.value());
  }
  setEnvironmentMap(merged);
  emit environmentChanged();
}

void EnvVarsEditorWidget::setEnvironmentMap(const QHash<QString, QString>& envMap) {
  const QSignalBlocker blocker(m_table);
  m_table->setRowCount(0);
  QStringList keys = envMap.keys();
  std::sort(keys.begin(), keys.end());
  for (const QString& rawKey : keys) {
    const QString key = rawKey.trimmed();
    if (!key.isEmpty()) addRow(key, envMap.value(rawKey));
  }
}

QHash<QString, QString> EnvVarsEditorWidget::environmentMap() const {
  QHash<QString, QString> out;
  for (int r = 0; r < m_table->rowCount(); ++r) {
    const QTableWidgetItem* kItem = m_table->item(r, 0);
    const QTableWidgetItem* vItem = m_table->item(r, 1);
    const QString key = kItem ? kItem->text().trimmed() : QString();
    if (key.isEmpty() || key.contains(QLatin1Char('='))) continue;
    out.insert(key, vItem ? vItem->text() : QString());
  }
  return out;
}

void EnvVarsEditorWidget::setSerializedEnvironment(const QString& raw) {
  setEnvironmentMap(gridlock::core::LaunchConfigManager::parseEnvironmentLines(raw));
}

QString EnvVarsEditorWidget::serializedEnvironment() const {
  return gridlock::core::LaunchConfigManager::serializeEnvironmentMap(environmentMap());
}

}  // namespace gridlock::ui
