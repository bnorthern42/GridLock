/**
 * @file KeybindingsSettingsPage.cpp
 * @brief Implementation of KeybindingsSettingsPage searchable shortcut table and conflict resolution.
 */

#include "KeybindingsSettingsPage.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ShortcutManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QComboBox>
#include <QCoreApplication>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QSpinBox>
#include <QVBoxLayout>

namespace gridlock::ui {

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

    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(8);
    m_filterEdit = new QLineEdit(this);
    m_filterEdit->setObjectName(QStringLiteral("keybindingsFilterEdit"));
    m_filterEdit->setPlaceholderText(tr("Filter actions, categories, or shortcuts..."));
    m_filterEdit->setClearButtonEnabled(true);
    m_filterEdit->setToolTip(tr("Filter keyboard shortcuts by category, action title, or key sequence"));
    topRow->addWidget(m_filterEdit, 1);

    m_clearBtn = new QPushButton(tr("Clear Shortcut"), this);
    m_clearBtn->setObjectName(QStringLiteral("keybindingsClearShortcutBtn"));
    m_clearBtn->setToolTip(tr("Unassign the keyboard shortcut for the selected action"));
    m_clearBtn->setEnabled(false);
    topRow->addWidget(m_clearBtn);

    m_resetBtn = new QPushButton(tr("Reset Defaults"), this);
    m_resetBtn->setObjectName(QStringLiteral("keybindingsResetDefaultsBtn"));
    m_resetBtn->setToolTip(tr("Restore all keyboard shortcuts to their built-in defaults"));
    topRow->addWidget(m_resetBtn);
    layout->addLayout(topRow);

    auto* chordRow = new QHBoxLayout();
    chordRow->setSpacing(10);
    m_leaderKeyCombo = new QComboBox(this);
    m_leaderKeyCombo->setObjectName(QStringLiteral("leaderKeyCombo"));
    m_leaderKeyCombo->setEditable(true);
    m_leaderKeyCombo->addItem(tr("Space (SPC)"), QStringLiteral("Space"));
    m_leaderKeyCombo->addItem(tr("Backslash (\\)"), QStringLiteral("\\"));
    m_leaderKeyCombo->addItem(tr("Comma (,)"), QStringLiteral(","));
    const QString curLeader = gridlock::core::ConfigManager::instance().leaderKeyNotation();
    const int leaderIdx = m_leaderKeyCombo->findData(curLeader);
    if (leaderIdx >= 0) m_leaderKeyCombo->setCurrentIndex(leaderIdx);
    else m_leaderKeyCombo->setEditText(curLeader);

    m_whichKeyDelaySpin = new QSpinBox(this);
    m_whichKeyDelaySpin->setObjectName(QStringLiteral("whichKeyDelaySpin"));
    m_whichKeyDelaySpin->setRange(50, 3000);
    m_whichKeyDelaySpin->setSingleStep(50);
    m_whichKeyDelaySpin->setSuffix(tr(" ms"));
    m_whichKeyDelaySpin->setValue(gridlock::core::ConfigManager::instance().whichKeyDelayMs());

    chordRow->addWidget(new QLabel(tr("Vim <leader> Key:"), this));
    chordRow->addWidget(m_leaderKeyCombo);
    chordRow->addSpacing(12);
    chordRow->addWidget(new QLabel(tr("Which-Key Popup Delay:"), this));
    chordRow->addWidget(m_whichKeyDelaySpin);
    chordRow->addStretch(1);
    layout->addLayout(chordRow);

    m_conflictLabel = new QLabel(this);
    m_conflictLabel->setObjectName(QStringLiteral("keybindingsConflictLabel"));
    m_conflictLabel->setWordWrap(true);
    m_conflictLabel->setProperty("role", QStringLiteral("warning"));
    m_conflictLabel->setVisible(false);
    layout->addWidget(m_conflictLabel);

    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFontMetrics uiFm(uiF);
    const int rowH = (std::max)(38, uiFm.height() + 20);
    const int shortcutColW = (std::max)(200, uiFm.horizontalAdvance(QStringLiteral("Ctrl+Alt+Shift+Backspace")) + 44);

