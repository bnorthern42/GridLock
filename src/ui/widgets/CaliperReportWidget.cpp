/// @file CaliperReportWidget.cpp
/// @brief Implementation of the asynchronous `cali-query` report viewer widget.

#include "CaliperReportWidget.hpp"

#include "../../core/hpc/analysis/CaliperQueryParser.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../dialogs/plotter/TimingPlotterDialog.hpp"
#include "caliper/CaliperProfilerView.hpp"

#include <QAbstractItemView>
#include <QClipboard>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

class NumericAwareTableItem : public QTableWidgetItem {
 public:
  explicit NumericAwareTableItem(const QString& text) : QTableWidgetItem(text) {
    QString cleaned = text.trimmed();
    if (cleaned.endsWith(QLatin1Char('%'))) cleaned.chop(1);
    m_numericValue = cleaned.toDouble(&m_isNumeric);
  }

  [[nodiscard]] bool isNumeric() const noexcept { return m_isNumeric; }

  bool operator<(const QTableWidgetItem& other) const override {
    if (const auto* rhs = dynamic_cast<const NumericAwareTableItem*>(&other)) {
      if (m_isNumeric && rhs->m_isNumeric) {
        return m_numericValue < rhs->m_numericValue;
      }
    }
    return QTableWidgetItem::operator<(other);
  }

 private:
  double m_numericValue = 0.0;
  bool m_isNumeric = false;
};

}  // namespace

