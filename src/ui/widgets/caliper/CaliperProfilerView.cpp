/**
 * @file CaliperProfilerView.cpp
 * @brief Unified Flamegraph, Swimlane Timeline, Multi-Run Compare, and Metadata Inspector view.
 */

#include "CaliperProfilerView.hpp"

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

class NumericSortItem : public QTableWidgetItem {
 public:
  NumericSortItem(const QString& text, double sortVal)
      : QTableWidgetItem(text), m_sortVal(sortVal) {}
  bool operator<(const QTableWidgetItem& other) const override {
    if (const auto* o = dynamic_cast<const NumericSortItem*>(&other)) {
      return m_sortVal < o->m_sortVal;
    }
    return QTableWidgetItem::operator<(other);
  }

 private:
  double m_sortVal = 0.0;
};

QTableWidget* createKeyValueTable(QWidget* parent, const QString& objName) {
  auto* tbl = new QTableWidget(0, 2, parent);
  tbl->setObjectName(objName);
  tbl->setHorizontalHeaderLabels({QObject::tr("Attribute"), QObject::tr("Value")});
  tbl->setEditTriggers(QAbstractItemView::NoEditTriggers);
  tbl->setSelectionBehavior(QAbstractItemView::SelectRows);
  tbl->setAlternatingRowColors(true);
  tbl->verticalHeader()->setVisible(false);
  tbl->verticalHeader()->setDefaultSectionSize(22);
  tbl->horizontalHeader()->setStretchLastSection(true);
  tbl->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
  tbl->setColumnWidth(0, 118);
  return tbl;
}

}  // namespace

