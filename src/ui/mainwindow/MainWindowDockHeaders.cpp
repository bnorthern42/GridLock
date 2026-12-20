/**
 * @file MainWindowDockHeaders.cpp
 * @brief Custom dock title-bar creation, zero-height tabified-dock header collapsing, and dock tab-bar context menus.
 */

#include "MainWindow.hpp"
#include "MainWindowChromeStyles.hpp"
#include "../dialogs/debugger/EventPointEditorDialog.hpp"
#include "../docks/BreakpointsDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiMessageQueueWidget.hpp"
#include "../EditorTabManager.hpp"
#include "../../core/execution_control/ActionPipeline.hpp"
#include "../../core/execution_control/TimepointTracker.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/managers/BreakpointManager.hpp"
#include "../../core/managers/ConfigManager.hpp"

#include <algorithm>

#include <QDockWidget>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QScopedValueRollback>
#include <QScreen>
#include <QStatusBar>
#include <QStyle>
#include <QTabBar>
#include <QToolButton>
#include <QVariant>

#include "../../core/managers/ThemeManager.hpp"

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

  const QPointer<QDockWidget> dockGuard(dock);
  auto* moveBtn = DetachablePaneHost::createMoveToolButton(
      header, QStringLiteral("dockMoveBtn"), titleText,
      [this, dockGuard](QMenu* menu) {
        if (!menu || !dockGuard) return;
        if (auto* host = qobject_cast<DetachablePaneHost*>(
                dockGuard->property("gl_detachable_pane_host").value<QObject*>())) {
          host->populateMoveMenu(menu);
          return;
        }
        menu->clear();
        menu->addAction(isDockFloating(dockGuard) ? tr("Redock") : tr("Pop Out / Float"), this,
                        [this, dockGuard]() {
                          if (dockGuard) toggleDockFloating(dockGuard);
                        });
      });
  hLayout->addWidget(moveBtn);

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
    if (!m_isClosing && !m_isShuttingDown) syncDockHeaderVisibility();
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
  if (m_syncingDockHeaders || m_isClosing || m_isShuttingDown) return;
  QScopedValueRollback<bool> guard(m_syncingDockHeaders, true);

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
      const int idx = tbGuard->tabAt(pos);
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
      menu->addAction(tr("Float / Pop Out"), this, [this, dockGuard]() {
        if (dockGuard) toggleDockFloating(dockGuard);
      });
      if (auto* host = qobject_cast<DetachablePaneHost*>(
              targetDock->property("gl_detachable_pane_host").value<QObject*>())) {
        QMenu* moveSub = menu->addMenu(tr("Move Pane To"));
        host->populateMoveMenu(moveSub);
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

void MainWindow::setupBreakpointsDock() {
  if (m_breakpointsDockWidget) return;
  m_breakpointsDockWidget = new BreakpointsDockWidget(this);
  auto* bpDock = new QDockWidget(QStringLiteral("Breakpoints"), this);
  bpDock->setObjectName(QStringLiteral("BreakpointsDock"));
  bpDock->setWidget(m_breakpointsDockWidget);
  bpDock->installEventFilter(this);
  setupDockTitleBar(bpDock, QStringLiteral("BREAKPOINTS"));
  m_dockHomeSlots[bpDock] = {nullptr, -1, Qt::RightDockWidgetArea};

  if (auto* cstackDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
    auto* rackDock = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
    const bool rackDocked = rackDock && !isDockFloating(rackDock);
    const bool rackVis = rackDocked && !rackDock->isHidden();
    if (rackDocked && dockWidgetArea(rackDock) != Qt::NoDockWidgetArea) removeDockWidget(rackDock);
    addDockWidget(Qt::RightDockWidgetArea, bpDock);
    tabifyDockWidget(cstackDock, bpDock);
    if (rackDocked) {
      addDockWidget(Qt::RightDockWidgetArea, rackDock);
      tabifyDockWidget(bpDock, rackDock);
      rackDock->setVisible(rackVis);
    }
    cstackDock->raise();
  } else {
    addDockWidget(Qt::RightDockWidgetArea, bpDock);
  }

  auto& bpMgr = gridlock::core::BreakpointManager::instance();
  connect(&bpMgr, &gridlock::core::BreakpointManager::breakpointsChanged, this, &MainWindow::refreshBreakpointsDock);
  connect(m_breakpointsDockWidget, &BreakpointsDockWidget::symbolicBreakpointAddRequested, this, [this](const QString& sym) {
    auto& mgr = gridlock::core::BreakpointManager::instance();
    if (mgr.addSymbolicBreakpoint(sym)) {
      mgr.saveToConfig();
      if (m_coordinator) m_coordinator->setSymbolicBreakpoint(sym, QString(), -1, true);
    }
  });
  connect(m_breakpointsDockWidget, &BreakpointsDockWidget::symbolicBreakpointRemoveRequested, this, [this](const QString& sym) {
    auto& mgr = gridlock::core::BreakpointManager::instance();
    if (mgr.removeSymbolicBreakpoint(sym)) {
      mgr.saveToConfig();
      if (m_coordinator) m_coordinator->removeSymbolicBreakpoint(sym);
    }
  });
  connect(m_breakpointsDockWidget, &BreakpointsDockWidget::symbolicBreakpointToggled, this, [this](const QString& sym, bool en) {
    auto& mgr = gridlock::core::BreakpointManager::instance();
    if (mgr.setSymbolicBreakpointEnabled(sym, en)) {
      mgr.saveToConfig();
      if (m_coordinator) m_coordinator->setSymbolicBreakpointEnabled(sym, en);
    }
  });
  connect(m_breakpointsDockWidget, &BreakpointsDockWidget::lineBreakpointNavigateRequested, this, [this](const QString& file, int line) {
    if (m_editorTabManager) m_editorTabManager->navigateToLocation(file, line, 0);
  });
  connect(m_breakpointsDockWidget, &BreakpointsDockWidget::lineBreakpointToggled, this, [this](const QString& file, int line, bool en) {
    const QFileInfo fi(file);
    const QString absPath = fi.absoluteFilePath();
    const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
    m_breakpointRankMeta[absPath][line].enabled = en;
    if (canonPath != absPath) m_breakpointRankMeta[canonPath][line].enabled = en;
    if (m_editorTabManager) {
      for (SourceCodeView* sv : m_editorTabManager->viewsForFile(absPath)) {
        if (sv) sv->setBreakpointEnabled(line, en);
      }
    }
    persistBreakpointMetadataToConfig();
    if (m_coordinator) m_coordinator->setBreakpointEnabled(absPath, line, en);
    refreshBreakpointsDock();
  });
  connect(m_breakpointsDockWidget, &BreakpointsDockWidget::lineBreakpointRemoveRequested, this, [this](const QString& file, int line) {
    const QFileInfo fi(file);
    const QString absPath = fi.absoluteFilePath();
    const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
    bool toggledOpenView = false;
    if (m_editorTabManager) {
      for (SourceCodeView* sv : m_editorTabManager->viewsForFile(absPath)) {
        if (sv && sv->hasBreakpoint(line)) {
          sv->toggleBreakpoint(line);
          toggledOpenView = true;
        }
      }
    }
    for (const QString& key : {file, absPath, canonPath}) {
      if (key.isEmpty()) continue;
      m_persistentBreakpoints[key].remove(line);
      if (m_persistentBreakpoints[key].isEmpty()) m_persistentBreakpoints.remove(key);
      m_breakpointRankMeta[key].remove(line);
      if (m_breakpointRankMeta[key].isEmpty()) m_breakpointRankMeta.remove(key);
    }
    if (!toggledOpenView) {
      auto& reg = gridlock::core::execution::EventPointRegistry::instance();
      for (const auto& ep : reg.allEventPoints()) {
        if ((ep.type == gridlock::core::execution::EventPointType::SourceBreakpoint ||
             ep.type == gridlock::core::execution::EventPointType::Tracepoint) &&
            ep.line == line &&
            (ep.file == absPath || ep.file == canonPath || ep.file == file)) {
          (void)reg.removeEventPoint(ep.id);
        }
      }
      if (m_coordinator) m_coordinator->removeBreakpoint(absPath, line);
    }
    gridlock::core::ConfigManager::instance().saveBreakpoints(m_persistentBreakpoints);
    persistBreakpointMetadataToConfig();
    refreshBreakpointsDock();
  });

  refreshBreakpointsDock();
  setupExecutionControlDock();
  registerAllDetachablePanes();
}

void MainWindow::refreshBreakpointsDock() {
  if (!m_breakpointsDockWidget) return;
  m_breakpointsDockWidget->setSymbolicBreakpoints(gridlock::core::BreakpointManager::instance().symbolicBreakpoints());
  QList<gridlock::core::BreakpointConfig> lineConfigs;
  for (auto it = m_persistentBreakpoints.constBegin(); it != m_persistentBreakpoints.constEnd(); ++it) {
    const auto metaMap = m_breakpointRankMeta.value(it.key());
    for (int ln : *it) {
      const auto m = metaMap.value(ln);
      const bool isLp = !m.logMessage.isEmpty();
      lineConfigs.append({it.key(), ln, m.rankFilter, m.condition, m.ignoreCount, m.logMessage, m.enabled, QString(), true, isLp, m.logMessage, isLp});
    }
  }
  m_breakpointsDockWidget->setLineBreakpoints(lineConfigs);
}

void MainWindow::setupExecutionControlDock() {
  if (m_executionControlDock) return;
  m_executionControlDock = new ExecutionControlDock(
      &gridlock::core::execution::EventPointRegistry::instance(),
      &gridlock::core::execution::HitHistoryStore::instance(), this);
  m_executionControlDock->installEventFilter(this);
  setupDockTitleBar(m_executionControlDock, QStringLiteral("EXECUTION CONTROL CENTER"));
  m_dockHomeSlots[m_executionControlDock] = {nullptr, -1, Qt::RightDockWidgetArea};

  addDockWidget(Qt::RightDockWidgetArea, m_executionControlDock);
  m_executionControlDock->hide();
  m_executionControlDock->setFloating(true);
  m_executionControlDock->setWindowFlags(
      Qt::Window | Qt::CustomizeWindowHint | Qt::WindowTitleHint |
      Qt::WindowCloseButtonHint | Qt::WindowMaximizeButtonHint);
  const QScreen* initScr = screen() ? screen() : QGuiApplication::primaryScreen();
  const QRect initAvail = initScr ? initScr->availableGeometry() : QRect(0, 0, 1920, 1080);
  const int initMinW = (std::min)(760, (std::max)(420, initAvail.width() - 48));
  const int initMinH = (std::min)(520, (std::max)(320, initAvail.height() - 48));
  m_executionControlDock->setMinimumSize(initMinW, initMinH);
  m_executionControlDock->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
  m_executionControlDock->resize(m_executionControlDock->preferredFloatingSize());
  m_executionControlDock->hide();

  connect(m_executionControlDock, &ExecutionControlDock::navigateToSourceRequested, this,
          [this](const QString& file, int line) {
            if (m_editorTabManager) m_editorTabManager->navigateToLocation(file, line, 0);
          });
  connect(m_executionControlDock, &ExecutionControlDock::openSignalsDialogRequested,
          this, &MainWindow::openSignalsAndCatchpoints);
  connect(m_executionControlDock, &ExecutionControlDock::openCheckpointsDialogRequested,
          this, &MainWindow::openProcessCheckpoints);
  connect(m_executionControlDock, &ExecutionControlDock::executionScopePolicyChanged, this,
          [this](bool allRanks) { setExecutionScopeAllRanks(allRanks); });
  connect(m_executionControlDock, &ExecutionControlDock::newEventPointRequested, this,
          [this](gridlock::core::execution::EventPointType preferred) {
            openCreateEventPointDialog(static_cast<int>(preferred));
          });
  connect(m_executionControlDock, &ExecutionControlDock::openCaliperReportRequested, this,
          &MainWindow::openCaliperReport);

  connect(&gridlock::core::execution::TimepointTracker::instance(),
          &gridlock::core::execution::TimepointTracker::intervalRecorded, this,
          [this](uint64_t, const gridlock::core::execution::TimepointHitEntry& entry) {
            appendProgramOutput(entry.rank, entry.formattedLine, false);
            flushProgramOutputBatch();
            if (m_executionControlDock) m_executionControlDock->refreshFromRegistry();
          });
  connect(&gridlock::core::execution::TimepointTracker::instance(),
          &gridlock::core::execution::TimepointTracker::logMessageRecorded, this,
          [this](uint64_t, const gridlock::core::execution::TimepointHitEntry& entry) {
            appendProgramOutput(entry.rank, entry.formattedLine, false);
            flushProgramOutputBatch();
            if (m_executionControlDock) m_executionControlDock->refreshFromRegistry();
          });
  connect(&gridlock::core::BreakpointManager::instance(),
          &gridlock::core::BreakpointManager::traceTelemetryRecorded, this,
          [this](const gridlock::core::TraceTelemetryRecord& rec) {
            const QString line = QStringLiteral("[LOGPOINT] %1 | rank=%2 | %3")
                                     .arg(rec.target)
                                     .arg(rec.rank)
                                     .arg(rec.message);
            appendProgramOutput(rec.rank, line, false);
            flushProgramOutputBatch();
            if (m_executionControlDock) m_executionControlDock->refreshFromRegistry();
          });
  connect(&gridlock::core::execution::EventPointRegistry::instance(),
          &gridlock::core::execution::EventPointRegistry::eventPointSpecRemoved, this,
          [this](const gridlock::core::execution::EventPointSpec& spec) {
            using gridlock::core::execution::EventPointType;
            if (spec.type == EventPointType::Watchpoint) {
              const QString expr = spec.watchExpression.trimmed();
              if (m_coordinator && !expr.isEmpty()) m_coordinator->removeDataWatchpoint(expr);
            } else if (spec.type == EventPointType::SourceBreakpoint ||
                       spec.type == EventPointType::Tracepoint) {
              const QFileInfo fi(spec.file.trimmed());
              const QString absPath = fi.absoluteFilePath();
              const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
              bool otherRemains = false;
              for (const auto& ep : gridlock::core::execution::EventPointRegistry::instance().allEventPoints()) {
                if ((ep.type == EventPointType::SourceBreakpoint || ep.type == EventPointType::Tracepoint) &&
                    ep.line == spec.line && QFileInfo(ep.file.trimmed()).absoluteFilePath() == absPath) {
                  otherRemains = true;
                  break;
                }
              }
              if (!otherRemains && spec.line > 0) {
                for (const QString& key : {absPath, canonPath, spec.file}) {
                  if (key.isEmpty()) continue;
                  m_persistentBreakpoints[key].remove(spec.line);
                  if (m_persistentBreakpoints.value(key).isEmpty()) m_persistentBreakpoints.remove(key);
                  m_breakpointRankMeta[key].remove(spec.line);
                  if (m_breakpointRankMeta.value(key).isEmpty()) m_breakpointRankMeta.remove(key);
                }
                if (spec.type == EventPointType::Tracepoint) {
                  (void)gridlock::core::BreakpointManager::instance().removeLogpoint(spec.file, spec.line);
                }
                if (m_editorTabManager && !absPath.isEmpty()) {
                  for (SourceCodeView* v : m_editorTabManager->viewsForFile(absPath)) {
                    if (v && v->hasBreakpoint(spec.line)) v->removeBreakpointQuietly(spec.line, false);
                  }
                }
                if (m_coordinator && !absPath.isEmpty()) m_coordinator->removeBreakpoint(absPath, spec.line);
                if (!m_restoringEventPoints && !m_isShuttingDown && !m_isClosing) {
                  gridlock::core::ConfigManager::instance().saveBreakpoints(m_persistentBreakpoints);
                  persistBreakpointMetadataToConfig();
                }
                refreshBreakpointsDock();
              }
            } else if (spec.type == EventPointType::SymbolicBreakpoint) {
              const QString sym = spec.symbol.trimmed();
              if (!sym.isEmpty()) {
                (void)gridlock::core::BreakpointManager::instance().removeSymbolicBreakpoint(sym);
                if (m_coordinator) m_coordinator->removeSymbolicBreakpoint(sym);
                if (!m_restoringEventPoints && !m_isShuttingDown && !m_isClosing) {
                  gridlock::core::BreakpointManager::instance().saveToConfig();
                }
                refreshBreakpointsDock();
              }
            } else if (spec.type == EventPointType::Timepoint) {
              gridlock::core::execution::TimepointTracker::instance().resetStats(spec.id);
              if (m_coordinator) {
                const QString sf = QFileInfo(spec.file.trimmed()).absoluteFilePath();
                const QString efRaw = spec.endFile.trimmed().isEmpty() ? spec.file.trimmed() : spec.endFile.trimmed();
                const QString ef = QFileInfo(efRaw).absoluteFilePath();
                if (!sf.isEmpty() && spec.line > 0 && !m_persistentBreakpoints.value(sf).contains(spec.line)) {
                  m_coordinator->removeBreakpoint(sf, spec.line);
                }
                if (!ef.isEmpty() && spec.endLine > 0 && !m_persistentBreakpoints.value(ef).contains(spec.endLine)) {
                  m_coordinator->removeBreakpoint(ef, spec.endLine);
                }
              }
            }
          });
  auto syncEventPointToBreakpointsUi = [this](uint64_t epId) {
    if (m_restoringEventPoints || m_isShuttingDown || m_isClosing) return;
    const auto opt = gridlock::core::execution::EventPointRegistry::instance().eventPoint(epId);
    if (!opt.has_value()) return;
    const auto& ep = *opt;
    using gridlock::core::execution::EventPointType;
    using gridlock::core::execution::EventActionKind;
    QScopedValueRollback<bool> guard(m_restoringEventPoints, true);
    if ((ep.type == EventPointType::SourceBreakpoint || ep.type == EventPointType::Tracepoint) &&
        !ep.file.trimmed().isEmpty() && ep.line > 0) {
      const QFileInfo fi(ep.file.trimmed());
      const QString absPath = fi.absoluteFilePath();
      const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
      m_persistentBreakpoints[absPath].insert(ep.line);
      QString logMsg;
      for (const auto& act : ep.actions) {
        if (act.kind == EventActionKind::LogMessage && !act.payload.trimmed().isEmpty()) {
          logMsg = act.payload.trimmed();
          break;
        }
      }
      auto& meta = m_breakpointRankMeta[absPath][ep.line];
      meta.condition = ep.condition.trimmed();
      meta.rankFilter = ep.scope.toLegacyRankFilter();
      meta.enabled = ep.enabled;
      if (!logMsg.isEmpty()) meta.logMessage = logMsg;
      if (canonPath != absPath) m_breakpointRankMeta[canonPath][ep.line] = meta;
      if (m_editorTabManager) {
        for (SourceCodeView* sv : m_editorTabManager->viewsForFile(absPath)) {
          if (!sv) continue;
          if (!sv->hasBreakpoint(ep.line)) {
            QSet<int> bps = sv->breakpoints();
            bps.insert(ep.line);
            sv->setBreakpoints(bps);
          }
          sv->setBreakpointEnabled(ep.line, ep.enabled);
          sv->setBreakpointOptions(ep.line, meta.condition, meta.ignoreCount, meta.logMessage);
        }
      }
      refreshBreakpointsDock();
    } else if (ep.type == EventPointType::SymbolicBreakpoint && !ep.symbol.trimmed().isEmpty()) {
      auto& bpMgr = gridlock::core::BreakpointManager::instance();
      bool exists = false;
      for (const auto& existing : bpMgr.symbolicBreakpoints()) {
        if (existing.symbol == ep.symbol.trimmed()) { exists = true; break; }
      }
      if (!exists) {
        (void)bpMgr.addSymbolicBreakpoint(ep.symbol.trimmed(), ep.scope.toLegacyRankFilter(), ep.condition, ep.pending);
      }
      (void)bpMgr.setSymbolicBreakpointEnabled(ep.symbol.trimmed(), ep.enabled);
      refreshBreakpointsDock();
    }
  };
  connect(&gridlock::core::execution::EventPointRegistry::instance(),
          &gridlock::core::execution::EventPointRegistry::eventPointAdded, this, syncEventPointToBreakpointsUi);
  connect(&gridlock::core::execution::EventPointRegistry::instance(),
          &gridlock::core::execution::EventPointRegistry::eventPointUpdated, this, syncEventPointToBreakpointsUi);
  connect(&gridlock::core::execution::EventPointRegistry::instance(),
          &gridlock::core::execution::EventPointRegistry::registryChanged, this, [this]() {
            if (!m_restoringEventPoints && !m_isShuttingDown && !m_isClosing) {
              savePersistedTimepoints();
            }
            if (!m_editorTabManager) return;
            for (SourceCodeView* v : m_editorTabManager->openViews()) {
              if (!v) continue;
              v->updateLineNumberAreaWidth(0);
              v->update();
              if (auto* gutter = v->editorGutter()) {
                gutter->updateGeometry();
                gutter->update();
              }
            }
          });

  if (m_registerView) {
    connect(m_registerView, &RegisterView::openTypedMemoryAtAddressRequested, this,
            [this](uint64_t addr, const QString& xFmt) {
              if (xFmt == QLatin1String("x/16i")) {
                if (m_disassemblyView) m_disassemblyView->seekToAddress(addr);
                return;
              }
              if (m_memView) {
                (void)m_memView->applyExamineFormat(addr, xFmt);
                activateBottomTab(m_memView);
              }
            });
    connect(m_registerView, &RegisterView::setAddressWatchpointRequested, this,
            [this](int rankId, uint64_t addr, const QString& accessMode) {
              const QString expr = QStringLiteral("*(uint64_t*)0x%1").arg(addr, 0, 16);
              auto mode = IBackendCoordinator::WatchpointAccessMode::Write;
              if (accessMode == QLatin1String("read")) {
                mode = IBackendCoordinator::WatchpointAccessMode::Read;
              } else if (accessMode == QLatin1String("readwrite")) {
                mode = IBackendCoordinator::WatchpointAccessMode::ReadWrite;
              }
              gridlock::core::execution::EventPointSpec wp;
              wp.type = gridlock::core::execution::EventPointType::Watchpoint;
              wp.watchExpression = expr;
              wp.watchAccess = mode;
              wp.scope = gridlock::core::execution::TriggerScope::rankList({(std::max)(0, rankId)});
              wp.actions = {gridlock::core::execution::EventAction::suspend()};
              (void)gridlock::core::execution::EventPointRegistry::instance().addEventPoint(wp);
              if (m_coordinator) {
                m_coordinator->setDataWatchpoint(expr, mode, (std::max)(0, rankId));
              }
              if (statusBar()) {
                statusBar()->showMessage(
                    tr("Hardware watchpoint (%1) set on %2 (Rank %3)")
                        .arg(accessMode, expr)
                        .arg((std::max)(0, rankId)),
                    4500);
              }
            });
  }
  if (m_mpiDiagnosticsWidget && m_mpiDiagnosticsWidget->messageQueueWidget()) {
    connect(m_mpiDiagnosticsWidget->messageQueueWidget(),
            &MpiMessageQueueWidget::openMemoryAtAddressRequested, this,
            [this](int rankId, uint64_t addr) {
              if (!m_memView || addr == 0ULL) return;
              const int targetRank = (std::max)(0, rankId);
              setFocusedRank(targetRank);
              m_memView->setFocusedRank(targetRank);
              (void)m_memView->seekToAddress(addr);
              activateBottomTab(m_memView);
            });
  }

  if (m_editorTabManager) {
    connect(m_editorTabManager, &EditorTabManager::openTimepointHitLogRequested, this,
            [this](uint64_t eventPointId) {
              openExecutionControlCenter(QString(), -1);
              if (!m_executionControlDock) return;
              if (eventPointId != 0) {
                (void)m_executionControlDock->openTimingMetricsForEventPoint(eventPointId);
              } else {
                m_executionControlDock->openHitHistoryFiltered();
              }
            });
    connect(m_editorTabManager, &EditorTabManager::timepointStatusMessage, this,
            [this](const QString& msg) {
              if (statusBar()) statusBar()->showMessage(msg, 4500);
            });
    connect(m_editorTabManager, &EditorTabManager::timepointPairCreated, this,
            [this](uint64_t, const QString& startFile, int startLine, const QString& endFile, int endLine) {
              if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) {
                const QString sf = QFileInfo(startFile).absoluteFilePath();
                const QString ef = QFileInfo(endFile).absoluteFilePath();
                if (startLine > 0) gdbCoord->broadcastBreakpoint(sf, startLine, true, QString());
                if (endLine > 0) gdbCoord->broadcastBreakpoint(ef, endLine, true, QString());
              }
              if (m_executionControlDock) m_executionControlDock->refreshFromRegistry();
            });
    connect(m_editorTabManager, &EditorTabManager::timepointRemoved, this,
            [this](uint64_t, const QString& file, int startLine, int endLine) {
              if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) {
                const QString af = QFileInfo(file).absoluteFilePath();
                const auto kept = m_persistentBreakpoints.value(af);
                if (startLine > 0 && !kept.contains(startLine)) gdbCoord->broadcastBreakpoint(af, startLine, false);
                if (endLine > 0 && !kept.contains(endLine)) gdbCoord->broadcastBreakpoint(af, endLine, false);
              }
              if (m_executionControlDock) m_executionControlDock->refreshFromRegistry();
            });
  }
}

