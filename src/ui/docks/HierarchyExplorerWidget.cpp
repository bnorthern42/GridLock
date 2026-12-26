/**
 * @file HierarchyExplorerWidget.cpp
 * @brief Implementation of lazy `HierarchyTreeModel` and `HierarchyExplorerWidget`.
 */

#include "HierarchyExplorerWidget.hpp"

#include "QtAwesome.h"

#include "../../core/lsp/ClangdLspClient.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QShortcut>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <utility>

namespace gridlock::ui {

namespace {

[[nodiscard]] QIcon iconForHierarchyNode(const HierarchyTreeModel::Node& node,
                                         HierarchyExplorerMode mode,
                                         const core::ThemeManager::ThemePalette& pal) {
  if (node.isCycle) {
    return core::ThemeManager::faIcon(fa::fa_solid, fa::fa_rotate, QColor(pal.warningHex));
  }
  const int kind = node.symbolKind();
  if (node.isTypeItem || kind == 5 || kind == 23 || kind == 11) {
    const QColor col(kind == 23 ? pal.infoHex : pal.accentHex);
    return core::ThemeManager::faIcon(fa::fa_solid, fa::fa_cube, col);
  }
  if (kind == 6 || kind == 9) {
    return core::ThemeManager::faIcon(fa::fa_solid, fa::fa_code, QColor(pal.successHex));
  }
  if (node.parent != nullptr) {
    switch (mode) {
      case HierarchyExplorerMode::IncomingCalls:
        return core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrow_right, QColor(pal.infoHex));
      case HierarchyExplorerMode::OutgoingCalls:
        return core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrow_left, QColor(pal.accentHex));
      case HierarchyExplorerMode::Supertypes:
        return core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrow_up, QColor(pal.infoHex));
      case HierarchyExplorerMode::Subtypes:
        return core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrow_down, QColor(pal.successHex));
    }
  }
  return core::ThemeManager::faIcon(fa::fa_solid, fa::fa_diagram_project, QColor(pal.accentHex));
}

}  // namespace

QString HierarchyTreeModel::Node::displayName() const {
  return isTypeItem ? typeItem.name : callItem.name;
}

QString HierarchyTreeModel::Node::detailText() const {
  const QString baseDetail = isTypeItem ? typeItem.detail : callItem.detail;
  const QString file = QFileInfo(filePath()).fileName();
  const core::LspPosition jp = jumpPosition();
  QString loc = file.isEmpty() ? QString() : QStringLiteral("%1:%2").arg(file).arg(jp.line + 1);
  if (isCycle) {
    const QString cycleTag = HierarchyTreeModel::tr("(recursive cycle)");
    return loc.isEmpty() ? cycleTag : QStringLiteral("%1 · %2").arg(loc, cycleTag);
  }
  if (!baseDetail.isEmpty() && !loc.isEmpty()) {
    return QStringLiteral("%1 · %2").arg(baseDetail, loc);
  }
  return !loc.isEmpty() ? loc : baseDetail;
}

QString HierarchyTreeModel::Node::canonicalKey() const {
  return isTypeItem ? typeItem.canonicalKey() : callItem.canonicalKey();
}

QString HierarchyTreeModel::Node::filePath() const {
  return isTypeItem ? typeItem.filePath : callItem.filePath;
}

core::LspPosition HierarchyTreeModel::Node::jumpPosition() const noexcept {
  if (!isTypeItem && !fromRanges.isEmpty()) return fromRanges.first().start;
  return isTypeItem ? typeItem.selectionRange.start : callItem.selectionRange.start;
}

int HierarchyTreeModel::Node::symbolKind() const noexcept {
  return isTypeItem ? typeItem.kind : callItem.kind;
}

HierarchyTreeModel::HierarchyTreeModel(QObject* parent) : QAbstractItemModel(parent) {}

void HierarchyTreeModel::setExpandFetchers(CallExpandFn callFetcher, TypeExpandFn typeFetcher) {
  m_callFetcher = std::move(callFetcher);
  m_typeFetcher = std::move(typeFetcher);
}

void HierarchyTreeModel::setMode(HierarchyExplorerMode mode) {
  if (m_mode == mode) return;
  m_mode = mode;
}

