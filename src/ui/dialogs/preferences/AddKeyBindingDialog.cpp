/**
 * @file AddKeyBindingDialog.cpp
 * @brief Implementation of AddKeyBindingDialog with inherited prefix preview, searchable
 *        command catalog (built-in + Lua/C99 plugins), Editor Emacs guidance, and 5 conflict policies.
 */

#include "AddKeyBindingDialog.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace gridlock::ui {

namespace {

using core::keybindings::AmbiguousPrefixPolicy;
using core::keybindings::ConflictKind;
using core::keybindings::ConflictReport;
using core::keybindings::KeyBindingNode;
using core::keybindings::KeyBindingNodeType;
using core::keybindings::KeyBindingTrie;
using core::keybindings::KeySequence;
using core::keybindings::KeyStroke;

bool isEmacsExemptChordRoot(const KeySequence& seq) noexcept {
  if (seq.empty()) return false;
  const KeyStroke& first = seq.front();
  if (first.isModifierOnly) return false;
  const Qt::KeyboardModifiers mods = KeyStroke::normalizeModifiers(first.modifiers);
  if (mods != Qt::ControlModifier) return false;
  return first.key == Qt::Key_K || first.key == Qt::Key_A || first.key == Qt::Key_Y;
}

QStringList standardContexts() {
  return {
      QStringLiteral("Global"),
      QStringLiteral("Editor"),
      QStringLiteral("Editor Normal"),
      QStringLiteral("Editor Emacs"),
      QStringLiteral("Editor Org"),
      QStringLiteral("Debugger"),
      QStringLiteral("Disassembly"),
      QStringLiteral("Terminal"),
  };
}

}  // namespace

