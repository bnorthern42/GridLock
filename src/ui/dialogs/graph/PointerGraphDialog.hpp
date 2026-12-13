/**
 * @file PointerGraphDialog.hpp
 * @brief Interactive 2D pointer and struct graph canvas dialog with layered DAG layout,
 *        zoom/minimap viewport, per-node display controls, and SVG/PNG export.
 */

#pragma once

#include <QCheckBox>
#include <QCompleter>
#include <QDialog>
#include <QGraphicsScene>
#include <QLabel>
#include <QLineEdit>
#include <QHash>
#include <QPointF>
#include <QPointer>
#include <QPushButton>
#include <QRectF>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QStringListModel>
#include <QVariantList>
#include <QVector>

#include "../../../core/hpc/IBackendCoordinator.hpp"
#include <algorithm>
#include <utility>

namespace gridlock::ui {

class PointerGraphNodeItem;
class PointerGraphEdgeItem;
class PointerGraphView;

/**
 * @class PointerGraphDialog
 * @brief Modeless interactive 2D object and pointer graph visualizer window.
 */
class PointerGraphDialog : public QDialog {
  Q_OBJECT

 public:
  /**
   * @struct StructFieldEntry
   * @brief Single member row displayed inside a graphed struct or class card.
   */
  struct StructFieldEntry {
    QString name;   ///< Member identifier (e.g., "next", "mesh", "dims").
    QString value;  ///< Formatted runtime value or pointer address (e.g., "0x7fff2000", "{...}").
    QString type;   ///< Static C/C++ type string (e.g., "Node*", "MeshCfg", "double").
  };

  /**
   * @struct NodeDisplayOptions
   * @brief Per-node UI customization state preserved across debugger stop refreshes.
   */
  struct NodeDisplayOptions {
    QSet<QString> hiddenFields; ///< Suppressed field names collapsed into the hidden-fields pill.
    bool horizontal = false;    ///< True for horizontal tabular column layout, false for vertical rows.
    bool expandedWidth = false; ///< True to expand card width (capped at 900px) to fit un-elided values.
    QString formatOverride;     ///< Scalar display format: `""` (Auto), `"x"` (Hex), `"d"` (Dec), `"b"` (Bin).
  };

  explicit PointerGraphDialog(::IBackendCoordinator* coordinator = nullptr,
                              QWidget* parent = nullptr);
  ~PointerGraphDialog() override = default;

  void setCoordinator(::IBackendCoordinator* coordinator);
  void setFocusedRank(int rankId) { m_focusedRank = (std::max)(0, rankId); }

  bool isAutoRefreshEnabled() const;
  void setAutoRefreshEnabled(bool enabled);

  bool isPruneUnreferencedEnabled() const;
  void setPruneUnreferencedEnabled(bool enabled);

  QStringList pinnedRootExpressions() const { return m_rootExpressions; }
  void pinRootExpression(const QString& expression);
  bool unpinRootExpression(const QString& expression, bool pruneOrphans = true);

  void addAndEvaluateRootExpression(const QString& expression,
                                    const QString& typeHint = QString(),
                                    const QString& valueHint = QString());

  void upsertStructNode(const QString& expression,
                        const QString& typeName,
                        const QString& address,
                        const QVector<StructFieldEntry>& fields,
                        const QString& parentExpr = QString(),
                        const QString& parentField = QString());

  bool connectPointerField(const QString& sourceExpr,
                           const QString& fieldName,
                           const QString& targetAddressOrExpr);

  void graphExpression(const QString& expression,
                       const QString& typeHint = QString(),
                       const QString& valueHint = QString());

  bool expandNode(const QString& nodeExprOrAddr);
  void expandNodeField(const QString& nodeExpr, const QString& fieldName);
  void expandAllPointersOneHop();

