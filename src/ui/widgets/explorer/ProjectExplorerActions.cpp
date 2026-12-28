/**
 * @file ProjectExplorerActions.cpp
 * @brief Theme styling, workspace root resolution, filesystem CRUD operations, and tree context
 *        menus for ProjectExplorerWidget.
 *
 * Implements ThemeManager reloadStyle(), workspace root resolution, file/folder creation,
 * renaming, deletion, build-file registration, and tree context menus. Mode switching, indexing,
 * and fuzzy filtering live in ProjectExplorerFiltering.cpp.
 */

#include "ProjectExplorerWidget.hpp"
#include "../../../core/hpc/analysis/CaliperQueryParser.hpp"

#include <algorithm>

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QInputDialog>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardItem>
#include <QVBoxLayout>

#include "../../../core/FileColorHighlightService.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileColorHighlightUi.hpp"
#include "../../utils/FileDialogHelper.hpp"
#include "FileIconProvider.hpp"
#include "ProjectLanguageDetector.hpp"
#include "../../../core/plugins/PluginLanguagePackStores.hpp"

namespace gridlock::ui {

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
  if (dir.isEmpty()) return;
  if (receivers(SIGNAL(openFolderRequested(QString))) > 0) {
    emit openFolderRequested(dir);
  } else {
    setRootPath(dir);
  }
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
  const QByteArray payload = starterTemplateForFile(targetInfo);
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

namespace {

QString canonicalCleanDirPath(const QString& path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) return QString();
  const QFileInfo fi(trimmed);
  const QString resolved = fi.exists() && !fi.canonicalFilePath().isEmpty()
                               ? fi.canonicalFilePath()
                               : fi.absoluteFilePath();
  return QDir::cleanPath(QDir::fromNativeSeparators(resolved));
}

bool isWithinDirectory(const QString& candidatePath, const QString& dirPath) {
  if (candidatePath.isEmpty() || dirPath.isEmpty()) return false;
  if (candidatePath == dirPath) return true;
  const QString prefix = dirPath.endsWith(QLatin1Char('/')) ? dirPath : (dirPath + QLatin1Char('/'));
  return candidatePath.startsWith(prefix);
}

bool isSupportedRegistrationBuildFileName(const QString& fileName) {
  return fileName.compare(QStringLiteral("CMakeLists.txt"), Qt::CaseInsensitive) == 0 ||
         fileName.compare(QStringLiteral("meson.build"), Qt::CaseInsensitive) == 0;
}

}  // namespace

bool ProjectExplorerWidget::isCompilableBuildSourceFile(const QString& filePathOrName) {
  const QString trimmed = filePathOrName.trimmed();
  if (trimmed.isEmpty()) return false;
  const QFileInfo fi(trimmed);
  if (fi.exists() && fi.isDir()) return false;
  const QString ext = fi.suffix().toLower();
  static const QSet<QString> kCompilableExts = {
      QStringLiteral("c"),   QStringLiteral("cc"),  QStringLiteral("cpp"), QStringLiteral("cxx"),
      QStringLiteral("cu"),  QStringLiteral("hip"), QStringLiteral("f"),   QStringLiteral("for"),
      QStringLiteral("f77"), QStringLiteral("f90"), QStringLiteral("f95"), QStringLiteral("f03"),
      QStringLiteral("f08"), QStringLiteral("s"),   QStringLiteral("asm"),
  };
  return kCompilableExts.contains(ext);
}

