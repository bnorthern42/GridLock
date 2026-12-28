/**
 * @file KeyBindingTreeModel.hpp
 * @brief QAbstractItemModel and recursive filter proxy backing Preferences -> Keybindings -> Which-Key.
 *
 * Exposes all 5 columns (Key, Name, Type, Assigned Action, Enabled), surfaces non-Global contexts
 * (including `Editor Emacs`) clearly, enforces font-scaled row heights without descender clipping,
 * and supports cycle-guarded drag-and-drop reparenting with automatic conflict checking.
 */

#pragma once

#include "../../../core/keybindings/KeyBindingManager.hpp"
#include "../../../core/keybindings/KeyBindingTrie.hpp"

#include <QAbstractItemModel>
#include <QSortFilterProxyModel>
#include <QString>

namespace gridlock::ui {

/**
 * @class KeyBindingTreeModel
 * @brief Editable, drag-and-drop-capable tree model over a staged `KeyBindingTrie`.
 */
class KeyBindingTreeModel : public QAbstractItemModel {
  Q_OBJECT

 public:
  enum Column : int {
    ColKey = 0,
    ColName = 1,
    ColType = 2,
    ColAction = 3,
    ColEnabled = 4,
    ColumnCount = 5,
  };

  enum Role : int {
    NodeIdRole = Qt::UserRole + 1,
    NodeTypeRole = Qt::UserRole + 2,
    FullSequenceRole = Qt::UserRole + 3,
    ContextRole = Qt::UserRole + 4,
    ActionIdRole = Qt::UserRole + 5,
    SearchBlobRole = Qt::UserRole + 6,
  };

  static constexpr const char* kNodeMimeType = "application/x-gridlock-keybinding-node-id";

  explicit KeyBindingTreeModel(core::keybindings::KeyBindingTrie* stagedTrie,
                               const core::keybindings::WhichKeyPreferences* stagedPrefs,
                               core::keybindings::KeyBindingManager* manager,
                               QObject* parent = nullptr);

  void resetFromTrie();

  [[nodiscard]] core::keybindings::KeyBindingNode* nodeForIndex(const QModelIndex& index) const noexcept;
  [[nodiscard]] QModelIndex indexForNodeId(const QString& nodeId) const;
  [[nodiscard]] QString nodeIdForIndex(const QModelIndex& index) const;

  // QAbstractItemModel overrides
  QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  bool setData(const QModelIndex& index, const QVariant& value, int role = Qt::EditRole) override;
  QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
  Qt::ItemFlags flags(const QModelIndex& index) const override;

  // Drag-and-drop reparenting
  Qt::DropActions supportedDropActions() const override;
  Qt::DropActions supportedDragActions() const override;
  QStringList mimeTypes() const override;
  QMimeData* mimeData(const QModelIndexList& indexes) const override;
  bool canDropMimeData(const QMimeData* data, Qt::DropAction action,
                       int row, int column, const QModelIndex& parent) const override;
  bool dropMimeData(const QMimeData* data, Qt::DropAction action,
                    int row, int column, const QModelIndex& parent) override;

 signals:
  void trieMutated();
  void dropRejected(const QString& reason);
  void nodeMoved(const QString& nodeId, const QString& newParentId, const QString& warningMessage);

 private:
  [[nodiscard]] int rowOfChild(const core::keybindings::KeyBindingNode* parentNode,
                               const core::keybindings::KeyBindingNode* childNode) const noexcept;
  [[nodiscard]] QModelIndex findIndexRecursive(const core::keybindings::KeyBindingNode* parentNode,
                                               const QString& nodeId) const;
  [[nodiscard]] bool isCaseSensitive() const noexcept;
  [[nodiscard]] bool validateDropTarget(const QString& sourceId,
                                        const QModelIndex& targetParentIdx,
                                        QString* outError,
                                        QString* outWarning = nullptr) const;

  core::keybindings::KeyBindingTrie* m_trie = nullptr;
  const core::keybindings::WhichKeyPreferences* m_prefs = nullptr;
  core::keybindings::KeyBindingManager* m_manager = nullptr;
};

/**
 * @class KeyBindingFilterProxyModel
 * @brief Recursive search filter matching key, display name, action ID, context, or category path.
 */
class KeyBindingFilterProxyModel : public QSortFilterProxyModel {
  Q_OBJECT

 public:
  explicit KeyBindingFilterProxyModel(QObject* parent = nullptr);

  void setSearchText(const QString& text);
  [[nodiscard]] QString searchText() const noexcept { return m_searchText; }

 protected:
  bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;

 private:
  QString m_searchText;
};

}  // namespace gridlock::ui
