/**
 * @file UiShowcaseDialog.hpp
 * @brief Hidden workstation UI Control Showcase dialog for visual and HiDPI theme verification.
 */

#pragma once

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>

namespace gridlock::ui {

/**
 * @class UiShowcaseDialog
 * @brief Displays all core widget types and states side-by-side with a live theme switcher.
 */
class UiShowcaseDialog : public QDialog {
  Q_OBJECT

 public:
  explicit UiShowcaseDialog(QWidget *parent = nullptr);
  ~UiShowcaseDialog() override = default;

  /** @brief Reapplies theme-aware palette styling across header, cards, and accent controls. */
  Q_INVOKABLE void reloadStyle();

  /** @brief Returns the top-bar live theme switcher combo box. */
  [[nodiscard]] QComboBox *themeCombo() const noexcept { return m_themeCombo; }

 protected:
  void done(int r) override;
  void closeEvent(QCloseEvent *event) override;

 private:
  void revertPreviewIfUnapplied();
  QWidget *createCheckBoxCard(QWidget *parent);
  QWidget *createRadioButtonCard(QWidget *parent);
  QWidget *createButtonsCard(QWidget *parent);
  QWidget *createInputsCard(QWidget *parent);
  QWidget *createTabsAndGroupsCard(QWidget *parent);

  QWidget *m_headerBar{nullptr};
  QLabel *m_titleLabel{nullptr};
  QLabel *m_subtitleLabel{nullptr};
  QComboBox *m_themeCombo{nullptr};
  QPushButton *m_primaryAccentBtn{nullptr};
  QDialogButtonBox *m_footerBox{nullptr};
  QString m_initialThemeId;
  bool m_themeApplied{false};
};

}  // namespace gridlock::ui
