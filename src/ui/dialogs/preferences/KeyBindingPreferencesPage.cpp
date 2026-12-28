/**
 * @file KeyBindingPreferencesPage.cpp
 * @brief Implementation of KeyBindingPreferencesPage Hierarchy tab, toolbar actions,
 *        staged apply/revert lifecycle, and import/export workflows.
 */

#include "KeyBindingPreferencesPage.hpp"

#include "../../input/KeySequenceDispatcher.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QFileDialog>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace gridlock::ui {

namespace {

using core::keybindings::AmbiguousPrefixPolicy;
using core::keybindings::KeyBindingManager;
using core::keybindings::KeyBindingNode;
using core::keybindings::KeyBindingNodeType;
using core::keybindings::KeyBindingSerializer;
using core::keybindings::KeyBindingTrie;
using core::keybindings::KeySequence;
using core::keybindings::KeyStroke;

int countDescendants(const KeyBindingNode* node) noexcept {
  if (!node) return 0;
  int total = 0;
  for (const auto& ch : node->children) {
    if (!ch) continue;
    total += 1 + countDescendants(ch.get());
  }
  return total;
}

KeyStroke findFreeDuplicateStroke(const KeyBindingNode* parent,
                                  const KeyStroke& base,
                                  bool caseSensitive) {
  auto isUsed = [&](const KeyStroke& cand) {
    if (!parent) return false;
    for (const auto& ch : parent->children) {
      if (ch && ch->stroke.matches(cand, caseSensitive)) return true;
    }
    return false;
  };
  for (int k = Qt::Key_A; k <= Qt::Key_Z; ++k) {
    const KeyStroke cand{k, base.isModifierOnly ? Qt::NoModifier : base.modifiers, false};
    if (!isUsed(cand)) return cand;
  }
  for (int k = Qt::Key_0; k <= Qt::Key_9; ++k) {
    const KeyStroke cand{k, Qt::NoModifier, false};
    if (!isUsed(cand)) return cand;
  }
  return KeyStroke{Qt::Key_F12, Qt::NoModifier, false};
}

}  // namespace

KeyBindingPreferencesPage::KeyBindingPreferencesPage(QWidget* parent,
                                                     KeyBindingManager* managerOverride,
                                                     KeySequenceDispatcher* dispatcherOverride)
    : QWidget(parent),
      m_manager(managerOverride ? managerOverride : &KeyBindingManager::instance()),
      m_dispatcher(dispatcherOverride) {
  setObjectName(QStringLiteral("whichKeyPreferencesPage"));
  setAccessibleName(tr("Which-Key Preferences"));

  m_stagedTrie = m_manager->cloneTrie();
  m_stagedPrefs = m_manager->preferences();

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(16, 12, 16, 12);
  root->setSpacing(8);

  auto* heading = new QLabel(tr("<b>Which-Key &amp; Key Sequences</b>"), this);
  heading->setObjectName(QStringLiteral("whichKeyHeadingLabel"));
  root->addWidget(heading);

  auto* subtitle = new QLabel(
      tr("Organize leader keys, arbitrary-depth sequences, and popup behavior. Double-click any item to edit or drag to reorganize."),
      this);
  subtitle->setObjectName(QStringLiteral("whichKeySubtitleLabel"));
  subtitle->setProperty("role", QStringLiteral("formNote"));
  subtitle->setWordWrap(true);
  root->addWidget(subtitle);

  auto* sep = new QLabel(this);
  sep->setFixedHeight(1);
  sep->setObjectName(QStringLiteral("separator"));
  root->addWidget(sep);

  m_tabs = new QTabWidget(this);
  m_tabs->setObjectName(QStringLiteral("whichKeyPrefsTabs"));
  m_tabs->setAccessibleName(tr("Which-Key configuration sections"));

  m_hierarchyTab = new QWidget(m_tabs);
  m_hierarchyTab->setObjectName(QStringLiteral("whichKeyHierarchyTab"));
  buildHierarchyTab(m_hierarchyTab);
  m_tabs->addTab(m_hierarchyTab, tr("Hierarchy"));

  m_behaviorTab = new QWidget(m_tabs);
  m_behaviorTab->setObjectName(QStringLiteral("whichKeyBehaviorTab"));
  buildBehaviorTab(m_behaviorTab);
  m_tabs->addTab(m_behaviorTab, tr("Behavior && Defaults"));

  root->addWidget(m_tabs, 1);

  syncBehaviorControlsFromStagedPrefs();
  updateSelectionButtons();
  refreshUnresolvedCommandNotice();
  reloadStyle();
}

