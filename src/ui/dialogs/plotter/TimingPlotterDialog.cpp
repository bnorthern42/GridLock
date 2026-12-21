/**
 * @file TimingPlotterDialog.cpp
 * @brief Implementation of `TimingPlotterDialog` toolbar, export actions, and theme styling.
 */

#include "TimingPlotterDialog.hpp"

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {
constexpr int kExportLogicalWidth = 1200;
constexpr int kExportLogicalHeight = 720;
}  // namespace

TimingPlotterDialog::TimingPlotterDialog(QWidget* parent)
    : QDialog(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                          Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint) {
  setObjectName(QStringLiteral("TimingPlotterDialog"));
  setWindowTitle(tr("Array & Timing Plotter"));
  resize(920, 600);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(10, 10, 10, 10);
  root->setSpacing(8);

  // Top control & export toolbar.
  auto* toolbar = new QHBoxLayout();
  toolbar->setContentsMargins(0, 0, 0, 0);
  toolbar->setSpacing(6);

  toolbar->addWidget(new QLabel(tr("Chart:"), this));
  m_chartTypeCombo = new QComboBox(this);
  m_chartTypeCombo->setObjectName(QStringLiteral("timingPlotChartTypeCombo"));
  m_chartTypeCombo->addItem(tr("Bar Chart"), static_cast<int>(PlotChartType::Bar));
  m_chartTypeCombo->addItem(tr("Line Plot"), static_cast<int>(PlotChartType::Line));
  m_chartTypeCombo->addItem(tr("Scatter Plot"), static_cast<int>(PlotChartType::Scatter));
  toolbar->addWidget(m_chartTypeCombo);

  toolbar->addSpacing(8);
  toolbar->addWidget(new QLabel(tr("Scale:"), this));
  m_scaleCombo = new QComboBox(this);
  m_scaleCombo->setObjectName(QStringLiteral("timingPlotScaleCombo"));
  m_scaleCombo->addItem(tr("2x HiDPI"), 2.0);
  m_scaleCombo->addItem(tr("1x Standard"), 1.0);
  m_scaleCombo->setToolTip(tr("Resolution multiplier used for PNG export and clipboard copy."));
  toolbar->addWidget(m_scaleCombo);

  toolbar->addStretch(1);

  m_exportPngBtn = new QPushButton(tr("Export PNG..."), this);
  m_exportPngBtn->setObjectName(QStringLiteral("timingPlotExportPngBtn"));
  toolbar->addWidget(m_exportPngBtn);

  m_exportSvgBtn = new QPushButton(tr("Export SVG..."), this);
  m_exportSvgBtn->setObjectName(QStringLiteral("timingPlotExportSvgBtn"));
  const bool svgAvailable = TimingPlotCanvasWidget::isSvgExportAvailable();
  if (!svgAvailable) {
    m_exportSvgBtn->setEnabled(false);
    m_exportSvgBtn->setVisible(false);
    m_exportSvgBtn->setToolTip(
        tr("SVG export is unavailable because Qt6::Svg is not linked in this build."));
  } else {
    m_exportSvgBtn->setToolTip(tr("Export scalable vector graphic (SVG)."));
  }
  toolbar->addWidget(m_exportSvgBtn);

  m_exportCsvBtn = new QPushButton(tr("Export CSV..."), this);
  m_exportCsvBtn->setObjectName(QStringLiteral("timingPlotExportCsvBtn"));
  m_exportCsvBtn->setToolTip(tr("Export exact plotted series values to CSV."));
  toolbar->addWidget(m_exportCsvBtn);

  m_copyImageBtn = new QPushButton(tr("Copy Image"), this);
  m_copyImageBtn->setObjectName(QStringLiteral("timingPlotCopyImageBtn"));
  m_copyImageBtn->setToolTip(tr("Copy high-resolution chart image to the system clipboard."));
  toolbar->addWidget(m_copyImageBtn);

  root->addLayout(toolbar);

  // Interactive pure-QPainter plot canvas.
  m_canvas = new TimingPlotCanvasWidget(this);
  root->addWidget(m_canvas, 1);

  // Bottom status bar.
  auto* statusRow = new QHBoxLayout();
  statusRow->setContentsMargins(2, 0, 2, 0);
  statusRow->setSpacing(12);
  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("timingPlotStatusLabel"));
  m_hoverLabel = new QLabel(this);
  m_hoverLabel->setObjectName(QStringLiteral("timingPlotHoverLabel"));
  m_hoverLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  statusRow->addWidget(m_statusLabel, 1);
  statusRow->addWidget(m_hoverLabel, 1);
  auto* closeBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
  closeBox->setObjectName(QStringLiteral("timingPlotButtonBox"));
  connect(closeBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
  statusRow->addWidget(closeBox);
  root->addLayout(statusRow);

  connect(m_chartTypeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
    if (!m_canvas || idx < 0) return;
    m_canvas->setChartType(static_cast<PlotChartType>(m_chartTypeCombo->itemData(idx).toInt()));
  });
  connect(m_exportPngBtn, &QPushButton::clicked, this, &TimingPlotterDialog::promptExportPng);
  connect(m_exportSvgBtn, &QPushButton::clicked, this, &TimingPlotterDialog::promptExportSvg);
  connect(m_exportCsvBtn, &QPushButton::clicked, this, &TimingPlotterDialog::promptExportCsv);
  connect(m_copyImageBtn, &QPushButton::clicked, this, &TimingPlotterDialog::copyImageToClipboard);
  connect(m_canvas, &TimingPlotCanvasWidget::hoverSummaryChanged, this, [this](const QString& txt) {
    if (m_hoverLabel) m_hoverLabel->setText(txt);
  });

  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeChanged, this, [this](const QString&) {
            core::managers::ThemeManager::syncOrDeferTheme(this, [this]() { reloadStyle(); });
          });

  reloadStyle();
  updateStatusSummary();
}

