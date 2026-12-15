/**
 * @file HierarchyExplorerWidget.hpp
 * @brief Lazy-loading LSP Call Hierarchy & Type Hierarchy explorer model and dock widget.
 */

#pragma once

#include <QAbstractItemModel>
#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "../../core/lsp/LspHierarchyTypes.hpp"

class QButtonGroup;
class QLabel;
class QToolButton;
class QTreeView;

namespace gridlock::ui {

/**
 * @enum HierarchyExplorerMode
 * @brief Active view mode for `HierarchyTreeModel` and `HierarchyExplorerWidget`.
 */
enum class HierarchyExplorerMode : uint8_t {
  IncomingCalls = 0,
  OutgoingCalls = 1,
  Supertypes = 2,
  Subtypes = 3,
};

/**
 * @class HierarchyTreeModel
 * @brief Lazy-loading `QAbstractItemModel` (`canFetchMore`/`fetchMore`) with ancestor-path
 *        cycle detection for LSP Call Hierarchy and Type Hierarchy graphs.
 */
class HierarchyTreeModel : public QAbstractItemModel {
  Q_OBJECT

 public:
  struct Node {
    uint64_t nodeId = 0;
    Node* parent = nullptr;
    int rowInParent = 0;
    bool isTypeItem = false;
    bool isCycle = false;
    bool childrenLoaded = false;
    bool loading = false;
    core::LspCallHierarchyItem callItem;
    core::LspTypeHierarchyItem typeItem;
    QVector<core::LspRange> fromRanges;
    QSet<QString> ancestorKeys;
    std::vector<std::unique_ptr<Node>> children;

    [[nodiscard]] QString displayName() const;
    [[nodiscard]] QString detailText() const;
    [[nodiscard]] QString canonicalKey() const;
    [[nodiscard]] QString filePath() const;
    [[nodiscard]] core::LspPosition jumpPosition() const noexcept;
    [[nodiscard]] int symbolKind() const noexcept;
  };

  using CallExpandFn = std::function<void(uint64_t nodeId,
                                          HierarchyExplorerMode mode,
                                          const core::LspCallHierarchyItem& item)>;
  using TypeExpandFn = std::function<void(uint64_t nodeId,
                                          HierarchyExplorerMode mode,
                                          const core::LspTypeHierarchyItem& item)>;

  explicit HierarchyTreeModel(QObject* parent = nullptr);
  ~HierarchyTreeModel() override = default;

  void setExpandFetchers(CallExpandFn callFetcher, TypeExpandFn typeFetcher);
  void setMode(HierarchyExplorerMode mode);
  [[nodiscard]] HierarchyExplorerMode mode() const noexcept { return m_mode; }

  void setCallRoots(const QVector<core::LspCallHierarchyItem>& roots);
  void setTypeRoots(const QVector<core::LspTypeHierarchyItem>& roots);
  void clear();

  void fulfillCallChildren(uint64_t nodeId, const QVector<core::LspCallHierarchyEdge>& edges);
  void fulfillTypeChildren(uint64_t nodeId, const QVector<core::LspTypeHierarchyItem>& items);

  [[nodiscard]] const Node* nodeForIndex(const QModelIndex& index) const noexcept;

  QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  bool hasChildren(const QModelIndex& parent = QModelIndex()) const override;
  bool canFetchMore(const QModelIndex& parent) const override;
  void fetchMore(const QModelIndex& parent) override;

 private:
  Node* mutableNodeForId(uint64_t nodeId) const noexcept;
  QModelIndex indexForNode(const Node* node) const;

  HierarchyExplorerMode m_mode = HierarchyExplorerMode::IncomingCalls;
  std::vector<std::unique_ptr<Node>> m_roots;
  QHash<uint64_t, Node*> m_nodesById;
  uint64_t m_nextNodeId = 1;
  CallExpandFn m_callFetcher;
  TypeExpandFn m_typeFetcher;
};

/**
 * @class HierarchyExplorerWidget
 * @brief Interactive Call Hierarchy & Type Hierarchy explorer dock widget.
 */
class HierarchyExplorerWidget : public QWidget {
  Q_OBJECT

 public:
  explicit HierarchyExplorerWidget(QWidget* parent = nullptr);
  ~HierarchyExplorerWidget() override = default;

  /// @brief Requests `textDocument/prepareCallHierarchy` at `(zeroLine, zeroCol)` and focuses Callers/Callees.
  void showCallHierarchy(const QString& filePath,
                         const QString& sourceText,
                         int zeroLine,
                         int zeroCol);

  /// @brief Requests `textDocument/prepareTypeHierarchy` at `(zeroLine, zeroCol)` and focuses Supertypes/Subtypes.
  void showTypeHierarchy(const QString& filePath,
                         const QString& sourceText,
                         int zeroLine,
                         int zeroCol);

  /// @brief Switches the active hierarchy mode (`IncomingCalls`, `OutgoingCalls`, `Supertypes`, `Subtypes`).
  void setMode(HierarchyExplorerMode mode);
  [[nodiscard]] HierarchyExplorerMode mode() const noexcept;

  [[nodiscard]] HierarchyTreeModel* model() const noexcept { return m_model; }
  [[nodiscard]] QTreeView* treeView() const noexcept { return m_treeView; }

  void reloadStyle();

 signals:
  void locationPreviewRequested(const QString& filePath, int lineOneBased, int colZeroBased);
  void locationJumpRequested(const QString& filePath, int lineOneBased, int colZeroBased);

 private:
  void updateModeButtonStates();
  void reDispatchRootsForCurrentMode();
  void emitNodeNavigation(const QModelIndex& index, bool isJump);

  HierarchyTreeModel* m_model = nullptr;
  QTreeView* m_treeView = nullptr;
  QLabel* m_statusLabel = nullptr;
  QToolButton* m_incomingBtn = nullptr;
  QToolButton* m_outgoingBtn = nullptr;
  QToolButton* m_superBtn = nullptr;
  QToolButton* m_subBtn = nullptr;

  quint64 m_pendingPrepareSeq = 0;
  QHash<int, uint64_t> m_pendingNodeByReqId;
  QVector<core::LspCallHierarchyItem> m_cachedCallRoots;
  QVector<core::LspTypeHierarchyItem> m_cachedTypeRoots;
};

}  // namespace gridlock::ui
