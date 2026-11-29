/**
 * @file ToolbarSettingsPage.cpp
 * @brief Implementation of the MainToolbar layout customization page in PreferencesDialog.
 */

#include "ToolbarSettingsPage.hpp"

#include "../../../core/managers/ConfigManager.hpp"

#include <QAbstractItemView>
#include <QColor>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPalette>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

const QList<QPair<QString, QString>>& namedToolbarControls() {
    static const QList<QPair<QString, QString>> kNamedControls = {
        {QStringLiteral("target_selector"), QStringLiteral("Target Selector")},
        {QStringLiteral("config_menu"), QStringLiteral("Launch Config Menu")},
        {QStringLiteral("rank_spin"), QStringLiteral("MPI Rank Count (np:)")},
        {QStringLiteral("build"), QStringLiteral("Build / Clean / Rebuild")},
        {QStringLiteral("run"), QStringLiteral("Run Target")},
        {QStringLiteral("continue"), QStringLiteral("Continue (Cont)")},
        {QStringLiteral("step_over"), QStringLiteral("Step Over")},
        {QStringLiteral("step_into"), QStringLiteral("Step Into")},
        {QStringLiteral("step_out"), QStringLiteral("Step Out")},
        {QStringLiteral("pause"), QStringLiteral("Pause")},
        {QStringLiteral("stop"), QStringLiteral("Stop Session")},
        {QStringLiteral("record"), QStringLiteral("Time-Travel Record")},
        {QStringLiteral("search_everywhere"), QStringLiteral("Search Everywhere")},
        {QStringLiteral("perspectives"), QStringLiteral("Workspace Perspectives")},
    };
    return kNamedControls;
}

}  // namespace

QString ToolbarSettingsPage::labelForToken(const QString& tok) {
    if (tok == QStringLiteral("spacer")) return QStringLiteral("[ Spacer (24px) ]");
    if (tok == QStringLiteral("flex_spacer")) return QStringLiteral("[ Flex Spring ]");
    if (tok == QStringLiteral("separator")) return QStringLiteral("[ Separator ]");
    for (const auto& p : namedToolbarControls()) {
        if (p.first == tok) return p.second;
    }
    return tok;
}

