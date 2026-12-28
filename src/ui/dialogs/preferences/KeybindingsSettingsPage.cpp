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
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QItemSelectionModel>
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

bool isModifierOnlyKey(int key) {
    return key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt ||
           key == Qt::Key_Meta || key == Qt::Key_AltGr || key == Qt::Key_unknown;
}

QKeySequence sequenceFromStrokes(const std::vector<QKeyCombination>& strokes) {
    switch (strokes.size()) {
        case 0: return QKeySequence();
        case 1: return QKeySequence(strokes[0]);
        case 2: return QKeySequence(strokes[0], strokes[1]);
        case 3: return QKeySequence(strokes[0], strokes[1], strokes[2]);
        default: return QKeySequence(strokes[0], strokes[1], strokes[2], strokes[3]);
    }
}

}  // namespace

KeybindingsSettingsPage::KeybindingsSettingsPage(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 16, 20, 24);
    layout->setSpacing(10);

    auto* heading = new QLabel(tr("<b>Keyboard Shortcuts</b>"), this);
    heading->setObjectName(QStringLiteral("heading"));
    layout->addWidget(heading);

    auto* separator = new QLabel(this);
    separator->setFixedHeight(1);
    separator->setObjectName(QStringLiteral("separator"));
    layout->addWidget(separator);

    // Row 1: Search bar + state filter + What-Key (Find by Key).
    auto* searchRow = new QHBoxLayout();
    searchRow->setSpacing(8);
    m_filterEdit = new QLineEdit(this);
    m_filterEdit->setObjectName(QStringLiteral("keybindingsFilterEdit"));
    m_filterEdit->setAccessibleName(tr("Filter keyboard shortcuts"));
    m_filterEdit->setPlaceholderText(tr("Filter by action, ID, category, or key sequence..."));
    m_filterEdit->setClearButtonEnabled(true);
    m_filterEdit->setToolTip(tr("Filter keyboard shortcuts by category, action title, action ID, or key sequence"));
    searchRow->addWidget(m_filterEdit, 1);

    m_statusFilterCombo = new QComboBox(this);
    m_statusFilterCombo->setObjectName(QStringLiteral("keybindingsStatusFilterCombo"));
    m_statusFilterCombo->setAccessibleName(tr("Filter shortcuts by state"));
    m_statusFilterCombo->addItem(tr("All"), QStringLiteral("all"));
    m_statusFilterCombo->addItem(tr("Modified"), QStringLiteral("modified"));
    m_statusFilterCombo->addItem(tr("Conflicts"), QStringLiteral("conflicts"));
    m_statusFilterCombo->addItem(tr("Unbound"), QStringLiteral("unbound"));
    m_statusFilterCombo->setToolTip(tr("Show all actions or narrow to Modified, Conflicts, or Unbound"));
    searchRow->addWidget(m_statusFilterCombo);

    m_whatKeyBtn = new QPushButton(tr("Find by Key..."), this);
    m_whatKeyBtn->setObjectName(QStringLiteral("prefsKeybindWhatKeyBtn"));
    m_whatKeyBtn->setAccessibleName(tr("Find action by pressing a key"));
    m_whatKeyBtn->setToolTip(tr("What-Key mode: press any key combination or chord to see what it triggers"));
    m_whatKeyBtn->setCheckable(true);
    searchRow->addWidget(m_whatKeyBtn);
    layout->addLayout(searchRow);

    // Row 2: Action editing & reset controls.
    auto* actionRow = new QHBoxLayout();
    actionRow->setSpacing(6);
    m_bindBtn = new QPushButton(tr("Bind / Edit..."), this);
    m_bindBtn->setObjectName(QStringLiteral("keybindingsBindBtn"));
    m_bindBtn->setAccessibleName(tr("Bind or edit shortcut for selected action"));
    m_bindBtn->setToolTip(tr("Open interactive key capture dialog for the selected action"));
    m_bindBtn->setEnabled(false);
    actionRow->addWidget(m_bindBtn);

    m_clearBtn = new QPushButton(tr("Clear Shortcut"), this);
    m_clearBtn->setObjectName(QStringLiteral("keybindingsClearShortcutBtn"));
    m_clearBtn->setAccessibleName(tr("Clear shortcut for selected action"));
    m_clearBtn->setToolTip(tr("Unassign the keyboard shortcut for the selected action"));
    m_clearBtn->setEnabled(false);
    actionRow->addWidget(m_clearBtn);

    m_resetSelectedBtn = new QPushButton(tr("Reset Selected"), this);
    m_resetSelectedBtn->setObjectName(QStringLiteral("keybindingsResetSelectedBtn"));
    m_resetSelectedBtn->setAccessibleName(tr("Reset selected action to default shortcut"));
    m_resetSelectedBtn->setToolTip(tr("Restore the selected action to its built-in default binding"));
    m_resetSelectedBtn->setEnabled(false);
    actionRow->addWidget(m_resetSelectedBtn);

    m_resetCategoryBtn = new QPushButton(tr("Reset Category"), this);
    m_resetCategoryBtn->setObjectName(QStringLiteral("keybindingsResetCategoryBtn"));
    m_resetCategoryBtn->setAccessibleName(tr("Reset selected category to default shortcuts"));
    m_resetCategoryBtn->setToolTip(tr("Restore all actions in the selected category to their defaults"));
    m_resetCategoryBtn->setEnabled(false);
    actionRow->addWidget(m_resetCategoryBtn);

    actionRow->addStretch(1);

    m_resetBtn = new QPushButton(tr("Reset All"), this);
    m_resetBtn->setObjectName(QStringLiteral("keybindingsResetDefaultsBtn"));
    m_resetBtn->setAccessibleName(tr("Reset all keyboard shortcuts to defaults"));
    m_resetBtn->setToolTip(tr("Stage restoring all keyboard shortcuts to their built-in defaults (Apply to save)"));
    actionRow->addWidget(m_resetBtn);
    layout->addLayout(actionRow);

    // Row 3: Vim leader & What-Key popup delay.
    auto* chordRow = new QHBoxLayout();
    chordRow->setSpacing(10);
    m_leaderKeyCombo = new QComboBox(this);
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

    m_whatKeyDelaySpin = new QSpinBox(this);
    m_whatKeyDelaySpin->setObjectName(QStringLiteral("whatKeyDelaySpin"));
    m_whatKeyDelaySpin->setAccessibleName(tr("What-Key popup delay in milliseconds"));
    m_whatKeyDelaySpin->setRange(50, 3000);
    m_whatKeyDelaySpin->setSingleStep(50);
    m_whatKeyDelaySpin->setSuffix(tr(" ms"));
    m_whatKeyDelaySpin->setValue(core::ConfigManager::instance().whatKeyDelayMs());

    chordRow->addWidget(new QLabel(tr("Vim <leader> Key:"), this));
    chordRow->addWidget(m_leaderKeyCombo);
    chordRow->addSpacing(12);
    chordRow->addWidget(new QLabel(tr("What-Key Popup Delay:"), this));
    chordRow->addWidget(m_whatKeyDelaySpin);
    chordRow->addStretch(1);
    layout->addLayout(chordRow);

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
    layout->addWidget(m_tree, 1);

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
    connect(m_tree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem*, QTreeWidgetItem*) { updateSelectionButtonStates(); });

    refreshBindings();
}

