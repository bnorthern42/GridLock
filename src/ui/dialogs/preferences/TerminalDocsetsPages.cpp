/**
 * @file TerminalDocsetsPages.cpp
 * @brief Implementations of DocsetSettingsPage and TerminalSettingsPage widgets.
 */

#include "TerminalDocsetsPages.hpp"
#include "PreferencesFormHelpers.hpp"
#include "../../utils/FileDialogHelper.hpp"
#include "../../widgets/EmptyStateItemView.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/DocsetManager.hpp"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QVBoxLayout>

namespace gridlock::ui {

using prefs_detail::addBrowsePathRow;
using prefs_detail::createStandardPageForm;
using prefs_detail::discoverMonospaceFontFamilies;

// ============================================================================
// DocsetSettingsPage Implementation
// ============================================================================

/**
 * @brief Constructs offline documentation docset management page.
 * @param parent Optional parent widget.
 */
DocsetSettingsPage::DocsetSettingsPage(QWidget* parent)
    : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 16, 20, 24);
    layout->setSpacing(14);

    auto* heading = new QLabel(tr("<b>Offline Docsets &amp; Command Manuals</b>"), this);
    heading->setObjectName(QStringLiteral("heading"));
    layout->addWidget(heading);

    auto* separator = new QLabel(this);
    separator->setFixedHeight(1);
    separator->setObjectName(QStringLiteral("separator"));
    layout->addWidget(separator);

    // Command Manuals (man / tldr) source preferences (always active even without SQL docsets).
    auto* manualHeading = new QLabel(tr("<b>Command Manuals (man / tldr)</b>"), this);
    manualHeading->setObjectName(QStringLiteral("docsManualHeading"));
    layout->addWidget(manualHeading);

    auto* manualForm = new QFormLayout();
    manualForm->setContentsMargins(0, 0, 0, 0);
    manualForm->setSpacing(8);

    m_manualProviderCombo = new QComboBox(this);
    m_manualProviderCombo->setObjectName(QStringLiteral("docsManualProviderCombo"));
    m_manualProviderCombo->setAccessibleName(tr("Documentation Source"));
    m_manualProviderCombo->addItem(tr("man (System Manual Pages)"), QStringLiteral("man"));
    m_manualProviderCombo->addItem(tr("tldr (Fallback to man)"), QStringLiteral("tldr_fallback_man"));
    m_manualProviderCombo->addItem(tr("tldr Only"), QStringLiteral("tldr"));
    m_manualProviderCombo->setToolTip(
        tr("Choose whether command-line manual lookups use system man pages, tldr examples with man fallback, or tldr only."));
    manualForm->addRow(tr("Documentation Source:"), m_manualProviderCombo);

    auto* tldrExeRow = new QHBoxLayout();
    tldrExeRow->setContentsMargins(0, 0, 0, 0);
    tldrExeRow->setSpacing(6);
    m_tldrExecutableEdit = new QLineEdit(this);
    m_tldrExecutableEdit->setObjectName(QStringLiteral("tldrExecutableEdit"));
    m_tldrExecutableEdit->setAccessibleName(tr("tldr Executable"));
    m_tldrExecutableEdit->setPlaceholderText(tr("Auto-detect 'tldr' on PATH"));
    m_tldrExecutableEdit->setToolTip(
        tr("Optional path to a local tldr client binary (tlrc, tealdeer, or tldr). Leave empty to auto-detect on PATH."));
    tldrExeRow->addWidget(m_tldrExecutableEdit, 1);
    auto* tldrExeBrowseBtn = new QPushButton(tr("Browse..."), this);
    tldrExeBrowseBtn->setObjectName(QStringLiteral("tldrExecutableBrowseBtn"));
    tldrExeBrowseBtn->setAccessibleName(tr("Browse for tldr Executable"));
    tldrExeBrowseBtn->setMinimumWidth(92);
    connect(tldrExeBrowseBtn, &QPushButton::clicked, this, [this]() {
        const QString startDir = m_tldrExecutableEdit->text().trimmed().isEmpty()
                                     ? QStringLiteral("/usr/bin")
                                     : QFileInfo(m_tldrExecutableEdit->text().trimmed()).absolutePath();
        QFileDialog dlg(this, tr("Select tldr Executable"), startDir);
        dlg.setFileMode(QFileDialog::ExistingFile);
        FileDialogHelper::configureFileDialog(&dlg, startDir);
        if (dlg.exec() == QDialog::Accepted && !dlg.selectedFiles().isEmpty()) {
            m_tldrExecutableEdit->setText(dlg.selectedFiles().first());
        }
    });
    tldrExeRow->addWidget(tldrExeBrowseBtn);
    manualForm->addRow(tr("tldr Executable:"), tldrExeRow);

    auto* tldrCacheRow = new QHBoxLayout();
    tldrCacheRow->setContentsMargins(0, 0, 0, 0);
    tldrCacheRow->setSpacing(6);
    m_tldrCacheDirEdit = new QLineEdit(this);
    m_tldrCacheDirEdit->setObjectName(QStringLiteral("tldrCacheDirEdit"));
    m_tldrCacheDirEdit->setAccessibleName(tr("tldr Cache Directory"));
    m_tldrCacheDirEdit->setPlaceholderText(tr("Auto-detect standard tldr cache folders"));
    m_tldrCacheDirEdit->setToolTip(
        tr("Optional directory containing local tldr pages (e.g. pages/linux, pages/common). "
           "GridLock never makes background network downloads."));
    tldrCacheRow->addWidget(m_tldrCacheDirEdit, 1);
    auto* tldrCacheBrowseBtn = new QPushButton(tr("Browse..."), this);
    tldrCacheBrowseBtn->setObjectName(QStringLiteral("tldrCacheDirBrowseBtn"));
    tldrCacheBrowseBtn->setAccessibleName(tr("Browse for tldr Cache Directory"));
    tldrCacheBrowseBtn->setMinimumWidth(92);
    connect(tldrCacheBrowseBtn, &QPushButton::clicked, this, [this]() {
        const QString startDir = m_tldrCacheDirEdit->text().trimmed().isEmpty()
                                     ? QDir::homePath()
                                     : m_tldrCacheDirEdit->text().trimmed();
        QFileDialog dlg(this, tr("Select tldr Pages Cache Directory"), startDir);
        dlg.setFileMode(QFileDialog::Directory);
        dlg.setOption(QFileDialog::ShowDirsOnly, true);
        FileDialogHelper::configureFileDialog(&dlg, startDir);
        if (dlg.exec() == QDialog::Accepted && !dlg.selectedFiles().isEmpty()) {
            m_tldrCacheDirEdit->setText(dlg.selectedFiles().first());
        }
    });
    tldrCacheRow->addWidget(tldrCacheBrowseBtn);
    manualForm->addRow(tr("tldr Cache Directory:"), tldrCacheRow);

    auto* tldrHint = new QLabel(
        tr("Reads local cached tldr pages first, then invokes the local tldr CLI if needed (no automatic network fetches)."),
        this);
    tldrHint->setProperty("role", QStringLiteral("formNote"));
    tldrHint->setWordWrap(true);
    manualForm->addRow(QString(), tldrHint);
    layout->addLayout(manualForm);

    auto* docsetSubHeading = new QLabel(tr("<b>Offline API Docsets (Zeal / Dash)</b>"), this);
    docsetSubHeading->setObjectName(QStringLiteral("docsetsSectionHeading"));
    layout->addWidget(docsetSubHeading);

    // Directory selection row with Browse dialog and 1-click Zeal auto-detection.
    auto* dirLayout = new QHBoxLayout();
    dirLayout->addWidget(new QLabel(tr("Docset Directory:"), this));
    m_dirEdit = new QLineEdit(this);
    m_dirEdit->setObjectName(QStringLiteral("docsetDirectoryEdit"));
    dirLayout->addWidget(m_dirEdit);
    auto* browseBtn = new QPushButton(tr("Browse..."), this);
    browseBtn->setObjectName(QStringLiteral("docsetBrowseBtn"));
    browseBtn->setMinimumWidth(92);
    connect(browseBtn, &QPushButton::clicked, this, [this]() {
        // Resolve default Zeal docsets directory under XDG user data or fallback to Home.
        const QString zealDir = QDir::homePath() + QStringLiteral("/.local/share/Zeal/Zeal/docsets");
        QString startDir = m_dirEdit->text().trimmed();
        if (startDir.isEmpty() || startDir == QStringLiteral("/") || !QDir(startDir).exists()) {
            startDir = QDir(zealDir).exists() ? zealDir : QDir::homePath();
        }
        // Configure non-native directory chooser with pruned quick-jump sidebar URLs and unclipped columns.
        QFileDialog dlg(this, tr("Select Docset Directory"), startDir);
        dlg.setFileMode(QFileDialog::Directory);
        dlg.setOption(QFileDialog::ShowDirsOnly, true);
        FileDialogHelper::configureFileDialog(&dlg, startDir);
        // Stage selected directory path in UI state without mutating DocsetManager until Apply/OK.
        if (dlg.exec() == QDialog::Accepted && !dlg.selectedFiles().isEmpty()) {
            const QString chosen = dlg.selectedFiles().first();
            m_dirEdit->setText(chosen);
            m_pendingAutoDetectZeal = false;
            previewDirectory(chosen);
        }
    });
    dirLayout->addWidget(browseBtn);

    // One-click button to stage Zeal docset discovery without mutating DocsetManager until Apply/OK.
    auto* detectZealBtn = new QPushButton(tr("Auto-Detect Zeal Docsets"), this);
    detectZealBtn->setObjectName(QStringLiteral("docsetDetectZealBtn"));
    connect(detectZealBtn, &QPushButton::clicked, this, [this]() {
        const QString zealDir = QDir::homePath() + QStringLiteral("/.local/share/Zeal/Zeal/docsets");
        QString detectedDir;
        if (QDir(zealDir).exists()) {
            detectedDir = zealDir;
        } else {
            for (const QString& candidate : gridlock::core::DocsetManager::instance().defaultZealSearchPaths()) {
                if (QDir(candidate).exists()) {
                    detectedDir = candidate;
                    break;
                }
            }
        }
        if (!detectedDir.isEmpty()) {
            m_dirEdit->setText(detectedDir);
            previewDirectory(detectedDir);
            if (m_detectStatusLabel) {
                m_detectStatusLabel->setText(
                    tr("Detected Zeal docsets folder: %1 (click Apply to load).").arg(detectedDir));
                m_detectStatusLabel->setVisible(true);
            }
        } else if (m_detectStatusLabel) {
            m_detectStatusLabel->setText(
                tr("No Zeal docset directory found in standard locations. Install docsets with Zeal or click Browse... to select a folder."));
            m_detectStatusLabel->setVisible(true);
        }
        m_pendingAutoDetectZeal = true;
    });
    dirLayout->addWidget(detectZealBtn);
    layout->addLayout(dirLayout);

    // Heuristic source-tree scanner button recommending relevant HPC/C++ docsets.
    auto* detectRow = new QHBoxLayout();
    detectRow->setContentsMargins(0, 0, 0, 0);
    detectRow->setSpacing(10);
    m_autoDetectBtn = new QPushButton(tr("Auto-Detect Needs"), this);
    m_autoDetectBtn->setObjectName(QStringLiteral("docsetAutoDetectNeedsBtn"));
    m_autoDetectBtn->setToolTip(tr("Scan the current workspace to suggest relevant offline API docsets."));
    connect(m_autoDetectBtn, &QPushButton::clicked, this, &DocsetSettingsPage::onAutoDetect);
    detectRow->addWidget(m_autoDetectBtn, 0, Qt::AlignLeft);

    m_detectStatusLabel = new QLabel(this);
    m_detectStatusLabel->setObjectName(QStringLiteral("docsetDetectStatusLabel"));
    m_detectStatusLabel->setProperty("role", QStringLiteral("formNote"));
    m_detectStatusLabel->setWordWrap(true);
    m_detectStatusLabel->setVisible(false);
    detectRow->addWidget(m_detectStatusLabel, 1);
    layout->addLayout(detectRow);

    // Configure borderless docsets table with alternating row colors, onboarding empty state, and 48px minimum section size.
    m_table = new EmptyStateItemView<QTableWidget>(
        []() {
            return QObject::tr(
                "No offline docsets found.\n"
                "Click 'Auto-Detect Zeal Docsets' or 'Browse...' to point to a directory containing *.docset bundles.");
        },
        0, 1, this);
    m_table->setObjectName(QStringLiteral("docsetsTableWidget"));
    m_table->setFrameShape(QFrame::NoFrame);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->setVisible(false);
    m_table->setHorizontalHeaderLabels({QStringLiteral("Installed Docsets")});
    m_table->horizontalHeader()->setMinimumSectionSize(48);
    m_table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(m_table);

    if (!gridlock::core::DocsetManager::isSqlIndexingAvailable()) {
        const QString reason = gridlock::core::DocsetManager::sqlSupportStatusMessage();
        m_dirEdit->setEnabled(false);
        m_dirEdit->setToolTip(reason);
        browseBtn->setEnabled(false);
        browseBtn->setToolTip(reason);
        detectZealBtn->setEnabled(false);
        detectZealBtn->setToolTip(reason);
        m_autoDetectBtn->setEnabled(false);
        m_autoDetectBtn->setToolTip(reason);
        m_detectStatusLabel->setText(reason);
        m_detectStatusLabel->setVisible(true);
    }

    loadFromSettings();
}

