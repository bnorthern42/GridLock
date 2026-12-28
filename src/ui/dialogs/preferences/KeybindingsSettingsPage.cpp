/**
 * @file KeybindingsSettingsPage.cpp
 * @brief Categorized KeybindingsPreferences tree, interactive What-Key capture lookup,
 *        KeyCaptureDialog conflict resolution, and staged ShortcutManager persistence.
 */

#include "KeybindingsSettingsPage.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ShortcutManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QItemSelectionModel>
#include <QMessageBox>
#include <QSpinBox>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

constexpr int kColAction = 0;
constexpr int kColActive = 1;
constexpr int kColDefault = 2;
constexpr int kColScope = 3;
constexpr int kColStatus = 4;

constexpr int kRoleActionId = Qt::UserRole;
constexpr int kRoleKeySequence = Qt::UserRole + 1;
constexpr int kRoleCategoryName = Qt::UserRole + 2;

}  // namespace

KeybindingsSettingsPage::KeybindingsSettingsPage(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 16, 20, 24);
    layout->setSpacing(10);

    auto* heading = new QLabel(tr("<b>Keybindings</b>"), this);
    heading->setObjectName(QStringLiteral("heading"));
    layout->addWidget(heading);

    auto* hintLbl = new QLabel(
        tr("Double-click a row (or press Enter) to assign a shortcut. Right-click a row for Clear or Reset."),
        this);
    hintLbl->setObjectName(QStringLiteral("keybindingsHintLabel"));
    hintLbl->setProperty("role", QStringLiteral("formNote"));
    hintLbl->setWordWrap(true);
    layout->addWidget(hintLbl);

    auto* separator = new QLabel(this);
    separator->setFixedHeight(1);
    separator->setObjectName(QStringLiteral("separator"));
    layout->addWidget(separator);

    // Row 1: Search bar + Show filter + Press Key to Find.
    auto* searchRow = new QHBoxLayout();
    searchRow->setSpacing(8);
    m_filterEdit = new QLineEdit(this);
    m_filterEdit->setObjectName(QStringLiteral("keybindingsFilterEdit"));
    m_filterEdit->setAccessibleName(tr("Search actions or shortcuts"));
    m_filterEdit->setPlaceholderText(tr("Search actions or shortcuts..."));
    m_filterEdit->setClearButtonEnabled(true);
    m_filterEdit->setToolTip(tr("Filter keyboard shortcuts by category, action title, action ID, or key sequence"));
    searchRow->addWidget(m_filterEdit, 1);

    auto* showLbl = new QLabel(tr("Show:"), this);
    searchRow->addWidget(showLbl);

    m_statusFilterCombo = new QComboBox(this);
    m_statusFilterCombo->setObjectName(QStringLiteral("keybindingsStatusFilterCombo"));
    m_statusFilterCombo->setAccessibleName(tr("Filter shortcuts by state"));
    m_statusFilterCombo->addItem(tr("All"), QStringLiteral("all"));
    m_statusFilterCombo->addItem(tr("Assigned"), QStringLiteral("assigned"));
    m_statusFilterCombo->addItem(tr("Modified"), QStringLiteral("modified"));
    m_statusFilterCombo->addItem(tr("Conflicts"), QStringLiteral("conflicts"));
    m_statusFilterCombo->addItem(tr("Unassigned"), QStringLiteral("unbound"));
    m_statusFilterCombo->setToolTip(tr("Show all actions or narrow to Assigned, Modified, Conflicts, or Unassigned"));
    showLbl->setBuddy(m_statusFilterCombo);
    searchRow->addWidget(m_statusFilterCombo);

    m_whatKeyBtn = new QPushButton(tr("Press Key to Find..."), this);
    m_whatKeyBtn->setObjectName(QStringLiteral("prefsKeybindWhatKeyBtn"));
    m_whatKeyBtn->setAccessibleName(tr("Press key to find bound action"));
    m_whatKeyBtn->setToolTip(tr("Press any key combination to see which action uses it"));
    m_whatKeyBtn->setCheckable(true);
    searchRow->addWidget(m_whatKeyBtn);
    layout->addLayout(searchRow);

    // Row 2: Contextual action strip (honestly gated by selection and modified state).
    auto* actionRow = new QHBoxLayout();
    actionRow->setSpacing(6);
    m_bindBtn = new QPushButton(tr("Change Shortcut..."), this);
    m_bindBtn->setObjectName(QStringLiteral("keybindingsBindBtn"));
    m_bindBtn->setAccessibleName(tr("Change shortcut for selected action"));
    m_bindBtn->setToolTip(tr("Open interactive key capture dialog for the selected action"));
    m_bindBtn->setEnabled(false);
    actionRow->addWidget(m_bindBtn);

    m_clearBtn = new QPushButton(tr("Clear"), this);
    m_clearBtn->setObjectName(QStringLiteral("keybindingsClearShortcutBtn"));
    m_clearBtn->setAccessibleName(tr("Clear shortcut for selected action"));
    m_clearBtn->setToolTip(tr("Unassign the keyboard shortcut for the selected action"));
    m_clearBtn->setEnabled(false);
    actionRow->addWidget(m_clearBtn);

    m_resetSelectedBtn = new QPushButton(tr("Reset"), this);
    m_resetSelectedBtn->setObjectName(QStringLiteral("keybindingsResetSelectedBtn"));
    m_resetSelectedBtn->setAccessibleName(tr("Reset selected action to default shortcut"));
    m_resetSelectedBtn->setToolTip(tr("Restore the selected action to its built-in default binding"));
    m_resetSelectedBtn->setEnabled(false);
    actionRow->addWidget(m_resetSelectedBtn);

    m_resetCategoryBtn = new QPushButton(tr("Reset Category"), this);
    m_resetCategoryBtn->setObjectName(QStringLiteral("keybindingsResetCategoryBtn"));
    m_resetCategoryBtn->setAccessibleName(tr("Reset selected category to default shortcuts"));
    m_resetCategoryBtn->setToolTip(tr("Select a category with modified shortcuts to restore defaults"));
    m_resetCategoryBtn->setEnabled(false);
    actionRow->addWidget(m_resetCategoryBtn);

    actionRow->addStretch(1);

    m_resetBtn = new QPushButton(tr("Reset All..."), this);
    m_resetBtn->setObjectName(QStringLiteral("keybindingsResetDefaultsBtn"));
    m_resetBtn->setAccessibleName(tr("Reset all modified keyboard shortcuts to defaults"));
    m_resetBtn->setToolTip(tr("Restore all modified keyboard shortcuts to their built-in defaults"));
    m_resetBtn->setEnabled(false);
    actionRow->addWidget(m_resetBtn);
    layout->addLayout(actionRow);

    // Interactive What-Key lookup & diagnostic panel (hidden until Find by Key... is clicked).
    m_whatKeyPanel = new QFrame(this);
    m_whatKeyPanel->setObjectName(QStringLiteral("prefsWhatKeyPanel"));
    m_whatKeyPanel->setProperty("gridlock_key_capture", true);
    m_whatKeyPanel->setFrameShape(QFrame::StyledPanel);
    m_whatKeyPanel->setFocusPolicy(Qt::StrongFocus);
    m_whatKeyPanel->setVisible(false);
    auto* wkLay = new QVBoxLayout(m_whatKeyPanel);
    wkLay->setContentsMargins(10, 8, 10, 8);
    wkLay->setSpacing(4);

    m_whatKeySeqLabel = new QLabel(this);
    m_whatKeySeqLabel->setObjectName(QStringLiteral("prefsWhatKeySequenceLabel"));
    m_whatKeySeqLabel->setWordWrap(true);
    wkLay->addWidget(m_whatKeySeqLabel);

    m_whatKeyDiagLabel = new QLabel(this);
    m_whatKeyDiagLabel->setObjectName(QStringLiteral("prefsWhatKeyDiagLabel"));
    m_whatKeyDiagLabel->setProperty("role", QStringLiteral("formNote"));
    m_whatKeyDiagLabel->setWordWrap(true);
    wkLay->addWidget(m_whatKeyDiagLabel);

    m_whatKeyMatchesLabel = new QLabel(this);
    m_whatKeyMatchesLabel->setObjectName(QStringLiteral("prefsWhatKeyMatchesLabel"));
    m_whatKeyMatchesLabel->setWordWrap(true);
    wkLay->addWidget(m_whatKeyMatchesLabel);

    auto* wkBtnRow = new QHBoxLayout();
    wkBtnRow->setSpacing(6);
    m_whatKeyJumpBtn = new QPushButton(tr("Jump to Action"), m_whatKeyPanel);
    m_whatKeyJumpBtn->setObjectName(QStringLiteral("prefsWhatKeyJumpBtn"));
    m_whatKeyJumpBtn->setAccessibleName(tr("Jump to matched action in shortcuts tree"));
    m_whatKeyJumpBtn->setEnabled(false);
    wkBtnRow->addWidget(m_whatKeyJumpBtn);

    m_whatKeyRebindBtn = new QPushButton(tr("Rebind..."), m_whatKeyPanel);
    m_whatKeyRebindBtn->setObjectName(QStringLiteral("prefsWhatKeyRebindBtn"));
    m_whatKeyRebindBtn->setAccessibleName(tr("Rebind matched action"));
    m_whatKeyRebindBtn->setEnabled(false);
    wkBtnRow->addWidget(m_whatKeyRebindBtn);

    m_whatKeyClearBtn = new QPushButton(tr("Clear Binding"), m_whatKeyPanel);
    m_whatKeyClearBtn->setObjectName(QStringLiteral("prefsWhatKeyClearBtn"));
    m_whatKeyClearBtn->setAccessibleName(tr("Clear binding of matched action"));
    m_whatKeyClearBtn->setEnabled(false);
    wkBtnRow->addWidget(m_whatKeyClearBtn);

    wkBtnRow->addStretch(1);
    m_whatKeyCloseBtn = new QPushButton(tr("Done"), m_whatKeyPanel);
    m_whatKeyCloseBtn->setObjectName(QStringLiteral("prefsWhatKeyCloseBtn"));
    m_whatKeyCloseBtn->setAccessibleName(tr("Close Find by Key panel"));
    wkBtnRow->addWidget(m_whatKeyCloseBtn);
    wkLay->addLayout(wkBtnRow);
    layout->addWidget(m_whatKeyPanel);

    // Semantic warning banner (no inline stylesheet so PreferencesDialog QSS themes it cleanly).
    m_conflictLabel = new QLabel(this);
    m_conflictLabel->setObjectName(QStringLiteral("keybindingsConflictLabel"));
    m_conflictLabel->setWordWrap(true);
    m_conflictLabel->setProperty("role", QStringLiteral("warning"));
    m_conflictLabel->setVisible(false);
    layout->addWidget(m_conflictLabel);

    // Categorized QTreeWidget.
    const QFont uiF = core::ThemeManager::uiFont();
    const QFontMetrics uiFm(uiF);
    const int shortcutColW =
        (std::max)(180, uiFm.horizontalAdvance(QStringLiteral("Ctrl+Shift+Alt+F12")) + 28);

    m_tree = new QTreeWidget(this);
    m_tree->setObjectName(QStringLiteral("keybindingsTree"));
    m_tree->setAccessibleName(tr("Categorized keyboard shortcuts"));
    m_tree->setColumnCount(5);
    m_tree->setHeaderLabels({tr("Action"), tr("Active Binding"), tr("Default"), tr("Scope"), tr("Status")});
    m_tree->setRootIsDecorated(true);
    m_tree->setIndentation(16);
    m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setAlternatingRowColors(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setTextElideMode(Qt::ElideRight);
    m_tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tree->setMinimumWidth(0);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setMinimumSectionSize(56);
    m_tree->header()->setSectionResizeMode(kColAction, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(kColActive, QHeaderView::Interactive);
    m_tree->header()->setSectionResizeMode(kColDefault, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(kColScope, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(kColStatus, QHeaderView::ResizeToContents);
    m_tree->setColumnWidth(kColActive, shortcutColW);

    auto* delegate = new ShortcutItemDelegate(m_tree);
    m_tree->setItemDelegateForColumn(kColActive, delegate);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->installEventFilter(this);
    layout->addWidget(m_tree, 1);

    // Collapsed-by-default Advanced Key Options footer drawer (Vim leader & Key-Chord popup delay).
    m_advancedToggleBtn = new QToolButton(this);
    m_advancedToggleBtn->setObjectName(QStringLiteral("keybindingsAdvancedToggleBtn"));
    m_advancedToggleBtn->setAccessibleName(tr("Advanced Key Options"));
    m_advancedToggleBtn->setText(tr("Advanced Key Options"));
    m_advancedToggleBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_advancedToggleBtn->setArrowType(Qt::RightArrow);
    m_advancedToggleBtn->setCheckable(true);
    m_advancedToggleBtn->setChecked(false);
    m_advancedToggleBtn->setAutoRaise(true);
    m_advancedToggleBtn->setFocusPolicy(Qt::StrongFocus);
    m_advancedToggleBtn->setToolTip(tr("Show or hide Vim leader key and Key-Chord popup delay settings"));
    layout->addWidget(m_advancedToggleBtn, 0, Qt::AlignLeft);

    m_advancedDrawer = new QFrame(this);
    m_advancedDrawer->setObjectName(QStringLiteral("keybindingsAdvancedDrawer"));
    m_advancedDrawer->setFrameShape(QFrame::NoFrame);
    m_advancedDrawer->setVisible(false);
    auto* chordRow = new QHBoxLayout(m_advancedDrawer);
    chordRow->setContentsMargins(16, 4, 4, 2);
    chordRow->setSpacing(10);

    m_leaderKeyCombo = new QComboBox(m_advancedDrawer);
    m_leaderKeyCombo->setObjectName(QStringLiteral("leaderKeyCombo"));
    m_leaderKeyCombo->setAccessibleName(tr("Vim leader key"));
    m_leaderKeyCombo->setEditable(true);
    m_leaderKeyCombo->addItem(tr("Space (SPC)"), QStringLiteral("Space"));
    m_leaderKeyCombo->addItem(tr("Backslash (\\)"), QStringLiteral("\\"));
    m_leaderKeyCombo->addItem(tr("Comma (,)"), QStringLiteral(","));
    const QString curLeader = core::ConfigManager::instance().leaderKeyNotation();
    const int leaderIdx = m_leaderKeyCombo->findData(curLeader);
    if (leaderIdx >= 0) m_leaderKeyCombo->setCurrentIndex(leaderIdx);
    else m_leaderKeyCombo->setEditText(curLeader);

    m_whatKeyDelaySpin = new QSpinBox(m_advancedDrawer);
    m_whatKeyDelaySpin->setObjectName(QStringLiteral("whatKeyDelaySpin"));
    m_whatKeyDelaySpin->setAccessibleName(tr("Key-Chord popup delay in milliseconds"));
    m_whatKeyDelaySpin->setRange(50, 3000);
    m_whatKeyDelaySpin->setSingleStep(50);
    m_whatKeyDelaySpin->setSuffix(tr(" ms"));
    m_whatKeyDelaySpin->setValue(core::ConfigManager::instance().whatKeyDelayMs());
    const QString chordDelayTip = tr(
        "Wait time after pressing a prefix key (like leader or Ctrl+K) before showing available follow-up keys.");
    m_whatKeyDelaySpin->setToolTip(chordDelayTip);

    auto* leaderLbl = new QLabel(tr("Vim <leader> Key:"), m_advancedDrawer);
    leaderLbl->setBuddy(m_leaderKeyCombo);
    auto* chordDelayLbl = new QLabel(tr("Key-Chord Popup Delay:"), m_advancedDrawer);
    chordDelayLbl->setToolTip(chordDelayTip);
    chordDelayLbl->setBuddy(m_whatKeyDelaySpin);

    chordRow->addWidget(leaderLbl);
    chordRow->addWidget(m_leaderKeyCombo);
    chordRow->addSpacing(12);
    chordRow->addWidget(chordDelayLbl);
    chordRow->addWidget(m_whatKeyDelaySpin);
    chordRow->addStretch(1);
    layout->addWidget(m_advancedDrawer);

    auto syncAdvancedToggleStyle = [this]() {
        if (!m_advancedToggleBtn) return;
        const auto pal = core::ThemeManager::activePalette();
        const QFont uiF = core::ThemeManager::uiFont();
        const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
        m_advancedToggleBtn->setStyleSheet(QStringLiteral(
            "QToolButton#keybindingsAdvancedToggleBtn {"
            " background-color: transparent; color: %1; border: 1.5px solid transparent;"
            " border-radius: 4px; padding: 3px 8px; font-size: %4pt; font-weight: 500; }"
            "QToolButton#keybindingsAdvancedToggleBtn:hover {"
            " background-color: %2; color: %1; border: 1.5px solid transparent; }"
            "QToolButton#keybindingsAdvancedToggleBtn:checked {"
            " background-color: transparent; color: %1; border: 1.5px solid transparent; font-weight: 600; }"
            "QToolButton#keybindingsAdvancedToggleBtn:checked:hover {"
            " background-color: %2; color: %1; }"
            "QToolButton#keybindingsAdvancedToggleBtn:focus {"
            " border: 1.5px solid %3; outline: none; }")
            .arg(pal.textHex, pal.hoverHex, pal.accentHex, uiPt));
    };
    syncAdvancedToggleStyle();
    connect(m_advancedToggleBtn, &QToolButton::toggled, this, [this](bool expanded) {
        if (m_advancedToggleBtn) {
            m_advancedToggleBtn->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        }
        if (m_advancedDrawer) m_advancedDrawer->setVisible(expanded);
    });

    connect(delegate, &ShortcutItemDelegate::shortcutAssigned, this,
            [this](const QString& actionId, const QKeySequence& seq) {
                applyStagedRebind(actionId, seq, KeyCaptureDialog::Resolution::ReplaceConflicting);
            });
    connect(m_filterEdit, &QLineEdit::textChanged, this, &KeybindingsSettingsPage::applyFilters);
    connect(m_statusFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &KeybindingsSettingsPage::applyFilters);

    connect(m_whatKeyBtn, &QPushButton::clicked, this, [this](bool checked) {
        if (checked) startWhatKeyCapture();
        else stopWhatKeyCapture();
    });
    connect(m_whatKeyCloseBtn, &QPushButton::clicked, this, &KeybindingsSettingsPage::stopWhatKeyCapture);
    connect(m_whatKeyJumpBtn, &QPushButton::clicked, this, [this]() {
        if (m_whatKeyMatchedActionIds.isEmpty()) return;
        const QString targetId = m_whatKeyMatchedActionIds.first();
        stopWhatKeyCapture();
        (void)selectActionById(targetId);
    });
    connect(m_whatKeyRebindBtn, &QPushButton::clicked, this, [this]() {
        if (m_whatKeyMatchedActionIds.isEmpty()) return;
        const QString targetId = m_whatKeyMatchedActionIds.first();
        stopWhatKeyCapture();
        openBindDialogForAction(targetId);
    });
    connect(m_whatKeyClearBtn, &QPushButton::clicked, this, [this]() {
        if (m_whatKeyMatchedActionIds.isEmpty()) return;
        const QString targetId = m_whatKeyMatchedActionIds.first();
        applyStagedRebind(targetId, QKeySequence(), KeyCaptureDialog::Resolution::Save);
        updateWhatKeyMatchesDisplay(m_whatKeyCapturedSeq,
                                    m_whatKeyDiagLabel ? m_whatKeyDiagLabel->text() : QString());
    });

    connect(m_bindBtn, &QPushButton::clicked, this, [this]() {
        if (const QString id = selectedActionId(); !id.isEmpty()) openBindDialogForAction(id);
    });
    connect(m_clearBtn, &QPushButton::clicked, this, &KeybindingsSettingsPage::clearSelectedShortcut);
    connect(m_resetSelectedBtn, &QPushButton::clicked, this, &KeybindingsSettingsPage::resetSelectedShortcut);
    connect(m_resetCategoryBtn, &QPushButton::clicked, this, &KeybindingsSettingsPage::resetSelectedCategory);
    connect(m_resetBtn, &QPushButton::clicked, this, &KeybindingsSettingsPage::resetAllShortcuts);

    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) {
        if (!item) return;
        const QString id = item->data(kColAction, kRoleActionId).toString();
        if (!id.isEmpty()) openBindDialogForAction(id);
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        if (!m_tree) return;
        QTreeWidgetItem* item = m_tree->itemAt(pos);
        if (!item) return;
        m_tree->setCurrentItem(item);
        if (auto menu = createRowContextMenuForTesting(item)) {
            menu->exec(m_tree->viewport()->mapToGlobal(pos));
        }
    });
    connect(m_tree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem*, QTreeWidgetItem*) { updateSelectionButtonStates(); });
    connect(&core::ThemeManager::instance(), &core::ThemeManager::themeChanged, this, [this, syncAdvancedToggleStyle](const QString&) {
        syncAdvancedToggleStyle();
        applyRowHeightsForCurrentFont();
        recomputeConflictBadges();
        for (const auto& e : m_entries) {
            updateRowVisuals(m_itemByActionId.value(e.id, nullptr), e);
        }
    });

    refreshBindings();
}

