/**
 * @file SnippetSettingsPage.cpp
 * @brief Tab 1 (`Installed Snippets`, duplicate-trigger detection, and trigger renaming)
 *        for `Preferences -> Snippets`.
 */

#include "SnippetSettingsPage.hpp"

#include "../../../core/editor/SnippetEngine.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../mainwindow/MainWindow.hpp"
#include "../../views/editor/SnippetSyntaxHighlighter.hpp"

#include <QtAwesome.h>

#include <QApplication>
#include <QDesktopServices>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMessageBox>
#include <QShowEvent>
#include <QSplitter>
#include <QUrl>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

QString originBadgeText(core::editor::SnippetOrigin origin, const QString& packSlug) {
  switch (origin) {
    case core::editor::SnippetOrigin::Workspace:
      return QStringLiteral("Workspace");
    case core::editor::SnippetOrigin::Global:
      return QStringLiteral("Global");
    case core::editor::SnippetOrigin::ImportedPack:
      return packSlug.isEmpty() ? QStringLiteral("Pack") : QStringLiteral("Pack: %1").arg(packSlug);
    case core::editor::SnippetOrigin::LegacyJson:
      return QStringLiteral("Legacy JSON");
    case core::editor::SnippetOrigin::BuiltIn:
      return QStringLiteral("Built-In");
  }
  return QStringLiteral("Global");
}

bool languagesOverlap(const QString& a, const QString& b) {
  const QString la = a.trimmed().toLower();
  const QString lb = b.trimmed().toLower();
  return la == lb || la == QLatin1String("all") || lb == QLatin1String("all");
}

}  // namespace

SnippetSettingsPage::SnippetSettingsPage(QWidget* parent)
    : QWidget(parent), m_importer(new core::editor::SnippetPackImporter(this)) {
  setObjectName(QStringLiteral("snippetSettingsPage"));
  (void)core::editor::SnippetRegistry::ensureGlobalSnippetsSeeded();

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(12, 10, 12, 10);
  root->setSpacing(8);

  m_tabs = new QTabWidget(this);
  m_tabs->setObjectName(QStringLiteral("snippetSettingsTabs"));

  auto* installedTab = new QWidget(m_tabs);
  installedTab->setObjectName(QStringLiteral("snippetInstalledTab"));
  buildInstalledTab(installedTab);

  auto* importTab = new QWidget(m_tabs);
  importTab->setObjectName(QStringLiteral("snippetImportTab"));
  buildImportTab(importTab);

  m_tabs->addTab(installedTab, tr("Installed Snippets"));
  m_tabs->addTab(importTab, tr("Import Snippet Packs"));

  root->addWidget(m_tabs, 1);

  syncThemeChrome();
  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeChanged, this,
          [this](const QString&) { syncThemeChrome(); });

  connect(&core::editor::SnippetRegistry::instance(),
          &core::editor::SnippetRegistry::snippetsChanged, this, [this]() {
            if (!m_editorDirty) refreshAll();
          });

  refreshAll();
}

void SnippetSettingsPage::syncThemeChrome() {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QColor iconCol(pal.textHex);
  if (m_tabs) {
    m_tabs->setTabIcon(0, core::managers::ThemeManager::faIcon(fa::fa_code, iconCol));
    m_tabs->setTabIcon(1, core::managers::ThemeManager::faIcon(fa::fa_cloud_arrow_down, iconCol));
  }
  const QColor accent(pal.accentHex);
  const QString selBg = QStringLiteral("rgba(%1, %2, %3, 56)")
                            .arg(accent.red())
                            .arg(accent.green())
                            .arg(accent.blue());
  const QString tableStyle =
      QStringLiteral("QTableWidget::item:selected, QTableWidget::item:selected:active, "
                     "QTableWidget::item:selected:!active { background-color: %1; color: %2; "
                     "border-top: 1px solid %3; border-bottom: 1px solid %3; }")
          .arg(selBg, pal.textHex, pal.accentHex);
  for (QTableWidget* tbl : {m_snippetTable, m_discoveredPacksTable, m_previewTable, m_installedPacksTable}) {
    if (tbl) tbl->setStyleSheet(tableStyle);
  }
  if (m_editBodyHighlighter) m_editBodyHighlighter->refreshColors();
  if (m_expandedPreviewHighlighter) m_expandedPreviewHighlighter->refreshColors();
  if (m_importPreviewHighlighter) m_importPreviewHighlighter->refreshColors();
}

void SnippetSettingsPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!m_editorDirty) refreshAll();
}

void SnippetSettingsPage::buildInstalledTab(QWidget* tab) {
  auto* vbox = new QVBoxLayout(tab);
  vbox->setContentsMargins(8, 8, 8, 8);
  vbox->setSpacing(8);

  auto* filterRow = new QHBoxLayout();
  filterRow->setSpacing(8);

  m_scopeFilterCombo = new QComboBox(tab);
  m_scopeFilterCombo->setObjectName(QStringLiteral("snippetScopeFilterCombo"));
  m_scopeFilterCombo->addItem(tr("All Scopes"), QStringLiteral("all"));
  m_scopeFilterCombo->addItem(tr("Global"), QStringLiteral("global"));
  m_scopeFilterCombo->addItem(tr("Workspace"), QStringLiteral("workspace"));
  m_scopeFilterCombo->addItem(tr("Imported Packs"), QStringLiteral("pack"));
  m_scopeFilterCombo->addItem(tr("Duplicate Triggers Only"), QStringLiteral("duplicates"));

  m_langFilterCombo = new QComboBox(tab);
  m_langFilterCombo->setObjectName(QStringLiteral("snippetLangFilterCombo"));
  m_langFilterCombo->addItem(tr("All Languages"), QStringLiteral("all"));
  m_langFilterCombo->addItem(tr("C / C++"), QStringLiteral("cpp"));
  m_langFilterCombo->addItem(tr("Fortran"), QStringLiteral("fortran"));
  m_langFilterCombo->addItem(tr("Lua"), QStringLiteral("lua"));

  m_searchEdit = new QLineEdit(tab);
  m_searchEdit->setObjectName(QStringLiteral("snippetSearchEdit"));
  m_searchEdit->setPlaceholderText(tr("Filter by trigger prefix, name, pack, or description..."));
  m_searchEdit->setClearButtonEnabled(true);

  m_openTomlBtn = new QPushButton(tr("Open snippets.toml in Editor"), tab);
  m_openTomlBtn->setObjectName(QStringLiteral("openSnippetsTomlBtn"));

  filterRow->addWidget(new QLabel(tr("Scope:"), tab));
  filterRow->addWidget(m_scopeFilterCombo);
  filterRow->addWidget(new QLabel(tr("Language:"), tab));
  filterRow->addWidget(m_langFilterCombo);
  filterRow->addWidget(m_searchEdit, 1);
  filterRow->addWidget(m_openTomlBtn);
  vbox->addLayout(filterRow);

  auto* split = new QSplitter(Qt::Horizontal, tab);
  split->setChildrenCollapsible(false);

  auto* leftPane = new QWidget(split);
  auto* leftLayout = new QVBoxLayout(leftPane);
  leftLayout->setContentsMargins(0, 0, 4, 0);
  leftLayout->setSpacing(6);

  m_snippetTable = new QTableWidget(0, 5, leftPane);
  m_snippetTable->setObjectName(QStringLiteral("installedSnippetsTable"));
  m_snippetTable->setMinimumHeight(240);
  m_snippetTable->setHorizontalHeaderLabels(
      {tr("On"), tr("Trigger"), tr("Name"), tr("Lang"), tr("Origin / Ver")});
  m_snippetTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_snippetTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_snippetTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_snippetTable->verticalHeader()->setVisible(false);
  {
    const QFontMetrics fm(m_snippetTable->font());
    m_snippetTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_snippetTable->setColumnWidth(0, (std::max)(34, fm.horizontalAdvance(tr("On")) + 18));
    m_snippetTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
    m_snippetTable->setColumnWidth(1, (std::max)(92, fm.horizontalAdvance(QStringLiteral("mpi_init [dup]")) + 14));
    m_snippetTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_snippetTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
    m_snippetTable->setColumnWidth(3, (std::max)(66, fm.horizontalAdvance(QStringLiteral("FORTRAN")) + 14));
    m_snippetTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
  }
  leftLayout->addWidget(m_snippetTable, 1);

  auto* actionRow = new QHBoxLayout();
  m_newBtn = new QPushButton(tr("+ New Snippet"), leftPane);
  m_dupBtn = new QPushButton(tr("Duplicate"), leftPane);
  m_delBtn = new QPushButton(tr("Delete"), leftPane);
  actionRow->addWidget(m_newBtn);
  actionRow->addWidget(m_dupBtn);
  actionRow->addWidget(m_delBtn);
  actionRow->addStretch(1);
  leftLayout->addLayout(actionRow);

  auto* rightPane = new QGroupBox(tr("Snippet Definition, Trigger && Expanded Preview"), split);
  auto* rightLayout = new QVBoxLayout(rightPane);
  rightLayout->setSpacing(6);

  auto* form = new QFormLayout();
  form->setSpacing(6);

  m_editName = new QLineEdit(rightPane);

  auto* triggerWrap = new QWidget(rightPane);
  auto* triggerRow = new QHBoxLayout(triggerWrap);
  triggerRow->setContentsMargins(0, 0, 0, 0);
  triggerRow->setSpacing(6);
  m_editPrefix = new QLineEdit(triggerWrap);
  m_editPrefix->setObjectName(QStringLiteral("snippetTriggerEdit"));
  m_editPrefix->setToolTip(tr("Edit the autocomplete trigger keyword for this snippet."));
  m_makeUniqueTriggerBtn = new QPushButton(tr("Make Unique"), triggerWrap);
  m_makeUniqueTriggerBtn->setObjectName(QStringLiteral("snippetMakeUniqueTriggerBtn"));
  m_makeUniqueTriggerBtn->setToolTip(
      tr("Assigns a non-colliding trigger suffix (e.g. _2) when duplicate triggers exist."));
  triggerRow->addWidget(m_editPrefix, 1);
  triggerRow->addWidget(m_makeUniqueTriggerBtn, 0);

  m_duplicateWarningLabel = new QLabel(rightPane);
  m_duplicateWarningLabel->setProperty("role", "warning");
  m_duplicateWarningLabel->setWordWrap(true);
  m_duplicateWarningLabel->setVisible(false);

  m_editLangCombo = new QComboBox(rightPane);
  m_editLangCombo->addItem(tr("C / C++"), QStringLiteral("cpp"));
  m_editLangCombo->addItem(tr("Fortran"), QStringLiteral("fortran"));
  m_editLangCombo->addItem(tr("Lua"), QStringLiteral("lua"));
  m_editLangCombo->addItem(tr("All Languages"), QStringLiteral("all"));

  m_editVersion = new QLineEdit(QStringLiteral("1.0.0"), rightPane);
  m_editDescription = new QLineEdit(rightPane);
  m_editEnabledCheck = new QCheckBox(tr("Enabled in autocomplete"), rightPane);
  m_editEnabledCheck->setChecked(true);

  m_editTargetScopeCombo = new QComboBox(rightPane);
  m_editTargetScopeCombo->addItem(tr("Keep in Current Source File"), QStringLiteral("current"));
  m_editTargetScopeCombo->addItem(tr("Global (~/.config/gridlock/snippets.toml)"),
                                  QStringLiteral("global"));
  m_editTargetScopeCombo->addItem(tr("Workspace (.gridlock/snippets.toml)"),
                                  QStringLiteral("workspace"));

  form->addRow(tr("Name:"), m_editName);
  form->addRow(tr("Trigger Prefix:"), triggerWrap);
  form->addRow(QString(), m_duplicateWarningLabel);
  form->addRow(tr("Language:"), m_editLangCombo);
  form->addRow(tr("Version:"), m_editVersion);
  form->addRow(tr("Description:"), m_editDescription);
  form->addRow(tr("Save Target:"), m_editTargetScopeCombo);
  form->addRow(QString(), m_editEnabledCheck);
  rightLayout->addLayout(form);

  const QFont mono = core::managers::ThemeManager::codeFont();
  rightLayout->addWidget(
      new QLabel(tr("Template Body (saved as '''...''' literal in TOML):"), rightPane));
  m_editBody = new QPlainTextEdit(rightPane);
  m_editBody->setFont(mono);
  m_editBody->setPlaceholderText(
      tr("for (size_t ${1:i} = 0; $1 < ${2:n}; ++$1) {\n  $0\n}"));
  m_editBodyHighlighter = new SnippetSyntaxHighlighter(m_editBody->document());
  rightLayout->addWidget(m_editBody, 2);

  rightLayout->addWidget(new QLabel(tr("Expanded Preview (default tab-stop values):"), rightPane));
  m_expandedPreview = new QPlainTextEdit(rightPane);
  m_expandedPreview->setFont(mono);
  m_expandedPreview->setReadOnly(true);
  m_expandedPreview->setMaximumHeight(105);
  m_expandedPreviewHighlighter = new SnippetSyntaxHighlighter(m_expandedPreview->document());
  rightLayout->addWidget(m_expandedPreview, 1);

  auto* saveRow = new QHBoxLayout();
  m_installedStatusLabel = new QLabel(rightPane);
  m_installedStatusLabel->setProperty("role", "formNote");
  m_saveSnippetBtn = new QPushButton(tr("Save Trigger && Snippet"), rightPane);
  saveRow->addWidget(m_installedStatusLabel, 1);
  saveRow->addWidget(m_saveSnippetBtn);
  rightLayout->addLayout(saveRow);

  split->addWidget(leftPane);
  split->addWidget(rightPane);
  split->setStretchFactor(0, 5);
  split->setStretchFactor(1, 6);
  vbox->addWidget(split, 1);

  connect(m_scopeFilterCombo, &QComboBox::currentIndexChanged, this,
          [this](int) { reloadSnippetList(); });
  connect(m_langFilterCombo, &QComboBox::currentIndexChanged, this,
          [this](int) { reloadSnippetList(); });
  connect(m_searchEdit, &QLineEdit::textChanged, this,
          [this](const QString&) { reloadSnippetList(); });

  connect(m_snippetTable, &QTableWidget::currentCellChanged, this,
          [this](int currentRow, int, int, int) { populateEditorFromRow(currentRow); });
  connect(m_snippetTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
    if (m_updatingForm || !item || item->column() != 0) return;
    const int row = item->row();
    if (row < 0 || row >= m_filteredIndices.size()) return;
    const int modelIdx = m_filteredIndices[row];
    const bool checked = (item->checkState() == Qt::Checked);
    auto& sn = m_allSnippets[modelIdx];
    sn.enabled = checked;
    const QString targetFile = sn.sourceFilePath.isEmpty()
                                   ? core::editor::SnippetRegistry::globalSnippetsTomlPath()
                                   : sn.sourceFilePath;
    const QString key = QStringLiteral("%1#%2").arg(targetFile).arg(sn.entryIndexInFile);
    m_pendingEnabledToggles.insert(key, checked);
    if (m_selectedModelIndex == modelIdx && m_editEnabledCheck) {
      const QSignalBlocker blocker(m_editEnabledCheck);
      m_editEnabledCheck->setChecked(checked);
    }
    if (m_installedStatusLabel) {
      m_installedStatusLabel->setText(tr("Snippet enabled state staged. Click Apply or OK to save."));
    }
  });

  auto markDirty = [this]() {
    if (m_updatingForm) return;
    m_editorDirty = true;
    updateExpandedPreview();
    updateLiveTriggerConflictNotice();
  };
  connect(m_editName, &QLineEdit::textChanged, this, markDirty);
  connect(m_editPrefix, &QLineEdit::textChanged, this, markDirty);
  connect(m_editVersion, &QLineEdit::textChanged, this, markDirty);
  connect(m_editDescription, &QLineEdit::textChanged, this, markDirty);
  connect(m_editLangCombo, &QComboBox::currentIndexChanged, this, markDirty);
  connect(m_editEnabledCheck, &QCheckBox::toggled, this, markDirty);
  connect(m_editBody, &QPlainTextEdit::textChanged, this, markDirty);

  connect(m_makeUniqueTriggerBtn, &QPushButton::clicked, this,
          &SnippetSettingsPage::onMakeUniqueTriggerClicked);
  connect(m_newBtn, &QPushButton::clicked, this, &SnippetSettingsPage::onNewSnippetClicked);
  connect(m_dupBtn, &QPushButton::clicked, this, &SnippetSettingsPage::onDuplicateSnippetClicked);
  connect(m_delBtn, &QPushButton::clicked, this, &SnippetSettingsPage::onDeleteSnippetClicked);
  connect(m_openTomlBtn, &QPushButton::clicked, this,
          &SnippetSettingsPage::onOpenSnippetsTomlClicked);
  connect(m_saveSnippetBtn, &QPushButton::clicked, this,
          [this]() { (void)saveSelectedSnippetChanges(); });
}

