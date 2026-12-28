/**
 * @file ProjectExplorerWidget.cpp
 * @brief Dock UI construction, symbol/string table models, and fixture seeding for ProjectExplorerWidget.
 *
 * Implements the tri-mode explorer layout (`FILES | SYMBOLS | STRINGS`), custom
 * ExplorerFileSystemModel, sortable numeric address/size table items, and symbol/string
 * table population.
 */

#include "ProjectExplorerWidget.hpp"
#include "ProjectLanguageDetector.hpp"

#include <QAbstractItemView>
#include <QBrush>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPalette>
#include <QPointer>
#include <QScrollBar>
#include <QShortcut>
#include <QTableWidgetItem>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include "../../../core/FileColorHighlightService.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "FileIconProvider.hpp"
#include "QtAwesome.h"

namespace gridlock::ui {

namespace {
/** @brief Container widget providing flexible layout size hints for docking. */
class FlexibleDockContent : public QWidget {
public:
    using QWidget::QWidget;
    QSize sizeHint() const override { return QSize(260, 500); }
    QSize minimumSizeHint() const override { return QSize(150, 120); }
};

/** @brief QTableWidgetItem sorting by numeric Qt::UserRole (hex addresses / sizes) when present. */
class NumericSortTableItem : public QTableWidgetItem {
public:
    using QTableWidgetItem::QTableWidgetItem;
    bool operator<(const QTableWidgetItem& other) const override {
        const QVariant a = data(Qt::UserRole), b = other.data(Qt::UserRole);
        if (a.isValid() && b.isValid() && a.canConvert<qulonglong>() && b.canConvert<qulonglong>()) {
            return a.toULongLong() < b.toULongLong();
        }
        return QTableWidgetItem::operator<(other);
    }
};
class EmptyHintTableWidget final : public QTableWidget {
public:
  explicit EmptyHintTableWidget(QString emptyHint, QWidget* parent = nullptr)
      : QTableWidget(0, 3, parent), m_emptyHint(std::move(emptyHint)) {}

protected:
  void paintEvent(QPaintEvent* event) override {
    QTableWidget::paintEvent(event);
    if (rowCount() > 0 || !viewport()) return;
    QPainter p(viewport());
    const auto pal = gridlock::core::ThemeManager::activePalette();
    p.setPen(QColor(pal.mutedTextHex));
    p.setFont(gridlock::core::ThemeManager::uiFont());
    p.drawText(viewport()->rect().adjusted(12, 12, -12, -12), Qt::AlignCenter | Qt::TextWordWrap, m_emptyHint);
  }

private:
  QString m_emptyHint;
};

class ExplorerFileSystemModel final : public QFileSystemModel {
public:
  using QFileSystemModel::QFileSystemModel;

