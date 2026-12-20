/**
 * @file ArrayPlotDialog.cpp
 * @brief UI layout, coordinator signal binding, and slice/rank control logic for ArrayPlotDialog.
 *
 * Binary buffer decoding, complex projections, statistical aggregation, and CSV/PNG/Gnuplot
 * export routines reside in ArrayPlotExport.cpp.
 */

#include "ArrayPlotDialog.hpp"

#include <algorithm>
#include <utility>

#include <QAbstractItemView>
#include <QAction>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenu>
#include <QScreen>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "../../../core/hpc/dap/DapCoordinator.hpp"
#include "../../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../../core/hpc/IBackendCoordinator.hpp"
#include "../../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

ArrayPlotDialog::~ArrayPlotDialog() {
    if (m_tensorModel) {
        m_tensorModel->setSourceData(nullptr, nullptr);
    }
    if (m_tensorTableView) {
        m_tensorTableView->setModel(nullptr);
    }
}

ArrayPlotDialog::ArrayPlotDialog(::IBackendCoordinator* coordinator, QWidget* parent)
    : QDialog(parent, Qt::Window) {
    setObjectName(QStringLiteral("ArrayPlotDialog"));
    setWindowTitle(tr("Scientific 1D/2D/3D Array, Complex & Tensor Plotter"));
    setModal(false);
    clampToAvailableGeometry();

    const int ctrlMinH = (std::max)(24, fontMetrics().height() + 8);
    auto* root = new QVBoxLayout(this); root->setContentsMargins(10, 10, 10, 10); root->setSpacing(6);
    auto makeCombo = [this, ctrlMinH](const QString& name, int h) {
        auto* cb = new QComboBox(this); cb->setObjectName(name); cb->setMinimumHeight((std::max)(h, ctrlMinH));
        cb->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        connect(cb, &QComboBox::currentIndexChanged, this, [cb](int idx) {
            if (idx >= 0) cb->setToolTip(cb->itemData(idx, Qt::ToolTipRole).toString());
        });
        return cb;
    };
    auto addItemWithTip = [](QComboBox* cb, const QString& label, const QVariant& data, const QString& tip) {
        const int idx = cb->count(); cb->addItem(label, data); cb->setItemData(idx, tip, Qt::ToolTipRole);
        if (idx == 0) cb->setToolTip(tip);
    };
    auto makeSpin = [this, ctrlMinH](const QString& name, int minV, int maxV, int initV, int baseW) {
        auto* sp = new QSpinBox(this); sp->setObjectName(name); sp->setRange(minV, maxV);
        sp->setValue(initV); sp->setMinimumHeight(ctrlMinH);
        const int digitsW = fontMetrics().horizontalAdvance(QString::number(maxV)) + 34;
        sp->setMinimumWidth((std::max)(baseW, digitsW));
        return sp;
    };
    auto makeBtn = [this, ctrlMinH](const QString& text, const QString& name, int h = 24) {
        auto* b = new QPushButton(text, this); b->setObjectName(name); b->setMinimumHeight((std::max)(h, ctrlMinH)); return b;
    };
    auto makeCheck = [this](const QString& text, const QString& name) {
        auto* c = new QCheckBox(text, this); c->setObjectName(name); c->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed); return c;
    };

    // Row 1: Expression with live autocomplete, ElementType, ComplexComponent, PlotMode, Colormap, Refresh, Close.
    auto* topRow = new QHBoxLayout(); topRow->setSpacing(6);
    m_exprEdit = new QLineEdit(this); m_exprEdit->setObjectName(QStringLiteral("arrayPlotExprEdit"));
    m_exprEdit->setPlaceholderText(tr("Expr or slice (e.g., u[16:128:2], data[0], residual)..."));
    m_exprEdit->setMinimumHeight((std::max)(26, ctrlMinH));
    m_completerModel = new QStringListModel(this);
    m_completer = new QCompleter(m_completerModel, this);
    m_completer->setCompletionMode(QCompleter::PopupCompletion);
    m_completer->setCaseSensitivity(Qt::CaseInsensitive);
    m_completer->setFilterMode(Qt::MatchContains);
    if (auto* pop = m_completer->popup()) {
        const auto pal = core::ThemeManager::activePalette();
        pop->setObjectName(QStringLiteral("arrayPlotCompleterPopup"));
        pop->setStyleSheet(QStringLiteral("QAbstractItemView { background-color: %1; color: %2; selection-background-color: %3; selection-color: %4; border: 1px solid %5; padding: 2px; font-size: 9pt; }").arg(pal.headerHex, pal.textHex, pal.accentHex, pal.accentTextHex, pal.borderHex));
    }
    m_exprEdit->setCompleter(m_completer);

    m_typeCombo = makeCombo(QStringLiteral("arrayPlotTypeCombo"), 26);
    addItemWithTip(m_typeCombo, QStringLiteral("double"), static_cast<int>(ElementType::Float64), QStringLiteral("64-bit IEEE-754 double-precision floating point (8 bytes)"));
    addItemWithTip(m_typeCombo, QStringLiteral("float"), static_cast<int>(ElementType::Float32), QStringLiteral("32-bit IEEE-754 single-precision floating point (4 bytes)"));
    addItemWithTip(m_typeCombo, QStringLiteral("int32_t"), static_cast<int>(ElementType::Int32), QStringLiteral("32-bit signed two's-complement integer (4 bytes)"));
    addItemWithTip(m_typeCombo, QStringLiteral("int64_t"), static_cast<int>(ElementType::Int64), QStringLiteral("64-bit signed two's-complement integer (8 bytes)"));
    addItemWithTip(m_typeCombo, QStringLiteral("uint8_t"), static_cast<int>(ElementType::UInt8), QStringLiteral("8-bit unsigned byte buffer (1 byte)"));
    addItemWithTip(m_typeCombo, QStringLiteral("Complex64"), static_cast<int>(ElementType::Complex64), QStringLiteral("Interleaved std::complex<float> / float _Complex (2 x 32-bit float: Re, Im)"));
    addItemWithTip(m_typeCombo, QStringLiteral("Complex128"), static_cast<int>(ElementType::Complex128), QStringLiteral("Interleaved std::complex<double> / double _Complex (2 x 64-bit double: Re, Im)"));

    m_componentCombo = makeCombo(QStringLiteral("arrayPlotComponentCombo"), 26);
    addItemWithTip(m_componentCombo, QStringLiteral("Magnitude |z|"), static_cast<int>(ComplexComponent::Magnitude), QStringLiteral("Complex modulus sqrt(Re(z)^2 + Im(z)^2)"));
    addItemWithTip(m_componentCombo, QStringLiteral("Phase arg(z)"), static_cast<int>(ComplexComponent::Phase), QStringLiteral("Complex phase angle atan2(Im(z), Re(z)) in radians [-pi, pi]"));
    addItemWithTip(m_componentCombo, QStringLiteral("Real Re(z)"), static_cast<int>(ComplexComponent::Real), QStringLiteral("Real component Re(z)"));
    addItemWithTip(m_componentCombo, QStringLiteral("Imag Im(z)"), static_cast<int>(ComplexComponent::Imaginary), QStringLiteral("Imaginary component Im(z)"));
    m_componentCombo->setEnabled(false);

    m_modeCombo = makeCombo(QStringLiteral("arrayPlotModeCombo"), 26);
    addItemWithTip(m_modeCombo, QStringLiteral("1D Line Plot"), static_cast<int>(PlotMode::Line1D), QStringLiteral("Continuous 1D line series with optional previous-stop delta curve and multi-rank overlay"));
    addItemWithTip(m_modeCombo, QStringLiteral("1D Bar / Stem"), static_cast<int>(PlotMode::Stem1D), QStringLiteral("Discrete 1D stem/impulse plot suited for FFT bins and histograms"));
    addItemWithTip(m_modeCombo, QStringLiteral("2D Heatmap"), static_cast<int>(PlotMode::Heatmap2D), QStringLiteral("2D false-color matrix heatmap over [Ny x Nx] cells"));
    addItemWithTip(m_modeCombo, QStringLiteral("Scalar History"), static_cast<int>(PlotMode::ScalarHistory), QStringLiteral("Scalar convergence time-series accumulated across debugger stops"));

    m_colormapCombo = makeCombo(QStringLiteral("arrayPlotColormapCombo"), 26);
    addItemWithTip(m_colormapCombo, QStringLiteral("Viridis"), static_cast<int>(Colormap::Viridis), QStringLiteral("Perceptually uniform Viridis scientific colormap"));
    addItemWithTip(m_colormapCombo, QStringLiteral("Plasma"), static_cast<int>(Colormap::Plasma), QStringLiteral("High-contrast Plasma thermal colormap"));
    addItemWithTip(m_colormapCombo, QStringLiteral("Cool-Warm"), static_cast<int>(Colormap::CoolWarm), QStringLiteral("Diverging blue-to-red Cool-Warm colormap for signed fields"));
    addItemWithTip(m_colormapCombo, QStringLiteral("Grayscale"), static_cast<int>(Colormap::Grayscale), QStringLiteral("Linear luminance grayscale colormap"));

    m_refreshBtn = makeBtn(QStringLiteral("Plot / Refresh"), QStringLiteral("arrayPlotRefreshBtn"), 26);

    topRow->addWidget(new QLabel(tr("Expr:"), this)); topRow->addWidget(m_exprEdit, 1);
    topRow->addWidget(new QLabel(tr("Type:"), this)); topRow->addWidget(m_typeCombo);
    topRow->addWidget(m_componentCombo);
    topRow->addWidget(m_refreshBtn);
    root->addLayout(topRow);

    // Row 2: Plot mode, Colormap, Tensor shape (Ny, Nx, Nz, Z, Memory Order), Slicing (Off, Str), Log10.
    auto* sliceRow = new QHBoxLayout(); sliceRow->setSpacing(5);
    m_rowsSpin = makeSpin(QStringLiteral("arrayPlotRowsSpin"), 1, 8192, 1, 64);
    m_colsSpin = makeSpin(QStringLiteral("arrayPlotColsSpin"), 1, 65536, 64, 70);
    m_depthSpin = makeSpin(QStringLiteral("arrayPlotDepthSpin"), 1, 4096, 1, 60);
    m_zSliceSpin = makeSpin(QStringLiteral("arrayPlotZSliceSpin"), 0, 0, 0, 56);
    m_zSliceSpin->setEnabled(false);

    m_memoryOrderCombo = makeCombo(QStringLiteral("arrayPlotMemoryOrderCombo"), 24);
    addItemWithTip(m_memoryOrderCombo, QStringLiteral("C Row-Major"), static_cast<int>(TensorSliceTableModel::MemoryOrder::CRowMajor), QStringLiteral("C/C++ row-major contiguous layout: ((z * Ny + row) * Nx) + col"));
    addItemWithTip(m_memoryOrderCombo, QStringLiteral("Fortran Col"), static_cast<int>(TensorSliceTableModel::MemoryOrder::FortranColMajor), QStringLiteral("Fortran/BLAS column-major contiguous layout: ((z * Nx + col) * Ny) + row"));

    m_offsetSpin = makeSpin(QStringLiteral("arrayPlotOffsetSpin"), 0, 10000000, 0, 72);
    m_strideSpin = makeSpin(QStringLiteral("arrayPlotStrideSpin"), 1, 65536, 1, 58);
    m_logScaleCheck = makeCheck(QStringLiteral("Log10"), QStringLiteral("arrayPlotLogScaleCheck"));
    m_resetZoomBtn = makeBtn(QStringLiteral("Reset Zoom"), QStringLiteral("arrayPlotResetZoomBtn"));
    m_resetZoomBtn->setEnabled(false);
    m_clearHistoryBtn = makeBtn(QStringLiteral("Clear History"), QStringLiteral("arrayPlotClearHistoryBtn"));
    m_clearHistoryBtn->hide();
    m_undoClearBtn = makeBtn(QStringLiteral("Undo Clear"), QStringLiteral("arrayPlotUndoClearBtn"));
    m_undoClearBtn->setEnabled(false);
    m_undoClearBtn->hide();

    sliceRow->addWidget(m_modeCombo); sliceRow->addWidget(m_colormapCombo);
    sliceRow->addWidget(new QLabel(tr("Ny:"), this)); sliceRow->addWidget(m_rowsSpin);
    sliceRow->addWidget(new QLabel(tr("Nx:"), this)); sliceRow->addWidget(m_colsSpin);
    sliceRow->addWidget(new QLabel(tr("Nz:"), this)); sliceRow->addWidget(m_depthSpin);
    sliceRow->addWidget(new QLabel(tr("Z:"), this));  sliceRow->addWidget(m_zSliceSpin);
    sliceRow->addWidget(m_memoryOrderCombo);
    sliceRow->addWidget(new QLabel(tr("Off:"), this)); sliceRow->addWidget(m_offsetSpin);
    sliceRow->addWidget(new QLabel(tr("Str:"), this)); sliceRow->addWidget(m_strideSpin);
    sliceRow->addWidget(m_logScaleCheck);
    sliceRow->addStretch(1); root->addLayout(sliceRow);

    // Row 3: Chart / Tensor Table view switcher, Rank controls, Auto-Refresh, Zoom/History, and Exports.
    auto* rankRow = new QHBoxLayout(); rankRow->setSpacing(6);
    m_chartViewBtn = makeBtn(QStringLiteral("Chart"), QStringLiteral("arrayPlotChartViewBtn")); m_chartViewBtn->setCheckable(true); m_chartViewBtn->setChecked(true);
    m_tableViewBtn = makeBtn(QStringLiteral("Tensor Table"), QStringLiteral("arrayPlotTableViewBtn")); m_tableViewBtn->setCheckable(true);

    m_rankCombo = makeCombo(QStringLiteral("arrayPlotRankCombo"), 24);
    const int initRanks = (std::max)(1, coordinator ? coordinator->processCount() : 1);
    for (int r = 0; r < initRanks; ++r) addItemWithTip(m_rankCombo, QStringLiteral("Rank %1").arg(r), r, QStringLiteral("Inspect array memory on MPI Rank %1").arg(r));
    m_overlayRanksCheck = makeCheck(QStringLiteral("Overlay Ranks"), QStringLiteral("arrayPlotOverlayAllRanksCheck"));
    m_rankSubsetEdit = new QLineEdit(QStringLiteral("All"), this);
    m_rankSubsetEdit->setObjectName(QStringLiteral("arrayPlotRankSubsetEdit"));
    m_rankSubsetEdit->setPlaceholderText(tr("All or 0..3"));
    m_rankSubsetEdit->setMinimumWidth(80);
    m_rankSubsetEdit->setMaximumWidth(108);
    m_rankSubsetEdit->setMinimumHeight(ctrlMinH);
    m_autoRefreshCheck = makeCheck(QStringLiteral("Auto-Refresh"), QStringLiteral("arrayPlotAutoRefreshCheck"));
    m_autoRefreshCheck->setChecked(true);

    m_exportCsvBtn = makeBtn(QStringLiteral("Export CSV"), QStringLiteral("arrayPlotExportCsvBtn"));
    m_exportCsvBtn->hide();
    m_savePngBtn = makeBtn(QStringLiteral("Save PNG"), QStringLiteral("arrayPlotSavePngBtn"));
    m_savePngBtn->hide();
    m_gnuplotBtn = makeBtn(QStringLiteral("Open in gnuplot"), QStringLiteral("arrayPlotGnuplotBtn"));
    m_gnuplotBtn->hide();

    m_actionsExportBtn = makeBtn(QStringLiteral("Actions / Export"), QStringLiteral("arrayPlotActionsExportBtn"));
    auto* actionsMenu = new QMenu(m_actionsExportBtn);
    actionsMenu->setObjectName(QStringLiteral("arrayPlotActionsExportMenu"));
    actionsMenu->addAction(tr("Clear History"), this, [this]() { clearScalarHistory(); });
    m_undoClearAction = actionsMenu->addAction(tr("Undo Clear"), this, [this]() { undoClearHistory(); });
    m_undoClearAction->setEnabled(false);
    actionsMenu->addSeparator();
    actionsMenu->addAction(tr("Export CSV..."), this, [this]() { if (m_exportCsvBtn) m_exportCsvBtn->click(); });
    actionsMenu->addAction(tr("Save PNG..."), this, [this]() { if (m_savePngBtn) m_savePngBtn->click(); });
    actionsMenu->addAction(tr("Open in gnuplot"), this, [this]() { openInGnuplot(); });
    m_actionsExportBtn->setMenu(actionsMenu);

    for (QPushButton* btn : {m_chartViewBtn, m_tableViewBtn, m_resetZoomBtn, m_actionsExportBtn}) {
        if (!btn) continue;
        btn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
        const int extra = btn->menu() ? 34 : 20;
        btn->setMinimumWidth(btn->fontMetrics().horizontalAdvance(btn->text()) + extra);
    }
    for (QCheckBox* chk : {m_overlayRanksCheck, m_autoRefreshCheck}) {
        if (!chk) continue;
        chk->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
        chk->setMinimumWidth(chk->fontMetrics().horizontalAdvance(chk->text()) + 28);
    }

    rankRow->addWidget(m_chartViewBtn); rankRow->addWidget(m_tableViewBtn);
    rankRow->addWidget(m_rankCombo); rankRow->addWidget(m_overlayRanksCheck);
    rankRow->addWidget(new QLabel(tr("Ranks:"), this)); rankRow->addWidget(m_rankSubsetEdit);
    rankRow->addWidget(m_autoRefreshCheck);
    rankRow->addWidget(m_resetZoomBtn);
    rankRow->addStretch(1);
    rankRow->addWidget(m_actionsExportBtn);
    root->addLayout(rankRow);

    // Central stacked view: [0] = ArrayPlotCanvas, [1] = virtualized TensorSliceTableModel QTableView.
    m_viewStack = new QStackedWidget(this);
    m_viewStack->setObjectName(QStringLiteral("arrayPlotViewStack"));
    m_canvas = new ArrayPlotCanvas(this);
    m_viewStack->addWidget(m_canvas);

    m_tensorModel = new TensorSliceTableModel(this);
    m_tensorModel->setSourceData(&m_currentSamples, nullptr);
    m_tensorModel->setShape(m_cols, m_rows, m_depth);

    m_tensorTableView = new QTableView(this);
    m_tensorTableView->setObjectName(QStringLiteral("arrayPlotTensorTableView"));
    m_tensorTableView->setModel(m_tensorModel);
    m_tensorTableView->setAlternatingRowColors(true);
    const QFontMetrics codeFm(core::ThemeManager::codeFont());
    m_tensorTableView->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_tensorTableView->horizontalHeader()->setDefaultSectionSize(
        (std::max)(96, codeFm.horizontalAdvance(QStringLiteral("-1.234567e+100")) + 18));
    m_tensorTableView->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_tensorTableView->verticalHeader()->setDefaultSectionSize((std::max)(22, codeFm.height() + 8));
    m_viewStack->addWidget(m_tensorTableView);
    root->addWidget(m_viewStack, 1);

    auto* footerRow = new QHBoxLayout();
    m_statsLabel = new QLabel(tr("Min: 0 | Max: 0 | Mean: 0 | L2: 0 | NaN/Inf: 0 | Changed: 0"), this);
    m_statsLabel->setObjectName(QStringLiteral("arrayPlotStatsLabel"));
    m_languageBadge = new QLabel(gridlock::sourceLanguageLabel(m_activeLanguage), this);
    m_languageBadge->setObjectName(QStringLiteral("arrayPlotLanguageBadge"));
    const auto badgePal = core::ThemeManager::activePalette();
    m_languageBadge->setStyleSheet(QStringLiteral(
        "QLabel#arrayPlotLanguageBadge { padding: 1px 6px; border-radius: 3px; font-weight: 600; "
        "background-color: %1; color: %2; }").arg(badgePal.selectionBgHex, badgePal.infoHex));
    m_hoverLabel = new QLabel(tr("Drag: zoom | Dbl-click: reset | Hover: inspect"), this);
    m_hoverLabel->setObjectName(QStringLiteral("arrayPlotHoverLabel"));
    m_statsLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    footerRow->addWidget(m_statsLabel, 1);
    footerRow->addWidget(m_languageBadge);
    footerRow->addWidget(m_hoverLabel);
    auto* footerBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    footerBox->setObjectName(QStringLiteral("arrayPlotFooterBox"));
    m_closeBtn = footerBox->button(QDialogButtonBox::Close);
    if (m_closeBtn) {
        m_closeBtn->setObjectName(QStringLiteral("arrayPlotCloseBtn"));
        m_closeBtn->setAutoDefault(false);
    }
    footerRow->addWidget(footerBox);
    root->addLayout(footerRow);

    connect(m_refreshBtn, &QPushButton::clicked, this, &ArrayPlotDialog::refreshPlot);
    connect(m_exprEdit, &QLineEdit::returnPressed, this, &ArrayPlotDialog::refreshPlot);
    connect(footerBox, &QDialogButtonBox::rejected, this, &QDialog::close);
    connect(m_typeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        if (m_componentCombo) m_componentCombo->setEnabled(isComplexType(elementType()));
    });
    connect(m_componentCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { recomputeComplexProjection(); });
    connect(m_modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        if (plotMode() == PlotMode::ScalarHistory) {
            m_currentSamples = m_scalarHistory; m_previousSamples.clear(); m_complexPairs.clear();
            const int histCols = (std::max)(1, static_cast<int>(m_scalarHistory.size()));
            m_rankOverlays = m_rankScalarHistories;
            m_tensorModel->setSourceData(&m_currentSamples, nullptr);
            m_tensorModel->setShape(histCols, 1, 1);
            recomputeStats();
        } else {
            m_rows = m_rowsSpin ? (std::max)(1, m_rowsSpin->value()) : m_rows;
            m_cols = m_colsSpin ? (std::max)(1, m_colsSpin->value()) : m_cols;
            m_depth = m_depthSpin ? (std::max)(1, m_depthSpin->value()) : m_depth;
            m_tensorModel->setShape(m_cols, m_rows, m_depth);
        }
        if (m_canvas) { m_canvas->resetZoom(); m_canvas->update(); }
    });
    connect(m_colormapCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { if (m_canvas) m_canvas->update(); });
    connect(m_rowsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int r) {
        m_rows = (std::max)(1, r);
        if (m_rows > 1 && m_modeCombo) m_modeCombo->setCurrentIndex(static_cast<int>(PlotMode::Heatmap2D));
        m_tensorModel->setShape(m_cols, m_rows, m_depth);
        if (m_canvas) m_canvas->update();
    });
    connect(m_colsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int c) {
        m_cols = (std::max)(1, c); m_tensorModel->setShape(m_cols, m_rows, m_depth); if (m_canvas) m_canvas->update();
    });
    connect(m_depthSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int d) {
        m_depth = (std::max)(1, d);
        if (m_zSliceSpin) { m_zSliceSpin->setRange(0, (std::max)(0, m_depth - 1)); m_zSliceSpin->setEnabled(m_depth > 1); }
        m_tensorModel->setShape(m_cols, m_rows, m_depth);
        if (m_canvas) m_canvas->update();
    });
    connect(m_zSliceSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int z) {
        m_tensorModel->setZSlice(z);
        if (m_canvas) m_canvas->update();
    });
    connect(m_memoryOrderCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        m_tensorModel->setMemoryOrder(memoryOrder());
        if (m_canvas) m_canvas->update();
    });
    connect(m_offsetSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int off) {
        const int base = (m_activeLanguage == gridlock::SourceLanguage::Fortran) ? 1 : 0;
        m_sliceOffset = (std::max)(0, off - base);
        if (m_canvas) m_canvas->update();
    });
    connect(m_strideSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int str) { m_sliceStride = (std::max)(1, str); if (m_canvas) m_canvas->update(); });
    connect(m_logScaleCheck, &QCheckBox::toggled, this, [this](bool enabled) { if (m_canvas) m_canvas->setLogScale(enabled); });
    connect(m_resetZoomBtn, &QPushButton::clicked, this, &ArrayPlotDialog::resetZoom);
    connect(m_canvas, &ArrayPlotCanvas::zoomChanged, m_resetZoomBtn, &QPushButton::setEnabled);
    connect(m_clearHistoryBtn, &QPushButton::clicked, this, &ArrayPlotDialog::clearScalarHistory);
    connect(m_undoClearBtn, &QPushButton::clicked, this, &ArrayPlotDialog::undoClearHistory);
    connect(m_chartViewBtn, &QPushButton::clicked, this, [this]() { setTensorTableActive(false); });
    connect(m_tableViewBtn, &QPushButton::clicked, this, [this]() { setTensorTableActive(true); });
    connect(m_rankCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx >= 0) { m_focusedRank = m_rankCombo->itemData(idx).toInt(); if (isAutoRefreshEnabled()) refreshPlot(); }
    });
    connect(m_overlayRanksCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!checked) { m_pendingOverlayRanks.clear(); clearRankOverlays(); } else refreshPlot();
    });
    connect(m_rankSubsetEdit, &QLineEdit::returnPressed, this, [this]() { if (isOverlayRanksEnabled()) refreshPlot(); });
    connect(m_exportCsvBtn, &QPushButton::clicked, this, [this]() {
        const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Export Array CSV"), QStringLiteral("array_plot.csv"), QStringLiteral("CSV Files (*.csv)"));
        if (!p.isEmpty()) (void)exportCsvWithFeedback(p, true);
    });
    connect(m_savePngBtn, &QPushButton::clicked, this, [this]() {
        const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Save Plot PNG"), QStringLiteral("array_plot.png"), QStringLiteral("PNG Images (*.png)"));
        if (!p.isEmpty()) (void)savePngWithFeedback(p, true);
    });
    connect(m_gnuplotBtn, &QPushButton::clicked, this, [this]() { openInGnuplot(); });

    setCoordinator(coordinator);
    reloadStyle();
    connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged,
            this, [this](bool) { reloadStyle(); });
}