void SnippetSettingsPage::refreshAll() {
  (void)core::editor::SnippetRegistry::ensureGlobalSnippetsSeeded();
  m_allSnippets = core::editor::SnippetRegistry::allEditableSnippets(activeWorkspaceRoot());
  reloadSnippetList();
  reloadInstalledPacksTable();
}

void SnippetSettingsPage::reloadSnippetList() {
  if (!m_snippetTable) return;
  const QString scopeFilter =
      m_scopeFilterCombo ? m_scopeFilterCombo->currentData().toString() : QStringLiteral("all");
  const QString langFilter =
      m_langFilterCombo ? m_langFilterCombo->currentData().toString() : QStringLiteral("all");
  const QString query = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
  const auto pal = core::managers::ThemeManager::activePalette();

  m_updatingForm = true;
  m_snippetTable->setRowCount(0);
  m_filteredIndices.clear();

  for (int i = 0; i < m_allSnippets.size(); ++i) {
    const auto& sn = m_allSnippets[i];
    if (scopeFilter == QLatin1String("global") &&
        sn.origin != core::editor::SnippetOrigin::Global &&
        sn.origin != core::editor::SnippetOrigin::BuiltIn) {
      continue;
    }
    if (scopeFilter == QLatin1String("workspace") &&
        sn.origin != core::editor::SnippetOrigin::Workspace) {
      continue;
    }
    if (scopeFilter == QLatin1String("pack") &&
        sn.origin != core::editor::SnippetOrigin::ImportedPack) {
      continue;
    }
    if (scopeFilter == QLatin1String("duplicates") && !sn.hasDuplicateTrigger) {
      continue;
    }
    if (langFilter != QLatin1String("all") && sn.language != langFilter &&
        sn.language != QLatin1String("all")) {
      continue;
    }
    if (!query.isEmpty() && !sn.prefix.contains(query, Qt::CaseInsensitive) &&
        !sn.label.contains(query, Qt::CaseInsensitive) &&
        !sn.description.contains(query, Qt::CaseInsensitive) &&
        !sn.packSlug.contains(query, Qt::CaseInsensitive)) {
      continue;
    }

    const int row = m_snippetTable->rowCount();
    m_snippetTable->insertRow(row);
    m_filteredIndices.append(i);

    auto* chkItem = new QTableWidgetItem();
    chkItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    chkItem->setCheckState(sn.enabled ? Qt::Checked : Qt::Unchecked);
    m_snippetTable->setItem(row, 0, chkItem);

    const QString triggerLabel =
        sn.hasDuplicateTrigger ? QStringLiteral("%1 [dup]").arg(sn.prefix) : sn.prefix;
    auto* pfxItem = new QTableWidgetItem(triggerLabel);
    if (sn.hasDuplicateTrigger) {
      pfxItem->setForeground(QColor(pal.warningHex));
      pfxItem->setToolTip(
          tr("Duplicate active trigger '%1'. Change its Trigger Prefix or disable one.")
              .arg(sn.prefix));
    }
    m_snippetTable->setItem(row, 1, pfxItem);
    m_snippetTable->setItem(row, 2, new QTableWidgetItem(sn.label));
    m_snippetTable->setItem(row, 3, new QTableWidgetItem(sn.language.toUpper()));
    m_snippetTable->setItem(
        row, 4,
        new QTableWidgetItem(QStringLiteral("%1 (v%2)")
                                 .arg(originBadgeText(sn.origin, sn.packSlug), sn.version)));
  }
  m_updatingForm = false;

  if (!m_filteredIndices.isEmpty()) {
    const int rowToSelect =
        (m_selectedModelIndex >= 0 && m_filteredIndices.contains(m_selectedModelIndex))
            ? static_cast<int>(m_filteredIndices.indexOf(m_selectedModelIndex))
            : 0;
    m_snippetTable->selectRow(rowToSelect);
    populateEditorFromRow(rowToSelect);
  }
}