void KeyBindingPreferencesPage::buildHierarchyTab(QWidget* tab) {
  auto* lay = new QVBoxLayout(tab);
  lay->setContentsMargins(10, 10, 10, 10);
  lay->setSpacing(8);

  auto makeBtn = [&](const QString& label, const QString& objName, const QString& accName,
                     const QString& tip) {
    auto* btn = new QPushButton(label, tab);
    btn->setObjectName(objName);
    btn->setAccessibleName(accName);
    btn->setToolTip(tip);
    btn->setAutoDefault(false);
    return btn;
  };

  // Row 1: Create & Record
  auto* row1 = new QHBoxLayout();
  row1->setSpacing(6);
  m_addLeaderBtn = makeBtn(tr("Add Leader"), QStringLiteral("whichKeyAddLeaderBtn"),
                           tr("Add top-level leader key"),
                           tr("Add a new top-level leader key (including modifier-only leaders like Ctrl+Alt)"));
  m_addCategoryBtn = makeBtn(tr("Add Category"), QStringLiteral("whichKeyAddCategoryBtn"),
                             tr("Add keybinding category"),
                             tr("Add a nested prefix category under the selected leader or category"));
  m_addActionBtn = makeBtn(tr("Add Action"), QStringLiteral("whichKeyAddActionBtn"),
                           tr("Add keybinding action"),
                           tr("Bind an executable built-in or plugin command under the selected prefix"));
  m_recordSeqBtn = makeBtn(tr("Record Key Sequence"), QStringLiteral("whichKeyRecordSequenceBtn"),
                           tr("Record arbitrary-depth key sequence"),
                           tr("Record any multi-stroke sequence and automatically organize shared prefix categories"));
  row1->addWidget(m_addLeaderBtn);
  row1->addWidget(m_addCategoryBtn);
  row1->addWidget(m_addActionBtn);
  row1->addWidget(m_recordSeqBtn);
  row1->addStretch(1);
  lay->addLayout(row1);

  // Row 2: Manage
  auto* row2 = new QHBoxLayout();
  row2->setSpacing(6);
  m_editBtn = makeBtn(tr("Edit"), QStringLiteral("whichKeyEditBtn"),
                      tr("Edit selected keybinding"), tr("Edit the selected leader, category, or action"));
  m_removeBtn = makeBtn(tr("Remove"), QStringLiteral("whichKeyRemoveBtn"),
                        tr("Remove selected keybinding"), tr("Remove the selected item (and its subtree if non-empty)"));
  m_duplicateBtn = makeBtn(tr("Duplicate"), QStringLiteral("whichKeyDuplicateBtn"),
                           tr("Duplicate selected keybinding"), tr("Duplicate the selected item under a free key"));
  m_resetBtn = makeBtn(tr("Reset to Defaults"), QStringLiteral("whichKeyResetDefaultsBtn"),
                       tr("Reset Which-Key hierarchy and preferences to defaults"),
                       tr("Restore built-in Which-Key bindings and default settings"));
  m_expandAllBtn = makeBtn(tr("Expand All"), QStringLiteral("whichKeyExpandAllBtn"),
                           tr("Expand all hierarchy categories"), tr("Expand every leader and category in the tree"));
  m_collapseAllBtn = makeBtn(tr("Collapse All"), QStringLiteral("whichKeyCollapseAllBtn"),
                             tr("Collapse all hierarchy categories"), tr("Collapse all leaders and categories"));
  m_importBtn = makeBtn(tr("Import..."), QStringLiteral("whichKeyImportBtn"),
                        tr("Import keybinding hierarchy from JSON"), tr("Import Which-Key bindings from a JSON file"));
  m_exportBtn = makeBtn(tr("Export..."), QStringLiteral("whichKeyExportBtn"),
                        tr("Export keybinding hierarchy to JSON"), tr("Export current Which-Key bindings to a JSON file"));

  for (QPushButton* b : {m_editBtn, m_removeBtn, m_duplicateBtn, m_resetBtn,
                         m_expandAllBtn, m_collapseAllBtn, m_importBtn, m_exportBtn}) {
    row2->addWidget(b);
  }
  row2->addStretch(1);
  lay->addLayout(row2);

  // Search box
  m_searchEdit = new QLineEdit(tab);
  m_searchEdit->setObjectName(QStringLiteral("whichKeySearchEdit"));
  m_searchEdit->setAccessibleName(tr("Filter Which-Key hierarchy"));
  m_searchEdit->setPlaceholderText(tr("Filter by key, name, action ID, context, or category..."));
  m_searchEdit->setClearButtonEnabled(true);
  lay->addWidget(m_searchEdit);

  // Inline status / conflict / unresolved warning banner
  m_statusBanner = new QLabel(tab);
  m_statusBanner->setObjectName(QStringLiteral("whichKeyStatusBanner"));
  m_statusBanner->setWordWrap(true);
  m_statusBanner->setVisible(false);
  lay->addWidget(m_statusBanner);

  // Hierarchy QTreeView + model + recursive filter proxy
  m_treeModel = new KeyBindingTreeModel(&m_stagedTrie, &m_stagedPrefs, m_manager, this);
  m_proxyModel = new KeyBindingFilterProxyModel(this);
  m_proxyModel->setSourceModel(m_treeModel);

  m_treeView = new QTreeView(tab);
  m_treeView->setObjectName(QStringLiteral("whichKeyHierarchyTree"));
  m_treeView->setAccessibleName(tr("Which-Key hierarchical keybinding tree"));
  m_treeView->setModel(m_proxyModel);
  m_treeView->setRootIsDecorated(true);
  m_treeView->setIndentation(18);
  m_treeView->setAlternatingRowColors(true);
  m_treeView->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_treeView->setSelectionMode(QAbstractItemView::SingleSelection);
  m_treeView->setUniformRowHeights(true);
  m_treeView->setDragEnabled(true);
  m_treeView->setAcceptDrops(true);
  m_treeView->setDropIndicatorShown(true);
  m_treeView->setDragDropMode(QAbstractItemView::InternalMove);
  m_treeView->setDefaultDropAction(Qt::MoveAction);
  m_treeView->setContextMenuPolicy(Qt::CustomContextMenu);
  m_treeView->header()->setStretchLastSection(false);
  m_treeView->header()->setSectionResizeMode(KeyBindingTreeModel::ColKey, QHeaderView::Interactive);
  m_treeView->header()->setSectionResizeMode(KeyBindingTreeModel::ColName, QHeaderView::Stretch);
  m_treeView->header()->setSectionResizeMode(KeyBindingTreeModel::ColType, QHeaderView::Interactive);
  m_treeView->header()->setSectionResizeMode(KeyBindingTreeModel::ColAction, QHeaderView::Stretch);
  m_treeView->header()->setSectionResizeMode(KeyBindingTreeModel::ColEnabled, QHeaderView::ResizeToContents);
  const QFontMetrics fm(core::ThemeManager::uiFont());
  m_treeView->setColumnWidth(KeyBindingTreeModel::ColKey,
                             (std::max)(110, fm.horizontalAdvance(QStringLiteral("Ctrl+Shift+Alt")) + 24));
  m_treeView->setColumnWidth(KeyBindingTreeModel::ColType,
                             (std::max)(88, fm.horizontalAdvance(tr("Category")) + 30));
  m_treeView->expandToDepth(1);
  lay->addWidget(m_treeView, 1);

  // Connections
  connect(m_addLeaderBtn, &QPushButton::clicked, this, [this]() {
    openAddOrEditDialog(AddKeyBindingDialog::Mode::AddLeader);
  });
  connect(m_addCategoryBtn, &QPushButton::clicked, this, [this]() {
    openAddOrEditDialog(AddKeyBindingDialog::Mode::AddCategory);
  });
  connect(m_addActionBtn, &QPushButton::clicked, this, [this]() {
    openAddOrEditDialog(AddKeyBindingDialog::Mode::AddAction);
  });
  connect(m_recordSeqBtn, &QPushButton::clicked, this, [this]() {
    openAddOrEditDialog(AddKeyBindingDialog::Mode::RecordSequence);
  });
  connect(m_editBtn, &QPushButton::clicked, this, [this]() {
    const QString id = selectedNodeId();
    if (!id.isEmpty()) openAddOrEditDialog(AddKeyBindingDialog::Mode::EditNode, id);
  });
  connect(m_removeBtn, &QPushButton::clicked, this, &KeyBindingPreferencesPage::onRemoveSelected);
  connect(m_duplicateBtn, &QPushButton::clicked, this, &KeyBindingPreferencesPage::onDuplicateSelected);
  connect(m_resetBtn, &QPushButton::clicked, this, &KeyBindingPreferencesPage::onResetToDefaults);
  connect(m_expandAllBtn, &QPushButton::clicked, m_treeView, &QTreeView::expandAll);
  connect(m_collapseAllBtn, &QPushButton::clicked, m_treeView, &QTreeView::collapseAll);
  connect(m_importBtn, &QPushButton::clicked, this, &KeyBindingPreferencesPage::onImportClicked);
  connect(m_exportBtn, &QPushButton::clicked, this, &KeyBindingPreferencesPage::onExportClicked);

  connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
    m_proxyModel->setSearchText(text);
    if (!text.trimmed().isEmpty()) {
      m_treeView->expandAll();
    }
  });
  connect(m_treeView->selectionModel(), &QItemSelectionModel::selectionChanged,
          this, [this]() { updateSelectionButtons(); });
  connect(m_treeView, &QTreeView::doubleClicked, this, [this](const QModelIndex& proxyIdx) {
    if (!proxyIdx.isValid() || proxyIdx.column() == KeyBindingTreeModel::ColEnabled) return;
    const QModelIndex srcIdx = m_proxyModel->mapToSource(proxyIdx);
    const QString id = m_treeModel->nodeIdForIndex(srcIdx);
    if (!id.isEmpty()) openAddOrEditDialog(AddKeyBindingDialog::Mode::EditNode, id);
  });
  connect(m_treeView, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    const QModelIndex proxyIdx = m_treeView->indexAt(pos);
    if (!proxyIdx.isValid()) return;
    m_treeView->setCurrentIndex(proxyIdx);
    const QString id = selectedNodeId();
    if (id.isEmpty()) return;
    QMenu menu(this);
    QAction* editAct = menu.addAction(tr("Edit..."));
    QAction* dupAct = menu.addAction(tr("Duplicate"));
    QAction* remAct = menu.addAction(tr("Remove"));
    connect(editAct, &QAction::triggered, this, [this, id]() {
      openAddOrEditDialog(AddKeyBindingDialog::Mode::EditNode, id);
    });
    connect(dupAct, &QAction::triggered, this, &KeyBindingPreferencesPage::onDuplicateSelected);
    connect(remAct, &QAction::triggered, this, &KeyBindingPreferencesPage::onRemoveSelected);
    menu.exec(m_treeView->viewport()->mapToGlobal(pos));
  });

  connect(m_treeModel, &KeyBindingTreeModel::trieMutated, this, [this]() {
    m_dirty = true;
    updateSelectionButtons();
  });
  connect(m_treeModel, &KeyBindingTreeModel::dropRejected, this, [this](const QString& reason) {
    showBanner(reason, true);
  });
  connect(m_treeModel, &KeyBindingTreeModel::nodeMoved, this,
          [this](const QString& nodeId, const QString&, const QString& warn) {
            if (!warn.isEmpty()) {
              showBanner(tr("Moved with warning: %1").arg(warn), true);
            } else {
              clearBanner();
            }
            const QModelIndex srcIdx = m_treeModel->indexForNodeId(nodeId);
            if (srcIdx.isValid()) {
              const QModelIndex proxyIdx = m_proxyModel->mapFromSource(srcIdx);
              if (proxyIdx.isValid()) {
                m_treeView->scrollTo(proxyIdx);
                m_treeView->setCurrentIndex(proxyIdx);
              }
            }
          });
}

