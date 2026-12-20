/**
 * @file MainWindowChromeStyles.hpp
 * @brief Shared ThemeManager-backed QSS builders for MainWindow chrome widgets.
 */

#pragma once

#include "../../core/managers/ThemeManager.hpp"

#include <QFontMetrics>
#include <QString>

#include <algorithm>

namespace gridlock::ui::chrome_styles {

inline QString bottomToolRailStyle(const core::ThemeManager::ThemePalette& pal, int railBtnPx = 0) {
  const int btnPx = (railBtnPx > 0)
                        ? railBtnPx
                        : (std::max)(28, QFontMetrics(core::ThemeManager::uiFont()).height() + 12);
  return QStringLiteral(
             "#bottomToolWindowRail { background-color: %1; border-right: 1px solid %2; } "
             "#bottomToolWindowRail QToolButton { background-color: transparent; color: %3; "
             "border: 1px solid transparent; border-radius: 4px; min-width: %7px; max-width: %7px; "
             "min-height: %7px; max-height: %7px; padding: 2px; margin: 0px; } "
             "#bottomToolWindowRail QToolButton:hover { background-color: %4; color: %5; border: 1px solid %2; } "
             "#bottomToolWindowRail QToolButton:checked { background-color: %4; color: %6; "
             "border: 1px solid %6; border-left: 2px solid %6; } "
             "#bottomToolWindowRail QToolButton:focus { border: 1.5px solid %6; outline: none; }")
      .arg(pal.headerHex, pal.borderHex, pal.mutedTextHex, pal.canvasHex, pal.textHex, pal.accentHex)
      .arg(btnPx);
}

inline QString toolbarLaunchOptionsPanelStyle(const core::ThemeManager::ThemePalette& pal,
                                              const QString& uiStack, const QString& uiPtStr) {
  return QStringLiteral(
             "QWidget#toolbarLaunchOptionsPanel, QWidget#toolbarLaunchOptionsPanel QLabel, "
             "QWidget#toolbarLaunchOptionsPanel QCheckBox { background: %1; color: %2; font-family: %6; font-size: %7pt; } "
             "QWidget#toolbarLaunchOptionsPanel QLineEdit { background: %3; color: %2; border: 1px solid %4; "
             "border-radius: 3px; padding: 2px 6px; min-height: 22px; font-family: %6; font-size: %7pt; } "
             "QWidget#toolbarLaunchOptionsPanel QPushButton { background: %5; color: %2; border: 1px solid %4; "
             "border-radius: 3px; padding: 2px 8px; min-height: 22px; font-family: %6; font-size: %7pt; } "
             "QWidget#toolbarLaunchOptionsPanel QCheckBox { spacing: 6px; }")
      .arg(pal.headerHex, pal.textHex, pal.inputHex, pal.borderHex, pal.surfaceHex, uiStack, uiPtStr);
}

inline QString toolbarAsmStepBadgeStyle(const core::ThemeManager::ThemePalette& pal,
                                        const QString& codeStack, const QString& badgePtStr) {
  return QStringLiteral(
             "QLabel#toolbarAsmStepBadge { background-color: %1; color: %2; border: 1px solid %3; "
             "border-radius: 3px; padding: 1px 5px; font-family: %4; font-size: %5pt; font-weight: 700; }")
      .arg(pal.surfaceHex, pal.infoHex, pal.borderHex, codeStack, badgePtStr);
}

inline QString pluginRestartBannerStyle(const core::ThemeManager::ThemePalette& pal,
                                        const QString& uiStack, const QString& uiPtStr) {
  return QStringLiteral(
             "QFrame#mainWindowPluginRestartBanner { background-color: %1; border: 1px solid %2; border-radius: 4px; } "
             "QFrame#mainWindowPluginRestartBanner QLabel { color: %3; background: transparent; "
             "font-family: %6; font-size: %7pt; font-weight: 600; } "
             "QFrame#mainWindowPluginRestartBanner QPushButton { background-color: %4; color: %3; "
             "border: 1px solid %5; border-radius: 3px; padding: 0px 8px; font-family: %6; font-size: %7pt; }")
      .arg(pal.warningBgHex, pal.warningHex, pal.textHex, pal.surfaceHex, pal.borderHex, uiStack, uiPtStr);
}

inline QString customDockHeaderStyle(const core::ThemeManager::ThemePalette& pal,
                                     const QString& uiStack, const QString& uiPtStr, int hdrBtnPx) {
  return QStringLiteral(
             "#customDockHeader { background-color: %1; border-bottom: 1px solid %2; font-family: %4; } "
             "#customDockHeader[collapsed=\"true\"] { background-color: transparent; border: none; margin: 0px; padding: 0px; } "
             "#customDockHeader QLabel { color: %3; font-family: %4; font-size: %5pt; font-weight: 700; padding-left: 4px; } "
             "#dockFloatBtn, #dockCloseBtn { background-color: transparent; color: %3; border: none; "
             "font-family: %4; font-size: %5pt; font-weight: 700; min-width: %6px; max-width: %6px; "
             "min-height: %6px; max-height: %6px; padding: 0px; } "
             "#dockFloatBtn:hover, #dockCloseBtn:hover { background: %2; color: %3; border-radius: 2px; } "
             "#dockFloatBtn:focus, #dockCloseBtn:focus, #dockMoveBtn:focus { border: 1.5px solid %7; outline: none; border-radius: 2px; } "
             "#dockMoveBtn { background-color: %8; color: %3; border: 1px solid %2; border-radius: 3px; "
             "font-family: %4; font-size: %5pt; font-weight: 600; min-height: %6px; max-height: %6px; padding: 0px 15px 0px 5px; } "
             "#dockMoveBtn:hover, #dockMoveBtn:open { background-color: %9; border-color: %7; color: %3; } "
             "#dockMoveBtn::menu-indicator { subcontrol-origin: padding; subcontrol-position: right center; right: 3px; }")
      .arg(pal.headerHex, pal.borderHex, pal.textHex, uiStack, uiPtStr)
      .arg(hdrBtnPx)
      .arg(pal.accentHex, pal.surfaceHex, pal.hoverHex);
}

inline QString hpcConsoleDockStyle(const core::ThemeManager::ThemePalette& pal,
                                   const QString& uiStack, const QString& codeStack,
                                   const QString& uiPtStr, const QString& codePtStr) {
  return QStringLiteral(
             "#HpcConsoleDock { background-color: %1; font-family: %5; } "
             "#HpcConsoleDock QLabel { color: %2; font-family: %5; font-size: %7pt; font-weight: 700; padding: 0px 4px; } "
             "#HpcConsoleDock QTableWidget { background-color: %3; alternate-background-color: %1; color: %2; "
             "border: none; border-top: 1px solid %4; border-bottom: 1px solid %4; font-family: %5; font-size: %7pt; padding: 2px 4px; } "
             "#HpcConsoleDock QTextBrowser, #HpcConsoleDock QPlainTextEdit { background-color: %3; alternate-background-color: %1; "
             "color: %2; border: none; border-top: 1px solid %4; border-bottom: 1px solid %4; font-family: %6; font-size: %8pt; padding: 2px 4px; }")
      .arg(pal.headerHex, pal.textHex, pal.canvasHex, pal.borderHex, uiStack, codeStack, uiPtStr, codePtStr);
}

}  // namespace gridlock::ui::chrome_styles
