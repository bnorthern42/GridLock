/**
 * @file DetachablePaneHost.cpp
 * @brief Core lifecycle, slot attachment, placeholder swapping, resizable floating window,
 *        and dock-area transitions for DetachablePaneHost.
 */

#include "DetachablePaneHost.hpp"

#include "../../core/managers/ThemeManager.hpp"
#include "../mainwindow/DockOwnershipGuard.hpp"

#include <QCloseEvent>
#include <QDockWidget>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QPushButton>
#include <QSizePolicy>
#include <QSplitter>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <utility>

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

}  // namespace

DetachablePaneHost::DetachablePaneHost(QWidget* contentWidget, QWidget* parent)
    : QWidget(parent), m_content(contentWidget) {
  if (auto* iface = detachableInterface()) {
    m_paneId = iface->paneId().trimmed();
    m_title = iface->paneTitle().trimmed();
    m_preferredFloatingSize = iface->preferredFloatingSize();
  }
  if (m_paneId.isEmpty() && contentWidget) {
    m_paneId = contentWidget->objectName().trimmed();
  }
  if (m_title.isEmpty() && contentWidget) {
    m_title = contentWidget->windowTitle().trimmed();
    if (m_title.isEmpty()) m_title = m_paneId;
  }
  initCommon();
}

DetachablePaneHost::DetachablePaneHost(const QString& paneId,
                                       const QString& title,
                                       QWidget* contentWidget,
                                       QWidget* parent)
    : QWidget(parent),
      m_paneId(paneId.trimmed()),
      m_title(title.trimmed()),
      m_content(contentWidget) {
  if (auto* iface = detachableInterface()) {
    if (m_paneId.isEmpty()) m_paneId = iface->paneId().trimmed();
    if (m_title.isEmpty()) m_title = iface->paneTitle().trimmed();
    m_preferredFloatingSize = iface->preferredFloatingSize();
  }
  initCommon();
}

void DetachablePaneHost::initCommon() {
  const QString cleanId = sanitizeIdentifier(m_paneId);
  setObjectName(QStringLiteral("DetachablePaneHost_%1").arg(cleanId));

  if (m_content && m_content->parentWidget() == nullptr) {
    m_homeKind = HomeKind::EmbeddedWrapper;
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_embeddedLayout = new QVBoxLayout(this);
    m_embeddedLayout->setContentsMargins(0, 0, 0, 0);
    m_embeddedLayout->setSpacing(0);
    m_embeddedLayout->setSizeConstraint(QLayout::SetDefaultConstraint);

    auto* hdr = new QWidget(this);
    hdr->setObjectName(QStringLiteral("detachablePaneEmbeddedHeader_%1").arg(cleanId));
    hdr->setFocusPolicy(Qt::ClickFocus);
    hdr->setAccessibleName(tr("%1 header").arg(m_title));
    hdr->setContextMenuPolicy(Qt::CustomContextMenu);
    auto* hdrLay = new QHBoxLayout(hdr);
    hdrLay->setContentsMargins(6, 3, 6, 3);
    hdrLay->setSpacing(6);

    m_embeddedPopOutBtn = createPopOutToolButton(
        hdr, QStringLiteral("detachablePaneEmbeddedPopOutBtn_%1").arg(cleanId), m_title);
    connect(m_embeddedPopOutBtn, &QToolButton::clicked, this, &DetachablePaneHost::togglePopOut);

    auto* lbl = new QLabel(m_title, hdr);
    lbl->setObjectName(QStringLiteral("detachablePaneEmbeddedTitle_%1").arg(cleanId));

    hdrLay->addWidget(m_embeddedPopOutBtn);
    hdrLay->addWidget(lbl, 1);
    connect(hdr, &QWidget::customContextMenuRequested, this, [this, hdr](const QPoint& p) {
      showContextMenu(hdr->mapToGlobal(p), hdr);
    });
    m_embeddedHeader = hdr;
    m_embeddedLayout->addWidget(hdr);
    m_content->setParent(this);
    m_content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_embeddedLayout->addWidget(m_content, 1);
  } else {
    setVisible(false);
    setFixedSize(0, 0);
  }

  auto& tm = core::ThemeManager::instance();
  connect(&tm, &core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });
  reloadStyle();
}