QStringList ProjectExplorerWidget::discoverCandidateBuildFiles(const QString& sourceFilePath) const {
  QStringList candidates;
  const QString rootCanon = canonicalCleanDirPath(m_rootPath);
  if (rootCanon.isEmpty() || !QFileInfo(rootCanon).isDir()) return candidates;

  const QFileInfo srcInfo(sourceFilePath.trimmed());
  if (srcInfo.filePath().isEmpty()) return candidates;
  const QString startDir = canonicalCleanDirPath(srcInfo.isDir() ? srcInfo.absoluteFilePath() : srcInfo.absolutePath());
  if (!isWithinDirectory(startDir, rootCanon)) return candidates;

  QSet<QString> seen;
  QString curDir = startDir;
  for (int depth = 0; depth < 64 && isWithinDirectory(curDir, rootCanon); ++depth) {
    for (const QString& name : {QStringLiteral("CMakeLists.txt"), QStringLiteral("meson.build")}) {
      const QFileInfo bfInfo(QDir(curDir).filePath(name));
      if (bfInfo.exists() && bfInfo.isFile()) {
        const QString canonBf = canonicalCleanDirPath(bfInfo.absoluteFilePath());
        if (!canonBf.isEmpty() && !seen.contains(canonBf)) {
          seen.insert(canonBf);
          candidates.append(canonBf);
        }
      }
    }
    if (curDir == rootCanon) break;
    QDir parent(curDir);
    if (!parent.cdUp()) break;
    const QString nextDir = canonicalCleanDirPath(parent.absolutePath());
    if (nextDir.isEmpty() || nextDir == curDir) break;
    curDir = nextDir;
  }
  return candidates;
}

void ProjectExplorerWidget::setBuildFileRegistrationPrompter(
    std::function<bool(const QString& relSourcePath, const QString& buildFilePath)> prompter) {
  m_buildFileRegistrationPrompter = std::move(prompter);
}

void ProjectExplorerWidget::setBuildFileSelector(
    std::function<QString(const QStringList& candidateBuildFiles, const QString& sourceFilePath)> selector) {
  m_buildFileSelector = std::move(selector);
}

void ProjectExplorerWidget::setBuildFileModifiedChecker(std::function<bool(const QString& buildFilePath)> checker) {
  m_buildFileModifiedChecker = std::move(checker);
}

QString ProjectExplorerWidget::chooseBuildFileInteractively(const QStringList& candidates,
                                                            const QString& sourceFilePath) {
  if (candidates.isEmpty()) return QString();
  if (candidates.size() == 1) return candidates.first();
  if (m_buildFileSelector) {
    const QString picked = m_buildFileSelector(candidates, sourceFilePath);
    if (picked.isEmpty()) return QString();
    const QString pickedCanon = canonicalCleanDirPath(picked);
    for (const QString& c : candidates) {
      if (c == picked || canonicalCleanDirPath(c) == pickedCanon) return c;
    }
    return QString();
  }

  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  QDialog dlg(this);
  dlg.setObjectName(QStringLiteral("explorerBuildFilePickerDialog"));
  dlg.setWindowTitle(tr("Register Source in Build File"));
  dlg.setMinimumWidth(440);
  dlg.setStyleSheet(QStringLiteral(
      "QDialog#explorerBuildFilePickerDialog { background-color: %1; color: %2; }"
      "QDialog#explorerBuildFilePickerDialog QLabel { color: %2; }"
      "QDialog#explorerBuildFilePickerDialog QListWidget { background-color: %3; color: %2; "
      "border: 1px solid %4; padding: 4px; }"
      "QDialog#explorerBuildFilePickerDialog QListWidget::item:selected { background-color: %5; color: %2; }")
                        .arg(pal.surfaceHex, pal.textHex, pal.canvasHex, pal.borderHex, pal.accentHex));

  auto* layout = new QVBoxLayout(&dlg);
  auto* label = new QLabel(
      tr("Select which build file should register '%1':").arg(QFileInfo(sourceFilePath).fileName()), &dlg);
  label->setWordWrap(true);
  layout->addWidget(label);

  auto* list = new QListWidget(&dlg);
  list->setObjectName(QStringLiteral("explorerBuildFilePickerList"));
  list->setAccessibleName(tr("Target build file"));
  const QString rootCanon = canonicalCleanDirPath(m_rootPath);
  for (const QString& c : candidates) {
    const QString display =
        !rootCanon.isEmpty() && isWithinDirectory(c, rootCanon) ? QDir(rootCanon).relativeFilePath(c) : c;
    auto* item = new QListWidgetItem(display, list);
    item->setData(Qt::UserRole, c);
  }
  list->setCurrentRow(0);
  layout->addWidget(list, 1);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
  if (QPushButton* okBtn = buttons->button(QDialogButtonBox::Ok)) {
    okBtn->setText(tr("Add"));
    okBtn->setAccessibleName(tr("Add source file to selected build file"));
  }
  if (QPushButton* cancelBtn = buttons->button(QDialogButtonBox::Cancel)) {
    cancelBtn->setAccessibleName(tr("Cancel build file selection"));
  }
  connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  connect(list, &QListWidget::itemDoubleClicked, &dlg, &QDialog::accept);
  layout->addWidget(buttons);

  if (dlg.exec() != QDialog::Accepted) return QString();
  QListWidgetItem* current = list->currentItem();
  return current ? current->data(Qt::UserRole).toString() : QString();
}

