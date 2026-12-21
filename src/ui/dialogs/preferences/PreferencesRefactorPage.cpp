/**
 * @file PreferencesRefactorPage.cpp
 * @brief Implementation of persisted RefactorPreferences and PreferencesRefactorPage controls.
 */

#include "PreferencesRefactorPage.hpp"
#include "PreferencesFormHelpers.hpp"

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QFormLayout>
#include <QSettings>
#include <QSignalBlocker>

namespace gridlock::ui {

using namespace prefs_detail;

namespace {

constexpr const char* kKeyAlwaysPreview = "refactor/always_show_preview";
constexpr const char* kKeyExplicitSingleArgCtor = "refactor/constructor_explicit_single_arg";
constexpr const char* kKeySpecialMembersMode = "refactor/special_members_default_mode";
constexpr const char* kKeyPreferCpp20Spaceship = "refactor/prefer_cpp20_spaceship";
constexpr const char* kKeyExtractPlacement = "refactor/extract_default_placement";

QString normalizeSpecialMode(const QString& raw) {
  const QString lower = raw.trimmed().toLower();
  if (lower == QLatin1String("delete") || lower == QLatin1String("stub")) return lower;
  return QStringLiteral("default");
}

QString normalizeExtractPlacement(const QString& raw) {
  const QString lower = raw.trimmed().toLower();
  if (lower == QLatin1String("free_function") || lower == QLatin1String("inline_method") ||
      lower == QLatin1String("out_of_line_method")) {
    return lower;
  }
  return QStringLiteral("auto");
}

}  // namespace

RefactorPreferences RefactorPreferences::load() {
  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  RefactorPreferences p;
  p.alwaysShowPreview = s.value(QString::fromLatin1(kKeyAlwaysPreview), false).toBool();
  p.explicitSingleArgConstructor =
      s.value(QString::fromLatin1(kKeyExplicitSingleArgCtor), true).toBool();
  p.defaultSpecialMembersMode =
      normalizeSpecialMode(s.value(QString::fromLatin1(kKeySpecialMembersMode),
                                   QStringLiteral("default"))
                               .toString());
  p.preferCpp20Spaceship = s.value(QString::fromLatin1(kKeyPreferCpp20Spaceship), true).toBool();
  p.extractDefaultPlacement =
      normalizeExtractPlacement(s.value(QString::fromLatin1(kKeyExtractPlacement),
                                        QStringLiteral("auto"))
                                    .toString());
  return p;
}

void RefactorPreferences::save(const RefactorPreferences& prefs) {
  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QString::fromLatin1(kKeyAlwaysPreview), prefs.alwaysShowPreview);
  s.setValue(QString::fromLatin1(kKeyExplicitSingleArgCtor), prefs.explicitSingleArgConstructor);
  s.setValue(QString::fromLatin1(kKeySpecialMembersMode),
             normalizeSpecialMode(prefs.defaultSpecialMembersMode));
  s.setValue(QString::fromLatin1(kKeyPreferCpp20Spaceship), prefs.preferCpp20Spaceship);
  s.setValue(QString::fromLatin1(kKeyExtractPlacement),
             normalizeExtractPlacement(prefs.extractDefaultPlacement));
  s.sync();
}