CaliperProfilerView::CaliperProfilerView(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("CaliperProfilerView"));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(4, 3, 4, 4);
  root->setSpacing(4);

  // Single compact toolbar row with Fixed vertical policy so docked bottom panels preserve canvas height.
  m_toolbarWidget = new QWidget(this);
  m_toolbarWidget->setObjectName(QStringLiteral("caliperProfToolbar"));
  m_toolbarWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* toolbar = new QHBoxLayout(m_toolbarWidget);
  toolbar->setContentsMargins(0, 0, 0, 0);
  toolbar->setSpacing(4);

  m_openBtn = new QPushButton(tr("Open .cali..."), m_toolbarWidget);
  m_openBtn->setObjectName(QStringLiteral("caliperProfOpenBtn"));
  toolbar->addWidget(m_openBtn);

  m_addCompareBtn = new QPushButton(tr("Add Compare..."), m_toolbarWidget);
  m_addCompareBtn->setObjectName(QStringLiteral("caliperProfAddCompareBtn"));
  m_addCompareBtn->setToolTip(tr("Add a second .cali run for side-by-side comparison and delta highlights."));
  toolbar->addWidget(m_addCompareBtn);

  toolbar->addSpacing(4);
  m_flameTabBtn = new QPushButton(tr("Flamegraph"), m_toolbarWidget);
  m_flameTabBtn->setObjectName(QStringLiteral("caliperProfFlameTabBtn"));
  m_flameTabBtn->setCheckable(true);
  m_flameTabBtn->setChecked(true);
  toolbar->addWidget(m_flameTabBtn);

  m_timelineTabBtn = new QPushButton(tr("Timeline"), m_toolbarWidget);
  m_timelineTabBtn->setObjectName(QStringLiteral("caliperProfTimelineTabBtn"));
  m_timelineTabBtn->setCheckable(true);
  toolbar->addWidget(m_timelineTabBtn);

  m_compareTabBtn = new QPushButton(tr("Compare"), m_toolbarWidget);
  m_compareTabBtn->setObjectName(QStringLiteral("caliperProfCompareTabBtn"));
  m_compareTabBtn->setCheckable(true);
  toolbar->addWidget(m_compareTabBtn);

  toolbar->addSpacing(4);
  m_icicleToggleBtn = new QPushButton(tr("Icicle"), m_toolbarWidget);
  m_icicleToggleBtn->setObjectName(QStringLiteral("caliperProfIcicleBtn"));
  m_icicleToggleBtn->setCheckable(true);
  m_icicleToggleBtn->setToolTip(tr("Toggle top-down Icicle layout vs bottom-up Flamegraph layout."));
  toolbar->addWidget(m_icicleToggleBtn);

  m_deltaColorBtn = new QPushButton(tr("Color by Delta"), m_toolbarWidget);
  m_deltaColorBtn->setObjectName(QStringLiteral("caliperProfDeltaColorBtn"));
  m_deltaColorBtn->setCheckable(true);
  m_deltaColorBtn->setEnabled(false);
  m_deltaColorBtn->setToolTip(tr("Color frames by regression (+) / speedup (-) when comparing 2+ runs."));
  toolbar->addWidget(m_deltaColorBtn);

  m_searchEdit = new QLineEdit(m_toolbarWidget);
  m_searchEdit->setObjectName(QStringLiteral("caliperProfSearchEdit"));
  m_searchEdit->setPlaceholderText(tr("Search regions..."));
  m_searchEdit->setClearButtonEnabled(true);
  m_searchEdit->setMinimumWidth(96);
  toolbar->addWidget(m_searchEdit, 1);

  m_matchPctLabel = new QLabel(m_toolbarWidget);
  m_matchPctLabel->setObjectName(QStringLiteral("caliperProfMatchPctLabel"));
  m_matchPctLabel->setVisible(false);
  toolbar->addWidget(m_matchPctLabel);

  m_fitBtn = new QPushButton(tr("Fit"), m_toolbarWidget);
  m_fitBtn->setObjectName(QStringLiteral("caliperProfFitBtn"));
  m_fitBtn->setToolTip(tr("Reset zoom (R)"));
  toolbar->addWidget(m_fitBtn);

  m_exportPngBtn = new QPushButton(tr("PNG"), m_toolbarWidget);
  m_exportPngBtn->setObjectName(QStringLiteral("caliperProfExportPngBtn"));
  m_exportPngBtn->setToolTip(tr("Export current view as 2x HiDPI PNG."));
  toolbar->addWidget(m_exportPngBtn);

  m_exportSvgBtn = new QPushButton(tr("SVG"), m_toolbarWidget);
  m_exportSvgBtn->setObjectName(QStringLiteral("caliperProfExportSvgBtn"));
  const bool svgAvailable = TimingPlotCanvasWidget::isSvgExportAvailable();
  m_exportSvgBtn->setEnabled(svgAvailable);
  m_exportSvgBtn->setVisible(svgAvailable);
  m_exportSvgBtn->setToolTip(
      svgAvailable
          ? tr("Export current view as vector SVG.")
          : tr("SVG export is unavailable because Qt6::Svg is not enabled in this build."));
  toolbar->addWidget(m_exportSvgBtn);

  m_exportCsvBtn = new QPushButton(tr("CSV"), m_toolbarWidget);
  m_exportCsvBtn->setObjectName(QStringLiteral("caliperProfExportCsvBtn"));
  m_exportCsvBtn->setToolTip(tr("Export region timings / comparison table to CSV."));
  toolbar->addWidget(m_exportCsvBtn);

  m_inspectorToggleBtn = new QPushButton(tr("Inspector"), m_toolbarWidget);
  m_inspectorToggleBtn->setObjectName(QStringLiteral("caliperProfInspectorToggleBtn"));
  m_inspectorToggleBtn->setCheckable(true);
  m_inspectorToggleBtn->setChecked(true);
  toolbar->addWidget(m_inspectorToggleBtn);

  root->addWidget(m_toolbarWidget, 0);

  // Flamegraph zoom breadcrumb bar (visible only when zoomed into a sub-region).
  m_breadcrumbBar = new QWidget(this);
  m_breadcrumbBar->setObjectName(QStringLiteral("caliperProfBreadcrumbBar"));
  m_breadcrumbBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* crumbLayout = new QHBoxLayout(m_breadcrumbBar);
  crumbLayout->setContentsMargins(2, 0, 2, 0);
  crumbLayout->setSpacing(4);
  crumbLayout->addStretch(1);
  m_breadcrumbBar->setVisible(false);
  root->addWidget(m_breadcrumbBar, 0);

  // Main splitter: left view stack + right collapsible Inspector.
  m_mainSplitter = new QSplitter(Qt::Horizontal, this);
  m_mainSplitter->setObjectName(QStringLiteral("caliperProfSplitter"));

  m_viewStack = new QStackedWidget(m_mainSplitter);
  m_flamegraph = new CaliperFlamegraphWidget(m_viewStack);
  m_timeline = new CaliperTimelineWidget(m_viewStack);

  // Compare page: stacked region chart + sortable delta table.
  m_comparePage = new QWidget(m_viewStack);
  auto* cmpSplit = new QSplitter(Qt::Vertical, m_comparePage);
  m_compareCanvas = new TimingPlotCanvasWidget(cmpSplit);
  m_compareTable = new QTableWidget(0, 5, cmpSplit);
  m_compareTable->setObjectName(QStringLiteral("caliperProfCompareTable"));
  m_compareTable->setHorizontalHeaderLabels(
      {tr("Region"), tr("Baseline (ms)"), tr("Compare (ms)"), tr("Delta (ms)"), tr("Delta %")});
  m_compareTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_compareTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_compareTable->setAlternatingRowColors(true);
  m_compareTable->verticalHeader()->setVisible(false);
  m_compareTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  cmpSplit->addWidget(m_compareCanvas);
  cmpSplit->addWidget(m_compareTable);
  cmpSplit->setSizes({260, 200});
  auto* cmpLayout = new QVBoxLayout(m_comparePage);
  cmpLayout->setContentsMargins(0, 0, 0, 0);
  cmpLayout->addWidget(cmpSplit);

  m_viewStack->addWidget(m_flamegraph);
  m_viewStack->addWidget(m_timeline);
  m_viewStack->addWidget(m_comparePage);
  m_mainSplitter->addWidget(m_viewStack);

  // Right collapsible Inspector panel.
  m_inspectorPanel = new QWidget(m_mainSplitter);
  m_inspectorPanel->setObjectName(QStringLiteral("caliperProfInspectorPanel"));
  m_inspectorPanel->setMinimumWidth(240);
  m_inspectorPanel->setMaximumWidth(420);
  m_inspectorPanel->setMinimumHeight(0);
  auto* inspLayout = new QVBoxLayout(m_inspectorPanel);
  inspLayout->setContentsMargins(6, 0, 0, 0);
  inspLayout->setSpacing(4);

  m_inspectorRunLabel = new QLabel(tr("Run Metadata"), m_inspectorPanel);
  m_inspectorRunLabel->setObjectName(QStringLiteral("caliperProfInspectorHeading"));
  inspLayout->addWidget(m_inspectorRunLabel);
  m_metadataTable = createKeyValueTable(m_inspectorPanel, QStringLiteral("caliperProfMetadataTable"));
  m_metadataTable->setMinimumHeight(0);
  inspLayout->addWidget(m_metadataTable, 1);

  m_inspectorSpanTitle = new QLabel(tr("Selected Region"), m_inspectorPanel);
  m_inspectorSpanTitle->setObjectName(QStringLiteral("caliperProfInspectorHeading"));
  inspLayout->addWidget(m_inspectorSpanTitle);
  m_spanTable = createKeyValueTable(m_inspectorPanel, QStringLiteral("caliperProfSpanTable"));
  m_spanTable->setMinimumHeight(0);
  inspLayout->addWidget(m_spanTable, 1);

  m_mainSplitter->addWidget(m_inspectorPanel);
  m_mainSplitter->setSizes({700, 280});
  root->addWidget(m_mainSplitter, 1);

  // Signals & connections.
  connect(m_openBtn, &QPushButton::clicked, this, [this]() {
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
    const QString chosen = QFileDialog::getOpenFileName(
        this, tr("Open Caliper Capture (.cali)"), core::ConfigManager::instance().workspacePath(),
        tr("Caliper Captures (*.cali);;All Files (*)"));
    if (!chosen.trimmed().isEmpty()) loadCaliFile(chosen.trimmed());
  });
  connect(m_addCompareBtn, &QPushButton::clicked, this, [this]() {
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
    const QString chosen = QFileDialog::getOpenFileName(
        this, tr("Add Caliper Run for Comparison (.cali)"),
        core::ConfigManager::instance().workspacePath(),
        tr("Caliper Captures (*.cali);;All Files (*)"));
    if (!chosen.trimmed().isEmpty()) addComparisonRun(chosen.trimmed());
  });
  connect(m_flameTabBtn, &QPushButton::clicked, this, [this]() { setActiveMode(ActiveMode::Flamegraph); });
  connect(m_timelineTabBtn, &QPushButton::clicked, this, [this]() { setActiveMode(ActiveMode::Timeline); });
  connect(m_compareTabBtn, &QPushButton::clicked, this, [this]() { setActiveMode(ActiveMode::Compare); });
  connect(m_icicleToggleBtn, &QPushButton::toggled, m_flamegraph, &CaliperFlamegraphWidget::setIcicleMode);
  connect(m_deltaColorBtn, &QPushButton::toggled, m_flamegraph, &CaliperFlamegraphWidget::setColorByDelta);
  connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString& q) {
    m_flamegraph->setSearchFilter(q);
    m_timeline->setSearchFilter(q);
  });
  connect(m_flamegraph, &CaliperFlamegraphWidget::searchMatchPercentChanged, this, [this](double pct) {
    if (!m_matchPctLabel) return;
    const bool hasQ = m_searchEdit && !m_searchEdit->text().trimmed().isEmpty();
    m_matchPctLabel->setVisible(hasQ);
    if (hasQ) m_matchPctLabel->setText(tr("Matched: %1%").arg(pct, 0, 'f', 1));
  });
  connect(m_flamegraph, &CaliperFlamegraphWidget::zoomPathChanged, this,
          &CaliperProfilerView::rebuildBreadcrumbs);
  connect(m_flamegraph, &CaliperFlamegraphWidget::frameSelected, this,
          [this](const CaliperFlameFrame& f) {
            populateSpanInspector(f.path, f.inclusiveMs, f.exclusiveMs, f.pctOfTotal, f.count,
                                  f.attributes);
          });
  connect(m_flamegraph, &CaliperFlamegraphWidget::frameHovered, this,
          [this](const CaliperFlameFrame& f, bool valid) {
            if (valid) {
              populateSpanInspector(f.path, f.inclusiveMs, f.exclusiveMs, f.pctOfTotal, f.count,
                                    f.attributes);
            }
          });
  connect(m_flamegraph, &CaliperFlamegraphWidget::filterTableByRegionRequested, this,
          &CaliperProfilerView::filterTableByRegionRequested);
  connect(m_timeline, &CaliperTimelineWidget::switchToFlamegraphRequested, this,
          [this]() { setActiveMode(ActiveMode::Flamegraph); });
  connect(m_timeline, &CaliperTimelineWidget::spanSelected, this, [this](const CaliperSpan& sp) {
    const double total = m_runs.isEmpty() ? 1.0 : (std::max)(1e-6, m_runs.first().totalDurationMs);
    populateSpanInspector(sp.path, sp.inclusiveMs, sp.exclusiveMs,
                          (sp.inclusiveMs / total) * 100.0, sp.count, sp.attributes);
  });
  connect(m_fitBtn, &QPushButton::clicked, this, [this]() {
    if (m_activeMode == ActiveMode::Flamegraph) m_flamegraph->resetZoom();
    else if (m_activeMode == ActiveMode::Timeline) m_timeline->resetZoom();
  });
  connect(m_exportPngBtn, &QPushButton::clicked, this, &CaliperProfilerView::exportCurrentPng);
  connect(m_exportSvgBtn, &QPushButton::clicked, this, &CaliperProfilerView::exportCurrentSvg);
  connect(m_exportCsvBtn, &QPushButton::clicked, this, &CaliperProfilerView::exportCurrentCsv);
  connect(m_inspectorToggleBtn, &QPushButton::toggled, m_inspectorPanel, &QWidget::setVisible);

  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeChanged, this, [this](const QString&) {
            core::managers::ThemeManager::syncOrDeferTheme(this, [this]() { reloadStyle(); });
          });

  rebuildBreadcrumbs(QString());
  reloadStyle();
}

