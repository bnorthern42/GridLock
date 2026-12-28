/**
 * @file EditorTabManager.hpp
 * @brief Multi-document source code tab manager and dual-QTabWidget split-editor container.
 *
 * Hosts a primary QTabWidget and an independent multi-tab secondary split QTabWidget
 * inside a QSplitter layout with per-pane active focus highlights, tab-header split/move
 * context menus, gutter breakpoint synchronization, and dirty-buffer safeguards.
 */

#pragma once

#include <functional>
#include <memory>

#include <QHash>
#include <QList>
#include <QMessageBox>
#include <QPoint>
#include <QPointer>
#include <QSplitter>
#include <QString>
#include <QTabBar>
#include <QTabWidget>
#include <QWidget>

#include "../core/editor/CursorJumpHistory.hpp"
#include "../core/plugins/PluginHostBridge.hpp"

class QMenu;
class QTimer;
class QVBoxLayout;

namespace gridlock::ui {

class EditorBreadcrumbBar;
class SourceCodeView;

/**
 * @class EditorTabManager
 * @brief Manages open source files across primary and secondary split QTabWidget panes.
 */
class EditorTabManager : public QWidget {
    Q_OBJECT

public:
    /**
     * @enum SplitPane
     * @brief Identifies which split editor tab group currently holds focus.
     */
    enum class SplitPane {
        Primary = 0,
        Secondary = 1
    };

    /**
     * @brief Constructs the editor tab manager widget and internal QSplitter.
     * @param parent Optional parent widget context.
     */
    explicit EditorTabManager(QWidget* parent = nullptr);

    /** @brief Virtual destructor. */
    ~EditorTabManager() override;

    /**
     * @brief Opens a source file in a new primary tab or activates its existing primary tab.
     * @param filePath Relative or absolute path to the file on disk.
     * @return Pointer to the active SourceCodeView, or nullptr if read failed or preview-only.
     */
    SourceCodeView* openFile(const QString& filePath);

    /// Byte threshold (256 KB) above which `.csv`/`.tsv` files open in CsvTablePreviewWidget.
    static constexpr qint64 kLargeCsvPreviewThresholdBytes = 256 * 1024;

    /**
     * @brief Opens up to @p maxBytes of @p filePath in a fast raw-text SourceCodeView.
     */
    SourceCodeView* openRawTextPreview(const QString& filePath, qint64 maxBytes = 2 * 1024 * 1024);

    /**
     * @brief Opens @p filePath as a tab in the secondary split QTabWidget (or activates it if already open there).
     * @param filePath Relative or absolute path to the file on disk.
     * @param orientation Desired QSplitter orientation (`Qt::Horizontal` = Split Right, `Qt::Vertical` = Split Down).
     * @return Pointer to the opened or activated secondary SourceCodeView, or nullptr on failure.
     */
    SourceCodeView* openFileInSplit(const QString& filePath,
                                    Qt::Orientation orientation = Qt::Horizontal);

    /**
     * @brief Returns the focused SourceCodeView across both split panes (falling back to primary active tab).
     */
    SourceCodeView* currentSourceCodeView();
    const SourceCodeView* currentSourceCodeView() const;

    /**
     * @brief Returns the canonical/absolute file path of the active tab in the currently focused pane.
     */
    QString activeFilePath() const;

    /**
     * @brief Returns which split pane (`Primary` or `Secondary`) currently holds focus.
     */
    SplitPane focusedPane() const {
        return (m_splitActive && m_focusedPane == SplitPane::Secondary)
                   ? SplitPane::Secondary
                   : SplitPane::Primary;
    }

    /**
     * @brief Looks up an existing open SourceCodeView by canonical file path across primary and split panes.
     */
    SourceCodeView* getSourceCodeViewForFile(const QString& filePath);
    const SourceCodeView* getSourceCodeViewForFile(const QString& filePath) const;

    /**
     * @brief Returns all open SourceCodeView instances across both tab widgets displaying @p filePath.
     */
    QList<SourceCodeView*> viewsForFile(const QString& filePath) const;