void ArrayPlotDialog::clampToAvailableGeometry(const QRect& availGeometry) {
    QRect avail = availGeometry;
    if (!avail.isValid()) {
        const QScreen* scr = screen() ? screen() : QGuiApplication::primaryScreen();
        if (scr && scr->availableGeometry().isValid()) avail = scr->availableGeometry();
    }
    int minW = 860, minH = 520, targetW = 1080, targetH = 640;
    if (avail.isValid() && avail.width() > 0 && avail.height() > 0) {
        const int maxW = (std::max)(640, avail.width() - 32);
        const int maxH = (std::max)(460, avail.height() - 32);
        minW = (std::min)(minW, maxW);
        minH = (std::min)(minH, maxH);
        targetW = (std::min)(targetW, maxW);
        targetH = (std::min)(targetH, maxH);
    }
    setMinimumSize(minW, minH);
    resize(targetW, targetH);
    if (avail.isValid()) {
        const int x = std::clamp(pos().x(), avail.left(), (std::max)(avail.left(), avail.left() + avail.width() - width()));
        const int y = std::clamp(pos().y(), avail.top(), (std::max)(avail.top(), avail.top() + avail.height() - height()));
        move(x, y);
    }
}

void ArrayPlotDialog::updateControlMinimumHeights() {
    const int ctrlMinH = (std::max)(24, fontMetrics().height() + 8);
    for (QPushButton* b : findChildren<QPushButton*>()) b->setMinimumHeight(ctrlMinH);
    for (QLineEdit* e : findChildren<QLineEdit*>()) e->setMinimumHeight(ctrlMinH);
    for (QComboBox* c : findChildren<QComboBox*>()) c->setMinimumHeight(ctrlMinH);
    for (QSpinBox* s : findChildren<QSpinBox*>()) s->setMinimumHeight(ctrlMinH);
}

