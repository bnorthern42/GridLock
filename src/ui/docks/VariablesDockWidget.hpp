/**
 * @file VariablesDockWidget.hpp
 * @brief Hierarchical local variable inspection tree dock widget.
 *
 * Implements a dockable widget presenting scope variables, memory addresses,
 * and types for any selected MPI rank via VariableTreeModel and GDB/DAP backends.
 */

#pragma once

#include <QComboBox>
#include <QLineEdit>
#include <QHash>
#include <QPointer>
#include <QSortFilterProxyModel>
#include <QString>
#include <QTreeView>
#include <QWidget>

#include "../../RankState.hpp"
#include "../../core/models/AssemblyVariableProvider.hpp"
#include "../../core/models/VariableTreeModel.hpp"

class IBackendCoordinator;
class QMenu;

namespace gridlock::core::plugins {
class PluginHostBridge;
}  // namespace gridlock::core::plugins

namespace gridlock {

/**
 * @class VariablesDockWidget
 * @brief UI dock displaying stack frame local variables and memory addresses.
 */
class VariablesDockWidget : public QWidget {
    Q_OBJECT

public:
    /**
     * @brief Constructs the variables inspection dock widget.
     * @param parent Optional parent widget.
     */
    explicit VariablesDockWidget(QWidget* parent = nullptr);

    /**
     * @brief Destructor releasing attached models and UI components.
     */
    ~VariablesDockWidget() override;

    /** @brief Attaches a backend coordinator and hooks execution stop/state events.
     * @param coordinator Pointer to active backend coordinator.
     */
    void setCoordinator(::IBackendCoordinator* coordinator);

    /** @brief Clears the variable tree model and resets cached per-rank stop states across session transitions. */
    void clear();

    /**
     * @brief Promotes a local variable name to the Watch Expressions differential grid.
     * @param variableName Local variable or expression string to watch across MPI ranks.
     * @return True if a non-empty variable name was promoted, false otherwise.
     */
    bool promoteVariableToWatch(const QString& variableName);

    /** @brief Copies the currently selected variable value (Ctrl+C) to the system clipboard. */
    bool copySelectedVariableValue() const;

    /** @brief Returns the 0-based MPI rank currently displayed in this dock. */
    int focusedRank() const { return m_currentRankId; }

    /** @brief Synchronizes the rank selector dropdown and model to @p rankId without emitting `rankSelectionChanged`. */
    void setFocusedRank(int rankId, int rankCount = -1);

    /** @brief Updates local variables in the tree strictly when @p rankId matches `focusedRank()`. */
    bool applyLocalsForRank(int rankId, const QJsonArray& locals);

    /** @brief Returns the underlying `VariableTreeModel` instance. */
    VariableTreeModel* variableModel() const { return m_model; }

    /** @brief Opens the non-modal monospace Full-Value Inspection popover dialog for @p title and @p fullText. */
    QDialog* inspectFullValue(const QString& title, const QString& fullText);

    /** @brief Attaches the native plugin host bridge to populate dynamic variable context actions and custom type visualizers. */
    void setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge);

    /** @brief Builds a context menu for @p proxyIdx including matching **Plugin Actions** entries. */
    QMenu* createContextMenuForIndex(const QModelIndex& proxyIdx, QWidget* menuParent = nullptr);

    /** @brief Returns the most recent full-value text shown in the `Inspect Full Value...` popover. */
    QString lastInspectedFullValue() const { return m_lastInspectedFullValue; }

    /** @brief Re-applies active ThemeManager colors to the Scope header bar, combo box, and search edit. */
    Q_INVOKABLE void reloadStyle();

    /** @brief Returns the currently selected rank scope ID. */
    int currentRankId() const { return m_currentRankId; }

    /** @brief Immediately clears stale variables for @p rankId when that rank resumes running. */
    void clearForRunningRank(int rankId, const QString& statusLabel = QString());

    /** @brief Binds the active ELF binary inspector used for ELF data symbols and stack symbolization. */
    void setElfInspector(const gridlock::core::ElfBinaryInspector* inspector);

    /** @brief Binds the live target memory reader used for ELF data symbol previews and top-of-stack words. */
    void setMemoryReader(gridlock::models::AssemblyInspectionContext::MemoryReader reader);

    /**
     * @brief Updates the active stopped-frame register/assembly context and refreshes the synthetic
     *        `[Registers & ELF Symbols]` root group when in an assembly frame or when DWARF locals are empty.
     */
    void updateAssemblyInspectionContext(int rankId,
                                         bool isAssemblyFrame,
                                         gridlock::core::hpc::CpuArch arch,
                                         const QList<std::pair<QString, QString>>& registers);

