/**
 * @file KeyBindingPreferencesBehaviorTab.cpp
 * @brief Behavior & Defaults tab (all 15 Which-Key preferences + invalid-key and ambiguous-prefix
 *        policies) and theme styling for KeyBindingPreferencesPage.
 */

#include "KeyBindingPreferencesPage.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTreeView>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

using core::keybindings::AmbiguousPrefixPolicy;
using core::keybindings::InvalidKeyPolicy;

}  // namespace

void KeyBindingPreferencesPage::buildBehaviorTab(QWidget* tab) {
  auto* lay = new QVBoxLayout(tab);
  lay->setContentsMargins(10, 10, 10, 10);
  lay->setSpacing(10);

  auto makeCheck = [&](const QString& text, const QString& objName, const QString& tip, QWidget* parent) {
    auto* chk = new QCheckBox(text, parent);
    chk->setObjectName(objName);
    chk->setAccessibleName(text);
    chk->setToolTip(tip);
    return chk;
  };

  // Group 1: Timing & Activation
  auto* timingGroup = new QGroupBox(tr("Timing && Activation"), tab);
  timingGroup->setObjectName(QStringLiteral("whichKeyTimingGroup"));
  auto* timingForm = new QFormLayout(timingGroup);
  timingForm->setContentsMargins(12, 10, 12, 10);
  timingForm->setSpacing(8);
  timingForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

  m_enableWhichKeyCheck = makeCheck(
      tr("Enable Which-Key popup and sequence dispatcher"),
      QStringLiteral("whichKeyEnableCheck"),
      tr("Show live follow-up key hints after pressing a leader or prefix key"),
      timingGroup);
  timingForm->addRow(QString(), m_enableWhichKeyCheck);

  const QFontMetrics fm(core::ThemeManager::uiFont());
  const int spinMaxW = (std::max)(150, fm.horizontalAdvance(QStringLiteral("60000 ms")) + 64);

  m_popupDelaySpin = new QSpinBox(timingGroup);
  m_popupDelaySpin->setObjectName(QStringLiteral("whichKeyPopupDelaySpin"));
  m_popupDelaySpin->setAccessibleName(tr("Which-Key popup delay in milliseconds"));
  m_popupDelaySpin->setRange(0, 10000);
  m_popupDelaySpin->setSingleStep(50);
  m_popupDelaySpin->setSuffix(tr(" ms"));
  m_popupDelaySpin->setMaximumWidth(spinMaxW);
  m_popupDelaySpin->setToolTip(
      tr("Delay before revealing the Which-Key popup after pressing a leader key (synced with Keybindings -> Advanced Key Options)."));
  timingForm->addRow(tr("Popup delay:"), m_popupDelaySpin);

  m_sequenceTimeoutSpin = new QSpinBox(timingGroup);
  m_sequenceTimeoutSpin->setObjectName(QStringLiteral("whichKeySequenceTimeoutSpin"));
  m_sequenceTimeoutSpin->setAccessibleName(tr("Key sequence timeout in milliseconds"));
  m_sequenceTimeoutSpin->setRange(100, 60000);
  m_sequenceTimeoutSpin->setSingleStep(100);
  m_sequenceTimeoutSpin->setSuffix(tr(" ms"));
  m_sequenceTimeoutSpin->setMaximumWidth(spinMaxW);
  m_sequenceTimeoutSpin->setToolTip(tr("Time before an unfinished multi-key sequence cancels automatically."));
  timingForm->addRow(tr("Sequence timeout:"), m_sequenceTimeoutSpin);

  m_allowInfiniteTimeoutCheck = makeCheck(
      tr("Allow infinite timeout (keep sequence active until completed or Esc)"),
      QStringLiteral("whichKeyInfiniteTimeoutCheck"),
      tr("Disable automatic sequence timeout so the popup stays open until a key or Esc is pressed"),
      timingGroup);
  timingForm->addRow(QString(), m_allowInfiniteTimeoutCheck);
  lay->addWidget(timingGroup);

  // Group 2: Popup Display (2-column grid for compact 1280x720 fit)
  auto* displayGroup = new QGroupBox(tr("Popup Display"), tab);
  displayGroup->setObjectName(QStringLiteral("whichKeyDisplayGroup"));
  auto* displayGrid = new QGridLayout(displayGroup);
  displayGrid->setContentsMargins(12, 10, 12, 10);
  displayGrid->setHorizontalSpacing(18);
  displayGrid->setVerticalSpacing(6);

  m_showCategoryIndicatorsCheck = makeCheck(
      tr("Show category indicators (+ prefix)"),
      QStringLiteral("whichKeyShowCategoryIndicatorsCheck"),
      tr("Display folder indicator and '+' prefix on nested categories"),
      displayGroup);
  m_showActionDescriptionsCheck = makeCheck(
      tr("Show action descriptions"),
      QStringLiteral("whichKeyShowActionDescriptionsCheck"),
      tr("Show one-line action descriptions beside action labels inside the popup"),
      displayGroup);
  m_showCurrentSequenceCheck = makeCheck(
      tr("Show current key sequence"),
      QStringLiteral("whichKeyShowCurrentSequenceCheck"),
      tr("Show the active pressed keycap sequence badge in the popup header"),
      displayGroup);
  m_showBreadcrumbsCheck = makeCheck(
      tr("Show breadcrumbs"),
      QStringLiteral("whichKeyShowBreadcrumbsCheck"),
      tr("Show the semantic category breadcrumb trail (e.g. Main Leader -> Debugging)"),
      displayGroup);
  m_sortAlphabeticallyCheck = makeCheck(
      tr("Sort items alphabetically"),
      QStringLiteral("whichKeySortAlphabeticallyCheck"),
      tr("Sort follow-up keys alphabetically inside the Which-Key popup"),
      displayGroup);

  displayGrid->addWidget(m_showCategoryIndicatorsCheck, 0, 0);
  displayGrid->addWidget(m_showActionDescriptionsCheck, 0, 1);
  displayGrid->addWidget(m_showCurrentSequenceCheck, 1, 0);
  displayGrid->addWidget(m_showBreadcrumbsCheck, 1, 1);
  displayGrid->addWidget(m_sortAlphabeticallyCheck, 2, 0);
  lay->addWidget(displayGroup);

  // Group 3: Input, Leaders & Conflict Handling
  auto* inputGroup = new QGroupBox(tr("Input, Leaders && Conflict Handling"), tab);
  inputGroup->setObjectName(QStringLiteral("whichKeyInputGroup"));
  auto* inputLay = new QVBoxLayout(inputGroup);
  inputLay->setContentsMargins(12, 10, 12, 10);
  inputLay->setSpacing(8);

  auto* flagsGrid = new QGridLayout();
  flagsGrid->setHorizontalSpacing(18);
  flagsGrid->setVerticalSpacing(6);

  m_caseSensitiveCheck = makeCheck(
      tr("Case-sensitive keybindings (g vs Shift+G)"),
      QStringLiteral("whichKeyCaseSensitiveCheck"),
      tr("Distinguish lowercase and uppercase letter strokes in sequences"),
      inputGroup);
  m_allowModifierOnlyLeadersCheck = makeCheck(
      tr("Allow modifier-only leaders (e.g. Ctrl+Alt)"),
      QStringLiteral("whichKeyAllowModifierOnlyLeadersCheck"),
      tr("Activate modifier-only leaders on clean release when no other key was pressed"),
      inputGroup);
  m_allowMultipleLeadersCheck = makeCheck(
      tr("Allow multiple leader keys"),
      QStringLiteral("whichKeyAllowMultipleLeadersCheck"),
      tr("Allow more than one top-level leader entry in the hierarchy"),
      inputGroup);
  m_cancelOnFocusLossCheck = makeCheck(
      tr("Cancel active sequence on focus loss"),
      QStringLiteral("whichKeyCancelOnFocusLossCheck"),
      tr("Automatically dismiss the popup and cancel pending sequences when the window loses focus"),
      inputGroup);
  m_conflictDetectionCheck = makeCheck(
      tr("Enable keyboard conflict detection"),
      QStringLiteral("whichKeyConflictDetectionCheck"),
      tr("Check new and moved bindings against existing Which-Key and shortcut assignments"),
      inputGroup);
  m_allowContextSpecificCheck = makeCheck(
      tr("Allow context-specific bindings (Global vs Editor Emacs)"),
      QStringLiteral("whichKeyAllowContextSpecificCheck"),
      tr("Allow the same key sequence in non-overlapping contexts such as Editor Emacs vs Debugger"),
      inputGroup);

  flagsGrid->addWidget(m_caseSensitiveCheck, 0, 0);
  flagsGrid->addWidget(m_allowModifierOnlyLeadersCheck, 0, 1);
  flagsGrid->addWidget(m_allowMultipleLeadersCheck, 1, 0);
  flagsGrid->addWidget(m_cancelOnFocusLossCheck, 1, 1);
  flagsGrid->addWidget(m_conflictDetectionCheck, 2, 0);
  flagsGrid->addWidget(m_allowContextSpecificCheck, 2, 1);
  inputLay->addLayout(flagsGrid);

  auto* polForm = new QFormLayout();
  polForm->setSpacing(8);
  polForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

  m_invalidKeyPolicyCombo = new QComboBox(inputGroup);
  m_invalidKeyPolicyCombo->setObjectName(QStringLiteral("whichKeyInvalidKeyPolicyCombo"));
  m_invalidKeyPolicyCombo->setAccessibleName(tr("Invalid key policy"));
  m_invalidKeyPolicyCombo->addItem(tr("Cancel sequence"), static_cast<int>(InvalidKeyPolicy::Cancel));
  m_invalidKeyPolicyCombo->addItem(tr("Ignore key"), static_cast<int>(InvalidKeyPolicy::Ignore));
  polForm->addRow(tr("Invalid key policy:"), m_invalidKeyPolicyCombo);

  m_ambiguousPrefixPolicyCombo = new QComboBox(inputGroup);
  m_ambiguousPrefixPolicyCombo->setObjectName(QStringLiteral("whichKeyAmbiguousPrefixPolicyCombo"));
  m_ambiguousPrefixPolicyCombo->setAccessibleName(tr("Default ambiguous prefix policy"));
  m_ambiguousPrefixPolicyCombo->addItem(
      tr("Convert existing action into category & reassign"),
      static_cast<int>(AmbiguousPrefixPolicy::ConvertToCategoryAndReassign));
  m_ambiguousPrefixPolicyCombo->addItem(
      tr("Execute existing action on timeout"),
      static_cast<int>(AmbiguousPrefixPolicy::ExecuteOnTimeout));
  m_ambiguousPrefixPolicyCombo->addItem(
      tr("Execute existing action with Enter"),
      static_cast<int>(AmbiguousPrefixPolicy::ExecuteOnEnter));
  m_ambiguousPrefixPolicyCombo->addItem(
      tr("Replace existing binding"),
      static_cast<int>(AmbiguousPrefixPolicy::ReplaceExisting));
  m_ambiguousPrefixPolicyCombo->addItem(
      tr("Cancel registration"),
      static_cast<int>(AmbiguousPrefixPolicy::CancelRegistration));
  polForm->addRow(tr("Ambiguous prefix policy:"), m_ambiguousPrefixPolicyCombo);

  inputLay->addLayout(polForm);
  lay->addWidget(inputGroup);
  lay->addStretch(1);

  // Wire all 15 preferences + 2 policies to m_stagedPrefs
  auto wireBool = [&](QCheckBox* chk, bool& field, bool refreshTree = false) {
    connect(chk, &QCheckBox::toggled, this, [this, &field, refreshTree](bool on) {
      field = on;
      m_dirty = true;
      if (refreshTree && m_treeModel) m_treeModel->resetFromTrie();
    });
  };
  wireBool(m_enableWhichKeyCheck, m_stagedPrefs.enableWhichKey);
  wireBool(m_showCategoryIndicatorsCheck, m_stagedPrefs.showCategoryIndicators);
  wireBool(m_showActionDescriptionsCheck, m_stagedPrefs.showActionDescriptions);
  wireBool(m_showCurrentSequenceCheck, m_stagedPrefs.showCurrentKeySequence);
  wireBool(m_showBreadcrumbsCheck, m_stagedPrefs.showBreadcrumbs);
  wireBool(m_sortAlphabeticallyCheck, m_stagedPrefs.sortAlphabetically);
  wireBool(m_caseSensitiveCheck, m_stagedPrefs.caseSensitiveKeybindings, true);
  wireBool(m_allowModifierOnlyLeadersCheck, m_stagedPrefs.allowModifierOnlyLeaders);
  wireBool(m_allowMultipleLeadersCheck, m_stagedPrefs.allowMultipleLeaders);
  wireBool(m_cancelOnFocusLossCheck, m_stagedPrefs.cancelOnFocusLoss);
  wireBool(m_conflictDetectionCheck, m_stagedPrefs.conflictDetection);
  wireBool(m_allowContextSpecificCheck, m_stagedPrefs.allowContextSpecificBindings);

  connect(m_popupDelaySpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
    m_stagedPrefs.popupDelayMs = val;
    m_dirty = true;
    emit popupDelayChanged(val);
  });
  connect(m_sequenceTimeoutSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
    m_stagedPrefs.sequenceTimeoutMs = val;
    m_dirty = true;
  });
  connect(m_allowInfiniteTimeoutCheck, &QCheckBox::toggled, this, [this](bool on) {
    m_stagedPrefs.allowInfiniteTimeout = on;
    m_dirty = true;
    if (m_sequenceTimeoutSpin) m_sequenceTimeoutSpin->setEnabled(!on);
  });
  connect(m_invalidKeyPolicyCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    m_stagedPrefs.invalidKeyPolicy =
        static_cast<InvalidKeyPolicy>(m_invalidKeyPolicyCombo->currentData().toInt());
    m_dirty = true;
  });
  connect(m_ambiguousPrefixPolicyCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    m_stagedPrefs.ambiguousPrefixPolicy =
        static_cast<AmbiguousPrefixPolicy>(m_ambiguousPrefixPolicyCombo->currentData().toInt());
    m_dirty = true;
  });
}