  void updateThemeCache(const QColor& canvasBg, const QColor& textColor, bool isDark) {
    m_canvasBg = canvasBg;
    QColor muted = textColor;
    muted.setAlpha(128);
    m_mutedBrush = QBrush(muted);
    m_isDark = isDark;
  }

  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override {
    if (!index.isValid()) return QFileSystemModel::data(index, role);
    if (role == Qt::BackgroundRole) {
      const auto& hl = gridlock::core::FileColorHighlightService::instance();
      if (hl.isEnabled()) {
        const QColor accent = hl.effectiveColorForPath(filePath(index));
        if (accent.isValid()) {
          return QBrush(gridlock::core::FileColorHighlightService::subtleTintBackground(
              m_canvasBg, accent, m_isDark));
        }
      }
      return {};
    }
    if (role == Qt::ForegroundRole) {
      const QString name = fileName(index);
      if (FileIconProvider::isBuildArtifactFileName(name) && !isDir(index)) {
        return m_mutedBrush;
      }
      return {};
    }
    return QFileSystemModel::data(index, role);
  }

private:
  QColor m_canvasBg{30, 30, 46};
  QBrush m_mutedBrush{QColor(180, 180, 190, 128)};
  bool m_isDark = true;
};

}  // namespace

/** @brief Constructs a new ProjectExplorerWidget dock panel. */
ProjectExplorerWidget::ProjectExplorerWidget(QWidget* parent)
    : QDockWidget("Project / Files", parent) {
  m_iconProvider = nullptr;
  auto* content = new FlexibleDockContent(this);
  auto* mainLayout = new QVBoxLayout(content);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(0);

  auto* modeBar = new QWidget(content);
  modeBar->setObjectName("projectModeBar");
  auto* modeLayout = new QHBoxLayout(modeBar);
  modeLayout->setContentsMargins(4, 3, 4, 3);
  modeLayout->setSpacing(3);

  m_filesModeBtn = new QPushButton(tr("Files"), modeBar);
  m_filesModeBtn->setObjectName("explorerFilesModeBtn");
  m_filesModeBtn->setToolTip(tr("Project Files"));
  m_filesModeBtn->setCheckable(true);
  m_filesModeBtn->setChecked(true);

  m_symbolsModeBtn = new QPushButton(tr("Symbols"), modeBar);
  m_symbolsModeBtn->setObjectName("explorerSymbolsModeBtn");
  m_symbolsModeBtn->setToolTip(tr("Binary Symbols"));
  m_symbolsModeBtn->setCheckable(true);
  m_symbolsModeBtn->setChecked(false);

  m_stringsModeBtn = new QPushButton(tr("Strings"), modeBar);
  m_stringsModeBtn->setObjectName("explorerStringsModeBtn");
  m_stringsModeBtn->setToolTip(tr("Binary Strings"));
  m_stringsModeBtn->setCheckable(true);
  m_stringsModeBtn->setChecked(false);

  modeLayout->addWidget(m_filesModeBtn, 1);
  modeLayout->addWidget(m_symbolsModeBtn, 1);
  modeLayout->addWidget(m_stringsModeBtn, 1);
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
  m_playgroundModeBtn = new QPushButton(QStringLiteral("PLAYGROUND"), modeBar);
  m_playgroundModeBtn->setObjectName(QStringLiteral("explorerPlaygroundModeBtn"));
  m_playgroundModeBtn->setToolTip(tr("Plugin Playground"));
  m_playgroundModeBtn->setCheckable(true);
  m_playgroundModeBtn->setChecked(false);
  modeLayout->addWidget(m_playgroundModeBtn, 1);
  connect(m_playgroundModeBtn, &QPushButton::clicked, this, [this]() { setPlaygroundMode(true); });
#endif
  mainLayout->addWidget(modeBar);

  auto* explorerFilterBar = new QWidget(content);
  explorerFilterBar->setObjectName(QStringLiteral("explorerFilterBar"));
  auto* explorerFilterLayout = new QHBoxLayout(explorerFilterBar);
  explorerFilterLayout->setContentsMargins(4, 3, 4, 3);
  explorerFilterLayout->setSpacing(2);
  m_explorerFilterEdit = new QLineEdit(explorerFilterBar);
  m_explorerFilterEdit->setObjectName(QStringLiteral("explorerFilterEdit"));
  m_explorerFilterEdit->setAccessibleName(tr("Filter project files"));
  m_explorerFilterEdit->setPlaceholderText(tr("Filter files..."));
  m_explorerFilterEdit->setClearButtonEnabled(true);
  explorerFilterLayout->addWidget(m_explorerFilterEdit);
  mainLayout->addWidget(explorerFilterBar);

  m_stack = new QStackedWidget(content);

  auto* filesPage = new QWidget(m_stack);
  auto* filesLayout = new QVBoxLayout(filesPage);
  filesLayout->setContentsMargins(0, 0, 0, 0);
  filesLayout->setSpacing(0);

  auto* topBar = new QWidget(filesPage);
  topBar->setObjectName(QStringLiteral("explorerFilesTopBar"));
  auto* topLayout = new QHBoxLayout(topBar);
  topLayout->setContentsMargins(4, 3, 4, 3);
  topLayout->setSpacing(4);

  m_openFolderBtn = new QPushButton(tr("Open Folder"), topBar);
  m_openFolderBtn->setToolTip(tr("Open Workspace Folder"));
  m_collapseAllBtn = new QPushButton(topBar);
  m_collapseAllBtn->setObjectName(QStringLiteral("explorerCollapseAllBtn"));
  m_collapseAllBtn->setToolTip(tr("Collapse All Folders"));
  m_collapseAllBtn->setFlat(true);

  topLayout->addWidget(m_openFolderBtn);
  topLayout->addStretch();
  topLayout->addWidget(m_collapseAllBtn);
  filesLayout->addWidget(topBar);

  m_treeView = new QTreeView(filesPage);
  m_treeView->setObjectName(QStringLiteral("projectFileTreeView"));
  m_treeView->setAccessibleName(tr("Project file tree"));
  m_treeView->setFrameShape(QFrame::NoFrame);
  m_treeView->setAlternatingRowColors(true);
  m_treeView->setUniformRowHeights(true);
  m_treeView->setAnimated(false);
  m_treeView->setHeaderHidden(false);
  m_treeView->header()->setVisible(true);
  m_treeView->header()->setMinimumSectionSize(48);
  m_treeView->header()->setStretchLastSection(true);
  m_treeView->setContextMenuPolicy(Qt::CustomContextMenu);

  const QFileInfo cwdInfo(QDir::currentPath());
  m_rootPath = cwdInfo.exists() && !cwdInfo.canonicalFilePath().isEmpty()
                   ? QDir::cleanPath(cwdInfo.canonicalFilePath())
                   : QDir::cleanPath(QDir::currentPath());
  if (!m_rootPath.isEmpty() && m_rootPath != QStringLiteral("/") && QFileInfo(m_rootPath).isDir()) {
    auto& hl = gridlock::core::FileColorHighlightService::instance();
    const QString existingRoot = hl.projectRoot();
    if (existingRoot.isEmpty() || !QFileInfo(existingRoot).isDir()) {
      hl.setProjectRoot(m_rootPath);
    }
  }
  m_showHiddenFiles = gridlock::core::ConfigManager::instance().showHiddenFiles();
  auto* fsModel = new ExplorerFileSystemModel(this);
  m_fileSystemModel = fsModel;
  syncFileSystemModelThemeCache();
  QDir::Filters fsFilters = QDir::NoDotAndDotDot | QDir::AllDirs | QDir::Files;
  if (m_showHiddenFiles) fsFilters |= QDir::Hidden;
  m_fileSystemModel->setFilter(fsFilters);
  m_filteredFileModel = new QStandardItemModel(this);
  m_filteredFileModel->setHorizontalHeaderLabels({QStringLiteral("Name")});
  m_fileIndexDirty = true;

  m_iconProvider = new FileIconProvider();
  m_fileSystemModel->setIconProvider(m_iconProvider);
  m_treeView->setIconSize(QSize(16, 16));
  m_treeView->setModel(m_fileSystemModel);
  m_treeView->header()->setSectionResizeMode(0, QHeaderView::Stretch);

  m_treeView->hideColumn(1);
  m_treeView->hideColumn(2);
  m_treeView->hideColumn(3);

  filesLayout->addWidget(m_treeView, 1);
  m_stack->addWidget(filesPage);

  auto* symbolsPage = new QWidget(m_stack);
  auto* symbolsLayout = new QVBoxLayout(symbolsPage);
  symbolsLayout->setContentsMargins(0, 0, 0, 0);
  symbolsLayout->setSpacing(0);
  m_symbolsTable = new EmptyHintTableWidget(tr("No symbols loaded.\nOpen or build a binary target to inspect symbols."), symbolsPage);
  configureSortableTable(m_symbolsTable, QStringLiteral("symbolsTable"), {QStringLiteral("SYMBOL"), QStringLiteral("ADDRESS"), QStringLiteral("SIZE")}, {130, 88, 56});
  m_symbolsTable->setAccessibleName(tr("Binary symbols"));
  symbolsLayout->addWidget(m_symbolsTable, 1);
  m_stack->addWidget(symbolsPage);

  auto* stringsPage = new QWidget(m_stack);
  auto* stringsLayout = new QVBoxLayout(stringsPage);
  stringsLayout->setContentsMargins(0, 0, 0, 0);
  stringsLayout->setSpacing(0);
  m_stringsTable = new EmptyHintTableWidget(tr("No strings loaded.\nOpen or build a binary target to inspect strings."), stringsPage);
  configureSortableTable(m_stringsTable, QStringLiteral("stringsTable"), {QStringLiteral("ADDRESS"), QStringLiteral("SECTION"), QStringLiteral("STRING")}, {88, 68, 120});
  m_stringsTable->setAccessibleName(tr("Binary strings"));
  stringsLayout->addWidget(m_stringsTable, 1);
  m_stack->addWidget(stringsPage);

  mainLayout->addWidget(m_stack, 1);
  content->setMinimumWidth(150); content->setMaximumWidth(QWIDGETSIZE_MAX); content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setWidget(content);
  setMinimumWidth(150); setMaximumWidth(QWIDGETSIZE_MAX); setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

  connect(m_filesModeBtn, &QPushButton::clicked, this, [this]() { setSymbolsMode(false); });
  connect(m_symbolsModeBtn, &QPushButton::clicked, this, [this]() { setSymbolsMode(true); });
  connect(m_stringsModeBtn, &QPushButton::clicked, this, [this]() { setStringsMode(true); });
  connect(m_explorerFilterEdit, &QLineEdit::textChanged, this, &ProjectExplorerWidget::applyExplorerFilter);

  auto onSymbolActivated = [this](int row, int /*col*/) {
    if (auto* symItem = m_symbolsTable->item(row, 0)) emit symbolAddressSelected(symItem->data(Qt::UserRole).toULongLong(), symItem->text());
  };
  connect(m_symbolsTable, &QTableWidget::cellActivated, this, onSymbolActivated);

  auto onStringActivated = [this](int row, int /*col*/) {
    auto* addrItem = m_stringsTable->item(row, 0); auto* strItem = m_stringsTable->item(row, 2);
    if (addrItem && strItem) emit symbolAddressSelected(addrItem->data(Qt::UserRole).toULongLong(), strItem->text());
  };
  connect(m_stringsTable, &QTableWidget::cellActivated, this, onStringActivated);

  connect(m_openFolderBtn, &QPushButton::clicked, this, &ProjectExplorerWidget::onOpenFolder);
  connect(m_collapseAllBtn, &QPushButton::clicked, m_treeView, &QTreeView::collapseAll);
  connect(m_treeView, &QTreeView::activated, this, &ProjectExplorerWidget::onItemActivated);
  connect(m_treeView, &QTreeView::customContextMenuRequested, this, &ProjectExplorerWidget::onTreeCustomContextMenu);

  auto* renameShortcut = new QShortcut(QKeySequence(Qt::Key_F2), m_treeView);
  renameShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(renameShortcut, &QShortcut::activated, this, [this]() {
    const QModelIndex idx = m_treeView->currentIndex();
    const QFileInfo fi = fileInfoForIndex(idx);
    if (!fi.exists()) return;
    bool ok = false;
    const QString newName = QInputDialog::getText(this, tr("Rename Entry"), tr("New name:"), QLineEdit::Normal, fi.fileName(), &ok);
    if (ok && !newName.trimmed().isEmpty() && !renameEntry(fi.absoluteFilePath(), newName.trimmed())) {
      QMessageBox::warning(this, tr("Rename Failed"), tr("Could not rename '%1' to '%2'.").arg(fi.fileName(), newName.trimmed()));
    }
  });

  this->setObjectName("ProjectExplorerWidget");
  QFont titleFont = font();
  titleFont.setPointSizeF(9.0);
  titleFont.setWeight(QFont::Bold);
  setMinimumWidth((std::max)(150, QFontMetrics(titleFont).horizontalAdvance(QStringLiteral("PROJECT / FILES")) + 56));

  setBinaryTabsVisible(false);
  setSymbolsMode(false);
  reloadStyle();

  connect(&gridlock::core::managers::ThemeManager::instance(), &gridlock::core::managers::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });
  connect(&gridlock::core::FileColorHighlightService::instance(),
          &gridlock::core::FileColorHighlightService::colorsChanged,
          this, [this]() {
            if (m_filteredFileModel && m_treeView && m_treeView->model() == m_filteredFileModel) {
              const auto& hl = gridlock::core::FileColorHighlightService::instance();
              const auto pal = gridlock::core::ThemeManager::activePalette();
              const QColor baseBg(pal.canvasHex);
              QList<QStandardItem*> stack{m_filteredFileModel->invisibleRootItem()};
              while (!stack.isEmpty()) {
                QStandardItem* cur = stack.takeFirst();
                if (!cur) continue;
                for (int r = 0; r < cur->rowCount(); ++r) {
                  QStandardItem* child = cur->child(r, 0);
                  if (!child) continue;
                  const QColor accent = hl.effectiveColorForPath(child->data(Qt::UserRole).toString());
                  if (accent.isValid()) {
                    child->setBackground(QBrush(gridlock::core::FileColorHighlightService::subtleTintBackground(
                        baseBg, accent, pal.isDark)));
                  } else {
                    child->setData(QVariant(), Qt::BackgroundRole);
                  }
                  if (child->hasChildren()) stack.append(child);
                }
              }
            }
            if (m_treeView && m_treeView->viewport()) m_treeView->viewport()->update();
          });