void MainWindow::openExecutionControlCenter(const QString& filePath, int lineOneBased) {
  setupExecutionControlDock();
  if (!m_executionControlDock) return;
  const QString eng = gridlock::core::ConfigManager::instance().debuggerEngine().toLower();
  const auto backend = eng.contains(QStringLiteral("lldb"))
                           ? gridlock::core::execution::DebuggerBackendKind::LldbDap
                           : gridlock::core::execution::DebuggerBackendKind::GdbMi3;
  m_executionControlDock->setCoordinator(m_coordinator);
  m_executionControlDock->setCheckpointManager(&gridlock::core::execution::CheckpointManager::instance());
  m_executionControlDock->setBackendAndRankSummary(
      backend, static_cast<int>(m_latestStates.size()));
  m_executionControlDock->refreshFromRegistry();
  if (m_executionControlDock->isFloating()) {
    const QScreen* scr = screen() ? screen() : QGuiApplication::primaryScreen();
    const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1920, 1080);
    const QSize targetSz = m_executionControlDock->preferredFloatingSize(avail.size());
    const int minW = (std::min)(760, (std::max)(420, avail.width() - 48));
    const int minH = (std::min)(520, (std::max)(320, avail.height() - 48));
    m_executionControlDock->setMinimumSize(minW, minH);
    m_executionControlDock->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    m_executionControlDock->resize(targetSz);
    if (!m_executionControlDock->property("gl_exec_positioned").toBool()) {
      if (isVisible() && width() > 0 && height() > 0) {
        const QPoint center = frameGeometry().center();
        const int px = std::clamp(center.x() - targetSz.width() / 2, avail.left(),
                                  (std::max)(avail.left(), avail.right() - targetSz.width()));
        const int py = std::clamp(center.y() - targetSz.height() / 2, avail.top(),
                                  (std::max)(avail.top(), avail.bottom() - targetSz.height()));
        m_executionControlDock->move(px, py);
      }
      m_executionControlDock->setProperty("gl_exec_positioned", true);
    }
  }
  m_executionControlDock->show();
  m_executionControlDock->raise();
  m_executionControlDock->activateWindow();
  if (!filePath.trimmed().isEmpty() && lineOneBased > 0) {
    (void)m_executionControlDock->focusSourceLocation(filePath, lineOneBased);
  }
}

