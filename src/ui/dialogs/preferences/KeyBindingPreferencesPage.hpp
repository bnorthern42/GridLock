/**
 * @file KeyBindingPreferencesPage.hpp
 * @brief Preferences -> Keybindings -> Which-Key hierarchical tree editor and 15-preference page.
 */

#pragma once

#include "AddKeyBindingDialog.hpp"
#include "KeyBindingTreeModel.hpp"
#include "../../../core/keybindings/KeyBindingManager.hpp"
#include "../../../core/keybindings/KeyBindingTrie.hpp"

#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTreeView;

namespace gridlock::ui {

class KeySequenceDispatcher;

/**
 * @class KeyBindingPreferencesPage
 * @brief Staged Preferences page mounted as nested child `Which-Key` under `Keybindings`.
 *
 * Edits a cloned `KeyBindingTrie` and `WhichKeyPreferences` struct so clicking Cancel discards
 * every mutation cleanly and clicking OK / Apply commits atomically to `KeyBindingManager`,
 * `ConfigManager`, `KeySequenceDispatcher`, and `WhichKeyPopup`.
 */
class KeyBindingPreferencesPage : public QWidget {
  Q_OBJECT

 public:
  explicit KeyBindingPreferencesPage(QWidget* parent = nullptr,
                                     core::keybindings::KeyBindingManager* managerOverride = nullptr,
                                     KeySequenceDispatcher* dispatcherOverride = nullptr);

  void applySettings();
  void revertChanges();
  void reloadStyle();
  void setDispatcher(KeySequenceDispatcher* dispatcher);

  [[nodiscard]] bool isDirty() const noexcept { return m_dirty; }
  [[nodiscard]] int stagedPopupDelayMs() const noexcept { return m_stagedPrefs.popupDelayMs; }
  void setPopupDelayMsFromSync(int delayMs);

  [[nodiscard]] core::keybindings::KeyBindingTrie& stagedTrie() noexcept { return m_stagedTrie; }
  [[nodiscard]] const core::keybindings::KeyBindingTrie& stagedTrie() const noexcept { return m_stagedTrie; }
  [[nodiscard]] const core::keybindings::WhichKeyPreferences& stagedPreferences() const noexcept {
    return m_stagedPrefs;
  }

  /// @brief Applies a completed `AddKeyBindingDialog::ResultSpec` into the staged trie (also used by tests).
  bool applyDialogSpec(AddKeyBindingDialog::Mode mode,
                       const AddKeyBindingDialog::ResultSpec& spec,
                       QString* outMessage = nullptr);

  /// @brief Programmatic import/export helpers (invoked by toolbar buttons and headless tests).
  bool importFromFilePath(const QString& filePath);
  bool exportToFilePath(const QString& filePath) const;

  using ConfirmCallback = std::function<bool(const QString& title, const QString& prompt)>;
  void setConfirmCallbackForTesting(ConfirmCallback cb) { m_confirmCb = std::move(cb); }

  // Widget accessors for PreferencesDialog sync & headless tests
  [[nodiscard]] QTabWidget* tabs() const noexcept { return m_tabs; }
  [[nodiscard]] QTreeView* hierarchyTree() const noexcept { return m_treeView; }
  [[nodiscard]] KeyBindingTreeModel* treeModel() const noexcept { return m_treeModel; }
  [[nodiscard]] KeyBindingFilterProxyModel* filterProxy() const noexcept { return m_proxyModel; }
  [[nodiscard]] QLineEdit* searchEdit() const noexcept { return m_searchEdit; }
  [[nodiscard]] QLabel* statusBanner() const noexcept { return m_statusBanner; }
  [[nodiscard]] QSpinBox* popupDelaySpin() const noexcept { return m_popupDelaySpin; }
  [[nodiscard]] QSpinBox* sequenceTimeoutSpin() const noexcept { return m_sequenceTimeoutSpin; }
  [[nodiscard]] QCheckBox* allowInfiniteTimeoutCheck() const noexcept { return m_allowInfiniteTimeoutCheck; }