KeybindingsSettingsPage::~KeybindingsSettingsPage() {
    stopWhatKeyCapture();
}

void KeybindingsSettingsPage::hideEvent(QHideEvent* event) {
    stopWhatKeyCapture();
    QWidget::hideEvent(event);
}

void KeybindingsSettingsPage::startWhatKeyCapture() {
    if (!m_whatKeySuspend) {
        m_whatKeySuspend = std::make_unique<core::ShortcutManager::ScopedCaptureSuspend>();
    }
    if (!m_whatKeyFilterInstalled && qApp) {
        qApp->installEventFilter(this);
        m_whatKeyFilterInstalled = true;
    }
    m_whatKeyCapturing = true;
    m_whatKeyStrokes.clear();
    m_whatKeyCapturedSeq = QKeySequence();
    m_whatKeyMatchedActionIds.clear();

    if (m_whatKeyBtn && !m_whatKeyBtn->isChecked()) {
        const QSignalBlocker sb(m_whatKeyBtn);
        m_whatKeyBtn->setChecked(true);
    }
    if (m_whatKeySeqLabel) {
        m_whatKeySeqLabel->setText(tr("<b>What-Key Active:</b> Press any key combination or chord (Esc to cancel)..."));
    }
    if (m_whatKeyDiagLabel) {
        m_whatKeyDiagLabel->setText(tr("Global shortcuts are paused while capturing so pressed keys will not execute."));
    }
    if (m_whatKeyMatchesLabel) {
        m_whatKeyMatchesLabel->clear();
    }
    if (m_whatKeyJumpBtn) m_whatKeyJumpBtn->setEnabled(false);
    if (m_whatKeyRebindBtn) m_whatKeyRebindBtn->setEnabled(false);
    if (m_whatKeyClearBtn) m_whatKeyClearBtn->setEnabled(false);
    if (m_whatKeyPanel) {
        m_whatKeyPanel->setVisible(true);
        m_whatKeyPanel->setFocus();
    }
}

