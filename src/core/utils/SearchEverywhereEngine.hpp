/// @file SearchEverywhereEngine.hpp
/// @brief JetBrains-style CamelCase and word-boundary fuzzy scorer plus multi-source workspace file, symbol, and text search engine.

#pragma once

#include <atomic>
#include <cstdint>

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

/// @brief Selectable scope tabs in the Search Everywhere / Command Palette dialog.
enum class SearchScope {
  /// @brief Search across all categories simultaneously.
  All = 0,
  /// @brief Restrict results to workspace files.
  Files = 1,
  /// @brief Restrict results to indexed source symbols.
  Symbols = 2,
  /// @brief Restrict results to full-text workspace grep hits.
  Text = 3,
  /// @brief Restrict results to IDE and plugin actions/commands.
  Actions = 4,
  /// @brief Restrict results to active MPI ranks.
  Ranks = 5
};

/// @brief Target input field to focus when activating the Find in Files dock.
enum class FindFocusTarget : uint8_t {
  /// @brief Focus the search query line edit.
  SearchInput = 0,
  /// @brief Focus the replacement string line edit.
  ReplaceInput = 1,
};

/// @brief Matching mode toggles shared between Search Everywhere filtering and workspace text grep.
struct SearchMatchOptions {
  /// @brief Perform case-sensitive matching.
  bool caseSensitive = false;
  /// @brief Require word-boundary matches.
  bool wholeWord = false;
  /// @brief Interpret query as a regular expression.
  bool useRegex = false;

  /// @brief Defaulted equality comparison.
  bool operator==(const SearchMatchOptions&) const = default;
};

/// @brief Lightweight source-code symbol entry extracted from C/C++, CUDA, Fortran, or Python files.
struct IndexedSymbol {
  /// @brief Symbol identifier (function, class, struct, subroutine, etc.).
  QString name;
  /// @brief Short symbol kind label (`"fn"`, `"class"`, `"struct"`, etc.).
  QString kind;
  /// @brief Workspace-relative file path.
  QString relPath;
  /// @brief Absolute filesystem path.
  QString absPath;
  /// @brief 1-based definition line number.
  int lineNumber = 1;
};

/// @brief Single line match produced by workspace text grep.
struct TextSearchHit {
  /// @brief Workspace-relative file path.
  QString relPath;
  /// @brief Absolute filesystem path.
  QString absPath;
  /// @brief 1-based matched line number.
  int lineNumber = 1;
  /// @brief 0-based match column offset.
  int column = 0;
  /// @brief Trimmed source line preview text.
  QString linePreview;
};

/// @brief Workspace file entry with relative path, absolute path, and short type badge.
struct IndexedFile {
  /// @brief Workspace-relative path.
  QString relPath;
  /// @brief Absolute filesystem path.
  QString absPath;
  /// @brief Short uppercase file-type badge (`"C++"`, `"PY"`, `"ASM"`, etc.).
  QString badge;
};

/// @brief Stateful workspace file/symbol cache paired with static, thread-safe, generation-cancellable fuzzy matching and text grep helpers.
/// @par Cancellation & Concurrency
/// Static methods (`scanWorkspaceFiles`, `discoverPrioritizedFilesCancellable`,
/// `searchWorkspaceTextStateless`) are designed for `QtConcurrent::run` workers and abort promptly
/// whenever `*generation != expectedGeneration`.
class SearchEverywhereEngine {
 public:
  /// @brief Constructs an empty search engine with unpopulated caches.
  SearchEverywhereEngine() = default;

  /// @brief Scores `query` against `candidate` using CamelCase, word-boundary, and contiguous-run bonuses.
  /// @param query Search query string.
  /// @param candidate Candidate symbol, path, or action string.
  /// @param matchedIndices Optional output populated with matched character offsets in `candidate`.
  /// @param caseSensitive When true, enforce exact case matching.
  /// @returns Non-negative ranking score on match, or `-1` on mismatch.
  static int scoreMatch(const QString& query, const QString& candidate,
                        QVector<int>* matchedIndices = nullptr,
                        bool caseSensitive = false);

