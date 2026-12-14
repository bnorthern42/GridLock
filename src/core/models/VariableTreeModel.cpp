/**
 * @file VariableTreeModel.cpp
 * @brief Implementation of the dual-protocol (GDB/MI & LLDB-DAP) hierarchical variable model.
 *
 * Manages lazy tree population for local variables, struct members, and pointers
 * across MPI ranks via `IBackendCoordinator` signals and `GdbMiParser` helpers.
 * Tracks previous step values to highlight mutated variables in the Variables dock
 * and automatically resolves aggregate struct addresses.
 */

#include "VariableTreeModel.hpp"

#include <algorithm>
#include <functional>
#include <utility>

#include <QColor>
#include <QFont>
#include <QJsonArray>
#include <QJsonObject>

#include "../analyzers/FloatingPointDiagnostics.hpp"
#include "../hpc/analysis/FortranArrayDescriptorResolver.hpp"
#include "../hpc/IBackendCoordinator.hpp"
#include "../hpc/gdb/GdbMiParser.hpp"
#include "../managers/ThemeManager.hpp"
#include "VariableFormatters.hpp"
#include <algorithm>

namespace gridlock {

VariableTreeModel::VariableTreeModel(IBackendCoordinator* coordinator, QObject* parent)
    : QAbstractItemModel(parent), m_coordinator(coordinator), m_currentRankId(-1) {
    m_rootNode = std::make_unique<VariableNode>();
    if (m_coordinator) {
        connect(m_coordinator, &IBackendCoordinator::variableChildrenUpdated,
                this, &VariableTreeModel::onVariableChildrenUpdated);
        connect(m_coordinator, &IBackendCoordinator::stackVariableNamesListed,
                this, &VariableTreeModel::onStackVariableNamesListed);
        connect(m_coordinator, &IBackendCoordinator::variableObjectCreated,
                this, &VariableTreeModel::onVariableObjectCreated);
        connect(m_coordinator, &IBackendCoordinator::variableObjectChildrenListed,
                this, &VariableTreeModel::onVariableObjectChildrenListed);
        connect(m_coordinator, &IBackendCoordinator::tokenizedAddressEvaluated,
                this, &VariableTreeModel::onTokenizedAddressEvaluated);
        connect(m_coordinator, &IBackendCoordinator::dapLocalsUpdated,
                this, &VariableTreeModel::onLocalsUpdated);
        connect(m_coordinator, &IBackendCoordinator::dapScopesUpdated,
                this, &VariableTreeModel::onScopesUpdated);
        connect(m_coordinator, &IBackendCoordinator::locationChanged,
                this, [this](int rankId, const QString&, int) {
                    if (!m_coordinator ||
                        m_coordinator->activeEngineName() != QLatin1String("lldb-dap")) {
                        return;
                    }
                    if (m_currentRankId == rankId || m_currentRankId == -1) {
                        loadLocals(rankId);
                    }
                });
    }
}

VariableTreeModel::~VariableTreeModel() {
    clear();
}

QModelIndex VariableTreeModel::index(int row, int column, const QModelIndex& parent) const {
    if (!hasIndex(row, column, parent)) {
        return QModelIndex();
    }
    VariableNode* parentNode = getNode(parent);
    if (row >= 0 && row < static_cast<int>(parentNode->children.size())) {
        return createIndex(row, column, parentNode->children[row].get());
    }
    return QModelIndex();
}

QModelIndex VariableTreeModel::parent(const QModelIndex& child) const {
    if (!child.isValid()) {
        return QModelIndex();
    }
    VariableNode* childNode = getNode(child);
    VariableNode* parentNode = childNode->parent;
    if (parentNode == m_rootNode.get() || !parentNode) {
        return QModelIndex();
    }

    VariableNode* grandParent = parentNode->parent;
    int row = 0;
    for (size_t i = 0; i < grandParent->children.size(); ++i) {
        if (grandParent->children[i].get() == parentNode) {
            row = static_cast<int>(i);
            break;
        }
    }
    return createIndex(row, 0, parentNode);
}

int VariableTreeModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid() && parent.column() > 0) {
        return 0;
    }
    VariableNode* node = getNode(parent);
    return static_cast<int>(node->children.size());
}

bool VariableTreeModel::hasChildren(const QModelIndex& parent) const {
    if (parent.isValid() && parent.column() > 0) {
        return false;
    }
    VariableNode* node = getNode(parent);
    if (!node) {
        return false;
    }
    if (node == m_rootNode.get()) {
        return !node->children.empty();
    }
    if (!node->children.empty()) {
        return true;
    }
    if (node->childrenLoaded) {
        return false;
    }
    return isCompositeVariable(node);
}

int VariableTreeModel::columnCount(const QModelIndex& /*parent*/) const {
    return 3;
}

