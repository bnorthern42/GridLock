/**
 * @file AstOutlineWidget.cpp
 * @brief Implementation of hierarchical `AstOutlineTreeModel` and clickable `AstOutlinePanel`.
 */

#include "AstOutlineWidget.hpp"
#include "SourceCodeView.hpp"

#include "core/org/OrgDocumentParser.hpp"
#include "services/editor/TreeSitterService.hpp"

#include <QHeaderView>
#include <QTreeView>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

QString astKindLabel(core::editor::AstSymbolKind k) {
  switch (k) {
    case core::editor::AstSymbolKind::Namespace: return QStringLiteral("Namespace");
    case core::editor::AstSymbolKind::Class: return QStringLiteral("Class");
    case core::editor::AstSymbolKind::Struct: return QStringLiteral("Struct");
    case core::editor::AstSymbolKind::Method: return QStringLiteral("Method");
    case core::editor::AstSymbolKind::Function:
    default: return QStringLiteral("Function");
  }
}

uint16_t mapAstKindToOutlineKind(core::editor::AstSymbolKind k) noexcept {
  switch (k) {
    case core::editor::AstSymbolKind::Namespace: return GRIDLOCK_OUTLINE_NAMESPACE;
    case core::editor::AstSymbolKind::Class: return GRIDLOCK_OUTLINE_CLASS;
    case core::editor::AstSymbolKind::Struct: return GRIDLOCK_OUTLINE_STRUCT;
    case core::editor::AstSymbolKind::Method: return GRIDLOCK_OUTLINE_METHOD;
    case core::editor::AstSymbolKind::Function:
    default: return GRIDLOCK_OUTLINE_FUNCTION;
  }
}

}  // namespace

AstOutlineTreeModel::AstOutlineTreeModel(QObject* parent) : QAbstractItemModel(parent) {}

bool AstOutlineTreeModel::setPluginEntries(
    const QString& sourcePath,
    uint64_t revision,
    const std::vector<core::plugins::PluginOutlineEntry>& entries) {
  if (m_hasRevision && m_sourcePath == sourcePath && revision < m_revision) {
    return false;
  }

  beginResetModel();
  m_roots.clear();
  m_sourcePath = sourcePath;
  m_revision = revision;
  m_hasRevision = true;

  std::vector<Node*> flatNodes;
  flatNodes.reserve(entries.size());

  for (size_t i = 0; i < entries.size(); ++i) {
    const auto& e = entries[i];
    auto node = std::make_unique<Node>();
    node->level = e.level;
    node->kind = e.kind;
    node->startLine = e.startLine;
    node->endLine = (e.endLine >= e.startLine) ? e.endLine : e.startLine;
    node->selectionLine = (e.selectionLine >= node->startLine && e.selectionLine <= node->endLine)
                              ? e.selectionLine
                              : node->startLine;
    node->label = e.label;
    node->detail = e.detail;
    node->kindLabel = core::plugins::LanguageProviderRegistry::outlineKindLabel(e.kind);

    Node* rawPtr = node.get();
    if (e.parentIndex >= 0 && static_cast<size_t>(e.parentIndex) < flatNodes.size() &&
        flatNodes[static_cast<size_t>(e.parentIndex)] != nullptr) {
      Node* parentNode = flatNodes[static_cast<size_t>(e.parentIndex)];
      node->parent = parentNode;
      node->rowInParent = static_cast<int>(parentNode->children.size());
      parentNode->children.push_back(std::move(node));
    } else {
      node->parent = nullptr;
      node->rowInParent = static_cast<int>(m_roots.size());
      m_roots.push_back(std::move(node));
    }
    flatNodes.push_back(rawPtr);
  }
  endResetModel();
  return true;
}

