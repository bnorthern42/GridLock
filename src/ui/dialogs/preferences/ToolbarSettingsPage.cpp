/**
 * @file ToolbarSettingsPage.cpp
 * @brief Implementation of the KDE-style dual-pane MainToolbar layout customization page in PreferencesDialog.
 */

#include "ToolbarSettingsPage.hpp"

#include "../../../core/managers/ConfigManager.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFontMetrics>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPalette>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace gridlock::ui {

namespace {

const QList<std::pair<QString, QString>>& namedToolbarControls() {
    static const QList<std::pair<QString, QString>> kNamedControls = {
        {QStringLiteral("target_selector"), QStringLiteral("Target Selector")},
        {QStringLiteral("config_menu"), QStringLiteral("Launch Config Menu")},
        {QStringLiteral("rank_spin"), QStringLiteral("MPI Rank Count (np:)")},
        {QStringLiteral("build"), QStringLiteral("Build / Clean / Rebuild")},
        {QStringLiteral("run"), QStringLiteral("Run Target")},
        {QStringLiteral("continue"), QStringLiteral("Continue (Cont)")},
        {QStringLiteral("step_over"), QStringLiteral("Step Over")},
        {QStringLiteral("step_into"), QStringLiteral("Step Into")},
        {QStringLiteral("step_out"), QStringLiteral("Step Out")},
        {QStringLiteral("run_to_cursor"), QStringLiteral("Run to Cursor")},
        {QStringLiteral("pause"), QStringLiteral("Pause")},
        {QStringLiteral("stop"), QStringLiteral("Stop Session")},
        {QStringLiteral("record"), QStringLiteral("Time-Travel Record")},
        {QStringLiteral("address_nav"), QStringLiteral("Binary Address Navigation")},
        {QStringLiteral("search_everywhere"), QStringLiteral("Search Everywhere")},
        {QStringLiteral("perspectives"), QStringLiteral("Workspace Perspectives")},
    };
    return kNamedControls;
}

}  // namespace

