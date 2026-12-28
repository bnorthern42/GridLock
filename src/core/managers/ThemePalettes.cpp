/**
 * @file ThemePalettes.cpp
 * @brief Curated workstation theme catalog, palette swatch lookup, and high-density QSS overlay builders.
 */

#include "ThemePalettes.hpp"
#include "ThemeImporter.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <utility>

#include <QApplication>
#include <QColor>
#include <QFontMetrics>
#include <QPalette>
#include <QRegularExpression>

namespace gridlock::core::managers {

namespace {

QString ensureContrastAgainstPair(const QColor& fg, const QColor& bgA, const QColor& bgB,
                                  double minRatio, bool towardLight) {
    using TP = ThemeManager::ThemePalette;
    auto ok = [&](const QColor& c) noexcept {
        return TP::wcagContrastRatio(c, bgA) >= minRatio &&
               TP::wcagContrastRatio(c, bgB) >= minRatio;
    };
    const QColor quantizedFg(fg.name());
    if (quantizedFg.isValid() && ok(quantizedFg)) return quantizedFg.name();
    const QColor target = towardLight ? QColor(0xff, 0xff, 0xff) : QColor(0x00, 0x00, 0x00);
    const QColor base = quantizedFg.isValid() ? quantizedFg : target;
    for (int step = 1; step <= 32; ++step) {
        const double t = static_cast<double>(step) / 32.0;
        const QColor cand(QColor::fromRgbF(
            base.redF() * (1.0 - t) + target.redF() * t,
            base.greenF() * (1.0 - t) + target.greenF() * t,
            base.blueF() * (1.0 - t) + target.blueF() * t).name());
        if (ok(cand)) return cand.name();
    }
    return target.name();
}

QString ensureContrastForeground(const QString& preferredHex, const QString& fallbackTextHex,
                                 const QString& bgHex, double minRatio = 4.55) {
    using TP = ThemeManager::ThemePalette;
    const QColor bg(bgHex);
    const QColor pref(QColor(preferredHex).name());
    if (pref.isValid() && TP::wcagContrastRatio(pref, bg) >= minRatio) {
        return pref.name();
    }
    const QColor fallback(QColor(fallbackTextHex).name());
    if (fallback.isValid() && TP::wcagContrastRatio(fallback, bg) >= minRatio) {
        return fallback.name();
    }
    const bool towardLight = TP::wcagRelativeLuminance(bg) <= 0.179;
    const QColor seed = pref.isValid() ? pref : fallback;
    return ensureContrastAgainstPair(seed, bg, bg, minRatio, towardLight);
}

}  // namespace

namespace detail {

QString highContrastLightQssOverlay() {
    return QStringLiteral(
        "\n/* High-Contrast Light Workstation Design System */\n"
        "QMainWindow, QWidget#centralWidget, QDialog, QWizard { background: #f6f8fa; color: #1f2328; }\n"
        "QMainWindow::separator, QSplitter::handle { width: 4px; height: 4px; background: #d0d7de; }\n"
        "QMainWindow::separator:hover, QSplitter::handle:hover { background: #0969da; }\n"
        "QTermWidget, QTermWidget QWidget { padding: 0px; margin: 0px; border: none; }\n"
        "QDockWidget { border: 1px solid #d0d7de; color: #1f2328; }\n"
        "QDockWidget::title {\n"
        "    background: #eaeef2; color: #1f2328; padding: 3px 4px;\n"
        "    min-height: 22px; border-bottom: 1px solid #d0d7de;\n"
        "    font-size: 9pt; font-weight: 600;\n"
        "}\n"
        "QTabWidget::pane, QTabWidget#EditorTabManager::pane { border: 0px; background: #ffffff; }\n"
        "QTabBar { background: #eaeef2; font-size: 9pt; }\n"
        "QTabBar::tab {\n"
        "    background: #eaeef2; color: #57606a; padding: 4px 10px;\n"
        "    min-height: 22px; border-right: 1px solid #d0d7de;\n"
        "    border-bottom: 1px solid #d0d7de; font-size: 9pt; font-weight: 400;\n"
        "}\n"
        "QTabBar::tab:selected { background: #ffffff; color: #1f2328; border-bottom: 2px solid #0969da; font-weight: 600; }\n"
        "QPushButton, QToolButton, QToolBar QToolButton {\n"
        "    min-height: 20px; padding: 1px 8px;\n"
        "    background-color: #f6f8fa; border: 1px solid #d0d7de; border-radius: 3px;\n"
        "    color: #1f2328; font-size: 9.5pt; font-weight: 400;\n"
        "}\n"
        "QToolButton[popupMode=\"1\"], QToolBar QToolButton[popupMode=\"1\"] { padding-right: 22px; }\n"
        "QToolButton::menu-button, QToolBar QToolButton::menu-button { width: 18px; border-left: 1px solid #d0d7de; subcontrol-origin: padding; subcontrol-position: top right; }\n"
        "QToolButton::menu-arrow, QToolBar QToolButton::menu-arrow { width: 10px; height: 10px; }\n"
        "QToolButton[popupMode=\"2\"], QToolBar QToolButton[popupMode=\"2\"] { padding-right: 20px; }\n"
        "QToolButton::menu-indicator, QToolBar QToolButton::menu-indicator { subcontrol-origin: padding; subcontrol-position: center right; right: 6px; }\n"
        "QPushButton:hover:enabled, QToolButton:hover { background-color: #eaeef2; border: 1px solid #0969da; color: #0969da; }\n"
        "QToolButton:checked, QToolBar QToolButton:checked { background-color: #dafbe1; color: #1a7f37; border: 1px solid #2ea043; font-weight: 600; }\n"
        "QPushButton:focus, QToolButton:focus { outline: none; border: 1.5px solid #0969da; }\n"
        "QCheckBox, QRadioButton { background: transparent; border: none; outline: none; spacing: 8px; padding: 3px 0px; color: #1f2328; font-size: 9pt; }\n"
        "QCheckBox:disabled, QRadioButton:disabled { color: #8c959f; }\n"
        "QCheckBox:focus, QRadioButton:focus { outline: none; border: 1.5px solid #0969da; border-radius: 3px; }\n"
        "QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border: 1.5px solid #0969da; }\n"
        "QPushButton:disabled, QToolButton:disabled { background: #f6f8fa; color: #8c959f; border: 1px solid #d8dee4; }\n"
        "QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, #toolbarTargetSelector, #cutterSeekBar, #symbolFilterEdit, #stringFilterEdit, #watchExpressionInput {\n"
        "    min-height: 22px; padding: 0px 6px 2px 6px;\n"
        "    background-color: #ffffff; border: 1px solid #d0d7de; border-radius: 3px; color: #1f2328; font-size: 9pt; font-weight: 500; font-style: normal;\n"
        "}\n"
        "QLineEdit:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled, QComboBox:disabled {\n"
        "    padding: 0px 6px 2px 6px; background-color: #eaeef2; border: 1px solid #d0d7de; color: #8c959f;\n"
        "}\n"
        "QSpinBox, QDoubleSpinBox, QSpinBox:disabled, QDoubleSpinBox:disabled { padding: 0px 24px 2px 8px; }\n"
        "QSpinBox::up-button, QDoubleSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::down-button { subcontrol-origin: border; width: 22px; margin-right: 1px; border-left: 1px solid #d0d7de; }\n"
        "QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover, QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover { background-color: #eaeef2; }\n"
        "QAbstractSpinBox QLineEdit, QSpinBox QLineEdit, QDoubleSpinBox QLineEdit {\n"
        "    background: transparent; border: none; border-radius: 0px; padding: 0px 0px 0px 6px; margin: 0px; min-height: 0px;\n"
        "}\n"
        "QComboBox QLineEdit {\n"
        "    background: transparent; border: none; border-radius: 0px; padding: 0px; margin: 0px; min-height: 0px;\n"
        "}\n"
        "QAbstractSpinBox QLineEdit:focus, QSpinBox QLineEdit:focus, QDoubleSpinBox QLineEdit:focus, QComboBox QLineEdit:focus {\n"
        "    background: transparent; border: none;\n"
        "}\n"
        "QTextEdit, QPlainTextEdit, QTextBrowser, QListWidget, #cutterHexDumpEdit {\n"
        "    border: none; background: #ffffff; color: #1f2328;\n"
        "}\n"
        "QInputDialog QPlainTextEdit, QInputDialog QTextEdit {\n"
        "    border: 1px solid #d0d7de; border-radius: 3px; padding: 4px 6px; background: #ffffff; color: #1f2328;\n"
        "}\n"
        "QInputDialog QPlainTextEdit:focus, QInputDialog QTextEdit:focus {\n"
        "    border: 1px solid #0969da;\n"
        "}\n"
        "QTreeView, QTableView, QTableWidget, #symbolsTable, #stringsTable, #mpiNetworkLogTable {\n"
        "    background: #ffffff; alternate-background-color: #f6f8fa; color: #1f2328;\n"
        "    border: none; gridline-color: #d0d7de; selection-background-color: #ddf4ff; selection-color: #0969da;\n"
        "    font-size: 9.5pt;\n"
        "}\n"
        "QTreeView::item, QTableView::item, QTableWidget::item { padding: 1px 4px; min-height: 18px; color: #1f2328; }\n"
        "QHeaderView, QHeaderView:vertical, QHeaderView:horizontal { background-color: #eaeef2; border: none; }\n"
        "QHeaderView::section, QTableCornerButton::section {\n"
        "    background-color: #eaeef2; color: #1f2328; border-right: 1px solid #d0d7de; border-bottom: 1px solid #d0d7de;\n"
        "    padding: 2px 6px; min-height: 22px; font-size: 9pt; font-weight: 600;\n"
        "}\n"
        "QStatusBar, #cutterMemHeader, #evaluatorHeaderBar, #evaluatorPromptBar, "
        "#gdbConsoleHeaderBar, #gdbConsolePromptBar, #refManualHeaderBar, "
        "#mpiNetworkLogHeaderBar, #variablesHeaderBar {\n"
        "    background: #eaeef2; color: #1f2328; border-bottom: 1px solid #d0d7de; min-height: 24px;\n"
        "}\n"
        "#watchToolbar { background: #eaeef2; color: #1f2328; border-bottom: 1px solid #d0d7de; }\n"
        "QToolBar, #cutterDisasmHeader, #projectModeBar {\n"
        "    background: #eaeef2; color: #1f2328; border-bottom: 1px solid #d0d7de; min-height: 28px;\n"
        "}\n"
        "QToolBar::handle { background: #d0d7de; width: 5px; margin: 4px 3px; border-radius: 2px; }\n"
        "QMenuBar, QMenu, QDialog, QWizard { font-size: 10pt; }\n"
        "#cutterStatusTelemetry, #cutterDisasmBadge, #cutterDisasmStats, QLabel, QCheckBox { color: #1f2328; font-size: 9pt; }\n");
}

QString highDensityQssOverlay(bool isDark) {
    if (!isDark) return highContrastLightQssOverlay();
    return QStringLiteral(
        "\n/* Dark High-Density Workstation Design System */\n"
        "QMainWindow, QWidget#centralWidget { background: #16181d; }\n"
        "QMainWindow::separator { width: 4px; height: 4px; background: #1e2228; border-left: 1px solid #282c34; }\n"
        "QSplitter::handle { width: 4px; height: 4px; background: #1e2228; border-left: 1px solid #282c34; }\n"
        "QSplitter::handle:horizontal { width: 4px; }\n"
        "QSplitter::handle:vertical { height: 4px; }\n"
        "QMainWindow::separator:hover, QSplitter::handle:hover { background: #528bff; }\n"
        "QTermWidget, QTermWidget QWidget { padding: 0px; margin: 0px; border: none; }\n"
        "QDockWidget { border: 1px solid #282c34; }\n"
        "QDockWidget::title {\n"
        "    background: #21252b; color: #abb2bf; padding: 3px 4px;\n"
        "    min-height: 22px; border-bottom: 1px solid #2c313a;\n"
        "    font-size: 9pt; font-weight: 600;\n"
        "}\n"
        "QTabWidget::pane { border: 0px; margin: 0px; padding: 0px; background: #16181d; }\n"
        "QTabWidget#EditorTabManager::pane { border: 0px; margin: 0px; padding: 0px; background: #16181d; }\n"
        "QTabBar { background: #181a1f; font-size: 9pt; }\n"
        "QTabBar::tab {\n"
        "    background: #181a1f; color: #abb2bf; padding: 4px 10px;\n"
        "    min-height: 22px; margin: 0px; border-right: 1px solid #282c34;\n"
        "    border-bottom: 1px solid #2c313a; font-size: 9pt; font-weight: 400;\n"
        "}\n"
        "QTabBar::tab:selected {\n"
        "    background: #21252b; color: #ffffff; border-bottom: 2px solid #528bff; font-weight: 600;\n"
        "}\n"
        "QPushButton, QPushButton:disabled, QPushButton:flat:disabled {\n"
        "    min-height: 20px; padding: 1px 8px; margin: 0px;\n"
        "    background: #252932; border: 1px solid #323844; border-radius: 3px;\n"
        "    color: #d7dae0; font-size: 9.5pt; font-weight: 400;\n"
        "}\n"
        "QPushButton:hover:enabled {\n"
        "    background: #2c323d; border: 1px solid #3e4452; color: #ffffff;\n"
        "}\n"
        "QPushButton:pressed, QPushButton:checked {\n"
        "    background: #2c3444; border: 1px solid #528bff; color: #ffffff; font-weight: 600;\n"
        "}\n"
        "QPushButton:disabled {\n"
        "    background: #14161b; color: #454c59; border: 1px solid #1e2128;\n"
        "}\n"
        "QLineEdit, QLineEdit:disabled, QSpinBox, QSpinBox:disabled, QDoubleSpinBox, QDoubleSpinBox:disabled, QComboBox, QComboBox:disabled, #toolbarTargetSelector {\n"
        "    min-height: 22px; padding: 0px 6px 2px 6px; margin: 0px;\n"
        "    background: #16181d; border: 1px solid #323844; border-radius: 3px;\n"
        "    color: #d7dae0; font-size: 9pt; font-weight: 500; font-style: normal;\n"
        "}\n"
        "QSpinBox, QDoubleSpinBox, QSpinBox:disabled, QDoubleSpinBox:disabled { padding: 0px 24px 2px 8px; }\n"
        "QSpinBox::up-button, QDoubleSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::down-button { subcontrol-origin: border; width: 22px; margin-right: 1px; border-left: 1px solid #323844; }\n"
        "QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover, QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover { background-color: #2c323d; }\n"
        "QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus {\n"
        "    border: 1.5px solid #528bff; background: #1b1e24;\n"
        "}\n"
        "QAbstractSpinBox QLineEdit, QSpinBox QLineEdit, QDoubleSpinBox QLineEdit {\n"
        "    background: transparent; border: none; border-radius: 0px; padding: 0px 0px 0px 6px; margin: 0px; min-height: 0px;\n"
        "}\n"
        "QComboBox QLineEdit {\n"
        "    background: transparent; border: none; border-radius: 0px; padding: 0px; margin: 0px; min-height: 0px;\n"
        "}\n"
        "QAbstractSpinBox QLineEdit:focus, QSpinBox QLineEdit:focus, QDoubleSpinBox QLineEdit:focus, QComboBox QLineEdit:focus {\n"
        "    background: transparent; border: none;\n"
        "}\n"
        "QTextEdit, QPlainTextEdit, QTextBrowser, QListWidget {\n"
        "    border: none; border-radius: 0px; padding: 0px; background: #16181d; color: #d7dae0;\n"
        "}\n"
        "QInputDialog QPlainTextEdit, QInputDialog QTextEdit {\n"
        "    border: 1px solid #323844; border-radius: 3px; padding: 4px 6px; background: #16181d; color: #d7dae0;\n"
        "}\n"
        "QInputDialog QPlainTextEdit:focus, QInputDialog QTextEdit:focus {\n"
        "    border: 1px solid #528bff; background: #1b1e24;\n"
        "}\n"
        "QTreeView, QTableView, QTableWidget {\n"
        "    background: #16181d; alternate-background-color: #181b20; color: #d7dae0;\n"
        "    border: none; padding: 0px; gridline-color: #282c34;\n"
        "    selection-background-color: #264f78; selection-color: #ffffff;\n"
        "    font-size: 9.5pt;\n"
        "}\n"
        "QTreeView::item, QTableView::item { padding: 1px 4px; min-height: 18px; }\n"
        "QTreeView::item:selected, QTableView::item:selected, QTableWidget::item:selected {\n"
        "    background: #264f78; color: #ffffff;\n"
        "}\n"
        "QHeaderView, QHeaderView:vertical, QHeaderView:horizontal {\n"
        "    background-color: #16181d; border: none;\n"
        "}\n"
        "QHeaderView::section {\n"
        "    background-color: #21252b; color: #abb2bf;\n"
        "    padding: 2px 6px; min-height: 22px;\n"
        "    border: 0px; border-right: 1px solid #2c313a; border-bottom: 1px solid #2c313a;\n"
        "    font-size: 9pt; font-weight: 600;\n"
        "}\n"
        "QTableCornerButton::section {\n"
        "    background-color: #21252b; border: 0px; border-right: 1px solid #2c313a; border-bottom: 1px solid #2c313a;\n"
        "}\n"
        "QScrollBar:vertical { background: #16181d; width: 8px; margin: 0px; border: none; }\n"
        "QScrollBar::handle:vertical { background: #2c323c; min-height: 24px; border-radius: 3px; }\n"
        "QScrollBar::handle:vertical:hover { background: #3e4452; }\n"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; background: none; }\n"
        "QScrollBar:horizontal { background: #16181d; height: 8px; margin: 0px; border: none; }\n"
        "QScrollBar::handle:horizontal { background: #2c323c; min-width: 24px; border-radius: 3px; }\n"
        "QScrollBar::handle:horizontal:hover { background: #3e4452; }\n"
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; background: none; }\n"
        "QToolBar {\n"
        "    min-height: 28px; padding: 1px 4px; spacing: 4px;\n"
        "    background: #1e2228; border-bottom: 1px solid #2c313a;\n"
        "}\n"
        "QToolBar::handle { background: #323844; width: 5px; margin: 4px 3px; border-radius: 2px; }\n"
        "QToolButton, QToolBar QToolButton {\n"
        "    min-height: 24px; padding: 0px 10px; margin: 0px;\n"
        "    background: #252932; border: 1px solid #323844; border-radius: 4px;\n"
        "    color: #d7dae0; font-size: 9.5pt; font-weight: 400;\n"
        "}\n"
        "QToolButton[popupMode=\"1\"], QToolBar QToolButton[popupMode=\"1\"] { padding-right: 22px; }\n"
        "QToolButton::menu-button, QToolBar QToolButton::menu-button { width: 18px; border-left: 1px solid #323844; subcontrol-origin: padding; subcontrol-position: top right; }\n"
        "QToolButton::menu-arrow, QToolBar QToolButton::menu-arrow { width: 10px; height: 10px; }\n"
        "QToolButton[popupMode=\"2\"], QToolBar QToolButton[popupMode=\"2\"] { padding-right: 20px; }\n"
        "QToolButton::menu-indicator, QToolBar QToolButton::menu-indicator { subcontrol-origin: padding; subcontrol-position: center right; right: 6px; }\n"
        "QToolButton:hover, QToolBar QToolButton:hover {\n"
        "    background: #2c323d; border: 1px solid #3e4452; color: #ffffff;\n"
        "}\n"
        "QToolButton:pressed, QToolBar QToolButton:pressed {\n"
        "    background: #2c3444; border: 1px solid #528bff; color: #ffffff;\n"
        "}\n"
        "QToolButton:checked, QToolBar QToolButton:checked {\n"
        "    background-color: #19362b; color: #4ec9b0; border: 1px solid #2ea043; font-weight: 600;\n"
        "}\n"
        "QPushButton:focus, QToolButton:focus {\n"
        "    outline: none; border: 1.5px solid #528bff;\n"
        "}\n"
        "QCheckBox, QRadioButton {\n"
        "    background: transparent; border: none; outline: none;\n"
        "    spacing: 8px; padding: 3px 0px; color: #d7dae0; font-size: 9pt;\n"
        "}\n"
        "QCheckBox:disabled, QRadioButton:disabled { color: #5c6370; }\n"
        "QCheckBox:focus, QRadioButton:focus { outline: none; border: 1.5px solid #528bff; border-radius: 3px; }\n"
        "QToolButton:disabled, QToolBar QToolButton:disabled {\n"
        "    background-color: #14161b; border: 1px solid #1e2128; color: #454c59;\n"
        "}\n"
        "#cutterSeekBar {\n"
        "    background: #141619; color: #d7dae0; border: 1px solid #323844; border-radius: 3px;\n"
        "    padding: 1px 6px; min-height: 22px; font-size: 9pt;\n"
        "}\n"
        "#cutterSeekBar:focus { border: 1px solid #528bff; background: #181a1f; }\n"
        "QStatusBar {\n"
        "    background: #181a1f; color: #abb2bf; border-top: 1px solid #282c34;\n"
        "    min-height: 24px; padding: 1px 8px;\n"
        "}\n"
        "QStatusBar::item { border: none; }\n"
        "#cutterStatusTelemetry {\n"
        "    color: #abb2bf; font-size: 9pt; min-height: 18px; padding: 1px 4px;\n"
        "}\n"
        "#cutterMemHeader, #evaluatorHeaderBar, #evaluatorPromptBar, "
        "#gdbConsoleHeaderBar, #gdbConsolePromptBar, #refManualHeaderBar, "
        "#mpiNetworkLogHeaderBar, #variablesHeaderBar {\n"
        "    background: #21252b; border-bottom: 1px solid #2c313a; min-height: 24px;\n"
        "}\n"
        "#watchToolbar { background: #21252b; border-bottom: 1px solid #2c313a; }\n"
        "#cutterDisasmHeader, #projectModeBar {\n"
        "    background: #21252b; border-bottom: 1px solid #2c313a; min-height: 28px;\n"
        "}\n"
        "#cutterDisasmBadge { color: #abb2bf; font-size: 9pt; font-weight: 600; }\n"
        "#cutterDisasmStats { color: #7f848e; font-size: 9pt; }\n"
        "#cutterCfgToggleBtn, #cutterDecompilerBtn, #cutterSplitViewBtn {\n"
        "    background: #21252b; color: #d7dae0; border: 1px solid #282c34; border-radius: 3px;\n"
        "    padding: 0px 10px; min-height: 24px; font-size: 9pt; font-weight: 600;\n"
        "}\n"
        "#cutterCfgToggleBtn:checked, #cutterDecompilerBtn:checked, #cutterSplitViewBtn:checked {\n"
        "    background: #528bff; color: #ffffff; border: 1px solid #528bff;\n"
        "}\n"
        "#cutterCfgToggleBtn:hover, #cutterDecompilerBtn:hover, #cutterSplitViewBtn:hover {\n"
        "    background: #282c34; border: 1px solid #528bff; color: #ffffff;\n"
        "}\n"
        "#cutterHexDumpEdit { background: #16181d; border: none; border-top: 1px solid #282c34; }\n"
        "#cutterRegisterTable, #symbolsTable, #stringsTable, #mpiNetworkLogTable {\n"
        "    background: #181a1f; border: none; font-size: 9pt;\n"
        "}\n"
        "#AddressNavToolbar {\n"
        "    background: #141619; border-bottom: 1px solid #282c34;\n"
        "    min-height: 20px; padding: 0px; spacing: 0px;\n"
        "}\n"
        "#bottomToolWindowRail { background: #181a1f; border-right: 1px solid #252932; }\n"
        "#explorerFilesModeBtn, #explorerSymbolsModeBtn, #explorerStringsModeBtn {\n"
        "    background: #21252b; color: #d7dae0; border: 1px solid #282c34; border-radius: 3px;\n"
        "    padding: 0px 10px; min-height: 24px; font-size: 9pt; font-weight: 600;\n"
        "}\n"
        "#addWatchBtn {\n"
        "    background: #21252b; color: #d7dae0; border: 1px solid #282c34; border-radius: 3px;\n"
        "    padding: 0px 8px; min-height: 22px; font-size: 9pt; font-weight: 600;\n"
        "}\n"
        "#explorerFilesModeBtn:checked, #explorerSymbolsModeBtn:checked, #explorerStringsModeBtn:checked {\n"
        "    background: #528bff; color: #ffffff; border: 1px solid #528bff;\n"
        "}\n"
        "#symbolFilterEdit, #stringFilterEdit, #watchExpressionInput {\n"
        "    background: #141619; color: #d7dae0; border: 1px solid #323844; border-radius: 3px;\n"
        "    padding: 1px 6px; min-height: 20px; font-size: 9pt;\n"
        "}\n"
        "QDialog, QWizard { background: #16181d; color: #d7dae0; font-size: 10pt; }\n"
        "QGroupBox {\n"
        "    background: #1b1e24; border: 1px solid #2c313a; border-radius: 3px;\n"
        "    margin-top: 8px; padding-top: 10px; color: #d7dae0; font-size: 10pt; font-weight: 600;\n"
        "}\n"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; padding: 0px 6px; color: #61afef; }\n"
        "QDialogButtonBox QPushButton { min-height: 22px; min-width: 72px; padding: 4px 14px; margin: 0px; font-size: 10pt; }\n"
        "QListWidget, QListWidget[role=\"sidebar\"] {\n"
        "    background: #1e2128; color: #abb2bf; selection-background-color: #264f78; selection-color: #ffffff;\n"
        "    border: none; border-right: 1px solid #2c313a; outline: none; font-size: 10pt;\n"
        "}\n"
        "QListWidget[role=\"sidebar\"]::item { height: 28px; padding: 2px 8px; border-left: 2px solid transparent; }\n"
        "QListWidget::item:hover, QListWidget[role=\"sidebar\"]::item:hover {\n"
        "    background-color: #252932; color: #ffffff;\n"
        "}\n"
        "QListWidget::item:selected, QListWidget::item:selected:active,\n"
        "QListWidget::item:selected:!active, QListWidget[role=\"sidebar\"]::item:selected,\n"
        "QListWidget[role=\"sidebar\"]::item:selected:active,\n"
        "QListWidget[role=\"sidebar\"]::item:selected:!active {\n"
        "    background-color: #264f78; color: #ffffff; border-left: 3px solid #528bff; font-weight: 600;\n"
        "}\n"
        "QMenuBar { font-size: 10pt; }\n"
        "QMenu {\n"
        "    background: #1e222a; color: #d7dae0; border: 1px solid #323844; padding: 3px 0px; font-size: 10pt;\n"
        "}\n"
        "QMenu::item { padding: 4px 20px; color: #d7dae0; background: transparent; }\n"
        "QMenu::item:selected { background: #264f78; color: #ffffff; }\n"
        "QMenu::separator { height: 1px; background: #2c313a; margin: 3px 6px; }\n"
        "QToolTip {\n"
        "    background: #1e222a; color: #d7dae0; border: 1px solid #323844; padding: 3px 6px; font-size: 9pt;\n"
        "}\n");
}

