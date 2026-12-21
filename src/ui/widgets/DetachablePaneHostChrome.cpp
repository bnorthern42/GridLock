/**
 * @file DetachablePaneHostChrome.cpp
 * @brief Button factories, Move menu builders, QSettings geometry persistence, and live
 *        ThemeManager stylesheet application for DetachablePaneHost.
 */

#include "DetachablePaneHost.hpp"

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QtAwesome.h>

#include <QDockWidget>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QLayout>
#include <QMainWindow>
#include <QMenu>
#include <QScreen>
#include <QSettings>
#include <QSizePolicy>
#include <QSplitter>
#include <QTabWidget>
#include <QToolButton>

#include <algorithm>
#include <utility>

namespace gridlock::ui {

namespace {

QString settingsKeyPrefix(const QString& paneId, const QString& cleanId) {
  Q_UNUSED(paneId);
  return QStringLiteral("DetachablePaneLayout/%1/").arg(cleanId);
}

QString legacyGitSettingsKeyPrefix(const QString& cleanId) {
  return QStringLiteral("GitPaneLayout/%1/").arg(cleanId);
}

}  // namespace

QString paneDockAreaToString(PaneDockArea area) {
  switch (area) {
    case PaneDockArea::Bottom:
      return QStringLiteral("bottom");
    case PaneDockArea::Left:
      return QStringLiteral("left");
    case PaneDockArea::Right:
      return QStringLiteral("right");
    case PaneDockArea::Floating:
      return QStringLiteral("floating");
  }
  return QStringLiteral("bottom");
}

std::optional<PaneDockArea> parsePaneDockArea(const QString& text) {
  const QString norm = text.trimmed().toLower();
  if (norm == QLatin1String("bottom")) return PaneDockArea::Bottom;
  if (norm == QLatin1String("left")) return PaneDockArea::Left;
  if (norm == QLatin1String("right")) return PaneDockArea::Right;
  if (norm == QLatin1String("floating") || norm == QLatin1String("float")) {
    return PaneDockArea::Floating;
  }
  return std::nullopt;
}

QString DetachablePaneHost::sanitizeIdentifier(const QString& paneId) {
  QString sanitized = paneId.trimmed();
  for (QChar& ch : sanitized) {
    if (!ch.isLetterOrNumber() && ch != QLatin1Char('_')) {
      ch = QLatin1Char('_');
    }
  }
  return sanitized.isEmpty() ? QStringLiteral("pane") : sanitized;
}

QSize DetachablePaneHost::minimumFloatingWindowSize() {
  const QFontMetrics fm(core::ThemeManager::uiFont());
  const int minW = (std::max)(340, fm.horizontalAdvance(QStringLiteral("M")) * 32);
  const int minH = (std::max)(220, fm.lineSpacing() * 12);
  return QSize(minW, minH);
}

QRect DetachablePaneHost::clampFloatingRectToScreen(const QRect& desired) {
  QScreen* scr = QGuiApplication::screenAt(desired.center());
  if (!scr) scr = QGuiApplication::primaryScreen();
  if (!scr) return desired;
  const QRect avail = scr->availableGeometry();
  const QSize minSz = minimumFloatingWindowSize();
  const int w =
      (std::min)((std::max)(minSz.width(), desired.width()),
                 (std::max)(minSz.width(), avail.width() - 40));
  const int h = (std::min)((std::max)(minSz.height(), desired.height()),
                           (std::max)(minSz.height(), avail.height() - 40));
  int x = desired.x();
  int y = desired.y();
  if (x < avail.left() || x + w > avail.right()) x = avail.left() + (avail.width() - w) / 2;
  if (y < avail.top() || y + h > avail.bottom()) y = avail.top() + (avail.height() - h) / 2;
  return QRect(x, y, w, h);
}

QString DetachablePaneHost::displayNameForArea(PaneDockArea area) {
  switch (area) {
    case PaneDockArea::Bottom:
      return QObject::tr("Bottom");
    case PaneDockArea::Left:
      return QObject::tr("Left");
    case PaneDockArea::Right:
      return QObject::tr("Right");
    case PaneDockArea::Floating:
      return QObject::tr("Floating window");
  }
  return QObject::tr("Bottom");
}

QString DetachablePaneHost::hostHeaderStyleSheet(const QString& barObjectName,
                                                 const QString& labelObjectName) {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiFont = core::ThemeManager::uiFont();
  const int btnMinH = (std::max)(24, QFontMetrics(uiFont).height() + 6);
  // Strictly %1..%8 in a single 8-arg .arg() call so QString::arg never shifts or leaves literals.
  return QStringLiteral(
             "QWidget#%1 { background-color: %3; border-bottom: 1px solid %4; }"
             "QLabel#%2 { color: %5; font-weight: 600; background: transparent; }"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"] {"
             "  background-color: transparent; color: %5;"
             "  border: 1px solid transparent; border-radius: 4px;"
             "  min-height: %8px; min-width: %8px; padding: 2px 4px;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"]:hover {"
             "  background-color: %6; border-color: %7;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"]:pressed {"
             "  background-color: %6; border-color: %7;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"]:focus {"
             "  border: 1.5px solid %7; outline: none;"
             "}")
      .arg(barObjectName, labelObjectName, pal.headerHex, pal.borderHex, pal.textHex,
           pal.hoverHex, pal.accentHex, QString::number(btnMinH));
}

QString DetachablePaneHost::contextMenuStyleSheet() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiFont = core::ThemeManager::uiFont();
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const qreal pt = uiFont.pointSizeF() > 0.0 ? uiFont.pointSizeF() : 9.5;
  const QString uiPtStr = QString::number(pt, 'g', 4);
  const int itemMinH = (std::max)(22, QFontMetrics(uiFont).height() + 4);
  // Strictly %1..%9 in a single 9-arg .arg() call so QString::arg never shifts or leaves literals.
  return QStringLiteral(
             "QMenu#detachablePaneContextMenu, QMenu#detachablePaneContextMenu QMenu {"
             "  background-color: %1; color: %2; border: 1px solid %3;"
             "  border-radius: 6px; padding: 4px; font-family: %7; font-size: %8pt;"
             "}"
             "QMenu#detachablePaneContextMenu::item,"
             "QMenu#detachablePaneContextMenu QMenu::item {"
             "  background-color: transparent; color: %2; border: none;"
             "  border-radius: 4px; min-height: %9px; padding: 4px 24px 4px 10px;"
             "}"
             "QMenu#detachablePaneContextMenu::item:selected,"
             "QMenu#detachablePaneContextMenu QMenu::item:selected {"
             "  background-color: %4; color: %2;"
             "}"
             "QMenu#detachablePaneContextMenu::item:disabled,"
             "QMenu#detachablePaneContextMenu QMenu::item:disabled {"
             "  color: %5; background-color: transparent;"
             "}"
             "QMenu#detachablePaneContextMenu::separator,"
             "QMenu#detachablePaneContextMenu QMenu::separator {"
             "  height: 1px; background-color: %3; margin: 4px 8px;"
             "}"
             "QMenu#detachablePaneContextMenu::item:checked,"
             "QMenu#detachablePaneContextMenu QMenu::item:checked {"
             "  border-left: 2px solid %6;"
             "}")
      .arg(pal.surfaceHex, pal.textHex, pal.borderHex, pal.hoverHex, pal.mutedTextHex,
           pal.accentHex, uiStack, uiPtStr, QString::number(itemMinH));
}