bool ToolbarSettingsPage::isRealControlToken(const QString& tok) {
    const QString t = tok.trimmed().toLower();
    return !t.isEmpty() && t != QStringLiteral("spacer") &&
           t != QStringLiteral("flex_spacer") && t != QStringLiteral("separator");
}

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

    auto* heading = new QLabel(tr("<b>Main Toolbar Layout &amp; Spacing</b>"), this);
    heading->setObjectName(QStringLiteral("heading"));
    root->addWidget(heading);

    auto* sep = new QLabel(this);
    sep->setFixedHeight(1);
    sep->setObjectName(QStringLiteral("separator"));
    root->addWidget(sep);

    auto* desc = new QLabel(
        tr("Configure available actions on the left and ordered current toolbar items on the right. "
           "At least one real control must remain on the toolbar."),
        this);
    desc->setWordWrap(true);
    root->addWidget(desc);

    auto* execGroup = new QGroupBox(tr("Execution && Stepping Toolbar"), this);
    execGroup->setObjectName(QStringLiteral("execToolbarSettingsGroup"));
    auto* execLay = new QVBoxLayout(execGroup);
    execLay->setContentsMargins(10, 10, 10, 10);
    execLay->setSpacing(8);

    m_showExecLabelsCheck = new QCheckBox(
        tr("Show action names on Execution && Stepping buttons (Continue, Step Over, Step Into, Step Out, Pause, Stop, Run to Cursor)"),
        execGroup);
    m_showExecLabelsCheck->setObjectName(QStringLiteral("execToolbarShowLabelsCheck"));
    m_showExecLabelsCheck->setToolTip(
        tr("When disabled, keeps the compact Cont + icon-only stepping buttons. When enabled, expands Cont to Continue and shows text labels beside icons."));
    execLay->addWidget(m_showExecLabelsCheck);

    auto* sizeRow = new QHBoxLayout();
    sizeRow->setSpacing(8);
    sizeRow->addWidget(new QLabel(tr("Execution && Stepping button size:"), execGroup));
    m_execButtonSizeCombo = new QComboBox(execGroup);
    m_execButtonSizeCombo->setObjectName(QStringLiteral("execToolbarButtonSizeCombo"));
    m_execButtonSizeCombo->addItem(tr("Compact"), QStringLiteral("compact"));
    m_execButtonSizeCombo->addItem(tr("Standard"), QStringLiteral("standard"));
    m_execButtonSizeCombo->addItem(tr("Large"), QStringLiteral("large"));
    m_execButtonSizeCombo->setToolTip(
        tr("Scales icon size (14px / 18px / 22px), height, and padding for the Execution & Stepping toolbar cluster."));
    sizeRow->addWidget(m_execButtonSizeCombo);
    sizeRow->addStretch(1);
    execLay->addLayout(sizeRow);
    root->addWidget(execGroup);

    auto* midRow = new QHBoxLayout();
    midRow->setSpacing(10);

    // Left column: Available Actions catalog with filter edit.
    auto* availCol = new QVBoxLayout();
    availCol->setSpacing(6);
    availCol->addWidget(new QLabel(tr("<b>Available Actions</b>"), this));
    m_availableFilterEdit = new QLineEdit(this);
    m_availableFilterEdit->setObjectName(QStringLiteral("toolbarAvailableFilterEdit"));
    m_availableFilterEdit->setPlaceholderText(tr("Filter available actions..."));
    m_availableFilterEdit->setClearButtonEnabled(true);
    availCol->addWidget(m_availableFilterEdit);
    m_toolbarAvailableList = new QListWidget(this);
    m_toolbarAvailableList->setObjectName(QStringLiteral("toolbarAvailableList"));
    m_toolbarAvailableList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_toolbarAvailableList->setMinimumSize(200, 380);
    availCol->addWidget(m_toolbarAvailableList, 1);
    midRow->addLayout(availCol, 1);

    // Center/Right action button column.
    auto* btnCol = new QVBoxLayout();
    btnCol->setSpacing(6);
    auto makeBtn = [&](const QString& text, const QString& obj) {
        auto* b = new QPushButton(text, this);
        b->setObjectName(obj);
        b->setMinimumWidth(140);
        btnCol->addWidget(b);
        return b;
    };
    m_toolbarAddActionBtn = makeBtn(tr("Add ->"), QStringLiteral("toolbarAddActionBtn"));
    m_toolbarRemoveBtn = makeBtn(tr("Remove"), QStringLiteral("toolbarRemoveItemBtn"));
    m_toolbarMoveUpBtn = makeBtn(tr("Move Up"), QStringLiteral("toolbarMoveUpBtn"));
    m_toolbarMoveDownBtn = makeBtn(tr("Move Down"), QStringLiteral("toolbarMoveDownBtn"));
    auto* addSpacerBtn = makeBtn(tr("Add Spacer (24px)"), QStringLiteral("toolbarAddSpacerBtn"));
    auto* addFlexBtn = makeBtn(tr("Add Flex Spring"), QStringLiteral("toolbarAddFlexSpacerBtn"));
    auto* addSepBtn = makeBtn(tr("Add Separator"), QStringLiteral("toolbarAddSeparatorBtn"));
    btnCol->addStretch(1);
    auto* resetBtn = makeBtn(tr("Reset Default"), QStringLiteral("toolbarResetDefaultBtn"));

    // Right column: Current Toolbar ordered list.
    auto* curCol = new QVBoxLayout();
    curCol->setSpacing(6);
    curCol->addWidget(new QLabel(tr("<b>Current Toolbar</b>"), this));
    m_toolbarLayoutList = new QListWidget(this);
    m_toolbarLayoutList->setObjectName(QStringLiteral("toolbarLayoutList"));
    m_toolbarLayoutList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_toolbarLayoutList->setDragDropMode(QAbstractItemView::InternalMove);
    m_toolbarLayoutList->setMinimumSize(220, 410);
    m_toolbarLayoutList->resize(360, 480);
    if (m_toolbarLayoutList->viewport()) m_toolbarLayoutList->viewport()->resize(356, 476);
    curCol->addWidget(m_toolbarLayoutList, 1);

    midRow->addLayout(btnCol);
    midRow->addLayout(curCol, 1);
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

    connect(m_availableFilterEdit, &QLineEdit::textChanged, this, [this](const QString&) {
        refreshHiddenCombo();
    });
    connect(m_toolbarLayoutList, &QListWidget::currentRowChanged, this, [this](int) {
        updateButtonStates();
    });
    if (m_toolbarLayoutList && m_toolbarLayoutList->model()) {
        connect(m_toolbarLayoutList->model(), &QAbstractItemModel::rowsMoved,
                this, [this](const QModelIndex&, int, int, const QModelIndex&, int) { updateButtonStates(); });
    }
    connect(m_toolbarAvailableList, &QListWidget::currentRowChanged, this, [this](int) {
        updateButtonStates();
    });
    connect(m_toolbarAvailableList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (item) insertToken(item->data(Qt::UserRole).toString());
    });
    connect(m_toolbarAddActionBtn, &QPushButton::clicked, this, [this]() {
        if (m_toolbarAvailableList && m_toolbarAvailableList->currentItem()) {
            insertToken(m_toolbarAvailableList->currentItem()->data(Qt::UserRole).toString());
        }
    });
    connect(m_toolbarMoveUpBtn, &QPushButton::clicked, this, [this]() {
        const int r = m_toolbarLayoutList->currentRow();
        if (r > 0) {
            m_toolbarLayoutList->insertItem(r - 1, m_toolbarLayoutList->takeItem(r));
            m_toolbarLayoutList->setCurrentRow(r - 1);
            updateButtonStates();
        }
    });
    connect(m_toolbarMoveDownBtn, &QPushButton::clicked, this, [this]() {
        const int r = m_toolbarLayoutList->currentRow();
        if (r >= 0 && r + 1 < m_toolbarLayoutList->count()) {
            m_toolbarLayoutList->insertItem(r + 1, m_toolbarLayoutList->takeItem(r));
            m_toolbarLayoutList->setCurrentRow(r + 1);
            updateButtonStates();
        }
    });
    connect(addSpacerBtn, &QPushButton::clicked, this, [this]() { insertToken(QStringLiteral("spacer")); });
    connect(addFlexBtn, &QPushButton::clicked, this, [this]() { insertToken(QStringLiteral("flex_spacer")); });
    connect(addSepBtn, &QPushButton::clicked, this, [this]() { insertToken(QStringLiteral("separator")); });
    connect(m_toolbarRemoveBtn, &QPushButton::clicked, this, [this]() {
        const int r = m_toolbarLayoutList->currentRow();
        if (canRemoveRow(r)) {
            delete m_toolbarLayoutList->takeItem(r);
            m_toolbarLayoutList->setCurrentRow((std::min)(r, m_toolbarLayoutList->count() - 1));
            refreshHiddenCombo();
            updateButtonStates();
        }
    });
    connect(m_toolbarAddHiddenBtn, &QPushButton::clicked, this, [this]() {
        if (m_toolbarHiddenCombo) insertToken(m_toolbarHiddenCombo->currentData().toString());
    });
    connect(resetBtn, &QPushButton::clicked, this, [this]() {
        populateList(gridlock::core::ConfigManager::defaultToolbarLayout());
        if (m_showExecLabelsCheck) m_showExecLabelsCheck->setChecked(false);
        if (m_execButtonSizeCombo) {
            const int idx = m_execButtonSizeCombo->findData(QStringLiteral("standard"));
            if (idx >= 0) m_execButtonSizeCombo->setCurrentIndex(idx);
        }
    });
    connect(m_showExecLabelsCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loadingExecControls) {
            gridlock::core::ConfigManager::instance().setShowExecutionButtonLabels(on);
        }
    });
    connect(m_execButtonSizeCombo, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!m_loadingExecControls && m_execButtonSizeCombo) {
            gridlock::core::ConfigManager::instance().setExecutionButtonSize(
                m_execButtonSizeCombo->currentData().toString());
        }
    });
}