void CaliperProfilerView::loadCaliFile(const QString& filePath) {
  startAsyncCaliQuery(filePath, false);
}

void CaliperProfilerView::addComparisonRun(const QString& filePath) {
  startAsyncCaliQuery(filePath, true);
}

void CaliperProfilerView::startAsyncCaliQuery(const QString& filePath, bool isComparison) {
  const QString cleaned = filePath.trimmed();
  if (cleaned.isEmpty() || !QFileInfo::exists(cleaned)) return;
  const QString exe = QStandardPaths::findExecutable(QStringLiteral("cali-query"));
  if (exe.isEmpty()) return;

  const uint64_t requestGen = isComparison ? 0ULL : ++m_primaryQueryGeneration;
  auto applyParsedRun = [this, isComparison, requestGen](const CaliperRun& run) {
    if (!isComparison && requestGen != m_primaryQueryGeneration) return;
    if (run.isEmpty()) return;
    if (isComparison && !m_runs.isEmpty()) {
      addComparisonRunData(run);
    } else {
      setPrimaryRun(run);
    }
  };

  auto* proc = new QProcess(this);
  proc->setProcessChannelMode(QProcess::MergedChannels);
  connect(proc, &QProcess::errorOccurred, this, [proc](QProcess::ProcessError err) {
    if (err == QProcess::FailedToStart) proc->deleteLater();
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, exe, cleaned, isComparison, requestGen, applyParsedRun](
              int exitCode, QProcess::ExitStatus status) {
            const QString out = QString::fromUtf8(proc->readAllStandardOutput());
            proc->deleteLater();
            if (!isComparison && requestGen != m_primaryQueryGeneration) return;

            CaliperRun run;
            if (status == QProcess::NormalExit && exitCode == 0) {
              run = CaliperProfileModel::parseFromRawOutput(out, cleaned);
            }
            if (!run.isEmpty()) {
              applyParsedRun(run);
              return;
            }

            auto* fallback = new QProcess(this);
            fallback->setProcessChannelMode(QProcess::MergedChannels);
            auto* timeoutTimer = new QTimer(fallback);
            timeoutTimer->setSingleShot(true);
            timeoutTimer->setInterval(5000);
            connect(timeoutTimer, &QTimer::timeout, fallback, [fallback]() {
              if (fallback->state() != QProcess::NotRunning) fallback->kill();
            });
            connect(fallback, &QProcess::errorOccurred, this,
                    [fallback, timeoutTimer](QProcess::ProcessError err) {
                      if (err == QProcess::FailedToStart) {
                        timeoutTimer->stop();
                        fallback->deleteLater();
                      }
                    });
            connect(fallback, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                    [fallback, timeoutTimer, cleaned, applyParsedRun](int, QProcess::ExitStatus) {
                      timeoutTimer->stop();
                      const QString fbOut = QString::fromUtf8(fallback->readAllStandardOutput());
                      fallback->deleteLater();
                      applyParsedRun(CaliperProfileModel::parseFromRawOutput(fbOut, cleaned));
                    });
            timeoutTimer->start();
            fallback->start(exe, {QStringLiteral("-t"), cleaned});
          });
  proc->start(exe, {QStringLiteral("-q"), QStringLiteral("FORMAT json(object)"), cleaned});
}

