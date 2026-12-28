/**
 * @file ProjectDialogStyle.hpp
 * @brief Shared theme-aware modal dialog stylesheet for project dialogs.
 */

#pragma once

#include <algorithm>

#include <QFontMetrics>
#include <QLabel>
#include <QPushButton>
#include <QSizePolicy>
#include <QString>
#include <QStyle>

#include "core/managers/ThemeManager.hpp"

namespace gridlock::ui {

/**
 * @brief Creates a compact hidden-by-default inline validation hint label styled via
 *        dynamic `[inlineValidation="error"|"warning"]` QSS rules.
 */
inline QLabel* createInlineValidationHintLabel(const QString& objectName, QWidget* parent) {
    auto* lbl = new QLabel(parent);
    lbl->setObjectName(objectName);
    lbl->setWordWrap(true);
    lbl->setVisible(false);
    return lbl;
}

/**
 * @brief Updates an inline validation hint label with a non-color text prefix and semantic QSS state.
 */
inline void updateInlineValidationHint(QLabel* label, const QString& message, bool isWarning = false) {
    if (!label) return;
    const QString trimmed = message.trimmed();
    if (trimmed.isEmpty()) {
        label->clear();
        label->setProperty("inlineValidation", QString());
        label->setVisible(false);
    } else {
        label->setText(trimmed);
        label->setProperty("inlineValidation",
                           isWarning ? QStringLiteral("warning") : QStringLiteral("error"));
        label->setVisible(true);
    }
    if (QStyle* st = label->style()) {
        st->unpolish(label);
        st->polish(label);
    }
    label->update();
}

/**
 * @brief Configures a compact button (`+`, `-`, preset digits, `Auto`) with a font-scaled
 *        minimum width and uncapped maximum width so Large OS fonts and translations never clip.
 */
inline void configureFontScaledCompactButton(QPushButton* btn,
                                             int horizontalPadding = 16,
                                             int baseMinWidth = 28) {
    if (!btn) return;
    const QString txt = btn->text();
    const int textW = (std::max)(
        (std::max)(btn->fontMetrics().horizontalAdvance(txt),
                   QFontMetrics(btn->font()).horizontalAdvance(txt)),
        QFontMetrics(gridlock::core::ThemeManager::uiFont()).horizontalAdvance(txt));
    btn->setMinimumWidth((std::max)(baseMinWidth, textW + horizontalPadding));
    btn->setMaximumWidth(QWIDGETSIZE_MAX);
    btn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
}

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
        "QDialog > QScrollArea { background: transparent; border: none; }"
        "QDialog > QGroupBox, QDialog > QScrollArea QGroupBox, QDialog QTabWidget QGroupBox { "
        "background: %3; border: 1px solid %4; border-radius: 3px; "
        "margin-top: 8px; padding: 10px 8px 8px 8px; color: %2; font-family: %10; font-size: %11pt; font-weight: 600; }"
        "QDialog > QGroupBox::title, QDialog > QScrollArea QGroupBox::title, QDialog QTabWidget QGroupBox::title { "
        "subcontrol-origin: margin; subcontrol-position: top left; padding: 0px 6px; color: %5; }"
        "QDialog > QLabel, QDialog > QCheckBox, QDialog > QGroupBox QLabel, QDialog > QGroupBox QCheckBox, "
        "QDialog > QScrollArea QLabel, QDialog > QScrollArea QCheckBox, QDialog QTabWidget QLabel, QDialog QTabWidget QCheckBox { "
        "color: %2; font-family: %10; font-size: %11pt; }"
        "QDialog QCheckBox { border: 1.5px solid transparent; border-radius: 2px; padding: 1px 2px; }"
        "QDialog QCheckBox:focus { border: 1.5px solid %9; }"
        "QDialog QLabel[isError=\"true\"] { color: %15; font-weight: 600; }"
        "QDialog QLabel[inlineValidation=\"error\"] { color: %15; font-weight: 600; }"
        "QDialog QLabel[inlineValidation=\"warning\"] { color: %16; font-weight: 600; }"
        "QDialog QTabWidget::pane { border: 1px solid %4; border-radius: 3px; background: %3; top: -1px; }"
        "QDialog QTabBar::tab { background: %7; color: %2; border: 1px solid %4; border-bottom: none; "
        "border-top-left-radius: 3px; border-top-right-radius: 3px; padding: 5px 10px; margin-right: 2px; "
        "font-family: %10; font-size: %11pt; }"
        "QDialog QTabBar::tab:selected { background: %3; color: %2; font-weight: 600; border-bottom: 2px solid %9; }"
        "QDialog QTabBar::tab:hover:!selected { background: %8; }"
        "QDialog QTabBar::tab:focus { border: 1.5px solid %9; outline: none; }"
        "QDialog > QGroupBox QLineEdit, QDialog > QGroupBox QComboBox, QDialog > QGroupBox QSpinBox, QDialog > QGroupBox QDoubleSpinBox, "
        "QDialog > QScrollArea QLineEdit, QDialog > QScrollArea QComboBox, QDialog > QScrollArea QSpinBox, QDialog > QScrollArea QDoubleSpinBox, "
        "QDialog QTabWidget QLineEdit, QDialog QTabWidget QComboBox, QDialog QTabWidget QSpinBox, QDialog QTabWidget QDoubleSpinBox, "
        "QDialog > QLineEdit, QDialog > QComboBox, QDialog > QSpinBox, QDialog > QDoubleSpinBox { "
        "background: %6; color: %2; border: 1px solid %4; border-radius: 2px; padding: 0px 6px 2px 6px; "
        "min-height: %12px; font-family: %10; font-size: %11pt; }"
        "QDialog > QGroupBox QComboBox, QDialog > QScrollArea QComboBox, QDialog QTabWidget QComboBox, QDialog > QComboBox { "
        "padding: 0px 22px 2px 8px; }"
        "QDialog > QGroupBox QSpinBox, QDialog > QGroupBox QDoubleSpinBox, "
        "QDialog > QScrollArea QSpinBox, QDialog > QScrollArea QDoubleSpinBox, "
        "QDialog QTabWidget QSpinBox, QDialog QTabWidget QDoubleSpinBox, "
        "QDialog > QSpinBox, QDialog > QDoubleSpinBox { "
        "padding: 0px 24px 2px 8px; }"
        "QDialog > QGroupBox QLineEdit:focus, QDialog > QGroupBox QComboBox:focus, QDialog > QGroupBox QSpinBox:focus, QDialog > QGroupBox QDoubleSpinBox:focus, "
        "QDialog > QScrollArea QLineEdit:focus, QDialog > QScrollArea QComboBox:focus, QDialog > QScrollArea QSpinBox:focus, QDialog > QScrollArea QDoubleSpinBox:focus, "
        "QDialog QTabWidget QLineEdit:focus, QDialog QTabWidget QComboBox:focus, QDialog QTabWidget QSpinBox:focus, QDialog QTabWidget QDoubleSpinBox:focus, "
        "QDialog > QLineEdit:focus, QDialog > QComboBox:focus, QDialog > QSpinBox:focus, QDialog > QDoubleSpinBox:focus { "
        "border: 1.5px solid %9; }"
        "QDialog QAbstractSpinBox QLineEdit, QDialog QSpinBox QLineEdit, QDialog QDoubleSpinBox QLineEdit, "
        "QDialog > QGroupBox QSpinBox QLineEdit, QDialog > QGroupBox QDoubleSpinBox QLineEdit, "
        "QDialog > QScrollArea QSpinBox QLineEdit, QDialog > QScrollArea QDoubleSpinBox QLineEdit, "
        "QDialog QTabWidget QSpinBox QLineEdit, QDialog QTabWidget QDoubleSpinBox QLineEdit { "
        "background: transparent; border: none; border-radius: 0px; padding: 0px 0px 0px 6px; margin: 0px; min-height: 0px; }"
        "QDialog QComboBox QLineEdit, QDialog > QGroupBox QComboBox QLineEdit, "
        "QDialog > QScrollArea QComboBox QLineEdit, QDialog QTabWidget QComboBox QLineEdit { "
        "background: transparent; border: none; border-radius: 0px; padding: 0px; margin: 0px; min-height: 0px; }"
        "QDialog QAbstractSpinBox QLineEdit:focus, QDialog QSpinBox QLineEdit:focus, QDialog QDoubleSpinBox QLineEdit:focus, QDialog QComboBox QLineEdit:focus { "
        "background: transparent; border: none; }"
        "QDialog > QPushButton, QDialog > QDialogButtonBox QPushButton, QDialog > QGroupBox QPushButton, "
        "QDialog > QScrollArea QPushButton, QDialog QTabWidget QPushButton { "
        "background: %7; color: %2; border: 1px solid %4; border-radius: 2px; padding: 2px 10px; "
        "min-height: %12px; font-family: %10; font-size: %11pt; text-transform: none; }"
        "QDialog > QPushButton:hover, QDialog > QDialogButtonBox QPushButton:hover, QDialog > QGroupBox QPushButton:hover, "
        "QDialog > QScrollArea QPushButton:hover, QDialog QTabWidget QPushButton:hover { "
        "background: %8; color: %2; border: 1px solid %9; }"
        "QDialog > QPushButton:focus, QDialog > QDialogButtonBox QPushButton:focus, QDialog > QGroupBox QPushButton:focus, "
        "QDialog > QScrollArea QPushButton:focus, QDialog QTabWidget QPushButton:focus { "
        "border: 1.5px solid %9; }"
        "QDialog > QPushButton:disabled, QDialog > QDialogButtonBox QPushButton:disabled, QDialog > QGroupBox QPushButton:disabled, "
        "QDialog > QScrollArea QPushButton:disabled, QDialog QTabWidget QPushButton:disabled { "
        "background: %13; color: %14; border: 1px solid %4; }"
        "QDialog > QToolButton, QDialog QToolButton#launchConfigTemplateMenuBtn { "
        "background: %7; color: %2; border: 1px solid %4; border-radius: 2px; padding: 2px 22px 2px 10px; "
        "min-height: %12px; font-family: %10; font-size: %11pt; text-transform: none; }"
        "QDialog > QToolButton:hover, QDialog QToolButton#launchConfigTemplateMenuBtn:hover { background: %8; color: %2; border: 1px solid %9; }"
        "QDialog > QToolButton:disabled, QDialog QToolButton#launchConfigTemplateMenuBtn:disabled { background: %13; color: %14; border: 1px solid %4; }"
        "QDialog > QToolButton::menu-button { border-left: 1px solid %4; width: 18px; }"
        "QDialog QToolButton:focus, QDialog > QToolButton:focus { border: 1.5px solid %9; outline: none; }"
        "QDialog QTableWidget { border: 1px solid %4; border-radius: 2px; }"
        "QDialog QTableWidget:focus { border: 1.5px solid %9; }")
        .arg(pal.canvasHex, pal.textHex, pal.headerHex, pal.borderHex, pal.infoHex,
             pal.inputHex, pal.surfaceHex, pal.hoverHex, pal.accentHex, uiStack,
             uiPt, ctrlMinH, pal.disabledBgHex, pal.disabledTextHex, pal.errorHex, pal.warningHex);
}

}  // namespace gridlock::ui
