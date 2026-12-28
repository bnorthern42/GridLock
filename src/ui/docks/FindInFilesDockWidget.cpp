/**
 * @file FindInFilesDockWidget.cpp
 * @brief Implementation of the workspace-wide Find & Replace dock panel.
 */

#include "FindInFilesDockWidget.hpp"
#include "../widgets/EmptyStateItemView.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QDir>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>

namespace gridlock::ui {

using core::managers::ThemeManager;
using core::utils::SearchMatchOptions;
using core::utils::WorkspaceReplaceEngine;
using core::utils::WorkspaceReplaceFileResult;
using core::utils::WorkspaceReplaceMatch;
using core::utils::WorkspaceReplaceRequest;
using core::utils::WorkspaceReplaceResult;

FindInFilesDockWidget::FindInFilesDockWidget(QWidget* parent)
    : QWidget(parent) {
  setObjectName(QStringLiteral("FindInFilesDock"));
  setAttribute(Qt::WA_StyledBackground, true);

  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(6, 6, 6, 6);
  rootLayout->setSpacing(4);

  auto* controlsGrid = new QGridLayout();
  controlsGrid->setContentsMargins(6, 4, 6, 4);
  controlsGrid->setHorizontalSpacing(6);
  controlsGrid->setVerticalSpacing(4);

  // Row 0: Find input + Aa / W / .* pills + Find button
  m_queryEdit = new QLineEdit(this);
  m_queryEdit->setObjectName(QStringLiteral("findInFilesQueryEdit"));
  m_queryEdit->setPlaceholderText(tr("Search in workspace files..."));
  m_queryEdit->setClearButtonEnabled(true);
  controlsGrid->addWidget(m_queryEdit, 0, 0);

  auto* toggleStrip = new QHBoxLayout();
  toggleStrip->setContentsMargins(0, 0, 0, 0);
  toggleStrip->setSpacing(3);
  auto makeToggle = [this, toggleStrip](const QString& objName, const QString& label, const QString& tip) {
    auto* btn = new QToolButton(this);
    btn->setObjectName(objName);
    btn->setProperty("gl_search_filter_pill", true);
    btn->setText(label);
    btn->setToolTip(tip);
    btn->setAccessibleName(tip);
    btn->setCheckable(true);
    btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    toggleStrip->addWidget(btn);
    return btn;
  };
  m_caseBtn = makeToggle(QStringLiteral("findInFilesCaseBtn"), QStringLiteral("Aa"), tr("Match Case"));
  m_wholeWordBtn = makeToggle(QStringLiteral("findInFilesWholeWordBtn"), QStringLiteral("W"), tr("Match Whole Word"));
  m_regexBtn = makeToggle(QStringLiteral("findInFilesRegexBtn"), QStringLiteral(".*"), tr("Use Regular Expression"));
  controlsGrid->addLayout(toggleStrip, 0, 1);

  m_findBtn = new QPushButton(tr("Find"), this);
  m_findBtn->setObjectName(QStringLiteral("findInFilesSearchBtn"));
  controlsGrid->addWidget(m_findBtn, 0, 2);

  // Row 1: Replace input + Replace Checked + Replace All
  m_replaceEdit = new QLineEdit(this);
  m_replaceEdit->setObjectName(QStringLiteral("findInFilesReplaceEdit"));
  m_replaceEdit->setPlaceholderText(tr("Replace with..."));
  m_replaceEdit->setClearButtonEnabled(true);
  controlsGrid->addWidget(m_replaceEdit, 1, 0);

  m_replaceCheckedBtn = new QPushButton(tr("Replace Checked"), this);
  m_replaceCheckedBtn->setObjectName(QStringLiteral("findInFilesReplaceCheckedBtn"));
  m_replaceCheckedBtn->setToolTip(tr("Replace all checked matches in the results tree"));
  controlsGrid->addWidget(m_replaceCheckedBtn, 1, 1);

  m_replaceAllBtn = new QPushButton(tr("Replace All"), this);
  m_replaceAllBtn->setObjectName(QStringLiteral("findInFilesReplaceAllBtn"));
  m_replaceAllBtn->setToolTip(tr("Replace all matches in the results tree (prompts for confirmation)"));
  controlsGrid->addWidget(m_replaceAllBtn, 1, 2);

  // Row 2: Full-width Include / Exclude globs
  auto* globRow = new QHBoxLayout();
  globRow->setContentsMargins(0, 0, 0, 0);
  globRow->setSpacing(6);
  m_includeEdit = new QLineEdit(this);
  m_includeEdit->setObjectName(QStringLiteral("findInFilesIncludeEdit"));
  m_includeEdit->setPlaceholderText(tr("Include globs (e.g. *.cpp, *.hpp)"));
  m_excludeEdit = new QLineEdit(this);
  m_excludeEdit->setObjectName(QStringLiteral("findInFilesExcludeEdit"));
  m_excludeEdit->setPlaceholderText(tr("Exclude globs (e.g. !build/*, !*.min.js)"));
  globRow->addWidget(m_includeEdit, 1);
  globRow->addWidget(m_excludeEdit, 1);
  controlsGrid->addLayout(globRow, 2, 0, 1, 3);

  // Row 3: Full-width status & regex validation bar
  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("findInFilesStatusLabel"));
  m_statusLabel->setMinimumWidth(0);
  controlsGrid->addWidget(m_statusLabel, 3, 0, 1, 3);