void CaliperProfilerView::setPrimaryRun(const CaliperRun& run) {
  m_runs.clear();
  if (!run.isEmpty()) m_runs.append(run);
  refreshAllViews();
}

void CaliperProfilerView::setPrimaryFromRawOutput(const QString& rawOutput, const QString& filePath,
                                                  const QString& label) {
  setPrimaryRun(CaliperProfileModel::parseFromRawOutput(rawOutput, filePath, label));
}

void CaliperProfilerView::addComparisonRunData(const CaliperRun& run) {
  if (run.isEmpty()) return;
  m_runs.append(run);
  refreshAllViews();
  if (m_runs.size() >= 2) setActiveMode(ActiveMode::Compare);
}

void CaliperProfilerView::setActiveMode(ActiveMode mode) {
  m_activeMode = mode;
  if (m_viewStack) m_viewStack->setCurrentIndex(static_cast<int>(mode));
  if (m_flameTabBtn) m_flameTabBtn->setChecked(mode == ActiveMode::Flamegraph);
  if (m_timelineTabBtn) m_timelineTabBtn->setChecked(mode == ActiveMode::Timeline);
  if (m_compareTabBtn) m_compareTabBtn->setChecked(mode == ActiveMode::Compare);
  if (m_breadcrumbBar) {
    m_breadcrumbBar->setVisible(mode == ActiveMode::Flamegraph && !m_currentZoomPath.isEmpty());
  }
  if (m_icicleToggleBtn) m_icicleToggleBtn->setVisible(mode == ActiveMode::Flamegraph);
  if (m_deltaColorBtn) m_deltaColorBtn->setVisible(mode == ActiveMode::Flamegraph);
}

