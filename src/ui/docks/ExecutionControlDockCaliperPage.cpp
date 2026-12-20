/**
 * @file ExecutionControlDockCaliperPage.cpp
 * @brief Dedicated Caliper Profiler sidebar page (`PROFILING -> Caliper Profiler`)
 *        and status badge synchronization for `ExecutionControlDock`.
 */

#include "ExecutionControlDock.hpp"

#include "../../core/hpc/analysis/CaliperQueryParser.hpp"
#include "../../core/hpc/system/CaliperEnv.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../dialogs/plotter/TimingPlotterDialog.hpp"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGuiApplication>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

QString resolveExistingCaliPath(const QString& rawPath) {
  const QString cleaned = rawPath.trimmed();
  if (cleaned.isEmpty()) return {};
  const QFileInfo direct(cleaned);
  if (direct.exists() && direct.isFile()) return direct.absoluteFilePath();
  if (direct.isRelative()) {
    const QString ws = core::ConfigManager::instance().workspacePath().trimmed();
    if (!ws.isEmpty()) {
      const QFileInfo inWs(QDir(ws).filePath(cleaned));
      if (inWs.exists() && inWs.isFile()) return inWs.absoluteFilePath();
    }
  }
  return {};
}

}  // namespace

void ExecutionControlDock::buildCaliperProfilerPage() {
  auto* scroll = new QScrollArea(m_contentStack);
  scroll->setObjectName(QStringLiteral("execCaliperPageScroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);

  auto* page = new QWidget(scroll);
  page->setObjectName(QStringLiteral("execCaliperProfilerPage"));
  auto* v = new QVBoxLayout(page);
  v->setContentsMargins(14, 12, 14, 12);
  v->setSpacing(10);

  auto* hdr = new QLabel(categoryTitle(SidebarCategory::CaliperProfiler), page);
  hdr->setObjectName(QStringLiteral("secondaryPageHeading"));
  v->addWidget(hdr);

  auto* sub = new QLabel(
      tr("Configure runtime Caliper profiling injected on target launch via CALI_CONFIG "
         "and optional LD_PRELOAD without rebuilding GridLock."),
      page);
  sub->setObjectName(QStringLiteral("execCaliperMutedHint"));
  sub->setWordWrap(true);
  v->addWidget(sub);

  // Card 1: Preset, CALI_CONFIG, capture output, and LD_PRELOAD controls.
  auto* cfgCard = new QFrame(page);
  cfgCard->setObjectName(QStringLiteral("execCaliperConfigCard"));
  cfgCard->setProperty("gl_caliper_card", true);
  auto* cfgLayout = new QVBoxLayout(cfgCard);
  cfgLayout->setContentsMargins(12, 10, 12, 12);
  cfgLayout->setSpacing(8);

  auto* cfgTitle = new QLabel(tr("Profiling Configuration"), cfgCard);
  cfgTitle->setObjectName(QStringLiteral("execCaliperCardTitle"));
  cfgLayout->addWidget(cfgTitle);

  auto* form = new QFormLayout();
  form->setContentsMargins(0, 2, 0, 0);
  form->setHorizontalSpacing(12);
  form->setVerticalSpacing(8);
  form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

  m_caliperPresetCombo = new QComboBox(cfgCard);
  m_caliperPresetCombo->setObjectName(QStringLiteral("execCaliperPresetCombo"));
  m_caliperPresetCombo->addItem(QStringLiteral("Off"), static_cast<int>(core::CaliperPreset::Off));
  m_caliperPresetCombo->addItem(QStringLiteral("runtime-report"),
                                static_cast<int>(core::CaliperPreset::RuntimeReport));
  m_caliperPresetCombo->addItem(QStringLiteral("runtime-profile"),
                                static_cast<int>(core::CaliperPreset::RuntimeProfile));
  m_caliperPresetCombo->addItem(QStringLiteral("openmp-report"),
                                static_cast<int>(core::CaliperPreset::OpenMpReport));
  m_caliperPresetCombo->addItem(QStringLiteral("mpi-report (LD_PRELOAD)"),
                                static_cast<int>(core::CaliperPreset::MpiReportPreload));
  m_caliperPresetCombo->addItem(QStringLiteral("callpath-sample-report (LD_PRELOAD)"),
                                static_cast<int>(core::CaliperPreset::CallpathSampleReportPreload));
  m_caliperPresetCombo->addItem(QStringLiteral("Custom"), static_cast<int>(core::CaliperPreset::Custom));
  m_caliperPresetCombo->setToolTip(
      tr("Select a Caliper profiling preset. LD_PRELOAD presets work on unmodified dynamically "
         "linked binaries (non-setuid) at launch and cannot attach to already-running processes."));
  form->addRow(tr("Preset:"), m_caliperPresetCombo);

  auto* configHost = new QWidget(cfgCard);
  auto* configLayout = new QVBoxLayout(configHost);
  configLayout->setContentsMargins(0, 0, 0, 0);
  configLayout->setSpacing(4);

  m_caliperCustomEdit = new QLineEdit(configHost);
  m_caliperCustomEdit->setObjectName(QStringLiteral("execCaliperCustomEdit"));
  m_caliperCustomEdit->setPlaceholderText(
      tr("Custom CALI_CONFIG (e.g. runtime-report,mem.highwatermark)"));
  configLayout->addWidget(m_caliperCustomEdit);

  m_caliperConfigPreviewEdit = new QLineEdit(configHost);
  m_caliperConfigPreviewEdit->setObjectName(QStringLiteral("execCaliperConfigPreview"));
  m_caliperConfigPreviewEdit->setReadOnly(true);
  m_caliperConfigPreviewEdit->setPlaceholderText(tr("(disabled)"));
  configLayout->addWidget(m_caliperConfigPreviewEdit);
  form->addRow(tr("CALI_CONFIG:"), configHost);

  auto* outRow = new QWidget(cfgCard);
  auto* outH = new QHBoxLayout(outRow);
  outH->setContentsMargins(0, 0, 0, 0);
  outH->setSpacing(6);

  m_caliperOutputEdit = new QLineEdit(outRow);
  m_caliperOutputEdit->setObjectName(QStringLiteral("execCaliperOutputEdit"));
  m_caliperOutputEdit->setPlaceholderText(tr("Optional .cali capture path (adds spot(output=...))"));
  m_caliperOutputEdit->setClearButtonEnabled(true);
  outH->addWidget(m_caliperOutputEdit, 1);

  m_caliperDefaultOutBtn = new QPushButton(tr("Default .cali"), outRow);
  m_caliperDefaultOutBtn->setObjectName(QStringLiteral("execCaliperDefaultOutBtn"));
  m_caliperDefaultOutBtn->setCheckable(true);
  m_caliperDefaultOutBtn->setToolTip(
      tr("Toggle default gridlock_profile.cali output file for cali-query."));
  outH->addWidget(m_caliperDefaultOutBtn);

  m_caliperBrowseBtn = new QPushButton(tr("Browse..."), outRow);
  m_caliperBrowseBtn->setObjectName(QStringLiteral("execCaliperBrowseBtn"));
  m_caliperBrowseBtn->setToolTip(tr("Choose .cali output file path."));
  outH->addWidget(m_caliperBrowseBtn);

  m_caliperOpenReportBtn = new QPushButton(tr("Open in Caliper Report"), outRow);
  m_caliperOpenReportBtn->setObjectName(QStringLiteral("execCaliperOpenReportBtn"));
  m_caliperOpenReportBtn->setEnabled(false);
  m_caliperOpenReportBtn->setToolTip(
      tr("Open the existing .cali capture directly in the Caliper Report dock."));
  outH->addWidget(m_caliperOpenReportBtn);

  m_caliperPlotReportBtn = new QPushButton(tr("Plot Report..."), outRow);
  m_caliperPlotReportBtn->setObjectName(QStringLiteral("execCaliperPlotReportBtn"));
  m_caliperPlotReportBtn->setEnabled(false);
  m_caliperPlotReportBtn->setToolTip(
      tr("Parse the existing .cali capture and open it in the Array & Timing Plotter."));
  outH->addWidget(m_caliperPlotReportBtn);
  form->addRow(tr("Output (.cali):"), outRow);

  cfgLayout->addLayout(form);

  // Conditional LD_PRELOAD row (shown when an LD_PRELOAD preset is selected).
  m_caliperPreloadRow = new QWidget(cfgCard);
  m_caliperPreloadRow->setObjectName(QStringLiteral("execCaliperPreloadSection"));
  auto* preloadV = new QVBoxLayout(m_caliperPreloadRow);
  preloadV->setContentsMargins(0, 4, 0, 0);
  preloadV->setSpacing(4);

  auto* preloadForm = new QFormLayout();
  preloadForm->setContentsMargins(0, 0, 0, 0);
  preloadForm->setHorizontalSpacing(12);
  preloadForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

  auto* preloadInputRow = new QWidget(m_caliperPreloadRow);
  auto* preloadH = new QHBoxLayout(preloadInputRow);
  preloadH->setContentsMargins(0, 0, 0, 0);
  preloadH->setSpacing(6);

  m_caliperPreloadEdit = new QLineEdit(preloadInputRow);
  m_caliperPreloadEdit->setObjectName(QStringLiteral("execCaliperPreloadEdit"));
  const QString detectedLib = core::resolveCaliperPreloadLibPath();
  m_caliperPreloadEdit->setPlaceholderText(
      detectedLib.isEmpty() ? tr("libcaliper.so path (auto-detect)")
                            : tr("Auto-detected: %1").arg(detectedLib));
  m_caliperPreloadEdit->setToolTip(
      tr("Optional explicit libcaliper.so path for LD_PRELOAD presets. Existing LD_PRELOAD "
         "entries are preserved."));
  m_caliperPreloadEdit->setClearButtonEnabled(true);
  preloadH->addWidget(m_caliperPreloadEdit, 1);

  m_caliperPreloadBrowseBtn = new QPushButton(tr("Browse .so..."), preloadInputRow);
  m_caliperPreloadBrowseBtn->setObjectName(QStringLiteral("execCaliperPreloadBrowseBtn"));
  m_caliperPreloadBrowseBtn->setToolTip(tr("Browse for libcaliper.so."));
  preloadH->addWidget(m_caliperPreloadBrowseBtn);

  preloadForm->addRow(tr("libcaliper.so:"), preloadInputRow);
  preloadV->addLayout(preloadForm);

  auto* preloadHint = new QLabel(
      tr("Zero-recompile diagnostics for unmodified dynamically linked binaries (non-setuid) at "
         "launch. Cannot attach to already-running processes; preserves existing LD_PRELOAD."),
      m_caliperPreloadRow);
  preloadHint->setObjectName(QStringLiteral("execCaliperMutedHint"));
  preloadHint->setWordWrap(true);
  preloadV->addWidget(preloadHint);
  cfgLayout->addWidget(m_caliperPreloadRow);

  m_caliperWarningLabel = new QLabel(tr("cali-query not in PATH"), cfgCard);
  m_caliperWarningLabel->setObjectName(QStringLiteral("execCaliperWarningBadge"));
  m_caliperWarningLabel->setWordWrap(true);
  m_caliperWarningLabel->setVisible(false);
  cfgLayout->addWidget(m_caliperWarningLabel);

  v->addWidget(cfgCard);

  // Card 2: Exact environment variables injected on launch.
  auto* envCard = new QFrame(page);
  envCard->setObjectName(QStringLiteral("execCaliperEnvCard"));
  envCard->setProperty("gl_caliper_card", true);
  auto* envLayout = new QVBoxLayout(envCard);
  envLayout->setContentsMargins(12, 10, 12, 12);
  envLayout->setSpacing(6);

  auto* envTitle = new QLabel(tr("Injected Launch Environment"), envCard);
  envTitle->setObjectName(QStringLiteral("execCaliperCardTitle"));
  envLayout->addWidget(envTitle);

  m_caliperEnvSummaryLabel = new QLabel(envCard);
  m_caliperEnvSummaryLabel->setObjectName(QStringLiteral("execCaliperEnvSummary"));
  m_caliperEnvSummaryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_caliperEnvSummaryLabel->setWordWrap(true);
  envLayout->addWidget(m_caliperEnvSummaryLabel);

  v->addWidget(envCard);
  v->addStretch(1);

  scroll->setWidget(page);
  m_contentStack->addWidget(scroll);
  m_secondaryPages.insert(static_cast<int>(SidebarCategory::CaliperProfiler), scroll);

  connect(m_caliperPresetCombo, &QComboBox::currentIndexChanged, this,
          [this](int) { syncAndPersistCaliperControls(true); });
  connect(m_caliperCustomEdit, &QLineEdit::editingFinished, this,
          [this]() { syncAndPersistCaliperControls(true); });
  connect(m_caliperCustomEdit, &QLineEdit::textChanged, this,
          [this](const QString&) { syncAndPersistCaliperControls(false); });
  connect(m_caliperOutputEdit, &QLineEdit::textChanged, this, [this](const QString& txt) {
    if (m_caliperDefaultOutBtn) {
      QSignalBlocker sb(m_caliperDefaultOutBtn);
      m_caliperDefaultOutBtn->setChecked(!txt.trimmed().isEmpty());
    }
    syncAndPersistCaliperControls(true);
  });
  connect(m_caliperDefaultOutBtn, &QPushButton::toggled, this, [this](bool checked) {
    if (!m_caliperOutputEdit) return;
    if (checked && m_caliperOutputEdit->text().trimmed().isEmpty()) {
      m_caliperOutputEdit->setText(QStringLiteral("gridlock_profile.cali"));
    } else if (!checked &&
               m_caliperOutputEdit->text().trimmed() == QLatin1String("gridlock_profile.cali")) {
      m_caliperOutputEdit->clear();
    }
  });
  connect(m_caliperBrowseBtn, &QPushButton::clicked, this, [this]() {
    if (!m_caliperOutputEdit) return;
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) {
      if (m_caliperOutputEdit->text().trimmed().isEmpty()) {
        m_caliperOutputEdit->setText(QStringLiteral("gridlock_profile.cali"));
      }
      return;
    }
    const QString chosen = QFileDialog::getSaveFileName(
        this, tr("Select Caliper Output File"),
        m_caliperOutputEdit->text().trimmed().isEmpty()
            ? QStringLiteral("gridlock_profile.cali")
            : m_caliperOutputEdit->text().trimmed(),
        tr("Caliper Files (*.cali);;All Files (*)"));
    if (!chosen.trimmed().isEmpty()) {
      m_caliperOutputEdit->setText(chosen.trimmed());
    }
  });
  connect(m_caliperOpenReportBtn, &QPushButton::clicked, this, [this]() {
    if (!m_caliperOutputEdit) return;
    const QString existing = resolveExistingCaliPath(m_caliperOutputEdit->text());
    if (!existing.isEmpty()) {
      emit openCaliperReportRequested(existing);
    }
  });
  connect(m_caliperPlotReportBtn, &QPushButton::clicked, this,
          &ExecutionControlDock::openCaliperFilePlotter);
  connect(m_caliperPreloadEdit, &QLineEdit::editingFinished, this,
          [this]() { syncAndPersistCaliperControls(true); });
  connect(m_caliperPreloadEdit, &QLineEdit::textChanged, this,
          [this](const QString&) { syncAndPersistCaliperControls(false); });
  connect(m_caliperPreloadBrowseBtn, &QPushButton::clicked, this, [this]() {
    if (!m_caliperPreloadEdit) return;
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) return;
    const QString chosen = QFileDialog::getOpenFileName(
        this, tr("Select libcaliper.so"), m_caliperPreloadEdit->text().trimmed(),
        tr("Shared Libraries (*.so *.so.*);;All Files (*)"));
    if (!chosen.trimmed().isEmpty()) {
      m_caliperPreloadEdit->setText(chosen.trimmed());
      syncAndPersistCaliperControls(true);
    }
  });
}

