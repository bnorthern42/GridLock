/**
 * @file CodeDiagnosticsPanel.cpp
 * @brief Implementation of `CodeDiagnosticsPanel` aggregating `clangd` and `fortls` diagnostics.
 */

#include "CodeDiagnosticsPanel.hpp"

#include "QtAwesome.h"

#include "../../core/lsp/FortlsLspClient.hpp"
#include "../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QAbstractItemView>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QShowEvent>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

constexpr int kRoleIsDiagnosticRow = Qt::UserRole;
constexpr int kRoleFilePath = Qt::UserRole + 1;
constexpr int kRoleLineOneBased = Qt::UserRole + 2;
constexpr int kRoleColZeroBased = Qt::UserRole + 3;
constexpr int kRoleEndColZeroBased = Qt::UserRole + 4;

[[nodiscard]] QString normalizeDiagPath(const QString& filePath) {
  if (filePath.isEmpty()) return {};
  const QString cleaned = core::lsp_code_action::normalizeUriOrPath(filePath);
  const QFileInfo fi(cleaned);
  const QString canon = fi.exists() ? fi.canonicalFilePath() : QString();
  return canon.isEmpty() ? QDir::cleanPath(fi.absoluteFilePath()) : canon;
}

[[nodiscard]] bool matchesSeverityFilter(int severity,
                                         CodeDiagnosticsPanel::SeverityFilter filter) noexcept {
  switch (filter) {
    case CodeDiagnosticsPanel::SeverityFilter::All:
      return true;
    case CodeDiagnosticsPanel::SeverityFilter::Errors:
      return severity <= 1;
    case CodeDiagnosticsPanel::SeverityFilter::Warnings:
      return severity == 2;
    case CodeDiagnosticsPanel::SeverityFilter::InfoAndHints:
      return severity >= 3;
  }
  return true;
}

[[nodiscard]] bool diagnosticHasQuickFixHint(const QString& filePath,
                                             const core::LspDiagnostic& diag) {
  if (diag.message.contains(QStringLiteral("(fix available)"), Qt::CaseInsensitive) ||
      diag.message.contains(QStringLiteral("did you mean"), Qt::CaseInsensitive)) {
    return true;
  }
  QFile f(filePath);
  if (!f.exists() || f.size() > 512 * 1024 || !f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return false;
  }
  const QString src = QString::fromUtf8(f.readAll());
  const int zeroLine = (std::max)(0, diag.line - 1);
  const core::LspRange range{{zeroLine, (std::max)(0, diag.column)},
                             {zeroLine, (std::max)(diag.column, diag.endColumn)}};
  return !core::lsp_code_action::synthesizeLocalQuickFixes(filePath, src, range, {diag}).isEmpty();
}

}  // namespace

CodeDiagnosticsPanel::CodeDiagnosticsPanel(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("CodeDiagnosticsDock"));
  setupUi();
  reloadStyle();

  connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::diagnosticsPublished, this,
          [this](const QString& filePath, const QVector<core::LspDiagnostic>& diagnostics) {
            setDiagnosticsForFile(QStringLiteral("clangd"), filePath, diagnostics);
          });
  connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::diagnosticsPublished, this,
          [this](const QString& filePath, const QVector<core::LspDiagnostic>& diagnostics) {
            setDiagnosticsForFile(QStringLiteral("fortls"), filePath, diagnostics);
          });
}

