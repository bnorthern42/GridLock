#pragma once

/**
 * @file ProjectExplorerWidget.hpp
 * @brief Multi-mode project explorer, symbol table, and binary strings inspector.
 *
 * Implements ProjectExplorerWidget, housing a tri-mode docked explorer (FILES | SYMBOLS | STRINGS)
 * with file browsing, symbol searching, string extraction, and synchronized address seeking.
 */

#include <QDockWidget>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QIdentityProxyModel>
#include <QLabel>
#include <QLineEdit>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QPushButton>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeView>
#include <QVector>
#include <cstdint>
#include <functional>
#include <vector>
#include <utility>

class QMenu;

namespace gridlock::ui {

class FileIconProvider;

/**
 * @struct SymbolEntry
 * @brief Representation of an ELF/Mach-O/PE exported or debug symbol.
 */
struct SymbolEntry {
    QString name;
    uint64_t address = 0;
    uint32_t size = 0;
};

/**
 * @struct StringEntry
 * @brief Representation of an extracted ASCII or UTF-8 binary string.
 */
struct StringEntry {
    uint64_t address = 0;
    QString section;
    QString value;
};

/**
 * @class ProjectExplorerWidget
 * @brief Multi-mode dockable sidebar providing Files, Symbols, and Strings views.
 */
class ProjectExplorerWidget : public QDockWidget {
    Q_OBJECT

public:
    /**
     * @brief Constructs a new ProjectExplorerWidget.
     * @param parent Optional parent widget.
     */
    explicit ProjectExplorerWidget(QWidget* parent = nullptr);

    /**
     * @brief Destructor.
     */
    ~ProjectExplorerWidget() override;
    
    /**
     * @brief Sets root directory path displayed in the file tree and switches to FILES mode.
     * @param path Workspace directory or `.toml` session file path.
     */
    void setRootPath(const QString& path);

    /**
     * @brief Returns the normalized root directory path currently bound to the FILES tree.
     * @return Canonical or absolute workspace directory path.
     */
    QString rootPath() const { return m_rootPath; }

    /**
     * @brief Returns true once QFileSystemModel has been bound to the active workspace root path.
     */
    [[nodiscard]] bool isRootPathIndexed() const noexcept { return m_rootPathIndexed; }

    /**
     * @brief Reloads fonts and palette settings from active ThemeManager theme.
     */
    Q_INVOKABLE void reloadStyle();

    /**
     * @brief Toggles between Files view and Symbols table view.
     * @param enabled True for Symbols mode, false for Files mode.
     */
    void setSymbolsMode(bool enabled);

    /**
     * @brief Checks if the widget is currently displaying the Symbols view.
     * @return True if in Symbols mode.
     */
    bool isSymbolsMode() const;

    /**
     * @brief Returns total number of parsed symbols currently loaded.
     * @return Count of loaded symbols.
     */
    int symbolCount() const;

    /**
     * @brief Programmatically selects and activates a symbol by name.
     * @param symbolName Exact or partial symbol name.
     * @return True if symbol found and activated.
     */
    bool activateSymbol(const QString& symbolName);

    /**
     * @brief Populates the symbols view with externally parsed symbols.
     * @param symbols Vector of symbol entries.
     */
    void setSymbols(const std::vector<SymbolEntry>& symbols);

    /**
     * @brief Populates the strings view with externally parsed strings.
     * @param strings Vector of string entries.
     */
    void setStrings(const std::vector<StringEntry>& strings);
    /// Seeds preview-fixture symbols explicitly when preview mode is requested.
    void seedDefaultSymbols();
    /// Seeds preview-fixture strings explicitly when preview mode is requested.
    void seedDefaultStrings();

    /**
     * @brief Toggles the binary strings inspector mode.
     * @param enabled True for Strings mode.
     */
    void setStringsMode(bool enabled);

    /**
     * @brief Checks if the widget is currently displaying the Strings view.
     * @return True if in Strings mode.
     */
    bool isStringsMode() const;

    /**
     * @brief Returns total number of extracted strings loaded.
     * @return String count.
     */
    int stringCount() const;

