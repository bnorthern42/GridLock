/**
 * @file ProjectDialogStyle.hpp
 * @brief Shared dark-slate modal dialog stylesheet for project dialogs.
 */

#pragma once

#include <QString>

namespace gridlock::ui {

/**
 * @brief Returns the shared dark-slate workstation stylesheet for modal project dialogs.
 */
inline QString workstationDialogStyleSheet() {
    return QStringLiteral(
        "QDialog { background: #16181d; color: #d7dae0; }"
        "QGroupBox { background: #1b1e24; border: 1px solid #282c34; border-radius: 3px; "
        "margin-top: 8px; padding: 10px 8px 8px 8px; color: #d7dae0; font-weight: 600; }"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; "
        "padding: 0px 6px; color: #61afef; }"
        "QLabel { color: #abb2bf; font-size: 11px; }"
        "QLineEdit, QComboBox { background: #181a1f; color: #d7dae0; border: 1px solid #323844; "
        "border-radius: 2px; padding: 1px 6px; min-height: 20px; max-height: 24px; "
        "font-family: 'JetBrains Mono', monospace; font-size: 11px; }"
        "QPushButton { background: #282c34; color: #d7dae0; border: 1px solid #3b4048; "
        "border-radius: 2px; padding: 2px 10px; min-height: 22px; max-height: 24px; font-size: 11px; }"
        "QPushButton:hover { background: #323842; color: #ffffff; border: 1px solid #528bff; }");
}

}  // namespace gridlock::ui
