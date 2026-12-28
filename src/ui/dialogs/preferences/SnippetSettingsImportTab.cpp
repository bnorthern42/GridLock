/**
 * @file SnippetSettingsImportTab.cpp
 * @brief Tab 2 (`Import Snippet Packs`) of `Preferences -> Snippets` supporting multi-pack
 *        discovery across GitHub, GitLab, Codeberg, Gitea/Forgejo, custom Git repositories,
 *        multi-file GitHub Gists, and Pastebin links with per-pack inspection and batch install.
 */

#include "SnippetSettingsPage.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include "../../../core/managers/ThemeManager.hpp"
#include "../../views/editor/SnippetSyntaxHighlighter.hpp"

#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QSplitter>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

QString buildThemeSafeTableStyle() {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QColor accent(pal.accentHex);
  const QString selBg = QStringLiteral("rgba(%1, %2, %3, 56)")
                            .arg(accent.red())
                            .arg(accent.green())
                            .arg(accent.blue());
  return QStringLiteral(
             "QTableWidget::item:selected, QTableWidget::item:selected:active, "
             "QTableWidget::item:selected:!active { background-color: %1; color: %2; "
             "border-top: 1px solid %3; border-bottom: 1px solid %3; }")
      .arg(selBg, pal.textHex, pal.accentHex);
}

}  // namespace

