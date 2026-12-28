/**
 * @file PreferencesDialog.hpp
 * @brief Declaration of the central PreferencesDialog shell orchestrating modular settings pages.
 */

#pragma once

#include "AppearanceSettingsPage.hpp"
#include "DebuggerSettingsPage.hpp"
#include "DocksPanelsSettingsPage.hpp"
#include "EditingBehaviorPages.hpp"
#include "HpcSettingsPages.hpp"
#include "KeyBindingPreferencesPage.hpp"
#include "KeybindingsSettingsPage.hpp"
#include "PluginSettingsPage.hpp"
#include "PreferencesGitPage.hpp"
#include "PreferencesRefactorPage.hpp"
#include "SnippetSettingsPage.hpp"
#include "TerminalDocsetsPages.hpp"
#include "ToolbarSettingsPage.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QSplitter>
#include <QStackedWidget>
#include <QString>
#include <QTreeWidget>

namespace gridlock::ui {

/**
 * @class PreferencesDialog
 * @brief Modal dialog orchestrating preference categories via sidebar navigation.
 */
class PreferencesDialog : public QDialog {
    Q_OBJECT

public:
    explicit PreferencesDialog(QWidget* parent = nullptr, bool lazyPages = false, int initialPage = 0);

    /// Returns the Editing settings page.
    EditingSettingsPage* editingPage() { ensurePageCreated(1); return m_editingPage; }
    const EditingSettingsPage* editingPage() const noexcept { return m_editingPage; }
    /// Returns the editable Keybindings settings page.
    KeybindingsSettingsPage* keybindingsPage() { ensurePageCreated(3); return m_keybindingsPage; }
    const KeybindingsSettingsPage* keybindingsPage() const noexcept { return m_keybindingsPage; }
    /// Returns the hierarchical Which-Key settings page nested under Keybindings.
    KeyBindingPreferencesPage* whichKeyPage() { ensurePageCreated(15); return m_whichKeyPage; }
    const KeyBindingPreferencesPage* whichKeyPage() const noexcept { return m_whichKeyPage; }
    /// Returns the native C99 Plugins settings page.
    PluginSettingsPage* pluginPage() { ensurePageCreated(10); return m_pluginPage; }
    const PluginSettingsPage* pluginPage() const noexcept { return m_pluginPage; }
    /// Returns the TOML Snippets & Pack Importer settings page.
    SnippetSettingsPage* snippetPage() { ensurePageCreated(12); return m_snippetPage; }
    const SnippetSettingsPage* snippetPage() const noexcept { return m_snippetPage; }
    /// Returns the Docks & Panels layout page.
    DocksPanelsSettingsPage* docksPanelsPage() { ensurePageCreated(11); return m_docksPanelsPage; }
    const DocksPanelsSettingsPage* docksPanelsPage() const noexcept { return m_docksPanelsPage; }
    /// Overrides the callback used by DocksPanelsSettingsPage to capture QMainWindow::saveState() snapshots.
    void setWindowStateCaptureCallback(DocksPanelsSettingsPage::WindowStateCaptureCallback callback);
    /// Overrides the callback used by DocksPanelsSettingsPage to restore QMainWindow::restoreState() snapshots.
    void setWindowStateRestoreCallback(DocksPanelsSettingsPage::WindowStateRestoreCallback callback);
    /// Returns the Refactor & Code Generation settings page.
    PreferencesRefactorPage* refactorPage() { ensurePageCreated(13); return m_refactorPage; }
    const PreferencesRefactorPage* refactorPage() const noexcept { return m_refactorPage; }
    /// Returns the Git & Local Excludes settings page.
    PreferencesGitPage* gitPage() { ensurePageCreated(14); return m_gitPage; }
    const PreferencesGitPage* gitPage() const noexcept { return m_gitPage; }
    /// Selects the sidebar category and stacked page matching @p pageIndex.
    void selectCategoryPage(int pageIndex);
    /// Returns the hierarchical category navigation tree.
    QTreeWidget* categoryTree() noexcept { return m_categoryTree; }
    const QTreeWidget* categoryTree() const noexcept { return m_categoryTree; }