void ExecutionControlDock::loadCaliperControlsFromConfig() {
  if (!m_caliperPresetCombo || !m_caliperCustomEdit || !m_caliperOutputEdit) return;
  const auto cfg = core::ConfigManager::instance().caliperConfig();
  QSignalBlocker b1(m_caliperPresetCombo);
  QSignalBlocker b2(m_caliperCustomEdit);
  QSignalBlocker b3(m_caliperOutputEdit);
  const int idx = m_caliperPresetCombo->findData(static_cast<int>(cfg.preset));
  m_caliperPresetCombo->setCurrentIndex(idx >= 0 ? idx : 0);
  m_caliperCustomEdit->setText(cfg.customConfig);
  m_caliperOutputEdit->setText(cfg.outputFilePath);
  if (m_caliperPreloadEdit) {
    QSignalBlocker bPreload(m_caliperPreloadEdit);
    m_caliperPreloadEdit->setText(cfg.preloadLibPath);
  }
  if (m_caliperDefaultOutBtn) {
    QSignalBlocker b4(m_caliperDefaultOutBtn);
    m_caliperDefaultOutBtn->setChecked(!cfg.outputFilePath.trimmed().isEmpty());
  }
  syncAndPersistCaliperControls(false);
}

void ExecutionControlDock::syncAndPersistCaliperControls(bool persist) {
  if (!m_caliperPresetCombo) return;
  const auto preset = static_cast<core::CaliperPreset>(m_caliperPresetCombo->currentData().toInt());
  const bool active = (preset != core::CaliperPreset::Off);
  const bool isCustom = (preset == core::CaliperPreset::Custom);
  const bool isPreload = core::isCaliperPreloadPreset(preset);

  core::CaliperConfig cfg;
  cfg.preset = preset;
  cfg.customConfig = m_caliperCustomEdit ? m_caliperCustomEdit->text().trimmed() : QString();
  cfg.outputFilePath = m_caliperOutputEdit ? m_caliperOutputEdit->text().trimmed() : QString();
  cfg.preloadLibPath = m_caliperPreloadEdit ? m_caliperPreloadEdit->text().trimmed() : QString();

  if (m_caliperCustomEdit) {
    m_caliperCustomEdit->setEnabled(isCustom);
    m_caliperCustomEdit->setVisible(isCustom);
  }
  if (m_caliperConfigPreviewEdit) {
    m_caliperConfigPreviewEdit->setVisible(!isCustom);
    const QString effective = core::buildCaliConfigValue(cfg);
    m_caliperConfigPreviewEdit->setText(effective.isEmpty() ? tr("(disabled)") : effective);
  }
  if (m_caliperOutputEdit) m_caliperOutputEdit->setEnabled(active);
  if (m_caliperDefaultOutBtn) m_caliperDefaultOutBtn->setEnabled(active);
  if (m_caliperBrowseBtn) m_caliperBrowseBtn->setEnabled(active);
  const QString existingPath = resolveExistingCaliPath(cfg.outputFilePath);
  if (m_caliperOpenReportBtn) m_caliperOpenReportBtn->setEnabled(!existingPath.isEmpty());
  if (m_caliperPlotReportBtn) m_caliperPlotReportBtn->setEnabled(!existingPath.isEmpty());
  if (m_caliperPreloadRow) m_caliperPreloadRow->setVisible(isPreload);
  if (m_caliperPreloadEdit) m_caliperPreloadEdit->setEnabled(isPreload);
  if (m_caliperPreloadBrowseBtn) m_caliperPreloadBrowseBtn->setEnabled(isPreload);

  const auto pal = core::managers::ThemeManager::activePalette();

  if (m_caliperWarningLabel) {
    const bool missingPreloadLib =
        isPreload && core::resolveCaliperPreloadLibPath(cfg.preloadLibPath).isEmpty();
    const bool missingTool = active && !core::isCaliQueryAvailable();
    m_caliperWarningLabel->setStyleSheet(
        QStringLiteral("background: %1; color: %2; border: 1px solid %3; border-radius: 5px; "
                       "padding: 5px 8px; font-weight: 600;")
            .arg(pal.warningBgHex, pal.warningHex, pal.borderHex));
    if (missingPreloadLib) {
      m_caliperWarningLabel->setText(
          tr("libcaliper.so not found. Specify a library path above or install Caliper to enable "
             "LD_PRELOAD profiling."));
      m_caliperWarningLabel->setVisible(true);
    } else if (missingTool) {
      m_caliperWarningLabel->setText(
          tr("cali-query was not found on PATH. Target launches still export CALI_CONFIG, "
             "but cali-query is required to inspect .cali captures."));
      m_caliperWarningLabel->setVisible(true);
    } else {
      m_caliperWarningLabel->setVisible(false);
    }
  }

  if (m_caliperEnvSummaryLabel) {
    QProcessEnvironment previewEnv;
    core::applyCaliperEnv(previewEnv, cfg);
    QStringList lines;
    if (previewEnv.contains(QStringLiteral("CALI_CONFIG"))) {
      lines.append(QStringLiteral("CALI_CONFIG=%1").arg(previewEnv.value(QStringLiteral("CALI_CONFIG"))));
    }
    if (previewEnv.contains(QStringLiteral("CALI_USE_OMPT"))) {
      lines.append(
          QStringLiteral("CALI_USE_OMPT=%1").arg(previewEnv.value(QStringLiteral("CALI_USE_OMPT"))));
    }
    if (previewEnv.contains(QStringLiteral("LD_PRELOAD"))) {
      lines.append(
          QStringLiteral("LD_PRELOAD=%1").arg(previewEnv.value(QStringLiteral("LD_PRELOAD"))));
    }
    m_caliperEnvSummaryLabel->setText(
        lines.isEmpty()
            ? tr("Profiling disabled (no Caliper environment variables will be injected).")
            : lines.join(QLatin1Char('\n')));
  }

  // Update left-sidebar PROFILING -> Caliper Profiler status indicator.
  if (auto it = m_navRows.find(static_cast<int>(SidebarCategory::CaliperProfiler));
      it != m_navRows.end() && it.value().badge) {
    QLabel* badge = it.value().badge;
    badge->setText(active ? tr("On") : tr("Off"));
    badge->setStyleSheet(
        active ? QStringLiteral("color: %1; font-weight: 700;").arg(pal.accentHex)
               : QStringLiteral("color: %1; font-weight: 500;").arg(pal.mutedTextHex));
  }

  // Update subtle clickable footer badge in the bottom GDB/MI3 status bar.
  if (m_caliperFooterBadge) {
    if (active) {
      m_caliperFooterBadge->setText(
          tr("Caliper: %1").arg(m_caliperPresetCombo->currentText()));
      m_caliperFooterBadge->setVisible(true);
    } else {
      m_caliperFooterBadge->setVisible(false);
    }
  }

  if (persist) {
    core::ConfigManager::instance().saveCaliperConfig(cfg);
  }
}

