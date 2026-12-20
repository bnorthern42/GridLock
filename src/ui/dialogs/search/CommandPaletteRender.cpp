/**
 * @file CommandPaletteRender.cpp
 * @brief Delegate rendering, theme-aware QSS geometry, size presets, and source preview for CommandPaletteDialog.
 */

#include "CommandPaletteDialog.hpp"

#include <algorithm>

#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPainter>
#include <QPointer>
#include <QStyledItemDelegate>
#include <QTextBlock>
#include <QTextCursor>
#include <QtConcurrent/QtConcurrentRun>

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {
namespace {

class CommandPaletteItemDelegate : public QStyledItemDelegate {
public:
    explicit CommandPaletteItemDelegate(QObject* parent = nullptr)
        : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex&) const override {
        const int rowH = (std::max)(42, opt.fontMetrics.height() * 2 + 14);
        return QSize(420, rowH);
    }

    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
        if (!p) return;
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);

        const auto pal = gridlock::core::ThemeManager::activePalette();
        const bool isDark = pal.isDark;
        const bool isSel = (opt.state & QStyle::State_Selected) != 0;
        const bool isHov = (opt.state & QStyle::State_MouseOver) != 0;

        const QRect rr = opt.rect.adjusted(4, 2, -4, -2);
        const QColor rowBg = isSel ? QColor(pal.selectionBgHex)
                                   : (isHov ? QColor(pal.hoverHex) : QColor(Qt::transparent));
        if (rowBg.alpha() > 0) {
            p->setPen(isSel ? QColor(pal.accentHex) : QColor(Qt::NoPen));
            p->setBrush(rowBg);
            p->drawRoundedRect(rr, 5.0, 5.0);
        }

        const QString title = idx.data(Qt::UserRole).toString();
        const QString subtitle = idx.data(Qt::UserRole + 1).toString();
        const QString badge = idx.data(Qt::UserRole + 2).toString();
        QSet<int> matchedSet;
        for (const QVariant& v : idx.data(Qt::UserRole + 4).toList()) {
            matchedSet.insert(v.toInt());
        }

        QString catTag = QStringLiteral("ACT");
        QColor catColor(pal.infoHex);
        switch (static_cast<PaletteItem::Category>(idx.data(Qt::UserRole + 3).toInt())) {
            case PaletteItem::Category::Action:
                catTag = QStringLiteral("ACT");
                catColor = QColor(pal.infoHex);
                break;
            case PaletteItem::Category::File:
                catTag = QStringLiteral("FILE");
                catColor = QColor(pal.successHex);
                break;
            case PaletteItem::Category::Symbol:
                catTag = QStringLiteral("SYM");
                catColor = QColor(pal.warningHex);
                break;
            case PaletteItem::Category::Rank:
                catTag = QStringLiteral("RANK");
                catColor = QColor(pal.accentHex);
                break;
            case PaletteItem::Category::Theme:
                catTag = QStringLiteral("THEME");
                catColor = QColor(pal.errorHex);
                break;
            case PaletteItem::Category::Text:
                catTag = QStringLiteral("TEXT");
                catColor = QColor(pal.warningHex);
                break;
        }
        if (gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(catColor, rowBg) < 4.5) {
            catColor = QColor(pal.contrastTextFor(rowBg.name()));
        }

        const int line1Top = rr.top() + 3;
        const int line1H = (std::max)(18, opt.fontMetrics.height() + 2);
        QFont tagFont = opt.font;
        tagFont.setPointSize((std::max)(8, opt.font.pointSize() - 2));
        tagFont.setBold(true);
        p->setFont(tagFont);

        const int tagW = CommandPaletteDialog::computeCategoryTagWidth(
            opt.font, static_cast<PaletteItem::Category>(idx.data(Qt::UserRole + 3).toInt()));
        const QRect tagRect(rr.left() + 8, line1Top, tagW, line1H);
        QColor tagFill = catColor;
        tagFill.setAlpha(isDark ? 40 : 28);
        p->setPen(catColor);
        p->setBrush(tagFill);
        p->drawRoundedRect(tagRect, 3.5, 3.5);
        p->drawText(tagRect, Qt::AlignCenter, catTag);

        int rightLimit = rr.right() - 8;
        if (!badge.isEmpty()) {
            const QFontMetrics bfm(tagFont);
            const int bw = (std::min)(136, bfm.horizontalAdvance(badge) + 14);
            const QRect br(rightLimit - bw, line1Top, bw, line1H);
            p->setPen(QColor(pal.borderHex));
            p->setBrush(QColor(pal.surfaceHex));
            p->drawRoundedRect(br, 3.5, 3.5);
            p->setPen(QColor(pal.mutedTextHex));
            p->drawText(br, Qt::AlignCenter, bfm.elidedText(badge, Qt::ElideRight, bw - 8));
            rightLimit = br.left() - 8;
        }

        const int titleX = tagRect.right() + 8;
        int cursorX = titleX;
        QFont titleFont = opt.font;
        titleFont.setWeight(QFont::DemiBold);
        QFont matchFont = opt.font;
        matchFont.setBold(true);
        const QFontMetrics tfm(titleFont);
        const QFontMetrics mfm(matchFont);
        const QColor normalFg(pal.textHex);
        const QColor matchFg(pal.accentHex);
        const int ellW = tfm.horizontalAdvance(QStringLiteral("..."));

        for (int i = 0; i < title.size(); ++i) {
            const bool m = matchedSet.contains(i);
            p->setFont(m ? matchFont : titleFont);
            p->setPen(m ? matchFg : normalFg);
            const QString ch(title.at(i));
            const int cw = m ? mfm.horizontalAdvance(ch) : tfm.horizontalAdvance(ch);
            if (cursorX + cw > rightLimit - (i + 1 < title.size() ? ellW : 0)) {
                p->setFont(titleFont);
                p->setPen(normalFg);
                p->drawText(QRect(cursorX, line1Top, ellW + 2, line1H),
                            Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("..."));
                break;
            }
            p->drawText(QRect(cursorX, line1Top, cw + 2, line1H),
                        Qt::AlignLeft | Qt::AlignVCenter, ch);
            cursorX += cw;
        }

        if (!subtitle.isEmpty()) {
            const int line2Top = line1Top + line1H + 1;
            const int line2H = (std::max)(14, rr.bottom() - line2Top - 2);
            const int subW = rr.right() - 8 - titleX;
            if (subW > 16) {
                QFont subFont = opt.font;
                subFont.setPointSize((std::max)(8, opt.font.pointSize() - 1));
                p->setFont(subFont);
                p->setPen(QColor(pal.mutedTextHex));
                const Qt::TextElideMode elide =
                    subtitle.contains(QLatin1Char('/')) ? Qt::ElideMiddle : Qt::ElideRight;
                p->drawText(QRect(titleX, line2Top, subW, line2H),
                            Qt::AlignLeft | Qt::AlignVCenter,
                            QFontMetrics(subFont).elidedText(subtitle, elide, subW));
            }
        }
        p->restore();
    }
};

}  // namespace

