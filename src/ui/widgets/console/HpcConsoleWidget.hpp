/**
 * @file HpcConsoleWidget.hpp
 * @brief Multi-distro HPC and System Package Manager workstation widget.
 *
 * Extends SpackManager into a full-featured Package Manager workstation supporting
 * automatic backend discovery (`spack`, `pacman`, `dnf`, `apt`, `zypper`, `rpm`,
 * `dpkg-query`, `eb`), structured CLI output parsing into `PackageRecord` rows,
 * and three switchable display views (`Table View`, `List View`, and `Raw View`).
 */

#pragma once

#include "../explorer/SpackManager.hpp"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QStackedWidget>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QVector>

#include <chrono>
#include <optional>

namespace gridlock::ui {

/**
 * @struct PackageRecord
 * @brief Structured metadata for an installed or available software package.
 */
struct PackageRecord {
    QString name;         ///< Package identifier (e.g., "openmpi", "hypre", "gdb").
    QString version;      ///< Version and release string (e.g., "5.0.5-1").
    QString arch;         ///< Target CPU architecture (e.g., "x86_64", "noarch").
    QString repository;   ///< Source repository or package manager (e.g., "extra", "fedora", "spack").
    QString status;       ///< Installation status ("Installed" or "Available").
    QString description;  ///< One-line package summary or description.
};

/**
 * @class HpcConsoleWidget
 * @brief Multi-distro HPC and Linux System Package Manager search and inspection widget.
 *
 * Automatically detects available package managers on the host system when Spack
 * is absent, parses native CLI outputs from `pacman`, `dnf`, `apt`, `zypper`, `rpm`,
 * `dpkg`, and `spack`, and renders results across switchable Table, List, and Raw views.
 */
class HpcConsoleWidget : public SpackManager {
    Q_OBJECT
public:
    /**
     * @brief Constructs the multi-backend Package Manager workstation widget.
     * @param backend Optional non-owning pointer to the active HpcBackend.
     * @param parent Optional parent widget.
     */
    explicit HpcConsoleWidget(gridlock::core::HpcBackend* backend = nullptr,
                              QWidget* parent = nullptr);
    ~HpcConsoleWidget() override;

    /**
     * @brief Detects all installed HPC and system package managers in priority order.
     * @return Ordered list of available backend identifiers (e.g., "pacman", "dnf", "apt").
     */
    static QStringList detectAvailablePackageManagers();

    /**
     * @brief Returns the currently active resolved package manager backend identifier.
     * @return Active backend string (e.g., "pacman", "dnf", "apt", "zypper", "rpm", "spack").
     */
    QString activePackageManagerBackend() const;

    /**
     * @brief Selects a specific package manager backend (or "Auto") and refreshes results.
     * @param backend Backend identifier string.
     */
    void setPackageManagerBackend(const QString& backend);

    /**
     * @brief Parses native CLI output from a supported package manager into PackageRecord items.
     * @param backend Package manager identifier ("pacman", "dnf", "apt", "zypper", "rpm", "spack").
     * @param rawOutput Raw stdout string captured from the package manager CLI.
     * @return Vector of parsed PackageRecord items.
     */
    QVector<PackageRecord> parsePackageManagerOutput(const QString& backend,
                                                     const QString& rawOutput) const;

    /**
     * @brief Populates the Table, List, and Raw views from a list of PackageRecord items.
     * @param records Structured package records to display.
     * @param rawOutput Raw CLI output string for the Raw View tab.
     */
    void displayPackageRecords(const QVector<PackageRecord>& records,
                               const QString& rawOutput = QString());

    /** @brief Presentation modes supported by HpcConsoleWidget. */
    enum class PackageViewMode { Table, List, Raw };

    /** @brief Parses a view mode string ("Table", "List", "Raw") case-insensitively. */
    static std::optional<PackageViewMode> viewModeFromString(QStringView mode) noexcept;

    /** @brief Serializes a PackageViewMode to its canonical UI label ("Table", "List", "Raw"). */
    static QString viewModeToString(PackageViewMode mode);

    /**
     * @brief Switches the active presentation mode using a strongly typed PackageViewMode.
     */
    void setViewMode(PackageViewMode mode);

    /**
     * @brief Switches the active presentation mode between "Table", "List", and "Raw".
     * @param mode Target view mode ("Table", "List", or "Raw").
     */
    void setViewMode(const QString& mode);

    /**
     * @brief Returns the strongly typed active presentation mode.
     */
    PackageViewMode viewMode() const noexcept { return m_viewMode; }

    /**
     * @brief Returns the active presentation mode identifier ("Table", "List", or "Raw").
     * @return Current view mode string.
     */
    QString currentViewMode() const { return viewModeToString(m_viewMode); }

