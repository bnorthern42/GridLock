// Qt item model presenting hierarchical local variables, structs, and
// synthetic `[Registers & ELF Symbols]` inspection groups per MPI rank.
//
// Implements lazy tree expansion (`canFetchMore`/`fetchMore`) over both GDB/MI
// (`-var-create` / `-var-list-children`) and LLDB-DAP (`scopes` / `variables`),
// tracks step-to-step value deltas in `m_previousValues`, and applies plugin
// custom type visualizers non-destructively.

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
#include "VariableNode.hpp"

namespace gridlock {

// Three-column (`Name`, `Value`, `Type`) hierarchical tree model for active
// stack-frame variables and synthetic assembly inspection rows.
//
// Lives on the Qt GUI thread. `loadLocals()` snapshots prior scalar values into
// `m_previousValues` before issuing backend queries so changed values highlight
// across single-step transitions. Before resetting or deleting any subtree,
// `unregisterSubtreeDescendants()` purges `m_varobjToNode` and
// `m_pendingChildFetches` to prevent dangling pointers on late async responses.
class VariableTreeModel : public QAbstractItemModel {
    Q_OBJECT
public:
    // Constructs the model and connects to `coordinator` variable signals.
    explicit VariableTreeModel(IBackendCoordinator* coordinator, QObject* parent = nullptr);

    // Releases active backend GDB variable objects and resets internal state.
    ~VariableTreeModel() override;

    // Returns the model index for `(row, column)` beneath `parent`.
    QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;

    // Returns the parent model index of `child`.
    QModelIndex parent(const QModelIndex& child) const override;

    // Returns the number of child rows beneath `parent`.
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;

    // Returns the fixed column count (`3`: Name, Value, Type).
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;

    // Returns display text, edit text, monospace font, tooltip, or step-delta
    // highlight brush for `index` and `role`.
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

    // Enables `Qt::ItemIsEditable` on scalar, enum, and pointer leaf Value
    // cells (column `1`).
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    // Commits an inline Value cell edit and emits `variableEditRequested()`.
    bool setData(const QModelIndex& index, const QVariant& value, int role = Qt::EditRole) override;

    // Returns horizontal column header titles (`"Name"`, `"Value"`, `"Type"`).
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    // Returns true when `parent` has loaded or unloaded child fields.
    bool hasChildren(const QModelIndex& parent = QModelIndex()) const override;

    // Returns true when `parent` has remote children that have not yet been
    // fetched.
    bool canFetchMore(const QModelIndex& parent) const override;

    // Requests child fields from GDB/MI or LLDB-DAP when the user expands
    // `parent`.
    void fetchMore(const QModelIndex& parent) override;

    // Returns the full C/C++ or explicit watch expression path for `index`.
    QString expressionPath(const QModelIndex& index) const;

    // Returns true when `index` belongs to the synthetic
    // `[Registers & ELF Symbols]` subtree.
    [[nodiscard]] bool isSyntheticNode(const QModelIndex& index) const;

    // Returns the resolved target virtual memory address attached to `index`,
    // or `0` if unavailable.
    [[nodiscard]] uint64_t memoryAddressForIndex(const QModelIndex& index) const;

    // Returns the count of top-level non-synthetic DWARF local variables in the
    // model.
    [[nodiscard]] int dwarfLocalCount() const;

    // Returns true when a synthetic `[Registers & ELF Symbols]` root group is
    // currently attached.
    [[nodiscard]] bool hasAssemblyInspectionGroup() const;

    // Returns the top-level model index of `[Registers & ELF Symbols]`, or an
    // invalid index if absent.
    [[nodiscard]] QModelIndex assemblyInspectionRootIndex() const;

    // Installs or replaces the collapsible `[Registers & ELF Symbols]` root
    // group below DWARF locals, preserving previous values for step-delta
    // highlighting; passing null removes the group.
    void setAssemblyInspectionGroup(std::unique_ptr<VariableNode> syntheticRoot);

    // Removes the synthetic `[Registers & ELF Symbols]` root group if present.
    void clearAssemblyInspectionGroup();

    // Snapshots current values for diff highlighting and queries top-level
    // local variables on zero-based `rankId`.
    void loadLocals(int rankId);

    // Deletes backend GDB variable objects and resets the tree model to empty.
    void clear();

    // Clears stale locals immediately and shows a non-editable running or
    // status placeholder row for `rankId`.
    void showRunningPlaceholder(int rankId, const QString& statusLabel = QString());

    // Result returned by a plugin custom type visualizer callback for a single
    // variable row.
    struct CustomVariableVisualization {
        // True when a visualizer matched the variable type.
        bool matched = false;
        // Formatted summary string replacing the Value column.
        QString summary;
        // Synthetic child row inserted beneath the visualized variable.
        struct ChildRow {
            // Child label.
            QString name;
            // Child display value.
            QString value;
            // Child type signature.
            QString type;
        };
        // Ordered synthetic child rows.
        QVector<ChildRow> children;
    };

    // Callback signature resolving plugin custom type visualizers for a variable.
    using TypeVisualizerResolver = std::function<CustomVariableVisualization(
        int rankId,
        const QString& name,
        const QString& expression,
        const QString& typeName,
        const QString& rawValue,
        uint64_t address)>;

    // Installs or clears a plugin type visualizer callback applied to matching
    // variable rows.
    void setTypeVisualizerResolver(TypeVisualizerResolver resolver);

    // Re-evaluates plugin type visualizers across all currently loaded rows.
    void refreshCustomVisualizers();

signals:
    // Emitted when a leaf variable Value cell is edited via `setData()`.
    void variableEditRequested(int rankId, const QString& fullExpression, const QString& newValue);

    // Emitted after top-level frame locals finish resolving for `rankId`
    // (`dwarfLocalCount == 0` triggers assembly fallback inspection).
    void topLevelLocalsResolved(int rankId, int dwarfLocalCount);

public slots:
    // Parses asynchronous GDB/MI variable responses via `GdbMiParser` and
    // forwards them to typed handler slots.
    void handleGdbOutput(int rankId, const QString& output);

    // Creates GDB variable objects for parsed `-stack-list-variables` symbol
    // `names` on `rankId`.
    void onStackVariableNamesListed(int rankId, const QStringList& names);

    // Upserts a top-level `VariableNode` from a parsed `-var-create` result on
    // `rankId`.
    void onVariableObjectCreated(int rankId,
                                 const QString& varobjName,
                                 const QString& symbolName,
                                 const QString& type,
                                 const QString& value,
                                 int numChildren);

    // Populates child rows under `parentVarobj` from a parsed
    // `-var-list-children` record on `rankId`.
    void onVariableObjectChildrenListed(int rankId,
                                        const QString& parentVarobj,
                                        const QVariantList& children);

    // Attaches a resolved aggregate base address (`@ 0x...`) from tokenized
    // evaluation `token` on `rankId`.
    void onTokenizedAddressEvaluated(int rankId, int token, const QString& hexAddress);

    // Populates root (`parentVarRef == 0`) or child `VariableNode` entries from
    // a DAP `variables` response on `rankId`.
    void onLocalsUpdated(int rankId, int parentVarRef, const QJsonArray& variables);

    // Populates lazy child entries resolved via
    // `IBackendCoordinator::requestVariableChildren()`.
    void onVariableChildrenUpdated(int rankId,
                                   const QString& parentExpression,
                                   const QVariantList& children);

    // Filters a DAP `scopes` response on `rankId` and requests variables for
    // the `"Locals"` scope.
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