void ArrayPlotDialog::setCoordinator(::IBackendCoordinator* coordinator) {
    if (m_coordinator == coordinator) { setFocusedRank(m_focusedRank); return; }
    if (m_coordinator) disconnect(m_coordinator.data(), nullptr, this, nullptr);
    m_coordinator = coordinator;
    setFocusedRank(m_focusedRank);
    if (!m_coordinator) return;

    connect(m_coordinator.data(), &IBackendCoordinator::memoryRead, this,
            [this](int rankId, const QString& /*address*/, const QByteArray& data) {
                if (data.isEmpty()) return;
                if (m_pendingOverlayRanks.remove(rankId)) {
                    const int count = (std::max)(1, m_cols);
                    QVector<std::pair<double, double>> pairs;
                    const QVector<double> decoded = decodeStridedBytes(
                        data, elementType(), complexComponent(), count, m_sliceOffset, m_sliceStride,
                        (rankId == m_focusedRank && isComplexType(elementType())) ? &pairs : nullptr);
                    if (!decoded.isEmpty()) {
                        setRankOverlaySamples(rankId, decoded);
                        if (rankId == m_focusedRank) {
                            setSamples(decoded, 1, decoded.size());
                            m_complexPairs = std::move(pairs);
                            m_tensorModel->setSourceData(&m_currentSamples,
                                                         m_complexPairs.isEmpty() ? nullptr : &m_complexPairs);
                        }
                    }
                    return;
                }
                if (!m_awaitingCoordinatorRead || rankId != m_focusedRank) return;
                m_awaitingCoordinatorRead = false;
                loadFromRawBytes(data, elementType(), m_rows, m_cols, m_sliceOffset, m_sliceStride);
            });
    connect(m_coordinator.data(), &IBackendCoordinator::expressionEvaluated, this,
            [this](int rankId, const QString& expr, const QString& result) {
                if (plotMode() != PlotMode::ScalarHistory) return;
                const bool expecting = m_pendingScalarRanks.contains(rankId) ||
                                       (m_awaitingScalarEval && rankId == m_focusedRank);
                if (!expecting) return;
                if (!m_pendingScalarExpr.isEmpty() && expr.trimmed() != m_pendingScalarExpr) return;
                m_pendingScalarRanks.remove(rankId);
                if (rankId == m_focusedRank) m_awaitingScalarEval = false;
                double val = 0.0;
                if (parseScalarResult(result, &val)) appendScalarSample(val, rankId);
            });
    connect(m_coordinator.data(), &IBackendCoordinator::frameLanguageChanged, this,
            [this](int rankId, gridlock::SourceLanguage lang) {
                if (rankId == m_focusedRank) setSourceLanguage(lang);
            });
    setSourceLanguage(m_coordinator->activeLanguageForRank(m_focusedRank));
    if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator.data())) {
        connect(gdb, &gridlock::GdbRankCoordinator::rankStateChanged, this,
                [this](int rankId, const gridlock::RankState& state) {
                    if (rankId == m_focusedRank && state.isStopped()) onTargetStopped(rankId);
                });
    } else if (auto* dap = dynamic_cast<DapCoordinator*>(m_coordinator.data())) {
        connect(dap, &DapCoordinator::executionStopped, this,
                [this](int rankId, const QString&) {
                    if (rankId == m_focusedRank) onTargetStopped(rankId);
                });
    }
}

