/**
 * @file DetachablePaneHost.hpp
 * @brief Reusable detachable/movable pane controller supporting Bottom, Left, Right, and Floating
 *        placements with left-aligned Pop Out / Redock controls and automatic redock-on-close.
 */

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

#include <cstdint>
#include <optional>

class QDockWidget;
class QMainWindow;
class QMenu;
class QPoint;
class QSplitter;
class QTabWidget;
class QToolButton;

namespace gridlock::ui {

/** @brief Logical dock placement for a detachable Git pane. */
enum class PaneDockArea : uint8_t {
  Bottom,
  Left,
  Right,
  Floating,
};

[[nodiscard]] QString paneDockAreaToString(PaneDockArea area);
[[nodiscard]] std::optional<PaneDockArea> parsePaneDockArea(const QString& text);

/**
 * @class DetachablePaneHost
 * @brief Manages detaching, moving (Bottom/Left/Right/Floating), and redocking a content widget
 *        from either a QTabWidget slot or a QSplitter slot without destroying or leaking the widget.
 */
class DetachablePaneHost final : public QObject {
  Q_OBJECT

 public:
  explicit DetachablePaneHost(const QString& paneId,
                              const QString& title,
                              QWidget* contentWidget,
                              QObject* parent = nullptr);
  ~DetachablePaneHost() override;

  /** @brief Binds this host to a QTabWidget home slot where @p contentWidget starts docked. */
  void attachToTabSlot(QTabWidget* tabs, const QString& tabLabel);

  /** @brief Binds this host to a QSplitter home slot where @p contentWidget starts docked. */
  void attachToSplitterSlot(QSplitter* splitter, int preferredIndex, int stretchFactor);

  /** @brief Supplies the QMainWindow used when docking into Left/Right/Floating QDockWidgets. */
  void setMainWindow(QMainWindow* mainWindow);

  /** @brief Attaches an existing left-aligned Pop Out / Redock button to keep icon/tooltip synced. */
  void attachToggleButton(QToolButton* button);

  /** @brief Creates a standard left-aligned compact vector-icon Pop Out / Redock button. */
  [[nodiscard]] static QToolButton* createPopOutToolButton(QWidget* parent,
                                                           const QString& objectName,
                                                           const QString& paneTitle);

  /** @brief Populates a "Move Pane To" menu with Bottom, Left, Right, Float / Pop Out, and Redock. */
  void populateMoveMenu(QMenu* menu);

  /** @brief Shows the "Move Pane To" context menu at global coordinates @p globalPos. */
  void showMoveContextMenu(const QPoint& globalPos, QWidget* anchorWidget = nullptr);

  [[nodiscard]] QString paneId() const { return m_paneId; }
  [[nodiscard]] QString title() const { return m_title; }
  [[nodiscard]] QWidget* contentWidget() const noexcept { return m_content.data(); }
  [[nodiscard]] PaneDockArea location() const noexcept { return m_location; }
  [[nodiscard]] PaneDockArea lastDockedArea() const noexcept { return m_lastDockedArea; }
  [[nodiscard]] bool isFloating() const noexcept { return m_location == PaneDockArea::Floating; }
  [[nodiscard]] QWidget* floatingHostWidget() const noexcept;
  [[nodiscard]] QDockWidget* externalDockWidget() const noexcept;
  [[nodiscard]] QToolButton* floatingPopOutButton() const noexcept;
  [[nodiscard]] QToolButton* floatingMoveButton() const noexcept;

  /** @brief Moves the pane to @p area, persisting state and syncing toggle controls. */
  bool moveTo(PaneDockArea area, bool persist = true);
  bool popOut(bool persist = true);
  bool redock(bool persist = true);
  void togglePopOut();

  /** @brief Restores any persisted location/geometry from QSettings. */
  void restorePersistedLocation();

  /** @brief Refreshes FA7 vector icons and chrome stylesheets from ThemeManager::activePalette(). */
  void reloadStyle();

 signals:
  void locationChanged(const QString& paneId, gridlock::ui::PaneDockArea area);

 private:
  enum class HomeKind : uint8_t {
    None,
    TabSlot,
    SplitterSlot,
  };

  [[nodiscard]] QMainWindow* resolveMainWindow() const;
  void ensurePlaceholderWidget();
  void swapHomeToPlaceholder();
  void restoreContentToHome();
  void ensureExternalDock(QMainWindow* mw);
  void ensureStandaloneFloatingWindow();
  [[nodiscard]] QToolButton* createMoveToolButton(QWidget* parent, const QString& objectName);
  void applyResizableBounds(QWidget* hostWidget) const;
  void syncButtonVisuals(QToolButton* btn) const;
  void syncMoveButtonVisuals(QToolButton* btn) const;
  void syncAllButtons();
  void persistState() const;
  void persistFloatingGeometry(const QWidget* win) const;
  void applySavedFloatingGeometry(QWidget* win) const;
  void handleExternalWindowClosed();

  QString m_paneId;
  QString m_title;
  QPointer<QWidget> m_content;
  QPointer<QMainWindow> m_mainWindow;

  HomeKind m_homeKind = HomeKind::None;
  QPointer<QTabWidget> m_homeTabs;
  QString m_homeTabLabel;
  int m_homeTabIndex = -1;
  QPointer<QSplitter> m_homeSplitter;
  int m_homeSplitterIndex = -1;
  int m_homeSplitterStretch = 1;
  QPointer<QWidget> m_placeholder;

  QPointer<QDockWidget> m_externalDock;
  QPointer<QToolButton> m_dockTitlePopOutBtn;
  QPointer<QToolButton> m_dockMoveBtn;
  QPointer<QWidget> m_standaloneWin;
  QPointer<QToolButton> m_standalonePopOutBtn;
  QPointer<QToolButton> m_standaloneMoveBtn;
  QVector<QPointer<QToolButton>> m_attachedButtons;

  PaneDockArea m_location = PaneDockArea::Bottom;
  PaneDockArea m_lastDockedArea = PaneDockArea::Bottom;
  bool m_suppressDockSignals = false;
  bool m_destroying = false;
};

}  // namespace gridlock::ui