  controlsGrid->setColumnStretch(0, 1);
  rootLayout->addLayout(controlsGrid);

  m_resultsTree = new EmptyStateItemView<QTreeWidget>(
      [this]() {
        if (m_hasCompletedSearch && !m_lastRequest.query.isEmpty()) {
          return tr("No matches found for \"%1\".").arg(m_lastRequest.query);
        }
        return tr("Enter a search term above to find matches across your workspace.");
      },
      this);
  m_resultsTree->setObjectName(QStringLiteral("findInFilesResultsTree"));
  m_resultsTree->setColumnCount(2);
  m_resultsTree->setHeaderLabels({tr("File / Location"), tr("Preview")});
  m_resultsTree->setUniformRowHeights(true);
  m_resultsTree->setAlternatingRowColors(true);
  m_resultsTree->header()->setStretchLastSection(true);
  m_resultsTree->header()->setSectionResizeMode(0, QHeaderView::Interactive);
  m_resultsTree->setColumnWidth(0, 220);
  rootLayout->addWidget(m_resultsTree, 1);

  m_searchWatcher = new QFutureWatcher<WorkspaceReplaceResult>(this);
  connect(m_searchWatcher, &QFutureWatcherBase::finished, this, [this]() {
    if (m_inFlightGen != m_generation->load(std::memory_order_acquire)) return;
    const WorkspaceReplaceResult res = m_searchWatcher->result();
    if (res.cancelled) return;
    applyResultToTree(res);
  });

  m_replaceWatcher = new QFutureWatcher<WorkspaceReplaceResult>(this);
  connect(m_replaceWatcher, &QFutureWatcherBase::finished, this, [this]() {
    m_replaceInFlight = false;
    const WorkspaceReplaceResult applied = m_replaceWatcher->result();
    if (!applied.modifiedFiles.isEmpty()) {
      emit filesModified(applied.modifiedFiles);
    }
    if (!applied.valid) {
      setStatusMessage(tr("Replace failed: %1").arg(applied.errorString), true);
      updateActionStates();
      return;
    }
    setStatusMessage(tr("Replaced %1 occurrences in %2 files")
                         .arg(applied.replacedMatchCount)
                         .arg(applied.modifiedFiles.size()),
                     false);
    updateActionStates();
    runSearch();
  });