ArraySliceSpec ArrayPlotDialog::syncSliceControlsFromExpression() {
    const ArraySliceSpec spec = parseArraySliceExpression(expression());
    if (spec.hasSlice) {
        setSliceOffset(spec.offset);
        setSliceStride(spec.stride);
        m_hasExplicitSliceCount = (spec.count > 0);
        if (spec.sliceRows > 0 && spec.sliceCols > 0) {
            setDimensions(spec.sliceRows, spec.sliceCols);
        } else if (spec.count > 0) {
            m_cols = spec.count;
            if (m_colsSpin && m_colsSpin->value() != m_cols) { QSignalBlocker b(m_colsSpin); m_colsSpin->setValue(m_cols); }
            if (m_tensorModel) m_tensorModel->setShape(m_cols, m_rows, m_depth);
        }
    } else {
        m_hasExplicitSliceCount = false;
    }
    return spec;
}

void ArrayPlotDialog::setExpression(const QString& expr) { if (m_exprEdit) m_exprEdit->setText(expr.trimmed()); syncSliceControlsFromExpression(); }
QString ArrayPlotDialog::expression() const { return m_exprEdit ? m_exprEdit->text().trimmed() : QString(); }
QString ArrayPlotDialog::baseExpression() const { return parseArraySliceExpression(expression()).baseExpression; }