void KeybindingsSettingsPage::stopWhatKeyCapture() {
    m_whatKeyCapturing = false;
    m_whatKeyStrokes.clear();
    if (m_whatKeyFilterInstalled && qApp) {
        qApp->removeEventFilter(this);
        m_whatKeyFilterInstalled = false;
    }
    m_whatKeySuspend.reset();
    if (m_whatKeyBtn && m_whatKeyBtn->isChecked()) {
        const QSignalBlocker sb(m_whatKeyBtn);
        m_whatKeyBtn->setChecked(false);
    }
    if (m_whatKeyPanel) {
        m_whatKeyPanel->setVisible(false);
    }
}

bool KeybindingsSettingsPage::isPrefixOfAnyChord(const QKeySequence& prefix) const {
    if (prefix.isEmpty() || prefix.count() >= 4) return false;
    for (const auto& e : m_entries) {
        if (e.stagedShortcut.count() > prefix.count() &&
            e.stagedShortcut.matches(prefix) == QKeySequence::PartialMatch) {
            return true;
        }
    }
    return false;
}

void KeybindingsSettingsPage::handleWhatKeyEvent(QKeyEvent* event) {
    if (!event || !m_whatKeyCapturing) return;
    const int key = event->key();
    const Qt::KeyboardModifiers mods =
        event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);

    if (isModifierOnlyKey(key)) {
        event->accept();
        return;
    }
    if (key == Qt::Key_Escape && mods == Qt::NoModifier) {
        event->accept();
        stopWhatKeyCapture();
        return;
    }

    const QKeyCombination comb(mods, static_cast<Qt::Key>(key));
    if (!m_whatKeyStrokes.empty() && m_whatKeyStrokes.size() < 4 &&
        isPrefixOfAnyChord(sequenceFromStrokes(m_whatKeyStrokes))) {
        m_whatKeyStrokes.push_back(comb);
    } else {
        m_whatKeyStrokes.clear();
        m_whatKeyStrokes.push_back(comb);
    }

    m_whatKeyCapturedSeq = sequenceFromStrokes(m_whatKeyStrokes);
    updateWhatKeyMatchesDisplay(m_whatKeyCapturedSeq, KeyCaptureDialog::formatKeyDiagnostic(event));
    event->accept();
}

