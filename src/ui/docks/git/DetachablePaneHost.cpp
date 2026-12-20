/**
 * @file DetachablePaneHost.cpp
 * @brief Implementation of DetachablePaneHost for left-aligned Pop Out / Redock and flexible
 *        Bottom/Left/Right/Floating Git pane movement with QSettings persistence.
 */

#include "DetachablePaneHost.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QtAwesome.h>

#include <QCloseEvent>
#include <QDockWidget>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSizePolicy>
#include <QSplitter>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <functional>

namespace gridlock::ui {

namespace {

class CloseInterceptDockWidget final : public QDockWidget {
 public:
  explicit CloseInterceptDockWidget(const QString& title, QWidget* parent = nullptr)
      : QDockWidget(title, parent) {}

  void setOnCloseRequested(std::function<void()> cb) { m_onClose = std::move(cb); }
  void setBypassCloseIntercept(bool bypass) { m_bypass = bypass; }

 protected:
  void closeEvent(QCloseEvent* event) override {
    if (m_bypass || !m_onClose) {
      QDockWidget::closeEvent(event);
      return;
    }
    event->ignore();
    m_onClose();
  }

 private:
  std::function<void()> m_onClose;
  bool m_bypass = false;
};

class CloseInterceptFloatingWindow final : public QWidget {
 public:
  explicit CloseInterceptFloatingWindow(QWidget* parent = nullptr)
      : QWidget(parent, Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                            Qt::WindowMinimizeButtonHint | Qt::WindowMaximizeButtonHint |
                            Qt::WindowCloseButtonHint) {}

  void setOnCloseRequested(std::function<void()> cb) { m_onClose = std::move(cb); }
  void setBypassCloseIntercept(bool bypass) { m_bypass = bypass; }

 protected:
  void closeEvent(QCloseEvent* event) override {
    if (m_bypass || !m_onClose) {
      QWidget::closeEvent(event);
      return;
    }
    event->ignore();
    m_onClose();
  }

