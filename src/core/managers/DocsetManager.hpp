/**
 * @file DocsetManager.hpp
 * @brief Offline SQLite Dash/Zeal docset indexer and asynchronous search manager.
 *
 * Attaches up to 10 local `.docset` SQLite index databases (`docSet.dsidx`) into
 * an in-memory SQLite connection, providing fast keyword queries for the Reference
 * Manual dock and background source-tree scanning to suggest relevant HPC docsets.
 */

#pragma once

#include <QFuture>
#include <QList>
#include <QObject>
#ifdef GRIDLOCK_HAS_QT_SQL
#include <QSqlDatabase>
#endif
#include <QString>
#include <QStringList>
#include <QVector>
#include <utility>

namespace gridlock::core {

/// @brief Polarity-aware palette and typography tokens injected into generated reference HTML pages.
///
/// Synchronized from `ThemeManager::activePalette()` so built-in manuals, docset pages,
/// and formatted `man` output adapt immediately on live light/dark theme switches.
struct DocsetThemePalette {
    /// @brief Document background color hex.
    QString canvasHex = QStringLiteral("#16181d");
    /// @brief Code-block and callout card surface hex.
    QString surfaceHex = QStringLiteral("#1e222a");
    /// @brief Alternating table row tint hex.
    QString altRowHex = QStringLiteral("#1b1e24");
    /// @brief Table rule and box border hex.
    QString borderHex = QStringLiteral("#2c313a");
    /// @brief Primary body prose foreground hex.
    QString textHex = QStringLiteral("#d7dae0");
    /// @brief Secondary caption and parameter note foreground hex.
    QString mutedTextHex = QStringLiteral("#abb2bf");
    /// @brief Link and heading highlight hex.
    QString accentHex = QStringLiteral("#528bff");
    /// @brief Signature keyword and badge accent hex.
    QString infoHex = QStringLiteral("#61afef");
    /// @brief Return-value and success badge accent hex.
    QString successHex = QStringLiteral("#98c379");
    /// @brief Caution and deprecation notice accent hex.
    QString warningHex = QStringLiteral("#e5c07b");
    /// @brief CSS `font-family` stack for headings and prose.
    QString uiFontCss = QStringLiteral("'Inter', sans-serif");
    /// @brief CSS `font-family` stack for `<pre>` and `<code>` blocks.
    QString codeFontCss = QStringLiteral("'JetBrains Mono', monospace");
};

/// @brief Resolved documentation entry from offline SQLite docsets, built-in manuals, or ISA tables.
struct DocsetEntry {
    /// @brief Raw symbol or instruction mnemonic name.
    QString name;
    /// @brief Canonical display title shown in the Reference Manual header.
    QString title;
    /// @brief Entry classification (`"Function"`, `"Instruction"`, `"Macro"`, etc.).
    QString type;
    /// @brief Absolute HTML file path inside a `.docset` bundle (may include `#anchor`).
    QString path;
    /// @brief Originating docset bundle name without the `.docset` suffix.
    QString docsetName;
    /// @brief Theme-styled HTML document ready for `QTextBrowser::setHtml`.
    QString htmlContent;

    /// @brief Returns true when `name` is non-empty and either `path` or `htmlContent` is populated.
    bool isValid() const { return !name.isEmpty() && (!path.isEmpty() || !htmlContent.isEmpty()); }
};

/// @brief Process-wide singleton indexing offline Dash/Zeal `.docset` SQLite bundles and built-in manuals.
///
/// @par SQLite & Threading Contract
/// Attaches up to 10 `docSet.dsidx` databases into a single in-memory `QSqlDatabase`
/// connection on the GUI thread (`Qt6::Sql` optional; degrades gracefully to built-in
/// MPI/POSIX/x86_64 reference pages and async `man` lookups when SQL is disabled or a
/// bundle is corrupt). `suggestDocsets()` scans project headers off-thread via `QtConcurrent`.
class DocsetManager : public QObject {
    Q_OBJECT
public:
    /** @brief Returns the process-wide DocsetManager singleton instance. */
    static DocsetManager& instance() {
        static DocsetManager instance;
        return instance;
    }

    /** @brief Returns true when GridLock was built with optional Qt6::Sql support for `.docset` indexing. */
    static bool isSqlIndexingAvailable();

    /** @brief Returns a human-readable status message describing offline SQLite docset indexing availability. */
    static QString sqlSupportStatusMessage();

    /**
     * @brief Updates the root directory searched for `.docset` bundles and reloads indices.
     * @param path Absolute filesystem path to the docset directory.
     */
    void setDocsetDirectory(const QString& path);

    /** @brief Returns true once the optional Qt6::Sql QSQLITE connection has been initialized. */
    [[nodiscard]] bool isDatabaseInitialized() const noexcept;

    /** @brief Returns the currently configured `.docset` root directory path. */
    QString docsetDirectory() const;

    /** @brief Scans the docset directory and attaches SQLite `docSet.dsidx` databases. */
    void loadDocsets();

    /**
     * @brief Returns the standard system and XDG user directories searched for Zeal `.docset` bundles.
     * @return Ordered list of candidate Zeal docset directory paths.
     */
    QStringList defaultZealSearchPaths() const;