AddKeyBindingDialog::AddKeyBindingDialog(Mode mode,
                                         const core::keybindings::KeyBindingTrie* stagedTrie,
                                         const core::keybindings::WhichKeyPreferences* stagedPrefs,
                                         core::keybindings::KeyBindingManager* manager,
                                         const QString& initialParentNodeId,
                                         const QString& editingNodeId,
                                         KeySequenceDispatcher* dispatcher,
                                         QWidget* parent)
    : QDialog(parent),
      m_mode(mode),
      m_trie(stagedTrie),
      m_prefs(stagedPrefs),
      m_manager(manager),
      m_editingNodeId(editingNodeId) {
  setObjectName(QStringLiteral("addKeyBindingDialog"));
  setModal(true);
  setMinimumWidth(560);

  if (m_mode == Mode::EditNode && m_trie && !m_editingNodeId.isEmpty()) {
    if (const KeyBindingNode* existing = m_trie->findById(m_editingNodeId)) {
      m_editingNodeType = existing->type;
    }
  }

  switch (m_mode) {
    case Mode::AddLeader: setWindowTitle(tr("Add Leader Key")); break;
    case Mode::AddCategory: setWindowTitle(tr("Add Category")); break;
    case Mode::AddAction: setWindowTitle(tr("Add Keybinding Action")); break;
    case Mode::RecordSequence: setWindowTitle(tr("Record Key Sequence")); break;
    case Mode::EditNode: setWindowTitle(tr("Edit Keybinding")); break;
  }
  setAccessibleName(windowTitle());

  if (m_manager) {
    m_allCommands = m_manager->availableCommands();
  }

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(18, 16, 18, 16);
  root->setSpacing(12);

  auto* form = new QFormLayout();
  form->setSpacing(10);
  form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

  m_parentCombo = new QComboBox(this);
  m_parentCombo->setObjectName(QStringLiteral("addKeyBindingParentCombo"));
  m_parentCombo->setAccessibleName(tr("Parent category"));
  form->addRow(tr("Parent category:"), m_parentCombo);

  m_inheritedPrefixEdit = new QLineEdit(this);
  m_inheritedPrefixEdit->setObjectName(QStringLiteral("addKeyBindingInheritedPrefixEdit"));
  m_inheritedPrefixEdit->setAccessibleName(tr("Inherited key prefix"));
  m_inheritedPrefixEdit->setReadOnly(true);
  form->addRow(tr("Inherited prefix:"), m_inheritedPrefixEdit);

  m_keyRecorder = new KeySequenceRecorder(this);
  m_keyRecorder->setObjectName(QStringLiteral("addKeyBindingKeyRecorder"));
  m_keyRecorder->setCaseSensitive(isCaseSensitive());
  m_keyRecorder->setAllowModifierOnly(!m_prefs || m_prefs->allowModifierOnlyLeaders);
  m_keyRecorder->setSingleStrokeOnly(m_mode == Mode::AddLeader || m_mode == Mode::AddCategory ||
                                     (m_mode == Mode::EditNode && !isActionMode()));
  m_keyRecorder->setDispatcher(dispatcher);
  form->addRow(m_mode == Mode::RecordSequence ? tr("Key sequence:") : tr("Key:"), m_keyRecorder);

  m_fullSequenceEdit = new QLineEdit(this);
  m_fullSequenceEdit->setObjectName(QStringLiteral("addKeyBindingFullSequenceEdit"));
  m_fullSequenceEdit->setAccessibleName(tr("Full key sequence preview"));
  m_fullSequenceEdit->setReadOnly(true);
  form->addRow(tr("Full sequence:"), m_fullSequenceEdit);

  m_displayNameEdit = new QLineEdit(this);
  m_displayNameEdit->setObjectName(QStringLiteral("addKeyBindingDisplayNameEdit"));
  m_displayNameEdit->setAccessibleName(tr("Display name"));
  m_displayNameEdit->setPlaceholderText(
      isActionMode() ? tr("e.g. Toggle Breakpoint")
                     : (effectiveNodeType() == KeyBindingNodeType::Leader ? tr("e.g. Main Leader")
                                                                          : tr("e.g. +Debugging")));
  form->addRow(tr("Display name:"), m_displayNameEdit);

  m_actionContainer = new QWidget(this);
  auto* actLay = new QVBoxLayout(m_actionContainer);
  actLay->setContentsMargins(0, 0, 0, 0);
  actLay->setSpacing(6);

  m_actionSearchEdit = new QLineEdit(m_actionContainer);
  m_actionSearchEdit->setObjectName(QStringLiteral("addKeyBindingActionSearchEdit"));
  m_actionSearchEdit->setAccessibleName(tr("Filter available commands"));
  m_actionSearchEdit->setPlaceholderText(tr("Search built-in and plugin commands..."));
  m_actionSearchEdit->setClearButtonEnabled(true);
  actLay->addWidget(m_actionSearchEdit);

  m_actionCombo = new QComboBox(m_actionContainer);
  m_actionCombo->setObjectName(QStringLiteral("addKeyBindingActionCombo"));
  m_actionCombo->setAccessibleName(tr("Assigned command action"));
  m_actionCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_actionCombo->setMinimumContentsLength(24);
  actLay->addWidget(m_actionCombo);

  m_actionRowLabel = new QLabel(tr("Action:"), this);
  m_actionRowLabel->setBuddy(m_actionCombo);
  form->addRow(m_actionRowLabel, m_actionContainer);

  m_descriptionEdit = new QLineEdit(this);
  m_descriptionEdit->setObjectName(QStringLiteral("addKeyBindingDescriptionEdit"));
  m_descriptionEdit->setAccessibleName(tr("Description"));
  m_descriptionEdit->setPlaceholderText(tr("Optional short description shown in Which-Key popup"));
  form->addRow(tr("Description:"), m_descriptionEdit);

  m_contextCombo = new QComboBox(this);
  m_contextCombo->setObjectName(QStringLiteral("addKeyBindingContextCombo"));
  m_contextCombo->setAccessibleName(tr("Activation context"));
  for (const QString& ctx : standardContexts()) {
    m_contextCombo->addItem(ctx, ctx);
  }
  form->addRow(tr("Context:"), m_contextCombo);

  m_emacsNoteLabel = new QLabel(this);
  m_emacsNoteLabel->setObjectName(QStringLiteral("addKeyBindingEmacsNoteLabel"));
  m_emacsNoteLabel->setWordWrap(true);
  m_emacsNoteLabel->setVisible(false);
  form->addRow(QString(), m_emacsNoteLabel);

  m_enabledCheck = new QCheckBox(tr("Enabled"), this);
  m_enabledCheck->setObjectName(QStringLiteral("addKeyBindingEnabledCheck"));
  m_enabledCheck->setAccessibleName(tr("Enable this keybinding"));
  m_enabledCheck->setChecked(true);
  form->addRow(QString(), m_enabledCheck);

  root->addLayout(form);

  m_conflictBanner = new QLabel(this);
  m_conflictBanner->setObjectName(QStringLiteral("addKeyBindingConflictBanner"));
  m_conflictBanner->setWordWrap(true);
  m_conflictBanner->setVisible(false);
  root->addWidget(m_conflictBanner);

  m_resolutionPanel = new QFrame(this);
  m_resolutionPanel->setObjectName(QStringLiteral("addKeyBindingResolutionPanel"));
  m_resolutionPanel->setVisible(false);
  auto* resLay = new QFormLayout(m_resolutionPanel);
  resLay->setContentsMargins(10, 8, 10, 8);
  resLay->setSpacing(8);

  m_resolutionCombo = new QComboBox(m_resolutionPanel);
  m_resolutionCombo->setObjectName(QStringLiteral("addKeyBindingResolutionCombo"));
  m_resolutionCombo->setAccessibleName(tr("Ambiguous prefix conflict resolution"));
  m_resolutionCombo->addItem(tr("Convert existing action into category & reassign"),
                             static_cast<int>(AmbiguousPrefixPolicy::ConvertToCategoryAndReassign));
  m_resolutionCombo->addItem(tr("Execute existing action on timeout"),
                             static_cast<int>(AmbiguousPrefixPolicy::ExecuteOnTimeout));
  m_resolutionCombo->addItem(tr("Execute existing action with Enter"),
                             static_cast<int>(AmbiguousPrefixPolicy::ExecuteOnEnter));
  m_resolutionCombo->addItem(tr("Replace existing binding"),
                             static_cast<int>(AmbiguousPrefixPolicy::ReplaceExisting));
  m_resolutionCombo->addItem(tr("Cancel"),
                             static_cast<int>(AmbiguousPrefixPolicy::CancelRegistration));
  const AmbiguousPrefixPolicy defPol =
      m_prefs ? m_prefs->ambiguousPrefixPolicy : AmbiguousPrefixPolicy::ConvertToCategoryAndReassign;
  const int defPolIdx = m_resolutionCombo->findData(static_cast<int>(defPol));
  if (defPolIdx >= 0) m_resolutionCombo->setCurrentIndex(defPolIdx);
  resLay->addRow(tr("Resolution:"), m_resolutionCombo);

  m_reassignKeyEdit = new QLineEdit(m_resolutionPanel);
  m_reassignKeyEdit->setObjectName(QStringLiteral("addKeyBindingReassignKeyEdit"));
  m_reassignKeyEdit->setAccessibleName(tr("Optional child key for reassigned action"));
  m_reassignKeyEdit->setPlaceholderText(tr("Optional child key (leave empty to auto-pick)"));
  resLay->addRow(tr("Reassign key:"), m_reassignKeyEdit);

  root->addWidget(m_resolutionPanel);

  auto* btnRow = new QHBoxLayout();
  btnRow->addStretch(1);
  m_cancelBtn = new QPushButton(tr("Cancel"), this);
  m_cancelBtn->setObjectName(QStringLiteral("addKeyBindingCancelBtn"));
  m_cancelBtn->setAccessibleName(tr("Cancel keybinding changes"));
  m_cancelBtn->setAutoDefault(false);
  connect(m_cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
  btnRow->addWidget(m_cancelBtn);

  m_okBtn = new QPushButton(m_mode == Mode::EditNode ? tr("Save Changes") : tr("Add Binding"), this);
  m_okBtn->setObjectName(QStringLiteral("addKeyBindingOkBtn"));
  m_okBtn->setAccessibleName(m_okBtn->text());
  m_okBtn->setAutoDefault(false);
  connect(m_okBtn, &QPushButton::clicked, this, &QDialog::accept);
  btnRow->addWidget(m_okBtn);
  root->addLayout(btnRow);

  populateParentCombo(initialParentNodeId);
  populateActionCombo(QString());

  if (m_mode == Mode::AddLeader || m_mode == Mode::RecordSequence) {
    m_parentCombo->setCurrentIndex(0);
    m_parentCombo->setEnabled(false);
  }
  const bool showAction = isActionMode();
  m_actionRowLabel->setVisible(showAction);
  m_actionContainer->setVisible(showAction);
  m_actionSearchEdit->setEnabled(showAction);
  m_actionCombo->setEnabled(showAction);

  if (m_mode == Mode::EditNode) {
    populateFromEditingNode();
  } else if (m_mode == Mode::RecordSequence) {
    m_keyRecorder->startRecording();
  }

  connect(m_parentCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    refreshDerivedFieldsAndConflicts();
  });
  connect(m_keyRecorder, &KeySequenceRecorder::sequenceChanged, this, [this](const KeySequence&) {
    refreshDerivedFieldsAndConflicts();
  });
  connect(m_displayNameEdit, &QLineEdit::textEdited, this, [this](const QString&) {
    m_displayNameUserEdited = !m_displayNameEdit->text().trimmed().isEmpty();
  });
  connect(m_actionSearchEdit, &QLineEdit::textChanged, this, [this](const QString& q) {
    const QString keepId = m_actionCombo ? m_actionCombo->currentData().toString() : QString();
    populateActionCombo(q, keepId);
  });
  connect(m_actionCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
    if (!m_displayNameUserEdited && idx >= 0) {
      const QString actId = m_actionCombo->itemData(idx).toString();
      for (const auto& cmd : m_allCommands) {
        if (cmd.id == actId) {
          m_displayNameEdit->setText(cmd.label);
          if (m_descriptionEdit->text().trimmed().isEmpty() && !cmd.description.trimmed().isEmpty()) {
            m_descriptionEdit->setText(cmd.description);
          }
          break;
        }
      }
    }
    refreshDerivedFieldsAndConflicts();
  });
  connect(m_contextCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    refreshDerivedFieldsAndConflicts();
  });
  connect(m_resolutionCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    refreshDerivedFieldsAndConflicts();
  });

  reloadStyle();
  refreshDerivedFieldsAndConflicts();
}

