/**
 * @file BeforeLaunchStepsWidget.cpp
 * @brief Ordered Before Launch pipeline step editor implementation.
 */

#include "BeforeLaunchStepsWidget.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include "ProjectDialogStyle.hpp"

namespace gridlock::ui {

namespace {

constexpr int kColEnabled = 0;
constexpr int kColLabel = 1;
constexpr int kColArg = 2;

QString defaultLabelForKind(const QString& kind) {
  const QString k = kind.trimmed().toLower();
  if (k == QLatin1String("configure")) return QStringLiteral("Configure");
  if (k == QLatin1String("check")) return QStringLiteral("Check");
  if (k == QLatin1String("test")) return QStringLiteral("Run Tests");
  if (k == QLatin1String("compile_db")) return QStringLiteral("Generate compile_commands.json");
  if (k == QLatin1String("clean")) return QStringLiteral("Clean");
  if (k == QLatin1String("container_build")) return QStringLiteral("Build Container Image");
  if (k == QLatin1String("lxd_push")) return QStringLiteral("Push Binary to LXD Instance");
  if (k == QLatin1String("remote_deploy")) return QStringLiteral("Deploy to Remote Host");
  return QStringLiteral("Build");
}

}  // namespace

BeforeLaunchStepsWidget::BeforeLaunchStepsWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("BeforeLaunchStepsWidget"));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(6);

  auto* bar = new QHBoxLayout();
  bar->setSpacing(4);
  m_kindCombo = new QComboBox(this);
  m_kindCombo->setObjectName(QStringLiteral("beforeLaunchStepKindCombo"));
  m_kindCombo->setAccessibleName(tr("Before launch step type"));
  m_kindCombo->addItem(tr("Build"), QStringLiteral("build"));
  m_kindCombo->addItem(tr("Configure"), QStringLiteral("configure"));
  m_kindCombo->addItem(tr("Check"), QStringLiteral("check"));
  m_kindCombo->addItem(tr("Run Tests"), QStringLiteral("test"));
  m_kindCombo->addItem(tr("Generate compile_commands.json"), QStringLiteral("compile_db"));
  m_kindCombo->addItem(tr("Clean"), QStringLiteral("clean"));
  m_kindCombo->addItem(tr("Build Container Image"), QStringLiteral("container_build"));
  m_kindCombo->addItem(tr("Push Binary to LXD Instance"), QStringLiteral("lxd_push"));
  m_kindCombo->addItem(tr("Deploy to Remote Host"), QStringLiteral("remote_deploy"));

  m_addBtn = new QPushButton(tr("+"), this);
  m_addBtn->setObjectName(QStringLiteral("beforeLaunchAddBtn"));
  m_addBtn->setAccessibleName(tr("Add before launch step"));
  m_addBtn->setToolTip(tr("Add selected step to the Before Launch pipeline"));
  configureFontScaledCompactButton(m_addBtn);

  m_removeBtn = new QPushButton(tr("-"), this);
  m_removeBtn->setObjectName(QStringLiteral("beforeLaunchRemoveBtn"));
  m_removeBtn->setAccessibleName(tr("Remove selected before launch step"));
  m_removeBtn->setToolTip(tr("Remove selected step"));
  configureFontScaledCompactButton(m_removeBtn);

  m_editBtn = new QPushButton(tr("Edit"), this);
  m_editBtn->setObjectName(QStringLiteral("beforeLaunchEditBtn"));
  m_editBtn->setAccessibleName(tr("Edit selected before launch step"));

  m_upBtn = new QPushButton(tr("Up"), this);
  m_upBtn->setObjectName(QStringLiteral("beforeLaunchMoveUpBtn"));
  m_upBtn->setAccessibleName(tr("Move selected step up"));

  m_downBtn = new QPushButton(tr("Down"), this);
  m_downBtn->setObjectName(QStringLiteral("beforeLaunchMoveDownBtn"));
  m_downBtn->setAccessibleName(tr("Move selected step down"));

  bar->addWidget(m_kindCombo, 1);
  bar->addWidget(m_addBtn);
  bar->addWidget(m_removeBtn);
  bar->addWidget(m_editBtn);
  bar->addWidget(m_upBtn);
  bar->addWidget(m_downBtn);
  root->addLayout(bar);

  m_table = new QTableWidget(0, 3, this);
  m_table->setObjectName(QStringLiteral("beforeLaunchStepsTable"));
  m_table->setAccessibleName(tr("Before launch pipeline steps"));
  m_table->setHorizontalHeaderLabels({tr("On"), tr("Step"), tr("Target / Arguments")});
  m_table->verticalHeader()->setVisible(false);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::SingleSelection);
  m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
  m_table->horizontalHeader()->setSectionResizeMode(kColEnabled, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(kColLabel, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(kColArg, QHeaderView::Stretch);
  m_table->setMinimumHeight(96);
  m_table->setMaximumHeight(160);
  root->addWidget(m_table);

  connect(m_addBtn, &QPushButton::clicked, this, &BeforeLaunchStepsWidget::onAddStep);
  connect(m_removeBtn, &QPushButton::clicked, this, &BeforeLaunchStepsWidget::onRemoveStep);
  connect(m_editBtn, &QPushButton::clicked, this, &BeforeLaunchStepsWidget::onEditStep);
  connect(m_upBtn, &QPushButton::clicked, this, &BeforeLaunchStepsWidget::onMoveUp);
  connect(m_downBtn, &QPushButton::clicked, this, &BeforeLaunchStepsWidget::onMoveDown);
  connect(m_table, &QTableWidget::currentCellChanged, this, [this](int, int, int, int) {
    updateButtonStates();
  });
  connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem*) {
    if (!m_updating) emit stepsChanged();
  });
  updateButtonStates();
}

