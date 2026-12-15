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