QToolButton* DetachablePaneHost::createPopOutToolButton(QWidget* parent,
                                                        const QString& objectName,
                                                        const QString& paneTitle) {
  auto* btn = new QToolButton(parent);
  btn->setObjectName(objectName);
  btn->setProperty("paneHostRole", QStringLiteral("popout"));
  btn->setAutoRaise(true);
  btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
  btn->setFocusPolicy(Qt::StrongFocus);
  syncPopOutButtonVisuals(btn, false, paneTitle);
  return btn;
}

void DetachablePaneHost::syncPopOutButtonVisuals(QToolButton* btn,
                                                 bool floating,
                                                 const QString& paneTitle) {
  if (!btn) return;
  const auto pal = core::ThemeManager::activePalette();
  const int iconPx = (std::max)(14, QFontMetrics(core::ThemeManager::uiFont()).height() - 2);
  btn->setText(QString());
  btn->setIconSize(QSize(iconPx, iconPx));
  if (floating) {
    btn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_down_left_and_up_right_to_center,
                                            QColor(pal.accentHex)));
    btn->setToolTip(QObject::tr("Redock"));
    btn->setAccessibleName(QObject::tr("Redock %1").arg(paneTitle));
  } else {
    btn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_up_right_from_square,
                                            QColor(pal.textHex)));
    btn->setToolTip(QObject::tr("Pop Out"));
    btn->setAccessibleName(QObject::tr("Pop Out %1").arg(paneTitle));
  }
}