int CommandPaletteDialog::computeCategoryTagWidth(const QFont& baseFont, Category /*category*/) {
    QFont tagFont = baseFont;
    tagFont.setPointSize((std::max)(8, baseFont.pointSize() - 2));
    tagFont.setBold(true);
    const QFontMetrics fm(tagFont);
    return (std::max)(46, fm.horizontalAdvance(QStringLiteral("THEME")) + 12);
}

bool CommandPaletteDialog::isTextSearchActive() const {
    return (m_textSearchWatcher && m_textSearchWatcher->isRunning()) ||
           (m_textSearchDebounceTimer && m_textSearchDebounceTimer->isActive());
}

void CommandPaletteDialog::installResultItemDelegate() {
    if (m_resultsList) {
        m_resultsList->setItemDelegate(new CommandPaletteItemDelegate(m_resultsList));
    }
}

void CommandPaletteDialog::reloadStyle() {
    if (m_reloadingStyle) return;
    m_reloadingStyle = true;

    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const qreal basePt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.5;
    const QString inputPt = QString::number((std::max)(8.5, basePt + 1.0), 'f', 1);
    const QString uiPt = QString::number((std::max)(8.0, basePt), 'f', 1);
    const QString smallPt = QString::number((std::max)(8.0, basePt - 0.5), 'f', 1);
    const int fmH = fontMetrics().height();
    const int scopeTabOuterH = (std::max)(28, fmH + 12);
    const int scopeTabContentH = (std::max)(24, scopeTabOuterH - 2);
    const int rightCtrlOuterH = (std::max)(26, fmH + 10);
    const int rightCtrlContentH = (std::max)(22, rightCtrlOuterH - 2);
    const int inputOuterH = (std::max)(34, fmH + 16);
    const int inputContentH = (std::max)(30, inputOuterH - 2);
    const QString secBtnBorder = pal.isDark ? QColor(pal.borderHex).lighter(165).name()
                                            : QColor(pal.borderHex).darker(115).name();
    const QColor accentCol(pal.accentHex);
    const QString filterCheckedBg = QStringLiteral("rgba(%1, %2, %3, %4)")
                                        .arg(accentCol.red())
                                        .arg(accentCol.green())
                                        .arg(accentCol.blue())
                                        .arg(pal.isDark ? 64 : 42);

    setStyleSheet(QStringLiteral(
        "QDialog#CommandPaletteDialog { "
        "  background-color: %1; border: 1px solid %2; border-radius: 8px; "
        "}"
        "QWidget#commandPaletteHeaderBar, QWidget#commandPaletteResultsPane, QWidget#commandPalettePreviewPane { "
        "  background-color: transparent; border: none; "
        "}"
        "QSplitter#commandPaletteSplitter::handle { "
        "  background-color: transparent; border: none; width: 8px; "
        "}"
        "QFrame#commandPaletteHeaderSep { "
        "  background-color: %2; border: none; "
        "}"
        "QLineEdit#CommandPaletteInput { "
        "  background-color: %3; color: %4; border: 1px solid %5; border-radius: 5px; "
        "  height: %12px; min-height: %12px; max-height: %12px; "
        "  padding: 0px 10px; margin: 0px; font-size: %16pt; "
        "}"
        "QLineEdit#CommandPaletteInput[gl_invalid_regex=\"true\"] { "
        "  border: 1px solid %14; "
        "}"
        "QLabel#CommandPaletteModePill { "
        "  background-color: %3; color: %5; border: 1px solid %5; border-radius: 5px; "
        "  min-height: %12px; max-height: %12px; "
        "  padding: 0px 10px; margin: 0px; font-size: %18pt; font-weight: 700; "
        "}"
        "QToolButton[gl_search_filter_pill=\"true\"] { "
        "  background-color: %7; color: %6; border: 1px solid %10; border-radius: 5px; "
        "  height: %12px; min-height: %12px; max-height: %12px; "
        "  padding: 0px 8px; margin: 0px; font-size: %17pt; font-weight: 700; "
        "}"
        "QToolButton[gl_search_filter_pill=\"true\"]:hover { "
        "  background-color: %8; color: %4; border: 1px solid %5; "
        "}"
        "QToolButton[gl_search_filter_pill=\"true\"]:focus { "
        "  border: 1px solid %5; color: %4; "
        "}"
        "QToolButton[gl_search_filter_pill=\"true\"]:checked { "
        "  background-color: %13; color: %4; border: 1px solid %5; font-weight: 700; "
        "}"
        "QToolButton[gl_search_filter_pill=\"true\"]:checked:hover { "
        "  background-color: %13; color: %5; border: 1px solid %5; "
        "}"
        "QLabel#searchRegexErrorLabel { "
        "  background-color: %15; color: %14; border: 1px solid %14; border-radius: 4px; "
        "  padding: 3px 8px; margin: 0px; font-size: %18pt; font-weight: 600; "
        "}"
        "QLabel#CommandPaletteCountLabel { "
        "  background-color: transparent; color: %6; border: 1px solid transparent; "
        "  min-height: %11px; max-height: %11px; "
        "  padding: 0px 6px; margin: 0px; font-size: %18pt; font-weight: 600; "
        "}"
        "QLabel#commandPaletteResultsHeader, QLabel#commandPalettePreviewHeader { "
        "  background-color: transparent; color: %6; border: none; "
        "  padding: 2px 4px; font-size: %18pt; font-weight: 600; "
        "}"
        "QToolButton[gl_scope_tab=\"true\"] { "
        "  background-color: transparent; color: %6; border: 1px solid transparent; border-radius: 5px; "
        "  height: %9px; min-height: %9px; max-height: %9px; "
        "  padding: 0px 10px; margin: 0px; font-size: %17pt; font-weight: 600; "
        "}"
        "QToolButton[gl_scope_tab=\"true\"]:hover { "
        "  background-color: %8; color: %4; border: 1px solid %10; "
        "}"
        "QToolButton[gl_scope_tab=\"true\"]:focus { "
        "  border: 1px solid %5; color: %4; "
        "}"
        "QToolButton[gl_scope_tab=\"true\"]:checked { "
        "  background-color: %3; color: %5; border: 1px solid %5; font-weight: 700; "
        "}"
        "QToolButton#commandPaletteSizePresetBtn, QToolButton#commandPalettePreviewToggleBtn, QToolButton#commandPaletteCloseBtn, QToolButton#paletteOpenInFindDockBtn { "
        "  background-color: %7; color: %4; border: 1px solid %10; border-radius: 4px; "
        "  height: %11px; min-height: %11px; max-height: %11px; "
        "  padding: 0px 9px; margin: 0px; font-size: %18pt; font-weight: 600; "
        "}"
        "QToolButton#commandPalettePreviewToggleBtn:checked { "
        "  background-color: %3; color: %5; border: 1px solid %5; font-weight: 700; "
        "}"
        "QToolButton#commandPaletteSizePresetBtn:hover, QToolButton#commandPalettePreviewToggleBtn:hover, QToolButton#commandPaletteCloseBtn:hover, QToolButton#paletteOpenInFindDockBtn:hover, "
        "QToolButton#commandPaletteSizePresetBtn:focus, QToolButton#commandPalettePreviewToggleBtn:focus, QToolButton#commandPaletteCloseBtn:focus, QToolButton#paletteOpenInFindDockBtn:focus { "
        "  background-color: %8; border: 1px solid %5; color: %4; "
        "}"
        "QToolButton#commandPalettePreviewToggleBtn:checked:hover { "
        "  background-color: %3; border: 1px solid %5; color: %5; "
        "}"
        "QListWidget#CommandPaletteResults { "
        "  background-color: %3; color: %4; border: 1px solid %2; border-radius: 5px; "
        "  padding: 4px 3px; outline: none; "
        "}"
        "QListWidget#CommandPaletteResults:focus { border: 1.5px solid %5; }"
        "QPlainTextEdit#commandPalettePreviewEdit { "
        "  background-color: %3; color: %4; border: 1px solid %2; border-radius: 5px; padding: 4px 6px; "
        "}"
        "QListWidget#CommandPaletteResults QScrollBar:vertical, QPlainTextEdit#commandPalettePreviewEdit QScrollBar:vertical { "
        "  width: 8px; background: transparent; margin: 3px 1px; border: none; "
        "}"
        "QListWidget#CommandPaletteResults QScrollBar::handle:vertical, QPlainTextEdit#commandPalettePreviewEdit QScrollBar::handle:vertical { "
        "  background-color: %10; border-radius: 3px; min-height: 24px; "
        "}"
        "QListWidget#CommandPaletteResults QScrollBar::add-line:vertical, QListWidget#CommandPaletteResults QScrollBar::sub-line:vertical, "
        "QPlainTextEdit#commandPalettePreviewEdit QScrollBar::add-line:vertical, QPlainTextEdit#commandPalettePreviewEdit QScrollBar::sub-line:vertical { "
        "  height: 0px; background: none; border: none; "
        "}")
                      .arg(pal.canvasHex, pal.borderHex, pal.inputHex, pal.textHex, pal.accentHex,
                           pal.mutedTextHex, pal.surfaceHex, pal.hoverHex)
                      .arg(scopeTabContentH)
                      .arg(secBtnBorder)
                      .arg(rightCtrlContentH)
                      .arg(inputContentH)
                      .arg(filterCheckedBg, pal.errorHex, pal.errorBgHex, inputPt, uiPt, smallPt));

    updateScopeTabHeights();
    if (m_resultsList && m_resultsList->viewport()) m_resultsList->viewport()->update();
    m_reloadingStyle = false;
}

