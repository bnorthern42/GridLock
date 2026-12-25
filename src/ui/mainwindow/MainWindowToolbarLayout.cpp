/**
 * @file MainWindowToolbarLayout.cpp
 * @brief Dynamic `#MainToolbar` layout reconstruction, token canonicalization, and icon/button styling.
 *
 * Implements `syncMainToolbarButtonMetrics`, `MainWindow::refreshToolbarIcons`,
 * `MainWindow::applyExecutionToolbarStyle`, and `MainWindow::rebuildToolbarFromLayout`,
 * keeping `#MainToolbar` item ordering, spacers, execution button sizing, and plugin toolbar
 * actions synchronized with `ConfigManager::toolbarLayout()`.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include <algorithm>
#include <functional>

#include <QAction>
#include <QApplication>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QHash>
#include <QLayout>
#include <QMenu>
#include <QPushButton>
#include <QSet>
#include <QStyle>
#include <QToolBar>
#include <QToolButton>
#include <QWidgetAction>

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

namespace {

/** @brief Registry descriptor binding a canonical toolbar layout token to an insertion callback. */
struct ToolbarActionEntry {
  QString id;
  bool isSingleton = true;
  std::function<void(QToolBar*)> insert;
};

/**
 * @brief Normalizes legacy and command-ID toolbar layout tokens into canonical toolbar item IDs.
 * @param raw Raw token from `ConfigManager::toolbarLayout()`.
 * @return Canonical item identifier (preserving `pluginCmd_*`, `pluginMenuAct_*`, and `plugin:*` tokens).
 */
QString canonicalToolbarItemId(const QString& raw) {
  const QString t = raw.trimmed();
  const QString low = t.toLower();
  static const QHash<QString, QString> kAliases = {
      {QStringLiteral("build.target_selector"), QStringLiteral("target_selector")},
      {QStringLiteral("build.launch_options"), QStringLiteral("config_menu")},
      {QStringLiteral("mpi.rank_spin"), QStringLiteral("rank_spin")},
      {QStringLiteral("build.target"), QStringLiteral("build")},
      {QStringLiteral("debug.start"), QStringLiteral("run")},
      {QStringLiteral("debug.continue"), QStringLiteral("continue")},
      {QStringLiteral("debug.step_over"), QStringLiteral("step_over")},
      {QStringLiteral("debug.step_into"), QStringLiteral("step_into")},
      {QStringLiteral("debug.step_out"), QStringLiteral("step_out")},
      {QStringLiteral("debug.run_to_cursor"), QStringLiteral("run_to_cursor")},
      {QStringLiteral("debug.pause"), QStringLiteral("pause")},
      {QStringLiteral("debug.stop"), QStringLiteral("stop")},
      {QStringLiteral("debug.record"), QStringLiteral("record")},
      {QStringLiteral("nav.address_bar"), QStringLiteral("address_nav")},
      {QStringLiteral("nav.search_everywhere"), QStringLiteral("search_everywhere")},
      {QStringLiteral("view.perspectives"), QStringLiteral("perspectives")},
      {QStringLiteral("file.open_workspace"), QStringLiteral("open_workspace")},
  };
  if (kAliases.contains(low)) return kAliases.value(low);
  if (t.startsWith(QStringLiteral("pluginCmd_")) || t.startsWith(QStringLiteral("pluginMenuAct_")) ||
      t.startsWith(QStringLiteral("plugin:"))) {
    return t;
  }
  return low;
}

class WindowCloseHoverFilter final : public QObject {
 public:
  explicit WindowCloseHoverFilter(QToolButton* btn) : QObject(btn), m_btn(btn) {}
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == m_btn && m_btn) {
      if (event->type() == QEvent::Enter) {
        const QColor hfg(m_btn->property("gl_hover_fg").toString());
        m_btn->setIcon(gridlock::core::ThemeManager::iconForRole(u"win_close", hfg.isValid() ? hfg : QColor(Qt::white)));
      } else if (event->type() == QEvent::Leave) {
        const QColor nfg(m_btn->property("gl_normal_fg").toString());
        if (nfg.isValid()) m_btn->setIcon(gridlock::core::ThemeManager::iconForRole(u"win_close", nfg));
      }
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  QToolButton* m_btn = nullptr;
};