 private:
  std::function<void()> m_onClose;
  bool m_bypass = false;
};

QString settingsKeyPrefix(const QString& paneId) {
  QString sanitized = paneId;
  sanitized.replace(QLatin1Char('.'), QLatin1Char('_'));
  return QStringLiteral("GitPaneLayout/%1/").arg(sanitized);
}

QRect clampToAvailableScreen(const QRect& desired) {
  QScreen* scr = QGuiApplication::screenAt(desired.center());
  if (!scr) scr = QGuiApplication::primaryScreen();
  if (!scr) return desired;
  const QRect avail = scr->availableGeometry();
  const int w = (std::min)((std::max)(360, desired.width()), (std::max)(360, avail.width() - 40));
  const int h = (std::min)((std::max)(260, desired.height()), (std::max)(260, avail.height() - 40));
  int x = desired.x();
  int y = desired.y();
  if (x < avail.left() || x + w > avail.right()) x = avail.left() + (avail.width() - w) / 2;
  if (y < avail.top() || y + h > avail.bottom()) y = avail.top() + (avail.height() - h) / 2;
  return QRect(x, y, w, h);
}

QString areaDisplayName(PaneDockArea area) {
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

QSize computeMinimumFloatingSize() {
  const QFontMetrics fm(core::ThemeManager::uiFont());
  const int minW = (std::max)(340, fm.horizontalAdvance(QStringLiteral("M")) * 32);
  const int minH = (std::max)(220, fm.lineSpacing() * 12);
  return QSize(minW, minH);
}

QString buildHostHeaderStyleSheet(const QString& barObjectName,
                                  const QString& labelObjectName,
                                  const core::ThemeManager::ThemePalette& pal) {
  const QFont uiFont = core::ThemeManager::uiFont();
  const int btnMinH = (std::max)(24, QFontMetrics(uiFont).height() + 6);
  return QStringLiteral(
             "QWidget#%1 { background-color: %3; border-bottom: 1px solid %4; }"
             "QLabel#%2 { color: %5; font-weight: 600; background: transparent; }"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"] {"
             "  background-color: transparent; color: %5;"
             "  border: 1px solid transparent; border-radius: 4px;"
             "  min-height: %10px; min-width: %10px; padding: 2px 4px;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"]:hover {"
             "  background-color: %7; border-color: %8;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"]:pressed {"
             "  background-color: %9; border-color: %8;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"popout\"]:focus {"
             "  border: 1px solid %8; outline: none;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"] {"
             "  background-color: %6; color: %5;"
             "  border: 1px solid %4; border-radius: 4px;"
             "  min-height: %10px; padding: 2px 20px 2px 8px;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]:hover {"
             "  background-color: %7; border-color: %8;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]:pressed,"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]:open {"
             "  background-color: %9; color: %11; border-color: %8;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]:focus {"
             "  border: 1px solid %8; outline: none;"
             "}"
             "QWidget#%1 > QToolButton[paneHostRole=\"move\"]::menu-indicator {"
             "  subcontrol-origin: padding; subcontrol-position: right center; right: 5px;"
             "}")
      .arg(barObjectName, labelObjectName, pal.headerHex, pal.borderHex, pal.textHex,
           pal.surfaceHex, pal.hoverHex, pal.accentHex, pal.selectionBgHex,
           QString::number(btnMinH), pal.selectionTextHex);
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

QToolButton* DetachablePaneHost::createPopOutToolButton(QWidget* parent,
                                                        const QString& objectName,
                                                        const QString& paneTitle) {
  auto* btn = new QToolButton(parent);
  btn->setObjectName(objectName);
  btn->setProperty("paneHostRole", QStringLiteral("popout"));
  btn->setAutoRaise(true);
  btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
  btn->setFocusPolicy(Qt::StrongFocus);
  btn->setToolTip(QObject::tr("Pop Out"));
  btn->setAccessibleName(QObject::tr("Pop Out %1").arg(paneTitle));
  const int iconPx = (std::max)(14, QFontMetrics(core::ThemeManager::uiFont()).height() - 2);
  btn->setIconSize(QSize(iconPx, iconPx));
  const auto pal = core::ThemeManager::activePalette();
  btn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_up_right_from_square,
                                          QColor(pal.textHex)));
  return btn;
}

QToolButton* DetachablePaneHost::createMoveToolButton(QWidget* parent, const QString& objectName) {
  auto* btn = new QToolButton(parent);
  btn->setObjectName(objectName);
  btn->setProperty("paneHostRole", QStringLiteral("move"));
  btn->setText(tr("Move"));
  btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  btn->setAutoRaise(false);
  btn->setFocusPolicy(Qt::StrongFocus);
  btn->setPopupMode(QToolButton::InstantPopup);
  btn->setToolTip(tr("Move %1 to Bottom, Left, Right, or Redock").arg(m_title));
  btn->setAccessibleName(tr("Move %1 to another dock area").arg(m_title));
  auto* moveMenu = new QMenu(btn);
  connect(moveMenu, &QMenu::aboutToShow, this, [this, moveMenu]() { populateMoveMenu(moveMenu); });
  btn->setMenu(moveMenu);
  syncMoveButtonVisuals(btn);
  return btn;
}

void DetachablePaneHost::applyResizableBounds(QWidget* hostWidget) const {
  if (!hostWidget) return;
  hostWidget->setMinimumSize(computeMinimumFloatingSize());
  hostWidget->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
  hostWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  if (QLayout* lay = hostWidget->layout()) {
    lay->setSizeConstraint(QLayout::SetDefaultConstraint);
  }
}

DetachablePaneHost::DetachablePaneHost(const QString& paneId,
                                       const QString& title,
                                       QWidget* contentWidget,
                                       QObject* parent)
    : QObject(parent),
      m_paneId(paneId.trimmed()),
      m_title(title),
      m_content(contentWidget) {
  setObjectName(QStringLiteral("DetachablePaneHost_%1").arg(m_paneId));
  auto& tm = core::ThemeManager::instance();
  connect(&tm, &core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });
}

DetachablePaneHost::~DetachablePaneHost() {
  m_destroying = true;
  if (m_location == PaneDockArea::Floating) {
    if (m_standaloneWin) persistFloatingGeometry(m_standaloneWin.data());
    else if (m_externalDock) persistFloatingGeometry(m_externalDock.data());
  }
  if (auto* dock = dynamic_cast<CloseInterceptDockWidget*>(m_externalDock.data())) {
    dock->setBypassCloseIntercept(true);
    if (m_content && dock->widget() == m_content) {
      dock->setWidget(nullptr);
    }
    delete dock;
  }
  if (auto* win = dynamic_cast<CloseInterceptFloatingWindow*>(m_standaloneWin.data())) {
    win->setBypassCloseIntercept(true);
    if (m_content && m_content->parentWidget() == win) {
      m_content->setParent(nullptr);
    }
    delete win;
  }
  if (m_placeholder && !m_placeholder->parent()) {
    delete m_placeholder.data();
  }
}

void DetachablePaneHost::attachToTabSlot(QTabWidget* tabs, const QString& tabLabel) {
  m_homeKind = HomeKind::TabSlot;
  m_homeTabs = tabs;
  m_homeTabLabel = tabLabel;
  if (m_homeTabs && m_content) {
    m_homeTabIndex = m_homeTabs->indexOf(m_content);
  }
}

void DetachablePaneHost::attachToSplitterSlot(QSplitter* splitter,
                                              int preferredIndex,
                                              int stretchFactor) {
  m_homeKind = HomeKind::SplitterSlot;
  m_homeSplitter = splitter;
  m_homeSplitterIndex = preferredIndex;
  m_homeSplitterStretch = stretchFactor;
}

void DetachablePaneHost::setMainWindow(QMainWindow* mainWindow) {
  m_mainWindow = mainWindow;
}

void DetachablePaneHost::attachToggleButton(QToolButton* button) {
  if (!button) return;
  for (const auto& existing : m_attachedButtons) {
    if (existing.data() == button) return;
  }
  m_attachedButtons.push_back(button);
  connect(button, &QToolButton::clicked, this, &DetachablePaneHost::togglePopOut,
          Qt::UniqueConnection);
  syncButtonVisuals(button);
}

QMainWindow* DetachablePaneHost::resolveMainWindow() const {
  if (m_mainWindow) return m_mainWindow.data();
  QWidget* probe = m_homeTabs ? static_cast<QWidget*>(m_homeTabs.data())
                              : (m_homeSplitter ? static_cast<QWidget*>(m_homeSplitter.data())
                                                : m_content.data());
  if (!probe) return nullptr;
  return qobject_cast<QMainWindow*>(probe->window());
}

QWidget* DetachablePaneHost::floatingHostWidget() const noexcept {
  if (m_location != PaneDockArea::Floating) return nullptr;
  if (m_standaloneWin) return m_standaloneWin.data();
  if (m_externalDock && m_externalDock->isFloating()) return m_externalDock.data();
  return nullptr;
}

QDockWidget* DetachablePaneHost::externalDockWidget() const noexcept {
  return m_externalDock.data();
}

QToolButton* DetachablePaneHost::floatingPopOutButton() const noexcept {
  return m_standalonePopOutBtn.data();
}

QToolButton* DetachablePaneHost::floatingMoveButton() const noexcept {
  return m_standaloneMoveBtn.data();
}

void DetachablePaneHost::ensurePlaceholderWidget() {
  if (m_placeholder) return;
  auto* box = new QWidget();
  box->setObjectName(QStringLiteral("gitPaneDetachedPlaceholder_%1").arg(m_paneId));
  auto* lay = new QVBoxLayout(box);
  lay->setContentsMargins(12, 12, 12, 12);
  lay->setSpacing(8);
  lay->addStretch(1);

  auto* lbl = new QLabel(box);
  lbl->setObjectName(QStringLiteral("gitPanePlaceholderLabel"));
  lbl->setAlignment(Qt::AlignCenter);
  lbl->setWordWrap(true);
  lay->addWidget(lbl);

  auto* btnRow = new QHBoxLayout();
  btnRow->addStretch(1);
  auto* redockBtn = new QPushButton(tr("Redock Here"), box);
  redockBtn->setObjectName(QStringLiteral("gitPanePlaceholderRedockBtn"));
  redockBtn->setAccessibleName(tr("Redock %1 back to Bottom").arg(m_title));
  connect(redockBtn, &QPushButton::clicked, this, [this]() { moveTo(PaneDockArea::Bottom); });
  btnRow->addWidget(redockBtn);
  btnRow->addStretch(1);
  lay->addLayout(btnRow);
  lay->addStretch(1);
  m_placeholder = box;
}

void DetachablePaneHost::swapHomeToPlaceholder() {
  if (!m_content) return;
  if (m_homeKind == HomeKind::TabSlot && m_homeTabs) {
    const int idx = m_homeTabs->indexOf(m_content);
    if (idx >= 0) {
      const bool wasCurrent = (m_homeTabs->currentIndex() == idx);
      m_homeTabIndex = idx;
      m_homeTabLabel = m_homeTabs->tabText(idx);
      ensurePlaceholderWidget();
      m_homeTabs->blockSignals(true);
      m_homeTabs->removeTab(idx);
      m_homeTabs->insertTab(idx, m_placeholder, m_homeTabLabel);
      if (wasCurrent) m_homeTabs->setCurrentIndex(idx);
      m_homeTabs->blockSignals(false);
    }
  } else if (m_homeKind == HomeKind::SplitterSlot && m_homeSplitter) {
    const int idx = m_homeSplitter->indexOf(m_content);
    if (idx >= 0) m_homeSplitterIndex = idx;
  }
  if (m_placeholder) {
    if (auto* lbl = m_placeholder->findChild<QLabel*>(QStringLiteral("gitPanePlaceholderLabel"))) {
      lbl->setText(tr("%1 is currently docked in %2.").arg(m_title, areaDisplayName(m_location)));
    }
  }
}

void DetachablePaneHost::restoreContentToHome() {
  if (!m_content) return;
  if (m_homeKind == HomeKind::TabSlot && m_homeTabs) {
    const int phIdx = m_placeholder ? m_homeTabs->indexOf(m_placeholder) : -1;
    const bool wasCurrent = (phIdx >= 0 && m_homeTabs->currentIndex() == phIdx);
    const int targetIdx = (phIdx >= 0)
                              ? phIdx
                              : ((m_homeTabIndex >= 0 && m_homeTabIndex <= m_homeTabs->count())
                                     ? m_homeTabIndex
                                     : m_homeTabs->count());
    m_homeTabs->blockSignals(true);
    if (phIdx >= 0) {
      m_homeTabs->removeTab(phIdx);
      m_placeholder->setParent(nullptr);
      m_placeholder->hide();
    }
    if (m_homeTabs->indexOf(m_content) < 0) {
      m_homeTabs->insertTab(targetIdx, m_content,
                            m_homeTabLabel.isEmpty() ? m_title : m_homeTabLabel);
    }
    if (wasCurrent) m_homeTabs->setCurrentWidget(m_content);
    m_homeTabs->blockSignals(false);
    m_content->show();
  } else if (m_homeKind == HomeKind::SplitterSlot && m_homeSplitter) {
    if (m_homeSplitter->indexOf(m_content) < 0) {
      const int idx = (m_homeSplitterIndex >= 0 && m_homeSplitterIndex <= m_homeSplitter->count())
                          ? m_homeSplitterIndex
                          : m_homeSplitter->count();
      m_homeSplitter->insertWidget(idx, m_content);
      m_homeSplitter->setStretchFactor(idx, m_homeSplitterStretch);
    }
    m_content->show();
  }
}

void DetachablePaneHost::ensureExternalDock(QMainWindow* mw) {
  if (m_externalDock) return;
  auto* dock = new CloseInterceptDockWidget(m_title, mw);
  QString cleanId = m_paneId;
  cleanId.replace(QLatin1Char('.'), QLatin1Char('_'));
  dock->setObjectName(QStringLiteral("GitPaneDock_%1").arg(cleanId));
  dock->setAllowedAreas(Qt::BottomDockWidgetArea | Qt::LeftDockWidgetArea |
                        Qt::RightDockWidgetArea);
  dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                    QDockWidget::DockWidgetClosable);
  applyResizableBounds(dock);