void applyApplicationPalette(const ThemeManager::ThemePalette& tp) {
    if (!qApp) return;
    QPalette pal = qApp->palette();
    const QColor canvasCol(tp.canvasHex);
    const QColor headerCol(tp.headerHex);
    const QColor textCol(tp.textHex);
    const QColor accentCol(tp.accentHex);
    pal.setColor(QPalette::Window, tp.isDark ? canvasCol : headerCol);
    pal.setColor(QPalette::WindowText, textCol);
    pal.setColor(QPalette::Base, canvasCol);
    pal.setColor(QPalette::AlternateBase, headerCol);
    pal.setColor(QPalette::Text, textCol);
    pal.setColor(QPalette::Button, headerCol);
    pal.setColor(QPalette::ButtonText, textCol);
    pal.setColor(QPalette::All, QPalette::Highlight, accentCol);
    pal.setColor(QPalette::All, QPalette::HighlightedText, QColor(tp.accentTextHex));
    qApp->setPalette(pal);
}

namespace {

QString replaceHexTokensSinglePass(
    const QString& input,
    std::initializer_list<std::pair<QLatin1StringView, QString>> mappings) {
    static const QRegularExpression kHexTokenRe(QStringLiteral("#[0-9a-fA-F]{6}\\b"));
    QString out;
    out.reserve(input.size() + 64);
    qsizetype lastPos = 0;
    auto it = kHexTokenRe.globalMatch(input);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out.append(QStringView(input).mid(lastPos, m.capturedStart() - lastPos));
        const QString tok = m.captured(0).toLower();
        QString replacement = m.captured(0);
        for (const auto& [src, dst] : mappings) {
            if (tok == src) {
                replacement = dst;
                break;
            }
        }
        out.append(replacement);
        lastPos = m.capturedEnd();
    }
    out.append(QStringView(input).mid(lastPos));
    return out;
}

}  // namespace