DetachablePaneHost::~DetachablePaneHost() {
  m_destroying = true;
  if (m_activeContextMenu) {
    m_activeContextMenu->close();
    delete m_activeContextMenu.data();
  }
  if (m_managedDock) m_managedDock->removeEventFilter(this);
  if (m_location == PaneDockArea::Floating) {
    if (m_standaloneWin) persistFloatingGeometry(m_standaloneWin.data());
    else if (m_externalDock) persistFloatingGeometry(m_externalDock.data());
  }
  if (auto* dock = dynamic_cast<CloseInterceptDockWidget*>(m_externalDock.data())) {
    dock->setBypassCloseIntercept(true);
    if (m_content && dock->widget() == m_content) {
      if (m_homeKind == HomeKind::TabSlot && m_homeTabs) {
        m_content->setParent(m_homeTabs.data());
      } else if (m_homeKind == HomeKind::SplitterSlot && m_homeSplitter) {
        m_content->setParent(m_homeSplitter.data());
      }
      // For HomeKind::EmbeddedWrapper (or if home container is already gone), leave m_content
      // owned by dock so deleting dock cleans it up without leaking a parentless widget.
    }
    delete dock;
  }
  if (auto* win = dynamic_cast<CloseInterceptFloatingWindow*>(m_standaloneWin.data())) {
    win->setBypassCloseIntercept(true);
    if (m_content && m_content->parentWidget() == win) {
      if (m_homeKind == HomeKind::TabSlot && m_homeTabs) {
        m_content->setParent(m_homeTabs.data());
      } else if (m_homeKind == HomeKind::SplitterSlot && m_homeSplitter) {
        m_content->setParent(m_homeSplitter.data());
      }
    }
    delete win;
  }
  if (m_placeholder && !m_placeholder->parent()) {
    delete m_placeholder.data();
  }
}

void DetachablePaneHost::disableEmbeddedWrapperChrome() {
  if (m_embeddedHeader) m_embeddedHeader->hide();
  setVisible(false);
  setFixedSize(0, 0);
}

void DetachablePaneHost::setLazyContentResolver(LazyContentResolver resolver) {
  m_lazyResolver = std::move(resolver);
}

void DetachablePaneHost::bindMaterializedContent(QWidget* contentWidget) {
  if (!contentWidget) return;
  m_content = contentWidget;
  if (auto* iface = detachableInterface()) {
    m_preferredFloatingSize = iface->preferredFloatingSize();
  }
  if (m_homeKind == HomeKind::TabSlot && m_homeTabs) {
    const int idx = m_homeTabs->indexOf(m_content);
    if (idx >= 0) m_homeTabIndex = idx;
  }
  syncAllButtons();
}

void DetachablePaneHost::setHomeTabMetadata(const QString& targetObjectName,
                                            const QString& toolGroup) {
  m_homeTabObjectName = targetObjectName.trimmed();
  m_homeTabToolGroup = toolGroup.trimmed();
}

bool DetachablePaneHost::matchesTabWidgetPage(const QWidget* page) const noexcept {
  if (!page) return false;
  if (m_content && page == m_content.data()) return true;
  if (m_placeholder && page == m_placeholder.data()) return true;
  if (!m_homeTabObjectName.isEmpty()) {
    const QString lazyObj = page->property("gl_lazy_tab_object_name").toString();
    const QString effObj = lazyObj.isEmpty() ? page->objectName() : lazyObj;
    if (effObj == m_homeTabObjectName) return true;
  }
  return false;
}

QWidget* DetachablePaneHost::ensureContentWidget() {
  if (!m_content && m_lazyResolver) {
    bindMaterializedContent(m_lazyResolver());
  }
  return m_content.data();
}

IDetachablePane* DetachablePaneHost::detachableInterface() const noexcept {
  return m_content ? dynamic_cast<IDetachablePane*>(m_content.data()) : nullptr;
}

void DetachablePaneHost::attachToTabSlot(QTabWidget* tabs,
                                         const QString& tabLabel,
                                         PaneDockArea homeArea) {
  disableEmbeddedWrapperChrome();
  m_homeKind = HomeKind::TabSlot;
  m_homeArea = homeArea;
  m_location = homeArea;
  m_lastDockedArea = homeArea;
  m_homeTabs = tabs;
  m_homeTabLabel = tabLabel;
  if (m_homeTabs && m_content) {
    m_homeTabIndex = m_homeTabs->indexOf(m_content);
    if (m_homeTabObjectName.isEmpty()) m_homeTabObjectName = m_content->objectName();
  }
}