bool AddKeyBindingDialog::isActionMode() const noexcept {
  if (m_mode == Mode::EditNode) return m_editingNodeType == KeyBindingNodeType::Action;
  return m_mode == Mode::AddAction || m_mode == Mode::RecordSequence;
}

KeyBindingNodeType AddKeyBindingDialog::effectiveNodeType() const noexcept {
  switch (m_mode) {
    case Mode::AddLeader: return KeyBindingNodeType::Leader;
    case Mode::AddCategory: return KeyBindingNodeType::Category;
    case Mode::AddAction:
    case Mode::RecordSequence: return KeyBindingNodeType::Action;
    case Mode::EditNode: return m_editingNodeType;
  }
  return KeyBindingNodeType::Action;
}

bool AddKeyBindingDialog::isCaseSensitive() const noexcept {
  return m_prefs ? m_prefs->caseSensitiveKeybindings : true;
}

void AddKeyBindingDialog::populateParentCombo(const QString& selectParentId) {
  if (!m_parentCombo) return;
  const QSignalBlocker blocker(m_parentCombo);
  m_parentCombo->clear();
  m_parentCombo->addItem(tr("(Top Level / Root)"), QString());

  if (m_trie && m_trie->root()) {
    const KeyBindingNode* editingNode =
        (!m_editingNodeId.isEmpty() ? m_trie->findById(m_editingNodeId) : nullptr);
    const bool cs = isCaseSensitive();
    std::function<void(const KeyBindingNode*)> walk = [&](const KeyBindingNode* n) {
      if (!n) return;
      for (const auto& ch : n->children) {
        if (!ch) continue;
        if (ch->type != KeyBindingNodeType::Action) {
          const bool forbidden = (editingNode && (ch.get() == editingNode || editingNode->isAncestorOf(ch.get())));
          if (!forbidden) {
            const QString label = QStringLiteral("%1  (%2)")
                                      .arg(ch->breadcrumbPath(QStringLiteral(" -> "), cs),
                                           core::keybindings::formatKeySequenceDisplay(ch->fullSequence(), cs));
            m_parentCombo->addItem(label, ch->id);
          }
          walk(ch.get());
        }
      }
    };
    walk(m_trie->root());
  }

  if (!selectParentId.trimmed().isEmpty()) {
    const int idx = m_parentCombo->findData(selectParentId.trimmed());
    if (idx >= 0) m_parentCombo->setCurrentIndex(idx);
  }
}

