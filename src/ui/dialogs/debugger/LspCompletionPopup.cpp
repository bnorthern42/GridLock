/**
 * @file LspCompletionPopup.cpp
 * @brief Floating LSP completion card widget shared by ConditionalBreakpointDialog and SourceCodeView.
 */

#include "ConditionalBreakpointDialog.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include <QtAwesome.h>

#include <algorithm>

#include <QAbstractItemView>
#include <QApplication>
#include <QColor>
#include <QFont>
#include <QGuiApplication>
#include <QHeaderView>
#include <QKeyEvent>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QTreeWidgetItem>

namespace gridlock::ui {

LspCompletionPopup::LspCompletionPopup(QWidget* parent) : QTreeWidget(parent) {
    setObjectName(QStringLiteral("lspCompletionPopup"));
    setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint);
    setColumnCount(3);
    setHeaderHidden(true);
    setRootIsDecorated(false);
    setUniformRowHeights(true);
    setTextElideMode(Qt::ElideRight);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    if (header()) {
        header()->setStretchLastSection(false);
        header()->setMinimumSectionSize(0);
        header()->setSectionResizeMode(0, QHeaderView::Fixed);
        header()->setSectionResizeMode(1, QHeaderView::Stretch);
        header()->setSectionResizeMode(2, QHeaderView::Fixed);
    }
    setColumnWidth(0, 38);
    setColumnWidth(2, 0);

    reloadStyle();
    connect(&core::managers::ThemeManager::instance(), &core::managers::ThemeManager::themeModeChanged,
            this, [this](bool) { reloadStyle(); });

    connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (item) {
            const QString ins = item->data(1, Qt::UserRole).toString();
            bool ok = false;
            const int idx = item->data(1, Qt::UserRole + 1).toInt(&ok);
            emit itemChosen(ins);
            if (ok && idx >= 0 && idx < m_items.size()) {
                emit completionAccepted(m_items.at(idx));
            }
            hide();
        }
    });
}

void LspCompletionPopup::reloadStyle() {
    const auto pal = core::managers::ThemeManager::paletteForTheme(
        core::managers::ThemeManager::instance().activeThemeId());
    const QColor accent(pal.accentHex);
    const QColor hoverBg(pal.headerHex);
    const QColor selBg = pal.isDark ? accent.darker(170) : accent.lighter(175);
    const QString selFg = pal.isDark ? pal.contrastLightTextHex : accent.darker(125).name();
    setStyleSheet(QStringLiteral(
        "#lspCompletionPopup { background: %1; border: 1px solid %2; border-radius: 6px; padding: 3px 0px; outline: none; }\n"
        "#lspCompletionPopup::item { padding: 2px 4px; color: %3; border: none; }\n"
        "#lspCompletionPopup::item:selected { background: %4; color: %5; }\n"
        "#lspCompletionPopup::item:hover:!selected { background: %6; }\n")
        .arg(pal.canvasHex, pal.accentHex, pal.textHex, selBg.name(), selFg, hoverBg.name()));
    const QColor detailFg = pal.isDark ? QColor(0x8c, 0x92, 0xa4) : QColor(0x57, 0x60, 0x6a);
    for (int i = 0; i < topLevelItemCount(); ++i) {
        if (auto* item = topLevelItem(i)) item->setForeground(2, detailFg);
    }
    updateColumnWidths();
}

