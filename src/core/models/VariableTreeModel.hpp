/**
 * @file VariableTreeModel.hpp
 * @brief Qt item model presenting hierarchical local variables, structs, and synthetic assembly groups per MPI rank.
 *
 * Implements lazy tree expansion (`canFetchMore`/`fetchMore`) over both GDB/MI
 * (`-var-create` / `-var-list-children`) and LLDB-DAP (`scopes` / `variables`),
 * tracks step-to-step value deltas in `m_previousValues`, and applies plugin
 * custom type visualizers non-destructively.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include <QAbstractItemModel>
#include <QJsonArray>
#include <QList>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVector>

#include "../hpc/IBackendCoordinator.hpp"
#include "../hpc/openmp/LibgompFallbackInspector.hpp"
#include "VariableNode.hpp"

namespace gridlock {

/// @brief Three-column (`Name`, `Value`, `Type`) hierarchical tree model for active stack-frame variables.
///
/// @par Threading & Lifetime Invariants
/// Lives on the Qt GUI thread. `loadLocals()` snapshots prior scalar values into
/// `m_previousValues` before issuing backend queries so changed values highlight across
/// single-step transitions. Before resetting or deleting any subtree,
/// `unregisterSubtreeDescendants()` purges `m_varobjToNode` and `m_pendingChildFetches` to
/// prevent dangling pointers on late async responses.
class VariableTreeModel : public QAbstractItemModel {
    Q_OBJECT
public:
    /// @brief Constructs the model and connects to @p coordinator variable signals.
    explicit VariableTreeModel(IBackendCoordinator* coordinator, QObject* parent = nullptr);

    /// @brief Releases active backend GDB variable objects and resets internal state.
    ~VariableTreeModel() override;

    /// @brief Returns the model index for `(row, column)` beneath @p parent.
    QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;

    /// @brief Returns the parent model index of @p child.
    QModelIndex parent(const QModelIndex& child) const override;

    /// @brief Returns the number of child rows beneath @p parent.
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;

    /// @brief Returns the fixed column count (`3`: Name, Value, Type).
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;

    /// @brief Returns display text, edit text, monospace font, tooltip, or step-delta highlight brush.
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

    /// @brief Enables `Qt::ItemIsEditable` on scalar, enum, and pointer leaf Value cells (column `1`).
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    /// @brief Commits an inline Value cell edit and emits @ref variableEditRequested().
    bool setData(const QModelIndex& index, const QVariant& value, int role = Qt::EditRole) override;

    /// @brief Returns horizontal column header titles (`"Name"`, `"Value"`, `"Type"`).
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    /// @brief Returns true when @p parent has loaded or unloaded child fields.
    bool hasChildren(const QModelIndex& parent = QModelIndex()) const override;

    /// @brief Returns true when @p parent has remote children that have not yet been fetched.
    bool canFetchMore(const QModelIndex& parent) const override;

    /// @brief Requests child fields from GDB/MI or LLDB-DAP when the user expands @p parent.
    void fetchMore(const QModelIndex& parent) override;

    /// @brief Custom Qt role returning an OpenMP data-sharing tag (`"shared"`, `"private"`, `"firstprivate"`, `"threadprivate"`).
    static constexpr int OmpSharingRole = Qt::UserRole + 10;

    /// @brief Returns the full C/C++ or explicit watch expression path for @p index.
    QString expressionPath(const QModelIndex& index) const;

    /// @brief Returns the OpenMP data-sharing clause tag for @p index, or empty when untagged.
    [[nodiscard]] QString ompSharingTag(const QModelIndex& index) const;

    /// @brief Returns true when @p index belongs to the synthetic `[Registers & ELF Symbols]` subtree.
    [[nodiscard]] bool isSyntheticNode(const QModelIndex& index) const;

    /// @brief Returns the resolved target virtual memory address attached to @p index, or `0` if unavailable.
    [[nodiscard]] uint64_t memoryAddressForIndex(const QModelIndex& index) const;

    /// @brief Returns the count of top-level non-synthetic DWARF local variables in the model.
    [[nodiscard]] int dwarfLocalCount() const;

    /// @brief Returns true when a synthetic `[Registers & ELF Symbols]` root group is currently attached.
    [[nodiscard]] bool hasAssemblyInspectionGroup() const;

    /// @brief Returns the top-level model index of `[Registers & ELF Symbols]`, or an invalid index if absent.
    [[nodiscard]] QModelIndex assemblyInspectionRootIndex() const;

    /// @brief Installs or replaces the collapsible `[Registers & ELF Symbols]` root group below DWARF locals.
    ///
    /// Preserves previous values for step-delta highlighting; passing null removes the group.
    void setAssemblyInspectionGroup(std::unique_ptr<VariableNode> syntheticRoot);

    /// @brief Removes the synthetic `[Registers & ELF Symbols]` root group if present.
    void clearAssemblyInspectionGroup();

    /// @brief Snapshots current values for diff highlighting and queries top-level local variables on zero-based @p rankId.
    void loadLocals(int rankId);

    /// @brief Deletes backend GDB variable objects and resets the tree model to empty.
    void clear();

    /// @brief Clears stale locals immediately and shows a non-editable running or status placeholder row for @p rankId.
    void showRunningPlaceholder(int rankId, const QString& statusLabel = QString());

    /// @brief Result returned by a plugin custom type visualizer callback for a single variable row.
    struct CustomVariableVisualization {
        /// @brief True when a visualizer matched the variable type.
        bool matched = false;
        /// @brief Formatted summary string replacing the Value column.
        QString summary;
        /// @brief Synthetic child row inserted beneath the visualized variable.
        struct ChildRow {
            /// @brief Child label.
            QString name;
            /// @brief Child display value.
            QString value;
            /// @brief Child type signature.
            QString type;
        };
        /// @brief Ordered synthetic child rows.
        QVector<ChildRow> children;
    };

    /// @brief Callback signature resolving plugin custom type visualizers for a variable.
    using TypeVisualizerResolver = std::function<CustomVariableVisualization(
        int rankId,
        const QString& name,
        const QString& expression,
        const QString& typeName,
        const QString& rawValue,
        uint64_t address)>;

    /// @brief Installs or clears a plugin type visualizer callback applied to matching variable rows.
    void setTypeVisualizerResolver(TypeVisualizerResolver resolver);

    /// @brief Re-evaluates plugin type visualizers across all currently loaded rows.
    void refreshCustomVisualizers();

signals:
    /// @brief Emitted when a leaf variable Value cell is edited via @ref setData().
    void variableEditRequested(int rankId, const QString& fullExpression, const QString& newValue);

    /// @brief Emitted after top-level frame locals finish resolving for @p rankId (`0` triggers assembly fallback inspection).
    void topLevelLocalsResolved(int rankId, int dwarfLocalCount);

public slots:
    /// @brief Parses asynchronous GDB/MI variable responses via `GdbMiParser` and forwards them to typed handler slots.
    void handleGdbOutput(int rankId, const QString& output);

    /// @brief Creates GDB variable objects for parsed `-stack-list-variables` symbol @p names on @p rankId.
    void onStackVariableNamesListed(int rankId, const QStringList& names);

    /// @brief Upserts a top-level @ref VariableNode from a parsed `-var-create` result on @p rankId.
    void onVariableObjectCreated(int rankId,
                                 const QString& varobjName,
                                 const QString& symbolName,
                                 const QString& type,
                                 const QString& value,
                                 int numChildren);

    /// @brief Populates child rows under @p parentVarobj from a parsed `-var-list-children` record on @p rankId.
    void onVariableObjectChildrenListed(int rankId,
                                        const QString& parentVarobj,
                                        const QVariantList& children);

    /// @brief Attaches a resolved aggregate base address (`@ 0x...`) from tokenized evaluation @p token on @p rankId.
    void onTokenizedAddressEvaluated(int rankId, int token, const QString& hexAddress);

    /// @brief Populates root (`parentVarRef == 0`) or child @ref VariableNode entries from a DAP `variables` response on @p rankId.
    void onLocalsUpdated(int rankId, int parentVarRef, const QJsonArray& variables);

    /// @brief Populates lazy child entries resolved via `IBackendCoordinator::requestVariableChildren()`.
    void onVariableChildrenUpdated(int rankId,
                                   const QString& parentExpression,
                                   const QVariantList& children);

    /// @brief Filters a DAP `scopes` response on @p rankId and requests variables for the `"Locals"` scope.
    void onScopesUpdated(int rankId, const QJsonArray& scopes);

private:
    VariableNode* getNode(const QModelIndex& index) const;
    QModelIndex getIndexForNode(VariableNode* node) const;
    QString buildExpressionPath(const VariableNode* node) const;
    VariableNode* findNodeByExpr(VariableNode* root, const QString& expr) const;
    static bool isCompositeVariable(const VariableNode* node);
    void storePreviousValues(VariableNode* node);
    void unregisterSubtreeDescendants(VariableNode* node);
    void applyVisualizerToNode(VariableNode* node);
    void tagRemainingOpenMpFrameLocals();
    bool hasOpenMpTaggedLocals() const;
    bool tryPromoteDapOutlinedChildren(VariableNode* targetParent, const QJsonArray& variables);
    QJsonArray normalizeDapLocalsForOpenMp(const QJsonArray& variables, QVector<int>* outLazyVarRefs) const;
    bool tryUnpackInlineOmpVarobj(const QString& varobjName,
                                  const QString& symbolName,
                                  const QString& type,
                                  const QString& value);
    bool tryPromoteVarobjOutlinedChildren(VariableNode* parentNode, const QVariantList& children);
    bool promoteOutlinedStructChildrenToTopLevel(
        VariableNode* containerNode,
        const QVector<gridlock::core::hpc::UnpackedOmpVariable>& members,
        const QStringList& childVarobjs = {});

    QPointer<IBackendCoordinator> m_coordinator;
    std::unique_ptr<VariableNode> m_rootNode;
    int m_currentRankId = -1;
    int m_updateCounter = 0;

    QStringList m_createdVarobjs;
    QHash<QString, VariableNode*> m_varobjToNode;
    QSet<VariableNode*> m_pendingChildFetches;

    int m_evalCounter = 10000;
    int m_activeLocalsVarRef = -1;
    QHash<int, QString> m_evalTokenToVarobj;
    QHash<QString, QString> m_previousValues;
    TypeVisualizerResolver m_typeVisualizerResolver;
};

} // namespace gridlock
