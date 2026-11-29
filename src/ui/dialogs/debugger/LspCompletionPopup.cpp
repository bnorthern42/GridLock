/**
 * @file LspCompletionPopup.cpp
 * @brief Floating IntelliSense completion card widget shared by ConditionalBreakpointDialog and SourceCodeView.
 */

#include "ConditionalBreakpointDialog.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QAbstractItemView>
#include <QApplication>
#include <QColor>
#include <QFont>
#include <QGuiApplication>
#include <QHeaderView>
#include <QKeyEvent>
#include <QScreen>
#include <QTreeWidgetItem>

namespace gridlock::ui {

LspCompletionPopup::LspCompletionPopup(QWidget* parent) : QTreeWidget(parent) {
    setObjectName(QStringLiteral("lspCompletionPopup"));
    setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint);
    setColumnCount(3);
    setHeaderHidden(true);
    setRootIsDecorated(false);
    setUniformRowHeights(true);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    if (header()) {
        header()->setStretchLastSection(false);
        header()->setSectionResizeMode(0, QHeaderView::Fixed);
        header()->setSectionResizeMode(1, QHeaderView::Stretch);
        header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    }
    setColumnWidth(0, 32);

    reloadStyle();
    connect(&core::managers::ThemeManager::instance(), &core::managers::ThemeManager::themeModeChanged,
            this, [this](bool) { reloadStyle(); });

    connect(this, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        if (item) {
            emit itemChosen(item->data(1, Qt::UserRole).toString());
            hide();
        }
    });
    connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (item) {
            emit itemChosen(item->data(1, Qt::UserRole).toString());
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
    const QString selFg = pal.isDark ? QStringLiteral("#ffffff") : accent.darker(125).name();
    setStyleSheet(QStringLiteral(
        "#lspCompletionPopup { background: %1; border: 1px solid %2; border-radius: 6px; outline: none; }\n"
        "#lspCompletionPopup::item { height: 28px; padding: 2px 6px; color: %3; }\n"
        "#lspCompletionPopup::item:selected { background: %4; color: %5; border-radius: 4px; }\n"
        "#lspCompletionPopup::item:hover { background: %6; }\n")
        .arg(pal.canvasHex, pal.accentHex, pal.textHex, selBg.name(), selFg, hoverBg.name()));
    const QColor detailFg = pal.isDark ? QColor(0x8c, 0x92, 0xa4) : QColor(0x57, 0x60, 0x6a);
    for (int i = 0; i < topLevelItemCount(); ++i) {
        if (auto* item = topLevelItem(i)) item->setForeground(2, detailFg);
    }
}

void LspCompletionPopup::setItems(const QVector<core::ClangdLspClient::LspCompletionItem>& items) {
    clear();
    if (items.isEmpty()) {
        hide();
        return;
    }
    for (const auto& it : items) {
        auto* treeItem = new QTreeWidgetItem(this);
        QString badge = QStringLiteral("[v]");
        QColor badgeColor(0x61, 0xaf, 0xef);
        if (it.kindLabel == QStringLiteral("Field")) {
            badge = QStringLiteral("[f]");
            badgeColor = QColor(0xe5, 0xc0, 0x7b);
        } else if (it.kindLabel == QStringLiteral("Method")) {
            badge = QStringLiteral("[m]");
            badgeColor = QColor(0xc6, 0x78, 0xdd);
        } else if (it.kindLabel == QStringLiteral("Struct")) {
            badge = QStringLiteral("[s]");
            badgeColor = QColor(0x4e, 0xc9, 0xb0);
        }
        treeItem->setText(0, badge);
        treeItem->setForeground(0, badgeColor);
        treeItem->setTextAlignment(0, Qt::AlignCenter);

        treeItem->setText(1, it.label);
        treeItem->setData(1, Qt::UserRole, it.insertText.isEmpty() ? it.label : it.insertText);
        QFont f = font();
        f.setBold(true);
        treeItem->setFont(1, f);
        treeItem->setTextAlignment(1, Qt::AlignLeft | Qt::AlignVCenter);

        const auto pal = core::managers::ThemeManager::paletteForTheme(
            core::managers::ThemeManager::instance().activeThemeId());
        treeItem->setText(2, it.detailType);
        treeItem->setForeground(2, pal.isDark ? QColor(0x8c, 0x92, 0xa4) : QColor(0x57, 0x60, 0x6a));
        treeItem->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        const int rowH = std::max(28, fontMetrics().height() + 10);
        treeItem->setSizeHint(0, QSize(0, rowH));

        addTopLevelItem(treeItem);
    }
    setCurrentItem(topLevelItem(0));
    const int rowH = std::max(28, fontMetrics().height() + 10);
    const int rowCount = std::max(1, std::min(8, topLevelItemCount()));
    resize(320, rowCount * rowH + 12);
}

QRect LspCompletionPopup::clampGeometryToScreen(const QPoint& globalTopLeft, int preferredWidth,
                                                const QRect& availGeometry, int anchorHeight) const {
    const QRect avail = availGeometry.isValid() ? availGeometry : QRect(0, 0, 1366, 768);
    const int rowH = std::max(28, fontMetrics().height() + 10);
    const int rowCount = std::max(1, std::min(8, topLevelItemCount()));
    const int popupW = std::min(std::max(240, preferredWidth), std::max(200, avail.width() - 16));
    const int popupH = std::min(rowCount * rowH + 12, std::max(120, avail.height() - 16));
    const int maxLeft = std::max(avail.left() + 8, avail.left() + avail.width() - popupW - 8);
    const int x = std::clamp(globalTopLeft.x(), avail.left() + 8, maxLeft);
    int y = globalTopLeft.y();
    if (y + popupH > avail.top() + avail.height() - 8) {
        const int flippedY = globalTopLeft.y() - std::max(0, anchorHeight) - popupH - 4;
        if (flippedY >= avail.top() + 8) {
            y = flippedY;
        } else {
            y = std::max(avail.top() + 8, avail.top() + avail.height() - popupH - 8);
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
    const QRect clamped = clampGeometryToScreen(globalTopLeft, preferredWidth, avail, anchorHeight);
    resize(clamped.size());
    move(clamped.topLeft());
}

bool LspCompletionPopup::selectCurrent() {
    auto* cur = currentItem();
    if (cur) {
        emit itemChosen(cur->data(1, Qt::UserRole).toString());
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
