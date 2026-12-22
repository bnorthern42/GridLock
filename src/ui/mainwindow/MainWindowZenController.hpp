/**
 * @file MainWindowZenController.hpp
 * @brief Non-QObject collaborator managing Suckless ZEN Editing Mode snapshots and restoration.
 */

#pragma once

namespace gridlock::ui {

class MainWindow;
struct MainWindowState;

/** @brief Encapsulates ZEN editing mode layout snapshotting, chrome hiding, and Escape exit guards. */
class MainWindowZenController {
 public:
  MainWindowZenController(MainWindow& mw, MainWindowState& state) noexcept
      : m_mw(mw), m_state(state) {}

  void setZenMode(bool enabled);
  void toggleZenMode();
  [[nodiscard]] bool shouldEscapeExitZenMode() const;
  void syncZenStatusBarVisibility();

 private:
  MainWindow& m_mw;
  MainWindowState& m_state;
};

}  // namespace gridlock::ui
