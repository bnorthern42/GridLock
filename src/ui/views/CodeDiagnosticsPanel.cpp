/**
 * @file CodeDiagnosticsPanel.cpp
 * @brief Implementation of `CodeDiagnosticsPanel` aggregating `clangd` and `fortls` diagnostics.
 */

#include "CodeDiagnosticsPanel.hpp"
#include "../widgets/EmptyStateItemView.hpp"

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
#include <chrono>
#include <memory>
#include <optional>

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

[[nodiscard]] std::optional<core::LspCodeActionItem> selectPreferredQuickFix(
    const QVector<core::LspCodeActionItem>& actions) {
  std::optional<core::LspCodeActionItem> fallback;
  for (const core::LspCodeActionItem& item : actions) {
    const bool isQuickFix =
        item.category == core::LspCodeActionCategory::QuickFix ||
        item.kind.startsWith(QStringLiteral("quickfix"));
    if (!isQuickFix || !item.hasEdit || item.edit.isEmpty()) continue;
    if (item.isPreferred) return item;
    if (!fallback.has_value()) fallback = item;
  }
  return fallback;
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

  // Two-row compact toolbar.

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

  m_fixAllBtn = new QPushButton(tr("Fix All"), this);
  m_fixAllBtn->setObjectName(QStringLiteral("codeDiagFixAllBtn"));
  m_fixAllBtn->setCursor(Qt::PointingHandCursor);
  m_fixAllBtn->setEnabled(false);
  m_fixAllBtn->setToolTip(tr("Apply all available preferred quick fixes across visible diagnostics"));
  connect(m_fixAllBtn, &QPushButton::clicked, this, [this]() { (void)fixAllVisibleDiagnostics(); });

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

  auto* filterPillRow = new QHBoxLayout();
  filterPillRow->setContentsMargins(2, 2, 2, 0);
  filterPillRow->setSpacing(6);
  filterPillRow->addWidget(m_allBtn);
  filterPillRow->addWidget(m_errorsBtn);
  filterPillRow->addWidget(m_warningsBtn);
  filterPillRow->addWidget(m_infoBtn);
  filterPillRow->addStretch(1);
  root->addLayout(filterPillRow);

  auto* actionRow = new QHBoxLayout();
  actionRow->setContentsMargins(2, 0, 2, 2);
  actionRow->setSpacing(6);
  actionRow->addWidget(m_filterEdit, 1);
  actionRow->addWidget(m_fixAllBtn);
  actionRow->addWidget(m_collapseAllBtn);
  actionRow->addWidget(m_clearBtn);
  root->addLayout(actionRow);

  m_tree = new EmptyStateItemView<QTreeWidget>(
      []() { return QObject::tr("No active code diagnostics."); },
      this);
  m_tree->setObjectName(QStringLiteral("codeDiagnosticsTree"));
  m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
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
    hdr->setSectionResizeMode(4, QHeaderView::Fixed);
    m_tree->setColumnWidth(4, 108);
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

void CodeDiagnosticsPanel::setPluginDiagnostics(
    const QHash<QString, QVector<core::LspDiagnostic>>& byFile) {
  m_pluginEntriesByPath.clear();
  for (auto it = byFile.cbegin(); it != byFile.cend(); ++it) {
    const QString normPath = normalizeDiagPath(it.key());
    if (normPath.isEmpty() || it.value().isEmpty()) continue;
    QVector<core::LspDiagnostic> sorted = it.value();
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const core::LspDiagnostic& a, const core::LspDiagnostic& b) {
                       if (a.line != b.line) return a.line < b.line;
                       if (a.column != b.column) return a.column < b.column;
                       return a.severity < b.severity;
                     });
    m_pluginEntriesByPath.insert(normPath, FileDiagEntry{
                                               .sourceName = QStringLiteral("plugin"),
                                               .filePath = normPath,
                                               .diagnostics = std::move(sorted),
                                           });
  }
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
  if (m_entriesByPath.isEmpty() && m_pluginEntriesByPath.isEmpty()) return;
  m_entriesByPath.clear();
  m_pluginEntriesByPath.clear();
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
  auto tallyMap = [&](const QHash<QString, FileDiagEntry>& entries) {
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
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
  };
  tallyMap(m_entriesByPath);
  tallyMap(m_pluginEntriesByPath);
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
  if (m_fixAllBtn) {
    const int n = totalCount();
    m_fixAllBtn->setEnabled(n > 0);
    m_fixAllBtn->setText(n > 0 ? tr("Fix All (%1)").arg(n) : tr("Fix All"));
    m_fixAllBtn->setToolTip(
        n > 0 ? tr("Apply preferred quick fixes across %1 active diagnostic(s)").arg(n)
              : tr("No diagnostics available to fix"));
  }
}

