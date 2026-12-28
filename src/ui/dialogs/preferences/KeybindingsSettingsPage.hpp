/**
 * @file KeybindingsSettingsPage.hpp
 * @brief Declarations of KeySequenceRecorderWidget, ShortcutItemDelegate, and categorized
 *        What-Key KeybindingsSettingsPage.
 */

#pragma once

#include "KeyCaptureDialog.hpp"
#include "../../../core/managers/ShortcutManager.hpp"

#include <QFrame>
#include <QHash>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTreeWidget>
#include <QVector>
#include <QWidget>

#include <functional>
#include <memory>
#include <vector>

class QComboBox;
class QSpinBox;

namespace gridlock::ui {

/**
 * @class KeySequenceRecorderWidget
 * @brief Opaque, vertically centered inline shortcut recorder for direct cell editing.
 */
class KeySequenceRecorderWidget : public QFrame {
    Q_OBJECT

public:
    explicit KeySequenceRecorderWidget(QWidget* parent = nullptr);

    QKeySequence keySequence() const { return m_sequence; }
    void setKeySequence(const QKeySequence& seq);
    QLabel* displayLabel() const { return m_label; }
    QToolButton* clearButton() const { return m_clearBtn; }

signals:
    void keySequenceChanged(const QKeySequence& seq);
    void editingFinished();
    void editingCancelled();

protected:
    bool event(QEvent* ev) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void refreshDisplay();

    QKeySequence m_sequence;
    QLabel* m_label = nullptr;
    QToolButton* m_clearBtn = nullptr;
};

/**
 * @class ShortcutItemDelegate
 * @brief Paints rounded keycap shortcut badges and opens KeySequenceRecorderWidget on demand.
 */
class ShortcutItemDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    explicit ShortcutItemDelegate(QObject* parent = nullptr);

    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override;
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                          const QModelIndex& index) const override;
    void setEditorData(QWidget* editor, const QModelIndex& index) const override;
    void setModelData(QWidget* editor, QAbstractItemModel* model,
                      const QModelIndex& index) const override;
    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option,
                              const QModelIndex& index) const override;

signals:
    void shortcutAssigned(const QString& actionId, const QKeySequence& sequence);
};

/**
 * @class KeybindingsSettingsPage
 * @brief Categorized, searchable shortcut customization page with interactive What-Key lookup,
 *        KeyCaptureDialog conflict resolution, and per-action/category/all resets.
 */
class KeybindingsSettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit KeybindingsSettingsPage(QWidget* parent = nullptr);
    ~KeybindingsSettingsPage() override;

    void refreshBindings();
    void applyPendingChanges();

    [[nodiscard]] QLineEdit* filterEdit() const { return m_filterEdit; }
    [[nodiscard]] QComboBox* statusFilterCombo() const { return m_statusFilterCombo; }
    [[nodiscard]] QTreeWidget* tree() const { return m_tree; }
    [[nodiscard]] QPushButton* whatKeyButton() const { return m_whatKeyBtn; }
    [[nodiscard]] QPushButton* bindButton() const { return m_bindBtn; }
    [[nodiscard]] QPushButton* clearShortcutButton() const { return m_clearBtn; }
    [[nodiscard]] QPushButton* resetSelectedButton() const { return m_resetSelectedBtn; }
    [[nodiscard]] QPushButton* resetCategoryButton() const { return m_resetCategoryBtn; }
    [[nodiscard]] QPushButton* resetDefaultsButton() const { return m_resetBtn; }
    [[nodiscard]] QToolButton* advancedToggleButton() const { return m_advancedToggleBtn; }
    [[nodiscard]] QFrame* advancedDrawer() const { return m_advancedDrawer; }
    [[nodiscard]] QLabel* conflictLabel() const { return m_conflictLabel; }
    [[nodiscard]] QFrame* whatKeyPanel() const { return m_whatKeyPanel; }
    [[nodiscard]] bool isWhatKeyCaptureActive() const noexcept { return m_whatKeyCapturing; }

    using ResetAllConfirmCallback = std::function<bool(int modifiedCount, const QString& prompt)>;
    void setResetAllConfirmCallbackForTesting(ResetAllConfirmCallback cb);
    [[nodiscard]] std::unique_ptr<QMenu> createRowContextMenuForTesting(QTreeWidgetItem* item);

    void startWhatKeyCapture();
    void stopWhatKeyCapture();
    void handleWhatKeyEvent(QKeyEvent* event);

    [[nodiscard]] QVector<KeyCaptureConflict> findStagedConflicts(const QString& excludeActionId,
                                                                  const QKeySequence& seq) const;
    void applyStagedRebind(const QString& actionId,
                           const QKeySequence& seq,
                           KeyCaptureDialog::Resolution resolution);
    void openBindDialogForAction(const QString& actionId);
    bool selectActionById(const QString& actionId);
    [[nodiscard]] QTreeWidgetItem* findActionItem(const QString& actionId) const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private slots:
    void applyFilters();
    void clearSelectedShortcut();
    void resetSelectedShortcut();
    void resetSelectedCategory();
    void resetAllShortcuts();