    m_table = new QTableWidget(0, 3, this);
    m_table->setObjectName(QStringLiteral("keybindingsTable"));
    m_table->setHorizontalHeaderLabels({tr("Category"), tr("Action"), tr("Shortcut")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_table->setAlternatingRowColors(true);
    m_table->setWordWrap(false);
    m_table->setTextElideMode(Qt::ElideRight);
    m_table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(rowH);
    m_table->verticalHeader()->setMinimumSectionSize(rowH);
    m_table->horizontalHeader()->setMinimumSectionSize(115);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Interactive);
    m_table->setColumnWidth(2, shortcutColW);
    auto* delegate = new ShortcutItemDelegate(m_table);
    m_table->setItemDelegateForColumn(2, delegate);
    layout->addWidget(m_table, 1);

    connect(delegate, &ShortcutItemDelegate::shortcutAssigned, this,
            [this](const QString& actionId, const QKeySequence& seq) {
                if (!m_table || !m_conflictLabel) return;
                m_pendingShortcuts.insert(actionId, seq);
                if (seq.isEmpty()) { m_conflictLabel->setVisible(false); return; }
                QStringList reassignedFrom;
                for (int r = 0; r < m_table->rowCount(); ++r) {
                    QTableWidgetItem* actItem = m_table->item(r, 1);
                    QTableWidgetItem* seqItem = m_table->item(r, 2);
                    if (!actItem || !seqItem) continue;
                    const QString otherId = seqItem->data(Qt::UserRole).toString();
                    if (otherId == actionId) continue;
                    if (seqItem->data(Qt::UserRole + 1).value<QKeySequence>() == seq) {
                        seqItem->setData(Qt::UserRole + 1, QVariant::fromValue(QKeySequence()));
                        seqItem->setText(tr("Unassigned"));
                        m_pendingShortcuts.insert(otherId, QKeySequence());
                        reassignedFrom.append(actItem->text());
                    }
                }
                if (!reassignedFrom.isEmpty()) {
                    m_conflictLabel->setText(tr("Reassigned '%1' from '%2'.").arg(
                        seq.toString(QKeySequence::NativeText), reassignedFrom.join(QStringLiteral("', '"))));
                    m_conflictLabel->setVisible(true);
                } else {
                    m_conflictLabel->setVisible(false);
                }
            });
    connect(m_filterEdit, &QLineEdit::textChanged, this, &KeybindingsSettingsPage::filterRows);
    connect(m_table, &QTableWidget::cellClicked, this, [this](int row, int col) {
        if (col != 2) return;
        for (auto* ed : m_table->viewport()->findChildren<KeySequenceRecorderWidget*>()) {
            if (ed && ed->isVisible()) return;
        }
        if (QTableWidgetItem* it = m_table->item(row, 2); it && (it->flags() & Qt::ItemIsEditable)) {
            m_table->editItem(it);
        }
    });
    connect(m_table->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex& cur, const QModelIndex&) {
                if (m_clearBtn) m_clearBtn->setEnabled(cur.isValid());
            });
    connect(m_clearBtn, &QPushButton::clicked, this, &KeybindingsSettingsPage::clearSelectedShortcut);
    connect(m_resetBtn, &QPushButton::clicked, this, [this]() {
        if (!m_table) return;
        m_pendingResetToDefaults = true;
        m_pendingShortcuts.clear();
        QHash<QString, QKeySequence> defaultsById;
        for (const auto& b : gridlock::core::ShortcutManager::instance().registeredBindings()) {
            defaultsById.insert(b.id, b.defaultShortcut);
        }
        for (int row = 0; row < m_table->rowCount(); ++row) {
            QTableWidgetItem* seqItem = m_table->item(row, 2);
            if (!seqItem) continue;
            const QString id = seqItem->data(Qt::UserRole).toString();
            const QKeySequence defSeq = defaultsById.value(id);
            seqItem->setData(Qt::UserRole + 1, QVariant::fromValue(defSeq));
            seqItem->setText(defSeq.isEmpty() ? tr("Unassigned") : defSeq.toString(QKeySequence::NativeText));
        }
        if (m_conflictLabel) m_conflictLabel->setVisible(false);
    });
    refreshBindings();
}

void KeybindingsSettingsPage::refreshBindings() {
    m_pendingResetToDefaults = false;
    m_pendingShortcuts.clear();
    auto& sm = gridlock::core::ShortcutManager::instance();
    sm.syncMenuActionsFromMainWindow();
    const auto& bindings = sm.registeredBindings();
    m_table->setCurrentCell(-1, -1);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    m_table->setRowCount(bindings.size());
    for (int row = 0; row < bindings.size(); ++row) {
        const auto& b = bindings[row];
        auto* catItem = new QTableWidgetItem(b.category);
        catItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        catItem->setToolTip(tr("Category: %1").arg(b.category));
        auto* actItem = new QTableWidgetItem(b.label);
        actItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        actItem->setData(Qt::UserRole, b.id);
        const QString defStr = b.defaultShortcut.isEmpty() ? tr("Unassigned") : b.defaultShortcut.toString(QKeySequence::NativeText);
        actItem->setToolTip(tr("%1 -> %2 (Default: %3)").arg(b.category, b.label, defStr));
        const QString curStr = b.currentShortcut.isEmpty() ? tr("Unassigned") : b.currentShortcut.toString(QKeySequence::NativeText);
        auto* seqItem = new QTableWidgetItem(curStr);
        seqItem->setFlags(!b.id.isEmpty() ? (Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable)
                                          : (Qt::ItemIsEnabled | Qt::ItemIsSelectable));
        seqItem->setData(Qt::UserRole, b.id);
        seqItem->setData(Qt::UserRole + 1, QVariant::fromValue(b.currentShortcut));
        seqItem->setToolTip(tr("Click to edit shortcut for '%1' (Default: %2)").arg(b.label, defStr));
        m_table->setItem(row, 0, catItem);
        m_table->setItem(row, 1, actItem);
        m_table->setItem(row, 2, seqItem);
        m_table->setRowHeight(row, m_table->verticalHeader()->defaultSectionSize());
    }
    m_table->resizeColumnToContents(0);
    if (m_conflictLabel) m_conflictLabel->setVisible(false);
    if (m_clearBtn) m_clearBtn->setEnabled(false);
    if (m_filterEdit && !m_filterEdit->text().isEmpty()) filterRows(m_filterEdit->text());
}