void CaliperProfilerView::refreshAllViews() {
  const CaliperRun primary = m_runs.isEmpty() ? CaliperRun{} : m_runs.first();
  m_flamegraph->setRun(primary);
  m_timeline->setRun(primary);

  QMap<QString, double> deltaMap;
  if (m_runs.size() >= 2) {
    for (const auto& r : CaliperProfileModel::buildComparisonRows(m_runs)) {
      deltaMap.insert(r.path, r.deltaPct);
    }
  }
  m_flamegraph->setDeltaMap(deltaMap);
  if (m_deltaColorBtn) m_deltaColorBtn->setEnabled(m_runs.size() >= 2);

  rebuildCompareView();
  populateMetadataInspector();
  if (!primary.spans.isEmpty()) {
    const auto& first = primary.spans.first();
    const double total = (std::max)(1e-6, primary.totalDurationMs);
    populateSpanInspector(first.path, first.inclusiveMs, first.exclusiveMs,
                          (first.inclusiveMs / total) * 100.0, first.count, first.attributes);
  }
}

void CaliperProfilerView::rebuildBreadcrumbs(const QString& zoomPath) {
  m_currentZoomPath = zoomPath;
  if (!m_breadcrumbBar) return;
  auto* lay = qobject_cast<QHBoxLayout*>(m_breadcrumbBar->layout());
  if (!lay) return;
  while (QLayoutItem* item = lay->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }

  auto addCrumb = [&](const QString& label, const QString& targetPath) {
    auto* btn = new QPushButton(label, m_breadcrumbBar);
    btn->setFlat(true);
    btn->setCursor(Qt::PointingHandCursor);
    connect(btn, &QPushButton::clicked, this, [this, targetPath]() {
      m_flamegraph->zoomToPath(targetPath);
    });
    lay->addWidget(btn);
  };

  addCrumb(tr("All"), QString());
  if (!zoomPath.isEmpty()) {
    const QStringList parts = zoomPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QString accum;
    for (const QString& p : parts) {
      auto* sep = new QLabel(QStringLiteral(">"), m_breadcrumbBar);
      lay->addWidget(sep);
      accum = accum.isEmpty() ? p : (accum + QLatin1Char('/') + p);
      addCrumb(p, accum);
    }
  }
  lay->addStretch(1);
  m_breadcrumbBar->setVisible(m_activeMode == ActiveMode::Flamegraph && !m_currentZoomPath.isEmpty());
}