QString buildDynamicWorkstationQss(const QString& baseQss, bool isDark, int uiFontSize,
                                   const QString& uiFontStack, const QString& codeFontStack,
                                   const QString& themeId) {
    QString overlay = highDensityQssOverlay(isDark);
    const int uiPt = std::clamp(uiFontSize, 8, 32);
    const int fmH = QFontMetrics(ThemeManager::uiFont(uiPt)).height();
    const int ctrlMinH = (std::max)(20, fmH + 4);
    const int inputMinH = (std::max)(22, fmH + 6);
    const int comboItemMinH = (std::max)(24, fmH + 8);
    const int barMinH = (std::max)(28, fmH + 12);
    const QString uiPtRule = QStringLiteral("font-size: %1pt;").arg(uiPt);
    overlay.replace(QStringLiteral("font-size: 9pt;"), uiPtRule);
    overlay.replace(QStringLiteral("font-size: 9.5pt;"), uiPtRule);
    overlay.replace(QStringLiteral("font-size: 10pt;"), uiPtRule);
    static const QRegularExpression kStripFixedHeightCapsRe(
        QStringLiteral("(?:max-height:\\s*(?:18|22|24|26|28|30)px\\s*;|(?<!min-)height:\\s*(?:22|24|26|28)px\\s*;)"));
    overlay.remove(kStripFixedHeightCapsRe);
    overlay.replace(QStringLiteral("min-height: 28px;"), QStringLiteral("min-height: %1px;").arg(barMinH));
    overlay.replace(QStringLiteral("min-height: 24px;"), QStringLiteral("min-height: %1px;").arg(comboItemMinH));
    overlay.replace(QStringLiteral("min-height: 22px;"), QStringLiteral("min-height: %1px;").arg(inputMinH));
    overlay.replace(QStringLiteral("min-height: 20px;"), QStringLiteral("min-height: %1px;").arg(ctrlMinH));

    const QString id = themeId.trimmed().toLower();
    const QStringList sw = ThemeManager::themeSwatchColors(id);
    const ThemeManager::ThemePalette menuPal = ThemeManager::paletteForTheme(themeId);
    if (isDark) {
        overlay.replace(QStringLiteral("background: #528bff; color: #ffffff;"),
                        QStringLiteral("background: %1; color: %2;").arg(menuPal.accentHex, menuPal.accentTextHex),
                        Qt::CaseInsensitive);
    } else {
        overlay.replace(
            QStringLiteral("selection-background-color: #ddf4ff; selection-color: #0969da;"),
            QStringLiteral("selection-background-color: %1; selection-color: %2;")
                .arg(menuPal.selectionBgHex, menuPal.selectionTextHex),
            Qt::CaseInsensitive);
    }
    if (isDark && sw.size() >= 5) {
        overlay = replaceHexTokensSinglePass(
            overlay,
            {
                {QLatin1StringView("#16181d"), menuPal.canvasHex},
                {QLatin1StringView("#21252b"), menuPal.headerHex},
                {QLatin1StringView("#181a1f"), menuPal.headerHex},
                {QLatin1StringView("#1e2228"), menuPal.headerHex},
                {QLatin1StringView("#1e222a"), menuPal.headerHex},
                {QLatin1StringView("#1b1e24"), menuPal.headerHex},
                {QLatin1StringView("#1e2128"), menuPal.headerHex},
                {QLatin1StringView("#252932"), menuPal.surfaceHex},
                {QLatin1StringView("#282c34"), menuPal.borderHex},
                {QLatin1StringView("#2c313a"), menuPal.borderHex},
                {QLatin1StringView("#323844"), menuPal.borderHex},
                {QLatin1StringView("#3e4452"), menuPal.borderHex},
                {QLatin1StringView("#2c323d"), menuPal.hoverHex},
                {QLatin1StringView("#2c323c"), menuPal.hoverHex},
                {QLatin1StringView("#2c3444"), menuPal.hoverHex},
                {QLatin1StringView("#141619"), menuPal.inputHex},
                {QLatin1StringView("#14161b"), menuPal.disabledBgHex},
                {QLatin1StringView("#454c59"), menuPal.disabledTextHex},
                {QLatin1StringView("#5c6370"), menuPal.disabledTextHex},
                {QLatin1StringView("#181b20"), menuPal.altRowHex},
                {QLatin1StringView("#264f78"), menuPal.selectionBgHex},
                {QLatin1StringView("#528bff"), menuPal.accentHex},
                {QLatin1StringView("#61afef"), menuPal.infoHex},
                {QLatin1StringView("#d7dae0"), menuPal.textHex},
                {QLatin1StringView("#abb2bf"), menuPal.mutedTextHex},
                {QLatin1StringView("#9da5b4"), menuPal.mutedTextHex},
                {QLatin1StringView("#7f848e"), menuPal.mutedTextHex},
            });
    } else if (!isDark && sw.size() >= 5) {
        overlay = replaceHexTokensSinglePass(
            overlay,
            {
                {QLatin1StringView("#ffffff"), menuPal.canvasHex},
                {QLatin1StringView("#f6f8fa"), menuPal.surfaceHex},
                {QLatin1StringView("#eaeef2"), menuPal.headerHex},
                {QLatin1StringView("#d0d7de"), menuPal.borderHex},
                {QLatin1StringView("#d8dee4"), menuPal.borderHex},
                {QLatin1StringView("#0969da"), menuPal.accentHex},
                {QLatin1StringView("#1f2328"), menuPal.textHex},
                {QLatin1StringView("#57606a"), menuPal.mutedTextHex},
                {QLatin1StringView("#8c959f"), menuPal.disabledTextHex},
                {QLatin1StringView("#dafbe1"), menuPal.selectionBgHex},
                {QLatin1StringView("#1a7f37"), menuPal.selectionTextHex},
                {QLatin1StringView("#2ea043"), menuPal.accentHex},
            });
    }
    if (!isDark && sw.size() >= 4) {
        const QString selFg = menuPal.contrastTextFor(sw[3]);
        overlay += QStringLiteral(
            "\nQTableView, QTableWidget, QTreeView { selection-background-color: %1; selection-color: %2; }\n"
            "QListView::item:selected, QListView::item:selected:focus, QListWidget::item:selected, QListWidget::item:selected:focus, QListWidget::item:selected:active, QListWidget::item:selected:!active, "
            "QTableView::item:selected, QTableView::item:selected:focus, QTableView::item:selected:active, QTableView::item:selected:!active, "
            "QTableWidget::item:selected, QTableWidget::item:selected:focus, QTableWidget::item:selected:active, QTableWidget::item:selected:!active, "
            "QTreeView::item:selected, QTreeView::item:selected:focus, QTreeView::item:selected:active, QTreeView::item:selected:!active { background-color: %1; selection-background-color: %1; color: %2; selection-color: %2; }\n")
                       .arg(sw[3], selFg);
    }

    const QString effUiStack = uiFontStack.trimmed().isEmpty() ? ThemeManager::uiFontCssStack() : uiFontStack.trimmed();
    const QString effCodeStack = codeFontStack.trimmed().isEmpty() ? ThemeManager::codeFontCssStack() : codeFontStack.trimmed();
    const int tabMinH = (std::max)(22, fmH + 8);
    const int menuItemMinH = (std::max)(22, fmH + 6);
    // Unified two-tier workstation typography: proportional UI sans at the single active uiPt baseline
    // for all shell chrome, menus, toolbars, tabs, docks, tables, trees, and status bar; monospace code
    // font strictly for code/disassembly/hex/registers/terminals/raw build log.
    const QString tabBg = menuPal.headerHex;
    const QString tabBdr = menuPal.borderHex;
    const QString tabFg = menuPal.textHex;
    const QString menuBg = isDark ? menuPal.headerHex : menuPal.canvasHex;
    const QColor surfCol(isDark ? menuPal.surfaceHex : menuPal.canvasHex);
    const QColor accCol(menuPal.accentHex);
    const qreal softAlpha = isDark ? 0.22 : 0.14;
    const QString comboSoftHex = QColor::fromRgbF(
                                     surfCol.redF() * (1.0 - softAlpha) + accCol.redF() * softAlpha,
                                     surfCol.greenF() * (1.0 - softAlpha) + accCol.greenF() * softAlpha,
                                     surfCol.blueF() * (1.0 - softAlpha) + accCol.blueF() * softAlpha)
                                     .name();
    const QString comboSelectedFg = ensureContrastForeground(tabFg, menuPal.textHex, comboSoftHex, 4.55);
    const QString hoverFg = ensureContrastForeground(tabFg, menuPal.textHex, menuPal.hoverHex, 4.55);
    overlay += QStringLiteral(
                   "\nQWidget, QMainWindow, QDialog, QWizard, QDockWidget, QDockWidget::title, "
                   "QMenuBar, QMenuBar::item, QMenu, QMenu::item, "
                   "QToolBar, QToolButton, QPushButton, QStatusBar, QToolTip, "
                   "QTabBar, QTabBar::tab, QTabBar::tab:top, QTabBar::tab:bottom, "
                   "QTreeView, QTableView, QTableWidget, QHeaderView::section, "
                   "QLabel, QCheckBox, QRadioButton, QLineEdit, QComboBox, QComboBox QAbstractItemView, QSpinBox, QDoubleSpinBox { font-family: %1; font-size: %2pt; }\n"
                   "QMenuBar { background-color: %9; color: %6; border: none; border-bottom: 1px solid %5; spacing: 2px; padding: 2px 4px; text-decoration: none; }\n"
                   "QMenuBar::item { background-color: transparent; color: %6; border: none; border-bottom: none; border-radius: 4px; padding: 4px 8px; margin: 0px; text-decoration: none; }\n"
                   "QMenuBar::item:selected, QMenuBar::item:pressed { background-color: %10; color: %18; border: none; border-bottom: none; border-radius: 4px; text-decoration: none; }\n"
                   "QMenu { background-color: %11; color: %6; border: 1px solid %5; border-radius: 6px; padding: 4px; margin-top: 1px; }\n"
                   "QMenu::item { background-color: transparent; color: %6; border: none; border-bottom: none; border-radius: 4px; min-height: %8px; padding: 4px 24px 4px 10px; margin: 1px 0px; text-decoration: none; }\n"
                   "QMenu::item:selected { background-color: %12; color: %13; border: none; border-bottom: none; border-radius: 4px; text-decoration: none; }\n"
                   "QMenu::item:disabled { color: %14; background-color: transparent; border: none; border-bottom: none; text-decoration: none; }\n"
                   "QMenu::separator { height: 1px; background-color: %5; margin: 4px 8px; }\n"
                   "QComboBox { padding: 0px 22px 2px 8px; text-align: left; }\n"
                   "QComboBox::drop-down { subcontrol-origin: border; subcontrol-position: center right; width: 20px; border: none; background: transparent; }\n"
                   "QComboBox::down-arrow { margin-right: 4px; }\n"
                   "QComboBox::down-arrow:hover, QComboBox::down-arrow:on, QComboBox::down-arrow:focus { image: url(icon:/accent/downarrow.svg); }\n"
                   "QSpinBox::up-button:hover, QSpinBox::up-button:pressed, "
                   "QDoubleSpinBox::up-button:hover, QDoubleSpinBox::up-button:pressed, "
                   "QDateTimeEdit::up-button:hover, QDateTimeEdit::up-button:pressed { image: url(icon:/accent/uparrow.svg); }\n"
                   "QSpinBox::down-button:hover, QSpinBox::down-button:pressed, "
                   "QDoubleSpinBox::down-button:hover, QDoubleSpinBox::down-button:pressed, "
                   "QDateTimeEdit::down-button:hover, QDateTimeEdit::down-button:pressed { image: url(icon:/accent/downarrow.svg); }\n"
                   "QComboBox QAbstractItemView { background-color: %11; color: %6; border: 1px solid %5; border-radius: 6px; padding: 4px; padding-left: 4px; outline: none; selection-background-color: %15; selection-color: %17; }\n"
                   "QComboBox::item, QComboBox QAbstractItemView::item { text-align: left; min-height: %16px; padding: 5px 12px; margin: 1px 2px; border: none; border-left: 2px solid transparent; border-radius: 4px; color: %6; background-color: transparent; }\n"
                   "QComboBox::item:hover, QComboBox QAbstractItemView::item:hover { background-color: %10; color: %18; border: none; border-left: 2px solid transparent; border-radius: 4px; }\n"
                   "QComboBox::item:selected, QComboBox::item:selected:focus, QComboBox QAbstractItemView::item:selected, QComboBox QAbstractItemView::item:selected:active, QComboBox QAbstractItemView::item:selected:!active, QComboBox QAbstractItemView::item:selected:focus { background-color: %15; selection-background-color: %15; color: %17; selection-color: %17; border: none; border-left: 2px solid %12; border-radius: 4px; font-weight: 600; }\n"
                   "QComboBox::item:disabled, QComboBox QAbstractItemView::item:disabled { color: %14; background-color: transparent; border: none; }\n"
                   "QTabBar::tab, QTabBar::tab:top, QTabBar::tab:bottom { padding: 3px 9px; min-height: %7px; }\n"
                   "QTabBar QToolButton { background-color: %4; color: %6; border: 1px solid %5; width: 16px; padding: 0px; }\n"
                   "QPlainTextEdit#buildRawLogView, QPlainTextEdit#gdbConsoleViewport, QTextEdit#cutterHexDumpEdit, "
                   "QTableWidget#cutterRegisterTable, gridlock--ui--TerminalDockWidget, gridlock--ui--TerminalSessionContainer, "
                   "#TerminalDock, QTermWidget, QTermWidget QWidget, QPlainTextEdit#fallbackTerminalView { font-family: %3; }\n")
                   .arg(effUiStack)
                   .arg(uiPt)
                   .arg(effCodeStack, tabBg, tabBdr, tabFg)
                   .arg(tabMinH)
                   .arg(menuItemMinH)
                   .arg(menuPal.headerHex)
                   .arg(menuPal.hoverHex, menuBg, menuPal.accentHex, menuPal.accentTextHex, menuPal.disabledTextHex)
                   .arg(comboSoftHex)
                   .arg(comboItemMinH)
                   .arg(comboSelectedFg, hoverFg);

    QString sanitizedBase = baseQss;
    for (int subPx : {8, 9, 10, 11, 12, 13, 14}) {
        sanitizedBase.replace(QStringLiteral("font-size: %1px").arg(subPx), QStringLiteral("font-size: %1pt").arg(uiPt), Qt::CaseInsensitive);
    }
    // Strip qt_material's fixed pixel line-height, forced uppercase transforms, and hardcoded Roboto universal rule
    // so the two-tier proportional UI sans stack and natural vertical font metrics govern workstation chrome.
    static const QRegularExpression kStripLineHeightRe(
        QStringLiteral("line-height:\\s*\\d+(?:\\.\\d+)?px\\s*;"), QRegularExpression::CaseInsensitiveOption);
    sanitizedBase.remove(kStripLineHeightRe);
    static const QRegularExpression kStripMaterialHeightBloatRe(
        QStringLiteral("(?:min-|max-)?height:\\s*(?:18|3[0-9]|4[0-9])px\\s*;"), QRegularExpression::CaseInsensitiveOption);
    sanitizedBase.remove(kStripMaterialHeightBloatRe);
    static const QRegularExpression kStripUppercaseRe(
        QStringLiteral("text-transform:\\s*uppercase\\s*;"), QRegularExpression::CaseInsensitiveOption);
    sanitizedBase.remove(kStripUppercaseRe);
    static const QRegularExpression kReplaceUniversalFontRe(
        QStringLiteral("(\\*\\s*\\{[^}]*?)font-family:\\s*[^;]+;"));
    sanitizedBase.replace(kReplaceUniversalFontRe, QStringLiteral("\\1font-family: %1;").arg(effUiStack));
    // Rewrite qt_material universal '*' / '*:focus' / '.danger/.warning/.success' selectors into class-indexed QWidget
    // rules so Qt's QCss::StyleSelector::universalRules stays empty instead of matching every QObject in the tree.
    static const QRegularExpression kUniversalFocusRe(QStringLiteral("(^|\\n)\\s*\\*:focus\\s*\\{"));
    sanitizedBase.replace(kUniversalFocusRe, QStringLiteral("\\1QWidget:focus {"));
    static const QRegularExpression kUniversalStarRe(QStringLiteral("(^|\\n)\\s*\\*\\s*\\{"));
    sanitizedBase.replace(kUniversalStarRe, QStringLiteral("\\1QWidget {"));
    static const QRegularExpression kUnusedClassRulesRe(
        QStringLiteral("\\.(?:danger|warning|success)\\s*\\{[^}]*\\}"));
    sanitizedBase.remove(kUnusedClassRulesRe);
    // Strip qt_material's SVG QCheckBox/QRadioButton/QGroupBox indicator rules and 30px height bloat
    // so WorkstationProxyStyle paints crisp HiDPI vector indicators across all themes and -Dsvg=disabled builds.
    static const QRegularExpression kStripCheckRadioHeightRe(
        QStringLiteral("(QRadioButton,\\s*QCheckBox\\s*\\{[^}]*?)height:\\s*30px;"));
    sanitizedBase.replace(kStripCheckRadioHeightRe, QStringLiteral("\\1"));
    static const QRegularExpression kStripIndicatorListRe(
        QStringLiteral("QMenu::indicator,\\s*QListView::indicator,\\s*QTableWidget::indicator,\\s*QRadioButton::indicator,\\s*QCheckBox::indicator"));
    sanitizedBase.replace(kStripIndicatorListRe, QStringLiteral("QMenu::indicator"));
    static const QRegularExpression kStripGroupIndicatorSizeRe(
        QStringLiteral("QGroupBox::indicator\\s*\\{[^}]*\\}"));
    sanitizedBase.remove(kStripGroupIndicatorSizeRe);
    static const QRegularExpression kStripSvgIndicatorBlocksRe(
        QStringLiteral("(?:QMenu|QCheckBox|QRadioButton|QGroupBox|QTableView|QListView|QComboBox)::indicator[^{]*\\{[^}]*\\}"));
    sanitizedBase.remove(kStripSvgIndicatorBlocksRe);
    // Replace qt_material's hardcoded dark_teal (#1de9b6 / #6effe8) and light_blue (#2979ff / #75a7ff)
    // accent tokens and green arrow SVGs with the active theme's real palette tokens and vector arrows.
    sanitizedBase.replace(QStringLiteral("#1de9b6"), menuPal.accentHex, Qt::CaseInsensitive);
    sanitizedBase.replace(QStringLiteral("#6effe8"), menuPal.accentHex, Qt::CaseInsensitive);
    sanitizedBase.replace(QStringLiteral("#10b981"), menuPal.accentHex, Qt::CaseInsensitive);
    sanitizedBase.replace(QStringLiteral("#00b894"), menuPal.accentHex, Qt::CaseInsensitive);
    sanitizedBase.replace(QStringLiteral("#2979ff"), menuPal.accentHex, Qt::CaseInsensitive);
    sanitizedBase.replace(QStringLiteral("#75a7ff"), menuPal.accentHex, Qt::CaseInsensitive);
    sanitizedBase.replace(
        QStringLiteral("rgba(29, 233, 182,"),
        QStringLiteral("rgba(%1, %2, %3,").arg(accCol.red()).arg(accCol.green()).arg(accCol.blue()),
        Qt::CaseInsensitive);
    sanitizedBase.replace(
        QStringLiteral("rgba(41, 121, 255,"),
        QStringLiteral("rgba(%1, %2, %3,").arg(accCol.red()).arg(accCol.green()).arg(accCol.blue()),
        Qt::CaseInsensitive);
    return sanitizedBase + overlay;
}

}  // namespace detail

