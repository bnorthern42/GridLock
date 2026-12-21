/**
 * @file ProjectExplorerActions.cpp
 * @brief Mode switching, filtering, theme styling, and filesystem CRUD operations for ProjectExplorerWidget.
 *
 * Implements FILES/SYMBOLS/STRINGS mode transitions, symbol/string activation,
 * live filter bar dispatch, ThemeManager reloadStyle(), workspace root resolution,
 * file/folder creation, renaming, deletion, build-file registration, and tree context menus.
 */

#include "ProjectExplorerWidget.hpp"
#include "../../../core/hpc/analysis/CaliperQueryParser.hpp"

#include <algorithm>

#include <QApplication>
#include <QBrush>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontInfo>
#include <QFontMetrics>
#include <QHash>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardItem>
#include <QtConcurrent/QtConcurrentRun>

#include "../../../core/FileColorHighlightService.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileColorHighlightUi.hpp"
#include "../../utils/FileDialogHelper.hpp"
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
  const QString low = dirName.toLower();
  return low == QLatin1String(".git") || low == QLatin1String("builddir") ||
         low == QLatin1String("build") || low == QLatin1String("node_modules") ||
         low == QLatin1String(".cache") || low == QLatin1String("__pycache__") ||
         low == QLatin1String(".venv") || low == QLatin1String("venv") ||
         low == QLatin1String(".svn") || low == QLatin1String(".hg") ||
         low == QLatin1String("cmakefiles");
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
  for (const auto& [relPath, absPath] : m_indexedFiles) {
    const int slash = relPath.lastIndexOf(QLatin1Char('/'));
    const QString fileName = (slash >= 0) ? relPath.mid(slash + 1) : relPath;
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

/** @brief Reloads font size, item padding, mode buttons, filter bar, and icon provider from theme settings. */
void ProjectExplorerWidget::reloadStyle() {
  QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  const QString style = s.value(QStringLiteral("appearance/file_tree_style"), QStringLiteral("Comfortable")).toString();

  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
  const qreal uiPt = gridlock::core::ThemeManager::uiFont().pointSizeF();
  const qreal codePt = gridlock::core::ThemeManager::codeFont().pointSizeF();
  const QString uiPtStr = QString::number(uiPt, 'g', 4);
  const QString codePtStr = QString::number(codePt, 'g', 4);

  int padding = 2;
  qreal treePt = uiPt;
  if (style == QLatin1String("Compact")) { padding = 1; }
  else if (style == QLatin1String("Large")) { padding = 4; treePt = uiPt + 1.0; }
  const QString treePtStr = QString::number(treePt, 'g', 4);

  if (m_iconProvider) m_iconProvider->refreshColorizeSetting();
  syncFileSystemModelThemeCache();
  const QString styleKey = QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
                               .arg(tm.activeThemeId(), style, uiStack, uiPtStr, codeStack, codePtStr)
                               .arg(m_iconProvider && m_iconProvider->isColorizeEnabledCached() ? 1 : 0);
  if (styleKey == m_lastStyleKey) {
    applyInlineCreateStyle();
    return;
  }
  m_lastStyleKey = styleKey;
  this->setStyleSheet(QStringLiteral(
      "#ProjectExplorerWidget::close-button, #ProjectExplorerWidget::float-button { icon-size: 14px; width: 20px; height: 20px; }"
      "#ProjectExplorerWidget::close-button:hover, #ProjectExplorerWidget::float-button:hover { background: %1; border-radius: 3px; }")
      .arg(pal.hoverHex));

  const int ctrlH = (std::max)(24, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 8);
  const QString btnStyle = QStringLiteral(
      "QPushButton { background-color: %1; color: %2; border: 1px solid %3; "
      "border-radius: 3px; padding: 2px 4px; font-family: %6; font-size: %7pt; font-weight: 600; min-height: %8px; }"
      "QPushButton:hover { background-color: %9; border: 1px solid %4; color: %2; }"
      "QPushButton:checked { background-color: %4; color: %5; border: 1px solid %4; }")
      .arg(pal.headerHex, pal.textHex, pal.borderHex, pal.accentHex, pal.accentTextHex, uiStack, uiPtStr)
      .arg(ctrlH - 4)
      .arg(pal.hoverHex);

  if (auto* modeBar = findChild<QWidget*>(QStringLiteral("projectModeBar"))) {
    modeBar->setStyleSheet(QStringLiteral("QWidget#projectModeBar { background-color: %1; border-bottom: 1px solid %2; } ").arg(pal.headerHex, pal.borderHex) + btnStyle);
  }
  for (QPushButton* btn : {m_filesModeBtn, m_symbolsModeBtn, m_stringsModeBtn}) {
    if (btn) btn->setStyleSheet(btnStyle);
  }
  if (auto* filesTop = findChild<QWidget*>(QStringLiteral("explorerFilesTopBar"))) {
    filesTop->setStyleSheet(QStringLiteral("QWidget#explorerFilesTopBar { background-color: %1; border-bottom: 1px solid %2; }").arg(pal.headerHex, pal.borderHex));
  }
  if (m_openFolderBtn) {
    m_openFolderBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: %1; color: %2; border: 1px solid %3; border-radius: 3px; "
        "padding: 2px 8px; font-family: %5; font-size: %6pt; font-weight: 600; min-height: %7px; }"
        "QPushButton:hover { background-color: %8; border: 1px solid %4; color: %2; }")
        .arg(pal.headerHex, pal.textHex, pal.borderHex, pal.accentHex, uiStack, uiPtStr)
        .arg(ctrlH - 4)
        .arg(pal.hoverHex));
  }
  if (m_collapseAllBtn) {
    QPixmap pix(32, 32); pix.setDevicePixelRatio(2.0); pix.fill(Qt::transparent);
    QPainter p(&pix); p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(pal.textHex), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(QPointF(4.0, 5.5), QPointF(8.0, 2.5)); p.drawLine(QPointF(8.0, 2.5), QPointF(12.0, 5.5));
    p.drawLine(QPointF(4.0, 10.5), QPointF(8.0, 7.5)); p.drawLine(QPointF(8.0, 7.5), QPointF(12.0, 10.5));
    p.drawLine(QPointF(3.5, 13.5), QPointF(12.5, 13.5));
    m_collapseAllBtn->setIcon(QIcon(pix));
    m_collapseAllBtn->setIconSize(QSize(14, 14));
    m_collapseAllBtn->setFixedSize(ctrlH, ctrlH);
    m_collapseAllBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: transparent; border: none; border-radius: 3px; }"
        "QPushButton:hover { background-color: %1; }").arg(pal.hoverHex));
  }

  const QString filterStyle = QStringLiteral(
      "QLineEdit { background-color: %1; color: %2; border: 1px solid %3; "
      "border-radius: 3px; padding: 1px 6px; font-family: %5; font-size: %6pt; }"
      "QLineEdit:focus { border: 1px solid %4; }").arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.accentHex, uiStack, uiPtStr);
  if (m_explorerFilterEdit) {
    m_explorerFilterEdit->setStyleSheet(filterStyle);
    if (QWidget* filterBar = m_explorerFilterEdit->parentWidget()) {
      if (filterBar->objectName().isEmpty()) {
        filterBar->setObjectName(QStringLiteral("explorerFilterBar"));
      }
      filterBar->setStyleSheet(
          QStringLiteral("QWidget#%1 { background-color: %2; border-bottom: 1px solid %3; }")
              .arg(filterBar->objectName(), pal.headerHex, pal.borderHex));
    }
  }
  applyInlineCreateStyle();

  const QString tableStyle = QStringLiteral(
      "QTableWidget { background-color: %1; color: %2; gridline-color: %3; border: none; "
      "font-family: %5; font-size: %6pt; }"
      "QHeaderView::section { font-family: %7; background-color: %4; color: %2; "
      "border: 1px solid %3; padding: 2px 4px; font-size: %8pt; font-weight: 600; }")
      .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.headerHex, codeStack, codePtStr, uiStack, uiPtStr);

  if (m_symbolsTable) {
    m_symbolsTable->setStyleSheet(tableStyle);
    populateSymbolsTable(isSymbolsMode() && m_explorerFilterEdit ? m_explorerFilterEdit->text() : QString());
  }
  if (m_stringsTable) {
    m_stringsTable->setStyleSheet(tableStyle);
    populateStringsTable(isStringsMode() && m_explorerFilterEdit ? m_explorerFilterEdit->text() : QString());
  }

  if (m_treeView) {
    QFont treeFont = gridlock::core::ThemeManager::uiFont(treePt);
    m_treeView->setFont(treeFont); m_treeView->setIconSize(QSize(16, 16));
    m_treeView->setStyleSheet(QStringLiteral(
        "QTreeView { font-family: %7; background-color: %3; color: %4; font-size: %2pt; border: none; } "
        "QTreeView::item { padding: %1px 4px; } "
        "QHeaderView::section { font-family: %7; background-color: %5; color: %4; "
        "border: 1px solid %6; padding: 2px 4px; font-size: %8pt; font-weight: 600; }")
        .arg(padding).arg(treePtStr, pal.canvasHex, pal.textHex, pal.headerHex, pal.borderHex, uiStack, uiPtStr));
  }
  if (m_treeView && m_treeView->viewport()) m_treeView->viewport()->update();
  if (m_filteredFileModel && m_treeView && m_treeView->model() == m_filteredFileModel && m_explorerFilterEdit) {
    applyExplorerFilter(m_explorerFilterEdit->text());
  }
}