void DetachablePaneHost::attachToSplitterSlot(QSplitter* splitter,
                                              int preferredIndex,
                                              int stretchFactor,
                                              PaneDockArea homeArea) {
  disableEmbeddedWrapperChrome();
  m_homeKind = HomeKind::SplitterSlot;
  m_homeArea = homeArea;
  m_location = homeArea;
  m_lastDockedArea = homeArea;
  m_homeSplitter = splitter;
  m_homeSplitterIndex = preferredIndex;
  m_homeSplitterStretch = stretchFactor;
}

void DetachablePaneHost::attachToManagedDockWidget(QDockWidget* dock,
                                                   PaneDockArea homeArea,
                                                   ManagedDockMoveHandler customMoveHandler) {
  disableEmbeddedWrapperChrome();
  if (m_managedDock) m_managedDock->removeEventFilter(this);
  m_homeKind = HomeKind::ManagedDock;
  m_managedDock = dock;
  m_managedDockMoveHandler = std::move(customMoveHandler);
  m_homeArea = homeArea;
  const bool dockFloating = dock && (dock->isFloating() || dock->isWindow() ||
                                     (dock->windowFlags() & Qt::Window));
  m_location = dockFloating ? PaneDockArea::Floating : homeArea;
  m_lastDockedArea = (homeArea == PaneDockArea::Floating) ? PaneDockArea::Right : homeArea;
  if (m_managedDock) m_managedDock->installEventFilter(this);
  syncAllButtons();
}