void SnippetSettingsPage::populateEditorFromRow(int row) {
  if (row < 0 || row >= m_filteredIndices.size()) return;
  m_selectedModelIndex = m_filteredIndices[row];
  const auto& sn = m_allSnippets[m_selectedModelIndex];

  m_updatingForm = true;
  m_editName->setText(sn.label);
  m_editPrefix->setText(sn.prefix);
  const int lIdx = m_editLangCombo->findData(sn.language);
  m_editLangCombo->setCurrentIndex(lIdx >= 0 ? lIdx : 0);
  m_editVersion->setText(sn.version.isEmpty() ? QStringLiteral("1.0.0") : sn.version);
  m_editDescription->setText(sn.description);
  m_editEnabledCheck->setChecked(sn.enabled);
  m_editTargetScopeCombo->setCurrentIndex(0);
  if (m_editBodyHighlighter) m_editBodyHighlighter->setLanguage(sn.language);
  if (m_expandedPreviewHighlighter) m_expandedPreviewHighlighter->setLanguage(sn.language);
  m_editBody->setPlainText(sn.body);
  m_updatingForm = false;
  m_editorDirty = false;
  updateExpandedPreview();
  updateLiveTriggerConflictNotice();
}

void SnippetSettingsPage::updateExpandedPreview() {
  if (!m_editBody || !m_expandedPreview) return;
  const auto parsed =
      core::editor::SnippetEngine::parse(m_editBody->toPlainText().toStdString());
  m_expandedPreview->setPlainText(QString::fromStdString(parsed.expandedText));
}