void ProjectExplorerWidget::onOpenFolder() {
  const QString dir = FileDialogHelper::getExistingDirectory(this, QStringLiteral("Open Folder"), m_rootPath);
  if (!dir.isEmpty()) setRootPath(dir);
}

/** @brief Resolves any directory or `.toml` session path to its workspace directory and updates the FILES tree. */
void ProjectExplorerWidget::setRootPath(const QString& path) {
  cancelInlineCreate();
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) return;

  const QFileInfo rawInfo(trimmed);
  QDir dir = rawInfo.exists() ? (rawInfo.isDir() ? QDir(rawInfo.absoluteFilePath()) : rawInfo.dir())
                              : (rawInfo.fileName().endsWith(QStringLiteral(".toml"), Qt::CaseInsensitive)
                                     ? rawInfo.dir()
                                     : QDir(rawInfo.absoluteFilePath()));
  if (dir.dirName() == QStringLiteral(".gridlock")) dir.cdUp();

  const QFileInfo dirInfo(dir.absolutePath());
  const QString resolvedDir =
      !dirInfo.canonicalFilePath().isEmpty() ? dirInfo.canonicalFilePath() : QDir::cleanPath(dirInfo.absoluteFilePath());
  m_rootPath = resolvedDir;
  gridlock::core::FileColorHighlightService::instance().setProjectRoot(resolvedDir);
  ++m_indexGeneration;
  m_indexingInProgress = false;
  m_fileIndexDirty = true;

  if (m_fileSystemModel && m_treeView) {
    m_rootPathIndexed = true;
    m_fileSystemModel->setRootPath(QString());
    const QModelIndex rootIdx = m_fileSystemModel->setRootPath(resolvedDir);
    if (m_treeView->model() != m_fileSystemModel) {
      m_treeView->setModel(m_fileSystemModel);
      m_treeView->hideColumn(1);
      m_treeView->hideColumn(2);
      m_treeView->hideColumn(3);
    }
    m_treeView->setRootIndex(rootIdx.isValid() ? rootIdx : m_fileSystemModel->index(resolvedDir));
    m_treeView->clearSelection();
  }
  setSymbolsMode(false);
  emit workspaceRootChanged(resolvedDir);
}

