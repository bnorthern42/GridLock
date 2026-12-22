/**
 * @file SnippetSettingsImportActions.cpp
 * @brief Discovered snippet pack inspection, metadata editing, batch install/merge, and
 *        installed pack management for `Preferences -> Snippets` (`SnippetSettingsPage`).
 */

#include "SnippetSettingsPage.hpp"

#include "../../../core/editor/SnippetEngine.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../views/editor/SnippetSyntaxHighlighter.hpp"

#include <QHBoxLayout>
#include <QInputDialog>
#include <QMessageBox>
#include <QSet>
#include <QSignalBlocker>

namespace gridlock::ui {

namespace {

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
  if (m_importPreviewHighlighter) m_importPreviewHighlighter->setLanguage(sn.language);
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
