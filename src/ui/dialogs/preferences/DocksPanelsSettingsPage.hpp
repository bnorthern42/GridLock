/**
 * @file DocksPanelsSettingsPage.hpp
 * @brief Multi-column Docks & Panels visibility and layout page hosted inside PreferencesDialog.
 */

#pragma once

#include <QPointer>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "../../../core/managers/ConfigManager.hpp"

class QComboBox;
class QPushButton;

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

  /// @brief Refreshes button checked/bold/shaded states and theme colors from live MainWindow docks.
  void syncFromMainWindow();
  /// @brief Alias for syncFromMainWindow() syncing toggle states from the live workspace.
  void syncFromLiveWorkspace() { syncFromMainWindow(); }
  /// @brief Reloads the profile list and populates toggles from the selected profile's saved/default map.
  void refreshProfilePreview();
  /// @brief Re-applies theme QSS/icons without overwriting the previewed profile toggle states.
  void reloadTheme();

  /// @brief Applies staged layout profile edits and panel toggles to ConfigManager and MainWindow.
  void applySettings();
  /// @brief Discards any unapplied layout profile edits staged in this page.
  void revertChanges();

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  struct StagedProfileOp {
    enum class Kind { SaveState, Add, Rename, Delete, ResetBuiltIns };
    Kind kind = Kind::SaveState;
    QString id;
    QString name;
    QStringList visibleDocks;
  };

  void reloadStagedProfilesFromConfig();
  void refreshProfileList();
  void loadSelectedProfileToGrid();
  QStringList collectVisibleDockNames() const;

  QPointer<MainWindow> m_mainWindow;
  DocksAndPanelsGridWidget* m_gridWidget = nullptr;
  QComboBox* m_profileCombo = nullptr;
  QPushButton* m_saveProfileBtn = nullptr;
  QPushButton* m_newProfileBtn = nullptr;
  QPushButton* m_renameProfileBtn = nullptr;
  QPushButton* m_deleteProfileBtn = nullptr;
  QPushButton* m_resetProfilesBtn = nullptr;
  QVector<core::LayoutProfile> m_stagedProfiles;
  QString m_stagedActiveId;
  QVector<StagedProfileOp> m_stagedOps;
  int m_nextTempProfileSeq = 1;
  bool m_profilesDirty = false;
  bool m_profileExplicitlySelected = false;
  bool m_applyingSettings = false;
};

}  // namespace gridlock::ui