ToolbarSettingsPage::ToolbarSettingsPage(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("preferencesToolbarPage"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 24);
    root->setSpacing(12);

    auto* heading = new QLabel(QStringLiteral("<b>Main Toolbar Layout &amp; Spacing</b>"), this);
    heading->setObjectName(QStringLiteral("heading"));
    root->addWidget(heading);

    auto* sep = new QLabel(this);
    sep->setFixedHeight(1);
    sep->setObjectName(QStringLiteral("separator"));
    root->addWidget(sep);

    auto* desc = new QLabel(
        tr("Reorder toolbar items, insert fixed 24px spacers, right-aligning flex springs, or vertical separators, or hide optional controls."),
        this);
    desc->setWordWrap(true);
    root->addWidget(desc);

    auto* midRow = new QHBoxLayout();
    midRow->setSpacing(10);
    m_toolbarLayoutList = new QListWidget(this);
    m_toolbarLayoutList->setObjectName(QStringLiteral("toolbarLayoutList"));
    m_toolbarLayoutList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_toolbarLayoutList->setDragDropMode(QAbstractItemView::InternalMove);
    m_toolbarLayoutList->setMinimumSize(220, 440);
    m_toolbarLayoutList->resize(360, 480);
    if (m_toolbarLayoutList->viewport()) m_toolbarLayoutList->viewport()->resize(356, 476);
    midRow->addWidget(m_toolbarLayoutList, 1);

    auto* btnCol = new QVBoxLayout();
    btnCol->setSpacing(6);
    auto makeBtn = [&](const QString& text, const QString& obj) {
        auto* b = new QPushButton(text, this);
        b->setObjectName(obj);
        b->setMinimumWidth(140);
        btnCol->addWidget(b);
        return b;
    };
    auto* moveUpBtn = makeBtn(tr("Move Up"), QStringLiteral("toolbarMoveUpBtn"));
    auto* moveDownBtn = makeBtn(tr("Move Down"), QStringLiteral("toolbarMoveDownBtn"));
    auto* addSpacerBtn = makeBtn(tr("Add Spacer (24px)"), QStringLiteral("toolbarAddSpacerBtn"));
    auto* addFlexBtn = makeBtn(tr("Add Flex Spring"), QStringLiteral("toolbarAddFlexSpacerBtn"));
    auto* addSepBtn = makeBtn(tr("Add Separator"), QStringLiteral("toolbarAddSeparatorBtn"));
    auto* removeBtn = makeBtn(tr("Remove"), QStringLiteral("toolbarRemoveItemBtn"));
    btnCol->addStretch(1);
    auto* resetBtn = makeBtn(tr("Reset Default"), QStringLiteral("toolbarResetDefaultBtn"));
    midRow->addLayout(btnCol);
    root->addLayout(midRow, 1);

    auto* addHiddenRow = new QHBoxLayout();
    addHiddenRow->setSpacing(8);
    addHiddenRow->addWidget(new QLabel(tr("Hidden Controls:"), this));
    m_toolbarHiddenCombo = new QComboBox(this);
    m_toolbarHiddenCombo->setObjectName(QStringLiteral("toolbarHiddenControlsCombo"));
    addHiddenRow->addWidget(m_toolbarHiddenCombo, 1);
    m_toolbarAddHiddenBtn = new QPushButton(tr("Add Control"), this);
    m_toolbarAddHiddenBtn->setObjectName(QStringLiteral("toolbarAddHiddenControlBtn"));
    m_toolbarAddHiddenBtn->setMinimumWidth(140);
    addHiddenRow->addWidget(m_toolbarAddHiddenBtn);
    root->addLayout(addHiddenRow);

    loadFromSettings();

    connect(moveUpBtn, &QPushButton::clicked, this, [this]() {
        const int r = m_toolbarLayoutList->currentRow();
        if (r > 0) {
            m_toolbarLayoutList->insertItem(r - 1, m_toolbarLayoutList->takeItem(r));
            m_toolbarLayoutList->setCurrentRow(r - 1);
        }
    });
    connect(moveDownBtn, &QPushButton::clicked, this, [this]() {
        const int r = m_toolbarLayoutList->currentRow();
        if (r >= 0 && r + 1 < m_toolbarLayoutList->count()) {
            m_toolbarLayoutList->insertItem(r + 1, m_toolbarLayoutList->takeItem(r));
            m_toolbarLayoutList->setCurrentRow(r + 1);
        }
    });
    connect(addSpacerBtn, &QPushButton::clicked, this, [this]() { insertToken(QStringLiteral("spacer")); });
    connect(addFlexBtn, &QPushButton::clicked, this, [this]() { insertToken(QStringLiteral("flex_spacer")); });
    connect(addSepBtn, &QPushButton::clicked, this, [this]() { insertToken(QStringLiteral("separator")); });
    connect(removeBtn, &QPushButton::clicked, this, [this]() {
        const int r = m_toolbarLayoutList->currentRow();
        if (r >= 0 && m_toolbarLayoutList->count() > 1) {
            delete m_toolbarLayoutList->takeItem(r);
            m_toolbarLayoutList->setCurrentRow(qMin(r, m_toolbarLayoutList->count() - 1));
            refreshHiddenCombo();
        }
    });
    connect(m_toolbarAddHiddenBtn, &QPushButton::clicked, this, [this]() {
        if (m_toolbarHiddenCombo) insertToken(m_toolbarHiddenCombo->currentData().toString());
    });
    connect(resetBtn, &QPushButton::clicked, this, [this]() {
        populateList(gridlock::core::ConfigManager::defaultToolbarLayout());
    });
}

void ToolbarSettingsPage::loadFromSettings() {
    populateList(gridlock::core::ConfigManager::instance().toolbarLayout());
}