  // Defer initial QFileSystemModel directory indexing until after MainWindow::show() paints the shell.
  const QPointer<ProjectExplorerWidget> self(this);
  QTimer::singleShot(0, this, [self]() {
    if (!self || self->m_rootPathIndexed || !self->m_fileSystemModel || !self->m_treeView) return;
    self->m_rootPathIndexed = true;
    const QModelIndex rootIdx = self->m_fileSystemModel->setRootPath(self->m_rootPath);
    if (self && self->m_treeView && self->m_treeView->model() == self->m_fileSystemModel && rootIdx.isValid()) {
      self->m_treeView->setRootIndex(rootIdx);
    }
  });
}

ProjectExplorerWidget::~ProjectExplorerWidget() {
  cancelInlineCreate();
  ++m_indexGeneration;
  m_indexingInProgress = false;
  if (m_treeView) m_treeView->setModel(nullptr);
  if (m_fileSystemModel) {
    // Delete QFileSystemModel before m_iconProvider without calling setIconProvider(nullptr),
    // which dereferences null in Qt 6.4 (Debian Bookworm).
    delete m_fileSystemModel;
    m_fileSystemModel = nullptr;
  }
  delete m_iconProvider;
  m_iconProvider = nullptr;
}

void ProjectExplorerWidget::syncFileSystemModelThemeCache() {
  if (auto* fsModel = dynamic_cast<ExplorerFileSystemModel*>(m_fileSystemModel)) {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    fsModel->updateThemeCache(QColor(pal.canvasHex), QColor(pal.textHex), pal.isDark);
  }
}

