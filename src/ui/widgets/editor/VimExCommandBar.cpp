/**
 * @file VimExCommandBar.cpp
 * @brief Lightweight inline bottom `:` Ex command-line bar for `SourceCodeView` with `Up`/`Down` history.
 */

#include "VimExCommandBar.hpp"

#include "../../views/editor/SourceCodeView.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>

#include <algorithm>

namespace gridlock::ui {

VimExCommandBar::VimExCommandBar(SourceCodeView* hostView)
    : QWidget(hostView), m_hostView(hostView) {
  setObjectName(QStringLiteral("VimExCommandBar"));
  setAttribute(Qt::WA_StyledBackground, true);
  setAutoFillBackground(true);
  setFixedHeight(28);

  auto* layout = new QHBoxLayout(this);
  layout->setContentsMargins(8, 2, 8, 2);
  layout->setSpacing(4);

  m_colonLabel = new QLabel(QStringLiteral(":"), this);
  m_colonLabel->setObjectName(QStringLiteral("vimExColonLabel"));
  layout->addWidget(m_colonLabel);

  m_edit = new QLineEdit(this);
  m_edit->setObjectName(QStringLiteral("vimExLineEdit"));
  m_edit->setFrame(false);
  m_edit->setPlaceholderText(tr("w, q, wq, <line>, %s/pat/rep/g, noh, set vim/novim"));
  m_edit->installEventFilter(this);
  layout->addWidget(m_edit, 1);
  hide();
}

void VimExCommandBar::openAndFocus(const QString& initialText) {
  m_historyIndex = m_history.size();
  m_draftText = initialText;
  m_edit->setText(initialText);
  updatePositionAndStyle();
  show();
  raise();
  m_edit->setFocus(Qt::ShortcutFocusReason);
  m_edit->setCursorPosition(static_cast<int>(initialText.size()));
}

void VimExCommandBar::closeBar() {
  if (!isVisible()) return;
  hide();
  if (m_hostView && m_hostView->editorViewport()) {
    m_hostView->editorViewport()->setFocus(Qt::OtherFocusReason);
  }
}

void VimExCommandBar::updatePositionAndStyle() {
  if (!m_hostView) return;
  const auto pal = core::ThemeManager::activePalette();
  const QString bg = pal.isDark ? QStringLiteral("#1c2028") : QStringLiteral("#eef1f6");
  const QString border = pal.borderHex;
  const QString fg = pal.textHex;
  const QString accent = pal.accentHex;
  setStyleSheet(QStringLiteral(
      "#VimExCommandBar { background: %1; border-top: 1px solid %2; }"
      "#vimExColonLabel { color: %3; font-family: monospace; font-weight: bold; }"
      "#vimExLineEdit { background: transparent; color: %4; font-family: monospace; border: none; }")
                    .arg(bg, border, accent, fg));

  const QRect cr = m_hostView->contentsRect();
  const int h = height();
  setGeometry(cr.left(), (std::max)(cr.top(), cr.bottom() - h + 1), cr.width(), h);
}

QString VimExCommandBar::commandText() const {
  return m_edit ? m_edit->text() : QString();
}

void VimExCommandBar::setCommandText(const QString& text) {
  if (m_edit) m_edit->setText(text);
}

void VimExCommandBar::submitCurrentCommand() {
  const QString cmd = commandText().trimmed();
  closeBar();
  if (cmd.isEmpty()) return;
  if (m_history.isEmpty() || m_history.back() != cmd) {
    m_history.append(cmd);
    if (m_history.size() > 100) m_history.removeFirst();
  }
  m_historyIndex = m_history.size();
  emit commandSubmitted(cmd);
}

bool VimExCommandBar::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_edit && event && event->type() == QEvent::KeyPress) {
    auto* ke = static_cast<QKeyEvent*>(event);
    const bool ctrl = ke->modifiers().testFlag(Qt::ControlModifier);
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
