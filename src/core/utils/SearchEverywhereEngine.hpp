// JetBrains-style CamelCase and word-boundary fuzzy scorer plus multi-source
// workspace file, symbol, and text search engine.
//
// Provides deterministic CamelCase, snake_case, and path-segment fuzzy ranking,
// cancellable background workspace file scanning, C/C++/CUDA/Fortran/Python
// symbol indexing, capped workspace text grep, and context-window source
// snippet extraction for `CommandPaletteDialog`.

#pragma once

#include <atomic>
#include <cstdint>

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

// Selectable scope tabs in the Search Everywhere / Command Palette dialog.
enum class SearchScope {
    // Search across all categories simultaneously.
    All = 0,
    // Restrict results to workspace files.
    Files = 1,
    // Restrict results to indexed source symbols.
    Symbols = 2,
    // Restrict results to full-text workspace grep hits.
    Text = 3,
    // Restrict results to IDE and plugin actions/commands.
    Actions = 4,
    // Restrict results to active MPI ranks.
    Ranks = 5
};

// Target input field to focus when activating the Find in Files dock.
enum class FindFocusTarget : uint8_t {
    // Focus the search query line edit.
    SearchInput = 0,
    // Focus the replacement string line edit.
    ReplaceInput = 1,
};

// Matching mode toggles shared between Search Everywhere filtering and
// workspace text grep.
struct SearchMatchOptions {
    // Perform case-sensitive matching.
    bool caseSensitive = false;
    // Require word-boundary matches.
    bool wholeWord = false;
    // Interpret query as a regular expression.
    bool useRegex = false;

    bool operator==(const SearchMatchOptions&) const = default;
};

// Lightweight source-code symbol entry extracted from C/C++, CUDA, Fortran, or
// Python files.
struct IndexedSymbol {
    // Symbol identifier (function, class, struct, subroutine, etc.).
    QString name;
    // Short symbol kind label (`"fn"`, `"class"`, `"struct"`, etc.).
    QString kind;
    // Workspace-relative file path.
    QString relPath;
    // Absolute filesystem path.
    QString absPath;
    // 1-based definition line number.
    int lineNumber = 1;
};

// Single line match produced by workspace text grep.
struct TextSearchHit {
    // Workspace-relative file path.
    QString relPath;
    // Absolute filesystem path.
    QString absPath;
    // 1-based matched line number.
    int lineNumber = 1;
    // 0-based match column offset.
    int column = 0;
    // Trimmed source line preview text.
    QString linePreview;
};

// Workspace file entry with relative path, absolute path, and short type badge.
struct IndexedFile {
    // Workspace-relative path.
    QString relPath;
    // Absolute filesystem path.
    QString absPath;
    // Short uppercase file-type badge (`"C++"`, `"PY"`, `"ASM"`, etc.).
    QString badge;
};

// Stateful workspace file/symbol cache paired with static, thread-safe,
// generation-cancellable fuzzy matching and text grep helpers.
//
// Static methods (`scanWorkspaceFiles`, `discoverPrioritizedFilesCancellable`,
// `searchWorkspaceTextStateless`) are designed for `QtConcurrent::run` workers
// and abort promptly whenever `*generation != expectedGeneration`.
class SearchEverywhereEngine {
public:
    // Constructs an empty search engine with unpopulated caches.
    SearchEverywhereEngine() = default;

    // Scores `query` against `candidate` using CamelCase, word-boundary, and
    // contiguous-run bonuses; returns `-1` on mismatch and optionally writes
    // matched character indices to `matchedIndices`.
    static int scoreMatch(const QString& query, const QString& candidate,
                          QVector<int>* matchedIndices = nullptr,
                          bool caseSensitive = false);

    // Returns true when `path` resides inside a build or cache directory
    // (`builddir`, `build/`, `.git`, `node_modules`, `graphify-out`, etc.).
    static bool isBuildArtifactPath(const QString& path);

    // Resolves the canonical workspace root from `activeDir` and `explorerDir`.
    static QString resolveWorkspaceRoot(const QString& activeDir, const QString& explorerDir);

    // Returns true when an external atomic `generation` counter has advanced
    // past `expectedGeneration`.
    static bool isCancelled(const std::atomic<uint64_t>* generation, uint64_t expectedGeneration) noexcept {
        return generation != nullptr && generation->load(std::memory_order_acquire) != expectedGeneration;
    }

    // Stateless, thread-safe, cancellable workspace file scanner for background
    // worker threads.
    static QStringList scanWorkspaceFiles(const QString& workspaceRoot,
                                          const std::atomic<uint64_t>* generation = nullptr,
                                          uint64_t expectedGeneration = 0);

    // Converts a scanned relative file list into prioritized `IndexedFile`
    // entries.
    static QVector<IndexedFile> discoverPrioritizedFilesFromList(const QString& workspaceRoot,
                                                                 const QStringList& relList);

    // Stateless, cancellable file discovery suitable for `QtConcurrent::run`.
    static QVector<IndexedFile> discoverPrioritizedFilesCancellable(const QString& workspaceRoot,
                                                                    const std::atomic<uint64_t>* generation = nullptr,
                                                                    uint64_t expectedGeneration = 0);

    // Returns cached workspace files under `workspaceRoot`, rescanning when
    // the root changes or `forceRefresh` is true.
    const QStringList& indexWorkspaceFiles(const QString& workspaceRoot, bool forceRefresh = false);

    // Returns prioritized `IndexedFile` entries for `workspaceRoot` using the
    // cached file index.
    QVector<IndexedFile> discoverPrioritizedFiles(const QString& workspaceRoot);

    // Indexes C/C++/CUDA/Fortran/Python symbols across `workspaceRoot` merged
    // with live unsaved `activeBufferText` for `activeFilePath`.
    QVector<IndexedSymbol> collectSymbols(const QString& workspaceRoot,
                                          const QString& activeFilePath = QString(),
                                          const QString& activeBufferText = QString());

    // Performs capped line-by-line text search across indexed workspace files.
    QVector<TextSearchHit> searchWorkspaceText(const QString& workspaceRoot,
                                               const QString& query,
                                               int maxResults = 80,
                                               const std::atomic<uint64_t>* generation = nullptr,
                                               uint64_t expectedGeneration = 0,
                                               const SearchMatchOptions& options = {});

    // Stateless, thread-safe, cancellable text search across `cachedFiles`
    // under `workspaceRoot`.
    static QVector<TextSearchHit> searchWorkspaceTextStateless(const QString& workspaceRoot,
                                                               const QStringList& cachedFiles,
                                                               const QString& query,
                                                               int maxResults = 80,
                                                               const std::atomic<uint64_t>* generation = nullptr,
                                                               uint64_t expectedGeneration = 0,
                                                               const SearchMatchOptions& options = {});

    // Loads `+- contextLines` around 1-based `targetOneBasedLine` from
    // `filePath` for the palette preview pane, populating `outStartLine` and
    // 0-based `outHighlightedBlock` when non-null.
    static QString loadFilePreviewSnippet(const QString& filePath,
                                          int targetOneBasedLine,
                                          int contextLines = 6,
                                          int* outStartLine = nullptr,
                                          int* outHighlightedBlock = nullptr);

    // Extracts C/C++, Python, and Fortran symbol definitions from in-memory
    // source `text` and appends them to `out`.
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