bool AstOutlineTreeModel::setAstSymbols(
    const QString& sourcePath,
    uint64_t revision,
    const std::vector<core::editor::AstSymbol>& symbols) {
  if (m_hasRevision && m_sourcePath == sourcePath && revision < m_revision) {
    return false;
  }

  beginResetModel();
  m_roots.clear();
  m_sourcePath = sourcePath;
  m_revision = revision;
  m_hasRevision = true;

  for (const auto& sym : symbols) {
    auto node = std::make_unique<Node>();
    node->parent = nullptr;
    node->rowInParent = static_cast<int>(m_roots.size());
    node->level = 0u;
    node->kind = mapAstKindToOutlineKind(sym.kind);
    node->startLine = static_cast<uint32_t>(sym.line);
    node->endLine = static_cast<uint32_t>(sym.line);
    node->selectionLine = static_cast<uint32_t>(sym.line);
    node->label = QString::fromStdString(sym.name);
    node->kindLabel = astKindLabel(sym.kind);
    m_roots.push_back(std::move(node));
  }
  endResetModel();
  return true;
}

void AstOutlineTreeModel::clear() {
  beginResetModel();
  m_roots.clear();
  m_sourcePath.clear();
  m_revision = 0u;
  m_hasRevision = false;
  endResetModel();
}

const AstOutlineTreeModel::Node* AstOutlineTreeModel::nodeForIndex(const QModelIndex& index) const noexcept {
  if (!index.isValid()) return nullptr;
  return static_cast<const Node*>(index.internalPointer());
}

int AstOutlineTreeModel::jumpLineOneBasedForIndex(const QModelIndex& index) const noexcept {
  const Node* node = nodeForIndex(index);
  return (node != nullptr) ? node->jumpLineOneBased() : 0;
}

QModelIndex AstOutlineTreeModel::index(int row, int column, const QModelIndex& parent) const {
  if (row < 0 || column < 0 || column >= 2) return {};
  if (!parent.isValid()) {
    if (static_cast<size_t>(row) >= m_roots.size()) return {};
    return createIndex(row, column, m_roots[static_cast<size_t>(row)].get());
  }
  const Node* p = nodeForIndex(parent);
  if (p == nullptr || static_cast<size_t>(row) >= p->children.size()) return {};
  return createIndex(row, column, p->children[static_cast<size_t>(row)].get());
}

QModelIndex AstOutlineTreeModel::parent(const QModelIndex& child) const {
  if (!child.isValid()) return {};
  const Node* node = nodeForIndex(child);
  if (node == nullptr || node->parent == nullptr) return {};
  return createIndex(node->parent->rowInParent, 0, node->parent);
}

int AstOutlineTreeModel::rowCount(const QModelIndex& parent) const {
  if (!parent.isValid()) return static_cast<int>(m_roots.size());
  if (parent.column() != 0) return 0;
  const Node* p = nodeForIndex(parent);
  return (p != nullptr) ? static_cast<int>(p->children.size()) : 0;
}

int AstOutlineTreeModel::columnCount(const QModelIndex&) const {
  return 2;
}

QVariant AstOutlineTreeModel::data(const QModelIndex& index, int role) const {
  const Node* node = nodeForIndex(index);
  if (node == nullptr) return {};
  if (role == Qt::DisplayRole) {
    if (index.column() == 0) {
      return node->detail.isEmpty()
                 ? node->label
                 : QStringLiteral("%1  %2").arg(node->label, node->detail);
    }
    return QStringLiteral("%1 :%2").arg(node->kindLabel).arg(node->jumpLineOneBased());
  }
  if (role == Qt::ToolTipRole) {
    return QStringLiteral("%1 (%2, line %3)")
        .arg(node->label, node->kindLabel)
        .arg(node->jumpLineOneBased());
  }
  if (role == Qt::UserRole) {
    return node->jumpLineOneBased();
  }
  return {};
}

QVariant AstOutlineTreeModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
  return (section == 0) ? tr("Outline") : tr("Kind");
}