QVariant VariableTreeModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) {
        return QVariant();
    }
    VariableNode* node = getNode(index);

    if (role == Qt::DisplayRole || role == Qt::EditRole) {
        if (index.column() == 0) return node->name;
        if (index.column() == 1) {
            if (role == Qt::DisplayRole) {
                const auto fDesc = core::hpc::FortranArrayDescriptorResolver::parseFromGdbOutput(node->type, node->value);
                if (fDesc.valid && (node->value.contains(QStringLiteral("dtype")) || node->value.contains(QStringLiteral("base_addr")) || node->value.isEmpty())) {
                    return fDesc.formatSummary();
                }
                const auto fpDiag = core::analyzers::FloatingPointDiagnostics::analyzeVariableFpDiagnostic(
                    node->name, node->type, node->value);
                if (fpDiag.has_value()) {
                    return QStringLiteral("%1  %2").arg(node->value, fpDiag->badge);
                }
            }
            return node->value;
        }
        if (index.column() == 2) {
            if (role == Qt::DisplayRole && !node->ompSharingTag.isEmpty()) {
                return node->type.isEmpty()
                           ? QStringLiteral("[%1]").arg(node->ompSharingTag)
                           : QStringLiteral("%1 [%2]").arg(node->type).arg(node->ompSharingTag);
            }
            return node->type;
        }
    } else if (role == OmpSharingRole) {
        return node->ompSharingTag;
    } else if (role == Qt::FontRole) {
        if (index.column() == 1 || index.column() == 2) {
            return core::ThemeManager::codeFont();
        }
    } else if (role == Qt::TextAlignmentRole) {
        if (index.column() == 2) return QVariant(Qt::AlignRight | Qt::AlignVCenter);
    } else if (role == Qt::BackgroundRole || role == Qt::ForegroundRole || role == Qt::ToolTipRole) {
        const QString expr = buildExpressionPath(node);
        const QString key = expr.isEmpty() ? node->name : expr;
        const bool isContainerOrStatus = node->type == QLatin1String("group") ||
                                         node->type == QLatin1String("assembly") ||
                                         node->type == QLatin1String("status");
        const QString prevVal = m_previousValues.value(key);
        const bool mutated = !isContainerOrStatus && m_previousValues.contains(key) &&
                             prevVal != node->value;
        const auto fpDiag = isContainerOrStatus
                                ? std::nullopt
                                : core::analyzers::FloatingPointDiagnostics::analyzeVariableFpDiagnostic(
                                      key, node->type, node->value, prevVal);
        if (role == Qt::BackgroundRole) {
            if (mutated) return QVariant(QColor("#f38ba8"));
            if (fpDiag.has_value()) {
                return QVariant(QColor(fpDiag->severity == core::analyzers::FpDiagSeverity::Critical
                                           ? QStringLiteral("#4a1d1d")
                                           : QStringLiteral("#3f3116")));
            }
            return QVariant();
        }
        if (role == Qt::ForegroundRole) {
            if (mutated) return QVariant(QColor("#1e1e2e"));
            if (fpDiag.has_value()) {
                return QVariant(QColor(fpDiag->severity == core::analyzers::FpDiagSeverity::Critical
                                           ? QStringLiteral("#f38ba8")
                                           : QStringLiteral("#f9e2af")));
            }
            return QVariant();
        }
        QString tip = models::formatVariableTooltip(key, node->type, node->value, mutated, prevVal);
        if (!node->ompSharingTag.isEmpty()) {
            tip += QStringLiteral("\nOpenMP: %1").arg(node->ompSharingTag);
        }
        if (fpDiag.has_value()) {
            tip += QStringLiteral("\nFP Diagnostic %1: %2").arg(fpDiag->badge, fpDiag->message);
        }
        return tip;
    }
    return QVariant();
}

namespace {

bool isReadOnlyVariableNode(const VariableNode* node, const VariableNode* root) {
    if (!node || node == root) return true;
    if (node->isSynthetic) return true;
    if (node->type == QLatin1String("status") || node->type == QLatin1String("group") ||
        node->type == QLatin1String("assembly")) return true;
    if (node->name == QLatin1String("public") || node->name == QLatin1String("private") ||
        node->name == QLatin1String("protected")) {
        return true;
    }
    for (const VariableNode* cur = node; cur && cur != root; cur = cur->parent) {
        if (cur->hasVisualizerOverride) return true;
    }
    return false;
}

}  // namespace

Qt::ItemFlags VariableTreeModel::flags(const QModelIndex& index) const {
    if (!index.isValid()) return Qt::NoItemFlags;
    const Qt::ItemFlags f = QAbstractItemModel::flags(index);
    const VariableNode* node = getNode(index);
    const bool editable = (index.column() == 1 && !isReadOnlyVariableNode(node, m_rootNode.get()) &&
                           !isCompositeVariable(node) && node->children.empty());
    return editable ? (f | Qt::ItemIsEditable) : f;
}