void ToolbarSettingsPage::loadFromSettings() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    populateList(cfg.toolbarLayout());
    m_loadingExecControls = true;
    m_origShowExecLabels = cfg.showExecutionButtonLabels();
    m_origExecButtonSize = cfg.executionButtonSize();
    if (m_showExecLabelsCheck) m_showExecLabelsCheck->setChecked(m_origShowExecLabels);
    if (m_execButtonSizeCombo) {
        const int idx = m_execButtonSizeCombo->findData(m_origExecButtonSize);
        m_execButtonSizeCombo->setCurrentIndex(idx >= 0 ? idx : 1);
    }
    m_loadingExecControls = false;
}

int ToolbarSettingsPage::realControlCount() const {
    if (!m_toolbarLayoutList) return 0;
    int count = 0;
    for (int i = 0; i < m_toolbarLayoutList->count(); ++i) {
        if (isRealControlToken(m_toolbarLayoutList->item(i)->data(Qt::UserRole).toString())) {
            ++count;
        }
    }
    return count;
}

bool ToolbarSettingsPage::canRemoveRow(int row) const {
    if (!m_toolbarLayoutList || row < 0 || row >= m_toolbarLayoutList->count()) return false;
    if (m_toolbarLayoutList->count() <= 1) return false;
    const QString tok = m_toolbarLayoutList->item(row)->data(Qt::UserRole).toString();
    if (isRealControlToken(tok)) {
        return realControlCount() > 1;
    }
    return realControlCount() >= 1;
}