struct ExecutionButtonSpec {
  QString sizeKey;
  bool showLabels = false;
  int iconPx = 18;
  int btnHeight = 28;
  int hPad = 6;
};

ExecutionButtonSpec activeExecutionButtonSpec() {
  const auto& cfg = gridlock::core::ConfigManager::instance();
  const QString sz = cfg.executionButtonSize();
  const int fmH = QFontMetrics(gridlock::core::ThemeManager::uiFont()).height();
  ExecutionButtonSpec spec;
  spec.showLabels = cfg.showExecutionButtonLabels();
  if (sz == QLatin1String("compact")) {
    spec.sizeKey = QStringLiteral("compact");
    spec.iconPx = 14;
    spec.btnHeight = (std::max)(24, fmH + 6);
    spec.hPad = 3;
  } else if (sz == QLatin1String("large")) {
    spec.sizeKey = QStringLiteral("large");
    spec.iconPx = 22;
    spec.btnHeight = (std::max)(34, fmH + 14);
    spec.hPad = 7;
  } else {
    spec.sizeKey = QStringLiteral("standard");
    spec.iconPx = 18;
    spec.btnHeight = (std::max)(28, fmH + 10);
    spec.hPad = 4;
  }
  return spec;
}

bool isExecutionToolbarButtonName(const QString& obj) {
  return obj == QLatin1String("toolbarBuildSplitBtn") ||
         obj == QLatin1String("toolbarRunTargetBtn") ||
         obj == QLatin1String("toolbarContinueBtn") ||
         obj == QLatin1String("toolbarPauseBtn") ||
         obj == QLatin1String("toolbarPauseAllRanksBtn") ||
         obj == QLatin1String("toolbarStopBtn") ||
         obj == QLatin1String("toolbarStepOverBtn") ||
         obj == QLatin1String("toolbarStepIntoBtn") ||
         obj == QLatin1String("toolbarStepOutBtn") ||
         obj == QLatin1String("toolbarRunToCursorBtn");
}

}  // namespace

/**
 * @brief Ensures `#MainToolbar` buttons use natural `QStyle::sizeFromContents()` sizing driven by QSS padding.
 */
void syncMainToolbarButtonMetrics(QToolBar* toolbar) {
  if (!toolbar) return;
  for (QToolButton* btn : toolbar->findChildren<QToolButton*>()) {
    if (!btn || btn->objectName() == QLatin1String("qt_toolbar_ext_button")) continue;
    if (isExecutionToolbarButtonName(btn->objectName())) {
      btn->updateGeometry();
      continue;
    }
    if (!btn->icon().isNull() && btn->iconSize().width() > 12) {
      btn->setIconSize(QSize(12, 12));
    }
    btn->setMinimumWidth(0);
    btn->setMaximumWidth(QWIDGETSIZE_MAX);
    btn->updateGeometry();
  }
  for (QPushButton* btn : toolbar->findChildren<QPushButton*>()) {
    if (!btn) continue;
    btn->setMinimumWidth(0);
    btn->setMaximumWidth(QWIDGETSIZE_MAX);
    btn->updateGeometry();
  }
}