void CommandPaletteDialog::updateScopeTabHeights() {
    const int dlgFmH = fontMetrics().height();
    const int scopeTabH = (std::max)(28, dlgFmH + 12);
    for (QToolButton* btn : m_scopeButtons) {
        if (!btn) continue;
        const int h = (std::max)(scopeTabH, btn->fontMetrics().height() + 12);
        btn->setMinimumHeight(h);
        btn->setMaximumHeight(QWIDGETSIZE_MAX);
        btn->setMinimumWidth((std::max)(44, btn->fontMetrics().horizontalAdvance(btn->text()) + 22));
    }

    const int rightCtrlH = (std::max)(26, dlgFmH + 10);
    if (m_countLabel) {
        m_countLabel->setFixedHeight(rightCtrlH);
    }
    for (QToolButton* rightBtn : {m_sizePresetBtn, m_previewToggleBtn, m_closeBtn, m_openInFindDockBtn}) {
        if (!rightBtn) continue;
        const int h = (std::max)(rightCtrlH, rightBtn->fontMetrics().height() + 10);
        rightBtn->setFixedHeight(rightCtrlH);
        if (h > rightCtrlH) rightBtn->setFixedHeight(h);
        rightBtn->setMinimumWidth(
            (std::max)(36, rightBtn->fontMetrics().horizontalAdvance(rightBtn->text()) + 18));
    }

    const int inputH = (std::max)(34, dlgFmH + 16);
    if (m_modePillLabel) {
        m_modePillLabel->setFixedHeight(inputH);
        m_modePillLabel->setMinimumWidth(
            (std::max)(54, m_modePillLabel->fontMetrics().horizontalAdvance(m_modePillLabel->text()) + 22));
    }
    if (m_inputEdit) {
        m_inputEdit->setFixedHeight(inputH);
    }
    for (QToolButton* filterBtn : {m_caseSensitiveBtn, m_wholeWordBtn, m_regexBtn}) {
        if (!filterBtn) continue;
        filterBtn->setFixedHeight(inputH);
        filterBtn->setMinimumWidth(
            (std::max)(34, filterBtn->fontMetrics().horizontalAdvance(filterBtn->text()) + 18));
    }
}

void CommandPaletteDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (!m_initialShowDone) {
        m_initialShowDone = true;
        reloadStyle();
    }
}

void CommandPaletteDialog::changeEvent(QEvent* event) {
    QDialog::changeEvent(event);
    if (!m_reloadingStyle && event &&
        (event->type() == QEvent::FontChange || event->type() == QEvent::ApplicationFontChange)) {
        reloadStyle();
    } else if (!m_reloadingStyle && event && event->type() == QEvent::StyleChange) {
        updateScopeTabHeights();
    }
}

void CommandPaletteDialog::applySizePreset(const QString& preset) {
    const QString key = (preset.isEmpty()
                             ? gridlock::core::ConfigManager::instance().searchPopupSize()
                             : preset)
                            .trimmed()
                            .toLower();
    QSize target(960, 560);
    QString badge = QStringLiteral("L");
    QString fullName = QStringLiteral("Large");
    if (key == QStringLiteral("small") || key == QStringLiteral("s")) {
        target = QSize(760, 440);
        badge = QStringLiteral("S");
        fullName = QStringLiteral("Small");
    } else if (key == QStringLiteral("medium") || key == QStringLiteral("m")) {
        target = QSize(860, 500);
        badge = QStringLiteral("M");
        fullName = QStringLiteral("Medium");
    } else if (key == QStringLiteral("xlarge") || key == QStringLiteral("x-large") ||
               key == QStringLiteral("xl")) {
        target = QSize(1120, 650);
        badge = QStringLiteral("XL");
        fullName = QStringLiteral("X-Large");
    }
    if (m_sizePresetBtn) {
        m_sizePresetBtn->setText(badge);
        m_sizePresetBtn->setToolTip(
            tr("Search Everywhere Size: %1 (%2x%3) - click or press Alt+S to cycle S / M / L / XL")
                .arg(fullName)
                .arg(target.width())
                .arg(target.height()));
        m_sizePresetBtn->setMinimumWidth(
            (std::max)(36, m_sizePresetBtn->fontMetrics().horizontalAdvance(badge) + 18));
    }
    if (QWidget* p = parentWidget()) {
        const QRect g = p->geometry();
        const int maxW = (std::max)(540, g.width() - 48);
        const int maxH = (std::max)(360, g.height() - 48);
        const int w = (std::min)(maxW, target.width());
        const int h = (std::min)(maxH, target.height());
        resize(w, h);
        if (m_contentSplitter) m_contentSplitter->setSizes({(w * 56) / 100, (w * 44) / 100});
        if (QGuiApplication::platformName() != QStringLiteral("offscreen")) {
            move(p->mapToGlobal(QPoint((g.width() - w) / 2, (std::max)(24, (g.height() - h) / 6))));
        }
    } else {
        resize(target);
        if (m_contentSplitter) {
            m_contentSplitter->setSizes({(target.width() * 56) / 100, (target.width() * 44) / 100});
        }
    }
}