bool ProjectExplorerWidget::triggerRegisterSourceInBuildFile(const QString& absSourceFilePath) {
  if (!isCompilableBuildSourceFile(absSourceFilePath)) return false;
  const QStringList candidates = discoverCandidateBuildFiles(absSourceFilePath);
  if (candidates.isEmpty()) return false;

  const QString chosenBuildFile = chooseBuildFileInteractively(candidates, absSourceFilePath);
  if (chosenBuildFile.isEmpty()) return false;

  const QString buildDir = canonicalCleanDirPath(QFileInfo(chosenBuildFile).absolutePath());
  const QString srcCanon = canonicalCleanDirPath(absSourceFilePath);
  const QString relPath = QDir::cleanPath(QDir::fromNativeSeparators(QDir(buildDir).relativeFilePath(srcCanon)));
  return registerSourceInBuildFile(chosenBuildFile, relPath);
}

void ProjectExplorerWidget::maybePromptRegisterNewSourceFile(const QString& absSourceFilePath) {
  if (!isCompilableBuildSourceFile(absSourceFilePath)) return;
  const QStringList candidates = discoverCandidateBuildFiles(absSourceFilePath);
  if (candidates.isEmpty()) return;

  const QString chosenBuildFile = candidates.first();
  const QString buildDir = canonicalCleanDirPath(QFileInfo(chosenBuildFile).absolutePath());
  const QString srcCanon = canonicalCleanDirPath(absSourceFilePath);
  const QString relPath = QDir::cleanPath(QDir::fromNativeSeparators(QDir(buildDir).relativeFilePath(srcCanon)));
  if (relPath.isEmpty()) return;

  bool accepted = false;
  if (m_buildFileRegistrationPrompter) {
    accepted = m_buildFileRegistrationPrompter(relPath, chosenBuildFile);
  } else {
    QMessageBox box(this);
    box.setObjectName(QStringLiteral("explorerRegisterBuildFilePrompt"));
    box.setWindowTitle(tr("Register Source in Build File"));
    box.setText(tr("Add '%1' to %2?").arg(relPath, QFileInfo(chosenBuildFile).fileName()));
    box.setInformativeText(tr("You can skip now and register it later from the Project Explorer context menu."));
    box.setIcon(QMessageBox::Question);
    QPushButton* addBtn = box.addButton(tr("Add"), QMessageBox::AcceptRole);
    addBtn->setObjectName(QStringLiteral("explorerRegisterBuildFileAddBtn"));
    addBtn->setAccessibleName(tr("Add source file to build file"));
    QPushButton* skipBtn = box.addButton(tr("Skip"), QMessageBox::RejectRole);
    skipBtn->setObjectName(QStringLiteral("explorerRegisterBuildFileSkipBtn"));
    skipBtn->setAccessibleName(tr("Skip build file registration"));
    box.setDefaultButton(addBtn);
    box.setEscapeButton(skipBtn);
    box.exec();
    accepted = (box.clickedButton() == addBtn);
  }
  if (!accepted) return;

  const QString targetBuildFile =
      (candidates.size() > 1 && !m_buildFileRegistrationPrompter)
          ? chooseBuildFileInteractively(candidates, absSourceFilePath)
          : chosenBuildFile;
  if (targetBuildFile.isEmpty()) return;
  const QString targetBuildDir = canonicalCleanDirPath(QFileInfo(targetBuildFile).absolutePath());
  const QString targetRel =
      QDir::cleanPath(QDir::fromNativeSeparators(QDir(targetBuildDir).relativeFilePath(srcCanon)));
  (void)registerSourceInBuildFile(targetBuildFile, targetRel);
}