void ExecutionControlDock::openTimepointsPlotter() {
  auto* tracker = m_timepointTracker ? m_timepointTracker : &core::execution::TimepointTracker::instance();
  QVector<core::execution::TimepointHitEntry> hits;
  core::execution::TimepointSummary selectedSummary;
  bool hasSummary = false;

  if (m_selectedEventPointId != 0 && m_registry) {
    if (const auto spec = m_registry->eventPoint(m_selectedEventPointId);
        spec && spec->type == core::execution::EventPointType::Timepoint) {
      hits = tracker->hitLog(m_selectedEventPointId);
      selectedSummary = tracker->summary(m_selectedEventPointId, m_registry);
      hasSummary = true;
    }
  }
  if (!hasSummary && m_registry) {
    for (const auto& spec : m_registry->allEventPoints()) {
      if (spec.type != core::execution::EventPointType::Timepoint) continue;
      const auto tpHits = tracker->hitLog(spec.id);
      for (const auto& h : tpHits) hits.append(h);
      if (!hasSummary) {
        selectedSummary = tracker->summary(spec.id, m_registry);
        hasSummary = true;
      }
    }
  }

  const PlotDataset ds =
      PlotDataset::fromTimepoints(hits, hasSummary ? &selectedSummary : nullptr);
  auto* dlg = new TimingPlotterDialog(window() ? window() : this);
  dlg->setAttribute(Qt::WA_DeleteOnClose, true);
  dlg->setDataset(ds);
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void ExecutionControlDock::openCaliperFilePlotter() {
  if (!m_caliperOutputEdit) return;
  const QString existing = resolveExistingCaliPath(m_caliperOutputEdit->text());
  if (existing.isEmpty()) return;

  const QString exe = QStandardPaths::findExecutable(QStringLiteral("cali-query"));
  if (exe.isEmpty()) {
    emit openCaliperReportRequested(existing);
    return;
  }

  const uint64_t requestGen = ++m_caliperPlotGeneration;
  auto showPlotDialog = [this, existing, requestGen](const core::CaliperParsedReport& parsed) {
    if (requestGen != m_caliperPlotGeneration) return;
    const QString title = tr("Caliper Report - %1").arg(QFileInfo(existing).fileName());
    const PlotDataset ds = PlotDataset::fromCaliperReport(parsed, title);
    auto* dlg = new TimingPlotterDialog(window() ? window() : this);
    dlg->setAttribute(Qt::WA_DeleteOnClose, true);
    dlg->setDataset(ds);
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
  };

  auto* proc = new QProcess(this);
  proc->setProcessChannelMode(QProcess::MergedChannels);
  connect(proc, &QProcess::errorOccurred, this,
          [proc, showPlotDialog](QProcess::ProcessError err) {
            if (err == QProcess::FailedToStart) {
              proc->deleteLater();
              showPlotDialog({});
            }
          });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc, exe, existing, requestGen, showPlotDialog](
              int exitCode, QProcess::ExitStatus exitStatus) {
            const QString output = QString::fromUtf8(proc->readAllStandardOutput());
            proc->deleteLater();
            if (requestGen != m_caliperPlotGeneration) return;

            core::CaliperParsedReport parsed;
            if (exitStatus == QProcess::NormalExit && exitCode == 0) {
              parsed = core::CaliperQueryParser::parseTabularOutput(output);
            }
            if (!parsed.headers.isEmpty() && !parsed.rows.isEmpty()) {
              showPlotDialog(parsed);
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
                    [fallback, timeoutTimer, showPlotDialog](QProcess::ProcessError err) {
                      if (err == QProcess::FailedToStart) {
                        timeoutTimer->stop();
                        fallback->deleteLater();
                        showPlotDialog({});
                      }
                    });
            connect(fallback, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                    [fallback, timeoutTimer, showPlotDialog](int, QProcess::ExitStatus) {
                      timeoutTimer->stop();
                      const QString fbOutput = QString::fromUtf8(fallback->readAllStandardOutput());
                      fallback->deleteLater();
                      showPlotDialog(core::CaliperQueryParser::parseTabularOutput(fbOutput));
                    });
            timeoutTimer->start();
            fallback->start(exe, {QStringLiteral("-t"), existing});
          });
  proc->start(exe, {QStringLiteral("-q"), QStringLiteral("FORMAT json(object)"), existing});
}

}  // namespace gridlock::ui