void ProjectExplorerWidget::onDoubleClicked(const QModelIndex& index) {
  if (!index.isValid()) return;
  const QFileInfo info = fileInfoForIndex(index);
  if (info.isFile()) emit fileDoubleClicked(info.absoluteFilePath());
}

void ProjectExplorerWidget::onItemActivated(const QModelIndex& index) {
  if (!index.isValid()) return;
  const QFileInfo info = fileInfoForIndex(index);
  if (info.isFile()) {
    emit fileDoubleClicked(info.absoluteFilePath());
  } else if (info.isDir() && m_treeView && QApplication::mouseButtons() == Qt::NoButton) {
    m_treeView->setExpanded(index, !m_treeView->isExpanded(index));
  }
}

void ProjectExplorerWidget::refreshTreeViewPath(const QString& focusPath) {
  if (!m_fileSystemModel || !m_treeView) return;
  ++m_indexGeneration;
  m_indexingInProgress = false;
  m_fileIndexDirty = true;
  const QString root = !m_rootPath.isEmpty() ? m_rootPath : m_fileSystemModel->rootPath();
  m_rootPathIndexed = true;
  m_fileSystemModel->setRootPath(QString());
  const QModelIndex rootIdx = m_fileSystemModel->setRootPath(root);
  if (m_explorerFilterEdit && !m_explorerFilterEdit->text().trimmed().isEmpty() && !isSymbolsMode() && !isStringsMode()) {
    applyExplorerFilter(m_explorerFilterEdit->text());
    return;
  }
  if (m_treeView->model() != m_fileSystemModel) {
    m_treeView->setModel(m_fileSystemModel);
    m_treeView->hideColumn(1);
    m_treeView->hideColumn(2);
    m_treeView->hideColumn(3);
  }
  m_treeView->setRootIndex(rootIdx.isValid() ? rootIdx : m_fileSystemModel->index(root));
  if (!focusPath.isEmpty()) {
    const QModelIndex idx = m_fileSystemModel->index(focusPath);
    if (idx.isValid()) { m_treeView->expand(idx.parent()); m_treeView->setCurrentIndex(idx); }
  }
}