private:
    struct StagedEntry {
        QString id;
        QString category;
        QString label;
        QString scope;
        QKeySequence defaultShortcut;
        QKeySequence stagedShortcut;
    };

    void rebuildTree();
    void updateRowVisuals(QTreeWidgetItem* item, const StagedEntry& entry);
    void recomputeConflictBadges();
    void updateSelectionButtonStates();
    void applyRowHeightsForCurrentFont();
    void updateWhatKeyMatchesDisplay(const QKeySequence& seq, const QString& diagText);
    [[nodiscard]] QString selectedActionId() const;
    [[nodiscard]] QString selectedCategoryName() const;
    [[nodiscard]] int countModifiedShortcuts(const QString& categoryFilter = QString()) const;
    [[nodiscard]] bool hasOverlappingConflict(const QString& actionId) const;
    [[nodiscard]] bool isPrefixOfAnyChord(const QKeySequence& prefix) const;

    QLineEdit* m_filterEdit = nullptr;
    QComboBox* m_statusFilterCombo = nullptr;
    QPushButton* m_whatKeyBtn = nullptr;
    QPushButton* m_bindBtn = nullptr;
    QPushButton* m_clearBtn = nullptr;
    QPushButton* m_resetSelectedBtn = nullptr;
    QPushButton* m_resetCategoryBtn = nullptr;
    QPushButton* m_resetBtn = nullptr;
    QToolButton* m_advancedToggleBtn = nullptr;
    QFrame* m_advancedDrawer = nullptr;
    QComboBox* m_leaderKeyCombo = nullptr;
    QSpinBox* m_whatKeyDelaySpin = nullptr;
    ResetAllConfirmCallback m_resetAllConfirmCb;

    QFrame* m_whatKeyPanel = nullptr;
    QLabel* m_whatKeySeqLabel = nullptr;
    QLabel* m_whatKeyDiagLabel = nullptr;
    QLabel* m_whatKeyMatchesLabel = nullptr;
    QPushButton* m_whatKeyJumpBtn = nullptr;
    QPushButton* m_whatKeyRebindBtn = nullptr;
    QPushButton* m_whatKeyClearBtn = nullptr;
    QPushButton* m_whatKeyCloseBtn = nullptr;

    QLabel* m_conflictLabel = nullptr;
    QTreeWidget* m_tree = nullptr;

    QVector<StagedEntry> m_entries;
    QHash<QString, int> m_entryIndexById;
    QHash<QString, QTreeWidgetItem*> m_itemByActionId;
    bool m_pendingResetToDefaults = false;

    bool m_whatKeyCapturing = false;
    bool m_whatKeyFilterInstalled = false;
    std::unique_ptr<core::ShortcutManager::ScopedCaptureSuspend> m_whatKeySuspend;
    std::vector<QKeyCombination> m_whatKeyStrokes;
    QKeySequence m_whatKeyCapturedSeq;
    QStringList m_whatKeyMatchedActionIds;
};

}  // namespace gridlock::ui