    /** @brief Clears the execution PC highlight (`highlightExecutionLine(-1)`) across all open tabs in both panes. */
    void clearAllExecutionLines();

    /** @brief Closes and deallocates all open primary and secondary tabs and collapses any active split. */
    void clearAllTabs();

    /// Callback returning Save, Discard, or Cancel for an unsaved file close prompt.
    using UnsavedPromptHandler = std::function<QMessageBox::StandardButton(const QString& filePath)>;

    /** @brief Returns whether the primary editor tab at @p index has unsaved document modifications. */
    bool isTabModified(int index) const;

    /** @brief Returns whether @p index in @p tabWidget has unsaved document modifications. */
    bool isPaneTabModified(const QTabWidget* tabWidget, int index) const;

    /** @brief Installs a custom prompt handler (primarily for automated UI tests). */
    void setUnsavedPromptHandler(UnsavedPromptHandler handler) { m_unsavedPromptHandler = std::move(handler); }

    /** @brief Saves the primary editor tab at @p index to disk and clears its dirty indicator. */
    bool saveTab(int index);

    /** @brief Saves @p index in @p tabWidget to disk and refreshes its tab title. */
    bool savePaneTab(QTabWidget* tabWidget, int index);

    /** @brief Returns whether any open tab in either pane has unsaved modifications. */
    bool hasModifiedTabs() const;
    bool hasModifiedDiskTabs() const;

    /** @brief Prompts Save/Discard/Cancel for every modified primary and secondary tab before closing. */
    bool confirmCloseAllModifiedTabs();

    /** @brief Saves all modified primary and secondary editor buffers to disk. */
    int saveAllModifiedTabs();

    /** @brief Toggles the active editor tab between corresponding C/C++ header and source files. */
    bool switchHeaderSource(std::optional<Qt::Orientation> splitOrientation = std::nullopt);

    /** @brief Opens or activates @p filePath and places the cursor at `(oneBasedLine, zeroBasedColumn)`. */
    SourceCodeView* navigateToLocation(const QString& filePath, int oneBasedLine, int zeroBasedColumn = 0);

    /** @brief Shows or reorients the secondary split QTabWidget (seeding companion/active file). */
    void splitEditor(Qt::Orientation orientation);

    /** @brief Collapses and closes all tabs in the secondary split QTabWidget after dirty-buffer checks. */
    void closeSplit();

    /** @brief Convenience alias for closeSplit(). */
    void closeSplitEditor() { closeSplit(); }

    /** @brief Records the current cursor location into the cross-file jump list. */
    void recordCurrentCursorJump();
    /** @brief Returns true when backward cross-file jump history entries exist. */
    [[nodiscard]] bool canJumpBack() const noexcept { return m_jumpHistory.canJumpBack(); }
    /** @brief Returns true when forward cross-file jump history entries exist. */
    [[nodiscard]] bool canJumpForward() const noexcept { return m_jumpHistory.canJumpForward(); }
    /** @brief Navigates backward (`Ctrl+O`) in the cross-file jump list. */
    bool jumpBack();
    /** @brief Navigates forward (`Ctrl+I`) in the cross-file jump list. */
    bool jumpForward();

    /**
     * @brief Moves the tab at @p tabIndex in @p sourceTabs directly into the opposite split QTabWidget
     *        without reloading from disk (preserving cursor, undo stack, unsaved edits, and breakpoints).
     * @return True if the tab was moved across panes.
     */
    bool moveTabToOtherSplit(QTabWidget* sourceTabs, int tabIndex);

    /**
     * @brief Opens a synchronized copy of @p tabIndex from @p sourceTabs in `m_secondaryTabWidget`
     *        using @p orientation, seeded from the source tab's current in-memory buffer.
     */
    SourceCodeView* openTabCopyInSplit(QTabWidget* sourceTabs,
                                       int tabIndex,
                                       Qt::Orientation orientation = Qt::Horizontal);

    /** @brief Closes @p tabIndex in @p tabWidget after prompting Save/Discard/Cancel if modified. */
    bool closeTabInPane(QTabWidget* tabWidget, int tabIndex);

