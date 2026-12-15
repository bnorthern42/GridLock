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
#include "KeybindingsSettingsPage.hpp"
#include "PluginSettingsPage.hpp"
#include "SnippetSettingsPage.hpp"
#include "TerminalDocsetsPages.hpp"
#include "ToolbarSettingsPage.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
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
    explicit PreferencesDialog(QWidget* parent = nullptr);

    /// Returns the editable Keybindings settings page.
    KeybindingsSettingsPage* keybindingsPage() noexcept { return m_keybindingsPage; }
    const KeybindingsSettingsPage* keybindingsPage() const noexcept { return m_keybindingsPage; }
    /// Returns the native C99 Plugins settings page.
    PluginSettingsPage* pluginPage() noexcept { return m_pluginPage; }
    const PluginSettingsPage* pluginPage() const noexcept { return m_pluginPage; }
    /// Returns the TOML Snippets & Pack Importer settings page.
    SnippetSettingsPage* snippetPage() noexcept { return m_snippetPage; }
    const SnippetSettingsPage* snippetPage() const noexcept { return m_snippetPage; }
    /// Returns the Docks & Panels layout page.
    DocksPanelsSettingsPage* docksPanelsPage() noexcept { return m_docksPanelsPage; }
    const DocksPanelsSettingsPage* docksPanelsPage() const noexcept { return m_docksPanelsPage; }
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
    void setupButtonBox();
    void applyDialogThemeChrome();
    void refreshSidebarIcons();
    void syncCategoryTreeChrome();

    QListWidget* m_sidebar = nullptr;
    QTreeWidget* m_categoryTree = nullptr;
    QStackedWidget* m_stack = nullptr;
    QDialogButtonBox* m_buttonBox = nullptr;

    AppearanceSettingsPage* m_appearancePage = nullptr;
    EditingSettingsPage* m_editingPage = nullptr;
    BehaviorSettingsPage* m_behaviorPage = nullptr;
    KeybindingsSettingsPage* m_keybindingsPage = nullptr;
    DebuggerSettingsPage* m_debuggerPage = nullptr;
    HpcSettingsPage* m_hpcPage = nullptr;
    HpcIntegrationSettingsPage* m_hpcIntegrationPage = nullptr;
    DocsetSettingsPage* m_docsetPage = nullptr;
    TerminalSettingsPage* m_terminalPage = nullptr;
    PluginSettingsPage* m_pluginPage = nullptr;
    ToolbarSettingsPage* m_toolbarPage = nullptr;
    DocksPanelsSettingsPage* m_docksPanelsPage = nullptr;
    SnippetSettingsPage* m_snippetPage = nullptr;
    QComboBox* m_searchPopupSizeCombo = nullptr;
    QCheckBox* m_menuBarWindowControlsCheck = nullptr;
};

}  // namespace gridlock::ui