bool ProjectExplorerWidget::createNewFile(const QString& parentDir, const QString& fileName) {
  const QString cleanName = fileName.trimmed();
  if (cleanName.isEmpty() || QDir::isAbsolutePath(cleanName) ||
      cleanName.split(QRegularExpression(QStringLiteral("[/\\\\]")), Qt::SkipEmptyParts).contains(QStringLiteral(".."))) {
    return false;
  }
  const QString baseDir = parentDir.trimmed().isEmpty() ? (!m_rootPath.isEmpty() ? m_rootPath : QDir::currentPath()) : parentDir.trimmed();
  QDir rawBase(baseDir);
  if (!rawBase.exists() && !rawBase.mkpath(QStringLiteral("."))) return false;
  const QString canonBase = QFileInfo(rawBase.absolutePath()).canonicalFilePath();
  if (canonBase.isEmpty()) return false;
  const QString fullPath = QDir::cleanPath(QDir(canonBase).filePath(cleanName));
  if (!fullPath.startsWith(canonBase + QLatin1Char('/'))) return false;
  const QFileInfo targetInfo(fullPath);
  if (!targetInfo.dir().exists() && !targetInfo.dir().mkpath(QStringLiteral("."))) return false;
  const QString canonParent = QFileInfo(targetInfo.dir().absolutePath()).canonicalFilePath();
  if (canonParent.isEmpty() || (canonParent != canonBase && !canonParent.startsWith(canonBase + QLatin1Char('/')))) return false;

  QFile file(fullPath);
  if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Text)) return false;
  const QString ext = targetInfo.suffix().toLower();
  const QByteArray payload = (ext == QStringLiteral("hpp") || ext == QStringLiteral("hxx") ||
                              ext == QStringLiteral("hh") || ext == QStringLiteral("h"))
                                 ? QStringLiteral("#pragma once\n\n// %1\n").arg(targetInfo.fileName()).toUtf8()
                                 : QStringLiteral("#include <cstdint>\n\n// %1\n").arg(targetInfo.fileName()).toUtf8();
  const bool writeOk = (file.write(payload) == payload.size() && file.flush() && file.error() == QFileDevice::NoError);
  file.close();
  if (!writeOk) return false;
  refreshTreeViewPath(fullPath);
  emit fileCreated(fullPath);
  return true;
}