AstOutlinePanel::AstOutlinePanel(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("AstOutlinePanel"));
  setAccessibleName(tr("AST Outline"));

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  m_treeView = new QTreeView(this);
  m_treeView->setObjectName(QStringLiteral("astOutlineTreeView"));
  m_treeView->setAccessibleName(tr("Document Outline Tree"));
  m_treeView->setModel(&m_model);
  m_treeView->setRootIsDecorated(true);
  m_treeView->setAlternatingRowColors(false);
  m_treeView->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_treeView->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_treeView->setUniformRowHeights(true);
  if (QHeaderView* hdr = m_treeView->header()) {
    hdr->setStretchLastSection(false);
    hdr->setSectionResizeMode(0, QHeaderView::Stretch);
    hdr->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  }
  layout->addWidget(m_treeView);

  connect(m_treeView, &QTreeView::clicked, this, [this](const QModelIndex& idx) {
    (void)activateIndex(idx);
  });
  connect(m_treeView, &QTreeView::activated, this, [this](const QModelIndex& idx) {
    (void)activateIndex(idx);
  });
}

void AstOutlinePanel::attachToSourceCodeView(SourceCodeView* view) {
  if (m_outlineConn) QObject::disconnect(m_outlineConn);
  m_view = view;
  if (!m_view) {
    m_model.clear();
    return;
  }
  m_outlineConn = connect(m_view, &SourceCodeView::pluginOutlineChanged,
                          this, [this](uint64_t) { syncFromAttachedView(); });
  syncFromAttachedView();
}

bool AstOutlinePanel::activateIndex(const QModelIndex& index) {
  const int line1 = m_model.jumpLineOneBasedForIndex(index);
  if (line1 <= 0) return false;
  if (m_view) {
    m_view->goToLine(line1);
  }
  emit jumpToLineRequested(line1);
  return true;
}

void AstOutlinePanel::syncFromAttachedView() {
  if (!m_view) {
    m_model.clear();
    return;
  }
  const QString path = m_view->currentFile();
  const uint64_t rev = m_view->bufferEngine().revision();
  if (m_view->hasPluginOutlineEntries()) {
    m_model.setPluginEntries(path, rev, m_view->pluginOutlineEntries());
    if (m_treeView) m_treeView->expandAll();
    return;
  }
  const auto lang = m_view->languageMode();
  if (lang == services::editor::EditorLanguage::Org) {
    const std::string utf8 = m_view->bufferEngine().piece_table().text();
    const auto orgDoc = core::org::parseOrgDocument(utf8);
    if (!orgDoc.headings.empty()) {
      std::vector<core::plugins::PluginOutlineEntry> entries;
      entries.reserve(orgDoc.headings.size());
      for (const auto& h : orgDoc.headings) {
        core::plugins::PluginOutlineEntry e;
        e.parentIndex = h.parentIndex;
        e.level = static_cast<uint16_t>((h.level > 0) ? (h.level - 1) : 0);
        e.kind = GRIDLOCK_OUTLINE_HEADING;
        e.startLine = static_cast<uint32_t>(h.startLine);
        e.endLine = static_cast<uint32_t>(h.endLine);
        e.selectionLine = static_cast<uint32_t>(h.startLine);
        e.label = QString::fromStdString(h.formattedOutlineLabel());
        e.detail = QString::fromStdString(h.formattedTags());
        entries.push_back(std::move(e));
      }
      m_model.setPluginEntries(path, rev, entries);
      if (m_treeView) m_treeView->expandAll();
      return;
    }
    m_model.clear();
    return;
  }
  const std::string pathUtf8 = path.toStdString();
  const auto syms = services::editor::TreeSitterService::extractSymbols(
      m_view->bufferEngine().piece_table(), lang, pathUtf8);
  if (!syms.empty()) {
    m_model.setAstSymbols(path, rev, syms);
    return;
  }
  m_model.clear();
}

}  // namespace gridlock::ui
