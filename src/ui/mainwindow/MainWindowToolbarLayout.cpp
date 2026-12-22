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
  const QColor runFg(m_runAction && !m_runAction->isEnabled() ? pal.disabledTextHex : pal.accentTextHex);
  const QColor recFg(pal.errorHex);
  auto actFg = [&](const QAction* act) { return (act && !act->isEnabled()) ? disFg : fg; };
  auto faRole = [](QStringView kind, const QColor& col) {
    return gridlock::core::ThemeManager::iconForRole(kind, col);
  };
  if (m_runAction) m_runAction->setIcon(faRole(m_debugSessionActive ? u"running" : u"run", runFg));
  if (m_continueAction) m_continueAction->setIcon(faRole(u"continue", actFg(m_continueAction)));
  if (m_stepOverAction) m_stepOverAction->setIcon(faRole(u"step_over", actFg(m_stepOverAction)));
  if (m_stepIntoAction) m_stepIntoAction->setIcon(faRole(u"step_into", actFg(m_stepIntoAction)));
  if (m_stepOutAction) m_stepOutAction->setIcon(faRole(u"step_out", actFg(m_stepOutAction)));
  if (m_runToCursorAction) m_runToCursorAction->setIcon(faRole(u"run_to_cursor", actFg(m_runToCursorAction)));
  if (m_pauseAction) m_pauseAction->setIcon(faRole(u"pause", actFg(m_pauseAction)));
  if (m_pauseAllAction) m_pauseAllAction->setIcon(faRole(u"pause_all", actFg(m_pauseAllAction)));
  if (m_stopAction) m_stopAction->setIcon(faRole(u"stop", actFg(m_stopAction)));
  if (m_zenModeAction) m_zenModeAction->setIcon(faRole(u"zen_mode", actFg(m_zenModeAction)));
  auto syncExecBtnIcon = [&](const QString& objName, QStringView iconKind, const QAction* srcAct) {
    if (auto* btn = findChild<QToolButton*>(objName)) {
      btn->setIcon(faRole(iconKind, actFg(srcAct)));
      btn->setIconSize(execIconSz);
    }
  };
  syncExecBtnIcon(QStringLiteral("toolbarStepOverBtn"), u"step_over", m_stepOverAction);
  syncExecBtnIcon(QStringLiteral("toolbarStepIntoBtn"), u"step_into", m_stepIntoAction);
  syncExecBtnIcon(QStringLiteral("toolbarStepOutBtn"), u"step_out", m_stepOutAction);
  syncExecBtnIcon(QStringLiteral("toolbarRunToCursorBtn"), u"run_to_cursor", m_runToCursorAction);
  syncExecBtnIcon(QStringLiteral("toolbarPauseBtn"), u"pause", m_pauseAction);
  syncExecBtnIcon(QStringLiteral("toolbarPauseAllRanksBtn"), u"pause_all", m_pauseAllAction);
  syncExecBtnIcon(QStringLiteral("toolbarStopBtn"), u"stop", m_stopAction);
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
  if (m_windowMinimizeBtn) {
    m_windowMinimizeBtn->setText(QString());
    m_windowMinimizeBtn->setIcon(faRole(u"win_minimize", fg));
    m_windowMinimizeBtn->setIconSize(QSize(12, 12));
    m_windowMinimizeBtn->setStyleSheet(winBtnStyle);
  }
  if (m_windowMaximizeBtn) {
    m_windowMaximizeBtn->setText(QString());
    m_windowMaximizeBtn->setIcon(faRole(isMaximized() ? u"win_restore" : u"win_maximize", fg));
    m_windowMaximizeBtn->setIconSize(QSize(12, 12));
    m_windowMaximizeBtn->setStyleSheet(winBtnStyle);
  }
  if (m_windowCloseBtn) {
    const QColor closeHoverFg(pal.contrastTextFor(pal.errorHex));
    m_windowCloseBtn->setProperty("gl_normal_fg", fg.name());
    m_windowCloseBtn->setProperty("gl_hover_fg", closeHoverFg.name());
    if (!m_windowCloseBtn->property("gl_hover_filter_installed").toBool()) {
      m_windowCloseBtn->setProperty("gl_hover_filter_installed", true);
      m_windowCloseBtn->installEventFilter(new WindowCloseHoverFilter(m_windowCloseBtn));
    }
    m_windowCloseBtn->setText(QString());
    m_windowCloseBtn->setIcon(
        faRole(u"win_close", m_windowCloseBtn->underMouse() ? closeHoverFg : fg));
    m_windowCloseBtn->setIconSize(QSize(12, 12));
    m_windowCloseBtn->setStyleSheet(closeBtnStyle);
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

  if (m_continueAction) {
    m_continueAction->setIconText(tr("Continue"));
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
  if (m_runAction) {
    if (auto* runBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_runAction))) {
      runBtn->setObjectName(QStringLiteral("toolbarRunTargetBtn"));
      configureExecBtn(runBtn, Qt::ToolButtonTextBesideIcon, m_runAction->iconText(), true);
    }
  }
  const Qt::ToolButtonStyle stepStyle = spec.showLabels ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly;
  if (m_continueAction) {
    if (auto* contBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_continueAction))) {
      contBtn->setObjectName(QStringLiteral("toolbarContinueBtn"));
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

  for (QAction* da : m_dynamicToolbarActions) {
    toolbar->removeAction(da);
    delete da;
  }
  m_dynamicToolbarActions.clear();
  for (const QPointer<QWidget>& dw : m_dynamicToolbarWidgets) {
    if (dw) delete dw.data();
  }
  m_dynamicToolbarWidgets.clear();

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
  for (QAction* a : {m_targetSelectorAct, m_launchConfigSelectorAct, m_launchOptionsAct, m_rankCountAct,
                     m_buildSplitAct, m_stepOverTbAct, m_stepIntoTbAct, m_stepOutTbAct, m_runToCursorTbAct, m_asmStepBadgeAct, m_executionScopeAction,
                     m_pauseTbAct, m_pauseAllTbAct, m_stopTbAct, m_recordHistoryAct, m_stepBackTbAct,
                     m_revContinueTbAct, m_navBackTbAct, m_navForwardTbAct, m_searchEverywhereAct, m_seekBarTbAct}) {
    hideWa(a);
  }
  for (QAction* pa : m_perspActs) hideWa(pa);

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
    showAndAddWa(m_targetSelectorAct);
    // Add the launch config selector action without forcing visibility; refreshLaunchConfigSelector()
    // reveals it only when the active workspace defines explicit named launch configurations.
    if (m_launchConfigSelectorAct) tb->addAction(m_launchConfigSelectorAct);
  });
  regSingle(QStringLiteral("config_menu"), [&](QToolBar*) { showAndAddWa(m_launchOptionsAct); });
  regSingle(QStringLiteral("rank_spin"), [&](QToolBar*) { showAndAddWa(m_rankCountAct); });
  regSingle(QStringLiteral("build"), [&](QToolBar*) { showAndAddWa(m_buildSplitAct); });
  regSingle(QStringLiteral("run"), [&](QToolBar* tb) {
    if (m_runAction) tb->addAction(m_runAction);
  });
  regSingle(QStringLiteral("continue"), [&](QToolBar* tb) {
    if (m_executionScopeAction) tb->addAction(m_executionScopeAction);
    if (m_continueAction) tb->addAction(m_continueAction);
  });
  regSingle(QStringLiteral("step_over"), [&](QToolBar*) { showAndAddWa(m_stepOverTbAct); });
  regSingle(QStringLiteral("step_into"), [&](QToolBar*) { showAndAddWa(m_stepIntoTbAct); });
  regSingle(QStringLiteral("step_out"), [&](QToolBar* tb) {
    showAndAddWa(m_stepOutTbAct);
    if (m_asmStepBadgeAct) tb->addAction(m_asmStepBadgeAct);
  });
  regSingle(QStringLiteral("run_to_cursor"), [&](QToolBar*) { showAndAddWa(m_runToCursorTbAct); });
  regSingle(QStringLiteral("pause"), [&](QToolBar* tb) {
    showAndAddWa(m_pauseTbAct);
    if (m_pauseAllTbAct) tb->addAction(m_pauseAllTbAct);
  });
  regSingle(QStringLiteral("stop"), [&](QToolBar*) { showAndAddWa(m_stopTbAct); });
  regSingle(QStringLiteral("record"), [&](QToolBar* tb) {
    showAndAddWa(m_recordHistoryAct);
    if (m_stepBackTbAct) tb->addAction(m_stepBackTbAct);
    if (m_revContinueTbAct) tb->addAction(m_revContinueTbAct);
  });
  regSingle(QStringLiteral("address_nav"), [&](QToolBar* tb) {
    if (m_navBackTbAct) tb->addAction(m_navBackTbAct);
    if (m_navForwardTbAct) tb->addAction(m_navForwardTbAct);
    if (m_seekBarTbAct) tb->addAction(m_seekBarTbAct);
    hasAddressNavInLayout = true;
  });
  regSingle(QStringLiteral("search_everywhere"), [&](QToolBar*) { showAndAddWa(m_searchEverywhereAct); });
  regSingle(QStringLiteral("perspectives"), [&](QToolBar*) {
    for (QAction* pa : m_perspActs) showAndAddWa(pa);
  });
  regSingle(QStringLiteral("open_workspace"), [&](QToolBar* tb) {
    if (auto* openWsAct = findChild<QAction*>(QStringLiteral("file.open_workspace"))) tb->addAction(openWsAct);
  });

  if (m_toolsPluginsMenu) {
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
    registerMenuPluginActions(registerMenuPluginActions, m_toolsPluginsMenu);
  }

  const QStringList effective =
      layout.isEmpty() ? gridlock::core::ConfigManager::defaultToolbarLayout() : layout;
  QSet<QString> insertedSingletons;
  for (int i = 0; i < effective.size(); ++i) {
    const QString tok = canonicalToolbarItemId(effective.at(i));
    if (tok == QStringLiteral("separator")) {
      m_dynamicToolbarActions.append(toolbar->addSeparator());
    } else if (tok == QStringLiteral("spacer")) {
      auto* sp = new QWidget(toolbar);
      sp->setObjectName(QStringLiteral("toolbarFixedSpacer"));
      sp->setFixedSize(24, 26);
      sp->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
      sp->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
      m_dynamicToolbarActions.append(toolbar->addWidget(sp));
      sp->show();
      m_dynamicToolbarWidgets.append(sp);
    } else if (tok == QStringLiteral("flex_spacer")) {
      bool hasVisibleControlAfter = false;
      for (int j = i + 1; j < effective.size(); ++j) {
        const QString nxt = canonicalToolbarItemId(effective.at(j));
        if (registry.contains(nxt) && (nxt != QStringLiteral("perspectives") || !m_perspActs.isEmpty())) {
          hasVisibleControlAfter = true;
          break;
        }
      }
      if (hasVisibleControlAfter) {
        auto* sp = new QWidget(toolbar);
        sp->setObjectName(QStringLiteral("toolbarFlexSpacer"));
        sp->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        sp->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
        m_dynamicToolbarActions.append(toolbar->addWidget(sp));
        sp->show();
        m_dynamicToolbarWidgets.append(sp);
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

  if (auto* runBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_runAction))) {
    runBtn->setObjectName(QStringLiteral("toolbarRunTargetBtn"));
    runBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  }
  if (auto* contBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_continueAction))) {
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
                     (m_workspacePerspective == WorkspacePerspective::Binary);
  for (QAction* binAct : {m_navBackTbAct, m_navForwardTbAct, m_seekBarTbAct}) {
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
