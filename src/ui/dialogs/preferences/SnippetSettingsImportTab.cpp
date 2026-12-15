/**
 * @file SnippetSettingsImportTab.cpp
 * @brief Tab 2 (`Import Snippet Packs`) of `Preferences -> Snippets` supporting GitHub, GitLab,
 *        Codeberg, Gitea/Forgejo, custom Git repositories, GitHub Gists, and Pastebin links.
 */

#include "SnippetSettingsPage.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QMessageBox>
#include <QVBoxLayout>

namespace gridlock::ui {

void SnippetSettingsPage::buildImportTab(QWidget* tab) {
  auto* vbox = new QVBoxLayout(tab);
  vbox->setContentsMargins(8, 8, 8, 8);
  vbox->setSpacing(8);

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
      tr("Discovers snippets-<slug>.toml packs (or raw TOML) and validates [[snippet]] entries before installing."),
      fetchGroup);
  m_importStatusLabel->setProperty("role", "formNote");
  m_importStatusLabel->setWordWrap(true);
  fetchLayout->addWidget(m_importStatusLabel);
  vbox->addWidget(fetchGroup);

  auto* previewGroup = new QGroupBox(tr("Fetched Pack Preview (Triggers Editable Before Install)"), tab);
  auto* previewLayout = new QVBoxLayout(previewGroup);
  previewLayout->setSpacing(6);

  m_previewSummaryLabel = new QLabel(tr("No pack fetched yet."), previewGroup);
  m_previewSummaryLabel->setWordWrap(true);
  previewLayout->addWidget(m_previewSummaryLabel);

  m_previewTable = new QTableWidget(0, 5, previewGroup);
  m_previewTable->setObjectName(QStringLiteral("snippetImportPreviewTable"));
  m_previewTable->setHorizontalHeaderLabels(
      {tr("Pack Slug"), tr("Trigger (Editable)"), tr("Name"), tr("Language"), tr("Description")});
  m_previewTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_previewTable->verticalHeader()->setVisible(false);
  m_previewTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_previewTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_previewTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_previewTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  m_previewTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
  previewLayout->addWidget(m_previewTable, 1);

  connect(m_previewTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
    if (!item || item->column() != 1) return;
    const int packIdx = item->data(Qt::UserRole).toInt();
    const int snipIdx = item->data(Qt::UserRole + 1).toInt();
    if (packIdx >= 0 && packIdx < m_lastPreview.packs.size() && snipIdx >= 0 &&
        snipIdx < m_lastPreview.packs[packIdx].snippets.size()) {
      const QString edited = item->text().trimmed();
      if (!edited.isEmpty()) {
        m_lastPreview.packs[packIdx].snippets[snipIdx].prefix = edited;
      }
    }
  });

  auto* installRow = new QHBoxLayout();
  installRow->addStretch(1);
  m_mergePackBtn = new QPushButton(tr("Merge Into snippets.toml"), previewGroup);
  m_mergePackBtn->setEnabled(false);
  m_installPackBtn = new QPushButton(tr("Install Pack (snippets-<slug>.toml)"), previewGroup);
  m_installPackBtn->setEnabled(false);
  installRow->addWidget(m_mergePackBtn);
  installRow->addWidget(m_installPackBtn);
  previewLayout->addLayout(installRow);
  vbox->addWidget(previewGroup, 1);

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
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
  m_installedPacksTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
  installedLayout->addWidget(m_installedPacksTable, 1);
  vbox->addWidget(installedGroup, 1);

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
    m_fetchPreviewBtn->setText(tr("Fetch && Preview"));
    m_importStatusLabel->setText(tr("Cancelled."));
    return;
  }
  m_pendingUpdatePackPath.clear();
  const QString url = m_importUrlEdit ? m_importUrlEdit->text().trimmed() : QString();
  const QString ref = m_importRefEdit ? m_importRefEdit->text().trimmed() : QString();
  if (m_importer->startFetchPreview(url, ref)) {
    m_fetchPreviewBtn->setText(tr("Cancel"));
    m_installPackBtn->setEnabled(false);
    m_mergePackBtn->setEnabled(false);
  }
}