void SnippetSettingsPage::updateLiveTriggerConflictNotice() {
  if (!m_duplicateWarningLabel || !m_editPrefix || !m_editLangCombo) return;
  const QString candidate = m_editPrefix->text().trimmed();
  const QString lang = m_editLangCombo->currentData().toString();
  const bool enabled = !m_editEnabledCheck || m_editEnabledCheck->isChecked();
  if (candidate.isEmpty() || !enabled) {
    m_duplicateWarningLabel->setVisible(false);
    return;
  }

  QStringList conflicts;
  for (int i = 0; i < m_allSnippets.size(); ++i) {
    if (i == m_selectedModelIndex || !m_allSnippets[i].enabled) continue;
    if (m_allSnippets[i].prefix.trimmed() == candidate &&
        languagesOverlap(m_allSnippets[i].language, lang)) {
      conflicts.append(originBadgeText(m_allSnippets[i].origin, m_allSnippets[i].packSlug));
    }
  }
  if (conflicts.isEmpty()) {
    m_duplicateWarningLabel->setVisible(false);
  } else {
    m_duplicateWarningLabel->setText(
        tr("Duplicate trigger '%1' also active in: %2. Edit Trigger Prefix, click Make Unique, or disable one.")
            .arg(candidate, conflicts.join(QStringLiteral(", "))));
    m_duplicateWarningLabel->setVisible(true);
  }
}

