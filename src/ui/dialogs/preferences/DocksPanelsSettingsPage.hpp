/**
 * @file DocksPanelsSettingsPage.hpp
 * @brief Multi-column Docks & Panels visibility and layout page hosted inside PreferencesDialog.
 */

#pragma once

#include <QPointer>
#include <QWidget>

namespace gridlock::ui {

class DocksAndPanelsGridWidget;
class MainWindow;

/**
 * @class DocksPanelsSettingsPage
 * @brief PreferencesDialog tab hosting the 3-column DocksAndPanelsGridWidget and layout footer actions.
 */
class DocksPanelsSettingsPage final : public QWidget {
  Q_OBJECT

 public:
  explicit DocksPanelsSettingsPage(MainWindow* mainWindow, QWidget* parent = nullptr);

  /// @brief Returns the embedded 3-column DocksAndPanelsGridWidget.
  [[nodiscard]] DocksAndPanelsGridWidget* gridWidget() const noexcept { return m_gridWidget; }

  /// @brief Refreshes button checked/bold/shaded states and theme colors from MainWindow.
  void syncFromMainWindow();
  /// @brief Alias for syncFromMainWindow() syncing toggle states from the live workspace.
  void syncFromLiveWorkspace() { syncFromMainWindow(); }

  /// @brief Persists the current MainWindow dock, bottom-tab, and splitter layout via QSettings.
  void applySettings();

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  QPointer<MainWindow> m_mainWindow;
  DocksAndPanelsGridWidget* m_gridWidget = nullptr;
};

}  // namespace gridlock::ui