    /** @brief Closes all tabs other than @p keepIndex in @p tabWidget with Save/Discard/Cancel checks. */
    bool closeOtherTabsInPane(QTabWidget* tabWidget, int keepIndex);

    /** @brief Populates @p menu with tab-header context actions for @p tabIndex in @p tabWidget. */
    void populateTabBarContextMenu(QMenu* menu, QTabWidget* tabWidget, int tabIndex);

    /** @brief Displays the tab-header context menu at local tab-bar coordinates @p pos. */
    void showTabBarContextMenu(QTabWidget* tabWidget, const QPoint& pos);

    /** @brief Returns whether the secondary split editor pane is currently visible/active. */
    bool isSplitActive() const { return m_splitActive; }

    /** @brief Returns the active split orientation (`Qt::Horizontal` or `Qt::Vertical`). */
    Qt::Orientation splitOrientation() const { return m_splitOrientation; }

    /** @brief Returns the internal layout-managed `QSplitter` hosting primary and secondary tab panes. */
    QSplitter* editorSplitter() noexcept { return m_splitter; }
    const QSplitter* editorSplitter() const noexcept { return m_splitter; }

    /** @brief Returns the primary `QTabWidget` pane. */
    QTabWidget* primaryTabWidget() noexcept { return m_primaryTabWidget; }
    const QTabWidget* primaryTabWidget() const noexcept { return m_primaryTabWidget; }

    /** @brief Returns the secondary `QTabWidget` pane. */
    QTabWidget* secondaryTabWidget() noexcept { return m_secondaryTabWidget; }
    const QTabWidget* secondaryTabWidget() const noexcept { return m_secondaryTabWidget; }

    /** @brief Returns the active `SourceCodeView` in `m_secondaryTabWidget` when a split is open, or nullptr. */
    SourceCodeView* secondaryEditorView();
    const SourceCodeView* secondaryEditorView() const;

    /** @brief Updates inline variable ghost values across all open views displaying the active file or execution line. */
    void setInlineVariableValues(const QHash<QString, QString>& varValues);

    /** @brief Merges a single resolved inline variable ghost value across all open views displaying the active file or execution line. */
    void mergeInlineVariableValue(const QString& key, const QString& val);

    /** @brief Clears inline variable ghost values across all open SourceCodeView panes. */
    void clearInlineVariableValues();

    /** @brief Reloads styles, active-pane focus chrome, and syntax highlighting across all open tabs in both panes. */
    void rehighlightAllTabs();

    /** @brief Reloads any open tabs matching @p filePaths from disk while preserving cursor position and breakpoints. */
    void syncFilesFromDisk(const QStringList& filePaths);

    /**
     * @brief Restores pending crash-recovery journal snapshots into modified editor tabs without writing to disk.
     * @param workspaceRootFilter Optional workspace root filter (empty restores all valid pending snapshots).
     * @param journalOverrideDir Optional custom journal directory (empty uses default AppLocalDataLocation/recovery).
     * @param restoredLabelsOut Optional output list populated with human-readable restored tab labels.
     * @return Number of snapshots restored into open tabs.
     */
    int restoreRecoverySnapshots(const QString& workspaceRootFilter = QString(),
                                 const QString& journalOverrideDir = QString(),
                                 QStringList* restoredLabelsOut = nullptr);

    /** @brief Stops all pending debounced crash-recovery auto-snapshot timers immediately. */
    void stopAllRecoveryTimers();

    /** @brief Toggles shutdown mode (suppressing recovery snapshot writes while shutting down; re-arms on cancel). */
    void setShuttingDown(bool shuttingDown);

    /** @brief Removes recovery journal snapshots for all currently open editor views. */
    void clearAllOpenRecoverySnapshots();

    /** @brief Returns the interactive path/symbol breadcrumb bar mounted above the editor panes. */
    EditorBreadcrumbBar* breadcrumbBar() const noexcept { return m_breadcrumbBar; }

    /** @brief Synchronizes the breadcrumb bar with the currently focused editor tab and cursor scope. */
    void refreshBreadcrumbBar();

    /** @brief Propagates the currently focused MPI rank index to all open editor panes. */
    void setActiveFocusRank(int rankId);

