/**
 * @file FieldMethodPickerDialog.cpp
 * @brief Implementation of the themed modal FieldMethodPickerDialog.
 */

#include "FieldMethodPickerDialog.hpp"

#include "../../core/managers/ThemeManager.hpp"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

using ThemePalette = core::managers::ThemeManager::ThemePalette;

QString legibleHexOn(const QString& candidateHex, const QString& bgHex, const ThemePalette& pal) {
  const QColor fg(candidateHex);
  const QColor bg(bgHex);
  if (fg.isValid() && bg.isValid() && ThemePalette::wcagContrastRatio(fg, bg) >= 4.5) {
    return fg.name();
  }
  return pal.contrastTextFor(bgHex);
}

QString blendedHex(const QString& baseHex, const QString& tintHex, double alpha) {
  const QColor b(baseHex);
  const QColor t(tintHex);
  if (!b.isValid() || !t.isValid()) return baseHex;
  const double a = std::clamp(alpha, 0.0, 1.0);
  const QColor out(
      static_cast<int>(b.red() * (1.0 - a) + t.red() * a),
      static_cast<int>(b.green() * (1.0 - a) + t.green() * a),
      static_cast<int>(b.blue() * (1.0 - a) + t.blue() * a));
  return out.name();
}

}  // namespace