  // Slim custom title bar with left-aligned Pop Out / Redock button and Move dropdown menu.
  auto* titleBar = new QWidget(dock);
  titleBar->setObjectName(QStringLiteral("gitPaneDockTitleBar"));
  titleBar->setContextMenuPolicy(Qt::CustomContextMenu);
  auto* tbLay = new QHBoxLayout(titleBar);
  tbLay->setContentsMargins(6, 3, 6, 3);
  tbLay->setSpacing(6);

  m_dockTitlePopOutBtn =
      createPopOutToolButton(titleBar, QStringLiteral("gitPaneDockPopOutBtn_%1").arg(cleanId), m_title);
  connect(m_dockTitlePopOutBtn, &QToolButton::clicked, this, &DetachablePaneHost::togglePopOut);

  auto* titleLbl = new QLabel(m_title, titleBar);
  titleLbl->setObjectName(QStringLiteral("gitPaneDockTitleLabel"));

  m_dockMoveBtn =
      createMoveToolButton(titleBar, QStringLiteral("gitPaneDockMoveBtn_%1").arg(cleanId));

  tbLay->addWidget(m_dockTitlePopOutBtn);
  tbLay->addWidget(titleLbl, 1);
  tbLay->addWidget(m_dockMoveBtn);
  connect(titleBar, &QWidget::customContextMenuRequested, this, [this, titleBar](const QPoint& p) {
    showMoveContextMenu(titleBar->mapToGlobal(p), titleBar);
  });
  dock->setTitleBarWidget(titleBar);

