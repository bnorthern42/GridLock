/**
 * @file UiShowcaseDialog.cpp
 * @brief Implementation of the hidden UI Control Showcase dialog.
 */

#include "UiShowcaseDialog.hpp"
#include "../../../core/mpi/MpiLimits.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QProgressBar>
#include <QRadioButton>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace gridlock::ui {

UiShowcaseDialog::UiShowcaseDialog(QWidget *parent) : QDialog(parent) {
  setObjectName(QStringLiteral("UiShowcaseDialog"));
  setWindowTitle(tr("GridLock UI Control Showcase"));
  int minW = 680, minH = 480;
  int targetW = 1200, targetH = 820;
  if (QGuiApplication::platformName() != QStringLiteral("offscreen")) {
    if (const QScreen *scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
      const QRect avail = scr->availableGeometry();
      if (avail.width() > 0 && avail.height() > 0) {
        minW = (std::min)(minW, (std::max)(560, avail.width() - 32));
        minH = (std::min)(minH, (std::max)(420, avail.height() - 32));
        targetW = (std::min)(targetW, (std::max)(minW, avail.width() - 32));
        targetH = (std::min)(targetH, (std::max)(minH, avail.height() - 32));
      }
    }
  }
  setMinimumSize(minW, minH);
  resize(targetW, targetH);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  m_headerBar = new QWidget(this);
  m_headerBar->setObjectName(QStringLiteral("showcaseHeaderBar"));
  auto *hdrLayout = new QHBoxLayout(m_headerBar);
  hdrLayout->setContentsMargins(16, 10, 16, 10);
  hdrLayout->setSpacing(12);

  auto *titleCol = new QVBoxLayout();
  titleCol->setSpacing(2);
  m_titleLabel = new QLabel(tr("UI Control Showcase"), m_headerBar);
  m_titleLabel->setObjectName(QStringLiteral("showcaseTitleLabel"));
  m_subtitleLabel = new QLabel(
      tr("Side-by-side matrix of checkboxes, radio buttons, buttons, inputs, tabs, and theme tokens"),
      m_headerBar);
  m_subtitleLabel->setObjectName(QStringLiteral("showcaseSubtitleLabel"));
  titleCol->addWidget(m_titleLabel);
  titleCol->addWidget(m_subtitleLabel);
  hdrLayout->addLayout(titleCol, 1);

  auto *themeLabel = new QLabel(tr("Preview Theme:"), m_headerBar);
  m_themeCombo = new QComboBox(m_headerBar);
  m_themeCombo->setObjectName(QStringLiteral("showcaseThemeCombo"));
  auto &tm = core::managers::ThemeManager::instance();
  m_initialThemeId = tm.activeThemeId();
  for (const auto &meta : tm.availableThemeMetadata()) {
    m_themeCombo->addItem(meta.displayName, meta.id);
  }
  const int curIdx = m_themeCombo->findData(m_initialThemeId);
  if (curIdx >= 0) m_themeCombo->setCurrentIndex(curIdx);
  connect(m_themeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
    if (idx < 0 || !m_themeCombo) return;
    const QString tid = m_themeCombo->itemData(idx).toString();
    if (!tid.isEmpty()) core::managers::ThemeManager::instance().applyTheme(tid, false);
  });
  hdrLayout->addWidget(themeLabel);
  hdrLayout->addWidget(m_themeCombo);
  rootLayout->addWidget(m_headerBar);

  auto *bodyScroll = new QScrollArea(this);
  bodyScroll->setObjectName(QStringLiteral("showcaseScrollArea"));
  bodyScroll->setWidgetResizable(true);
  bodyScroll->setFrameShape(QFrame::NoFrame);
  auto *body = new QWidget(bodyScroll);
  body->setObjectName(QStringLiteral("showcaseBody"));
  auto *grid = new QGridLayout(body);
  grid->setContentsMargins(16, 14, 16, 14);
  grid->setHorizontalSpacing(14);
  grid->setVerticalSpacing(12);

  grid->addWidget(createCheckBoxCard(body), 0, 0);
  grid->addWidget(createRadioButtonCard(body), 0, 1);
  grid->addWidget(createButtonsCard(body), 1, 0);
  grid->addWidget(createInputsCard(body), 1, 1);
  grid->addWidget(createTabsAndGroupsCard(body), 2, 0, 1, 2);
  grid->setColumnStretch(0, 1);
  grid->setColumnStretch(1, 1);
  grid->setRowStretch(2, 1);
  bodyScroll->setWidget(body);
  rootLayout->addWidget(bodyScroll, 1);

  auto *footerWrap = new QWidget(this);
  footerWrap->setObjectName(QStringLiteral("showcaseFooterWrap"));
  auto *footerLay = new QHBoxLayout(footerWrap);
  footerLay->setContentsMargins(16, 8, 16, 8);
  m_footerBox = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close, footerWrap);
  m_footerBox->setObjectName(QStringLiteral("showcaseFooter"));
  if (QPushButton *applyBtn = m_footerBox->button(QDialogButtonBox::Apply)) {
    applyBtn->setObjectName(QStringLiteral("showcaseApplyThemeBtn"));
    applyBtn->setText(tr("Apply Theme"));
    applyBtn->setToolTip(tr("Keep the currently previewed theme active after closing the showcase"));
    connect(applyBtn, &QPushButton::clicked, this, [this]() {
      m_themeApplied = true;
      const QString tid = m_themeCombo ? m_themeCombo->currentData().toString() : QString();
      if (!tid.isEmpty()) {
        m_initialThemeId = tid;
        core::managers::ThemeManager::instance().applyTheme(tid, true);
      }
    });
  }
  if (QPushButton *closeBtn = m_footerBox->button(QDialogButtonBox::Close)) {
    closeBtn->setText(tr("Close"));
  }
  connect(m_footerBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
  footerLay->addWidget(m_footerBox);
  rootLayout->addWidget(footerWrap);

  reloadStyle();
  connect(&tm, &core::managers::ThemeManager::themeModeChanged, this, [this](bool) {
    if (m_themeCombo) {
      QSignalBlocker b(m_themeCombo);
      const int idx = m_themeCombo->findData(core::managers::ThemeManager::instance().activeThemeId());
      if (idx >= 0) m_themeCombo->setCurrentIndex(idx);
    }
    reloadStyle();
  });
}