FieldMethodPickerDialog::FieldMethodPickerDialog(const FieldMethodPickerConfig& config,
                                                 QWidget* parent)
    : QDialog(parent), m_allowEmptySelection(config.allowEmptySelection) {
  setObjectName(QStringLiteral("fieldMethodPickerDialog"));
  const QString titleText =
      config.title.trimmed().isEmpty() ? tr("Select Members") : config.title.trimmed();
  setWindowTitle(titleText);
  setModal(true);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(14, 12, 14, 12);
  root->setSpacing(10);

  auto* headerRow = new QHBoxLayout();
  headerRow->setSpacing(8);
  m_titleLabel = new QLabel(titleText, this);
  m_titleLabel->setObjectName(QStringLiteral("fieldPickerTitle"));
  m_titleLabel->setWordWrap(true);
  headerRow->addWidget(m_titleLabel, 1);

  m_countBadge = new QLabel(this);
  m_countBadge->setObjectName(QStringLiteral("fieldPickerCountBadge"));
  headerRow->addWidget(m_countBadge, 0, Qt::AlignRight | Qt::AlignVCenter);
  root->addLayout(headerRow);

  m_descLabel = new QLabel(config.description.trimmed(), this);
  m_descLabel->setObjectName(QStringLiteral("fieldPickerDescription"));
  m_descLabel->setWordWrap(true);
  m_descLabel->setVisible(!config.description.trimmed().isEmpty());
  root->addWidget(m_descLabel);

  auto* toolRow = new QHBoxLayout();
  toolRow->setSpacing(6);
  m_selectAllBtn = new QPushButton(tr("Select All"), this);
  m_selectAllBtn->setObjectName(QStringLiteral("fieldPickerSelectAllBtn"));
  m_selectAllBtn->setAccessibleName(tr("Select all items"));
  m_selectAllBtn->setAutoDefault(false);
  connect(m_selectAllBtn, &QPushButton::clicked, this, &FieldMethodPickerDialog::selectAll);
  toolRow->addWidget(m_selectAllBtn);

  m_selectNoneBtn = new QPushButton(tr("Select None"), this);
  m_selectNoneBtn->setObjectName(QStringLiteral("fieldPickerSelectNoneBtn"));
  m_selectNoneBtn->setAccessibleName(tr("Deselect all items"));
  m_selectNoneBtn->setAutoDefault(false);
  connect(m_selectNoneBtn, &QPushButton::clicked, this, &FieldMethodPickerDialog::selectNone);
  toolRow->addWidget(m_selectNoneBtn);
  toolRow->addStretch(1);
  root->addLayout(toolRow);

  m_listWidget = new QListWidget(this);
  m_listWidget->setObjectName(QStringLiteral("fieldPickerList"));
  m_listWidget->setAccessibleName(tr("Selectable fields or members"));
  m_listWidget->setSelectionMode(QAbstractItemView::SingleSelection);
  for (int i = 0; i < config.items.size(); ++i) {
    const auto& entry = config.items.at(i);
    const QString display =
        entry.detail.isEmpty() ? entry.label : tr("%1  [%2]").arg(entry.label, entry.detail);
    auto* item = new QListWidgetItem(display, m_listWidget);
    item->setData(Qt::UserRole, entry.id);
    item->setData(Qt::UserRole + 1, i);
    if (!entry.detail.isEmpty()) item->setToolTip(entry.detail);
    Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsUserCheckable;
    if (entry.enabled) flags |= Qt::ItemIsEnabled;
    item->setFlags(flags);
    item->setCheckState((entry.enabled && entry.checked) ? Qt::Checked : Qt::Unchecked);
  }
  connect(m_listWidget, &QListWidget::itemChanged, this,
          [this](QListWidgetItem*) { updateSelectionState(); });
  root->addWidget(m_listWidget, 1);

  if (!config.modes.isEmpty()) {
    auto* modeRow = new QHBoxLayout();
    modeRow->setSpacing(8);
    m_modeLabel = new QLabel(
        config.modeLabel.trimmed().isEmpty() ? tr("Style:") : config.modeLabel.trimmed(), this);
    m_modeLabel->setObjectName(QStringLiteral("fieldPickerModeLabel"));
    m_modeCombo = new QComboBox(this);
    m_modeCombo->setObjectName(QStringLiteral("fieldPickerModeCombo"));
    m_modeCombo->setAccessibleName(tr("Generation style"));
    for (const auto& mode : config.modes) {
      m_modeCombo->addItem(mode.label, mode.id);
    }
    const int modeIdx = std::clamp(config.defaultModeIndex, 0,
                                   (std::max)(0, static_cast<int>(config.modes.size()) - 1));
    m_modeCombo->setCurrentIndex(modeIdx);
    m_modeLabel->setBuddy(m_modeCombo);
    modeRow->addWidget(m_modeLabel);
    modeRow->addWidget(m_modeCombo, 1);
    root->addLayout(modeRow);
  }

  if (!config.options.isEmpty()) {
    auto* optsLay = new QVBoxLayout();
    optsLay->setSpacing(4);
    for (const auto& opt : config.options) {
      auto* box = new QCheckBox(opt.label, this);
      box->setObjectName(QStringLiteral("fieldPickerOpt_") + opt.id);
      box->setAccessibleName(opt.label);
      box->setChecked(opt.checked);
      box->setEnabled(opt.enabled);
      if (!opt.tooltip.isEmpty()) box->setToolTip(opt.tooltip);
      m_optionBoxes.insert(opt.id, box);
      optsLay->addWidget(box);
    }
    root->addLayout(optsLay);
  }

  m_buttonBox = new QDialogButtonBox(this);
  m_buttonBox->setObjectName(QStringLiteral("fieldPickerButtonBox"));
  const QString acceptLabel = config.acceptButtonText.trimmed().isEmpty()
                                  ? tr("Generate")
                                  : config.acceptButtonText.trimmed();
  m_acceptButton = m_buttonBox->addButton(acceptLabel, QDialogButtonBox::AcceptRole);
  m_acceptButton->setObjectName(QStringLiteral("fieldPickerAcceptBtn"));
  m_acceptButton->setAccessibleName(acceptLabel);
  m_acceptButton->setDefault(true);
  m_cancelButton = m_buttonBox->addButton(tr("Cancel"), QDialogButtonBox::RejectRole);
  m_cancelButton->setObjectName(QStringLiteral("fieldPickerCancelBtn"));
  m_cancelButton->setAccessibleName(tr("Cancel"));
  connect(m_buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(m_buttonBox);

  connect(&core::managers::ThemeManager::instance(), &core::managers::ThemeManager::themeChanged,
          this, [this](const QString&) { reloadStyle(); });
  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });

  const QFontMetrics fm(core::managers::ThemeManager::uiFont());
  const int charW = (std::max)(7, fm.averageCharWidth());
  const int lineH = (std::max)(16, fm.height());
  int targetW = charW * 64;
  int targetH = lineH * 22;
  const QScreen* scr =
      (parent && parent->screen()) ? parent->screen() : QGuiApplication::primaryScreen();
  if (scr && scr->availableGeometry().isValid()) {
    const QRect avail = scr->availableGeometry();
    targetW = std::clamp(targetW, (std::min)(380, avail.width() - 32),
                         (std::max)(340, avail.width() - 64));
    targetH = std::clamp(targetH, (std::min)(280, avail.height() - 32),
                         (std::max)(240, avail.height() - 64));
  }
  resize(targetW, targetH);

  reloadStyle();
  updateSelectionState();
  if (m_listWidget->count() > 0) {
    m_listWidget->setCurrentRow(0);
    m_listWidget->setFocus();
  }
}