  connect(m_findBtn, &QPushButton::clicked, this, &FindInFilesDockWidget::runSearch);
  connect(m_queryEdit, &QLineEdit::returnPressed, this, &FindInFilesDockWidget::runSearch);
  connect(m_replaceEdit, &QLineEdit::returnPressed, this, &FindInFilesDockWidget::replaceChecked);
  connect(m_includeEdit, &QLineEdit::returnPressed, this, &FindInFilesDockWidget::runSearch);
  connect(m_excludeEdit, &QLineEdit::returnPressed, this, &FindInFilesDockWidget::runSearch);
  connect(m_replaceCheckedBtn, &QPushButton::clicked, this, &FindInFilesDockWidget::replaceChecked);
  connect(m_replaceAllBtn, &QPushButton::clicked, this, &FindInFilesDockWidget::replaceAll);

  connect(m_resultsTree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
    if (!item) return;
    const QString absPath = item->data(0, Qt::UserRole).toString();
    const int line = item->data(0, Qt::UserRole + 1).toInt();
    const int col = item->data(0, Qt::UserRole + 2).toInt();
    if (!absPath.isEmpty() && line > 0) {
      emit navigateToMatchRequested(absPath, line, col);
    }
  });

  reloadStyle();
  updateActionStates();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString&) {
    ThemeManager::syncOrDeferTheme(this, [this]() { reloadStyle(); });
  });
}

FindInFilesDockWidget::~FindInFilesDockWidget() {
  m_generation->fetch_add(1, std::memory_order_acq_rel);
  if (m_searchWatcher && m_searchWatcher->isRunning()) {
    m_searchWatcher->waitForFinished();
  }
  if (m_replaceWatcher && m_replaceWatcher->isRunning()) {
    m_replaceWatcher->waitForFinished();
  }
}

void FindInFilesDockWidget::setWorkspaceRoot(const QString& rootPath) {
  m_workspaceRoot = rootPath.trimmed();
}

void FindInFilesDockWidget::setWorkspaceRootResolver(std::function<QString()> resolver) {
  m_workspaceRootResolver = std::move(resolver);
  if ((m_workspaceRoot.isEmpty() || !QDir(m_workspaceRoot).exists()) && m_workspaceRootResolver) {
    const QString resolved = m_workspaceRootResolver().trimmed();
    if (!resolved.isEmpty()) m_workspaceRoot = resolved;
  }
}

QString FindInFilesDockWidget::effectiveWorkspaceRoot() const {
  if (!m_workspaceRoot.isEmpty() && QDir(m_workspaceRoot).exists()) {
    return m_workspaceRoot;
  }
  if (m_workspaceRootResolver) {
    const QString resolved = m_workspaceRootResolver().trimmed();
    if (!resolved.isEmpty()) return resolved;
  }
  return m_workspaceRoot;
}

void FindInFilesDockWidget::syncEmptyState() {
  if (!m_resultsTree) return;
  static_cast<EmptyStateItemView<QTreeWidget>*>(m_resultsTree)->syncEmptyStateProperty();
  if (m_resultsTree->viewport()) m_resultsTree->viewport()->update();
}

void FindInFilesDockWidget::focusInputs(bool focusReplace, const QString& seedQuery) {
  if (!seedQuery.isEmpty() && m_queryEdit) {
    m_queryEdit->setText(seedQuery);
  }
  QLineEdit* target = (focusReplace && m_replaceEdit) ? m_replaceEdit : m_queryEdit;
  if (target) {
    target->setFocus(Qt::ShortcutFocusReason);
    target->selectAll();
  }
}

void FindInFilesDockWidget::searchWithOptions(const QString& query,
                                              const gridlock::core::utils::SearchMatchOptions& options,
                                              gridlock::core::utils::FindFocusTarget focusTarget) {
  if (m_queryEdit) m_queryEdit->setText(query);
  if (m_caseBtn) m_caseBtn->setChecked(options.caseSensitive);
  if (m_wholeWordBtn) m_wholeWordBtn->setChecked(options.wholeWord);
  if (m_regexBtn) m_regexBtn->setChecked(options.useRegex);
  focusInputs(focusTarget == gridlock::core::utils::FindFocusTarget::ReplaceInput);
  if (!query.isEmpty()) runSearch();
}