void KeyBindingPreferencesPage::syncBehaviorControlsFromStagedPrefs() {
  auto setCheck = [](QCheckBox* c, bool v) {
    if (!c) return;
    const QSignalBlocker b(c);
    c->setChecked(v);
  };
  setCheck(m_enableWhichKeyCheck, m_stagedPrefs.enableWhichKey);
  setCheck(m_allowInfiniteTimeoutCheck, m_stagedPrefs.allowInfiniteTimeout);
  setCheck(m_showCategoryIndicatorsCheck, m_stagedPrefs.showCategoryIndicators);
  setCheck(m_showActionDescriptionsCheck, m_stagedPrefs.showActionDescriptions);
  setCheck(m_showCurrentSequenceCheck, m_stagedPrefs.showCurrentKeySequence);
  setCheck(m_showBreadcrumbsCheck, m_stagedPrefs.showBreadcrumbs);
  setCheck(m_sortAlphabeticallyCheck, m_stagedPrefs.sortAlphabetically);
  setCheck(m_caseSensitiveCheck, m_stagedPrefs.caseSensitiveKeybindings);
  setCheck(m_allowModifierOnlyLeadersCheck, m_stagedPrefs.allowModifierOnlyLeaders);
  setCheck(m_allowMultipleLeadersCheck, m_stagedPrefs.allowMultipleLeaders);
  setCheck(m_cancelOnFocusLossCheck, m_stagedPrefs.cancelOnFocusLoss);
  setCheck(m_conflictDetectionCheck, m_stagedPrefs.conflictDetection);
  setCheck(m_allowContextSpecificCheck, m_stagedPrefs.allowContextSpecificBindings);

  if (m_popupDelaySpin) {
    const QSignalBlocker b(m_popupDelaySpin);
    m_popupDelaySpin->setValue(m_stagedPrefs.popupDelayMs);
  }
  if (m_sequenceTimeoutSpin) {
    const QSignalBlocker b(m_sequenceTimeoutSpin);
    m_sequenceTimeoutSpin->setValue(m_stagedPrefs.sequenceTimeoutMs);
    m_sequenceTimeoutSpin->setEnabled(!m_stagedPrefs.allowInfiniteTimeout);
  }
  if (m_invalidKeyPolicyCombo) {
    const QSignalBlocker b(m_invalidKeyPolicyCombo);
    const int idx = m_invalidKeyPolicyCombo->findData(static_cast<int>(m_stagedPrefs.invalidKeyPolicy));
    if (idx >= 0) m_invalidKeyPolicyCombo->setCurrentIndex(idx);
  }
  if (m_ambiguousPrefixPolicyCombo) {
    const QSignalBlocker b(m_ambiguousPrefixPolicyCombo);
    const int idx =
        m_ambiguousPrefixPolicyCombo->findData(static_cast<int>(m_stagedPrefs.ambiguousPrefixPolicy));
    if (idx >= 0) m_ambiguousPrefixPolicyCombo->setCurrentIndex(idx);
  }
}