bool ProjectExplorerWidget::createNewFolder(const QString& parentDir, const QString& folderName) {
  const QString cleanName = folderName.trimmed();
  if (cleanName.isEmpty() || QDir::isAbsolutePath(cleanName) ||
      cleanName.split(QRegularExpression(QStringLiteral("[/\\\\]")), Qt::SkipEmptyParts).contains(QStringLiteral(".."))) {
    return false;
  }
  const QString baseDir = parentDir.trimmed().isEmpty() ? (!m_rootPath.isEmpty() ? m_rootPath : QDir::currentPath()) : parentDir.trimmed();
  QDir rawBase(baseDir);
  if (!rawBase.exists() && !rawBase.mkpath(QStringLiteral("."))) return false;
  const QString canonBase = QFileInfo(rawBase.absolutePath()).canonicalFilePath();
  if (canonBase.isEmpty()) return false;
  const QString fullPath = QDir::cleanPath(QDir(canonBase).filePath(cleanName));
  if (!fullPath.startsWith(canonBase + QLatin1Char('/'))) return false;
  if (!QDir(canonBase).mkpath(cleanName)) return false;
  const QString canonTarget = QFileInfo(fullPath).canonicalFilePath();
  if (canonTarget.isEmpty() || !canonTarget.startsWith(canonBase + QLatin1Char('/'))) return false;
  refreshTreeViewPath(fullPath);
  return true;
}

bool ProjectExplorerWidget::renameEntry(const QString& oldPath, const QString& newName) {
  const QString cleanName = newName.trimmed();
  const QFileInfo oldInfo(oldPath);
  if (!oldInfo.exists() || cleanName.isEmpty() || cleanName.contains(QLatin1Char('/')) || cleanName.contains(QStringLiteral(".."))) return false;
  const QString absOld = oldInfo.absoluteFilePath(), absNew = oldInfo.dir().filePath(cleanName);
  if (absOld == absNew) return true;
  if (!QDir().rename(absOld, absNew)) return false;
  refreshTreeViewPath(absNew);
  emit fileRenamed(absOld, absNew);
  return true;
}

bool ProjectExplorerWidget::deleteEntry(const QString& targetPath) {
  const QFileInfo info(targetPath);
  if (!info.exists()) return false;
  const QString absTarget = info.absoluteFilePath();
  if (!(info.isDir() ? QDir(absTarget).removeRecursively() : QFile::remove(absTarget))) return false;
  refreshTreeViewPath();
  emit fileDeleted(absTarget);
  return true;
}