void DetachablePaneHost::attachToggleButton(QToolButton* button) {
  if (!button) return;
  for (const auto& existing : m_attachedButtons) {
    if (existing.data() == button) return;
  }
  button->setProperty("paneHostRole", QStringLiteral("popout"));
  m_attachedButtons.push_back(button);
  connect(button, &QToolButton::clicked, this, &DetachablePaneHost::togglePopOut,
          Qt::UniqueConnection);
  syncButtonVisuals(button);
}

void DetachablePaneHost::applyResizableBounds(QWidget* hostWidget) const {
  if (!hostWidget) return;
  hostWidget->setMinimumSize(minimumFloatingWindowSize());
  hostWidget->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
  hostWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  if (QLayout* lay = hostWidget->layout()) {
    lay->setSizeConstraint(QLayout::SetDefaultConstraint);
  }
}

QMainWindow* DetachablePaneHost::resolveMainWindow() const {
  if (m_mainWindow) return m_mainWindow.data();
  QWidget* probe = m_homeTabs
                       ? static_cast<QWidget*>(m_homeTabs.data())
                       : (m_homeSplitter ? static_cast<QWidget*>(m_homeSplitter.data())
                                         : (m_managedDock ? static_cast<QWidget*>(m_managedDock.data())
                                                          : m_content.data()));
  if (!probe) return nullptr;
  return qobject_cast<QMainWindow*>(probe->window());
}

QSize DetachablePaneHost::effectivePreferredFloatingSize() const {
  if (auto* iface = detachableInterface()) {
    const QSize sz = iface->preferredFloatingSize();
    if (sz.width() >= 200 && sz.height() >= 150) return sz;
  }
  return m_preferredFloatingSize;
}

QWidget* DetachablePaneHost::floatingHostWidget() const noexcept {
  if (m_location != PaneDockArea::Floating) return nullptr;
  if (m_homeKind == HomeKind::ManagedDock && m_managedDock) return m_managedDock.data();
  if (m_standaloneWin) return m_standaloneWin.data();
  if (m_externalDock && m_externalDock->isFloating()) return m_externalDock.data();
  return nullptr;
}

QDockWidget* DetachablePaneHost::externalDockWidget() const noexcept {
  if (m_homeKind == HomeKind::ManagedDock) return m_managedDock.data();
  return m_externalDock.data();
}

QToolButton* DetachablePaneHost::embeddedPopOutButton() const noexcept {
  return m_embeddedPopOutBtn.data();
}

QToolButton* DetachablePaneHost::floatingPopOutButton() const noexcept {
  return m_standalonePopOutBtn.data();
}

QMenu* DetachablePaneHost::activeContextMenu() const noexcept {
  return m_activeContextMenu.data();
}