  void autoLayoutNodes(bool resetManualPositions = false);
  void resetLayoutAndRelayoutDag();
  void clearGraph();
  bool canUndoClear() const { return m_hasUndoSnapshot; }
  bool undoClearGraph();
  bool undoClear() { return undoClearGraph(); }

  int nodeCount() const { return m_nodes.size(); }
  int edgeCount() const { return m_edges.size(); }
  bool hasCycleOrSharedAlias() const { return m_hasCycleOrSharedAlias; }

  bool nodeHasField(const QString& nodeExpr, const QString& fieldName) const;
  /** @brief Returns the active rendered value of @p fieldName on @p nodeExpr (reflecting `/x`, `/d`, `/b` overrides). */
  QString fieldValue(const QString& nodeExpr, const QString& fieldName) const;
  bool isFieldMutated(const QString& nodeExpr, const QString& fieldName) const;
  QString fieldMutationSummary(const QString& nodeExpr, const QString& fieldName) const;
  int mutatedFieldCount() const;
  int stopRefreshCount() const { return m_stopRefreshCount; }

  /// @name Layout, Tooltip & Position Inspection
  /// @{
  /// @brief Returns the scene position of `nodeExprOrAddr`.
  QPointF nodePosition(const QString& nodeExprOrAddr) const;
  /// @brief Moves `nodeExprOrAddr` to scene position `pos`.
  bool setNodePosition(const QString& nodeExprOrAddr, const QPointF& pos);
  /// @brief Returns true if `nodeExprOrAddr` has been dragged to a manual scene coordinate.
  bool isNodeManuallyPositioned(const QString& nodeExprOrAddr) const;
  /// @brief Returns the topological BFS depth layer of `nodeExprOrAddr`.
  int nodeLayer(const QString& nodeExprOrAddr) const;
  /// @brief Returns the bounding card size in scene units for `nodeExprOrAddr`.
  QSizeF nodeCardSize(const QString& nodeExprOrAddr) const;
  /// @brief Returns tooltip text for `nodeExprOrAddr` at item-local coordinate `itemLocalPos`.
  QString nodeTooltipAt(const QString& nodeExprOrAddr, const QPointF& itemLocalPos) const;
  /// @brief Returns tooltip text for `fieldName` on `nodeExprOrAddr`.
  QString nodeFieldTooltip(const QString& nodeExprOrAddr, const QString& fieldName) const;
  /// @brief Returns placeholder status text when a node has no expanded fields.
  QString nodePlaceholderText(const QString& nodeExprOrAddr) const;
  /// @brief Returns the resolved target address or expression for edge `(sourceExprOrAddr, fieldName)`.
  QString edgeTargetAddressOrExpr(const QString& sourceExprOrAddr, const QString& fieldName) const;
  /// @brief Returns true if edge `(sourceExprOrAddr, fieldName)` forms a cycle or alias back-edge.
  bool isEdgeCycleOrAlias(const QString& sourceExprOrAddr, const QString& fieldName) const;
  /// @}

  /// @name Per-Node Field Suppression, Orientation, Width & Format Overrides
  /// @{
  /// @brief Hides or shows `fieldName` on `nodeExprOrAddr`.
  bool setNodeFieldHidden(const QString& nodeExprOrAddr, const QString& fieldName, bool hidden);
  /// @brief Restores all hidden fields on `nodeExprOrAddr`.
  bool restoreAllHiddenFields(const QString& nodeExprOrAddr);
  /// @brief Returns the count of hidden fields on `nodeExprOrAddr`.
  int hiddenFieldCount(const QString& nodeExprOrAddr) const;
  /// @brief Returns the count of visible fields on `nodeExprOrAddr`.
  int visibleFieldCount(const QString& nodeExprOrAddr) const;
  /// @brief Returns the badge text summarizing hidden fields on `nodeExprOrAddr`.
  QString hiddenFieldsBadgeText(const QString& nodeExprOrAddr) const;