void CommandPaletteDialog::cycleSizePreset() {
    static const QStringList kOrder = {
        QStringLiteral("small"), QStringLiteral("medium"),
        QStringLiteral("large"), QStringLiteral("xlarge")};
    const QString cur = gridlock::core::ConfigManager::instance().searchPopupSize();
    const int idx = kOrder.indexOf(cur);
    const QString next = kOrder.at((idx < 0 ? 2 : (idx + 1)) % kOrder.size());
    gridlock::core::ConfigManager::instance().setSearchPopupSize(next);
}

void CommandPaletteDialog::positionOverlayNearTopCenter() {
    applySizePreset();
}

void CommandPaletteDialog::setInvalidRegexState(const QString& errorMessage) {
    const bool hasError = !errorMessage.isEmpty();
    if (m_regexErrorLabel) {
        m_regexErrorLabel->setText(hasError ? tr("Invalid regular expression: %1").arg(errorMessage) : QString());
        m_regexErrorLabel->setToolTip(errorMessage);
        m_regexErrorLabel->setVisible(hasError);
    }
    if (m_inputEdit && m_invalidRegexActive != hasError) {
        m_invalidRegexActive = hasError;
        m_inputEdit->setProperty("gl_invalid_regex", hasError);
        if (QStyle* st = m_inputEdit->style()) {
            st->unpolish(m_inputEdit);
            st->polish(m_inputEdit);
        }
        m_inputEdit->update();
    }
}