    /** @brief Returns all open SourceCodeView instances across both `m_primaryTabWidget` and `m_secondaryTabWidget`. */
    QList<SourceCodeView*> openViews() const;

    /** @brief Closes every tab (editor or preview) matching @p filePath across both primary and secondary panes. */
    bool closeTabsForFile(const QString& filePath);

    /** @brief Returns true if a non-null preview widget is currently tracked for @p filePath. */
    bool hasOpenPreviewTab(const QString& filePath) const;

    using EditorPluginMenuHook = std::function<void(QMenu*, const QString&, int, int, const QString&, const QString&)>;
    using BreakpointPluginMenuHook = std::function<void(QMenu*, const QString&, int, int)>;

    /** @brief Sets an optional callback invoked when persisted breakpoints are restored into an opened view. */
    void setBreakpointRestoreHook(std::function<void(bool)> hook) { m_breakpointRestoreHook = std::move(hook); }
    /** @brief Registers a callback reporting whether a paused debug session owns variable hover. */
    void setDebugHoverActiveQuery(std::function<bool()> query);
    /** @brief Marks whether persisted breakpoints are currently being restored (suppresses write-back). */
    void setRestoringBreakpoints(bool restoring) noexcept { m_restoringBreakpoints = restoring; }
    /** @brief Returns true while persisted breakpoints are being restored into a view. */
    [[nodiscard]] bool isRestoringBreakpoints() const noexcept { return m_restoringBreakpoints; }

    /** @brief Installs plugin context-menu hooks across all open and newly created SourceCodeView tabs. */
    void setPluginMenuHooks(EditorPluginMenuHook editorHook, BreakpointPluginMenuHook breakpointHook);

    /** @brief Binds the v2.0 `PluginHostBridge` to open virtual buffers (`gridlock://...`), sync extmarks, and fire buffer autocmds. */
    void setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge);
    gridlock::core::plugins::PluginHostBridge* pluginHostBridge() const noexcept { return m_pluginBridge.data(); }

    /** @brief Finds the primary or secondary `SourceCodeView` bound to `BufferExtensionStore` @p bufferId. */
    SourceCodeView* viewForBufferId(uint64_t bufferId) const;

#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
    /** @brief Opens or activates an editable syntax-highlighted Lua/C99 Playground buffer tab. */
    SourceCodeView* openPlaygroundBuffer(const QString& uri, const QString& title, const QString& initialContent);
    bool savePlaygroundBuffer(SourceCodeView* view,
                              bool forcePrompt = false,
                              const QString& explicitPath = QString());
#endif

    /// @name QTabWidget-compatible forwarding API for callers managing primary tabs
    /// @{
    int count() const { return m_primaryTabWidget ? m_primaryTabWidget->count() : 0; }
    QWidget* widget(int index) { return m_primaryTabWidget ? m_primaryTabWidget->widget(index) : nullptr; }
    const QWidget* widget(int index) const { return m_primaryTabWidget ? m_primaryTabWidget->widget(index) : nullptr; }
    int indexOf(const QWidget* w) const { return m_primaryTabWidget ? m_primaryTabWidget->indexOf(const_cast<QWidget*>(w)) : -1; }
    int currentIndex() const { return m_primaryTabWidget ? m_primaryTabWidget->currentIndex() : -1; }
    void setCurrentIndex(int index);
    QWidget* currentWidget() { return m_primaryTabWidget ? m_primaryTabWidget->currentWidget() : nullptr; }
    const QWidget* currentWidget() const { return m_primaryTabWidget ? m_primaryTabWidget->currentWidget() : nullptr; }
    void setCurrentWidget(QWidget* w);
    QString tabText(int index) const { return m_primaryTabWidget ? m_primaryTabWidget->tabText(index) : QString(); }
    void setTabText(int index, const QString& text);
    QTabBar* tabBar() { return m_primaryTabWidget ? m_primaryTabWidget->tabBar() : nullptr; }
    const QTabBar* tabBar() const { return m_primaryTabWidget ? m_primaryTabWidget->tabBar() : nullptr; }
    void setDocumentMode(bool enabled);

signals:
    /// Emitted when the active tab or focused split pane changes.
    void currentChanged(int index);

