/**
 * @file EditorBreadcrumbBar.cpp
 * @brief Implementation of the clickable workspace-path and symbol-scope breadcrumb bar.
 */

#include "EditorBreadcrumbBar.hpp"

#include <algorithm>

#include <QDir>
#include <QFileInfo>
#include <QLabel>

#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/utils/SearchEverywhereEngine.hpp"

namespace gridlock::ui {

using core::managers::ThemeManager;
using core::utils::SearchEverywhereEngine;

EditorBreadcrumbBar::EditorBreadcrumbBar(QWidget* parent)
    : QWidget(parent) {
  setObjectName(QStringLiteral("EditorBreadcrumbBar"));
  setAttribute(Qt::WA_StyledBackground, true);
  setFixedHeight(26);

  m_layout = new QHBoxLayout(this);
  m_layout->setContentsMargins(8, 2, 8, 2);
  m_layout->setSpacing(2);
  m_layout->addStretch(1);

  reloadStyle();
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

QMenu* EditorBreadcrumbBar::createSiblingFilesMenuForTesting(const QString& dirPath, QWidget* parent) {
  auto* menu = new QMenu(parent ? parent : this);
  menu->setFont(ThemeManager::uiFont());
  const QDir dir(dirPath);
  if (!dir.exists()) return menu;

  const QFileInfoList entries = dir.entryInfoList(
      QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
  for (const QFileInfo& fi : entries) {
    if (fi.isDir()) continue;
    const QString label = fi.fileName();
    const QString abs = fi.absoluteFilePath();
    menu->addAction(label, this, [this, abs]() { emit openFileRequested(abs); });
  }
  return menu;
}

QMenu* EditorBreadcrumbBar::createSymbolMenuForTesting(QWidget* parent) {
  auto* menu = new QMenu(parent ? parent : this);
  menu->setFont(ThemeManager::uiFont());
  if (m_largeFileMode) return menu;
  const QString effectiveText =
      !m_bufferText.isEmpty() ? m_bufferText : (m_bufferTextProvider ? m_bufferTextProvider() : QString());
  if (effectiveText.isEmpty()) return menu;

  QVector<gridlock::core::utils::IndexedSymbol> syms;
  SearchEverywhereEngine::extractSymbolsFromText(
      effectiveText, QFileInfo(m_filePath).fileName(), m_filePath, syms);
  for (const auto& s : syms) {
    const int line = s.lineNumber;
    const QString label = QStringLiteral("%1 (%2)  :L%3").arg(s.name, s.kind).arg(line);
    menu->addAction(label, this, [this, line]() { emit jumpToLineRequested(line); });
  }
  return menu;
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

  for (int i = 0; i < pathParts.size(); ++i) {
    const bool isLastFile = (i == pathParts.size() - 1);
    if (i > 0) {
      auto* sep = new QLabel(QStringLiteral(">"), this);
      sep->setProperty("gl_breadcrumb_sep", true);
      m_layout->addWidget(sep);
    }
    if (!isLastFile) {
      accumDir = accumDir.isEmpty() ? pathParts[i] : QDir(accumDir).filePath(pathParts[i]);
      addSegmentButton(pathParts[i], accumDir, true, false);
    } else {
      addSegmentButton(pathParts[i], fi.absolutePath(), true, false);
    }
  }

  // Append symbol scope segments from SourceCodeView::currentScopeBreadcrumb() ("file > type > func").
  const QStringList scopeParts = m_scopeBreadcrumb.split(QStringLiteral(" > "), Qt::SkipEmptyParts);
  for (int i = 1; i < scopeParts.size(); ++i) {
    auto* sep = new QLabel(QStringLiteral(">"), this);
    sep->setProperty("gl_breadcrumb_sep", true);
    m_layout->addWidget(sep);
    addSegmentButton(scopeParts[i], m_filePath, false, true);
  }

  m_layout->addStretch(1);
}

void EditorBreadcrumbBar::addSegmentButton(const QString& label,
                                           const QString& fullTarget,
                                           bool isDirSegment,
                                           bool isSymbolSegment) {
  QString cleanLabel = label;
  cleanLabel.replace(QLatin1Char('&'), QString());
  m_segmentTexts.append(cleanLabel);

  auto* btn = new QToolButton(this);
  btn->setProperty("gl_breadcrumb_segment", true);
  btn->setProperty("gl_breadcrumb_target", fullTarget);
  btn->setText(cleanLabel);
  btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
  btn->setCursor(Qt::PointingHandCursor);
  btn->setFocusPolicy(Qt::NoFocus);
  btn->setAutoRaise(true);

  connect(btn, &QToolButton::clicked, this, [this, btn, fullTarget, isDirSegment, isSymbolSegment]() {
    QMenu* menu = nullptr;
    if (isSymbolSegment) {
      menu = createSymbolMenuForTesting(btn);
    } else if (isDirSegment) {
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
  const QString qss = QStringLiteral(
      "QWidget#EditorBreadcrumbBar { background-color: %1; border-bottom: 1px solid %3; font-family: %5; font-size: %6pt; }"
      "QWidget#EditorBreadcrumbBar QToolButton[gl_breadcrumb_segment=\"true\"] {"
      "  background: transparent; color: %2; border: none; border-radius: 3px; padding: 1px 5px; font-family: %5; font-size: %6pt; text-transform: none; }"
      "QWidget#EditorBreadcrumbBar QToolButton[gl_breadcrumb_segment=\"true\"]:hover {"
      "  background-color: %4; color: %2; }"
      "QWidget#EditorBreadcrumbBar QLabel[gl_breadcrumb_sep=\"true\"], QWidget#EditorBreadcrumbBar QLabel#editorBreadcrumbEmptyLabel {"
      "  color: %7; background: transparent; border: none; font-family: %5; font-size: %6pt; padding: 0px 2px; }")
                          .arg(pal.headerHex, pal.textHex, pal.borderHex, pal.hoverHex, uiStack)
                          .arg(uiPt, 0, 'f', 1)
                          .arg(pal.mutedTextHex);
  if (styleSheet() != qss) {
    setStyleSheet(qss);
  }
}

}  // namespace gridlock::ui