KeybindingsSettingsPage::~KeybindingsSettingsPage() {
    stopWhatKeyCapture();
}

void KeybindingsSettingsPage::hideEvent(QHideEvent* event) {
    stopWhatKeyCapture();
    QWidget::hideEvent(event);
}

void KeybindingsSettingsPage::refreshBindings() {
    stopWhatKeyCapture();
    m_pendingResetToDefaults = false;
    m_entries.clear();
    m_entryIndexById.clear();

    auto& sm = core::ShortcutManager::instance();
    sm.syncMenuActionsFromMainWindow();
    const auto& bindings = sm.registeredBindings();
    m_entries.reserve(bindings.size());
    for (const auto& b : bindings) {
        if (b.id.isEmpty() || m_entryIndexById.contains(b.id)) continue;
        StagedEntry e;
        e.id = b.id;
        e.category = b.category.trimmed().isEmpty()
                         ? core::ShortcutManager::classifyCategory(b.id, QString(), b.label, b.isPluginAction)
                         : b.category;
        e.label = b.label;
        e.scope = b.scope.trimmed().isEmpty() ? QStringLiteral("Global") : b.scope;
        e.defaultShortcut = b.defaultShortcut;
        e.stagedShortcut = b.currentShortcut;
        m_entryIndexById.insert(e.id, m_entries.size());
        m_entries.append(std::move(e));
    }

    rebuildTree();
    if (m_conflictLabel) m_conflictLabel->setVisible(false);
    updateSelectionButtonStates();
    applyFilters();
}

