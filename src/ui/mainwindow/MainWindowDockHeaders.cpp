/**
 * @file MainWindowDockHeaders.cpp
 * @brief Custom dock title-bar creation, zero-height tabified-dock header collapsing, and dock tab-bar context menus.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "MainWindowChromeStyles.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QDockWidget>
#include <QFont>
#include <QFontMetrics>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QScopedValueRollback>
#include <QStyle>
#include <QTabBar>
#include <QToolButton>
#include <QVariant>

namespace gridlock::ui {

namespace {

/**
 * @brief Custom `#customDockHeader` title-bar widget that collapses cleanly to a true `0x0` sizeHint
 *        while remaining visible to `QDockWidgetLayout` so Qt never falls back to a 26px empty title slot.
 */
class CollapsibleDockHeader final : public QWidget {
 public:
  explicit CollapsibleDockHeader(QWidget* parent = nullptr) : QWidget(parent) {}

  void setCollapsed(bool collapsed, int minH, int maxH) {
    const bool changed = (m_collapsed != collapsed) ||
                         (collapsed ? (minimumHeight() != 0 || maximumHeight() != 0)
                                    : (minimumHeight() != minH || maximumHeight() != maxH));
    m_collapsed = collapsed;
    setProperty("collapsed", collapsed);
    for (QObject* child : children()) {
      if (auto* w = qobject_cast<QWidget*>(child)) {
        w->setVisible(!collapsed);
      }
    }
    if (QLayout* lay = layout()) {
      lay->setContentsMargins(collapsed ? QMargins(0, 0, 0, 0) : QMargins(4, 2, 2, 2));
    }
    if (collapsed) {
      setMinimumWidth(0);
      setMinimumHeight(0);
      setMaximumHeight(0);
    } else {
      setMinimumWidth(m_expandedMinWidth);
      setMinimumHeight(minH);
      setMaximumHeight(maxH);
    }
    // Keep the custom title bar widget non-hidden so QDockWidgetLayout queries our 0x0 sizeHint()
    // instead of reserving QDockWidget::title's default 26px height.
    if (isHidden()) setVisible(true);
    if (changed) {
      if (QStyle* st = style()) {
        st->unpolish(this);
        st->polish(this);
      }
      updateGeometry();
      if (QWidget* p = parentWidget()) {
        if (QLayout* pl = p->layout()) pl->invalidate();
        p->updateGeometry();
      }
    }
  }

  void setExpandedMinimumWidth(int w) {
    m_expandedMinWidth = (std::max)(0, w);
    if (!m_collapsed) setMinimumWidth(m_expandedMinWidth);
  }

  bool isCollapsed() const noexcept { return m_collapsed; }

  QSize sizeHint() const override {
    return m_collapsed ? QSize(0, 0) : QWidget::sizeHint();
  }

  QSize minimumSizeHint() const override {
    return m_collapsed ? QSize(0, 0) : QWidget::minimumSizeHint();
  }

 private:
  bool m_collapsed = false;
  int m_expandedMinWidth = 150;
};

}  // namespace

/**
 * @brief Creates and mounts a custom title bar widget on the specified dock widget.
 * @param dock Pointer to the target dock widget.
 * @param titleText Header display title string.
 * @return Constructed custom title bar header widget.
 */