void AddKeyBindingDialog::populateActionCombo(const QString& filterText, const QString& preserveActionId) {
  if (!m_actionCombo) return;
  const QSignalBlocker blocker(m_actionCombo);
  m_actionCombo->clear();

  const QString q = filterText.trimmed().toLower();
  int restoreIdx = -1;
  for (const auto& cmd : m_allCommands) {
    if (!q.isEmpty()) {
      const bool hit = cmd.id.toLower().contains(q) || cmd.label.toLower().contains(q) ||
                       cmd.category.toLower().contains(q) || cmd.description.toLower().contains(q) ||
                       cmd.source.toLower().contains(q);
      if (!hit) continue;
    }
    QString text = QStringLiteral("%1 (%2)").arg(cmd.label, cmd.id);
    if (cmd.isPlugin) {
      text += QStringLiteral(" [%1]").arg(cmd.source.isEmpty() ? tr("Plugin") : cmd.source);
    }
    const int row = m_actionCombo->count();
    m_actionCombo->addItem(text, cmd.id);
    m_actionCombo->setItemData(row, cmd.description.isEmpty() ? text : cmd.description, Qt::ToolTipRole);
    if (!preserveActionId.isEmpty() && cmd.id == preserveActionId) {
      restoreIdx = row;
    }
  }
  if (!preserveActionId.isEmpty() && restoreIdx < 0 && q.isEmpty()) {
    restoreIdx = m_actionCombo->count();
    m_actionCombo->addItem(QStringLiteral("%1 [Unresolved]").arg(preserveActionId), preserveActionId);
  }
  if (restoreIdx >= 0) {
    m_actionCombo->setCurrentIndex(restoreIdx);
  } else if (m_actionCombo->count() > 0) {
    m_actionCombo->setCurrentIndex(0);
  }
}

