/**
 * @file ProjectWizardIcons.hpp
 * @brief Crisp theme-aware 16x16 template icons and category classification for ProjectWizard.
 */

#pragma once

#include <QIcon>
#include <QString>

#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/project/ProjectScaffolder.hpp"

namespace gridlock::ui::dialogs {

/// @brief Returns the human-readable category group title for a built-in `ProjectTemplateId`.
[[nodiscard]] QString projectWizardCategoryForTemplate(core::ProjectTemplateId id);

/// @brief Returns a clean single-line template icon (crisp rounded monogram badge, zero emoji duplication).
[[nodiscard]] QIcon makeProjectWizardTemplateIcon(core::ProjectTemplateId id,
                                                  const core::managers::ThemeManager::ThemePalette& pal);

/// @brief Returns a crisp 18x18 rounded monogram icon with custom two-letter tag and background color.
[[nodiscard]] QIcon makeProjectWizardBadgeIcon(const QString& tag,
                                               const QColor& bg,
                                               const core::managers::ThemeManager::ThemePalette& pal);

}  // namespace gridlock::ui::dialogs