    /// Parses `#SBATCH` directives and module load lines into the SLURM settings page.
    bool parseSlurmBatchScript(const QString& scriptText);
    /// Loads a `.sbatch`/`.slurm` file from disk and populates the SLURM settings page.
    bool loadSlurmBatchScriptFile(const QString& filePath);
    /// Generates a formatted SLURM batch script from the current SLURM form fields.
    QString generateSlurmBatchScript() const;
    /// Returns the string value of a SLURM form field by key for testing and inspection.
    QString slurmFieldValue(const QString& key) const;
    /// Returns the ordered `#MainToolbar` token list currently staged in the Toolbar settings tab.
    QStringList pendingToolbarLayout() const;

signals:
    /// Emitted after preferences are committed to disk to trigger live UI updates.
    void preferencesChanged();
    /// Emitted when the user clicks "Open Config File..." to edit raw config.toml in the editor.
    void openConfigFileRequested();

public slots:
    /// Reverts any live theme preview before closing when Cancel/Escape is triggered.
    void reject() override;
    /// Commits all staged preference pages to ConfigManager and QSettings.
    void apply();
    void acceptAndApply();

protected:
    void showEvent(QShowEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void setupSidebar();
    void setupPages();
    void ensurePageCreated(int pageIdx);
    void normalizePageControls(QWidget* root);
    void setupButtonBox();
    void applyDialogThemeChrome();
    void refreshSidebarIcons();
    void syncCategoryTreeChrome();
    int computeSnugSidebarWidth(const QFont& sideFont) const;
    void applySidebarWidth(int snugW);
    void updateCategoryItemIcon(QTreeWidgetItem* item, bool selected);

    bool m_lazyPages = false;
    bool m_appliedInitialSidebarSize = false;
    int m_initialPage = 0;
    bool m_delayEditedFromKeybindings = false;
    bool m_delayEditedFromWhichKey = false;
    int m_syncedDelayMs = -1;

    QSplitter* m_splitter = nullptr;
    QListWidget* m_sidebar = nullptr;
    QTreeWidget* m_categoryTree = nullptr;
    QStackedWidget* m_stack = nullptr;
    QDialogButtonBox* m_buttonBox = nullptr;

    AppearanceSettingsPage* m_appearancePage = nullptr;
    EditingSettingsPage* m_editingPage = nullptr;
    BehaviorSettingsPage* m_behaviorPage = nullptr;
    KeybindingsSettingsPage* m_keybindingsPage = nullptr;
    KeyBindingPreferencesPage* m_whichKeyPage = nullptr;
    DebuggerSettingsPage* m_debuggerPage = nullptr;
    HpcSettingsPage* m_hpcPage = nullptr;
    HpcIntegrationSettingsPage* m_hpcIntegrationPage = nullptr;
    DocsetSettingsPage* m_docsetPage = nullptr;
    TerminalSettingsPage* m_terminalPage = nullptr;
    PluginSettingsPage* m_pluginPage = nullptr;
    ToolbarSettingsPage* m_toolbarPage = nullptr;
    DocksPanelsSettingsPage* m_docksPanelsPage = nullptr;
    SnippetSettingsPage* m_snippetPage = nullptr;
    PreferencesRefactorPage* m_refactorPage = nullptr;
    PreferencesGitPage* m_gitPage = nullptr;
    QComboBox* m_searchPopupSizeCombo = nullptr;
    QCheckBox* m_menuBarWindowControlsCheck = nullptr;
    DocksPanelsSettingsPage::WindowStateCaptureCallback m_windowStateCaptureCallback;
    DocksPanelsSettingsPage::WindowStateRestoreCallback m_windowStateRestoreCallback;
};

}  // namespace gridlock::ui