void MainWindow::openCreateEventPointDialog(int initialEventType) {
  EventPointEditorDialog dlg(&gridlock::core::execution::EventPointRegistry::instance(),
                             m_coordinator, this);
  gridlock::core::execution::SessionRuntimeContext ctx;
  const QString eng = gridlock::core::ConfigManager::instance().debuggerEngine().toLower();
  ctx.backend = eng.contains(QStringLiteral("lldb"))
                    ? gridlock::core::execution::DebuggerBackendKind::LldbDap
                    : gridlock::core::execution::DebuggerBackendKind::GdbMi3;
  ctx.hasAttachedRankPid = m_coordinator != nullptr && !m_latestStates.empty();
  ctx.activeRankCount = static_cast<int>(m_latestStates.size());
  dlg.setRuntimeContext(ctx);
  dlg.setEventType(static_cast<gridlock::core::execution::EventPointType>(initialEventType));
  if (dlg.exec() == QDialog::Accepted && m_executionControlDock && dlg.createdEventPointId() > 0) {
    (void)m_executionControlDock->focusEventPoint(dlg.createdEventPointId());
  }
}

void MainWindow::syncRegisteredEventPointsToCoordinator() {
  if (!m_coordinator) return;
  gridlock::core::execution::TimepointTracker::instance().clearPendingRunStarts();
  const auto all = gridlock::core::execution::EventPointRegistry::instance().allEventPoints();
  for (const auto& ep : all) {
    if (!ep.enabled) continue;
    EventPointEditorDialog::syncSpecToCoordinator(ep, m_coordinator);
  }
}

