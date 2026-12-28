/**
 * @file PreferencesDialogChrome.cpp
 * @brief Theme-driven QSS/QPalette surface styling, sidebar icon rendering, and window events for PreferencesDialog.
 */

#include "PreferencesDialog.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>
#include <functional>

#include <QAbstractButton>
#include <QFont>
#include <QFontMetrics>
#include <QHeaderView>
#include <QIcon>
#include <QListWidgetItem>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QWindow>

namespace gridlock::ui {

void PreferencesDialog::applyDialogThemeChrome() {
    auto& tm = gridlock::core::managers::ThemeManager::instance();
    const auto pal = gridlock::core::managers::ThemeManager::paletteForTheme(tm.activeThemeId());
    const QString canvas = pal.canvasHex;
    const QString header = pal.headerHex;
    const QString border = pal.borderHex;
    const QString accent = pal.accentHex;
    const QString text = pal.textHex;

    const QColor accentCol(accent);
    const QString selFg = pal.accentTextHex;
    const QString hoverBg = pal.isDark ? pal.hoverHex : canvas;
    const QString hoverFg = pal.isDark ? pal.contrastLightTextHex : text;
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFontMetrics uiFm(uiF);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString notePt = QString::number((std::max)(8.5, uiF.pointSizeF() - 0.5), 'g', 4);
    const QString ctrlMinH = QString::number((std::max)(24, uiFm.height() + 8));
    const QString footerBtnMinH = QString::number((std::max)(20, uiFm.height() + 4));

    const QString selRowBg = QStringLiteral("rgba(%1, %2, %3, 0.22)")
                                 .arg(accentCol.red())
                                 .arg(accentCol.green())
                                 .arg(accentCol.blue());
    const QString dlgCss = QStringLiteral(
        "QDialog#PreferencesDialog, QWidget#PreferencesDialog, "
        "QDialog#PreferencesDialog QStackedWidget, QDialog#PreferencesDialog QStackedWidget > QWidget, "
        "QDialog#PreferencesDialog QScrollArea { background-color: %1; color: %5; font-family: %9; font-size: %10pt; }"
        "QScrollArea#preferencesPageScrollArea { padding: 4px 0px 8px 0px; }"
        "QDialog#PreferencesDialog QStackedWidget QLabel, QDialog#PreferencesDialog QStackedWidget QCheckBox { color: %5; font-family: %9; font-size: %10pt; }"
        "QDialog#PreferencesDialog QLabel[role=\"formNote\"] { color: %12; font-family: %9; font-size: %11pt; margin-top: 4px; }"
        "QDialog#PreferencesDialog QLabel[role=\"warning\"] { color: %13; font-family: %9; font-size: %10pt; font-weight: 600; padding: 2px 4px; }"
        "QDialog#PreferencesDialog QLabel[role=\"error\"] { color: %14; font-family: %9; font-size: %10pt; font-weight: 700; }"
        "QFrame#pluginRestartBanner { background-color: %15; border: 1px solid %13; border-radius: 5px; }"
        "QDialog#PreferencesDialog QStackedWidget QGroupBox { background-color: %2; border: 1px solid %3; border-radius: 4px; "
        "margin-top: 8px; padding-top: 10px; color: %5; font-family: %9; font-size: %10pt; font-weight: 600; }"
        "QDialog#PreferencesDialog QStackedWidget QLineEdit, QDialog#PreferencesDialog QStackedWidget QComboBox, "
        "QDialog#PreferencesDialog QStackedWidget QSpinBox, QDialog#PreferencesDialog QStackedWidget QDoubleSpinBox { background-color: %1; color: %5; "
        "border: 1px solid %3; border-radius: 3px; padding: 0px 6px 2px 6px; min-height: %16px; font-family: %9; font-size: %10pt; }"
        "QDialog#PreferencesDialog QStackedWidget QComboBox { padding: 0px 22px 2px 8px; }"
        "QDialog#PreferencesDialog QStackedWidget QSpinBox, QDialog#PreferencesDialog QStackedWidget QDoubleSpinBox { padding: 0px 24px 2px 8px; }"
        "QDialog#PreferencesDialog QStackedWidget QLineEdit:focus, QDialog#PreferencesDialog QStackedWidget QComboBox:focus, "
        "QDialog#PreferencesDialog QStackedWidget QSpinBox:focus, QDialog#PreferencesDialog QStackedWidget QDoubleSpinBox:focus { border: 1.5px solid %4; }"
        "QDialog#PreferencesDialog QStackedWidget QSpinBox QLineEdit, QDialog#PreferencesDialog QStackedWidget QDoubleSpinBox QLineEdit { background: transparent; border: none; border-radius: 0px; padding: 0px 0px 0px 6px; margin: 0px; min-height: 0px; }"
        "QDialog#PreferencesDialog QStackedWidget QComboBox QLineEdit { background: transparent; border: none; border-radius: 0px; padding: 0px; margin: 0px; min-height: 0px; }"
        "QDialog#PreferencesDialog QStackedWidget QSpinBox QLineEdit:focus, QDialog#PreferencesDialog QStackedWidget QDoubleSpinBox QLineEdit:focus, "
        "QDialog#PreferencesDialog QStackedWidget QComboBox QLineEdit:focus { background: transparent; border: none; }"
        "QDialog#PreferencesDialog QStackedWidget QSpinBox::up-button, QDialog#PreferencesDialog QStackedWidget QDoubleSpinBox::up-button, "
        "QDialog#PreferencesDialog QStackedWidget QSpinBox::down-button, QDialog#PreferencesDialog QStackedWidget QDoubleSpinBox::down-button { subcontrol-origin: border; width: 20px; border-left: 1px solid %3; background: transparent; }"
        "QDialog#PreferencesDialog QStackedWidget QSpinBox::up-button:hover, QDialog#PreferencesDialog QStackedWidget QDoubleSpinBox::up-button:hover, "
        "QDialog#PreferencesDialog QStackedWidget QSpinBox::down-button:hover, QDialog#PreferencesDialog QStackedWidget QDoubleSpinBox::down-button:hover { background-color: %6; }"
        "QDialog#PreferencesDialog QStackedWidget QTableWidget { background-color: %1; alternate-background-color: %2; color: %5; selection-background-color: %8; selection-color: %5; gridline-color: %3; border: 1px solid %3; border-radius: 4px; }"
        "QDialog#PreferencesDialog QStackedWidget QTableWidget::item { color: %5; padding: 2px 8px; border-top: 1px solid transparent; border-bottom: 1px solid transparent; }"
        "QDialog#PreferencesDialog QStackedWidget QTableWidget::item:selected { background-color: %8; color: %5; border-top: 1px solid %4; border-bottom: 1px solid %4; }"
        "QDialog#PreferencesDialog QStackedWidget QHeaderView:vertical { min-height: 0px; max-height: 16777215px; }"
        "QDialog#PreferencesDialog QStackedWidget QHeaderView::section { background-color: %2; color: %5; border: none; border-bottom: 1px solid %3; border-right: 1px solid %3; padding: 4px 8px; font-weight: 600; }"
        "QDialog#PreferencesDialog QStackedWidget QPushButton { background-color: %2; color: %5; border: 1px solid %3; "
        "border-radius: 3px; padding: 2px 10px; min-height: %16px; font-family: %9; font-size: %10pt; }"
        "QDialog#PreferencesDialog QStackedWidget QPushButton:hover { background-color: %6; color: %7; border-color: %4; }"
        "QDialog#PreferencesDialog QStackedWidget QPushButton:focus { border: 1.5px solid %4; }"
        "QDialog#PreferencesDialog QStackedWidget QPushButton:disabled { background-color: %18; color: %17; border-color: %3; }"
        "QDialog#PreferencesDialog QLabel#separator { background-color: %3; }")
                               .arg(canvas, header, border, accent, text, hoverBg, hoverFg, selRowBg,
                                    uiStack, uiPt, notePt, pal.mutedTextHex, pal.warningHex,
                                    pal.errorHex, pal.warningBgHex, ctrlMinH, pal.disabledTextHex,
                                    pal.disabledBgHex);
    if (styleSheet() != dlgCss) {
        setStyleSheet(dlgCss);
        ensurePolished();
    }

    const QColor canvasCol(canvas);
    const QColor headerCol(header);
    const QColor borderCol(border);
    const QColor textCol(text);
    const QColor selFgCol(selFg);
    QColor placeholderCol(textCol);
    placeholderCol.setAlpha(185);

    QPalette dlgPal = palette();
    for (QPalette::ColorGroup cg : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        dlgPal.setColor(cg, QPalette::Window, canvasCol);
        dlgPal.setColor(cg, QPalette::Base, canvasCol);
        dlgPal.setColor(cg, QPalette::AlternateBase, headerCol);
        dlgPal.setColor(cg, QPalette::WindowText, textCol);
        dlgPal.setColor(cg, QPalette::Text, textCol);
        dlgPal.setColor(cg, QPalette::PlaceholderText, placeholderCol);
        dlgPal.setColor(cg, QPalette::Button, headerCol);
        dlgPal.setColor(cg, QPalette::ButtonText, textCol);
        dlgPal.setColor(cg, QPalette::Mid, borderCol);
        dlgPal.setColor(cg, QPalette::Highlight, accentCol);
        dlgPal.setColor(cg, QPalette::HighlightedText, selFgCol);
    }
    setPalette(dlgPal);
    setAttribute(Qt::WA_StyledBackground, true);
    setAutoFillBackground(true);

    if (m_stack) {
        m_stack->setAttribute(Qt::WA_StyledBackground, true);
        m_stack->setPalette(dlgPal);
        m_stack->setAutoFillBackground(true);
        auto syncPagePalette = [dlgPal](QWidget* page) {
            if (!page) return;
            page->setAttribute(Qt::WA_StyledBackground, true);
            page->setPalette(dlgPal);
            page->setAutoFillBackground(true);
            if (auto* sa = qobject_cast<QScrollArea*>(page)) {
                if (sa->viewport()) {
                    sa->viewport()->setPalette(dlgPal);
                    sa->viewport()->setAutoFillBackground(true);
                }
                if (sa->widget()) {
                    sa->widget()->setAttribute(Qt::WA_StyledBackground, true);
                    sa->widget()->setPalette(dlgPal);
                    sa->widget()->setAutoFillBackground(true);
                }
            }
            for (QTableWidget* tbl : page->findChildren<QTableWidget*>()) {
                tbl->setPalette(dlgPal);
                if (QHeaderView* vh = tbl->verticalHeader()) {
                    vh->setStyleSheet(QStringLiteral("QHeaderView { min-height: 0px; max-height: 16777215px; }"));
                    vh->setMaximumHeight(QWIDGETSIZE_MAX);
                }
                if (tbl->viewport()) {
                    tbl->viewport()->setPalette(dlgPal);
                    tbl->viewport()->update();
                }
            }
        };
        QWidget* activePage = m_stack->currentWidget();
        for (int i = 0; i < m_stack->count(); ++i) {
            QWidget* page = m_stack->widget(i);
            if (!page) continue;
            const QPointer<QWidget> guardedPage(page);
            auto pageSyncFn = [guardedPage, syncPagePalette]() {
                if (guardedPage) syncPagePalette(guardedPage.data());
            };
            if (page == activePage && page->isVisible()) {
                pageSyncFn();
                gridlock::core::managers::ThemeManager::markThemeSynced(page);
                gridlock::core::managers::ThemeManager::installLazyThemeSync(page, pageSyncFn);
            } else {
                gridlock::core::managers::ThemeManager::syncOrDeferTheme(page, pageSyncFn);
            }
        }
    }

    if (m_sidebar && m_sidebar->isVisible()) {
        m_sidebar->setStyleSheet(QStringLiteral(
            "QListWidget, QListView, QListWidget#preferencesCategoryList { "
            "background-color: %1; color: %4; selection-background-color: %3; selection-color: %7; "
            "padding: 0px; margin: 0px; border: 1px solid transparent; border-right: 1px solid %2; border-radius: 0px; "
            "font-size: %8pt; }"
            "QListWidget#preferencesCategoryList:focus { border: 1.5px solid %3; }"
            "QListWidget::item, QListView::item { "
            "padding: 8px 12px; min-height: %9px; background-color: %1; color: %4; "
            "selection-background-color: %3; selection-color: %7; }"
            "QListWidget::item:hover, QListView::item:hover { background-color: %5; color: %6; }"
            "QListWidget::item:selected, QListWidget::item:selected:focus, "
            "QListWidget::item:selected:active, QListWidget::item:selected:!active, "
            "QListWidget::item:selected:hover, QListView::item:selected, "
            "QListView::item:selected:focus, QListView::item:selected:active, "
            "QListView::item:selected:!active, QListView::item:selected:hover { "
            "background-color: %3; selection-background-color: %3; "
            "color: %7; selection-color: %7; font-weight: 600; }")
                                     .arg(header, border, accent, text, hoverBg, hoverFg, selFg,
                                          uiPt, footerBtnMinH));
        m_sidebar->ensurePolished();

        QPalette sidePal = m_sidebar->palette();
        for (QPalette::ColorGroup cg : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
            sidePal.setColor(cg, QPalette::Window, headerCol);
            sidePal.setColor(cg, QPalette::Base, headerCol);
            sidePal.setColor(cg, QPalette::AlternateBase, headerCol);
            sidePal.setColor(cg, QPalette::WindowText, textCol);
            sidePal.setColor(cg, QPalette::Text, textCol);
            sidePal.setColor(cg, QPalette::Highlight, accentCol);
            sidePal.setColor(cg, QPalette::HighlightedText, selFgCol);
        }
        m_sidebar->setPalette(sidePal);
        m_sidebar->setAttribute(Qt::WA_StyledBackground, true);
        m_sidebar->setAutoFillBackground(true);
        if (m_sidebar->viewport()) {
            m_sidebar->viewport()->setPalette(sidePal);
            m_sidebar->viewport()->setAutoFillBackground(true);
        }
        refreshSidebarIcons();
    }

    if (m_buttonBox) {
        m_buttonBox->setStyleSheet(QStringLiteral(
            "QDialogButtonBox#preferencesFooter { border-top: 1px solid %1; background-color: %2; padding: 10px 12px; }")
                                       .arg(border, header));
        const QString okCss = QStringLiteral(
            "QPushButton, QPushButton#prefsOkBtn { background-color: %1; color: %3; border: 1px solid %1; "
            "font-size: %4pt; font-weight: 600; text-transform: none; padding: 6px 18px; margin: 0px; border-radius: 4px; "
            "min-height: %5px; }"
            "QPushButton:hover, QPushButton#prefsOkBtn:hover, QPushButton:focus, QPushButton#prefsOkBtn:focus { "
            "background-color: %1; color: %3; border: 1.5px solid %2; }")
                                  .arg(accent, text, selFg, uiPt, footerBtnMinH);
        const QString secCss = QStringLiteral(
            "QPushButton, QPushButton#prefsSecBtn { background-color: %1; color: %2; border: 1px solid %3; "
            "font-size: %7pt; text-transform: none; padding: 6px 16px; margin: 0px; border-radius: 4px; "
            "min-height: %8px; }"
            "QPushButton:hover, QPushButton#prefsSecBtn:hover, QPushButton:focus, QPushButton#prefsSecBtn:focus { "
            "background-color: %4; color: %5; border: 1.5px solid %6; }")
                                   .arg(header, text, border, hoverBg, hoverFg, accent, uiPt, footerBtnMinH);
        if (auto* okBtn = m_buttonBox->button(QDialogButtonBox::Ok)) {
            okBtn->setObjectName(QStringLiteral("prefsOkBtn"));
            okBtn->setStyleSheet(okCss);
            okBtn->ensurePolished();
        }
        for (auto role : {QDialogButtonBox::Cancel, QDialogButtonBox::Apply}) {
            if (auto* secBtn = m_buttonBox->button(role)) {
                secBtn->setObjectName(QStringLiteral("prefsSecBtn"));
                secBtn->setStyleSheet(secCss);
                secBtn->ensurePolished();
            }
        }
        if (auto* openCfgBtn = m_buttonBox->findChild<QPushButton*>(QStringLiteral("prefsOpenConfigBtn"))) {
            openCfgBtn->setStyleSheet(secCss);
            openCfgBtn->ensurePolished();
        }
        for (QAbstractButton* btn : m_buttonBox->buttons()) {
            if (btn) { btn->setIcon(QIcon()); btn->setIconSize(QSize(0, 0)); }
        }
    }
}

void PreferencesDialog::refreshSidebarIcons() {
    if (!m_sidebar || !m_sidebar->isVisible() || !m_categoryTree) return;
    std::function<QIcon(QTreeWidgetItem*, int)> findTreeIcon = [&](QTreeWidgetItem* node, int targetPage) -> QIcon {
        if (!node) return QIcon();
        if (node->data(0, Qt::UserRole).toInt() == targetPage) return node->icon(0);
        for (int c = 0; c < node->childCount(); ++c) {
            if (const QIcon ic = findTreeIcon(node->child(c), targetPage); !ic.isNull()) return ic;
        }
        return QIcon();
    };
    for (int i = 0; i < m_sidebar->count(); ++i) {
        QListWidgetItem* item = m_sidebar->item(i);
        if (!item) continue;
        const int pageIdx = item->data(Qt::UserRole + 1).toInt();
        for (int t = 0; t < m_categoryTree->topLevelItemCount(); ++t) {
            const QIcon ic = findTreeIcon(m_categoryTree->topLevelItem(t), pageIdx);
            if (!ic.isNull()) {
                item->setIcon(ic);
                break;
            }
        }
    }
}

void PreferencesDialog::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && window()->windowHandle()) window()->windowHandle()->startSystemMove();
    else QDialog::mousePressEvent(event);
}

