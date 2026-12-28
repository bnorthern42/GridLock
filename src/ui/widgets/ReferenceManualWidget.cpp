/**
 * @file ReferenceManualWidget.cpp
 * @brief Implementation of ReferenceManualWidget container and header chrome.
 */

#include "ReferenceManualWidget.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

ReferenceManualWidget::ReferenceManualWidget(QWidget* parent) : QWidget(parent) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    m_stackedWidget = new QStackedWidget(this);
    m_stackedWidget->setContentsMargins(0, 0, 0, 0);
    m_docsetViewer = new DocsetViewerWidget(m_stackedWidget);
    m_manPageViewer = new ManPageViewerWidget(m_stackedWidget);
    m_stackedWidget->addWidget(m_docsetViewer);
    m_stackedWidget->addWidget(m_manPageViewer);

    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("refManualHeaderBar"));

    auto* headerLayout = new QHBoxLayout(m_headerBar);
    headerLayout->setContentsMargins(6, 2, 6, 2);
    headerLayout->setSpacing(6);

    m_docsetsModeBtn = new QPushButton(tr("DOCSETS"), m_headerBar);
    m_docsetsModeBtn->setObjectName(QStringLiteral("refDocsetsModeBtn"));
    m_docsetsModeBtn->setAccessibleName(tr("Show offline docsets and built-in guides"));
    m_docsetsModeBtn->setToolTip(tr("Browse offline Zeal/Dash docsets and built-in MPI/ABI cards"));
    m_docsetsModeBtn->setCheckable(true);
    m_docsetsModeBtn->setChecked(true);
    headerLayout->addWidget(m_docsetsModeBtn);

    m_manPagesModeBtn = new QPushButton(tr("MAN / TLDR"), m_headerBar);
    m_manPagesModeBtn->setObjectName(QStringLiteral("refManPagesModeBtn"));
    m_manPagesModeBtn->setAccessibleName(tr("Show system man pages and tldr command examples"));
    m_manPagesModeBtn->setToolTip(tr("Search local system man pages or tldr command examples asynchronously"));
    m_manPagesModeBtn->setCheckable(true);
    m_manPagesModeBtn->setChecked(false);
    headerLayout->addWidget(m_manPagesModeBtn);

    if (m_docsetViewer->docsetSelector()) {
        m_docsetViewer->docsetSelector()->setParent(m_headerBar);
        headerLayout->addWidget(m_docsetViewer->docsetSelector());
    }

    m_quickTopicCombo = new QComboBox(m_headerBar);
    m_quickTopicCombo->setObjectName(QStringLiteral("refQuickTopicCombo"));
    m_quickTopicCombo->setAccessibleName(tr("Quick reference topic selector"));
    m_quickTopicCombo->setToolTip(tr("Jump directly to a built-in MPI or ABI reference card"));
    m_quickTopicCombo->setMinimumWidth(132);
    m_quickTopicCombo->addItems({
        QStringLiteral("Quick Topic (F1): MPI_Init"), QStringLiteral("MPI_Send"),
        QStringLiteral("MPI_Recv"), QStringLiteral("MPI_Barrier"),
        QStringLiteral("MPI_Allreduce"), QStringLiteral("MPI_Finalize"),
        QStringLiteral("gdb-mi"), QStringLiteral("x86_64-abi"),
        QStringLiteral("ref:cpp"), QStringLiteral("ref:c"), QStringLiteral("ref:fortran"),
        QStringLiteral("ref:mpi"), QStringLiteral("ref:openmp"), QStringLiteral("ref:pthreads"),
        QStringLiteral("ref:slurm"), QStringLiteral("ref:asm-x86_64"), QStringLiteral("ref:asm-armv8"),
        QStringLiteral("ref:gdb")
    });
    connect(m_quickTopicCombo, QOverload<int>::of(&QComboBox::activated),
            this, [this](int idx) {
                if (!m_quickTopicCombo || idx < 0) return;
                QString topic = m_quickTopicCombo->itemText(idx);
                if (topic.startsWith(QStringLiteral("Quick Topic"), Qt::CaseInsensitive)) {
                    topic = topic.section(QLatin1Char(':'), 1).trimmed();
                }
                lookupSymbol(topic);
            });
    headerLayout->addWidget(m_quickTopicCombo);

    if (m_docsetViewer->searchEdit()) {
        m_docsetViewer->searchEdit()->setParent(m_headerBar);
        headerLayout->addWidget(m_docsetViewer->searchEdit(), 1);
    }
    if (m_manPageViewer->manSourceButton()) {
        m_manPageViewer->manSourceButton()->setParent(m_headerBar);
        m_manPageViewer->manSourceButton()->setVisible(false);
        headerLayout->addWidget(m_manPageViewer->manSourceButton());
    }
    if (m_manPageViewer->tldrSourceButton()) {
        m_manPageViewer->tldrSourceButton()->setParent(m_headerBar);
        m_manPageViewer->tldrSourceButton()->setVisible(false);
        headerLayout->addWidget(m_manPageViewer->tldrSourceButton());
    }
    if (m_manPageViewer->sectionSelector()) {
        m_manPageViewer->sectionSelector()->setParent(m_headerBar);
        m_manPageViewer->sectionSelector()->setVisible(false);
        headerLayout->addWidget(m_manPageViewer->sectionSelector());
    }
    if (m_manPageViewer->platformSelector()) {
        m_manPageViewer->platformSelector()->setParent(m_headerBar);
        m_manPageViewer->platformSelector()->setVisible(false);
        headerLayout->addWidget(m_manPageViewer->platformSelector());
    }
    if (m_manPageViewer->searchEdit()) {
        m_manPageViewer->searchEdit()->setParent(m_headerBar);
        m_manPageViewer->searchEdit()->setVisible(false);
        headerLayout->addWidget(m_manPageViewer->searchEdit(), 1);
    }
    if (m_manPageViewer->searchButton()) {
        m_manPageViewer->searchButton()->setParent(m_headerBar);
        m_manPageViewer->searchButton()->setVisible(false);
        headerLayout->addWidget(m_manPageViewer->searchButton());
    }

    mainLayout->addWidget(m_headerBar);
    mainLayout->addWidget(m_stackedWidget, 1);

    auto syncManualHeaderControls = [this]() {
        const bool isManualTab = (m_stackedWidget && m_stackedWidget->currentIndex() == 1);
        const bool isTldr =
            m_manPageViewer && m_manPageViewer->activeSource() == ManPageViewerWidget::SourceKind::Tldr;
        if (m_manPageViewer) {
            if (m_manPageViewer->manSourceButton()) m_manPageViewer->manSourceButton()->setVisible(isManualTab);
            if (m_manPageViewer->tldrSourceButton()) m_manPageViewer->tldrSourceButton()->setVisible(isManualTab);
            if (m_manPageViewer->sectionSelector()) m_manPageViewer->sectionSelector()->setVisible(isManualTab && !isTldr);
            if (m_manPageViewer->platformSelector()) m_manPageViewer->platformSelector()->setVisible(isManualTab && isTldr);
            if (m_manPageViewer->searchEdit()) m_manPageViewer->searchEdit()->setVisible(isManualTab);
            if (m_manPageViewer->searchButton()) m_manPageViewer->searchButton()->setVisible(isManualTab);
        }
    };

    auto syncManualTabTitle = [this](gridlock::core::docs::DocsManualProvider prov) {
        if (!m_manPagesModeBtn) return;
        const bool preferTldr = (prov != gridlock::core::docs::DocsManualProvider::Man);
        m_manPagesModeBtn->setText(preferTldr ? tr("TLDR / MAN") : tr("MAN / TLDR"));
    };
    syncManualTabTitle(gridlock::core::ConfigManager::instance().docsManualProvider());
    gridlock::core::ConfigManager::instance().registerDocsManualProviderListener(
        this, [syncManualTabTitle](gridlock::core::docs::DocsManualProvider prov) {
            syncManualTabTitle(prov);
        });

    auto setModeIndex = [this, syncManualHeaderControls](int index, bool persist) {
        const bool isDocsets = (index == 0);
        m_docsetsModeBtn->setChecked(isDocsets);
        m_manPagesModeBtn->setChecked(!isDocsets);
        m_stackedWidget->setCurrentIndex(isDocsets ? 0 : 1);
        if (m_docsetViewer && m_docsetViewer->docsetSelector()) m_docsetViewer->docsetSelector()->setVisible(isDocsets);
        if (m_docsetViewer && m_docsetViewer->searchEdit()) m_docsetViewer->searchEdit()->setVisible(isDocsets);
        syncManualHeaderControls();
        if (persist) {
            QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
            settings.setValue("ui/reference_manual_tab", isDocsets ? 0 : 1);
        }
    };

    connect(m_manPageViewer, &ManPageViewerWidget::sourceModeChanged, this,
            [syncManualHeaderControls](ManPageViewerWidget::SourceKind) { syncManualHeaderControls(); });
    connect(m_docsetsModeBtn, &QPushButton::clicked, this, [setModeIndex]() { setModeIndex(0, true); });
    connect(m_manPagesModeBtn, &QPushButton::clicked, this, [setModeIndex]() { setModeIndex(1, true); });

    QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int savedIndex = settings.value("ui/reference_manual_tab", 0).toInt();
    setModeIndex(savedIndex == 1 ? 1 : 0, false);
    reloadStyle();
}