void FindInFilesDockWidget::runSearch() {
  if (!m_queryEdit || m_replaceInFlight) return;
  const uint64_t gen = m_generation->fetch_add(1, std::memory_order_acq_rel) + 1;
  const QString query = m_queryEdit->text();
  if (query.isEmpty()) {
    m_hasCompletedSearch = false;
    m_resultsTree->clear();
    m_lastPreview = WorkspaceReplaceResult{};
    setStatusMessage(tr("Enter a search query"), false);
    syncEmptyState();
    updateActionStates();
    return;
  }

  const QString resolvedRoot = effectiveWorkspaceRoot();
  if (!resolvedRoot.isEmpty()) m_workspaceRoot = resolvedRoot;
  if (resolvedRoot.isEmpty() || !QDir(resolvedRoot).exists()) {
    m_hasCompletedSearch = false;
    m_resultsTree->clear();
    m_lastPreview = WorkspaceReplaceResult{};
    setStatusMessage(tr("No workspace directory open"), true);
    syncEmptyState();
    updateActionStates();
    return;
  }

  WorkspaceReplaceRequest req;
  req.workspaceRoot = resolvedRoot;
  req.query = query;
  req.replacement = m_replaceEdit ? m_replaceEdit->text() : QString();
  req.includeGlobs = m_includeEdit ? m_includeEdit->text() : QString();
  req.excludeGlobs = m_excludeEdit ? m_excludeEdit->text() : QString();
  req.options = SearchMatchOptions{
      m_caseBtn && m_caseBtn->isChecked(),
      m_wholeWordBtn && m_wholeWordBtn->isChecked(),
      m_regexBtn && m_regexBtn->isChecked()};

  QString err;
  if (!WorkspaceReplaceEngine::validateQuery(req.query, req.options, &err)) {
    m_hasCompletedSearch = false;
    m_resultsTree->clear();
    m_lastPreview = WorkspaceReplaceResult{};
    setStatusMessage(tr("Invalid pattern: %1").arg(err), true);
    syncEmptyState();
    updateActionStates();
    return;
  }

  m_inFlightGen = gen;
  m_lastRequest = req;
  m_lastPreview = WorkspaceReplaceResult{};
  updateActionStates();
  setStatusMessage(tr("Searching..."), false);

  auto genPtr = m_generation;
  m_searchWatcher->setFuture(QtConcurrent::run([req, genPtr, gen]() {
    return WorkspaceReplaceEngine::preview(req, genPtr.get(), gen);
  }));
}

void FindInFilesDockWidget::applyResultToTree(const WorkspaceReplaceResult& result) {
  if (result.cancelled) return;
  m_lastPreview = result;
  m_resultsTree->clear();
  if (!result.valid) {
    m_hasCompletedSearch = false;
    setStatusMessage(tr("Invalid pattern: %1").arg(result.errorString), true);
    syncEmptyState();
    updateActionStates();
    return;
  }
  if (result.timedOut) {
    m_hasCompletedSearch = false;
    setStatusMessage(tr("Search timed out: %1")
                         .arg(result.errorString.isEmpty()
                                  ? tr("regex evaluation exceeded time budget")
                                  : result.errorString),
                     true);
    syncEmptyState();
    updateActionStates();
    return;
  }
  m_hasCompletedSearch = true;

  const QFont uiF = ThemeManager::uiFont();
  const QFont codeF = ThemeManager::codeFont();
  const QSignalBlocker blockTree(m_resultsTree);

  for (int fi = 0; fi < result.files.size(); ++fi) {
    const WorkspaceReplaceFileResult& f = result.files[fi];
    auto* fileItem = new QTreeWidgetItem(m_resultsTree);
    fileItem->setText(0, QStringLiteral("%1 (%2)").arg(f.relPath).arg(f.matches.size()));
    fileItem->setToolTip(0, f.absPath);
    fileItem->setFont(0, uiF);
    fileItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
    fileItem->setCheckState(0, Qt::Checked);
    fileItem->setData(0, Qt::UserRole, f.absPath);
    fileItem->setData(0, Qt::UserRole + 3, fi);

    for (int mi = 0; mi < f.matches.size(); ++mi) {
      const WorkspaceReplaceMatch& m = f.matches[mi];
      auto* child = new QTreeWidgetItem(fileItem);
      child->setText(0, QStringLiteral("L%1:%2").arg(m.lineNumber).arg(m.column + 1));
      child->setText(1, m.lineText);
      child->setFont(0, uiF);
      child->setFont(1, codeF);
      child->setToolTip(1, QStringLiteral("%1 -> %2").arg(m.lineText, m.replacementPreview));
      child->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
      child->setCheckState(0, m.checked ? Qt::Checked : Qt::Unchecked);
      child->setData(0, Qt::UserRole, f.absPath);
      child->setData(0, Qt::UserRole + 1, m.lineNumber);
      child->setData(0, Qt::UserRole + 2, m.column);
      child->setData(0, Qt::UserRole + 3, mi);
    }
    fileItem->setExpanded(true);
  }

  setStatusMessage(tr("%1 matches in %2 files")
                       .arg(result.totalMatchCount)
                       .arg(result.files.size()),
                   false);
  syncEmptyState();
  updateActionStates();
}