bool VariableTreeModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (!index.isValid() || index.column() != 1 || role != Qt::EditRole) return false;
    VariableNode* node = getNode(index);
    if (isReadOnlyVariableNode(node, m_rootNode.get()) ||
        isCompositeVariable(node) || !node->children.empty()) return false;
    const QString newVal = value.toString().trimmed();
    if (newVal.isEmpty() || newVal == node->value.trimmed()) return false;
    const QString fullExpr = buildExpressionPath(node).trimmed();
    if (fullExpr.isEmpty()) return false;
    m_previousValues[fullExpr] = node->value;
    node->value = newVal;
    const int rank = (std::max)(0, m_currentRankId);
    emit dataChanged(index.siblingAtColumn(0), index.siblingAtColumn(2),
                     {Qt::DisplayRole, Qt::EditRole, Qt::BackgroundRole, Qt::ForegroundRole, Qt::ToolTipRole});
    emit variableEditRequested(rank, fullExpr, newVal);
    if (m_coordinator) m_coordinator->writeVariableValue(rank, fullExpr, newVal);
    return true;
}

QVariant VariableTreeModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
        if (section == 0) return "Name";
        if (section == 1) return "Value";
        if (section == 2) return "Type";
    }
    return QVariant();
}

bool VariableTreeModel::canFetchMore(const QModelIndex& parent) const {
    if (!parent.isValid() || parent.column() > 0) {
        return false;
    }
    VariableNode* node = getNode(parent);
    return node && node != m_rootNode.get() && isCompositeVariable(node) && !node->childrenLoaded &&
           !m_pendingChildFetches.contains(node);
}

void VariableTreeModel::fetchMore(const QModelIndex& parent) {
    if (!parent.isValid() || parent.column() > 0) {
        return;
    }
    VariableNode* node = getNode(parent);
    if (!node || node == m_rootNode.get() || !isCompositeVariable(node) || node->childrenLoaded ||
        m_pendingChildFetches.contains(node)) {
        return;
    }
    m_pendingChildFetches.insert(node);
    if (m_coordinator && m_currentRankId >= 0) {
        if (!node->varobjName.isEmpty()) {
            m_coordinator->listVariableObjectChildren(m_currentRankId, node->varobjName);
            return;
        }
        if (node->variablesReference > 0) {
            m_coordinator->requestVariablesForReference(m_currentRankId, node->variablesReference);
            return;
        }
        const QString expr = buildExpressionPath(node);
        if (!expr.isEmpty()) {
            m_coordinator->requestVariableChildren(m_currentRankId, expr);
            return;
        }
    }
    m_pendingChildFetches.remove(node);
    node->childrenLoaded = true;
}

QString VariableTreeModel::expressionPath(const QModelIndex& index) const {
    if (!index.isValid()) {
        return QString();
    }
    return buildExpressionPath(getNode(index));
}

bool VariableTreeModel::isSyntheticNode(const QModelIndex& index) const {
    if (!index.isValid()) return false;
    const VariableNode* node = getNode(index);
    return node && node != m_rootNode.get() && node->isSynthetic;
}

uint64_t VariableTreeModel::memoryAddressForIndex(const QModelIndex& index) const {
    if (!index.isValid()) return 0ULL;
    const VariableNode* node = getNode(index);
    return (node && node != m_rootNode.get()) ? static_cast<uint64_t>(node->memoryBaseAddress) : 0ULL;
}

int VariableTreeModel::dwarfLocalCount() const {
    if (!m_rootNode) return 0;
    int count = 0;
    for (const auto& ch : m_rootNode->children) {
        if (ch && !ch->isSynthetic && ch->type != QLatin1String("status")) {
            ++count;
        }
    }
    return count;
}

bool VariableTreeModel::hasAssemblyInspectionGroup() const {
    return assemblyInspectionRootIndex().isValid();
}

QModelIndex VariableTreeModel::assemblyInspectionRootIndex() const {
    if (!m_rootNode) return QModelIndex();
    for (size_t i = 0; i < m_rootNode->children.size(); ++i) {
        if (m_rootNode->children[i] && m_rootNode->children[i]->isSynthetic) {
            return createIndex(static_cast<int>(i), 0, m_rootNode->children[i].get());
        }
    }
    return QModelIndex();
}

void VariableTreeModel::clearAssemblyInspectionGroup() {
    setAssemblyInspectionGroup(nullptr);
}

void VariableTreeModel::setAssemblyInspectionGroup(std::unique_ptr<VariableNode> syntheticRoot) {
    if (!m_rootNode) return;
    int existingRow = -1;
    for (size_t i = 0; i < m_rootNode->children.size(); ++i) {
        if (m_rootNode->children[i] && m_rootNode->children[i]->isSynthetic) {
            existingRow = static_cast<int>(i);
            break;
        }
    }
    if (existingRow >= 0) {
        storePreviousValues(m_rootNode->children[static_cast<size_t>(existingRow)].get());
        beginRemoveRows(QModelIndex(), existingRow, existingRow);
        m_rootNode->children.erase(m_rootNode->children.begin() + existingRow);
        m_rootNode->numChildren = static_cast<int>(m_rootNode->children.size());
        endRemoveRows();
    }
    if (syntheticRoot) {
        syntheticRoot->parent = m_rootNode.get();
        syntheticRoot->isSynthetic = true;
        const int insertRow = static_cast<int>(m_rootNode->children.size());
        beginInsertRows(QModelIndex(), insertRow, insertRow);
        m_rootNode->children.push_back(std::move(syntheticRoot));
        m_rootNode->numChildren = static_cast<int>(m_rootNode->children.size());
        endInsertRows();
    }
}