void PreferencesDialog::mouseMoveEvent(QMouseEvent* event) { QDialog::mouseMoveEvent(event); }

void PreferencesDialog::paintEvent(QPaintEvent* event) {
    QPainter painter(this);
    auto& tm = gridlock::core::managers::ThemeManager::instance();
    const auto pal = gridlock::core::managers::ThemeManager::paletteForTheme(tm.activeThemeId());
    painter.fillRect(rect(), QColor(pal.canvasHex));
    QDialog::paintEvent(event);
}

int PreferencesDialog::computeSnugSidebarWidth(const QFont& sideFont) const {
    QFont boldFont = sideFont;
    boldFont.setWeight(QFont::DemiBold);
    const QFontMetrics boldFm(boldFont);
    const int indent = m_categoryTree ? m_categoryTree->indentation() : 14;
    const int iconW = m_categoryTree ? m_categoryTree->iconSize().width() : 16;
    constexpr int kIconGapAndPaddingPx = 30;  // 6px icon-text gap + 16px item L/R padding + 8px breathing room
    int maxRowW = indent + iconW + boldFm.horizontalAdvance(tr("HPC Integration")) + kIconGapAndPaddingPx;
    if (m_categoryTree) {
        std::function<void(QTreeWidgetItem*, int)> measure = [&](QTreeWidgetItem* item, int depth) {
            if (!item) return;
            const int rowW = (depth + 1) * indent + iconW + boldFm.horizontalAdvance(item->text(0)) + kIconGapAndPaddingPx;
            maxRowW = (std::max)(maxRowW, rowW);
            for (int c = 0; c < item->childCount(); ++c) measure(item->child(c), depth + 1);
        };
        for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
            measure(m_categoryTree->topLevelItem(i), 0);
        }
    }
    return std::clamp(maxRowW, 136, 260);
}