void DetachablePaneHost::populateMoveMenu(QMenu* menu) {
  if (!menu) return;
  menu->clear();
  menu->setObjectName(QStringLiteral("detachablePaneContextMenu"));
  const QFont uiFont = core::ThemeManager::uiFont();
  menu->setFont(uiFont);
  menu->setStyleSheet(contextMenuStyleSheet());

  QMenu* moveToSub = menu->addMenu(tr("Move To"));
  moveToSub->setObjectName(QStringLiteral("detachablePaneMoveToSubMenu"));
  moveToSub->setFont(uiFont);
  auto addAreaAction = [&](const QString& label, PaneDockArea area) {
    QAction* act = moveToSub->addAction(label);
    act->setCheckable(true);
    const bool isCurrent = (m_location == area);
    act->setChecked(isCurrent);
    act->setEnabled(!isCurrent);
    connect(act, &QAction::triggered, this, [this, area]() { moveToArea(area, true); });
  };
  addAreaAction(tr("Bottom"), PaneDockArea::Bottom);
  addAreaAction(tr("Left"), PaneDockArea::Left);
  addAreaAction(tr("Right"), PaneDockArea::Right);

  menu->addSeparator();

  QAction* floatAct = menu->addAction(tr("Pop Out / Float"), this, [this]() { popOut(true); });
  floatAct->setCheckable(true);
  floatAct->setChecked(isFloating());
  floatAct->setEnabled(!isFloating());

  QAction* redockAct = menu->addAction(tr("Redock"), this, [this]() {
    if (isFloating()) {
      redock(true);
    } else if (m_location != m_homeArea) {
      moveToArea(m_homeArea, true);
    }
  });
  redockAct->setEnabled(isFloating() || m_location != m_homeArea);
}

QMenu* DetachablePaneHost::showContextMenu(const QPoint& globalPos, QWidget* anchorWidget) {
  if (m_activeContextMenu) {
    m_activeContextMenu->close();
    m_activeContextMenu = nullptr;
  }
  auto* menu = new QMenu(anchorWidget ? anchorWidget : m_content.data());
  menu->setAttribute(Qt::WA_DeleteOnClose, true);
  populateMoveMenu(menu);
  m_activeContextMenu = menu;
  menu->popup(globalPos);
  return menu;
}

void DetachablePaneHost::syncButtonVisuals(QToolButton* btn) const {
  syncPopOutButtonVisuals(btn, isFloating(), m_title);
}

void DetachablePaneHost::syncAllButtons() {
  const bool hostedExternally =
      (m_homeKind != HomeKind::ManagedDock) && (m_location != m_homeArea);
  for (const auto& btn : m_attachedButtons) {
    if (!btn) continue;
    syncButtonVisuals(btn.data());
    if (m_content && m_content->isAncestorOf(btn.data())) {
      btn->setVisible(!hostedExternally);
    }
  }
  syncButtonVisuals(m_embeddedPopOutBtn.data());
  syncButtonVisuals(m_dockTitlePopOutBtn.data());
  syncButtonVisuals(m_standalonePopOutBtn.data());
}

void DetachablePaneHost::notifyDetachedIfChanged(bool wasFloating) {
  if (wasFloating == isFloating()) return;
  if (auto* iface = detachableInterface()) {
    iface->onDetachedChanged(isFloating());
  }
}

void DetachablePaneHost::persistState() const {
  if (m_paneId.isEmpty()) return;
  const QString cleanId = sanitizeIdentifier(m_paneId);
  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  const QString pfx = settingsKeyPrefix(m_paneId, cleanId);
  s.setValue(pfx + QStringLiteral("location"), paneDockAreaToString(m_location));
  s.setValue(pfx + QStringLiteral("lastDockedArea"), paneDockAreaToString(m_lastDockedArea));
}

void DetachablePaneHost::persistFloatingGeometry(const QWidget* win) const {
  if (!win || m_paneId.isEmpty()) return;
  const QString cleanId = sanitizeIdentifier(m_paneId);
  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(settingsKeyPrefix(m_paneId, cleanId) + QStringLiteral("floatingGeometry"),
             win->geometry());
}

