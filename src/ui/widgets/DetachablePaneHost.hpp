/**
 * @file DetachablePaneHost.hpp
 * @brief Unified composition-based QWidget host for Pop Out / Redock, dock-area movement
 *        (Bottom, Left, Right, Floating), geometry persistence, and live theme syncing.
 */

#pragma once

#include "IDetachablePane.hpp"

#include <QPointer>
#include <QSize>
#include <QString>
#include <QVector>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <optional>

class QDockWidget;
class QEvent;
class QLabel;
class QMainWindow;
class QMenu;
class QPoint;
class QSplitter;
class QTabWidget;
class QToolButton;
class QVBoxLayout;

namespace gridlock::ui {

/** @brief Logical dock placement for any detachable GridLock tool pane. */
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
 * @brief Composition-based QWidget wrapper and slot controller unifying detachable chrome,
 *        resizable floating windows, auto-redock on close, QSettings persistence, and live
 *        theme updates across all GridLock tool panes and docks.
 */
class DetachablePaneHost final : public QWidget {
  Q_OBJECT

 public:
  using LazyContentResolver = std::function<QWidget*()>;
  using ManagedDockMoveHandler = std::function<bool(QDockWidget*, PaneDockArea)>;

  /** @brief Wraps @p contentWidget directly in-place with an embedded header bar. */
  explicit DetachablePaneHost(QWidget* contentWidget, QWidget* parent = nullptr);

  /** @brief Constructs a host with explicit @p paneId and @p title (supports lazy/slot attachment). */
  explicit DetachablePaneHost(const QString& paneId,
                              const QString& title,
                              QWidget* contentWidget,
                              QWidget* parent = nullptr);
  ~DetachablePaneHost() override;

  /** @brief Supplies a lazy factory invoked on-demand before detaching or moving an unbuilt pane. */
  void setLazyContentResolver(LazyContentResolver resolver);

  /** @brief Binds an already-materialized content widget to a previously lazy host. */
  void bindMaterializedContent(QWidget* contentWidget);

  /** @brief Records home tab metadata preserved across placeholder swaps for rail filtering. */
  void setHomeTabMetadata(const QString& targetObjectName, const QString& toolGroup);

  /** @brief Returns true if @p page is this host's content, placeholder, or matching lazy tab. */
  [[nodiscard]] bool matchesTabWidgetPage(const QWidget* page) const noexcept;

  /** @brief Overrides the default floating window size when @c IDetachablePane is not implemented. */
  void setPreferredFloatingSize(const QSize& size) noexcept { m_preferredFloatingSize = size; }

  /** @brief Binds this host to a QTabWidget home slot where @p contentWidget starts docked. */
  void attachToTabSlot(QTabWidget* tabs,
                       const QString& tabLabel,
                       PaneDockArea homeArea = PaneDockArea::Bottom);

  /** @brief Binds this host to a QSplitter home slot where @p contentWidget starts docked. */
  void attachToSplitterSlot(QSplitter* splitter,
                            int preferredIndex,
                            int stretchFactor,
                            PaneDockArea homeArea = PaneDockArea::Bottom);

  /** @brief Binds this host to an existing QMainWindow QDockWidget (e.g. sidebar inspection docks). */
  void attachToManagedDockWidget(QDockWidget* dock,
                                 PaneDockArea homeArea,
                                 ManagedDockMoveHandler customMoveHandler = {});

  /** @brief Supplies the QMainWindow used when docking into Left/Right/Bottom QDockWidgets. */
  void setMainWindow(QMainWindow* mainWindow);

  /** @brief Attaches an existing left-aligned Pop Out / Redock button to keep icon/tooltip synced. */
  void attachToggleButton(QToolButton* button);

  /** @brief Creates a standard left-aligned compact FA7 vector-icon Pop Out / Redock button. */
  [[nodiscard]] static QToolButton* createPopOutToolButton(QWidget* parent,
                                                           const QString& objectName,
                                                           const QString& paneTitle);

  /** @brief Updates a Pop Out / Redock QToolButton's FA7 vector icon, tooltip, and accessible name. */
  static void syncPopOutButtonVisuals(QToolButton* btn, bool floating, const QString& paneTitle);

  /** @brief Creates a compact ThemeManager-styled Move dropdown button with dynamic menu callback. */
  [[nodiscard]] static QToolButton* createMoveToolButton(
      QWidget* parent,
      const QString& objectName,
      const QString& paneTitle,
      std::function<void(QMenu*)> menuPopulator);

  /** @brief Updates a Move dropdown QToolButton's FA7 vector icon and tooltip. */
  static void syncMoveButtonVisuals(QToolButton* btn, const QString& paneTitle);

  /** @brief Builds a scoped header stylesheet (%1..%9 single-pass) for detachable chrome bars. */
  [[nodiscard]] static QString hostHeaderStyleSheet(const QString& barObjectName,
                                                    const QString& labelObjectName);

  /** @brief Populates a Move menu with Bottom, Left, Right, Pop Out / Float, and Redock entries. */
  void populateMoveMenu(QMenu* menu);

