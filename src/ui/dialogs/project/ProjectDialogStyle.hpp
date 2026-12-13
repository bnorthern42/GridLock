/**
 * @file ProjectDialogStyle.hpp
 * @brief Shared theme-aware modal dialog stylesheet for project dialogs.
 */

#pragma once

#include <algorithm>

#include <QFontMetrics>
#include <QString>

#include "core/managers/ThemeManager.hpp"

namespace gridlock::ui {

/**
 * @brief Returns the shared workstation stylesheet for modal project dialogs routed through ThemeManager.
 */
inline QString workstationDialogStyleSheet() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString ctrlMinH = QString::number((std::max)(24, QFontMetrics(uiF).height() + 8));
    return QStringLiteral(
        "QDialog { background: %1; color: %2; font-family: %10; font-size: %11pt; }"
        "QScrollArea { background: transparent; border: none; }"
        "QGroupBox { background: %3; border: 1px solid %4; border-radius: 3px; "
        "margin-top: 8px; padding: 10px 8px 8px 8px; color: %2; font-family: %10; font-size: %11pt; font-weight: 600; }"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; "
        "padding: 0px 6px; color: %5; }"
        "QLabel, QCheckBox { color: %2; font-family: %10; font-size: %11pt; }"
        "QLineEdit, QComboBox, QSpinBox { background: %6; color: %2; border: 1px solid %4; "
        "border-radius: 2px; padding: 1px 6px; min-height: %12px; "
        "font-family: %10; font-size: %11pt; }"
        "QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border: 1.5px solid %9; }"
        "QPushButton { background: %7; color: %2; border: 1px solid %4; "
        "border-radius: 2px; padding: 2px 10px; min-height: %12px; "
        "font-family: %10; font-size: %11pt; text-transform: none; }"
        "QPushButton:hover { background: %8; color: %2; border: 1px solid %9; }"
        "QPushButton:focus { border: 1.5px solid %9; }"
        "QPushButton:disabled { background: %13; color: %14; border: 1px solid %4; }")
        .arg(pal.canvasHex, pal.textHex, pal.headerHex, pal.borderHex, pal.infoHex,
             pal.inputHex, pal.surfaceHex, pal.hoverHex, pal.accentHex, uiStack,
             uiPt, ctrlMinH, pal.disabledBgHex, pal.disabledTextHex);
}

}  // namespace gridlock::ui
