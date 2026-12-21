/**
 * @file PreferencesRefactorPage.hpp
 * @brief PreferencesDialog Refactor page and persisted RefactorPreferences model.
 */

#pragma once

#include "../../../core/managers/ConfigManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QString>
#include <QWidget>

namespace gridlock::ui {

/** @brief Persisted user defaults for GridLock's refactoring and code generation workflows. */
struct RefactorPreferences {
  bool alwaysShowPreview = false;
  bool explicitSingleArgConstructor = true;
  QString defaultSpecialMembersMode = QStringLiteral("default");  ///< "default", "delete", or "stub"
  bool preferCpp20Spaceship = true;
  QString extractDefaultPlacement = QStringLiteral("auto");  ///< "auto", "free_function", "inline_method", or "out_of_line_method"

  [[nodiscard]] static RefactorPreferences load();
  static void save(const RefactorPreferences& prefs);
};

/**
 * @class PreferencesRefactorPage
 * @brief Settings page configuring Refactor Preview behavior, code-generation defaults,
 *        and synchronized completion documentation preview mode.
 */
class PreferencesRefactorPage final : public QWidget {
  Q_OBJECT

 public:
  explicit PreferencesRefactorPage(QWidget* parent = nullptr);

  [[nodiscard]] bool alwaysShowPreview() const;
  [[nodiscard]] bool explicitSingleArgConstructor() const;
  [[nodiscard]] QString defaultSpecialMembersMode() const;
  [[nodiscard]] bool preferCpp20Spaceship() const;
  [[nodiscard]] QString extractDefaultPlacement() const;
  [[nodiscard]] core::ConfigManager::CompletionPreviewMode completionPreviewMode() const;

  void loadFromSettings();
  void applySettings();
  void reloadStyle();

 private:
  QCheckBox* m_alwaysPreviewCheck = nullptr;
  QCheckBox* m_explicitSingleArgCtorCheck = nullptr;
  QComboBox* m_specialMembersModeCombo = nullptr;
  QCheckBox* m_preferCpp20SpaceshipCheck = nullptr;
  QComboBox* m_extractPlacementCombo = nullptr;
  QComboBox* m_completionPreviewModeCombo = nullptr;
};

}  // namespace gridlock::ui