    /// Emitted when a primary tab close button is clicked (or triggered programmatically).
    void tabCloseRequested(int index);

    /// Emitted when a breakpoint toggle request is dispatched via location string.
    void toggleBreakpointRequested(const QString& location);

    /// Emitted when a breakpoint is toggled directly on a source file line.
    void breakpointToggled(const QString& file, int line, bool isSet, const QString& condition);

    /// Emitted with explicit rank filter metadata whenever a tab breakpoint changes.
    void rankBreakpointChanged(const QString& file, int line, bool isSet, int rankFilter, const QString& condition);

    /// Emitted when a gutter popup or menu requests opening Execution Control Center for `(file, line)`.
    void openExecutionControlRequested(const QString& file, int line);

    /// Emitted when a gutter menu requests opening Timing Metrics or Hit History for `eventPointId`.
    void openTimepointHitLogRequested(uint64_t eventPointId);

    /// Emitted when a gutter Ctrl+Click updates timepoint pairing state (status bar hint).
    void timepointStatusMessage(const QString& message);

    /// Emitted when a gutter Ctrl+Click completes a paired `T0 -> T1` timepoint in EventPointRegistry.
    void timepointPairCreated(uint64_t eventPointId, const QString& startFile, int startLine,
                              const QString& endFile, int endLine);

    /// Emitted when clicking an existing emerald timepoint bubble clears a paired timepoint.
    void timepointRemoved(uint64_t eventPointId, const QString& file, int startLine, int endLine);

    /// Emitted when the user hovers over an identifier token in either editor pane.
    void hoverVariableRequested(const QString& varName, const QPoint& globalPos);

    /// Emitted to dismiss any active variable hover inspection popover.
    void hideHoverTooltip();

    /// Emitted when the user requests to pin an identifier to watch expressions.
    void pinVariableRequested(const QString& varName);

    /// Emitted when cross-file Go-to-Definition opens or switches to a target file and line.
    void definitionJumpRequested(const QString& filePath, int oneBasedLine, int zeroBasedColumn);

    /// Emitted when the user invokes LSP Find References at cursor or right-click position.
    void findReferencesRequested(const QString& filePath, const QString& sourceText, int zeroBasedLine,
                                 int utf16Col, const QString& symbolName);

    /// Emitted when the user invokes LSP Call Hierarchy at cursor.
    void callHierarchyRequested(const QString& filePath, const QString& sourceText, int zeroBasedLine,
                                int zeroBasedColumn);

    /// Emitted when the user invokes LSP Type Hierarchy at cursor.
    void typeHierarchyRequested(const QString& filePath, const QString& sourceText, int zeroBasedLine,
                                int zeroBasedColumn);

    /// Emitted whenever a new SourceCodeView tab or split view is instantiated and wired.
    void sourceViewCreated(SourceCodeView* view);

    /// Emitted when the last open view for `filePath` is closed.
    void fileClosed(const QString& filePath);

    /// Emitted when the user requests opening Disassembly Split alongside the editor in a specific orientation.
    void disassemblySplitRequested(Qt::Orientation orientation);

    /// Emitted whenever editor split activity or orientation changes.
    void splitStateChanged(bool active, Qt::Orientation orientation);

    /// Emitted when SafeFileLoader blocks a special/binary/oversized file or detects invalid UTF-8.
    void fileLoadWarning(const QString& filePath, const QString& message);

    /// Emitted whenever cross-file cursor jump history changes (record, back, or forward).
    void jumpHistoryChanged();

#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
    /// Emitted when the user triggers "Reload Playground Plugin" from a playground tab context menu.
    void playgroundReloadRequested(SourceCodeView* view);
    /// Emitted when the user triggers "Unload Playground Plugin" from a playground tab context menu.
    void playgroundUnloadRequested(SourceCodeView* view);
    /// Emitted when the user triggers "Save Playground As..." from a playground tab context menu.
    void playgroundSaveAsRequested(SourceCodeView* view);
#endif

protected:
    /** @brief Tracks focus transitions between primary and secondary split editors. */
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    /** @brief Handles primary tab close requests with dirty-buffer Save/Discard/Cancel prompts. */
    void onTabCloseRequested(int index);