void ArrayPlotDialog::setElementType(ElementType type) {
    if (!m_typeCombo) return;
    if (const int idx = m_typeCombo->findData(static_cast<int>(type)); idx >= 0) m_typeCombo->setCurrentIndex(idx);
    if (m_componentCombo) m_componentCombo->setEnabled(isComplexType(type));
}

void ArrayPlotDialog::setElementTypeFromString(const QString& cType) {
    QString lower = cType.toLower();
    if (const auto fArr = gridlock::parseFortranArrayType(cType); fArr.isFortranArray) {
        lower = fArr.elementType.toLower();
        setSourceLanguage(gridlock::SourceLanguage::Fortran);
        if (fArr.dims.size() == 1) setTensorDimensions(fArr.dims[0].extent(), 1, 1);
        else if (fArr.dims.size() == 2) setTensorDimensions(fArr.dims[1].extent(), fArr.dims[0].extent(), 1);
        else if (fArr.dims.size() >= 3) setTensorDimensions(fArr.dims[1].extent(), fArr.dims[0].extent(), fArr.dims[2].extent());
    }
    if (lower.contains(QStringLiteral("complex64")) || (lower.contains(QStringLiteral("complex")) && (lower.contains(QStringLiteral("float")) || lower.contains(QStringLiteral("kind=4")) || lower.contains(QStringLiteral("*8"))))) setElementType(ElementType::Complex64);
    else if (lower.contains(QStringLiteral("complex"))) setElementType(ElementType::Complex128);
    else if (lower.contains(QStringLiteral("float")) || lower.contains(QStringLiteral("real(kind=4)")) || lower.contains(QStringLiteral("real*4"))) setElementType(ElementType::Float32);
    else if (lower.contains(QStringLiteral("uint8")) || lower.contains(QStringLiteral("uchar")) || lower.contains(QStringLiteral("char"))) setElementType(ElementType::UInt8);
    else if (lower.contains(QStringLiteral("int64")) || lower.contains(QStringLiteral("long")) || lower.contains(QStringLiteral("integer(kind=8)")) || lower.contains(QStringLiteral("integer*8"))) setElementType(ElementType::Int64);
    else if (lower.contains(QStringLiteral("int")) || lower.contains(QStringLiteral("integer"))) setElementType(ElementType::Int32);
    else setElementType(ElementType::Float64);
}