void MainWindow::savePersistedTimepoints(const QString& targetBinary) const {
  const QByteArray payload =
      gridlock::core::execution::EventPointRegistry::instance().exportTimepointsToJson();
  gridlock::core::ConfigManager::instance().saveEventPointsJson(payload, targetBinary);
}

void MainWindow::loadPersistedTimepoints(const QString& targetBinary) {
  const QByteArray payload =
      gridlock::core::ConfigManager::instance().eventPointsJson(targetBinary);
  if (payload.trimmed().isEmpty()) return;
  QScopedValueRollback<bool> guard(m_restoringEventPoints, true);
  (void)gridlock::core::execution::EventPointRegistry::instance().importTimepointsFromJson(
      payload, /*replaceExistingTimepoints=*/true);
  if (m_executionControlDock && m_executionControlDock->isUiBuilt()) {
    m_executionControlDock->refreshFromRegistry();
  }
}

bool MainWindow::handleNonGdbTimepointStop(int rankId, const QString& file, int line) {
  if (!m_coordinator || dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator) != nullptr) {
    return false;
  }
  const auto tpDisp =
      gridlock::core::execution::TimepointTracker::instance().handleBreakpointHit(rankId, file, line);
  if (tpDisp.matchedAny && !tpDisp.shouldSuspend && !tpDisp.hasCoLocatedSourceBreakpoint) {
    m_coordinator->continueExecution(rankId + 1);
    return true;
  }
  return false;
}

}  // namespace gridlock::ui