void AddKeyBindingDialog::populateFromEditingNode() {
  if (!m_trie || m_editingNodeId.isEmpty()) return;
  const KeyBindingNode* node = m_trie->findById(m_editingNodeId);
  if (!node) return;

  const QString parentId = (node->parent && !node->parent->isVirtualRoot()) ? node->parent->id : QString();
  const int pIdx = m_parentCombo->findData(parentId);
  if (pIdx >= 0) m_parentCombo->setCurrentIndex(pIdx);

  if (node->stroke.isValid()) {
    m_keyRecorder->setSequence({node->stroke});
  }
  m_displayNameEdit->setText(node->displayName);
  m_displayNameUserEdited = !node->displayName.trimmed().isEmpty();
  m_descriptionEdit->setText(node->description);
  m_enabledCheck->setChecked(node->enabled);

  const QString ctx = KeyBindingTrie::normalizeContext(node->context);
  int ctxIdx = m_contextCombo->findData(ctx);
  if (ctxIdx < 0) {
    m_contextCombo->addItem(ctx, ctx);
    ctxIdx = m_contextCombo->count() - 1;
  }
  m_contextCombo->setCurrentIndex(ctxIdx);

  if (node->type == KeyBindingNodeType::Action) {
    populateActionCombo(QString(), node->actionId);
  }
}