FieldMethodPickerConfig FieldMethodPickerDialog::forConstructor(
    const core::refactor::EnclosingClassContext& cls) {
  FieldMethodPickerConfig cfg;
  cfg.title = tr("Generate Constructor for '%1'").arg(cls.className);
  cfg.description = tr("Select member fields to initialize in declaration order.");
  cfg.acceptButtonText = tr("Generate");
  cfg.allowEmptySelection = true;

  for (const auto& f : cls.fields) {
    FieldMethodPickerItem item;
    item.id = f.name;
    item.label = QStringLiteral("%1 %2").arg(f.type, f.name);
    if (f.hasDefaultInitializer) {
      item.detail = tr("default: %1").arg(f.defaultInitializer);
    }
    item.checked = true;
    item.enabled = true;
    cfg.items.append(std::move(item));
  }

  cfg.options.append(FieldMethodPickerCheckbox{
      .id = QStringLiteral("explicit"),
      .label = tr("Mark constructor explicit"),
      .tooltip = tr("Adds the explicit specifier to prevent unintended implicit conversions."),
      .checked = (cls.fields.size() == 1),
      .enabled = true,
  });
  return cfg;
}

FieldMethodPickerConfig FieldMethodPickerDialog::forSpecialMembers(
    const QString& className,
    const core::refactor::ExistingSpecialMembers& existing) {
  FieldMethodPickerConfig cfg;
  cfg.title = tr("Generate Special Members for '%1'").arg(className);
  cfg.description = tr("Choose Rule of 5 special member functions and generation style.");
  cfg.acceptButtonText = tr("Generate");
  cfg.allowEmptySelection = false;

  auto addMember = [&](const QString& id, const QString& label, bool alreadyExists) {
    FieldMethodPickerItem item;
    item.id = id;
    item.label = label;
    item.detail = alreadyExists ? tr("already declared") : QString();
    item.checked = !alreadyExists;
    item.enabled = !alreadyExists;
    cfg.items.append(std::move(item));
  };

  addMember(QStringLiteral("destructor"), tr("Destructor (~%1)").arg(className),
            existing.hasDestructor);
  addMember(QStringLiteral("copy_ctor"), tr("Copy Constructor (%1(const %1&))").arg(className),
            existing.hasCopyConstructor);
  addMember(QStringLiteral("copy_assign"),
            tr("Copy Assignment (%1& operator=(const %1&))").arg(className),
            existing.hasCopyAssignment);
  addMember(QStringLiteral("move_ctor"), tr("Move Constructor (%1(%1&&))").arg(className),
            existing.hasMoveConstructor);
  addMember(QStringLiteral("move_assign"),
            tr("Move Assignment (%1& operator=(%1&&))").arg(className),
            existing.hasMoveAssignment);

  cfg.modeLabel = tr("Generation mode:");
  cfg.modes = {
      {QStringLiteral("default"), tr("Default (= default;)")},
      {QStringLiteral("delete"), tr("Delete (= delete;)")},
      {QStringLiteral("stub"), tr("Member-wise Stub")},
  };
  cfg.defaultModeIndex = 0;

  cfg.options.append(FieldMethodPickerCheckbox{
      .id = QStringLiteral("virtual_destructor"),
      .label = tr("Virtual destructor (virtual ~%1)").arg(className),
      .tooltip = tr("Prefixes the generated destructor with virtual."),
      .checked = false,
      .enabled = !existing.hasDestructor,
  });
  cfg.options.append(FieldMethodPickerCheckbox{
      .id = QStringLiteral("noexcept_moves"),
      .label = tr("Mark move operations noexcept"),
      .tooltip = tr("Adds noexcept to generated move constructor and move assignment."),
      .checked = true,
      .enabled = true,
  });
  return cfg;
}