ArrayPlotDialog::ElementType ArrayPlotDialog::elementType() const {
    return m_typeCombo ? static_cast<ElementType>(m_typeCombo->currentData().toInt()) : ElementType::Float64;
}

void ArrayPlotDialog::setComplexComponent(ComplexComponent component) {
    if (!m_componentCombo) return;
    if (const int idx = m_componentCombo->findData(static_cast<int>(component)); idx >= 0) {
        if (m_componentCombo->currentIndex() != idx) m_componentCombo->setCurrentIndex(idx);
        else recomputeComplexProjection();
    }
}

ArrayPlotDialog::ComplexComponent ArrayPlotDialog::complexComponent() const {
    return m_componentCombo ? static_cast<ComplexComponent>(m_componentCombo->currentData().toInt())
                            : ComplexComponent::Magnitude;
}

void ArrayPlotDialog::setPlotMode(PlotMode mode) {
    if (m_modeCombo) { if (const int idx = m_modeCombo->findData(static_cast<int>(mode)); idx >= 0) m_modeCombo->setCurrentIndex(idx); }
    if (m_canvas) m_canvas->update();
}
ArrayPlotDialog::PlotMode ArrayPlotDialog::plotMode() const {
    return m_modeCombo ? static_cast<PlotMode>(m_modeCombo->currentData().toInt()) : PlotMode::Line1D;
}

void ArrayPlotDialog::setColormap(Colormap cm) {
    if (m_colormapCombo) { if (const int idx = m_colormapCombo->findData(static_cast<int>(cm)); idx >= 0) m_colormapCombo->setCurrentIndex(idx); }
    if (m_canvas) m_canvas->update();
}
ArrayPlotDialog::Colormap ArrayPlotDialog::colormap() const {
    return m_colormapCombo ? static_cast<Colormap>(m_colormapCombo->currentData().toInt()) : Colormap::Viridis;
}

void ArrayPlotDialog::setDimensions(int rows, int cols) { setTensorDimensions(cols, rows, m_depth); }

void ArrayPlotDialog::setTensorDimensions(int nx, int ny, int nz) {
    m_cols = (std::max)(1, nx); m_rows = (std::max)(1, ny); m_depth = (std::max)(1, nz);
    if (m_rowsSpin && m_rowsSpin->value() != m_rows) { QSignalBlocker b(m_rowsSpin); m_rowsSpin->setValue(m_rows); }
    if (m_colsSpin && m_colsSpin->value() != m_cols) { QSignalBlocker b(m_colsSpin); m_colsSpin->setValue(m_cols); }
    if (m_depthSpin && m_depthSpin->value() != m_depth) { QSignalBlocker b(m_depthSpin); m_depthSpin->setValue(m_depth); }
    if (m_zSliceSpin) {
        QSignalBlocker b(m_zSliceSpin);
        m_zSliceSpin->setRange(0, (std::max)(0, m_depth - 1));
        m_zSliceSpin->setValue(std::clamp(m_zSliceSpin->value(), 0, (std::max)(0, m_depth - 1)));
        m_zSliceSpin->setEnabled(m_depth > 1);
    }
    if (m_tensorModel) m_tensorModel->setShape(m_cols, m_rows, m_depth);
    if (m_rows > 1) setPlotMode(PlotMode::Heatmap2D);
    if (m_canvas) m_canvas->update();
}

void ArrayPlotDialog::setZSlice(int zSlice) {
    if (m_zSliceSpin) m_zSliceSpin->setValue(std::clamp(zSlice, 0, (std::max)(0, m_depth - 1)));
    else if (m_tensorModel) m_tensorModel->setZSlice(zSlice);
    if (m_canvas) m_canvas->update();
}
int ArrayPlotDialog::zSlice() const { return m_tensorModel ? m_tensorModel->zSlice() : 0; }

void ArrayPlotDialog::setMemoryOrder(TensorSliceTableModel::MemoryOrder order) {
    if (m_memoryOrderCombo) {
        if (const int idx = m_memoryOrderCombo->findData(static_cast<int>(order)); idx >= 0) m_memoryOrderCombo->setCurrentIndex(idx);
    }
    if (m_tensorModel) m_tensorModel->setMemoryOrder(order);
    if (m_canvas) m_canvas->update();
}
TensorSliceTableModel::MemoryOrder ArrayPlotDialog::memoryOrder() const {
    return m_memoryOrderCombo
               ? static_cast<TensorSliceTableModel::MemoryOrder>(m_memoryOrderCombo->currentData().toInt())
               : TensorSliceTableModel::MemoryOrder::CRowMajor;
}