/** @brief Re-renders all `#MainToolbar` HiDPI vector icons using the active theme's contrast tokens. */
void MainWindow::refreshToolbarIcons() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const ExecutionButtonSpec spec = activeExecutionButtonSpec();
  const QSize execIconSz(spec.iconPx, spec.iconPx);
  const QColor fg(pal.textHex);
  const QColor disFg(pal.disabledTextHex);
  const QColor runFg(m_state->chrome.runAction && !m_state->chrome.runAction->isEnabled() ? pal.disabledTextHex : pal.accentTextHex);
  const QColor recFg(pal.errorHex);
  auto actFg = [&](const QAction* act) { return (act && !act->isEnabled()) ? disFg : fg; };
  auto faRole = [](QStringView kind, const QColor& col) {
    return gridlock::core::ThemeManager::iconForRole(kind, col);
  };
  if (m_state->chrome.runAction) m_state->chrome.runAction->setIcon(faRole(m_state->debug.debugSessionActive ? u"running" : u"run", runFg));
  if (m_state->chrome.continueAction) m_state->chrome.continueAction->setIcon(faRole(u"continue", actFg(m_state->chrome.continueAction)));
  if (m_state->chrome.stepOverAction) m_state->chrome.stepOverAction->setIcon(faRole(u"step_over", actFg(m_state->chrome.stepOverAction)));
  if (m_state->chrome.stepIntoAction) m_state->chrome.stepIntoAction->setIcon(faRole(u"step_into", actFg(m_state->chrome.stepIntoAction)));
  if (m_state->chrome.stepOutAction) m_state->chrome.stepOutAction->setIcon(faRole(u"step_out", actFg(m_state->chrome.stepOutAction)));
  if (m_state->chrome.runToCursorAction) m_state->chrome.runToCursorAction->setIcon(faRole(u"run_to_cursor", actFg(m_state->chrome.runToCursorAction)));
  if (m_state->chrome.pauseAction) m_state->chrome.pauseAction->setIcon(faRole(u"pause", actFg(m_state->chrome.pauseAction)));
  if (m_state->chrome.pauseAllAction) m_state->chrome.pauseAllAction->setIcon(faRole(u"pause_all", actFg(m_state->chrome.pauseAllAction)));
  if (m_state->chrome.stopAction) m_state->chrome.stopAction->setIcon(faRole(u"stop", actFg(m_state->chrome.stopAction)));
  if (m_state->chrome.zenModeAction) m_state->chrome.zenModeAction->setIcon(faRole(u"zen_mode", actFg(m_state->chrome.zenModeAction)));
  auto syncExecBtnIcon = [&](const QString& objName, QStringView iconKind, const QAction* srcAct) {
    if (auto* btn = findChild<QToolButton*>(objName)) {
      btn->setIcon(faRole(iconKind, actFg(srcAct)));
      btn->setIconSize(execIconSz);
    }
  };
  syncExecBtnIcon(QStringLiteral("toolbarStepOverBtn"), u"step_over", m_state->chrome.stepOverAction);
  syncExecBtnIcon(QStringLiteral("toolbarStepIntoBtn"), u"step_into", m_state->chrome.stepIntoAction);
  syncExecBtnIcon(QStringLiteral("toolbarStepOutBtn"), u"step_out", m_state->chrome.stepOutAction);
  syncExecBtnIcon(QStringLiteral("toolbarRunToCursorBtn"), u"run_to_cursor", m_state->chrome.runToCursorAction);
  syncExecBtnIcon(QStringLiteral("toolbarPauseBtn"), u"pause", m_state->chrome.pauseAction);
  syncExecBtnIcon(QStringLiteral("toolbarPauseAllRanksBtn"), u"pause_all", m_state->chrome.pauseAllAction);
  syncExecBtnIcon(QStringLiteral("toolbarStopBtn"), u"stop", m_state->chrome.stopAction);
  if (auto* recBtn = findChild<QPushButton*>(QStringLiteral("toolbarRecordHistoryBtn"))) {
    recBtn->setIcon(faRole(u"record", recBtn->isChecked() ? recFg : fg));
    recBtn->setIconSize(QSize(12, 12));
  }
  if (auto* sbBtn = findChild<QPushButton*>(QStringLiteral("toolbarStepBackBtn"))) {
    sbBtn->setIcon(faRole(u"step_back", fg)); sbBtn->setIconSize(QSize(12, 12));
  }
  if (auto* rcBtn = findChild<QPushButton*>(QStringLiteral("toolbarReverseContinueBtn"))) {
    rcBtn->setIcon(faRole(u"reverse_continue", fg)); rcBtn->setIconSize(QSize(12, 12));
  }
  if (auto* searchBtn = findChild<QPushButton*>(QStringLiteral("toolbarSearchEverywhereBtn"))) {
    searchBtn->setIcon(faRole(u"search", fg)); searchBtn->setIconSize(QSize(16, 16));
  }
  const QString winBtnStyle = QStringLiteral(
      "QToolButton { background: transparent; border: none; border-radius: 3px; padding: 0px; } "
      "QToolButton:hover { background: %1; } "
      "QToolButton:focus { border: 1.5px solid %2; outline: none; }").arg(pal.hoverHex, pal.accentHex);
  const QString closeBtnStyle = QStringLiteral(
      "QToolButton { background: transparent; border: none; border-radius: 3px; padding: 0px; } "
      "QToolButton:hover { background: %1; } "
      "QToolButton:focus { border: 1.5px solid %2; outline: none; }").arg(pal.errorHex, pal.accentHex);
  if (m_state->chrome.windowMinimizeBtn) {
    m_state->chrome.windowMinimizeBtn->setText(QString());
    m_state->chrome.windowMinimizeBtn->setIcon(faRole(u"win_minimize", fg));
    m_state->chrome.windowMinimizeBtn->setIconSize(QSize(12, 12));
    m_state->chrome.windowMinimizeBtn->setStyleSheet(winBtnStyle);
  }
  if (m_state->chrome.windowMaximizeBtn) {
    m_state->chrome.windowMaximizeBtn->setText(QString());
    m_state->chrome.windowMaximizeBtn->setIcon(faRole(isMaximized() ? u"win_restore" : u"win_maximize", fg));
    m_state->chrome.windowMaximizeBtn->setIconSize(QSize(12, 12));
    m_state->chrome.windowMaximizeBtn->setStyleSheet(winBtnStyle);
  }
  if (m_state->chrome.windowCloseBtn) {
    const QColor closeHoverFg(pal.contrastTextFor(pal.errorHex));
    m_state->chrome.windowCloseBtn->setProperty("gl_normal_fg", fg.name());
    m_state->chrome.windowCloseBtn->setProperty("gl_hover_fg", closeHoverFg.name());
    if (!m_state->chrome.windowCloseBtn->property("gl_hover_filter_installed").toBool()) {
      m_state->chrome.windowCloseBtn->setProperty("gl_hover_filter_installed", true);
      m_state->chrome.windowCloseBtn->installEventFilter(new WindowCloseHoverFilter(m_state->chrome.windowCloseBtn));
    }
    m_state->chrome.windowCloseBtn->setText(QString());
    m_state->chrome.windowCloseBtn->setIcon(
        faRole(u"win_close", m_state->chrome.windowCloseBtn->underMouse() ? closeHoverFg : fg));
    m_state->chrome.windowCloseBtn->setIconSize(QSize(12, 12));
    m_state->chrome.windowCloseBtn->setStyleSheet(closeBtnStyle);
  }
}