void KeyBindingPreferencesPage::setDispatcher(KeySequenceDispatcher* dispatcher) {
  m_dispatcher = dispatcher;
}

void KeyBindingPreferencesPage::setPopupDelayMsFromSync(int delayMs) {
  const int clamped = std::clamp(delayMs, 0, 10000);
  if (m_stagedPrefs.popupDelayMs == clamped &&
      (!m_popupDelaySpin || m_popupDelaySpin->value() == clamped)) {
    return;
  }
  m_stagedPrefs.popupDelayMs = clamped;
  m_dirty = true;
  if (m_popupDelaySpin) {
    const QSignalBlocker blocker(m_popupDelaySpin);
    m_popupDelaySpin->setValue(clamped);
  }
}

QString KeyBindingPreferencesPage::selectedNodeId() const {
  if (!m_treeView || !m_proxyModel || !m_treeModel) return {};
  const QModelIndex proxyIdx = m_treeView->currentIndex();
  if (!proxyIdx.isValid()) return {};
  return m_treeModel->nodeIdForIndex(m_proxyModel->mapToSource(proxyIdx));
}

QString KeyBindingPreferencesPage::selectedParentForNewChild() const {
  const QString id = selectedNodeId();
  if (id.isEmpty()) return {};
  const KeyBindingNode* n = m_stagedTrie.findById(id);
  if (!n) return {};
  if (n->type != KeyBindingNodeType::Action) return n->id;
  return (n->parent && !n->parent->isVirtualRoot()) ? n->parent->id : QString();
}