void UiShowcaseDialog::revertPreviewIfUnapplied() {
  if (m_themeApplied || m_initialThemeId.isEmpty()) return;
  auto &tm = core::managers::ThemeManager::instance();
  if (tm.activeThemeId() != m_initialThemeId) {
    tm.applyTheme(m_initialThemeId, false);
  }
}

void UiShowcaseDialog::done(int r) {
  revertPreviewIfUnapplied();
  QDialog::done(r);
}

void UiShowcaseDialog::closeEvent(QCloseEvent *event) {
  revertPreviewIfUnapplied();
  QDialog::closeEvent(event);
}

QWidget *UiShowcaseDialog::createCheckBoxCard(QWidget *parent) {
  auto *card = new QGroupBox(tr("Checkboxes (Vector Indicator States)"), parent);
  auto *lay = new QGridLayout(card);
  lay->setContentsMargins(12, 14, 12, 10);
  lay->setHorizontalSpacing(16);
  lay->setVerticalSpacing(4);

  auto *cbUnchecked = new QCheckBox(tr("Unchecked (Neutral Border)"), card);
  cbUnchecked->setObjectName(QStringLiteral("showcaseCheckUnchecked"));

  auto *cbChecked = new QCheckBox(tr("Checked (Vector Checkmark)"), card);
  cbChecked->setObjectName(QStringLiteral("showcaseCheckChecked"));
  cbChecked->setChecked(true);

  auto *cbIndet = new QCheckBox(tr("Indeterminate (Tristate Dash)"), card);
  cbIndet->setObjectName(QStringLiteral("showcaseCheckIndeterminate"));
  cbIndet->setTristate(true);
  cbIndet->setCheckState(Qt::PartiallyChecked);

  auto *cbHover = new QCheckBox(tr("Hover State Preview"), card);
  cbHover->setObjectName(QStringLiteral("showcaseCheckHover"));
  cbHover->setProperty("gl_force_hover", true);

  auto *cbFocus = new QCheckBox(tr("Keyboard Focus Ring (:focus)"), card);
  cbFocus->setObjectName(QStringLiteral("showcaseCheckFocus"));
  cbFocus->setProperty("gl_force_focus", true);

  auto *cbDisOff = new QCheckBox(tr("Disabled Unchecked"), card);
  cbDisOff->setEnabled(false);

  auto *cbDisOn = new QCheckBox(tr("Disabled Checked"), card);
  cbDisOn->setChecked(true);
  cbDisOn->setEnabled(false);

  lay->addWidget(cbUnchecked, 0, 0);
  lay->addWidget(cbChecked, 0, 1);
  lay->addWidget(cbIndet, 1, 0);
  lay->addWidget(cbHover, 1, 1);
  lay->addWidget(cbFocus, 2, 0);
  lay->addWidget(cbDisOff, 2, 1);
  lay->addWidget(cbDisOn, 3, 0);
  return card;
}