void ToolbarSettingsPage::refreshHiddenCombo() {
    if (!m_toolbarHiddenCombo || !m_toolbarLayoutList) return;
    QSet<QString> active;
    for (int i = 0; i < m_toolbarLayoutList->count(); ++i) {
        active.insert(m_toolbarLayoutList->item(i)->data(Qt::UserRole).toString());
    }
    m_toolbarHiddenCombo->clear();
    for (const auto& p : namedToolbarControls()) {
        if (!active.contains(p.first)) m_toolbarHiddenCombo->addItem(p.second, p.first);
    }
    const bool hasHidden = m_toolbarHiddenCombo->count() > 0;
    if (!hasHidden) m_toolbarHiddenCombo->addItem(tr("(All controls visible)"), QString());
    m_toolbarHiddenCombo->setEnabled(hasHidden);
    if (m_toolbarAddHiddenBtn) m_toolbarAddHiddenBtn->setEnabled(hasHidden);
}

void ToolbarSettingsPage::populateList(const QStringList& tokens) {
    if (!m_toolbarLayoutList) return;
    m_toolbarLayoutList->clear();
    for (const QString& tok : tokens) {
        auto* it = new QListWidgetItem(labelForToken(tok), m_toolbarLayoutList);
        it->setData(Qt::UserRole, tok);
        it->setSizeHint(QSize(220, 22));
    }
    if (m_toolbarLayoutList->count() > 0) m_toolbarLayoutList->setCurrentRow(0);
    refreshHiddenCombo();
}

void ToolbarSettingsPage::insertToken(const QString& tok) {
    if (tok.isEmpty() || !m_toolbarLayoutList) return;
    const int row = m_toolbarLayoutList->currentRow();
    const int ins = (row >= 0) ? (row + 1) : m_toolbarLayoutList->count();
    auto* it = new QListWidgetItem(labelForToken(tok));
    it->setData(Qt::UserRole, tok);
    it->setSizeHint(QSize(220, 22));
    m_toolbarLayoutList->insertItem(ins, it);
    m_toolbarLayoutList->setCurrentRow(ins);
    refreshHiddenCombo();
}

QStringList ToolbarSettingsPage::pendingToolbarLayout() const {
    if (!m_toolbarLayoutList) return gridlock::core::ConfigManager::instance().toolbarLayout();
    QStringList out;
    for (int i = 0; i < m_toolbarLayoutList->count(); ++i) {
        if (const QString tok = m_toolbarLayoutList->item(i)->data(Qt::UserRole).toString(); !tok.isEmpty()) {
            out.append(tok);
        }
    }
    return out.isEmpty() ? gridlock::core::ConfigManager::defaultToolbarLayout() : out;
}

void ToolbarSettingsPage::applySettings() const {
    gridlock::core::ConfigManager::instance().setToolbarLayout(pendingToolbarLayout());
}

void ToolbarSettingsPage::syncThemeChrome(const gridlock::core::managers::ThemeManager::ThemePalette& pal) {
    if (!m_toolbarLayoutList) return;
    const QColor accentCol(pal.accentHex);
    const QString selFg = (accentCol.lightness() < 165) ? QStringLiteral("#ffffff") : QStringLiteral("#16181d");
    m_toolbarLayoutList->setStyleSheet(QStringLiteral(
        "QListWidget#toolbarLayoutList { background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 2px; }"
        "QListWidget#toolbarLayoutList::item { padding: 2px 8px; border-radius: 3px; background-color: %1; color: %2; }"
        "QListWidget#toolbarLayoutList::item:selected, QListWidget#toolbarLayoutList::item:selected:!active { background-color: %4; color: %5; font-weight: 600; }")
        .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.accentHex, selFg));
    m_toolbarLayoutList->ensurePolished();
    QPalette lp = m_toolbarLayoutList->palette();
    for (auto cg : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        lp.setColor(cg, QPalette::Window, QColor(pal.canvasHex));
        lp.setColor(cg, QPalette::Base, QColor(pal.canvasHex));
        lp.setColor(cg, QPalette::Text, QColor(pal.textHex));
        lp.setColor(cg, QPalette::Highlight, accentCol);
        lp.setColor(cg, QPalette::HighlightedText, QColor(selFg));
    }
    m_toolbarLayoutList->setPalette(lp);
    m_toolbarLayoutList->setAutoFillBackground(true);
    if (m_toolbarLayoutList->viewport()) {
        m_toolbarLayoutList->viewport()->setPalette(lp);
        m_toolbarLayoutList->viewport()->setAutoFillBackground(true);
    }
}

}  // namespace gridlock::ui