void CodeDiagnosticsPanel::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 4, 6, 4);
  root->setSpacing(4);

  auto* toolbarRow = new QHBoxLayout();
  toolbarRow->setContentsMargins(2, 2, 2, 2);
  toolbarRow->setSpacing(6);

  auto makeFilterPill = [this](const QString& objName, const QString& text, SeverityFilter mode) {
    auto* btn = new QToolButton(this);
    btn->setObjectName(objName);
    btn->setProperty("gl_diag_filter_pill", true);
    btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    btn->setIconSize(QSize(13, 13));
    btn->setCheckable(true);
    btn->setText(text);
    btn->setCursor(Qt::PointingHandCursor);
    connect(btn, &QToolButton::clicked, this, [this, mode]() { setSeverityFilter(mode); });
    return btn;
  };

  m_allBtn = makeFilterPill(QStringLiteral("codeDiagFilterAllBtn"), tr("All (0)"), SeverityFilter::All);
  m_allBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
  m_allBtn->setChecked(true);

  m_errorsBtn = makeFilterPill(QStringLiteral("codeDiagFilterErrorsBtn"), tr("Errors (0)"),
                               SeverityFilter::Errors);
  m_warningsBtn = makeFilterPill(QStringLiteral("codeDiagFilterWarningsBtn"), tr("Warnings (0)"),
                                 SeverityFilter::Warnings);
  m_infoBtn = makeFilterPill(QStringLiteral("codeDiagFilterInfoBtn"), tr("Info/Hints (0)"),
                             SeverityFilter::InfoAndHints);

  m_filterEdit = new QLineEdit(this);
  m_filterEdit->setObjectName(QStringLiteral("codeDiagFilterInput"));
  m_filterEdit->setPlaceholderText(tr("Filter diagnostics by message or file..."));
  m_filterEdit->setClearButtonEnabled(true);
  m_filterEdit->setMinimumWidth(180);
  connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
    m_filterText = text.trimmed();
    rebuildTree();
  });

  m_collapseAllBtn = new QPushButton(tr("Collapse All"), this);
  m_collapseAllBtn->setObjectName(QStringLiteral("codeDiagCollapseAllBtn"));
  m_collapseAllBtn->setToolTip(tr("Collapse all file diagnostic groups"));
  connect(m_collapseAllBtn, &QPushButton::clicked, this, [this]() {
    if (m_tree) m_tree->collapseAll();
  });

  m_clearBtn = new QPushButton(tr("Clear"), this);
  m_clearBtn->setObjectName(QStringLiteral("codeDiagClearBtn"));
  m_clearBtn->setToolTip(tr("Clear all listed LSP code diagnostics"));
  connect(m_clearBtn, &QPushButton::clicked, this, &CodeDiagnosticsPanel::clearAll);

  toolbarRow->addWidget(m_allBtn);
  toolbarRow->addWidget(m_errorsBtn);
  toolbarRow->addWidget(m_warningsBtn);
  toolbarRow->addWidget(m_infoBtn);
  toolbarRow->addWidget(m_filterEdit, 1);
  toolbarRow->addWidget(m_collapseAllBtn);
  toolbarRow->addWidget(m_clearBtn);
  root->addLayout(toolbarRow);

  m_tree = new QTreeWidget(this);
  m_tree->setObjectName(QStringLiteral("codeDiagnosticsTree"));
  m_tree->setColumnCount(5);
  m_tree->setHeaderLabels(
      {tr("Severity"), tr("Message"), tr("Location"), tr("Source"), tr("Quick Fix")});
  m_tree->setRootIsDecorated(true);
  m_tree->setAlternatingRowColors(true);
  m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
  m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_tree->setUniformRowHeights(true);
  m_tree->setFrameShape(QFrame::NoFrame);
  m_tree->installEventFilter(this);

  if (QHeaderView* hdr = m_tree->header()) {
    hdr->setStretchLastSection(false);
    hdr->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(1, QHeaderView::Stretch);
    hdr->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(4, QHeaderView::ResizeToContents);
  }

  connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int col) {
    Q_UNUSED(col);
    if (item && item->data(0, kRoleIsDiagnosticRow).toBool()) {
      emitActivationForItem(item, false);
    }
  });
  connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
    if (item && item->data(0, kRoleIsDiagnosticRow).toBool()) {
      emitActivationForItem(item, false);
    }
  });

  root->addWidget(m_tree, 1);
  updateFilterButtonLabels();
}

void CodeDiagnosticsPanel::setDiagnosticsForFile(const QString& sourceName,
                                                 const QString& filePath,
                                                 const QVector<core::LspDiagnostic>& diagnostics) {
  const QString normPath = normalizeDiagPath(filePath);
  if (normPath.isEmpty()) return;

  if (diagnostics.isEmpty()) {
    if (m_entriesByPath.remove(normPath) > 0) {
      recomputeCounts();
      rebuildTree();
    }
    return;
  }

  QVector<core::LspDiagnostic> sorted = diagnostics;
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const core::LspDiagnostic& a, const core::LspDiagnostic& b) {
                     if (a.line != b.line) return a.line < b.line;
                     if (a.column != b.column) return a.column < b.column;
                     return a.severity < b.severity;
                   });

  m_entriesByPath.insert(normPath, FileDiagEntry{
                                       .sourceName = sourceName.isEmpty() ? QStringLiteral("lsp")
                                                                          : sourceName,
                                       .filePath = normPath,
                                       .diagnostics = std::move(sorted),
                                   });
  recomputeCounts();
  rebuildTree();
}

