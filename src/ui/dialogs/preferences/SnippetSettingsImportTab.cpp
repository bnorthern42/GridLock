/**
 * @file SnippetSettingsImportTab.cpp
 * @brief Tab 2 (`Import Snippet Packs`) of `Preferences -> Snippets` supporting multi-pack
 *        discovery across GitHub, GitLab, Codeberg, Gitea/Forgejo, custom Git repositories,
 *        multi-file GitHub Gists, and Pastebin links with per-pack inspection and batch install.
 */

#include "SnippetSettingsPage.hpp"

#include "../../../core/editor/SnippetEngine.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSet>
#include <QSplitter>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

class SnippetPreviewHighlighter final : public QSyntaxHighlighter {
 public:
  explicit SnippetPreviewHighlighter(QTextDocument* doc) : QSyntaxHighlighter(doc) {
    refreshColors();
  }

  void refreshColors() {
    const auto pal = core::managers::ThemeManager::activePalette();
    m_keywordFmt.setForeground(QColor(pal.accentHex));
    m_keywordFmt.setFontWeight(QFont::DemiBold);
    m_placeholderFmt.setForeground(QColor(pal.warningHex));
    m_placeholderFmt.setFontWeight(QFont::Bold);
    m_stringFmt.setForeground(QColor(pal.successHex));
    m_commentFmt.setForeground(QColor(pal.mutedTextHex));
    m_commentFmt.setFontItalic(true);
    m_preprocFmt.setForeground(QColor(pal.infoHex));
  }

 protected:
  void highlightBlock(const QString& text) override {
    static const QRegularExpression kwRe(QStringLiteral(
        "\\b(for|while|if|else|return|auto|const|struct|class|namespace|template|typename|"
        "int|double|float|void|subroutine|function|module|end|do|implicit|none|use|local)\\b"));
    static const QRegularExpression strRe(QStringLiteral("\"([^\"\\\\]|\\\\.)*\""));
    static const QRegularExpression preprocRe(QStringLiteral("^\\s*#\\s*[A-Za-z_][A-Za-z0-9_]*"));
    static const QRegularExpression commentRe(QStringLiteral("(//.*$|!.*$|--.*$)"));
    static const QRegularExpression placeholderRe(
        QStringLiteral("\\$\\{[0-9]+(?::[^}]*|\\|[^}]*\\|)?\\}|\\$[0-9]+"));

    auto applyRe = [this, &text](const QRegularExpression& re, const QTextCharFormat& fmt) {
      auto it = re.globalMatch(text);
      while (it.hasNext()) {
        const auto m = it.next();
        setFormat(static_cast<int>(m.capturedStart()), static_cast<int>(m.capturedLength()), fmt);
      }
    };

    applyRe(kwRe, m_keywordFmt);
    applyRe(preprocRe, m_preprocFmt);
    applyRe(strRe, m_stringFmt);
    applyRe(commentRe, m_commentFmt);
    applyRe(placeholderRe, m_placeholderFmt);
  }

 private:
  QTextCharFormat m_keywordFmt;
  QTextCharFormat m_placeholderFmt;
  QTextCharFormat m_stringFmt;
  QTextCharFormat m_commentFmt;
  QTextCharFormat m_preprocFmt;
};

QString buildThemeSafeTableStyle() {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QColor accent(pal.accentHex);
  const QString selBg = QStringLiteral("rgba(%1, %2, %3, 56)")
                            .arg(accent.red())
                            .arg(accent.green())
                            .arg(accent.blue());
  return QStringLiteral(
             "QTableWidget::item:selected { background-color: %1; color: %2; }"
             "QTableWidget::item:selected:active { background-color: %1; color: %2; }")
      .arg(selBg, pal.textHex);
}