PreferencesRefactorPage::PreferencesRefactorPage(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("PreferencesRefactorPage"));
  auto* form = createStandardPageForm(this, tr("<b>Refactor &amp; Code Generation</b>"));

  m_alwaysPreviewCheck =
      new QCheckBox(tr("Always show Refactor Preview dialog before applying edits"), this);
  m_alwaysPreviewCheck->setObjectName(QStringLiteral("refactorAlwaysPreviewCheck"));
  m_alwaysPreviewCheck->setAccessibleName(
      tr("Always show Refactor Preview dialog before applying edits"));
  m_alwaysPreviewCheck->setToolTip(
      tr("Require diff confirmation in Refactor Preview even for single-file refactorings."));
  form->addRow(QString(), m_alwaysPreviewCheck);

  m_explicitSingleArgCtorCheck =
      new QCheckBox(tr("Mark single-argument generated constructors explicit by default"), this);
  m_explicitSingleArgCtorCheck->setObjectName(QStringLiteral("refactorExplicitCtorCheck"));
  m_explicitSingleArgCtorCheck->setAccessibleName(
      tr("Mark single-argument generated constructors explicit by default"));
  m_explicitSingleArgCtorCheck->setToolTip(
      tr("Pre-checks the explicit specifier option in Generate Constructor when a class has one field."));
  form->addRow(QString(), m_explicitSingleArgCtorCheck);

  m_specialMembersModeCombo = new QComboBox(this);
  m_specialMembersModeCombo->setObjectName(QStringLiteral("refactorSpecialMembersModeCombo"));
  m_specialMembersModeCombo->setAccessibleName(tr("Rule of 5 default generation mode"));
  m_specialMembersModeCombo->addItem(tr("Default (= default;)"), QStringLiteral("default"));
  m_specialMembersModeCombo->addItem(tr("Delete (= delete;)"), QStringLiteral("delete"));
  m_specialMembersModeCombo->addItem(tr("Member-wise Stub"), QStringLiteral("stub"));
  m_specialMembersModeCombo->setToolTip(
      tr("Default implementation style pre-selected in Generate Special Members (Rule of 5)."));
  form->addRow(tr("Rule of 5 Default Mode:"), m_specialMembersModeCombo);

  m_preferCpp20SpaceshipCheck = new QCheckBox(
      tr("Prefer C++20 defaulted operator<=> when language standard is C++20 or newer"), this);
  m_preferCpp20SpaceshipCheck->setObjectName(QStringLiteral("refactorPreferSpaceshipCheck"));
  m_preferCpp20SpaceshipCheck->setAccessibleName(
      tr("Prefer C++20 defaulted spaceship comparison operator"));
  m_preferCpp20SpaceshipCheck->setToolTip(
      tr("Pre-selects defaulted operator<=> instead of operator==/operator!= in C++20 and C++23 files."));
  form->addRow(QString(), m_preferCpp20SpaceshipCheck);

  m_extractPlacementCombo = new QComboBox(this);
  m_extractPlacementCombo->setObjectName(QStringLiteral("refactorExtractPlacementCombo"));
  m_extractPlacementCombo->setAccessibleName(tr("Extract Function default placement"));
  m_extractPlacementCombo->addItem(tr("Auto (match enclosing scope)"), QStringLiteral("auto"));
  m_extractPlacementCombo->addItem(tr("Free Function"), QStringLiteral("free_function"));
  m_extractPlacementCombo->addItem(tr("Inline Class Method"), QStringLiteral("inline_method"));
  m_extractPlacementCombo->addItem(tr("Out-of-Line Class Method"),
                                   QStringLiteral("out_of_line_method"));
  m_extractPlacementCombo->setToolTip(
      tr("Default target placement pre-selected when opening the Extract Function / Method dialog."));
  form->addRow(tr("Extract Default Placement:"), m_extractPlacementCombo);

  m_completionPreviewModeCombo = new QComboBox(this);
  m_completionPreviewModeCombo->setObjectName(QStringLiteral("refactorCompletionPreviewModeCombo"));
  m_completionPreviewModeCombo->setAccessibleName(
      tr("LSP completion documentation preview display mode"));
  m_completionPreviewModeCombo->addItem(tr("Always shown"), QStringLiteral("always"));
  m_completionPreviewModeCombo->addItem(tr("Only on hover"), QStringLiteral("hover_only"));
  m_completionPreviewModeCombo->setToolTip(
      tr("Synchronized with Editing preferences: show LSP completion documentation automatically or only on hover."));
  form->addRow(tr("Completion Doc Preview:"), m_completionPreviewModeCombo);

  addFormNote(
      this, form,
      tr("All generated edits apply atomically through WorkspaceEditTransaction so every refactoring "
         "or multi-file header/source move reverts with a single Undo (Ctrl+Z)."));

  core::ConfigManager::instance().registerCompletionPreviewModeListener(
      this, [this](core::ConfigManager::CompletionPreviewMode mode) {
        if (!m_completionPreviewModeCombo) return;
        const QSignalBlocker blocker(m_completionPreviewModeCombo);
        const QString key = (mode == core::ConfigManager::CompletionPreviewMode::HoverOnly)
                                ? QStringLiteral("hover_only")
                                : QStringLiteral("always");
        const int idx = m_completionPreviewModeCombo->findData(key);
        if (idx >= 0) m_completionPreviewModeCombo->setCurrentIndex(idx);
      });

  loadFromSettings();
  reloadStyle();
}

