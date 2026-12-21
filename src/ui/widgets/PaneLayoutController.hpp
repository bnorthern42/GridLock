/**
 * @file PaneLayoutController.hpp
 * @brief Central registry & Q_INVOKABLE bridge for all detachable GridLock panes and Lua `gl.layout.*`.
 */

#pragma once

#include "DetachablePaneHost.hpp"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <functional>
#include <vector>

class QMainWindow;

namespace gridlock::ui {

/**
 * @class PaneLayoutController
 * @brief Tracks every registered DetachablePaneHost across GridLock (Git, Debug/MPI/OpenMP,
 *        Binary/Memory, Terminal, Diagnostics, Explorer, Reference), exposes safe Q_INVOKABLE
 *        methods consumed by `plugins/gridlock_lua/LuaBindingsLayout.cpp`, and coordinates
 *        bulk redocking and persisted location restoration.
 */
class PaneLayoutController final : public QObject {
  Q_OBJECT

 public:
  explicit PaneLayoutController(QMainWindow* mainWindow = nullptr, QObject* parent = nullptr);
  ~PaneLayoutController() override;

  /** @brief Appends a lazy initializer callback invoked before listing or looking up panes. */
  void addEnsurePanesCallback(std::function<void()> cb);

  /** @brief Replaces or sets the primary lazy initializer callback. */
  void setEnsurePanesCallback(std::function<void()> cb);

  /** @brief Registers or updates @p host under its canonical @c paneId(). */
  void registerPane(DetachablePaneHost* host);

  /** @brief Removes @p paneId from the registry when a dynamic plugin pane is destroyed. */
  void unregisterPane(const QString& paneId);

  /** @brief Returns true if @p paneId is already registered without triggering lazy callbacks. */
  [[nodiscard]] bool hasRegisteredPane(const QString& paneId) const;

  /** @brief Returns the registered host for @p paneId, or nullptr if unknown. */
  [[nodiscard]] DetachablePaneHost* paneHost(const QString& paneId);

  /** @brief Returns the registered host owning @p widget (content, floating window, or dock), if any. */
  [[nodiscard]] DetachablePaneHost* hostForWidget(const QWidget* widget) const;

  /** @brief Returns the most recently focused registered DetachablePaneHost, or nullptr. */
  [[nodiscard]] DetachablePaneHost* lastFocusedPaneHost() const noexcept;

  /** @brief Records @p host as the most recently focused detachable pane. */
  void setLastFocusedPaneHost(DetachablePaneHost* host);

  /** @brief Restores persisted locations for all currently registered panes. */
  void restorePersistedLocations();

  /** @brief Redocks every currently floating registered pane back to its prior docked area. */
  void redockAllFloatingPanes();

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
  std::vector<std::function<void()>> m_ensureCallbacks;
  bool m_ensuring = false;
  bool m_initializedCallbacks = false;
  QStringList m_orderedIds;
  QHash<QString, QPointer<DetachablePaneHost>> m_hosts;
  QPointer<DetachablePaneHost> m_lastFocusedHost;
};

using GitPaneLayoutController = PaneLayoutController;

}  // namespace gridlock::ui