void KeybindingsSettingsPage::updateWhatKeyMatchesDisplay(const QKeySequence& seq,
                                                          const QString& diagText) {
    m_whatKeyMatchedActionIds.clear();
    const QString seqStr = seq.isEmpty() ? tr("(none)") : seq.toString(QKeySequence::NativeText);
    const bool isChordPrefix = isPrefixOfAnyChord(seq);

    if (m_whatKeySeqLabel) {
        m_whatKeySeqLabel->setText(
            isChordPrefix
                ? tr("<b>Captured:</b> %1 <i>(chord prefix - press next stroke or inspect matches below)</i>")
                      .arg(seqStr.toHtmlEscaped())
                : tr("<b>Captured:</b> %1").arg(seqStr.toHtmlEscaped()));
    }
    if (m_whatKeyDiagLabel) m_whatKeyDiagLabel->setText(diagText);

    QVector<StagedEntry> matches;
    if (!seq.isEmpty()) {
        for (const auto& e : m_entries) {
            if (!e.stagedShortcut.isEmpty() && e.stagedShortcut == seq) {
                matches.append(e);
                m_whatKeyMatchedActionIds.append(e.id);
            }
        }
    }

    if (m_whatKeyMatchesLabel) {
        if (matches.isEmpty()) {
            m_whatKeyMatchesLabel->setText(tr("No action is currently bound to '%1'.").arg(seqStr));
        } else if (matches.size() == 1) {
            const auto& m = matches.first();
            m_whatKeyMatchesLabel->setText(
                tr("Bound to: <b>%1</b> (%2, Scope: %3)")
                    .arg(m.label.toHtmlEscaped(), m.category.toHtmlEscaped(), m.scope.toHtmlEscaped()));
        } else {
            bool overlapping = false;
            for (int i = 0; i < matches.size() && !overlapping; ++i) {
                for (int j = i + 1; j < matches.size(); ++j) {
                    if (core::ShortcutManager::scopesOverlap(matches[i].scope, matches[j].scope)) {
                        overlapping = true;
                        break;
                    }
                }
            }
            QStringList items;
            for (const auto& m : matches) {
                items.append(tr("%1 (%2, %3)").arg(m.label, m.category, m.scope));
            }
            m_whatKeyMatchesLabel->setText(
                overlapping
                    ? tr("<b>CONFLICT (%1 overlapping bindings):</b> %2")
                          .arg(matches.size())
                          .arg(items.join(QStringLiteral("; ")).toHtmlEscaped())
                    : tr("<b>Shared across distinct scopes (%1):</b> %2")
                          .arg(matches.size())
                          .arg(items.join(QStringLiteral("; ")).toHtmlEscaped()));
        }
    }

    const bool hasMatch = !m_whatKeyMatchedActionIds.isEmpty();
    if (m_whatKeyJumpBtn) m_whatKeyJumpBtn->setEnabled(hasMatch);
    if (m_whatKeyRebindBtn) m_whatKeyRebindBtn->setEnabled(hasMatch);
    if (m_whatKeyClearBtn) m_whatKeyClearBtn->setEnabled(hasMatch);
}

bool KeybindingsSettingsPage::eventFilter(QObject* watched, QEvent* event) {
    if (m_whatKeyCapturing && event) {
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (event->type() == QEvent::KeyPress) {
            // Allow clicking the What-Key action buttons via Space/Return if they hold focus?
            // No: while capturing, capture every non-button key cleanly; Escape exits capture.
            handleWhatKeyEvent(static_cast<QKeyEvent*>(event));
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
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

    recomputeConflictBadges();
}

void KeybindingsSettingsPage::updateRowVisuals(QTreeWidgetItem* item, const StagedEntry& entry) {
    if (!item) return;
    const QString curStr = entry.stagedShortcut.isEmpty()
                               ? tr("Unassigned")
                               : entry.stagedShortcut.toString(QKeySequence::NativeText);
    const QString defStr = entry.defaultShortcut.isEmpty()
                               ? tr("Unassigned")
                               : entry.defaultShortcut.toString(QKeySequence::NativeText);
    const bool modified = (entry.stagedShortcut != entry.defaultShortcut);

    item->setText(kColAction, modified ? (QStringLiteral("* ") + entry.label) : entry.label);
    item->setToolTip(kColAction, tr("%1 -> %2 [%3] (Default: %4)")
                                     .arg(entry.category, entry.label, entry.id, defStr));
    item->setText(kColActive, curStr);
    item->setData(kColActive, kRoleKeySequence, QVariant::fromValue(entry.stagedShortcut));
    item->setToolTip(kColActive, tr("Double-click or press 'Bind / Edit...' to rebind '%1'").arg(entry.label));
    item->setText(kColDefault, defStr);
    item->setText(kColScope, entry.scope);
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
    for (const auto& e : m_entries) {
        QTreeWidgetItem* item = m_itemByActionId.value(e.id, nullptr);
        if (!item) continue;
        const bool modified = (e.stagedShortcut != e.defaultShortcut);
        const bool conflict = hasOverlappingConflict(e.id);
        QStringList badges;
        if (modified) badges << tr("* Modified");
        if (conflict) badges << tr("! Conflict");
        item->setText(kColStatus, badges.join(QStringLiteral(", ")));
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

void KeybindingsSettingsPage::updateSelectionButtonStates() {
    const QString actId = selectedActionId();
    const QString catName = selectedCategoryName();
    const bool hasAct = !actId.isEmpty();
    if (m_bindBtn) m_bindBtn->setEnabled(hasAct);
    if (m_clearBtn) m_clearBtn->setEnabled(hasAct);
    if (m_resetSelectedBtn) m_resetSelectedBtn->setEnabled(hasAct);
    if (m_resetCategoryBtn) m_resetCategoryBtn->setEnabled(!catName.isEmpty());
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
            if (statusMode == QLatin1String("modified")) {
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