QString DocsetSettingsPage::docsetDirectory() const { return m_dirEdit->text(); }

core::docs::DocsManualProvider DocsetSettingsPage::manualProvider() const {
    if (!m_manualProviderCombo) return core::docs::DocsManualProvider::Man;
    return core::docs::docsManualProviderFromString(m_manualProviderCombo->currentData().toString());
}

QString DocsetSettingsPage::tldrExecutablePath() const {
    return m_tldrExecutableEdit ? m_tldrExecutableEdit->text().trimmed() : QString();
}

QString DocsetSettingsPage::tldrCacheDirectory() const {
    return m_tldrCacheDirEdit ? m_tldrCacheDirEdit->text().trimmed() : QString();
}

/**
 * @brief Restores active docset directory path and man/tldr preferences from settings.
 */
void DocsetSettingsPage::loadFromSettings() {
    m_pendingAutoDetectZeal = false;
    const auto& cfg = gridlock::core::ConfigManager::instance();
    if (m_manualProviderCombo) {
        const QString key = core::docs::docsManualProviderToString(cfg.docsManualProvider());
        const int idx = m_manualProviderCombo->findData(key);
        m_manualProviderCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_tldrExecutableEdit) m_tldrExecutableEdit->setText(cfg.tldrExecutablePath());
    if (m_tldrCacheDirEdit) m_tldrCacheDirEdit->setText(cfg.tldrCacheDirectory());

    QString configuredDir = cfg.docsetDirectory().trimmed();
    const QString zealDir = QDir::homePath() + QStringLiteral("/.local/share/Zeal/Zeal/docsets");
    if (configuredDir.isEmpty() || configuredDir == QStringLiteral("/")) {
        configuredDir = QDir(zealDir).exists() ? zealDir : QDir::homePath();
    }
    m_dirEdit->setText(configuredDir);
    refreshTable();
}