void PreferencesDialog::applySidebarWidth(int snugW) {
    if (!m_categoryTree) return;
    m_categoryTree->setMinimumWidth(snugW);
    m_categoryTree->setMaximumWidth(snugW + 72);
    if (m_splitter) {
        const int totalW = (std::max)(width(), snugW + 720);
        m_splitter->setSizes({snugW, (std::max)(720, totalW - snugW)});
    }
}

void PreferencesDialog::syncCategoryTreeChrome() {
    const auto pal = gridlock::core::managers::ThemeManager::activePalette();
    const QColor accentCol(pal.accentHex);
    const QString selFg = pal.accentTextHex;
    const QString hoverBg = pal.isDark ? pal.hoverHex : pal.canvasHex;
    const QString hoverFg = pal.isDark ? pal.contrastLightTextHex : pal.textHex;

    if (m_toolbarPage) m_toolbarPage->syncThemeChrome(pal);
    if (m_docksPanelsPage) m_docksPanelsPage->reloadTheme();
    if (m_editingPage) m_editingPage->refreshEdgeColumnLineSwatch();
    if (m_refactorPage) m_refactorPage->reloadStyle();
    if (m_gitPage) m_gitPage->reloadStyle();
    if (m_whichKeyPage) m_whichKeyPage->reloadStyle();
    if (!m_categoryTree) return;

    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    m_categoryTree->setFont(uiF);
    const QFontMetrics sideFm(uiF);
    const int itemMinH = (std::max)(22, sideFm.height() + 8);
    const int topRowH = (std::max)(30, sideFm.height() + 14);
    const int childRowH = (std::max)(26, sideFm.height() + 10);
    for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
        if (auto* it = m_categoryTree->topLevelItem(i)) {
            it->setSizeHint(0, QSize(0, topRowH));
            for (int c = 0; c < it->childCount(); ++c) {
                if (auto* ch = it->child(c)) ch->setSizeHint(0, QSize(0, childRowH));
            }
        }
    }
    applySidebarWidth(computeSnugSidebarWidth(uiF));

    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString treeCss = QStringLiteral(
        "QTreeWidget, QTreeView, QTreeWidget#preferencesCategoryTree { background-color: %1; color: %4; selection-background-color: %3; selection-color: %7; "
        "padding: 0px; margin: 0px; border: 1px solid transparent; border-right: 1px solid %2; border-radius: 0px; font-size: %8pt; }"
        "QTreeWidget#preferencesCategoryTree:focus { border: 1.5px solid %3; }"
        "QTreeWidget::item, QTreeView::item { padding: 5px 8px; min-height: %9px; background-color: %1; color: %4; }"
        "QTreeWidget::item:hover, QTreeView::item:hover { background-color: %5; color: %6; }"
        "QTreeWidget::item:selected, QTreeWidget::item:selected:active, QTreeWidget::item:selected:!active, "
        "QTreeView::item:selected, QTreeView::item:selected:active, QTreeView::item:selected:!active { "
        "background-color: %3; selection-background-color: %3; color: %7; selection-color: %7; font-weight: 600; }")
        .arg(pal.headerHex, pal.borderHex, pal.accentHex, pal.textHex, hoverBg, hoverFg, selFg,
             uiPt, QString::number(itemMinH));
    if (m_categoryTree->styleSheet() != treeCss) {
        m_categoryTree->setStyleSheet(treeCss);
        m_categoryTree->ensurePolished();
    }

    QPalette sidePal = m_categoryTree->palette();
    for (auto cg : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        sidePal.setColor(cg, QPalette::Window, QColor(pal.headerHex)); sidePal.setColor(cg, QPalette::Base, QColor(pal.headerHex));
        sidePal.setColor(cg, QPalette::WindowText, QColor(pal.textHex)); sidePal.setColor(cg, QPalette::Text, QColor(pal.textHex));
        sidePal.setColor(cg, QPalette::Highlight, accentCol); sidePal.setColor(cg, QPalette::HighlightedText, QColor(selFg));
    }
    m_categoryTree->setPalette(sidePal);
    if (m_categoryTree->viewport()) { m_categoryTree->viewport()->setPalette(sidePal); m_categoryTree->viewport()->setAutoFillBackground(true); }

    QTreeWidgetItem* activeItem = m_categoryTree->currentItem();
    auto paintIcon = [&](auto& self, QTreeWidgetItem* item) -> void {
        if (!item) return;
        updateCategoryItemIcon(item, item == activeItem);
        for (int c = 0; c < item->childCount(); ++c) self(self, item->child(c));
    };
    for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) paintIcon(paintIcon, m_categoryTree->topLevelItem(i));
    refreshSidebarIcons();
}