void SnippetSettingsPage::onMakeUniqueTriggerClicked() {
  if (!m_editPrefix || !m_editLangCombo) return;
  const QString unique = core::editor::SnippetRegistry::suggestUniqueTrigger(
      m_editPrefix->text(), m_editLangCombo->currentData().toString(), m_allSnippets);
  m_editPrefix->setText(unique);
  m_editPrefix->setFocus();
  m_editPrefix->selectAll();
}

bool SnippetSettingsPage::saveSelectedSnippetChanges() {
  if (m_selectedModelIndex < 0 || m_selectedModelIndex >= m_allSnippets.size()) return false;
  const QString newPrefix = m_editPrefix->text().trimmed();
  const QString newBody = m_editBody->toPlainText();
  if (newPrefix.isEmpty() || newBody.isEmpty()) {
    m_installedStatusLabel->setText(tr("Trigger Prefix and Template Body cannot be empty."));
    return false;
  }

  core::editor::SnippetTemplate updated = m_allSnippets[m_selectedModelIndex];
  updated.label = m_editName->text().trimmed().isEmpty() ? newPrefix : m_editName->text().trimmed();
  updated.prefix = newPrefix;
  updated.language = m_editLangCombo->currentData().toString();
  updated.version = m_editVersion->text().trimmed().isEmpty() ? QStringLiteral("1.0.0")
                                                              : m_editVersion->text().trimmed();
  updated.description = m_editDescription->text().trimmed();
  updated.enabled = m_editEnabledCheck->isChecked();
  updated.body = newBody;

  const QString targetChoice =
      m_editTargetScopeCombo ? m_editTargetScopeCombo->currentData().toString()
                             : QStringLiteral("current");
  QString targetPath = updated.sourceFilePath;
  int targetEntryIdx = updated.entryIndexInFile;

  if (targetChoice == QLatin1String("workspace")) {
    targetPath = core::editor::SnippetRegistry::workspaceSnippetsTomlPath(activeWorkspaceRoot());
    if (targetPath.isEmpty()) {
      m_installedStatusLabel->setText(tr("Open a workspace first to save workspace snippets."));
      return false;
    }
    if (targetPath != updated.sourceFilePath) targetEntryIdx = -1;
    updated.origin = core::editor::SnippetOrigin::Workspace;
  } else if (targetChoice == QLatin1String("global") || targetPath.isEmpty() ||
             updated.origin == core::editor::SnippetOrigin::BuiltIn ||
             updated.origin == core::editor::SnippetOrigin::LegacyJson) {
    const QString globalPath = core::editor::SnippetRegistry::globalSnippetsTomlPath();
    if (targetPath != globalPath) targetEntryIdx = -1;
    targetPath = globalPath;
    updated.origin = core::editor::SnippetOrigin::Global;
  }

  QString err;
  if (!core::editor::SnippetRegistry::updateSnippetInTomlFile(targetPath, targetEntryIdx, updated,
                                                              &err)) {
    m_installedStatusLabel->setText(err);
    return false;
  }

  m_editorDirty = false;
  core::editor::SnippetRegistry::instance().reloadAndWatch(activeWorkspaceRoot());
  refreshAll();
  m_installedStatusLabel->setText(
      tr("Saved trigger '%1' to %2.").arg(newPrefix, QFileInfo(targetPath).fileName()));
  return true;
}