void KeybindingsSettingsPage::rebuildTree() {
    if (!m_tree) return;
    m_tree->clear();
    m_itemByActionId.clear();

    QHash<QString, QVector<int>> indicesByCat;
    for (int i = 0; i < m_entries.size(); ++i) {
        indicesByCat[m_entries[i].category].append(i);
    }

    QStringList orderedCats = core::ShortcutManager::canonicalCategories();
    for (auto it = indicesByCat.cbegin(); it != indicesByCat.cend(); ++it) {
        if (!orderedCats.contains(it.key())) orderedCats.append(it.key());
    }

    QFont catFont = core::ThemeManager::uiFont();
    catFont.setWeight(QFont::DemiBold);

    for (const QString& cat : orderedCats) {
        const auto idxs = indicesByCat.value(cat);
        if (idxs.isEmpty()) continue;

        auto* catItem = new QTreeWidgetItem(m_tree);
        catItem->setText(kColAction, tr("%1 (%2)").arg(cat).arg(idxs.size()));
        catItem->setFont(kColAction, catFont);
        catItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        catItem->setData(kColAction, kRoleCategoryName, cat);
        catItem->setToolTip(kColAction, tr("Category: %1 (%2 actions)").arg(cat).arg(idxs.size()));

        QVector<int> sortedIdxs = idxs;
        std::sort(sortedIdxs.begin(), sortedIdxs.end(), [this](int a, int b) {
            const bool aAssigned = !m_entries[a].stagedShortcut.isEmpty();
            const bool bAssigned = !m_entries[b].stagedShortcut.isEmpty();
            if (aAssigned != bAssigned) return aAssigned;
            return m_entries[a].label.compare(m_entries[b].label, Qt::CaseInsensitive) < 0;
        });

        for (int idx : sortedIdxs) {
            const auto& e = m_entries[idx];
            auto* rowItem = new QTreeWidgetItem(catItem);
            rowItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            rowItem->setData(kColAction, kRoleActionId, e.id);
            rowItem->setData(kColAction, kRoleCategoryName, e.category);
            rowItem->setData(kColActive, kRoleActionId, e.id);
            m_itemByActionId.insert(e.id, rowItem);
            updateRowVisuals(rowItem, e);
        }
        catItem->setExpanded(true);
    }

    applyRowHeightsForCurrentFont();
    recomputeConflictBadges();
}