  dock->setOnCloseRequested([this]() { handleExternalWindowClosed(); });

  connect(dock, &QDockWidget::topLevelChanged, this, [this](bool floating) {
    if (m_suppressDockSignals || m_destroying || !m_externalDock) return;
    if (floating) {
      if (m_location != PaneDockArea::Floating) m_lastDockedArea = m_location;
      m_location = PaneDockArea::Floating;
      syncAllButtons();
      persistState();
      emit locationChanged(m_paneId, m_location);
      return;
    }
    if (QMainWindow* hostMw = resolveMainWindow()) {
      const Qt::DockWidgetArea area = hostMw->dockWidgetArea(m_externalDock);
      if (area == Qt::BottomDockWidgetArea) {
        moveTo(PaneDockArea::Bottom, true);
      } else if (area == Qt::LeftDockWidgetArea) {
        m_location = PaneDockArea::Left;
        m_lastDockedArea = PaneDockArea::Left;
        syncAllButtons();
        persistState();
        emit locationChanged(m_paneId, m_location);
      } else if (area == Qt::RightDockWidgetArea) {
        m_location = PaneDockArea::Right;
        m_lastDockedArea = PaneDockArea::Right;
        syncAllButtons();
        persistState();
        emit locationChanged(m_paneId, m_location);
      }
    }
  });