bool PreferencesRefactorPage::alwaysShowPreview() const {
  return m_alwaysPreviewCheck && m_alwaysPreviewCheck->isChecked();
}

bool PreferencesRefactorPage::explicitSingleArgConstructor() const {
  return !m_explicitSingleArgCtorCheck || m_explicitSingleArgCtorCheck->isChecked();
}

QString PreferencesRefactorPage::defaultSpecialMembersMode() const {
  return m_specialMembersModeCombo
             ? normalizeSpecialMode(m_specialMembersModeCombo->currentData().toString())
             : QStringLiteral("default");
}

bool PreferencesRefactorPage::preferCpp20Spaceship() const {
  return !m_preferCpp20SpaceshipCheck || m_preferCpp20SpaceshipCheck->isChecked();
}

QString PreferencesRefactorPage::extractDefaultPlacement() const {
  return m_extractPlacementCombo
             ? normalizeExtractPlacement(m_extractPlacementCombo->currentData().toString())
             : QStringLiteral("auto");
}

core::ConfigManager::CompletionPreviewMode PreferencesRefactorPage::completionPreviewMode() const {
  if (m_completionPreviewModeCombo &&
      m_completionPreviewModeCombo->currentData().toString() == QLatin1String("hover_only")) {
    return core::ConfigManager::CompletionPreviewMode::HoverOnly;
  }
  return core::ConfigManager::CompletionPreviewMode::Always;
}

void PreferencesRefactorPage::loadFromSettings() {
  const RefactorPreferences prefs = RefactorPreferences::load();
  if (m_alwaysPreviewCheck) m_alwaysPreviewCheck->setChecked(prefs.alwaysShowPreview);
  if (m_explicitSingleArgCtorCheck) {
    m_explicitSingleArgCtorCheck->setChecked(prefs.explicitSingleArgConstructor);
  }
  if (m_specialMembersModeCombo) {
    const int idx = m_specialMembersModeCombo->findData(prefs.defaultSpecialMembersMode);
    m_specialMembersModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
  }
  if (m_preferCpp20SpaceshipCheck) {
    m_preferCpp20SpaceshipCheck->setChecked(prefs.preferCpp20Spaceship);
  }
  if (m_extractPlacementCombo) {
    const int idx = m_extractPlacementCombo->findData(prefs.extractDefaultPlacement);
    m_extractPlacementCombo->setCurrentIndex(idx >= 0 ? idx : 0);
  }
  if (m_completionPreviewModeCombo) {
    const auto mode = core::ConfigManager::instance().completionPreviewMode();
    const QString key = (mode == core::ConfigManager::CompletionPreviewMode::HoverOnly)
                            ? QStringLiteral("hover_only")
                            : QStringLiteral("always");
    const int idx = m_completionPreviewModeCombo->findData(key);
    m_completionPreviewModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
  }
}

void PreferencesRefactorPage::applySettings() {
  RefactorPreferences prefs;
  prefs.alwaysShowPreview = alwaysShowPreview();
  prefs.explicitSingleArgConstructor = explicitSingleArgConstructor();
  prefs.defaultSpecialMembersMode = defaultSpecialMembersMode();
  prefs.preferCpp20Spaceship = preferCpp20Spaceship();
  prefs.extractDefaultPlacement = extractDefaultPlacement();
  RefactorPreferences::save(prefs);
  core::ConfigManager::instance().setCompletionPreviewMode(completionPreviewMode());
}

void PreferencesRefactorPage::reloadStyle() {
  setFont(core::ThemeManager::uiFont());
}

}  // namespace gridlock::ui