bool ProjectExplorerWidget::registerSourceInBuildFile(const QString& buildFilePath, const QString& relativeSourcePath) {
  const QFileInfo bfInfo(buildFilePath.trimmed());
  if (!bfInfo.exists() || !bfInfo.isFile() || !isSupportedRegistrationBuildFileName(bfInfo.fileName())) {
    return false;
  }
  const QString absBuildFile = canonicalCleanDirPath(bfInfo.absoluteFilePath());
  const QString buildDirCanon = canonicalCleanDirPath(bfInfo.absolutePath());
  if (absBuildFile.isEmpty() || buildDirCanon.isEmpty()) return false;

  QString cleanRel = QDir::fromNativeSeparators(relativeSourcePath.trimmed());
  while (cleanRel.startsWith(QStringLiteral("./"))) {
    cleanRel.remove(0, 2);
  }
  if (cleanRel.isEmpty() || cleanRel.contains(QChar(0)) || cleanRel.contains(QLatin1Char('\n')) ||
      cleanRel.contains(QLatin1Char('\r')) || QDir::isAbsolutePath(cleanRel) ||
      cleanRel.startsWith(QLatin1Char('/')) || cleanRel.startsWith(QLatin1Char('~')) ||
      cleanRel.startsWith(QLatin1Char(':'))) {
    return false;
  }
  const QStringList segments = cleanRel.split(QLatin1Char('/'), Qt::KeepEmptyParts);
  for (const QString& seg : segments) {
    if (seg.isEmpty() || seg == QLatin1String(".") || seg == QLatin1String("..")) {
      return false;
    }
  }

  const QString lexicalTarget = QDir::cleanPath(QDir(buildDirCanon).filePath(cleanRel));
  if (!isWithinDirectory(lexicalTarget, buildDirCanon) || lexicalTarget == buildDirCanon) {
    return false;
  }

  // Verify existing file or nearest existing ancestor does not escape via symlinks.
  QString probe = lexicalTarget;
  while (!probe.isEmpty() && !QFileInfo::exists(probe)) {
    const QString parent = QFileInfo(probe).absolutePath();
    if (parent.isEmpty() || parent == probe) break;
    probe = parent;
  }
  if (QFileInfo::exists(probe)) {
    const QString probeCanon = canonicalCleanDirPath(probe);
    if (!isWithinDirectory(probeCanon, buildDirCanon)) {
      return false;
    }
    const QString rootCanon = canonicalCleanDirPath(m_rootPath);
    if (!rootCanon.isEmpty() && isWithinDirectory(buildDirCanon, rootCanon) &&
        !isWithinDirectory(probeCanon, rootCanon)) {
      return false;
    }
  }

  if (m_buildFileModifiedChecker && m_buildFileModifiedChecker(absBuildFile)) {
    emit buildFileRegistrationFeedback(
        false, tr("Error: Save unsaved changes in %1 before registering '%2'.").arg(bfInfo.fileName(), cleanRel));
    return false;
  }

  QFile bf(absBuildFile);
  if (!bf.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  QString content = QString::fromUtf8(bf.readAll());
  bf.close();

  const QRegularExpression existingEntryRx(QStringLiteral("(?<![A-Za-z0-9_./-])") +
                                           QRegularExpression::escape(cleanRel) +
                                           QStringLiteral("(?![A-Za-z0-9_./-])"));
  if (existingEntryRx.match(content).hasMatch()) {
    emit buildFileRegistrationFeedback(
        true, tr("'%1' is already registered in %2.").arg(cleanRel, bfInfo.fileName()));
    return true;
  }

  const bool isMeson = bfInfo.fileName().compare(QStringLiteral("meson.build"), Qt::CaseInsensitive) == 0;
  const int closeParen = content.lastIndexOf(QLatin1Char(')'));
  if (closeParen > 0) {
    content.insert(closeParen,
                   isMeson ? QStringLiteral("  '%1',\n").arg(cleanRel) : QStringLiteral("  %1\n").arg(cleanRel));
  } else {
    content += isMeson ? QStringLiteral("\n# Added source: '%1'\n").arg(cleanRel)
                       : QStringLiteral("\n# Added source: %1\n").arg(cleanRel);
  }
  QSaveFile outBf(absBuildFile);
  if (!outBf.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
  const QByteArray payload = content.toUtf8();
  if (outBf.write(payload) != payload.size() || !outBf.commit()) return false;
  emit buildFileSourceRegistered(absBuildFile, cleanRel);
  emit buildFileRegistrationFeedback(true, tr("Registered '%1' in %2.").arg(cleanRel, bfInfo.fileName()));
  return true;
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

    if (isCompilableBuildSourceFile(absFilePath)) {
      const QStringList candidateBuildFiles = discoverCandidateBuildFiles(absFilePath);
      if (!candidateBuildFiles.isEmpty()) {
        const QString regLabel = candidateBuildFiles.size() > 1 ? tr("Register in Build File...")
                                                                : tr("Register in Build File");
        QAction* regAct = menu->addAction(regLabel);
        regAct->setObjectName(QStringLiteral("explorerActionRegisterInBuildFile"));
        regAct->setToolTip(candidateBuildFiles.size() > 1
                               ? tr("Register '%1' in a workspace build file").arg(selInfo.fileName())
                               : tr("Add '%1' to %2").arg(selInfo.fileName(),
                                                          QFileInfo(candidateBuildFiles.first()).fileName()));
        connect(regAct, &QAction::triggered, this, [this, absFilePath]() {
          (void)triggerRegisterSourceInBuildFile(absFilePath);
        });
        menu->addSeparator();
      }
    }
  }

  const QString lowerName = selInfo.fileName().toLower();
  const bool isMakeOrAutotoolsFile =
      idx.isValid() && selInfo.isFile() &&
      (lowerName == QLatin1String("makefile") || lowerName == QLatin1String("gnumakefile") ||
       lowerName == QLatin1String("configure.ac") || lowerName == QLatin1String("configure.in") ||
       lowerName == QLatin1String("makefile.am") || lowerName == QLatin1String("makefile.in") ||
       lowerName == QLatin1String("config.status") || lowerName.endsWith(QLatin1String(".mk")));

  const ExplorerProjectLanguage detectedLang = detectDirectoryLanguage(targetDir, m_rootPath);
  auto addNewByLanguageSubmenu = [&](QMenu* parentMenu) {
    QMenu* langMenu = parentMenu->addMenu(tr("New Source File"));
    langMenu->setObjectName(QStringLiteral("explorerNewByLanguageMenu"));
    QAction* genericAct = langMenu->addAction(tr("New File..."));
    genericAct->setObjectName(QStringLiteral("explorerNewGenericFileAction"));
    connect(genericAct, &QAction::triggered, this, [this, targetDir]() {
      beginInlineCreate(targetDir, InlineCreateKind::SourceFile, QString());
    });
    langMenu->addSeparator();
    const struct LangChoice {
      QString label;
      QString objectName;
      InlineCreateKind kind;
      QString ext;
    } choices[] = {
        {tr("Odin (.odin)"), QStringLiteral("explorerNewOdinFileAction"), InlineCreateKind::SourceFile, QStringLiteral(".odin")},
        {tr("Zig (.zig)"), QStringLiteral("explorerNewZigFileAction"), InlineCreateKind::SourceFile, QStringLiteral(".zig")},
        {tr("Zig Package (.zon)"), QStringLiteral("explorerNewZonFileAction"), InlineCreateKind::SourceFile, QStringLiteral(".zon")},
        {tr("Rust (.rs)"), QStringLiteral("explorerNewRustFileAction"), InlineCreateKind::SourceFile, QStringLiteral(".rs")},
        {tr("Fortran (.f90)"), QStringLiteral("explorerNewFortranFileAction"), InlineCreateKind::SourceFile, QStringLiteral(".f90")},
        {tr("C Source (.c)"), QStringLiteral("explorerNewCFileAction"), InlineCreateKind::SourceFile, QStringLiteral(".c")},
        {tr("C Header (.h)"), QStringLiteral("explorerNewCHeaderFileAction"), InlineCreateKind::HeaderFile, QStringLiteral(".h")},
        {tr("C++ Source (.cpp)"), QStringLiteral("explorerNewCppFileAction"), InlineCreateKind::SourceFile, QStringLiteral(".cpp")},
        {tr("C++ Header (.hpp)"), QStringLiteral("explorerNewCppHeaderFileAction"), InlineCreateKind::HeaderFile, QStringLiteral(".hpp")},
    };
    for (const auto& c : choices) {
      QAction* act = langMenu->addAction(c.label);
      act->setObjectName(c.objectName);
      connect(act, &QAction::triggered, this, [this, targetDir, kind = c.kind, ext = c.ext]() {
        beginInlineCreate(targetDir, kind, ext);
      });
    }
    const auto pluginLangs =
        gridlock::core::plugins::PluginLanguageMetadataStore::instance().allMetadata();
    if (!pluginLangs.empty()) {
      langMenu->addSeparator();
      for (const auto& meta : pluginLangs) {
        if (meta.extensions.isEmpty()) continue;
        const QString extWithDot = QLatin1Char('.') + meta.extensions.first();
        QAction* act = langMenu->addAction(
            QStringLiteral("%1 (%2)").arg(meta.displayName, extWithDot));
        act->setObjectName(QStringLiteral("explorerNewPluginLang_%1_Action").arg(meta.languageId));
        connect(act, &QAction::triggered, this, [this, targetDir, extWithDot]() {
          beginInlineCreate(targetDir, InlineCreateKind::SourceFile, extWithDot);
        });
      }
    }
  };

  QString primaryLabel = tr("New File...");
  QString primaryExt;
  QString secondaryHeaderLabel;
  QString secondaryHeaderExt;
  switch (detectedLang) {
    case ExplorerProjectLanguage::Odin:
      primaryLabel = tr("New Odin File (.odin)");
      primaryExt = QStringLiteral(".odin");
      break;
    case ExplorerProjectLanguage::Zig:
      primaryLabel = tr("New Zig File (.zig)");
      primaryExt = QStringLiteral(".zig");
      break;
    case ExplorerProjectLanguage::Rust:
      primaryLabel = tr("New Rust File (.rs)");
      primaryExt = QStringLiteral(".rs");
      break;
    case ExplorerProjectLanguage::Fortran:
      primaryLabel = tr("New Fortran File (.f90)");
      primaryExt = QStringLiteral(".f90");
      break;
    case ExplorerProjectLanguage::C:
      primaryLabel = tr("New C File (.c)");
      primaryExt = QStringLiteral(".c");
      secondaryHeaderLabel = tr("New Header File (.h)");
      secondaryHeaderExt = QStringLiteral(".h");
      break;
    case ExplorerProjectLanguage::Cpp:
      primaryLabel = tr("New Source File (.cpp)");
      primaryExt = QStringLiteral(".cpp");
      secondaryHeaderLabel = tr("New Header File (.hpp)");
      secondaryHeaderExt = QStringLiteral(".hpp");
      break;
    case ExplorerProjectLanguage::Unknown:
    default: {
      const DetectedProjectLanguage pluginDetected =
          detectDirectoryLanguageInfo(targetDir, m_rootPath);
      if (!pluginDetected.languageId.isEmpty() && !pluginDetected.primaryExtension.isEmpty()) {
        primaryExt = QLatin1Char('.') + pluginDetected.primaryExtension;
        primaryLabel = tr("New %1 File (%2)").arg(pluginDetected.displayName, primaryExt);
      }
      break;
    }
  }

  QAction* newPrimaryAct = menu->addAction(primaryLabel);
  newPrimaryAct->setObjectName(QStringLiteral("explorerNewSourceFileAction"));
  connect(newPrimaryAct, &QAction::triggered, this, [this, targetDir, primaryExt]() {
    beginInlineCreate(targetDir, InlineCreateKind::SourceFile, primaryExt);
  });

  const bool hasSecondaryHeader = !secondaryHeaderLabel.isEmpty();
  if (hasSecondaryHeader) {
    QAction* newHdrAct = menu->addAction(secondaryHeaderLabel);
    newHdrAct->setObjectName(QStringLiteral("explorerNewHeaderFileAction"));
    connect(newHdrAct, &QAction::triggered, this, [this, targetDir, secondaryHeaderExt]() {
      beginInlineCreate(targetDir, InlineCreateKind::HeaderFile, secondaryHeaderExt);
    });
  } else {
    addNewByLanguageSubmenu(menu);
  }

  QAction* newFolderAct = menu->addAction(tr("New Folder"));
  newFolderAct->setObjectName(QStringLiteral("explorerNewFolderAction"));
  menu->addSeparator();
  QAction* renameAct = menu->addAction(tr("Rename...\tF2"));
  QAction* deleteAct = menu->addAction(tr("Delete..."));
  renameAct->setEnabled(idx.isValid());
  deleteAct->setEnabled(idx.isValid());
  if (hasSecondaryHeader) {
    menu->addSeparator();
    addNewByLanguageSubmenu(menu);
  }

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
  if (isMakeOrAutotoolsFile) {
    const QString absBuildFile = selInfo.absoluteFilePath();
    menu->addSeparator();
    QAction* makeAutoAct = menu->addAction(tr("Make && Autotools Project..."));
    makeAutoAct->setObjectName(QStringLiteral("explorerMakeAutotoolsAction"));
    connect(makeAutoAct, &QAction::triggered, this, [this, absBuildFile]() {
      emit makeAutotoolsProjectRequested(absBuildFile);
    });
  }
  const QString selFileName = selInfo.fileName();
  const QString selExtLower = selInfo.suffix().toLower();
  const bool isRustOdinZigProjectFile =
      idx.isValid() && selInfo.exists() &&
      (selFileName == QLatin1String("Cargo.toml") || selFileName == QLatin1String("rust-toolchain.toml") ||
       selFileName == QLatin1String("rust-toolchain") || selFileName == QLatin1String("ols.json") ||
       selFileName == QLatin1String("build.zig") || selFileName == QLatin1String("build.zig.zon") ||
       selExtLower == QLatin1String("rs") || selExtLower == QLatin1String("odin") ||
       selExtLower == QLatin1String("zig"));
  if (isRustOdinZigProjectFile) {
    const QString absPolyFile = selInfo.absoluteFilePath();
    menu->addSeparator();
    QAction* polyAct = menu->addAction(tr("Rust, Odin && Zig Project..."));
    polyAct->setObjectName(QStringLiteral("explorerRustOdinZigAction"));
    connect(polyAct, &QAction::triggered, this, [this, absPolyFile]() {
      emit rustOdinZigProjectRequested(absPolyFile);
    });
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