void CodeDiagnosticsPanel::clearDiagnosticsForFile(const QString& filePath) {
  const QString normPath = normalizeDiagPath(filePath);
  if (normPath.isEmpty()) return;
  if (m_entriesByPath.remove(normPath) > 0) {
    recomputeCounts();
    rebuildTree();
  }
}

void CodeDiagnosticsPanel::clearAll() {
  if (m_entriesByPath.isEmpty()) return;
  m_entriesByPath.clear();
  recomputeCounts();
  rebuildTree();
}

void CodeDiagnosticsPanel::focusFilterInput() {
  if (m_filterEdit) {
    m_filterEdit->setFocus();
    m_filterEdit->selectAll();
  }
}

void CodeDiagnosticsPanel::setSeverityFilter(SeverityFilter filter) {
  if (m_severityFilter == filter) {
    if (m_allBtn) m_allBtn->setChecked(filter == SeverityFilter::All);
    if (m_errorsBtn) m_errorsBtn->setChecked(filter == SeverityFilter::Errors);
    if (m_warningsBtn) m_warningsBtn->setChecked(filter == SeverityFilter::Warnings);
    if (m_infoBtn) m_infoBtn->setChecked(filter == SeverityFilter::InfoAndHints);
    return;
  }
  m_severityFilter = filter;
  if (m_allBtn) m_allBtn->setChecked(filter == SeverityFilter::All);
  if (m_errorsBtn) m_errorsBtn->setChecked(filter == SeverityFilter::Errors);
  if (m_warningsBtn) m_warningsBtn->setChecked(filter == SeverityFilter::Warnings);
  if (m_infoBtn) m_infoBtn->setChecked(filter == SeverityFilter::InfoAndHints);
  rebuildTree();
}

void CodeDiagnosticsPanel::recomputeCounts() {
  int errs = 0;
  int warns = 0;
  int infos = 0;
  for (auto it = m_entriesByPath.cbegin(); it != m_entriesByPath.cend(); ++it) {
    for (const core::LspDiagnostic& d : it->diagnostics) {
      if (d.severity <= 1) {
        ++errs;
      } else if (d.severity == 2) {
        ++warns;
      } else {
        ++infos;
      }
    }
  }
  const bool changed =
      (errs != m_errorCount || warns != m_warningCount || infos != m_infoHintCount);
  m_errorCount = errs;
  m_warningCount = warns;
  m_infoHintCount = infos;
  updateFilterButtonLabels();
  if (changed) {
    emit countsChanged(m_errorCount, m_warningCount, m_infoHintCount);
  }
}

void CodeDiagnosticsPanel::updateFilterButtonLabels() {
  if (m_allBtn) m_allBtn->setText(tr("All (%1)").arg(totalCount()));
  if (m_errorsBtn) m_errorsBtn->setText(tr("Errors (%1)").arg(m_errorCount));
  if (m_warningsBtn) m_warningsBtn->setText(tr("Warnings (%1)").arg(m_warningCount));
  if (m_infoBtn) m_infoBtn->setText(tr("Info/Hints (%1)").arg(m_infoHintCount));
}