void ProjectExplorerWidget::seedDefaultSymbols() {
  m_symbols = {
      {QStringLiteral("_start"), 0x00401000ULL, 32},
      {QStringLiteral("MPI_Init@plt"), 0x00401050ULL, 16},
      {QStringLiteral("MPI_Finalize@plt"), 0x00401060ULL, 16},
      {QStringLiteral("sym.main"), 0x00401120ULL, 58},
      {QStringLiteral("sym.init_deeply_nested"), 0x00401142ULL, 38},
      {QStringLiteral("sym.rank_coordinator"), 0x00401168ULL, 64},
  };
  populateSymbolsTable(isSymbolsMode() && m_explorerFilterEdit ? m_explorerFilterEdit->text() : QString());
}

void ProjectExplorerWidget::seedDefaultStrings() {
  m_strings = {
      {0x00402000ULL, QStringLiteral(".rodata"), QStringLiteral("MPI_COMM_WORLD")},
      {0x00402010ULL, QStringLiteral(".rodata"), QStringLiteral("DeeplyNested rank=%d id=%d")},
      {0x00402030ULL, QStringLiteral(".rodata"), QStringLiteral("gridlock_rank_sync_barrier")},
      {0x00402050ULL, QStringLiteral(".dynstr"), QStringLiteral("libmpi.so.40")},
      {0x00402060ULL, QStringLiteral(".dynstr"), QStringLiteral("GLIBC_2.38")},
  };
  populateStringsTable(isStringsMode() && m_explorerFilterEdit ? m_explorerFilterEdit->text() : QString());
}

