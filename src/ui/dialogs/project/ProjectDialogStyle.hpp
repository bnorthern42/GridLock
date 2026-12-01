/**
 * @file ProjectDialogStyle.hpp
 * @brief Shared theme-aware modal dialog stylesheet for project dialogs.
 */

#pragma once

#include <QString>

#include "core/managers/ThemeManager.hpp"

namespace gridlock::ui {

/**
 * @brief Returns the shared workstation stylesheet for modal project dialogs routed through ThemeManager.
 */
inline QString workstationDialogStyleSheet() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    return QStringLiteral(
        "QDialog { background: %1; color: %2; }"
        "QGroupBox { background: %3; border: 1px solid %4; border-radius: 3px; "
        "margin-top: 8px; padding: 10px 8px 8px 8px; color: %2; font-weight: 600; }"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; "
        "padding: 0px 6px; color: %5; }"
        "QLabel { color: %2; font-size: 8.5pt; }"
        "QLineEdit, QComboBox { background: %6; color: %2; border: 1px solid %4; "
        "border-radius: 2px; padding: 1px 6px; min-height: 20px; max-height: 24px; "
        "font-family: 'JetBrains Mono', monospace; font-size: 8.5pt; }"
        "QPushButton { background: %7; color: %2; border: 1px solid %4; "
        "border-radius: 2px; padding: 2px 10px; min-height: 22px; max-height: 24px; font-size: 8.5pt; }"
        "QPushButton:hover { background: %8; color: %2; border: 1px solid %9; }")
        .arg(pal.canvasHex, pal.textHex, pal.headerHex, pal.borderHex, pal.infoHex,
             pal.inputHex, pal.surfaceHex, pal.hoverHex, pal.accentHex);
}

}  // namespace gridlock::ui
