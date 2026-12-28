/**
 * @file StructLayoutDialog.cpp
 * @brief Implementation of StructLayoutDialog (pahole-style DWARF struct & cache-line inspector).
 */

#include "StructLayoutDialog.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QColor>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QStringListModel>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include "../../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

StructLayoutDialog::StructLayoutDialog(QWidget* parent)
    : QDialog(parent) {
    setObjectName(QStringLiteral("StructLayoutDialog"));
    setWindowFlags((windowFlags() | Qt::Dialog | Qt::WindowTitleHint |
                    Qt::WindowSystemMenuHint | Qt::WindowCloseButtonHint) &
                   ~Qt::FramelessWindowHint);
    setWindowTitle(tr("Struct & Cache-Line Layout Inspector"));
    resize(880, 620);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto* topBar = new QHBoxLayout();
    topBar->setSpacing(6);
    topBar->addWidget(new QLabel(tr("Struct / Class:"), this));
    m_structNameEdit = new QLineEdit(this);
    m_structNameEdit->setObjectName(QStringLiteral("structLayoutNameEdit"));
    m_structNameEdit->setPlaceholderText(tr("Type struct or class name (e.g. Particle)..."));
    m_typeModel = new QStringListModel(this);
    m_typeCompleter = new QCompleter(m_typeModel, this);
    m_typeCompleter->setCaseSensitivity(Qt::CaseInsensitive);
    m_typeCompleter->setFilterMode(Qt::MatchContains);
    m_typeCompleter->setCompletionMode(QCompleter::PopupCompletion);
    m_structNameEdit->setCompleter(m_typeCompleter);
    topBar->addWidget(m_structNameEdit, 1);

    m_inspectBtn = new QPushButton(tr("Inspect"), this);
    m_inspectBtn->setObjectName(QStringLiteral("structLayoutInspectBtn"));
    m_inspectBtn->setEnabled(false);
    m_inspectBtn->setToolTip(tr("Enter a struct or class name to inspect"));
    topBar->addWidget(m_inspectBtn);
    root->addLayout(topBar);

    m_summaryLabel = new QLabel(tr("Enter a struct name and click Inspect to analyze DWARF layout and 64-byte cache lines."), this);
    m_summaryLabel->setObjectName(QStringLiteral("structLayoutSummaryLabel"));
    m_summaryLabel->setWordWrap(true);
    root->addWidget(m_summaryLabel);

    auto* splitter = new QSplitter(Qt::Vertical, this);
    splitter->setObjectName(QStringLiteral("structLayoutSplitter"));
    splitter->setChildrenCollapsible(false);

    m_table = new EmptyStateItemView<QTableWidget>(
        []() { return QObject::tr("Enter a struct or class name and click Inspect to view its DWARF layout."); },
        0, 6, splitter);
    m_table->setObjectName(QStringLiteral("structLayoutTable"));
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->setVisible(false);
    m_table->setHorizontalHeaderLabels({
        QStringLiteral("OFFSET"), QStringLiteral("SIZE"), QStringLiteral("CACHE LINE"),
        QStringLiteral("FIELD / HOLE"), QStringLiteral("TYPE"), QStringLiteral("NOTES")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setColumnWidth(0, 88);
    m_table->setColumnWidth(1, 64);
    m_table->setColumnWidth(2, 110);
    m_table->setColumnWidth(3, 210);
    m_table->setColumnWidth(4, 160);
    splitter->addWidget(m_table);

    auto* packedContainer = new QWidget(splitter);
    auto* packedLayout = new QVBoxLayout(packedContainer);
    packedLayout->setContentsMargins(0, 4, 0, 0);
    packedLayout->setSpacing(4);
    packedLayout->addWidget(new QLabel(tr("Greedy Optimal Packed Layout Preview:"), packedContainer));
    m_packedPreview = new QPlainTextEdit(packedContainer);
    m_packedPreview->setObjectName(QStringLiteral("structLayoutPackedPreview"));
    m_packedPreview->setReadOnly(true);
    packedLayout->addWidget(m_packedPreview, 1);
    splitter->addWidget(packedContainer);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({360, 160});
    root->addWidget(splitter, 1);

    auto* footerBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    footerBox->setObjectName(QStringLiteral("structLayoutFooterBox"));
    m_closeBtn = footerBox->button(QDialogButtonBox::Close);
    if (m_closeBtn) {
        m_closeBtn->setObjectName(QStringLiteral("structLayoutCloseBtn"));
        m_closeBtn->setAutoDefault(false);
    }
    connect(footerBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(footerBox);

    connect(m_structNameEdit, &QLineEdit::textChanged, this, [this](const QString&) {
        updateInspectButtonState();
    });

    auto runInspect = [this]() {
        const QString name = m_structNameEdit ? m_structNameEdit->text().trimmed() : QString();
        if (!name.isEmpty()) (void)inspectStruct(name);
    };
    connect(m_inspectBtn, &QPushButton::clicked, this, runInspect);
    connect(m_structNameEdit, &QLineEdit::returnPressed, this, runInspect);
    connect(m_typeCompleter, qOverload<const QString&>(&QCompleter::activated), this, [this](const QString& chosen) {
        if (m_structNameEdit) m_structNameEdit->setText(chosen);
        if (!chosen.trimmed().isEmpty()) (void)inspectStruct(chosen.trimmed());
    });

    auto& tm = gridlock::core::ThemeManager::instance();
    connect(&tm, &gridlock::core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
    connect(&tm, &gridlock::core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });
    reloadStyle();
}

void StructLayoutDialog::displayReport(const gridlock::core::hpc::StructLayoutReport& report) {
    m_report = report;
    if (m_structNameEdit && !report.structName.isEmpty()) {
        m_structNameEdit->setText(report.structName);
    }
    if (!report.isValid()) {
        if (m_summaryLabel) {
            m_summaryLabel->setText(report.errorMessage.isEmpty()
                                        ? QStringLiteral("No valid DWARF struct layout available.")
                                        : report.errorMessage);
        }
        if (m_table) m_table->setRowCount(0);
        if (m_packedPreview) m_packedPreview->clear();
        return;
    }

    const QString falseShareNote = report.hasFalseSharingRisk
                                       ? QStringLiteral("FALSE-SHARING RISK (shared/straddling 64B line)")
                                       : QStringLiteral("Clean 64B isolation");
    if (m_summaryLabel) {
        m_summaryLabel->setText(
            QStringLiteral("struct %1 | sizeof = %2 B | align = %3 B | padding = %4 B (%5% wasted) | "
                           "64B cache lines = %6 | packed = %7 B (saves %8 B) | %9")
                .arg(report.structName)
                .arg(report.totalSize)
                .arg(report.naturalAlignment)
                .arg(report.totalPaddingBytes)
                .arg(report.wastedPercent, 0, 'f', 1)
                .arg(report.cacheLineCount)
                .arg(report.packedSize)
                .arg(report.bytesSaved)
                .arg(falseShareNote));
    }

    const auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    auto ensureFg = [&pal](const QColor& fg, const QColor& bg) -> QColor {
        using TP = gridlock::core::ThemeManager::ThemePalette;
        if (TP::wcagContrastRatio(fg, bg) >= 4.5) return fg;
        const QColor anchor = (bg.lightness() < 128) ? QColor(pal.contrastLightTextHex) : QColor(pal.contrastDarkTextHex);
        for (int step = 1; step <= 16; ++step) {
            const double t = static_cast<double>(step) / 16.0;
            const QColor c = QColor::fromRgbF(fg.redF() * (1.0 - t) + anchor.redF() * t,
                                              fg.greenF() * (1.0 - t) + anchor.greenF() * t,
                                              fg.blueF() * (1.0 - t) + anchor.blueF() * t);
            if (TP::wcagContrastRatio(c, bg) >= 4.5) return c;
        }
        return anchor;
    };
    const QColor canvasBg(pal.canvasHex);
    const QColor holeBg(pal.warningBgHex);
    const QColor holeFg = ensureFg(QColor(pal.warningHex), holeBg);
    const QColor lineBg(pal.headerHex);
    const QColor lineFg = ensureFg(QColor(pal.infoHex), lineBg);
    const QColor straddleFg = ensureFg(QColor(pal.errorHex), canvasBg);
    const QColor normalFg = ensureFg(QColor(pal.textHex), canvasBg);

    m_table->setRowCount(0);
    size_t currentLine = static_cast<size_t>(-1);

    auto appendDivider = [&](size_t cl) {
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        const size_t startB = cl * gridlock::core::hpc::DwarfStructLayoutAnalyzer::kCacheLineBytes;
        const size_t endB = startB + gridlock::core::hpc::DwarfStructLayoutAnalyzer::kCacheLineBytes - 1;
        const QString banner = QStringLiteral("Cache Line %1 [%2..%3]").arg(cl).arg(startB).arg(endB);
        for (int c = 0; c < 6; ++c) {
            auto* it = new QTableWidgetItem(c == 2 ? banner : (c == 0 ? QStringLiteral("+%1").arg(startB) : QString()));
            it->setBackground(lineBg);
            it->setForeground(lineFg);
            QFont f = it->font();
            f.setBold(true);
            it->setFont(f);
            m_table->setItem(row, c, it);
        }
    };

    for (const auto& entry : report.entries) {
        if (entry.cacheLineStart != currentLine) {
            currentLine = entry.cacheLineStart;
            appendDivider(currentLine);
        }
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        const QString offText = entry.isBitfield
                                    ? QStringLiteral("+%1:%2").arg(entry.byteOffset).arg(entry.bitOffset)
                                    : QStringLiteral("+%1").arg(entry.byteOffset);
        const QString sizeText = entry.isBitfield && entry.bitWidth > 0
                                     ? QStringLiteral("%1 B (%2b)").arg(entry.byteSize).arg(entry.bitWidth)
                                     : QStringLiteral("%1 B").arg(entry.byteSize);
        const QString clText = entry.straddlesCacheLine
                                   ? QStringLiteral("L%1 -> L%2").arg(entry.cacheLineStart).arg(entry.cacheLineEnd)
                                   : QStringLiteral("Line %1").arg(entry.cacheLineStart);
        QStringList notes;
        if (entry.isPaddingHole) notes << QStringLiteral("Alignment padding hole");
        if (entry.isVptr) notes << QStringLiteral("Virtual table pointer (vptr)");
        if (entry.straddlesCacheLine) notes << QStringLiteral("Straddles 64B cache-line boundary");
        const QStringList cols = {offText, sizeText, clText, entry.name, entry.typeName, notes.join(QStringLiteral("; "))};
        for (int c = 0; c < 6; ++c) {
            auto* it = new QTableWidgetItem(cols[c]);
            if (entry.isPaddingHole) {
                it->setBackground(holeBg);
                it->setForeground(holeFg);
            } else if (entry.straddlesCacheLine) {
                it->setForeground(straddleFg);
            } else {
                it->setForeground(normalFg);
            }
            m_table->setItem(row, c, it);
        }
    }

    QString preview;
    preview += QStringLiteral("// Reordered sizeof(%1) = %2 B (down from %3 B, saves %4 B)\n")
                   .arg(report.structName)
                   .arg(report.packedSize)
                   .arg(report.totalSize)
                   .arg(report.bytesSaved);
    preview += QStringLiteral("struct %1_packed {\n").arg(report.structName);
    for (const auto& pf : report.packedOrder) {
        preview += QStringLiteral("    /* +%1 | %2 B */ %3 %4;\n")
                       .arg(pf.newOffset, 3)
                       .arg(pf.byteSize, 2)
                       .arg(pf.typeName, pf.name);
    }
    preview += QStringLiteral("};\n");
    if (m_packedPreview) m_packedPreview->setPlainText(preview);
}

void StructLayoutDialog::updateInspectButtonState() {
    if (!m_inspectBtn) return;
    if (m_isInspecting) {
        m_inspectBtn->setEnabled(false);
        m_inspectBtn->setText(tr("Analyzing..."));
        m_inspectBtn->setToolTip(tr("DWARF layout analysis in progress..."));
        return;
    }
    const bool hasInput = m_structNameEdit && !m_structNameEdit->text().trimmed().isEmpty();
    m_inspectBtn->setText(tr("Inspect"));
    m_inspectBtn->setEnabled(hasInput);
    m_inspectBtn->setToolTip(hasInput ? tr("Analyze DWARF layout and 64-byte cache lines")
                                      : tr("Enter a struct or class name to inspect"));
}

bool StructLayoutDialog::inspectStruct(const QString& structName, const QString& binaryPath) {
    const QString trimmed = structName.trimmed();
    if (trimmed.isEmpty()) return false;

    const QString bin = !binaryPath.isEmpty()
                            ? binaryPath
                            : (m_binaryProvider ? m_binaryProvider() : QString());
    const uint64_t gen = ++m_inspectGeneration;
    m_isInspecting = true;
    updateInspectButtonState();
    if (m_summaryLabel) {
        m_summaryLabel->setText(tr("Analyzing DWARF... (%1)").arg(trimmed));
    }

    const AnalyzerFn analyzer = m_analyzerFn
                                    ? m_analyzerFn
                                    : AnalyzerFn([](const QString& b, const QString& s) {
                                          return gridlock::core::hpc::DwarfStructLayoutAnalyzer::analyzeStructFromBinary(b, s);
                                      });
    auto* watcher = new QFutureWatcher<gridlock::core::hpc::StructLayoutReport>();
    QPointer<StructLayoutDialog> self(this);
    connect(watcher, &QFutureWatcher<gridlock::core::hpc::StructLayoutReport>::finished, watcher,
            [watcher, self, gen]() {
                const auto rep = watcher->result();
                watcher->deleteLater();
                if (!self || gen != self->m_inspectGeneration) return;
                self->m_isInspecting = false;
                self->updateInspectButtonState();
                self->displayReport(rep);
                emit self->inspectionFinished(rep.isValid());
            });
    watcher->setFuture(QtConcurrent::run([analyzer, bin, trimmed]() { return analyzer(bin, trimmed); }));
    return true;
}

void StructLayoutDialog::setAvailableTypes(const QStringList& types) {
    if (!m_typeModel) return;
    QStringList deduped;
    deduped.reserve(types.size());
    for (const QString& raw : types) {
        const QString t = raw.trimmed();
        if (!t.isEmpty() && !deduped.contains(t)) deduped.append(t);
    }
    deduped.sort(Qt::CaseInsensitive);
    m_typeModel->setStringList(deduped);
}

void StructLayoutDialog::reloadStyle() {
    const auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const double codePt = (codeF.pointSizeF() > 0.0) ? codeF.pointSizeF() : 9.5;
    setStyleSheet(QStringLiteral(
        "QDialog#StructLayoutDialog { background-color: %1; color: %2; }\n"
        "QLabel#structLayoutSummaryLabel { color: %2; font-family: '%5'; font-size: %6pt; padding: 4px 6px; background: %3; border: 1px solid %4; border-radius: 3px; }\n"
        "QTableWidget#structLayoutTable { background-color: %1; alternate-background-color: %7; color: %2; border: 1px solid %4; gridline-color: %4; }\n"
        "QTableWidget#structLayoutTable::item:selected { background-color: %8; color: %9; }\n"
        "QPlainTextEdit#structLayoutPackedPreview { background-color: %1; color: %2; border: 1px solid %4; font-family: '%5'; font-size: %6pt; }\n"
        "QPushButton:disabled { background-color: %10; color: %11; border: 1px solid %4; }\n")
                      .arg(pal.canvasHex, pal.textHex, pal.headerHex, pal.borderHex, codeF.family(),
                           QString::number(codePt, 'f', 1), pal.altRowHex, pal.selectionBgHex,
                           pal.selectionTextHex, pal.disabledBgHex, pal.disabledTextHex));
    if (m_typeCompleter && m_typeCompleter->popup()) {
        m_typeCompleter->popup()->setFont(codeF);
        m_typeCompleter->popup()->setStyleSheet(QStringLiteral(
            "QAbstractItemView { background-color: %1; color: %2; border: 1px solid %3;"
            "  selection-background-color: %4; selection-color: %5; font-family: '%6'; font-size: %7pt; }")
                                                    .arg(pal.surfaceHex, pal.textHex, pal.borderHex,
                                                         pal.selectionBgHex, pal.selectionTextHex, codeF.family())
                                                    .arg(codePt, 0, 'f', 1));
    }
    if (m_report.isValid()) displayReport(m_report);
}

}  // namespace gridlock::ui