FieldMethodPickerConfig FieldMethodPickerDialog::forComparisonOperators(
    const core::refactor::EnclosingClassContext& cls,
    const core::refactor::ExistingComparisonOperators& existing,
    bool cpp20Default) {
  FieldMethodPickerConfig cfg;
  cfg.title = tr("Generate Comparison Operators for '%1'").arg(cls.className);
  cfg.description =
      tr("Select fields for member-wise comparison or emit C++20 defaulted operator<=>.");
  cfg.acceptButtonText = tr("Generate");
  cfg.allowEmptySelection = true;

  for (const auto& f : cls.fields) {
    cfg.items.append(FieldMethodPickerItem{
        .id = f.name,
        .label = QStringLiteral("%1 %2").arg(f.type, f.name),
        .detail = QString(),
        .checked = true,
        .enabled = true,
    });
  }

  cfg.options.append(FieldMethodPickerCheckbox{
      .id = QStringLiteral("spaceship"),
      .label = tr("Generate C++20 defaulted operator<=>"),
      .tooltip = existing.hasSpaceship
                     ? tr("operator<=> is already declared in this type.")
                     : tr("Emits auto operator<=>(const %1&) const = default;").arg(cls.className),
      .checked = cpp20Default && !existing.hasSpaceship,
      .enabled = !existing.hasSpaceship,
  });
  cfg.options.append(FieldMethodPickerCheckbox{
      .id = QStringLiteral("equal"),
      .label = tr("Generate operator=="),
      .tooltip = existing.hasEqual ? tr("operator== is already declared in this type.")
                                   : tr("Emits equality comparison operator==."),
      .checked = !cpp20Default && !existing.hasEqual,
      .enabled = !existing.hasEqual,
  });
  cfg.options.append(FieldMethodPickerCheckbox{
      .id = QStringLiteral("not_equal"),
      .label = tr("Generate operator!="),
      .tooltip = existing.hasNotEqual ? tr("operator!= is already declared in this type.")
                                      : tr("Emits pre-C++20 inequality operator!=."),
      .checked = !cpp20Default && !existing.hasNotEqual,
      .enabled = !existing.hasNotEqual,
  });
  return cfg;
}

QStringList FieldMethodPickerDialog::selectedIds() const {
  QStringList ids;
  if (!m_listWidget) return ids;
  for (int i = 0; i < m_listWidget->count(); ++i) {
    const QListWidgetItem* item = m_listWidget->item(i);
    if (item && (item->flags() & Qt::ItemIsEnabled) && item->checkState() == Qt::Checked) {
      ids.append(item->data(Qt::UserRole).toString());
    }
  }
  return ids;
}

QVector<int> FieldMethodPickerDialog::selectedIndices() const {
  QVector<int> out;
  if (!m_listWidget) return out;
  for (int i = 0; i < m_listWidget->count(); ++i) {
    const QListWidgetItem* item = m_listWidget->item(i);
    if (item && (item->flags() & Qt::ItemIsEnabled) && item->checkState() == Qt::Checked) {
      out.append(item->data(Qt::UserRole + 1).toInt());
    }
  }
  return out;
}

QString FieldMethodPickerDialog::selectedModeId() const {
  if (!m_modeCombo || m_modeCombo->currentIndex() < 0) return {};
  return m_modeCombo->currentData().toString();
}

bool FieldMethodPickerDialog::isOptionChecked(const QString& optionId) const {
  const QCheckBox* box = m_optionBoxes.value(optionId, nullptr);
  return box && box->isEnabled() && box->isChecked();
}

void FieldMethodPickerDialog::selectAll() {
  if (!m_listWidget) return;
  {
    const QSignalBlocker blocker(m_listWidget);
    for (int i = 0; i < m_listWidget->count(); ++i) {
      QListWidgetItem* item = m_listWidget->item(i);
      if (item && (item->flags() & Qt::ItemIsEnabled)) {
        item->setCheckState(Qt::Checked);
      }
    }
  }
  updateSelectionState();
}

void FieldMethodPickerDialog::selectNone() {
  if (!m_listWidget) return;
  {
    const QSignalBlocker blocker(m_listWidget);
    for (int i = 0; i < m_listWidget->count(); ++i) {
      QListWidgetItem* item = m_listWidget->item(i);
      if (item && (item->flags() & Qt::ItemIsEnabled)) {
        item->setCheckState(Qt::Unchecked);
      }
    }
  }
  updateSelectionState();
}