QWidget *UiShowcaseDialog::createRadioButtonCard(QWidget *parent) {
  auto *card = new QGroupBox(tr("Radio Buttons (Circular Vector Ring && Dot)"), parent);
  auto *lay = new QGridLayout(card);
  lay->setContentsMargins(12, 14, 12, 10);
  lay->setHorizontalSpacing(16);
  lay->setVerticalSpacing(4);

  auto *liveGroup = new QButtonGroup(card);
  auto *rbUnselected = new QRadioButton(tr("Unselected (All Ranks)"), card);
  rbUnselected->setObjectName(QStringLiteral("showcaseRadioUnselected"));
  auto *rbSelected = new QRadioButton(tr("Selected (Focused Rank 0)"), card);
  rbSelected->setObjectName(QStringLiteral("showcaseRadioSelected"));
  rbSelected->setChecked(true);
  auto *rbHover = new QRadioButton(tr("Hover State Preview"), card);
  rbHover->setProperty("gl_force_hover", true);
  auto *rbFocus = new QRadioButton(tr("Keyboard Focus Ring (:focus)"), card);
  rbFocus->setProperty("gl_force_focus", true);
  liveGroup->addButton(rbUnselected);
  liveGroup->addButton(rbSelected);
  liveGroup->addButton(rbHover);
  liveGroup->addButton(rbFocus);

  auto *disGroup = new QButtonGroup(card);
  auto *rbDisOff = new QRadioButton(tr("Disabled Unselected"), card);
  rbDisOff->setEnabled(false);
  auto *rbDisOn = new QRadioButton(tr("Disabled Selected"), card);
  rbDisOn->setChecked(true);
  rbDisOn->setEnabled(false);
  disGroup->addButton(rbDisOff);
  disGroup->addButton(rbDisOn);

  lay->addWidget(rbUnselected, 0, 0);
  lay->addWidget(rbSelected, 0, 1);
  lay->addWidget(rbHover, 1, 0);
  lay->addWidget(rbFocus, 1, 1);
  lay->addWidget(rbDisOff, 2, 0);
  lay->addWidget(rbDisOn, 2, 1);
  return card;
}

QWidget *UiShowcaseDialog::createButtonsCard(QWidget *parent) {
  auto *card = new QGroupBox(tr("Buttons && Toggles"), parent);
  auto *vbox = new QVBoxLayout(card);
  vbox->setContentsMargins(12, 14, 12, 10);
  vbox->setSpacing(10);

  auto *row1 = new QHBoxLayout();
  row1->setSpacing(8);
  m_primaryAccentBtn = new QPushButton(tr("Launch Parallel Session"), card);
  m_primaryAccentBtn->setObjectName(QStringLiteral("showcasePrimaryBtn"));
  auto *secondaryBtn = new QPushButton(tr("Rebuild Target"), card);
  auto *disabledBtn = new QPushButton(tr("Disabled Action"), card);
  disabledBtn->setEnabled(false);
  row1->addWidget(m_primaryAccentBtn);
  row1->addWidget(secondaryBtn);
  row1->addWidget(disabledBtn);
  row1->addStretch(1);

  auto *row2 = new QHBoxLayout();
  row2->setSpacing(8);
  auto *toolChecked = new QToolButton(card);
  toolChecked->setText(tr("CFG Minimap Active"));
  toolChecked->setCheckable(true);
  toolChecked->setChecked(true);
  auto *toolNormal = new QToolButton(card);
  toolNormal->setText(tr("Decompiler Split"));
  toolNormal->setCheckable(true);
  row2->addWidget(toolChecked);
  row2->addWidget(toolNormal);
  row2->addStretch(1);

  vbox->addLayout(row1);
  vbox->addLayout(row2);
  vbox->addStretch(1);
  return card;
}

