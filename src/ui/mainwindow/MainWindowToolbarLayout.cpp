/**
 * @file MainWindowToolbarLayout.cpp
 * @brief Dynamic `#MainToolbar` layout reconstruction, token canonicalization, and View menu registration.
 *
 * Implements `MainWindow::rebuildToolbarFromLayout` and `MainWindow::registerViewMenuToolbarAndDockActions`,
 * keeping `#MainToolbar` item ordering, spacers, plugin toolbar actions, and dock/toolbar toggle menus
 * synchronized with `ConfigManager::toolbarLayout()`.
 */

#include "MainWindow.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include <QActionGroup>
#include <QSettings>

#include <functional>

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QEvent>
#include <QHash>
#include <QLayout>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QStyle>
#include <QToolBar>
#include <QToolButton>
#include <QWidgetAction>

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../EditorTabManager.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../widgets/LazyWidgetHost.hpp"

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
        m_btn->setIcon(makeToolbarVectorIcon(u"win_close", hfg.isValid() ? hfg : QColor(Qt::white)));
      } else if (event->type() == QEvent::Leave) {
        const QColor nfg(m_btn->property("gl_normal_fg").toString());
        if (nfg.isValid()) m_btn->setIcon(makeToolbarVectorIcon(u"win_close", nfg));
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
  if (m_runAction) m_runAction->setIcon(makeToolbarVectorIcon(m_debugSessionActive ? u"running" : u"run", runFg, spec.iconPx));
  if (m_continueAction) m_continueAction->setIcon(makeToolbarVectorIcon(u"continue", actFg(m_continueAction), spec.iconPx));
  if (m_stepOverAction) m_stepOverAction->setIcon(makeToolbarVectorIcon(u"step_over", actFg(m_stepOverAction), spec.iconPx));
  if (m_stepIntoAction) m_stepIntoAction->setIcon(makeToolbarVectorIcon(u"step_into", actFg(m_stepIntoAction), spec.iconPx));
  if (m_stepOutAction) m_stepOutAction->setIcon(makeToolbarVectorIcon(u"step_out", actFg(m_stepOutAction), spec.iconPx));
  if (m_runToCursorAction) m_runToCursorAction->setIcon(makeToolbarVectorIcon(u"run_to_cursor", actFg(m_runToCursorAction), spec.iconPx));
  if (m_pauseAction) m_pauseAction->setIcon(makeToolbarVectorIcon(u"pause", actFg(m_pauseAction), spec.iconPx));
  if (m_pauseAllAction) m_pauseAllAction->setIcon(makeToolbarVectorIcon(u"pause_all", actFg(m_pauseAllAction), spec.iconPx));
  if (m_stopAction) m_stopAction->setIcon(makeToolbarVectorIcon(u"stop", actFg(m_stopAction), spec.iconPx));
  auto syncExecBtnIcon = [&](const QString& objName, QStringView iconKind, const QAction* srcAct) {
    if (auto* btn = findChild<QToolButton*>(objName)) {
      btn->setIcon(makeToolbarVectorIcon(iconKind, actFg(srcAct), spec.iconPx));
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
    recBtn->setIcon(makeToolbarVectorIcon(u"record", recBtn->isChecked() ? recFg : fg));
    recBtn->setIconSize(QSize(12, 12));
  }
  if (auto* sbBtn = findChild<QPushButton*>(QStringLiteral("toolbarStepBackBtn"))) {
    sbBtn->setIcon(makeToolbarVectorIcon(u"step_back", fg)); sbBtn->setIconSize(QSize(12, 12));
  }
  if (auto* rcBtn = findChild<QPushButton*>(QStringLiteral("toolbarReverseContinueBtn"))) {
    rcBtn->setIcon(makeToolbarVectorIcon(u"reverse_continue", fg)); rcBtn->setIconSize(QSize(12, 12));
  }
  if (auto* searchBtn = findChild<QPushButton*>(QStringLiteral("toolbarSearchEverywhereBtn"))) {
    searchBtn->setIcon(makeToolbarVectorIcon(u"search", fg)); searchBtn->setIconSize(QSize(16, 16));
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
    m_windowMinimizeBtn->setIcon(makeToolbarVectorIcon(u"win_minimize", fg));
    m_windowMinimizeBtn->setIconSize(QSize(12, 12));
    m_windowMinimizeBtn->setStyleSheet(winBtnStyle);
  }
  if (m_windowMaximizeBtn) {
    m_windowMaximizeBtn->setText(QString());
    m_windowMaximizeBtn->setIcon(makeToolbarVectorIcon(isMaximized() ? u"win_restore" : u"win_maximize", fg));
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
        makeToolbarVectorIcon(u"win_close", m_windowCloseBtn->underMouse() ? closeHoverFg : fg));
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

/** @brief Populates View menu toolbar/split/dock toggle actions and clears legacy geometry keys. */
void MainWindow::registerViewMenuToolbarAndDockActions() {
  QMenu* viewMenu = m_viewMenu ? m_viewMenu : findChild<QMenu*>(QStringLiteral("menuView"));
  if (!viewMenu && menuBar()) {
    for (QAction* action : menuBar()->actions()) {
      if (action->menu() && (action->menu()->objectName() == QLatin1String("menuView") ||
                             action->text().remove(QLatin1Char('&')).compare(QStringLiteral("View"), Qt::CaseInsensitive) == 0)) {
        viewMenu = action->menu();
        break;
      }
    }
  }
  if (viewMenu) {
    m_viewMenu = viewMenu;
    m_viewMenuCheckBindings.clear();
    connect(viewMenu, &QMenu::aboutToShow, this, &MainWindow::syncViewMenuCheckStates, Qt::UniqueConnection);
    for (QAction* act : viewMenu->actions()) {
      if (act && act->objectName() != QLatin1String("actionCommandPalette")) {
        viewMenu->removeAction(act);
        if (act->parent() == viewMenu) delete act;
      }
    }
    for (const char* subObj : {"menuViewToolbars", "menuViewBottomPanels", "menuViewDocks"}) {
      if (auto* oldSub = viewMenu->findChild<QMenu*>(QString::fromLatin1(subObj), Qt::FindDirectChildrenOnly)) {
        delete oldSub;
      }
    }
    QMenu* toolbarsMenu = viewMenu->addMenu(tr("&Toolbars"));
    toolbarsMenu->setObjectName(QStringLiteral("menuViewToolbars"));
    for (auto* tb : findChildren<QToolBar*>()) {
      tb->setMovable(true);
      toolbarsMenu->addAction(tb->toggleViewAction());
    }
    toolbarsMenu->addSeparator();
    QAction* resetTbAct = toolbarsMenu->addAction(tr("&Reset Toolbars"), this, [this]() {
      gridlock::core::ConfigManager::instance().setToolbarLayout(
          gridlock::core::ConfigManager::defaultToolbarLayout());
      auto* mainTb = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
      auto* navTb = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
      const QList<QToolBar*> allTbs = findChildren<QToolBar*>();
      for (auto* tb : allTbs) removeToolBar(tb);
      if (mainTb) {
        const int tbMinH = (std::max)(28, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 12);
        mainTb->setOrientation(Qt::Horizontal);
        mainTb->setMinimumHeight(tbMinH);
        mainTb->setMaximumHeight(QWIDGETSIZE_MAX);
        addToolBar(Qt::TopToolBarArea, mainTb);
        mainTb->setVisible(true);
      }
      if (navTb) {
        addToolBarBreak(Qt::TopToolBarArea);
        navTb->setOrientation(Qt::Horizontal);
        addToolBar(Qt::TopToolBarArea, navTb);
        navTb->setVisible(m_workspacePerspective == WorkspacePerspective::Binary ||
                          (m_disassemblyView && !static_cast<QWidget*>(m_disassemblyView)->isHidden()));
      }
      for (auto* tb : allTbs) {
        if (tb != mainTb && tb != navTb) {
          addToolBar(Qt::TopToolBarArea, tb);
          tb->setVisible(true);
        }
      }
    });
    resetTbAct->setObjectName(QStringLiteral("actionResetToolbars"));

    QMenu* bottomPanelsMenu = viewMenu->addMenu(tr("Bottom &Panels"));
    bottomPanelsMenu->setObjectName(QStringLiteral("menuViewBottomPanels"));
    connect(bottomPanelsMenu, &QMenu::aboutToShow, this, &MainWindow::syncViewMenuCheckStates, Qt::UniqueConnection);
    if (m_bottomTabs) {
      const QList<std::pair<QString, QString>> panelMnemonicLabels = {
          {QStringLiteral("Build"), tr("&Build")},
          {QStringLiteral("Program Output"), tr("Program &Output")},
          {QStringLiteral("Find in Files"), tr("&Find in Files")},
          {QStringLiteral("GDB Console"), tr("&GDB Console")},
          {QStringLiteral("Memory View"), tr("&Memory View")},
          {QStringLiteral("Evaluator"), tr("&Evaluator")},
          {QStringLiteral("MPI Diagnostics"), tr("MPI &Diagnostics")},
          {QStringLiteral("OpenMP Inspector"), tr("Open&MP Inspector")},
          {QStringLiteral("Package Manager"), tr("&Package Manager")},
          {QStringLiteral("Terminal"), tr("&Terminal")},
          {QStringLiteral("Reference Manual"), tr("&Reference Manual")},
      };
      for (int i = 0; i < m_bottomTabs->count(); ++i) {
        QWidget* page = m_bottomTabs->widget(i);
        if (!page) continue;
        QString label = m_bottomTabs->tabText(i).trimmed();
        for (const auto& [base, withMnem] : panelMnemonicLabels) {
          if (label.startsWith(base, Qt::CaseInsensitive)) {
            label = withMnem;
            break;
          }
        }
        const QString targetObjName = effectiveTabObjectName(page);
        auto isTabActiveFn = [this, targetObjName]() -> bool {
          auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
          if (targetObjName.isEmpty() || !m_bottomTabs || !bottomContainer || !bottomContainer->isVisible()) {
            return false;
          }
          return effectiveTabObjectName(m_bottomTabs->currentWidget()) == targetObjName;
        };
        QAction* pAct = bottomPanelsMenu->addAction(label);
        pAct->setCheckable(true);
        pAct->setChecked(isTabActiveFn());
        if (!targetObjName.isEmpty()) {
          pAct->setObjectName(QStringLiteral("actionPanel") + targetObjName);
        }
        connect(pAct, &QAction::triggered, this, [this, targetObjName](bool checked) {
          auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
          if (checked) {
            if (QWidget* realPage = materializeBottomTabByName(targetObjName)) {
              activateBottomTab(realPage);
            }
          } else if (bottomContainer && m_bottomTabs &&
                     effectiveTabObjectName(m_bottomTabs->currentWidget()) == targetObjName) {
            bottomContainer->setVisible(false);
          }
          syncViewMenuCheckStates();
        });
        m_viewMenuCheckBindings.append({QPointer<QAction>(pAct), std::move(isTabActiveFn)});
      }
    }

    QMenu* docksMenu = viewMenu->addMenu(tr("&Docks"));
    docksMenu->setObjectName(QStringLiteral("menuViewDocks"));

    viewMenu->addSeparator();
    auto* splitRightAct = viewMenu->addAction(tr("Split Editor &Right"), this, [this]() {
      if (m_editorTabManager) m_editorTabManager->splitEditor(Qt::Horizontal);
    });
    splitRightAct->setObjectName(QStringLiteral("actionSplitEditorRight"));
    splitRightAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backslash));
    auto* splitDownAct = viewMenu->addAction(tr("Split Editor &Down"), this, [this]() {
      if (m_editorTabManager) m_editorTabManager->splitEditor(Qt::Vertical);
    });
    splitDownAct->setObjectName(QStringLiteral("actionSplitEditorDown"));
    viewMenu->addAction(tr("Close &Split"), this, [this]() {
      if (m_editorTabManager) m_editorTabManager->closeSplit();
    });
    m_toggleDisassemblySplitAction = viewMenu->addAction(tr("Toggle Disassembl&y Split"), this, &MainWindow::toggleDisassemblySplit);
    m_toggleDisassemblySplitAction->setObjectName(QStringLiteral("view.toggle_disassembly_split"));
    m_toggleDisassemblySplitAction->setCheckable(true);
    m_toggleDisassemblySplitAction->setChecked(m_disassemblySplitPinned);
    m_toggleDisassemblySplitAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_D));
    m_zenModeAction = viewMenu->addAction(tr("&ZEN Editing Mode"), this, &MainWindow::toggleZenMode);
    m_zenModeAction->setObjectName(QStringLiteral("view.toggle_zen_mode"));
    m_zenModeAction->setCheckable(true);
    m_zenModeAction->setChecked(m_zenModeActive);
    m_zenModeAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Z));
    m_zenModeAction->setToolTip(tr("Distraction-free full-viewport editing mode (Esc to restore)"));
    auto* navBackAct = viewMenu->addAction(tr("Navigate &Back"), this, &MainWindow::navigateBack);
    navBackAct->setObjectName(QStringLiteral("actionNavigateBack"));
    navBackAct->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
    auto* navFwdAct = viewMenu->addAction(tr("Navigate For&ward"), this, &MainWindow::navigateForward);
    navFwdAct->setObjectName(QStringLiteral("actionNavigateForward"));
    navFwdAct->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Right));

    viewMenu->addSeparator();
    auto* vmGroup = new QActionGroup(viewMenu);
    vmGroup->setExclusive(true);
    auto addVmAct = [&](const QString& text, const QString& obj, EditorViewMode mode, const QKeySequence& ks = {}) {
      QAction* a = viewMenu->addAction(text);
      a->setObjectName(obj);
      a->setCheckable(true);
      a->setChecked(m_editorViewMode == mode);
      if (!ks.isEmpty()) a->setShortcut(ks);
      vmGroup->addAction(a);
      connect(a, &QAction::triggered, this, [this, mode]() { setEditorViewMode(mode); });
    };
    addVmAct(tr("View Mode: &Source Only"), QStringLiteral("actionViewModeSource"), EditorViewMode::SourceOnly);
    addVmAct(tr("View Mode: Split Source + &Assembly"), QStringLiteral("actionViewModeSplit"), EditorViewMode::SplitSourceAsm);
    addVmAct(tr("View Mode: Assembly / &CFG Only"), QStringLiteral("actionViewModeAsmCfg"),
             EditorViewMode::AsmCfgOnly, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_3));
    addVmAct(tr("View Mode: &Decompiler Only"), QStringLiteral("actionViewModeDecompiler"),
             EditorViewMode::DecompilerOnly, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_4));
    addVmAct(tr("View Mode: &Binary (CFG + Decompiler)"), QStringLiteral("actionViewModeBinary"), EditorViewMode::BinaryHex);

    viewMenu->addSeparator();
    QAction* goToSymAct = viewMenu->addAction(tr("Go to S&ymbol in Editor..."), this, [this]() { openCommandPalette(QStringLiteral("@")); });
    goToSymAct->setObjectName(QStringLiteral("actionGoToSymbol"));
    goToSymAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));

    QAction* lensAct = viewMenu->addAction(tr("&Inline Rank Value Lenses"));
    lensAct->setObjectName(QStringLiteral("actionToggleInlineRankLenses"));
    lensAct->setCheckable(true);
    lensAct->setChecked(m_inlineRankLensService.isEnabled());
    connect(lensAct, &QAction::toggled, this, [this](bool on) {
      m_inlineRankLensService.setEnabled(on);
      refreshInlineRankLenses();
    });

    QAction* stickyAct = viewMenu->addAction(tr("Sticky Scope &Headers"));
    stickyAct->setObjectName(QStringLiteral("actionToggleStickyScroll"));
    stickyAct->setCheckable(true);
    stickyAct->setChecked(
        QSettings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat)
            .value(QStringLiteral("editor.sticky_scroll"), true)
            .toBool());
    connect(stickyAct, &QAction::toggled, this, [this](bool on) {
      QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.setValue(QStringLiteral("editor.sticky_scroll"), on);
      s.sync();
      if (m_editorTabManager) {
        for (SourceCodeView* sv : m_editorTabManager->openViews()) {
          if (sv && sv->editorViewport()) sv->editorViewport()->set_sticky_scroll_enabled(on);
        }
      } else if (SourceCodeView* sv = getSourceCodeView(); sv && sv->editorViewport()) {
        sv->editorViewport()->set_sticky_scroll_enabled(on);
      }
    });
    viewMenu->addSeparator();
    auto* redockAct = viewMenu->addAction(tr("Redoc&k All Floating Panels"), this, &MainWindow::redockAllFloatingPanels);
    redockAct->setObjectName(QStringLiteral("actionRedockAllFloatingPanels"));
    redockAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    auto* resetLayoutAct = viewMenu->addAction(tr("Reset Default &Window Layout"), this, &MainWindow::resetDefaultWindowLayout);
    resetLayoutAct->setObjectName(QStringLiteral("actionResetDefaultWindowLayout"));

    populateDocksAndPanelsMenu(docksMenu);
  }
  for (auto* dock : findChildren<QDockWidget*>()) {
    dock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    dock->setContentsMargins(0, 0, 0, 0);
    if (QWidget* inner = dock->widget()) {
      inner->setContentsMargins(0, 0, 0, 0);
      if (inner->layout()) {
        inner->layout()->setContentsMargins(0, 0, 0, 0);
        inner->layout()->setSpacing(0);
      }
    }
  }
  gridlock::core::ShortcutManager::instance().syncMenuActionsFromMainWindow();
  QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  settings.remove(QStringLiteral("MainWindow/Geometry_v8"));
  settings.remove(QStringLiteral("MainWindow/State_v8"));
  settings.remove(QStringLiteral("MainWindow/Splitter_v8_MasterHorizontalSplitter"));
  settings.remove(QStringLiteral("MainWindow/Splitter_v8_MainVerticalSplitter"));
}