void BeforeLaunchStepsWidget::setSteps(const QVector<core::LaunchBeforeStep>& steps) {
  m_updating = true;
  m_table->setRowCount(0);
  for (const auto& step : steps) {
    addStepRow(step);
  }
  if (m_table->rowCount() > 0) m_table->selectRow(0);
  m_updating = false;
  updateButtonStates();
}

QVector<core::LaunchBeforeStep> BeforeLaunchStepsWidget::steps() const {
  QVector<core::LaunchBeforeStep> out;
  out.reserve(m_table->rowCount());
  for (int r = 0; r < m_table->rowCount(); ++r) {
    core::LaunchBeforeStep st;
    const auto* enItem = m_table->item(r, kColEnabled);
    const auto* lblItem = m_table->item(r, kColLabel);
    const auto* argItem = m_table->item(r, kColArg);
    st.enabled = !enItem || enItem->checkState() == Qt::Checked;
    st.kind = lblItem ? lblItem->data(Qt::UserRole).toString().trimmed().toLower() : QStringLiteral("build");
    if (st.kind.isEmpty()) st.kind = QStringLiteral("build");
    st.label = lblItem ? lblItem->text().trimmed() : defaultLabelForKind(st.kind);
    if (st.label.isEmpty()) st.label = defaultLabelForKind(st.kind);
    st.argument = argItem ? argItem->text().trimmed() : QString();
    out.append(std::move(st));
  }
  return out;
}

void BeforeLaunchStepsWidget::addStepRow(const core::LaunchBeforeStep& step) {
  const int row = m_table->rowCount();
  m_table->insertRow(row);

  auto* enItem = new QTableWidgetItem();
  enItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
  enItem->setCheckState(step.enabled ? Qt::Checked : Qt::Unchecked);
  m_table->setItem(row, kColEnabled, enItem);

  const QString kind = step.kind.trimmed().isEmpty() ? QStringLiteral("build") : step.kind.trimmed().toLower();
  const QString lbl = step.label.trimmed().isEmpty() ? defaultLabelForKind(kind) : step.label.trimmed();
  auto* lblItem = new QTableWidgetItem(lbl);
  lblItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
  lblItem->setData(Qt::UserRole, kind);
  m_table->setItem(row, kColLabel, lblItem);

  auto* argItem = new QTableWidgetItem(step.argument.trimmed());
  argItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
  m_table->setItem(row, kColArg, argItem);
}

void BeforeLaunchStepsWidget::updateButtonStates() {
  const int row = m_table->currentRow();
  const int count = m_table->rowCount();
  const bool valid = row >= 0 && row < count;
  m_removeBtn->setEnabled(valid);
  m_editBtn->setEnabled(valid);
  m_upBtn->setEnabled(valid && row > 0);
  m_downBtn->setEnabled(valid && row + 1 < count);
}