    /**
     * @brief Programmatically selects and activates a string by query or address.
     * @param query String substring or hex address.
     * @return True if match found and activated.
     */
    bool activateString(const QString& query);

    /**
     * @brief Creates a new source or header file in parentDir with a standard boilerplate stub.
     * @param parentDir Target directory path on disk.
     * @param fileName File name including extension (e.g., "solver_kernel.cpp").
     * @return True if the file was created on disk and fileCreated(path) was emitted.
     */
    bool createNewFile(const QString& parentDir, const QString& fileName);

    /** @brief Creates a new subdirectory inside parentDir and refreshes the file tree.
     * @param parentDir Parent directory path on disk.
     * @param folderName Subdirectory name to create.
     * @return True if the directory was created on disk.
     */
    bool createNewFolder(const QString& parentDir, const QString& folderName);

    /** @brief Kind of filesystem entry created via the inline tree editor. */
    enum class InlineCreateKind { SourceFile, HeaderFile, Folder };

    /** @brief Opens an inline editable row inside the FILES tree to create a new file or folder. */
    void beginInlineCreate(const QString& parentDir,
                           InlineCreateKind kind,
                           const QString& defaultExtension = QString());

    /** @brief Cancels and removes any active inline creation editor without touching disk. */
    void cancelInlineCreate();

    /** @brief Returns true when an inline file/folder creation editor is currently open. */
    [[nodiscard]] bool isInlineCreateActive() const noexcept { return !m_inlineCreateRow.isNull(); }

    /** @brief Returns the active inline creation QLineEdit, or nullptr if none is open. */
    [[nodiscard]] QLineEdit* inlineCreateLineEdit() const noexcept { return m_inlineCreateEdit.data(); }

    /**
     * @brief Renames an existing file or folder on disk and emits fileRenamed(oldPath, newPath).
     * @param oldPath Absolute path of the existing file or folder.
     * @param newName New base file/folder name within the same parent directory.
     * @return True if the rename succeeded on disk.
     */
    bool renameEntry(const QString& oldPath, const QString& newName);

    /**
     * @brief Deletes an existing file or folder from disk and emits fileDeleted(path).
     * @param targetPath Absolute path of the file or folder to remove.
     * @return True if the entry was removed from disk.
     */
    bool deleteEntry(const QString& targetPath);

    /**
     * @brief Registers a relative source file path in a Meson (meson.build) or CMake (CMakeLists.txt) build file.
     * @param buildFilePath Absolute path to meson.build or CMakeLists.txt.
     * @param relativeSourcePath Relative path of the C/C++ source file to add.
     * @return True if the source file was registered in the build specification.
     */
    bool registerSourceInBuildFile(const QString& buildFilePath, const QString& relativeSourcePath);

    /** @brief Returns true when @p filePathOrName is a compilable source file eligible for CMake/Meson registration. */
    [[nodiscard]] static bool isCompilableBuildSourceFile(const QString& filePathOrName);

    /** @brief Discovers supported build files (CMakeLists.txt, meson.build) from @p sourceFilePath up to rootPath(). */
    [[nodiscard]] QStringList discoverCandidateBuildFiles(const QString& sourceFilePath) const;

    /** @brief Sets an optional callback prompting whether to register a newly created source file (used for testing). */
    void setBuildFileRegistrationPrompter(
        std::function<bool(const QString& relSourcePath, const QString& buildFilePath)> prompter);

    /** @brief Sets an optional callback choosing among multiple candidate build files (used for testing). */
    void setBuildFileSelector(
        std::function<QString(const QStringList& candidateBuildFiles, const QString& sourceFilePath)> selector);

    /** @brief Sets an optional callback returning true when @p buildFilePath has unsaved edits in an open editor tab. */
    void setBuildFileModifiedChecker(std::function<bool(const QString& buildFilePath)> checker);

    /** @brief Returns the underlying FILES QTreeView widget. */
    QTreeView* fileTreeView() noexcept { return m_treeView; }
    const QTreeView* fileTreeView() const noexcept { return m_treeView; }

    /** @brief Resolves the tree model index for @p filePath in the active FILES model. */
    QModelIndex modelIndexForFilePath(const QString& filePath) const;

