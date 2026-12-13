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
#include "../../../core/managers/ThemeManager.hpp"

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
  m_addBtn->setToolTip(tr("Add a new environment variable row and begin editing immediately"));
  m_removeBtn = new QPushButton(tr("Remove"), this);
  m_removeBtn->setObjectName(QStringLiteral("envVarsRemoveBtn"));
  m_pasteBtn = new QPushButton(tr("Paste KEY=VALUE..."), this);
  m_pasteBtn->setObjectName(QStringLiteral("envVarsPasteBtn"));
  m_pasteBtn->setToolTip(tr("Paste one or more KEY=VALUE lines into the table"));

  btnRow->addWidget(m_addBtn);
  btnRow->addWidget(m_removeBtn);
  btnRow->addWidget(m_pasteBtn);
  btnRow->addStretch(1);
  root->addLayout(btnRow);

  m_validationLabel = new QLabel(this);
  m_validationLabel->setObjectName(QStringLiteral("envVarsValidationLabel"));
  m_validationLabel->setWordWrap(true);
  m_validationLabel->setVisible(false);
  auto syncValStyle = [this]() {
    if (!m_validationLabel) return;
    const auto pal = gridlock::core::ThemeManager::activePalette();
    m_validationLabel->setStyleSheet(QStringLiteral("color: %1; font-weight: 600;").arg(pal.warningHex));
  };
  syncValStyle();
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
          this, [syncValStyle](bool) { syncValStyle(); });
  root->addWidget(m_validationLabel);

  connect(m_addBtn, &QPushButton::clicked, this, [this]() {
    addRow(QString(), QString());
    if (m_table->rowCount() > 0) {
      const int row = m_table->rowCount() - 1;
      m_table->setCurrentCell(row, 0);
      if (QTableWidgetItem* keyItem = m_table->item(row, 0)) {
        m_table->editItem(keyItem);
      }
    }
    updateButtonStates();
    emit environmentChanged();
  });
  connect(m_removeBtn, &QPushButton::clicked, this, &EnvVarsEditorWidget::removeSelectedRows);
  connect(m_pasteBtn, &QPushButton::clicked, this, &EnvVarsEditorWidget::pasteKeyValueLines);
  connect(m_table, &QTableWidget::itemSelectionChanged, this, &EnvVarsEditorWidget::updateButtonStates);
  connect(m_table, &QTableWidget::itemChanged, this, &EnvVarsEditorWidget::handleItemChanged);
  updateButtonStates();
}

void EnvVarsEditorWidget::updateButtonStates() {
  if (!m_removeBtn || !m_table) return;
  const bool hasSelection =
      m_table->rowCount() > 0 && (!m_table->selectedRanges().isEmpty() || m_table->currentRow() >= 0);
  m_removeBtn->setEnabled(hasSelection);
  m_removeBtn->setToolTip(hasSelection ? tr("Remove selected environment variable row(s)")
                                       : tr("Select one or more rows to remove"));
}

void EnvVarsEditorWidget::handleItemChanged(QTableWidgetItem* item) {
  if (!item || !m_table) {
    emit environmentChanged();
    return;
  }
  if (item->column() == 0) {
    const QString raw = item->text();
    const int eq = raw.indexOf(QLatin1Char('='));
    if (eq > 0) {
      const QString splitKey = raw.left(eq).trimmed();
      const QString splitVal = raw.mid(eq + 1);
      if (!splitKey.isEmpty()) {
        const QSignalBlocker blocker(m_table);
        item->setText(splitKey);
        QTableWidgetItem* valItem = m_table->item(item->row(), 1);
        if (!valItem) {
          valItem = new QTableWidgetItem();
          m_table->setItem(item->row(), 1, valItem);
        }
        valItem->setText(splitVal);
        if (m_validationLabel) m_validationLabel->setVisible(false);
      } else if (m_validationLabel) {
        m_validationLabel->setText(tr("Invalid variable entry '%1': variable name before '=' cannot be empty.").arg(raw));
        m_validationLabel->setVisible(true);
      }
    } else if (eq == 0) {
      if (m_validationLabel) {
        m_validationLabel->setText(tr("Invalid variable entry '%1': variable name before '=' cannot be empty.").arg(raw));
        m_validationLabel->setVisible(true);
      }
    } else if (m_validationLabel) {
      m_validationLabel->setVisible(false);
    }
  }
  emit environmentChanged();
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
      updateButtonStates();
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
  updateButtonStates();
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
  {
    const QSignalBlocker blocker(m_table);
    m_table->setRowCount(0);
    QStringList keys = envMap.keys();
    std::sort(keys.begin(), keys.end());
    for (const QString& rawKey : keys) {
      const QString key = rawKey.trimmed();
      if (!key.isEmpty()) addRow(key, envMap.value(rawKey));
    }
  }
  if (m_validationLabel) m_validationLabel->setVisible(false);
  updateButtonStates();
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