void HierarchyTreeModel::clear() {
  beginResetModel();
  m_roots.clear();
  m_nodesById.clear();
  endResetModel();
}

void HierarchyTreeModel::setCallRoots(const QVector<core::LspCallHierarchyItem>& roots) {
  beginResetModel();
  m_roots.clear();
  m_nodesById.clear();
  m_roots.reserve(static_cast<size_t>(roots.size()));
  for (int i = 0; i < roots.size(); ++i) {
    auto n = std::make_unique<Node>();
    n->nodeId = m_nextNodeId++;
    n->rowInParent = i;
    n->isTypeItem = false;
    n->callItem = roots.at(i);
    n->ancestorKeys.insert(n->canonicalKey());
    m_nodesById.insert(n->nodeId, n.get());
    m_roots.push_back(std::move(n));
  }
  endResetModel();
}

void HierarchyTreeModel::setTypeRoots(const QVector<core::LspTypeHierarchyItem>& roots) {
  beginResetModel();
  m_roots.clear();
  m_nodesById.clear();
  m_roots.reserve(static_cast<size_t>(roots.size()));
  for (int i = 0; i < roots.size(); ++i) {
    auto n = std::make_unique<Node>();
    n->nodeId = m_nextNodeId++;
    n->rowInParent = i;
    n->isTypeItem = true;
    n->typeItem = roots.at(i);
    n->ancestorKeys.insert(n->canonicalKey());
    m_nodesById.insert(n->nodeId, n.get());
    m_roots.push_back(std::move(n));
  }
  endResetModel();
}

HierarchyTreeModel::Node* HierarchyTreeModel::mutableNodeForId(uint64_t nodeId) const noexcept {
  return m_nodesById.value(nodeId, nullptr);
}

QModelIndex HierarchyTreeModel::indexForNode(const Node* node) const {
  if (!node) return {};
  return createIndex(node->rowInParent, 0, const_cast<Node*>(node));
}

void HierarchyTreeModel::fulfillCallChildren(uint64_t nodeId,
                                             const QVector<core::LspCallHierarchyEdge>& edges) {
  Node* parentNode = mutableNodeForId(nodeId);
  if (!parentNode) return;
  parentNode->loading = false;
  parentNode->childrenLoaded = true;
  if (edges.isEmpty()) {
    const QModelIndex idx = indexForNode(parentNode);
    emit dataChanged(idx, idx);
    return;
  }

  const QModelIndex parentIdx = indexForNode(parentNode);
  const int firstRow = static_cast<int>(parentNode->children.size());
  const int lastRow = firstRow + static_cast<int>(edges.size()) - 1;
  beginInsertRows(parentIdx, firstRow, lastRow);
  for (int i = 0; i < edges.size(); ++i) {
    const auto& edge = edges.at(i);
    auto child = std::make_unique<Node>();
    child->nodeId = m_nextNodeId++;
    child->parent = parentNode;
    child->rowInParent = firstRow + i;
    child->isTypeItem = false;
    child->callItem = edge.item;
    child->fromRanges = edge.fromRanges;
    const QString cKey = child->canonicalKey();
    child->isCycle = parentNode->ancestorKeys.contains(cKey);
    child->ancestorKeys = parentNode->ancestorKeys;
    child->ancestorKeys.insert(cKey);
    if (child->isCycle) child->childrenLoaded = true;
    m_nodesById.insert(child->nodeId, child.get());
    parentNode->children.push_back(std::move(child));
  }
  endInsertRows();
}

void HierarchyTreeModel::fulfillTypeChildren(uint64_t nodeId,
                                             const QVector<core::LspTypeHierarchyItem>& items) {
  Node* parentNode = mutableNodeForId(nodeId);
  if (!parentNode) return;
  parentNode->loading = false;
  parentNode->childrenLoaded = true;
  if (items.isEmpty()) {
    const QModelIndex idx = indexForNode(parentNode);
    emit dataChanged(idx, idx);
    return;
  }

  const QModelIndex parentIdx = indexForNode(parentNode);
  const int firstRow = static_cast<int>(parentNode->children.size());
  const int lastRow = firstRow + static_cast<int>(items.size()) - 1;
  beginInsertRows(parentIdx, firstRow, lastRow);
  for (int i = 0; i < items.size(); ++i) {
    auto child = std::make_unique<Node>();
    child->nodeId = m_nextNodeId++;
    child->parent = parentNode;
    child->rowInParent = firstRow + i;
    child->isTypeItem = true;
    child->typeItem = items.at(i);
    const QString cKey = child->canonicalKey();
    child->isCycle = parentNode->ancestorKeys.contains(cKey);
    child->ancestorKeys = parentNode->ancestorKeys;
    child->ancestorKeys.insert(cKey);
    if (child->isCycle) child->childrenLoaded = true;
    m_nodesById.insert(child->nodeId, child.get());
    parentNode->children.push_back(std::move(child));
  }
  endInsertRows();
}