    /** @brief Populates @p menu with file open/split and CRUD context actions for @p idx. */
    void populateTreeContextMenu(QMenu* menu, const QModelIndex& idx);

    /** @brief Toggles visibility of hidden dotfiles and dot-directories in the FILES tree. */
    void setShowHiddenFiles(bool show);

    /** @brief Returns true when hidden dotfiles and dot-directories are visible in the FILES tree. */
    bool showHiddenFiles() const noexcept { return m_showHiddenFiles; }

    /**
     * @brief Shows or hides the binary-inspection tabs (`SYMBOLS` and `STRINGS`) in the mode bar.
     *
     * When hidden (e.g. in `SOURCE` perspective), falls back to `FILES` if `SYMBOLS` or `STRINGS`
     * was active, keeping `FILES` (and optional `PLAYGROUND`) accessible.
     */
    void setBinaryTabsVisible(bool visible);

    /** @brief Returns true when `SYMBOLS` and `STRINGS` tabs are visible in the left pane mode bar. */
    bool areBinaryTabsVisible() const noexcept { return m_binaryTabsVisible; }

    /** @brief Returns true when @p filePathOrName is a built-in or plugin-registered source file. */
    [[nodiscard]] static bool isRecognizedSourceFile(const QString& filePathOrName);

    /** @brief Appends `.cali` specific actions to @p menu when @p filePath ends with `.cali`. */
    bool appendCaliContextMenuActions(QMenu* menu, const QString& filePath);

#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
    /** @brief Mounts the opt-in Plugin Playground widget as the 4th left-sidebar tab (`PLAYGROUND`). */
    void attachPlaygroundTab(QWidget* playgroundWidget);
    /** @brief Switches the left sidebar to the opt-in `PLAYGROUND` tab. */
    void setPlaygroundMode(bool enabled);
#endif

signals:
    /**
     * @brief Emitted when a file is double-clicked in the tree view.
     * @param filePath Absolute path of the selected file.
     */
    void fileDoubleClicked(const QString& filePath);

    /**
     * @brief Emitted when "Open in New Tab" is triggered from the file tree context menu.
     * @param filePath Absolute path of the selected file.
     */
    void openFileRequested(const QString& filePath);

    /**
     * @brief Emitted when "Split Right" or "Split Down" is triggered from the file tree context menu.
     * @param filePath Absolute path of the selected file.
     * @param orientation Target split orientation (`Qt::Horizontal` or `Qt::Vertical`).
     */
    void splitFileRequested(const QString& filePath, Qt::Orientation orientation);

    /**
     * @brief Emitted when a symbol or string entry is selected to seek that memory address.
     * @param address 64-bit target address.
     * @param symbolName Associated symbol name or string description.
     */
    void symbolAddressSelected(uint64_t address, const QString& symbolName);

    /**
     * @brief Emitted when a new source or header file is created via the explorer.
     * @param path Absolute path to the newly created file.
     */
    void fileCreated(const QString& path);

    /**
     * @brief Emitted when a file or folder is renamed via the explorer.
     * @param oldPath Previous absolute path.
     * @param newPath Updated absolute path.
     */
    void fileRenamed(const QString& oldPath, const QString& newPath);

    /**
     * @brief Emitted when a file or folder is deleted via the explorer.
     * @param path Absolute path of the deleted entry.
     */
    void fileDeleted(const QString& path);

    /**
     * @brief Emitted whenever the workspace root directory changes via setRootPath() or Open Folder.
     * @param rootDir Canonical or absolute path to the selected workspace root directory.
     */
    void workspaceRootChanged(const QString& rootDir);
    void openFolderRequested(const QString& rootDir);

    /** @brief Emitted when "Open in Caliper Report (cali-query)" is chosen on a `.cali` file. */
    void openCaliperReportRequested(const QString& filePath);

    /** @brief Emitted when "Run cali-query in Terminal" is chosen on a `.cali` file. */
    void runCaliQueryInTerminalRequested(const QString& filePath);

    /** @brief Emitted when "Make & Autotools Project..." is chosen on a Makefile/Autotools file. */
    void makeAutotoolsProjectRequested(const QString& filePath);

