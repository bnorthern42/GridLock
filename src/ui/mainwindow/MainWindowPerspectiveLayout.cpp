/**
 * @file MainWindowPerspectiveLayout.cpp
 * @brief Theme propagation across toolbars, dock headers, and lazy child views for MainWindow.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "MainWindowChromeStyles.hpp"

#include <algorithm>

#include <QApplication>
#include <QComboBox>
#include <QDockWidget>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/BreakpointsDockWidget.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/HierarchyExplorerWidget.hpp"
#include "../docks/ReferencesResultsWidget.hpp"
#include "../docks/git/GitDockWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../views/threads/OsThreadsView.hpp"
#include "../widgets/CaliperReportWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../editor/EditorViewport.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/mpi/MpiCartesianGridWidget.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"

namespace gridlock::ui {

QString MainWindow::currentThemeStyleSignature() {
  auto& tm = gridlock::core::ThemeManager::instance();
  const bool reducedMotion = core::ConfigManager::instance().reducedMotion();
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
  const qreal uiPt = gridlock::core::ThemeManager::uiFont().pointSizeF();
  const qreal codePt = gridlock::core::ThemeManager::codeFont().pointSizeF();
  const QString swatches =
      gridlock::core::ThemeManager::themeSwatchColors(tm.activeThemeId()).join(QLatin1Char(','));
  return QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
      .arg(tm.activeThemeId(), swatches, uiStack, codeStack, QString::number(uiPt, 'g', 4),
           QString::number(codePt, 'g', 4))
      .arg(reducedMotion ? 1 : 0);
}

/** @brief Propagates the active ThemeManager palette across all chrome toolbars, dock headers, and views. */
void MainWindow::propagateThemeToAllWidgets() {
  auto& tm = gridlock::core::ThemeManager::instance();
  const QString themeSig = currentThemeStyleSignature();
  if (m_state->zen.appliedThemeSignature == themeSig) {
    return;
  }
  const bool skipConstructedChildReload =
      m_state->zen.appliedThemeSignature.isEmpty() && !m_state->zen.constructedThemeSignature.isEmpty() &&
      (m_state->zen.constructedThemeSignature == themeSig);
  m_state->zen.appliedThemeSignature = themeSig;
  setProperty("gl_applied_theme_sig", themeSig);
  setProperty("gridlock_applied_theme_gen", static_cast<qulonglong>(tm.themeGeneration()));

  const bool prevUpdatesEnabled = updatesEnabled();
  setUpdatesEnabled(false);
  auto restoreUpdates = qScopeGuard([this, prevUpdatesEnabled]() { setUpdatesEnabled(prevUpdatesEnabled); });

  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const bool isDark = pal.isDark;
  const bool reducedMotion = core::ConfigManager::instance().reducedMotion();
  static const int defaultFlashMs = []() {
    const int cur = QApplication::cursorFlashTime();
    return cur > 0 ? cur : 1000;
  }();
  QApplication::setCursorFlashTime(reducedMotion ? 0 : defaultFlashMs);
  for (auto* vp : findChildren<editor::EditorViewport*>()) {
    if (vp) vp->set_reduced_motion(reducedMotion);
  }
  setDockOptions(reducedMotion ? (dockOptions() & ~QMainWindow::AnimatedDocks)
                               : (dockOptions() | QMainWindow::AnimatedDocks));
  for (Qt::UIEffect eff : {Qt::UI_AnimateMenu, Qt::UI_FadeMenu, Qt::UI_AnimateCombo,
                           Qt::UI_AnimateTooltip, Qt::UI_FadeTooltip, Qt::UI_AnimateToolBox}) {
    QApplication::setEffectEnabled(eff, !reducedMotion);
  }
  for (auto* tv : findChildren<QTreeView*>()) {
    if (tv) tv->setAnimated(!reducedMotion);
  }

  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack(), codeStack = gridlock::core::ThemeManager::codeFontCssStack();
  const qreal uiPt = gridlock::core::ThemeManager::uiFont().pointSizeF(), codePt = gridlock::core::ThemeManager::codeFont().pointSizeF();
  const QString uiPtStr = QString::number(uiPt, 'g', 4), codePtStr = QString::number(codePt, 'g', 4),
                perspPtStr = QString::number((std::max)(8.5, uiPt - 1.0), 'g', 4);
  const QFont uiMetricFont = gridlock::core::ThemeManager::uiFont();
  const QFontMetrics uiFm(uiMetricFont);
  const int tbBtnH = (std::max)(24, uiFm.height() + 8), tbFixedH = (std::max)(26, uiFm.height() + 10),
            tbBarH = (std::max)(28, tbFixedH + 2), tabMinH = (std::max)(22, uiFm.height() + 8),
            bottomCtrlMinH = (std::max)(20, uiFm.height() + 6), hdrBtnPx = (std::max)(18, qRound(uiPt) + 8);
  QFont selFont = uiMetricFont;
  selFont.setItalic(false);
  selFont.setWeight(QFont::Medium);
  const QFontMetrics selFm(selFont);
  const int rankSpinW = (std::max)(80, selFm.horizontalAdvance(QStringLiteral("np: 1024")) + 27);
  const int targetSelW = (std::max)(165, selFm.horizontalAdvance(QStringLiteral("inspection_demo (MPI)")) + 23);
  const int launchCfgW = (std::max)(96, selFm.horizontalAdvance(QStringLiteral("Debug MPI (8)")) + 28);
  const int execScopeW = (std::max)(115, selFm.horizontalAdvance(QStringLiteral("Workers (1..N-1)")) + 15);
  const int seekMinW = (std::max)(60, selFm.horizontalAdvance(QStringLiteral("0x401120")) + 8);
  const int seekMaxW = (std::max)(150, selFm.horizontalAdvance(QStringLiteral("0x00007fff80401120")) + 24);
  QFont perspActiveFont = uiMetricFont;
  perspActiveFont.setPointSizeF((std::max)(8.5, uiPt - 1.0));
  perspActiveFont.setWeight(QFont::DemiBold);
  const QFontMetrics perspFm(perspActiveFont);
  const int perspBtnMinW = (std::max)({perspFm.horizontalAdvance(QStringLiteral("SOURCE")),
                                       perspFm.horizontalAdvance(QStringLiteral("DEBUG")),
                                       perspFm.horizontalAdvance(QStringLiteral("BINARY"))}) + 14;

  if (auto* mainToolBar = findChild<QToolBar*>(QStringLiteral("MainToolbar"))) {
    const QString runCheckedBg = isDark ? QColor(pal.successHex).darker(150).name() : pal.accentHex;
    const QString runCheckedFg = pal.contrastTextFor(runCheckedBg);
    mainToolBar->setMovable(true);
    mainToolBar->setMinimumHeight(mainToolBar->orientation() == Qt::Horizontal ? tbBarH : 0);
    mainToolBar->setMaximumHeight(QWIDGETSIZE_MAX);
    mainToolBar->setIconSize(QSize(12, 12));
    mainToolBar->setStyleSheet(QStringLiteral(
        "QToolBar#MainToolbar { background-color: %1; border-bottom: 1px solid %2; spacing: 1px; padding: 0px 2px; min-height: %15px; font-family: %9; font-size: %13pt; }"
        "QToolBar#MainToolbar::handle { background-color: %2; width: 3px; margin: 4px 1px; border-radius: 1px; }"
        "QToolBar#MainToolbar::separator { background-color: %2; width: 1px; margin: 4px 3px; }"
        "QToolBar#MainToolbar QLabel { background: transparent; color: %3; font-family: %9; font-size: %13pt; font-weight: 500; font-style: normal; padding: 0px 2px; border: none; }"
        "QToolBar#MainToolbar QComboBox { background-color: %4; color: %3; border: 1px solid %2; border-radius: 4px; padding: 0px 5px; margin: 0px; min-height: %16px; font-family: %9; font-size: %13pt; font-weight: 400; }"
        "QToolBar#MainToolbar QSpinBox, #toolbarRankSpin { background-color: %4; color: %3; border: 1px solid %2; border-radius: 4px; padding: 0px 16px 0px 5px; margin: 0px; min-height: %16px; font-family: %9; font-size: %13pt; font-weight: 400; }"
        "QToolBar#MainToolbar QSpinBox::up-button, QToolBar#MainToolbar QSpinBox::down-button { width: 13px; margin-right: 1px; }"
        "QToolBar#MainToolbar QToolButton, QToolBar#MainToolbar QPushButton { background-color: %1; color: %3; border: 1px solid %2; border-radius: 4px; padding: 2px 4px; margin: 0px; min-width: 0px; min-height: %16px; font-family: %9; font-size: %13pt; font-weight: 400; text-transform: none; }"
        "QToolBar#MainToolbar QToolButton[popupMode=\"1\"], QToolBar#MainToolbar QToolButton[popupMode=\"2\"] { padding: 2px 20px 2px 5px; }"
        "QToolBar#MainToolbar QToolButton::menu-button { width: 16px; border-left: 1px solid %2; subcontrol-origin: padding; subcontrol-position: top right; }"
        "QToolBar#MainToolbar QToolButton::menu-arrow { width: 10px; height: 10px; }"
        "QToolBar#MainToolbar QToolButton::menu-indicator { subcontrol-origin: padding; subcontrol-position: center right; right: 5px; }"
        "QToolBar#MainToolbar QToolButton#toolbarStepOverBtn, QToolBar#MainToolbar QToolButton#toolbarStepOutBtn, "
        "QToolBar#MainToolbar QToolButton#toolbarRunToCursorBtn, "
        "QToolBar#MainToolbar QToolButton#toolbarPauseBtn, QToolBar#MainToolbar QToolButton#toolbarPauseAllRanksBtn, "
        "QToolBar#MainToolbar QToolButton#toolbarStopBtn, QToolBar#MainToolbar QPushButton#toolbarRecordHistoryBtn { padding: 2px 4px; }"
        "QToolBar#MainToolbar QPushButton#toolbarSearchEverywhereBtn { min-width: 0px; min-height: %16px; padding: 2px 6px; }"
        "QToolBar#MainToolbar QPushButton#navBackButton, QToolBar#MainToolbar QPushButton#navForwardButton { padding: 2px 4px; font-weight: 400; }"
        "QToolBar#MainToolbar QPushButton#perspectiveSourceBtn, QToolBar#MainToolbar QPushButton#perspectiveDebugBtn, "
        "QToolBar#MainToolbar QPushButton#perspectiveBinaryBtn { "
        "background-color: %1; color: %17; border: 1px solid %2; border-radius: 3px; padding: 2px 6px; margin: 0px; min-width: %18px; "
        "font-family: %9; font-size: %14pt; font-weight: 400; min-height: %16px; text-transform: none; }"
        "QToolBar#MainToolbar QPushButton#perspectiveSourceBtn:hover, QToolBar#MainToolbar QPushButton#perspectiveDebugBtn:hover, "
        "QToolBar#MainToolbar QPushButton#perspectiveBinaryBtn:hover { background-color: %2; color: %3; border: 1px solid %5; }"
        "QToolBar#MainToolbar QPushButton#perspectiveSourceBtn:checked, QToolBar#MainToolbar QPushButton#perspectiveDebugBtn:checked, "
        "QToolBar#MainToolbar QPushButton#perspectiveBinaryBtn:checked { background-color: %5; color: %10; border: 1px solid %5; font-weight: 600; }"
        "QToolBar#MainToolbar QPushButton#perspectiveSourceBtn:focus, QToolBar#MainToolbar QPushButton#perspectiveDebugBtn:focus, "
        "QToolBar#MainToolbar QPushButton#perspectiveBinaryBtn:focus { border: 1.5px solid %5; outline: none; }"
        "QToolBar#MainToolbar QToolButton:hover:enabled, QToolBar#MainToolbar QPushButton:hover:enabled { background-color: %2; border: 1px solid %5; color: %3; }"
        "QToolBar#MainToolbar QToolButton:pressed:enabled, QToolBar#MainToolbar QPushButton:pressed:enabled { background-color: %4; border: 1px solid %5; }"
        "QToolBar#MainToolbar QToolButton:checked, QToolBar#MainToolbar QPushButton:checked { background-color: %6; color: %8; border: 1px solid %5; font-weight: 600; }"
        "QToolBar#MainToolbar QToolButton:focus, QToolBar#MainToolbar QPushButton:focus, QToolBar#MainToolbar QComboBox:focus, "
        "QToolBar#MainToolbar QSpinBox:focus, #toolbarRankSpin:focus { border: 1.5px solid %5; outline: none; }"
        "QToolBar#MainToolbar QToolButton:disabled, QToolBar#MainToolbar QPushButton:disabled { background-color: %1; color: %7; border: 1px solid %2; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn { background-color: %5; color: %10; border: 1px solid %5; padding: 2px 7px; font-weight: 600; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn:hover:enabled { background-color: %5; color: %10; border: 1px solid %3; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn:focus { border: 1.5px solid %3; outline: none; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn:checked { background-color: %11; color: %12; border: 1px solid %5; font-weight: 600; }"
        "QToolBar#MainToolbar QToolButton#toolbarRunTargetBtn:disabled { background-color: %2; color: %7; border: 1px solid %2; }"
        "QToolBar#MainToolbar QToolButton[execSize=\"compact\"] { padding: 1px 3px; }"
        "QToolBar#MainToolbar QToolButton[execSize=\"standard\"] { padding: 2px 4px; }"
        "QToolBar#MainToolbar QToolButton[execSize=\"large\"] { padding: 3px 7px; }"
        "QToolBar#MainToolbar QToolButton[popupMode=\"1\"][execSize=\"compact\"] { padding: 1px 19px 1px 4px; }"
        "QToolBar#MainToolbar QToolButton[popupMode=\"1\"][execSize=\"standard\"] { padding: 2px 20px 2px 5px; }"
        "QToolBar#MainToolbar QToolButton[popupMode=\"1\"][execSize=\"large\"] { padding: 3px 23px 3px 8px; }")
        .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex,
             isDark ? pal.successBgHex : pal.accentHex, pal.disabledTextHex,
             isDark ? pal.contrastLightTextHex : pal.accentTextHex, uiStack)
        .arg(pal.accentTextHex, runCheckedBg, runCheckedFg, uiPtStr, perspPtStr)
        .arg(tbBarH).arg(tbBtnH).arg(pal.mutedTextHex).arg(perspBtnMinW));
    for (QToolButton* btn : mainToolBar->findChildren<QToolButton*>()) { btn->setFixedHeight(tbFixedH); btn->setAttribute(Qt::WA_AlwaysShowToolTips, true); }
    for (QPushButton* btn : mainToolBar->findChildren<QPushButton*>()) {
      btn->setFixedHeight(tbFixedH);
      btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
    }
    if (m_state->chrome.rankCountSpin) { m_state->chrome.rankCountSpin->setFont(selFont); m_state->chrome.rankCountSpin->setFixedSize(rankSpinW, tbFixedH); }
    if (m_state->chrome.targetSelector) { m_state->chrome.targetSelector->setFont(selFont); m_state->chrome.targetSelector->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed); m_state->chrome.targetSelector->setFixedSize(targetSelW, tbFixedH); }
    if (m_state->chrome.launchConfigSelector) { m_state->chrome.launchConfigSelector->setFont(selFont); m_state->chrome.launchConfigSelector->setFixedSize(launchCfgW, tbFixedH); }
    if (m_state->chrome.executionScopeCombo) { m_state->chrome.executionScopeCombo->setFont(selFont); m_state->chrome.executionScopeCombo->setFixedSize(execScopeW, tbFixedH); }
    if (m_state->chrome.runAction) if (QWidget* runBtn = mainToolBar->widgetForAction(m_state->chrome.runAction)) { runBtn->setObjectName(QStringLiteral("toolbarRunTargetBtn")); runBtn->setFixedHeight(tbFixedH); }
    applyExecutionToolbarStyle();
    if (QLayout* tbLay = mainToolBar->layout()) { tbLay->invalidate(); tbLay->activate(); }
  }

  const int navBarH = DynamicAddressRibbonFilter::ribbonBarHeight();
  if (auto* navToolBar = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"))) {
    navToolBar->setMovable(true);
    navToolBar->setMinimumHeight(navBarH + 2);
    navToolBar->setMaximumHeight(QWIDGETSIZE_MAX);
    navToolBar->setStyleSheet(QStringLiteral("QToolBar#AddressNavToolbar { background-color: %1; border-bottom: 1px solid %2; padding: 0px; margin: 0px; } QToolBar#AddressNavToolbar::handle { background-color: %2; width: 4px; margin: 3px 2px; border-radius: 1px; }").arg(pal.headerHex, pal.borderHex));
  }
  if (m_state->chrome.addressNavBar) {
    m_state->chrome.addressNavBar->setMinimumHeight(navBarH);
    m_state->chrome.addressNavBar->setMaximumHeight(QWIDGETSIZE_MAX);
    QPalette np = m_state->chrome.addressNavBar->palette();
    np.setColor(QPalette::Window, QColor(pal.headerHex));
    np.setColor(QPalette::WindowText, QColor(pal.textHex));
    m_state->chrome.addressNavBar->setPalette(np);
    m_state->chrome.addressNavBar->setStyleSheet(QStringLiteral("#addressNavBar { background-color: %1; color: %2; border-bottom: 1px solid %3; } #addressNavBar:focus { border: 1.5px solid %4; outline: none; }").arg(pal.headerHex, pal.textHex, pal.borderHex, pal.accentHex));
    m_state->chrome.addressNavBar->update();
  }

  for (QPushButton* btn : {m_state->chrome.navBackBtn, m_state->chrome.navForwardBtn}) {
    if (btn && !btn->styleSheet().isEmpty()) btn->setStyleSheet(QString());
  }
  if (m_state->chrome.seekBar) {
    m_state->chrome.seekBar->setFont(selFont);
    m_state->chrome.seekBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_state->chrome.seekBar->setMinimumWidth(seekMinW);
    m_state->chrome.seekBar->setMaximumWidth(seekMaxW);
    m_state->chrome.seekBar->setFixedHeight(tbFixedH);
    m_state->chrome.seekBar->setStyleSheet(QStringLiteral(
        "QLineEdit#cutterSeekBar { background-color: %1; color: %2; border: 1px solid %3; border-radius: 3px; padding: 0px 5px; margin: 0px; font-size: %5pt; } "
        "QLineEdit#cutterSeekBar:focus { border: 1.5px solid %4; outline: none; }")
                                 .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.accentHex, uiPtStr));
  }

  for (QPushButton* btn : {m_state->chrome.perspSourceBtn, m_state->chrome.perspDebugBtn, m_state->chrome.perspBinaryBtn}) {
    if (btn && !btn->styleSheet().isEmpty()) btn->setStyleSheet(QString());
  }
  if (m_state->chrome.bottomToolRail) {
    m_state->chrome.bottomToolRail->setStyleSheet(chrome_styles::bottomToolRailStyle(pal));
  }
  refreshBottomRailIcons();
  refreshDockPanelMenuIcons();
  if (auto* launchPanel = findChild<QWidget*>(QStringLiteral("toolbarLaunchOptionsPanel"))) {
    launchPanel->setStyleSheet(chrome_styles::toolbarLaunchOptionsPanelStyle(pal, uiStack, uiPtStr));
  }
  if (m_state->chrome.asmStepBadge) {
    m_state->chrome.asmStepBadge->setStyleSheet(chrome_styles::toolbarAsmStepBadgeStyle(pal, codeStack, perspPtStr));
  }
  if (auto* restartBanner = findChild<QFrame*>(QStringLiteral("mainWindowPluginRestartBanner"))) {
    restartBanner->setStyleSheet(chrome_styles::pluginRestartBannerStyle(pal, uiStack, uiPtStr));
  }
  updateVimStatusIndicator();
  if (m_state->chrome.bottomTabs) {
    m_state->chrome.bottomTabs->setStyleSheet(QStringLiteral(
        "QTabWidget#BottomConsoleTabs::pane { border: 0px; margin: 0px; padding: 0px; background-color: %1; } "
        "QTabWidget#BottomConsoleTabs > QTabBar { background-color: %2; border-bottom: 1px solid %3; font-family: %6; font-size: %8pt; } "
        "QTabWidget#BottomConsoleTabs > QTabBar::tab { background-color: %2; color: %12; padding: 3px 10px; min-height: %10px; border-right: 1px solid %3; border-bottom: 1px solid %3; font-family: %6; font-size: %8pt; font-weight: 400; text-transform: none; } "
        "QTabWidget#BottomConsoleTabs > QTabBar::tab:selected { background-color: %1; color: %4; border-bottom: 2px solid %5; font-weight: 600; } "
        "QTabWidget#BottomConsoleTabs > QTabBar::tab:hover:!selected { background-color: %3; color: %4; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QLineEdit, QTabWidget#BottomConsoleTabs > QStackedWidget QComboBox, QTabWidget#BottomConsoleTabs > QStackedWidget QSpinBox, QTabWidget#BottomConsoleTabs > QStackedWidget QDoubleSpinBox { background-color: %1; color: %4; border: 1px solid %3; border-radius: 3px; padding: 0px 6px 2px 6px; min-height: %11px; font-family: %6; font-size: %8pt; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QSpinBox, QTabWidget#BottomConsoleTabs > QStackedWidget QDoubleSpinBox { padding: 0px 24px 2px 8px; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QLineEdit:focus, QTabWidget#BottomConsoleTabs > QStackedWidget QComboBox:focus, QTabWidget#BottomConsoleTabs > QStackedWidget QSpinBox:focus, QTabWidget#BottomConsoleTabs > QStackedWidget QDoubleSpinBox:focus { border: 1.5px solid %5; outline: none; background-color: %1; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QSpinBox QLineEdit, QTabWidget#BottomConsoleTabs > QStackedWidget QDoubleSpinBox QLineEdit { background: transparent; border: none; border-radius: 0px; padding: 0px 0px 0px 6px; margin: 0px; min-height: 0px; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QComboBox QLineEdit { background: transparent; border: none; border-radius: 0px; padding: 0px; margin: 0px; min-height: 0px; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QPushButton { background-color: %2; color: %4; border: 1px solid %3; border-radius: 3px; padding: 1px 8px; min-height: %11px; font-family: %6; font-size: %8pt; font-weight: 400; text-transform: none; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QPushButton:hover { background-color: %3; border: 1px solid %5; color: %4; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QPushButton:checked { border: 1px solid %5; font-weight: 600; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QPushButton:focus, QTabWidget#BottomConsoleTabs > QStackedWidget QToolButton:focus { border: 1.5px solid %5; outline: none; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QCheckBox { color: %4; font-family: %6; font-size: %8pt; font-weight: 400; spacing: 5px; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QListWidget { background-color: %1; color: %4; border: none; font-family: %6; font-size: %8pt; } "
        "QTabWidget#BottomConsoleTabs > QStackedWidget QPlainTextEdit, QTabWidget#BottomConsoleTabs > QStackedWidget QTextEdit, QTabWidget#BottomConsoleTabs > QStackedWidget QTextBrowser { background-color: %1; color: %4; border: none; font-family: %7; font-size: %9pt; }")
        .arg(pal.canvasHex, pal.headerHex, pal.borderHex, pal.textHex, pal.accentHex, uiStack, codeStack, uiPtStr, codePtStr)
        .arg(tabMinH).arg(bottomCtrlMinH).arg(pal.mutedTextHex));
  }
  const QString dockHeaderStyle = chrome_styles::customDockHeaderStyle(pal, uiStack, uiPtStr, hdrBtnPx);
  for (auto* dock : findChildren<QDockWidget*>()) {
    if (dock && dock->titleBarWidget() && dock->titleBarWidget()->objectName() == QStringLiteral("customDockHeader")) {
      QWidget* header = dock->titleBarWidget();
      header->setStyleSheet(dockHeaderStyle);
      if (auto* titleLabel = header->findChild<QLabel*>()) {
        titleLabel->ensurePolished();
        QFont titleFont = titleLabel->font();
        titleFont.setPointSizeF(uiPt);
        titleFont.setWeight(QFont::Bold);
        const int minHeaderWidth = (std::max)(150, QFontMetrics(titleFont).horizontalAdvance(titleLabel->text()) + 2 * hdrBtnPx + 20);
        header->setMinimumWidth(minHeaderWidth);
        dock->setMinimumWidth(minHeaderWidth);
      }
    }
  }
  const QString dockTabStyle = QStringLiteral(
      "QTabBar { background-color: %1; border-bottom: 1px solid %2; font-family: %6; font-size: %7pt; } "
      "QTabBar::tab, QTabBar::tab:top, QTabBar::tab:bottom { background-color: %1; color: %9; padding: 3px 9px; margin: 0px; min-height: %8px; border-right: 1px solid %2; font-family: %6; font-size: %7pt; font-weight: 400; text-transform: none; } "
      "QTabBar::tab:selected { background-color: %4; color: %3; border-bottom: 2px solid %5; font-weight: 600; } "
      "QTabBar::tab:hover:!selected { background-color: %2; color: %3; } "
      "QTabBar QToolButton { background-color: %1; color: %3; border: 1px solid %2; width: 16px; padding: 0px; }")
      .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex, uiStack, uiPtStr)
      .arg(tabMinH).arg(pal.mutedTextHex);
  for (auto* tb : findChildren<QTabBar*>()) {
    tb->setUsesScrollButtons(true); tb->setElideMode(Qt::ElideNone); tb->setExpanding(false);
    if (tb->parentWidget() == this) tb->setStyleSheet(dockTabStyle);
  }
  if (m_state->chrome.watchCommCombo) m_state->chrome.watchCommCombo->setMinimumHeight(bottomCtrlMinH);
  if (m_state->chrome.serverRackCommCombo) m_state->chrome.serverRackCommCombo->setMinimumHeight(bottomCtrlMinH);
  if (!skipConstructedChildReload) {
    auto deferOrReload = [](auto* widget) {
      if (!widget) return;
      using WidgetT = std::remove_pointer_t<decltype(widget)>;
      const QPointer<WidgetT> guarded(widget);
      gridlock::core::ThemeManager::syncOrDeferTheme(widget, [guarded]() {
        if (guarded) {
          guarded->reloadStyle();
        }
      });
    };
    deferOrReload(m_state->chrome.variablesDockWidget);
    deferOrReload(m_state->chrome.callStackDockWidget);
    deferOrReload(m_state->chrome.breakpointsDockWidget);
    deferOrReload(m_state->chrome.buildDiagnosticsDock);
    deferOrReload(m_state->chrome.codeDiagnosticsPanel);
    deferOrReload(m_state->chrome.findInFilesDock);
    deferOrReload(m_state->chrome.memView);
    deferOrReload(m_state->chrome.differentialGrid);
    deferOrReload(m_state->chrome.serverRackView);
    deferOrReload(m_state->chrome.serverRackCartGrid);
    deferOrReload(m_state->chrome.rackCollectiveWidget);
    deferOrReload(m_state->chrome.disassemblyView);
    if (m_state->chrome.editorTabManager) {
      m_state->chrome.editorTabManager->rehighlightAllTabs();
    } else if (SourceCodeView* sv = sourceCodeView()) {
      deferOrReload(sv);
    }
    deferOrReload(m_state->chrome.projectExplorerWidget);
    deferOrReload(m_state->chrome.symbolsDockWidget);
    deferOrReload(m_state->chrome.hierarchyExplorerWidget);
    deferOrReload(m_state->chrome.referencesResultsWidget);
    deferOrReload(m_state->chrome.gdbConsoleWidget);
    deferOrReload(m_state->chrome.expressionEvaluatorWidget);
    deferOrReload(m_state->chrome.mpiDiagnosticsWidget);
    deferOrReload(m_state->chrome.openMpInspectorWidget);
    deferOrReload(m_state->chrome.osThreadsView);
    deferOrReload(m_state->chrome.caliperReportWidget);
    deferOrReload(m_state->chrome.referenceManualWidget);
    deferOrReload(m_state->chrome.terminalDock);
    deferOrReload(m_state->chrome.gitDockWidget);
    if (m_state->chrome.spackManager) {
      const QPointer<QWidget> spackGuarded(m_state->chrome.spackManager);
      gridlock::core::ThemeManager::syncOrDeferTheme(
          m_state->chrome.spackManager, [spackGuarded, pal, uiStack, codeStack, uiPtStr, codePtStr]() {
            if (!spackGuarded) return;
            spackGuarded->setStyleSheet(
                chrome_styles::hpcConsoleDockStyle(pal, uiStack, codeStack, uiPtStr, codePtStr));
          });
    }
  }
  if (m_state->chrome.statusGitBranchLabel) {
    const QColor infoFg = isDark ? QColor(pal.infoHex).lighter(108) : QColor(pal.infoHex).darker(125);
    m_state->chrome.statusGitBranchLabel->setStyleSheet(QStringLiteral(
        "QLabel#cutterStatusGitBranch { color: %1; background: transparent; border-left: 1px solid %2; "
        "padding: 0px 8px; font-family: %3; font-size: %4pt; font-weight: 600; }")
                                              .arg(infoFg.name(), pal.borderHex, uiStack, uiPtStr));
  }
  updateCodeDiagnosticsUi();
  syncDockHeaderVisibility();
}

