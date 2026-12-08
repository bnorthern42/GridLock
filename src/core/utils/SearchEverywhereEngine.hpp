/**
 * @file SearchEverywhereEngine.hpp
 * @brief JetBrains-style CamelCase/word-boundary fuzzy scorer and multi-source workspace indexer.
 *
 * Provides deterministic CamelCase, snake_case, and path-segment fuzzy ranking, cached
 * workspace file and C/C++/Fortran/Python symbol indexing, fast capped workspace text
 * grep, and context-window source snippet extraction for CommandPaletteDialog.
 */

#pragma once

#include <atomic>
#include <cstdint>

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

/**
 * @enum SearchScope
 * @brief Selectable scope tabs in the Search Everywhere dialog.
 */
enum class SearchScope {
    All = 0,
    Files = 1,
    Symbols = 2,
    Text = 3,
    Actions = 4,
    Ranks = 5
};

/** @brief Target input field to focus when activating the Find in Files dock. */
enum class FindFocusTarget : uint8_t {
    SearchInput = 0,
    ReplaceInput = 1,
};

/**
 * @struct SearchMatchOptions
 * @brief Matching mode toggles shared between Search Everywhere filtering and workspace text grep.
 */
struct SearchMatchOptions {
    bool caseSensitive = false;
    bool wholeWord = false;
    bool useRegex = false;

    bool operator==(const SearchMatchOptions&) const = default;
};

/**
 * @struct IndexedSymbol
 * @brief Lightweight source-code symbol entry extracted from C/C++, CUDA, Fortran, or Python files.
 */
struct IndexedSymbol {
    QString name;
    QString kind;
    QString relPath;
    QString absPath;
    int lineNumber = 1;
};

/**
 * @struct TextSearchHit
 * @brief Single line match produced by workspace text grep.
 */
struct TextSearchHit {
    QString relPath;
    QString absPath;
    int lineNumber = 1;
    int column = 0;
    QString linePreview;
};

/**
 * @struct IndexedFile
 * @brief Workspace file entry with relative path, absolute path, and file-type badge.
 */
struct IndexedFile {
    QString relPath;
    QString absPath;
    QString badge;
};

/**
 * @class SearchEverywhereEngine
 * @brief Stateful workspace file/symbol cache plus static CamelCase fuzzy matcher and text grep helpers.
 */
class SearchEverywhereEngine {
public:
    SearchEverywhereEngine() = default;

    static int scoreMatch(const QString& query, const QString& candidate,
                          QVector<int>* matchedIndices = nullptr,
                          bool caseSensitive = false);

    static bool isBuildArtifactPath(const QString& path);

    static QString resolveWorkspaceRoot(const QString& activeDir, const QString& explorerDir);

    /** @brief Returns true when an external generation counter has moved past @p expectedGeneration. */
    static bool isCancelled(const std::atomic<uint64_t>* generation, uint64_t expectedGeneration) noexcept {
        return generation != nullptr && generation->load(std::memory_order_acquire) != expectedGeneration;
    }

    /** @brief Stateless, thread-safe, cancellable workspace file scanner for background threads. */
    static QStringList scanWorkspaceFiles(const QString& workspaceRoot,
                                          const std::atomic<uint64_t>* generation = nullptr,
                                          uint64_t expectedGeneration = 0);

    /** @brief Converts a scanned relative file list into prioritized `IndexedFile` entries. */
    static QVector<IndexedFile> discoverPrioritizedFilesFromList(const QString& workspaceRoot,
                                                                 const QStringList& relList);

    /** @brief Stateless, cancellable file discovery suitable for `QtConcurrent::run`. */
    static QVector<IndexedFile> discoverPrioritizedFilesCancellable(const QString& workspaceRoot,
                                                                    const std::atomic<uint64_t>* generation = nullptr,
                                                                    uint64_t expectedGeneration = 0);

    const QStringList& indexWorkspaceFiles(const QString& workspaceRoot, bool forceRefresh = false);

    QVector<IndexedFile> discoverPrioritizedFiles(const QString& workspaceRoot);

    /**
     * @brief Indexes C/C++/Fortran/Python symbols across @p workspaceRoot plus live unsaved @p activeBufferText.
     */
    QVector<IndexedSymbol> collectSymbols(const QString& workspaceRoot,
                                          const QString& activeFilePath = QString(),
                                          const QString& activeBufferText = QString());

    /**
     * @brief Performs fast line-by-line text search across indexed workspace files.
     */
    QVector<TextSearchHit> searchWorkspaceText(const QString& workspaceRoot,
                                               const QString& query,
                                               int maxResults = 80,
                                               const std::atomic<uint64_t>* generation = nullptr,
                                               uint64_t expectedGeneration = 0,
                                               const SearchMatchOptions& options = {});

    /**
     * @brief Stateless, thread-safe, cancellable text search across @p workspaceRoot / @p cachedFiles.
     */
    static QVector<TextSearchHit> searchWorkspaceTextStateless(const QString& workspaceRoot,
                                                               const QStringList& cachedFiles,
                                                               const QString& query,
                                                               int maxResults = 80,
                                                               const std::atomic<uint64_t>* generation = nullptr,
                                                               uint64_t expectedGeneration = 0,
                                                               const SearchMatchOptions& options = {});

    /**
     * @brief Loads `+- contextLines` around @p targetOneBasedLine from @p filePath for the live preview pane.
     * @param filePath Target source file on disk.
     * @param targetOneBasedLine 1-based target line number.
     * @param contextLines Number of lines before and after @p targetOneBasedLine to include.
     * @param outStartLine Optional 1-based first line included in the returned snippet.
     * @param outHighlightedBlock Optional 0-based paragraph block index corresponding to @p targetOneBasedLine.
     * @return Raw source lines joined by '\n', or empty QString if unreadable.
     */
    static QString loadFilePreviewSnippet(const QString& filePath,
                                          int targetOneBasedLine,
                                          int contextLines = 6,
                                          int* outStartLine = nullptr,
                                          int* outHighlightedBlock = nullptr);

    /** @brief Extracts C/C++, Python, and Fortran symbol definitions from in-memory source text. */
    static void extractSymbolsFromText(const QString& text,
                                       const QString& relPath,
                                       const QString& absPath,
                                       QVector<IndexedSymbol>& out);

private:

    QString m_cachedRoot;
    QStringList m_cachedFiles;
    QString m_cachedSymbolsRoot;
    QVector<IndexedSymbol> m_cachedDiskSymbols;
};

}  // namespace gridlock::core::utils