  /** @brief Shows the "Move Pane To" context menu at global coordinates @p globalPos. */
  void showMoveContextMenu(const QPoint& globalPos, QWidget* anchorWidget = nullptr);

  [[nodiscard]] QString paneId() const { return m_paneId; }
  [[nodiscard]] QString title() const { return m_title; }
  [[nodiscard]] QWidget* contentWidget() const noexcept { return m_content.data(); }
  [[nodiscard]] IDetachablePane* detachableInterface() const noexcept;
  [[nodiscard]] PaneDockArea location() const noexcept { return m_location; }
  [[nodiscard]] QString locationName() const { return paneDockAreaToString(m_location); }
  [[nodiscard]] PaneDockArea homeArea() const noexcept { return m_homeArea; }
  [[nodiscard]] PaneDockArea lastDockedArea() const noexcept { return m_lastDockedArea; }
  [[nodiscard]] bool isFloating() const noexcept { return m_location == PaneDockArea::Floating; }
  [[nodiscard]] bool isManagedDock() const noexcept { return m_homeKind == HomeKind::ManagedDock; }
  [[nodiscard]] QWidget* floatingHostWidget() const noexcept;
  [[nodiscard]] QDockWidget* externalDockWidget() const noexcept;
  [[nodiscard]] QToolButton* embeddedPopOutButton() const noexcept;
  [[nodiscard]] QToolButton* embeddedMoveButton() const noexcept;
  [[nodiscard]] QToolButton* floatingPopOutButton() const noexcept;
  [[nodiscard]] QToolButton* floatingMoveButton() const noexcept;

  /** @brief Notifies this host when an externally managed QDockWidget changed floating/area state. */
  void notifyManagedDockStateChanged(PaneDockArea newArea);

  /** @brief Moves the pane to @p area, persisting state and syncing toggle controls. */
  bool moveToArea(PaneDockArea area, bool persist = true);
  bool moveToArea(const QString& areaName, bool persist = true);
  bool moveTo(PaneDockArea area, bool persist = true) { return moveToArea(area, persist); }
  bool popOut(bool persist = true);
  bool redock(bool persist = true);
  void togglePopOut();

  /** @brief Restores any persisted location/geometry from QSettings. */
  void restorePersistedLocation();

  /** @brief Refreshes FA7 vector icons and scoped QSS from ThemeManager::activePalette(). */
  void reloadStyle();

 signals:
  void locationChanged(const QString& paneId, gridlock::ui::PaneDockArea area);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  enum class HomeKind : uint8_t {
    EmbeddedWrapper,
    TabSlot,
    SplitterSlot,
    ManagedDock,
  };

  void initCommon();
  void disableEmbeddedWrapperChrome();
  [[nodiscard]] QWidget* ensureContentWidget();
  [[nodiscard]] QMainWindow* resolveMainWindow() const;
  [[nodiscard]] QSize effectivePreferredFloatingSize() const;
  [[nodiscard]] QToolButton* createOwnedMoveButton(QWidget* parent, const QString& objectName);
  void applyResizableBounds(QWidget* hostWidget) const;
  void ensurePlaceholderWidget();
  void swapHomeToPlaceholder();
  void restoreContentToHome();
  void ensureExternalDock(QMainWindow* mw);
  void ensureStandaloneFloatingWindow();
  void syncButtonVisuals(QToolButton* btn) const;
  void syncAllButtons();
  void notifyDetachedIfChanged(bool wasFloating);
  void persistState() const;
  void persistFloatingGeometry(const QWidget* win) const;
  void applySavedFloatingGeometry(QWidget* win) const;
  void handleExternalWindowClosed();
  [[nodiscard]] static QString sanitizeIdentifier(const QString& paneId);
  [[nodiscard]] static QSize minimumFloatingWindowSize();
  [[nodiscard]] static QRect clampFloatingRectToScreen(const QRect& desired);
  [[nodiscard]] static QString displayNameForArea(PaneDockArea area);

  QString m_paneId;
  QString m_title;
  QString m_homeTabObjectName;
  QString m_homeTabToolGroup;
  QPointer<QWidget> m_content;
  LazyContentResolver m_lazyResolver;
  QSize m_preferredFloatingSize{760, 480};
  QPointer<QMainWindow> m_mainWindow;

  HomeKind m_homeKind = HomeKind::EmbeddedWrapper;
  PaneDockArea m_homeArea = PaneDockArea::Bottom;
  QVBoxLayout* m_embeddedLayout = nullptr;
  QPointer<QWidget> m_embeddedHeader;
  QPointer<QToolButton> m_embeddedPopOutBtn;
  QPointer<QToolButton> m_embeddedMoveBtn;

  QPointer<QTabWidget> m_homeTabs;
  QString m_homeTabLabel;
  int m_homeTabIndex = -1;
  QPointer<QSplitter> m_homeSplitter;
  int m_homeSplitterIndex = -1;
  int m_homeSplitterStretch = 1;
  QPointer<QDockWidget> m_managedDock;
  ManagedDockMoveHandler m_managedDockMoveHandler;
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