bool CommandPaletteDialog::isPreviewVisible() const {
    return m_previewPane && !m_previewPane->isHidden();
}

void CommandPaletteDialog::setPreviewVisible(bool visible) {
    if (m_previewPane) m_previewPane->setVisible(visible);
    if (m_previewToggleBtn && m_previewToggleBtn->isChecked() != visible) {
        m_previewToggleBtn->blockSignals(true);
        m_previewToggleBtn->setChecked(visible);
        m_previewToggleBtn->blockSignals(false);
    }
    if (visible) updatePreviewForRow(selectedIndex());
}

void CommandPaletteDialog::syncScopeTabButtons(Scope visualScope) {
    for (int i = 0; i < m_scopeButtons.size(); ++i) {
        if (QToolButton* b = m_scopeButtons.at(i)) {
            b->blockSignals(true);
            b->setChecked(i == static_cast<int>(visualScope));
            b->blockSignals(false);
        }
    }
}

void CommandPaletteDialog::initAsyncPreviewPipeline() {
    m_previewDebounceTimer = new QTimer(this);
    m_previewDebounceTimer->setSingleShot(true);
    m_previewDebounceTimer->setInterval(40);
    connect(m_previewDebounceTimer, &QTimer::timeout, this, [this]() {
        startAsyncPreviewForRow(m_pendingPreviewRow);
    });
}