void TimingPlotterDialog::setDataset(const PlotDataset& dataset) {
  if (!m_canvas) return;
  m_canvas->setDataset(dataset);
  if (m_chartTypeCombo) {
    QSignalBlocker sb(m_chartTypeCombo);
    const int idx = m_chartTypeCombo->findData(static_cast<int>(dataset.recommendedChartType));
    if (idx >= 0) m_chartTypeCombo->setCurrentIndex(idx);
  }
  if (!dataset.title.trimmed().isEmpty()) {
    setWindowTitle(tr("Array & Timing Plotter - %1").arg(dataset.title.trimmed()));
  }
  const bool hasData = !dataset.isEmpty();
  if (m_exportPngBtn) m_exportPngBtn->setEnabled(hasData);
  if (m_exportSvgBtn) m_exportSvgBtn->setEnabled(hasData && TimingPlotCanvasWidget::isSvgExportAvailable());
  if (m_exportCsvBtn) m_exportCsvBtn->setEnabled(hasData);
  if (m_copyImageBtn) m_copyImageBtn->setEnabled(hasData);
  updateStatusSummary();
}

qreal TimingPlotterDialog::selectedExportScale() const {
  if (!m_scaleCombo) return 2.0;
  return m_scaleCombo->currentData().toDouble() > 0.0 ? m_scaleCombo->currentData().toDouble() : 2.0;
}

QString TimingPlotterDialog::suggestedBaseFileName() const {
  QString base = m_canvas ? m_canvas->dataset().title.trimmed().toLower() : QString();
  base.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("_"));
  while (base.startsWith(QLatin1Char('_'))) base.remove(0, 1);
  while (base.endsWith(QLatin1Char('_'))) base.chop(1);
  if (base.isEmpty()) base = QStringLiteral("gridlock_plot");
  const QString ws = core::ConfigManager::instance().workspacePath().trimmed();
  return ws.isEmpty() ? base : QDir(ws).filePath(base);
}

void TimingPlotterDialog::updateStatusSummary() {
  if (!m_statusLabel || !m_canvas) return;
  const auto& ds = m_canvas->dataset();
  if (ds.isEmpty()) {
    m_statusLabel->setText(tr("No plottable data loaded."));
    return;
  }
  const QString src = (ds.source == PlotSourceKind::Timepoints) ? tr("Timepoints")
                      : (ds.source == PlotSourceKind::Caliper)  ? tr("Caliper")
                                                                : tr("Dataset");
  m_statusLabel->setText(tr("%1: %2 series, %3 data point(s)")
                             .arg(src)
                             .arg(ds.series.size())
                             .arg(ds.totalPointCount()));
}

bool TimingPlotterDialog::exportPng(const QString& filePath, qreal dpr, QString* errorOut) {
  if (!m_canvas) return false;
  const bool ok =
      m_canvas->renderToPng(filePath, QSize(kExportLogicalWidth, kExportLogicalHeight), dpr, errorOut);
  if (m_statusLabel) {
    m_statusLabel->setText(ok ? tr("Exported PNG (%1x): %2").arg(dpr, 0, 'f', 0).arg(filePath)
                              : tr("PNG export failed."));
  }
  return ok;
}

