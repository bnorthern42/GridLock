/**
 * @file LazyWidgetHost.hpp
 * @brief Lightweight on-demand materialization wrappers for inactive bottom tabs and hidden docks.
 *
 * Keeps `QTabWidget` tab indices/labels and `QDockWidget` object names intact for
 * `QMainWindow::saveState()` / `restoreState()` while deferring heavy widget construction
 * until first visibility, tab activation, or programmatic accessor invocation.
 */

#pragma once

#include <QDockWidget>
#include <QFrame>
#include <QIcon>
#include <QLayout>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScopedValueRollback>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QString>
#include <QTabWidget>
#include <QTableView>
#include <QTextBrowser>
#include <QTextEdit>
#include <QTreeView>
#include <QVBoxLayout>
#include <QVariant>
#include <QWidget>
#include <functional>
#include <utility>

namespace gridlock::ui {

namespace lazy_detail {

inline void harmonizeMaterializedTabChrome(QWidget* page) {
  if (!page) return;
  page->setContentsMargins(0, 0, 0, 0);
  if (QLayout* pl = page->layout()) {
    pl->setContentsMargins(0, 0, 0, 0);
    pl->setSpacing(0);
  }
  const auto frames = page->findChildren<QFrame*>();
  for (QFrame* f : frames) {
    if (qobject_cast<QPlainTextEdit*>(f) || qobject_cast<QTextEdit*>(f) ||
        qobject_cast<QTextBrowser*>(f) || qobject_cast<QListWidget*>(f) ||
        qobject_cast<QTreeView*>(f) || qobject_cast<QTableView*>(f)) {
      f->setFrameShape(QFrame::NoFrame);
    }
  }
}

}  // namespace lazy_detail

/**
 * @class LazyTabPlaceholder
 * @brief Lightweight `QTabWidget` page placeholder that swaps itself for a real widget on demand.
 */
class LazyTabPlaceholder final : public QWidget {
 public:
  LazyTabPlaceholder(const QString& targetObjectName,
                     const QString& toolGroup,
                     std::function<QWidget*()> factory,
                     QTabWidget* tabWidget = nullptr)
      : QWidget(tabWidget),
        m_targetObjectName(targetObjectName),
        m_toolGroup(toolGroup),
        m_factory(std::move(factory)),
        m_tabWidget(tabWidget) {
    setObjectName(QStringLiteral("LazyTabPlaceholder_") + targetObjectName);
    setProperty("gl_lazy_tab_object_name", targetObjectName);
    setProperty("gl_lazy_tool_group", toolGroup);
    setContentsMargins(0, 0, 0, 0);
  }

  void attachToTabWidget(QTabWidget* tabs) { m_tabWidget = tabs; }

  [[nodiscard]] bool isMaterialized() const noexcept { return m_widget != nullptr; }
  [[nodiscard]] QWidget* materializedWidget() const noexcept { return m_widget.data(); }
  [[nodiscard]] QString targetObjectName() const { return m_targetObjectName; }
  [[nodiscard]] QString toolGroup() const { return m_toolGroup; }

  QWidget* ensureMaterialized() {
    if (m_widget) return m_widget.data();
    if (m_materializing || !m_factory) return nullptr;
    const QPointer<LazyTabPlaceholder> self(this);
    QScopedValueRollback<bool> guard(m_materializing, true);
    auto factory = std::move(m_factory);
    m_factory = {};
    QWidget* created = factory();
    if (!self || !created) return nullptr;
    m_widget = created;
    lazy_detail::harmonizeMaterializedTabChrome(created);

    if (m_tabWidget) {
      const int idx = m_tabWidget->indexOf(this);
      if (idx >= 0) {
        const QString text = m_tabWidget->tabText(idx);
        const QIcon icon = m_tabWidget->tabIcon(idx);
        const QString tip = m_tabWidget->tabToolTip(idx);
        const QString whatsThis = m_tabWidget->tabWhatsThis(idx);
        const bool wasVisible = m_tabWidget->isTabVisible(idx);
        const bool wasCurrent = (m_tabWidget->currentIndex() == idx);
        const QSignalBlocker blocker(m_tabWidget);
        m_tabWidget->removeTab(idx);
        m_tabWidget->insertTab(idx, created, icon, text);
        if (!tip.isEmpty()) m_tabWidget->setTabToolTip(idx, tip);
        if (!whatsThis.isEmpty()) m_tabWidget->setTabWhatsThis(idx, whatsThis);
        m_tabWidget->setTabVisible(idx, wasVisible);
        if (wasCurrent) m_tabWidget->setCurrentIndex(idx);
        hide();
        deleteLater();
        return created;
      }
    }

    auto* lay = qobject_cast<QVBoxLayout*>(layout());
    if (!lay) {
      lay = new QVBoxLayout(this);
      lay->setContentsMargins(0, 0, 0, 0);
      lay->setSpacing(0);
    }
    created->setParent(this);
    lay->addWidget(created, 1);
    return created;
  }