QString collectPackLanguages(const core::editor::DiscoveredSnippetPack& pack) {
  if (!pack.valid) return QStringLiteral("-");
  QSet<QString> langs;
  if (!pack.document.pack.language.trimmed().isEmpty()) {
    langs.insert(pack.document.pack.language.trimmed().toUpper());
  }
  for (const auto& sn : pack.document.snippets) {
    if (!sn.language.trimmed().isEmpty()) {
      langs.insert(sn.language.trimmed().toUpper());
    }
  }
  if (langs.isEmpty()) return QStringLiteral("ALL");
  QStringList sorted(langs.begin(), langs.end());
  sorted.sort();
  return sorted.join(QStringLiteral(", "));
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

  auto* previewGroup = new QGroupBox(tr("Discovered Snippet Packs & Inspector"), tab);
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
  m_discoveredPacksTable = new QTableWidget(0, 6, split);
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

  m_previewTable = new QTableWidget(0, 4, inspectorPane);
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
  new SnippetPreviewHighlighter(m_importSnippetPreview->document());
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

  m_installedPacksTable = new QTableWidget(0, 6, installedGroup);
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

void SnippetSettingsPage::populateDiscoveredPacksTable() {
  const QSignalBlocker blocker(m_discoveredPacksTable);
  m_discoveredPacksTable->setRowCount(0);
  const auto pal = core::managers::ThemeManager::activePalette();

  for (int i = 0; i < m_lastPreview.discoveredPacks.size(); ++i) {
    const auto& d = m_lastPreview.discoveredPacks[i];
    const int row = m_discoveredPacksTable->rowCount();
    m_discoveredPacksTable->insertRow(row);

    const QString slugLabel =
        d.relativePath.isEmpty() ? d.slug : QStringLiteral("%1 (%2)").arg(d.slug, d.relativePath);
    auto* slugItem = new QTableWidgetItem(slugLabel);
    if (d.valid) {
      slugItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
      slugItem->setCheckState(d.selected ? Qt::Checked : Qt::Unchecked);
    } else {
      slugItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      slugItem->setCheckState(Qt::Unchecked);
      slugItem->setForeground(QColor(pal.errorHex));
      slugItem->setToolTip(d.errorMessage);
    }
    m_discoveredPacksTable->setItem(row, 0, slugItem);

    const QString title = d.valid ? (d.document.pack.title.isEmpty() ? d.slug : d.document.pack.title)
                                  : tr("(Invalid TOML)");
    m_discoveredPacksTable->setItem(row, 1, new QTableWidgetItem(title));
    m_discoveredPacksTable->setItem(row, 2, new QTableWidgetItem(collectPackLanguages(d)));

    const QString authorVer =
        d.valid ? QStringLiteral("%1 / v%2")
                      .arg(d.document.pack.author.isEmpty() ? tr("unknown") : d.document.pack.author,
                           d.document.pack.version.isEmpty() ? QStringLiteral("1.0.0")
                                                             : d.document.pack.version)
                : QStringLiteral("-");
    m_discoveredPacksTable->setItem(row, 3, new QTableWidgetItem(authorVer));
    m_discoveredPacksTable->setItem(
        row, 4,
        new QTableWidgetItem(d.valid ? QString::number(d.document.snippets.size())
                                     : QStringLiteral("0")));

    QString statusText;
    QColor statusColor(pal.successHex);
    if (!d.valid) {
      statusText = tr("Invalid TOML");
      statusColor = QColor(pal.errorHex);
    } else if (d.alreadyInstalled) {
      const QString nextVer = d.document.pack.version.isEmpty() ? QStringLiteral("1.0.0")
                                                                : d.document.pack.version;
      if (!d.installedVersion.isEmpty() && d.installedVersion != nextVer) {
        statusText = tr("Update v%1 -> v%2").arg(d.installedVersion, nextVer);
        statusColor = QColor(pal.warningHex);
      } else {
        statusText = tr("Installed (v%1)").arg(nextVer);
        statusColor = QColor(pal.infoHex);
      }
    } else {
      statusText = tr("New");
      statusColor = QColor(pal.successHex);
    }
    auto* statusItem = new QTableWidgetItem(statusText);
    statusItem->setForeground(statusColor);
    if (!d.valid) statusItem->setToolTip(d.errorMessage);
    m_discoveredPacksTable->setItem(row, 5, statusItem);
  }
}

void SnippetSettingsPage::selectDiscoveredPack(int packIdx) {
  commitActivePackMetadataEdits();
  m_selectedDiscoveredPackIdx = packIdx;

  const QSignalBlocker tableBlocker(m_previewTable);
  m_previewTable->setRowCount(0);
  m_importSnippetPreview->clear();

  m_updatingPackEditor = true;
  if (packIdx < 0 || packIdx >= m_lastPreview.discoveredPacks.size()) {
    m_packMetaTitleEdit->clear();
    m_packMetaSlugEdit->clear();
    m_packMetaAuthorEdit->clear();
    m_packMetaVersionEdit->clear();
    m_packMetaDescEdit->clear();
    m_updatingPackEditor = false;
    return;
  }

  const auto& pack = m_lastPreview.discoveredPacks[packIdx];
  const bool editable = pack.valid;
  m_packMetaTitleEdit->setEnabled(editable);
  m_packMetaSlugEdit->setEnabled(editable);
  m_packMetaAuthorEdit->setEnabled(editable);
  m_packMetaVersionEdit->setEnabled(editable);
  m_packMetaDescEdit->setEnabled(editable);

  if (!pack.valid) {
    m_packMetaTitleEdit->setText(pack.relativePath);
    m_packMetaSlugEdit->setText(pack.slug);
    m_packMetaAuthorEdit->clear();
    m_packMetaVersionEdit->clear();
    m_packMetaDescEdit->setText(pack.errorMessage);
    m_importSnippetPreview->setPlainText(
        tr("Validation error for %1:\n%2").arg(pack.relativePath, pack.errorMessage));
    m_updatingPackEditor = false;
    return;
  }

  m_packMetaTitleEdit->setText(pack.document.pack.title);
  m_packMetaSlugEdit->setText(pack.slug);
  m_packMetaAuthorEdit->setText(pack.document.pack.author);
  m_packMetaVersionEdit->setText(pack.document.pack.version);
  m_packMetaDescEdit->setText(pack.document.pack.description);
  m_updatingPackEditor = false;

  const auto pal = core::managers::ThemeManager::activePalette();
  for (int sIdx = 0; sIdx < pack.document.snippets.size(); ++sIdx) {
    const auto& sn = pack.document.snippets[sIdx];
    bool collides = false;
    for (const auto& existing : m_allSnippets) {
      if (!existing.enabled) continue;
      if (existing.prefix == sn.prefix &&
          (existing.language == sn.language || existing.language == QLatin1String("all") ||
           sn.language == QLatin1String("all"))) {
        collides = true;
        break;
      }
    }

    const int row = m_previewTable->rowCount();
    m_previewTable->insertRow(row);
    auto makeRo = [](const QString& txt) {
      auto* it = new QTableWidgetItem(txt);
      it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      return it;
    };

    auto* trigItem = new QTableWidgetItem(sn.prefix);
    trigItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
    trigItem->setData(Qt::UserRole, packIdx);
    trigItem->setData(Qt::UserRole + 1, sIdx);
    if (collides) {
      trigItem->setForeground(QColor(pal.warningHex));
      trigItem->setToolTip(
          tr("Trigger '%1' already exists. Double-click here to rename before installing.")
              .arg(sn.prefix));
    }
    m_previewTable->setItem(row, 0, trigItem);
    m_previewTable->setItem(row, 1, makeRo(sn.label));
    m_previewTable->setItem(row, 2, makeRo(sn.language.toUpper()));
    m_previewTable->setItem(row, 3, makeRo(sn.description));
  }

  if (m_previewTable->rowCount() > 0) {
    m_previewTable->selectRow(0);
    updateImportSnippetBodyPreview(packIdx, 0);
  }
}

void SnippetSettingsPage::commitActivePackMetadataEdits() {
  if (m_updatingPackEditor) return;
  if (m_selectedDiscoveredPackIdx < 0 ||
      m_selectedDiscoveredPackIdx >= m_lastPreview.discoveredPacks.size()) {
    return;
  }
  auto& pack = m_lastPreview.discoveredPacks[m_selectedDiscoveredPackIdx];
  if (!pack.valid) return;

  pack.document.pack.title = m_packMetaTitleEdit->text().trimmed();
  const QString newSlug =
      core::editor::SnippetRegistry::sanitizePackSlug(m_packMetaSlugEdit->text());
  if (!newSlug.isEmpty()) {
    pack.slug = newSlug;
    pack.document.pack.slug = newSlug;
  }
  pack.document.pack.author = m_packMetaAuthorEdit->text().trimmed();
  const QString ver = m_packMetaVersionEdit->text().trimmed();
  if (!ver.isEmpty()) pack.document.pack.version = ver;
  pack.document.pack.description = m_packMetaDescEdit->text().trimmed();

  // Reflect edited title/slug/author/version live in the left-hand discovered packs table.
  const QSignalBlocker blocker(m_discoveredPacksTable);
  if (auto* slugItem = m_discoveredPacksTable->item(m_selectedDiscoveredPackIdx, 0)) {
    const QString slugLabel = pack.relativePath.isEmpty()
                                  ? pack.slug
                                  : QStringLiteral("%1 (%2)").arg(pack.slug, pack.relativePath);
    slugItem->setText(slugLabel);
  }
  if (auto* titleItem = m_discoveredPacksTable->item(m_selectedDiscoveredPackIdx, 1)) {
    titleItem->setText(pack.document.pack.title.isEmpty() ? pack.slug : pack.document.pack.title);
  }
  if (auto* avItem = m_discoveredPacksTable->item(m_selectedDiscoveredPackIdx, 3)) {
    avItem->setText(QStringLiteral("%1 / v%2")
                        .arg(pack.document.pack.author.isEmpty() ? tr("unknown")
                                                                 : pack.document.pack.author,
                             pack.document.pack.version.isEmpty() ? QStringLiteral("1.0.0")
                                                                  : pack.document.pack.version));
  }
}

void SnippetSettingsPage::updateDiscoveredSelectionSummary() {
  int totalValid = 0;
  int selectedPacks = 0;
  int selectedSnippets = 0;
  for (const auto& d : m_lastPreview.discoveredPacks) {
    if (!d.valid) continue;
    ++totalValid;
    if (d.selected) {
      ++selectedPacks;
      selectedSnippets += static_cast<int>(d.document.snippets.size());
    }
  }
  if (m_selectionCounterLabel) {
    m_selectionCounterLabel->setText(
        tr("%1 of %2 packs selected (%3 snippets)")
            .arg(selectedPacks)
            .arg(totalValid)
            .arg(selectedSnippets));
  }
  if (m_installPackBtn) {
    m_installPackBtn->setText(tr("Install Selected Packs (%1)").arg(selectedPacks));
    m_installPackBtn->setEnabled(selectedPacks > 0);
  }
  if (m_mergePackBtn) {
    m_mergePackBtn->setEnabled(selectedPacks > 0);
  }
}

void SnippetSettingsPage::updateImportSnippetBodyPreview(int packIdx, int snipIdx) {
  if (!m_importSnippetPreview) return;
  if (packIdx < 0 || packIdx >= m_lastPreview.discoveredPacks.size()) {
    m_importSnippetPreview->clear();
    return;
  }
  const auto& pack = m_lastPreview.discoveredPacks[packIdx];
  if (!pack.valid || snipIdx < 0 || snipIdx >= pack.document.snippets.size()) {
    m_importSnippetPreview->clear();
    return;
  }
  const auto& sn = pack.document.snippets[snipIdx];
  const std::string bodyUtf8 = sn.body.toUtf8().toStdString();
  const auto parsed = core::editor::SnippetEngine::parse(bodyUtf8);
  const QString expanded = QString::fromUtf8(parsed.expandedText.data(),
                                             static_cast<qsizetype>(parsed.expandedText.size()));
  QString previewText = sn.body;
  if (!expanded.isEmpty() && expanded != sn.body) {
    previewText += QStringLiteral("\n// --- Expanded Preview ---\n") + expanded;
  }
  m_importSnippetPreview->setPlainText(previewText);
}

void SnippetSettingsPage::onInstallFetchedPacksClicked() {
  commitActivePackMetadataEdits();
  if (m_lastPreview.discoveredPacks.isEmpty()) return;
  const bool wantWs =
      m_importScopeCombo &&
      m_importScopeCombo->currentData().toString() == QLatin1String("workspace");

  QVector<core::editor::DiscoveredSnippetPack> toInstall = m_lastPreview.discoveredPacks;
  for (auto& pack : toInstall) {
    if (!pack.valid || !pack.selected) continue;
    if (m_lastPreview.source.requiresSlugPrompt &&
        (pack.slug.isEmpty() || pack.slug.startsWith(QStringLiteral("pastebin_")))) {
      bool ok = false;
      const QString entered = QInputDialog::getText(
          this, tr("Snippet Pack Slug"),
          tr("Enter a pack slug for snippets-<slug>.toml:"), QLineEdit::Normal,
          pack.slug.isEmpty() ? QStringLiteral("custom_pack") : pack.slug, &ok);
      if (!ok) return;
      pack.slug = core::editor::SnippetRegistry::sanitizePackSlug(entered);
      pack.document.pack.slug = pack.slug;
    }
  }

  const auto batchRes = core::editor::SnippetPackImporter::installSelectedPacksAtomically(
      toInstall, wantWs, activeWorkspaceRoot());
  if (batchRes.failedCount > 0) {
    QMessageBox::warning(this, tr("Snippet Pack Install Failed"),
                         batchRes.errors.join(QLatin1Char('\n')));
  }
  if (batchRes.installedCount > 0) {
    m_importStatusLabel->setText(tr("Installed %1 pack(s) (latest: %2).")
                                     .arg(batchRes.installedCount)
                                     .arg(batchRes.installedPaths.last()));
    core::editor::SnippetPackImporter::annotateInstalledStatus(m_lastPreview.discoveredPacks,
                                                               activeWorkspaceRoot());
    populateDiscoveredPacksTable();
    refreshAll();
  }
}

void SnippetSettingsPage::onMergeFetchedPacksClicked() {
  commitActivePackMetadataEdits();
  if (m_lastPreview.discoveredPacks.isEmpty()) return;
  const bool wantWs =
      m_importScopeCombo &&
      m_importScopeCombo->currentData().toString() == QLatin1String("workspace");

  QString targetPath;
  int mergedPacks = 0;
  for (const auto& pack : m_lastPreview.discoveredPacks) {
    if (!pack.valid || !pack.selected) continue;
    QString err;
    if (!core::editor::SnippetPackImporter::mergePackIntoSnippetsToml(
            pack.document, wantWs, activeWorkspaceRoot(), &targetPath, &err)) {
      QMessageBox::warning(this, tr("Merge Failed"), err);
      return;
    }
    ++mergedPacks;
  }
  if (mergedPacks > 0) {
    m_importStatusLabel->setText(
        tr("Merged %1 selected pack(s) into %2.").arg(mergedPacks).arg(targetPath));
    refreshAll();
  }
}

void SnippetSettingsPage::reloadInstalledPacksTable() {
  if (!m_installedPacksTable) return;
  m_installedPacksTable->setRowCount(0);
  const auto packs =
      core::editor::SnippetRegistry::discoverInstalledPacks(activeWorkspaceRoot());

  for (const auto& packDoc : packs) {
    const int row = m_installedPacksTable->rowCount();
    m_installedPacksTable->insertRow(row);
    const QString displayTitle =
        packDoc.pack.title.isEmpty()
            ? QStringLiteral("snippets-%1.toml").arg(packDoc.pack.slug)
            : QStringLiteral("%1 (%2)").arg(packDoc.pack.title, packDoc.pack.slug);
    m_installedPacksTable->setItem(row, 0, new QTableWidgetItem(displayTitle));
    m_installedPacksTable->setItem(
        row, 1,
        new QTableWidgetItem(packDoc.pack.forgeType.isEmpty()
                                 ? QStringLiteral("local")
                                 : packDoc.pack.forgeType.toUpper()));
    m_installedPacksTable->setItem(row, 2, new QTableWidgetItem(packDoc.pack.version));
    m_installedPacksTable->setItem(
        row, 3,
        new QTableWidgetItem(packDoc.pack.isWorkspaceScoped ? tr("Workspace") : tr("Global")));
    const QString sourceDisplay =
        packDoc.pack.relativePath.isEmpty()
            ? packDoc.pack.sourceUrl
            : QStringLiteral("%1 [%2]").arg(packDoc.pack.sourceUrl, packDoc.pack.relativePath);
    m_installedPacksTable->setItem(row, 4, new QTableWidgetItem(sourceDisplay));

    auto* actionWrap = new QWidget(m_installedPacksTable);
    auto* actionRow = new QHBoxLayout(actionWrap);
    actionRow->setContentsMargins(2, 1, 2, 1);
    actionRow->setSpacing(4);

    auto* updateBtn = new QPushButton(tr("Update"), actionWrap);
    updateBtn->setEnabled(!packDoc.pack.sourceUrl.trimmed().isEmpty());
    connect(updateBtn, &QPushButton::clicked, this,
            [this, packDoc]() { onUpdateInstalledPack(packDoc); });

    auto* removeBtn = new QPushButton(tr("Remove"), actionWrap);
    const QString filePath = packDoc.pack.filePath;
    connect(removeBtn, &QPushButton::clicked, this,
            [this, filePath]() { onRemoveInstalledPack(filePath); });

    actionRow->addWidget(updateBtn);
    actionRow->addWidget(removeBtn);
    m_installedPacksTable->setCellWidget(row, 5, actionWrap);
  }
}

void SnippetSettingsPage::onUpdateInstalledPack(
    const core::editor::SnippetPackDocument& packDoc) {
  if (!m_importer || packDoc.pack.sourceUrl.trimmed().isEmpty()) return;
  m_pendingUpdatePackPath = packDoc.pack.filePath;
  m_pendingUpdateRelativePath = packDoc.pack.relativePath;
  m_pendingUpdateSlug = packDoc.pack.slug;
  if (m_importUrlEdit) m_importUrlEdit->setText(packDoc.pack.sourceUrl);
  if (m_importRefEdit) m_importRefEdit->setText(packDoc.pack.gitRef);
  if (m_importer->startFetchPreview(packDoc.pack.sourceUrl, packDoc.pack.gitRef,
                                    activeWorkspaceRoot())) {
    if (m_fetchPreviewBtn) m_fetchPreviewBtn->setText(tr("Cancel"));
  }
}

void SnippetSettingsPage::onRemoveInstalledPack(const QString& filePath) {
  QString err;
  if (!core::editor::SnippetPackImporter::removeInstalledPack(filePath, &err)) {
    QMessageBox::warning(this, tr("Remove Pack Failed"), err);
    return;
  }
  if (m_importStatusLabel) m_importStatusLabel->setText(tr("Removed pack %1.").arg(filePath));
  refreshAll();
}

}  // namespace gridlock::ui