  /// @brief Sets horizontal vs vertical field layout orientation on `nodeExprOrAddr`.
  bool setNodeHorizontal(const QString& nodeExprOrAddr, bool horizontal);
  /// @brief Toggles horizontal/vertical layout orientation on `nodeExprOrAddr`.
  bool toggleNodeOrientation(const QString& nodeExprOrAddr);
  /// @brief Returns true if `nodeExprOrAddr` uses horizontal layout.
  bool isNodeHorizontal(const QString& nodeExprOrAddr) const;

  /// @brief Enables or disables expanded card width on `nodeExprOrAddr`.
  bool setNodeExpandedWidth(const QString& nodeExprOrAddr, bool expanded);
  /// @brief Toggles expanded card width on `nodeExprOrAddr`.
  bool toggleNodeExpandedWidth(const QString& nodeExprOrAddr);
  /// @brief Returns true if `nodeExprOrAddr` uses expanded card width.
  bool isNodeExpandedWidth(const QString& nodeExprOrAddr) const;

  /// @brief Sets an explicit display format override (`/x`, `/d`, `/b`) on `nodeExprOrAddr`.
  bool setNodeFormatOverride(const QString& nodeExprOrAddr, const QString& formatOverride);
  /// @brief Returns the active display format override for `nodeExprOrAddr`.
  QString nodeFormatOverride(const QString& nodeExprOrAddr) const;
  /// @}

  /// @name Viewport Zoom, Minimap & High-Resolution SVG/PNG Export
  /// @{
  /// @brief Returns the current graphics view zoom scale factor.
  double zoomFactor() const;
  /// @brief Sets the graphics view zoom scale factor.
  void setZoomFactor(double factor);
  /// @brief Resets zoom to 1.0x.
  void resetZoom();
  /// @brief Fits the full pointer graph inside the viewport.
  void fitGraphInView();
  /// @brief Returns the viewport rectangle projected into minimap coordinates.
  QRectF minimapViewportRect() const;

  /// @brief Exports the pointer graph scene to a high-resolution PNG file at `filePath`.
  bool exportGraphToPng(const QString& filePath);
  /// @brief Exports the pointer graph scene to a vector SVG file at `filePath`.
  bool exportGraphToSvg(const QString& filePath);
  /// @}

  /// @name Live Symbol & Variable Autocomplete
  /// @{
  /// @brief Updates autocomplete candidates for the root expression input.
  void setCompletionCandidates(const QStringList& candidates);
  /// @brief Returns the active completion candidate list.
  QStringList completionCandidates() const { return m_completionCandidates; }
  /// @brief Returns the `QCompleter` bound to the root expression input.
  QCompleter* expressionCompleter() const { return m_completer; }
  /// @brief Returns the root expression `QLineEdit`.
  QLineEdit* rootInputEdit() const { return m_rootEdit; }
  /// @brief Sets the root expression input text.
  void setRootInputText(const QString& text);
  /// @}

  /** @brief Clamps dialog minimum size, width/height, and position to fit within @p availGeometry (or active screen). */
  void clampToAvailableGeometry(const QRect& availGeometry = QRect());
  /** @brief Updates control minimum heights from current fontMetrics() (`std::max(24, fontMetrics().height() + 8)`). */
  void updateControlMinimumHeights();

 signals:
  void nodeExpansionRequested(const QString& nodeExpression, const QString& queryExpression);

 public slots:
  Q_INVOKABLE void reloadStyle();
  void refreshPinnedRoots();
  void onTargetStopped(int rankId);
  void onVariableChildrenUpdated(int rank,
                                 const QString& parentExpression,
                                 const QVariantList& children);

