/**
 * @file ConditionalBreakpointDialogActions.cpp
 * @brief State accessors, theme styling, callout anchor positioning, and event handling
 *        for `ConditionalBreakpointDialog`.
 */

#include "ConditionalBreakpointDialog.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QApplication>
#include <QCheckBox>
#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QSettings>
#include <QShowEvent>
#include <QSpinBox>
#include <QTimer>

namespace gridlock::ui {

namespace {
constexpr int kPopoverWidthPx = 396;
constexpr int kPopoverMinHeightPx = 310;
constexpr int kCalloutCaretHeightPx = 10;
constexpr int kDefaultAnchorCaretOffsetPx = 18;
constexpr int kAnchorVerticalGapPx = 6;
constexpr int kScreenEdgeMarginPx = 8;

bool isRemoveShortcutKeyEvent(const QKeyEvent* keyEvent) noexcept {
    if (!keyEvent || keyEvent->key() != Qt::Key_F9) return false;
    constexpr Qt::KeyboardModifiers kDisallowedMods =
        Qt::ControlModifier | Qt::ShiftModifier | Qt::MetaModifier;
    return (keyEvent->modifiers() & kDisallowedMods) == Qt::NoModifier;
}
}  // namespace

/// @brief Stores full source document context for virtual-buffer `clangd` LSP expression completion.
void ConditionalBreakpointDialog::setSourceDocumentContext(const QString& filePath,
                                                           const QString& fullSourceText,
                                                           int lineOneBased) {
    m_sourceFilePath = filePath;
    m_fullSourceText = fullSourceText;
    if (lineOneBased > 0) m_targetLine = lineOneBased;
}

/// @brief Queries ClangdLspClient for member/symbol completions matching expr at m_targetLine.
QStringList ConditionalBreakpointDialog::completionsForExpression(const QString& expr) const {
    if (m_fullSourceText.isEmpty()) return {};
    return core::ClangdLspClient::instance().completeExpressionAtLine(
        m_sourceFilePath, m_fullSourceText, (std::max)(1, m_targetLine), expr);
}

/// @brief Appends or replaces the trailing member/identifier token in m_conditionEdit with completionLabel.
void ConditionalBreakpointDialog::applyCompletionItem(const QString& completionLabel) {
    if (!m_conditionEdit || completionLabel.trimmed().isEmpty()) return;
    const QString current = m_conditionEdit->text();
    int replaceStart = current.size();
    while (replaceStart > 0 && (current.at(replaceStart - 1).isLetterOrNumber() ||
                                current.at(replaceStart - 1) == QLatin1Char('_'))) {
        --replaceStart;
    }
    const QString updated = current.left(replaceStart) + completionLabel.trimmed();
    m_conditionEdit->setText(updated);
    m_conditionEdit->setCursorPosition(updated.size());
    m_conditionEdit->setFocus();
    if (m_completionPopup) m_completionPopup->hide();
}

/// @brief Returns the active title banner text displayed at the top of the popover.
QString ConditionalBreakpointDialog::targetLineSummaryText() const {
    return m_titleLabel ? m_titleLabel->text() : QString();
}

/// @brief Checks whether the breakpoint remains enabled (not unchecked and not removed).
bool ConditionalBreakpointDialog::isBreakpointEnabled() const {
    return !m_removeRequested && m_enabledCheck && m_enabledCheck->isChecked();
}

/// @brief Updates the Enabled checkbox state.
void ConditionalBreakpointDialog::setBreakpointEnabled(bool enabled) {
    m_initialEnabled = enabled;
    if (m_enabledCheck) m_enabledCheck->setChecked(enabled);
    if (enabled) m_removeRequested = false;
}

void ConditionalBreakpointDialog::accept() {
    if (m_saveDefaultScopeOnAccept) {
        QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
        settings.setValue(QStringLiteral("debugger/default_bp_suspend_scope"), m_pendingDefaultSuspendScope);
        m_saveDefaultScopeOnAccept = false;
    }
    const bool currentEnabled = isBreakpointEnabled();
    if (!m_removeRequested && m_targetLine > 0 && currentEnabled != m_initialEnabled) {
        m_initialEnabled = currentEnabled;
        emit breakpointEnabledToggled(m_sourceFilePath, m_targetLine, currentEnabled);
    }
    QDialog::accept();
}

/// @brief Resolves the selected execution suspension scope ("All", "Rank", or "None").
QString ConditionalBreakpointDialog::suspendScope() const {
    if (m_suspendCheck && !m_suspendCheck->isChecked()) return QStringLiteral("None");
    if (m_suspendRankRadio && m_suspendRankRadio->isChecked()) return QStringLiteral("Rank");
    return QStringLiteral("All");
}

/// @brief Applies a previously stored suspension scope ("All", "Rank", or "None") to the controls.
void ConditionalBreakpointDialog::setSuspendScope(const QString& scope) {
    if (scope.compare(QStringLiteral("None"), Qt::CaseInsensitive) == 0) {
        if (m_suspendCheck) m_suspendCheck->setChecked(false);
        return;
    }
    if (m_suspendCheck) m_suspendCheck->setChecked(true);
    if (scope.compare(QStringLiteral("Rank"), Qt::CaseInsensitive) == 0) {
        if (m_suspendRankRadio) m_suspendRankRadio->setChecked(true);
    } else if (m_suspendAllRadio) {
        m_suspendAllRadio->setChecked(true);
    }
}

/// @brief Inserts a preset expression into the condition input field and focuses it for editing.
void ConditionalBreakpointDialog::applyQuickPreset(const QString& expr) {
    if (!m_conditionEdit) return;
    m_conditionEdit->setText(expr.trimmed());
    m_conditionEdit->setFocus();
}

QString ConditionalBreakpointDialog::condition() const {
    return m_conditionEdit ? m_conditionEdit->text().trimmed() : QString();
}

int ConditionalBreakpointDialog::ignoreCount() const { return m_ignoreCountSpin ? m_ignoreCountSpin->value() : 0; }
void ConditionalBreakpointDialog::setIgnoreCount(int count) { if (m_ignoreCountSpin) m_ignoreCountSpin->setValue((std::max)(0, count)); }
bool ConditionalBreakpointDialog::isLogpoint() const { return m_logpointCheck && m_logpointCheck->isChecked() && !logMessage().isEmpty(); }
QString ConditionalBreakpointDialog::logMessage() const {
    return (m_logpointCheck && m_logpointCheck->isChecked() && m_logMessageEdit) ? m_logMessageEdit->text().trimmed() : QString();
}
void ConditionalBreakpointDialog::setLogMessage(const QString& message) {
    const QString clean = message.trimmed();
    if (m_logpointCheck) m_logpointCheck->setChecked(!clean.isEmpty());
    if (m_logMessageEdit) { m_logMessageEdit->setText(clean); m_logMessageEdit->setEnabled(!clean.isEmpty()); }
}
bool ConditionalBreakpointDialog::isTemporary() const { return m_temporaryCheck && m_temporaryCheck->isChecked(); }
void ConditionalBreakpointDialog::setTemporary(bool temporary) { if (m_temporaryCheck) m_temporaryCheck->setChecked(temporary); }
QStringList ConditionalBreakpointDialog::commands() const {
    if (!m_commandsEdit) return {};
    QStringList out;
    for (const QString& line : m_commandsEdit->toPlainText().split(QLatin1Char('\n')))
        if (const QString t = line.trimmed(); !t.isEmpty()) out.append(t);
    return out;
}
void ConditionalBreakpointDialog::setCommands(const QStringList& commands) {
    if (m_commandsEdit) m_commandsEdit->setPlainText(commands.join(QLatin1Char('\n')));
}

void ConditionalBreakpointDialog::reloadStyle() {
    const auto pal = core::managers::ThemeManager::paletteForTheme(
        core::managers::ThemeManager::instance().activeThemeId());
    const QFont uiF = core::managers::ThemeManager::uiFont();
    const QFont codeF = core::managers::ThemeManager::codeFont();
    const double uiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
    const double codePt = codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 9.0;
    const QString codeCss = core::managers::ThemeManager::codeFontCssStack();
    const int ctrlMinH = (std::max)(24, QFontMetrics(uiF).height() + 8);
    const QColor accent(pal.accentHex);
    const QColor header(pal.headerHex);
    const QString titleHex = pal.isDark ? QColor(pal.textHex).lighter(110).name() : pal.textHex;
    const QString inputBg = pal.isDark ? pal.canvasHex : pal.inputHex;
    const QString selBg = pal.isDark ? accent.darker(170).name() : accent.lighter(175).name();
    const QString btnHover = pal.isDark ? header.lighter(125).name() : header.darker(106).name();
    const QString dangerHex = pal.errorHex;
    const QString dangerHover = pal.errorBgHex;
    const QString doneFg = pal.accentTextHex;
    const QString doneHover = pal.isDark ? accent.lighter(112).name() : accent.darker(110).name();

    setStyleSheet(QStringLiteral(
        "QDialog#ConditionalBreakpointDialog QLabel { color: %1; background: transparent; font-size: %13pt; }\n"
        "QLabel#breakpointPopoverTitle { color: %2; font-size: %14pt; font-weight: 700; }\n"
        "QDialog#ConditionalBreakpointDialog QCheckBox, QDialog#ConditionalBreakpointDialog QRadioButton { color: %1; background: transparent; font-size: %13pt; spacing: 8px; padding: 2px 0px; }\n"
        "QDialog#ConditionalBreakpointDialog QLineEdit, QDialog#ConditionalBreakpointDialog QSpinBox { background: %3; color: %1; border: 1px solid %4; "
        "border-radius: 4px; padding: 1px 6px; min-height: %17px; "
        "font-family: %16; font-size: %15pt; }\n"
        "QDialog#ConditionalBreakpointDialog QLineEdit:focus, QDialog#ConditionalBreakpointDialog QPlainTextEdit:focus, QDialog#ConditionalBreakpointDialog QSpinBox:focus { border: 1px solid %5; }\n"
        "QDialog#ConditionalBreakpointDialog QPlainTextEdit { background: %3; color: %1; border: 1px solid %4; "
        "border-radius: 4px; padding: 3px 6px; font-family: %16; font-size: %15pt; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox { background: %3; color: %1; border: 1px solid %4; "
        "border-radius: 4px; padding: 1px 22px 1px 8px; text-align: left; min-height: %17px; font-size: %13pt; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox:hover { border-color: %5; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox QAbstractItemView { background: %3; color: %1; border: 1px solid %4; border-radius: 6px; padding: 4px; padding-left: 4px; outline: none; "
        "selection-background-color: %6; selection-color: %1; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox QAbstractItemView::item { text-align: left; min-height: %17px; padding: 5px 12px; margin: 1px 2px; border: none; border-left: 2px solid transparent; border-radius: 4px; color: %1; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox QAbstractItemView::item:hover { background: %8; color: %1; }\n"
        "QDialog#ConditionalBreakpointDialog QComboBox QAbstractItemView::item:selected { background: %6; color: %1; border: none; border-left: 2px solid %5; border-radius: 4px; font-weight: 600; }\n"
        "QDialog#ConditionalBreakpointDialog QPushButton { background: %7; color: %1; border: 1px solid %4; "
        "border-radius: 4px; padding: 2px 10px; min-height: %17px; font-size: %13pt; }\n"
        "QDialog#ConditionalBreakpointDialog QPushButton:hover, QDialog#ConditionalBreakpointDialog QPushButton:focus { background: %8; border-color: %5; }\n"
        "QDialog#ConditionalBreakpointDialog QPushButton:disabled { background: %18; color: %19; border-color: %4; }\n"
        "QPushButton#removeBreakpointBtn { background: transparent; color: %9; border: 1px solid transparent; "
        "padding: 2px 6px; font-weight: 600; }\n"
        "QPushButton#removeBreakpointBtn:hover { background: %10; border-color: %9; }\n"
        "QPushButton#doneBreakpointBtn { background: %5; color: %11; border: 1px solid %5; "
        "font-weight: 600; padding: 2px 14px; }\n"
        "QPushButton#doneBreakpointBtn:hover { background: %12; }\n"
        "QPushButton#openExecutionControlCenterBtn { background: %3; color: %5; border: 1px solid %4; "
        "font-weight: 600; padding: 2px 10px; }\n"
        "QPushButton#openExecutionControlCenterBtn:hover { background: %8; border-color: %5; }\n")
        .arg(pal.textHex, titleHex, inputBg, pal.borderHex, pal.accentHex,
             selBg, pal.headerHex, btnHover, dangerHex, dangerHover, doneFg, doneHover,
             QString::number(uiPt, 'f', 1),
             QString::number(uiPt + 0.5, 'f', 1),
             QString::number(codePt, 'f', 1),
             codeCss,
             QString::number(ctrlMinH),
             pal.disabledBgHex,
             pal.disabledTextHex));

    if (m_makeDefaultBtn) m_makeDefaultBtn->setMinimumHeight(ctrlMinH);
    if (m_conditionEdit) m_conditionEdit->setMinimumHeight(ctrlMinH);
    if (m_divider) m_divider->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(pal.borderHex));
    if (m_completionPopup) m_completionPopup->reloadStyle();
    update();
}