void BeforeLaunchStepsWidget::onAddStep() {
  const QString kind = m_kindCombo->currentData().toString();
  core::LaunchBeforeStep st;
  st.kind = kind.isEmpty() ? QStringLiteral("build") : kind;
  st.label = defaultLabelForKind(st.kind);
  st.enabled = true;
  m_updating = true;
  addStepRow(st);
  m_table->selectRow(m_table->rowCount() - 1);
  m_updating = false;
  updateButtonStates();
  emit stepsChanged();
}

void BeforeLaunchStepsWidget::onRemoveStep() {
  const int row = m_table->currentRow();
  if (row < 0 || row >= m_table->rowCount()) return;
  m_updating = true;
  m_table->removeRow(row);
  if (m_table->rowCount() > 0) {
    m_table->selectRow((std::min)(row, m_table->rowCount() - 1));
  }
  m_updating = false;
  updateButtonStates();
  emit stepsChanged();
}

QDialog* BeforeLaunchStepsWidget::createEditStepDialog(const QString& stepLabel,
                                                       const QString& currentArg,
                                                       QLineEdit** outArgEdit) {
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("beforeLaunchEditStepDialog"));
  dlg->setWindowTitle(tr("Edit Before Launch Step"));
  dlg->setAccessibleName(tr("Edit Before Launch Step"));
  dlg->setMinimumWidth(420);
  dlg->resize(480, 140);

  auto* lay = new QVBoxLayout(dlg);
  lay->setContentsMargins(12, 10, 12, 10);
  lay->setSpacing(8);

  auto* prompt = new QLabel(tr("Target or extra arguments for '%1':").arg(stepLabel), dlg);
  prompt->setObjectName(QStringLiteral("beforeLaunchEditStepPromptLabel"));
  prompt->setWordWrap(true);
  lay->addWidget(prompt);

  auto* edit = new QLineEdit(dlg);
  edit->setObjectName(QStringLiteral("beforeLaunchEditStepEdit"));
  edit->setAccessibleName(tr("Target or extra arguments for before launch step"));
  edit->setPlaceholderText(tr("Optional target name or CLI flags (e.g., all, --release)"));
  edit->setText(currentArg);
  lay->addWidget(edit);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
  buttons->setObjectName(QStringLiteral("beforeLaunchEditStepButtonBox"));
  lay->addWidget(buttons);

  auto applyTheme = [dlg]() { dlg->setStyleSheet(workstationDialogStyleSheet()); };
  applyTheme();
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
          dlg, [applyTheme](bool) { applyTheme(); });
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
          dlg, [applyTheme](const QString&) { applyTheme(); });

  connect(buttons, &QDialogButtonBox::accepted, dlg, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);

  if (outArgEdit) *outArgEdit = edit;
  return dlg;
}

void BeforeLaunchStepsWidget::onEditStep() {
  const int row = m_table->currentRow();
  if (row < 0 || row >= m_table->rowCount()) return;
  auto* argItem = m_table->item(row, kColArg);
  auto* lblItem = m_table->item(row, kColLabel);
  if (!argItem || !lblItem) return;
  QLineEdit* edit = nullptr;
  QDialog* dlg = createEditStepDialog(lblItem->text(), argItem->text(), &edit);
  if (!dlg) return;
  const int rc = dlg->exec();
  const QString updated = edit ? edit->text().trimmed() : QString();
  delete dlg;
  if (rc == QDialog::Accepted) {
    argItem->setText(updated);
    emit stepsChanged();
  }
}

void BeforeLaunchStepsWidget::onMoveUp() {
  const int row = m_table->currentRow();
  if (row <= 0 || row >= m_table->rowCount()) return;
  QVector<core::LaunchBeforeStep> cur = steps();
  cur.swapItemsAt(row, row - 1);
  setSteps(cur);
  m_table->selectRow(row - 1);
  updateButtonStates();
  emit stepsChanged();
}

void BeforeLaunchStepsWidget::onMoveDown() {
  const int row = m_table->currentRow();
  if (row < 0 || row + 1 >= m_table->rowCount()) return;
  QVector<core::LaunchBeforeStep> cur = steps();
  cur.swapItemsAt(row, row + 1);
  setSteps(cur);
  m_table->selectRow(row + 1);
  updateButtonStates();
  emit stepsChanged();
}

}  // namespace gridlock::ui