KeySequence AddKeyBindingDialog::selectedParentPrefix() const {
  if (!m_trie || !m_parentCombo || m_mode == Mode::RecordSequence) return {};
  const QString parentId = m_parentCombo->currentData().toString();
  if (parentId.isEmpty()) return {};
  const KeyBindingNode* parentNode = m_trie->findById(parentId);
  return parentNode ? parentNode->fullSequence() : KeySequence{};
}

KeySequence AddKeyBindingDialog::computeFullSequence() const {
  KeySequence full = selectedParentPrefix();
  if (m_keyRecorder) {
    const KeySequence& tail = m_keyRecorder->sequence();
    full.insert(full.end(), tail.begin(), tail.end());
  }
  return full;
}

void AddKeyBindingDialog::updateEmacsHelperNote(const KeySequence& fullSeq) {
  if (!m_emacsNoteLabel || !m_contextCombo) return;
  const QString ctx = m_contextCombo->currentData().toString();
  if (!isEmacsExemptChordRoot(fullSeq)) {
    m_emacsNoteLabel->clear();
    m_emacsNoteLabel->setVisible(false);
    return;
  }
  if (ctx.compare(QStringLiteral("Editor Emacs"), Qt::CaseInsensitive) == 0) {
    m_emacsNoteLabel->setText(
        tr("Overrides default Emacs handling for this key when Emacs mode is active."));
    m_emacsNoteLabel->setVisible(true);
  } else if (ctx.compare(QStringLiteral("Global"), Qt::CaseInsensitive) == 0) {
    m_emacsNoteLabel->setText(
        tr("Deferred to Emacs editing commands while Emacs mode is active (use Editor Emacs context to override)."));
    m_emacsNoteLabel->setVisible(true);
  } else {
    m_emacsNoteLabel->clear();
    m_emacsNoteLabel->setVisible(false);
  }
}