/** @brief Verifies that all chrome toolbars, ribbons, and dock headers align with the active theme. */
bool MainWindow::areAllChromeToolbarsAndDockHeadersThemeAligned() const {
  if (!gridlock::core::ThemeManager::instance().isDarkMode()) {
    if (auto* mtb = findChild<QToolBar*>(QStringLiteral("MainToolbar"))) {
      const QString ss = mtb->styleSheet();
      if (ss.contains(QStringLiteral("#16181d"), Qt::CaseInsensitive) || ss.contains(QStringLiteral("#1b1e24"), Qt::CaseInsensitive) || ss.contains(QStringLiteral("#1e2228"), Qt::CaseInsensitive)) return false;
    }
    if (m_state->chrome.bottomToolRail) {
      const QString ss = m_state->chrome.bottomToolRail->styleSheet();
      if (ss.contains(QStringLiteral("#181a1f"), Qt::CaseInsensitive) || ss.contains(QStringLiteral("#16181d"), Qt::CaseInsensitive)) return false;
    }
    for (auto* dock : findChildren<QDockWidget*>()) {
      if (dock && dock->titleBarWidget()) {
        const QString ss = dock->titleBarWidget()->styleSheet();
        if (ss.contains(QStringLiteral("#1e222a"), Qt::CaseInsensitive) || ss.contains(QStringLiteral("#16181d"), Qt::CaseInsensitive)) return false;
      }
    }
  }
  return true;
}

}  // namespace gridlock::ui