    /**
     * @brief Returns the number of visible rows in the structured package table view.
     * @return Row count of m_packageTable.
     */
    int packageTableRowCount() const;

    /**
     * @brief Returns the current visible package count displayed in the table and count badge.
     * @return Number of currently visible package rows.
     */
    int visiblePackageCount() const;

    /**
     * @brief Queries the local installed package database (`rpm -qa`, `dpkg-query -W`, `pacman -Qs`).
     * @param backend Active package manager backend identifier.
     * @param filterQuery Case-insensitive substring filter applied across name and summary.
     * @param outRawLog Optional output string receiving the raw CLI command and matched lines.
     * @return Vector of installed PackageRecord items from the host operating system.
     */
    QVector<PackageRecord> queryLocalInstalledPackages(const QString& backend,
                                                       const QString& filterQuery,
                                                       QString* outRawLog = nullptr) const;

    /**
     * @brief Synchronously queries local installed and remote repository packages for query.
     * @param query Case-insensitive search query string (e.g., "fd", "mpi").
     * @param timeoutMs Maximum wait time in milliseconds for the repository CLI subprocess.
     * @return Total number of visible package rows populated into the table.
     */
    int searchPackagesSynchronously(const QString& query,
                                    std::chrono::milliseconds timeout = std::chrono::milliseconds(3000));

    /**
     * @brief Executes an asynchronous two-stage package query against the active host backend.
     * @param query Optional search query substring (defaults to current search bar text).
     */
    void executePackageSearch(const QString& query = QString());

    /**
     * @brief Cancels any active asynchronous local or repository package search.
     */
    void cancelActiveSearch();

    /**
     * @brief Returns true while an asynchronous package query is currently running.
     */
    bool isSearchInProgress() const noexcept { return m_searchInProgress; }

    /**
     * @brief Applies modern dark/light themed QSS to package filter combo boxes, icons, and views.
     */
    Q_INVOKABLE void reloadStyle();

    /**
     * @brief Lazily triggers an asynchronous background query of installed host packages on first view.
     */
    void ensurePackagesLoaded();

    /**
     * @brief Returns true once the initial package query has been triggered or completed.
     */
    bool isPackagesLoaded() const { return m_packagesLoaded; }

protected:
    /**
     * @brief Triggers lazy asynchronous package loading when the Package Manager tab is first shown.
     */
    void showEvent(QShowEvent* event) override;

private:
    /**
     * @brief Re-renders m_packageTable and m_listBrowser applying the active status filter.
     */
    void refreshFilteredViews();

    /**
     * @brief Regenerates polarity-aware combo icons from ThemeManager::activePalette().
     */
    void rebuildToolbarIcons();

    /**
     * @brief Toggles busy status label and Search/Cancel button state.
     */
    void setSearchBusy(bool busy);

    /**
     * @brief Starts the asynchronous repository search stage for generation @p generation.
     */
    void startAsyncRepoSearch(quint64 generation, const QString& pm, const QString& query,
                              const QVector<PackageRecord>& localMatches, const QString& rawLocal);

    /**
     * @brief Merges local installed records with repository records, deduplicating by name + arch.
     * @param installed Local installed package records.
     * @param repoRecords Remote repository search records.
     * @return Deduplicated merged vector preserving Installed status and version metadata.
     */
    static QVector<PackageRecord> mergePackageRecords(const QVector<PackageRecord>& installed,
                                                      const QVector<PackageRecord>& repoRecords);

    QWidget* m_toolbarRow1 = nullptr;
    QWidget* m_toolbarRow2 = nullptr;
    QComboBox* m_backendCombo = nullptr;
    QComboBox* m_statusFilterCombo = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QPushButton* m_searchSubmitBtn = nullptr;
    QPushButton* m_tableModeBtn = nullptr;
    QPushButton* m_listModeBtn = nullptr;
    QPushButton* m_rawModeBtn = nullptr;
    QPushButton* m_refreshBtn = nullptr;
    QPushButton* m_clearBtn = nullptr;
    QLabel* m_countLabel = nullptr;

    QStackedWidget* m_viewStack = nullptr;
    QTableWidget* m_packageTable = nullptr;
    QTextBrowser* m_listBrowser = nullptr;
    QPlainTextEdit* m_outputArea = nullptr;
    QProcess* m_localSearchProcess = nullptr;
    QProcess* m_searchProcess = nullptr;

    QString m_detectedBackend;
    PackageViewMode m_viewMode = PackageViewMode::Table;
    QVector<PackageRecord> m_allRecords;
    QString m_lastRawOutput;
    int m_visibleCount = 0;
    quint64 m_searchGeneration = 0;
    bool m_searchInProgress = false;
    bool m_packagesLoaded = false;
};

}  // namespace gridlock::ui
