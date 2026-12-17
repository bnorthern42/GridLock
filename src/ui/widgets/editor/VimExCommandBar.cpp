/**
 * @file VimExCommandBar.cpp
 * @brief Lightweight inline bottom `:` Ex command-line bar for `SourceCodeView` with `Up`/`Down` history.
 */

#include "VimExCommandBar.hpp"

#include "../../views/editor/SourceCodeView.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QScopedValueRollback>

#include <algorithm>

namespace gridlock::ui {

VimExCommandBar::VimExCommandBar(SourceCodeView* hostView)
    : QWidget(hostView), m_hostView(hostView) {
  setObjectName(QStringLiteral("VimExCommandBar"));
  setAttribute(Qt::WA_StyledBackground, true);
  setAutoFillBackground(true);
  const QFont codeFont = core::ThemeManager::codeFont();
  setFixedHeight((std::max)(28, QFontMetrics(codeFont).height() + 10));

  auto* layout = new QHBoxLayout(this);
  layout->setContentsMargins(8, 2, 8, 2);
  layout->setSpacing(4);

  m_colonLabel = new QLabel(QStringLiteral(":"), this);
  m_colonLabel->setObjectName(QStringLiteral("vimExColonLabel"));
  layout->addWidget(m_colonLabel);

  m_edit = new QLineEdit(this);
  m_edit->setObjectName(QStringLiteral("vimExLineEdit"));
  m_edit->setFrame(false);
  m_edit->setPlaceholderText(tr("w, q, wq, <line>, %s/pat/rep/g, foldo/foldc, noh, set vim/rnu"));
  m_edit->installEventFilter(this);
  connect(m_edit, &QLineEdit::textChanged, this, [this]() {
    clearError();
    clearInfo();
  });
  layout->addWidget(m_edit, 1);

  m_errorLabel = new QLabel(this);
  m_errorLabel->setObjectName(QStringLiteral("vimExErrorLabel"));
  m_errorLabel->hide();
  layout->addWidget(m_errorLabel);

  m_infoLabel = new QLabel(this);
  m_infoLabel->setObjectName(QStringLiteral("vimExInfoLabel"));
  m_infoLabel->hide();
  layout->addWidget(m_infoLabel);
  hide();
}

void VimExCommandBar::openAndFocus(const QString& initialText) {
  m_historyIndex = m_history.size();
  m_draftText = initialText;
  clearError();
  clearInfo();
  m_edit->setText(initialText);
  updatePositionAndStyle();
  show();
  raise();
  m_edit->setFocus(Qt::ShortcutFocusReason);
  m_edit->setCursorPosition(static_cast<int>(initialText.size()));
}

void VimExCommandBar::closeBar() {
  clearError();
  clearInfo();
  if (!isVisible()) return;
  hide();
  if (m_hostView && m_hostView->editorViewport()) {
    m_hostView->editorViewport()->setFocus(Qt::OtherFocusReason);
  }
}

void VimExCommandBar::updatePositionAndStyle() {
  if (!m_hostView || m_updatingStyle) return;
  QScopedValueRollback<bool> guard(m_updatingStyle, true);
  const auto pal = core::ThemeManager::activePalette();
  const QFont codeFont = core::ThemeManager::codeFont();
  const int barH = (std::max)(28, QFontMetrics(codeFont).height() + 10);
  setFixedHeight(barH);
  if (m_colonLabel) m_colonLabel->setFont(codeFont);
  if (m_edit) m_edit->setFont(codeFont);
  if (m_errorLabel) m_errorLabel->setFont(codeFont);
  if (m_infoLabel) m_infoLabel->setFont(codeFont);

  const QString bg = pal.surfaceHex;
  const QString border = pal.borderHex;
  const QString fg = pal.textHex;
  const QString accent = pal.accentHex;
  const QString err = pal.errorHex;
  setStyleSheet(QStringLiteral(
      "#VimExCommandBar { background: %1; border-top: 1px solid %2; }"
      "#vimExColonLabel { color: %3; font-weight: bold; }"
      "#vimExLineEdit { background: transparent; color: %4; border: none; }"
      "#vimExErrorLabel { color: %5; font-weight: 600; padding-left: 8px; }"
      "#vimExInfoLabel { color: %3; font-weight: 600; padding-left: 8px; }")
                    .arg(bg, border, accent, fg, err));

  const QRect cr = m_hostView->contentsRect();
  setGeometry(cr.left(), (std::max)(cr.top(), cr.bottom() - barH + 1), cr.width(), barH);
}

QString VimExCommandBar::commandText() const {
  return m_edit ? m_edit->text() : QString();
}

void VimExCommandBar::setCommandText(const QString& text) {
  if (m_edit) m_edit->setText(text);
}

void VimExCommandBar::showError(const QString& message) {
  if (!m_errorLabel) return;
  m_errorLabel->setText(message);
  m_errorLabel->setVisible(!message.isEmpty());
}

void VimExCommandBar::clearError() {
  if (!m_errorLabel) return;
  m_errorLabel->clear();
  m_errorLabel->hide();
}

QString VimExCommandBar::errorText() const {
  return m_errorLabel ? m_errorLabel->text() : QString();
}

void VimExCommandBar::showInfo(const QString& message) {
  if (!m_infoLabel) return;
  clearError();
  m_infoLabel->setText(message);
  m_infoLabel->setVisible(!message.isEmpty());
}

void VimExCommandBar::clearInfo() {
  if (!m_infoLabel) return;
  m_infoLabel->clear();
  m_infoLabel->hide();
}

QString VimExCommandBar::infoText() const {
  return m_infoLabel ? m_infoLabel->text() : QString();
}

void VimExCommandBar::submitCurrentCommand() {
  const QString cmd = commandText().trimmed();
  if (cmd.isEmpty()) {
    closeBar();
    return;
  }
  if (m_history.isEmpty() || m_history.back() != cmd) {
    m_history.append(cmd);
    if (m_history.size() > 100) m_history.removeFirst();
  }
  m_historyIndex = m_history.size();
  clearError();
  clearInfo();
  emit commandSubmitted(cmd);
  if (errorText().isEmpty() && infoText().isEmpty()) {
    closeBar();
  }
}

void VimExCommandBar::changeEvent(QEvent* event) {
  QWidget::changeEvent(event);
  if (event && event->type() == QEvent::FontChange) {
    updatePositionAndStyle();
  }
}

bool VimExCommandBar::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_edit && event && event->type() == QEvent::FocusOut) {
    closeBar();
    return false;
  }
  if (watched == m_edit && event && event->type() == QEvent::KeyPress) {
    auto* ke = static_cast<QKeyEvent*>(event);
    const bool ctrl = ke->modifiers().testFlag(Qt::ControlModifier);
    if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) {
      ke->accept();
      return true;
    }
    if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
      submitCurrentCommand();
      ke->accept();
      return true;
    }
    if (ke->key() == Qt::Key_Escape || (ctrl && ke->key() == Qt::Key_BracketLeft)) {
      closeBar();
      emit cancelled();
      ke->accept();
      return true;
    }
    if (ke->key() == Qt::Key_Backspace && m_edit->text().isEmpty()) {
      closeBar();
      emit cancelled();
      ke->accept();
      return true;
    }
    if (ke->key() == Qt::Key_Up && !m_history.isEmpty()) {
      if (m_historyIndex == m_history.size()) m_draftText = m_edit->text();
      m_historyIndex = (std::max)(0, m_historyIndex - 1);
      m_edit->setText(m_history.at(m_historyIndex));
      m_edit->setCursorPosition(static_cast<int>(m_edit->text().size()));
      ke->accept();
      return true;
    }
    if (ke->key() == Qt::Key_Down && !m_history.isEmpty()) {
      m_historyIndex = (std::min)(static_cast<int>(m_history.size()), m_historyIndex + 1);
      m_edit->setText(m_historyIndex < m_history.size() ? m_history.at(m_historyIndex) : m_draftText);
      m_edit->setCursorPosition(static_cast<int>(m_edit->text().size()));
      ke->accept();
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

}  // namespace gridlock::ui