void ToolbarSettingsPage::updateButtonStates() {
    if (!m_toolbarLayoutList) return;
    const int r = m_toolbarLayoutList->currentRow();
    if (m_toolbarRemoveBtn) m_toolbarRemoveBtn->setEnabled(canRemoveRow(r));
    if (m_toolbarMoveUpBtn) m_toolbarMoveUpBtn->setEnabled(r > 0);
    if (m_toolbarMoveDownBtn) m_toolbarMoveDownBtn->setEnabled(r >= 0 && r + 1 < m_toolbarLayoutList->count());
    if (m_toolbarAddActionBtn) {
        m_toolbarAddActionBtn->setEnabled(m_toolbarAvailableList &&
                                          m_toolbarAvailableList->currentItem() != nullptr);
    }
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

    if (m_toolbarAvailableList) {
        const int rowH = (std::max)(24, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 8);
        const QString filter = m_availableFilterEdit ? m_availableFilterEdit->text().trimmed() : QString();
        m_toolbarAvailableList->clear();
        auto maybeAddAvail = [&](const QString& tok, const QString& label) {
            if (!filter.isEmpty() && !label.contains(filter, Qt::CaseInsensitive) &&
                !tok.contains(filter, Qt::CaseInsensitive)) {
                return;
            }
            auto* it = new QListWidgetItem(label, m_toolbarAvailableList);
            it->setData(Qt::UserRole, tok);
            it->setSizeHint(QSize(0, rowH));
        };
        maybeAddAvail(QStringLiteral("separator"), labelForToken(QStringLiteral("separator")));
        maybeAddAvail(QStringLiteral("spacer"), labelForToken(QStringLiteral("spacer")));
        maybeAddAvail(QStringLiteral("flex_spacer"), labelForToken(QStringLiteral("flex_spacer")));
        for (const auto& p : namedToolbarControls()) {
            if (!active.contains(p.first)) maybeAddAvail(p.first, p.second);
        }
        if (m_toolbarAvailableList->count() > 0) m_toolbarAvailableList->setCurrentRow(0);
    }
    updateButtonStates();
}

void ToolbarSettingsPage::populateList(const QStringList& tokens) {
    if (!m_toolbarLayoutList) return;
    const int rowH = (std::max)(24, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 8);
    m_toolbarLayoutList->clear();
    QSet<QString> seenSingletons;
    for (const QString& tok : tokens) {
        if (isRealControlToken(tok)) {
            if (seenSingletons.contains(tok)) continue;
            seenSingletons.insert(tok);
        }
        auto* it = new QListWidgetItem(labelForToken(tok), m_toolbarLayoutList);
        it->setData(Qt::UserRole, tok);
        it->setSizeHint(QSize(0, rowH));
    }
    if (m_toolbarLayoutList->count() > 0) m_toolbarLayoutList->setCurrentRow(0);
    refreshHiddenCombo();
}