void ProjectExplorerWidget::setSymbols(const std::vector<SymbolEntry>& symbols) {
  m_symbols = symbols;
  populateSymbolsTable(isSymbolsMode() && m_explorerFilterEdit ? m_explorerFilterEdit->text() : QString());
}

void ProjectExplorerWidget::setStrings(const std::vector<StringEntry>& strings) {
  m_strings = strings;
  populateStringsTable(isStringsMode() && m_explorerFilterEdit ? m_explorerFilterEdit->text() : QString());
}

/** @brief Populates the symbols QTableWidget, applying an optional substring filter. */
void ProjectExplorerWidget::populateSymbolsTable(const QString& filterText) {
  if (!m_symbolsTable) return;
  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const bool isDark = pal.isDark;
  QPalette symPal = m_symbolsTable->palette();
  symPal.setColor(QPalette::Base, QColor(pal.canvasHex));
  symPal.setColor(QPalette::Text, QColor(pal.textHex));
  m_symbolsTable->setPalette(symPal);

  const bool wasSorting = m_symbolsTable->isSortingEnabled();
  m_symbolsTable->setSortingEnabled(false);
  const QString query = filterText.trimmed();
  m_symbolsTable->setRowCount(0);

  for (const auto& entry : m_symbols) {
    const QString addrStr = QStringLiteral("0x%1").arg(entry.address, 8, 16, QChar('0'));
    if (!query.isEmpty() && fuzzyMatchScore(query, entry.name) < 0 &&
        fuzzyMatchScore(query, addrStr) < 0) {
      continue;
    }

    const int row = m_symbolsTable->rowCount();
    m_symbolsTable->insertRow(row);

    const QString symTip = QStringLiteral("%1 @ %2 (%3 bytes)")
                               .arg(entry.name, addrStr)
                               .arg(entry.size);
    auto* nameItem = new QTableWidgetItem(entry.name);
    nameItem->setForeground(isDark ? QColor("#dcdcaa") : QColor("#953800"));
    nameItem->setToolTip(symTip);
    nameItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    auto* addrItem = new NumericSortTableItem(addrStr);
    addrItem->setForeground(isDark ? QColor("#4ec9b0") : QColor("#0550ae"));
    addrItem->setToolTip(symTip);
    addrItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    auto* sizeItem = new NumericSortTableItem(QString::number(entry.size));
    sizeItem->setForeground(isDark ? QColor("#b5cea8") : QColor("#116329"));
    sizeItem->setToolTip(symTip);
    sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    sizeItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.size));

    m_symbolsTable->setItem(row, 0, nameItem);
    m_symbolsTable->setItem(row, 1, addrItem);
    m_symbolsTable->setItem(row, 2, sizeItem);
  }

  m_symbolsTable->setSortingEnabled(wasSorting);
  if (m_symbolsTable->rowCount() > 0) {
    m_symbolsTable->selectRow(3 < m_symbolsTable->rowCount() ? 3 : 0);
  }
}