void KeybindingsSettingsPage::applyRowHeightsForCurrentFont() {
    if (!m_tree) return;
    const QFont uiF = core::ThemeManager::uiFont();
    const QFontMetrics uiFm(uiF);
    const int rowH = (std::max)(28, uiFm.height() + 10);
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* cat = m_tree->topLevelItem(i);
        if (!cat) continue;
        cat->setSizeHint(kColAction, QSize(0, rowH));
        for (int c = 0; c < cat->childCount(); ++c) {
            if (QTreeWidgetItem* child = cat->child(c)) {
                child->setSizeHint(kColAction, QSize(0, rowH));
            }
        }
    }
}

void KeybindingsSettingsPage::updateRowVisuals(QTreeWidgetItem* item, const StagedEntry& entry) {
    if (!item) return;
    const auto pal = core::ThemeManager::activePalette();
    const QString curStr = entry.stagedShortcut.isEmpty()
                               ? tr("Unassigned")
                               : entry.stagedShortcut.toString(QKeySequence::NativeText);
    const QString defDisplay = entry.defaultShortcut.isEmpty()
                                   ? QString()
                                   : entry.defaultShortcut.toString(QKeySequence::NativeText);
    const QString defTip = defDisplay.isEmpty() ? tr("None") : defDisplay;
    const bool modified = (entry.stagedShortcut != entry.defaultShortcut);

    item->setText(kColAction, entry.label);
    item->setToolTip(kColAction, tr("%1 -> %2 [%3] (Default: %4)")
                                     .arg(entry.category, entry.label, entry.id, defTip));
    item->setText(kColActive, curStr);
    item->setData(kColActive, kRoleKeySequence, QVariant::fromValue(entry.stagedShortcut));
    item->setToolTip(kColActive, tr("Double-click or press Enter to change shortcut for '%1'").arg(entry.label));
    item->setText(kColDefault, defDisplay);
    item->setForeground(kColDefault, QColor(modified ? pal.textHex : pal.mutedTextHex));
    item->setText(kColScope, entry.scope);
    item->setForeground(kColScope, QColor(pal.mutedTextHex));
}