void SnippetSettingsPage::onNewSnippetClicked() {
  core::editor::SnippetTemplate sn;
  sn.prefix = core::editor::SnippetRegistry::suggestUniqueTrigger(
      QStringLiteral("snip"), QStringLiteral("cpp"), m_allSnippets);
  sn.label = QStringLiteral("New Snippet");
  sn.language = QStringLiteral("cpp");
  sn.version = QStringLiteral("1.0.0");
  sn.body = QStringLiteral("// ${1:TODO}\n$0");
  sn.origin = core::editor::SnippetOrigin::Global;
  sn.enabled = true;

  const QString globalPath = core::editor::SnippetRegistry::globalSnippetsTomlPath();
  QString err;
  if (!core::editor::SnippetRegistry::updateSnippetInTomlFile(globalPath, -1, sn, &err)) {
    m_installedStatusLabel->setText(err);
    return;
  }
  core::editor::SnippetRegistry::instance().reloadAndWatch(activeWorkspaceRoot());
  refreshAll();
  if (m_snippetTable->rowCount() > 0) {
    m_snippetTable->selectRow(m_snippetTable->rowCount() - 1);
  }
  m_editPrefix->setFocus();
  m_editPrefix->selectAll();
}

void SnippetSettingsPage::onDuplicateSnippetClicked() {
  if (m_selectedModelIndex < 0 || m_selectedModelIndex >= m_allSnippets.size()) return;
  auto copy = m_allSnippets[m_selectedModelIndex];
  copy.prefix = core::editor::SnippetRegistry::suggestUniqueTrigger(
      copy.prefix, copy.language, m_allSnippets);
  copy.label += QStringLiteral(" (Copy)");
  copy.entryIndexInFile = -1;

  const bool intoWs = (copy.origin == core::editor::SnippetOrigin::Workspace &&
                       !activeWorkspaceRoot().isEmpty());
  const QString destPath =
      intoWs ? core::editor::SnippetRegistry::workspaceSnippetsTomlPath(activeWorkspaceRoot())
             : core::editor::SnippetRegistry::globalSnippetsTomlPath();
  copy.origin =
      intoWs ? core::editor::SnippetOrigin::Workspace : core::editor::SnippetOrigin::Global;

  QString err;
  if (!core::editor::SnippetRegistry::updateSnippetInTomlFile(destPath, -1, copy, &err)) {
    m_installedStatusLabel->setText(err);
    return;
  }
  core::editor::SnippetRegistry::instance().reloadAndWatch(activeWorkspaceRoot());
  refreshAll();
  for (int r = 0; r < m_filteredIndices.size(); ++r) {
    if (m_allSnippets[m_filteredIndices[r]].prefix == copy.prefix) {
      m_snippetTable->selectRow(r);
      break;
    }
  }
  m_installedStatusLabel->setText(
      tr("Duplicated with unique trigger '%1' (edit Trigger Prefix to customize).")
          .arg(copy.prefix));
  m_editPrefix->setFocus();
  m_editPrefix->selectAll();
}

