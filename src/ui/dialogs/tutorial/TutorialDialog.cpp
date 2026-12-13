/**
 * @file TutorialDialog.cpp
 * @brief Implementation of interactive tutorial catalog dialog.
 *
 * Implements demo metadata definitions, preview card construction,
 * predefined breakpoint mapping, and tutorial launch dispatching.
 */

#include "TutorialDialog.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QLabel>
#include <QMessageBox>
#include <QVBoxLayout>

namespace gridlock::ui {

/**
 * @struct TutorialInfo
 * @brief Metadata record describing an interactive tutorial module.
 */
struct TutorialInfo {
    QString name;
    QString description;
    QString filePath;
};

// Static catalog defining built-in tutorial sample sources and descriptions.
static const std::vector<TutorialInfo> TUTORIAL_DATA = {
    {"Deadlock Demo", "Demonstrates GridLock's deadlock detection by forcing a deterministic MPI deadlock.", "tutorial/deadlock_demo.c"},
    {"Inspection Demo", "Deeply nested structs and floating-point arrays for testing complex data types.", "tutorial/inspection_demo.cpp"},
    {"Register Demo", "Assembly-injected operations simulating active CPU register states for the Register view.", "tutorial/register_demo.cpp"},
    {"MemView Demo", "Raw memory allocations and explicit pointer states to exercise MemView.", "tutorial/memview_demo.cpp"},
    {"MemView Diff Demo", "Memory allocations that diverge between ranks mid-execution to demonstrate the memory difference tool.", "tutorial/memview_diff_demo.cpp"}
};

/**
 * @brief Constructs tutorial modal dialog with side-by-side catalog and preview pane.
 * @param parent Optional parent widget.
 */
TutorialDialog::TutorialDialog(QWidget* parent)
    : QDialog(parent) {
    setObjectName(QStringLiteral("TutorialDialog"));
    setWindowTitle(tr("Interactive Tutorials"));
    setWindowFlags(Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
    setMinimumSize(560, 360);
    resize(640, 420);

    m_listWidget = new QListWidget(this);
    m_listWidget->setObjectName(QStringLiteral("tutorialCatalogList"));
    m_listWidget->setFrameShape(QFrame::NoFrame);
    m_listWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_listWidget->setProperty("role", "sidebar");

    m_stackedWidget = new QStackedWidget(this);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto* bodyLayout = new QHBoxLayout();
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);
    bodyLayout->addWidget(m_listWidget);
    bodyLayout->addWidget(m_stackedWidget, 1);
    rootLayout->addLayout(bodyLayout, 1);

    auto* footerSep = new QFrame(this);
    footerSep->setObjectName(QStringLiteral("tutorialFooterSep"));
    footerSep->setFixedHeight(1);
    rootLayout->addWidget(footerSep);

    auto* footerWidget = new QWidget(this);
    footerWidget->setObjectName(QStringLiteral("tutorialFooterBar"));
    auto* footerLayout = new QHBoxLayout(footerWidget);
    footerLayout->setContentsMargins(12, 8, 12, 8);
    m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Cancel, footerWidget);
    m_buttonBox->setObjectName(QStringLiteral("tutorialFooterBox"));
    if (QPushButton* cancelBtn = m_buttonBox->button(QDialogButtonBox::Cancel)) {
        cancelBtn->setAutoDefault(false);
        cancelBtn->setDefault(false);
    }
    m_launchBtn = m_buttonBox->addButton(tr("Launch Tutorial"), QDialogButtonBox::AcceptRole);
    m_launchBtn->setObjectName(QStringLiteral("tutorialLaunchBtn"));
    m_launchBtn->setAutoDefault(true);
    m_launchBtn->setDefault(true);
    connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_launchBtn, &QPushButton::clicked, this, &TutorialDialog::onLaunchClicked);
    footerLayout->addWidget(m_buttonBox);
    rootLayout->addWidget(footerWidget);

    connect(m_listWidget, &QListWidget::currentRowChanged, this, &TutorialDialog::onSelectionChanged);
    connect(m_listWidget, &QListWidget::itemActivated, this, [this](QListWidgetItem*) { onLaunchClicked(); });
    connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged,
            this, [this](bool) { reloadStyle(); });

    populateList();
    reloadStyle();

    if (m_listWidget->count() > 0) {
        m_listWidget->setCurrentRow(0);
    }
}

void TutorialDialog::updateScaledMetrics() {
    const QFont uiFont = core::ThemeManager::uiFont();
    const QFontMetrics fm(uiFont);
    const int rowH = (std::max)(28, fm.height() + 10);
    const int btnH = (std::max)(26, fm.height() + 10);

    int maxTextW = 0;
    for (const auto& item : TUTORIAL_DATA) {
        maxTextW = (std::max)(maxTextW, fm.horizontalAdvance(item.name));
    }
    const int listW = (std::max)(180, maxTextW + 34);
    if (m_listWidget) {
        m_listWidget->setMinimumWidth(listW);
        m_listWidget->setMaximumWidth(listW + 40);
        for (int i = 0; i < m_listWidget->count(); ++i) {
            if (QListWidgetItem* it = m_listWidget->item(i)) {
                it->setSizeHint(QSize(listW - 4, rowH));
            }
        }
    }
    if (m_launchBtn) m_launchBtn->setMinimumHeight(btnH);
    if (m_buttonBox) {
        if (QPushButton* cancelBtn = m_buttonBox->button(QDialogButtonBox::Cancel)) {
            cancelBtn->setMinimumHeight(btnH);
        }
    }
}