void CodeDiagnosticsPanel::rebuildTree() {
  if (!m_tree) return;
  m_tree->clear();

  const auto pal = core::ThemeManager::activePalette();
  const QIcon errIcon =
      core::ThemeManager::faIcon(fa::fa_solid, fa::fa_circle_exclamation, QColor(pal.errorHex));
  const QIcon warnIcon =
      core::ThemeManager::faIcon(fa::fa_solid, fa::fa_triangle_exclamation, QColor(pal.warningHex));
  const QIcon infoIcon =
      core::ThemeManager::faIcon(fa::fa_solid, fa::fa_circle_info, QColor(pal.infoHex));
  const QIcon hintIcon =
      core::ThemeManager::faIcon(fa::fa_regular, fa::fa_comment_dots, QColor(pal.mutedTextHex));
  const QIcon fileIcon =
      core::ThemeManager::faIcon(fa::fa_regular, fa::fa_file_code, QColor(pal.mutedTextHex));
  const QIcon fixIcon =
      core::ThemeManager::faIcon(fa::fa_solid, fa::fa_wand_magic_sparkles, QColor(pal.accentHex));

  QStringList paths = m_entriesByPath.keys();
  std::sort(paths.begin(), paths.end(), [](const QString& a, const QString& b) {
    return QFileInfo(a).fileName().compare(QFileInfo(b).fileName(), Qt::CaseInsensitive) < 0;
  });

  for (const QString& path : paths) {
    const FileDiagEntry& entry = m_entriesByPath.value(path);
    const QString baseName = QFileInfo(path).fileName();

    QVector<core::LspDiagnostic> matched;
    for (const core::LspDiagnostic& d : entry.diagnostics) {
      if (!matchesSeverityFilter(d.severity, m_severityFilter)) continue;
      if (!m_filterText.isEmpty()) {
        const bool matchMsg = d.message.contains(m_filterText, Qt::CaseInsensitive);
        const bool matchFile = path.contains(m_filterText, Qt::CaseInsensitive);
        if (!matchMsg && !matchFile) continue;
      }
      matched.append(d);
    }
    if (matched.isEmpty()) continue;

    auto* fileItem = new QTreeWidgetItem(m_tree);
    fileItem->setIcon(0, fileIcon);
    fileItem->setText(0, QStringLiteral("%1 (%2)").arg(baseName).arg(matched.size()));
    fileItem->setText(1, path);
    fileItem->setToolTip(0, path);
    fileItem->setToolTip(1, path);
    fileItem->setData(0, kRoleIsDiagnosticRow, false);
    QFont fileFont = fileItem->font(0);
    fileFont.setBold(true);
    fileItem->setFont(0, fileFont);
    fileItem->setForeground(1, QColor(pal.mutedTextHex));

    for (const core::LspDiagnostic& d : matched) {
      auto* child = new QTreeWidgetItem(fileItem);
      const QString sevText = (d.severity <= 1)   ? tr("Error")
                              : (d.severity == 2) ? tr("Warning")
                              : (d.severity == 3) ? tr("Info")
                                                  : tr("Hint");
      const QIcon& sevIcon = (d.severity <= 1)   ? errIcon
                             : (d.severity == 2) ? warnIcon
                             : (d.severity == 3) ? infoIcon
                                                 : hintIcon;
      const QColor sevCol = (d.severity <= 1)   ? QColor(pal.errorHex)
                            : (d.severity == 2) ? QColor(pal.warningHex)
                            : (d.severity == 3) ? QColor(pal.infoHex)
                                                : QColor(pal.mutedTextHex);

      const int lineOneBased = (std::max)(1, d.line);
      const int colZeroBased = (std::max)(0, d.column);
      const int endColZeroBased = (std::max)(colZeroBased, d.endColumn);
      const QString msgSingleLine = d.message.simplified();
      const QString locText =
          QStringLiteral("%1:%2:%3").arg(baseName).arg(lineOneBased).arg(colZeroBased + 1);

      child->setIcon(0, sevIcon);
      child->setText(0, sevText);
      child->setForeground(0, sevCol);
      child->setText(1, msgSingleLine);
      child->setToolTip(1, d.message);
      child->setText(2, locText);
      child->setToolTip(2, QStringLiteral("%1:%2:%3").arg(path).arg(lineOneBased).arg(colZeroBased + 1));
      child->setText(3, entry.sourceName);

      child->setData(0, kRoleIsDiagnosticRow, true);
      child->setData(0, kRoleFilePath, path);
      child->setData(0, kRoleLineOneBased, lineOneBased);
      child->setData(0, kRoleColZeroBased, colZeroBased);
      child->setData(0, kRoleEndColZeroBased, endColZeroBased);

      if (diagnosticHasQuickFixHint(path, d)) {
        auto* fixBtn = new QToolButton(m_tree);
        fixBtn->setObjectName(QStringLiteral("codeDiagInlineFixBtn"));
        fixBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        fixBtn->setIconSize(QSize(12, 12));
        fixBtn->setIcon(fixIcon);
        fixBtn->setText(tr("Fix"));
        fixBtn->setCursor(Qt::PointingHandCursor);
        fixBtn->setToolTip(tr("Jump to diagnostic and open Code Actions"));
        connect(fixBtn, &QToolButton::clicked, this,
                [this, path, lineOneBased, colZeroBased, endColZeroBased]() {
                  emit diagnosticActivated(path, lineOneBased, colZeroBased, endColZeroBased);
                  emit fixDiagnosticRequested(path, lineOneBased, colZeroBased, endColZeroBased);
                });
        m_tree->setItemWidget(child, 4, fixBtn);
      }
    }
    fileItem->setExpanded(true);
  }
}