void ArrayPlotDialog::setSourceLanguage(gridlock::SourceLanguage lang) {
    const bool wasFortran = (m_activeLanguage == gridlock::SourceLanguage::Fortran);
    const bool isFortran = (lang == gridlock::SourceLanguage::Fortran);
    m_activeLanguage = lang;
    if (m_languageBadge) m_languageBadge->setText(gridlock::sourceLanguageLabel(lang));
    if (m_exprEdit) {
        m_exprEdit->setPlaceholderText(
            isFortran ? QStringLiteral("Expr or slice (e.g., arr(1:64), mat(2:5, 1:4))...")
                      : QStringLiteral("Expr or slice (e.g., u[16:128:2], data[0], residual)..."));
    }
    if (m_offsetSpin) {
        QSignalBlocker b(m_offsetSpin);
        const int base = isFortran ? 1 : 0;
        m_offsetSpin->setMinimum(base);
        m_offsetSpin->setValue(m_sliceOffset + base);
    }
    if (m_tensorModel) m_tensorModel->setIndexBase(isFortran ? 1 : 0);
    if (isFortran) setMemoryOrder(TensorSliceTableModel::MemoryOrder::FortranColMajor);
    else if (wasFortran) setMemoryOrder(TensorSliceTableModel::MemoryOrder::CRowMajor);
}

void ArrayPlotDialog::setTensorTableActive(bool active) {
    if (m_viewStack) m_viewStack->setCurrentIndex(active ? 1 : 0);
    if (m_chartViewBtn) m_chartViewBtn->setChecked(!active);
    if (m_tableViewBtn) m_tableViewBtn->setChecked(active);
}
bool ArrayPlotDialog::isTensorTableActive() const { return m_viewStack && m_viewStack->currentIndex() == 1; }

void ArrayPlotDialog::setSliceOffset(int offset) {
    m_sliceOffset = (std::max)(0, offset);
    const int base = (m_activeLanguage == gridlock::SourceLanguage::Fortran) ? 1 : 0;
    if (m_offsetSpin && m_offsetSpin->value() != m_sliceOffset + base) {
        QSignalBlocker b(m_offsetSpin);
        m_offsetSpin->setValue(m_sliceOffset + base);
    }
    if (m_canvas) m_canvas->update();
}
void ArrayPlotDialog::setSliceStride(int stride) {
    m_sliceStride = (std::max)(1, stride);
    if (m_strideSpin && m_strideSpin->value() != m_sliceStride) { QSignalBlocker b(m_strideSpin); m_strideSpin->setValue(m_sliceStride); }
    if (m_canvas) m_canvas->update();
}

void ArrayPlotDialog::setLogScale(bool enabled) {
    if (m_logScaleCheck && m_logScaleCheck->isChecked() != enabled) m_logScaleCheck->setChecked(enabled);
    else if (m_canvas) m_canvas->setLogScale(enabled);
}
bool ArrayPlotDialog::isLogScale() const { return m_canvas ? m_canvas->isLogScale() : (m_logScaleCheck && m_logScaleCheck->isChecked()); }
void ArrayPlotDialog::resetZoom() { if (m_canvas) m_canvas->resetZoom(); }
bool ArrayPlotDialog::isZoomed() const { return m_canvas && m_canvas->isZoomed(); }
std::pair<int, int> ArrayPlotDialog::visibleXRange() const { return m_canvas ? m_canvas->visibleXRange() : std::pair<int, int>{0, 0}; }
std::pair<int, int> ArrayPlotDialog::visibleYRange() const { return m_canvas ? m_canvas->visibleYRange() : std::pair<int, int>{0, 0}; }

void ArrayPlotDialog::setFocusedRank(int rankId) {
    m_focusedRank = (std::max)(0, rankId);
    if (!m_rankCombo) return;
    const int needed = (std::max)(1, (std::max)(m_coordinator ? m_coordinator->processCount() : 0, m_focusedRank + 1));
    QSignalBlocker b(m_rankCombo);
    if (m_rankCombo->count() != needed || m_rankCombo->findData(m_focusedRank) < 0) {
        m_rankCombo->clear();
        for (int r = 0; r < needed; ++r) { m_rankCombo->addItem(QStringLiteral("Rank %1").arg(r), r); m_rankCombo->setItemData(r, QStringLiteral("Inspect array memory on MPI Rank %1").arg(r), Qt::ToolTipRole); }
    }
    if (const int idx = m_rankCombo->findData(m_focusedRank); idx >= 0 && m_rankCombo->currentIndex() != idx) m_rankCombo->setCurrentIndex(idx);
}

void ArrayPlotDialog::setOverlayRanksEnabled(bool enabled) { if (m_overlayRanksCheck) m_overlayRanksCheck->setChecked(enabled); }
bool ArrayPlotDialog::isOverlayRanksEnabled() const { return m_overlayRanksCheck && m_overlayRanksCheck->isChecked(); }
void ArrayPlotDialog::setRankSubsetSpec(const QString& spec) { if (m_rankSubsetEdit) m_rankSubsetEdit->setText(spec.trimmed()); }
QString ArrayPlotDialog::rankSubsetSpec() const { return m_rankSubsetEdit ? m_rankSubsetEdit->text().trimmed() : QStringLiteral("All"); }
QVector<int> ArrayPlotDialog::selectedOverlayRanks(int totalRanks) const {
    return parseRankSubset(rankSubsetSpec(), (totalRanks >= 0) ? totalRanks : (m_coordinator ? m_coordinator->processCount() : 0));
}
void ArrayPlotDialog::expectOverlayReadForRank(int rankId) { m_pendingOverlayRanks.insert((std::max)(0, rankId)); }
bool ArrayPlotDialog::isAutoRefreshEnabled() const { return m_autoRefreshCheck ? m_autoRefreshCheck->isChecked() : true; }
void ArrayPlotDialog::setAutoRefreshEnabled(bool enabled) { if (m_autoRefreshCheck) m_autoRefreshCheck->setChecked(enabled); }