QWidget* MainWindow::setupDockTitleBar(QDockWidget* dock, const QString& titleText) {
  if (!dock) return nullptr;
  auto* header = new CollapsibleDockHeader(dock);
  header->setObjectName(QStringLiteral("customDockHeader"));
  header->setFocusPolicy(Qt::ClickFocus);
  header->setAccessibleName(tr("%1 dock header").arg(titleText));
  header->setProperty("associatedDock", QVariant::fromValue(static_cast<void*>(dock)));

  const auto& tm = gridlock::core::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const qreal uiPt = gridlock::core::ThemeManager::uiFont().pointSizeF();
  const QString uiPtStr = QString::number(uiPt, 'g', 4);
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const int hdrBtnPx = (std::max)(18, qRound(uiPt) + 8);
  const int uiFmH = QFontMetrics(gridlock::core::ThemeManager::uiFont(uiPt)).height();
  const int minH = (std::max)(24, (std::max)(uiFmH + 8, hdrBtnPx + 6));
  const int maxH = minH + 4;
  header->setMinimumHeight(minH);
  header->setMaximumHeight(maxH);
  header->setMinimumWidth(0);

  header->setStyleSheet(chrome_styles::customDockHeaderStyle(pal, uiStack, uiPtStr, hdrBtnPx));

  auto* hLayout = new QHBoxLayout(header);
  hLayout->setContentsMargins(4, 2, 2, 2);
  hLayout->setSpacing(3);

  auto* floatBtn = new QToolButton(header);
  floatBtn->setObjectName(QStringLiteral("dockFloatBtn"));
  DetachablePaneHost::syncPopOutButtonVisuals(floatBtn, isDockFloating(dock), titleText);
  connect(floatBtn, &QToolButton::clicked, this, [this, dock]() { toggleDockFloating(dock); });
  hLayout->addWidget(floatBtn);

  auto* titleLabel = new QLabel(titleText, header);
  titleLabel->setMinimumWidth(0);
  titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  // Make the title label transparent to mouse events and install the event filter so
  // clicking/dragging the text label itself triggers header drag and double-click float.
  titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  titleLabel->installEventFilter(this);
  hLayout->addWidget(titleLabel, 1);

  auto* closeBtn = new QToolButton(header);
  closeBtn->setObjectName(QStringLiteral("dockCloseBtn"));
  closeBtn->setText(QStringLiteral("✕"));
  closeBtn->setToolTip(tr("Close Panel"));
  closeBtn->setAccessibleName(tr("Close %1").arg(titleText));
  connect(closeBtn, &QToolButton::clicked, dock, &QDockWidget::close);
  hLayout->addWidget(closeBtn);

  QFont titleFont = gridlock::core::ThemeManager::uiFont(uiPt);
  titleFont.setWeight(QFont::Bold);
  const int titleAdvance = QFontMetrics(titleFont).horizontalAdvance(titleText);
  const int minHeaderWidth = (std::max)(150, titleAdvance + 2 * hdrBtnPx + 20);
  header->setExpandedMinimumWidth(minHeaderWidth);
  header->installEventFilter(this);
  dock->setTitleBarWidget(header);
  dock->setMinimumWidth(minHeaderWidth);

  // Keep redundant #customDockHeader visibility synced as docks tabify, float, hide, or relocate.
  auto triggerSync = [this]() {
    if (!m_state->debug.isClosing && !m_state->debug.isShuttingDown) syncDockHeaderVisibility();
  };
  connect(dock, &QDockWidget::visibilityChanged, this, [triggerSync](bool) { triggerSync(); });
  connect(dock, &QDockWidget::topLevelChanged, this, [triggerSync](bool) { triggerSync(); });
  connect(dock, &QDockWidget::dockLocationChanged, this, [triggerSync](Qt::DockWidgetArea) { triggerSync(); });
  return header;
}

/**
 * @brief Collapses redundant `#customDockHeader` title bars to true `0px` height when a dock belongs
 *        to a visible >=2-tab dock group, and restores them when standalone or floating.
 */
void MainWindow::syncDockHeaderVisibility() {
  if (m_state->zen.syncingDockHeaders || m_state->debug.isClosing || m_state->debug.isShuttingDown) return;
  QScopedValueRollback<bool> guard(m_state->zen.syncingDockHeaders, true);

  const qreal uiPt = gridlock::core::ThemeManager::uiFont().pointSizeF();
  const int hdrBtnPx = (std::max)(18, qRound(uiPt) + 8);
  const int uiFmH = QFontMetrics(gridlock::core::ThemeManager::uiFont(uiPt)).height();
  const int minH = (std::max)(24, (std::max)(uiFmH + 8, hdrBtnPx + 6));
  const int maxH = minH + 4;

  for (QDockWidget* dock : findChildren<QDockWidget*>()) {
    if (!dock) continue;
    QWidget* hdr = dock->titleBarWidget();
    if (!hdr || hdr->objectName() != QLatin1String("customDockHeader")) continue;

    bool collapseHeader = false;
    if (!isDockFloating(dock)) {
      int visibleTabGroupCount = dock->isHidden() ? 0 : 1;
      for (QDockWidget* peer : tabifiedDockWidgets(dock)) {
        if (peer && peer != dock && !isDockFloating(peer) && !peer->isHidden()) {
          ++visibleTabGroupCount;
        }
      }
      collapseHeader = (visibleTabGroupCount >= 2);
    }

    if (auto* collapsible = dynamic_cast<CollapsibleDockHeader*>(hdr)) {
      if (auto* titleLabel = hdr->findChild<QLabel*>()) {
        QFont titleFont = gridlock::core::ThemeManager::uiFont(uiPt);
        titleFont.setWeight(QFont::Bold);
        const int minHdrW = (std::max)(150, QFontMetrics(titleFont).horizontalAdvance(titleLabel->text()) + 2 * hdrBtnPx + 20);
        collapsible->setExpandedMinimumWidth(minHdrW);
        dock->setMinimumWidth(minHdrW);
      }
      collapsible->setCollapsed(collapseHeader, minH, maxH);
    } else if (collapseHeader) {
      hdr->setMinimumHeight(0);
      hdr->setMaximumHeight(0);
      hdr->setVisible(false);
      dock->updateGeometry();
    } else {
      hdr->setMinimumHeight(minH);
      hdr->setMaximumHeight(maxH);
      hdr->setVisible(true);
      dock->updateGeometry();
    }
  }

  ensureDockTabBarContextMenus();
}