CaliperReportWidget::CaliperReportWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("CaliperReportWidget"));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(4, 2, 4, 4);
  root->setSpacing(2);

  m_viewTabs = new QTabWidget(this);
  m_viewTabs->setObjectName(QStringLiteral("caliperReportTabs"));
  m_viewTabs->setDocumentMode(true);

  auto* tablePage = new QWidget(m_viewTabs);
  tablePage->setObjectName(QStringLiteral("caliperTablePage"));
  auto* tableLayout = new QVBoxLayout(tablePage);
  tableLayout->setContentsMargins(2, 4, 2, 2);
  tableLayout->setSpacing(4);

  auto* toolbarWidget = new QWidget(tablePage);
  toolbarWidget->setObjectName(QStringLiteral("caliperTableToolbar"));
  toolbarWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* toolbar = new QHBoxLayout(toolbarWidget);
  toolbar->setContentsMargins(0, 0, 0, 0);
  toolbar->setSpacing(4);

  m_openBtn = new QPushButton(tr("Open .cali..."), toolbarWidget);
  m_openBtn->setObjectName(QStringLiteral("caliperOpenBtn"));
  toolbar->addWidget(m_openBtn);

  m_refreshBtn = new QPushButton(tr("Refresh"), toolbarWidget);
  m_refreshBtn->setObjectName(QStringLiteral("caliperRefreshBtn"));
  m_refreshBtn->setEnabled(false);
  toolbar->addWidget(m_refreshBtn);

  m_filterEdit = new QLineEdit(toolbarWidget);
  m_filterEdit->setObjectName(QStringLiteral("caliperFilterEdit"));
  m_filterEdit->setPlaceholderText(tr("Filter by region path, time, or rank..."));
  m_filterEdit->setClearButtonEnabled(true);
  toolbar->addWidget(m_filterEdit, 1);

  m_copyRawBtn = new QPushButton(tr("Copy Raw Output"), toolbarWidget);
  m_copyRawBtn->setObjectName(QStringLiteral("caliperCopyRawBtn"));
  m_copyRawBtn->setEnabled(false);
  toolbar->addWidget(m_copyRawBtn);

  m_plotReportBtn = new QPushButton(tr("Plot Report..."), toolbarWidget);
  m_plotReportBtn->setObjectName(QStringLiteral("caliperPlotReportBtn"));
  m_plotReportBtn->setEnabled(false);
  m_plotReportBtn->setToolTip(
      tr("Open the Array & Timing Plotter for the current Caliper report (honoring any active filter)."));
  toolbar->addWidget(m_plotReportBtn);

  tableLayout->addWidget(toolbarWidget, 0);

  m_statusLabel = new QLabel(tablePage);
  m_statusLabel->setObjectName(QStringLiteral("caliperStatusBanner"));
  m_statusLabel->setWordWrap(true);
  m_statusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_statusLabel->setVisible(false);
  tableLayout->addWidget(m_statusLabel, 0);

  m_stack = new QStackedWidget(tablePage);
  m_emptyStateLabel = new QLabel(m_stack);
  m_emptyStateLabel->setObjectName(QStringLiteral("caliperEmptyStateLabel"));
  m_emptyStateLabel->setAlignment(Qt::AlignCenter);
  m_emptyStateLabel->setWordWrap(true);
  m_stack->addWidget(m_emptyStateLabel);

  m_table = new QTableWidget(0, 0, m_stack);
  m_table->setObjectName(QStringLiteral("caliperReportTable"));
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::SingleSelection);
  m_table->setAlternatingRowColors(true);
  m_table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_table->verticalHeader()->setVisible(false);
  m_table->verticalHeader()->setDefaultSectionSize(26);
  m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  m_table->horizontalHeader()->setStretchLastSection(false);
  m_table->horizontalHeader()->setMinimumSectionSize(84);
  m_table->setContextMenuPolicy(Qt::CustomContextMenu);
  m_stack->addWidget(m_table);
  tableLayout->addWidget(m_stack, 1);

  m_profilerView = new CaliperProfilerView(m_viewTabs);
  connect(m_profilerView, &CaliperProfilerView::filterTableByRegionRequested, this,
          [this](const QString& regionPath) {
            if (m_viewTabs) m_viewTabs->setCurrentIndex(0);
            setFilterText(regionPath);
          });

  m_viewTabs->addTab(tablePage, tr("Table"));
  m_viewTabs->addTab(m_profilerView, tr("Timeline && Flamegraph"));
  root->addWidget(m_viewTabs, 1);

  connect(m_openBtn, &QPushButton::clicked, this, [this]() {
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
    const QString startDir = !m_currentFilePath.isEmpty()
                                 ? QFileInfo(m_currentFilePath).absolutePath()
                                 : core::ConfigManager::instance().workspacePath();
    const QString chosen = QFileDialog::getOpenFileName(
        this, tr("Open Caliper Capture (.cali)"), startDir,
        tr("Caliper Captures (*.cali);;All Files (*)"));
    if (!chosen.trimmed().isEmpty()) {
      loadCaliFile(chosen.trimmed());
    }
  });
  connect(m_refreshBtn, &QPushButton::clicked, this, &CaliperReportWidget::refreshReport);
  connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString&) { applyRowFilter(); });
  connect(m_copyRawBtn, &QPushButton::clicked, this, [this]() {
    if (QClipboard* cb = QGuiApplication::clipboard(); cb && !m_rawOutput.isEmpty()) {
      cb->setText(m_rawOutput);
    }
  });
  connect(m_plotReportBtn, &QPushButton::clicked, this, &CaliperReportWidget::openPlotter);
  connect(m_table, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    QTableWidgetItem* clicked = m_table->itemAt(pos);
    if (!clicked) return;
    QPointer<QMenu> menu(createRowContextMenu(clicked->row(), this));
    if (menu && !menu->isEmpty()) {
      menu->exec(m_table->viewport()->mapToGlobal(pos));
    }
    if (menu) menu->deleteLater();
  });

  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeChanged, this, [this](const QString&) {
            core::managers::ThemeManager::syncOrDeferTheme(this, [this]() { reloadStyle(); });
          });

  reloadStyle();
  if (resolveCaliQueryExecutable().isEmpty()) {
    showEmptyState(
        tr("cali-query was not found on PATH.\n"
           "Install LLNL Caliper (for example via Spack: spack install caliper) to query .cali captures."));
  } else {
    showEmptyState(tr("Open a .cali profiling capture to inspect region timings and MPI/OpenMP metrics."));
  }
}

CaliperReportWidget::~CaliperReportWidget() { cancelRunningQuery(); }

void CaliperReportWidget::setCaliQueryExecutableOverride(const QString& overridePath) {
  m_executableOverride = overridePath.trimmed();
  if (m_currentFilePath.isEmpty() && m_rawOutput.isEmpty()) {
    if (resolveCaliQueryExecutable().isEmpty()) {
      showEmptyState(
          tr("cali-query was not found on PATH.\n"
             "Install LLNL Caliper (for example via Spack: spack install caliper) to query .cali captures."));
    } else {
      showEmptyState(tr("Open a .cali profiling capture to inspect region timings and MPI/OpenMP metrics."));
    }
  }
}