void MainWindow::syncVimModeAcrossWorkspace() {
  const bool enabled = gridlock::core::ConfigManager::instance().vimModeEnabled();
  if (m_editorTabManager) {
    for (SourceCodeView* sv : m_editorTabManager->openViews()) {
      if (sv) sv->setVimModeEnabled(enabled);
    }
  }
  updateVimStatusIndicator();
}

void MainWindow::updateVimStatusIndicator() {
  if (!m_statusVimModeLabel || !m_statusVimPendingLabel) return;
  SourceCodeView* sv = getSourceCodeView();
  const bool enabled = (sv != nullptr) ? sv->isVimModeEnabled()
                                       : gridlock::core::ConfigManager::instance().vimModeEnabled();
  if (!enabled) {
    m_statusVimModeLabel->setVisible(false);
    m_statusVimPendingLabel->setVisible(false);
    return;
  }

  QString modeText = QStringLiteral("-- NORMAL --");
  QString pendingText;
  core::editor::VimMode mode = core::editor::VimMode::Normal;
  if (sv && sv->editorController()) {
    mode = sv->editorController()->vim_mode();
    modeText = sv->editorController()->vim_handler().mode_indicator_text();
    pendingText = sv->editorController()->vim_handler().pending_keys_text();
  }

  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString uiPtStr = QString::number(gridlock::core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
  const QString bg = (mode == core::editor::VimMode::Insert)   ? pal.successBgHex
                     : (mode == core::editor::VimMode::Normal) ? pal.headerHex
                                                               : pal.warningBgHex;
  QString fg = (mode == core::editor::VimMode::Insert)   ? pal.successHex
               : (mode == core::editor::VimMode::Normal) ? pal.accentHex
                                                         : pal.warningHex;
  if (gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(QColor(fg), QColor(bg)) < 4.5) {
    fg = pal.contrastTextFor(bg);
  }
  m_statusVimModeLabel->setText(modeText);
  m_statusVimModeLabel->setStyleSheet(
      QStringLiteral("color: %1; background: %2; border: 1px solid %1; border-radius: 3px; "
                     "padding: 1px 8px; font-family: %3; font-size: %4pt; font-weight: 700; margin-right: 4px;")
          .arg(fg, bg, uiStack, uiPtStr));
  m_statusVimModeLabel->setVisible(true);

  m_statusVimPendingLabel->setText(pendingText);
  m_statusVimPendingLabel->setStyleSheet(
      QStringLiteral("color: %1; font-family: %2; font-size: %3pt; font-weight: 700; padding: 1px 6px;")
          .arg(pal.textHex, uiStack, uiPtStr));
  m_statusVimPendingLabel->setVisible(!pendingText.isEmpty());
}

}  // namespace gridlock::ui