void ToolbarSettingsPage::insertToken(const QString& tok) {
    if (tok.isEmpty() || !m_toolbarLayoutList) return;
    const int rowH = (std::max)(24, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 8);
    if (isRealControlToken(tok)) {
        for (int i = 0; i < m_toolbarLayoutList->count(); ++i) {
            if (m_toolbarLayoutList->item(i)->data(Qt::UserRole).toString() == tok) {
                m_toolbarLayoutList->setCurrentRow(i);
                updateButtonStates();
                return;
            }
        }
    }
    const int row = m_toolbarLayoutList->currentRow();
    const int ins = (row >= 0) ? (row + 1) : m_toolbarLayoutList->count();
    auto* it = new QListWidgetItem(labelForToken(tok));
    it->setData(Qt::UserRole, tok);
    it->setSizeHint(QSize(0, rowH));
    m_toolbarLayoutList->insertItem(ins, it);
    m_toolbarLayoutList->setCurrentRow(ins);
    refreshHiddenCombo();
}

QStringList ToolbarSettingsPage::pendingToolbarLayout() const {
    if (!m_toolbarLayoutList) return gridlock::core::ConfigManager::instance().toolbarLayout();
    QStringList out;
    bool hasReal = false;
    for (int i = 0; i < m_toolbarLayoutList->count(); ++i) {
        if (const QString tok = m_toolbarLayoutList->item(i)->data(Qt::UserRole).toString(); !tok.isEmpty()) {
            if (isRealControlToken(tok)) hasReal = true;
            out.append(tok);
        }
    }
    return (!hasReal || out.isEmpty()) ? gridlock::core::ConfigManager::defaultToolbarLayout() : out;
}

bool ToolbarSettingsPage::showExecutionButtonLabels() const {
    return m_showExecLabelsCheck ? m_showExecLabelsCheck->isChecked()
                                 : gridlock::core::ConfigManager::instance().showExecutionButtonLabels();
}

QString ToolbarSettingsPage::executionButtonSize() const {
    return m_execButtonSizeCombo ? m_execButtonSizeCombo->currentData().toString()
                                 : gridlock::core::ConfigManager::instance().executionButtonSize();
}

void ToolbarSettingsPage::applySettings() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setToolbarLayout(pendingToolbarLayout());
    m_origShowExecLabels = showExecutionButtonLabels();
    m_origExecButtonSize = executionButtonSize();
    cfg.setShowExecutionButtonLabels(m_origShowExecLabels);
    cfg.setExecutionButtonSize(m_origExecButtonSize);
}

void ToolbarSettingsPage::revertExecutionToolbarPreview() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    if (cfg.showExecutionButtonLabels() != m_origShowExecLabels) {
        cfg.setShowExecutionButtonLabels(m_origShowExecLabels);
    }
    if (cfg.executionButtonSize() != m_origExecButtonSize) {
        cfg.setExecutionButtonSize(m_origExecButtonSize);
    }
}

void ToolbarSettingsPage::syncThemeChrome(const gridlock::core::managers::ThemeManager::ThemePalette& pal) {
    const QColor accentCol(pal.accentHex);
    const QString selFg = pal.accentTextHex;
    auto styleList = [&](QListWidget* lw, const QString& objName) {
        if (!lw) return;
        lw->setStyleSheet(QStringLiteral(
            "QListWidget#%6 { background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 2px; }"
            "QListWidget#%6::item { padding: 2px 8px; border-radius: 3px; background-color: %1; color: %2; }"
            "QListWidget#%6::item:selected, QListWidget#%6::item:selected:!active { background-color: %4; color: %5; font-weight: 600; }")
            .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.accentHex, selFg, objName));
        lw->ensurePolished();
        QPalette lp = lw->palette();
        for (auto cg : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
            lp.setColor(cg, QPalette::Window, QColor(pal.canvasHex));
            lp.setColor(cg, QPalette::Base, QColor(pal.canvasHex));
            lp.setColor(cg, QPalette::Text, QColor(pal.textHex));
            lp.setColor(cg, QPalette::Highlight, accentCol);
            lp.setColor(cg, QPalette::HighlightedText, QColor(selFg));
        }
        lw->setPalette(lp);
        lw->setAutoFillBackground(true);
        if (lw->viewport()) {
            lw->viewport()->setPalette(lp);
            lw->viewport()->setAutoFillBackground(true);
        }
    };
    styleList(m_toolbarLayoutList, QStringLiteral("toolbarLayoutList"));
    styleList(m_toolbarAvailableList, QStringLiteral("toolbarAvailableList"));
}

}  // namespace gridlock::ui