void VariableTreeModel::loadLocals(int rankId) {
    QHash<QString, QString> preservedPrev;
    if (m_currentRankId == rankId) {
        storePreviousValues(m_rootNode.get());
        preservedPrev = m_previousValues;
    }
    clear();
    m_currentRankId = rankId;
    if (!preservedPrev.isEmpty()) {
        m_previousValues = std::move(preservedPrev);
    }
    if (m_coordinator) {
        m_coordinator->requestFrameLocals(rankId);
    }
}

void VariableTreeModel::showRunningPlaceholder(int rankId, const QString& statusLabel) {
    clear();
    m_currentRankId = rankId;
    const QString label = statusLabel.trimmed().isEmpty()
                              ? QStringLiteral("Rank %1 is running...").arg(rankId)
                              : statusLabel.trimmed();
    auto placeholder = std::make_unique<VariableNode>(label, QStringLiteral("status"), QString(), QString(), 0, 0,
                                                      m_rootNode.get());
    placeholder->childrenLoaded = true;
    beginInsertRows(QModelIndex(), 0, 0);
    m_rootNode->children.push_back(std::move(placeholder));
    m_rootNode->numChildren = 1;
    endInsertRows();
}

void VariableTreeModel::setTypeVisualizerResolver(TypeVisualizerResolver resolver) {
    m_typeVisualizerResolver = std::move(resolver);
    refreshCustomVisualizers();
}

