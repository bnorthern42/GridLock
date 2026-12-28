/**
 * @file OpenProjectWindowDialog.hpp
 * @brief Themed confirmation dialog offering "This Window", "New Window", and "Cancel"
 *        with a "Do not ask again" checkbox when opening a project while another is open.
 */

#pragma once

#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QString>

namespace gridlock::ui {

/**
 * @class OpenProjectWindowDialog
 * @brief Prompts whether to replace the current workspace or open a new GridLock window.
 */
class OpenProjectWindowDialog : public QDialog {
  Q_OBJECT

 public:
  enum class Choice {
    Cancel = 0,
    ThisWindow = 1,
    NewWindow = 2,
  };

  explicit OpenProjectWindowDialog(const QString& targetWorkspacePath,
                                   QWidget* parent = nullptr);

  [[nodiscard]] Choice choice() const noexcept { return m_choice; }
  [[nodiscard]] bool doNotAskAgain() const noexcept {
    return m_dontAskCheck && m_dontAskCheck->isChecked();
  }

  /** @brief Re-applies active `ThemeManager` palette styling and `:focus` rings. */
  Q_INVOKABLE void reloadStyle();

 private:
  Choice m_choice = Choice::Cancel;
  QLabel* m_titleLabel = nullptr;
  QLabel* m_pathLabel = nullptr;
  QCheckBox* m_dontAskCheck = nullptr;
  QPushButton* m_newWindowBtn = nullptr;
  QPushButton* m_thisWindowBtn = nullptr;
  QPushButton* m_cancelBtn = nullptr;
};

}  // namespace gridlock::ui