void LspCompletionPopup::setItems(const QVector<core::ClangdLspClient::LspCompletionItem>& items) {
    clear();
    m_items = items;
    m_maxDetailWidth = 0;
    if (items.isEmpty()) {
        hide();
        return;
    }
    const auto pal = core::managers::ThemeManager::paletteForTheme(
        core::managers::ThemeManager::instance().activeThemeId());
    QFont labelFont = font();
    labelFont.setBold(true);
    const QFontMetrics labelFm(labelFont);
    const QFontMetrics detailFm(font());
    const int rowH = (std::max)(26, fontMetrics().height() + 8);
    int maxLabelW = 0;

    for (const auto& it : items) {
        auto* treeItem = new QTreeWidgetItem(this);
        QString badge = QStringLiteral("[v]");
        QColor badgeColor(pal.isDark ? QColor(0x61, 0xaf, 0xef) : QColor(0x02, 0x84, 0xc7));
        if (it.kindLabel == QStringLiteral("Field")) {
            badge = QStringLiteral("[f]");
            badgeColor = pal.isDark ? QColor(0xe5, 0xc0, 0x7b) : QColor(0xb4, 0x53, 0x09);
        } else if (it.kindLabel == QStringLiteral("Method") || it.kindLabel == QStringLiteral("Function")) {
            badge = QStringLiteral("[m]");
            badgeColor = pal.isDark ? QColor(0xc6, 0x78, 0xdd) : QColor(0x7c, 0x3a, 0xed);
        } else if (it.kindLabel == QStringLiteral("Struct") || it.kindLabel == QStringLiteral("Class")) {
            badge = QStringLiteral("[s]");
            badgeColor = pal.isDark ? QColor(0x4e, 0xc9, 0xb0) : QColor(0x05, 0x96, 0x69);
        } else if (it.kindLabel == QStringLiteral("Keyword")) {
            badge = QStringLiteral("[k]");
            badgeColor = pal.isDark ? QColor(0xe0, 0x6c, 0x75) : QColor(0xbe, 0x12, 0x3c);
        } else if (it.kindLabel == QStringLiteral("Macro") || it.kindLabel == QStringLiteral("Constant")) {
            badge = QStringLiteral("[#]");
            badgeColor = pal.isDark ? QColor(0xd1, 0x9a, 0x66) : QColor(0xc2, 0x41, 0x0c);
        } else if (it.isSnippet || it.kindLabel == QStringLiteral("Snippet")) {
            badge = QString();
            badgeColor = pal.isDark ? QColor(0x98, 0xc3, 0x79) : QColor(0x15, 0x80, 0x3d);
            treeItem->setIcon(0, core::managers::ThemeManager::faIcon(fa::fa_puzzle_piece, badgeColor));
        }
        treeItem->setText(0, badge);
        treeItem->setForeground(0, badgeColor);
        treeItem->setTextAlignment(0, Qt::AlignCenter);

        treeItem->setText(1, it.label);
        treeItem->setData(1, Qt::UserRole, it.insertText.isEmpty() ? it.label : it.insertText);
        treeItem->setData(1, Qt::UserRole + 1, static_cast<int>(topLevelItemCount() - 1));
        treeItem->setFont(1, labelFont);
        treeItem->setTextAlignment(1, Qt::AlignLeft | Qt::AlignVCenter);
        maxLabelW = (std::max)(maxLabelW, labelFm.horizontalAdvance(it.label));

        treeItem->setText(2, it.detailType);
        treeItem->setForeground(2, pal.isDark ? QColor(0x8c, 0x92, 0xa4) : QColor(0x57, 0x60, 0x6a));
        treeItem->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        if (!it.detailType.isEmpty()) {
            m_maxDetailWidth = (std::max)(m_maxDetailWidth, detailFm.horizontalAdvance(it.detailType));
        }
        treeItem->setSizeHint(0, QSize(0, rowH));
        addTopLevelItem(treeItem);
    }

    setCurrentItem(topLevelItem(0));
    const int badgeW = (std::max)(46, fontMetrics().horizontalAdvance(QStringLiteral("[m]")) + 26);
    const int cappedDetailW = (m_maxDetailWidth > 0) ? (std::min)(m_maxDetailWidth + 24, 210) : 0;
    m_preferredWidth = std::clamp(badgeW + maxLabelW + cappedDetailW + 64, 420, 620);
    const int rowCount = (std::max)(1, (std::min)(8, topLevelItemCount()));
    resize(m_preferredWidth, rowCount * rowH + 14);
    updateColumnWidths();
}

void LspCompletionPopup::updateColumnWidths() {
    if (!header()) return;
    const int availW = (std::max)(
        220, (viewport() && viewport()->width() > 0) ? viewport()->width() : (std::max)(220, width() - 4));
    const int badgeW = (std::max)(46, fontMetrics().horizontalAdvance(QStringLiteral("[m]")) + 26);
    const int maxDetailAllowed = (std::max)(72, (availW * 35) / 100);
    const int detailW = (m_maxDetailWidth > 0)
                            ? (std::min)(m_maxDetailWidth + 24, maxDetailAllowed)
                            : 0;
    setColumnWidth(0, badgeW);
    setColumnWidth(2, detailW);
}