void KeyBindingPreferencesPage::updateSelectionButtons() {
  const bool hasSelection = !selectedNodeId().isEmpty();
  if (m_editBtn) m_editBtn->setEnabled(hasSelection);
  if (m_removeBtn) m_removeBtn->setEnabled(hasSelection);
  if (m_duplicateBtn) m_duplicateBtn->setEnabled(hasSelection);
}

void KeyBindingPreferencesPage::showBanner(const QString& message, bool isWarning) {
  if (!m_statusBanner) return;
  m_statusBanner->setProperty("role", isWarning ? QStringLiteral("warning") : QStringLiteral("formNote"));
  m_statusBanner->setText(message);
  m_statusBanner->setVisible(!message.trimmed().isEmpty());
}

void KeyBindingPreferencesPage::clearBanner() {
  if (!m_statusBanner) return;
  m_statusBanner->clear();
  m_statusBanner->setVisible(false);
}

void KeyBindingPreferencesPage::refreshUnresolvedCommandNotice() {
  int unresolvedCount = 0;
  for (const KeyBindingNode* n : m_stagedTrie.allActionNodes(true)) {
    if (n && n->unresolvedAction) ++unresolvedCount;
  }
  if (unresolvedCount > 0) {
    showBanner(tr("Notice: %n imported action(s) reference an unloaded plugin command and are kept disabled.",
                  "", unresolvedCount),
               true);
  }
}