void SnippetSettingsPage::buildImportTab(QWidget* tab) {
  auto* vbox = new QVBoxLayout(tab);
  vbox->setContentsMargins(8, 8, 8, 8);
  vbox->setSpacing(8);

  const QString tableStyle = buildThemeSafeTableStyle();

  auto* fetchGroup = new QGroupBox(
      tr("Import from GitHub, GitLab, Codeberg, Gitea/Forgejo, Custom Git, Gist, or Pastebin"),
      tab);
  auto* fetchLayout = new QVBoxLayout(fetchGroup);
  fetchLayout->setSpacing(6);

  auto* urlRow = new QHBoxLayout();
  urlRow->setSpacing(6);

  m_importUrlEdit = new QLineEdit(fetchGroup);
  m_importUrlEdit->setObjectName(QStringLiteral("snippetImportUrlEdit"));
  m_importUrlEdit->setPlaceholderText(
      tr("https://github.com/org/repo, gitlab.com/..., codeberg.org/..., gist.github.com/..., pastebin.com/..., or git@host:repo.git"));
  m_importUrlEdit->setClearButtonEnabled(true);

  m_importRefEdit = new QLineEdit(fetchGroup);
  m_importRefEdit->setObjectName(QStringLiteral("snippetImportRefEdit"));
  m_importRefEdit->setPlaceholderText(tr("Branch / Tag (optional)"));
  m_importRefEdit->setMaximumWidth(170);

  m_importScopeCombo = new QComboBox(fetchGroup);
  m_importScopeCombo->setObjectName(QStringLiteral("snippetImportScopeCombo"));
  m_importScopeCombo->addItem(tr("Global (~/.config/gridlock/snippets.d)"),
                              QStringLiteral("global"));
  m_importScopeCombo->addItem(tr("Workspace (.gridlock/snippets.d)"),
                              QStringLiteral("workspace"));

  m_fetchPreviewBtn = new QPushButton(tr("Fetch && Preview"), fetchGroup);
  m_fetchPreviewBtn->setObjectName(QStringLiteral("snippetFetchPreviewBtn"));

  urlRow->addWidget(m_importUrlEdit, 1);
  urlRow->addWidget(m_importRefEdit);
  urlRow->addWidget(m_importScopeCombo);
  urlRow->addWidget(m_fetchPreviewBtn);
  fetchLayout->addLayout(urlRow);

  m_importStatusLabel = new QLabel(
      tr("Discovers all snippets-<slug>.toml packs across Git repositories, multi-file Gists, or direct raw TOML URLs."),
      fetchGroup);
  m_importStatusLabel->setProperty("role", "formNote");
  m_importStatusLabel->setWordWrap(true);
  fetchLayout->addWidget(m_importStatusLabel);
  vbox->addWidget(fetchGroup);

  auto* previewGroup = new QGroupBox(tr("Discovered Snippet Packs && Inspector"), tab);
  auto* previewLayout = new QVBoxLayout(previewGroup);
  previewLayout->setSpacing(6);

  auto* topBar = new QHBoxLayout();
  topBar->setSpacing(6);
  m_previewSummaryLabel = new QLabel(tr("No packs fetched yet."), previewGroup);
  m_previewSummaryLabel->setWordWrap(true);
  m_selectionCounterLabel = new QLabel(tr("0 of 0 packs selected (0 snippets)"), previewGroup);
  m_selectAllPacksBtn = new QPushButton(tr("Select All"), previewGroup);
  m_selectAllPacksBtn->setObjectName(QStringLiteral("snippetSelectAllPacksBtn"));
  m_selectAllPacksBtn->setEnabled(false);
  m_selectNonePacksBtn = new QPushButton(tr("Select None"), previewGroup);
  m_selectNonePacksBtn->setObjectName(QStringLiteral("snippetSelectNonePacksBtn"));
  m_selectNonePacksBtn->setEnabled(false);

  topBar->addWidget(m_previewSummaryLabel, 1);
  topBar->addWidget(m_selectionCounterLabel);
  topBar->addWidget(m_selectAllPacksBtn);
  topBar->addWidget(m_selectNonePacksBtn);
  previewLayout->addLayout(topBar);

  auto* split = new QSplitter(Qt::Horizontal, previewGroup);
  split->setChildrenCollapsible(false);

  // Left pane: Discovered Packs Master List
  m_discoveredPacksTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("Enter a repository URL and click Fetch to discover snippet packs."); },
      0, 6, split);
  m_discoveredPacksTable->setObjectName(QStringLiteral("discoveredSnippetPacksTable"));
  m_discoveredPacksTable->setHorizontalHeaderLabels(
      {tr("Slug / File"), tr("Title"), tr("Language(s)"), tr("Author / Ver"), tr("Snippets"),
       tr("Status")});
  m_discoveredPacksTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_discoveredPacksTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_discoveredPacksTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_discoveredPacksTable->verticalHeader()->setVisible(false);
  m_discoveredPacksTable->setStyleSheet(tableStyle);
  m_discoveredPacksTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_discoveredPacksTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_discoveredPacksTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_discoveredPacksTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  m_discoveredPacksTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
  m_discoveredPacksTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);

  // Right pane: Per-Pack Metadata Editor + Snippet Entries + Syntax-Highlighted Preview
  auto* inspectorPane = new QWidget(split);
  auto* inspectorLayout = new QVBoxLayout(inspectorPane);
  inspectorLayout->setContentsMargins(4, 0, 0, 0);
  inspectorLayout->setSpacing(6);

  auto* metaGrid = new QFormLayout();
  metaGrid->setSpacing(4);
  metaGrid->setContentsMargins(0, 0, 0, 0);

  auto* titleSlugRow = new QHBoxLayout();
  titleSlugRow->setSpacing(6);
  m_packMetaTitleEdit = new QLineEdit(inspectorPane);
  m_packMetaTitleEdit->setObjectName(QStringLiteral("importPackTitleEdit"));
  m_packMetaTitleEdit->setPlaceholderText(tr("Pack Title"));
  m_packMetaSlugEdit = new QLineEdit(inspectorPane);
  m_packMetaSlugEdit->setObjectName(QStringLiteral("importPackSlugEdit"));
  m_packMetaSlugEdit->setPlaceholderText(tr("pack_slug"));
  m_packMetaSlugEdit->setMaximumWidth(180);
  titleSlugRow->addWidget(m_packMetaTitleEdit, 1);
  titleSlugRow->addWidget(new QLabel(tr("Slug:"), inspectorPane));
  titleSlugRow->addWidget(m_packMetaSlugEdit);
  metaGrid->addRow(tr("Title:"), titleSlugRow);

  auto* authorVerRow = new QHBoxLayout();
  authorVerRow->setSpacing(6);
  m_packMetaAuthorEdit = new QLineEdit(inspectorPane);
  m_packMetaAuthorEdit->setObjectName(QStringLiteral("importPackAuthorEdit"));
  m_packMetaAuthorEdit->setPlaceholderText(tr("Author"));
  m_packMetaVersionEdit = new QLineEdit(inspectorPane);
  m_packMetaVersionEdit->setObjectName(QStringLiteral("importPackVersionEdit"));
  m_packMetaVersionEdit->setPlaceholderText(tr("1.0.0"));
  m_packMetaVersionEdit->setMaximumWidth(95);
  m_packMetaDescEdit = new QLineEdit(inspectorPane);
  m_packMetaDescEdit->setObjectName(QStringLiteral("importPackDescEdit"));
  m_packMetaDescEdit->setPlaceholderText(tr("Description"));
  authorVerRow->addWidget(m_packMetaAuthorEdit);
  authorVerRow->addWidget(new QLabel(tr("Ver:"), inspectorPane));
  authorVerRow->addWidget(m_packMetaVersionEdit);
  metaGrid->addRow(tr("Author:"), authorVerRow);
  metaGrid->addRow(tr("Description:"), m_packMetaDescEdit);
  inspectorLayout->addLayout(metaGrid);

  m_previewTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("Select a discovered pack to preview its snippets."); },
      0, 4, inspectorPane);
  m_previewTable->setObjectName(QStringLiteral("snippetImportPreviewTable"));
  m_previewTable->setHorizontalHeaderLabels(
      {tr("Trigger (Editable)"), tr("Name"), tr("Language"), tr("Description")});
  m_previewTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_previewTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_previewTable->verticalHeader()->setVisible(false);
  m_previewTable->setStyleSheet(tableStyle);
  m_previewTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_previewTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_previewTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_previewTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
  inspectorLayout->addWidget(m_previewTable, 2);

  m_importSnippetPreview = new QPlainTextEdit(inspectorPane);
  m_importSnippetPreview->setObjectName(QStringLiteral("snippetImportBodyPreview"));
  m_importSnippetPreview->setReadOnly(true);
  m_importSnippetPreview->setMaximumHeight(96);
  m_importSnippetPreview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  m_importSnippetPreview->setPlaceholderText(
      tr("Select a snippet above to inspect its syntax-highlighted template and expanded preview."));
  m_importPreviewHighlighter = new SnippetSyntaxHighlighter(m_importSnippetPreview->document());
  inspectorLayout->addWidget(m_importSnippetPreview, 1);

  split->addWidget(m_discoveredPacksTable);
  split->addWidget(inspectorPane);
  split->setStretchFactor(0, 5);
  split->setStretchFactor(1, 6);
  previewLayout->addWidget(split, 1);

  auto* installRow = new QHBoxLayout();
  installRow->addStretch(1);
  m_mergePackBtn = new QPushButton(tr("Merge Selected Into snippets.toml"), previewGroup);
  m_mergePackBtn->setObjectName(QStringLiteral("snippetMergeSelectedBtn"));
  m_mergePackBtn->setEnabled(false);
  m_installPackBtn = new QPushButton(tr("Install Selected Packs (0)"), previewGroup);
  m_installPackBtn->setObjectName(QStringLiteral("snippetInstallSelectedBtn"));
  m_installPackBtn->setEnabled(false);
  installRow->addWidget(m_mergePackBtn);
  installRow->addWidget(m_installPackBtn);
  previewLayout->addLayout(installRow);
  vbox->addWidget(previewGroup, 2);

  auto* installedGroup = new QGroupBox(tr("Installed Snippet Packs (snippets.d/)"), tab);
  auto* installedLayout = new QVBoxLayout(installedGroup);
  installedLayout->setSpacing(6);

  m_installedPacksTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No external snippet packs installed yet."); },
      0, 6, installedGroup);
  m_installedPacksTable->setObjectName(QStringLiteral("installedSnippetPacksTable"));
  m_installedPacksTable->setHorizontalHeaderLabels(
      {tr("Pack"), tr("Forge"), tr("Version"), tr("Scope"), tr("Source URL"), tr("Actions")});
  m_installedPacksTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_installedPacksTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_installedPacksTable->verticalHeader()->setVisible(false);
  m_installedPacksTable->setStyleSheet(tableStyle);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
  installedLayout->addWidget(m_installedPacksTable, 1);
  vbox->addWidget(installedGroup, 1);

  // Wire pack selection & checkbox toggles
  connect(m_discoveredPacksTable, &QTableWidget::currentCellChanged, this,
          [this](int currentRow, int, int, int) { selectDiscoveredPack(currentRow); });
  connect(m_discoveredPacksTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
    if (!item || item->column() != 0) return;
    const int idx = item->row();
    if (idx < 0 || idx >= m_lastPreview.discoveredPacks.size()) return;
    auto& pack = m_lastPreview.discoveredPacks[idx];
    if (!pack.valid) return;
    pack.selected = (item->checkState() == Qt::Checked);
    updateDiscoveredSelectionSummary();
  });

  connect(m_selectAllPacksBtn, &QPushButton::clicked, this, [this]() {
    const QSignalBlocker blocker(m_discoveredPacksTable);
    for (int i = 0; i < m_lastPreview.discoveredPacks.size(); ++i) {
      if (!m_lastPreview.discoveredPacks[i].valid) continue;
      m_lastPreview.discoveredPacks[i].selected = true;
      if (auto* it = m_discoveredPacksTable->item(i, 0)) it->setCheckState(Qt::Checked);
    }
    updateDiscoveredSelectionSummary();
  });
  connect(m_selectNonePacksBtn, &QPushButton::clicked, this, [this]() {
    const QSignalBlocker blocker(m_discoveredPacksTable);
    for (int i = 0; i < m_lastPreview.discoveredPacks.size(); ++i) {
      m_lastPreview.discoveredPacks[i].selected = false;
      if (auto* it = m_discoveredPacksTable->item(i, 0)) it->setCheckState(Qt::Unchecked);
    }
    updateDiscoveredSelectionSummary();
  });

  // Wire per-pack metadata edits so edits survive switching between packs
  auto wireMetaEdit = [this](QLineEdit* edit) {
    connect(edit, &QLineEdit::textEdited, this, [this]() { commitActivePackMetadataEdits(); });
  };
  wireMetaEdit(m_packMetaTitleEdit);
  wireMetaEdit(m_packMetaSlugEdit);
  wireMetaEdit(m_packMetaAuthorEdit);
  wireMetaEdit(m_packMetaVersionEdit);
  wireMetaEdit(m_packMetaDescEdit);

  connect(m_previewTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
    if (!item || item->column() != 0) return;
    const int packIdx = item->data(Qt::UserRole).toInt();
    const int snipIdx = item->data(Qt::UserRole + 1).toInt();
    if (packIdx >= 0 && packIdx < m_lastPreview.discoveredPacks.size() && snipIdx >= 0 &&
        snipIdx < m_lastPreview.discoveredPacks[packIdx].document.snippets.size()) {
      const QString edited = item->text().trimmed();
      if (!edited.isEmpty()) {
        m_lastPreview.discoveredPacks[packIdx].document.snippets[snipIdx].prefix = edited;
      }
    }
  });
  connect(m_previewTable, &QTableWidget::currentCellChanged, this,
          [this](int row, int, int, int) {
            updateImportSnippetBodyPreview(m_selectedDiscoveredPackIdx, row);
          });

  connect(m_fetchPreviewBtn, &QPushButton::clicked, this,
          &SnippetSettingsPage::onFetchPreviewClicked);
  connect(m_installPackBtn, &QPushButton::clicked, this,
          &SnippetSettingsPage::onInstallFetchedPacksClicked);
  connect(m_mergePackBtn, &QPushButton::clicked, this,
          &SnippetSettingsPage::onMergeFetchedPacksClicked);

  connect(m_importer, &core::editor::SnippetPackImporter::statusMessage, this,
          [this](const QString& msg) {
            if (m_importStatusLabel) m_importStatusLabel->setText(msg);
          });
  connect(m_importer, &core::editor::SnippetPackImporter::previewReady, this,
          &SnippetSettingsPage::onPreviewReady);
}