namespace {

struct ThemeDescriptor {
    QLatin1StringView id;
    QLatin1StringView alias;
    QLatin1StringView displayName;
    ThemePolarity polarity;
    bool inCatalog;
    std::array<QLatin1StringView, 5> swatches;
};

constexpr ThemeDescriptor kThemeCatalog[] = {
    // Curated catalog themes (14 dark, 7 light) + full BuiltinThemeId coverage
    {QLatin1StringView("gridlock_slate"), {}, QLatin1StringView("GridLock Slate"), ThemePolarity::Dark, true,
     {QLatin1StringView("#16181d"), QLatin1StringView("#21252b"), QLatin1StringView("#282c34"), QLatin1StringView("#528bff"), QLatin1StringView("#d7dae0")}},
    {QLatin1StringView("dark_teal"), QLatin1StringView("obsidian_teal"), QLatin1StringView("Obsidian Teal"), ThemePolarity::Dark, true,
     {QLatin1StringView("#11161a"), QLatin1StringView("#172026"), QLatin1StringView("#22303a"), QLatin1StringView("#00d2b4"), QLatin1StringView("#d8e6eb")}},
    {QLatin1StringView("tokyo_night"), {}, QLatin1StringView("Tokyo Night"), ThemePolarity::Dark, true,
     {QLatin1StringView("#1a1b26"), QLatin1StringView("#24283b"), QLatin1StringView("#2f3549"), QLatin1StringView("#7aa2f7"), QLatin1StringView("#c0caf5")}},
    {QLatin1StringView("catppuccin_mocha"), {}, QLatin1StringView("Catppuccin Mocha"), ThemePolarity::Dark, true,
     {QLatin1StringView("#1e1e2e"), QLatin1StringView("#181825"), QLatin1StringView("#313244"), QLatin1StringView("#89b4fa"), QLatin1StringView("#cdd6f4")}},
    {QLatin1StringView("gruvbox_dark"), {}, QLatin1StringView("Gruvbox Industrial"), ThemePolarity::Dark, true,
     {QLatin1StringView("#1d2021"), QLatin1StringView("#282828"), QLatin1StringView("#3c3836"), QLatin1StringView("#fabd2f"), QLatin1StringView("#ebdbb2")}},
    {QLatin1StringView("nord_dark"), {}, QLatin1StringView("Nord"), ThemePolarity::Dark, true,
     {QLatin1StringView("#2e3440"), QLatin1StringView("#3b4252"), QLatin1StringView("#4c566a"), QLatin1StringView("#88c0d0"), QLatin1StringView("#eceff4")}},
    {QLatin1StringView("one_dark"), {}, QLatin1StringView("One Dark"), ThemePolarity::Dark, true,
     {QLatin1StringView("#282c34"), QLatin1StringView("#21252b"), QLatin1StringView("#3e4451"), QLatin1StringView("#61afef"), QLatin1StringView("#abb2bf")}},
    {QLatin1StringView("one_dark_pro"), {}, QLatin1StringView("One Dark Pro"), ThemePolarity::Dark, true,
     {QLatin1StringView("#282c34"), QLatin1StringView("#21252b"), QLatin1StringView("#3e4451"), QLatin1StringView("#61afef"), QLatin1StringView("#abb2bf")}},
    {QLatin1StringView("dracula_dark"), QLatin1StringView("dracula"), QLatin1StringView("Dracula"), ThemePolarity::Dark, true,
     {QLatin1StringView("#282a36"), QLatin1StringView("#21222c"), QLatin1StringView("#44475a"), QLatin1StringView("#bd93f9"), QLatin1StringView("#f8f8f2")}},
    {QLatin1StringView("miasma"), {}, QLatin1StringView("Miasma"), ThemePolarity::Dark, true,
     {QLatin1StringView("#222222"), QLatin1StringView("#2a2a26"), QLatin1StringView("#4a4940"), QLatin1StringView("#b3c46b"), QLatin1StringView("#c2c2b0")}},
    {QLatin1StringView("bluloco_dark"), QLatin1StringView("bluloco"), QLatin1StringView("Bluloco Dark"), ThemePolarity::Dark, true,
     {QLatin1StringView("#21242b"), QLatin1StringView("#1d2026"), QLatin1StringView("#424854"), QLatin1StringView("#3691ff"), QLatin1StringView("#d0d7e2")}},
    {QLatin1StringView("adwaita_dark"), QLatin1StringView("adwaita"), QLatin1StringView("Adwaita Dark"), ThemePolarity::Dark, true,
     {QLatin1StringView("#1e1e1e"), QLatin1StringView("#202020"), QLatin1StringView("#424242"), QLatin1StringView("#3584e4"), QLatin1StringView("#dedede")}},
    {QLatin1StringView("tango_dark"), {}, QLatin1StringView("Tango Dark"), ThemePolarity::Dark, true,
     {QLatin1StringView("#2e3436"), QLatin1StringView("#252a2b"), QLatin1StringView("#555753"), QLatin1StringView("#729fcf"), QLatin1StringView("#eeeeec")}},
    {QLatin1StringView("daylight_light"), {}, QLatin1StringView("Daylight Paper (Light)"), ThemePolarity::Light, true,
     {QLatin1StringView("#fcfbf7"), QLatin1StringView("#ebe8df"), QLatin1StringView("#d2cec2"), QLatin1StringView("#2563eb"), QLatin1StringView("#1f2328")}},
    {QLatin1StringView("solarized_light"), {}, QLatin1StringView("Solarized Warm (Light)"), ThemePolarity::Light, true,
     {QLatin1StringView("#fdf6e3"), QLatin1StringView("#eee8d5"), QLatin1StringView("#d3cbb7"), QLatin1StringView("#2aa198"), QLatin1StringView("#3f5359")}},
    {QLatin1StringView("catppuccin_latte"), {}, QLatin1StringView("Catppuccin Latte (Light)"), ThemePolarity::Light, true,
     {QLatin1StringView("#eff1f5"), QLatin1StringView("#e6e9ef"), QLatin1StringView("#ccd0da"), QLatin1StringView("#8839ef"), QLatin1StringView("#4c4f69")}},
    {QLatin1StringView("one_light"), {}, QLatin1StringView("One Light (Light)"), ThemePolarity::Light, true,
     {QLatin1StringView("#fafafa"), QLatin1StringView("#e5e5e6"), QLatin1StringView("#c8c8cc"), QLatin1StringView("#526fff"), QLatin1StringView("#383a42")}},
    {QLatin1StringView("bluloco_light"), {}, QLatin1StringView("Bluloco Light (Light)"), ThemePolarity::Light, true,
     {QLatin1StringView("#f9f9f9"), QLatin1StringView("#e8ebf0"), QLatin1StringView("#cfd4de"), QLatin1StringView("#0098dd"), QLatin1StringView("#383a42")}},
    {QLatin1StringView("adwaita_light"), {}, QLatin1StringView("Adwaita Light (Light)"), ThemePolarity::Light, true,
     {QLatin1StringView("#ffffff"), QLatin1StringView("#ebebeb"), QLatin1StringView("#c0bfbc"), QLatin1StringView("#1c71d8"), QLatin1StringView("#2e3436")}},
    // Additional BuiltinThemeId descriptors (unified polarity, display name, and swatches)
    {QLatin1StringView("gridlock_obsidian"), {}, QLatin1StringView("GridLock Obsidian"), ThemePolarity::Dark, false,
     {QLatin1StringView("#11161a"), QLatin1StringView("#172026"), QLatin1StringView("#22303a"), QLatin1StringView("#00d2b4"), QLatin1StringView("#d8e6eb")}},
    {QLatin1StringView("gridlock_cobalt"), {}, QLatin1StringView("GridLock Cobalt"), ThemePolarity::Dark, false,
     {QLatin1StringView("#132030"), QLatin1StringView("#192a3e"), QLatin1StringView("#28405c"), QLatin1StringView("#4aa3ff"), QLatin1StringView("#e2ebf5")}},
    {QLatin1StringView("monokai_pro"), {}, QLatin1StringView("Monokai Pro"), ThemePolarity::Dark, false,
     {QLatin1StringView("#2d2a2e"), QLatin1StringView("#221f22"), QLatin1StringView("#403e41"), QLatin1StringView("#ffd866"), QLatin1StringView("#fcfcfa")}},
    {QLatin1StringView("solarized_dark"), {}, QLatin1StringView("Solarized Dark"), ThemePolarity::Dark, false,
     {QLatin1StringView("#002b36"), QLatin1StringView("#073642"), QLatin1StringView("#586e75"), QLatin1StringView("#268bd2"), QLatin1StringView("#93a1a1")}},
    {QLatin1StringView("high_contrast_dark"), {}, QLatin1StringView("High Contrast Dark"), ThemePolarity::Dark, true,
     {QLatin1StringView("#000000"), QLatin1StringView("#121212"), QLatin1StringView("#6fc3df"), QLatin1StringView("#3794ff"), QLatin1StringView("#ffffff")}},
    {QLatin1StringView("terminal_amber"), {}, QLatin1StringView("Terminal Amber"), ThemePolarity::Dark, false,
     {QLatin1StringView("#17120a"), QLatin1StringView("#221a0f"), QLatin1StringView("#47351d"), QLatin1StringView("#ffb000"), QLatin1StringView("#f5d79b")}},
    {QLatin1StringView("github_light"), {}, QLatin1StringView("GitHub Light (Light)"), ThemePolarity::Light, false,
     {QLatin1StringView("#ffffff"), QLatin1StringView("#f6f8fa"), QLatin1StringView("#d0d7de"), QLatin1StringView("#0969da"), QLatin1StringView("#1f2328")}},
    {QLatin1StringView("paper_nord"), {}, QLatin1StringView("Paper Nord (Light)"), ThemePolarity::Light, false,
     {QLatin1StringView("#eceff4"), QLatin1StringView("#e5e9f0"), QLatin1StringView("#d8dee9"), QLatin1StringView("#5e81ac"), QLatin1StringView("#2e3440")}},
    {QLatin1StringView("high_contrast_light"), {}, QLatin1StringView("High Contrast Light (Light)"), ThemePolarity::Light, true,
     {QLatin1StringView("#ffffff"), QLatin1StringView("#e6e6e6"), QLatin1StringView("#0f4a85"), QLatin1StringView("#005fb8"), QLatin1StringView("#000000")}},
};

const ThemeDescriptor* findThemeDescriptor(const QString& normalizedId) {
    for (const auto& d : kThemeCatalog) {
        if (normalizedId == d.id || (!d.alias.isEmpty() && normalizedId == d.alias)) {
            return &d;
        }
    }
    if (normalizedId.startsWith(QStringLiteral("light"))) {
        return findThemeDescriptor(QStringLiteral("daylight_light"));
    }
    if (normalizedId.contains(QStringLiteral("teal"))) {
        return findThemeDescriptor(QStringLiteral("dark_teal"));
    }
    return nullptr;
}

}  // namespace