void DetachablePaneHost::applySavedFloatingGeometry(QWidget* win) const {
  if (!win) return;
  const QSize pref = effectivePreferredFloatingSize();
  QRect desired(120, 120, pref.width(), pref.height());
  if (!m_paneId.isEmpty()) {
    const QString cleanId = sanitizeIdentifier(m_paneId);
    QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    QVariant saved =
        s.value(settingsKeyPrefix(m_paneId, cleanId) + QStringLiteral("floatingGeometry"));
    if (!saved.isValid()) {
      saved = s.value(legacyGitSettingsKeyPrefix(cleanId) + QStringLiteral("floatingGeometry"));
    }
    if (saved.canConvert<QRect>()) {
      const QRect r = saved.toRect();
      if (r.width() >= 200 && r.height() >= 150) desired = r;
    }
  }
  win->setGeometry(clampFloatingRectToScreen(desired));
}

void DetachablePaneHost::restorePersistedLocation() {
  if (m_paneId.isEmpty()) return;
  const QString cleanId = sanitizeIdentifier(m_paneId);
  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  QString pfx = settingsKeyPrefix(m_paneId, cleanId);
  if (!s.contains(pfx + QStringLiteral("location"))) {
    const QString legacyPfx = legacyGitSettingsKeyPrefix(cleanId);
    if (s.contains(legacyPfx + QStringLiteral("location"))) pfx = legacyPfx;
  }
  if (const auto last = parsePaneDockArea(s.value(pfx + QStringLiteral("lastDockedArea")).toString());
      last && *last != PaneDockArea::Floating) {
    m_lastDockedArea = *last;
  }
  const auto loc = parsePaneDockArea(s.value(pfx + QStringLiteral("location")).toString());
  if (loc && *loc != m_location) {
    moveToArea(*loc, false);
  }
}

void DetachablePaneHost::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  syncAllButtons();
  if (m_embeddedHeader) {
    const QString cleanId = sanitizeIdentifier(m_paneId);
    m_embeddedHeader->setStyleSheet(hostHeaderStyleSheet(
        QStringLiteral("detachablePaneEmbeddedHeader_%1").arg(cleanId),
        QStringLiteral("detachablePaneEmbeddedTitle_%1").arg(cleanId)));
  }
  if (m_externalDock) {
    applyResizableBounds(m_externalDock.data());
    if (m_externalDock->titleBarWidget()) {
      m_externalDock->titleBarWidget()->setStyleSheet(hostHeaderStyleSheet(
          QStringLiteral("gitPaneDockTitleBar"), QStringLiteral("gitPaneDockTitleLabel")));
    }
  }
  if (m_standaloneWin) {
    applyResizableBounds(m_standaloneWin.data());
    m_standaloneWin->setStyleSheet(
        QStringLiteral("QWidget#%1 { background-color: %2; }")
            .arg(m_standaloneWin->objectName(), pal.canvasHex));
    if (auto* hdr = m_standaloneWin->findChild<QWidget*>(QStringLiteral("gitPaneFloatingHeader"))) {
      hdr->setStyleSheet(hostHeaderStyleSheet(
          QStringLiteral("gitPaneFloatingHeader"), QStringLiteral("gitPaneFloatingTitleLabel")));
    }
  }
  if (m_placeholder) {
    m_placeholder->setStyleSheet(
        QStringLiteral("QLabel#gitPanePlaceholderLabel { color: %1; }").arg(pal.mutedTextHex));
  }
  if (m_activeContextMenu) {
    const QFont uiFont = core::ThemeManager::uiFont();
    m_activeContextMenu->setFont(uiFont);
    m_activeContextMenu->setStyleSheet(contextMenuStyleSheet());
    for (QAction* act : m_activeContextMenu->actions()) {
      if (act && act->menu()) {
        act->menu()->setFont(uiFont);
      }
    }
  }
  if (auto* iface = detachableInterface()) {
    iface->onThemeChanged();
  }
}

}  // namespace gridlock::ui
