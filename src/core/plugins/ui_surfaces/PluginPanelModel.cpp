/**
 * @file PluginPanelModel.cpp
 * @brief Implementation of `PluginPanelModel` (`QAbstractItemModel`) for declarative plugin panels.
 */

#include "PluginPanelModel.hpp"

#include <algorithm>
#include <unordered_map>

namespace gridlock::core::plugins {

PluginPanelModel::PluginPanelModel(GridLockPanelKind kind,
                                   const QStringList& headers,
                                   QObject* parent)
    : QAbstractItemModel(parent),
      m_kind(kind),
      m_headers(headers),
      m_root(std::make_unique<PanelNode>()) {}

void PluginPanelModel::setColorTokenResolver(ColorTokenResolver resolver) {
  m_colorResolver = std::move(resolver);
  const int cols = columnCount();
  if (cols <= 0) return;
  auto emitRecursive = [&](auto&& self, const QModelIndex& parentIdx) -> void {
    const int rows = rowCount(parentIdx);
    if (rows <= 0) return;
    emit dataChanged(index(0, 0, parentIdx), index(rows - 1, cols - 1, parentIdx), {Qt::ForegroundRole});
    if (m_kind == GRIDLOCK_PANEL_TREE) {
      for (int r = 0; r < rows; ++r) {
        self(self, index(r, 0, parentIdx));
      }
    }
  };
  emitRecursive(emitRecursive, QModelIndex());
}

void PluginPanelModel::replaceRows(const QVector<PluginPanelRowData>& rows) {
  beginResetModel();
  m_root = std::make_unique<PanelNode>();

  if (m_kind == GRIDLOCK_PANEL_TREE) {
    std::unordered_map<QString, PanelNode*> byId;
    byId.reserve(static_cast<size_t>(rows.size()));
    for (const auto& r : rows) {
      auto node = std::make_unique<PanelNode>();
      node->rowId = r.rowId;
      node->cells = r.cells;
      node->colorToken = r.colorToken;
      node->tooltip = r.tooltip;

      PanelNode* parentNode = m_root.get();
      if (!r.parentRowId.isEmpty()) {
        if (const auto pit = byId.find(r.parentRowId); pit != byId.end()) {
          parentNode = pit->second;
        }
      }
      node->parent = parentNode;
      PanelNode* raw = node.get();
      parentNode->children.push_back(std::move(node));
      if (!raw->rowId.isEmpty()) byId[raw->rowId] = raw;
    }
  } else {
    m_root->children.reserve(static_cast<size_t>(rows.size()));
    for (const auto& r : rows) {
      auto node = std::make_unique<PanelNode>();
      node->rowId = r.rowId;
      node->cells = r.cells;
      node->colorToken = r.colorToken;
      node->tooltip = r.tooltip;
      node->parent = m_root.get();
      m_root->children.push_back(std::move(node));
    }
  }
  endResetModel();
}

QString PluginPanelModel::plainText() const {
  QStringList lines;
  if (!m_root) return QString();
  lines.reserve(static_cast<qsizetype>(m_root->children.size()));
  for (const auto& ch : m_root->children) {
    if (ch) lines.append(ch->cells.join(QStringLiteral("\t")));
  }
  return lines.join(QLatin1Char('\n'));
}

PluginPanelModel::PanelNode* PluginPanelModel::nodeFromIndex(const QModelIndex& index) const {
  if (!index.isValid()) return m_root.get();
  return static_cast<PanelNode*>(index.internalPointer());
}

QModelIndex PluginPanelModel::index(int row, int column, const QModelIndex& parent) const {
  if (!hasIndex(row, column, parent)) return QModelIndex();
  PanelNode* parentNode = nodeFromIndex(parent);
  if (!parentNode || row < 0 || row >= static_cast<int>(parentNode->children.size())) return QModelIndex();
  return createIndex(row, column, parentNode->children[static_cast<size_t>(row)].get());
}

QModelIndex PluginPanelModel::parent(const QModelIndex& child) const {
  if (!child.isValid()) return QModelIndex();
  PanelNode* node = nodeFromIndex(child);
  if (!node || !node->parent || node->parent == m_root.get()) return QModelIndex();
  PanelNode* parentNode = node->parent;
  PanelNode* grandParent = parentNode->parent ? parentNode->parent : m_root.get();
  for (size_t i = 0; i < grandParent->children.size(); ++i) {
    if (grandParent->children[i].get() == parentNode) {
      return createIndex(static_cast<int>(i), 0, parentNode);
    }
  }
  return QModelIndex();
}

int PluginPanelModel::rowCount(const QModelIndex& parent) const {
  if (parent.column() > 0) return 0;
  PanelNode* node = nodeFromIndex(parent);
  return node ? static_cast<int>(node->children.size()) : 0;
}

int PluginPanelModel::columnCount(const QModelIndex& /*parent*/) const {
  if (m_kind == GRIDLOCK_PANEL_TEXT) return 1;
  return std::max<int>(1, static_cast<int>(m_headers.size()));
}

QVariant PluginPanelModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid()) return QVariant();
  const PanelNode* node = nodeFromIndex(index);
  if (!node || node == m_root.get()) return QVariant();

  if (role == Qt::DisplayRole) {
    if (index.column() >= 0 && index.column() < node->cells.size()) {
      return node->cells.at(index.column());
    }
    return QString();
  }
  if (role == Qt::ToolTipRole) {
    return node->tooltip.isEmpty() ? QVariant() : QVariant(node->tooltip);
  }
  if (role == Qt::ForegroundRole && !node->colorToken.isEmpty() && m_colorResolver) {
    const QColor c = m_colorResolver(node->colorToken);
    if (c.isValid()) return QVariant(c);
  }
  if (role == Qt::UserRole) {
    return node->rowId;
  }
  if (role == Qt::UserRole + 1) {
    return node->colorToken;
  }
  return QVariant();
}

QVariant PluginPanelModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
    if (section >= 0 && section < m_headers.size()) return m_headers.at(section);
    return QStringLiteral("Column %1").arg(section + 1);
  }
  return QVariant();
}

}  // namespace gridlock::core::plugins