void CaliperProfilerView::rebuildCompareView() {
  if (!m_compareCanvas || !m_compareTable) return;
  m_compareCanvas->setDataset(CaliperProfileModel::buildComparisonPlotDataset(m_runs, 8));

  const auto rows = CaliperProfileModel::buildComparisonRows(m_runs);
  const auto pal = core::ThemeManager::activePalette();
  m_compareTable->setSortingEnabled(false);
  m_compareTable->clearContents();
  m_compareTable->setRowCount(static_cast<int>(rows.size()));

  const QString baseName = m_runs.size() >= 1 ? m_runs[0].label : tr("Baseline");
  const QString cmpName = m_runs.size() >= 2 ? m_runs[1].label : tr("Compare");
  m_compareTable->setHorizontalHeaderLabels(
      {tr("Region"), QStringLiteral("%1 (ms)").arg(baseName),
       QStringLiteral("%1 (ms)").arg(cmpName), tr("Delta (ms)"), tr("Delta %")});

  for (int r = 0; r < rows.size(); ++r) {
    const auto& row = rows[r];
    m_compareTable->setItem(r, 0, new QTableWidgetItem(row.path));
    auto* bIt = new NumericSortItem(QString::number(row.baselineMs, 'f', 3), row.baselineMs);
    bIt->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_compareTable->setItem(r, 1, bIt);

    auto* cIt = new NumericSortItem(
        m_runs.size() >= 2 ? QString::number(row.compareMs, 'f', 3) : QStringLiteral("-"),
        row.compareMs);
    cIt->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_compareTable->setItem(r, 2, cIt);

    const QString dSign = (row.deltaMs >= 0.0) ? QStringLiteral("+") : QString();
    auto* dIt = new NumericSortItem(
        m_runs.size() >= 2 ? (dSign + QString::number(row.deltaMs, 'f', 3)) : QStringLiteral("-"),
        row.deltaMs);
    dIt->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_compareTable->setItem(r, 3, dIt);

    const QString pSign = (row.deltaPct >= 0.0) ? QStringLiteral("+") : QString();
    auto* pIt = new NumericSortItem(
        m_runs.size() >= 2 ? QStringLiteral("%1%2%").arg(pSign).arg(row.deltaPct, 0, 'f', 1)
                           : QStringLiteral("-"),
        row.deltaPct);
    pIt->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    if (m_runs.size() >= 2) {
      if (row.deltaPct > 2.0) pIt->setForeground(QColor(pal.errorHex));
      else if (row.deltaPct < -2.0) pIt->setForeground(QColor(pal.successHex));
    }
    m_compareTable->setItem(r, 4, pIt);
  }
  m_compareTable->setSortingEnabled(true);
}