/**
 * @brief Attaches a right-click context menu (`Float / Pop Out`, `Hide Tab`) to all MainWindow dock `QTabBar`s.
 */
void MainWindow::ensureDockTabBarContextMenus() {
  const QList<QDockWidget*> allDocks = findChildren<QDockWidget*>();
  auto resolveDockForTab = [&](QTabBar* tb, int idx) -> QDockWidget* {
    if (!tb || idx < 0 || idx >= tb->count()) return nullptr;
    const quintptr rawPtr = tb->tabData(idx).value<quintptr>();
    if (rawPtr != 0) {
      for (QDockWidget* d : allDocks) {
        if (d && reinterpret_cast<quintptr>(d) == rawPtr) return d;
      }
    }
    const QString cleanLabel = tb->tabText(idx).remove(QLatin1Char('&')).trimmed();
    for (QDockWidget* d : allDocks) {
      if (d && !isDockFloating(d) && !d->isHidden() &&
          d->windowTitle().compare(cleanLabel, Qt::CaseInsensitive) == 0) {
        return d;
      }
    }
    return nullptr;
  };

  // Qt6 QMainWindowLayout can leave superseded QMainWindowTabBars visible at stale pre-layout
  // coordinates when resizeDocks()/tabifyDockWidget() run before first polish. Hide any earlier
  // duplicate QTabBar whose primary dock is already owned by a newer live QTabBar.
  const QList<QTabBar*> directBars = findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly);
  QHash<QDockWidget*, QTabBar*> activeBarByDock;
  for (QTabBar* tb : directBars) {
    if (!tb || tb->isHidden() || tb->count() == 0) continue;
    QDockWidget* ownerDock = resolveDockForTab(tb, 0);
    if (!ownerDock) continue;
    if (QTabBar* prev = activeBarByDock.value(ownerDock, nullptr); prev && prev != tb) {
      const bool prevMatchesX = std::abs(prev->x() - ownerDock->x()) <= 8;
      const bool curMatchesX = std::abs(tb->x() - ownerDock->x()) <= 8;
      if (curMatchesX || !prevMatchesX) {
        prev->hide();
        activeBarByDock.insert(ownerDock, tb);
      } else {
        tb->hide();
      }
    } else {
      activeBarByDock.insert(ownerDock, tb);
    }
  }

  for (QTabBar* tb : directBars) {
    if (!tb || tb->property("gl_dock_tab_ctx_wired").toBool()) continue;
    tb->setProperty("gl_dock_tab_ctx_wired", true);
    tb->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tb, &QTabBar::currentChanged, this, [this](int) { syncViewMenuCheckStates(); });
    const QPointer<QTabBar> tbGuard(tb);
    connect(tb, &QWidget::customContextMenuRequested, this, [this, tbGuard](const QPoint& pos) {
      if (!tbGuard) return;
      int idx = tbGuard->tabAt(pos);
      if (idx < 0) idx = tbGuard->currentIndex();
      if (idx < 0) return;

      QDockWidget* targetDock = nullptr;
      const QVariant data = tbGuard->tabData(idx);
      const quintptr rawPtr = data.value<quintptr>();
      const QList<QDockWidget*> docks = findChildren<QDockWidget*>();
      if (rawPtr != 0) {
        for (QDockWidget* d : docks) {
          if (d && reinterpret_cast<quintptr>(d) == rawPtr) { targetDock = d; break; }
        }
      }
      if (!targetDock) {
        const QString cleanLabel = tbGuard->tabText(idx).remove(QLatin1Char('&')).trimmed();
        for (QDockWidget* d : docks) {
          if (d && !isDockFloating(d) && !d->isHidden() &&
              d->windowTitle().compare(cleanLabel, Qt::CaseInsensitive) == 0) {
            targetDock = d; break;
          }
        }
      }
      if (!targetDock) return;

      const QPointer<QDockWidget> dockGuard(targetDock);
      auto* menu = new QMenu(tbGuard);
      menu->setAttribute(Qt::WA_DeleteOnClose, true);
      if (auto* host = qobject_cast<DetachablePaneHost*>(
              targetDock->property("gl_detachable_pane_host").value<QObject*>())) {
        host->populateMoveMenu(menu);
        menu->addSeparator();
      } else {
        menu->setObjectName(QStringLiteral("detachablePaneContextMenu"));
        menu->setFont(gridlock::core::ThemeManager::uiFont());
        menu->setStyleSheet(DetachablePaneHost::contextMenuStyleSheet());
        menu->addAction(tr("Pop Out / Float"), this, [this, dockGuard]() {
          if (dockGuard) toggleDockFloating(dockGuard);
        });
      }
      menu->addAction(tr("Hide Tab"), this, [this, dockGuard]() {
        if (dockGuard) {
          dockGuard->hide();
          syncDockHeaderVisibility();
        }
      });
      menu->popup(tbGuard->mapToGlobal(pos));
    });
  }
}

}  // namespace gridlock::ui