  connect(dock, &QDockWidget::dockLocationChanged, this, [this](Qt::DockWidgetArea area) {
    if (m_suppressDockSignals || m_destroying || !m_externalDock || m_externalDock->isFloating()) {
      return;
    }
    if (area == Qt::BottomDockWidgetArea) {
      moveTo(PaneDockArea::Bottom, true);
    } else if (area == Qt::LeftDockWidgetArea) {
      m_location = PaneDockArea::Left;
      m_lastDockedArea = PaneDockArea::Left;
      syncAllButtons();
      persistState();
      emit locationChanged(m_paneId, m_location);
    } else if (area == Qt::RightDockWidgetArea) {
      m_location = PaneDockArea::Right;
      m_lastDockedArea = PaneDockArea::Right;
      syncAllButtons();
      persistState();
      emit locationChanged(m_paneId, m_location);
    }
  });

  m_externalDock = dock;
  reloadStyle();
}

void DetachablePaneHost::ensureStandaloneFloatingWindow() {
  if (m_standaloneWin) {
    applyResizableBounds(m_standaloneWin.data());
    return;
  }
  auto* win = new CloseInterceptFloatingWindow();
  QString cleanId = m_paneId;
  cleanId.replace(QLatin1Char('.'), QLatin1Char('_'));
  win->setObjectName(QStringLiteral("GitPaneFloatingWindow_%1").arg(cleanId));
  win->setWindowTitle(m_title);

  auto* root = new QVBoxLayout(win);
  root->setContentsMargins(4, 4, 4, 4);
  root->setSpacing(4);
  root->setSizeConstraint(QLayout::SetDefaultConstraint);

  auto* hdr = new QWidget(win);
  hdr->setObjectName(QStringLiteral("gitPaneFloatingHeader"));
  hdr->setContextMenuPolicy(Qt::CustomContextMenu);
  auto* hdrLay = new QHBoxLayout(hdr);
  hdrLay->setContentsMargins(6, 3, 6, 3);
  hdrLay->setSpacing(6);

  m_standalonePopOutBtn = createPopOutToolButton(
      hdr, QStringLiteral("gitPaneFloatingPopOutBtn_%1").arg(cleanId), m_title);
  connect(m_standalonePopOutBtn, &QToolButton::clicked, this, &DetachablePaneHost::togglePopOut);

  auto* lbl = new QLabel(m_title, hdr);
  lbl->setObjectName(QStringLiteral("gitPaneFloatingTitleLabel"));

  m_standaloneMoveBtn =
      createMoveToolButton(hdr, QStringLiteral("gitPaneFloatingMoveBtn_%1").arg(cleanId));

  hdrLay->addWidget(m_standalonePopOutBtn);
  hdrLay->addWidget(lbl, 1);
  hdrLay->addWidget(m_standaloneMoveBtn);
  connect(hdr, &QWidget::customContextMenuRequested, this, [this, hdr](const QPoint& p) {
    showMoveContextMenu(hdr->mapToGlobal(p), hdr);
  });
  root->addWidget(hdr);

  applyResizableBounds(win);
  win->setOnCloseRequested([this]() { handleExternalWindowClosed(); });
  m_standaloneWin = win;
  reloadStyle();
}