/** @brief Applies live label visibility, scaled icon sizes, and zero-elision geometry to Execution & Stepping buttons. */
void MainWindow::applyExecutionToolbarStyle() {
  auto* toolbar = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
  if (!toolbar) return;

  const ExecutionButtonSpec spec = activeExecutionButtonSpec();
  const QSize iconSz(spec.iconPx, spec.iconPx);
  QFont btnFont = gridlock::core::ThemeManager::uiFont();
  btnFont.setWeight(QFont::DemiBold);
  const QFontMetrics fm(btnFont);

  if (m_state->chrome.continueAction) {
    m_state->chrome.continueAction->setIconText(tr("Continue"));
  }

  auto configureExecBtn = [&](QToolButton* btn, Qt::ToolButtonStyle style, const QString& label, bool hasIcon) {
    if (!btn) return;
    if (btn->property("execSize").toString() != spec.sizeKey) {
      btn->setProperty("execSize", spec.sizeKey);
      if (btn->style()) {
        btn->style()->unpolish(btn);
        btn->style()->polish(btn);
      }
    }
    btn->setToolButtonStyle(style);
    if (!btn->defaultAction()) {
      btn->setText(label);
    }
    if (hasIcon) {
      btn->setIconSize(iconSz);
    }
    btn->setFixedHeight(spec.btnHeight);
    const QString shownText = (style == Qt::ToolButtonIconOnly) ? QString()
                              : (!label.isEmpty() ? label : btn->text());
    if (shownText.isEmpty()) {
      btn->setMinimumWidth(0);
    } else {
      const int textW = fm.horizontalAdvance(shownText);
      const int iconW = hasIcon ? (spec.iconPx + 4) : 0;
      const int menuArrowW = (btn->popupMode() == QToolButton::MenuButtonPopup) ? 16 : 0;
      const int neededW = textW + iconW + menuArrowW + (2 * spec.hPad) + 6;
      btn->setMinimumWidth(neededW);
    }
    btn->setMaximumWidth(QWIDGETSIZE_MAX);
    btn->updateGeometry();
  };

  if (auto* buildBtn = findChild<QToolButton*>(QStringLiteral("toolbarBuildSplitBtn"))) {
    configureExecBtn(buildBtn, Qt::ToolButtonTextOnly, buildBtn->text(), false);
  }
  if (m_state->chrome.runAction) {
    if (auto* runBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_state->chrome.runAction))) {
      runBtn->setObjectName(QStringLiteral("toolbarRunTargetBtn"));
      configureExecBtn(runBtn, Qt::ToolButtonTextBesideIcon, m_state->chrome.runAction->iconText(), true);
    }
  }
  const Qt::ToolButtonStyle stepStyle = spec.showLabels ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly;
  if (m_state->chrome.continueAction) {
    if (auto* contBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_state->chrome.continueAction))) {
      contBtn->setObjectName(QStringLiteral("toolbarContinueBtn"));
      if (contBtn->accessibleName().isEmpty()) {
        contBtn->setAccessibleName(tr("Continue"));
      }
      configureExecBtn(contBtn, stepStyle, spec.showLabels ? tr("Continue") : QString(), true);
    }
  }
  configureExecBtn(findChild<QToolButton*>(QStringLiteral("toolbarPauseBtn")), stepStyle,
                   spec.showLabels ? tr("Pause") : QString(), true);
  configureExecBtn(findChild<QToolButton*>(QStringLiteral("toolbarPauseAllRanksBtn")), stepStyle,
                   spec.showLabels ? tr("Pause All") : QString(), true);
  configureExecBtn(findChild<QToolButton*>(QStringLiteral("toolbarStopBtn")), stepStyle,
                   spec.showLabels ? tr("Stop") : QString(), true);
  configureExecBtn(findChild<QToolButton*>(QStringLiteral("toolbarStepOverBtn")), stepStyle,
                   spec.showLabels ? tr("Step Over") : QString(), true);
  configureExecBtn(findChild<QToolButton*>(QStringLiteral("toolbarStepIntoBtn")), stepStyle,
                   spec.showLabels ? tr("Step Into") : QString(), true);
  configureExecBtn(findChild<QToolButton*>(QStringLiteral("toolbarStepOutBtn")), stepStyle,
                   spec.showLabels ? tr("Step Out") : QString(), true);
  configureExecBtn(findChild<QToolButton*>(QStringLiteral("toolbarRunToCursorBtn")), stepStyle,
                   spec.showLabels ? tr("Run to Cursor") : QString(), true);

  refreshToolbarIcons();
  syncMainToolbarButtonMetrics(toolbar);
  if (toolbar->orientation() == Qt::Horizontal) {
    const int baseBarH = (std::max)(28, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 12);
    toolbar->setMinimumHeight((std::max)(baseBarH, spec.btnHeight + 4));
  }
  if (QLayout* tbLay = toolbar->layout()) {
    tbLay->invalidate();
    tbLay->activate();
  }
  QApplication::sendPostedEvents(toolbar, QEvent::LayoutRequest);
}