void AddKeyBindingDialog::refreshDerivedFieldsAndConflicts() {
  const bool cs = isCaseSensitive();
  const KeySequence parentPrefix = selectedParentPrefix();
  const KeySequence fullSeq = computeFullSequence();

  if (m_inheritedPrefixEdit) {
    if (m_mode == Mode::RecordSequence) {
      m_inheritedPrefixEdit->setText(tr("(Auto-categorized from recorded sequence)"));
    } else if (parentPrefix.empty()) {
      m_inheritedPrefixEdit->setText(tr("(None - Top Level)"));
    } else {
      m_inheritedPrefixEdit->setText(core::keybindings::formatKeySequenceDisplay(parentPrefix, cs));
    }
  }

  if (m_fullSequenceEdit) {
    m_fullSequenceEdit->setText(
        fullSeq.empty() ? tr("(Record a key above)")
                        : core::keybindings::formatKeySequenceDisplay(fullSeq, cs));
  }

  updateEmacsHelperNote(fullSeq);

  m_lastConflict = ConflictReport{};
  const QString ctx = m_contextCombo ? m_contextCombo->currentData().toString() : QStringLiteral("Global");
  const bool hasKey = m_keyRecorder && !m_keyRecorder->sequence().empty();

  if (hasKey && m_manager) {
    if (isActionMode()) {
      m_lastConflict = m_manager->checkConflict(fullSeq, ctx, m_editingNodeId, m_trie, m_prefs);
    } else {
      // Check leader/modifier rules & duplicate prefix sibling for Leader/Category nodes.
      if (fullSeq.front().isModifierOnly && m_prefs && !m_prefs->allowModifierOnlyLeaders) {
        m_lastConflict.kind = ConflictKind::ModifierOnlyLeaderDisabled;
        m_lastConflict.message = tr("Modifier-only leader '%1' is disabled in Which-Key preferences.")
                                     .arg(fullSeq.front().toDisplayString(cs));
      } else if (parentPrefix.empty() && m_prefs && !m_prefs->allowMultipleLeaders && m_trie) {
        const auto roots = m_trie->rootNodes();
        if (!roots.empty()) {
          bool sameAsExisting = false;
          for (const auto* r : roots) {
            if (r && (r->id == m_editingNodeId || r->stroke.matches(fullSeq.front(), cs))) {
              sameAsExisting = true;
              break;
            }
          }
          if (!sameAsExisting) {
            m_lastConflict.kind = ConflictKind::MultipleLeadersDisabled;
            m_lastConflict.message = tr("Multiple leader keys are disabled in Which-Key preferences.");
          }
        }
      }
    }
  }

  const bool showConflict = !m_lastConflict.isValid();
  if (m_conflictBanner) {
    if (showConflict) {
      const QString prefix =
          (m_lastConflict.kind == ConflictKind::ExistingShortcutConflict) ? tr("Warning: ") : tr("Conflict: ");
      m_conflictBanner->setText(prefix + m_lastConflict.message);
      m_conflictBanner->setVisible(true);
    } else {
      m_conflictBanner->clear();
      m_conflictBanner->setVisible(false);
    }
  }

  const bool showResolution =
      isActionMode() &&
      (m_lastConflict.kind == ConflictKind::AmbiguousPrefix ||
       m_lastConflict.kind == ConflictKind::Duplicate);
  if (m_resolutionPanel) {
    m_resolutionPanel->setVisible(showResolution);
  }
  const auto chosenPolicy = m_resolutionCombo
                                ? static_cast<AmbiguousPrefixPolicy>(m_resolutionCombo->currentData().toInt())
                                : AmbiguousPrefixPolicy::ConvertToCategoryAndReassign;
  if (m_reassignKeyEdit) {
    m_reassignKeyEdit->setVisible(showResolution &&
                                  m_lastConflict.kind == ConflictKind::AmbiguousPrefix &&
                                  chosenPolicy == AmbiguousPrefixPolicy::ConvertToCategoryAndReassign);
  }

  bool canAccept = hasKey;
  if (isActionMode() && (!m_actionCombo || m_actionCombo->currentData().toString().trimmed().isEmpty())) {
    canAccept = false;
  }
  if (m_lastConflict.kind == ConflictKind::InvalidSequence ||
      m_lastConflict.kind == ConflictKind::ModifierOnlyLeaderDisabled ||
      m_lastConflict.kind == ConflictKind::MultipleLeadersDisabled) {
    canAccept = false;
  } else if (m_lastConflict.kind == ConflictKind::Duplicate &&
             chosenPolicy != AmbiguousPrefixPolicy::ReplaceExisting) {
    canAccept = false;
  } else if (m_lastConflict.kind == ConflictKind::AmbiguousPrefix &&
             chosenPolicy == AmbiguousPrefixPolicy::CancelRegistration) {
    canAccept = false;
  }
  if (m_okBtn) {
    m_okBtn->setEnabled(canAccept);
  }
}