void TutorialDialog::reloadStyle() {
    const auto pal = core::ThemeManager::activePalette();
    const QFont uiFont = core::ThemeManager::uiFont();
    const QString uiCss = core::ThemeManager::uiFontCssStack();
    const qreal uiPt = (uiFont.pointSizeF() > 0.0) ? uiFont.pointSizeF() : 9.5;
    const QString ptStr = QString::number(uiPt, 'f', 1);

    setStyleSheet(QStringLiteral(
                      "QDialog#TutorialDialog { background: %1; color: %2; font-family: %8; font-size: %9pt; }"
                      "QWidget#tutorialFooterBar { background: %3; }"
                      "QFrame#tutorialFooterSep { background: %4; border: none; }"
                      "QPushButton { background: %3; color: %2; border: 1px solid %4; border-radius: 3px; padding: 4px 12px; }"
                      "QPushButton:hover { border: 1px solid %5; }"
                      "QPushButton:focus { border: 1.5px solid %5; outline: none; }"
                      "QPushButton#tutorialLaunchBtn { background: %5; color: %6; border: 1px solid %5; font-weight: 600; }"
                      "QPushButton#tutorialLaunchBtn:hover { border: 1px solid %2; }"
                      "QLabel { color: %2; background: transparent; }")
                      .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
                           pal.accentHex, pal.accentTextHex, pal.hoverHex, uiCss, ptStr));

    if (m_listWidget) {
        m_listWidget->setFont(uiFont);
        m_listWidget->setStyleSheet(
            QStringLiteral(
                "QListWidget { background: %1; color: %2; border: none; "
                "border-right: 1px solid %3; font-family: %8; font-size: %9pt; }"
                "QListWidget:focus { border: 1.5px solid %7; }"
                "QListWidget::item { padding: 4px 8px; border-left: 2px solid transparent; }"
                "QListWidget::item:hover { background: %4; color: %2; }"
                "QListWidget::item:selected { background: %5; color: %6; "
                "border-left: 2px solid %7; font-weight: 600; }")
                .arg(pal.headerHex, pal.textHex, pal.borderHex, pal.hoverHex,
                     pal.selectionBgHex, pal.selectionTextHex, pal.accentHex, uiCss, ptStr));
    }
    updateScaledMetrics();
}

void TutorialDialog::populateList() {
    for (const auto& item : TUTORIAL_DATA) {
        new QListWidgetItem(item.name, m_listWidget);

        QWidget* page = new QWidget(m_stackedWidget);
        auto* pageLayout = new QVBoxLayout(page);
        pageLayout->setContentsMargins(16, 16, 16, 16);
        pageLayout->setSpacing(8);

        QLabel* titleLabel = new QLabel(QStringLiteral("<h2>%1</h2>").arg(item.name), page);
        QLabel* descLabel = new QLabel(item.description, page);
        descLabel->setWordWrap(true);
        descLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);

        pageLayout->addWidget(titleLabel);
        pageLayout->addWidget(descLabel);
        pageLayout->addStretch();

        page->setProperty("filePath", item.filePath);
        m_stackedWidget->addWidget(page);
    }
}

/**
 * @brief Looks up default breakpoint line set for a tutorial source file.
 * @param filePath Path to tutorial source file.
 * @return Set of line numbers to break at automatically.
 */
QSet<int> TutorialDialog::getBreakpointsForFile(const QString& filePath) {
    // Map specific demo files to educational line locations.
    if (filePath.endsWith("deadlock_demo.c")) {
        return {25, 28};
    } else if (filePath.endsWith("inspection_demo.cpp")) {
        return {76};
    } else if (filePath.endsWith("register_demo.cpp")) {
        return {24, 37};
    } else if (filePath.endsWith("memview_demo.cpp")) {
        return {25};
    } else if (filePath.endsWith("memview_diff_demo.cpp")) {
        return {30};
    }
    return {};
}

/**
 * @brief Injects default breakpoint positions into ConfigManager persistent state.
 * @param relativePath Relative source path.
 * @param absPath Absolute resolved source file path.
 */
void TutorialDialog::injectBreakpoints(const QString& relativePath, const QString& absPath) {
    QSet<int> tutorialBps = getBreakpointsForFile(relativePath);
    if (!tutorialBps.isEmpty()) {
        // Merge demo breakpoints into persistent breakpoints map.
        auto currentBps = gridlock::core::ConfigManager::instance().breakpoints();
        currentBps[absPath].unite(tutorialBps);
        gridlock::core::ConfigManager::instance().saveBreakpoints(currentBps);
    }
}

/**
 * @brief Switches active stacked widget page to match current list selection.
 * @param currentRow Selected row index.
 */
void TutorialDialog::onSelectionChanged(int currentRow) {
    if (currentRow >= 0 && currentRow < m_stackedWidget->count()) {
        m_stackedWidget->setCurrentIndex(currentRow);
    }
}

/**
 * @brief Validates file existence, injects breakpoints, and emits launch request.
 */
void TutorialDialog::onLaunchClicked() {
    QWidget* currentPage = m_stackedWidget->currentWidget();
    if (!currentPage) return;

    QString relativePath = currentPage->property("filePath").toString();
    
    // Resolve relative path against project directory structure.
    QDir projectRoot(QCoreApplication::applicationDirPath());
    projectRoot.cdUp();
    
    QFileInfo fi(projectRoot.absoluteFilePath(relativePath));
    if (!fi.exists()) {
        fi = QFileInfo(relativePath);
    }

    // Display error dialog if sample source cannot be found.
    if (!fi.exists()) {
        QMessageBox::critical(this, "Error", QString("Tutorial file not found:\n%1").arg(fi.absoluteFilePath()));
        return;
    }

    // Persist default educational breakpoints for this demo.
    QString absPath = fi.absoluteFilePath();
    injectBreakpoints(relativePath, absPath);

    // Emit launch signal to MainWindow and close dialog.
    emit launchTutorialRequested(absPath);
    accept();
}

}  // namespace gridlock::ui