bool TimingPlotterDialog::exportSvg(const QString& filePath, QString* errorOut) {
  if (!m_canvas) return false;
  const bool ok =
      m_canvas->renderToSvg(filePath, QSize(kExportLogicalWidth, kExportLogicalHeight), errorOut);
  if (m_statusLabel) {
    m_statusLabel->setText(ok ? tr("Exported SVG: %1").arg(filePath) : tr("SVG export failed."));
  }
  return ok;
}

bool TimingPlotterDialog::exportCsv(const QString& filePath, QString* errorOut) {
  if (!m_canvas) return false;
  const bool ok = m_canvas->dataset().exportCsv(filePath, errorOut);
  if (m_statusLabel) {
    m_statusLabel->setText(ok ? tr("Exported CSV: %1").arg(filePath) : tr("CSV export failed."));
  }
  return ok;
}

void TimingPlotterDialog::copyImageToClipboard() {
  if (!m_canvas) return;
  const qreal dpr = selectedExportScale();
  const QImage img = m_canvas->renderToImage(QSize(kExportLogicalWidth, kExportLogicalHeight), dpr);
  if (QClipboard* cb = QGuiApplication::clipboard(); cb && !img.isNull()) {
    cb->setImage(img);
    if (m_statusLabel) {
      m_statusLabel->setText(tr("Copied %1x plot image to clipboard.").arg(dpr, 0, 'f', 0));
    }
  }
}

void TimingPlotterDialog::promptExportPng() {
  if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
  const QString chosen = QFileDialog::getSaveFileName(
      this, tr("Export Plot as PNG"), suggestedBaseFileName() + QStringLiteral(".png"),
      tr("PNG Images (*.png);;All Files (*)"));
  if (!chosen.trimmed().isEmpty()) {
    (void)exportPng(chosen.trimmed(), selectedExportScale());
  }
}

void TimingPlotterDialog::promptExportSvg() {
  if (!TimingPlotCanvasWidget::isSvgExportAvailable()) return;
  if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
  const QString chosen = QFileDialog::getSaveFileName(
      this, tr("Export Plot as SVG"), suggestedBaseFileName() + QStringLiteral(".svg"),
      tr("SVG Vector Graphics (*.svg);;All Files (*)"));
  if (!chosen.trimmed().isEmpty()) {
    (void)exportSvg(chosen.trimmed());
  }
}

void TimingPlotterDialog::promptExportCsv() {
  if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
  const QString chosen = QFileDialog::getSaveFileName(
      this, tr("Export Plotted Series as CSV"), suggestedBaseFileName() + QStringLiteral(".csv"),
      tr("CSV Files (*.csv);;All Files (*)"));
  if (!chosen.trimmed().isEmpty()) {
    (void)exportCsv(chosen.trimmed());
  }
}

void TimingPlotterDialog::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiFont = core::ThemeManager::uiFont();
  const double uiPt = uiFont.pointSizeF() > 0.0 ? uiFont.pointSizeF() : 9.0;
  setStyleSheet(QStringLiteral(
                    "QDialog#TimingPlotterDialog { background: %1; color: %2; font-family: '%3'; font-size: %4pt; } "
                    "QDialog#TimingPlotterDialog QLabel { color: %2; } "
                    "QDialog#TimingPlotterDialog QLabel#timingPlotStatusLabel, "
                    "QDialog#TimingPlotterDialog QLabel#timingPlotHoverLabel { color: %5; } "
                    "QDialog#TimingPlotterDialog QPushButton, QDialog#TimingPlotterDialog QComboBox { "
                    "  background: %6; color: %2; border: 1px solid %7; border-radius: 4px; padding: 4px 10px; } "
                    "QDialog#TimingPlotterDialog QPushButton:hover, QDialog#TimingPlotterDialog QPushButton:focus { border-color: %8; } "
                    "QDialog#TimingPlotterDialog QPushButton:disabled { color: %5; }")
                    .arg(pal.canvasHex, pal.textHex, uiFont.family(), QString::number(uiPt, 'f', 1),
                         pal.mutedTextHex, pal.surfaceHex, pal.borderHex, pal.accentHex));
  if (m_canvas) m_canvas->update();
}

}  // namespace gridlock::ui
