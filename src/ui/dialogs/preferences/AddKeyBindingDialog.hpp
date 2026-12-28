/**
 * @file AddKeyBindingDialog.hpp
 * @brief Modal dialog for adding, recording, or editing Leader, Category, and Action nodes
 *        inside GridLock's hierarchical KeyBindingTrie with live conflict detection and
 *        5 ambiguous-prefix resolution choices.
 */

#pragma once

#include "KeySequenceRecorder.hpp"
#include "../../../core/keybindings/KeyBindingManager.hpp"
#include "../../../core/keybindings/KeyBindingTrie.hpp"

#include <QDialog>
#include <QString>
#include <QVector>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;

namespace gridlock::ui {

class KeySequenceDispatcher;

/**
 * @class AddKeyBindingDialog
 * @brief Add/Edit dialog for hierarchical keybindings with read-only inherited prefix preview,
 *        searchable command catalog (including Lua & C99 plugins), Editor Emacs notes, and
 *        all 5 ambiguous-prefix resolution policies.
 */
class AddKeyBindingDialog : public QDialog {
  Q_OBJECT

 public:
  enum class Mode {
    AddLeader,
    AddCategory,
    AddAction,
    RecordSequence,
    EditNode,
  };

  struct ResultSpec {
    core::keybindings::KeyBindingNode node;
    core::keybindings::KeySequence fullSequence;
    QString parentNodeId;
    core::keybindings::AmbiguousPrefixPolicy resolutionPolicy =
        core::keybindings::AmbiguousPrefixPolicy::ConvertToCategoryAndReassign;
    core::keybindings::KeyStroke reassignedChildStroke;
    bool useAutomaticPrefixInsertion = false;
  };

  AddKeyBindingDialog(Mode mode,
                      const core::keybindings::KeyBindingTrie* stagedTrie,
                      const core::keybindings::WhichKeyPreferences* stagedPrefs,
                      core::keybindings::KeyBindingManager* manager,
                      const QString& initialParentNodeId = QString(),
                      const QString& editingNodeId = QString(),
                      KeySequenceDispatcher* dispatcher = nullptr,
                      QWidget* parent = nullptr);

  [[nodiscard]] ResultSpec resultSpec() const;
  [[nodiscard]] const core::keybindings::ConflictReport& lastConflict() const noexcept {
    return m_lastConflict;
  }

  void reloadStyle();

  // Accessors for deterministic headless UI testing
  [[nodiscard]] QComboBox* parentCombo() const noexcept { return m_parentCombo; }
  [[nodiscard]] QLineEdit* inheritedPrefixEdit() const noexcept { return m_inheritedPrefixEdit; }
  [[nodiscard]] KeySequenceRecorder* keyRecorder() const noexcept { return m_keyRecorder; }
  [[nodiscard]] QLineEdit* fullSequenceEdit() const noexcept { return m_fullSequenceEdit; }
  [[nodiscard]] QLineEdit* displayNameEdit() const noexcept { return m_displayNameEdit; }
  [[nodiscard]] QLineEdit* actionSearchEdit() const noexcept { return m_actionSearchEdit; }
  [[nodiscard]] QComboBox* actionCombo() const noexcept { return m_actionCombo; }
  [[nodiscard]] QLineEdit* descriptionEdit() const noexcept { return m_descriptionEdit; }
  [[nodiscard]] QComboBox* contextCombo() const noexcept { return m_contextCombo; }
  [[nodiscard]] QLabel* emacsNoteLabel() const noexcept { return m_emacsNoteLabel; }
  [[nodiscard]] QCheckBox* enabledCheck() const noexcept { return m_enabledCheck; }
  [[nodiscard]] QLabel* conflictBanner() const noexcept { return m_conflictBanner; }
  [[nodiscard]] QFrame* resolutionPanel() const noexcept { return m_resolutionPanel; }
  [[nodiscard]] QComboBox* resolutionCombo() const noexcept { return m_resolutionCombo; }
  [[nodiscard]] QPushButton* okButton() const noexcept { return m_okBtn; }

 private:
  void populateParentCombo(const QString& selectParentId);
  void populateActionCombo(const QString& filterText, const QString& preserveActionId = QString());
  void populateFromEditingNode();
  void refreshDerivedFieldsAndConflicts();
  void updateEmacsHelperNote(const core::keybindings::KeySequence& fullSeq);
  [[nodiscard]] core::keybindings::KeySequence selectedParentPrefix() const;
  [[nodiscard]] core::keybindings::KeySequence computeFullSequence() const;
  [[nodiscard]] core::keybindings::KeyBindingNodeType effectiveNodeType() const noexcept;
  [[nodiscard]] bool isActionMode() const noexcept;
  [[nodiscard]] bool isCaseSensitive() const noexcept;

  Mode m_mode = Mode::AddAction;
  const core::keybindings::KeyBindingTrie* m_trie = nullptr;
  const core::keybindings::WhichKeyPreferences* m_prefs = nullptr;
  core::keybindings::KeyBindingManager* m_manager = nullptr;
  QString m_editingNodeId;
  core::keybindings::KeyBindingNodeType m_editingNodeType = core::keybindings::KeyBindingNodeType::Action;
  bool m_displayNameUserEdited = false;

  QVector<core::keybindings::CommandDescriptor> m_allCommands;
  core::keybindings::ConflictReport m_lastConflict;

  QComboBox* m_parentCombo = nullptr;
  QLineEdit* m_inheritedPrefixEdit = nullptr;
  KeySequenceRecorder* m_keyRecorder = nullptr;
  QLineEdit* m_fullSequenceEdit = nullptr;
  QLineEdit* m_displayNameEdit = nullptr;
  QLabel* m_actionRowLabel = nullptr;
  QWidget* m_actionContainer = nullptr;
  QLineEdit* m_actionSearchEdit = nullptr;
  QComboBox* m_actionCombo = nullptr;
  QLineEdit* m_descriptionEdit = nullptr;
  QComboBox* m_contextCombo = nullptr;
  QLabel* m_emacsNoteLabel = nullptr;
  QCheckBox* m_enabledCheck = nullptr;
  QLabel* m_conflictBanner = nullptr;
  QFrame* m_resolutionPanel = nullptr;
  QComboBox* m_resolutionCombo = nullptr;
  QLineEdit* m_reassignKeyEdit = nullptr;
  QPushButton* m_okBtn = nullptr;
  QPushButton* m_cancelBtn = nullptr;
};

}  // namespace gridlock::ui