bool KeyBindingPreferencesPage::confirmAction(const QString& title, const QString& prompt) {
  if (m_confirmCb) return m_confirmCb(title, prompt);
  if (QGuiApplication::platformName() == QLatin1String("offscreen")) return true;
  return QMessageBox::question(this, title, prompt, QMessageBox::Yes | QMessageBox::Cancel,
                               QMessageBox::Cancel) == QMessageBox::Yes;
}

bool KeyBindingPreferencesPage::applyDialogSpec(AddKeyBindingDialog::Mode mode,
                                                const AddKeyBindingDialog::ResultSpec& spec,
                                                QString* outMessage) {
  if (spec.fullSequence.empty()) {
    if (outMessage) *outMessage = tr("Key sequence cannot be empty.");
    return false;
  }
  const bool cs = m_stagedPrefs.caseSensitiveKeybindings;
  const bool allowCtx = m_stagedPrefs.allowContextSpecificBindings;

  QString createdOrUpdatedId;
  if (mode == AddKeyBindingDialog::Mode::EditNode && !spec.node.id.isEmpty()) {
    KeyBindingNode* existing = m_stagedTrie.findById(spec.node.id);
    if (!existing) {
      if (outMessage) *outMessage = tr("Edited keybinding node no longer exists.");
      return false;
    }
    const QString oldParentId =
        (existing->parent && !existing->parent->isVirtualRoot()) ? existing->parent->id : QString();
    if (oldParentId != spec.parentNodeId) {
      QString moveErr;
      if (!m_stagedTrie.moveNode(existing->id, spec.parentNodeId, &moveErr)) {
        if (outMessage) *outMessage = moveErr;
        return false;
      }
    }
    existing->stroke = spec.fullSequence.back();
    existing->displayName = spec.node.displayName;
    existing->description = spec.node.description;
    existing->context = KeyBindingTrie::normalizeContext(spec.node.context);
    existing->enabled = spec.node.enabled;
    existing->autoGenerated = false;
    if (existing->type == KeyBindingNodeType::Action) {
      existing->actionId = spec.node.actionId;
      existing->unresolvedAction =
          (!existing->actionId.isEmpty() && !existing->isSnippet && m_manager &&
           !m_manager->hasCommand(existing->actionId));
    }
    createdOrUpdatedId = existing->id;
  } else if (spec.node.type == KeyBindingNodeType::Action) {
    const auto reg = m_manager->registerBindingWithPolicy(
        spec.fullSequence, spec.node, spec.resolutionPolicy, &m_stagedTrie,
        spec.reassignedChildStroke, &m_stagedPrefs);
    if (!reg.applied) {
      if (outMessage) *outMessage = reg.message.isEmpty() ? reg.conflict.message : reg.message;
      return false;
    }
    if (reg.node) createdOrUpdatedId = reg.node->id;
  } else {
    KeyBindingNode* created = m_stagedTrie.ensurePrefix(
        spec.fullSequence, spec.node.type, spec.node.displayName, spec.node.context,
        cs, allowCtx, false);
    if (!created) {
      if (outMessage) *outMessage = tr("Failed to create leader or category node.");
      return false;
    }
    created->description = spec.node.description;
    created->enabled = spec.node.enabled;
    createdOrUpdatedId = created->id;
  }

  m_dirty = true;
  m_treeModel->resetFromTrie();
  if (!createdOrUpdatedId.isEmpty()) {
    const QModelIndex srcIdx = m_treeModel->indexForNodeId(createdOrUpdatedId);
    if (srcIdx.isValid()) {
      const QModelIndex proxyIdx = m_proxyModel->mapFromSource(srcIdx);
      if (proxyIdx.isValid()) {
        for (QModelIndex p = proxyIdx.parent(); p.isValid(); p = p.parent()) {
          m_treeView->expand(p);
        }
        m_treeView->setCurrentIndex(proxyIdx);
        m_treeView->scrollTo(proxyIdx);
      }
    }
  }
  updateSelectionButtons();
  clearBanner();
  return true;
}