void DetachablePaneHost::handleExternalWindowClosed() {
  if (m_destroying) return;
  if (m_location == PaneDockArea::Floating) {
    redock(true);
  } else {
    moveTo(PaneDockArea::Bottom, true);
  }
}

bool DetachablePaneHost::moveTo(PaneDockArea area, bool persist) {
  if (!m_content || m_destroying) return false;
  if (m_location == PaneDockArea::Floating && area != PaneDockArea::Floating) {
    if (m_standaloneWin) persistFloatingGeometry(m_standaloneWin.data());
    else if (m_externalDock) persistFloatingGeometry(m_externalDock.data());
  }
  if (area == PaneDockArea::Floating && m_location != PaneDockArea::Floating) {
    m_lastDockedArea = m_location;
  } else if (area != PaneDockArea::Floating) {
    m_lastDockedArea = area;
  }

  m_suppressDockSignals = true;
  QMainWindow* mw = resolveMainWindow();

  if (area == PaneDockArea::Bottom) {
    if (m_externalDock) {
      m_externalDock->hide();
      if (m_externalDock->widget() == m_content) m_externalDock->setWidget(nullptr);
      if (m_externalDock->isFloating()) m_externalDock->setFloating(false);
    }
    if (m_standaloneWin) {
      m_standaloneWin->hide();
      if (auto* lay = m_standaloneWin->layout()) lay->removeWidget(m_content);
    }
    restoreContentToHome();
  } else if (area == PaneDockArea::Left || area == PaneDockArea::Right) {
    if (m_standaloneWin) {
      if (auto* lay = m_standaloneWin->layout()) lay->removeWidget(m_content);
      m_standaloneWin->hide();
    }
    if (mw) {
      m_location = area;
      swapHomeToPlaceholder();
      ensureExternalDock(mw);
      m_externalDock->setWidget(m_content);
      m_externalDock->setFloating(false);
      mw->addDockWidget(
          area == PaneDockArea::Left ? Qt::LeftDockWidgetArea : Qt::RightDockWidgetArea,
          m_externalDock);
      m_externalDock->show();
      m_externalDock->raise();
      m_content->show();
    } else {
      restoreContentToHome();
    }
  } else {
    // Floating: always host inside a native resizable top-level Qt::Window so edge/corner resize
    // handles and maximize/minimize controls work reliably across X11 and Wayland window managers.
    m_location = PaneDockArea::Floating;
    if (m_externalDock) {
      m_externalDock->hide();
      if (m_externalDock->widget() == m_content) m_externalDock->setWidget(nullptr);
      if (m_externalDock->isFloating()) m_externalDock->setFloating(false);
    }
    swapHomeToPlaceholder();
    ensureStandaloneFloatingWindow();
    m_content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    if (auto* lay = qobject_cast<QVBoxLayout*>(m_standaloneWin->layout())) {
      if (lay->indexOf(m_content) < 0) lay->addWidget(m_content, 1);
    }
    applyResizableBounds(m_standaloneWin.data());
    applySavedFloatingGeometry(m_standaloneWin.data());
    m_standaloneWin->show();
    m_standaloneWin->raise();
    m_standaloneWin->activateWindow();
    m_content->show();
  }

  m_location = area;
  if (m_placeholder) {
    if (auto* lbl = m_placeholder->findChild<QLabel*>(QStringLiteral("gitPanePlaceholderLabel"))) {
      lbl->setText(tr("%1 is currently in %2.").arg(m_title, areaDisplayName(m_location)));
    }
  }
  m_suppressDockSignals = false;
  syncAllButtons();
  if (persist) persistState();
  emit locationChanged(m_paneId, m_location);
  return true;
}