const HierarchyTreeModel::Node* HierarchyTreeModel::nodeForIndex(
    const QModelIndex& index) const noexcept {
  return index.isValid() ? static_cast<const Node*>(index.internalPointer()) : nullptr;
}

QModelIndex HierarchyTreeModel::index(int row, int column, const QModelIndex& parent) const {
  if (row < 0 || column < 0 || column >= 2) return {};
  if (!parent.isValid()) {
    if (static_cast<size_t>(row) >= m_roots.size()) return {};
    return createIndex(row, column, m_roots[static_cast<size_t>(row)].get());
  }
  const Node* pNode = nodeForIndex(parent);
  if (!pNode || static_cast<size_t>(row) >= pNode->children.size()) return {};
  return createIndex(row, column, pNode->children[static_cast<size_t>(row)].get());
}

QModelIndex HierarchyTreeModel::parent(const QModelIndex& child) const {
  const Node* cNode = nodeForIndex(child);
  if (!cNode || !cNode->parent) return {};
  return createIndex(cNode->parent->rowInParent, 0, cNode->parent);
}

int HierarchyTreeModel::rowCount(const QModelIndex& parent) const {
  if (!parent.isValid()) return static_cast<int>(m_roots.size());
  const Node* pNode = nodeForIndex(parent);
  return pNode ? static_cast<int>(pNode->children.size()) : 0;
}

int HierarchyTreeModel::columnCount(const QModelIndex&) const { return 2; }

QVariant HierarchyTreeModel::data(const QModelIndex& index, int role) const {
  const Node* node = nodeForIndex(index);
  if (!node) return {};

  if (role == Qt::DisplayRole) {
    return (index.column() == 0) ? node->displayName() : node->detailText();
  }
  if (role == Qt::DecorationRole && index.column() == 0) {
    return iconForHierarchyNode(*node, m_mode, core::ThemeManager::activePalette());
  }
  if (role == Qt::ToolTipRole) {
    return QStringLiteral("%1 (%2)").arg(node->displayName(), node->detailText());
  }
  return {};
}

bool HierarchyTreeModel::hasChildren(const QModelIndex& parent) const {
  if (!parent.isValid()) return !m_roots.empty();
  const Node* node = nodeForIndex(parent);
  if (!node) return false;
  if (node->isCycle) return false;
  if (!node->childrenLoaded) return true;
  return !node->children.empty();
}

bool HierarchyTreeModel::canFetchMore(const QModelIndex& parent) const {
  if (!parent.isValid()) return false;
  const Node* node = nodeForIndex(parent);
  return node != nullptr && !node->isCycle && !node->childrenLoaded && !node->loading;
}

void HierarchyTreeModel::fetchMore(const QModelIndex& parent) {
  if (!parent.isValid()) return;
  Node* node = static_cast<Node*>(parent.internalPointer());
  if (!node || node->isCycle || node->childrenLoaded || node->loading) return;
  node->loading = true;
  if (node->isTypeItem) {
    if (m_typeFetcher) m_typeFetcher(node->nodeId, m_mode, node->typeItem);
  } else {
    if (m_callFetcher) m_callFetcher(node->nodeId, m_mode, node->callItem);
  }
}