bool KeybindingsSettingsPage::hasOverlappingConflict(const QString& actionId) const {
    const int idx = m_entryIndexById.value(actionId, -1);
    if (idx < 0 || idx >= m_entries.size()) return false;
    const auto& self = m_entries[idx];
    if (self.stagedShortcut.isEmpty()) return false;
    for (int i = 0; i < m_entries.size(); ++i) {
        if (i == idx) continue;
        const auto& other = m_entries[i];
        if (other.stagedShortcut == self.stagedShortcut &&
            core::ShortcutManager::scopesOverlap(self.scope, other.scope)) {
            return true;
        }
    }
    return false;
}

void KeybindingsSettingsPage::recomputeConflictBadges() {
    const auto pal = core::ThemeManager::activePalette();
    for (const auto& e : m_entries) {
        QTreeWidgetItem* item = m_itemByActionId.value(e.id, nullptr);
        if (!item) continue;
        const bool modified = (e.stagedShortcut != e.defaultShortcut);
        const bool conflict = hasOverlappingConflict(e.id);
        QStringList badges;
        if (modified) badges << tr("Modified");
        if (conflict) badges << tr("Conflict");
        item->setText(kColStatus, badges.join(QStringLiteral(", ")));
        if (conflict) {
            item->setForeground(kColStatus, QColor(pal.warningHex));
        } else if (modified) {
            item->setForeground(kColStatus, QColor(pal.accentHex));
        } else {
            item->setForeground(kColStatus, QColor(pal.mutedTextHex));
        }
    }
}

