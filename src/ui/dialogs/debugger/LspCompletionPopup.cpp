/**
 * @file LspCompletionPopup.cpp
 * @brief Floating IntelliSense completion card widget shared by ConditionalBreakpointDialog and SourceCodeView.
 */

#include "ConditionalBreakpointDialog.hpp"

#include <algorithm>

#include <QAbstractItemView>
#include <QApplication>
#include <QColor>
#include <QFont>
#include <QHeaderView>
#include <QKeyEvent>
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

    const bool isDark = !qApp || !qApp->property("gridlock_dark_mode").isValid() ||
                        qApp->property("gridlock_dark_mode").toBool();
    if (isDark) {
        setStyleSheet(QStringLiteral(
            "#lspCompletionPopup { background: #1e222a; border: 1px solid #528bff; border-radius: 6px; outline: none; }\n"
            "#lspCompletionPopup::item { height: 28px; padding: 2px 6px; color: #d7dae0; }\n"
            "#lspCompletionPopup::item:selected { background: #2c436b; color: #ffffff; border-radius: 4px; }\n"
            "#lspCompletionPopup::item:hover { background: #282c34; }\n"));
    } else {
        setStyleSheet(QStringLiteral(
            "#lspCompletionPopup { background: #ffffff; border: 1px solid #0969da; border-radius: 6px; outline: none; }\n"
            "#lspCompletionPopup::item { height: 28px; padding: 2px 6px; color: #1f2328; }\n"
            "#lspCompletionPopup::item:selected { background: #d0e2ff; color: #0969da; border-radius: 4px; }\n"
            "#lspCompletionPopup::item:hover { background: #f6f8fa; }\n"));
    }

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

        treeItem->setText(2, it.detailType);
        treeItem->setForeground(2, QColor(0x8c, 0x92, 0xa4));
        treeItem->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        treeItem->setSizeHint(0, QSize(0, 28));

        addTopLevelItem(treeItem);
    }
    setCurrentItem(topLevelItem(0));
    const int rowCount = std::min(8, topLevelItemCount());
    resize(320, rowCount * 28 + 12);
}

void LspCompletionPopup::positionBelow(const QPoint& globalTopLeft, int preferredWidth) {
    const int rowCount = std::min(8, topLevelItemCount());
    resize(preferredWidth, rowCount * 28 + 12);
    move(globalTopLeft);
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