void CaliperProfilerView::populateMetadataInspector() {
  if (!m_metadataTable) return;
  m_metadataTable->setRowCount(0);
  if (m_runs.isEmpty()) return;

  const auto& run = m_runs.first();
  auto addRow = [&](const QString& k, const QString& v) {
    const int r = m_metadataTable->rowCount();
    m_metadataTable->insertRow(r);
    m_metadataTable->setItem(r, 0, new QTableWidgetItem(k));
    m_metadataTable->setItem(r, 1, new QTableWidgetItem(v));
  };

  addRow(tr("Run"), run.label);
  if (!run.filePath.isEmpty()) addRow(tr("File"), run.filePath);
  addRow(tr("Total Time"), QStringLiteral("%1 ms").arg(run.totalDurationMs, 0, 'f', 3));
  addRow(tr("Profile Type"), run.hasTimestamps ? tr("Timestamped Trace") : tr("Aggregate Profile"));
  addRow(tr("Loaded Runs"), QString::number(m_runs.size()));
  for (auto it = run.metadata.constBegin(); it != run.metadata.constEnd(); ++it) {
    addRow(it.key(), it.value());
  }
}

void CaliperProfilerView::populateSpanInspector(const QString& path, double inclusiveMs,
                                                double exclusiveMs, double pctTotal,
                                                uint64_t count,
                                                const QMap<QString, QString>& attrs) {
  if (!m_spanTable) return;
  m_spanTable->setRowCount(0);
  auto addRow = [&](const QString& k, const QString& v) {
    const int r = m_spanTable->rowCount();
    m_spanTable->insertRow(r);
    m_spanTable->setItem(r, 0, new QTableWidgetItem(k));
    m_spanTable->setItem(r, 1, new QTableWidgetItem(v));
  };
  addRow(tr("Region"), path);
  addRow(tr("Inclusive"), QStringLiteral("%1 ms").arg(inclusiveMs, 0, 'f', 3));
  addRow(tr("Exclusive"), QStringLiteral("%1 ms").arg(exclusiveMs, 0, 'f', 3));
  addRow(tr("% of Total"), QStringLiteral("%1%").arg(pctTotal, 0, 'f', 1));
  addRow(tr("Calls"), QString::number(count));
  for (auto it = attrs.constBegin(); it != attrs.constEnd(); ++it) {
    addRow(it.key(), it.value());
  }
}