/** @brief Populates the binary strings QTableWidget with optional substring filtering. */
void ProjectExplorerWidget::populateStringsTable(const QString& filterText) {
  if (!m_stringsTable) return;
  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const bool isDark = pal.isDark;
  QPalette strPal = m_stringsTable->palette();
  strPal.setColor(QPalette::Base, QColor(pal.canvasHex));
  strPal.setColor(QPalette::Text, QColor(pal.textHex));
  m_stringsTable->setPalette(strPal);

  const bool wasSorting = m_stringsTable->isSortingEnabled();
  m_stringsTable->setSortingEnabled(false);
  const QString query = filterText.trimmed();
  m_stringsTable->setRowCount(0);

  for (const auto& entry : m_strings) {
    const QString addrStr = QStringLiteral("0x%1").arg(entry.address, 8, 16, QChar('0'));
    if (!query.isEmpty() && fuzzyMatchScore(query, entry.value) < 0 &&
        fuzzyMatchScore(query, entry.section) < 0 &&
        fuzzyMatchScore(query, addrStr) < 0) {
      continue;
    }

    const int row = m_stringsTable->rowCount();
    m_stringsTable->insertRow(row);

    auto* addrItem = new NumericSortTableItem(addrStr);
    addrItem->setForeground(isDark ? QColor("#4ec9b0") : QColor("#0550ae"));
    addrItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    auto* secItem = new QTableWidgetItem(entry.section);
    secItem->setForeground(isDark ? QColor("#569cd6") : QColor("#0969da"));
    secItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    auto* valItem = new QTableWidgetItem(entry.value);
    valItem->setForeground(isDark ? QColor("#ce9178") : QColor("#953800"));
    valItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    m_stringsTable->setItem(row, 0, addrItem);
    m_stringsTable->setItem(row, 1, secItem);
    m_stringsTable->setItem(row, 2, valItem);
  }

  m_stringsTable->setSortingEnabled(wasSorting);
  if (m_stringsTable->rowCount() > 0) m_stringsTable->selectRow(0);
}

void ProjectExplorerWidget::configureSortableTable(QTableWidget* table, const QString& objName,
                                                   const QStringList& headers, const QList<int>& widths) {
  if (!table) return;
  table->setObjectName(objName);
  table->setColumnCount(headers.size());
  table->setHorizontalHeaderLabels(headers);
  table->verticalHeader()->setVisible(false);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setSortingEnabled(true);
  if (QHeaderView* hdr = table->horizontalHeader()) {
    hdr->setVisible(true);
    hdr->setMinimumSectionSize(42);
    hdr->setSectionsMovable(false);
    hdr->setStretchLastSection(true);
    for (int i = 0; i < headers.size(); ++i) {
      hdr->setSectionResizeMode(i, QHeaderView::Interactive);
      if (i < widths.size()) table->setColumnWidth(i, widths.at(i));
    }
  }
}

void ProjectExplorerWidget::setShowHiddenFiles(bool show) {
  m_showHiddenFiles = show;
  gridlock::core::ConfigManager::instance().setShowHiddenFiles(show);
  if (m_fileSystemModel) {
    QDir::Filters filters = QDir::NoDotAndDotDot | QDir::AllDirs | QDir::Files;
    if (show) filters |= QDir::Hidden;
    m_fileSystemModel->setFilter(filters);
  }
  m_fileIndexDirty = true;
  if (m_explorerFilterEdit && !m_explorerFilterEdit->text().trimmed().isEmpty()) {
    applyExplorerFilter(m_explorerFilterEdit->text());
  }
}