void LspCompletionPopup::resizeEvent(QResizeEvent* event) {
    QTreeWidget::resizeEvent(event);
    updateColumnWidths();
}

void LspCompletionPopup::showEvent(QShowEvent* event) {
    QTreeWidget::showEvent(event);
    updateColumnWidths();
}

QRect LspCompletionPopup::clampGeometryToScreen(const QPoint& globalTopLeft, int preferredWidth,
                                                const QRect& availGeometry, int anchorHeight) const {
    const QRect avail = availGeometry.isValid() ? availGeometry : QRect(0, 0, 1366, 768);
    const int rowH = (std::max)(26, fontMetrics().height() + 8);
    const int rowCount = (std::max)(1, (std::min)(8, topLevelItemCount()));
    const int requestedW = (preferredWidth > 0) ? preferredWidth : m_preferredWidth;
    const int popupW = (std::min)((std::max)(240, requestedW), (std::max)(200, avail.width() - 16));
    const int popupH = (std::min)(rowCount * rowH + 14, (std::max)(120, avail.height() - 16));
    const int maxLeft = (std::max)(avail.left() + 8, avail.left() + avail.width() - popupW - 8);
    const int x = std::clamp(globalTopLeft.x(), avail.left() + 8, maxLeft);
    int y = globalTopLeft.y();
    if (y + popupH > avail.top() + avail.height() - 8) {
        const int flippedY = globalTopLeft.y() - (std::max)(0, anchorHeight) - popupH - 4;
        if (flippedY >= avail.top() + 8) {
            y = flippedY;
        } else {
            y = (std::max)(avail.top() + 8, avail.top() + avail.height() - popupH - 8);
        }
    } else if (y < avail.top() + 8) {
        y = avail.top() + 8;
    }
    return QRect(x, y, popupW, popupH);
}

void LspCompletionPopup::positionBelow(const QPoint& globalTopLeft, int preferredWidth, int anchorHeight) {
    const QScreen* scr = QGuiApplication::screenAt(globalTopLeft);
    if (!scr) scr = screen() ? screen() : QGuiApplication::primaryScreen();
    const QRect avail = (scr && scr->availableGeometry().isValid()) ? scr->availableGeometry() : QRect(0, 0, 1366, 768);
    const int targetW = (preferredWidth > 0) ? (std::max)(preferredWidth, m_preferredWidth) : m_preferredWidth;
    const QRect clamped = clampGeometryToScreen(globalTopLeft, targetW, avail, anchorHeight);
    resize(clamped.size());
    move(clamped.topLeft());
    updateColumnWidths();
}

bool LspCompletionPopup::selectCurrent() {
    auto* cur = currentItem();
    if (cur) {
        const QString ins = cur->data(1, Qt::UserRole).toString();
        bool ok = false;
        const int idx = cur->data(1, Qt::UserRole + 1).toInt(&ok);
        emit itemChosen(ins);
        if (ok && idx >= 0 && idx < m_items.size()) {
            emit completionAccepted(m_items.at(idx));
        }
        hide();
        return true;
    }
    return false;
}

void LspCompletionPopup::selectNext() {
    const int curIdx = indexOfTopLevelItem(currentItem());
    if (curIdx < topLevelItemCount() - 1) {
        setCurrentItem(topLevelItem(curIdx + 1));
    }
}

void LspCompletionPopup::selectPrevious() {
    const int curIdx = indexOfTopLevelItem(currentItem());
    if (curIdx > 0) {
        setCurrentItem(topLevelItem(curIdx - 1));
    }
}

void LspCompletionPopup::keyPressEvent(QKeyEvent* event) {
    if (!event) return;
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Tab) {
        selectCurrent();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        hide();
        event->accept();
        return;
    }
    QTreeWidget::keyPressEvent(event);
}

}  // namespace gridlock::ui