AddKeyBindingDialog::ResultSpec AddKeyBindingDialog::resultSpec() const {
  ResultSpec out;
  out.fullSequence = computeFullSequence();
  out.parentNodeId = (m_parentCombo && m_mode != Mode::RecordSequence)
                         ? m_parentCombo->currentData().toString()
                         : QString();
  out.useAutomaticPrefixInsertion = (m_mode == Mode::RecordSequence ||
                                     (m_keyRecorder && m_keyRecorder->sequence().size() > 1));
  out.resolutionPolicy =
      m_resolutionCombo ? static_cast<AmbiguousPrefixPolicy>(m_resolutionCombo->currentData().toInt())
                        : AmbiguousPrefixPolicy::ConvertToCategoryAndReassign;
  if (m_reassignKeyEdit && !m_reassignKeyEdit->text().trimmed().isEmpty()) {
    bool ok = false;
    const KeyStroke ks = KeyStroke::fromPortableString(m_reassignKeyEdit->text().trimmed(), &ok);
    if (ok && ks.isValid()) out.reassignedChildStroke = ks;
  }

  out.node.id = m_editingNodeId;
  out.node.type = effectiveNodeType();
  if (!out.fullSequence.empty()) {
    out.node.stroke = out.fullSequence.back();
  }
  out.node.displayName = m_displayNameEdit ? m_displayNameEdit->text().trimmed() : QString();
  out.node.description = m_descriptionEdit ? m_descriptionEdit->text().trimmed() : QString();
  out.node.context = m_contextCombo ? m_contextCombo->currentData().toString() : QStringLiteral("Global");
  out.node.enabled = m_enabledCheck ? m_enabledCheck->isChecked() : true;
  out.node.autoGenerated = false;
  if (isActionMode() && m_actionCombo) {
    out.node.actionId = m_actionCombo->currentData().toString().trimmed();
  }
  if (out.node.displayName.isEmpty()) {
    if (!out.node.actionId.isEmpty()) {
      out.node.displayName = out.node.actionId;
    } else if (out.node.stroke.isValid()) {
      out.node.displayName = out.node.stroke.toDisplayString(isCaseSensitive());
    }
  }
  return out;
}

void AddKeyBindingDialog::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFontMetrics uiFm(uiF);
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
  const QString notePt = QString::number((std::max)(8.5, uiF.pointSizeF() - 0.5), 'g', 4);
  const QString ctrlMinH = QString::number((std::max)(26, uiFm.height() + 8));

  setStyleSheet(QStringLiteral(
      "QDialog#addKeyBindingDialog { background-color: %1; color: %2; font-family: %9; font-size: %10pt; }"
      "QDialog#addKeyBindingDialog QLabel, QDialog#addKeyBindingDialog QCheckBox { color: %2; font-family: %9; font-size: %10pt; }"
      "QDialog#addKeyBindingDialog QLineEdit, QDialog#addKeyBindingDialog QComboBox { "
      "  background-color: %3; color: %2; border: 1px solid %4; border-radius: 3px; "
      "  padding: 0px 6px 2px 6px; min-height: %12px; font-family: %9; font-size: %10pt; }"
      "QDialog#addKeyBindingDialog QLineEdit:read-only { background-color: %1; color: %6; }"
      "QDialog#addKeyBindingDialog QLineEdit:focus, QDialog#addKeyBindingDialog QComboBox:focus { border: 1.5px solid %5; }"
      "QDialog#addKeyBindingDialog QCheckBox:focus { border: 1.5px solid %5; border-radius: 3px; padding: 1px 3px; }"
      "QDialog#addKeyBindingDialog QPushButton { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 4px; padding: 4px 12px; min-height: %12px; font-family: %9; font-size: %10pt; }"
      "QDialog#addKeyBindingDialog QPushButton:hover { border-color: %5; }"
      "QDialog#addKeyBindingDialog QPushButton:focus { border: 1.5px solid %5; }"
      "QDialog#addKeyBindingDialog QPushButton:disabled { color: %6; }"
      "QDialog#addKeyBindingDialog QPushButton#addKeyBindingOkBtn { background-color: %5; color: %13; border-color: %5; font-weight: 600; }"
      "QDialog#addKeyBindingDialog QPushButton#addKeyBindingOkBtn:disabled { background-color: %3; color: %6; border-color: %4; }"
      "QLabel#addKeyBindingEmacsNoteLabel { color: %6; font-size: %11pt; }"
      "QLabel#addKeyBindingConflictBanner { color: %7; background-color: %8; border: 1px solid %7; "
      "  border-radius: 4px; padding: 7px 10px; font-weight: 600; }"
      "QFrame#addKeyBindingResolutionPanel { background-color: %3; border: 1px solid %4; border-radius: 4px; }")
                    .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex, pal.accentHex,
                         pal.mutedTextHex, pal.warningHex, pal.warningBgHex, uiStack, uiPt, notePt,
                         ctrlMinH, pal.accentTextHex));
  if (m_keyRecorder) m_keyRecorder->reloadStyle();
}

}  // namespace gridlock::ui