void KeyBindingPreferencesPage::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QColor accentCol(pal.accentHex);
  const QString selRowBg = QStringLiteral("rgba(%1, %2, %3, 0.22)")
                               .arg(accentCol.red())
                               .arg(accentCol.green())
                               .arg(accentCol.blue());
  if (m_treeView) {
    m_treeView->setStyleSheet(QStringLiteral(
        "QTreeView#whichKeyHierarchyTree { background-color: %1; alternate-background-color: %2; "
        "  color: %3; border: 1px solid %4; border-radius: 4px; }"
        "QTreeView#whichKeyHierarchyTree:focus { border: 1.5px solid %5; }"
        "QTreeView#whichKeyHierarchyTree::item { padding: 3px 6px; }"
        "QTreeView#whichKeyHierarchyTree::item:selected { background-color: %6; color: %3; }")
                                  .arg(pal.canvasHex, pal.headerHex, pal.textHex, pal.borderHex,
                                       pal.accentHex, selRowBg));
  }
  if (m_tabs) {
    m_tabs->setStyleSheet(QStringLiteral(
        "QTabWidget#whichKeyPrefsTabs::pane { border: 1px solid %1; border-radius: 4px; background-color: %2; }"
        "QTabWidget#whichKeyPrefsTabs QTabBar::tab { background-color: %3; color: %4; border: 1px solid %1; "
        "  border-bottom: none; padding: 6px 14px; margin-right: 2px; border-top-left-radius: 4px; border-top-right-radius: 4px; }"
        "QTabWidget#whichKeyPrefsTabs QTabBar::tab:selected { background-color: %2; color: %5; font-weight: 600; border-bottom: 2px solid %6; }"
        "QTabWidget#whichKeyPrefsTabs QTabBar::tab:focus { border: 1.5px solid %6; }"
        "QTabWidget#whichKeyPrefsTabs QGroupBox { background-color: %3; border: 1px solid %1; border-radius: 4px; "
        "  margin-top: 10px; padding-top: 12px; color: %5; font-weight: 600; }"
        "QTabWidget#whichKeyPrefsTabs QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; "
        "  left: 10px; padding: 0 6px; color: %5; font-weight: 600; }")
                              .arg(pal.borderHex, pal.canvasHex, pal.headerHex, pal.mutedTextHex,
                                   pal.textHex, pal.accentHex));
  }
}

}  // namespace gridlock::ui