QString CaliperReportWidget::resolveCaliQueryExecutable() const {
  if (m_executableOverride == QLatin1String("__missing__")) {
    return {};
  }
  if (!m_executableOverride.isEmpty()) {
    return m_executableOverride;
  }
  return QStandardPaths::findExecutable(QStringLiteral("cali-query"));
}

bool CaliperReportWidget::isEmptyStateVisible() const {
  return m_stack && m_emptyStateLabel && m_stack->currentWidget() == m_emptyStateLabel;
}

void CaliperReportWidget::showEmptyState(const QString& message) {
  if (m_emptyStateLabel) m_emptyStateLabel->setText(message);
  if (m_stack && m_emptyStateLabel) m_stack->setCurrentWidget(m_emptyStateLabel);
}

void CaliperReportWidget::cancelRunningQuery() {
  if (!m_queryProcess) return;
  QProcess* proc = m_queryProcess.data();
  m_queryProcess.clear();
  proc->disconnect(this);
  if (proc->state() != QProcess::NotRunning) {
    proc->kill();
    proc->waitForFinished(150);
  }
  proc->deleteLater();
}

void CaliperReportWidget::refreshReport() {
  if (!m_currentFilePath.isEmpty()) {
    loadCaliFile(m_currentFilePath);
  }
}

void CaliperReportWidget::loadCaliFile(const QString& filePath) {
  const QString cleaned = filePath.trimmed();
  if (cleaned.isEmpty()) return;
  m_currentFilePath = cleaned;
  if (m_refreshBtn) m_refreshBtn->setEnabled(true);

  const QString exe = resolveCaliQueryExecutable();
  if (exe.isEmpty()) {
    showEmptyState(
        tr("cali-query was not found on PATH.\n"
           "Install LLNL Caliper (for example via Spack: spack install caliper) to open:\n%1")
            .arg(cleaned));
    return;
  }
  if (!QFileInfo::exists(cleaned)) {
    showEmptyState(tr("Caliper capture file does not exist:\n%1").arg(cleaned));
    return;
  }

  cancelRunningQuery();
  showEmptyState(tr("Running cali-query on %1...").arg(QFileInfo(cleaned).fileName()));
  startCaliQuery(exe, cleaned, true);
}

void CaliperReportWidget::startCaliQuery(const QString& exe, const QString& filePath, bool useJsonFormat) {
  auto* proc = new QProcess(this);
  m_queryProcess = proc;
  proc->setProcessChannelMode(QProcess::MergedChannels);
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, exe, filePath, useJsonFormat](int exitCode, QProcess::ExitStatus exitStatus) {
            if (proc != m_queryProcess) {
              proc->deleteLater();
              return;
            }
            const QString output = QString::fromUtf8(proc->readAllStandardOutput());
            m_queryProcess.clear();
            proc->deleteLater();

            if (exitStatus != QProcess::NormalExit || exitCode != 0) {
              if (useJsonFormat) {
                startCaliQuery(exe, filePath, false);
                return;
              }
              m_rawOutput = output;
              if (m_copyRawBtn) m_copyRawBtn->setEnabled(!m_rawOutput.isEmpty());
              showEmptyState(
                  tr("cali-query exited with code %1:\n%2")
                      .arg(exitCode)
                      .arg(output.trimmed().isEmpty() ? tr("(no output)") : output.trimmed()));
              return;
            }
            if (useJsonFormat) {
              const auto check = core::CaliperQueryParser::parseJsonOutput(output);
              if (check.headers.isEmpty() || check.rows.isEmpty()) {
                startCaliQuery(exe, filePath, false);
                return;
              }
            }
            populateFromRawOutput(output, QFileInfo(filePath).fileName());
          });
  connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError err) {
    if (proc != m_queryProcess || err != QProcess::FailedToStart) return;
    m_queryProcess.clear();
    proc->deleteLater();
    showEmptyState(tr("Failed to start cali-query executable."));
  });

  if (useJsonFormat) {
    proc->start(exe, {QStringLiteral("-q"), QStringLiteral("FORMAT json(object)"), filePath});
  } else {
    proc->start(exe, {QStringLiteral("-t"), filePath});
  }
}