HierarchyExplorerWidget::HierarchyExplorerWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("HierarchyExplorerWidget"));
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  layout->setSpacing(4);

  auto* bar = new QHBoxLayout();
  bar->setContentsMargins(0, 0, 0, 0);
  bar->setSpacing(4);

  auto makeToggleBtn = [this](const QString& text, const QString& tip, HierarchyExplorerMode m) {
    auto* b = new QToolButton(this);
    b->setText(text);
    b->setToolTip(tip);
    b->setCheckable(true);
    b->setAutoRaise(true);
    connect(b, &QToolButton::clicked, this, [this, m]() { setMode(m); });
    return b;
  };
  m_incomingBtn = makeToggleBtn(tr("Callers"), tr("Incoming callers (callHierarchy/incomingCalls)"),
                                HierarchyExplorerMode::IncomingCalls);
  m_outgoingBtn = makeToggleBtn(tr("Callees"), tr("Outgoing callees (callHierarchy/outgoingCalls)"),
                                HierarchyExplorerMode::OutgoingCalls);
  m_superBtn = makeToggleBtn(tr("Supertypes"), tr("Base classes / structs (typeHierarchy/supertypes)"),
                             HierarchyExplorerMode::Supertypes);
  m_subBtn = makeToggleBtn(tr("Subtypes"), tr("Derived classes / structs (typeHierarchy/subtypes)"),
                           HierarchyExplorerMode::Subtypes);

  bar->addWidget(m_incomingBtn);
  bar->addWidget(m_outgoingBtn);
  bar->addWidget(m_superBtn);
  bar->addWidget(m_subBtn);
  bar->addStretch(1);
  layout->addLayout(bar);

  m_model = new HierarchyTreeModel(this);
  m_model->setExpandFetchers(
      [this](uint64_t nodeId, HierarchyExplorerMode mode, const core::LspCallHierarchyItem& item) {
        const int reqId =
            (mode == HierarchyExplorerMode::OutgoingCalls)
                ? core::ClangdLspClient::instance().requestCallHierarchyOutgoingAsync(item)
                : core::ClangdLspClient::instance().requestCallHierarchyIncomingAsync(item);
        if (reqId > 0) {
          m_pendingNodeByReqId.insert(reqId, nodeId);
        } else {
          m_model->fulfillCallChildren(nodeId, {});
        }
      },
      [this](uint64_t nodeId, HierarchyExplorerMode mode, const core::LspTypeHierarchyItem& item) {
        const int reqId =
            (mode == HierarchyExplorerMode::Subtypes)
                ? core::ClangdLspClient::instance().requestTypeHierarchySubtypesAsync(item)
                : core::ClangdLspClient::instance().requestTypeHierarchySupertypesAsync(item);
        if (reqId > 0) {
          m_pendingNodeByReqId.insert(reqId, nodeId);
        } else {
          m_model->fulfillTypeChildren(nodeId, {});
        }
      });

  m_treeView = new QTreeView(this);
  m_treeView->setObjectName(QStringLiteral("hierarchyTreeView"));
  m_treeView->setModel(m_model);
  m_treeView->setAlternatingRowColors(true);
  m_treeView->setUniformRowHeights(true);
  m_treeView->header()->setStretchLastSection(true);
  m_treeView->header()->setSectionResizeMode(0, QHeaderView::Interactive);
  m_treeView->setColumnWidth(0, 220);
  layout->addWidget(m_treeView, 1);

  m_statusLabel = new QLabel(
      tr("Use Ctrl+Alt+H (Call Hierarchy) or Shift+Alt+H (Type Hierarchy) on a symbol."), this);
  m_statusLabel->setWordWrap(true);
  layout->addWidget(m_statusLabel);

  connect(m_treeView, &QTreeView::clicked, this,
          [this](const QModelIndex& idx) { emitNodeNavigation(idx, false); });
  connect(m_treeView, &QTreeView::doubleClicked, this,
          [this](const QModelIndex& idx) { emitNodeNavigation(idx, true); });
  auto bindEnterShortcut = [this](Qt::Key key) {
    auto* sc = new QShortcut(QKeySequence(key), m_treeView);
    sc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(sc, &QShortcut::activated, this, [this]() {
      if (m_treeView && m_treeView->currentIndex().isValid()) {
        emitNodeNavigation(m_treeView->currentIndex(), true);
      }
    });
  };
  bindEnterShortcut(Qt::Key_Return);
  bindEnterShortcut(Qt::Key_Enter);

  auto& lsp = core::ClangdLspClient::instance();
  connect(&lsp, &core::ClangdLspClient::callHierarchyPrepared, this,
          [this](quint64 seq, const QString&, const QVector<core::LspCallHierarchyItem>& items) {
            if (seq != m_pendingPrepareSeq) return;
            m_cachedCallRoots = items;
            m_cachedTypeRoots.clear();
            m_model->setCallRoots(items);
            m_statusLabel->setText(items.isEmpty()
                                       ? tr("No call hierarchy symbol found at cursor.")
                                       : tr("%1 root symbol(s) loaded.").arg(items.size()));
            if (!items.isEmpty()) m_treeView->expand(m_model->index(0, 0));
          });
  connect(&lsp, &core::ClangdLspClient::typeHierarchyPrepared, this,
          [this](quint64 seq, const QString&, const QVector<core::LspTypeHierarchyItem>& items) {
            if (seq != m_pendingPrepareSeq) return;
            m_cachedTypeRoots = items;
            m_cachedCallRoots.clear();
            m_model->setTypeRoots(items);
            m_statusLabel->setText(items.isEmpty()
                                       ? tr("No type hierarchy symbol found at cursor.")
                                       : tr("%1 root type(s) loaded.").arg(items.size()));
            if (!items.isEmpty()) m_treeView->expand(m_model->index(0, 0));
          });
  connect(&lsp, &core::ClangdLspClient::callHierarchyIncomingReady, this,
          [this](int reqId, const QVector<core::LspCallHierarchyEdge>& calls) {
            if (!m_pendingNodeByReqId.contains(reqId)) return;
            m_model->fulfillCallChildren(m_pendingNodeByReqId.take(reqId), calls);
          });
  connect(&lsp, &core::ClangdLspClient::callHierarchyOutgoingReady, this,
          [this](int reqId, const QVector<core::LspCallHierarchyEdge>& calls) {
            if (!m_pendingNodeByReqId.contains(reqId)) return;
            m_model->fulfillCallChildren(m_pendingNodeByReqId.take(reqId), calls);
          });
  connect(&lsp, &core::ClangdLspClient::typeHierarchySupertypesReady, this,
          [this](int reqId, const QVector<core::LspTypeHierarchyItem>& items) {
            if (!m_pendingNodeByReqId.contains(reqId)) return;
            m_model->fulfillTypeChildren(m_pendingNodeByReqId.take(reqId), items);
          });
  connect(&lsp, &core::ClangdLspClient::typeHierarchySubtypesReady, this,
          [this](int reqId, const QVector<core::LspTypeHierarchyItem>& items) {
            if (!m_pendingNodeByReqId.contains(reqId)) return;
            m_model->fulfillTypeChildren(m_pendingNodeByReqId.take(reqId), items);
          });

  updateModeButtonStates();
  reloadStyle();
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeChanged,
          this, [this](const QString&) { reloadStyle(); });
}