/** @brief Rebuilds `#MainToolbar` item ordering, visibility, spacers, and separators from @p layout. */
void MainWindow::rebuildToolbarFromLayout(const QStringList& layout) {
  auto* toolbar = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
  if (!toolbar) return;
  setProperty("gl_toolbar_rebuild_count", property("gl_toolbar_rebuild_count").toInt() + 1);

  for (QAction* da : m_state->chrome.dynamicToolbarActions) {
    toolbar->removeAction(da);
    delete da;
  }
  m_state->chrome.dynamicToolbarActions.clear();
  for (const QPointer<QWidget>& dw : m_state->chrome.dynamicToolbarWidgets) {
    if (dw) delete dw.data();
  }
  m_state->chrome.dynamicToolbarWidgets.clear();

  for (QAction* act : toolbar->actions()) {
    toolbar->removeAction(act);
    if (act && act->isSeparator() && act->parent() == toolbar) delete act;
  }
  toolbar->clear();

  auto hideWa = [toolbar](QAction* a) {
    if (auto* wa = qobject_cast<QWidgetAction*>(a)) {
      wa->setVisible(false);
      if (QWidget* w = wa->defaultWidget()) {
        if (w->parentWidget() != toolbar) w->setParent(toolbar);
        w->hide();
      }
    }
  };
  for (QAction* a : {m_state->chrome.targetSelectorAct, m_state->chrome.launchConfigSelectorAct, m_state->chrome.launchOptionsAct, m_state->chrome.rankCountAct,
                     m_state->chrome.buildSplitAct, m_state->chrome.stepOverTbAct, m_state->chrome.stepIntoTbAct, m_state->chrome.stepOutTbAct, m_state->chrome.runToCursorTbAct, m_state->chrome.asmStepBadgeAct, m_state->chrome.executionScopeAction,
                     m_state->chrome.pauseTbAct, m_state->chrome.pauseAllTbAct, m_state->chrome.stopTbAct, m_state->chrome.recordHistoryAct, m_state->chrome.stepBackTbAct,
                     m_state->chrome.revContinueTbAct, m_state->chrome.navBackTbAct, m_state->chrome.navForwardTbAct, m_state->chrome.searchEverywhereAct, m_state->chrome.seekBarTbAct}) {
    hideWa(a);
  }
  for (QAction* pa : m_state->chrome.perspActs) hideWa(pa);

  auto showAndAddWa = [toolbar](QAction* a) {
    if (!a) return;
    toolbar->addAction(a);
    a->setVisible(true);
    if (auto* wa = qobject_cast<QWidgetAction*>(a); wa && wa->defaultWidget()) wa->defaultWidget()->show();
  };

  bool hasAddressNavInLayout = false;
  QHash<QString, ToolbarActionEntry> registry;
  auto regSingle = [&](const QString& id, std::function<void(QToolBar*)> fn) {
    registry.insert(id, ToolbarActionEntry{id, true, std::move(fn)});
  };

  regSingle(QStringLiteral("target_selector"), [&](QToolBar* tb) {
    showAndAddWa(m_state->chrome.targetSelectorAct);
    // Add the launch config selector action without forcing visibility; refreshLaunchConfigSelector()
    // reveals it only when the active workspace defines explicit named launch configurations.
    if (m_state->chrome.launchConfigSelectorAct) tb->addAction(m_state->chrome.launchConfigSelectorAct);
  });
  regSingle(QStringLiteral("config_menu"), [&](QToolBar*) { showAndAddWa(m_state->chrome.launchOptionsAct); });
  regSingle(QStringLiteral("rank_spin"), [&](QToolBar*) { showAndAddWa(m_state->chrome.rankCountAct); });
  regSingle(QStringLiteral("build"), [&](QToolBar*) { showAndAddWa(m_state->chrome.buildSplitAct); });
  regSingle(QStringLiteral("run"), [&](QToolBar* tb) {
    if (m_state->chrome.runAction) tb->addAction(m_state->chrome.runAction);
  });
  regSingle(QStringLiteral("continue"), [&](QToolBar* tb) {
    if (m_state->chrome.executionScopeAction) tb->addAction(m_state->chrome.executionScopeAction);
    if (m_state->chrome.continueAction) tb->addAction(m_state->chrome.continueAction);
  });
  regSingle(QStringLiteral("step_over"), [&](QToolBar*) { showAndAddWa(m_state->chrome.stepOverTbAct); });
  regSingle(QStringLiteral("step_into"), [&](QToolBar*) { showAndAddWa(m_state->chrome.stepIntoTbAct); });
  regSingle(QStringLiteral("step_out"), [&](QToolBar* tb) {
    showAndAddWa(m_state->chrome.stepOutTbAct);
    if (m_state->chrome.asmStepBadgeAct) tb->addAction(m_state->chrome.asmStepBadgeAct);
  });
  regSingle(QStringLiteral("run_to_cursor"), [&](QToolBar*) { showAndAddWa(m_state->chrome.runToCursorTbAct); });
  regSingle(QStringLiteral("pause"), [&](QToolBar* tb) {
    showAndAddWa(m_state->chrome.pauseTbAct);
    if (m_state->chrome.pauseAllTbAct) tb->addAction(m_state->chrome.pauseAllTbAct);
  });
  regSingle(QStringLiteral("stop"), [&](QToolBar*) { showAndAddWa(m_state->chrome.stopTbAct); });
  regSingle(QStringLiteral("record"), [&](QToolBar* tb) {
    showAndAddWa(m_state->chrome.recordHistoryAct);
    if (m_state->chrome.stepBackTbAct) tb->addAction(m_state->chrome.stepBackTbAct);
    if (m_state->chrome.revContinueTbAct) tb->addAction(m_state->chrome.revContinueTbAct);
  });
  regSingle(QStringLiteral("address_nav"), [&](QToolBar* tb) {
    if (m_state->chrome.navBackTbAct) tb->addAction(m_state->chrome.navBackTbAct);
    if (m_state->chrome.navForwardTbAct) tb->addAction(m_state->chrome.navForwardTbAct);
    if (m_state->chrome.seekBarTbAct) tb->addAction(m_state->chrome.seekBarTbAct);
    hasAddressNavInLayout = true;
  });
  regSingle(QStringLiteral("search_everywhere"), [&](QToolBar*) { showAndAddWa(m_state->chrome.searchEverywhereAct); });
  regSingle(QStringLiteral("perspectives"), [&](QToolBar*) {
    for (QAction* pa : m_state->chrome.perspActs) showAndAddWa(pa);
  });
  regSingle(QStringLiteral("open_workspace"), [&](QToolBar* tb) {
    if (auto* openWsAct = findChild<QAction*>(QStringLiteral("file.open_workspace"))) tb->addAction(openWsAct);
  });

  if (m_state->chrome.toolsPluginsMenu) {
    auto registerMenuPluginActions = [&](const auto& self, QMenu* menu) -> void {
      if (!menu) return;
      for (QAction* act : menu->actions()) {
        if (!act) continue;
        if (QMenu* sub = act->menu()) {
          self(self, sub);
          continue;
        }
        const QString obj = act->objectName();
        if (obj.startsWith(QStringLiteral("pluginCmd_")) || obj.startsWith(QStringLiteral("pluginMenuAct_"))) {
          auto fn = [act](QToolBar* tb) { tb->addAction(act); };
          registry.insert(obj, ToolbarActionEntry{obj, true, fn});
          registry.insert(obj.toLower(), ToolbarActionEntry{obj, true, fn});
          if (const int us = obj.indexOf(QLatin1Char('_')); us > 0) {
            const QString bare = obj.mid(us + 1);
            registry.insert(QStringLiteral("plugin:") + bare, ToolbarActionEntry{obj, true, fn});
            registry.insert(QStringLiteral("plugin:") + bare.toLower(), ToolbarActionEntry{obj, true, fn});
          }
        }
      }
    };
    registerMenuPluginActions(registerMenuPluginActions, m_state->chrome.toolsPluginsMenu);
  }

  const QStringList effective =
      layout.isEmpty() ? gridlock::core::ConfigManager::defaultToolbarLayout() : layout;
  QSet<QString> insertedSingletons;
  for (int i = 0; i < effective.size(); ++i) {
    const QString tok = canonicalToolbarItemId(effective.at(i));
    if (tok == QStringLiteral("separator")) {
      m_state->chrome.dynamicToolbarActions.append(toolbar->addSeparator());
    } else if (tok == QStringLiteral("spacer")) {
      auto* sp = new QWidget(toolbar);
      sp->setObjectName(QStringLiteral("toolbarFixedSpacer"));
      sp->setFixedSize(24, 26);
      sp->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
      sp->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
      m_state->chrome.dynamicToolbarActions.append(toolbar->addWidget(sp));
      sp->show();
      m_state->chrome.dynamicToolbarWidgets.append(sp);
    } else if (tok == QStringLiteral("flex_spacer")) {
      bool hasVisibleControlAfter = false;
      for (int j = i + 1; j < effective.size(); ++j) {
        const QString nxt = canonicalToolbarItemId(effective.at(j));
        if (registry.contains(nxt) && (nxt != QStringLiteral("perspectives") || !m_state->chrome.perspActs.isEmpty())) {
          hasVisibleControlAfter = true;
          break;
        }
      }
      if (hasVisibleControlAfter) {
        auto* sp = new QWidget(toolbar);
        sp->setObjectName(QStringLiteral("toolbarFlexSpacer"));
        sp->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        sp->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
        m_state->chrome.dynamicToolbarActions.append(toolbar->addWidget(sp));
        sp->show();
        m_state->chrome.dynamicToolbarWidgets.append(sp);
      }
    } else if (registry.contains(tok)) {
      const auto& entry = registry[tok];
      if (entry.isSingleton && insertedSingletons.contains(entry.id)) continue;
      if (entry.isSingleton) insertedSingletons.insert(entry.id);
      if (entry.insert) entry.insert(toolbar);
    }
  }

  QApplication::sendPostedEvents(toolbar, QEvent::LayoutRequest);
  if (QLayout* tbLay = toolbar->layout()) {
    tbLay->invalidate();
    tbLay->activate();
  }

  if (auto* runBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_state->chrome.runAction))) {
    runBtn->setObjectName(QStringLiteral("toolbarRunTargetBtn"));
    runBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  }
  if (auto* contBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_state->chrome.continueAction))) {
    contBtn->setObjectName(QStringLiteral("toolbarContinueBtn"));
  }
  const int tbFixedH = (std::max)(26, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 10);
  for (QToolButton* btn : toolbar->findChildren<QToolButton*>()) {
    btn->setFixedHeight(tbFixedH);
    btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
  }
  for (QPushButton* btn : toolbar->findChildren<QPushButton*>()) {
    btn->setFixedHeight(tbFixedH);
    btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
  }

  refreshLaunchConfigSelector();
  updateDebugToolbarState();
  syncExecutionScopeUi();
  applyExecutionToolbarStyle();
  const bool isBin = hasAddressNavInLayout &&
                     (m_state->zen.workspacePerspective == WorkspacePerspective::Binary);
  for (QAction* binAct : {m_state->chrome.navBackTbAct, m_state->chrome.navForwardTbAct, m_state->chrome.seekBarTbAct}) {
    if (!binAct) continue;
    binAct->setVisible(isBin);
    if (auto* wa = qobject_cast<QWidgetAction*>(binAct); wa && wa->defaultWidget()) {
      wa->defaultWidget()->setVisible(isBin);
    }
  }
  if (QLayout* tbLay = toolbar->layout()) {
    tbLay->invalidate();
    tbLay->activate();
  }
  QApplication::sendPostedEvents(toolbar, QEvent::LayoutRequest);
}

}  // namespace gridlock::ui
