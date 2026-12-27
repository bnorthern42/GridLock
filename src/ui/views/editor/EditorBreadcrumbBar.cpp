/**
 * @file EditorBreadcrumbBar.cpp
 * @brief Implementation of the clickable workspace-path and symbol-scope breadcrumb bar.
 */

#include "EditorBreadcrumbBar.hpp"

#include <algorithm>
#include <utility>

#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QLabel>
#include <QResizeEvent>

#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/utils/SearchEverywhereEngine.hpp"

namespace gridlock::ui {

using core::managers::ThemeManager;
using core::utils::SearchEverywhereEngine;

namespace {
QString stripMnemonics(QString s) {
  s.replace(QLatin1Char('&'), QString());
  return s;
}
}  // namespace

EditorBreadcrumbBar::EditorBreadcrumbBar(QWidget* parent)
    : QWidget(parent) {
  setObjectName(QStringLiteral("EditorBreadcrumbBar"));
  setAttribute(Qt::WA_StyledBackground, true);
  setFixedHeight(computeBarHeight());

  m_layout = new QHBoxLayout(this);
  m_layout->setContentsMargins(8, 2, 8, 2);
  m_layout->setSpacing(2);
  m_layout->addStretch(1);

  reloadStyle();
}

int EditorBreadcrumbBar::computeBarHeight() const {
  return (std::max)(26, QFontMetrics(ThemeManager::uiFont()).height() + 10);
}

QSize EditorBreadcrumbBar::sizeHint() const {
  return {320, computeBarHeight()};
}

QSize EditorBreadcrumbBar::minimumSizeHint() const {
  return {96, computeBarHeight()};
}

void EditorBreadcrumbBar::changeEvent(QEvent* event) {
  if (event && (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)) {
    setFixedHeight(computeBarHeight());
    updateGeometry();
  }
  QWidget::changeEvent(event);
}

void EditorBreadcrumbBar::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (m_filePath.trimmed().isEmpty()) return;
  const QFileInfo fi(m_filePath);
  const QString absPath = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
  QString relPath = absPath;
  if (!m_workspaceRoot.trimmed().isEmpty()) {
    const QString cand = QDir(m_workspaceRoot).relativeFilePath(absPath);
    if (!cand.startsWith(QStringLiteral(".."))) relPath = cand;
  } else {
    relPath = fi.fileName();
  }
  const QStringList pathParts = QDir::fromNativeSeparators(relPath).split(QLatin1Char('/'), Qt::SkipEmptyParts);
  const QStringList dirNames = pathParts.size() > 1 ? pathParts.mid(0, pathParts.size() - 1) : QStringList{};
  const QString fileName = pathParts.isEmpty() ? QString() : pathParts.back();
  const QStringList scopeParts = m_scopeBreadcrumb.split(QStringLiteral(" > "), Qt::SkipEmptyParts);
  const QStringList symNames = scopeParts.size() > 1 ? scopeParts.mid(1) : QStringList{};
  if (computeCollapsedDirectoryCount(dirNames, fileName, symNames) != m_collapsedDirCount) {
    rebuildSegments();
  }
}

void EditorBreadcrumbBar::setContext(const QString& workspaceRoot,
                                     const QString& filePath,
                                     const QString& scopeBreadcrumb,
                                     const QString& bufferText,
                                     bool largeFileMode) {
  const QString effectiveText = largeFileMode ? QString() : bufferText;
  if (m_workspaceRoot == workspaceRoot && m_filePath == filePath &&
      m_scopeBreadcrumb == scopeBreadcrumb && m_largeFileMode == largeFileMode &&
      !m_bufferTextProvider && m_bufferText.size() == effectiveText.size() &&
      m_bufferText == effectiveText) {
    return;
  }
  m_workspaceRoot = workspaceRoot;
  m_filePath = filePath;
  m_scopeBreadcrumb = scopeBreadcrumb;
  m_largeFileMode = largeFileMode;
  m_bufferTextProvider = {};
  m_bufferText = effectiveText;
  rebuildSegments();
}

void EditorBreadcrumbBar::setContext(const QString& workspaceRoot,
                                     const QString& filePath,
                                     const QString& scopeBreadcrumb,
                                     std::function<QString()> bufferTextProvider,
                                     bool largeFileMode) {
  m_bufferText.clear();
  m_bufferTextProvider = largeFileMode ? std::function<QString()>{} : std::move(bufferTextProvider);
  if (m_workspaceRoot == workspaceRoot && m_filePath == filePath &&
      m_scopeBreadcrumb == scopeBreadcrumb && m_largeFileMode == largeFileMode) {
    return;
  }
  m_workspaceRoot = workspaceRoot;
  m_filePath = filePath;
  m_scopeBreadcrumb = scopeBreadcrumb;
  m_largeFileMode = largeFileMode;
  rebuildSegments();
}