void SnippetSettingsPage::onFetchPreviewClicked() {
  if (!m_importer) return;
  if (m_importer->isRunning()) {
    m_importer->cancel();
    m_pendingUpdatePackPath.clear();
    m_pendingUpdateRelativePath.clear();
    m_pendingUpdateSlug.clear();
    m_fetchPreviewBtn->setText(tr("Fetch && Preview"));
    m_importStatusLabel->setText(tr("Cancelled."));
    return;
  }
  m_pendingUpdatePackPath.clear();
  m_pendingUpdateRelativePath.clear();
  m_pendingUpdateSlug.clear();
  const QString url = m_importUrlEdit ? m_importUrlEdit->text().trimmed() : QString();
  const QString ref = m_importRefEdit ? m_importRefEdit->text().trimmed() : QString();
  if (m_importer->startFetchPreview(url, ref, activeWorkspaceRoot())) {
    m_fetchPreviewBtn->setText(tr("Cancel"));
    m_installPackBtn->setEnabled(false);
    m_mergePackBtn->setEnabled(false);
  }
}

void SnippetSettingsPage::onPreviewReady(
    const core::editor::SnippetImportPreviewResult& result) {
  if (m_fetchPreviewBtn) m_fetchPreviewBtn->setText(tr("Fetch && Preview"));
  m_lastPreview = result;
  m_selectedDiscoveredPackIdx = -1;

  if (m_lastPreview.discoveredPacks.isEmpty()) {
    m_pendingUpdatePackPath.clear();
    m_pendingUpdateRelativePath.clear();
    m_pendingUpdateSlug.clear();
    m_discoveredPacksTable->setRowCount(0);
    m_previewTable->setRowCount(0);
    m_importSnippetPreview->clear();
    m_previewSummaryLabel->setText(tr("Fetch failed: %1").arg(result.error));
    m_importStatusLabel->setText(result.error);
    m_selectAllPacksBtn->setEnabled(false);
    m_selectNonePacksBtn->setEnabled(false);
    updateDiscoveredSelectionSummary();
    return;
  }

  // Handle one-click Update of a previously installed pack (including from multi-pack repos).
  if (!m_pendingUpdatePackPath.isEmpty()) {
    const QString targetFile = m_pendingUpdatePackPath;
    const QString targetRel = m_pendingUpdateRelativePath;
    const QString targetSlug = m_pendingUpdateSlug;
    m_pendingUpdatePackPath.clear();
    m_pendingUpdateRelativePath.clear();
    m_pendingUpdateSlug.clear();

    const core::editor::DiscoveredSnippetPack* matched = nullptr;
    for (const auto& d : m_lastPreview.discoveredPacks) {
      if (!d.valid) continue;
      if (!targetRel.isEmpty() && d.relativePath == targetRel) {
        matched = &d;
        break;
      }
      if (!targetSlug.isEmpty() && d.slug.compare(targetSlug, Qt::CaseInsensitive) == 0) {
        matched = &d;
      }
    }
    if (!matched) {
      for (const auto& d : m_lastPreview.discoveredPacks) {
        if (d.valid) {
          matched = &d;
          break;
        }
      }
    }
    if (matched) {
      auto updatedDoc = matched->document;
      updatedDoc.pack.filePath = targetFile;
      updatedDoc.pack.slug = core::editor::SnippetRegistry::extractSlugFromFileName(targetFile);
      if (!matched->relativePath.isEmpty()) updatedDoc.pack.relativePath = matched->relativePath;
      const bool isWs = targetFile.contains(QStringLiteral("/.gridlock/"));
      QString installedPath;
      QString err;
      if (core::editor::SnippetPackImporter::installPackAtomically(
              std::move(updatedDoc), isWs, updatedDoc.pack.slug, activeWorkspaceRoot(),
              &installedPath, &err)) {
        m_importStatusLabel->setText(tr("Updated pack: %1").arg(installedPath));
        refreshAll();
      } else {
        m_importStatusLabel->setText(tr("Update failed: %1").arg(err));
      }
    }
  }

  populateDiscoveredPacksTable();

  int validCount = 0;
  int totalSnippets = 0;
  int firstValidIdx = -1;
  for (int i = 0; i < m_lastPreview.discoveredPacks.size(); ++i) {
    const auto& d = m_lastPreview.discoveredPacks[i];
    if (d.valid) {
      ++validCount;
      totalSnippets += static_cast<int>(d.document.snippets.size());
      if (firstValidIdx < 0) firstValidIdx = i;
    }
  }

  m_previewSummaryLabel->setText(
      tr("Forge: %1  |  Found %2 pack(s) (%3 valid, %4 snippet(s))")
          .arg(result.source.forgeType.toUpper())
          .arg(m_lastPreview.discoveredPacks.size())
          .arg(validCount)
          .arg(totalSnippets));
  m_importStatusLabel->setText(
      validCount > 0
          ? tr("Validated %1 pack(s) with %2 snippet(s). Select packs to install or merge.")
                .arg(validCount)
                .arg(totalSnippets)
          : tr("No valid snippet packs found: %1").arg(result.error));

  m_selectAllPacksBtn->setEnabled(validCount > 0);
  m_selectNonePacksBtn->setEnabled(validCount > 0);
  updateDiscoveredSelectionSummary();

  const int initialIdx = firstValidIdx >= 0 ? firstValidIdx : 0;
  m_discoveredPacksTable->selectRow(initialIdx);
  selectDiscoveredPack(initialIdx);
}

}  // namespace gridlock::ui