void KeyBindingPreferencesPage::openAddOrEditDialog(AddKeyBindingDialog::Mode mode,
                                                    const QString& editingNodeId) {
  const QString initParent =
      (mode == AddKeyBindingDialog::Mode::AddCategory || mode == AddKeyBindingDialog::Mode::AddAction)
          ? selectedParentForNewChild()
          : QString();
  AddKeyBindingDialog dlg(mode, &m_stagedTrie, &m_stagedPrefs, m_manager,
                          initParent, editingNodeId, m_dispatcher, this);
  if (dlg.exec() != QDialog::Accepted) return;
  QString err;
  if (!applyDialogSpec(mode, dlg.resultSpec(), &err)) {
    showBanner(err, true);
  }
}

void KeyBindingPreferencesPage::onRemoveSelected() {
  const QString id = selectedNodeId();
  if (id.isEmpty()) return;
  const KeyBindingNode* node = m_stagedTrie.findById(id);
  if (!node) return;

  const int descendants = countDescendants(node);
  if (descendants > 0) {
    const QString prompt = tr("Remove '%1' and its %n nested binding(s)?", "", descendants)
                               .arg(node->displayName);
    if (!confirmAction(tr("Remove Category"), prompt)) return;
  }

  if (m_stagedTrie.removeNode(id, true)) {
    m_dirty = true;
    m_treeModel->resetFromTrie();
    m_treeView->expandToDepth(1);
    updateSelectionButtons();
    clearBanner();
  }
}