QStringList ThemeManager::availableThemeIds() const {
    QStringList ids;
    for (const auto& d : kThemeCatalog) {
        if (d.inCatalog) ids.append(QString::fromLatin1(d.id.data(), d.id.size()));
    }
    for (const auto& imported : ThemeImporter::loadGlobalThemes()) {
        if (!ids.contains(imported.id)) ids.append(imported.id);
    }
    return ids;
}

bool ThemeManager::isLightTheme(const QString& themeId) {
    const QString id = themeId.trimmed().toLower();
    if (const ThemeDescriptor* d = findThemeDescriptor(id)) {
        return d->polarity == ThemePolarity::Light;
    }
    if (const auto imported = ThemeImporter::findGlobalTheme(id); imported.has_value()) {
        return !imported->isDark;
    }
    if (id.contains(QStringLiteral("dark"))) return false;
    return id.contains(QStringLiteral("light")) || id.contains(QStringLiteral("latte")) ||
           id.contains(QStringLiteral("paper")) || id.contains(QStringLiteral("daylight"));
}

QList<ThemeManager::ThemeMetadata> ThemeManager::availableThemeMetadata() const {
    QList<ThemeMetadata> list;
    const QStringList ids = availableThemeIds();
    list.reserve(ids.size());
    for (const QString& id : ids) {
        list.push_back(ThemeMetadata{id, themeDisplayName(id), themeSwatchColors(id), !isLightTheme(id)});
    }
    return list;
}