QVector<KeyCaptureConflict> KeybindingsSettingsPage::findStagedConflicts(const QString& excludeActionId,
                                                                         const QKeySequence& seq) const {
    QVector<KeyCaptureConflict> out;
    if (seq.isEmpty()) return out;
    for (const auto& e : m_entries) {
        if (e.id == excludeActionId) continue;
        if (!e.stagedShortcut.isEmpty() && e.stagedShortcut == seq) {
            out.append(KeyCaptureConflict{e.id, e.label, e.category, e.scope});
        }
    }
    return out;
}

void KeybindingsSettingsPage::applyStagedRebind(const QString& actionId,
                                                const QKeySequence& seq,
                                                KeyCaptureDialog::Resolution resolution) {
    const int idx = m_entryIndexById.value(actionId, -1);
    if (idx < 0 || idx >= m_entries.size()) return;

    m_entries[idx].stagedShortcut = seq;
    updateRowVisuals(m_itemByActionId.value(actionId, nullptr), m_entries[idx]);

    QStringList clearedLabels;
    if (!seq.isEmpty() && resolution == KeyCaptureDialog::Resolution::ReplaceConflicting) {
        for (int i = 0; i < m_entries.size(); ++i) {
            if (i == idx) continue;
            if (m_entries[i].stagedShortcut == seq) {
                m_entries[i].stagedShortcut = QKeySequence();
                updateRowVisuals(m_itemByActionId.value(m_entries[i].id, nullptr), m_entries[i]);
                clearedLabels.append(m_entries[i].label);
            }
        }
    }

    recomputeConflictBadges();
    if (m_conflictLabel) {
        if (!clearedLabels.isEmpty()) {
            m_conflictLabel->setText(tr("Reassigned '%1' from '%2' (click Apply to save).")
                                         .arg(seq.toString(QKeySequence::NativeText),
                                              clearedLabels.join(QStringLiteral("', '"))));
            m_conflictLabel->setVisible(true);
        } else if (hasOverlappingConflict(actionId)) {
            m_conflictLabel->setText(tr("Warning: '%1' conflicts with another action in an overlapping scope.")
                                         .arg(seq.toString(QKeySequence::NativeText)));
            m_conflictLabel->setVisible(true);
        } else {
            m_conflictLabel->setVisible(false);
        }
    }
    applyFilters();
}

void KeybindingsSettingsPage::openBindDialogForAction(const QString& actionId) {
    stopWhatKeyCapture();
    const int idx = m_entryIndexById.value(actionId, -1);
    if (idx < 0 || idx >= m_entries.size()) return;
    const auto& entry = m_entries[idx];

    KeyCaptureDialog dlg(
        entry.label, entry.scope, entry.stagedShortcut,
        [this, actionId](const QKeySequence& candidate) {
            return findStagedConflicts(actionId, candidate);
        },
        this);
    if (dlg.exec() == QDialog::Accepted) {
        applyStagedRebind(actionId, dlg.capturedSequence(), dlg.resolution());
    }
}

QTreeWidgetItem* KeybindingsSettingsPage::findActionItem(const QString& actionId) const {
    return m_itemByActionId.value(actionId, nullptr);
}