void CodeDiagnosticsPanel::setFixAllActionResolver(FixAllActionResolverFn resolver) {
  m_fixAllResolver = std::move(resolver);
}

int CodeDiagnosticsPanel::fixAllVisibleDiagnostics() {
  if (m_entriesByPath.isEmpty()) {
    emit statusMessageRequested(tr("No diagnostics available to fix."));
    return 0;
  }

  int totalApplied = 0;
  int skippedCount = 0;
  QStringList modifiedFiles;

  QStringList paths = m_entriesByPath.keys();
  std::sort(paths.begin(), paths.end());

  for (const QString& path : paths) {
    const FileDiagEntry& entry = m_entriesByPath.value(path);
    QVector<core::LspDiagnostic> visible;
    for (const core::LspDiagnostic& d : entry.diagnostics) {
      if (!matchesSeverityFilter(d.severity, m_severityFilter)) continue;
      if (!m_filterText.isEmpty() &&
          !d.message.contains(m_filterText, Qt::CaseInsensitive) &&
          !path.contains(m_filterText, Qt::CaseInsensitive)) {
        continue;
      }
      visible.append(d);
    }
    if (visible.isEmpty()) continue;

    // Sort bottom-to-top (line desc, column desc) so earlier edits never shift later offsets.
    std::stable_sort(visible.begin(), visible.end(),
                     [](const core::LspDiagnostic& a, const core::LspDiagnostic& b) {
                       if (a.line != b.line) return a.line > b.line;
                       return a.column > b.column;
                     });

    core::editor::BufferEngine* openBuf = core::WorkspaceEditApplier::registeredOpenBuffer(path);
    std::unique_ptr<core::editor::BufferEngine::ScopedUndoGroup> undoGroup;
    if (openBuf != nullptr) {
      undoGroup = std::make_unique<core::editor::BufferEngine::ScopedUndoGroup>(
          *openBuf, /*breakPriorCoalesce=*/true);
    }

    int appliedForFile = 0;
    for (const core::LspDiagnostic& d : visible) {
      QString currentText;
      if (openBuf != nullptr) {
        currentText = QString::fromStdString(openBuf->text());
      } else {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
          ++skippedCount;
          continue;
        }
        currentText = QString::fromUtf8(f.readAll());
      }

      const int zeroLine = (std::max)(0, d.line - 1);
      const int startCol = (std::max)(0, d.column);
      const int endCol = (std::max)(startCol, d.endColumn);
      const core::LspRange range{{zeroLine, startCol}, {zeroLine, endCol}};

      QVector<core::LspCodeActionItem> actions;
      if (m_fixAllResolver) {
        actions = m_fixAllResolver(path, currentText, range, {d});
      } else if (core::FortlsLspClient::isFortranFile(path)) {
        actions = core::FortlsLspClient::instance().requestCodeActions(
            path, currentText, range, {d}, std::chrono::milliseconds(150));
      } else {
        actions = core::ClangdLspClient::instance().requestCodeActions(
            path, currentText, range, {d}, std::chrono::milliseconds(150));
      }

      const auto chosen = selectPreferredQuickFix(actions);
      if (!chosen.has_value()) {
        ++skippedCount;
        continue;
      }

      // Clear version guards inside a multi-edit batch since earlier bottom-to-top edits mutate the same buffer.
      core::LspWorkspaceEdit batchEdit = chosen->edit;
      for (auto& docEdit : batchEdit.documentEdits) {
        docEdit.expectedVersion.reset();
      }
      const auto res = core::WorkspaceEditApplier::applyWithRegisteredBuffers(batchEdit);
      if (res.success && res.appliedEditCount > 0) {
        ++appliedForFile;
        ++totalApplied;
      } else {
        ++skippedCount;
      }
    }

    undoGroup.reset();

    if (appliedForFile > 0) {
      modifiedFiles.append(path);
      QString updatedText;
      if (openBuf != nullptr) {
        updatedText = QString::fromStdString(openBuf->text());
      } else {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
          updatedText = QString::fromUtf8(f.readAll());
        }
      }
      if (!updatedText.isEmpty()) {
        if (core::FortlsLspClient::isFortranFile(path)) {
          core::FortlsLspClient::instance().syncDocument(path, updatedText);
        } else {
          core::ClangdLspClient::instance().syncDocument(path, updatedText);
        }
      }
    }
  }

  if (totalApplied > 0) {
    const QString summary =
        (skippedCount > 0)
            ? tr("Applied %1 quick fix(es) across %2 file(s) (%3 skipped).")
                  .arg(totalApplied)
                  .arg(modifiedFiles.size())
                  .arg(skippedCount)
            : tr("Applied %1 quick fix(es) across %2 file(s).")
                  .arg(totalApplied)
                  .arg(modifiedFiles.size());
    emit statusMessageRequested(summary);
  } else {
    emit statusMessageRequested(tr("No automatic quick fixes available for the current diagnostics."));
  }
  return totalApplied;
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
  for (auto it = m_pluginEntriesByPath.cbegin(); it != m_pluginEntriesByPath.cend(); ++it) {
    if (!m_entriesByPath.contains(it.key())) paths.append(it.key());
  }
  std::sort(paths.begin(), paths.end(), [](const QString& a, const QString& b) {
    return QFileInfo(a).fileName().compare(QFileInfo(b).fileName(), Qt::CaseInsensitive) < 0;
  });

  for (const QString& path : paths) {
    QVector<std::pair<QString, core::LspDiagnostic>> combined;
    if (m_entriesByPath.contains(path)) {
      const auto& lspEnt = m_entriesByPath.value(path);
      for (const auto& d : lspEnt.diagnostics) combined.append({lspEnt.sourceName, d});
    }
    if (m_pluginEntriesByPath.contains(path)) {
      const auto& plugEnt = m_pluginEntriesByPath.value(path);
      for (const auto& d : plugEnt.diagnostics) combined.append({plugEnt.sourceName, d});
    }
    const QString baseName = QFileInfo(path).fileName();

    QVector<std::pair<QString, core::LspDiagnostic>> matched;
    for (const auto& [srcName, d] : combined) {
      if (!matchesSeverityFilter(d.severity, m_severityFilter)) continue;
      if (!m_filterText.isEmpty()) {
        const bool matchMsg = d.message.contains(m_filterText, Qt::CaseInsensitive);
        const bool matchFile = path.contains(m_filterText, Qt::CaseInsensitive);
        if (!matchMsg && !matchFile) continue;
      }
      matched.append({srcName, d});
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

    for (const auto& [srcName, d] : matched) {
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
      child->setText(3, srcName);

      child->setData(0, kRoleIsDiagnosticRow, true);
      child->setData(0, kRoleFilePath, path);
      child->setData(0, kRoleLineOneBased, lineOneBased);
      child->setData(0, kRoleColZeroBased, colZeroBased);
      child->setData(0, kRoleEndColZeroBased, endColZeroBased);

      const QFontMetrics uiFm(core::ThemeManager::uiFont());
      const int iconPx = (std::max)(12, uiFm.height() - 2);
      auto* fixBtn = new QPushButton(tr("Quick Fix"), m_tree);
      fixBtn->setObjectName(QStringLiteral("codeDiagRowQuickFixBtn"));
      fixBtn->setIcon(fixIcon);
      fixBtn->setIconSize(QSize(iconPx, iconPx));
      fixBtn->setCursor(Qt::PointingHandCursor);
      fixBtn->setFocusPolicy(Qt::StrongFocus);
      fixBtn->setMinimumWidth((std::max)(84, uiFm.horizontalAdvance(tr("Quick Fix")) + iconPx + 24));
      fixBtn->setMinimumHeight((std::max)(22, uiFm.height() + 6));
      fixBtn->setToolTip(tr("Jump to %1:%2 and show Quick Fix / Code Actions")
                             .arg(baseName)
                             .arg(lineOneBased));
      connect(fixBtn, &QPushButton::clicked, this,
              [this, path, lineOneBased, colZeroBased, endColZeroBased]() {
                emit fixDiagnosticRequested(path, lineOneBased, colZeroBased, endColZeroBased);
              });
      m_tree->setItemWidget(child, 4, fixBtn);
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

  const QColor accent(pal.accentHex);
  const QString selBgCss = QStringLiteral("rgba(%1, %2, %3, 0.22)")
                               .arg(accent.red())
                               .arg(accent.green())
                               .arg(accent.blue());

  setStyleSheet(QStringLiteral(
      "QWidget#CodeDiagnosticsDock { background-color: %1; color: %2; font-family: '%8'; font-size: %9pt; }\n"
      "QWidget#CodeDiagnosticsDock QLineEdit { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 2px 6px; font-family: '%8'; font-size: %9pt; }\n"
      "QWidget#CodeDiagnosticsDock QPushButton { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 3px 9px; font-family: '%8'; font-size: %9pt; font-weight: 400; }\n"
      "QWidget#CodeDiagnosticsDock QPushButton:hover { background-color: %6; border-color: %5; }\n"
      "QWidget#CodeDiagnosticsDock QPushButton:focus { border: 1.5px solid %5; outline: none; }\n"
      "QWidget#CodeDiagnosticsDock QPushButton:disabled { background-color: %1; color: %10; border-color: %4; }\n"
      "QWidget#CodeDiagnosticsDock QToolButton[gl_diag_filter_pill=\"true\"] { background-color: %3; color: %2; "
      "  border: 1px solid %4; border-radius: 3px; padding: 3px 8px; font-family: '%8'; font-size: %9pt; font-weight: 400; }\n"
      "QWidget#CodeDiagnosticsDock QToolButton[gl_diag_filter_pill=\"true\"]:hover { background-color: %6; border-color: %5; }\n"
      "QWidget#CodeDiagnosticsDock QToolButton[gl_diag_filter_pill=\"true\"]:focus { border: 1.5px solid %5; outline: none; }\n"
      "QWidget#CodeDiagnosticsDock QToolButton[gl_diag_filter_pill=\"true\"]:checked { background-color: %5; "
      "  color: %7; border-color: %5; font-weight: 600; }\n"
      "QWidget#CodeDiagnosticsDock QTreeWidget#codeDiagnosticsTree { background-color: %3; color: %2; "
      "  alternate-background-color: %1; border: none; border-top: 1px solid %4; font-family: '%8'; font-size: %9pt; }\n"
      "QWidget#CodeDiagnosticsDock QTreeWidget#codeDiagnosticsTree::item:selected { background-color: %11; "
      "  color: %2; border: 1px solid %5; }\n"
      "QWidget#CodeDiagnosticsDock QPushButton#codeDiagRowQuickFixBtn { background-color: %1; color: %2; "
      "  border: 1px solid %4; border-radius: 3px; padding: 1px 8px; font-size: %9pt; font-weight: 500; }\n"
      "QWidget#CodeDiagnosticsDock QPushButton#codeDiagRowQuickFixBtn:hover { background-color: %6; border-color: %5; }\n"
      "QWidget#CodeDiagnosticsDock QPushButton#codeDiagRowQuickFixBtn:focus { border: 1.5px solid %5; outline: none; }\n")
                    .arg(pal.headerHex, pal.textHex, pal.canvasHex, pal.borderHex,
                         pal.accentHex, pal.surfaceHex, pal.contrastTextFor(pal.accentHex),
                         uiFamily)
                    .arg(uiPt)
                    .arg(pal.mutedTextHex, selBgCss));

  if (m_fixAllBtn) {
    m_fixAllBtn->setIcon(
        core::ThemeManager::faIcon(fa::fa_solid, fa::fa_wand_magic_sparkles, QColor(pal.accentHex)));
  }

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
