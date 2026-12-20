/**
 * @file GitPaneLayoutController.hpp
 * @brief Central registry & Q_INVOKABLE bridge for detachable Git panes and Lua `gl.layout.*` control.
 */

#pragma once

#include "DetachablePaneHost.hpp"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

#include <functional>

class QMainWindow;

namespace gridlock::ui {

/**
 * @class GitPaneLayoutController
 * @brief Tracks registered Git DetachablePaneHost instances (`git.graph`, `git.inspector`,
 *        `git.staging`, `git.notes`, `git.history`, `git.worktrees`), bridges Lua `gl.layout.*`
 *        calls safely via QCoreApplication property lookup, and restores persisted pane locations.
 */
class GitPaneLayoutController final : public QObject {
  Q_OBJECT

 public:
  explicit GitPaneLayoutController(QMainWindow* mainWindow = nullptr, QObject* parent = nullptr);
  ~GitPaneLayoutController() override;

  /** @brief Installs an optional lazy materializer invoked before querying/moving panes. */
  void setEnsurePanesCallback(std::function<void()> cb);

  /** @brief Registers or replaces @p host under its canonical @c paneId(). */
  void registerPane(DetachablePaneHost* host);

  /** @brief Returns the registered host for @p paneId, or nullptr if unknown. */
  [[nodiscard]] DetachablePaneHost* paneHost(const QString& paneId);

  /** @brief Restores persisted locations for all currently registered panes. */
  void restorePersistedLocations();

  // --- Q_INVOKABLE bridge called by plugins/gridlock_lua/LuaBindingsLayout.cpp ---
  Q_INVOKABLE [[nodiscard]] QStringList listPanes();
  Q_INVOKABLE [[nodiscard]] QVariantMap getPaneLocation(const QString& paneId);
  Q_INVOKABLE [[nodiscard]] QVariantMap movePane(const QString& paneId, const QString& area);
  Q_INVOKABLE [[nodiscard]] QVariantMap popOutPane(const QString& paneId);
  Q_INVOKABLE [[nodiscard]] QVariantMap redockPane(const QString& paneId);

 signals:
  void paneLocationChanged(const QString& paneId, const QString& area);

 private:
  void ensureInitialized();

  QPointer<QMainWindow> m_mainWindow;
  std::function<void()> m_ensurePanes;
  bool m_ensuring = false;
  QStringList m_orderedIds;
  QHash<QString, QPointer<DetachablePaneHost>> m_hosts;
};

}  // namespace gridlock::ui