QString ThemeManager::themeDisplayName(const QString& themeId) {
    const QString id = themeId.trimmed().toLower();
    if (const ThemeDescriptor* d = findThemeDescriptor(id)) {
        return QString::fromLatin1(d->displayName.data(), d->displayName.size());
    }
    if (const auto imported = ThemeImporter::findGlobalTheme(id); imported.has_value()) {
        return imported->displayName;
    }
    return QStringLiteral("GridLock Slate");
}

QStringList ThemeManager::defaultThemeSwatchColors(const QString& themeId) {
    const QString id = themeId.trimmed().toLower();
    if (const auto imported = ThemeImporter::findGlobalTheme(id);
        imported.has_value() && imported->swatches.size() >= 5) {
        return imported->swatches.mid(0, 5);
    }
    const ThemeDescriptor* d = findThemeDescriptor(id);
    if (!d) d = &kThemeCatalog[0];
    return {QString::fromLatin1(d->swatches[0].data(), d->swatches[0].size()),
            QString::fromLatin1(d->swatches[1].data(), d->swatches[1].size()),
            QString::fromLatin1(d->swatches[2].data(), d->swatches[2].size()),
            QString::fromLatin1(d->swatches[3].data(), d->swatches[3].size()),
            QString::fromLatin1(d->swatches[4].data(), d->swatches[4].size())};
}