bool ProjectExplorerWidget::registerSourceInBuildFile(const QString& buildFilePath, const QString& relativeSourcePath) {
  const QString cleanRel = relativeSourcePath.trimmed();
  if (cleanRel.isEmpty() || !QFileInfo::exists(buildFilePath)) return false;
  QFile bf(buildFilePath);
  if (!bf.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  QString content = QString::fromUtf8(bf.readAll());
  bf.close();
  if (content.contains(cleanRel)) return true;

  const bool isMeson = buildFilePath.endsWith(QStringLiteral("meson.build"), Qt::CaseInsensitive);
  const int closeParen = content.lastIndexOf(QLatin1Char(')'));
  if (closeParen > 0) {
    content.insert(closeParen, isMeson ? QStringLiteral("  '%1',\n").arg(cleanRel) : QStringLiteral("  %1\n").arg(cleanRel));
  } else {
    content += isMeson ? QStringLiteral("\n# Added source: '%1'\n").arg(cleanRel) : QStringLiteral("\n# Added source: %1\n").arg(cleanRel);
  }
  QSaveFile outBf(buildFilePath);
  if (!outBf.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
  const QByteArray payload = content.toUtf8();
  return outBf.write(payload) == payload.size() && outBf.commit();
}

QModelIndex ProjectExplorerWidget::modelIndexForFilePath(const QString& filePath) const {
  if (filePath.trimmed().isEmpty() || !m_treeView) return QModelIndex();
  const QFileInfo fi(filePath);
  const QString absPath = fi.exists() && !fi.canonicalFilePath().isEmpty()
                              ? fi.canonicalFilePath()
                              : fi.absoluteFilePath();
  if (m_filteredFileModel && m_treeView->model() == m_filteredFileModel) {
    QList<QStandardItem*> stack{m_filteredFileModel->invisibleRootItem()};
    while (!stack.isEmpty()) {
      QStandardItem* cur = stack.takeFirst();
      if (!cur) continue;
      for (int r = 0; r < cur->rowCount(); ++r) {
        QStandardItem* child = cur->child(r, 0);
        if (!child) continue;
        const QString itemPath = child->data(Qt::UserRole).toString();
        if (itemPath == absPath || QFileInfo(itemPath).canonicalFilePath() == absPath) {
          return child->index();
        }
        if (child->hasChildren()) stack.append(child);
      }
    }
    return QModelIndex();
  }
  return m_fileSystemModel ? m_fileSystemModel->index(absPath) : QModelIndex();
}

bool ProjectExplorerWidget::appendCaliContextMenuActions(QMenu* menu, const QString& filePath) {
  if (!menu || !core::CaliperQueryParser::isCaliFilePath(filePath)) {
    return false;
  }
  const QString cleaned = filePath.trimmed();
  QAction* openCaliAct = menu->addAction(tr("Open in Caliper Report (cali-query)"));
  openCaliAct->setObjectName(QStringLiteral("explorerOpenCaliperReportAction"));
  connect(openCaliAct, &QAction::triggered, this, [this, cleaned]() {
    emit openCaliperReportRequested(cleaned);
  });

  QAction* termCaliAct = menu->addAction(tr("Run cali-query in Terminal"));
  termCaliAct->setObjectName(QStringLiteral("explorerRunCaliQueryTerminalAction"));
  connect(termCaliAct, &QAction::triggered, this, [this, cleaned]() {
    emit runCaliQueryInTerminalRequested(cleaned);
  });
  menu->addSeparator();
  return true;
}

void ProjectExplorerWidget::populateTreeContextMenu(QMenu* menu, const QModelIndex& idx) {
  if (!menu) return;
  const QFileInfo selInfo = idx.isValid() ? fileInfoForIndex(idx) : QFileInfo(m_rootPath);
  const QString targetDir = selInfo.isDir() ? selInfo.absoluteFilePath() : selInfo.absolutePath();

  if (idx.isValid() && selInfo.isFile()) {
    const QString absFilePath = selInfo.absoluteFilePath();
    (void)appendCaliContextMenuActions(menu, absFilePath);
    QAction* openTabAct = menu->addAction(tr("Open in New Tab"));
    openTabAct->setObjectName(QStringLiteral("explorerOpenInNewTabAction"));
    QAction* splitRightAct = menu->addAction(tr("Split Right"));
    splitRightAct->setObjectName(QStringLiteral("explorerSplitRightAction"));
    QAction* splitDownAct = menu->addAction(tr("Split Down"));
    splitDownAct->setObjectName(QStringLiteral("explorerSplitDownAction"));
    menu->addSeparator();

    connect(openTabAct, &QAction::triggered, this, [this, absFilePath]() {
      emit openFileRequested(absFilePath);
    });
    connect(splitRightAct, &QAction::triggered, this, [this, absFilePath]() {
      emit splitFileRequested(absFilePath, Qt::Horizontal);
    });
    connect(splitDownAct, &QAction::triggered, this, [this, absFilePath]() {
      emit splitFileRequested(absFilePath, Qt::Vertical);
    });
  }

  QAction* newCppAct = menu->addAction(tr("New Source File (.cpp)"));
  newCppAct->setObjectName(QStringLiteral("explorerNewSourceFileAction"));
  QAction* newHppAct = menu->addAction(tr("New Header File (.hpp)"));
  newHppAct->setObjectName(QStringLiteral("explorerNewHeaderFileAction"));
  QAction* newFolderAct = menu->addAction(tr("New Folder"));
  newFolderAct->setObjectName(QStringLiteral("explorerNewFolderAction"));
  menu->addSeparator();
  QAction* renameAct = menu->addAction(tr("Rename...\tF2"));
  QAction* deleteAct = menu->addAction(tr("Delete..."));
  renameAct->setEnabled(idx.isValid());
  deleteAct->setEnabled(idx.isValid());

  connect(newCppAct, &QAction::triggered, this, [this, targetDir]() {
    beginInlineCreate(targetDir, InlineCreateKind::SourceFile);
  });
  connect(newHppAct, &QAction::triggered, this, [this, targetDir]() {
    beginInlineCreate(targetDir, InlineCreateKind::HeaderFile);
  });
  connect(newFolderAct, &QAction::triggered, this, [this, targetDir]() {
    beginInlineCreate(targetDir, InlineCreateKind::Folder);
  });
  connect(renameAct, &QAction::triggered, this, [this, selInfo]() {
    bool ok = false; const QString n = QInputDialog::getText(this, tr("Rename Entry"), tr("New name:"), QLineEdit::Normal, selInfo.fileName(), &ok);
    if (ok && !n.trimmed().isEmpty() && !renameEntry(selInfo.absoluteFilePath(), n.trimmed())) QMessageBox::warning(this, tr("Rename Failed"), tr("Could not rename '%1' to '%2'.").arg(selInfo.fileName(), n.trimmed()));
  });
  connect(deleteAct, &QAction::triggered, this, [this, selInfo]() {
    if (QMessageBox::question(this, tr("Delete Entry"), tr("Delete '%1' from disk?").arg(selInfo.fileName())) == QMessageBox::Yes && !deleteEntry(selInfo.absoluteFilePath())) {
      QMessageBox::warning(this, tr("Delete Failed"), tr("Could not delete '%1'.").arg(selInfo.fileName()));
    }
  });

  if (idx.isValid() && selInfo.exists()) {
    (void)populateHighlightColorMenu(menu, selInfo.absoluteFilePath(), this,
                                     [this](const QString& cfgPath) { emit openFileRequested(cfgPath); });
  }

  menu->addSeparator();
  QAction* showHiddenAct = menu->addAction(tr("Show Hidden Files"));
  showHiddenAct->setObjectName(QStringLiteral("projectExplorerShowHiddenAction"));
  showHiddenAct->setCheckable(true);
  showHiddenAct->setChecked(m_showHiddenFiles);
  connect(showHiddenAct, &QAction::toggled, this, [this](bool checked) {
    setShowHiddenFiles(checked);
  });
}

/** @brief Displays the interactive right-click CRUD context menu on the FILES tree view. */
void ProjectExplorerWidget::onTreeCustomContextMenu(const QPoint& pos) {
  if (!m_treeView || !m_fileSystemModel) return;
  const QModelIndex idx = m_treeView->indexAt(pos);
  QMenu menu(this);
  populateTreeContextMenu(&menu, idx);
  menu.exec(m_treeView->viewport()->mapToGlobal(pos));
}

}  // namespace gridlock::ui