void HierarchyExplorerWidget::showCallHierarchy(const QString& filePath,
                                                const QString& sourceText,
                                                int zeroLine,
                                                int zeroCol) {
  if (mode() != HierarchyExplorerMode::IncomingCalls &&
      mode() != HierarchyExplorerMode::OutgoingCalls) {
    m_model->setMode(HierarchyExplorerMode::IncomingCalls);
    updateModeButtonStates();
  }
  m_pendingNodeByReqId.clear();
  m_statusLabel->setText(tr("Querying LSP Call Hierarchy..."));
  m_pendingPrepareSeq = core::ClangdLspClient::instance().prepareCallHierarchyAsync(
      filePath, sourceText, core::LspPosition{zeroLine, zeroCol});
  if (m_pendingPrepareSeq == 0) {
    m_cachedCallRoots.clear();
    m_model->clear();
    if (m_statusLabel) {
      m_statusLabel->setText(tr("clangd is not running; open a C/C++ project to query Call Hierarchy."));
    }
  }
}

void HierarchyExplorerWidget::showTypeHierarchy(const QString& filePath,
                                                const QString& sourceText,
                                                int zeroLine,
                                                int zeroCol) {
  if (mode() != HierarchyExplorerMode::Supertypes &&
      mode() != HierarchyExplorerMode::Subtypes) {
    m_model->setMode(HierarchyExplorerMode::Supertypes);
    updateModeButtonStates();
  }
  m_pendingNodeByReqId.clear();
  m_statusLabel->setText(tr("Querying LSP Type Hierarchy..."));
  m_pendingPrepareSeq = core::ClangdLspClient::instance().prepareTypeHierarchyAsync(
      filePath, sourceText, core::LspPosition{zeroLine, zeroCol});
  if (m_pendingPrepareSeq == 0) {
    m_cachedTypeRoots.clear();
    m_model->clear();
    if (m_statusLabel) {
      m_statusLabel->setText(tr("clangd is not running; open a C/C++ project to query Type Hierarchy."));
    }
  }
}