void ConditionalBreakpointDialog::positionNearAnchor(const QPoint& globalAnchorPos) {
    adjustSize();
    const int dlgW = (std::max)({width(), sizeHint().width(), kPopoverWidthPx});
    const int dlgH = (std::max)({height(), sizeHint().height(), kPopoverMinHeightPx});

    int targetX = (std::max)(kScreenEdgeMarginPx, globalAnchorPos.x() - kDefaultAnchorCaretOffsetPx);
    int targetY = globalAnchorPos.y() + kAnchorVerticalGapPx;

    QScreen* screen = QGuiApplication::screenAt(globalAnchorPos);
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen) {
        const QRect avail = screen->availableGeometry();
        if (avail.isValid()) {
            const int minX = avail.left() + kScreenEdgeMarginPx;
            const int maxX = (std::max)(minX, avail.right() - dlgW - kScreenEdgeMarginPx);
            const int minY = avail.top() + kScreenEdgeMarginPx;
            const int maxY = (std::max)(minY, avail.bottom() - dlgH - kScreenEdgeMarginPx);
            targetX = std::clamp(targetX, minX, maxX);
            targetY = std::clamp(targetY, minY, maxY);
        }
    }

    m_caretCenterX = std::clamp(globalAnchorPos.x() - targetX, 18, dlgW - 18);
    m_anchoredGlobalPos = QPoint(targetX, targetY);
    m_hasExplicitAnchor = true;
    setAttribute(Qt::WA_Moved, true);
    move(m_anchoredGlobalPos);
    update();
}