  /// @brief Returns true when `path` resides inside a build or cache directory (`builddir`, `build/`, `.git`, `node_modules`, `graphify-out`, etc.).
  /// @param path Candidate relative or absolute path.
  /// @returns True if `path` should be ignored as a build/VCS artifact.
  static bool isBuildArtifactPath(const QString& path);

  /// @brief Resolves the canonical workspace root from `activeDir` and `explorerDir`.
  static QString resolveWorkspaceRoot(const QString& activeDir, const QString& explorerDir);

  /// @brief Returns true when an external atomic `generation` counter has advanced past `expectedGeneration`.
  /// @param generation Pointer to shared atomic generation counter (nullable).
  /// @param expectedGeneration Generation token captured when work was queued.
  /// @returns True if work has been superseded and should abort.
  static bool isCancelled(const std::atomic<uint64_t>* generation, uint64_t expectedGeneration) noexcept {
    return generation != nullptr && generation->load(std::memory_order_acquire) != expectedGeneration;
  }

  /// @brief Stateless, thread-safe, cancellable workspace file scanner for background worker threads.
  static QStringList scanWorkspaceFiles(const QString& workspaceRoot,
                                        const std::atomic<uint64_t>* generation = nullptr,
                                        uint64_t expectedGeneration = 0);

  /// @brief Converts a scanned relative file list into prioritized `IndexedFile` entries.
  static QVector<IndexedFile> discoverPrioritizedFilesFromList(const QString& workspaceRoot,
                                                               const QStringList& relList);

  /// @brief Stateless, cancellable file discovery suitable for `QtConcurrent::run`.
  static QVector<IndexedFile> discoverPrioritizedFilesCancellable(const QString& workspaceRoot,
                                                                  const std::atomic<uint64_t>* generation = nullptr,
                                                                  uint64_t expectedGeneration = 0);

  /// @brief Returns cached workspace files under `workspaceRoot`, rescanning when the root changes or `forceRefresh` is true.
  const QStringList& indexWorkspaceFiles(const QString& workspaceRoot, bool forceRefresh = false);

  /// @brief Returns prioritized `IndexedFile` entries for `workspaceRoot` using the cached file index.
  QVector<IndexedFile> discoverPrioritizedFiles(const QString& workspaceRoot);

  /// @brief Indexes C/C++/CUDA/Fortran/Python symbols across `workspaceRoot` merged with live unsaved `activeBufferText` for `activeFilePath`.
  QVector<IndexedSymbol> collectSymbols(const QString& workspaceRoot,
                                        const QString& activeFilePath = QString(),
                                        const QString& activeBufferText = QString());

  /// @brief Performs capped line-by-line text search across indexed workspace files.
  QVector<TextSearchHit> searchWorkspaceText(const QString& workspaceRoot,
                                             const QString& query,
                                             int maxResults = 80,
                                             const std::atomic<uint64_t>* generation = nullptr,
                                             uint64_t expectedGeneration = 0,
                                             const SearchMatchOptions& options = {});

  /// @brief Stateless, thread-safe, cancellable text search across `cachedFiles` under `workspaceRoot`.
  static QVector<TextSearchHit> searchWorkspaceTextStateless(const QString& workspaceRoot,
                                                             const QStringList& cachedFiles,
                                                             const QString& query,
                                                             int maxResults = 80,
                                                             const std::atomic<uint64_t>* generation = nullptr,
                                                             uint64_t expectedGeneration = 0,
                                                             const SearchMatchOptions& options = {});

  /// @brief Loads `+- contextLines` around 1-based `targetOneBasedLine` from `filePath` for the palette preview pane.
  /// @param filePath Target source file path.
  /// @param targetOneBasedLine 1-based focus line number.
  /// @param contextLines Lines of context to include before and after `targetOneBasedLine`.
  /// @param outStartLine Optional output receiving the 1-based line number of the first snippet line.
  /// @param outHighlightedBlock Optional output receiving the 0-based highlighted block index within the snippet.
  /// @returns Extracted multi-line snippet string.
  static QString loadFilePreviewSnippet(const QString& filePath,
                                        int targetOneBasedLine,
                                        int contextLines = 6,
                                        int* outStartLine = nullptr,
                                        int* outHighlightedBlock = nullptr);

  /// @brief Extracts C/C++, Python, and Fortran symbol definitions from in-memory source `text` and appends them to `out`.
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