    /**
     * @brief Discovers and attaches all `.docset` bundles across configured and standard Zeal paths.
     */
    void discoverAndLoadSystemDocsets();

    /**
     * @brief Returns the display names of all currently loaded `.docset` bundles (e.g., "C", "C++", "Bash").
     * @return List of loaded docset bundle names without the `.docset` suffix.
     */
    QStringList loadedDocsetNames() const;

    /**
     * @brief Loads and styles the HTML documentation file at fullPath with the dark-slate reader theme.
     * @param fullPath Absolute file path inside a `.docset/Contents/Resources/Documents/` directory (may include `#anchor`).
     * @return Dark-slate styled HTML content, or empty string if file cannot be read.
     */
    QString entryHtmlForPath(const QString& fullPath) const;

    /**
     * @brief Asynchronously inspects project source headers to recommend docsets (e.g., OpenMPI, C++).
     * @param projectRoot Root directory of the active C/C++ workspace.
     * @return QFuture resolving to a list of recommended docset names.
     */
    QFuture<QStringList> suggestDocsets(const QString& projectRoot);

    /**
     * @brief Searches attached docset `searchIndex` / `ZTOKEN` tables for matching symbol names.
     * @param query Substring keyword to match against symbol names.
     * @param docsetFilter Optional docset bundle name filter (empty or "All Docsets" searches all).
     * @return Up to 50 `<SymbolName, AbsoluteHtmlFilePath>` pairs.
     */
    QList<std::pair<QString, QString>> search(const QString& query,
                                          const QString& docsetFilter = QString());

    /**
     * @brief Returns canonically ranked entries for a specific docset bundle, suppressing experimental noise.
     * @param docsetName Target docset bundle name (e.g., "C++", "C", "OpenMPI").
     * @return Ordered vector of DocsetEntry descriptors.
     */
    QVector<DocsetEntry> entriesForDocset(const QString& docsetName) const;

    /** @brief Returns the list of absolute paths to all currently attached `.docset` bundles. */
    QStringList activeDocsetPaths() const;

    /**
     * @brief Strips PLT/GOT suffixes, angle brackets, and offsets from a raw symbol token.
     * @param rawSymbol Raw symbol string (e.g., "MPI_Init@plt" or "<MPI_Send@plt>").
     * @return Normalized canonical symbol identifier (e.g., "MPI_Init").
     */
    static QString normalizeSymbolName(const QString& rawSymbol);

    /**
     * @brief Returns ordered list of built-in offline HPC/MPI/ABI reference manual topics.
     * @return List of canonical topic names.
     */
    QStringList builtInTopics() const;

    /**
     * @brief Generates rich dark-slate HTML documentation for a built-in MPI, C/POSIX, or ABI topic.
     * @param rawSymbol Symbol or topic name to look up.
     * @return Styled HTML document string, or empty string if symbol is empty.
     */
    QString lookupBuiltInManualHtml(const QString& rawSymbol) const;

    /**
     * @brief Queries attached SQLite docset databases for exact or prefix symbol match.
     * @param query Symbol or function name to search for.
     * @return Matching DocsetEntry with loaded and styled HTML content, or invalid entry.
     */
    DocsetEntry findBestEntry(const QString& query) const;

    /**
     * @brief Checks if a symbol represents an x86_64 assembly instruction mnemonic.
     * @param sym Mnemonic name.
     * @return True if recognized x86_64 mnemonic.
     */
    static bool isX86Instruction(const QString& sym);

    /**
     * @brief Generates dark-slate x86_64 Architectural Instruction Reference HTML.
     * @param mnemonic x86_64 instruction mnemonic (e.g., "mov", "cmp", "jmp").
     * @return Formatted HTML manual page, or empty string if mnemonic unrecognized.
     */
    QString lookupX86InstructionHtml(const QString& mnemonic) const;

    /** @brief Updates the active HTML theme palette synced from ThemeManager. */
    void setThemePalette(const DocsetThemePalette& palette) { m_themePalette = palette; }

    /** @brief Returns the active HTML theme palette used for generated manual and docset pages. */
    const DocsetThemePalette& themePalette() const { return m_themePalette; }

    /** @brief Formats plain-text system `man` output into a theme-aware HTML document. */
    QString formatSystemManPlainTextHtml(const QString& plainText) const;

    /**
     * @brief Retrieves and formats system man page content if available.
     * @param query Command or symbol name.
     * @return Formatted HTML man page, or empty string if not found.
     */
    QString lookupSystemManPageHtml(const QString& query) const;

    /**
     * @brief Generates fallback ELF/C symbol card without MPI boilerplate.
     * @param rawSymbol Symbol name.
     * @return Formatted HTML reference card.
     */
    QString lookupGenericSymbolHtml(const QString& rawSymbol) const;

private:
    explicit DocsetManager(QObject* parent = nullptr);
    ~DocsetManager() override;

#ifdef GRIDLOCK_HAS_QT_SQL
    bool ensureDatabaseInitialized();
    QSqlDatabase database() const;
    void closeAndRemoveDatabase();
#endif

    QString m_docsetDir;
#ifdef GRIDLOCK_HAS_QT_SQL
    QString m_dbConnectionName;
#endif
    QStringList m_activeDocsetPaths;
    DocsetThemePalette m_themePalette;
};

} // namespace gridlock::core