void ConditionalBreakpointDialog::showAtGlobalPos(const QPoint& globalAnchorPos) {
    positionNearAnchor(globalAnchorPos);
    show();
    raise();
    activateWindow();
    if (m_conditionEdit) {
        m_conditionEdit->setFocus();
    }
}

void ConditionalBreakpointDialog::triggerRemoveBreakpoint() {
    if (m_removeRequested) return;
    m_removeRequested = true;
    if (m_enabledCheck) m_enabledCheck->setChecked(false);
    emit removeBreakpointRequested();
    accept();
}

bool ConditionalBreakpointDialog::hasFocusInsideDialogOrOwnedPopup() const {
    if (m_completionPopup && m_completionPopup->isVisible()) return true;
    if (QWidget* popup = QApplication::activePopupWidget(); popup && (popup == this || isAncestorOf(popup))) return true;
    if (QWidget* activeWin = QApplication::activeWindow(); activeWin && (activeWin == this || isAncestorOf(activeWin))) return true;
    if (QWidget* focusW = QApplication::focusWidget(); focusW && (focusW == this || isAncestorOf(focusW))) return true;
    return false;
}

void ConditionalBreakpointDialog::keyPressEvent(QKeyEvent* event) {
    if (!event) { QDialog::keyPressEvent(event); return; }
    if (isRemoveShortcutKeyEvent(event)) {
        event->accept();
        triggerRemoveBreakpoint();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        if (m_completionPopup && m_completionPopup->isVisible()) { m_completionPopup->hide(); event->accept(); return; }
        event->accept();
        reject();
        return;
    }
    QDialog::keyPressEvent(event);
}