void VariableTreeModel::unregisterSubtreeDescendants(VariableNode* node) {
    if (!node || node->children.empty()) return;
    QSet<VariableNode*> removedNodes;
    QSet<QString> removedVarobjs;
    std::function<void(VariableNode*)> collect = [&](VariableNode* parent) {
        for (const auto& child : parent->children) {
            if (!child) continue;
            VariableNode* raw = child.get();
            removedNodes.insert(raw);
            if (!raw->varobjName.isEmpty()) removedVarobjs.insert(raw->varobjName);
            m_pendingChildFetches.remove(raw);
            collect(raw);
        }
    };
    collect(node);
    if (removedNodes.isEmpty() && removedVarobjs.isEmpty()) return;

    for (auto it = m_varobjToNode.begin(); it != m_varobjToNode.end();) {
        if (removedNodes.contains(it.value()) || removedVarobjs.contains(it.key())) {
            removedVarobjs.insert(it.key());
            it = m_varobjToNode.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_evalTokenToVarobj.begin(); it != m_evalTokenToVarobj.end();) {
        if (removedVarobjs.contains(it.value())) {
            it = m_evalTokenToVarobj.erase(it);
        } else {
            ++it;
        }
    }
}

void VariableTreeModel::applyVisualizerToNode(VariableNode* node) {
    if (!node || node == m_rootNode.get() || node->type == QLatin1String("status")) return;
    if (!node->hasVisualizerOverride) {
        node->rawValue = node->value;
        node->rawNumChildren = node->numChildren;
    }
    if (m_typeVisualizerResolver) {
        const auto vis = m_typeVisualizerResolver(
            (std::max)(0, m_currentRankId), node->name, buildExpressionPath(node),
            node->type, node->rawValue, static_cast<uint64_t>(node->memoryBaseAddress));
        if (vis.matched) {
            node->value = vis.summary;
            unregisterSubtreeDescendants(node);
            node->children.clear();
            node->children.reserve(static_cast<size_t>(vis.children.size()));
            for (const auto& ch : vis.children) {
                auto childNode = std::make_unique<VariableNode>(
                    ch.name, ch.type, ch.value, QString(), 0, 0, node);
                childNode->childrenLoaded = true;
                node->children.push_back(std::move(childNode));
            }
            node->numChildren = static_cast<int>(node->children.size());
            node->childrenLoaded = true;
            node->hasVisualizerOverride = true;
            return;
        }
    }
    if (node->hasVisualizerOverride) {
        node->value = node->rawValue;
        node->numChildren = node->rawNumChildren;
        unregisterSubtreeDescendants(node);
        node->children.clear();
        node->childrenLoaded = false;
        node->hasVisualizerOverride = false;
    }
}

void VariableTreeModel::refreshCustomVisualizers() {
    if (!m_rootNode || m_rootNode->children.empty()) return;
    beginResetModel();
    std::function<void(VariableNode*)> walk = [&](VariableNode* parent) {
        for (const auto& ch : parent->children) {
            if (!ch) continue;
            const bool wasOverridden = ch->hasVisualizerOverride;
            applyVisualizerToNode(ch.get());
            if (!ch->hasVisualizerOverride && !wasOverridden && !ch->children.empty()) {
                walk(ch.get());
            }
        }
    };
    walk(m_rootNode.get());
    endResetModel();
}

void VariableTreeModel::onLocalsUpdated(int rankId, int parentVarRef, const QJsonArray& variables) {
    if (m_currentRankId != -1 && rankId != m_currentRankId) return;
    if (m_currentRankId == -1) m_currentRankId = rankId;

    std::function<VariableNode*(VariableNode*)> findNodeByRef = [&](VariableNode* n) -> VariableNode* {
        if (!n) return nullptr;
        if (n->variablesReference == parentVarRef) return n;
        for (const auto& child : n->children) {
            if (auto* found = findNodeByRef(child.get())) return found;
        }
        return nullptr;
    };

    VariableNode* targetParent = nullptr;
    if (parentVarRef > 0) {
        targetParent = findNodeByRef(m_rootNode.get());
        if (!targetParent && parentVarRef != m_activeLocalsVarRef &&
            (!m_rootNode->children.empty() || m_activeLocalsVarRef > 0)) {
            // Stale DAP child response for a node no longer in the tree; never overwrite m_rootNode.
            return;
        }
    }

    QHash<QString, QString> prevEnriched;
    if (!targetParent) {
        for (const auto& ch : m_rootNode->children) {
            if (ch && ch->value.contains(QLatin1Char('@')) && ch->value.contains(QLatin1Char('{'))) {
                prevEnriched.insert(ch->name, ch->value);
            }
        }
        storePreviousValues(m_rootNode.get());
        beginResetModel();
        if (m_coordinator && m_currentRankId != -1) {
            for (const QString& varobj : m_createdVarobjs) {
                m_coordinator->deleteVariableObject(m_currentRankId, varobj);
            }
        }
        m_pendingChildFetches.clear();
        m_varobjToNode.clear();
        m_createdVarobjs.clear();
        m_evalTokenToVarobj.clear();
        m_rootNode->children.clear();
        m_rootNode->numChildren = 0;
        targetParent = m_rootNode.get();
    } else {
        m_pendingChildFetches.remove(targetParent);
        if (targetParent->childrenLoaded && !targetParent->children.empty()) return;
    }

    if (tryPromoteDapOutlinedChildren(targetParent, variables)) return;

    QVector<int> lazyOmpVarRefs;
    const QJsonArray effectiveVars = (targetParent == m_rootNode.get())
                                         ? normalizeDapLocalsForOpenMp(variables, &lazyOmpVarRefs)
                                         : variables;

    std::vector<std::unique_ptr<VariableNode>> stagedNodes;
    stagedNodes.reserve(static_cast<size_t>(effectiveVars.size()));
    QHash<QString, int> seenByName;
    for (int i = 0; i < static_cast<int>(targetParent->children.size()); ++i) {
        if (targetParent->children[static_cast<size_t>(i)]) {
            seenByName.insert(targetParent->children[static_cast<size_t>(i)]->name, -1 - i);
        }
    }

    for (const QJsonValue val : effectiveVars) {
        const QJsonObject var = val.toObject();
        const QString name = var["name"].toString();
        if (name.isEmpty() || name.contains(QStringLiteral("@entry"))) continue;
        QString value = var["value"].toString();
        if ((value.isEmpty() || value == QLatin1String("{...}")) && prevEnriched.contains(name)) {
            value = prevEnriched.value(name);
        }
        const QString type = var["type"].toString();
        const int varRef = var["variablesReference"].toInt(0);
        const QString watchExpr = var[QStringLiteral("watchExpression")].toString();
        const QString sharingTag = var[QStringLiteral("ompSharing")].toString();

        auto node = std::make_unique<VariableNode>(name, type, value, "", 0, varRef, targetParent);
        node->watchExpression = watchExpr;
        node->ompSharingTag = sharingTag;
        if (isCompositeVariable(node.get())) {
            node->numChildren = 1;
        }
        applyVisualizerToNode(node.get());
        if (seenByName.contains(name)) {
            const int mappedIdx = seenByName.value(name);
            VariableNode* prev = (mappedIdx < 0)
                                     ? targetParent->children[static_cast<size_t>(-1 - mappedIdx)].get()
                                     : stagedNodes[static_cast<size_t>(mappedIdx)].get();
            if (node->numChildren > prev->numChildren) prev->numChildren = node->numChildren;
            if (node->variablesReference > 0 && prev->variablesReference == 0) {
                prev->variablesReference = node->variablesReference;
            }
            if ((prev->value.isEmpty() || prev->value == QLatin1String("{...}")) &&
                !value.isEmpty() && value != QLatin1String("{...}")) {
                prev->value = value;
                if (!type.isEmpty()) prev->type = type;
            }
            if (prev->ompSharingTag.isEmpty() && !sharingTag.isEmpty()) prev->ompSharingTag = sharingTag;
            continue;
        }
        seenByName.insert(name, static_cast<int>(stagedNodes.size()));
        stagedNodes.push_back(std::move(node));
    }

    if (targetParent == m_rootNode.get()) {
        for (auto& n : stagedNodes) {
            m_rootNode->children.push_back(std::move(n));
        }
        m_rootNode->numChildren = static_cast<int>(m_rootNode->children.size());
        endResetModel();
        if (m_coordinator) {
            for (int ref : std::as_const(lazyOmpVarRefs)) {
                m_coordinator->requestVariablesForReference(rankId, ref);
            }
        }
        emit topLevelLocalsResolved(rankId, dwarfLocalCount());
    } else {
        const QModelIndex parentIdx = getIndexForNode(targetParent);
        if (!stagedNodes.empty()) {
            const int firstRow = static_cast<int>(targetParent->children.size());
            const int lastRow = firstRow + static_cast<int>(stagedNodes.size()) - 1;
            beginInsertRows(parentIdx, firstRow, lastRow);
            for (auto& n : stagedNodes) {
                targetParent->children.push_back(std::move(n));
            }
            targetParent->numChildren = static_cast<int>(targetParent->children.size());
            targetParent->childrenLoaded = true;
            endInsertRows();
        } else {
            targetParent->numChildren = static_cast<int>(targetParent->children.size());
            targetParent->childrenLoaded = true;
            if (parentIdx.isValid()) {
                emit dataChanged(parentIdx, parentIdx.siblingAtColumn(2));
            }
        }
    }
}

void VariableTreeModel::onVariableChildrenUpdated(int rankId,
                                                  const QString& parentExpression,
                                                  const QVariantList& children) {
    if (m_currentRankId != -1 && rankId != m_currentRankId) return;
    VariableNode* parentNode = findNodeByExpr(m_rootNode.get(), parentExpression.trimmed());
    if (!parentNode) return;

    m_pendingChildFetches.remove(parentNode);
    if (parentNode->childrenLoaded && !parentNode->children.empty()) return;

    const QModelIndex parentIdx = getIndexForNode(parentNode);
    if (!children.isEmpty()) {
        beginInsertRows(parentIdx, 0, static_cast<int>(children.size()) - 1);
        for (const QVariant& entry : children) {
            const QVariantMap map = entry.toMap();
            const QString name = map.value(QStringLiteral("name")).toString();
            const QString value = map.value(QStringLiteral("value")).toString();
            const QString type = map.value(QStringLiteral("type")).toString();
            const bool hasCh = map.value(QStringLiteral("hasChildren"), false).toBool();
            const int varRef = map.value(QStringLiteral("variablesReference"), 0).toInt();

            auto node = std::make_unique<VariableNode>(name, type, value, QString(), 0, varRef, parentNode);
            if (hasCh || isCompositeVariable(node.get())) {
                node->numChildren = 1;
            }
            parentNode->children.push_back(std::move(node));
        }
        parentNode->numChildren = static_cast<int>(parentNode->children.size());
        parentNode->childrenLoaded = true;
        endInsertRows();
    } else {
        parentNode->numChildren = 0;
        parentNode->childrenLoaded = true;
        if (parentIdx.isValid()) {
            emit dataChanged(parentIdx, parentIdx.siblingAtColumn(2));
        }
    }
}

void VariableTreeModel::onScopesUpdated(int rankId, const QJsonArray& scopes) {
    if (m_currentRankId != -1 && rankId != m_currentRankId) return;

    for (const QJsonValue val : scopes) {
        const QJsonObject scope = val.toObject();
        if (scope["name"].toString() == "Locals") {
            const int varRef = scope["variablesReference"].toInt();
            m_activeLocalsVarRef = varRef;
            if (m_coordinator) {
                m_coordinator->requestVariablesForReference(rankId, varRef);
            }
            break;
        }
    }
}

void VariableTreeModel::clear() {
    beginResetModel();
    if (m_coordinator && m_currentRankId != -1) {
        for (const QString& varobj : m_createdVarobjs) {
            m_coordinator->deleteVariableObject(m_currentRankId, varobj);
        }
    }
    m_pendingChildFetches.clear();
    m_createdVarobjs.clear();
    m_varobjToNode.clear();
    m_evalTokenToVarobj.clear();
    m_previousValues.clear();
    m_activeLocalsVarRef = -1;
    m_rootNode = std::make_unique<VariableNode>();
    endResetModel();
}

QModelIndex VariableTreeModel::getIndexForNode(VariableNode* node) const {
    if (!node || node == m_rootNode.get() || !node->parent) {
        return QModelIndex();
    }
    for (size_t i = 0; i < node->parent->children.size(); ++i) {
        if (node->parent->children[i].get() == node) {
            return createIndex(static_cast<int>(i), 0, node);
        }
    }
    return QModelIndex();
}

QString VariableTreeModel::buildExpressionPath(const VariableNode* node) const {
    return models::buildNodeExpressionPath(node, m_rootNode.get());
}

VariableNode* VariableTreeModel::findNodeByExpr(VariableNode* root, const QString& expr) const {
    if (!root || expr.isEmpty()) {
        return nullptr;
    }
    for (const auto& child : root->children) {
        if (buildExpressionPath(child.get()) == expr) {
            return child.get();
        }
        if (VariableNode* nested = findNodeByExpr(child.get(), expr)) {
            return nested;
        }
    }
    return nullptr;
}

bool VariableTreeModel::isCompositeVariable(const VariableNode* node) {
    return models::isCompositeVariableNode(node);
}

void VariableTreeModel::handleGdbOutput(int rankId, const QString& output) {
    if (rankId != m_currentRankId) return;

    if (output.startsWith(QStringLiteral("^done,variables=["))) {
        onStackVariableNamesListed(rankId, mi::parseStackListVariableNames(output));
    } else if (output.startsWith(QStringLiteral("^done,name=\"var_"))) {
        mi::MiVarCreateRecord rec;
        if (mi::parseVarCreateRecord(output, &rec)) {
            onVariableObjectCreated(rankId, rec.varobjName, rec.symbolName, rec.type, rec.value, rec.numChildren);
        }
    } else if (output.startsWith(QStringLiteral("^done,numchild=")) && output.contains(QStringLiteral("children=["))) {
        QString parentVarobj;
        QVariantList children;
        if (mi::parseVarListChildrenRecord(output, &parentVarobj, &children)) {
            onVariableObjectChildrenListed(rankId, parentVarobj, children);
        }
    } else {
        int token = 0;
        QString hexAddr;
        if (mi::parseTokenizedEvalAddressRecord(output, &token, &hexAddr)) {
            onTokenizedAddressEvaluated(rankId, token, hexAddr);
        }
    }
}

void VariableTreeModel::onStackVariableNamesListed(int rankId, const QStringList& names) {
    if (rankId != m_currentRankId) return;
    m_updateCounter++;
    int validCount = 0;
    for (const QString& name : names) {
        if (name.isEmpty() || name.contains(QStringLiteral("@entry"))) continue;
        ++validCount;
        if (m_coordinator) {
            const QString varName = QStringLiteral("var_%1_%2").arg(m_updateCounter).arg(name);
            m_coordinator->createVariableObject(m_currentRankId, varName, name);
        }
    }
    emit topLevelLocalsResolved(rankId, validCount);
}

void VariableTreeModel::onVariableObjectCreated(int rankId,
                                                const QString& varobjName,
                                                const QString& symbolName,
                                                const QString& type,
                                                const QString& value,
                                                int numChildren) {
    if (rankId != m_currentRankId) return;
    if (!varobjName.startsWith(QLatin1String("var_")) || symbolName.isEmpty() ||
        symbolName.contains(QStringLiteral("@entry"))) {
        return;
    }

    if (tryUnpackInlineOmpVarobj(varobjName, symbolName, type, value)) return;
    const bool isOmpContainer = gridlock::core::hpc::LibgompFallbackInspector::isOutlinedOmpDataStruct(symbolName, type);

    VariableNode* targetNode = nullptr;
    for (const auto& ch : m_rootNode->children) {
        if (ch && ch->name == symbolName) {
            targetNode = ch.get();
            break;
        }
    }
    if (targetNode) {
        if (!targetNode->varobjName.isEmpty() && targetNode->varobjName != varobjName) {
            m_varobjToNode.remove(targetNode->varobjName);
        }
        targetNode->varobjName = varobjName;
        targetNode->numChildren = (std::max)(targetNode->numChildren, numChildren);
        if (!type.isEmpty() && (targetNode->type.isEmpty() || targetNode->type == QLatin1String("compound"))) {
            targetNode->type = type;
        }
        if (!value.isEmpty() && (targetNode->value.isEmpty() || targetNode->value == QLatin1String("{...}"))) {
            targetNode->value = value;
        }
        if (isCompositeVariable(targetNode) && targetNode->numChildren == 0) {
            targetNode->numChildren = 1;
        }
        m_varobjToNode[varobjName] = targetNode;
        m_createdVarobjs.append(varobjName);
        const QModelIndex idx = getIndexForNode(targetNode);
        if (idx.isValid()) emit dataChanged(idx, idx.siblingAtColumn(2));
    } else {
        int newRow = static_cast<int>(m_rootNode->children.size());
        for (size_t i = 0; i < m_rootNode->children.size(); ++i) {
            if (m_rootNode->children[i] && m_rootNode->children[i]->isSynthetic) {
                newRow = static_cast<int>(i);
                break;
            }
        }
        beginInsertRows(QModelIndex(), newRow, newRow);
        targetNode = new VariableNode(symbolName, type, value, varobjName, numChildren, 0, m_rootNode.get());
        if (!isOmpContainer) {
            using gridlock::core::hpc::LibgompFallbackInspector;
            const auto kind = LibgompFallbackInspector::classifyVariableSharing(QString(), symbolName, type, value);
            if (kind == gridlock::core::hpc::OmpDataSharingKind::Threadprivate || hasOpenMpTaggedLocals()) {
                targetNode->ompSharingTag = LibgompFallbackInspector::sharingKindTag(kind);
            }
        }
        if (isCompositeVariable(targetNode) && targetNode->numChildren == 0) {
            targetNode->numChildren = 1;
        }
        applyVisualizerToNode(targetNode);
        m_rootNode->children.insert(m_rootNode->children.begin() + newRow, std::unique_ptr<VariableNode>(targetNode));
        m_rootNode->numChildren = static_cast<int>(m_rootNode->children.size());
        m_varobjToNode[varobjName] = targetNode;
        m_createdVarobjs.append(varobjName);
        endInsertRows();
    }

    if (isOmpContainer && m_coordinator && targetNode->numChildren > 0) {
        m_coordinator->listVariableObjectChildren(m_currentRankId, varobjName);
    } else if (m_coordinator && models::requiresAddressEvaluation(targetNode->value, type)) {
        m_evalCounter++;
        m_evalTokenToVarobj[m_evalCounter] = varobjName;
        m_coordinator->evaluateTokenizedAddress(m_currentRankId, m_evalCounter, symbolName);
    }
}

void VariableTreeModel::onVariableObjectChildrenListed(int rankId,
                                                       const QString& parentVarobj,
                                                       const QVariantList& children) {
    if (rankId != m_currentRankId) return;
    if (!m_varobjToNode.contains(parentVarobj)) return;

    VariableNode* parentNode = m_varobjToNode[parentVarobj];
    m_pendingChildFetches.remove(parentNode);
    if (parentNode->childrenLoaded) return;
    if (tryPromoteVarobjOutlinedChildren(parentNode, children)) return;

    const QModelIndex parentIdx = getIndexForNode(parentNode);
    if (!children.isEmpty()) {
        beginInsertRows(parentIdx, 0, static_cast<int>(children.size()) - 1);
        for (const QVariant& v : children) {
            const QVariantMap m = v.toMap();
            const QString varobjName = m.value(QStringLiteral("varobjName")).toString();
            const QString exp = m.value(QStringLiteral("exp")).toString();
            const int numCh = m.value(QStringLiteral("numchild")).toInt();
            const QString val = m.value(QStringLiteral("value")).toString();
            const QString type = m.value(QStringLiteral("type")).toString();
            auto* childNode = new VariableNode(exp, type, val, varobjName, numCh, 0, parentNode);
            if (isCompositeVariable(childNode) && childNode->numChildren == 0) {
                childNode->numChildren = 1;
            }
            parentNode->children.push_back(std::unique_ptr<VariableNode>(childNode));
            m_varobjToNode[varobjName] = childNode;
            m_createdVarobjs.append(varobjName);
        }
        parentNode->numChildren = static_cast<int>(parentNode->children.size());
        parentNode->childrenLoaded = true;
        endInsertRows();
    } else {
        parentNode->numChildren = 0;
        parentNode->childrenLoaded = true;
        if (parentIdx.isValid()) emit dataChanged(parentIdx, parentIdx.siblingAtColumn(2));
    }
}

void VariableTreeModel::onTokenizedAddressEvaluated(int rankId, int token, const QString& hexAddress) {
    if (rankId != m_currentRankId || !m_evalTokenToVarobj.contains(token)) return;
    const QString varobjName = m_evalTokenToVarobj.take(token);
    if (!m_varobjToNode.contains(varobjName)) return;

    VariableNode* node = m_varobjToNode[varobjName];
    if (!node->value.contains(QLatin1Char('@')) && node->value.startsWith(QLatin1Char('{'))) {
        node->value = QStringLiteral("%1 @ %2").arg(node->value, hexAddress);
        const QModelIndex idx = getIndexForNode(node);
        if (idx.isValid()) {
            emit dataChanged(idx, idx.siblingAtColumn(2), {Qt::DisplayRole, Qt::ToolTipRole});
        }
    }
}

VariableNode* VariableTreeModel::getNode(const QModelIndex& index) const {
    if (index.isValid()) {
        if (auto* node = static_cast<VariableNode*>(index.internalPointer())) return node;
    }
    return m_rootNode.get();
}

void VariableTreeModel::storePreviousValues(VariableNode* node) {
    if (!node) return;
    if (!node->name.isEmpty() && !node->value.isEmpty() && node->value != "{...}") {
        const QString expr = buildExpressionPath(node);
        m_previousValues[expr.isEmpty() ? node->name : expr] = node->value;
    }
    for (const auto& child : node->children) {
        storePreviousValues(child.get());
    }
}

} // namespace gridlock