QWidget *UiShowcaseDialog::createInputsCard(QWidget *parent) {
  auto *card = new QGroupBox(tr("Text, Selection, && Numeric Inputs"), parent);
  auto *form = new QFormLayout(card);
  form->setContentsMargins(12, 14, 12, 10);
  form->setSpacing(8);

  auto *normalEdit = new QLineEdit(QStringLiteral("--ranks 8 --bind-to core"), card);
  auto *placeholderEdit = new QLineEdit(card);
  placeholderEdit->setPlaceholderText(tr("Filter symbols, expressions, or ranks..."));
  auto *disabledEdit = new QLineEdit(tr("Disabled configuration path"), card);
  disabledEdit->setEnabled(false);

  auto *comboSpinRow = new QHBoxLayout();
  comboSpinRow->setSpacing(8);
  auto *dialectCombo = new QComboBox(card);
  dialectCombo->addItems({tr("OpenMPI"), tr("MPICH / Hydra"), tr("Custom Flags")});
  auto *ranksSpin = new QSpinBox(card);
  ranksSpin->setRange(1, gridlock::core::mpi::kMaxMpiRanks);
  ranksSpin->setValue(16);
  comboSpinRow->addWidget(dialectCombo, 1);
  comboSpinRow->addWidget(ranksSpin);

  auto *sliderProgRow = new QHBoxLayout();
  sliderProgRow->setSpacing(10);
  auto *slider = new QSlider(Qt::Horizontal, card);
  slider->setRange(0, 100);
  slider->setValue(64);
  auto *progress = new QProgressBar(card);
  progress->setRange(0, 100);
  progress->setValue(68);
  sliderProgRow->addWidget(slider, 1);
  sliderProgRow->addWidget(progress, 1);

  form->addRow(tr("Active Input:"), normalEdit);
  form->addRow(tr("Placeholder:"), placeholderEdit);
  form->addRow(tr("Disabled:"), disabledEdit);
  form->addRow(tr("Combo / Spin:"), comboSpinRow);
  form->addRow(tr("Slider / Progress:"), sliderProgRow);
  return card;
}

QWidget *UiShowcaseDialog::createTabsAndGroupsCard(QWidget *parent) {
  auto *card = new QGroupBox(tr("Tabs && Nested Workstation Group Boxes"), parent);
  auto *vbox = new QVBoxLayout(card);
  vbox->setContentsMargins(12, 14, 12, 10);

  auto *tabs = new QTabWidget(card);
  tabs->setObjectName(QStringLiteral("showcaseTabWidget"));

  auto *overviewPage = new QWidget(tabs);
  auto *ovRow = new QHBoxLayout(overviewPage);
  ovRow->setContentsMargins(10, 10, 10, 10);
  ovRow->setSpacing(12);

  auto *subLeft = new QGroupBox(tr("Collective Synchronization Policy"), overviewPage);
  auto *subLeftLay = new QVBoxLayout(subLeft);
  auto *subChk1 = new QCheckBox(tr("Halt diverged ranks on collective mismatch"), subLeft);
  subChk1->setChecked(true);
  auto *subChk2 = new QCheckBox(tr("Highlight 64-byte cache-line padding holes"), subLeft);
  subLeftLay->addWidget(subChk1);
  subLeftLay->addWidget(subChk2);

  auto *subRight = new QGroupBox(tr("Stepping Scope Preset"), overviewPage);
  auto *subRightLay = new QVBoxLayout(subRight);
  auto *subRad1 = new QRadioButton(tr("Synchronized All Ranks"), subRight);
  subRad1->setChecked(true);
  auto *subRad2 = new QRadioButton(tr("Root Rank 0 Only"), subRight);
  subRightLay->addWidget(subRad1);
  subRightLay->addWidget(subRad2);

  ovRow->addWidget(subLeft, 1);
  ovRow->addWidget(subRight, 1);

  auto *memPage = new QWidget(tabs);
  auto *memForm = new QFormLayout(memPage);
  memForm->setContentsMargins(12, 10, 12, 10);
  memForm->setSpacing(6);
  auto *memSchemeCombo = new QComboBox(memPage);
  memSchemeCombo->addItems({tr("Distinct (Default)"), tr("Colorblind Safe"), tr("Monochrome")});
  auto *memGuardChk = new QCheckBox(tr("Highlight read-only .rodata and stack guard pages"), memPage);
  memGuardChk->setChecked(true);
  memForm->addRow(tr("Memory Map Palette:"), memSchemeCombo);
  memForm->addRow(QString(), memGuardChk);

  auto *telePage = new QWidget(tabs);
  auto *teleForm = new QFormLayout(telePage);
  teleForm->setContentsMargins(12, 10, 12, 10);
  teleForm->setSpacing(6);
  auto *deadlockSpin = new QSpinBox(telePage);
  deadlockSpin->setRange(1, 300);
  deadlockSpin->setValue(10);
  deadlockSpin->setSuffix(tr(" s"));
  auto *skewSpin = new QSpinBox(telePage);
  skewSpin->setRange(10, 10000);
  skewSpin->setValue(250);
  skewSpin->setSuffix(tr(" ms"));
  teleForm->addRow(tr("Deadlock Wait Threshold:"), deadlockSpin);
  teleForm->addRow(tr("Collective Skew Alert:"), skewSpin);

  tabs->addTab(overviewPage, tr("Inspection Overview"));
  tabs->addTab(memPage, tr("Memory Regions"));
  tabs->addTab(telePage, tr("Telemetry Thresholds"));
  vbox->addWidget(tabs);
  return card;
}