void CodeDiagnosticsPanel::emitActivationForItem(QTreeWidgetItem* item, bool requestFix) {
  if (!item || !item->data(0, kRoleIsDiagnosticRow).toBool()) return;
  const QString path = item->data(0, kRoleFilePath).toString();
  const int line = item->data(0, kRoleLineOneBased).toInt();
  const int col = item->data(0, kRoleColZeroBased).toInt();
  const int endCol = item->data(0, kRoleEndColZeroBased).toInt();
  if (path.isEmpty() || line <= 0) return;
  emit diagnosticActivated(path, line, col, endCol);
  if (requestFix) {
    emit fixDiagnosticRequested(path, line, col, endCol);
  }
}

int CodeDiagnosticsPanel::visibleDiagnosticRowCount() const {
  if (!m_tree) return 0;
  int total = 0;
  for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
    const QTreeWidgetItem* top = m_tree->topLevelItem(i);
    if (top) total += top->childCount();
  }
  return total;
}

bool CodeDiagnosticsPanel::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_tree && event && event->type() == QEvent::KeyPress) {
    auto* ke = static_cast<QKeyEvent*>(event);
    if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
      if (QTreeWidgetItem* cur = m_tree->currentItem();
          cur && cur->data(0, kRoleIsDiagnosticRow).toBool()) {
        emitActivationForItem(cur, false);
        return true;
      }
    }
  }
  return QWidget::eventFilter(watched, event);
}

void CodeDiagnosticsPanel::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (m_lastStyledThemeGen != core::ThemeManager::instance().themeGeneration()) {
    reloadStyle();
  }
}

void CodeDiagnosticsPanel::reloadStyle() {
  m_lastStyledThemeGen = core::ThemeManager::instance().themeGeneration();
  const auto pal = core::ThemeManager::activePalette();
  const QString uiFamily = core::ThemeManager::uiFont().family();
  const int uiPt = (std::max)(8, core::ThemeManager::uiFont().pointSize());

  setStyleSheet(QStringLiteral(
      "QWidget#CodeDiagnosticsDock { background-color: %1; color: %2; font-family: '%8'; font-size: %9pt; }\n"
      "QWidget#CodeDiagnosticsDock QLineEdit { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 2px 6px; font-family: '%8'; font-size: %9pt; }\n"
      "QWidget#CodeDiagnosticsDock QPushButton { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 3px 9px; font-family: '%8'; font-size: %9pt; }\n"
      "QWidget#CodeDiagnosticsDock QPushButton:hover { background-color: %6; border-color: %5; }\n"
      "QWidget#CodeDiagnosticsDock QToolButton[gl_diag_filter_pill=\"true\"] { background-color: %3; color: %2; "
      "  border: 1px solid %4; border-radius: 3px; padding: 3px 8px; font-family: '%8'; font-size: %9pt; }\n"
      "QWidget#CodeDiagnosticsDock QToolButton[gl_diag_filter_pill=\"true\"]:hover { background-color: %6; border-color: %5; }\n"
      "QWidget#CodeDiagnosticsDock QToolButton[gl_diag_filter_pill=\"true\"]:checked { background-color: %5; "
      "  color: %7; border-color: %5; font-weight: 600; }\n"
      "QWidget#CodeDiagnosticsDock QTreeWidget#codeDiagnosticsTree { background-color: %3; color: %2; "
      "  alternate-background-color: %1; border: none; border-top: 1px solid %4; font-family: '%8'; font-size: %9pt; }\n"
      "QWidget#CodeDiagnosticsDock QToolButton#codeDiagInlineFixBtn { background-color: %1; color: %2; "
      "  border: 1px solid %4; border-radius: 3px; padding: 1px 6px; font-size: 8.5pt; }\n"
      "QWidget#CodeDiagnosticsDock QToolButton#codeDiagInlineFixBtn:hover { background-color: %6; border-color: %5; }\n")
                    .arg(pal.headerHex, pal.textHex, pal.canvasHex, pal.borderHex,
                         pal.accentHex, pal.surfaceHex, pal.contrastTextFor(pal.accentHex),
                         uiFamily)
                    .arg(uiPt));

  if (m_errorsBtn) {
    m_errorsBtn->setIcon(
        core::ThemeManager::faIcon(fa::fa_solid, fa::fa_circle_exclamation, QColor(pal.errorHex)));
  }
  if (m_warningsBtn) {
    m_warningsBtn->setIcon(
        core::ThemeManager::faIcon(fa::fa_solid, fa::fa_triangle_exclamation, QColor(pal.warningHex)));
  }
  if (m_infoBtn) {
    m_infoBtn->setIcon(
        core::ThemeManager::faIcon(fa::fa_solid, fa::fa_circle_info, QColor(pal.infoHex)));
  }
  rebuildTree();
}

}  // namespace gridlock::ui