bool DetachablePaneHost::eventFilter(QObject* watched, QEvent* event) {
  if (m_homeKind == HomeKind::ManagedDock && watched == m_managedDock.data() && event &&
      event->type() == QEvent::Close && !m_destroying) {
    auto* ce = static_cast<QCloseEvent*>(event);
    // Spontaneous window-manager close [X] on a floating sidebar dock auto-redocks cleanly
    // without destroying or losing the pane; programmatic dock->close() (or ExecutionControlDock)
    // preserves normal panel hide behavior.
    if (ce->spontaneous() && isFloating() && m_homeArea != PaneDockArea::Floating) {
      ce->ignore();
      redock(true);
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void DetachablePaneHost::setMainWindow(QMainWindow* mainWindow) { m_mainWindow = mainWindow; }

void DetachablePaneHost::ensurePlaceholderWidget() {
  if (m_placeholder) return;
  auto* box = new QWidget();
  box->setObjectName(
      QStringLiteral("detachablePanePlaceholder_%1").arg(sanitizeIdentifier(m_paneId)));
  if (!m_homeTabObjectName.isEmpty()) {
    box->setProperty("gl_lazy_tab_object_name", m_homeTabObjectName);
  }
  if (!m_homeTabToolGroup.isEmpty()) {
    box->setProperty("gl_lazy_tool_group", m_homeTabToolGroup);
  }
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
  redockBtn->setAccessibleName(
      tr("Redock %1 back to %2").arg(m_title, displayNameForArea(m_homeArea)));
  connect(redockBtn, &QPushButton::clicked, this, [this]() { moveToArea(m_homeArea, true); });
  btnRow->addWidget(redockBtn);
  btnRow->addStretch(1);
  lay->addLayout(btnRow);
  lay->addStretch(1);
  m_placeholder = box;
}

void DetachablePaneHost::swapHomeToPlaceholder() {
  if (!m_content) return;
  if (m_homeKind == HomeKind::EmbeddedWrapper && m_embeddedLayout) {
    if (m_embeddedHeader) m_embeddedHeader->hide();
    ensurePlaceholderWidget();
    m_embeddedLayout->removeWidget(m_content);
    if (m_embeddedLayout->indexOf(m_placeholder) < 0) {
      m_embeddedLayout->addWidget(m_placeholder, 1);
    }
    m_placeholder->show();
  } else if (m_homeKind == HomeKind::TabSlot && m_homeTabs) {
    const int idx = m_homeTabs->indexOf(m_content);
    if (idx >= 0) {
      const bool wasCurrent = (m_homeTabs->currentIndex() == idx);
      const bool wasTabVisible = m_homeTabs->isTabVisible(idx);
      m_homeTabIndex = idx;
      m_homeTabLabel = m_homeTabs->tabText(idx);
      if (m_homeTabObjectName.isEmpty()) m_homeTabObjectName = m_content->objectName();
      if (m_homeTabToolGroup.isEmpty()) {
        m_homeTabToolGroup = m_content->property("gl_lazy_tool_group").toString();
      }
      ensurePlaceholderWidget();
      if (!m_homeTabObjectName.isEmpty()) {
        m_placeholder->setProperty("gl_lazy_tab_object_name", m_homeTabObjectName);
      }
      if (!m_homeTabToolGroup.isEmpty()) {
        m_placeholder->setProperty("gl_lazy_tool_group", m_homeTabToolGroup);
      }
      m_homeTabs->blockSignals(true);
      m_homeTabs->removeTab(idx);
      m_homeTabs->insertTab(idx, m_placeholder, m_homeTabLabel);
      m_homeTabs->setTabVisible(idx, wasTabVisible);
      if (wasCurrent) m_homeTabs->setCurrentIndex(idx);
      m_homeTabs->blockSignals(false);
    }
  } else if (m_homeKind == HomeKind::SplitterSlot && m_homeSplitter) {
    const int idx = m_homeSplitter->indexOf(m_content);
    if (idx >= 0) m_homeSplitterIndex = idx;
  }
  if (m_placeholder) {
    if (auto* lbl = m_placeholder->findChild<QLabel*>(QStringLiteral("gitPanePlaceholderLabel"))) {
      lbl->setText(tr("%1 is currently in %2.").arg(m_title, displayNameForArea(m_location)));
    }
  }
}

void DetachablePaneHost::restoreContentToHome() {
  if (!m_content) return;
  if (m_homeKind == HomeKind::EmbeddedWrapper && m_embeddedLayout) {
    if (m_placeholder) {
      m_embeddedLayout->removeWidget(m_placeholder);
      m_placeholder->setParent(nullptr);
      m_placeholder->hide();
    }
    if (m_embeddedHeader) m_embeddedHeader->show();
    if (m_embeddedLayout->indexOf(m_content) < 0) {
      m_content->setParent(this);
      m_embeddedLayout->addWidget(m_content, 1);
    }
    m_content->show();
  } else if (m_homeKind == HomeKind::TabSlot && m_homeTabs) {
    const int phIdx = m_placeholder ? m_homeTabs->indexOf(m_placeholder) : -1;
    const bool wasCurrent = (phIdx >= 0 && m_homeTabs->currentIndex() == phIdx);
    const bool wasTabVisible = (phIdx >= 0) ? m_homeTabs->isTabVisible(phIdx) : true;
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
      const int insIdx = m_homeTabs->insertTab(
          targetIdx, m_content, m_homeTabLabel.isEmpty() ? m_title : m_homeTabLabel);
      m_homeTabs->setTabVisible(insIdx, wasTabVisible);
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
  const QString cleanId = sanitizeIdentifier(m_paneId);
  dock->setObjectName(QStringLiteral("DetachablePaneDock_%1").arg(cleanId));
  dock->setAllowedAreas(Qt::BottomDockWidgetArea | Qt::LeftDockWidgetArea |
                        Qt::RightDockWidgetArea);
  dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                    QDockWidget::DockWidgetClosable);
  applyResizableBounds(dock);

  auto* titleBar = new QWidget(dock);
  titleBar->setObjectName(QStringLiteral("gitPaneDockTitleBar"));
  titleBar->setFocusPolicy(Qt::ClickFocus);
  titleBar->setAccessibleName(tr("%1 dock title bar").arg(m_title));
  titleBar->setContextMenuPolicy(Qt::CustomContextMenu);
  auto* tbLay = new QHBoxLayout(titleBar);
  tbLay->setContentsMargins(6, 3, 6, 3);
  tbLay->setSpacing(6);

  m_dockTitlePopOutBtn = createPopOutToolButton(
      titleBar, QStringLiteral("gitPaneDockPopOutBtn_%1").arg(cleanId), m_title);
  connect(m_dockTitlePopOutBtn, &QToolButton::clicked, this, &DetachablePaneHost::togglePopOut);

  auto* titleLbl = new QLabel(m_title, titleBar);
  titleLbl->setObjectName(QStringLiteral("gitPaneDockTitleLabel"));

  tbLay->addWidget(m_dockTitlePopOutBtn);
  tbLay->addWidget(titleLbl, 1);
  connect(titleBar, &QWidget::customContextMenuRequested, this, [this, titleBar](const QPoint& p) {
    showContextMenu(titleBar->mapToGlobal(p), titleBar);
  });
  dock->setTitleBarWidget(titleBar);
  dock->setOnCloseRequested([this]() { handleExternalWindowClosed(); });

  connect(dock, &QDockWidget::topLevelChanged, this, [this](bool floating) {
    if (m_suppressDockSignals || m_destroying || !m_externalDock) return;
    const bool wasFloating = isFloating();
    if (floating) {
      if (m_location != PaneDockArea::Floating) m_lastDockedArea = m_location;
      m_location = PaneDockArea::Floating;
      syncAllButtons();
      notifyDetachedIfChanged(wasFloating);
      persistState();
      emit locationChanged(m_paneId, m_location);
      return;
    }
    if (QMainWindow* hostMw = resolveMainWindow()) {
      const Qt::DockWidgetArea area = hostMw->dockWidgetArea(m_externalDock);
      if (area == Qt::BottomDockWidgetArea && m_homeArea == PaneDockArea::Bottom) {
        moveToArea(PaneDockArea::Bottom, true);
      } else if (area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea) {
        const PaneDockArea mapped =
            (area == Qt::LeftDockWidgetArea) ? PaneDockArea::Left : PaneDockArea::Right;
        m_location = mapped;
        m_lastDockedArea = mapped;
        syncAllButtons();
        notifyDetachedIfChanged(wasFloating);
        persistState();
        emit locationChanged(m_paneId, m_location);
      }
    }
  });

  connect(dock, &QDockWidget::dockLocationChanged, this, [this](Qt::DockWidgetArea area) {
    if (m_suppressDockSignals || m_destroying || !m_externalDock || m_externalDock->isFloating()) {
      return;
    }
    if (area == Qt::BottomDockWidgetArea && m_homeArea == PaneDockArea::Bottom) {
      moveToArea(PaneDockArea::Bottom, true);
    } else if (area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea) {
      const PaneDockArea mapped =
          (area == Qt::LeftDockWidgetArea) ? PaneDockArea::Left : PaneDockArea::Right;
      m_location = mapped;
      m_lastDockedArea = mapped;
      syncAllButtons();
      persistState();
      emit locationChanged(m_paneId, m_location);
    }
  });

  m_externalDock = dock;
  if (auto* guard = DockOwnershipGuard::forWindow(mw)) {
    guard->registerDock(dock);
  }
  reloadStyle();
}

void DetachablePaneHost::ensureStandaloneFloatingWindow() {
  if (m_standaloneWin) {
    applyResizableBounds(m_standaloneWin.data());
    if (auto* guard = DockOwnershipGuard::forWindow(resolveMainWindow())) {
      guard->registerFloatingPopout(m_standaloneWin.data(), m_title);
    }
    return;
  }
  auto* win = new CloseInterceptFloatingWindow();
  const QString cleanId = sanitizeIdentifier(m_paneId);
  win->setObjectName(QStringLiteral("GitPaneFloatingWindow_%1").arg(cleanId));
  win->setWindowTitle(m_title);

  auto* root = new QVBoxLayout(win);
  root->setContentsMargins(4, 4, 4, 4);
  root->setSpacing(4);
  root->setSizeConstraint(QLayout::SetDefaultConstraint);

  auto* hdr = new QWidget(win);
  hdr->setObjectName(QStringLiteral("gitPaneFloatingHeader"));
  hdr->setFocusPolicy(Qt::ClickFocus);
  hdr->setAccessibleName(tr("%1 floating header").arg(m_title));
  hdr->setContextMenuPolicy(Qt::CustomContextMenu);
  auto* hdrLay = new QHBoxLayout(hdr);
  hdrLay->setContentsMargins(6, 3, 6, 3);
  hdrLay->setSpacing(6);

  m_standalonePopOutBtn = createPopOutToolButton(
      hdr, QStringLiteral("gitPaneFloatingPopOutBtn_%1").arg(cleanId), m_title);
  connect(m_standalonePopOutBtn, &QToolButton::clicked, this, &DetachablePaneHost::togglePopOut);

  auto* lbl = new QLabel(m_title, hdr);
  lbl->setObjectName(QStringLiteral("gitPaneFloatingTitleLabel"));

  hdrLay->addWidget(m_standalonePopOutBtn);
  hdrLay->addWidget(lbl, 1);
  connect(hdr, &QWidget::customContextMenuRequested, this, [this, hdr](const QPoint& p) {
    showContextMenu(hdr->mapToGlobal(p), hdr);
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
    moveToArea(m_homeArea, true);
  }
}

void DetachablePaneHost::notifyManagedDockStateChanged(PaneDockArea newArea) {
  if (m_destroying || m_location == newArea) return;
  const bool wasFloating = isFloating();
  if (newArea == PaneDockArea::Floating && m_location != PaneDockArea::Floating) {
    m_lastDockedArea = m_location;
  } else if (newArea != PaneDockArea::Floating) {
    m_lastDockedArea = newArea;
  }
  m_location = newArea;
  syncAllButtons();
  notifyDetachedIfChanged(wasFloating);
  emit locationChanged(m_paneId, m_location);
}

bool DetachablePaneHost::moveToArea(const QString& areaName, bool persist) {
  const auto parsed = parsePaneDockArea(areaName);
  if (!parsed.has_value()) return false;
  return moveToArea(*parsed, persist);
}

bool DetachablePaneHost::moveToArea(PaneDockArea area, bool persist) {
  if (m_destroying) return false;
  const bool wasFloating = isFloating();

  if (m_homeKind == HomeKind::ManagedDock) {
    if (!m_managedDock) return false;
    if (area == PaneDockArea::Floating && m_location != PaneDockArea::Floating) {
      m_lastDockedArea = m_location;
    } else if (area != PaneDockArea::Floating) {
      m_lastDockedArea = area;
    }
    if (m_managedDockMoveHandler && !m_managedDockMoveHandler(m_managedDock.data(), area)) {
      return false;
    }
    m_location = area;
    syncAllButtons();
    notifyDetachedIfChanged(wasFloating);
    if (persist) persistState();
    emit locationChanged(m_paneId, m_location);
    return true;
  }

  if (area == m_homeArea && m_location == m_homeArea && !m_content) return true;
  if (!ensureContentWidget()) return false;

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

  if (area == m_homeArea) {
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
  } else if (area == PaneDockArea::Left || area == PaneDockArea::Right ||
             area == PaneDockArea::Bottom) {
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
      const Qt::DockWidgetArea qtArea =
          (area == PaneDockArea::Left)
              ? Qt::LeftDockWidgetArea
              : ((area == PaneDockArea::Right) ? Qt::RightDockWidgetArea
                                               : Qt::BottomDockWidgetArea);
      mw->addDockWidget(qtArea, m_externalDock);
      m_externalDock->show();
      m_externalDock->raise();
      m_content->show();
    } else {
      restoreContentToHome();
      area = m_homeArea;
    }
  } else {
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
    if (auto* guard = DockOwnershipGuard::forWindow(mw)) {
      guard->registerFloatingPopout(m_standaloneWin.data(), m_title);
    }
    applySavedFloatingGeometry(m_standaloneWin.data());
    m_standaloneWin->show();
    m_standaloneWin->raise();
    m_standaloneWin->activateWindow();
    m_content->show();
  }

  m_location = area;
  if (m_placeholder) {
    if (auto* lbl = m_placeholder->findChild<QLabel*>(QStringLiteral("gitPanePlaceholderLabel"))) {
      lbl->setText(tr("%1 is currently in %2.").arg(m_title, displayNameForArea(m_location)));
    }
  }
  m_suppressDockSignals = false;
  syncAllButtons();
  notifyDetachedIfChanged(wasFloating);
  if (persist) persistState();
  emit locationChanged(m_paneId, m_location);
  return true;
}

bool DetachablePaneHost::popOut(bool persist) { return moveToArea(PaneDockArea::Floating, persist); }

bool DetachablePaneHost::redock(bool persist) {
  const PaneDockArea target =
      (m_lastDockedArea == PaneDockArea::Floating)
          ? ((m_homeArea == PaneDockArea::Floating) ? PaneDockArea::Right : m_homeArea)
          : m_lastDockedArea;
  return moveToArea(target, persist);
}

void DetachablePaneHost::togglePopOut() {
  if (isFloating()) {
    redock(true);
  } else {
    popOut(true);
  }
}

}  // namespace gridlock::ui
