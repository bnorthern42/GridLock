/**
 * @file GitPaneLayoutController.cpp
 * @brief Implementation of GitPaneLayoutController registry and Lua Q_INVOKABLE bridge.
 */

#include "GitPaneLayoutController.hpp"

#include <QCoreApplication>
#include <QMainWindow>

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

GitPaneLayoutController::GitPaneLayoutController(QMainWindow* mainWindow, QObject* parent)
    : QObject(parent), m_mainWindow(mainWindow) {
  setObjectName(QStringLiteral("GitPaneLayoutController"));
  if (QCoreApplication* app = QCoreApplication::instance()) {
    app->setProperty(kAppPropertyKey, QVariant::fromValue<QObject*>(this));
  }
}

GitPaneLayoutController::~GitPaneLayoutController() {
  if (QCoreApplication* app = QCoreApplication::instance()) {
    if (app->property(kAppPropertyKey).value<QObject*>() == this) {
      app->setProperty(kAppPropertyKey, QVariant());
    }
  }
}

void GitPaneLayoutController::setEnsurePanesCallback(std::function<void()> cb) {
  m_ensurePanes = std::move(cb);
}

void GitPaneLayoutController::ensureInitialized() {
  if (!m_ensuring && m_ensurePanes && m_orderedIds.isEmpty()) {
    m_ensuring = true;
    m_ensurePanes();
    m_ensuring = false;
  }
}

void GitPaneLayoutController::registerPane(DetachablePaneHost* host) {
  if (!host || host->paneId().isEmpty()) return;
  const QString id = host->paneId();
  if (m_mainWindow) host->setMainWindow(m_mainWindow.data());
  if (m_hosts.value(id).data() == host) return;
  if (!m_orderedIds.contains(id)) {
    m_orderedIds.push_back(id);
  }
  m_hosts.insert(id, host);
  connect(host, &DetachablePaneHost::locationChanged, this,
          [this](const QString& paneId, PaneDockArea area) {
            emit paneLocationChanged(paneId, paneDockAreaToString(area));
          });
}

DetachablePaneHost* GitPaneLayoutController::paneHost(const QString& paneId) {
  ensureInitialized();
  const auto it = m_hosts.constFind(paneId.trimmed());
  if (it == m_hosts.constEnd()) return nullptr;
  return it.value().data();
}

void GitPaneLayoutController::restorePersistedLocations() {
  ensureInitialized();
  for (const QString& id : m_orderedIds) {
    if (DetachablePaneHost* host = m_hosts.value(id).data()) {
      host->restorePersistedLocation();
    }
  }
}

QStringList GitPaneLayoutController::listPanes() {
  ensureInitialized();
  QStringList out;
  out.reserve(m_orderedIds.size());
  for (const QString& id : m_orderedIds) {
    if (m_hosts.value(id)) out.push_back(id);
  }
  return out;
}

QVariantMap GitPaneLayoutController::getPaneLocation(const QString& paneId) {
  const QString cleanId = paneId.trimmed();
  if (cleanId.isEmpty()) {
    return makeError(QStringLiteral("pane_id must be a non-empty string"));
  }
  DetachablePaneHost* host = paneHost(cleanId);
  if (!host) {
    return makeError(QStringLiteral("unknown pane id '%1'").arg(cleanId));
  }
  QVariantMap out = makeOk();
  out.insert(QStringLiteral("location"), paneDockAreaToString(host->location()));
  return out;
}

QVariantMap GitPaneLayoutController::movePane(const QString& paneId, const QString& area) {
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
  if (!host->moveTo(*parsed, true)) {
    return makeError(QStringLiteral("failed to move pane '%1'").arg(cleanId));
  }
  return makeOk();
}

QVariantMap GitPaneLayoutController::popOutPane(const QString& paneId) {
  return movePane(paneId, QStringLiteral("floating"));
}

QVariantMap GitPaneLayoutController::redockPane(const QString& paneId) {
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