void DocsetSettingsPage::previewDirectory(const QString& dirPath) {
    m_table->setRowCount(0);
    if (!gridlock::core::DocsetManager::isSqlIndexingAvailable()) {
        m_table->insertRow(0);
        auto* statusItem = new QTableWidgetItem(gridlock::core::DocsetManager::sqlSupportStatusMessage());
        statusItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_table->setItem(0, 0, statusItem);
        return;
    }
    const QDir dir(dirPath);
    if (!dir.exists()) return;
    const QStringList bundles = dir.entryList({QStringLiteral("*.docset")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (int i = 0; i < bundles.size(); ++i) {
        m_table->insertRow(i);
        auto* pathItem = new QTableWidgetItem(dir.filePath(bundles[i]));
        pathItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_table->setItem(i, 0, pathItem);
    }
}

void DocsetSettingsPage::applySettings() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setDocsManualProvider(manualProvider());
    cfg.setTldrExecutablePath(tldrExecutablePath());
    cfg.setTldrCacheDirectory(tldrCacheDirectory());

    if (!gridlock::core::DocsetManager::isSqlIndexingAvailable()) {
        refreshTable();
        return;
    }
    auto& docMgr = gridlock::core::DocsetManager::instance();
    const QString stagedDir = m_dirEdit ? m_dirEdit->text().trimmed() : QString();
    if (!stagedDir.isEmpty() && docMgr.docsetDirectory() != stagedDir) {
        docMgr.setDocsetDirectory(stagedDir);
    }
    if (m_pendingAutoDetectZeal) {
        docMgr.discoverAndLoadSystemDocsets();
        m_pendingAutoDetectZeal = false;
    }
    refreshTable();
}

/**
 * @brief Refreshes the table view with paths of all discovered docset bundles.
 */
void DocsetSettingsPage::refreshTable() {
    m_table->setRowCount(0);
    if (!gridlock::core::DocsetManager::isSqlIndexingAvailable()) {
        m_table->insertRow(0);
        auto* statusItem = new QTableWidgetItem(gridlock::core::DocsetManager::sqlSupportStatusMessage());
        statusItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_table->setItem(0, 0, statusItem);
        return;
    }
    const auto paths = gridlock::core::DocsetManager::instance().activeDocsetPaths();
    for (int i = 0; i < paths.size(); ++i) {
        m_table->insertRow(i);
        auto* pathItem = new QTableWidgetItem(paths[i]);
        pathItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_table->setItem(i, 0, pathItem);
    }
}

/**
 * @brief Runs background heuristic detection of project languages to recommend docsets.
 */
void DocsetSettingsPage::onAutoDetect() {
    m_autoDetectBtn->setText(tr("Detecting..."));
    m_autoDetectBtn->setEnabled(false);
    if (m_detectStatusLabel) {
        m_detectStatusLabel->setText(tr("Scanning workspace sources for recommended docsets..."));
        m_detectStatusLabel->setVisible(true);
    }

    auto* watcher = new QFutureWatcher<QStringList>(this);
    connect(watcher, &QFutureWatcher<QStringList>::finished, this,
            [this, watcher]() {
                const QStringList suggestions = watcher->result();
                m_autoDetectBtn->setText(tr("Auto-Detect Needs"));
                m_autoDetectBtn->setEnabled(true);
                if (m_detectStatusLabel) {
                    m_detectStatusLabel->setText(
                        suggestions.isEmpty()
                            ? tr("No additional docsets recommended for the current workspace.")
                            : tr("Suggested docsets: %1").arg(suggestions.join(QStringLiteral(", "))));
                    m_detectStatusLabel->setVisible(true);
                }
                watcher->deleteLater();
            });
    watcher->setFuture(
        gridlock::core::DocsetManager::instance().suggestDocsets(QDir::currentPath()));
}

// ============================================================================
// TerminalSettingsPage Implementation
// ============================================================================

/**
 * @brief Constructs embedded terminal emulator configuration page.
 * @param parent Optional parent widget.
 */
TerminalSettingsPage::TerminalSettingsPage(QWidget* parent)
    : QWidget(parent) {
    auto* form = createStandardPageForm(this, tr("<b>Terminal</b>"));

    m_shellPathEdit = addBrowsePathRow(
        this, form, tr("Shell Path:"), tr("/bin/bash"),
        tr("Path to the shell executable (e.g. /bin/bash, /bin/zsh). Requires terminal restart."),
        tr("Select Shell Executable"), QStringLiteral("/bin"));
    m_shellPathEdit->setObjectName(QStringLiteral("terminalShellPathEdit"));

    m_shellRestartNoticeLabel = new QLabel(
        tr("Shell path changed: existing terminal tabs keep their current PTY until reopened."), this);
    m_shellRestartNoticeLabel->setObjectName(QStringLiteral("terminalShellRestartNoticeLabel"));
    m_shellRestartNoticeLabel->setProperty("role", QStringLiteral("warning"));
    m_shellRestartNoticeLabel->setWordWrap(true);
    m_shellRestartNoticeLabel->setVisible(false);
    form->addRow(QString(), m_shellRestartNoticeLabel);
    connect(m_shellPathEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        const QString saved = gridlock::core::ConfigManager::instance().terminalSettings().shellPath.trimmed();
        setShellRestartNoticeVisible(text.trimmed() != saved);
    });

    m_fontFamilyCombo = new QComboBox(this);
    m_fontFamilyCombo->setObjectName(QStringLiteral("terminalFontFamilyCombo"));
    m_fontFamilyCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_fontFamilyCombo->setMinimumContentsLength(20);
    m_fontFamilyCombo->addItems(discoverMonospaceFontFamilies());
    m_fontFamilyCombo->setToolTip(tr("Monospace font for the embedded terminal."));
    form->addRow(tr("Font Family:"), m_fontFamilyCombo);

    m_fontSizeBox = new QSpinBox(this);
    m_fontSizeBox->setRange(6, 72);
    m_fontSizeBox->setToolTip(tr("Font size in points for the terminal."));
    form->addRow(tr("Font Size:"), m_fontSizeBox);

    m_colorSchemeCombo = new QComboBox(this);
    m_colorSchemeCombo->setObjectName(QStringLiteral("terminalColorSchemeCombo"));
    m_colorSchemeCombo->addItem(tr("Match Active GridLock Theme (Automatic)"), QString());
    for (const QString& preset : {QStringLiteral("DarkPastels"), QStringLiteral("Solarized"),
                                  QStringLiteral("SolarizedLight"), QStringLiteral("Linux"),
                                  QStringLiteral("BlackOnWhite"), QStringLiteral("GreenOnBlack")}) {
        m_colorSchemeCombo->addItem(preset, preset);
    }
    m_colorSchemeCombo->setToolTip(
        tr("Follow the active GridLock color theme and custom palette swatches automatically, or pin an explicit terminal color scheme."));
    form->addRow(tr("Color Palette:"), m_colorSchemeCombo);
#if !(defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6)
    m_colorSchemeCombo->setEnabled(false);
    m_colorSchemeCombo->setToolTip(
        tr("Konsole color scheme presets require qtermwidget6; the built-in Qt6 fallback terminal automatically follows the active GridLock theme."));
    form->setRowVisible(m_colorSchemeCombo, false);
#endif

    loadFromSettings();
}

