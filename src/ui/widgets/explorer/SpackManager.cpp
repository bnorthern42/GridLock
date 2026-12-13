/**
 * @file SpackManager.cpp
 * @brief Implementation of the Spack package browser and SLURM output console widget.
 *
 * Builds the search toolbar and read-only monospace console, wires asynchronous
 * HpcBackend signals (`packagesReady`, `slurmJobSubmitted`), and performs local
 * case-insensitive substring filtering over cached `spack find` output lines.
 */

#include "SpackManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QFont>
#include <QScrollBar>

namespace gridlock::ui {

/**
 * @brief Constructs the HPC console UI and attaches the initial HpcBackend.
 */
SpackManager::SpackManager(gridlock::core::HpcBackend* backend, QWidget* parent)
    : QWidget(parent) {
    // Root vertical layout holding the top filter toolbar and bottom console editor.
    auto* vbox = new QVBoxLayout(this);
    vbox->setContentsMargins(4, 4, 4, 4);
    vbox->setSpacing(4);

    // Top search and action toolbar row.
    auto* toolbar = new QHBoxLayout();

    m_filterEdit = new QLineEdit(this);
    m_filterEdit->setObjectName(QStringLiteral("spackFilterEdit"));
    m_filterEdit->setPlaceholderText(tr("Search packages..."));
    m_filterEdit->setClearButtonEnabled(true);
    m_filterEdit->setToolTip(tr("Filter the spack find output locally (no remote round-trip)."));

    m_fetchButton = new QPushButton(tr("⟳ Refresh Packages"), this);
    m_fetchButton->setObjectName(QStringLiteral("spackFetchButton"));
    m_fetchButton->setToolTip(tr("Run 'spack find' on the remote host."));
    m_fetchButton->setMinimumWidth((std::max)(145, m_fetchButton->sizeHint().width() + 16));

    m_clearButton = new QPushButton(tr("Clear"), this);
    m_clearButton->setObjectName(QStringLiteral("spackClearButton"));
    m_clearButton->setMinimumWidth((std::max)(56, m_clearButton->sizeHint().width() + 16));

    m_statusLabel = new QLabel(tr("Idle"), this);
    m_statusLabel->setObjectName("status");

    toolbar->addWidget(m_filterEdit, 1);
    toolbar->addWidget(m_fetchButton);
    toolbar->addWidget(m_clearButton);
    toolbar->addWidget(m_statusLabel);
    vbox->addLayout(toolbar);

    // Read-only monospace output log capped at 5,000 blocks to bound memory usage.
    m_console = new QPlainTextEdit(this);
    m_console->setObjectName(QStringLiteral("spackConsoleEdit"));
    m_console->setReadOnly(true);
    m_console->setPlaceholderText(tr("No Spack output yet. Connect an HPC backend and click 'Refresh Packages' to query installed packages."));
    m_console->setTextInteractionFlags(Qt::TextBrowserInteraction | Qt::TextSelectableByKeyboard);
    m_console->setMaximumBlockCount(5000);
    m_console->setFont(gridlock::core::ThemeManager::codeFont());
    vbox->addWidget(m_console, 1);

    // Wire toolbar button clicks and live filter text changes.
    connect(m_fetchButton, &QPushButton::clicked, this, &SpackManager::onFetchPackages);
    connect(m_clearButton, &QPushButton::clicked, this, &SpackManager::onClearClicked);
    connect(m_filterEdit, &QLineEdit::textChanged, this, &SpackManager::onFilterChanged);
    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
            this, [this](bool) {
                if (m_console) m_console->setFont(gridlock::core::ThemeManager::codeFont());
            });

    setBackend(backend);
}

/**
 * @brief Disconnects any prior backend and binds signal handlers to the new backend.
 */
void SpackManager::setBackend(gridlock::core::HpcBackend* backend) {
    if (m_backend) {
        disconnect(m_backend, nullptr, this, nullptr);
    }
    m_backend = backend;
    if (m_fetchButton) {
        m_fetchButton->setEnabled(m_backend != nullptr);
        m_fetchButton->setToolTip(
            m_backend ? tr("Run 'spack find' on the remote host.")
                      : tr("No HPC backend connected — configure an HPC cluster in Preferences to query Spack packages."));
    }
    if (m_backend) {
        reconnectBackend();
    }
}

/**
 * @brief Connects packagesReady and slurmJobSubmitted signals using Qt::UniqueConnection.
 */