bool DetachablePaneHost::popOut(bool persist) { return moveTo(PaneDockArea::Floating, persist); }

bool DetachablePaneHost::redock(bool persist) {
  const PaneDockArea target =
      (m_lastDockedArea == PaneDockArea::Floating) ? PaneDockArea::Bottom : m_lastDockedArea;
  return moveTo(target, persist);
}

void DetachablePaneHost::togglePopOut() {
  if (isFloating()) {
    redock(true);
  } else {
    popOut(true);
  }
}

void DetachablePaneHost::populateMoveMenu(QMenu* menu) {
  if (!menu) return;
  menu->clear();
  auto addAreaAction = [&](const QString& label, PaneDockArea area) {
    QAction* act = menu->addAction(label);
    act->setCheckable(true);
    act->setChecked(m_location == area);
    connect(act, &QAction::triggered, this, [this, area]() { moveTo(area, true); });
  };
  addAreaAction(tr("Bottom"), PaneDockArea::Bottom);
  addAreaAction(tr("Left"), PaneDockArea::Left);
  addAreaAction(tr("Right"), PaneDockArea::Right);
  menu->addSeparator();
  if (isFloating()) {
    menu->addAction(tr("Redock"), this, [this]() { redock(true); });
  } else {
    menu->addAction(tr("Float / Pop Out"), this, [this]() { popOut(true); });
  }
}

void DetachablePaneHost::showMoveContextMenu(const QPoint& globalPos, QWidget* anchorWidget) {
  QMenu menu(anchorWidget ? anchorWidget : m_content.data());
  QMenu* moveSub = menu.addMenu(tr("Move Pane To"));
  populateMoveMenu(moveSub);
  menu.exec(globalPos);
}

void DetachablePaneHost::syncButtonVisuals(QToolButton* btn) const {
  if (!btn) return;
  const auto pal = core::ThemeManager::activePalette();
  const int iconPx = (std::max)(14, QFontMetrics(core::ThemeManager::uiFont()).height() - 2);
  btn->setIconSize(QSize(iconPx, iconPx));
  if (isFloating()) {
    btn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_down_left_and_up_right_to_center,
                                            QColor(pal.accentHex)));
    btn->setToolTip(tr("Redock"));
    btn->setAccessibleName(tr("Redock %1").arg(m_title));
  } else {
    btn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_up_right_from_square,
                                            QColor(pal.textHex)));
    btn->setToolTip(tr("Pop Out"));
    btn->setAccessibleName(tr("Pop Out %1").arg(m_title));
  }
}

void DetachablePaneHost::syncMoveButtonVisuals(QToolButton* btn) const {
  if (!btn) return;
  const auto pal = core::ThemeManager::activePalette();
  const int iconPx = (std::max)(13, QFontMetrics(core::ThemeManager::uiFont()).height() - 3);
  btn->setIconSize(QSize(iconPx, iconPx));
  btn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrows_up_down_left_right,
                                          QColor(pal.textHex)));
  btn->setToolTip(tr("Move %1 to Bottom, Left, Right, or Redock").arg(m_title));
}