qint64 ArrayPlotDialog::computeCheckedPlotReadBytes(int depth, int rows, int cols,
                                                    int sliceOffset, int sliceStride,
                                                    ElementType type,
                                                    QString* errorOut) {
    if (depth <= 0 || rows <= 0 || cols <= 0 || sliceOffset < 0 || sliceStride <= 0) {
        if (errorOut) *errorOut = QStringLiteral("Invalid plot dimensions or slice parameters.");
        return -1;
    }
    const qint64 elemSize = byteSizeOf(type);
    if (elemSize <= 0) {
        if (errorOut) *errorOut = QStringLiteral("Invalid element byte size.");
        return -1;
    }
    qint64 xy = 0;
    qint64 elemCount = 0;
    qint64 stridedSpan = 0;
    qint64 spanElems = 0;
    qint64 totalBytes = 0;
    const bool overflow =
        __builtin_mul_overflow(static_cast<qint64>(rows), static_cast<qint64>(cols), &xy) ||
        __builtin_mul_overflow(xy, static_cast<qint64>(depth), &elemCount) ||
        __builtin_mul_overflow(elemCount - 1, static_cast<qint64>(sliceStride), &stridedSpan) ||
        __builtin_add_overflow(static_cast<qint64>(sliceOffset), stridedSpan, &spanElems) ||
        __builtin_add_overflow(spanElems, qint64{1}, &spanElems) ||
        __builtin_mul_overflow(spanElems, elemSize, &totalBytes);
    if (overflow || totalBytes <= 0) {
        if (errorOut) {
            *errorOut = QStringLiteral("Requested plot buffer size overflows 64-bit byte range (max 32 MiB).");
        }
        return -1;
    }
    if (totalBytes > kMaxLivePlotBytes) {
        if (errorOut) {
            const double mib = static_cast<double>(totalBytes) / (1024.0 * 1024.0);
            *errorOut = QStringLiteral("Requested plot buffer (%1 MiB) exceeds the 32 MiB live-plot limit; narrow dimensions or slice range.")
                            .arg(mib, 0, 'f', 1);
        }
        return -1;
    }
    return totalBytes;
}

void ArrayPlotDialog::refreshPlot() {
    const QString rawExpr = expression();
    if (plotMode() == PlotMode::ScalarHistory) {
        if (m_coordinator && !rawExpr.isEmpty()) {
            m_pendingScalarExpr = rawExpr;
            if (isOverlayRanksEnabled()) {
                for (int r : selectedOverlayRanks(m_coordinator->processCount())) {
                    m_pendingScalarRanks.insert(r); m_coordinator->evaluateExpression(r, rawExpr);
                }
            } else {
                m_awaitingScalarEval = true; m_pendingScalarRanks.insert(m_focusedRank);
                m_coordinator->evaluateExpression(m_focusedRank, rawExpr);
            }
        }
        if (m_canvas) m_canvas->update();
        return;
    }

    const ArraySliceSpec spec = syncSliceControlsFromExpression();
    const QString baseExpr = spec.baseExpression;
    if (!baseExpr.isEmpty()) {
        QString sizeErr;
        const qint64 totalBytes64 = computeCheckedPlotReadBytes(
            (std::max)(1, m_depth), (std::max)(1, m_rows), (std::max)(1, m_cols),
            m_sliceOffset, (std::max)(1, m_sliceStride), elementType(), &sizeErr);
        if (totalBytes64 <= 0) {
            setHoverSummaryText(sizeErr);
            if (m_canvas) m_canvas->update();
            return;
        }
        const int totalBytes = static_cast<int>(totalBytes64);
        const QString addrExpr = gridlock::formatArrayBaseAddressExpression(baseExpr, m_activeLanguage);

        if (isOverlayRanksEnabled() && plotMode() != PlotMode::Heatmap2D && m_rows == 1 && m_depth == 1) {
            m_pendingOverlayRanks.clear();
            emit multiRankPlotRequested(baseExpr, totalBytes, elementType(), m_sliceOffset, m_sliceStride);
            if (m_pendingOverlayRanks.isEmpty() && m_coordinator) {
                for (int r : selectedOverlayRanks(m_coordinator->processCount())) {
                    expectOverlayReadForRank(r); m_coordinator->readMemory(r, addrExpr, totalBytes);
                }
            }
        } else if (m_coordinator) {
            m_awaitingCoordinatorRead = true;
            m_coordinator->readMemory(m_focusedRank, addrExpr, totalBytes);
        }
    }
    if (m_canvas) m_canvas->update();
}

void ArrayPlotDialog::onTargetStopped(int rankId) {
    setFocusedRank(rankId);
    if (isAutoRefreshEnabled()) { ++m_stopRefreshCount; refreshPlot(); }
}

bool ArrayPlotDialog::configureFromFortranDescriptor(const QString& arrayName,
                                                     const core::hpc::FortranArrayDescriptor& desc) {
    if (!desc.valid || !desc.allocated || desc.isZeroSized()) return false;
    if (desc.abi != core::hpc::FortranDescriptorAbi::Unknown && desc.baseAddress == 0u) return false;
    setSourceLanguage(gridlock::SourceLanguage::Fortran);
    setExpression(arrayName);
    m_fortranLowerBounds.clear();
    for (const auto& d : desc.dims) m_fortranLowerBounds.append(d.lowerBound);

    const QString et = desc.elementType.toUpper();
    if (et.startsWith(QLatin1String("COMPLEX(8)"))) setElementType(ElementType::Complex128);
    else if (et.startsWith(QLatin1String("COMPLEX(4)"))) setElementType(ElementType::Complex64);
    else if (et.startsWith(QLatin1String("REAL(4)"))) setElementType(ElementType::Float32);
    else if (et.startsWith(QLatin1String("INTEGER(8)"))) setElementType(ElementType::Int64);
    else if (et.startsWith(QLatin1String("INTEGER(4)"))) setElementType(ElementType::Int32);
    else setElementType(ElementType::Float64);

    setMemoryOrder(TensorSliceTableModel::MemoryOrder::FortranColMajor);
    if (desc.dims.size() == 1) {
        setPlotMode(PlotMode::Line1D);
        setDimensions(1, static_cast<int>((std::max)(int64_t{1}, desc.dims[0].extent())));
    } else if (desc.dims.size() == 2) {
        setPlotMode(PlotMode::Heatmap2D);
        setDimensions(static_cast<int>((std::max)(int64_t{1}, desc.dims[0].extent())),
                      static_cast<int>((std::max)(int64_t{1}, desc.dims[1].extent())));
    } else {
        setPlotMode(PlotMode::Heatmap2D);
        setTensorDimensions(static_cast<int>((std::max)(int64_t{1}, desc.dims[0].extent())),
                            static_cast<int>((std::max)(int64_t{1}, desc.dims[1].extent())),
                            static_cast<int>((std::max)(int64_t{1}, desc.dims[2].extent())));
    }
    if (m_languageBadge) {
        m_languageBadge->setText(QStringLiteral("Fortran %1").arg(desc.boundsSummary()));
    }
    return true;
}

}  // namespace gridlock::ui
