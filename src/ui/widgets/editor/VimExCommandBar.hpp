/**
 * @file VimExCommandBar.hpp
 * @brief Lightweight inline bottom `:` Ex command-line bar for `SourceCodeView` with `Up`/`Down` history.
 */

#pragma once

#include <QLineEdit>
#include <QLabel>
#include <QString>
#include <QStringList>
#include <QWidget>

namespace gridlock::ui {

class SourceCodeView;

/**
 * @class VimExCommandBar
 * @brief Inline bottom command bar supporting `:w`, `:q`, `:q!`, `:wq`, `:<line>`,
 *        `:[%]s/pat/rep/[g]`, `:noh`, `:set vim` / `:set novim`, and `Up`/`Down` history.
 */
class VimExCommandBar : public QWidget {
  Q_OBJECT

 public:
  /// @brief Constructs an Ex command bar overlay parented to `hostView`.
  explicit VimExCommandBar(SourceCodeView* hostView);
  /// @brief Default virtual destructor.
  ~VimExCommandBar() override = default;

  /// @brief Opens the bar with optional `initialText` and focuses the line edit.
  void openAndFocus(const QString& initialText = QString());
  /// @brief Hides the bar and returns focus to `m_hostView`.
  void closeBar();
  /// @brief Repositions the bar along the bottom edge and refreshes theme styling.
  void updatePositionAndStyle();

  /// @brief Returns the current command line text.
  [[nodiscard]] QString commandText() const;
  /// @brief Sets the command line text.
  void setCommandText(const QString& text);
  /// @brief Submits the active command string and records it in history.
  void submitCurrentCommand();
  /// @brief Displays an inline error message below or beside the command input.
  void showError(const QString& message);
  /// @brief Clears any visible inline error message.
  void clearError();
  /// @brief Returns the active inline error message.
  [[nodiscard]] QString errorText() const;
  /// @brief Displays an inline status/query feedback message (e.g. `:set rnu?`).
  void showInfo(const QString& message);
  /// @brief Clears any visible inline status/query feedback message.
  void clearInfo();
  /// @brief Returns the active inline status/query feedback message.
  [[nodiscard]] QString infoText() const;

  /// @brief Returns the previously submitted Ex commands.
  [[nodiscard]] const QStringList& history() const noexcept { return m_history; }
  /// @brief Returns the underlying `QLineEdit`.
  [[nodiscard]] QLineEdit* lineEdit() const noexcept { return m_edit; }

 signals:
  /// @brief Emitted when the user submits a non-empty Ex command.
  void commandSubmitted(const QString& command);
  /// @brief Emitted when the user cancels with Escape.
  void cancelled();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void changeEvent(QEvent* event) override;

 private:
  SourceCodeView* m_hostView = nullptr;
  QLabel* m_colonLabel = nullptr;
  QLineEdit* m_edit = nullptr;
  QLabel* m_errorLabel = nullptr;
  QLabel* m_infoLabel = nullptr;
  QStringList m_history;
  int m_historyIndex = -1;
  QString m_draftText;
  bool m_updatingStyle = false;
};

}  // namespace gridlock::ui