void SnippetSettingsPage::onPreviewReady(
    const core::editor::SnippetImportPreviewResult& result) {
  if (m_fetchPreviewBtn) m_fetchPreviewBtn->setText(tr("Fetch && Preview"));
  m_lastPreview = result;
  const QSignalBlocker tableBlocker(m_previewTable);
  m_previewTable->setRowCount(0);

  if (!result.success || result.packs.isEmpty()) {
    m_pendingUpdatePackPath.clear();
    m_previewSummaryLabel->setText(tr("Fetch failed: %1").arg(result.error));
    m_importStatusLabel->setText(result.error);
    m_installPackBtn->setEnabled(false);
    m_mergePackBtn->setEnabled(false);
    return;
  }

  if (!m_pendingUpdatePackPath.isEmpty()) {
    const QString targetFile = m_pendingUpdatePackPath;
    m_pendingUpdatePackPath.clear();
    auto updatedDoc = result.packs.first();
    updatedDoc.pack.filePath = targetFile;
    updatedDoc.pack.slug = core::editor::SnippetRegistry::extractSlugFromFileName(targetFile);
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

  const auto pal = core::managers::ThemeManager::activePalette();
  int totalSnippets = 0;
  int conflictCount = 0;
  QStringList packTitles;

  for (int pIdx = 0; pIdx < result.packs.size(); ++pIdx) {
    const auto& packDoc = result.packs[pIdx];
    const QString title = packDoc.pack.title.isEmpty() ? packDoc.pack.slug : packDoc.pack.title;
    const QString author =
        packDoc.pack.author.isEmpty() ? tr("unknown") : packDoc.pack.author;
    packTitles.append(QStringLiteral("%1 (by %2, v%3)")
                          .arg(title, author, packDoc.pack.version));
    for (int sIdx = 0; sIdx < packDoc.snippets.size(); ++sIdx) {
      const auto& sn = packDoc.snippets[sIdx];
      ++totalSnippets;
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
      if (collides) ++conflictCount;

      const int row = m_previewTable->rowCount();
      m_previewTable->insertRow(row);
      auto makeRo = [](const QString& txt) {
        auto* it = new QTableWidgetItem(txt);
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        return it;
      };
      m_previewTable->setItem(row, 0, makeRo(packDoc.pack.slug));

      auto* trigItem = new QTableWidgetItem(sn.prefix);
      trigItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
      trigItem->setData(Qt::UserRole, pIdx);
      trigItem->setData(Qt::UserRole + 1, sIdx);
      if (collides) {
        trigItem->setForeground(QColor(pal.warningHex));
        trigItem->setToolTip(
            tr("Trigger '%1' already exists. Double-click here to rename before installing.")
                .arg(sn.prefix));
      }
      m_previewTable->setItem(row, 1, trigItem);
      m_previewTable->setItem(row, 2, makeRo(sn.label));
      m_previewTable->setItem(row, 3, makeRo(sn.language.toUpper()));
      m_previewTable->setItem(row, 4, makeRo(sn.description));
    }
  }

  m_previewSummaryLabel->setText(
      tr("Forge: %1  |  Discovered %2 pack(s), %3 snippet(s)%4: %5")
          .arg(result.source.forgeType.toUpper())
          .arg(result.packs.size())
          .arg(totalSnippets)
          .arg(conflictCount > 0
                   ? tr(" (%1 duplicate trigger(s) - double-click Trigger column to rename)")
                         .arg(conflictCount)
                   : QString())
          .arg(packTitles.join(QStringLiteral(", "))));
  m_importStatusLabel->setText(
      tr("Validated %1 snippet(s). Ready to install or merge.").arg(totalSnippets));
  m_installPackBtn->setEnabled(true);
  m_mergePackBtn->setEnabled(true);
}

void SnippetSettingsPage::onInstallFetchedPacksClicked() {
  if (!m_lastPreview.success || m_lastPreview.packs.isEmpty()) return;
  const bool wantWs =
      m_importScopeCombo &&
      m_importScopeCombo->currentData().toString() == QLatin1String("workspace");

  int installedCount = 0;
  QString lastPath;
  for (auto packDoc : m_lastPreview.packs) {
    QString slug = packDoc.pack.slug;
    if (m_lastPreview.source.requiresSlugPrompt &&
        (slug.isEmpty() || slug.startsWith(QStringLiteral("pastebin_")))) {
      bool ok = false;
      const QString entered = QInputDialog::getText(
          this, tr("Snippet Pack Slug"),
          tr("Enter a pack slug for snippets-<slug>.toml:"), QLineEdit::Normal,
          slug.isEmpty() ? QStringLiteral("custom_pack") : slug, &ok);
      if (!ok) return;
      slug = core::editor::SnippetRegistry::sanitizePackSlug(entered);
    }
    QString err;
    if (!core::editor::SnippetPackImporter::installPackAtomically(
            std::move(packDoc), wantWs, slug, activeWorkspaceRoot(), &lastPath, &err)) {
      QMessageBox::warning(this, tr("Snippet Pack Install Failed"), err);
      return;
    }
    ++installedCount;
  }

  m_importStatusLabel->setText(
      tr("Installed %1 pack(s) (latest: %2).").arg(installedCount).arg(lastPath));
  refreshAll();
}

void SnippetSettingsPage::onMergeFetchedPacksClicked() {
  if (!m_lastPreview.success || m_lastPreview.packs.isEmpty()) return;
  const bool wantWs =
      m_importScopeCombo &&
      m_importScopeCombo->currentData().toString() == QLatin1String("workspace");

  QString targetPath;
  for (const auto& packDoc : m_lastPreview.packs) {
    QString err;
    if (!core::editor::SnippetPackImporter::mergePackIntoSnippetsToml(
            packDoc, wantWs, activeWorkspaceRoot(), &targetPath, &err)) {
      QMessageBox::warning(this, tr("Merge Failed"), err);
      return;
    }
  }
  m_importStatusLabel->setText(tr("Merged fetched snippets into %1.").arg(targetPath));
  refreshAll();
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
    m_installedPacksTable->setItem(row, 4, new QTableWidgetItem(packDoc.pack.sourceUrl));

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
  if (m_importUrlEdit) m_importUrlEdit->setText(packDoc.pack.sourceUrl);
  if (m_importRefEdit) m_importRefEdit->setText(packDoc.pack.gitRef);
  if (m_importer->startFetchPreview(packDoc.pack.sourceUrl, packDoc.pack.gitRef)) {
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
