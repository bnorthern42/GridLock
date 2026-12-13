/**
 * @file ThemePalettes.hpp
 * @brief Curated workstation theme catalog, palette swatch lookup, and QSS overlay builders.
 */

#pragma once

#include "ThemeManager.hpp"

#include <QString>
#include <QStringList>

namespace gridlock::core::managers::detail {

/// @brief Returns the high-contrast Light Mode workstation QSS overlay.
QString highContrastLightQssOverlay();

/// @brief Returns the high-density workstation QSS overlay for dark (`isDark == true`) or light polarity.
/// @param isDark True for dark-mode density rules; false for light-mode rules.
QString highDensityQssOverlay(bool isDark = true);

/// @brief Synchronizes `QApplication::palette()` roles (`Window`, `Base`, `Text`, `Highlight`, `HighlightedText`, disabled roles) with @p tp.
/// @param tp Active @ref ThemeManager::ThemePalette used to align native widget polarity with QSS.
void applyApplicationPalette(const ThemeManager::ThemePalette& tp);

/// @brief Compiles the final workstation stylesheet by substituting @ref ThemeManager::ThemePalette tokens and font metrics.
/// @param baseQss Base stylesheet template loaded from resources.
/// @param isDark True when the active theme has dark polarity.
/// @param uiFontSize Active UI font point size.
/// @param uiFontStack CSS font-family stack for UI chrome.
/// @param codeFontStack CSS font-family stack for monospace code surfaces.
/// @param themeId Canonical theme identifier.
/// @returns Compiled QSS stylesheet string ready for `QApplication::setStyleSheet()`.
QString buildDynamicWorkstationQss(const QString& baseQss, bool isDark, int uiFontSize,
                                   const QString& uiFontStack, const QString& codeFontStack,
                                   const QString& themeId);

}  // namespace gridlock::core::managers::detail
