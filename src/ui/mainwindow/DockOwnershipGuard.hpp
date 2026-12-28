/**
 * @file DockOwnershipGuard.hpp
 * @brief Enforces originating QMainWindow ownership for floating QDockWidgets and detached popouts
 *        across multiple simultaneously open MainWindow instances.
 */

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include <cstdint>

class QDockWidget;
class QEvent;
class QMainWindow;
class QWidget;

namespace gridlock::ui {

/**
 * @class DockOwnershipGuard
 * @brief Per-QMainWindow guard that stamps immutable owner metadata onto docks and floating
 *        popouts, rejects cross-window adoption without re-entrant layout mutation, maintains
 *        multi-window floating title tags, and tears down owned popouts cleanly on window close.
 */
class DockOwnershipGuard final : public QObject {
  Q_OBJECT

 public:
  static constexpr const char* kWindowInstanceIdProp = "gridlockWindowInstanceId";
  static constexpr const char* kOwnerWindowIdProp = "gridlockOwnerWindowId";
  static constexpr const char* kBaseWindowTitleProp = "gridlockBaseWindowTitle";
  static constexpr const char* kLastDockAreaProp = "gridlockLastDockArea";

  explicit DockOwnershipGuard(QMainWindow* ownerWindow);
  ~DockOwnershipGuard() override;

  /** @brief Returns the guard attached to @p window, or nullptr if none exists. */
  [[nodiscard]] static DockOwnershipGuard* forWindow(const QMainWindow* window);

  /** @brief Returns the live originating QMainWindow for @p widget, or nullptr if unowned/destroyed. */
  [[nodiscard]] static QMainWindow* ownerWindowFor(const QWidget* widget);

  /** @brief Returns the untagged base title of @p widget (never double-appending `[project]`). */
  [[nodiscard]] static QString baseTitleForWidget(const QWidget* widget);

  /** @brief Returns the number of currently active registered QMainWindow instances. */
  [[nodiscard]] static int activeWindowCount();

  /** @brief Returns this window's unique monotonic instance ID. */
  [[nodiscard]] uint64_t ownerWindowId() const noexcept { return m_ownerId; }

  /** @brief Returns the short display label for this window (e.g. workspace folder name). */
  [[nodiscard]] QString ownerLabel() const;

  /** @brief Updates the short project/workspace label for this window and refreshes floating titles. */
  void setOwnerProjectLabel(const QString& label);

  /** @brief Returns true if @p dock carries an immutable owner ID belonging to another MainWindow. */
  [[nodiscard]] bool isForeignDock(const QDockWidget* dock) const;

  /** @brief Returns true if @p dock is unowned or belongs to this MainWindow. */
  [[nodiscard]] bool canAdoptDock(const QDockWidget* dock) const { return !isForeignDock(dock); }

  /** @brief Stamps @p dock with this window's immutable owner metadata and wires float/redock sync. */
  void registerDock(QDockWidget* dock);

  /** @brief Registers a non-QDockWidget floating popout (e.g. DetachablePaneHost window or plugin dialog). */
  void registerFloatingPopout(QWidget* popout, const QString& baseTitle = QString());

  /** @brief Updates @p dock's window title to include or omit the multi-window `[project]` suffix. */
  void syncDockFloatingTitle(QDockWidget* dock);

  /** @brief Updates @p popout's window title to include or omit the multi-window `[project]` suffix. */
  void syncFloatingPopoutTitle(QWidget* popout);

  /** @brief Refreshes all floating dock and popout titles owned by this window. */
  void refreshAllOwnedFloatingTitles();

  /** @brief Safely closes all floating docks and popouts owned by this window and unregisters it. */
  void closeOwnedFloatingPopouts();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void scheduleRejectForeignDock(QDockWidget* foreignDock, uint64_t foreignOwnerId);
  void unregisterFromActiveWindows();
  static void refreshAllActiveWindowsTitles();
  static bool isDockCurrentlyFloating(const QDockWidget* dock);

  QPointer<QMainWindow> m_owner;
  uint64_t m_ownerId = 0;
  QString m_projectLabel;
  bool m_closing = false;
  bool m_registered = false;
  QVector<QPointer<QDockWidget>> m_ownedDocks;
  QVector<QPointer<QWidget>> m_ownedPopouts;
  QVector<QPointer<QDockWidget>> m_pendingRejections;
};

}  // namespace gridlock::ui