void KeyBindingPreferencesPage::onDuplicateSelected() {
  const QString id = selectedNodeId();
  if (id.isEmpty()) return;
  const KeyBindingNode* src = m_stagedTrie.findById(id);
  if (!src || !src->parent) return;

  const KeyStroke freeStroke =
      findFreeDuplicateStroke(src->parent, src->stroke, m_stagedPrefs.caseSensitiveKeybindings);
  QString err;
  KeyBindingNode* dup =
      m_stagedTrie.duplicateNode(id, freeStroke, m_stagedPrefs.caseSensitiveKeybindings, &err);
  if (!dup) {
    showBanner(err.isEmpty() ? tr("Failed to duplicate selected keybinding.") : err, true);
    return;
  }
  m_dirty = true;
  m_treeModel->resetFromTrie();
  const QModelIndex srcIdx = m_treeModel->indexForNodeId(dup->id);
  if (srcIdx.isValid()) {
    const QModelIndex proxyIdx = m_proxyModel->mapFromSource(srcIdx);
    if (proxyIdx.isValid()) {
      for (QModelIndex p = proxyIdx.parent(); p.isValid(); p = p.parent()) m_treeView->expand(p);
      m_treeView->setCurrentIndex(proxyIdx);
      m_treeView->scrollTo(proxyIdx);
    }
  }
  showBanner(tr("Duplicated '%1' under key '%2' (edit key or name anytime).")
                 .arg(src->displayName, freeStroke.toDisplayString(m_stagedPrefs.caseSensitiveKeybindings)),
             false);
}