 private:
  void setupUi();
  void recomputeCyclesAndRefreshEdges();
  void syncNodeRootFlags();
  void applyDisplayOptionsToNode(PointerGraphNodeItem* node);
  void recordManualNodePosition(PointerGraphNodeItem* node);
  void placeNewNodeIncrementally(PointerGraphNodeItem* node, const PointerGraphNodeItem* parentNode);
  void reconcileEdgesForUpdatedNode(PointerGraphNodeItem* node, const QVector<StructFieldEntry>& fields);
  void removeEdge(PointerGraphEdgeItem* edge);
  void removeNode(PointerGraphNodeItem* node);
  void pruneUnreferencedNodes();
  QString canonicalNodeKey(const PointerGraphNodeItem* node) const;
  PointerGraphNodeItem* findNode(const QString& exprOrAddr) const;
  bool isNodePinnedRoot(const PointerGraphNodeItem* node) const;

  static QString normalizeHexAddress(const QString& rawAddr);
  static QString normalizeFormatCode(const QString& rawFormat);

  struct NodeSnapshot {
    QString expr, typeName, address;
    QVector<StructFieldEntry> fields;
    QPointF pos;
  };
  struct EdgeSnapshot { QString srcExpr, fieldName, dstKey; };
  struct GraphUndoSnapshot {
    QVector<NodeSnapshot> nodes;
    QVector<EdgeSnapshot> edges;
    QStringList roots;
    QString rootInput;
    QHash<QString, QPointF> pinnedPositions;
    QHash<QString, NodeDisplayOptions> displayOptions;
    QHash<QString, QHash<QString, QString>> previousFieldValues, mutatedTransitions;
  };

  QPointer<::IBackendCoordinator> m_coordinator;
  int m_focusedRank = 0;
  int m_stopRefreshCount = 0;
  bool m_suppressPositionPinning = false;
  bool m_inBulkAutoExpand = false;

  QLineEdit* m_rootEdit = nullptr;
  QCompleter* m_completer = nullptr;
  QStringListModel* m_completerModel = nullptr;
  QStringList m_completionCandidates;
  QPushButton* m_addBtn = nullptr;
  QPushButton* m_refreshBtn = nullptr;
  QCheckBox* m_autoRefreshCheck = nullptr;
  QCheckBox* m_pruneCheck = nullptr;
  QPushButton* m_layoutBtn = nullptr;
  QPushButton* m_expandHopBtn = nullptr;
  QPushButton* m_clearBtn = nullptr;
  QPushButton* m_undoClearBtn = nullptr;
  QPushButton* m_exportMenuBtn = nullptr;
  QPushButton* m_exportSvgBtn = nullptr;
  QPushButton* m_exportPngBtn = nullptr;
  QPushButton* m_resetZoomBtn = nullptr;
  QPushButton* m_fitBtn = nullptr;
  QLabel* m_statusLabel = nullptr;
  QPushButton* m_closeBtn = nullptr;
  QGraphicsScene* m_scene = nullptr;
  PointerGraphView* m_view = nullptr;

  QStringList m_rootExpressions;
  QHash<QString, QPointF> m_pinnedPositions;
  QHash<QString, int> m_nodeLayers;
  QHash<QString, NodeDisplayOptions> m_displayOptions;
  QHash<QString, QHash<QString, QString>> m_previousFieldValues;
  QHash<QString, QHash<QString, QString>> m_mutatedFieldTransitions;
  QVector<PointerGraphNodeItem*> m_nodes;
  QHash<QString, PointerGraphNodeItem*> m_nodesByExpr;
  QHash<QString, PointerGraphNodeItem*> m_nodesByAddress;
  QVector<PointerGraphEdgeItem*> m_edges;
  QHash<QString, std::pair<QString, QString>> m_pendingParentLinks;
  QHash<QString, std::pair<QString, QString>> m_pendingTypeValueHints;
  QHash<QString, QString> m_pendingQueryToNodeExpr;
  QSet<QString> m_pendingExpandNodes;
  QSet<QString> m_autoExpandRoots;
  bool m_hasCycleOrSharedAlias = false;
  bool m_hasUndoSnapshot = false;
  GraphUndoSnapshot m_undoSnapshot;
};

}  // namespace gridlock::ui