void SnippetSettingsPage::onDeleteSnippetClicked() {
  if (m_selectedModelIndex < 0 || m_selectedModelIndex >= m_allSnippets.size()) return;
  const auto sn = m_allSnippets[m_selectedModelIndex];
  if (sn.sourceFilePath.isEmpty() || sn.entryIndexInFile < 0) {
    m_installedStatusLabel->setText(
        tr("Built-in fallback snippet cannot be deleted directly; uncheck On to disable it."));
    return;
  }
  QString err;
  if (!core::editor::SnippetRegistry::deleteSnippetFromTomlFile(
          sn.sourceFilePath, sn.entryIndexInFile, &err)) {
    m_installedStatusLabel->setText(err);
    return;
  }
  m_selectedModelIndex = -1;
  core::editor::SnippetRegistry::instance().reloadAndWatch(activeWorkspaceRoot());
  refreshAll();
}

void SnippetSettingsPage::onOpenSnippetsTomlClicked() {
  const bool wantWs =
      m_scopeFilterCombo &&
      m_scopeFilterCombo->currentData().toString() == QLatin1String("workspace") &&
      !activeWorkspaceRoot().isEmpty();
  QString path =
      wantWs ? core::editor::SnippetRegistry::workspaceSnippetsTomlPath(activeWorkspaceRoot())
             : core::editor::SnippetRegistry::globalSnippetsTomlPath();
  if (path.isEmpty()) path = core::editor::SnippetRegistry::globalSnippetsTomlPath();
  if (!QFileInfo::exists(path)) {
    core::editor::SnippetPackDocument emptyDoc;
    emptyDoc.hasPackHeader = true;
    emptyDoc.pack.slug = wantWs ? QStringLiteral("workspace") : QStringLiteral("global");
    emptyDoc.pack.title = wantWs ? QStringLiteral("Workspace Snippets")
                                 : QStringLiteral("GridLock Starter Snippets");
    (void)core::editor::SnippetRegistry::saveTomlFileAtomically(path, emptyDoc);
  }
  if (MainWindow* mw = resolveMainWindow()) {
    mw->loadSourceFile(path);
  } else {
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
  }
}

void SnippetSettingsPage::applySettings() {
  if (!m_pendingEnabledToggles.isEmpty()) {
    bool anyWritten = false;
    for (const auto& sn : std::as_const(m_allSnippets)) {
      const QString targetFile = sn.sourceFilePath.isEmpty()
                                     ? core::editor::SnippetRegistry::globalSnippetsTomlPath()
                                     : sn.sourceFilePath;
      const QString key = QStringLiteral("%1#%2").arg(targetFile).arg(sn.entryIndexInFile);
      if (auto it = m_pendingEnabledToggles.constFind(key); it != m_pendingEnabledToggles.constEnd()) {
        auto updated = sn;
        updated.enabled = it.value();
        if (core::editor::SnippetRegistry::updateSnippetInTomlFile(
                targetFile, updated.entryIndexInFile, updated)) {
          anyWritten = true;
        }
      }
    }
    m_pendingEnabledToggles.clear();
    if (anyWritten) {
      core::editor::SnippetRegistry::instance().reloadAndWatch(activeWorkspaceRoot());
    }
  }
  if (m_editorDirty) (void)saveSelectedSnippetChanges();
}

void SnippetSettingsPage::revertChanges() {
  const bool hadPending = !m_pendingEnabledToggles.isEmpty() || m_editorDirty;
  m_pendingEnabledToggles.clear();
  m_editorDirty = false;
  if (hadPending) refreshAll();
}

MainWindow* SnippetSettingsPage::resolveMainWindow() const {
  for (QWidget* w = parentWidget(); w != nullptr; w = w->parentWidget()) {
    if (auto* mw = qobject_cast<MainWindow*>(w)) return mw;
  }
  for (QWidget* top : QApplication::topLevelWidgets()) {
    if (auto* mw = qobject_cast<MainWindow*>(top)) return mw;
  }
  return nullptr;
}

QString SnippetSettingsPage::activeWorkspaceRoot() const {
  if (MainWindow* mw = resolveMainWindow(); mw && !mw->activeWorkspaceDirectory().isEmpty()) {
    return mw->activeWorkspaceDirectory();
  }
  return core::ConfigManager::instance().workspacePath().trimmed();
}

}  // namespace gridlock::ui