void SpackManager::reconnectBackend() {
    connect(m_backend, &gridlock::core::HpcBackend::packagesReady,
            this, &SpackManager::onPackagesReady, Qt::UniqueConnection);
    connect(m_backend, &gridlock::core::HpcBackend::slurmJobSubmitted,
            this, &SpackManager::onJobSubmitted, Qt::UniqueConnection);
    connect(m_backend, &gridlock::core::HpcBackend::commandFinished,
            this, &SpackManager::onCommandFinished, Qt::UniqueConnection);
}

/**
 * @brief Appends a prefixed `[HPC]` or `[ERR]` line to the console and scrolls to bottom.
 */
void SpackManager::appendMessage(const QString& msg, bool isError) {
    // Prefix error messages with `[ERR] ` and standard telemetry with `[HPC] `.
    const QString prefix = isError ? "[ERR] " : "[HPC] ";
    const QString entry = prefix + msg.trimmed();
    m_telemetryLogs.append(entry);
    m_console->appendPlainText(entry);
    m_console->verticalScrollBar()->setValue(m_console->verticalScrollBar()->maximum());
}

/**
 * @brief Disables the refresh button, updates status to "Fetching…", and invokes fetchPackages().
 */
void SpackManager::onFetchPackages() {
    if (!m_backend) {
        return;
    }
    m_fetchButton->setEnabled(false);
    m_fetchButton->setText(tr("Fetching..."));
    m_statusLabel->setText(tr("Fetching..."));
    m_console->appendPlainText(tr("[HPC] Running: spack find ..."));
    m_backend->fetchPackages();
}

/**
 * @brief Processes the HpcResult from `spack find` and updates the package count badge.
 */
void SpackManager::onPackagesReady(const gridlock::core::HpcResult& result) {
    m_fetchButton->setEnabled(true);
    m_fetchButton->setText(tr("⟳ Refresh Packages"));

    if (!result.success) {
        m_statusLabel->setText(tr("Error"));
        m_console->appendPlainText("[ERR] spack find failed: " + result.errorOutput.trimmed());
        return;
    }

    // Cache non-empty lines and count package entries (lines not starting with '[').
    m_packageLines = result.output.split('\n', Qt::SkipEmptyParts);
    m_statusLabel->setText(
        tr("%1 packages").arg(
            std::count_if(m_packageLines.begin(), m_packageLines.end(),
                          [](const QString& l) { return !l.startsWith('['); })));
    applyFilter();
}

/**
 * @brief Logs SLURM batch job submission output or error diagnostics.
 */
void SpackManager::onJobSubmitted(const gridlock::core::HpcResult& result) {
    if (result.success) {
        appendMessage(result.output.trimmed());
        emit jobSubmitted(result.output);
    } else {
        appendMessage(result.errorOutput.trimmed(), /*isError=*/true);
    }
}

void SpackManager::onCommandFinished(const QString& tag, const gridlock::core::HpcResult& result) {
    const QString msg = result.success ? result.output.trimmed() : result.errorOutput.trimmed();
    if (!msg.isEmpty()) {
        appendMessage(QStringLiteral("[%1] %2").arg(tag, msg), !result.success);
    }
}

/**
 * @brief Re-applies the local substring filter whenever the search input changes.
 */
void SpackManager::onFilterChanged(const QString& /*text*/) {
    applyFilter();
}

/**
 * @brief Clears the console buffer and cached Spack package list.
 */
void SpackManager::onClearClicked() {
    m_console->clear();
    m_packageLines.clear();
    m_telemetryLogs.clear();
    m_statusLabel->setText(tr("Idle"));
}

/**
 * @brief Filters m_packageLines against the current search box text and updates m_console.
 */
void SpackManager::applyFilter() {
    const QString filter = m_filterEdit->text().trimmed();
    QStringList matchedLines;
    matchedLines.reserve(m_packageLines.size() + m_telemetryLogs.size() + 2);

    // Collect all package lines matching the case-insensitive filter substring.
    int shown = 0;
    for (const QString& line : m_packageLines) {
        if (filter.isEmpty() || line.contains(filter, Qt::CaseInsensitive)) {
            matchedLines.append(line);
            ++shown;
        }
    }

    // Append a summary footer when a non-empty filter is active.
    if (!filter.isEmpty()) {
        matchedLines.append(
            QString("\n[HPC] Filter '%1' matched %2 / %3 lines")
                .arg(filter)
                .arg(shown)
                .arg(m_packageLines.size()));
    }
    if (!m_telemetryLogs.isEmpty()) {
        matchedLines.append(m_telemetryLogs);
    }

    m_console->setPlainText(matchedLines.join(QLatin1Char('\n')));
    m_console->verticalScrollBar()->setValue(m_console->verticalScrollBar()->maximum());
}

} // namespace gridlock::ui