void FieldMethodPickerDialog::updateSelectionState() {
  int enabledCount = 0;
  int checkedCount = 0;
  if (m_listWidget) {
    for (int i = 0; i < m_listWidget->count(); ++i) {
      const QListWidgetItem* item = m_listWidget->item(i);
      if (item && (item->flags() & Qt::ItemIsEnabled)) {
        ++enabledCount;
        if (item->checkState() == Qt::Checked) ++checkedCount;
      }
    }
  }
  if (m_countBadge) {
    m_countBadge->setText(tr("%1 of %2 selected").arg(checkedCount).arg(enabledCount));
  }
  if (m_selectAllBtn) m_selectAllBtn->setEnabled(enabledCount > 0 && checkedCount < enabledCount);
  if (m_selectNoneBtn) m_selectNoneBtn->setEnabled(checkedCount > 0);
  if (m_acceptButton) {
    m_acceptButton->setEnabled(m_allowEmptySelection || checkedCount > 0);
  }
}

void FieldMethodPickerDialog::reloadStyle() {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QFont uiF = core::managers::ThemeManager::uiFont();
  const QFont codeF = core::managers::ThemeManager::codeFont();
  QFont titleF = uiF;
  titleF.setBold(true);

  if (m_titleLabel) m_titleLabel->setFont(titleF);
  if (m_descLabel) m_descLabel->setFont(uiF);
  if (m_countBadge) m_countBadge->setFont(uiF);
  if (m_selectAllBtn) m_selectAllBtn->setFont(uiF);
  if (m_selectNoneBtn) m_selectNoneBtn->setFont(uiF);
  if (m_listWidget) m_listWidget->setFont(codeF);
  if (m_modeLabel) m_modeLabel->setFont(uiF);
  if (m_modeCombo) m_modeCombo->setFont(uiF);
  for (QCheckBox* box : m_optionBoxes) {
    if (box) box->setFont(uiF);
  }

  const QString textFg = legibleHexOn(pal.textHex, pal.canvasHex, pal);
  const QString mutedFg = legibleHexOn(pal.mutedTextHex, pal.canvasHex, pal);
  const QString badgeBg = blendedHex(pal.headerHex, pal.accentHex, pal.isDark ? 0.20 : 0.12);
  const QString badgeFg = legibleHexOn(pal.accentHex, badgeBg, pal);
  const QString selBg = blendedHex(pal.headerHex, pal.accentHex, pal.isDark ? 0.24 : 0.16);
  const QString btnBg = pal.headerHex;
  const QString btnHover = blendedHex(pal.headerHex, pal.accentHex, pal.isDark ? 0.16 : 0.10);
  const QString btnFg = legibleHexOn(pal.textHex, btnBg, pal);
  const QString disFg = mutedFg;

  QString qss;
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog { background-color: ") + pal.canvasHex +
         QStringLiteral("; color: ") + textFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QLabel#fieldPickerTitle { color: ") +
         textFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QLabel#fieldPickerDescription { color: ") +
         mutedFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QLabel#fieldPickerCountBadge { background-color: ") +
         badgeBg + QStringLiteral("; color: ") + badgeFg +
         QStringLiteral("; border: 1px solid ") + pal.borderHex +
         QStringLiteral("; border-radius: 4px; padding: 2px 8px; font-weight: 600; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QListWidget#fieldPickerList { background-color: ") +
         pal.headerHex + QStringLiteral("; color: ") + textFg +
         QStringLiteral("; border: 1px solid ") + pal.borderHex +
         QStringLiteral("; border-radius: 4px; padding: 4px; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QListWidget#fieldPickerList:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QListWidget#fieldPickerList::item:selected { background-color: ") +
         selBg + QStringLiteral("; color: ") + textFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QListWidget#fieldPickerList::item:disabled { color: ") +
         disFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QComboBox#fieldPickerModeCombo { background-color: ") +
         pal.headerHex + QStringLiteral("; color: ") + btnFg +
         QStringLiteral("; border: 1px solid ") + pal.borderHex +
         QStringLiteral("; border-radius: 4px; padding: 4px 8px; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QComboBox#fieldPickerModeCombo:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QCheckBox { color: ") + textFg +
         QStringLiteral("; spacing: 6px; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QCheckBox:disabled { color: ") + disFg +
         QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QPushButton { background-color: ") + btnBg +
         QStringLiteral("; color: ") + btnFg + QStringLiteral("; border: 1px solid ") +
         pal.borderHex + QStringLiteral("; border-radius: 4px; padding: 4px 12px; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QPushButton:hover { background-color: ") +
         btnHover + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QPushButton:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#fieldMethodPickerDialog QPushButton:disabled { color: ") + disFg +
         QStringLiteral("; }\n");
  setStyleSheet(qss);
}

}  // namespace gridlock::ui
