/**
 * @file ThemePalettes.hpp
 * @brief Curated workstation theme catalog, palette swatch lookup, and QSS overlay builders.
 */

#pragma once

#include "ThemeManager.hpp"

#include <QString>
#include <QStringList>

namespace gridlock::core::managers::detail {

// Returns the high-contrast Light Mode workstation QSS overlay.
QString highContrastLightQssOverlay();

// Returns the high-density workstation QSS overlay for dark (`isDark == true`) or light polarity.
QString highDensityQssOverlay(bool isDark = true);

// Synchronizes `QApplication::palette()` roles (`Window`, `Base`, `Text`, `Highlight`,
// `HighlightedText`, disabled roles) with `tp` so native widgets match QSS polarity.
void applyApplicationPalette(const ThemeManager::ThemePalette& tp);

// Compiles the final workstation stylesheet by substituting `ThemePalette` tokens,
// `uiFontStack`, `codeFontStack`, and font-metric-derived control heights into `baseQss`.
QString buildDynamicWorkstationQss(const QString& baseQss, bool isDark, int uiFontSize,
                                   const QString& uiFontStack, const QString& codeFontStack,
                                   const QString& themeId);

}  // namespace gridlock::core::managers::detail
