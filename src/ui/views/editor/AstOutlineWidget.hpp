/**
 * @file AstOutlineWidget.hpp
 * @brief Hierarchical AST / Plugin Outline tree model and clickable navigation panel.
 */

#pragma once

#include "core/editor/AstOutline.hpp"
#include "core/plugins/language/LanguageProviderRegistry.hpp"

#include <QAbstractItemModel>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <cstdint>
#include <memory>
#include <vector>

class QTreeView;

namespace gridlock::ui {

class SourceCodeView;

/**
 * @class AstOutlineTreeModel
 * @brief Hierarchical `QAbstractItemModel` populated from built-in `AstSymbol`s or ABI v2.2
 *        `PluginOutlineEntry` hierarchies with atomic per-revision replacement.
 */
class AstOutlineTreeModel : public QAbstractItemModel {
  Q_OBJECT

 public:
  struct Node {
    Node* parent = nullptr;
    int rowInParent = 0;
    uint16_t level = 0u;
    uint16_t kind = GRIDLOCK_OUTLINE_OTHER;
    uint32_t startLine = 0u;      ///< 0-based inclusive start line.
    uint32_t endLine = 0u;        ///< 0-based inclusive end line.
    uint32_t selectionLine = 0u;  ///< 0-based preferred click-to-jump line.
    QString label;
    QString detail;
    QString kindLabel;
    std::vector<std::unique_ptr<Node>> children;

    [[nodiscard]] int jumpLineOneBased() const noexcept {
      const uint32_t target = (selectionLine >= startLine && selectionLine <= endLine)
                                  ? selectionLine
                                  : startLine;
      return static_cast<int>(target) + 1;
    }
  };

  explicit AstOutlineTreeModel(QObject* parent = nullptr);
  ~AstOutlineTreeModel() override = default;

  /**
   * @brief Atomically replaces the tree from validated ABI v2.2 `entries` for `(sourcePath, revision)`.
   * @returns False if `revision` is stale (`revision < currentRevision` for the same `sourcePath`).
   */
  bool setPluginEntries(const QString& sourcePath,
                        uint64_t revision,
                        const std::vector<core::plugins::PluginOutlineEntry>& entries);

  /** @brief Atomically replaces the tree from built-in flat `AstSymbol`s for `(sourcePath, revision)`. */
  bool setAstSymbols(const QString& sourcePath,
                     uint64_t revision,
                     const std::vector<core::editor::AstSymbol>& symbols);

  /** @brief Clears all entries and resets revision tracking (e.g. on plugin unload or buffer close). */
  void clear();

  [[nodiscard]] QString sourcePath() const { return m_sourcePath; }
  [[nodiscard]] uint64_t revision() const noexcept { return m_revision; }
  [[nodiscard]] bool hasEntries() const noexcept { return !m_roots.empty(); }

  /** @brief Returns the node backing `index`, or `nullptr`. */
  [[nodiscard]] const Node* nodeForIndex(const QModelIndex& index) const noexcept;

  /** @brief Returns the 1-based jump line (`selectionLine + 1`, fallback `startLine + 1`), or `0` if invalid. */
  [[nodiscard]] int jumpLineOneBasedForIndex(const QModelIndex& index) const noexcept;

  QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

 private:
  QString m_sourcePath;
  uint64_t m_revision = 0u;
  bool m_hasRevision = false;
  std::vector<std::unique_ptr<Node>> m_roots;
};

/**
 * @class AstOutlinePanel
 * @brief Dockable/embeddable AST & Plugin Outline tree panel emitting `jumpToLineRequested`.
 */
class AstOutlinePanel : public QWidget {
  Q_OBJECT

 public:
  explicit AstOutlinePanel(QWidget* parent = nullptr);
  ~AstOutlinePanel() override = default;

  [[nodiscard]] AstOutlineTreeModel* model() noexcept { return &m_model; }
  [[nodiscard]] const AstOutlineTreeModel* model() const noexcept { return &m_model; }
  [[nodiscard]] QTreeView* treeView() const noexcept { return m_treeView; }

  /** @brief Binds this panel to `view`, synchronizing outline updates and click-to-jump navigation. */
  void attachToSourceCodeView(SourceCodeView* view);

  /** @brief Programmatically activates `index`, emitting `jumpToLineRequested`. */
  bool activateIndex(const QModelIndex& index);

  /** @brief Syncs outline entries immediately from the currently attached `SourceCodeView`. */
  void syncFromAttachedView();

 signals:
  void jumpToLineRequested(int lineOneBased);

 private:
  AstOutlineTreeModel m_model;
  QTreeView* m_treeView = nullptr;
  QPointer<SourceCodeView> m_view;
  QMetaObject::Connection m_outlineConn;
};

}  // namespace gridlock::ui