void ReferenceManualWidget::reloadStyle() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    if (m_headerBar) {
        m_headerBar->setMinimumHeight(ctrlH + 4);
        m_headerBar->setStyleSheet(QStringLiteral(
            "#refManualHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %6; }"
            "#refManualHeaderBar QLabel { color: %3; font-family: %6; font-size: %7pt; font-weight: 600; }"
            "#refManualHeaderBar QPushButton { min-height: %8px; padding: 1px 8px; "
            "background-color: %4; color: %3; border: 1px solid %2; border-radius: 2px; "
            "font-family: %6; font-size: %7pt; font-weight: 400; }"
            "#refManualHeaderBar QPushButton:hover { background-color: %2; border: 1px solid %5; color: %3; }"
            "#refManualHeaderBar QPushButton:focus { border: 1.5px solid %5; outline: none; }"
            "#refManualHeaderBar QPushButton:checked { background-color: %4; border: 1px solid %5; color: %5; font-weight: 600; }")
                                       .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex, pal.accentHex,
                                            uiStack, uiPt)
                                       .arg(ctrlH));
    }
    if (m_quickTopicCombo) m_quickTopicCombo->setMinimumHeight(ctrlH);
    if (m_docsetViewer) {
        if (m_docsetViewer->docsetSelector()) m_docsetViewer->docsetSelector()->setMinimumHeight(ctrlH);
        if (m_docsetViewer->searchEdit()) m_docsetViewer->searchEdit()->setMinimumHeight(ctrlH);
        m_docsetViewer->reloadStyle();
    }
    if (m_manPageViewer) {
        if (m_manPageViewer->manSourceButton()) m_manPageViewer->manSourceButton()->setMinimumHeight(ctrlH);
        if (m_manPageViewer->tldrSourceButton()) m_manPageViewer->tldrSourceButton()->setMinimumHeight(ctrlH);
        if (m_manPageViewer->sectionSelector()) m_manPageViewer->sectionSelector()->setMinimumHeight(ctrlH);
        if (m_manPageViewer->platformSelector()) m_manPageViewer->platformSelector()->setMinimumHeight(ctrlH);
        if (m_manPageViewer->searchEdit()) m_manPageViewer->searchEdit()->setMinimumHeight(ctrlH);
        if (m_manPageViewer->searchButton()) m_manPageViewer->searchButton()->setMinimumHeight(ctrlH);
        m_manPageViewer->reloadStyle();
    }
}

ReferenceManualWidget::~ReferenceManualWidget() = default;

bool ReferenceManualWidget::lookupSymbol(const QString& rawSymbol) {
    if (!m_docsetViewer) return false;
    if (m_stackedWidget && m_stackedWidget->currentIndex() != 0) m_docsetsModeBtn->click();
    return m_docsetViewer->showSymbolDocumentation(rawSymbol);
}

QStringList ReferenceManualWidget::loadedDocsetNames() const {
    return m_docsetViewer ? m_docsetViewer->loadedDocsetNames() : QStringList();
}

int ReferenceManualWidget::headerBarHeight() const {
    return m_headerBar ? m_headerBar->height() : 0;
}

void ReferenceManualWidget::ensureDocsetsInitialized() {
    if (m_docsetViewer) m_docsetViewer->ensureDocsetsInitialized();
}

void ReferenceManualWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    ensureDocsetsInitialized();
}

}  // namespace gridlock::ui