void ProjectExplorerWidget::beginInlineCreate(const QString& parentDir,
                                              InlineCreateKind kind,
                                              const QString& defaultExtension) {
  if (!m_treeView || !m_fileSystemModel) return;
  cancelInlineCreate();
  setSymbolsMode(false);
  if (m_explorerFilterEdit && !m_explorerFilterEdit->text().trimmed().isEmpty()) {
    m_explorerFilterEdit->clear();
  }
  const QString resolvedDir = parentDir.trimmed().isEmpty()
                                  ? (!m_rootPath.isEmpty() ? m_rootPath : QDir::currentPath())
                                  : parentDir.trimmed();
  m_inlineCreateParentDir = resolvedDir;
  m_inlineCreateKind = kind;
  QString normExt;
  if (kind != InlineCreateKind::Folder) {
    const QString trimmedExt = defaultExtension.trimmed();
    if (!trimmedExt.isEmpty()) {
      normExt = trimmedExt.startsWith(QLatin1Char('.')) ? trimmedExt : (QLatin1Char('.') + trimmedExt);
    } else if (kind == InlineCreateKind::HeaderFile) {
      normExt = QStringLiteral(".hpp");
    }
  }
  m_inlineCreateDefaultExt = normExt;
  m_inlineCreateFinishing = false;
  m_inlineCreatePrevIndex = m_treeView->currentIndex();

  const QModelIndex parentIdx = m_fileSystemModel->index(resolvedDir);
  if (parentIdx.isValid() && parentIdx != m_treeView->rootIndex()) {
    m_treeView->expand(parentIdx);
    m_treeView->scrollTo(parentIdx);
  }

  QWidget* vp = m_treeView->viewport();
  if (!vp) return;
  auto* row = new QWidget(vp);
  row->setObjectName(QStringLiteral("explorerInlineCreateRow"));
  auto* rowLayout = new QHBoxLayout(row);
  rowLayout->setContentsMargins(4, 1, 4, 1);
  rowLayout->setSpacing(4);

  auto* iconLbl = new QLabel(row);
  iconLbl->setAlignment(Qt::AlignCenter);
  rowLayout->addWidget(iconLbl);

  auto* edit = new QLineEdit(row);
  edit->setObjectName(QStringLiteral("explorerInlineCreateEdit"));
  edit->setAccessibleName(kind == InlineCreateKind::Folder ? tr("New folder name") : tr("New file name"));
  edit->setPlaceholderText(kind == InlineCreateKind::Folder ? tr("Folder name...") : tr("File name..."));
  QString defaultName;
  if (kind == InlineCreateKind::Folder) {
    defaultName = QStringLiteral("kernels");
  } else if (normExt == QLatin1String(".cpp")) {
    defaultName = QStringLiteral("new_kernel.cpp");
  } else if (normExt == QLatin1String(".hpp")) {
    defaultName = QStringLiteral("new_kernel.hpp");
  } else if (!normExt.isEmpty()) {
    defaultName = QStringLiteral("new_file") + normExt;
  }
  edit->setText(defaultName);
  const int dotIdx = defaultName.lastIndexOf(QLatin1Char('.'));
  if (kind != InlineCreateKind::Folder && dotIdx > 0) {
    edit->setSelection(0, dotIdx);
  } else {
    edit->selectAll();
  }
  rowLayout->addWidget(edit, 1);

  m_inlineCreateRow = row;
  m_inlineCreateIcon = iconLbl;
  m_inlineCreateEdit = edit;
  applyInlineCreateStyle();
  edit->installEventFilter(this);
  vp->installEventFilter(this);
  if (QScrollBar* vbar = m_treeView->verticalScrollBar()) {
    connect(vbar, &QScrollBar::valueChanged, this, &ProjectExplorerWidget::repositionInlineCreateRow,
            Qt::UniqueConnection);
  }
  connect(edit, &QLineEdit::returnPressed, this, &ProjectExplorerWidget::commitInlineCreate);

  repositionInlineCreateRow();
  row->show();
  row->raise();
  edit->setFocus(Qt::OtherFocusReason);
}

void ProjectExplorerWidget::applyInlineCreateStyle() {
  if (!m_inlineCreateRow) return;
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const int fmH = QFontMetrics(uiF).height();
  const int iconBoxPx = (std::max)(16, fmH);
  const int iconPx = (std::max)(14, iconBoxPx - 2);
  m_inlineCreateRow->setStyleSheet(QStringLiteral(
      "QWidget#explorerInlineCreateRow { background: %1; border: 1px solid %2; border-radius: 3px; }")
                                       .arg(pal.surfaceHex, pal.accentHex));
  if (m_inlineCreateIcon) {
    m_inlineCreateIcon->setFixedSize(iconBoxPx, iconBoxPx);
    const QIcon entryIcon = (m_inlineCreateKind == InlineCreateKind::Folder)
                                ? gridlock::core::ThemeManager::faIcon(fa::fa_solid, fa::fa_folder_plus, QColor(pal.accentHex))
                                : gridlock::core::ThemeManager::faIcon(fa::fa_solid, fa::fa_file_circle_plus, QColor(pal.accentHex));
    m_inlineCreateIcon->setPixmap(entryIcon.pixmap(iconPx, iconPx));
  }
  if (m_inlineCreateEdit) {
    m_inlineCreateEdit->setFont(uiF);
    m_inlineCreateEdit->setStyleSheet(QStringLiteral(
        "QLineEdit#explorerInlineCreateEdit { background: %1; color: %2; border: none; padding: 1px 2px; "
        "selection-background-color: %3; selection-color: %4; }")
                                          .arg(pal.surfaceHex, pal.textHex, pal.accentHex,
                                               pal.contrastTextFor(pal.accentHex)));
  }
  repositionInlineCreateRow();
}

void ProjectExplorerWidget::repositionInlineCreateRow() {
  if (!m_inlineCreateRow || !m_treeView || !m_treeView->viewport()) return;
  QWidget* vp = m_treeView->viewport();
  const int fmH = QFontMetrics(gridlock::core::ThemeManager::uiFont()).height();
  const int rowH = (std::max)(24, fmH + 8);
  int x = 4;
  int y = 2;
  if (m_fileSystemModel) {
    const QModelIndex parentIdx = m_fileSystemModel->index(m_inlineCreateParentDir);
    if (parentIdx.isValid() && parentIdx != m_treeView->rootIndex()) {
      const QRect pr = m_treeView->visualRect(parentIdx);
      if (pr.isValid()) {
        x = (std::min)((std::max)(4, pr.left() + m_treeView->indentation()), (std::max)(4, vp->width() - 96));
        y = (std::min)(pr.bottom() + 1, (std::max)(2, vp->height() - rowH - 2));
      }
    }
  }
  const int w = (std::max)(88, vp->width() - x - 4);
  m_inlineCreateRow->setGeometry(x, y, w, rowH);
}