void FindInFilesDockWidget::executeReplace(bool onlyChecked) {
  if (m_replaceInFlight || !m_lastPreview.valid || m_lastPreview.files.isEmpty()) return;

  WorkspaceReplaceRequest req = m_lastRequest;
  req.replacement = m_replaceEdit ? m_replaceEdit->text() : QString();
  WorkspaceReplaceResult toApply = m_lastPreview;

  int targetMatchCount = 0;
  int targetFileCount = 0;
  if (onlyChecked) {
    for (int i = 0; i < m_resultsTree->topLevelItemCount(); ++i) {
      QTreeWidgetItem* fileItem = m_resultsTree->topLevelItem(i);
      const int fi = fileItem ? fileItem->data(0, Qt::UserRole + 3).toInt() : -1;
      if (fi < 0 || fi >= toApply.files.size()) continue;
      int fileChecked = 0;
      for (int c = 0; c < fileItem->childCount(); ++c) {
        QTreeWidgetItem* child = fileItem->child(c);
        const int mi = child ? child->data(0, Qt::UserRole + 3).toInt() : -1;
        if (mi >= 0 && mi < toApply.files[fi].matches.size()) {
          const bool checked = (child->checkState(0) == Qt::Checked);
          toApply.files[fi].matches[mi].checked = checked;
          if (checked) ++fileChecked;
        }
      }
      if (fileChecked > 0) {
        ++targetFileCount;
        targetMatchCount += fileChecked;
      }
    }
    if (targetMatchCount == 0) {
      setStatusMessage(tr("No checked matches to replace"), false);
      return;
    }
  } else {
    for (WorkspaceReplaceFileResult& f : toApply.files) {
      if (!f.matches.isEmpty()) ++targetFileCount;
      for (WorkspaceReplaceMatch& m : f.matches) {
        m.checked = true;
        ++targetMatchCount;
      }
    }
    if (targetMatchCount == 0) return;
    if (!property("skipReplaceAllConfirmation").toBool()) {
      const auto answer = QMessageBox::question(
          this, tr("Confirm Replace All"),
          tr("Replace %1 occurrences across %2 files?").arg(targetMatchCount).arg(targetFileCount),
          QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
      if (answer != QMessageBox::Yes) return;
    }
  }

  m_replaceInFlight = true;
  updateActionStates();
  setStatusMessage(tr("Replacing..."), false);

  m_replaceWatcher->setFuture(QtConcurrent::run([req, toApply]() {
    return WorkspaceReplaceEngine::apply(req, toApply);
  }));
}

void FindInFilesDockWidget::setStatusMessage(const QString& text, bool isError) {
  if (!m_statusLabel) return;
  m_statusLabel->setText(text);
  if (m_statusLabel->property("statusError").toBool() != isError) {
    m_statusLabel->setProperty("statusError", isError);
    if (QStyle* st = m_statusLabel->style()) {
      st->unpolish(m_statusLabel);
      st->polish(m_statusLabel);
    }
    m_statusLabel->update();
  }
}

void FindInFilesDockWidget::replaceChecked() { executeReplace(true); }
void FindInFilesDockWidget::replaceAll() { executeReplace(false); }

void FindInFilesDockWidget::updateActionStates() {
  const bool hasHits = !m_replaceInFlight && m_lastPreview.valid && !m_lastPreview.timedOut &&
                       !m_lastPreview.cancelled && m_lastPreview.totalMatchCount > 0;
  if (m_findBtn) m_findBtn->setEnabled(!m_replaceInFlight);
  if (m_replaceCheckedBtn) m_replaceCheckedBtn->setEnabled(hasHits);
  if (m_replaceAllBtn) m_replaceAllBtn->setEnabled(hasHits);
}

void FindInFilesDockWidget::reloadStyle() {
  const auto pal = ThemeManager::activePalette();
  const QFont uiF = ThemeManager::uiFont();
  const QFont codeF = ThemeManager::codeFont();
  const QString uiStack = ThemeManager::uiFontCssStack();
  const qreal uiPt = (std::max)(8.5, uiF.pointSizeF());
  const qreal pillPt = (std::max)(8.0, uiPt - 0.5);

  setFont(uiF);
  if (m_resultsTree) {
    m_resultsTree->setFont(uiF);
    for (int i = 0; i < m_resultsTree->topLevelItemCount(); ++i) {
      QTreeWidgetItem* fItem = m_resultsTree->topLevelItem(i);
      if (!fItem) continue;
      fItem->setFont(0, uiF);
      for (int c = 0; c < fItem->childCount(); ++c) {
        if (QTreeWidgetItem* child = fItem->child(c)) {
          child->setFont(0, uiF);
          child->setFont(1, codeF);
        }
      }
    }
  }

  const QColor canvasCol(pal.canvasHex);
  const QColor altRowCol(pal.altRowHex);
  const QColor textCol(pal.textHex);
  const QColor mutedCol(pal.mutedTextHex);
  const QColor selBgCol(pal.selectionBgHex);
  const QColor selFgCol(pal.selectionTextHex);

  const QString accentHoverHex =
      pal.isDark ? QColor(pal.accentHex).lighter(112).name() : QColor(pal.accentHex).darker(112).name();
  const QString qss = QStringLiteral(
      "QWidget#FindInFilesDock { background-color: %1; color: %2; font-family: %8; font-size: %9pt; }"
      "QWidget#FindInFilesDock QLineEdit { background-color: %3; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 6px; selection-background-color: %5; selection-color: %6; font-family: %8; font-size: %9pt; }"
      "QWidget#FindInFilesDock QLineEdit:focus { border: 1px solid %5; }"
      "QWidget#FindInFilesDock QPushButton { background-color: %17; color: %2; border: 1px solid %4; border-radius: 3px; padding: 3px 10px; font-family: %8; font-size: %9pt; font-weight: 400; text-transform: none; }"
      "QWidget#FindInFilesDock QPushButton:hover { background-color: %7; border-color: %5; }"
      "QWidget#FindInFilesDock QPushButton:focus { border: 1.5px solid %5; outline: none; }"
      "QWidget#FindInFilesDock QPushButton:disabled { background-color: %14; color: %15; border-color: %4; }"
      "QWidget#FindInFilesDock QToolButton[gl_search_filter_pill=\"true\"] {"
      "  background-color: %17; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 6px; font-family: %8; font-size: %10pt; font-weight: 400; text-transform: none; }"
      "QWidget#FindInFilesDock QToolButton[gl_search_filter_pill=\"true\"]:hover { background-color: %7; border-color: %5; }"
      "QWidget#FindInFilesDock QToolButton[gl_search_filter_pill=\"true\"]:focus { border: 1.5px solid %5; outline: none; }"
      "QWidget#FindInFilesDock QToolButton[gl_search_filter_pill=\"true\"]:checked {"
      "  background-color: %5; color: %6; border: 1px solid %5; font-weight: 600; }"
      "QWidget#FindInFilesDock QToolButton[gl_search_filter_pill=\"true\"]:checked:hover {"
      "  background-color: %13; color: %6; border: 1px solid %13; font-weight: 600; }"
      "QWidget#FindInFilesDock QTreeWidget#findInFilesResultsTree {"
      "  background-color: %1; alternate-background-color: %11; color: %2; border: 1px solid %4; selection-background-color: %18; selection-color: %19; font-family: %8; font-size: %9pt; }"
      "QWidget#FindInFilesDock QTreeWidget#findInFilesResultsTree::item { color: %2; }"
      "QWidget#FindInFilesDock QTreeWidget#findInFilesResultsTree::item:hover { background-color: %7; color: %2; }"
      "QWidget#FindInFilesDock QTreeWidget#findInFilesResultsTree::item:selected,"
      "QWidget#FindInFilesDock QTreeWidget#findInFilesResultsTree::item:selected:active,"
      "QWidget#FindInFilesDock QTreeWidget#findInFilesResultsTree::item:selected:!active { background-color: %18; color: %19; }"
      "QWidget#FindInFilesDock QTreeWidget#findInFilesResultsTree QHeaderView::section {"
      "  background-color: %20; color: %2; border-right: 1px solid %4; border-bottom: 1px solid %4; padding: 2px 6px; font-family: %8; font-size: %9pt; font-weight: 600; }"
      "QWidget#FindInFilesDock QLabel#findInFilesStatusLabel { background-color: transparent; color: %12; font-family: %8; font-size: %10pt; }"
      "QWidget#FindInFilesDock QLabel#findInFilesStatusLabel[statusError=\"true\"] { color: %16; font-weight: 600; }")
                          .arg(pal.canvasHex, pal.textHex, pal.inputHex, pal.borderHex,
                               pal.accentHex, pal.accentTextHex, pal.hoverHex, uiStack)
                          .arg(uiPt, 0, 'f', 1)
                          .arg(pillPt, 0, 'f', 1)
                          .arg(pal.altRowHex, pal.mutedTextHex, accentHoverHex,
                               pal.disabledBgHex, pal.disabledTextHex, pal.errorHex)
                          .arg(pal.surfaceHex, pal.selectionBgHex, pal.selectionTextHex, pal.headerHex);
  if (styleSheet() != qss) {
    setStyleSheet(qss);
    if (QStyle* st = style()) {
      st->unpolish(this);
      st->polish(this);
    }
    update();
    if (m_resultsTree && m_resultsTree->viewport()) {
      m_resultsTree->viewport()->update();
    }
  }

  // Apply explicit child palettes after setStyleSheet/polish so Qt 6.8 QStyleSheetStyle
  // polish passes do not overwrite QLineEdit/QTreeWidget Base/Text roles.
  auto applyEditPalette = [&](QLineEdit* edit) {
    if (!edit) return;
    QPalette ep = edit->palette();
    ep.setColor(QPalette::Base, QColor(pal.inputHex));
    ep.setColor(QPalette::Text, textCol);
    ep.setColor(QPalette::PlaceholderText, mutedCol);
    edit->setPalette(ep);
  };
  applyEditPalette(m_queryEdit);
  applyEditPalette(m_replaceEdit);
  applyEditPalette(m_includeEdit);
  applyEditPalette(m_excludeEdit);

  if (m_resultsTree) {
    QPalette tp = m_resultsTree->palette();
    tp.setColor(QPalette::Base, canvasCol);
    tp.setColor(QPalette::AlternateBase, altRowCol);
    tp.setColor(QPalette::Window, canvasCol);
    tp.setColor(QPalette::WindowText, textCol);
    tp.setColor(QPalette::Text, textCol);
    tp.setColor(QPalette::Highlight, selBgCol);
    tp.setColor(QPalette::HighlightedText, selFgCol);
    m_resultsTree->setPalette(tp);
    if (m_resultsTree->viewport()) {
      m_resultsTree->viewport()->setPalette(tp);
    }
  }
}

}  // namespace gridlock::ui
