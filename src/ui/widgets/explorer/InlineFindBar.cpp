/**
 * @file InlineFindBar.cpp
 * @brief Implementation of the compact floating inline text search and replace bar.
 */

#include "InlineFindBar.hpp"

#include <algorithm>

#include <QColor>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QPalette>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextCursor>
#include <QTextDocument>
#include <QVBoxLayout>

#include "../../../core/managers/ThemeManager.hpp"
#include "../../views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

InlineFindBar::InlineFindBar(QPlainTextEdit* editor, bool externalSelectionSync)
    : QWidget(editor), m_editor(editor), m_externalSelectionSync(externalSelectionSync) {
    initUi();
}

InlineFindBar::InlineFindBar(SourceCodeView* sourceView, bool externalSelectionSync)
    : QWidget(sourceView), m_sourceView(sourceView), m_externalSelectionSync(externalSelectionSync) {
    initUi();
}

void InlineFindBar::initUi() {
    setObjectName(QStringLiteral("InlineFindBar"));
    setAttribute(Qt::WA_StyledBackground, true);
    setAutoFillBackground(true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(6, 4, 6, 4);
    rootLayout->setSpacing(4);

    auto* findRow = new QWidget(this);
    auto* layout = new QHBoxLayout(findRow);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    m_toggleReplaceBtn = new QToolButton(findRow);
    m_toggleReplaceBtn->setObjectName(QStringLiteral("inlineFindToggleReplaceBtn"));
    m_toggleReplaceBtn->setText(QStringLiteral(">"));
    m_toggleReplaceBtn->setToolTip(tr("Toggle Replace (Ctrl+H)"));
    m_toggleReplaceBtn->setCheckable(true);
    m_toggleReplaceBtn->setFixedSize(20, 24);
    m_toggleReplaceBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    layout->addWidget(m_toggleReplaceBtn);

    m_findEdit = new QLineEdit(findRow);
    m_findEdit->setObjectName(QStringLiteral("inlineFindEdit"));
    m_findEdit->setPlaceholderText(tr("Find..."));
    m_findEdit->setClearButtonEnabled(true);
    m_findEdit->setMinimumWidth(145);
    m_findEdit->setFixedHeight(24);
    m_findEdit->installEventFilter(this);
    layout->addWidget(m_findEdit, 1);

    m_matchLabel = new QLabel(QStringLiteral("0/0"), findRow);
    m_matchLabel->setObjectName(QStringLiteral("inlineFindMatchLabel"));
    m_matchLabel->setAlignment(Qt::AlignCenter);
    m_matchLabel->setMinimumWidth(38);
    layout->addWidget(m_matchLabel);

    m_prevBtn = new QPushButton(tr("Prev"), findRow);
    m_prevBtn->setObjectName(QStringLiteral("inlineFindPrevBtn"));
    m_prevBtn->setToolTip(tr("Previous Match (Shift+Enter)"));
    m_prevBtn->setFixedHeight(24);
    layout->addWidget(m_prevBtn);

    m_nextBtn = new QPushButton(tr("Next"), findRow);
    m_nextBtn->setObjectName(QStringLiteral("inlineFindNextBtn"));
    m_nextBtn->setToolTip(tr("Next Match (Enter)"));
    m_nextBtn->setFixedHeight(24);
    layout->addWidget(m_nextBtn);

    if (m_sourceView) {
        m_selectAllBtn = new QPushButton(tr("All"), findRow);
        m_selectAllBtn->setObjectName(QStringLiteral("inlineFindSelectAllBtn"));
        m_selectAllBtn->setToolTip(tr("Select All Matches into Multi-Cursor SelectionSet"));
        m_selectAllBtn->setFixedHeight(24);
        layout->addWidget(m_selectAllBtn);
        connect(m_selectAllBtn, &QPushButton::clicked, this, &InlineFindBar::selectAllMatches);
    }

    m_caseCheck = new QCheckBox(tr("Aa"), findRow);
    m_caseCheck->setObjectName(QStringLiteral("inlineFindCaseCheck"));
    m_caseCheck->setToolTip(tr("Case Sensitive"));
    layout->addWidget(m_caseCheck);

    m_wholeWordBtn = new QToolButton(findRow);
    m_wholeWordBtn->setObjectName(QStringLiteral("inlineFindWholeWordBtn"));
    m_wholeWordBtn->setProperty("gl_search_filter_pill", true);
    m_wholeWordBtn->setText(QStringLiteral("W"));
    m_wholeWordBtn->setToolTip(tr("Match Whole Word"));
    m_wholeWordBtn->setCheckable(true);
    m_wholeWordBtn->setFixedHeight(22);
    m_wholeWordBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    layout->addWidget(m_wholeWordBtn);

    m_regexBtn = new QToolButton(findRow);
    m_regexBtn->setObjectName(QStringLiteral("inlineFindRegexBtn"));
    m_regexBtn->setProperty("gl_search_filter_pill", true);
    m_regexBtn->setText(QStringLiteral(".*"));
    m_regexBtn->setToolTip(tr("Use Regular Expression"));
    m_regexBtn->setCheckable(true);
    m_regexBtn->setFixedHeight(22);
    m_regexBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    layout->addWidget(m_regexBtn);

    m_closeBtn = new QPushButton(QStringLiteral("×"), findRow);
    m_closeBtn->setObjectName(QStringLiteral("inlineFindCloseBtn"));
    m_closeBtn->setToolTip(tr("Close Find Bar (Esc)"));
    m_closeBtn->setFixedSize(24, 24);
    layout->addWidget(m_closeBtn);
    rootLayout->addWidget(findRow);

    m_replaceRow = new QWidget(this);
    m_replaceRow->setObjectName(QStringLiteral("inlineReplaceRow"));
    auto* replaceLayout = new QHBoxLayout(m_replaceRow);
    replaceLayout->setContentsMargins(24, 0, 0, 0);
    replaceLayout->setSpacing(4);

    m_replaceEdit = new QLineEdit(m_replaceRow);
    m_replaceEdit->setObjectName(QStringLiteral("inlineReplaceEdit"));
    m_replaceEdit->setPlaceholderText(tr("Replace..."));
    m_replaceEdit->setClearButtonEnabled(true);
    m_replaceEdit->setMinimumWidth(145);
    m_replaceEdit->setFixedHeight(24);
    m_replaceEdit->installEventFilter(this);
    replaceLayout->addWidget(m_replaceEdit, 1);

    m_replaceOneBtn = new QPushButton(tr("Replace"), m_replaceRow);
    m_replaceOneBtn->setObjectName(QStringLiteral("inlineReplaceOneBtn"));
    m_replaceOneBtn->setToolTip(tr("Replace Current Match"));
    m_replaceOneBtn->setFixedHeight(24);
    replaceLayout->addWidget(m_replaceOneBtn);

    m_replaceAllBtn = new QPushButton(tr("Replace All"), m_replaceRow);
    m_replaceAllBtn->setObjectName(QStringLiteral("inlineReplaceAllBtn"));
    m_replaceAllBtn->setToolTip(tr("Replace All Matches"));
    m_replaceAllBtn->setFixedHeight(24);
    replaceLayout->addWidget(m_replaceAllBtn);

    m_replaceRow->hide();
    rootLayout->addWidget(m_replaceRow);

    connect(m_toggleReplaceBtn, &QToolButton::toggled, this, &InlineFindBar::setReplaceVisible);
    connect(m_findEdit, &QLineEdit::textChanged, this, [this]() { recomputeMatches(true); });
    connect(m_caseCheck, &QCheckBox::toggled, this, [this]() { recomputeMatches(true); });
    connect(m_wholeWordBtn, &QToolButton::toggled, this, [this]() { recomputeMatches(true); });
    connect(m_regexBtn, &QToolButton::toggled, this, [this]() { recomputeMatches(true); });
    connect(m_nextBtn, &QPushButton::clicked, this, &InlineFindBar::findNext);
    connect(m_prevBtn, &QPushButton::clicked, this, &InlineFindBar::findPrevious);
    connect(m_replaceOneBtn, &QPushButton::clicked, this, &InlineFindBar::replaceCurrent);
    connect(m_replaceAllBtn, &QPushButton::clicked, this, &InlineFindBar::replaceAll);
    connect(m_closeBtn, &QPushButton::clicked, this, &InlineFindBar::closeBar);

    if (m_sourceView) {
        m_sourceView->installEventFilter(this);
        if (m_sourceView->editorViewport()) m_sourceView->editorViewport()->installEventFilter(this);
        connect(m_sourceView, &SourceCodeView::textChanged, this, [this]() {
            if (isVisible() && !m_replacingInProgress) recomputeMatches(false);
        });
    } else if (m_editor) {
        m_editor->installEventFilter(this);
        if (m_editor->document()) {
            connect(m_editor->document(), &QTextDocument::contentsChanged, this, [this]() {
                if (isVisible() && !m_replacingInProgress) recomputeMatches(false);
            });
        }
    }

    hide();
}

QWidget* InlineFindBar::hostWidget() const {
    return m_sourceView ? static_cast<QWidget*>(m_sourceView) : static_cast<QWidget*>(m_editor);
}

QTextDocument* InlineFindBar::hostDocument() const {
    return m_editor ? m_editor->document() : nullptr;
}

QString InlineFindBar::hostPlainText() const {
    if (m_sourceView) return m_sourceView->toPlainText();
    return m_editor ? m_editor->toPlainText() : QString();
}

QTextCursor InlineFindBar::hostTextCursor() const {
    return m_editor ? m_editor->textCursor() : QTextCursor();
}

void InlineFindBar::setHostTextCursor(const QTextCursor& cur) {
    if (m_editor) m_editor->setTextCursor(cur);
}

void InlineFindBar::ensureHostCursorVisible() {
    if (m_sourceView) m_sourceView->ensureCursorVisible();
    else if (m_editor) m_editor->ensureCursorVisible();
}

bool InlineFindBar::hostIsReadOnly() const {
    if (m_sourceView) return m_sourceView->isReadOnly();
    return m_editor ? m_editor->isReadOnly() : true;
}

void InlineFindBar::openAndFocus() {
    if (!hostWidget()) return;
    const QString selected = m_sourceView ? m_sourceView->selectedText() : hostTextCursor().selectedText();
    if (!selected.isEmpty() && !selected.contains(QChar(0x2029)) && !selected.contains(QLatin1Char('\n'))) {
        if (m_findEdit->text() != selected) m_findEdit->setText(selected);
    }
    updatePositionAndStyle();
    show();
    raise();
    recomputeMatches(true);
    m_findEdit->setFocus(Qt::ShortcutFocusReason);
    m_findEdit->selectAll();
}

void InlineFindBar::openReplaceAndFocus() {
    setReplaceVisible(true);
    openAndFocus();
}

void InlineFindBar::setReplaceVisible(bool visible) {
    if (m_toggleReplaceBtn && m_toggleReplaceBtn->isChecked() != visible) {
        m_toggleReplaceBtn->blockSignals(true);
        m_toggleReplaceBtn->setChecked(visible);
        m_toggleReplaceBtn->blockSignals(false);
    }
    if (m_toggleReplaceBtn) m_toggleReplaceBtn->setText(visible ? QStringLiteral("v") : QStringLiteral(">"));
    if (m_replaceRow) m_replaceRow->setVisible(visible);
    if (isVisible()) updatePositionAndStyle();
}

bool InlineFindBar::isReplaceVisible() const { return m_replaceRow && !m_replaceRow->isHidden(); }

void InlineFindBar::closeBar() {
    if (!isVisible() && m_matches.isEmpty() && m_byteMatches.empty()) return;
    hide();
    m_matches.clear();
    m_byteMatches.clear();
    m_activeMatchIndex = -1;
    if (m_editor && !m_externalSelectionSync) m_editor->setExtraSelections({});
    if (QWidget* hw = hostWidget()) hw->setFocus(Qt::OtherFocusReason);
    emit matchesUpdated();
}

bool InlineFindBar::findNext() {
    if (matchCount() == 0) recomputeMatches(true);
    const int n = matchCount();
    if (n == 0) return false;
    m_activeMatchIndex = (m_activeMatchIndex + 1) % n;
    focusActiveMatch(true);
    return true;
}

bool InlineFindBar::findPrevious() {
    if (matchCount() == 0) recomputeMatches(true);
    const int n = matchCount();
    if (n == 0) return false;
    m_activeMatchIndex = (m_activeMatchIndex - 1 + n) % n;
    focusActiveMatch(true);
    return true;
}

void InlineFindBar::setSearchText(const QString& text) { m_findEdit->setText(text); }
QString InlineFindBar::searchText() const { return m_findEdit ? m_findEdit->text() : QString(); }
bool InlineFindBar::isCaseSensitive() const { return m_caseCheck && m_caseCheck->isChecked(); }
void InlineFindBar::setCaseSensitive(bool enabled) { if (m_caseCheck) m_caseCheck->setChecked(enabled); }
bool InlineFindBar::isWholeWord() const { return m_wholeWordBtn && m_wholeWordBtn->isChecked(); }
void InlineFindBar::setWholeWord(bool enabled) { if (m_wholeWordBtn) m_wholeWordBtn->setChecked(enabled); }
bool InlineFindBar::isRegex() const { return m_regexBtn && m_regexBtn->isChecked(); }
void InlineFindBar::setRegex(bool enabled) { if (m_regexBtn) m_regexBtn->setChecked(enabled); }

QList<QTextEdit::ExtraSelection> InlineFindBar::matchSelections() const {
    QList<QTextEdit::ExtraSelection> out;
    QTextDocument* doc = hostDocument();
    QWidget* hw = hostWidget();
    if (!isVisible() || !hw || !doc || m_matches.isEmpty()) return out;
    const bool isDark = hw->palette().color(QPalette::Base).lightness() < 128;
    const QColor passiveBg = isDark ? QColor(224, 175, 104, 70) : QColor(245, 158, 11, 75);
    const QColor activeBg = isDark ? QColor(224, 175, 104, 175) : QColor(245, 158, 11, 170);

    out.reserve(m_matches.size());
    for (int i = 0; i < m_matches.size(); ++i) {
        QTextEdit::ExtraSelection sel;
        sel.format.setBackground(i == m_activeMatchIndex ? activeBg : passiveBg);
        QTextCursor cur(doc);
        cur.setPosition(m_matches[i].first);
        cur.setPosition(m_matches[i].second, QTextCursor::KeepAnchor);
        sel.cursor = cur;
        out.append(sel);
    }
    return out;
}

void InlineFindBar::updatePositionAndStyle() {
    QWidget* hw = hostWidget();
    if (!hw) return;
    const bool isDark = hw->palette().color(QPalette::Base).lightness() < 128;
    const auto activePal = gridlock::core::ThemeManager::activePalette();
    const auto pal = (activePal.isDark == isDark)
                         ? activePal
                         : gridlock::core::ThemeManager::paletteForTheme(
                               isDark ? QStringLiteral("gridlock_slate") : QStringLiteral("daylight_light"));

    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    setFont(uiF);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const qreal uiPt = (std::max)(8.5, uiF.pointSizeF() - 1.0);
    const QString accentHoverHex =
        pal.isDark ? QColor(pal.accentHex).lighter(112).name() : QColor(pal.accentHex).darker(112).name();

    setStyleSheet(QStringLiteral(
        "QWidget#InlineFindBar { background-color: %1; border: 1px solid %4; border-radius: 4px; font-family: %8; }"
        "QWidget#InlineFindBar QLineEdit { background-color: %2; color: %3; border: 1px solid %4; border-radius: 3px; padding: 1px 6px; font-size: %9pt; font-family: %8; }"
        "QWidget#InlineFindBar QPushButton { background-color: %2; color: %3; border: 1px solid %4; border-radius: 3px; padding: 1px 6px; font-size: %9pt; font-family: %8; text-transform: none; }"
        "QWidget#InlineFindBar QToolButton[gl_search_filter_pill=\"true\"], QWidget#InlineFindBar QToolButton#inlineFindToggleReplaceBtn {"
        "  background-color: %2; color: %3; border: 1px solid %4; border-radius: 3px; padding: 1px 5px; font-size: %9pt; font-weight: 600; font-family: %8; text-transform: none; }"
        "QWidget#InlineFindBar QToolButton:hover, QWidget#InlineFindBar QPushButton:hover { background-color: %7; }"
        "QWidget#InlineFindBar QToolButton[gl_search_filter_pill=\"true\"]:checked, QWidget#InlineFindBar QToolButton#inlineFindToggleReplaceBtn:checked {"
        "  background-color: %5; color: %6; border: 1px solid %5; font-weight: 700; }"
        "QWidget#InlineFindBar QToolButton[gl_search_filter_pill=\"true\"]:checked:hover, QWidget#InlineFindBar QToolButton#inlineFindToggleReplaceBtn:checked:hover {"
        "  background-color: %10; color: %6; border: 1px solid %10; font-weight: 700; }"
        "QWidget#InlineFindBar QLabel, QWidget#InlineFindBar QCheckBox { color: %3; font-size: %9pt; font-family: %8; background: transparent; border: none; }")
                      .arg(pal.headerHex, pal.inputHex, pal.textHex, pal.borderHex,
                           pal.accentHex, pal.accentTextHex, pal.hoverHex, uiStack)
                      .arg(uiPt, 0, 'f', 1)
                      .arg(accentHoverHex));

    QScrollBar* vsb = m_sourceView ? m_sourceView->verticalScrollBar() : (m_editor ? m_editor->verticalScrollBar() : nullptr);
    QWidget* vp = m_sourceView ? m_sourceView->viewport() : (m_editor ? m_editor->viewport() : nullptr);
    const int sbW = (vsb && vsb->isVisible()) ? vsb->width() : 14;
    const int leftInset = vp ? vp->geometry().left() : 0;
    const int availW = (std::max)(220, hw->width() - leftInset - sbW - 12);
    const int barW = std::clamp(sizeHint().width(), 240, (std::min)(510, availW));
    const int barH = (std::max)(32, sizeHint().height());
    const int x = (std::max)(leftInset + 4, hw->width() - sbW - barW - 8);
    const int y = hw->contentsRect().top() + 6;
    setGeometry(x, y, barW, barH);
}

bool InlineFindBar::eventFilter(QObject* watched, QEvent* event) {
    const bool isHost = (watched == m_editor) || (watched == m_sourceView) ||
                        (m_sourceView && watched == m_sourceView->editorViewport());
    if (isHost && event) {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show) {
            if (isVisible()) updatePositionAndStyle();
        } else if (event->type() == QEvent::KeyPress) {
            auto* ke = static_cast<QKeyEvent*>(event);
            const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
            if (mods == Qt::ControlModifier && ke->key() == Qt::Key_F) {
                openAndFocus();
                return true;
            }
            if (mods == Qt::ControlModifier && ke->key() == Qt::Key_H) {
                openReplaceAndFocus();
                return true;
            }
            if (isVisible() && mods == Qt::NoModifier && ke->key() == Qt::Key_Escape) {
                closeBar();
                return true;
            }
        }
    } else if ((watched == m_findEdit || watched == m_replaceEdit) && event && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
        if (ke->key() == Qt::Key_Escape) { closeBar(); return true; }
        if (mods == Qt::ControlModifier && ke->key() == Qt::Key_H) {
            setReplaceVisible(!isReplaceVisible());
            return true;
        }
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            if (watched == m_replaceEdit) replaceCurrent();
            else if (ke->modifiers() & Qt::ShiftModifier) findPrevious();
            else findNext();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

}  // namespace gridlock::ui
