/**
 * @file PaneLayoutController.cpp
 * @brief Implementation of PaneLayoutController registry and Lua `gl.layout.*` Q_INVOKABLE bridge.
 */

#include "PaneLayoutController.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QDockWidget>
#include <QMainWindow>

#include <utility>

namespace gridlock::ui {

namespace {

constexpr const char* kAppPropertyKey = "_gridlock_pane_layout_controller";

QVariantMap makeError(const QString& msg) {
  QVariantMap out;
  out.insert(QStringLiteral("ok"), false);
  out.insert(QStringLiteral("error"), msg);
  return out;
}

QVariantMap makeOk() {
  QVariantMap out;
  out.insert(QStringLiteral("ok"), true);
  return out;
}

}  // namespace

PaneLayoutController::PaneLayoutController(QMainWindow* mainWindow, QObject* parent)
    : QObject(parent), m_mainWindow(mainWindow) {
  setObjectName(QStringLiteral("PaneLayoutController"));
  if (QCoreApplication* app = QCoreApplication::instance()) {
    app->setProperty(kAppPropertyKey, QVariant::fromValue<QObject*>(this));
  }
  if (auto* qapp = qobject_cast<QApplication*>(QCoreApplication::instance())) {
    connect(qapp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
      if (!now) return;
      if (DetachablePaneHost* hit = hostForWidget(now)) {
        m_lastFocusedHost = hit;
      }
    });
  }
}

PaneLayoutController::~PaneLayoutController() {
  if (QCoreApplication* app = QCoreApplication::instance()) {
    if (app->property(kAppPropertyKey).value<QObject*>() == this) {
      app->setProperty(kAppPropertyKey, QVariant());
    }
  }
}

void PaneLayoutController::addEnsurePanesCallback(std::function<void()> cb) {
  if (!cb) return;
  m_ensureCallbacks.push_back(std::move(cb));
  m_initializedCallbacks = false;
}

void PaneLayoutController::setEnsurePanesCallback(std::function<void()> cb) {
  m_ensureCallbacks.clear();
  if (cb) m_ensureCallbacks.push_back(std::move(cb));
  m_initializedCallbacks = false;
}

void PaneLayoutController::ensureInitialized() {
  if (m_ensuring || m_initializedCallbacks) return;
  m_ensuring = true;
  m_initializedCallbacks = true;
  for (const auto& cb : m_ensureCallbacks) {
    if (cb) cb();
  }
  m_ensuring = false;
}

void PaneLayoutController::registerPane(DetachablePaneHost* host) {
  if (!host || host->paneId().isEmpty()) return;
  const QString id = host->paneId();
  if (m_mainWindow) host->setMainWindow(m_mainWindow.data());
  if (m_hosts.value(id).data() == host) return;
  if (!m_orderedIds.contains(id)) {
    m_orderedIds.push_back(id);
  }
  m_hosts.insert(id, host);
  disconnect(host, &DetachablePaneHost::locationChanged, this, nullptr);
  connect(host, &DetachablePaneHost::locationChanged, this,
          [this](const QString& paneId, PaneDockArea area) {
            emit paneLocationChanged(paneId, paneDockAreaToString(area));
          });
  disconnect(host, &QObject::destroyed, this, nullptr);
  connect(host, &QObject::destroyed, this, [this, id, host]() {
    if (m_lastFocusedHost.data() == host) {
      m_lastFocusedHost.clear();
    }
    if (m_hosts.value(id).data() == host || m_hosts.value(id).isNull()) {
      m_hosts.remove(id);
      m_orderedIds.removeAll(id);
    }
  });
}

void PaneLayoutController::unregisterPane(const QString& paneId) {
  const QString clean = paneId.trimmed();
  if (clean.isEmpty()) return;
  if (m_lastFocusedHost && m_hosts.value(clean).data() == m_lastFocusedHost.data()) {
    m_lastFocusedHost.clear();
  }
  m_hosts.remove(clean);
  m_orderedIds.removeAll(clean);
}

DetachablePaneHost* PaneLayoutController::hostForWidget(const QWidget* widget) const {
  if (!widget) return nullptr;
  for (const QString& id : m_orderedIds) {
    DetachablePaneHost* host = m_hosts.value(id).data();
    if (!host) continue;
    if (const QWidget* content = host->contentWidget();
        content && (widget == content || content->isAncestorOf(widget))) {
      return host;
    }
    if (const QWidget* floatWin = host->floatingHostWidget();
        floatWin && (widget == floatWin || floatWin->isAncestorOf(widget))) {
      return host;
    }
    if (const QDockWidget* extDock = host->externalDockWidget();
        extDock && (widget == extDock || extDock->isAncestorOf(widget))) {
      return host;
    }
  }
  return nullptr;
}

