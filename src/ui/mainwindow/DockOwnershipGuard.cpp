/**
 * @file DockOwnershipGuard.cpp
 * @brief Implementation of DockOwnershipGuard enforcing originating MainWindow ownership,
 *        queued foreign-dock rejection, multi-window floating title tags, and safe teardown.
 */

#include "DockOwnershipGuard.hpp"

#include <QChildEvent>
#include <QDockWidget>
#include <QEvent>
#include <QMainWindow>
#include <QSplitter>
#include <QStatusBar>
#include <QTimer>
#include <QVariant>
#include <QWidget>

#include <atomic>

namespace gridlock::ui {

namespace {

constexpr const char* kGuardInstanceProp = "gl_dock_ownership_guard_ptr";
constexpr const char* kDockWiredProp = "gl_dock_ownership_wired";
constexpr const char* kRejectingForeignProp = "gl_rejecting_foreign_dock";
constexpr const char* kRedockingOwnedProp = "gl_redocking_owned_dock";

struct ActiveWindowEntry {
  uint64_t id = 0;
  QPointer<QMainWindow> window;
  QPointer<DockOwnershipGuard> guard;
};

QVector<ActiveWindowEntry>& activeWindowRegistry() {
  static QVector<ActiveWindowEntry> registry;
  return registry;
}

void pruneDeadRegistryEntries() {
  auto& reg = activeWindowRegistry();
  for (int i = reg.size() - 1; i >= 0; --i) {
    if (reg[i].window.isNull() || reg[i].guard.isNull()) {
      reg.removeAt(i);
    }
  }
}

uint64_t nextWindowInstanceId() {
  static std::atomic<uint64_t> counter{1};
  return counter.fetch_add(1, std::memory_order_relaxed);
}

QMainWindow* findWindowById(uint64_t id) {
  if (id == 0) return nullptr;
  pruneDeadRegistryEntries();
  for (const auto& entry : activeWindowRegistry()) {
    if (entry.id == id && !entry.window.isNull()) {
      return entry.window.data();
    }
  }
  return nullptr;
}

DockOwnershipGuard* findGuardById(uint64_t id) {
  if (id == 0) return nullptr;
  pruneDeadRegistryEntries();
  for (const auto& entry : activeWindowRegistry()) {
    if (entry.id == id && !entry.guard.isNull()) {
      return entry.guard.data();
    }
  }
  return nullptr;
}

QString deriveFallbackLabel(const QMainWindow* mw, uint64_t id) {
  if (mw) {
    const QString title = mw->windowTitle().trimmed();
    const QString prefix = QStringLiteral("GridLock - ");
    if (title.startsWith(prefix)) {
      const QString tail = title.mid(prefix.size()).trimmed();
      if (!tail.isEmpty() && tail != QLatin1String("MPI Graphical Debugger")) {
        return tail;
      }
    }
  }
  return QStringLiteral("Window %1").arg(id);
}

}  // namespace

DockOwnershipGuard::DockOwnershipGuard(QMainWindow* ownerWindow)
    : QObject(ownerWindow), m_owner(ownerWindow), m_ownerId(nextWindowInstanceId()) {
  if (!m_owner) return;

  m_owner->setProperty(kWindowInstanceIdProp, QVariant::fromValue<qulonglong>(m_ownerId));
  m_owner->setProperty(kGuardInstanceProp, QVariant::fromValue<QObject*>(this));
  m_owner->installEventFilter(this);

  pruneDeadRegistryEntries();
  activeWindowRegistry().append(ActiveWindowEntry{m_ownerId, m_owner, this});
  m_registered = true;

  for (QDockWidget* dock : m_owner->findChildren<QDockWidget*>()) {
    registerDock(dock);
  }
  refreshAllActiveWindowsTitles();
}

DockOwnershipGuard::~DockOwnershipGuard() {
  if (m_owner && m_owner->property(kGuardInstanceProp).value<QObject*>() == this) {
    m_owner->setProperty(kGuardInstanceProp, QVariant());
  }
  for (const auto& pending : m_pendingRejections) {
    if (pending) pending->setProperty(kRejectingForeignProp, false);
  }
  m_pendingRejections.clear();
  unregisterFromActiveWindows();
}

DockOwnershipGuard* DockOwnershipGuard::forWindow(const QMainWindow* window) {
  if (!window) return nullptr;
  return qobject_cast<DockOwnershipGuard*>(window->property(kGuardInstanceProp).value<QObject*>());
}

QMainWindow* DockOwnershipGuard::ownerWindowFor(const QWidget* widget) {
  if (!widget) return nullptr;
  const uint64_t ownerId = widget->property(kOwnerWindowIdProp).toULongLong();
  return findWindowById(ownerId);
}

QString DockOwnershipGuard::baseTitleForWidget(const QWidget* widget) {
  if (!widget) return {};
  const QString stored = widget->property(kBaseWindowTitleProp).toString().trimmed();
  if (!stored.isEmpty()) return stored;
  return widget->windowTitle().trimmed();
}

int DockOwnershipGuard::activeWindowCount() {
  pruneDeadRegistryEntries();
  return activeWindowRegistry().size();
}

QString DockOwnershipGuard::ownerLabel() const {
  if (!m_projectLabel.trimmed().isEmpty()) return m_projectLabel.trimmed();
  return deriveFallbackLabel(m_owner.data(), m_ownerId);
}

void DockOwnershipGuard::setOwnerProjectLabel(const QString& label) {
  const QString trimmed = label.trimmed();
  if (m_projectLabel == trimmed) return;
  m_projectLabel = trimmed;
  refreshAllOwnedFloatingTitles();
}

bool DockOwnershipGuard::isForeignDock(const QDockWidget* dock) const {
  if (!dock) return false;
  const QVariant v = dock->property(kOwnerWindowIdProp);
  if (!v.isValid()) return false;
  const uint64_t dockOwnerId = v.toULongLong();
  return dockOwnerId != 0 && dockOwnerId != m_ownerId;
}

bool DockOwnershipGuard::isDockCurrentlyFloating(const QDockWidget* dock) {
  if (!dock) return false;
  return dock->isFloating() || dock->isWindow() || ((dock->windowFlags() & Qt::Window) != 0);
}

void DockOwnershipGuard::registerDock(QDockWidget* dock) {
  if (!dock || !m_owner || m_closing) return;
  if (isForeignDock(dock)) return;

  if (!dock->property(kOwnerWindowIdProp).isValid() ||
      dock->property(kOwnerWindowIdProp).toULongLong() == 0) {
    dock->setProperty(kOwnerWindowIdProp, QVariant::fromValue<qulonglong>(m_ownerId));
  }
  if (dock->property(kBaseWindowTitleProp).toString().trimmed().isEmpty()) {
    dock->setProperty(kBaseWindowTitleProp, dock->windowTitle().trimmed());
  }

  const Qt::DockWidgetArea curArea = m_owner->dockWidgetArea(dock);
  if (curArea != Qt::NoDockWidgetArea) {
    dock->setProperty(kLastDockAreaProp, static_cast<int>(curArea));
  }

  if (!m_ownedDocks.contains(dock)) {
    m_ownedDocks.append(dock);
  }

  if (!dock->property(kDockWiredProp).toBool()) {
    dock->setProperty(kDockWiredProp, true);
    QPointer<QDockWidget> guardedDock(dock);
    connect(dock, &QDockWidget::dockLocationChanged, this, [this, guardedDock](Qt::DockWidgetArea area) {
      if (!guardedDock || !m_owner || m_closing) return;
      if (guardedDock->parentWidget() == m_owner && area != Qt::NoDockWidgetArea) {
        guardedDock->setProperty(kLastDockAreaProp, static_cast<int>(area));
      }
    });
    connect(dock, &QDockWidget::topLevelChanged, this, [this, guardedDock](bool floating) {
      if (!guardedDock || !m_owner || m_closing) return;
      if (floating) {
        syncDockFloatingTitle(guardedDock.data());
        return;
      }
      // If a foreign QMainWindow temporarily adopted this dock during drag, yield to its queued rejection.
      if (auto* parentWin = qobject_cast<QMainWindow*>(guardedDock->parentWidget());
          parentWin && parentWin != m_owner) {
        return;
      }
      // Do not rip docks intentionally hosted inside an internal QSplitter belonging to m_owner.
      QWidget* ancestor = guardedDock->parentWidget();
      bool insideOwnSplitter = false;
      while (ancestor && ancestor != m_owner) {
        if (qobject_cast<QSplitter*>(ancestor)) insideOwnSplitter = true;
        ancestor = ancestor->parentWidget();
      }
      if (insideOwnSplitter && ancestor == m_owner) {
        syncDockFloatingTitle(guardedDock.data());
        return;
      }
      // Defer redocking onto m_owner so we never mutate QMainWindowLayout synchronously inside topLevelChanged.
      if (guardedDock->parentWidget() != m_owner ||
          m_owner->dockWidgetArea(guardedDock.data()) == Qt::NoDockWidgetArea) {
        if (!guardedDock->property(kRedockingOwnedProp).toBool()) {
          guardedDock->setProperty(kRedockingOwnedProp, true);
          QPointer<DockOwnershipGuard> selfGuard(this);
          QTimer::singleShot(0, this, [selfGuard, guardedDock]() {
            if (guardedDock) guardedDock->setProperty(kRedockingOwnedProp, false);
            if (!selfGuard || !guardedDock || !selfGuard->m_owner || selfGuard->m_closing) return;
            if (isDockCurrentlyFloating(guardedDock.data())) return;
            if (auto* curWin = qobject_cast<QMainWindow*>(guardedDock->parentWidget());
                curWin && curWin != selfGuard->m_owner) {
              return;
            }
            if (guardedDock->parentWidget() != selfGuard->m_owner ||
                selfGuard->m_owner->dockWidgetArea(guardedDock.data()) == Qt::NoDockWidgetArea) {
              const int savedAreaInt = guardedDock->property(kLastDockAreaProp).toInt();
              const Qt::DockWidgetArea targetArea =
                  (savedAreaInt != 0) ? static_cast<Qt::DockWidgetArea>(savedAreaInt) : Qt::RightDockWidgetArea;
              selfGuard->m_owner->addDockWidget(targetArea, guardedDock.data());
            }
            selfGuard->syncDockFloatingTitle(guardedDock.data());
          });
        }
        return;
      }
      syncDockFloatingTitle(guardedDock.data());
    });
  }
  syncDockFloatingTitle(dock);
}

void DockOwnershipGuard::registerFloatingPopout(QWidget* popout, const QString& baseTitle) {
  if (!popout || !m_owner || m_closing) return;
  const QVariant existingOwner = popout->property(kOwnerWindowIdProp);
  if (existingOwner.isValid() && existingOwner.toULongLong() != 0 &&
      existingOwner.toULongLong() != m_ownerId) {
    return;
  }
  popout->setProperty(kOwnerWindowIdProp, QVariant::fromValue<qulonglong>(m_ownerId));
  const QString cleanBase = !baseTitle.trimmed().isEmpty()
                                ? baseTitle.trimmed()
                                : baseTitleForWidget(popout);
  if (!cleanBase.isEmpty()) {
    popout->setProperty(kBaseWindowTitleProp, cleanBase);
  }
  if (!m_ownedPopouts.contains(popout)) {
    m_ownedPopouts.append(popout);
  }
  syncFloatingPopoutTitle(popout);
}

void DockOwnershipGuard::syncDockFloatingTitle(QDockWidget* dock) {
  if (!dock || !m_owner || isForeignDock(dock)) return;
  const QString base = baseTitleForWidget(dock);
  if (base.isEmpty()) return;
  const bool showTag = isDockCurrentlyFloating(dock) && activeWindowCount() >= 2;
  const QString desired = showTag ? QStringLiteral("%1 [%2]").arg(base, ownerLabel()) : base;
  if (dock->windowTitle() != desired) {
    dock->setWindowTitle(desired);
  }
}

void DockOwnershipGuard::syncFloatingPopoutTitle(QWidget* popout) {
  if (!popout || !m_owner) return;
  const QString base = baseTitleForWidget(popout);
  if (base.isEmpty()) return;
  const bool showTag = activeWindowCount() >= 2;
  const QString desired = showTag ? QStringLiteral("%1 [%2]").arg(base, ownerLabel()) : base;
  if (popout->windowTitle() != desired) {
    popout->setWindowTitle(desired);
  }
}

void DockOwnershipGuard::refreshAllOwnedFloatingTitles() {
  if (!m_owner || m_closing) return;
  for (int i = m_ownedDocks.size() - 1; i >= 0; --i) {
    if (m_ownedDocks[i].isNull()) {
      m_ownedDocks.removeAt(i);
      continue;
    }
    syncDockFloatingTitle(m_ownedDocks[i].data());
  }
  for (int i = m_ownedPopouts.size() - 1; i >= 0; --i) {
    if (m_ownedPopouts[i].isNull()) {
      m_ownedPopouts.removeAt(i);
      continue;
    }
    syncFloatingPopoutTitle(m_ownedPopouts[i].data());
  }
}

void DockOwnershipGuard::closeOwnedFloatingPopouts() {
  if (m_closing) return;
  m_closing = true;
  unregisterFromActiveWindows();

  for (const auto& dockPtr : m_ownedDocks) {
    if (QDockWidget* dock = dockPtr.data(); dock && isDockCurrentlyFloating(dock)) {
      dock->hide();
      dock->close();
    }
  }
  for (const auto& popPtr : m_ownedPopouts) {
    if (QWidget* pop = popPtr.data()) {
      // Hide standalone popouts (e.g. DetachablePaneHost) without firing close-to-redock intercepts
      // so persisted floating layout state is preserved during MainWindow teardown.
      pop->hide();
    }
  }
}

void DockOwnershipGuard::unregisterFromActiveWindows() {
  if (!m_registered) return;
  m_registered = false;
  auto& reg = activeWindowRegistry();
  for (int i = reg.size() - 1; i >= 0; --i) {
    if (reg[i].id == m_ownerId || reg[i].guard == this || reg[i].window.isNull()) {
      reg.removeAt(i);
    }
  }
  refreshAllActiveWindowsTitles();
}

void DockOwnershipGuard::refreshAllActiveWindowsTitles() {
  pruneDeadRegistryEntries();
  const auto snapshot = activeWindowRegistry();
  for (const auto& entry : snapshot) {
    if (entry.guard && !entry.guard->m_closing) {
      entry.guard->refreshAllOwnedFloatingTitles();
    }
  }
}

bool DockOwnershipGuard::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_owner && event && !m_closing) {
    if (event->type() == QEvent::ChildAdded) {
      auto* childEv = static_cast<QChildEvent*>(event);
      if (auto* dock = qobject_cast<QDockWidget*>(childEv->child())) {
        const QVariant ownerVar = dock->property(kOwnerWindowIdProp);
        const uint64_t dockOwnerId = ownerVar.isValid() ? ownerVar.toULongLong() : 0;
        if (dockOwnerId == 0) {
          registerDock(dock);
        } else if (dockOwnerId != m_ownerId) {
          scheduleRejectForeignDock(dock, dockOwnerId);
        }
      }
    } else if (event->type() == QEvent::WindowTitleChange) {
      refreshAllOwnedFloatingTitles();
    }
  }
  return QObject::eventFilter(watched, event);
}