bool ConditionalBreakpointDialog::event(QEvent* event) {
    if (event && event->type() == QEvent::ShortcutOverride) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (isRemoveShortcutKeyEvent(keyEvent)) { keyEvent->accept(); return true; }
    }
    if (event && event->type() == QEvent::WindowDeactivate && !isModal() && isVisible()) {
        const QPointer<ConditionalBreakpointDialog> selfGuard(this);
        QTimer::singleShot(0, this, [selfGuard]() {
            if (selfGuard && selfGuard->isVisible() && !selfGuard->isModal() && !selfGuard->hasFocusInsideDialogOrOwnedPopup()) {
                selfGuard->reject();
            }
        });
    }
    return QDialog::event(event);
}

void ConditionalBreakpointDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (qApp && !m_appFilterInstalled) {
        qApp->installEventFilter(this);
        m_appFilterInstalled = true;
    }
    if (event && !event->spontaneous()) {
        m_removeRequested = false;
        if (QGuiApplication::platformName() != QLatin1String("offscreen")) raise();
        activateWindow();
        if (m_conditionEdit) m_conditionEdit->setFocus();
    }
    if (m_hasExplicitAnchor) move(m_anchoredGlobalPos);
}

void ConditionalBreakpointDialog::hideEvent(QHideEvent* event) {
    if (qApp && m_appFilterInstalled) {
        qApp->removeEventFilter(this);
        m_appFilterInstalled = false;
    }
    QDialog::hideEvent(event);
}