void UiShowcaseDialog::reloadStyle() {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QFont uiF = core::managers::ThemeManager::uiFont();
  const qreal basePt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.5;
  const QString uiPtStr = QString::number((std::max)(8.0, basePt), 'f', 1);
  const QString titlePtStr = QString::number((std::max)(10.0, basePt + 2.0), 'f', 1);
  const QString subPtStr = QString::number((std::max)(8.0, basePt - 1.0), 'f', 1);
  setStyleSheet(
      QStringLiteral(
          "QDialog#UiShowcaseDialog, QWidget#showcaseBody { background: %1; color: %2; }"
          "QWidget#showcaseHeaderBar { background: %3; border-bottom: 1px solid %4; }"
          "QLabel#showcaseTitleLabel { color: %2; font-size: %11pt; font-weight: 700; }"
          "QLabel#showcaseSubtitleLabel { color: %5; font-size: %12pt; }"
          "QDialog#UiShowcaseDialog QGroupBox { background: %6; border: 1px solid %4; border-radius: 4px; margin-top: 8px; padding-top: 8px; "
          "  color: %2; font-size: %13pt; font-weight: 600; }"
          "QDialog#UiShowcaseDialog QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; padding: 0px 6px; color: %7; }"
          "QPushButton#showcasePrimaryBtn { background-color: %7; color: %8; border: 1px solid %7; font-weight: 700; }"
          "QPushButton#showcasePrimaryBtn:focus { border: 1.5px solid %2; outline: none; }"
          "QPushButton#showcasePrimaryBtn:disabled { background-color: %14; color: %15; border: 1px solid %4; }"
          "QDialog#UiShowcaseDialog QToolButton { background-color: %6; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 10px; font-size: %13pt; font-weight: 600; }"
          "QDialog#UiShowcaseDialog QToolButton:hover { background-color: %16; border-color: %7; }"
          "QDialog#UiShowcaseDialog QToolButton:pressed { background-color: %4; border-color: %7; }"
          "QDialog#UiShowcaseDialog QToolButton:focus { border: 1.5px solid %7; outline: none; }"
          "QDialog#UiShowcaseDialog QToolButton:checked { background-color: %9; color: %10; border: 1px solid %10; font-weight: 700; }"
          "QDialog#UiShowcaseDialog QToolButton:disabled { background-color: %14; color: %15; border: 1px solid %4; }"
          "QWidget#showcaseFooterWrap { background-color: %3; border-top: 1px solid %4; }")
          .arg(pal.canvasHex, pal.textHex, pal.headerHex, pal.borderHex,
               pal.mutedTextHex, pal.surfaceHex, pal.accentHex, pal.accentTextHex, pal.successBgHex)
          .arg(pal.successHex, titlePtStr, subPtStr, uiPtStr, pal.disabledBgHex, pal.disabledTextHex, pal.hoverHex));

  const int ctrlMinH = (std::max)(24, fontMetrics().height() + 8);
  for (QPushButton *btn : findChildren<QPushButton *>()) {
    btn->setMinimumHeight(ctrlMinH);
    btn->setMinimumWidth((std::max)(84, btn->sizeHint().width() + 16));
  }
  for (QToolButton *tb : findChildren<QToolButton *>()) {
    tb->setMinimumHeight(ctrlMinH);
    tb->setMinimumWidth((std::max)(96, tb->sizeHint().width() + 16));
  }
  if (m_themeCombo) {
    m_themeCombo->setMinimumHeight(ctrlMinH);
    m_themeCombo->setMinimumWidth((std::max)(210, m_themeCombo->sizeHint().width() + 20));
  }
}

}  // namespace gridlock::ui