    /** @brief Returns the ELF data symbol provider and cache backing `[Registers & ELF Symbols]`. */
    gridlock::models::AssemblyVariableProvider& assemblyVariableProvider() noexcept { return m_assemblyProvider; }
    const gridlock::models::AssemblyVariableProvider& assemblyVariableProvider() const noexcept {
        return m_assemblyProvider;
    }

signals:
    /** @brief Emitted whenever `setCoordinator` attaches or clears the active backend coordinator. */
    void coordinatorBound(::IBackendCoordinator* coordinator);
    /** @brief Emitted when a leaf variable value is edited in-place. */
    void variableEditRequested(int rankId, const QString& fullExpression, const QString& newValue);

    /** @brief Emitted when the user interactively selects a different rank from the Scope dropdown. */
    void rankSelectionChanged(int rankId);

    /**
     * @brief Emitted when a user promotes a variable from the tree into Watch Expressions.
     * @param expression The variable or expression string to add to Watch Expressions.
     */
    void watchExpressionRequested(const QString& expression);

    /**
     * @brief Emitted when a user arms a hardware data watchpoint from the variables context menu.
     * @param expression Watched variable or lvalue memory expression.
     * @param accessMode Access mode integer (`0 = Write`, `1 = Read`, `2 = ReadWrite`).
     */
    void dataWatchpointRequested(const QString& expression, int accessMode);

    /**
     * @brief Emitted when the user selects "Graph Pointer / Struct..." on a variable row.
     */
    void visualizeInPointerGraphRequested(const QString& exprPath,
                                          const QString& varName,
                                          const QString& varValue,
                                          const QString& varType);

    /**
     * @brief Emitted when the user selects "Plot 1D/2D Array..." on a variable row.
     */
    void plotArrayRequested(const QString& expression, const QString& typeString);

    /**
     * @brief Emitted when the user chooses "Open Value in Programmer's Calculator" on a variable row.
     * @param text Formatted numeric value or pointer address ("0x...").
     */
    void sendToCalculatorRequested(const QString& text);

    /** @brief Emitted when the user chooses "Jump in MemView" on an ELF symbol, stack slot, or pointer register. */
    void openMemoryAtAddressRequested(uint64_t address);

    /** @brief Emitted when the user chooses "Inspect Struct Layout..." on a struct/class variable row. */
    void inspectStructLayoutRequested(const QString& typeName);

    /** @brief Emitted when the user chooses "Track Across OpenMP Team Threads" on a local/outlined variable. */
    void trackAcrossOmpTeamThreadsRequested(const QString& expression);

public:
    /** @brief Updates the hybrid `MPI Rank -> OpenMP Team -> Thread/Task` correlation badge tooltip/label. */
    void setHybridContextBadge(const QString& badgeText);

    /** @brief Returns the active hybrid `MPI Rank -> OpenMP Team -> Thread/Task` correlation badge text. */
    QString hybridContextBadge() const { return m_hybridContextBadge; }

private slots:
    /**
     * @brief Handles rank selection changes from the dropdown combo box.
     * @param index ComboBox item index.
     */
    void onRankSelected(int index);

    /**
     * @brief Refreshes local variable tree when an MPI rank changes state.
     * @param rankId Zero-based rank index.
     * @param state State snapshot containing status and registers.
     */
    void onRankStateChanged(int rankId, const RankState& state);

    /**
     * @brief Rebuilds rank selector items when process count changes.
     */
    void onProcessCountChanged();

private:
    /**
     * @brief Constructs layout, scope/search header bar, and sortable tree view columns.
     */
    void setupUi();
    void bindModelSignals();
    void refreshAssemblyInspectionGroup(bool autoExpandRoot = true);

    QPointer<::IBackendCoordinator> m_coordinator;    ///< Attached backend coordinator.
    gridlock::core::plugins::PluginHostBridge* m_pluginBridge{nullptr}; ///< Optional plugin host bridge.
    QMetaObject::Connection m_visualizerConn;         ///< Live refresh hook for plugin type visualizers.
    VariableTreeModel* m_model{nullptr};              ///< Source hierarchical variable model.
    QSortFilterProxyModel* m_proxyModel{nullptr};     ///< Recursive case-insensitive filter & sort proxy.

    QComboBox* m_rankSelector{nullptr};               ///< Dropdown choosing target rank.
    QLineEdit* m_searchEdit{nullptr};                 ///< Live search box (`#variableSearchEdit`).
    QTreeView* m_variablesTree{nullptr};              ///< Multi-column sortable hierarchical tree view.

    int m_currentRankId = 0;                           ///< Active focused rank ID.
    QHash<int, QString> m_lastRankStates;              ///< Cached prior operational states.
    QString m_lastInspectedFullValue;                 ///< Most recent full-value inspection payload.
    gridlock::models::AssemblyVariableProvider m_assemblyProvider;
    gridlock::models::AssemblyInspectionContext m_assemblyCtx;
    bool m_hasAssemblyStopContext = false;
    bool m_localsResolvedForStop = false;
    int m_lastResolvedLocalCount = 0;
    QString m_hybridContextBadge;
};

}  // namespace gridlock