void KeybindingsSettingsPage::clearSelectedShortcut() {
    const int row = m_table ? m_table->currentRow() : -1;
    if (row < 0 || m_table->isRowHidden(row)) return;
    QTableWidgetItem* seqItem = m_table->item(row, 2);
    if (!seqItem) return;
    seqItem->setData(Qt::UserRole + 1, QVariant::fromValue(QKeySequence()));
    seqItem->setText(tr("Unassigned"));
    if (const QString actionId = seqItem->data(Qt::UserRole).toString(); !actionId.isEmpty()) {
        m_pendingShortcuts.insert(actionId, QKeySequence());
    }
}

void KeybindingsSettingsPage::applyPendingChanges() {
    if (!m_table) return;
    auto& sm = gridlock::core::ShortcutManager::instance();
    if (m_pendingResetToDefaults) {
        sm.resetAllToDefaults(true);
    }
    // Apply staged clears before non-empty assignments to avoid transient collisions.
    for (int pass = 0; pass < 2; ++pass) {
        const bool applyClears = (pass == 0);
        if (m_pendingResetToDefaults) {
            for (auto it = m_pendingShortcuts.cbegin(); it != m_pendingShortcuts.cend(); ++it) {
                if (it.value().isEmpty() != applyClears) continue;
                if (sm.shortcutForAction(it.key()) != it.value()) {
                    sm.setShortcutForAction(it.key(), it.value(), true);
                }
            }
        } else {
            for (int row = 0; row < m_table->rowCount(); ++row) {
                QTableWidgetItem* actItem = m_table->item(row, 1);
                QTableWidgetItem* seqItem = m_table->item(row, 2);
                if (!actItem || !seqItem) continue;
                const QString id = actItem->data(Qt::UserRole).toString();
                const QKeySequence seq = seqItem->data(Qt::UserRole + 1).value<QKeySequence>();
                if (seq.isEmpty() != applyClears) continue;
                if (sm.shortcutForAction(id) != seq) {
                    sm.setShortcutForAction(id, seq, true);
                }
            }
        }
    }
    m_pendingResetToDefaults = false;
    m_pendingShortcuts.clear();

    auto& cfg = gridlock::core::ConfigManager::instance();
    if (m_leaderKeyCombo) {
        const int idx = m_leaderKeyCombo->currentIndex();
        const QString dataVal = (idx >= 0 && m_leaderKeyCombo->itemText(idx) == m_leaderKeyCombo->currentText())
                                    ? m_leaderKeyCombo->itemData(idx).toString()
                                    : m_leaderKeyCombo->currentText().trimmed();
        cfg.setLeaderKeyNotation(dataVal.isEmpty() ? QStringLiteral("Space") : dataVal);
    }
    if (m_whichKeyDelaySpin) {
        cfg.setWhichKeyDelayMs(m_whichKeyDelaySpin->value());
    }
}

void KeybindingsSettingsPage::filterRows(const QString& query) {
    if (!m_table) return;
    const QString q = query.trimmed();
    for (int row = 0; row < m_table->rowCount(); ++row) {
        if (q.isEmpty()) { m_table->setRowHidden(row, false); continue; }
        const QString cat = m_table->item(row, 0) ? m_table->item(row, 0)->text() : QString();
        const QString act = m_table->item(row, 1) ? m_table->item(row, 1)->text() : QString();
        const QString seq = m_table->item(row, 2) ? m_table->item(row, 2)->text() : QString();
        const bool match = cat.contains(q, Qt::CaseInsensitive) || act.contains(q, Qt::CaseInsensitive) ||
                           seq.contains(q, Qt::CaseInsensitive);
        m_table->setRowHidden(row, !match);
    }
}

}  // namespace gridlock::ui
