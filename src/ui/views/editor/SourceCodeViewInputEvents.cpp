/**
 * @file SourceCodeViewInputEvents.cpp
 * @brief Viewport event filtering, keyboard/pointer forwarding, zoom wheel handling,
 *        and post-key completion dispatch for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"
#include "LspDiagnosticHoverCard.hpp"
#include "LspSymbolHoverCard.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/managers/ConfigManager.hpp"

#include <QtWidgets>

#include <algorithm>

namespace gridlock::ui {

void SourceCodeView::triggerPostKeyCompletion(const QString& txt) {
    if (isVimCommandOrNonInsertMode()) { cancelPendingCompletionAndHide(); return; }
    if (txt.isEmpty()) { handlePostKeySignatureHelp(txt); return; }
    const int ln1 = currentLineNumber();
    const QString prefix = lineText(ln1).left(cursorColumnZeroBased());
    const bool isFortran = core::FortlsLspClient::isFortranFile(m_currentFilePath);
    const bool memberKey = (txt == QLatin1String(".") || txt == QLatin1String(">") ||
                            txt == QLatin1String(":") || (isFortran && txt == QLatin1String("%"))) &&
                           isMemberAccessCompletionPrefix(prefix, isFortran);
    if (memberKey) {
        triggerCompletionPopupAtCursor(prefix, ln1);
    } else if (txt.at(0).isLetterOrNumber() || txt.at(0) == QLatin1Char('_')) {
        if (shouldAutoTriggerCompletion(prefix, core::ConfigManager::instance().lspCompletionMinChars(), isFortran)) {
            if (m_completionTimer) m_completionTimer->start(75);
        } else {
            cancelPendingCompletionAndHide();
        }
    } else if (m_completionPopup && m_completionPopup->isVisible()) {
        if (!shouldAutoTriggerCompletion(prefix, core::ConfigManager::instance().lspCompletionMinChars(), isFortran)) {
            cancelPendingCompletionAndHide();
        } else if (m_completionTimer) {
            m_completionTimer->start(75);
        }
    }
    handlePostKeySignatureHelp(txt);
}

bool SourceCodeView::eventFilter(QObject* watched, QEvent* event) {
    if (!event || !m_editorViewport) return QWidget::eventFilter(watched, event);
    QWidget* innerVp = m_editorViewport->viewport();
    if (watched != m_editorViewport && watched != innerVp) return QWidget::eventFilter(watched, event);

    switch (event->type()) {
        case QEvent::ShortcutOverride:
            if (handleShortcutOverrideKey(static_cast<QKeyEvent*>(event))) return true;
            break;
        case QEvent::KeyPress: {
            dismissSymbolHoverCard();
            auto* ke = static_cast<QKeyEvent*>(event);
            m_bubblingViewportKey = ke;
            if (interceptKeyBeforeController(ke)) {
                m_bubblingViewportKey = nullptr;
                checkCursorAndSelectionSignals();
                if (!((ke->modifiers() & Qt::ControlModifier) && ke->key() == Qt::Key_Space)) triggerPostKeyCompletion(ke->text());
                return true;
            }
            m_pendingCompletionText = ke->text();
            break;
        }
        case QEvent::ContextMenu: {
            auto* ce = static_cast<QContextMenuEvent*>(event);
            const QPoint localPos = mapFromGlobal(ce->globalPos());
            if (QPointer<QMenu> menu(createEditorContextMenuAt(localPos)); menu) { menu->exec(ce->globalPos()); if (menu) menu->deleteLater(); }
            return true;
        }
        case QEvent::MouseMove: {
            auto* me = static_cast<QMouseEvent*>(event);
            m_lastMousePos = (watched == innerVp) ? innerVp->mapTo(this, me->position().toPoint()) : m_editorViewport->mapTo(this, me->position().toPoint());
            m_lastGlobalMousePos = me->globalPosition().toPoint();
            if (m_symbolHoverCard && m_symbolHoverCard->isVisible() &&
                !m_symbolHoverCard->geometry().adjusted(-10, -10, 10, 10).contains(m_lastGlobalMousePos)) {
                int moveLine = 1;
                int moveCol = 0;
                const QString curWord = wordUnderViewPos(m_lastMousePos, &moveLine, &moveCol);
                if (curWord.isEmpty() || curWord != m_lastHoveredWord || moveLine != m_lastHoverLine) {
                    dismissSymbolHoverCard();
                    m_lastHoveredWord.clear();
                }
            }
            m_hoverTimer->start(400);
            if (m_snippetHoverTimer) m_snippetHoverTimer->start(180);
            break;
        }
        case QEvent::Leave:
            m_hoverTimer->stop(); m_lastHoveredWord.clear(); emit hideHoverTooltip();
            dismissSnippetHoverCard();
            if (!m_symbolHoverCard || !m_symbolHoverCard->isVisible() ||
                !m_symbolHoverCard->geometry().adjusted(-12, -12, 12, 12).contains(QCursor::pos())) {
                dismissSymbolHoverCard();
            }
            if (m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible() &&
                !m_diagnosticHoverCard->geometry().adjusted(-12, -12, 12, 12).contains(QCursor::pos())) {
                dismissDiagnosticHoverCard();
            }
            break;
        case QEvent::FocusOut:
            m_hoverTimer->stop();
            dismissSymbolHoverCard();
            break;
        case QEvent::MouseButtonPress: {
            dismissDiagnosticHoverCard();
            dismissSymbolHoverCard();
            dismissSnippetHoverCard();
            auto* me = static_cast<QMouseEvent*>(event);
            const QPoint viewPos = (watched == innerVp) ? innerVp->mapTo(this, me->position().toPoint()) : m_editorViewport->mapTo(this, me->position().toPoint());
            int clickedLine = 0;
            const QString word = wordUnderViewPos(viewPos, &clickedLine, nullptr);
            if (me->modifiers() & Qt::ControlModifier) {
                static const QRegularExpression kVarRe(QStringLiteral("^[a-zA-Z_][a-zA-Z0-9_]*$"));
                if (kVarRe.match(word).hasMatch()) emit pinVariableRequested(word);
            }
            m_lastHoveredWord.clear(); emit hideHoverTooltip();
            if (me->button() == Qt::LeftButton && !(me->modifiers() & Qt::ControlModifier)) {
                if (clickedLine > 0) QTimer::singleShot(0, this, [this, clickedLine]() { emit sourceLineSelected(clickedLine); });
            }
            break;
        }
        case QEvent::MouseButtonDblClick: {
            auto* me = static_cast<QMouseEvent*>(event);
            const QPoint viewPos = (watched == innerVp) ? innerVp->mapTo(this, me->position().toPoint()) : m_editorViewport->mapTo(this, me->position().toPoint());
            const QString word = wordUnderViewPos(viewPos);
            static const QRegularExpression kVarRe(QStringLiteral("^[a-zA-Z_][a-zA-Z0-9_]*$"));
            if (kVarRe.match(word).hasMatch()) emit pinVariableRequested(word);
            break;
        }
        case QEvent::Wheel: {
            dismissSymbolHoverCard();
            dismissSnippetHoverCard();
            auto* we = static_cast<QWheelEvent*>(event);
            if (we->modifiers() & Qt::ControlModifier) {
                wheelEvent(we);
                return true;
            }
            break;
        }
        default: break;
    }
    return QWidget::eventFilter(watched, event);
}

bool SourceCodeView::event(QEvent* event) {
    if (event && event->type() == QEvent::ShortcutOverride) {
        if (handleShortcutOverrideKey(static_cast<QKeyEvent*>(event))) return true;
    }
    return QWidget::event(event);
}

void SourceCodeView::keyPressEvent(QKeyEvent* event) {
    if (!event) return;
    dismissSymbolHoverCard();
    if (event == m_bubblingViewportKey) {
        m_bubblingViewportKey = nullptr;
        QWidget::keyPressEvent(event);
        return;
    }
    if (interceptKeyBeforeController(event)) {
        checkCursorAndSelectionSignals();
        if (!((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_Space)) triggerPostKeyCompletion(event->text());
        return;
    }
    if (m_editorController && m_editorController->dispatch_key_press(event)) {
        triggerPostKeyCompletion(event->text());
        return;
    }
    QWidget::keyPressEvent(event);
}

void SourceCodeView::mouseMoveEvent(QMouseEvent* event) {
    m_lastMousePos = event->pos(); m_lastGlobalMousePos = event->globalPosition().toPoint();
    m_hoverTimer->start(400);
    if (m_snippetHoverTimer) m_snippetHoverTimer->start(180);
    QWidget::mouseMoveEvent(event);
}

void SourceCodeView::leaveEvent(QEvent* event) {
    m_hoverTimer->stop(); m_lastHoveredWord.clear();
    dismissSnippetHoverCard();
    if (!m_symbolHoverCard || !m_symbolHoverCard->isVisible() ||
        !m_symbolHoverCard->geometry().adjusted(-12, -12, 12, 12).contains(QCursor::pos())) {
        dismissSymbolHoverCard();
    }
    emit hideHoverTooltip(); QWidget::leaveEvent(event);
}

void SourceCodeView::mousePressEvent(QMouseEvent* event) {
    if (!m_forwardingPointerEvent && viewport()) {
        m_forwardingPointerEvent = true;
        QMouseEvent mapped(event->type(), viewport()->mapFrom(this, event->position().toPoint()),
                           event->globalPosition(), event->button(), event->buttons(), event->modifiers());
        QCoreApplication::sendEvent(viewport(), &mapped);
        m_forwardingPointerEvent = false;
    } else {
        QWidget::mousePressEvent(event);
    }
}

void SourceCodeView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (!m_forwardingPointerEvent && viewport()) {
        m_forwardingPointerEvent = true;
        QMouseEvent mapped(event->type(), viewport()->mapFrom(this, event->position().toPoint()),
                           event->globalPosition(), event->button(), event->buttons(), event->modifiers());
        QCoreApplication::sendEvent(viewport(), &mapped);
        m_forwardingPointerEvent = false;
    } else {
        QWidget::mouseDoubleClickEvent(event);
    }
}

void SourceCodeView::wheelEvent(QWheelEvent* event) {
    dismissSymbolHoverCard();
    if (event->modifiers() & Qt::ControlModifier) {
        QFont f = font(); const int d = event->angleDelta().y();
        f.setPointSize(std::clamp(f.pointSize() + ((d > 0) ? 1 : ((d < 0) ? -1 : 0)), 6, 72));
        setFont(f);
        if (m_editorViewport) m_editorViewport->set_editor_font(f);
        updateTabStopDistance(); syncSubwidgetGeometry(); event->accept();
    } else if (!m_forwardingPointerEvent && viewport()) {
        m_forwardingPointerEvent = true;
        QCoreApplication::sendEvent(viewport(), event);
        m_forwardingPointerEvent = false;
    } else {
        QWidget::wheelEvent(event);
    }
}

}  // namespace gridlock::ui