void ConditionalBreakpointDialog::contextMenuEvent(QContextMenuEvent* event) {
    if (event) {
        event->accept();
    }
}

void ConditionalBreakpointDialog::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const qreal topY = static_cast<qreal>(kCalloutCaretHeightPx);
    const QRectF cardRect(0.5, topY + 0.5, width() - 1.0, height() - topY - 1.0);
    QPainterPath cardPath;
    cardPath.addRoundedRect(cardRect, 8.0, 8.0);

    const qreal cx = static_cast<qreal>(std::clamp(m_caretCenterX, 18, width() - 18));
    QPainterPath caretPath;
    caretPath.moveTo(cx - 7.5, topY + 1.5);
    caretPath.lineTo(cx, 1.5);
    caretPath.lineTo(cx + 7.5, topY + 1.5);
    caretPath.closeSubpath();

    const auto pal = core::managers::ThemeManager::paletteForTheme(
        core::managers::ThemeManager::instance().activeThemeId());
    const QColor cardBg = pal.isDark ? QColor(pal.headerHex).lighter(115) : QColor(pal.canvasHex);
    const QPainterPath calloutShape = cardPath.united(caretPath);
    painter.setPen(QPen(QColor(pal.borderHex), 1.2));
    painter.setBrush(cardBg);
    painter.drawPath(calloutShape);
}

int ConditionalBreakpointDialog::ompThreadFilter() const noexcept {
    if (!m_ompTidCheck || !m_ompTidSpin || !m_ompTidCheck->isChecked()) return -1;
    return m_ompTidSpin->value();
}

void ConditionalBreakpointDialog::setOmpThreadFilter(int tid) {
    if (!m_ompTidCheck || !m_ompTidSpin) return;
    if (tid >= 0) {
        m_ompTidCheck->setChecked(true);
        m_ompTidSpin->setValue((std::clamp)(tid, 0, 255));
        m_ompTidSpin->setEnabled(true);
    } else {
        m_ompTidCheck->setChecked(false);
        m_ompTidSpin->setEnabled(false);
    }
}

QString ConditionalBreakpointDialog::effectiveCondition() const {
    const QString base = condition();
    const int tid = ompThreadFilter();
    if (tid < 0) return base;
    const QString ompPred = QStringLiteral("omp_get_thread_num() == %1").arg(tid);
    if (base.isEmpty()) return ompPred;
    if (base.contains(ompPred)) return base;
    return QStringLiteral("(%1) && (%2)").arg(base, ompPred);
}

}  // namespace gridlock::ui
