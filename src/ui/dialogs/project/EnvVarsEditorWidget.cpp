/**
 * @file EnvVarsEditorWidget.cpp
 * @brief Implementation of the reusable KEY=VALUE environment variables table editor.
 */

#include "EnvVarsEditorWidget.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "ProjectDialogStyle.hpp"
#include "../../../core/managers/LaunchConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

EnvVarsEditorWidget::EnvVarsEditorWidget(QWidget* parent) : QWidget(parent) {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(4);

  m_table = new QTableWidget(0, 2, this);
  m_table->setObjectName(QStringLiteral("envVarsTable"));
  m_table->setAccessibleName(tr("Environment Variables Table"));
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
  m_addBtn->setAccessibleName(tr("Add Environment Variable"));
  m_addBtn->setToolTip(tr("Add a new environment variable row and begin editing immediately"));
  m_removeBtn = new QPushButton(tr("Remove"), this);
  m_removeBtn->setObjectName(QStringLiteral("envVarsRemoveBtn"));
  m_removeBtn->setAccessibleName(tr("Remove Selected Environment Variables"));
  m_pasteBtn = new QPushButton(tr("Paste KEY=VALUE..."), this);
  m_pasteBtn->setObjectName(QStringLiteral("envVarsPasteBtn"));
  m_pasteBtn->setAccessibleName(tr("Paste Environment Variables"));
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

QDialog* EnvVarsEditorWidget::createPasteEnvDialog(const QString& seedText,
                                                   QPlainTextEdit** outTextEdit) {
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("pasteEnvVarsDialog"));
  dlg->setWindowTitle(tr("Paste Environment Variables"));
  dlg->setAccessibleName(tr("Paste Environment Variables"));
  dlg->setMinimumSize(440, 260);
  dlg->resize(480, 320);

  auto* layout = new QVBoxLayout(dlg);
  layout->setContentsMargins(12, 10, 12, 10);
  layout->setSpacing(8);

  auto* prompt = new QLabel(tr("Enter one KEY=VALUE pair per line:"), dlg);
  prompt->setObjectName(QStringLiteral("pasteEnvVarsPromptLabel"));
  layout->addWidget(prompt);

  auto* edit = new QPlainTextEdit(dlg);
  edit->setObjectName(QStringLiteral("pasteEnvVarsTextEdit"));
  edit->setAccessibleName(tr("Environment variables text input"));
  edit->setFrameShape(QFrame::StyledPanel);
  edit->setLineWrapMode(QPlainTextEdit::NoWrap);
  edit->setPlaceholderText(tr("OMP_NUM_THREADS=4\nMY_VAR=value"));
  edit->setPlainText(seedText);
  layout->addWidget(edit, 1);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
  buttons->setObjectName(QStringLiteral("pasteEnvVarsButtonBox"));
  layout->addWidget(buttons);

  auto applyTheme = [dlg, edit]() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    dlg->setStyleSheet(workstationDialogStyleSheet());
    edit->setStyleSheet(
        QStringLiteral(
            "QPlainTextEdit#pasteEnvVarsTextEdit { "
            "background-color: %1; color: %2; border: 1px solid %3; "
            "border-radius: 3px; padding: 6px 8px; "
            "selection-background-color: %4; selection-color: %5; } "
            "QPlainTextEdit#pasteEnvVarsTextEdit:focus { "
            "border: 1.5px solid %6; }")
            .arg(pal.inputHex, pal.textHex, pal.borderHex,
                 pal.selectionBgHex, pal.selectionTextHex, pal.accentHex));
  };
  applyTheme();
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
          dlg, [applyTheme](bool) { applyTheme(); });
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
          dlg, [applyTheme](const QString&) { applyTheme(); });

  connect(buttons, &QDialogButtonBox::accepted, dlg, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);

  if (outTextEdit) *outTextEdit = edit;
  return dlg;
}

void EnvVarsEditorWidget::applyPastedEnvironmentText(const QString& raw) {
  if (raw.trimmed().isEmpty()) return;
  const auto parsed = gridlock::core::LaunchConfigManager::parseEnvironmentLines(raw);
  if (parsed.isEmpty()) return;

  QHash<QString, QString> merged = environmentMap();
  for (auto it = parsed.constBegin(); it != parsed.constEnd(); ++it) {
    merged.insert(it.key(), it.value());
  }
  setEnvironmentMap(merged);
  emit environmentChanged();
}

void EnvVarsEditorWidget::pasteKeyValueLines() {
  const QClipboard* cb = QApplication::clipboard();
  const QString seed = cb ? cb->text().trimmed() : QString();
  QPlainTextEdit* edit = nullptr;
  QDialog* dlg = createPasteEnvDialog(seed, &edit);
  if (!dlg) return;
  const int rc = dlg->exec();
  const QString raw = edit ? edit->toPlainText() : QString();
  delete dlg;
  if (rc != QDialog::Accepted) return;
  applyPastedEnvironmentText(raw);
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