void CommandPaletteDialog::applyPreviewResult(const PreviewLoadResult& res) {
    if (!m_previewEdit || !m_previewHeaderLabel) return;
    m_previewHeaderLabel->setText(res.header);
    m_previewEdit->setPlainText(res.text);
    if (res.isSnippet && res.highlightBlock >= 0) {
        const auto pal = gridlock::core::ThemeManager::activePalette();
        QTextEdit::ExtraSelection sel;
        QColor lineBg(pal.accentHex);
        lineBg.setAlpha(pal.isDark ? 65 : 50);
        sel.format.setBackground(lineBg);
        sel.format.setProperty(QTextFormat::FullWidthSelection, true);
        sel.cursor = QTextCursor(m_previewEdit->document()->findBlockByNumber(res.highlightBlock));
        m_previewEdit->setExtraSelections({sel});
        m_previewEdit->setTextCursor(sel.cursor);
        m_previewEdit->centerCursor();
    } else {
        m_previewEdit->setExtraSelections({});
    }
}

void CommandPaletteDialog::startAsyncPreviewForRow(int row) {
    if (row < 0 || row >= m_filteredItems.size()) return;
    const PaletteItem item = m_filteredItems.at(row);
    const uint64_t gen = ++m_previewGeneration;
    const QString filePath = item.filePath;
    const int lineNum = item.lineNumber;
    const QString title = item.title;
    const QString subtitle = item.subtitle;
    const QString badge = item.badge;

    auto* watcher = new QFutureWatcher<PreviewLoadResult>();
    QPointer<CommandPaletteDialog> self(this);
    connect(watcher, &QFutureWatcher<PreviewLoadResult>::finished, watcher, [watcher, self, gen]() {
        const PreviewLoadResult res = watcher->result();
        watcher->deleteLater();
        if (!self || gen != self->m_previewGeneration || !self->isVisible()) return;
        self->applyPreviewResult(res);
    });
    watcher->setFuture(QtConcurrent::run([filePath, lineNum, title, subtitle, badge]() -> PreviewLoadResult {
        bool isBinaryFile = false;
        if (!filePath.isEmpty()) {
            QFile probe(filePath);
            if (probe.open(QIODevice::ReadOnly)) {
                const QByteArray head = probe.read(512);
                isBinaryFile = head.startsWith("\x7f""ELF") || head.contains('\0');
            }
        }
        int startLn = 1;
        int hiBlock = -1;
        const QString snippet =
            (!filePath.isEmpty() && !isBinaryFile)
                ? gridlock::core::utils::SearchEverywhereEngine::loadFilePreviewSnippet(
                      filePath, lineNum, 15, &startLn, &hiBlock)
                : QString();
        if (!snippet.isEmpty()) {
            return PreviewLoadResult{
                QStringLiteral("%1:%2  (lines %3..%4)")
                    .arg(QFileInfo(filePath).fileName())
                    .arg(lineNum)
                    .arg(startLn)
                    .arg(startLn + snippet.count(QLatin1Char('\n'))),
                snippet, hiBlock, true};
        }
        return PreviewLoadResult{
            title,
            QStringLiteral("%1\n\n%2%3")
                .arg(title, subtitle,
                     badge.isEmpty() ? QString() : QStringLiteral("\nShortcut / Status: %1").arg(badge)),
            -1, false};
    }));
}

void CommandPaletteDialog::updatePreviewForRow(int row) {
    if (!m_previewEdit || !m_previewHeaderLabel) return;
    if (m_previewDebounceTimer) m_previewDebounceTimer->stop();
    ++m_previewGeneration;
    m_pendingPreviewRow = row;

    if (row < 0 || row >= m_filteredItems.size()) {
        applyPreviewResult({tr("No Selection"), QString(), -1, false});
        return;
    }
    const PaletteItem& item = m_filteredItems.at(row);
    if (item.filePath.isEmpty()) {
        applyPreviewResult({
            item.title,
            QStringLiteral("%1\n\n%2%3")
                .arg(item.title, item.subtitle,
                     item.badge.isEmpty() ? QString() : QStringLiteral("\nShortcut / Status: %1").arg(item.badge)),
            -1, false});
        return;
    }
    m_previewHeaderLabel->setText(
        QStringLiteral("%1:%2  (loading...)").arg(QFileInfo(item.filePath).fileName()).arg(item.lineNumber));
    if (m_previewDebounceTimer) {
        m_previewDebounceTimer->start();
    } else {
        startAsyncPreviewForRow(row);
    }
}

}  // namespace gridlock::ui