void DockOwnershipGuard::scheduleRejectForeignDock(QDockWidget* foreignDock, uint64_t foreignOwnerId) {
  if (!foreignDock || foreignDock->property(kRejectingForeignProp).toBool()) return;
  foreignDock->setProperty(kRejectingForeignProp, true);
  if (!m_pendingRejections.contains(foreignDock)) {
    m_pendingRejections.append(foreignDock);
  }

  QPointer<DockOwnershipGuard> selfGuard(this);
  QPointer<QDockWidget> guardedDock(foreignDock);
  QPointer<QMainWindow> thisWin(m_owner);
  QTimer::singleShot(0, this, [selfGuard, guardedDock, thisWin, foreignOwnerId]() {
    if (selfGuard) {
      selfGuard->m_pendingRejections.removeAll(guardedDock);
    }
    if (!guardedDock) return;
    guardedDock->setProperty(kRejectingForeignProp, false);

    QMainWindow* realOwner = findWindowById(foreignOwnerId);
    DockOwnershipGuard* realGuard = findGuardById(foreignOwnerId);
    const QString title = baseTitleForWidget(guardedDock.data());
    const QString ownerName = realGuard ? realGuard->ownerLabel() : QStringLiteral("Window %1").arg(foreignOwnerId);

    if (thisWin && guardedDock->parentWidget() == thisWin) {
      thisWin->removeDockWidget(guardedDock.data());
    }

    if (realOwner && realGuard && !realGuard->m_closing) {
      const int savedAreaInt = guardedDock->property(kLastDockAreaProp).toInt();
      const Qt::DockWidgetArea area =
          (savedAreaInt != 0) ? static_cast<Qt::DockWidgetArea>(savedAreaInt) : Qt::RightDockWidgetArea;
      realOwner->addDockWidget(area, guardedDock.data());
      guardedDock->setFloating(true);
      guardedDock->show();
      guardedDock->raise();
      realGuard->syncDockFloatingTitle(guardedDock.data());
    } else {
      guardedDock->hide();
      guardedDock->close();
    }

    if (thisWin && thisWin->statusBar()) {
      thisWin->statusBar()->showMessage(
          tr("Popout '%1' belongs to '%2' and cannot be docked into this window.").arg(title, ownerName),
          5000);
    }
  });
}

}  // namespace gridlock::ui
