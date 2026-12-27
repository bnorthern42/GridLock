/**
 * @file ProjectExplorerFiltering.cpp
 * @brief Mode switching, symbol/string activation, background file indexing, and fuzzy filtering
 *        for ProjectExplorerWidget.
 */

#include "ProjectExplorerWidget.hpp"

#include <algorithm>

#include <QBrush>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QHeaderView>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardItem>
#include <QtConcurrent/QtConcurrentRun>

#include "../../../core/FileColorHighlightService.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginLanguagePackStores.hpp"
#include "../../../core/project/providers/BuildSystemRegistry.hpp"
#include "FileIconProvider.hpp"

namespace gridlock::ui {

void ProjectExplorerWidget::setSymbolsMode(bool enabled) {
  if (m_stack) m_stack->setCurrentIndex(enabled ? 1 : 0);
  if (m_filesModeBtn) m_filesModeBtn->setChecked(!enabled);
  if (m_symbolsModeBtn) m_symbolsModeBtn->setChecked(enabled);
  if (m_stringsModeBtn) m_stringsModeBtn->setChecked(false);
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
  if (m_playgroundModeBtn) m_playgroundModeBtn->setChecked(false);
  if (m_explorerFilterEdit && m_explorerFilterEdit->parentWidget()) m_explorerFilterEdit->parentWidget()->setVisible(true);
#endif
  if (m_explorerFilterEdit) {
    m_explorerFilterEdit->setPlaceholderText(
        enabled ? QStringLiteral("Filter symbols by name or address...")
                : QStringLiteral("Filter files by name (e.g. main, *.cpp)..."));
  }
  applyExplorerFilter(m_explorerFilterEdit ? m_explorerFilterEdit->text() : QString());
}

bool ProjectExplorerWidget::isSymbolsMode() const { return m_stack && m_stack->currentIndex() == 1; }

int ProjectExplorerWidget::symbolCount() const {
  return m_symbolsTable ? m_symbolsTable->rowCount() : static_cast<int>(m_symbols.size());
}

void ProjectExplorerWidget::setStringsMode(bool enabled) {
  if (!enabled) { setSymbolsMode(true); return; }
  if (m_stack) m_stack->setCurrentIndex(2);
  if (m_filesModeBtn) m_filesModeBtn->setChecked(false);
  if (m_symbolsModeBtn) m_symbolsModeBtn->setChecked(false);
  if (m_stringsModeBtn) m_stringsModeBtn->setChecked(true);
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
  if (m_playgroundModeBtn) m_playgroundModeBtn->setChecked(false);
  if (m_explorerFilterEdit && m_explorerFilterEdit->parentWidget()) m_explorerFilterEdit->parentWidget()->setVisible(true);
#endif
  if (m_explorerFilterEdit) {
    m_explorerFilterEdit->setPlaceholderText(tr("Filter strings, sections, or addresses..."));
  }
  applyExplorerFilter(m_explorerFilterEdit ? m_explorerFilterEdit->text() : QString());
}

#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
void ProjectExplorerWidget::attachPlaygroundTab(QWidget* playgroundWidget) {
  if (!m_stack || !playgroundWidget) return;
  if (m_playgroundPage) {
    m_stack->removeWidget(m_playgroundPage);
    m_playgroundPage->deleteLater();
  }
  m_playgroundPage = playgroundWidget;
  m_stack->addWidget(m_playgroundPage);
}

void ProjectExplorerWidget::setPlaygroundMode(bool enabled) {
  if (!enabled) { setSymbolsMode(false); return; }
  if (m_stack && m_playgroundPage) m_stack->setCurrentWidget(m_playgroundPage);
  if (m_filesModeBtn) m_filesModeBtn->setChecked(false);
  if (m_symbolsModeBtn) m_symbolsModeBtn->setChecked(false);
  if (m_stringsModeBtn) m_stringsModeBtn->setChecked(false);
  if (m_playgroundModeBtn) m_playgroundModeBtn->setChecked(true);
  if (m_explorerFilterEdit && m_explorerFilterEdit->parentWidget()) {
    m_explorerFilterEdit->parentWidget()->setVisible(false);
  }
}
#endif

bool ProjectExplorerWidget::isStringsMode() const { return m_stack && m_stack->currentIndex() == 2; }

void ProjectExplorerWidget::setBinaryTabsVisible(bool visible) {
  m_binaryTabsVisible = visible;
  if (!visible && (isSymbolsMode() || isStringsMode())) {
    setSymbolsMode(false);
  }
  if (m_symbolsModeBtn) m_symbolsModeBtn->setVisible(visible);
  if (m_stringsModeBtn) m_stringsModeBtn->setVisible(visible);
  if (auto* modeBar = findChild<QWidget*>(QStringLiteral("projectModeBar"))) {
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
    const bool showBar = visible || (m_playgroundModeBtn != nullptr);
#else
    const bool showBar = visible;
#endif
    modeBar->setVisible(showBar);
  }
  setWindowTitle(visible ? tr("Project / Symbols") : tr("Project / Files"));
}

int ProjectExplorerWidget::stringCount() const {
  return m_stringsTable ? m_stringsTable->rowCount() : static_cast<int>(m_strings.size());
}

/** @brief Selects a symbol by name in the table and emits symbolAddressSelected. */
bool ProjectExplorerWidget::activateSymbol(const QString& symbolName) {
  const QString query = symbolName.trimmed();
  if (query.isEmpty()) return false;

  for (const auto& entry : m_symbols) {
    if (entry.name.compare(query, Qt::CaseInsensitive) == 0 ||
        (query.compare(QStringLiteral("main"), Qt::CaseInsensitive) == 0 && entry.name == QStringLiteral("sym.main"))) {
      if (m_symbolsTable) {
        for (int r = 0; r < m_symbolsTable->rowCount(); ++r) {
          if (auto* item = m_symbolsTable->item(r, 0); item && item->text().compare(entry.name, Qt::CaseInsensitive) == 0) {
            m_symbolsTable->selectRow(r);
            break;
          }
        }
      }
      emit symbolAddressSelected(entry.address, entry.name);
      return true;
    }
  }
  return false;
}

/** @brief Selects a string by substring or hex address and emits symbolAddressSelected. */
bool ProjectExplorerWidget::activateString(const QString& queryText) {
  const QString query = queryText.trimmed();
  if (query.isEmpty()) return false;

  for (const auto& entry : m_strings) {
    const QString addrStr = QStringLiteral("0x%1").arg(entry.address, 8, 16, QChar('0'));
    if (entry.value.contains(query, Qt::CaseInsensitive) || addrStr.compare(query, Qt::CaseInsensitive) == 0) {
      if (m_stringsTable) {
        for (int r = 0; r < m_stringsTable->rowCount(); ++r) {
          if (auto* item = m_stringsTable->item(r, 2); item && item->text() == entry.value) {
            m_stringsTable->selectRow(r);
            break;
          }
        }
      }
      emit symbolAddressSelected(entry.address, entry.value);
      return true;
    }
  }
  return false;
}

bool ProjectExplorerWidget::isIgnoredDirectoryName(const QString& dirName) {
  if (gridlock::core::BuildSystemRegistry::instance().isIgnoredBuildDirName(dirName)) return true;
  const QString low = dirName.toLower();
  return low == QLatin1String(".git") || low == QLatin1String("node_modules") ||
         low == QLatin1String(".cache") || low == QLatin1String("__pycache__") ||
         low == QLatin1String(".venv") || low == QLatin1String("venv") ||
         low == QLatin1String(".svn") || low == QLatin1String(".hg");
}

bool ProjectExplorerWidget::isRecognizedSourceFile(const QString& filePathOrName) {
  const QFileInfo fi(filePathOrName.trimmed());
  const QString ext = fi.suffix().toLower();
  static const QSet<QString> kBuiltinSourceExts = {
      QStringLiteral("c"),    QStringLiteral("h"),    QStringLiteral("cpp"),  QStringLiteral("cc"),
      QStringLiteral("cxx"),  QStringLiteral("hpp"),  QStringLiteral("hh"),   QStringLiteral("hxx"),
      QStringLiteral("cu"),   QStringLiteral("cuh"),  QStringLiteral("f"),    QStringLiteral("for"),
      QStringLiteral("f90"),  QStringLiteral("f95"),  QStringLiteral("f03"),  QStringLiteral("f08"),
      QStringLiteral("s"),    QStringLiteral("asm"),  QStringLiteral("nasm"), QStringLiteral("inc"),
      QStringLiteral("rs"),   QStringLiteral("zig"),  QStringLiteral("zon"),  QStringLiteral("odin"),
      QStringLiteral("py"),   QStringLiteral("lua"),  QStringLiteral("org"),  QStringLiteral("md"),
      QStringLiteral("toml"), QStringLiteral("json"), QStringLiteral("yaml"), QStringLiteral("yml"),
      QStringLiteral("sh"),   QStringLiteral("cmake"),
  };
  if (kBuiltinSourceExts.contains(ext)) return true;
  if (gridlock::core::BuildSystemRegistry::instance().allManifestMarkers().contains(fi.fileName())) {
    return true;
  }
  return gridlock::core::plugins::PluginLanguageMetadataStore::instance()
      .findForFile(fi.fileName())
      .has_value();
}

int ProjectExplorerWidget::fuzzyMatchScore(const QString& query, const QString& candidate) {
  const QString q = query.trimmed();
  if (q.isEmpty()) return 0;
  if (candidate.isEmpty()) return -1;

  if (q.contains(QLatin1Char('*')) || q.contains(QLatin1Char('?'))) {
    const QRegularExpression rx = QRegularExpression::fromWildcard(q, Qt::CaseInsensitive);
    return rx.match(candidate).hasMatch() ? 500 : -1;
  }

  const QString ql = q.toLower();
  const QString cl = candidate.toLower();
  if (cl == ql) return 1000;
  if (cl.startsWith(ql)) return 850;
  if (const int pos = cl.indexOf(ql); pos >= 0) {
    int bonus = 0;
    if (pos == 0 || candidate[pos - 1] == QLatin1Char('/') || candidate[pos - 1] == QLatin1Char('_') ||
        candidate[pos - 1] == QLatin1Char('-') || candidate[pos - 1] == QLatin1Char('.') ||
        candidate[pos].isUpper()) {
      bonus = 50;
    }
    return 700 + bonus - (std::min)(pos, 200);
  }

  int qi = 0;
  int prevMatch = -2;
  int score = 200;
  for (int ci = 0; ci < cl.size() && qi < ql.size(); ++ci) {
    if (cl[ci] == ql[qi]) {
      if (ci == prevMatch + 1) {
        score += 15;
      } else if (prevMatch >= 0) {
        score -= (std::min)(ci - prevMatch - 1, 12);
      }
      if (ci == 0 || candidate[ci].isUpper() || candidate[ci - 1] == QLatin1Char('/') ||
          candidate[ci - 1] == QLatin1Char('_') || candidate[ci - 1] == QLatin1Char('-') ||
          candidate[ci - 1] == QLatin1Char('.')) {
        score += 20;
      }
      prevMatch = ci;
      ++qi;
    }
  }
  return (qi == ql.size()) ? (std::max)(1, score) : -1;
}

QFileInfo ProjectExplorerWidget::fileInfoForIndex(const QModelIndex& index) const {
  if (!index.isValid()) return QFileInfo();
  if (m_filteredFileModel && m_treeView && m_treeView->model() == m_filteredFileModel) {
    return QFileInfo(index.data(Qt::UserRole).toString());
  }
  return m_fileSystemModel ? m_fileSystemModel->fileInfo(index) : QFileInfo();
}

QVector<std::pair<QString, QString>> ProjectExplorerWidget::collectProjectFiles(const QString& rootPath) {
  QVector<std::pair<QString, QString>> result;
  if (rootPath.isEmpty()) return result;
  const QDir rootDir(rootPath);
  if (!rootDir.exists()) return result;

  constexpr int kMaxIndexedFiles = 25000;
  QStringList pendingDirs = {rootPath};
  while (!pendingDirs.isEmpty() && result.size() < kMaxIndexedFiles) {
    const QString curPath = pendingDirs.takeFirst();
    const QDir curDir(curPath);
    const QFileInfoList entries = curDir.entryInfoList(
        QDir::NoDotAndDotDot | QDir::AllDirs | QDir::Files,
        QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo& fi : entries) {
      if (fi.isSymLink()) continue;
      if (fi.isDir()) {
        if (!isIgnoredDirectoryName(fi.fileName())) pendingDirs.append(fi.absoluteFilePath());
      } else {
        result.append({rootDir.relativeFilePath(fi.absoluteFilePath()), fi.absoluteFilePath()});
        if (result.size() >= kMaxIndexedFiles) break;
      }
    }
  }
  return result;
}

void ProjectExplorerWidget::rebuildProjectFileIndex() {
  ++m_indexGeneration;
  m_indexedFiles.clear();
  m_fileIndexDirty = false;
  if (m_rootPath.isEmpty() || !QDir(m_rootPath).exists()) {
    m_indexingInProgress = false;
    return;
  }
  m_indexingInProgress = true;
  const uint64_t gen = m_indexGeneration;
  const QString root = m_rootPath;
  QPointer<ProjectExplorerWidget> self(this);
  (void)QtConcurrent::run([self, gen, root]() {
    auto files = collectProjectFiles(root);
    if (!self) return;
    QMetaObject::invokeMethod(
        self,
        [self, gen, files = std::move(files)]() mutable {
          if (!self || self->m_indexGeneration != gen) return;
          self->m_indexedFiles = std::move(files);
          self->m_indexingInProgress = false;
          if (self->m_explorerFilterEdit && !self->m_explorerFilterEdit->text().trimmed().isEmpty() &&
              !self->isSymbolsMode() && !self->isStringsMode()) {
            self->applyExplorerFilter(self->m_explorerFilterEdit->text());
          }
        },
        Qt::QueuedConnection);
  });
}

/** @brief Applies the unified explorer filter bar query to whichever page is active. */
void ProjectExplorerWidget::applyExplorerFilter(const QString& filterText) {
  if (isSymbolsMode()) { populateSymbolsTable(filterText); return; }
  if (isStringsMode()) { populateStringsTable(filterText); return; }
  if (!m_fileSystemModel || !m_treeView || !m_filteredFileModel) return;

  const QString query = filterText.trimmed();
  if (query.isEmpty()) {
    const bool returningFromFilter = (m_treeView->model() != m_fileSystemModel);
    if (!m_fileSystemModel->nameFilters().isEmpty()) {
      m_fileSystemModel->setNameFilters(QStringList());
    }
    if (returningFromFilter) {
      m_treeView->setModel(m_fileSystemModel);
      m_treeView->header()->setSectionResizeMode(0, QHeaderView::Stretch);
      m_treeView->hideColumn(1);
      m_treeView->hideColumn(2);
      m_treeView->hideColumn(3);
      if (m_rootPathIndexed) {
        const QModelIndex rootIdx = m_fileSystemModel->index(m_rootPath);
        if (rootIdx.isValid()) m_treeView->setRootIndex(rootIdx);
      }
      m_treeView->collapseAll();
    }
    return;
  }

  if (m_fileIndexDirty && !m_indexingInProgress) rebuildProjectFileIndex();
  if (m_indexingInProgress) {
    m_filteredFileModel->clear();
    m_filteredFileModel->setHorizontalHeaderLabels({QStringLiteral("Name")});
    auto* placeholder = new QStandardItem(tr("Indexing..."));
    placeholder->setFlags(Qt::NoItemFlags);
    const auto pal = gridlock::core::ThemeManager::activePalette();
    placeholder->setForeground(QBrush(QColor(pal.mutedTextHex)));
    m_filteredFileModel->invisibleRootItem()->appendRow(placeholder);
    if (m_treeView->model() != m_filteredFileModel) m_treeView->setModel(m_filteredFileModel);
    return;
  }

  struct ScoredMatch {
    int score = 0;
    QString relPath;
    QString absPath;
  };
  QVector<ScoredMatch> matches;
  matches.reserve(128);
  const bool isLangQuery = query.startsWith(QStringLiteral("lang:"), Qt::CaseInsensitive);
  const QString langNeedle = isLangQuery ? query.mid(5).trimmed().toLower() : QString();
  const auto& langStore = gridlock::core::plugins::PluginLanguageMetadataStore::instance();
  for (const auto& [relPath, absPath] : m_indexedFiles) {
    const int slash = relPath.lastIndexOf(QLatin1Char('/'));
    const QString fileName = (slash >= 0) ? relPath.mid(slash + 1) : relPath;
    if (isLangQuery) {
      if (langNeedle.isEmpty()) continue;
      bool langMatched = false;
      if (const auto meta = langStore.findForFile(fileName); meta.has_value()) {
        langMatched = (meta->languageId == langNeedle) ||
                      meta->displayName.toLower().contains(langNeedle);
      }
      if (!langMatched) {
        const QString ext = QFileInfo(fileName).suffix().toLower();
        langMatched = !ext.isEmpty() && (ext == langNeedle);
      }
      if (langMatched) matches.append({900, relPath, absPath});
      continue;
    }
    const int nameScore = fuzzyMatchScore(query, fileName);
    const int pathScore = fuzzyMatchScore(query, relPath);
    const int best = (std::max)(nameScore >= 0 ? nameScore + 200 : -1, pathScore);
    if (best >= 0) matches.append({best, relPath, absPath});
  }

  std::sort(matches.begin(), matches.end(), [](const ScoredMatch& a, const ScoredMatch& b) {
    if (a.score != b.score) return a.score > b.score;
    return a.relPath.compare(b.relPath, Qt::CaseInsensitive) < 0;
  });

  m_filteredFileModel->clear();
  m_filteredFileModel->setHorizontalHeaderLabels({QStringLiteral("Name")});
  QStandardItem* rootItem = m_filteredFileModel->invisibleRootItem();
  QHash<QString, QStandardItem*> folderItems;

  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const QColor baseBg(pal.canvasHex);
  const auto& hl = gridlock::core::FileColorHighlightService::instance();
  QColor mutedColor(pal.textHex);
  mutedColor.setAlpha(128);
  const QBrush mutedBrush(mutedColor);

  const QDir rootDir(m_rootPath);
  for (const ScoredMatch& m : matches) {
    const QStringList parts = m.relPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty()) continue;

    QStandardItem* parentItem = rootItem;
    QString curRel;
    for (int i = 0; i < parts.size() - 1; ++i) {
      curRel = curRel.isEmpty() ? parts[i] : (curRel + QLatin1Char('/') + parts[i]);
      QStandardItem* folderNode = folderItems.value(curRel, nullptr);
      if (!folderNode) {
        const QString absFolder = rootDir.filePath(curRel);
        folderNode = new QStandardItem(parts[i]);
        folderNode->setEditable(false);
        folderNode->setData(absFolder, Qt::UserRole);
        if (m_iconProvider) folderNode->setIcon(m_iconProvider->iconForName(parts[i], true));
        if (const QColor accent = hl.effectiveColorForPath(absFolder); accent.isValid()) {
          folderNode->setBackground(QBrush(gridlock::core::FileColorHighlightService::subtleTintBackground(
              baseBg, accent, pal.isDark)));
        }
        parentItem->appendRow(folderNode);
        folderItems.insert(curRel, folderNode);
      }
      parentItem = folderNode;
    }

    auto* fileItem = new QStandardItem(parts.last());
    fileItem->setEditable(false);
    fileItem->setData(m.absPath, Qt::UserRole);
    fileItem->setToolTip(m.relPath);
    if (m_iconProvider) fileItem->setIcon(m_iconProvider->iconForName(parts.last(), false));
    if (FileIconProvider::isBuildArtifactFileName(parts.last())) fileItem->setForeground(mutedBrush);
    if (const QColor accent = hl.effectiveColorForPath(m.absPath); accent.isValid()) {
      fileItem->setBackground(QBrush(gridlock::core::FileColorHighlightService::subtleTintBackground(
          baseBg, accent, pal.isDark)));
    }
    parentItem->appendRow(fileItem);
  }

  if (m_treeView->model() != m_filteredFileModel) {
    m_treeView->setModel(m_filteredFileModel);
  }
  m_treeView->setRootIndex(QModelIndex());
  m_treeView->expandAll();
}

void ProjectExplorerWidget::filterSymbols(const QString& filterText) { populateSymbolsTable(filterText); }
void ProjectExplorerWidget::filterStrings(const QString& filterText) { populateStringsTable(filterText); }

}  // namespace gridlock::ui