QStringList EditorBreadcrumbBar::segmentTexts() const {
  return m_segmentTexts;
}

void EditorBreadcrumbBar::setCustomOutlineSymbols(QVector<CustomOutlineSymbol> symbols) {
  m_customOutlineSymbols = std::move(symbols);
}

QMenu* EditorBreadcrumbBar::createSiblingFilesMenuForTesting(const QString& dirPath,
                                                             QWidget* parent,
                                                             int maxItems) {
  auto* menu = new QMenu(parent ? parent : this);
  menu->setFont(ThemeManager::uiFont());
  const QDir dir(dirPath);
  if (!dir.exists()) return menu;

  const int cap = maxItems > 0 ? maxItems : kDefaultMaxPopupItems;
  const QFileInfoList entries = dir.entryInfoList(
      QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
  int added = 0;
  bool truncated = false;
  for (const QFileInfo& fi : entries) {
    if (fi.isDir()) continue;
    if (added >= cap) {
      truncated = true;
      break;
    }
    const QString label = fi.fileName();
    const QString abs = fi.absoluteFilePath();
    menu->addAction(label, this, [this, abs]() { emit openFileRequested(abs); });
    ++added;
  }
  if (truncated) {
    menu->addSeparator();
    QAction* overflowAct = menu->addAction(tr("Open in Quick Open (Ctrl+P)..."), this,
                                           [this]() { emit quickOpenRequested(); });
    overflowAct->setObjectName(QStringLiteral("actionBreadcrumbQuickOpenOverflow"));
  }
  return menu;
}

QMenu* EditorBreadcrumbBar::createSymbolMenuForTesting(QWidget* parent, int maxItems) {
  auto* menu = new QMenu(parent ? parent : this);
  menu->setFont(ThemeManager::uiFont());
  if (m_largeFileMode) return menu;
  const int cap = maxItems > 0 ? maxItems : kDefaultMaxPopupItems;

  auto appendSymbolOverflow = [this, menu]() {
    menu->addSeparator();
    QAction* overflowAct = menu->addAction(tr("Go to Symbol (Ctrl+Shift+O)..."), this,
                                           [this]() { emit goToSymbolRequested(); });
    overflowAct->setObjectName(QStringLiteral("actionBreadcrumbGoToSymbolOverflow"));
  };

  if (!m_customOutlineSymbols.isEmpty()) {
    int added = 0;
    bool truncated = false;
    for (const auto& s : m_customOutlineSymbols) {
      if (added >= cap) {
        truncated = true;
        break;
      }
      const int line = (std::max)(1, s.lineOneBased);
      const QString label = QStringLiteral("%1 (%2)  :L%3").arg(s.label, s.kind, QString::number(line));
      menu->addAction(label, this, [this, line]() { emit jumpToLineRequested(line); });
      ++added;
    }
    if (truncated) appendSymbolOverflow();
    return menu;
  }
  const QString effectiveText =
      !m_bufferText.isEmpty() ? m_bufferText : (m_bufferTextProvider ? m_bufferTextProvider() : QString());
  if (effectiveText.isEmpty()) return menu;

  QVector<gridlock::core::utils::IndexedSymbol> syms;
  SearchEverywhereEngine::extractSymbolsFromText(
      effectiveText, QFileInfo(m_filePath).fileName(), m_filePath, syms);
  int added = 0;
  bool truncated = false;
  for (const auto& s : syms) {
    if (added >= cap) {
      truncated = true;
      break;
    }
    const int line = s.lineNumber;
    const QString label = QStringLiteral("%1 (%2)  :L%3").arg(s.name, s.kind, QString::number(line));
    menu->addAction(label, this, [this, line]() { emit jumpToLineRequested(line); });
    ++added;
  }
  if (truncated) appendSymbolOverflow();
  return menu;
}

int EditorBreadcrumbBar::computeCollapsedDirectoryCount(const QStringList& dirNames,
                                                        const QString& fileName,
                                                        const QStringList& symbolNames) const {
  if (dirNames.isEmpty() || (!isVisible() && !testAttribute(Qt::WA_Resized)) || width() <= 0) {
    return 0;
  }
  QFont segFont = ThemeManager::uiFont();
  segFont.setPointSizeF((std::max)(8.5, segFont.pointSizeF() - 0.5));
  const QFontMetrics fm(segFont);
  const int sepW = fm.horizontalAdvance(QStringLiteral(">")) + 10;
  auto btnW = [&](const QString& raw) {
    return fm.horizontalAdvance(stripMnemonics(raw)) + 16;
  };
  const int availW = (std::max)(48, width() - 16);
  const int k = static_cast<int>(dirNames.size());

  for (int collapsed = 0; collapsed <= k; ++collapsed) {
    int totalW = 0;
    int count = 0;
    auto appendEst = [&](const QString& text) {
      if (count > 0) totalW += sepW;
      totalW += btnW(text);
      ++count;
    };
    if (collapsed > 0) appendEst(QStringLiteral("..."));
    for (int i = collapsed; i < k; ++i) appendEst(dirNames[i]);
    if (!fileName.isEmpty()) appendEst(fileName);
    for (const QString& sym : symbolNames) appendEst(sym);
    if (totalW <= availW) return collapsed;
  }
  return k;
}

void EditorBreadcrumbBar::rebuildSegments() {
  if (!m_layout) return;
  while (m_layout->count() > 0) {
    QLayoutItem* item = m_layout->takeAt(0);
    if (QWidget* w = item->widget()) {
      w->hide();
      w->setParent(nullptr);
      w->deleteLater();
    }
    delete item;
  }
  m_segmentTexts.clear();
  m_collapsedDirCount = 0;

  if (m_filePath.trimmed().isEmpty()) {
    auto* emptyLbl = new QLabel(tr("No file open"), this);
    emptyLbl->setObjectName(QStringLiteral("editorBreadcrumbEmptyLabel"));
    m_layout->addWidget(emptyLbl);
    m_layout->addStretch(1);
    return;
  }

  const QFileInfo fi(m_filePath);
  const QString absPath = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
  QString relPath = absPath;
  if (!m_workspaceRoot.trimmed().isEmpty()) {
    const QDir rootDir(m_workspaceRoot);
    const QString cand = rootDir.relativeFilePath(absPath);
    if (!cand.startsWith(QStringLiteral(".."))) {
      relPath = cand;
    }
  } else {
    relPath = fi.fileName();
  }

  const QString normRel = QDir::fromNativeSeparators(relPath);
  const QStringList pathParts = normRel.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  QString accumDir;
  if (!m_workspaceRoot.trimmed().isEmpty() && relPath != absPath) {
    accumDir = QDir(m_workspaceRoot).absolutePath();
  } else if (relPath == absPath && normRel.startsWith(QLatin1Char('/'))) {
    accumDir = QStringLiteral("/");
  }

  QVector<std::pair<QString, QString>> dirEntries;
  for (int i = 0; i + 1 < pathParts.size(); ++i) {
    accumDir = accumDir.isEmpty() ? pathParts[i] : QDir(accumDir).filePath(pathParts[i]);
    dirEntries.append({pathParts[i], accumDir});
  }
  const QString fileName = pathParts.isEmpty() ? fi.fileName() : pathParts.back();
  const QStringList scopeParts = m_scopeBreadcrumb.split(QStringLiteral(" > "), Qt::SkipEmptyParts);
  const QStringList symNames = scopeParts.size() > 1 ? scopeParts.mid(1) : QStringList{};
  QStringList dirNames;
  dirNames.reserve(dirEntries.size());
  for (const auto& de : dirEntries) dirNames.append(de.first);

  m_collapsedDirCount = computeCollapsedDirectoryCount(dirNames, fileName, symNames);
  bool anyAdded = false;
  auto addSepIfNeeded = [&]() {
    if (anyAdded) {
      auto* sep = new QLabel(QStringLiteral(">"), this);
      sep->setProperty("gl_breadcrumb_sep", true);
      m_layout->addWidget(sep);
    }
    anyAdded = true;
  };

  if (m_collapsedDirCount > 0) {
    addSepIfNeeded();
    m_segmentTexts.append(QStringLiteral("..."));
    QVector<std::pair<QString, QString>> collapsedDirs;
    QStringList collapsedLabels;
    for (int i = 0; i < m_collapsedDirCount && i < dirEntries.size(); ++i) {
      collapsedDirs.append(dirEntries[i]);
      collapsedLabels.append(stripMnemonics(dirEntries[i].first));
    }
    auto* ellipsisBtn = new QToolButton(this);
    ellipsisBtn->setObjectName(QStringLiteral("editorBreadcrumbEllipsisBtn"));
    ellipsisBtn->setProperty("gl_breadcrumb_segment", true);
    ellipsisBtn->setProperty("gl_breadcrumb_ellipsis", true);
    ellipsisBtn->setText(QStringLiteral("..."));
    ellipsisBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    ellipsisBtn->setCursor(Qt::PointingHandCursor);
    ellipsisBtn->setFocusPolicy(Qt::TabFocus);
    ellipsisBtn->setAutoRaise(true);
    ellipsisBtn->setToolTip(tr("Collapsed folders: %1").arg(collapsedLabels.join(QLatin1Char('/'))));
    connect(ellipsisBtn, &QToolButton::clicked, this, [this, ellipsisBtn, collapsedDirs]() {
      auto* menu = new QMenu(ellipsisBtn);
      menu->setFont(ThemeManager::uiFont());
      for (const auto& [dName, dPath] : collapsedDirs) {
        QMenu* sub = createSiblingFilesMenuForTesting(dPath, menu);
        sub->setTitle(stripMnemonics(dName));
        if (sub->actions().isEmpty()) {
          QAction* emptyAct = sub->addAction(dPath);
          emptyAct->setEnabled(false);
        }
        menu->addMenu(sub);
      }
      menu->setAttribute(Qt::WA_DeleteOnClose, true);
      menu->popup(ellipsisBtn->mapToGlobal(QPoint(0, ellipsisBtn->height())));
    });
    m_layout->addWidget(ellipsisBtn);
  }

  for (int i = m_collapsedDirCount; i < dirEntries.size(); ++i) {
    addSepIfNeeded();
    addSegmentButton(dirEntries[i].first, dirEntries[i].second, dirEntries[i].second, SegmentKind::Directory);
  }
  if (!fileName.isEmpty()) {
    addSepIfNeeded();
    addSegmentButton(fileName, fi.absolutePath(), absPath, SegmentKind::Directory);
  }
  for (const QString& sym : symNames) {
    addSepIfNeeded();
    addSegmentButton(sym, m_filePath, tr("Symbol scope: %1 (click to jump to symbol)").arg(stripMnemonics(sym)),
                     SegmentKind::Symbol);
  }

  m_layout->addStretch(1);
}

void EditorBreadcrumbBar::addSegmentButton(const QString& label,
                                           const QString& fullTarget,
                                           const QString& tooltipText,
                                           SegmentKind kind) {
  const QString cleanLabel = stripMnemonics(label);
  m_segmentTexts.append(cleanLabel);

  auto* btn = new QToolButton(this);
  btn->setProperty("gl_breadcrumb_segment", true);
  btn->setProperty("gl_breadcrumb_target", fullTarget);
  btn->setText(cleanLabel);
  btn->setToolTip(tooltipText);
  btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
  btn->setCursor(Qt::PointingHandCursor);
  btn->setFocusPolicy(Qt::TabFocus);
  btn->setAutoRaise(true);

  connect(btn, &QToolButton::clicked, this, [this, btn, fullTarget, kind]() {
    QMenu* menu = nullptr;
    if (kind == SegmentKind::Symbol) {
      menu = createSymbolMenuForTesting(btn);
    } else if (kind == SegmentKind::Directory) {
      menu = createSiblingFilesMenuForTesting(fullTarget, btn);
    }
    if (!menu || menu->actions().isEmpty()) {
      delete menu;
      return;
    }
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    menu->popup(btn->mapToGlobal(QPoint(0, btn->height())));
  });

  m_layout->addWidget(btn);
}

void EditorBreadcrumbBar::reloadStyle() {
  const auto pal = ThemeManager::activePalette();
  const QFont uiF = ThemeManager::uiFont();
  const QString uiStack = ThemeManager::uiFontCssStack();
  const qreal uiPt = (std::max)(8.5, uiF.pointSizeF() - 0.5);

  setFont(uiF);
  setFixedHeight(computeBarHeight());
  const QString qss = QStringLiteral(
      "QWidget#EditorBreadcrumbBar { background-color: %1; border-bottom: 1px solid %3; font-family: %5; font-size: %6pt; }"
      "QWidget#EditorBreadcrumbBar QToolButton[gl_breadcrumb_segment=\"true\"] {"
      "  background: transparent; color: %2; border: 1.5px solid transparent; border-radius: 3px; padding: 1px 5px; font-family: %5; font-size: %6pt; text-transform: none; }"
      "QWidget#EditorBreadcrumbBar QToolButton[gl_breadcrumb_segment=\"true\"]:hover {"
      "  background-color: %4; color: %2; }"
      "QWidget#EditorBreadcrumbBar QToolButton[gl_breadcrumb_segment=\"true\"]:focus {"
      "  border: 1.5px solid %8; outline: none; }"
      "QWidget#EditorBreadcrumbBar QLabel[gl_breadcrumb_sep=\"true\"], QWidget#EditorBreadcrumbBar QLabel#editorBreadcrumbEmptyLabel {"
      "  color: %7; background: transparent; border: none; font-family: %5; font-size: %6pt; padding: 0px 2px; }")
                          .arg(pal.headerHex, pal.textHex, pal.borderHex, pal.hoverHex, uiStack)
                          .arg(uiPt, 0, 'f', 1)
                          .arg(pal.mutedTextHex, pal.accentHex);
  if (styleSheet() != qss) {
    setStyleSheet(qss);
  }
}

}  // namespace gridlock::ui