QString TerminalSettingsPage::shellPath() const { return m_shellPathEdit->text().trimmed(); }
QString TerminalSettingsPage::fontFamily() const { return m_fontFamilyCombo->currentText(); }
int TerminalSettingsPage::fontSize() const { return m_fontSizeBox->value(); }
QString TerminalSettingsPage::colorSchemeOverride() const {
    return m_colorSchemeCombo ? m_colorSchemeCombo->currentData().toString().trimmed() : QString();
}

void TerminalSettingsPage::setShellRestartNoticeVisible(bool visible) {
    if (m_shellRestartNoticeLabel) m_shellRestartNoticeLabel->setVisible(visible);
}

QString TerminalSettingsPage::shellRestartNoticeText() const {
    return (m_shellRestartNoticeLabel && !m_shellRestartNoticeLabel->isHidden())
               ? m_shellRestartNoticeLabel->text()
               : QString();
}

/**
 * @brief Loads terminal font and shell preferences from ConfigManager.
 */
void TerminalSettingsPage::loadFromSettings() {
    const auto ts = gridlock::core::ConfigManager::instance().terminalSettings();
    m_shellPathEdit->setText(ts.shellPath);
    setShellRestartNoticeVisible(false);
    const QString trimmedFamily = ts.fontFamily.trimmed();
    if (!trimmedFamily.isEmpty()) {
        int fIdx = m_fontFamilyCombo->findText(trimmedFamily);
        if (fIdx < 0) {
            m_fontFamilyCombo->addItem(trimmedFamily);
            fIdx = m_fontFamilyCombo->count() - 1;
        }
        m_fontFamilyCombo->setCurrentIndex(fIdx);
    }
    m_fontSizeBox->setValue(ts.fontSize);
    if (m_colorSchemeCombo) {
        const QString ov = ts.colorSchemeOverride.trimmed();
        int cIdx = m_colorSchemeCombo->findData(ov);
        if (cIdx < 0 && !ov.isEmpty()) {
            m_colorSchemeCombo->addItem(ov, ov);
            cIdx = m_colorSchemeCombo->count() - 1;
        }
        m_colorSchemeCombo->setCurrentIndex(cIdx >= 0 ? cIdx : 0);
    }
}

}  // namespace gridlock::ui
