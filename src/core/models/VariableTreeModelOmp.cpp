/**
 * @file VariableTreeModelOmp.cpp
 * @brief OpenMP outlined struct (`.omp_data_i`, `.omp_data_s`, `.omp_data_o`) top-level unpacking
 *        and `shared` / `private` / `firstprivate` / `threadprivate` clause tagging for `VariableTreeModel`.
 */

#include "VariableTreeModel.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

namespace gridlock {

namespace {

constexpr qsizetype kMaxTrackedVarobjs = 4096;

void recordCreatedVarobj(QStringList& created, const QString& varobj) {
    if (varobj.isEmpty() || created.contains(varobj)) return;
    if (created.size() >= kMaxTrackedVarobjs) {
        created.removeFirst();
    }
    created.append(varobj);
}

}  // namespace

QString VariableTreeModel::ompSharingTag(const QModelIndex& index) const {
    if (!index.isValid()) return QString();
    const VariableNode* node = getNode(index);
    return (node && node != m_rootNode.get()) ? node->ompSharingTag : QString();
}

bool VariableTreeModel::hasOpenMpTaggedLocals() const {
    if (!m_rootNode) return false;
    for (const auto& ch : m_rootNode->children) {
        if (ch && !ch->ompSharingTag.isEmpty()) return true;
    }
    return false;
}

void VariableTreeModel::tagRemainingOpenMpFrameLocals() {
    using gridlock::core::hpc::LibgompFallbackInspector;
    if (!m_rootNode) return;
    for (size_t i = 0; i < m_rootNode->children.size(); ++i) {
        VariableNode* ch = m_rootNode->children[i].get();
        if (!ch || ch->isSynthetic || ch->type == QLatin1String("status") || !ch->ompSharingTag.isEmpty()) {
            continue;
        }
        if (LibgompFallbackInspector::isOutlinedOmpDataStruct(ch->name, ch->type)) continue;
        const auto kind = LibgompFallbackInspector::classifyVariableSharing(QString(), ch->name, ch->type, ch->value);
        ch->ompSharingTag = LibgompFallbackInspector::sharingKindTag(kind);
        const QModelIndex idx = createIndex(static_cast<int>(i), 0, ch);
        emit dataChanged(idx, idx.siblingAtColumn(2), {Qt::DisplayRole, Qt::ToolTipRole, OmpSharingRole});
    }
}

bool VariableTreeModel::tryPromoteDapOutlinedChildren(VariableNode* targetParent, const QJsonArray& variables) {
    using gridlock::core::hpc::LibgompFallbackInspector;
    using gridlock::core::hpc::UnpackedOmpVariable;
    if (!targetParent || targetParent == m_rootNode.get() || targetParent->parent != m_rootNode.get() ||
        variables.isEmpty() || !LibgompFallbackInspector::isOutlinedOmpDataStruct(targetParent->name, targetParent->type)) {
        return false;
    }
    QVector<UnpackedOmpVariable> members;
    members.reserve(variables.size());
    for (const QJsonValue& val : variables) {
        const QJsonObject var = val.toObject();
        const QString fName = var[QStringLiteral("name")].toString();
        if (fName.isEmpty() || fName.contains(QStringLiteral("@entry"))) continue;
        UnpackedOmpVariable u;
        u.name = fName;
        u.value = var[QStringLiteral("value")].toString();
        u.type = var[QStringLiteral("type")].toString();
        u.variablesReference = var[QStringLiteral("variablesReference")].toInt(0);
        u.watchExpression = LibgompFallbackInspector::buildOutlinedWatchExpression(
            targetParent->name, targetParent->type, fName);
        const QString hint = var[QStringLiteral("ompSharing")].toString(var[QStringLiteral("ompClause")].toString());
        u.sharing = LibgompFallbackInspector::classifyVariableSharing(
            targetParent->name, fName, u.type, u.value, hint);
        members.append(std::move(u));
    }
    return promoteOutlinedStructChildrenToTopLevel(targetParent, members);
}

QJsonArray VariableTreeModel::normalizeDapLocalsForOpenMp(const QJsonArray& variables,
                                                         QVector<int>* outLazyVarRefs) const {
    using gridlock::core::hpc::LibgompFallbackInspector;
    using gridlock::core::hpc::OmpDataSharingKind;

    bool frameHasOutlinedOmp = false;
    for (const QJsonValue& val : variables) {
        const QJsonObject var = val.toObject();
        if (LibgompFallbackInspector::isOutlinedOmpDataStruct(var[QStringLiteral("name")].toString(),
                                                              var[QStringLiteral("type")].toString())) {
            frameHasOutlinedOmp = true;
            break;
        }
    }

    QJsonArray out;
    for (const QJsonValue& val : variables) {
        QJsonObject var = val.toObject();
        const QString name = var[QStringLiteral("name")].toString();
        const QString type = var[QStringLiteral("type")].toString();
        const QString value = var[QStringLiteral("value")].toString();
        const int varRef = var[QStringLiteral("variablesReference")].toInt(0);

        if (LibgompFallbackInspector::isOutlinedOmpDataStruct(name, type)) {
            const QJsonArray explicitChildren = var[QStringLiteral("children")].toArray();
            if (!explicitChildren.isEmpty()) {
                for (const QJsonValue& cv : explicitChildren) {
                    QJsonObject co = cv.toObject();
                    const QString cName = co[QStringLiteral("name")].toString();
                    if (cName.isEmpty()) continue;
                    const QString cVal = co[QStringLiteral("value")].toString();
                    const QString cType = co[QStringLiteral("type")].toString();
                    const QString cHint = co[QStringLiteral("ompSharing")].toString(co[QStringLiteral("ompClause")].toString());
                    const auto kind = LibgompFallbackInspector::classifyVariableSharing(name, cName, cType, cVal, cHint);
                    co[QStringLiteral("watchExpression")] =
                        LibgompFallbackInspector::buildOutlinedWatchExpression(name, type, cName);
                    co[QStringLiteral("ompSharing")] = LibgompFallbackInspector::sharingKindTag(kind);
                    out.append(co);
                }
                continue;
            }
            const auto inlineMembers = LibgompFallbackInspector::parseInlineStructMembers(name, type, value);
            if (!inlineMembers.isEmpty()) {
                for (const auto& m : inlineMembers) {
                    QJsonObject mo;
                    mo[QStringLiteral("name")] = m.name;
                    mo[QStringLiteral("value")] = m.value;
                    mo[QStringLiteral("type")] = m.type;
                    mo[QStringLiteral("variablesReference")] = m.variablesReference;
                    mo[QStringLiteral("watchExpression")] = m.watchExpression;
                    mo[QStringLiteral("ompSharing")] = LibgompFallbackInspector::sharingKindTag(m.sharing);
                    out.append(mo);
                }
                continue;
            }
            if (varRef > 0 && outLazyVarRefs) outLazyVarRefs->append(varRef);
            out.append(var);
            continue;
        }

        const QString explicitHint = var[QStringLiteral("ompSharing")].toString(var[QStringLiteral("ompClause")].toString());
        if (!explicitHint.isEmpty()) {
            var[QStringLiteral("ompSharing")] =
                LibgompFallbackInspector::sharingKindTag(LibgompFallbackInspector::parseSharingTag(explicitHint));
        } else {
            const auto kind = LibgompFallbackInspector::classifyVariableSharing(QString(), name, type, value);
            if (kind == OmpDataSharingKind::Threadprivate || frameHasOutlinedOmp) {
                var[QStringLiteral("ompSharing")] = LibgompFallbackInspector::sharingKindTag(kind);
            }
        }
        out.append(var);
    }
    return out;
}

bool VariableTreeModel::tryUnpackInlineOmpVarobj(const QString& varobjName,
                                                 const QString& symbolName,
                                                 const QString& type,
                                                 const QString& value) {
    using gridlock::core::hpc::LibgompFallbackInspector;
    if (!LibgompFallbackInspector::isOutlinedOmpDataStruct(symbolName, type)) return false;
    const auto inlineMembers = LibgompFallbackInspector::parseInlineStructMembers(symbolName, type, value);
    if (inlineMembers.isEmpty()) return false;

    recordCreatedVarobj(m_createdVarobjs, varobjName);
    QSet<QString> existingNames;
    int insertPos = static_cast<int>(m_rootNode->children.size());
    for (size_t i = 0; i < m_rootNode->children.size(); ++i) {
        if (m_rootNode->children[i]) {
            existingNames.insert(m_rootNode->children[i]->name);
            if (insertPos == static_cast<int>(m_rootNode->children.size()) && m_rootNode->children[i]->isSynthetic) {
                insertPos = static_cast<int>(i);
            }
        }
    }

    std::vector<std::unique_ptr<VariableNode>> toInsert;
    toInsert.reserve(static_cast<size_t>(inlineMembers.size()));
    for (const auto& m : inlineMembers) {
        if (m.name.isEmpty() || existingNames.contains(m.name)) continue;
        existingNames.insert(m.name);
        auto child = std::make_unique<VariableNode>(
            m.name, m.type, m.value, QString(), m.numChildren, 0, m_rootNode.get());
        child->watchExpression = m.watchExpression;
        child->ompSharingTag = LibgompFallbackInspector::sharingKindTag(m.sharing);
        if (isCompositeVariable(child.get()) && child->numChildren == 0) {
            child->numChildren = 1;
        }
        applyVisualizerToNode(child.get());
        toInsert.push_back(std::move(child));
    }

    if (!toInsert.empty()) {
        const int lastRow = insertPos + static_cast<int>(toInsert.size()) - 1;
        beginInsertRows(QModelIndex(), insertPos, lastRow);
        for (size_t i = 0; i < toInsert.size(); ++i) {
            m_rootNode->children.insert(m_rootNode->children.begin() + insertPos + static_cast<ptrdiff_t>(i),
                                        std::move(toInsert[i]));
        }
        m_rootNode->numChildren = static_cast<int>(m_rootNode->children.size());
        endInsertRows();
    }
    tagRemainingOpenMpFrameLocals();
    return true;
}

bool VariableTreeModel::tryPromoteVarobjOutlinedChildren(VariableNode* parentNode, const QVariantList& children) {
    using gridlock::core::hpc::LibgompFallbackInspector;
    using gridlock::core::hpc::UnpackedOmpVariable;
    if (!parentNode || parentNode->parent != m_rootNode.get() || children.isEmpty() ||
        !LibgompFallbackInspector::isOutlinedOmpDataStruct(parentNode->name, parentNode->type)) {
        return false;
    }
    QVector<UnpackedOmpVariable> members;
    QStringList childVarobjs;
    members.reserve(children.size());
    childVarobjs.reserve(children.size());
    for (const QVariant& v : children) {
        const QVariantMap m = v.toMap();
        const QString exp = m.value(QStringLiteral("exp")).toString();
        if (exp.isEmpty()) continue;
        UnpackedOmpVariable u;
        u.name = exp;
        u.value = m.value(QStringLiteral("value")).toString();
        u.type = m.value(QStringLiteral("type")).toString();
        u.numChildren = m.value(QStringLiteral("numchild")).toInt();
        u.watchExpression = LibgompFallbackInspector::buildOutlinedWatchExpression(
            parentNode->name, parentNode->type, exp);
        u.sharing = LibgompFallbackInspector::classifyVariableSharing(
            parentNode->name, exp, u.type, u.value);
        members.append(std::move(u));
        childVarobjs.append(m.value(QStringLiteral("varobjName")).toString());
    }
    return promoteOutlinedStructChildrenToTopLevel(parentNode, members, childVarobjs);
}

bool VariableTreeModel::promoteOutlinedStructChildrenToTopLevel(
    VariableNode* containerNode,
    const QVector<gridlock::core::hpc::UnpackedOmpVariable>& members,
    const QStringList& childVarobjs) {
    using gridlock::core::hpc::LibgompFallbackInspector;
    if (!m_rootNode || !containerNode || containerNode->parent != m_rootNode.get() || members.isEmpty()) {
        return false;
    }

    int containerRow = -1;
    for (size_t i = 0; i < m_rootNode->children.size(); ++i) {
        if (m_rootNode->children[i].get() == containerNode) {
            containerRow = static_cast<int>(i);
            break;
        }
    }
    if (containerRow < 0) return false;

    m_pendingChildFetches.remove(containerNode);
    unregisterSubtreeDescendants(containerNode);
    QSet<QString> purgedVarobjs;
    if (!containerNode->varobjName.isEmpty()) {
        purgedVarobjs.insert(containerNode->varobjName);
    }
    for (auto it = m_varobjToNode.begin(); it != m_varobjToNode.end();) {
        if (it.value() == containerNode || purgedVarobjs.contains(it.key())) {
            purgedVarobjs.insert(it.key());
            it = m_varobjToNode.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_evalTokenToVarobj.begin(); it != m_evalTokenToVarobj.end();) {
        if (purgedVarobjs.contains(it.value())) {
            it = m_evalTokenToVarobj.erase(it);
        } else {
            ++it;
        }
    }

    beginRemoveRows(QModelIndex(), containerRow, containerRow);
    m_rootNode->children.erase(m_rootNode->children.begin() + containerRow);
    m_rootNode->numChildren = static_cast<int>(m_rootNode->children.size());
    endRemoveRows();

    QSet<QString> existingNames;
    for (const auto& ch : m_rootNode->children) {
        if (ch) existingNames.insert(ch->name);
    }

    std::vector<std::unique_ptr<VariableNode>> toInsert;
    toInsert.reserve(static_cast<size_t>(members.size()));
    for (int i = 0; i < members.size(); ++i) {
        const auto& m = members.at(i);
        if (m.name.isEmpty() || existingNames.contains(m.name)) continue;
        existingNames.insert(m.name);

        const QString varobj = (i < childVarobjs.size()) ? childVarobjs.at(i) : QString();
        auto node = std::make_unique<VariableNode>(
            m.name, m.type, m.value, varobj, m.numChildren, m.variablesReference, m_rootNode.get());
        node->watchExpression = m.watchExpression;
        node->ompSharingTag = LibgompFallbackInspector::sharingKindTag(m.sharing);
        if (isCompositeVariable(node.get()) && node->numChildren == 0) {
            node->numChildren = 1;
        }
        applyVisualizerToNode(node.get());
        toInsert.push_back(std::move(node));
    }

    if (!toInsert.empty()) {
        const int firstRow = (std::min)(containerRow, static_cast<int>(m_rootNode->children.size()));
        const int lastRow = firstRow + static_cast<int>(toInsert.size()) - 1;
        beginInsertRows(QModelIndex(), firstRow, lastRow);
        for (size_t i = 0; i < toInsert.size(); ++i) {
            VariableNode* raw = toInsert[i].get();
            if (!raw->varobjName.isEmpty()) {
                m_varobjToNode[raw->varobjName] = raw;
                recordCreatedVarobj(m_createdVarobjs, raw->varobjName);
            }
            m_rootNode->children.insert(m_rootNode->children.begin() + firstRow + static_cast<ptrdiff_t>(i),
                                        std::move(toInsert[i]));
        }
        m_rootNode->numChildren = static_cast<int>(m_rootNode->children.size());
        endInsertRows();
    }

    tagRemainingOpenMpFrameLocals();
    return true;
}

}  // namespace gridlock