void CaliperReportWidget::populateFromRawOutput(const QString& rawOutput, const QString& sourceLabel) {
  m_rawOutput = rawOutput;
  m_sourceLabel = sourceLabel.trimmed();
  if (m_copyRawBtn) m_copyRawBtn->setEnabled(!m_rawOutput.isEmpty());

  const auto parsed = core::CaliperQueryParser::parseTabularOutput(rawOutput);
  m_lastReport = parsed;
  if (m_profilerView) {
    m_profilerView->setPrimaryFromRawOutput(rawOutput, m_currentFilePath, m_sourceLabel);
  }
  if (m_plotReportBtn) m_plotReportBtn->setEnabled(!parsed.headers.isEmpty() && !parsed.rows.isEmpty());
  if (parsed.headers.isEmpty() || parsed.rows.isEmpty()) {
    showEmptyState(rawOutput.trimmed().isEmpty()
                       ? tr("cali-query produced no profiling records.")
                       : tr("No structured tabular rows found in cali-query output:\n%1")
                             .arg(rawOutput.left(400)));
    return;
  }

  if (m_statusLabel) {
    QStringList parts;
    if (!sourceLabel.trimmed().isEmpty()) parts.append(sourceLabel.trimmed());
    parts.append(tr("%1 row(s)").arg(parsed.rows.size()));
    if (!parsed.metadataSummary.isEmpty()) parts.append(parsed.metadataSummary);
    m_statusLabel->setText(parts.join(QStringLiteral("  |  ")));
    m_statusLabel->setVisible(true);
  }

  m_regionColumn = std::clamp(parsed.regionColumn, 0, static_cast<int>(parsed.headers.size()) - 1);

  m_table->setSortingEnabled(false);
  m_table->clear();
  m_table->setColumnCount(parsed.headers.size());
  m_table->setHorizontalHeaderLabels(parsed.headers);
  for (int c = 0; c < parsed.headers.size(); ++c) {
    if (auto* hdrItem = m_table->horizontalHeaderItem(c)) {
      if (c < parsed.columnTooltips.size() && !parsed.columnTooltips[c].isEmpty()) {
        hdrItem->setToolTip(parsed.columnTooltips[c]);
      }
    }
  }
  m_table->setRowCount(parsed.rows.size());

  const QFont mono = core::managers::ThemeManager::codeFont();
  for (int r = 0; r < parsed.rows.size(); ++r) {
    const QStringList& cols = parsed.rows[r];
    for (int c = 0; c < parsed.headers.size(); ++c) {
      const QString val = (c < cols.size()) ? cols[c] : QString();
      auto* item = new NumericAwareTableItem(val);
      item->setFont(mono);
      if (c == m_regionColumn) {
        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        item->setToolTip(val);
      } else if (item->isNumeric()) {
        item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
      } else {
        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
      }
      m_table->setItem(r, c, item);
    }
  }

  auto* hh = m_table->horizontalHeader();
  hh->setSectionResizeMode(QHeaderView::Interactive);
  hh->setStretchLastSection(parsed.headers.size() <= 5);
  m_table->resizeColumnsToContents();
  const QFontMetrics hdrFm(hh->font());
  for (int c = 0; c < parsed.headers.size(); ++c) {
    const int hdrMin = hdrFm.horizontalAdvance(parsed.headers[c]) + 28;
    int width = (std::max)(m_table->columnWidth(c) + 12, hdrMin);
    if (c == m_regionColumn) {
      width = std::clamp(width, 200, 440);
    } else {
      width = std::clamp(width, 96, 260);
    }
    m_table->setColumnWidth(c, width);
  }
  m_table->setSortingEnabled(true);
  m_stack->setCurrentWidget(m_table);
  applyRowFilter();
}

void CaliperReportWidget::setFilterText(const QString& text) {
  if (m_filterEdit && m_filterEdit->text() != text) {
    m_filterEdit->setText(text);
  } else {
    applyRowFilter();
  }
}