void KeyBindingPreferencesPage::onResetToDefaults() {
  const QString prompt = tr("Reset the Which-Key hierarchy and all 15 Which-Key settings back to built-in defaults?");
  if (!confirmAction(tr("Reset Which-Key Defaults"), prompt)) return;

  const QString leader = core::ConfigManager::instance().leaderKeyNotation();
  m_stagedTrie = KeyBindingManager::buildDefaultTrie(leader);
  m_stagedPrefs = core::keybindings::WhichKeyPreferences{};
  m_dirty = true;
  m_treeModel->resetFromTrie();
  m_treeView->expandToDepth(1);
  syncBehaviorControlsFromStagedPrefs();
  emit popupDelayChanged(m_stagedPrefs.popupDelayMs);
  updateSelectionButtons();
  showBanner(tr("Staged reset to built-in Which-Key defaults (click Apply to save or Cancel to discard)."),
             false);
}

bool KeyBindingPreferencesPage::importFromFilePath(const QString& filePath) {
  if (filePath.trimmed().isEmpty()) return false;
  const auto res = m_manager->importHierarchyFile(filePath, /*applyToLive=*/false, /*persist=*/false);
  if (!res.ok) {
    showBanner(tr("Import failed: %1").arg(res.errorMessage), true);
    return false;
  }
  m_stagedTrie = res.trie;
  if (res.hasPreferences) {
    m_stagedPrefs = res.preferences;
    syncBehaviorControlsFromStagedPrefs();
    emit popupDelayChanged(m_stagedPrefs.popupDelayMs);
  }
  m_dirty = true;
  m_treeModel->resetFromTrie();
  m_treeView->expandToDepth(1);
  updateSelectionButtons();
  if (!res.warnings.isEmpty()) {
    showBanner(tr("Imported with %n warning(s): %1", "", res.warnings.size()).arg(res.warnings.first()),
               true);
  } else {
    showBanner(tr("Imported keybinding hierarchy from %1 (click Apply to commit).").arg(filePath), false);
  }
  return true;
}

bool KeyBindingPreferencesPage::exportToFilePath(const QString& filePath) const {
  if (filePath.trimmed().isEmpty()) return false;
  QString err;
  return KeyBindingSerializer::exportToJsonFile(filePath, m_stagedTrie, &m_stagedPrefs, &err);
}

void KeyBindingPreferencesPage::onImportClicked() {
  const QString path = QFileDialog::getOpenFileName(
      this, tr("Import Which-Key Bindings"), QString(),
      tr("GridLock Keybindings (*.json);;All Files (*)"));
  if (!path.isEmpty()) (void)importFromFilePath(path);
}

void KeyBindingPreferencesPage::onExportClicked() {
  const QString path = QFileDialog::getSaveFileName(
      this, tr("Export Which-Key Bindings"), QStringLiteral("gridlock-keybindings.json"),
      tr("GridLock Keybindings (*.json);;All Files (*)"));
  if (path.isEmpty()) return;
  QString err;
  if (!KeyBindingSerializer::exportToJsonFile(path, m_stagedTrie, &m_stagedPrefs, &err)) {
    showBanner(tr("Export failed: %1").arg(err), true);
  } else {
    showBanner(tr("Exported keybinding hierarchy to %1.").arg(path), false);
  }
}

void KeyBindingPreferencesPage::applySettings() {
  if (!m_manager) return;
  // Persist editor.what_key_delay_ms FIRST so KeyBindingSerializer preserves [editor] and writes [which_key] on top.
  core::ConfigManager::instance().setWhatKeyDelayMs(m_stagedPrefs.popupDelayMs);
  m_manager->setTrie(m_stagedTrie.clone(), /*persist=*/false);
  m_manager->setPreferences(m_stagedPrefs, /*persist=*/true);
  m_dirty = false;
  clearBanner();
}

void KeyBindingPreferencesPage::revertChanges() {
  if (!m_manager) return;
  m_stagedTrie = m_manager->cloneTrie();
  m_stagedPrefs = m_manager->preferences();
  m_dirty = false;
  m_treeModel->resetFromTrie();
  m_treeView->expandToDepth(1);
  syncBehaviorControlsFromStagedPrefs();
  updateSelectionButtons();
  clearBanner();
}

}  // namespace gridlock::ui
