/**
 * @file ThemePalettes.hpp
 * @brief Curated workstation theme catalog, palette swatch lookup, and QSS overlay builders.
 */

#pragma once

#include "ThemeManager.hpp"

#include <QString>
#include <QStringList>

namespace gridlock::core::managers::detail {

/** @brief Returns the high-contrast Light Mode workstation QSS overlay. */
QString getHighContrastLightQssOverlay();

/** @brief Returns the high-density dark-slate or light workstation QSS overlay. */
QString getHighDensityQssOverlay(bool isDark = true);

/** @brief Synchronizes QApplication's QPalette roles with the active ThemePalette tokens. */
void applyApplicationPalette(const ThemeManager::ThemePalette& tp);

/** @brief Interpolates UI/code font stacks, UI font size, and curated theme palette tokens into QSS. */
QString buildDynamicWorkstationQss(const QString& baseQss, bool isDark, int uiFontSize,
                                   const QString& uiFontStack, const QString& codeFontStack,
                                   const QString& themeId);

}  // namespace gridlock::core::managers::detail