void DetachablePaneHost::syncAllButtons() {
  const bool hostedExternally = (m_location != PaneDockArea::Bottom);
  for (const auto& btn : m_attachedButtons) {
    if (!btn) continue;
    syncButtonVisuals(btn.data());
    // Suppress the pane's inner Pop Out / Redock button whenever the outer floating window or
    // external side dock header owns the Redock control, preventing duplicate buttons.
    if (m_content && m_content->isAncestorOf(btn.data())) {
      btn->setVisible(!hostedExternally);
    }
  }
  syncButtonVisuals(m_dockTitlePopOutBtn.data());
  syncButtonVisuals(m_standalonePopOutBtn.data());
  syncMoveButtonVisuals(m_dockMoveBtn.data());
  syncMoveButtonVisuals(m_standaloneMoveBtn.data());
}

void DetachablePaneHost::persistState() const {
  if (m_paneId.isEmpty()) return;
  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  const QString pfx = settingsKeyPrefix(m_paneId);
  s.setValue(pfx + QStringLiteral("location"), paneDockAreaToString(m_location));
  s.setValue(pfx + QStringLiteral("lastDockedArea"), paneDockAreaToString(m_lastDockedArea));
}

void DetachablePaneHost::persistFloatingGeometry(const QWidget* win) const {
  if (!win || m_paneId.isEmpty()) return;
  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(settingsKeyPrefix(m_paneId) + QStringLiteral("floatingGeometry"), win->geometry());
}

void DetachablePaneHost::applySavedFloatingGeometry(QWidget* win) const {
  if (!win) return;
  QRect desired(120, 120, 760, 480);
  if (!m_paneId.isEmpty()) {
    QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const QVariant saved = s.value(settingsKeyPrefix(m_paneId) + QStringLiteral("floatingGeometry"));
    if (saved.canConvert<QRect>()) {
      const QRect r = saved.toRect();
      if (r.width() >= 200 && r.height() >= 150) desired = r;
    }
  }
  win->setGeometry(clampToAvailableScreen(desired));
}

void DetachablePaneHost::restorePersistedLocation() {
  if (m_paneId.isEmpty()) return;
  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  const QString pfx = settingsKeyPrefix(m_paneId);
  if (const auto last = parsePaneDockArea(s.value(pfx + QStringLiteral("lastDockedArea")).toString());
      last && *last != PaneDockArea::Floating) {
    m_lastDockedArea = *last;
  }
  const auto loc = parsePaneDockArea(s.value(pfx + QStringLiteral("location")).toString());
  if (loc && *loc != m_location) {
    moveTo(*loc, false);
  }
}

void DetachablePaneHost::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  syncAllButtons();
  if (m_externalDock) {
    applyResizableBounds(m_externalDock.data());
    if (m_externalDock->titleBarWidget()) {
      m_externalDock->titleBarWidget()->setStyleSheet(buildHostHeaderStyleSheet(
          QStringLiteral("gitPaneDockTitleBar"), QStringLiteral("gitPaneDockTitleLabel"), pal));
    }
  }
  if (m_standaloneWin) {
    applyResizableBounds(m_standaloneWin.data());
    const QString winObjName = m_standaloneWin->objectName();
    m_standaloneWin->setStyleSheet(
        QStringLiteral("QWidget#%1 { background-color: %2; }").arg(winObjName, pal.canvasHex));
    if (auto* hdr = m_standaloneWin->findChild<QWidget*>(QStringLiteral("gitPaneFloatingHeader"))) {
      hdr->setStyleSheet(buildHostHeaderStyleSheet(
          QStringLiteral("gitPaneFloatingHeader"), QStringLiteral("gitPaneFloatingTitleLabel"), pal));
    }
  }
  if (m_placeholder) {
    m_placeholder->setStyleSheet(QStringLiteral(
        "QLabel#gitPanePlaceholderLabel { color: %1; }")
                                     .arg(pal.mutedTextHex));
  }
}

}  // namespace gridlock::ui