void CaliperReportWidget::openPlotter() {
  if (m_lastReport.headers.isEmpty() || m_lastReport.rows.isEmpty()) return;
  const QString filter = m_filterEdit ? m_filterEdit->text().trimmed() : QString();
  const QString title = m_sourceLabel.isEmpty()
                            ? tr("Caliper Region Timings")
                            : tr("Caliper Report - %1").arg(m_sourceLabel);
  const PlotDataset ds = PlotDataset::fromCaliperReport(m_lastReport, title, filter);
  auto* dlg = new TimingPlotterDialog(window() ? window() : this);
  dlg->setAttribute(Qt::WA_DeleteOnClose, true);
  dlg->setDataset(ds);
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void CaliperReportWidget::applyRowFilter() {
  if (!m_table) return;
  const QString needle = m_filterEdit ? m_filterEdit->text().trimmed() : QString();
  for (int r = 0; r < m_table->rowCount(); ++r) {
    if (needle.isEmpty()) {
      m_table->setRowHidden(r, false);
      continue;
    }
    bool match = false;
    for (int c = 0; c < m_table->columnCount(); ++c) {
      if (const QTableWidgetItem* it = m_table->item(r, c);
          it && it->text().contains(needle, Qt::CaseInsensitive)) {
        match = true;
        break;
      }
    }
    m_table->setRowHidden(r, !match);
  }
}

QMenu* CaliperReportWidget::createRowContextMenu(int row, QWidget* menuParent) {
  auto* menu = new QMenu(menuParent ? menuParent : this);
  if (!m_table || row < 0 || row >= m_table->rowCount()) return menu;

  QStringList rowValues;
  for (int c = 0; c < m_table->columnCount(); ++c) {
    rowValues.append(m_table->item(row, c) ? m_table->item(row, c)->text().trimmed() : QString());
  }
  const int regionCol = std::clamp(m_regionColumn, 0, m_table->columnCount() - 1);
  const QString regionPath =
      m_table->item(row, regionCol) ? m_table->item(row, regionCol)->text().trimmed() : QString();

  QAction* copyRowAct = menu->addAction(tr("Copy Row"));
  copyRowAct->setObjectName(QStringLiteral("caliperCopyRowAction"));
  connect(copyRowAct, &QAction::triggered, this, [rowValues]() {
    if (QClipboard* cb = QGuiApplication::clipboard()) {
      cb->setText(rowValues.join(QLatin1Char('\t')));
    }
  });

  QAction* copyRegionAct = menu->addAction(tr("Copy Region Path"));
  copyRegionAct->setObjectName(QStringLiteral("caliperCopyRegionAction"));
  connect(copyRegionAct, &QAction::triggered, this, [regionPath]() {
    if (QClipboard* cb = QGuiApplication::clipboard()) {
      cb->setText(regionPath);
    }
  });

  QAction* filterRegionAct = menu->addAction(tr("Filter by Region"));
  filterRegionAct->setObjectName(QStringLiteral("caliperFilterByRegionAction"));
  connect(filterRegionAct, &QAction::triggered, this, [this, regionPath]() {
    setFilterText(regionPath);
  });

  return menu;
}

void CaliperReportWidget::reloadStyle() {
  const auto pal = core::managers::ThemeManager::activePalette();
  const qreal basePt = (std::max)(8.5, core::ThemeManager::uiFont().pointSizeF());
  const QString ptStr = QString::number(basePt, 'f', 1);
  setStyleSheet(QStringLiteral(
      "QWidget#CaliperReportWidget { background: %1; color: %2; font-size: %8pt; }\n"
      "QLabel#caliperEmptyStateLabel { color: %3; padding: 18px; }\n"
      "QLabel#caliperStatusBanner { background: %4; color: %3; border: 1px solid %5; border-radius: 4px; padding: 3px 8px; }\n"
      "QTableWidget#caliperReportTable { background: %1; alternate-background-color: %6; color: %2; "
      "border: 1px solid %5; selection-background-color: %7; }\n"
      "QHeaderView::section { background: %4; color: %3; border: none; border-bottom: 1px solid %5; padding: 4px 6px; font-weight: 600; }\n")
                    .arg(pal.canvasHex, pal.textHex, pal.mutedTextHex, pal.headerHex, pal.borderHex,
                         pal.altRowHex, pal.selectionBgHex, ptStr));
}

}  // namespace gridlock::ui