    /** @brief Emitted when "Rust, Odin & Zig Project..." is chosen on a Cargo/Odin/Zig manifest or source. */
    void rustOdinZigProjectRequested(const QString& filePath);

    /** @brief Emitted after registerSourceInBuildFile() writes a new source entry to disk. */
    void buildFileSourceRegistered(const QString& buildFilePath, const QString& relativeSourcePath);

    /** @brief Emitted with user-facing status or error feedback for build-file source registration. */
    void buildFileRegistrationFeedback(bool success, const QString& message);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onOpenFolder();
    void onDoubleClicked(const QModelIndex& index);
    void onItemActivated(const QModelIndex& index);
    void onTreeCustomContextMenu(const QPoint& pos);
    void filterSymbols(const QString& filterText);
    void filterStrings(const QString& filterText);

private:
    static void configureSortableTable(QTableWidget* table, const QString& objName,
                                       const QStringList& headers, const QList<int>& widths);
    static int fuzzyMatchScore(const QString& query, const QString& candidate);
    static bool isIgnoredDirectoryName(const QString& dirName);
    static QVector<std::pair<QString, QString>> collectProjectFiles(const QString& rootPath);
    QFileInfo fileInfoForIndex(const QModelIndex& index) const;
    void rebuildProjectFileIndex();
    void applyExplorerFilter(const QString& filterText);
    void populateSymbolsTable(const QString& filterText = QString());
    void populateStringsTable(const QString& filterText = QString());
    void refreshTreeViewPath(const QString& focusPath = QString());
    void commitInlineCreate();
    void repositionInlineCreateRow();
    void applyInlineCreateStyle();
    void syncFileSystemModelThemeCache();
    bool triggerRegisterSourceInBuildFile(const QString& absSourceFilePath);
    void maybePromptRegisterNewSourceFile(const QString& absSourceFilePath);
    QString chooseBuildFileInteractively(const QStringList& candidates, const QString& sourceFilePath);

    QString m_rootPath;
    bool m_rootPathIndexed = false;
    QTreeView* m_treeView = nullptr;
    QFileSystemModel* m_fileSystemModel = nullptr;
    QStandardItemModel* m_filteredFileModel = nullptr;
    FileIconProvider* m_iconProvider = nullptr;
    QString m_lastStyleKey;
    QPointer<QWidget> m_inlineCreateRow;
    QPointer<QLabel> m_inlineCreateIcon;
    QPointer<QLineEdit> m_inlineCreateEdit;
    QString m_inlineCreateParentDir;
    InlineCreateKind m_inlineCreateKind = InlineCreateKind::SourceFile;
    QString m_inlineCreateDefaultExt;
    QPersistentModelIndex m_inlineCreatePrevIndex;
    bool m_inlineCreateFinishing = false;
    QVector<std::pair<QString, QString>> m_indexedFiles;
    bool m_fileIndexDirty = true;
    bool m_indexingInProgress = false;
    uint64_t m_indexGeneration = 0;
    bool m_showHiddenFiles = false;
    bool m_binaryTabsVisible = true;
    QPushButton* m_openFolderBtn = nullptr;
    QPushButton* m_collapseAllBtn = nullptr;
    QPushButton* m_filesModeBtn = nullptr;
    QPushButton* m_symbolsModeBtn = nullptr;
    QPushButton* m_stringsModeBtn = nullptr;
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
    QPushButton* m_playgroundModeBtn = nullptr;
    QWidget* m_playgroundPage = nullptr;
#endif
    QLineEdit* m_explorerFilterEdit = nullptr;
    QStackedWidget* m_stack = nullptr;
    QTableWidget* m_symbolsTable = nullptr;
    QTableWidget* m_stringsTable = nullptr;
    std::vector<SymbolEntry> m_symbols;
    std::vector<StringEntry> m_strings;
    std::function<bool(const QString&, const QString&)> m_buildFileRegistrationPrompter;
    std::function<QString(const QStringList&, const QString&)> m_buildFileSelector;
    std::function<bool(const QString&)> m_buildFileModifiedChecker;
};

}  // namespace gridlock::ui