    /** @brief Handles secondary split tab close requests and auto-hides the split pane when empty. */
    void onSecondaryTabCloseRequested(int index);

private:
    static QString resolveCanonicalOrAbsolutePath(const QString& filePath);
    static bool isVirtualOrPlaygroundTab(const QWidget* w);
    static QString tabBaseTitleForWidget(const QWidget* w);
    int findTabIndexForPath(const QTabWidget* tabWidget, const QString& canonicalPath) const;
    void syncPrimaryOpenFilesMap();
    void updateTabTitleForView(SourceCodeView* view);
    void setupBreadcrumbBar(QVBoxLayout* rootLayout);
    void setFocusedPaneInternal(SplitPane pane, bool emitSignal = true);
    void updateSplitFocusStyles();
    void ensureSplitVisible(Qt::Orientation orientation);
    void collapseSecondaryPaneIfEmpty();
    void scheduleRecoverySnapshot(SourceCodeView* view);
    void clearRecoverySnapshotForView(const SourceCodeView* view);
    void applyPersistedBreakpoints(SourceCodeView* view, const QString& absolutePath) const;

    /** @brief Connects breakpoint, hover, modification title, navigation signals, and focus tracking on @p view. */
    void wireEditorView(SourceCodeView* view);

    /** @brief Removes @p index from @p tabWidget and schedules deletion (closing LSP doc if last view). */
    void closePaneTabUnchecked(QTabWidget* tabWidget, int index);

    /** @brief Removes the primary tab at @p index from tracking and schedules deletion without prompting. */
    void closeTabUnchecked(int index);

    /** @brief Prompts Save/Discard/Cancel via custom test handler or modal QMessageBox::warning. */
    QMessageBox::StandardButton promptUnsavedDecision(const QString& filePath) const;

    void materializeVirtualBufferTab(uint64_t bufferId,
                                     const QString& uri,
                                     const QString& title,
                                     bool readOnly,
                                     bool focusTab);
    void onSourceViewCreatedForPlugins(SourceCodeView* view);
    void closeViewTab(SourceCodeView* view, bool forceDiscard);

    QHash<QString, SourceCodeView*> m_openFiles;
    QHash<QString, QPointer<QWidget>> m_openPreviewTabs;
    QHash<const SourceCodeView*, QPointer<QTimer>> m_recoveryTimers;
    UnsavedPromptHandler m_unsavedPromptHandler;
    EditorPluginMenuHook m_editorPluginMenuHook;
    BreakpointPluginMenuHook m_breakpointPluginMenuHook;
    std::function<void(bool)> m_breakpointRestoreHook;
    std::function<bool()> m_debugHoverActiveQuery;
    mutable bool m_restoringBreakpoints = false;
    QPointer<gridlock::core::plugins::PluginHostBridge> m_pluginBridge;
    QVector<QMetaObject::Connection> m_pluginBridgeConns;
    QSplitter* m_splitter = nullptr;
    EditorBreadcrumbBar* m_breadcrumbBar = nullptr;
    QPointer<SourceCodeView> m_lastBreadcrumbView;
    QString m_lastBreadcrumbWsRoot;
    QString m_lastBreadcrumbFile;
    int m_lastBreadcrumbLine = -1;
    uint64_t m_lastBreadcrumbRevision = 0;
    bool m_lastBreadcrumbLarge = false;
    bool m_lastBreadcrumbValid = false;
    QTabWidget* m_primaryTabWidget = nullptr;
    QTabWidget* m_secondaryTabWidget = nullptr;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    bool m_splitActive = false;
    SplitPane m_focusedPane = SplitPane::Primary;
    Qt::Orientation m_splitOrientation = Qt::Horizontal;
    int m_activeFocusRank = 0;
    core::editor::CursorJumpHistory m_jumpHistory;
    bool m_isNavigatingJumpHistory = false;
    bool m_restoringRecovery = false;
    bool m_shuttingDown = false;
};

}  // namespace gridlock::ui