QStringList ThemeManager::themeSwatchColors(const QString& themeId) {
    const QString id = themeId.trimmed().toLower();
    QStringList out = defaultThemeSwatchColors(id);
    const QStringList overrides =
        gridlock::core::ConfigManager::instance().customThemeSwatchOverrides(id);
    for (int i = 0; i < 5 && i < overrides.size(); ++i) {
        const QString ov = overrides[i].trimmed();
        if (!ov.isEmpty()) {
            const QColor c(ov);
            if (c.isValid()) out[i] = c.name(QColor::HexRgb).toLower();
        }
    }
    return out;
}

ThemeManager::ThemePalette ThemeManager::paletteForTheme(const QString& themeId) {
    const QString id = themeId.trimmed().toLower();
    const QStringList sw = themeSwatchColors(id);
    ThemePalette p;
    if (sw.size() >= 5) {
        p.canvasHex = sw[0];
        p.headerHex = sw[1];
        p.borderHex = sw[2];
        p.accentHex = sw[3];
        p.textHex = sw[4];
    } else {
        p.canvasHex = QStringLiteral("#16181d");
        p.headerHex = QStringLiteral("#21252b");
        p.borderHex = QStringLiteral("#282c34");
        p.accentHex = QStringLiteral("#528bff");
        p.textHex = QStringLiteral("#d7dae0");
    }
    p.isDark = !isLightTheme(id);
    auto blendHex = [](const QColor& a, const QColor& b, double t) -> QString {
        return QColor::fromRgbF(
                   a.redF() * (1.0 - t) + b.redF() * t,
                   a.greenF() * (1.0 - t) + b.greenF() * t,
                   a.blueF() * (1.0 - t) + b.blueF() * t)
            .name();
    };
    const QColor rawCanvas(p.canvasHex);
    const QColor rawHeader(p.headerHex);
    const QColor rawAccent(p.accentHex);
    const QColor rawText(p.textHex);
    p.surfaceHex = p.isDark ? rawHeader.lighter(110).name() : blendHex(rawCanvas, rawHeader, 0.50);
    p.inputHex = p.isDark ? rawCanvas.darker(108).name() : blendHex(rawCanvas, QColor(0xff, 0xff, 0xff), 0.45);
    p.hoverHex = p.isDark ? rawHeader.lighter(120).name() : rawHeader.darker(106).name();
    p.selectionBgHex = p.isDark ? QStringLiteral("#264f78") : blendHex(rawCanvas, rawAccent, 0.16);
    p.selectionTextHex = p.isDark ? QStringLiteral("#ffffff") : p.accentHex;
    p.mutedTextHex = p.isDark ? QStringLiteral("#8b949e") : blendHex(rawText, rawCanvas, 0.30);
    p.disabledBgHex = p.isDark ? rawCanvas.darker(110).name() : p.headerHex;
    p.disabledTextHex = p.isDark ? QStringLiteral("#5c6370") : blendHex(rawText, rawCanvas, 0.52);
    p.successHex = p.isDark ? QStringLiteral("#4ec9b0") : QStringLiteral("#0f766e");
    p.successBgHex = p.isDark ? QStringLiteral("#1b2a2f") : QStringLiteral("#e6f4f1");
    p.warningHex = p.isDark ? QStringLiteral("#e5c07b") : QStringLiteral("#9a6700");
    p.warningBgHex = p.isDark ? QStringLiteral("#2f291e") : QStringLiteral("#fff8c5");
    p.errorHex = p.isDark ? QStringLiteral("#ff4d4f") : QStringLiteral("#b42318");
    p.errorBgHex = p.isDark ? QStringLiteral("#331c1f") : QStringLiteral("#feeceb");
    p.infoHex = p.isDark ? QStringLiteral("#61afef") : QStringLiteral("#0969da");
    p.contrastDarkTextHex = (id == QStringLiteral("high_contrast_dark"))
                                ? QStringLiteral("#000000")
                                : QStringLiteral("#16181d");
    p.contrastLightTextHex = QStringLiteral("#ffffff");
    if (id == QStringLiteral("high_contrast_dark")) {
        p.surfaceHex = QStringLiteral("#1a1a1a");
        p.hoverHex = QStringLiteral("#262626");
        p.mutedTextHex = QStringLiteral("#d4d4d4");
        p.disabledTextHex = QStringLiteral("#8a8a8a");
    } else if (id == QStringLiteral("high_contrast_light")) {
        p.mutedTextHex = QStringLiteral("#1f2328");
        p.selectionBgHex = QStringLiteral("#cce5ff");
        p.selectionTextHex = QStringLiteral("#000000");
    } else if (const auto imported = ThemeImporter::findGlobalTheme(id); imported.has_value()) {
        if (!imported->selectionBgHex.isEmpty()) {
            p.selectionBgHex = imported->selectionBgHex;
        }
        if (!imported->errorHex.isEmpty()) {
            p.errorHex = imported->errorHex;
        }
    }
    const QColor canvasCol(p.canvasHex);
    const QColor headerCol(p.headerHex);
    const QColor surfaceCol(p.surfaceHex);
    const QColor selBgCol(p.selectionBgHex);
    p.textHex = ensureContrastAgainstPair(QColor(p.textHex), canvasCol, headerCol, 4.6, p.isDark);
    p.textHex = ensureContrastAgainstPair(QColor(p.textHex), surfaceCol, headerCol, 4.6, p.isDark);
    p.mutedTextHex = ensureContrastAgainstPair(QColor(p.mutedTextHex), canvasCol, headerCol, 4.6, p.isDark);
    p.mutedTextHex = ensureContrastAgainstPair(QColor(p.mutedTextHex), surfaceCol, headerCol, 4.6, p.isDark);
    const bool selTowardLight = ThemePalette::wcagRelativeLuminance(selBgCol) <= 0.179;
    p.selectionTextHex = ensureContrastAgainstPair(QColor(p.selectionTextHex), selBgCol, selBgCol, 4.55, selTowardLight);
    p.altRowHex = p.isDark ? QColor(p.canvasHex).lighter(115).name() : QColor(p.canvasHex).darker(104).name();
    p.accentTextHex = p.contrastTextFor(p.accentHex);
    return p;
}

}  // namespace gridlock::core::managers