void PreferencesDialog::updateCategoryItemIcon(QTreeWidgetItem* item, bool selected) {
    if (!item) return;
    const auto pal = gridlock::core::managers::ThemeManager::activePalette();
    const QColor fg(selected ? pal.accentTextHex : pal.textHex);
    const int pageIdx = item->data(0, Qt::UserRole).toInt();
    QStringView role = u"pref_plugins";
    switch (pageIdx) {
        case 0:  role = u"pref_appearance"; break;
        case 1:  role = u"pref_editor"; break;
        case 2:  role = u"pref_behavior"; break;
        case 3:  role = u"pref_keybindings"; break;
        case 4:  role = u"pref_debugger"; break;
        case 5:  role = u"pref_hpc"; break;
        case 6:  role = u"pref_hpc_integration"; break;
        case 7:  role = u"pref_terminal"; break;
        case 8:  role = u"pref_docsets"; break;
        case 9:  role = u"pref_toolbar"; break;
        case 10: role = u"pref_plugins"; break;
        case 11: role = u"pref_docks"; break;
        case 12: role = u"pref_snippets"; break;
        case 13: role = u"pref_refactor"; break;
        case 14: role = u"pref_git"; break;
        case 15: role = u"pref_which_key"; break;
        default: break;
    }
    item->setIcon(0, gridlock::core::ThemeManager::iconForRole(role, fg));
}

}  // namespace gridlock::ui