DetachablePaneHost* PaneLayoutController::lastFocusedPaneHost() const noexcept {
  return m_lastFocusedHost.data();
}

void PaneLayoutController::setLastFocusedPaneHost(DetachablePaneHost* host) {
  m_lastFocusedHost = host;
}

bool PaneLayoutController::hasRegisteredPane(const QString& paneId) const {
  const QString clean = paneId.trimmed();
  if (clean.isEmpty()) return false;
  const auto it = m_hosts.constFind(clean);
  return it != m_hosts.constEnd() && !it.value().isNull();
}

DetachablePaneHost* PaneLayoutController::paneHost(const QString& paneId) {
  const QString clean = paneId.trimmed();
  if (clean.isEmpty()) return nullptr;
  if (const auto it = m_hosts.constFind(clean); it != m_hosts.constEnd() && it.value()) {
    return it.value().data();
  }
  ensureInitialized();
  const auto it = m_hosts.constFind(clean);
  if (it == m_hosts.constEnd()) return nullptr;
  return it.value().data();
}

void PaneLayoutController::restorePersistedLocations() {
  ensureInitialized();
  for (const QString& id : m_orderedIds) {
    if (DetachablePaneHost* host = m_hosts.value(id).data()) {
      host->restorePersistedLocation();
    }
  }
}

void PaneLayoutController::redockAllFloatingPanes() {
  for (const QString& id : m_orderedIds) {
    if (DetachablePaneHost* host = m_hosts.value(id).data()) {
      if (!host->isFloating() || host->homeArea() == PaneDockArea::Floating) continue;
      if (host->isManagedDock()) {
        const QDockWidget* d = host->externalDockWidget();
        if (!d || d->isHidden()) continue;
      }
      (void)host->redock(true);
    }
  }
}

QStringList PaneLayoutController::listPanes() {
  ensureInitialized();
  QStringList out;
  out.reserve(m_orderedIds.size());
  for (const QString& id : m_orderedIds) {
    if (m_hosts.value(id)) out.push_back(id);
  }
  return out;
}

QVariantMap PaneLayoutController::getPaneLocation(const QString& paneId) {
  const QString cleanId = paneId.trimmed();
  if (cleanId.isEmpty()) {
    return makeError(QStringLiteral("pane_id must be a non-empty string"));
  }
  DetachablePaneHost* host = paneHost(cleanId);
  if (!host) {
    return makeError(QStringLiteral("unknown pane id '%1'").arg(cleanId));
  }
  QVariantMap out = makeOk();
  out.insert(QStringLiteral("location"), host->locationName());
  return out;
}

QVariantMap PaneLayoutController::movePane(const QString& paneId, const QString& area) {
  const QString cleanId = paneId.trimmed();
  if (cleanId.isEmpty()) {
    return makeError(QStringLiteral("pane_id must be a non-empty string"));
  }
  const auto parsed = parsePaneDockArea(area);
  if (!parsed) {
    return makeError(
        QStringLiteral("invalid dock area '%1' (expected bottom, left, right, or floating)")
            .arg(area.trimmed()));
  }
  DetachablePaneHost* host = paneHost(cleanId);
  if (!host) {
    return makeError(QStringLiteral("unknown pane id '%1'").arg(cleanId));
  }
  if (!host->moveToArea(*parsed, true)) {
    return makeError(QStringLiteral("failed to move pane '%1'").arg(cleanId));
  }
  return makeOk();
}

QVariantMap PaneLayoutController::popOutPane(const QString& paneId) {
  return movePane(paneId, QStringLiteral("floating"));
}

QVariantMap PaneLayoutController::redockPane(const QString& paneId) {
  const QString cleanId = paneId.trimmed();
  if (cleanId.isEmpty()) {
    return makeError(QStringLiteral("pane_id must be a non-empty string"));
  }
  DetachablePaneHost* host = paneHost(cleanId);
  if (!host) {
    return makeError(QStringLiteral("unknown pane id '%1'").arg(cleanId));
  }
  if (!host->redock(true)) {
    return makeError(QStringLiteral("failed to redock pane '%1'").arg(cleanId));
  }
  return makeOk();
}

}  // namespace gridlock::ui