void HierarchyExplorerWidget::setMode(HierarchyExplorerMode mode) {
  m_model->setMode(mode);
  updateModeButtonStates();
  reDispatchRootsForCurrentMode();
}

HierarchyExplorerMode HierarchyExplorerWidget::mode() const noexcept {
  return m_model->mode();
}

void HierarchyExplorerWidget::reDispatchRootsForCurrentMode() {
  m_pendingNodeByReqId.clear();
  const auto m = m_model->mode();
  if (m == HierarchyExplorerMode::IncomingCalls || m == HierarchyExplorerMode::OutgoingCalls) {
    if (!m_cachedCallRoots.isEmpty()) {
      m_model->setCallRoots(m_cachedCallRoots);
      if (m_treeView) m_treeView->expand(m_model->index(0, 0));
      if (m_statusLabel) m_statusLabel->setText(tr("%1 root symbol(s) loaded.").arg(m_cachedCallRoots.size()));
    } else {
      m_model->clear();
      if (m_statusLabel) {
        m_statusLabel->setText(tr("No call hierarchy loaded. Press Ctrl+Alt+H on a symbol."));
      }
    }
  } else {
    if (!m_cachedTypeRoots.isEmpty()) {
      m_model->setTypeRoots(m_cachedTypeRoots);
      if (m_treeView) m_treeView->expand(m_model->index(0, 0));
      if (m_statusLabel) m_statusLabel->setText(tr("%1 root type(s) loaded.").arg(m_cachedTypeRoots.size()));
    } else {
      m_model->clear();
      if (m_statusLabel) {
        m_statusLabel->setText(tr("No type hierarchy loaded. Press Shift+Alt+H on a class or struct."));
      }
    }
  }
}

void HierarchyExplorerWidget::updateModeButtonStates() {
  const auto m = m_model->mode();
  if (m_incomingBtn) m_incomingBtn->setChecked(m == HierarchyExplorerMode::IncomingCalls);
  if (m_outgoingBtn) m_outgoingBtn->setChecked(m == HierarchyExplorerMode::OutgoingCalls);
  if (m_superBtn) m_superBtn->setChecked(m == HierarchyExplorerMode::Supertypes);
  if (m_subBtn) m_subBtn->setChecked(m == HierarchyExplorerMode::Subtypes);
}

void HierarchyExplorerWidget::emitNodeNavigation(const QModelIndex& index, bool isJump) {
  const auto* node = m_model->nodeForIndex(index);
  if (!node || node->filePath().isEmpty()) return;
  const core::LspPosition jp = node->jumpPosition();
  if (isJump) {
    emit locationJumpRequested(node->filePath(), jp.line + 1, jp.character);
  } else {
    emit locationPreviewRequested(node->filePath(), jp.line + 1, jp.character);
  }
}

void HierarchyExplorerWidget::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QString uiPt = QString::number((std::max)(8.0, uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0), 'f', 1);
  if (m_statusLabel) {
    m_statusLabel->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt;").arg(pal.mutedTextHex, uiPt));
  }
  if (m_incomingBtn) {
    m_incomingBtn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrow_right, QColor(pal.infoHex)));
  }
  if (m_outgoingBtn) {
    m_outgoingBtn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrow_left, QColor(pal.accentHex)));
  }
  if (m_superBtn) {
    m_superBtn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrow_up, QColor(pal.infoHex)));
  }
  if (m_subBtn) {
    m_subBtn->setIcon(core::ThemeManager::faIcon(fa::fa_solid, fa::fa_arrow_down, QColor(pal.successHex)));
  }
}

}  // namespace gridlock::ui
