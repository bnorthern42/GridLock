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
  // Strictly %1..%9 in a single 9-arg .arg() call so QString::arg never shifts or leaves literals.
  return QStringLiteral(
             "QWidget#%1 { background-color: %3; border-bottom: 1px solid %4; }"
             "QLabel#%2 { color: %5; font-weight: 600; background: transparent; }"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"] {"
             "  background-color: transparent; color: %5;"
             "  border: 1px solid transparent; border-radius: 4px;"
             "  min-height: %9px; min-width: %9px; padding: 2px 4px;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"]:hover {"
             "  background-color: %7; border-color: %8;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"]:pressed {"
             "  background-color: %7; border-color: %8;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"]:focus {"
             "  border: 1.5px solid %8; outline: none;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"] {"
             "  background-color: %6; color: %5;"
             "  border: 1px solid %4; border-radius: 4px;"
             "  min-height: %9px; padding: 2px 20px 2px 8px;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]:hover {"
             "  background-color: %7; border-color: %8;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]:pressed,"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]:open {"
             "  background-color: %7; color: %5; border-color: %8;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]:focus {"
             "  border: 1.5px solid %8; outline: none;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]::menu-indicator {"
             "  subcontrol-origin: padding; subcontrol-position: right center; right: 5px;"
             "}")
      .arg(barObjectName, labelObjectName, pal.headerHex, pal.borderHex, pal.textHex,
           pal.surfaceHex, pal.hoverHex, pal.accentHex, QString::number(btnMinH));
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

QToolButton* DetachablePaneHost::createMoveToolButton(
    QWidget* parent,
    const QString& objectName,
    const QString& paneTitle,
    std::function<void(QMenu*)> menuPopulator) {
  auto* btn = new QToolButton(parent);
  btn->setObjectName(objectName);
  btn->setProperty("paneHostRole", QStringLiteral("move"));
  btn->setText(QObject::tr("Move"));
  btn->setFont(core::ThemeManager::uiFont());
  btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  btn->setAutoRaise(false);
  btn->setFocusPolicy(Qt::StrongFocus);
  btn->setPopupMode(QToolButton::InstantPopup);
  auto* moveMenu = new QMenu(btn);
  QObject::connect(moveMenu, &QMenu::aboutToShow, btn,
                   [moveMenu, pop = std::move(menuPopulator)]() {
                     if (pop) pop(moveMenu);
                   });
  btn->setMenu(moveMenu);
  syncMoveButtonVisuals(btn, paneTitle);
  return btn;
}

void DetachablePaneHost::syncMoveButtonVisuals(QToolButton* btn, const QString& paneTitle) {
  if (!btn) return;
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiFont = core::ThemeManager::uiFont();
  const int iconPx = (std::max)(13, QFontMetrics(uiFont).height() - 3);
  btn->setFont(uiFont);
  btn->setIconSize(QSize(iconPx, iconPx));
  btn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrows_up_down_left_right,
                                          QColor(pal.textHex)));
  btn->setToolTip(
      QObject::tr("Move %1 to Bottom, Left, Right, or Pop Out / Redock").arg(paneTitle));
  btn->setAccessibleName(QObject::tr("Move %1 to another dock area").arg(paneTitle));
}

QToolButton* DetachablePaneHost::createOwnedMoveButton(QWidget* parent,
                                                       const QString& objectName) {
  return createMoveToolButton(parent, objectName, m_title,
                              [this](QMenu* menu) { populateMoveMenu(menu); });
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

QToolButton* DetachablePaneHost::embeddedMoveButton() const noexcept {
  return m_embeddedMoveBtn.data();
}

QToolButton* DetachablePaneHost::floatingPopOutButton() const noexcept {
  return m_standalonePopOutBtn.data();
}

QToolButton* DetachablePaneHost::floatingMoveButton() const noexcept {
  return m_standaloneMoveBtn.data();
}

void DetachablePaneHost::populateMoveMenu(QMenu* menu) {
  if (!menu) return;
  menu->clear();
  auto addAreaAction = [&](const QString& label, PaneDockArea area) {
    QAction* act = menu->addAction(label);
    act->setCheckable(true);
    act->setChecked(m_location == area);
    connect(act, &QAction::triggered, this, [this, area]() { moveToArea(area, true); });
  };
  addAreaAction(tr("Bottom"), PaneDockArea::Bottom);
  addAreaAction(tr("Left"), PaneDockArea::Left);
  addAreaAction(tr("Right"), PaneDockArea::Right);
  menu->addSeparator();

  QAction* floatAct = menu->addAction(tr("Pop Out / Float"), this, [this]() { popOut(true); });
  floatAct->setEnabled(!isFloating());

  QAction* redockAct = menu->addAction(tr("Redock"), this, [this]() { redock(true); });
  redockAct->setEnabled(isFloating() || m_location != m_homeArea);
}

void DetachablePaneHost::showMoveContextMenu(const QPoint& globalPos, QWidget* anchorWidget) {
  QMenu menu(anchorWidget ? anchorWidget : m_content.data());
  QMenu* moveSub = menu.addMenu(tr("Move Pane To"));
  populateMoveMenu(moveSub);
  menu.exec(globalPos);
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
  syncMoveButtonVisuals(m_embeddedMoveBtn.data(), m_title);
  syncMoveButtonVisuals(m_dockMoveBtn.data(), m_title);
  syncMoveButtonVisuals(m_standaloneMoveBtn.data(), m_title);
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
  if (auto* iface = detachableInterface()) {
    iface->onThemeChanged();
  }
}

}  // namespace gridlock::ui