 signals:
  void popupDelayChanged(int delayMs);

 private:
  void buildHierarchyTab(QWidget* tab);
  void buildBehaviorTab(QWidget* tab);
  void syncBehaviorControlsFromStagedPrefs();
  void showBanner(const QString& message, bool isWarning);
  void clearBanner();
  void updateSelectionButtons();
  void refreshUnresolvedCommandNotice();
  [[nodiscard]] QString selectedNodeId() const;
  [[nodiscard]] QString selectedParentForNewChild() const;
  [[nodiscard]] bool confirmAction(const QString& title, const QString& prompt);

  void openAddOrEditDialog(AddKeyBindingDialog::Mode mode, const QString& editingNodeId = QString());
  void onRemoveSelected();
  void onDuplicateSelected();
  void onResetToDefaults();
  void onImportClicked();
  void onExportClicked();

  core::keybindings::KeyBindingManager* m_manager = nullptr;
  QPointer<KeySequenceDispatcher> m_dispatcher;
  core::keybindings::KeyBindingTrie m_stagedTrie;
  core::keybindings::WhichKeyPreferences m_stagedPrefs;
  bool m_dirty = false;
  ConfirmCallback m_confirmCb;

  QTabWidget* m_tabs = nullptr;
  QWidget* m_hierarchyTab = nullptr;
  QWidget* m_behaviorTab = nullptr;

  // Hierarchy tab widgets
  QPushButton* m_addLeaderBtn = nullptr;
  QPushButton* m_addCategoryBtn = nullptr;
  QPushButton* m_addActionBtn = nullptr;
  QPushButton* m_recordSeqBtn = nullptr;
  QPushButton* m_editBtn = nullptr;
  QPushButton* m_removeBtn = nullptr;
  QPushButton* m_duplicateBtn = nullptr;
  QPushButton* m_resetBtn = nullptr;
  QPushButton* m_expandAllBtn = nullptr;
  QPushButton* m_collapseAllBtn = nullptr;
  QPushButton* m_importBtn = nullptr;
  QPushButton* m_exportBtn = nullptr;
  QLineEdit* m_searchEdit = nullptr;
  QLabel* m_statusBanner = nullptr;
  QTreeView* m_treeView = nullptr;
  KeyBindingTreeModel* m_treeModel = nullptr;
  KeyBindingFilterProxyModel* m_proxyModel = nullptr;

  // Behavior & Defaults tab widgets (all 15 preferences + 2 policies)
  QCheckBox* m_enableWhichKeyCheck = nullptr;
  QSpinBox* m_popupDelaySpin = nullptr;
  QSpinBox* m_sequenceTimeoutSpin = nullptr;
  QCheckBox* m_allowInfiniteTimeoutCheck = nullptr;
  QCheckBox* m_showCategoryIndicatorsCheck = nullptr;
  QCheckBox* m_showActionDescriptionsCheck = nullptr;
  QCheckBox* m_showCurrentSequenceCheck = nullptr;
  QCheckBox* m_showBreadcrumbsCheck = nullptr;
  QCheckBox* m_sortAlphabeticallyCheck = nullptr;
  QCheckBox* m_caseSensitiveCheck = nullptr;
  QCheckBox* m_allowModifierOnlyLeadersCheck = nullptr;
  QCheckBox* m_allowMultipleLeadersCheck = nullptr;
  QCheckBox* m_cancelOnFocusLossCheck = nullptr;
  QCheckBox* m_conflictDetectionCheck = nullptr;
  QCheckBox* m_allowContextSpecificCheck = nullptr;
  QComboBox* m_invalidKeyPolicyCombo = nullptr;
  QComboBox* m_ambiguousPrefixPolicyCombo = nullptr;
};

}  // namespace gridlock::ui