bool KeybindingsSettingsPage::selectActionById(const QString& actionId) {
    QTreeWidgetItem* item = m_itemByActionId.value(actionId, nullptr);
    if (!item || !m_tree) return false;
    if (item->isHidden()) {
        if (m_filterEdit) m_filterEdit->clear();
        if (m_statusFilterCombo) m_statusFilterCombo->setCurrentIndex(0);
    }
    if (QTreeWidgetItem* parent = item->parent()) parent->setExpanded(true);
    m_tree->setCurrentItem(item);
    m_tree->scrollToItem(item);
    updateSelectionButtonStates();
    return true;
}

QString KeybindingsSettingsPage::selectedActionId() const {
    QTreeWidgetItem* cur = m_tree ? m_tree->currentItem() : nullptr;
    if (!cur || cur->isHidden()) return {};
    return cur->data(kColAction, kRoleActionId).toString();
}

QString KeybindingsSettingsPage::selectedCategoryName() const {
    QTreeWidgetItem* cur = m_tree ? m_tree->currentItem() : nullptr;
    if (!cur || cur->isHidden()) return {};
    return cur->data(kColAction, kRoleCategoryName).toString();
}

int KeybindingsSettingsPage::countModifiedShortcuts(const QString& categoryFilter) const {
    int count = 0;
    for (const auto& e : m_entries) {
        if (!categoryFilter.isEmpty() && e.category != categoryFilter) continue;
        if (e.stagedShortcut != e.defaultShortcut) ++count;
    }
    return count;
}

void KeybindingsSettingsPage::setResetAllConfirmCallbackForTesting(ResetAllConfirmCallback cb) {
    m_resetAllConfirmCb = std::move(cb);
}

std::unique_ptr<QMenu> KeybindingsSettingsPage::createRowContextMenuForTesting(QTreeWidgetItem* item) {
    if (!item) return nullptr;
    const QString actId = item->data(kColAction, kRoleActionId).toString();
    if (actId.isEmpty()) return nullptr;
    const int idx = m_entryIndexById.value(actId, -1);
    if (idx < 0 || idx >= m_entries.size()) return nullptr;
    const auto& entry = m_entries[idx];

    auto menu = std::make_unique<QMenu>(this);
    QAction* changeAct = menu->addAction(tr("Change Shortcut..."));
    changeAct->setObjectName(QStringLiteral("keybindingsCtxChangeShortcut"));
    connect(changeAct, &QAction::triggered, this, [this, actId]() { openBindDialogForAction(actId); });

    QAction* clearAct = menu->addAction(tr("Clear Shortcut"));
    clearAct->setObjectName(QStringLiteral("keybindingsCtxClearShortcut"));
    clearAct->setEnabled(!entry.stagedShortcut.isEmpty());
    connect(clearAct, &QAction::triggered, this, [this, actId]() {
        applyStagedRebind(actId, QKeySequence(), KeyCaptureDialog::Resolution::Save);
    });

    QAction* resetAct = menu->addAction(tr("Reset to Default"));
    resetAct->setObjectName(QStringLiteral("keybindingsCtxResetShortcut"));
    resetAct->setEnabled(entry.stagedShortcut != entry.defaultShortcut);
    connect(resetAct, &QAction::triggered, this, [this, actId]() {
        const int curIdx = m_entryIndexById.value(actId, -1);
        if (curIdx >= 0 && curIdx < m_entries.size()) {
            applyStagedRebind(actId, m_entries[curIdx].defaultShortcut, KeyCaptureDialog::Resolution::KeepBoth);
        }
    });
    return menu;
}

void KeybindingsSettingsPage::updateSelectionButtonStates() {
    const QString actId = selectedActionId();
    const QString catName = selectedCategoryName();
    const int idx = actId.isEmpty() ? -1 : m_entryIndexById.value(actId, -1);
    const bool hasAct = (idx >= 0 && idx < m_entries.size());
    const bool hasBinding = hasAct && !m_entries[idx].stagedShortcut.isEmpty();
    const bool isModified = hasAct && (m_entries[idx].stagedShortcut != m_entries[idx].defaultShortcut);
    const int catModCount = catName.isEmpty() ? 0 : countModifiedShortcuts(catName);
    const int totalModCount = countModifiedShortcuts();

    if (m_bindBtn) m_bindBtn->setEnabled(hasAct);
    if (m_clearBtn) m_clearBtn->setEnabled(hasBinding);
    if (m_resetSelectedBtn) m_resetSelectedBtn->setEnabled(isModified);
    if (m_resetCategoryBtn) {
        m_resetCategoryBtn->setEnabled(catModCount > 0);
        m_resetCategoryBtn->setToolTip(
            !catName.isEmpty()
                ? tr("Reset %1 shortcuts to defaults").arg(catName)
                : tr("Select a category with modified shortcuts to restore defaults"));
    }
    if (m_resetBtn) {
        m_resetBtn->setEnabled(totalModCount > 0);
    }
}

void KeybindingsSettingsPage::clearSelectedShortcut() {
    const QString id = selectedActionId();
    if (id.isEmpty()) return;
    applyStagedRebind(id, QKeySequence(), KeyCaptureDialog::Resolution::Save);
}

void KeybindingsSettingsPage::resetSelectedShortcut() {
    const QString id = selectedActionId();
    const int idx = m_entryIndexById.value(id, -1);
    if (idx < 0 || idx >= m_entries.size()) return;
    applyStagedRebind(id, m_entries[idx].defaultShortcut, KeyCaptureDialog::Resolution::KeepBoth);
}