void ProjectExplorerWidget::commitInlineCreate() {
  if (m_inlineCreateFinishing || !m_inlineCreateEdit) return;
  const QString name = m_inlineCreateEdit->text().trimmed();
  const auto showInlineError = [this](const QString& msg) {
    if (!m_inlineCreateEdit) return;
    QToolTip::showText(m_inlineCreateEdit->mapToGlobal(QPoint(0, m_inlineCreateEdit->height())), msg,
                       m_inlineCreateEdit);
    m_inlineCreateEdit->setFocus(Qt::OtherFocusReason);
  };
  if (name.isEmpty()) {
    showInlineError(tr("Name cannot be empty."));
    return;
  }
  if (name == QStringLiteral(".") || name == QStringLiteral("..") ||
      name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))) {
    showInlineError(tr("Name cannot contain path separators or '..'."));
    return;
  }
  const QString resolvedName = (m_inlineCreateKind == InlineCreateKind::Folder)
                                   ? name
                                   : resolveNewFileName(name, m_inlineCreateDefaultExt);
  if (QFileInfo::exists(QDir(m_inlineCreateParentDir).filePath(resolvedName))) {
    showInlineError(tr("'%1' already exists.").arg(resolvedName));
    return;
  }

  m_inlineCreateFinishing = true;
  const QString targetDir = m_inlineCreateParentDir;
  const InlineCreateKind kind = m_inlineCreateKind;
  m_inlineCreateDefaultExt.clear();
  if (m_treeView && m_treeView->viewport()) m_treeView->viewport()->removeEventFilter(this);
  if (m_inlineCreateEdit) m_inlineCreateEdit->removeEventFilter(this);
  if (m_inlineCreateRow) {
    m_inlineCreateRow->hide();
    m_inlineCreateRow->deleteLater();
  }
  m_inlineCreateRow.clear();
  m_inlineCreateIcon.clear();
  m_inlineCreateEdit.clear();

  const bool created = (kind == InlineCreateKind::Folder) ? createNewFolder(targetDir, resolvedName)
                                                          : createNewFile(targetDir, resolvedName);
  if (!created && m_treeView) {
    QToolTip::showText(m_treeView->mapToGlobal(QPoint(12, 24)),
                       tr("Could not create '%1'.").arg(resolvedName), m_treeView);
  } else if (created && kind != InlineCreateKind::Folder) {
    maybePromptRegisterNewSourceFile(QDir(targetDir).filePath(resolvedName));
  }
  if (m_treeView) m_treeView->setFocus(Qt::OtherFocusReason);
}

void ProjectExplorerWidget::cancelInlineCreate() {
  if (!m_inlineCreateRow && !m_inlineCreateEdit) return;
  m_inlineCreateFinishing = true;
  if (m_treeView && m_treeView->viewport()) m_treeView->viewport()->removeEventFilter(this);
  if (m_inlineCreateEdit) m_inlineCreateEdit->removeEventFilter(this);
  if (m_inlineCreateRow) {
    m_inlineCreateRow->hide();
    m_inlineCreateRow->deleteLater();
  }
  m_inlineCreateRow.clear();
  m_inlineCreateIcon.clear();
  m_inlineCreateEdit.clear();
  if (m_treeView && m_inlineCreatePrevIndex.isValid()) {
    m_treeView->setCurrentIndex(m_inlineCreatePrevIndex);
  }
  m_inlineCreatePrevIndex = QPersistentModelIndex();
  if (m_treeView) m_treeView->setFocus(Qt::OtherFocusReason);
}

bool ProjectExplorerWidget::eventFilter(QObject* watched, QEvent* event) {
  if (!event) return QDockWidget::eventFilter(watched, event);
  if (watched == m_inlineCreateEdit) {
    if (event->type() == QEvent::KeyPress) {
      if (auto* ke = static_cast<QKeyEvent*>(event); ke->key() == Qt::Key_Escape) {
        cancelInlineCreate();
        return true;
      }
    } else if (event->type() == QEvent::FocusOut) {
      auto* fe = static_cast<QFocusEvent*>(event);
      if (!m_inlineCreateFinishing && fe->reason() != Qt::PopupFocusReason) {
        cancelInlineCreate();
      }
    }
  } else if (m_treeView && watched == m_treeView->viewport() && m_inlineCreateRow) {
    if (event->type() == QEvent::Resize) {
      repositionInlineCreateRow();
    }
  }
  return QDockWidget::eventFilter(watched, event);
}

}  // namespace gridlock::ui