void CaliperProfilerView::exportCurrentPng() {
  if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
  const QString path = QFileDialog::getSaveFileName(
      this, tr("Export Profiler View as PNG"),
      QDir(core::ConfigManager::instance().workspacePath()).filePath(QStringLiteral("caliper_view.png")),
      tr("PNG Images (*.png);;All Files (*)"));
  if (path.trimmed().isEmpty()) return;
  const QSize sz(1400, 800);
  QImage img;
  if (m_activeMode == ActiveMode::Flamegraph) img = m_flamegraph->renderToImage(sz, 2.0);
  else if (m_activeMode == ActiveMode::Timeline) img = m_timeline->renderToImage(sz, 2.0);
  else img = m_compareCanvas->renderToImage(sz, 2.0);
  (void)img.save(path.trimmed(), "PNG");
}

void CaliperProfilerView::exportCurrentSvg() {
  if (!TimingPlotCanvasWidget::isSvgExportAvailable()) return;
  if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
  const QString path = QFileDialog::getSaveFileName(
      this, tr("Export Profiler View as SVG"),
      QDir(core::ConfigManager::instance().workspacePath()).filePath(QStringLiteral("caliper_view.svg")),
      tr("SVG Vector Graphics (*.svg);;All Files (*)"));
  if (path.trimmed().isEmpty()) return;
  const QSize sz(1400, 800);
  if (m_activeMode == ActiveMode::Flamegraph) (void)m_flamegraph->renderToSvg(path.trimmed(), sz);
  else if (m_activeMode == ActiveMode::Timeline) (void)m_timeline->renderToSvg(path.trimmed(), sz);
  else (void)m_compareCanvas->renderToSvg(path.trimmed(), sz);
}

void CaliperProfilerView::exportCurrentCsv() {
  if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
  const QString path = QFileDialog::getSaveFileName(
      this, tr("Export Caliper Profile as CSV"),
      QDir(core::ConfigManager::instance().workspacePath()).filePath(QStringLiteral("caliper_profile.csv")),
      tr("CSV Files (*.csv);;All Files (*)"));
  if (path.trimmed().isEmpty()) return;
  const PlotDataset ds = CaliperProfileModel::buildComparisonPlotDataset(m_runs, 100);
  (void)ds.exportCsv(path.trimmed());
}

void CaliperProfilerView::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiFont = core::ThemeManager::uiFont();
  const QString uiPtStr = QString::number((std::max)(8.0, uiFont.pointSizeF() > 0.0 ? uiFont.pointSizeF() : 9.0), 'f', 1);
  setStyleSheet(QStringLiteral(
                    "QWidget#CaliperProfilerView { background: %1; color: %2; font-family: '%3'; font-size: %4pt; } "
                    "QLabel#caliperProfInspectorHeading { font-weight: 700; color: %2; padding: 2px 0; } "
                    "QWidget#CaliperProfilerView QPushButton { background: %5; color: %2; border: 1px solid %6; border-radius: 4px; padding: 2px 6px; min-height: 0px; } "
                    "QWidget#CaliperProfilerView QPushButton:checked { background: %7; color: %8; border-color: %7; font-weight: 600; } "
                    "QWidget#CaliperProfilerView QPushButton:hover { border-color: %7; } "
                    "QWidget#CaliperProfilerView QPushButton:focus { border: 1.5px solid %7; outline: none; } "
                    "QWidget#CaliperProfilerView QPushButton:disabled { background: %10; color: %11; border-color: %6; } "
                    "QWidget#CaliperProfilerView QLineEdit { background: %9; color: %2; border: 1px solid %6; border-radius: 4px; padding: 2px 6px; min-height: 0px; } "
                    "QWidget#CaliperProfilerView QLineEdit:focus { border: 1.5px solid %7; } "
                    "QWidget#CaliperProfilerView QTableWidget { background: %1; alternate-background-color: %5; color: %2; border: 1px solid %6; }")
                    .arg(pal.canvasHex, pal.textHex, uiFont.family(), uiPtStr,
                         pal.surfaceHex, pal.borderHex, pal.accentHex,
                         pal.contrastTextFor(pal.accentHex), pal.inputHex)
                    .arg(pal.disabledBgHex, pal.disabledTextHex));
  if (m_flamegraph) m_flamegraph->update();
  if (m_timeline) m_timeline->update();
  if (m_compareCanvas) m_compareCanvas->update();
}

}  // namespace gridlock::ui
