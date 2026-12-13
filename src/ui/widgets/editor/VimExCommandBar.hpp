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
  explicit VimExCommandBar(SourceCodeView* hostView);
  ~VimExCommandBar() override = default;

  void openAndFocus(const QString& initialText = QString());
  void closeBar();
  void updatePositionAndStyle();

  [[nodiscard]] QString commandText() const;
  void setCommandText(const QString& text);
  void submitCurrentCommand();
  void showError(const QString& message);
  void clearError();
  [[nodiscard]] QString errorText() const;

  [[nodiscard]] const QStringList& history() const noexcept { return m_history; }
  [[nodiscard]] QLineEdit* lineEdit() const noexcept { return m_edit; }

 signals:
  void commandSubmitted(const QString& command);
  void cancelled();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void changeEvent(QEvent* event) override;

 private:
  SourceCodeView* m_hostView = nullptr;
  QLabel* m_colonLabel = nullptr;
  QLineEdit* m_edit = nullptr;
  QLabel* m_errorLabel = nullptr;
  QStringList m_history;
  int m_historyIndex = -1;
  QString m_draftText;
  bool m_updatingStyle = false;
};

}  // namespace gridlock::ui