void KeybindingsSettingsPage::resetSelectedCategory() {
    const QString cat = selectedCategoryName();
    if (cat.isEmpty()) return;
    for (auto& e : m_entries) {
        if (e.category != cat) continue;
        e.stagedShortcut = e.defaultShortcut;
        updateRowVisuals(m_itemByActionId.value(e.id, nullptr), e);
    }
    recomputeConflictBadges();
    if (m_conflictLabel) {
        m_conflictLabel->setText(tr("Staged reset for category '%1' (click Apply to save).").arg(cat));
        m_conflictLabel->setVisible(true);
    }
    applyFilters();
}

void KeybindingsSettingsPage::resetAllShortcuts() {
    stopWhatKeyCapture();
    const int modCount = countModifiedShortcuts();
    if (modCount <= 0) return;
    const QString prompt =
        tr("Reset %n modified shortcut(s) back to built-in defaults?", "", modCount);
    if (m_resetAllConfirmCb) {
        if (!m_resetAllConfirmCb(modCount, prompt)) return;
    } else if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
        const auto ans = QMessageBox::question(
            this, tr("Reset All Shortcuts"), prompt,
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (ans != QMessageBox::Yes) return;
    }

    m_pendingResetToDefaults = true;
    for (auto& e : m_entries) {
        e.stagedShortcut = e.defaultShortcut;
        updateRowVisuals(m_itemByActionId.value(e.id, nullptr), e);
    }
    recomputeConflictBadges();
    if (m_conflictLabel) {
        m_conflictLabel->setText(tr("Staged reset of all shortcuts to defaults (click Apply to save or Cancel to discard)."));
        m_conflictLabel->setVisible(true);
    }
    applyFilters();
}

void KeybindingsSettingsPage::applyPendingChanges() {
    auto& sm = core::ShortcutManager::instance();
    if (m_pendingResetToDefaults) {
        sm.resetAllToDefaults(true);
    }
    // Pass 0: clears; Pass 1: assignments (avoids transient collisions).
    for (int pass = 0; pass < 2; ++pass) {
        const bool applyClears = (pass == 0);
        for (const auto& e : m_entries) {
            if (e.stagedShortcut.isEmpty() != applyClears) continue;
            if (sm.shortcutForAction(e.id) != e.stagedShortcut) {
                sm.setShortcutForAction(e.id, e.stagedShortcut, true);
            }
        }
    }
    m_pendingResetToDefaults = false;

    auto& cfg = core::ConfigManager::instance();
    if (m_leaderKeyCombo) {
        const int idx = m_leaderKeyCombo->currentIndex();
        const QString dataVal =
            (idx >= 0 && m_leaderKeyCombo->itemText(idx) == m_leaderKeyCombo->currentText())
                ? m_leaderKeyCombo->itemData(idx).toString()
                : m_leaderKeyCombo->currentText().trimmed();
        cfg.setLeaderKeyNotation(dataVal.isEmpty() ? QStringLiteral("Space") : dataVal);
    }
    if (m_whatKeyDelaySpin) {
        cfg.setWhatKeyDelayMs(m_whatKeyDelaySpin->value());
    }
}

void KeybindingsSettingsPage::applyFilters() {
    if (!m_tree) return;
    const QString q = m_filterEdit ? m_filterEdit->text().trimmed() : QString();
    const QString statusMode = m_statusFilterCombo
                                   ? m_statusFilterCombo->currentData().toString()
                                   : QStringLiteral("all");

    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* catItem = m_tree->topLevelItem(i);
        if (!catItem) continue;
        int visibleChildren = 0;
        for (int c = 0; c < catItem->childCount(); ++c) {
            QTreeWidgetItem* child = catItem->child(c);
            const QString id = child->data(kColAction, kRoleActionId).toString();
            const int idx = m_entryIndexById.value(id, -1);
            if (idx < 0 || idx >= m_entries.size()) continue;
            const auto& e = m_entries[idx];

            bool stateOk = true;
            if (statusMode == QLatin1String("assigned")) {
                stateOk = !e.stagedShortcut.isEmpty();
            } else if (statusMode == QLatin1String("modified")) {
                stateOk = (e.stagedShortcut != e.defaultShortcut);
            } else if (statusMode == QLatin1String("conflicts")) {
                stateOk = hasOverlappingConflict(e.id);
            } else if (statusMode == QLatin1String("unbound")) {
                stateOk = e.stagedShortcut.isEmpty();
            }

            bool textOk = q.isEmpty();
            if (!textOk) {
                const QString curStr = e.stagedShortcut.toString(QKeySequence::NativeText);
                const QString defStr = e.defaultShortcut.toString(QKeySequence::NativeText);
                textOk = e.label.contains(q, Qt::CaseInsensitive) ||
                         e.id.contains(q, Qt::CaseInsensitive) ||
                         e.category.contains(q, Qt::CaseInsensitive) ||
                         e.scope.contains(q, Qt::CaseInsensitive) ||
                         curStr.contains(q, Qt::CaseInsensitive) ||
                         defStr.contains(q, Qt::CaseInsensitive);
            }

            const bool show = stateOk && textOk;
            child->setHidden(!show);
            if (show) ++visibleChildren;
        }
        catItem->setHidden(visibleChildren == 0);
        if (visibleChildren > 0 && (!q.isEmpty() || statusMode != QLatin1String("all"))) {
            catItem->setExpanded(true);
        }
    }
    updateSelectionButtonStates();
}

}  // namespace gridlock::ui
