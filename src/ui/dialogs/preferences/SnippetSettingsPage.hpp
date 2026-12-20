/**
 * @file SnippetSettingsPage.hpp
 * @brief Two-tab Preferences -> Snippets page for managing global/workspace/pack `snippets.toml`
 *        entries, resolving duplicate triggers, changing snippet triggers, and importing multi-forge packs.
 */

#pragma once

#include "../../../core/editor/SnippetPackImporter.hpp"
#include "../../../core/editor/SnippetRegistry.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QVector>
#include <QWidget>

namespace gridlock::ui {

class MainWindow;
class SnippetSyntaxHighlighter;

class SnippetSettingsPage : public QWidget {
  Q_OBJECT

 public:
  explicit SnippetSettingsPage(QWidget* parent = nullptr);
  ~SnippetSettingsPage() override = default;

  [[nodiscard]] QTabWidget* tabWidget() const noexcept { return m_tabs; }

  /// @brief Persists any staged edits (including trigger renames) in the active snippet editor.
  void applySettings();
  void revertChanges();

  /// @brief Reloads both the Installed Snippets list and Installed Packs table from disk.
  void refreshAll();

 protected:
  void showEvent(QShowEvent* event) override;

 private:
  void buildInstalledTab(QWidget* tab);
  void buildImportTab(QWidget* tab);
  void syncThemeChrome();

  // Tab 1: Installed Snippets, Duplicate Resolution & Trigger Editing
  void reloadSnippetList();
  void populateEditorFromRow(int row);
  void updateExpandedPreview();
  void updateLiveTriggerConflictNotice();
  bool saveSelectedSnippetChanges();
  void onMakeUniqueTriggerClicked();
  void onNewSnippetClicked();
  void onDuplicateSnippetClicked();
  void onDeleteSnippetClicked();
  void onOpenSnippetsTomlClicked();

  // Tab 2: Import Snippet Packs
  void onFetchPreviewClicked();
  void onPreviewReady(const core::editor::SnippetImportPreviewResult& result);
  void populateDiscoveredPacksTable();
  void selectDiscoveredPack(int packIdx);
  void commitActivePackMetadataEdits();
  void updateDiscoveredSelectionSummary();
  void updateImportSnippetBodyPreview(int packIdx, int snipIdx);
  void onInstallFetchedPacksClicked();
  void onMergeFetchedPacksClicked();
  void reloadInstalledPacksTable();
  void onUpdateInstalledPack(const core::editor::SnippetPackDocument& packDoc);
  void onRemoveInstalledPack(const QString& filePath);

  [[nodiscard]] MainWindow* resolveMainWindow() const;
  [[nodiscard]] QString activeWorkspaceRoot() const;

  QTabWidget* m_tabs = nullptr;

  // Tab 1 controls
  QComboBox* m_scopeFilterCombo = nullptr;
  QComboBox* m_langFilterCombo = nullptr;
  QLineEdit* m_searchEdit = nullptr;
  QTableWidget* m_snippetTable = nullptr;

  QLineEdit* m_editName = nullptr;
  QLineEdit* m_editPrefix = nullptr;
  QPushButton* m_makeUniqueTriggerBtn = nullptr;
  QLabel* m_duplicateWarningLabel = nullptr;
  QComboBox* m_editLangCombo = nullptr;
  QLineEdit* m_editVersion = nullptr;
  QLineEdit* m_editDescription = nullptr;
  QCheckBox* m_editEnabledCheck = nullptr;
  QComboBox* m_editTargetScopeCombo = nullptr;
  QPlainTextEdit* m_editBody = nullptr;
  QPlainTextEdit* m_expandedPreview = nullptr;
  SnippetSyntaxHighlighter* m_editBodyHighlighter = nullptr;
  SnippetSyntaxHighlighter* m_expandedPreviewHighlighter = nullptr;
  QLabel* m_installedStatusLabel = nullptr;

  QPushButton* m_newBtn = nullptr;
  QPushButton* m_dupBtn = nullptr;
  QPushButton* m_delBtn = nullptr;
  QPushButton* m_saveSnippetBtn = nullptr;
  QPushButton* m_openTomlBtn = nullptr;

  QVector<core::editor::SnippetTemplate> m_allSnippets;
  QVector<int> m_filteredIndices;
  int m_selectedModelIndex = -1;
  bool m_updatingForm = false;
  bool m_editorDirty = false;
  QHash<QString, bool> m_pendingEnabledToggles;

  // Tab 2 controls
  core::editor::SnippetPackImporter* m_importer = nullptr;
  QLineEdit* m_importUrlEdit = nullptr;
  QLineEdit* m_importRefEdit = nullptr;
  QComboBox* m_importScopeCombo = nullptr;
  QPushButton* m_fetchPreviewBtn = nullptr;
  QLabel* m_importStatusLabel = nullptr;
  QLabel* m_previewSummaryLabel = nullptr;
  QLabel* m_selectionCounterLabel = nullptr;
  QPushButton* m_selectAllPacksBtn = nullptr;
  QPushButton* m_selectNonePacksBtn = nullptr;
  QTableWidget* m_discoveredPacksTable = nullptr;
  QLineEdit* m_packMetaTitleEdit = nullptr;
  QLineEdit* m_packMetaSlugEdit = nullptr;
  QLineEdit* m_packMetaAuthorEdit = nullptr;
  QLineEdit* m_packMetaVersionEdit = nullptr;
  QLineEdit* m_packMetaDescEdit = nullptr;
  QTableWidget* m_previewTable = nullptr;
  QPlainTextEdit* m_importSnippetPreview = nullptr;
  SnippetSyntaxHighlighter* m_importPreviewHighlighter = nullptr;
  QPushButton* m_installPackBtn = nullptr;
  QPushButton* m_mergePackBtn = nullptr;
  QTableWidget* m_installedPacksTable = nullptr;

  core::editor::SnippetImportPreviewResult m_lastPreview;
  int m_selectedDiscoveredPackIdx = -1;
  bool m_updatingPackEditor = false;
  QString m_pendingUpdatePackPath;
  QString m_pendingUpdateRelativePath;
  QString m_pendingUpdateSlug;
};

}  // namespace gridlock::ui