 private:
  QString m_targetObjectName;
  QString m_toolGroup;
  std::function<QWidget*()> m_factory;
  QPointer<QTabWidget> m_tabWidget;
  QPointer<QWidget> m_widget;
  bool m_materializing = false;
};

/**
 * @class LazyDockHost
 * @brief Lightweight placeholder mounted inside a hidden `QDockWidget` shell until first show or access.
 */
class LazyDockHost final : public QWidget {
 public:
  LazyDockHost(const QString& dockObjectName,
               std::function<QWidget*()> factory,
               QDockWidget* ownerDock)
      : QWidget(ownerDock),
        m_dockObjectName(dockObjectName),
        m_factory(std::move(factory)),
        m_ownerDock(ownerDock) {
    setObjectName(QStringLiteral("LazyDockPlaceholder_") + dockObjectName);
    setProperty("gl_lazy_dock_object_name", dockObjectName);
    setContentsMargins(0, 0, 0, 0);
    setMinimumWidth(150);
    setMaximumWidth(QWIDGETSIZE_MAX);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    if (ownerDock) {
      ownerDock->installEventFilter(this);
      QPointer<LazyDockHost> self(this);
      QObject::connect(ownerDock, &QDockWidget::visibilityChanged, this, [self](bool visible) {
        if (!self || !visible || !self->m_ownerDock) return;
        QWidget* win = self->m_ownerDock->window();
        if (win && !win->property("gl_ctor_done").toBool()) return;
        if (!self->m_ownerDock->isHidden()) {
          (void)self->ensureMaterialized();
        }
      });
      if (QAction* toggleAct = ownerDock->toggleViewAction()) {
        QObject::connect(toggleAct, &QAction::triggered, this, [self](bool checked) {
          if (self && checked) (void)self->ensureMaterialized();
        });
      }
    }
  }

  [[nodiscard]] bool isMaterialized() const noexcept { return m_widget != nullptr; }
  [[nodiscard]] QWidget* materializedWidget() const noexcept { return m_widget.data(); }
  [[nodiscard]] QString dockObjectName() const { return m_dockObjectName; }

  QWidget* ensureMaterialized() {
    if (m_widget) return m_widget.data();
    if (m_materializing || !m_factory) return nullptr;
    const QPointer<LazyDockHost> self(this);
    QScopedValueRollback<bool> guard(m_materializing, true);
    auto factory = std::move(m_factory);
    m_factory = {};
    QWidget* created = factory();
    if (!self || !created) return nullptr;
    m_widget = created;

    if (m_ownerDock) {
      m_ownerDock->removeEventFilter(this);
      created->setMinimumWidth(150);
      created->setMaximumWidth(QWIDGETSIZE_MAX);
      created->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
      m_ownerDock->setWidget(created);
      hide();
      deleteLater();
    }
    return created;
  }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == m_ownerDock && event &&
        (event->type() == QEvent::Show || event->type() == QEvent::ShowToParent)) {
      const QPointer<LazyDockHost> self(this);
      QWidget* win = m_ownerDock ? m_ownerDock->window() : nullptr;
      if ((!win || win->property("gl_ctor_done").toBool()) && m_ownerDock && !m_ownerDock->isHidden()) {
        (void)ensureMaterialized();
      }
      if (!self) return false;
    }
    return QWidget::eventFilter(watched, event);
  }

  void showEvent(QShowEvent* event) override {
    QWidget::showEvent(event);
    if (!m_ownerDock) return;
    QWidget* win = m_ownerDock->window();
    if (win && !win->property("gl_ctor_done").toBool()) return;
    if (!m_ownerDock->isHidden()) {
      (void)ensureMaterialized();
    }
  }

 private:
  QString m_dockObjectName;
  std::function<QWidget*()> m_factory;
  QPointer<QDockWidget> m_ownerDock;
  QPointer<QWidget> m_widget;
  bool m_materializing = false;
};

[[nodiscard]] inline QString effectiveTabObjectName(const QWidget* page) {
  if (!page) return {};
  const QString lazyName = page->property("gl_lazy_tab_object_name").toString();
  return !lazyName.isEmpty() ? lazyName : page->objectName();
}

[[nodiscard]] inline QString effectiveTabToolGroup(const QWidget* page) {
  if (!page) return {};
  return page->property("gl_lazy_tool_group").toString();
}

[[nodiscard]] inline bool isLazyPlaceholderWidget(const QWidget* page) {
  return page != nullptr &&
         (dynamic_cast<const LazyTabPlaceholder*>(page) != nullptr ||
          dynamic_cast<const LazyDockHost*>(page) != nullptr);
}

}  // namespace gridlock::ui
